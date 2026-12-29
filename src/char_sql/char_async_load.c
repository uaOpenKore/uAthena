// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder
//
// Asynchronous character-load lane. See char_async_load.h for the contract.
//
// Same producer/consumer shape as the map server's async_db/async_read: a
// mutex/cond-guarded request queue drained by one worker thread (or a pool of them), each with its own
// MySQL connection, plus a completion queue the game thread drains in poll().
// The difference from async_read is that a job carries a caller work_fn/done_fn
// pair instead of a single SQL string, so one job can run the whole multi-query
// character load in a single round-trip. Raw malloc/free keeps the worker off
// the game loop's allocator lock, exactly like async_db.

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include "char_async_load.h"

#ifndef CHAR_ASYNC_LOAD_TEST
#include "../common/showmsg.h"
#include <mysql.h>
#endif

struct acl_node {
	struct acl_node* next;
	void* ctx;
	int cls;
	unsigned long long seq;
	acl_work_fn work_fn;
	acl_done_fn done_fn;
};

// One thread with its own DB connection.
struct acl_worker {
	ACharLane* h;
	pthread_t tid;
	int connected;
#ifndef CHAR_ASYNC_LOAD_TEST
	MYSQL mysql;
#endif
};

struct ACharLane {
	char name[32];
	char ip[32], user[32], pw[32], db[32], codepage[32];
	int  port;
	acl_work_fn work_fn;
	acl_done_fn done_fn;
	acl_batch_fn batch_fn;  // NULL: one job at a time (work_fn)
	int batch;

	// A queue per class. The oldest job goes first, but a class never has more than class_max of the threads: a table
	// that hangs must not hold them all while other questions wait. (One thread: one FIFO.)
	struct acl_node* q_head[ACL_CLASSES];
	struct acl_node* q_tail[ACL_CLASSES];
	int cls_busy[ACL_CLASSES];
	int class_max;
	int busy, busy_max;
	unsigned long long q_seq;
	unsigned int q_len;
	unsigned int q_dropped;
	struct acl_node* done_head;
	struct acl_node* done_tail;
	unsigned int inflight;
	int wake_fd;            // [wakeup] eventfd the worker signals after queueing a finished job, -1 if none

	int q_shutdown;
	pthread_mutex_t mutex;
	pthread_cond_t  cond;
	struct acl_worker* w;
	int             threads; // started
};

/*==========================================
 * DB connection seam (real vs test)
 *------------------------------------------*/
#ifndef CHAR_ASYNC_LOAD_TEST

static void acl_thread_setup(void)    { mysql_thread_init(); }
static void acl_thread_teardown(void) { mysql_thread_end(); }

static int acl_connect(struct acl_worker* w)
{
	ACharLane* h = w->h;
	mysql_init(&w->mysql);
	if (!mysql_real_connect(&w->mysql, h->ip, h->user, h->pw, h->db, h->port, NULL, 0)) {
		ShowSQL("char_async_load[%s]: connect to %s:%d failed - %s\n", h->name, h->ip, h->port, mysql_error(&w->mysql));
		mysql_close(&w->mysql);
		return 0;
	}
	if (h->codepage[0] != '\0') {
		char buf[64];
		snprintf(buf, sizeof(buf), "SET NAMES %s", h->codepage);
		if (mysql_query(&w->mysql, buf))
			ShowSQL("char_async_load[%s]: %s failed - %s\n", h->name, buf, mysql_error(&w->mysql));
	}
	return 1;
}
static int  acl_ping(struct acl_worker* h)  { return mysql_ping(&h->mysql); } // 0 = alive
static void acl_close(struct acl_worker* h) { mysql_close(&h->mysql); }
static MYSQL* acl_conn(struct acl_worker* h){ return &h->mysql; }

#else /* CHAR_ASYNC_LOAD_TEST */

#define ShowSQL(...)     ((void)0)
#define ShowWarning(...) ((void)0)
#define ShowStatus(...)  ((void)0)
static unsigned acl_submitted = 0;
static void acl_thread_setup(void)    { }
static void acl_thread_teardown(void) { }
static int  acl_connect(struct acl_worker* h) { (void)h; return 1; }
static int  acl_ping(struct acl_worker* h)    { (void)h; return 0; }
static void acl_close(struct acl_worker* h)   { (void)h; }
static MYSQL* acl_conn(struct acl_worker* h)  { (void)h; return (MYSQL*)0; }

#endif

/*==========================================
 * Worker
 *------------------------------------------*/
// node: one job, or with batch_fn a list of them.
static void acl_process(struct acl_worker* w, struct acl_node* node)
{
	ACharLane* h = w->h;
	struct acl_node* last = node;
	if (!w->connected)
		w->connected = acl_connect(w);
	else if (acl_ping(w)) {
		acl_close(w);
		w->connected = acl_connect(w);
	}

	// Run the caller's work even if the connection is down: work_fn is expected
	// to detect a NULL/failed query via its own error path and mark ctx as
	// failed, so done_fn can fall back gracefully. A connection that could not be
	// (re)opened is passed as NULL: the handle is closed and must not be queried.
	if (h->batch_fn) {
		void* ctx[ACL_MAX_BATCH];
		int n = 1;
		ctx[0] = node->ctx;
		for (; last->next; last = last->next)
			ctx[n++] = last->next->ctx;
		h->batch_fn(w->connected ? acl_conn(w) : NULL, ctx, n);
	} else
		node->work_fn(w->connected ? acl_conn(w) : NULL, node->ctx);

	pthread_mutex_lock(&h->mutex);
	h->busy--;
	h->cls_busy[node->cls]--;
	last->next = NULL;
	if (h->done_tail) h->done_tail->next = node;
	else              h->done_head = node;
	h->done_tail = last;
	if (h->threads > 1) // a job of this class may go now; at the end, the others may stop
		pthread_cond_broadcast(&h->cond);
	pthread_mutex_unlock(&h->mutex);

	// [wakeup] After the job is queued, so the game loop that wakes on this always finds it.
	if (h->wake_fd >= 0) {
		uint64_t one = 1;
		ssize_t r = write(h->wake_fd, &one, sizeof(one));
		(void)r; // only fails when the counter is about to overflow: the fd is readable then anyway
	}
}

// The oldest job of a class that may have one more thread, taken off its queue; NULL if there is none. Under the mutex.
static struct acl_node* acl_take(ACharLane* h)
{
	struct acl_node* node;
	int c, best = -1;
	for (c = 0; c < ACL_CLASSES; c++)
		if (h->q_head[c] != NULL && h->cls_busy[c] < h->class_max && (best < 0 || h->q_head[c]->seq < h->q_head[best]->seq))
			best = c;
	if (best < 0)
		return NULL;
	node = h->q_head[best];
	h->q_head[best] = node->next;
	if (h->q_head[best] == NULL) h->q_tail[best] = NULL;
	h->q_len--;
	h->cls_busy[best]++;
	if (++h->busy > h->busy_max)
		h->busy_max = h->busy;
	node->next = NULL;
	if (h->batch_fn) { // and what waits behind it
		struct acl_node* last = node;
		int n;
		for (n = 1; n < h->batch && h->q_head[best] != NULL; n++) {
			last->next = h->q_head[best];
			last = last->next;
			h->q_head[best] = last->next;
			last->next = NULL;
			h->q_len--;
		}
		if (h->q_head[best] == NULL) h->q_tail[best] = NULL;
	}
	return node;
}

static void* acl_thread(void* arg)
{
	struct acl_worker* w = (struct acl_worker*)arg;
	ACharLane* h = w->h;
	acl_thread_setup();
	w->connected = acl_connect(w);

	for (;;) {
		struct acl_node* node;
		pthread_mutex_lock(&h->mutex);
		while ((node = acl_take(h)) == NULL && !(h->q_shutdown && h->q_len == 0))
			pthread_cond_wait(&h->cond, &h->mutex);
		pthread_mutex_unlock(&h->mutex);
		if (node == NULL)
			break;
		acl_process(w, node);
	}

	if (w->connected) acl_close(w);
	acl_thread_teardown();
	return NULL;
}

/*==========================================
 * Public API
 *------------------------------------------*/
static void acl_copy(char* dst, const char* src, size_t n)
{
	if (src == NULL) { dst[0] = '\0'; return; }
	strncpy(dst, src, n - 1);
	dst[n - 1] = '\0';
}

static ACharLane* acl_create_any(const char* name, const char* ip, const char* user,
                      const char* pw, const char* db, int port, const char* codepage,
                      acl_work_fn work_fn, acl_batch_fn batch_fn, int batch, acl_done_fn done_fn, int threads);

ACharLane* acl_create(const char* name, const char* ip, const char* user,
                      const char* pw, const char* db, int port, const char* codepage,
                      acl_work_fn work_fn, acl_done_fn done_fn)
{
	return acl_create_pool(name, ip, user, pw, db, port, codepage, work_fn, done_fn, 1);
}

ACharLane* acl_create_pool(const char* name, const char* ip, const char* user,
                      const char* pw, const char* db, int port, const char* codepage,
                      acl_work_fn work_fn, acl_done_fn done_fn, int threads)
{
	return acl_create_any(name, ip, user, pw, db, port, codepage, work_fn, NULL, 1, done_fn, threads);
}

ACharLane* acl_create_batch(const char* name, const char* ip, const char* user,
                      const char* pw, const char* db, int port, const char* codepage,
                      acl_batch_fn batch_fn, acl_done_fn done_fn, int batch)
{
	return acl_create_any(name, ip, user, pw, db, port, codepage, NULL, batch_fn, batch, done_fn, 1);
}

static ACharLane* acl_create_any(const char* name, const char* ip, const char* user,
                      const char* pw, const char* db, int port, const char* codepage,
                      acl_work_fn work_fn, acl_batch_fn batch_fn, int batch, acl_done_fn done_fn, int threads)
{
	ACharLane* h;
	int i;
	if ((work_fn == NULL && batch_fn == NULL) || done_fn == NULL)
		return NULL;
	if (threads < 1)
		threads = 1;
	if (threads > ACL_MAX_THREADS)
		threads = ACL_MAX_THREADS;
	h = (ACharLane*)calloc(1, sizeof(ACharLane));
	if (h == NULL)
		return NULL;
	h->w = (struct acl_worker*)calloc(threads, sizeof(struct acl_worker));
	if (h->w == NULL) {
		free(h);
		return NULL;
	}
	for (i = 0; i < threads; i++)
		h->w[i].h = h;
	h->class_max = (threads + 1) / 2;

	acl_copy(h->name, name ? name : "char_load", sizeof(h->name));
	acl_copy(h->ip, ip, sizeof(h->ip));
	acl_copy(h->user, user, sizeof(h->user));
	acl_copy(h->pw, pw, sizeof(h->pw));
	acl_copy(h->db, db, sizeof(h->db));
	acl_copy(h->codepage, codepage, sizeof(h->codepage));
	h->port = port;
	h->work_fn = work_fn;
	h->batch_fn = batch_fn;
	h->batch = batch < 1 ? 1 : batch > ACL_MAX_BATCH ? ACL_MAX_BATCH : batch;
	h->done_fn = done_fn;
	h->wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC); // -1: the caller polls acl_poll on a timer instead

	pthread_mutex_init(&h->mutex, NULL);
	pthread_cond_init(&h->cond, NULL);

#ifndef CHAR_ASYNC_LOAD_TEST
	pthread_mutex_lock(&h->mutex); // the threads read h->threads: they start working when it is right
	for (i = 0; i < threads; i++) {
		if (pthread_create(&h->w[i].tid, NULL, acl_thread, &h->w[i]) != 0) {
			ShowWarning("char_async_load[%s]: pthread_create failed.\n", h->name);
			break;
		}
		h->threads++;
	}
	h->class_max = (h->threads + 1) / 2;
	pthread_mutex_unlock(&h->mutex);
	if (h->threads == 0) {
		if (h->wake_fd >= 0) close(h->wake_fd);
		pthread_mutex_destroy(&h->mutex);
		pthread_cond_destroy(&h->cond);
		free(h->w);
		free(h);
		return NULL;
	}
	ShowStatus("char_async_load[%s]: %d worker%s started.\n", h->name, h->threads, h->threads == 1 ? "" : "s");
#endif
	return h;
}

int acl_submit(ACharLane* h, void* ctx)
{
	return h ? acl_submit_job(h, ctx, 0, h->work_fn, h->done_fn) : 0;
}

int acl_submit_job(ACharLane* h, void* ctx, int cls, acl_work_fn work_fn, acl_done_fn done_fn)
{
	struct acl_node* node;
	if (h == NULL || ctx == NULL || cls < 0 || cls >= ACL_CLASSES)
		return 0;
	node = (struct acl_node*)malloc(sizeof(struct acl_node));
	if (node == NULL)
		return 0;
	node->ctx = ctx;
	node->next = NULL;
	node->cls = cls;
	node->work_fn = work_fn;
	node->done_fn = done_fn;

	pthread_mutex_lock(&h->mutex);
	if (h->q_len >= ACL_MAX_QUEUE) {
		h->q_dropped++;
		pthread_mutex_unlock(&h->mutex);
		free(node);
		return 0;
	}
	node->seq = h->q_seq++;
	if (h->q_tail[cls]) h->q_tail[cls]->next = node;
	else                h->q_head[cls] = node;
	h->q_tail[cls] = node;
	h->q_len++;
	h->inflight++;
#ifdef CHAR_ASYNC_LOAD_TEST
	acl_submitted++;
#endif
	pthread_cond_signal(&h->cond);
	pthread_mutex_unlock(&h->mutex);
	return 1;
}

int acl_poll(ACharLane* h)
{
	struct acl_node* done;
	int dispatched = 0;
	if (h == NULL)
		return 0;

	pthread_mutex_lock(&h->mutex);
	done = h->done_head;
	h->done_head = h->done_tail = NULL;
	pthread_mutex_unlock(&h->mutex);

	while (done) {
		struct acl_node* next = done->next;
		done->done_fn(done->ctx); // game thread: frees ctx, touches game state, sends
		free(done);
		dispatched++;
		done = next;
	}
	if (dispatched) {
		pthread_mutex_lock(&h->mutex);
		h->inflight -= (unsigned int)dispatched;
		pthread_mutex_unlock(&h->mutex);
	}
	return dispatched;
}

int acl_wake_fd(ACharLane* h)
{
	return h ? h->wake_fd : -1;
}

void acl_wake_drain(ACharLane* h)
{
	uint64_t n;
	if (h == NULL || h->wake_fd < 0)
		return;
	while (read(h->wake_fd, &n, sizeof(n)) > 0)
		; // one read resets the counter; the next returns EAGAIN
}

unsigned int acl_pending(ACharLane* h)
{
	unsigned int n;
	if (h == NULL) return 0;
	pthread_mutex_lock(&h->mutex);
	n = h->inflight;
	pthread_mutex_unlock(&h->mutex);
	return n;
}

int acl_busy_max(ACharLane* h)
{
	int n;
	if (h == NULL) return 0;
	pthread_mutex_lock(&h->mutex);
	n = h->busy_max;
	h->busy_max = h->busy;
	pthread_mutex_unlock(&h->mutex);
	return n;
}

void acl_destroy(ACharLane* h)
{
	struct acl_node* n;
	int i;
	if (h == NULL) return;

	if (h->threads > 0) {
		pthread_mutex_lock(&h->mutex);
		h->q_shutdown = 1;
		pthread_cond_broadcast(&h->cond);
		pthread_mutex_unlock(&h->mutex);
		for (i = 0; i < h->threads; i++)
			pthread_join(h->w[i].tid, NULL);
	} else if (h->w[0].connected) {
		acl_close(&h->w[0]);
	}

	// Discard in-flight ctx WITHOUT done_fn: on shutdown the game state is going
	// away anyway. Note this leaks whatever done_fn would have freed, but only at
	// process exit, which is acceptable.
	for (i = 0; i < ACL_CLASSES; i++) {
		n = h->q_head[i];
		while (n) { struct acl_node* nx = n->next; free(n); n = nx; }
	}
	n = h->done_head;
	while (n) { struct acl_node* nx = n->next; free(n); n = nx; }

	if (h->wake_fd >= 0) // the caller has stopped watching it (socket_unwatch_fd) by now
		close(h->wake_fd);
	pthread_mutex_destroy(&h->mutex);
	pthread_cond_destroy(&h->cond);
	free(h->w);
	free(h);
}

#ifdef CHAR_ASYNC_LOAD_TEST
void acl_test_run_worker_once(ACharLane* h)
{
	struct acl_node* node;
	if (h == NULL) return;
	pthread_mutex_lock(&h->mutex);
	node = acl_take(h);
	pthread_mutex_unlock(&h->mutex);
	if (node) acl_process(&h->w[0], node);
}
unsigned acl_test_submitted(void) { return acl_submitted; }
#endif
