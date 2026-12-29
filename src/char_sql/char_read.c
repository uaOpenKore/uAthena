// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

// [cread] Character-server reads off the main loop. See char_read.h.

#include "../common/cbasetypes.h"
#include "../common/db.h"
#include "../common/malloc.h"
#include "../common/showmsg.h"
#include "../common/socket.h"
#include "../common/strlib.h"
#include "../common/timer.h"
#include "char_async_load.h"
#include "char_read.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define CREAD_RETRY_MS  1000	// a read that failed is repeated after this long
#define CREAD_SLOW_MS   5000	// warn about a read that takes longer
#define CREAD_METRIC_MS 60000

int char_read_thread = 1;
int char_read_threads = 4;

struct cread_waiter { int fd, a, b; cread_then_fn then; void* arg; };

struct cread_job {
	int kind, key;
	void* data;		// written by the worker while the job is at the lane, then read by the game thread
	int ok;			// likewise
	char err[512];
	int stale;		// the rows were changed after the read was ordered
	int at_lane;		// the worker has it: data, ok and err are not to be touched
	int tries;
	int warned;
	t_tick t_start;
	struct cread_waiter* w;
	int w_num, w_max;
};

static struct cread_kind {
	struct cread_def d;
	struct dbt* jobs;	// key -> struct cread_job
} kinds[CREAD_LAST + 1];

static ACharLane* lane = NULL;
static unsigned int m_req, m_mem, m_joined, m_read, m_reread, m_failed;
static unsigned int m_sum_ms, m_max_ms;

/*==========================================
 * Worker thread
 *------------------------------------------*/
static void cread_lane_work(MYSQL* conn, void* ctx)
{
	struct cread_job* j = (struct cread_job*)ctx;
	static __thread char worker_buf[65535]; // each thread has its own
	struct csql c = { 0 };
	c.h = conn;
	c.buf = worker_buf;
	c.capture = 1;
	c.err[0] = '\0';
	j->ok = (conn != NULL && kinds[j->kind].d.work(&c, j->kind, j->key, j->data) == 0);
	if (!j->ok)
		safestrncpy(j->err, c.err[0] ? c.err : "no DB connection", sizeof(j->err));
}

/*==========================================
 * Game thread
 *------------------------------------------*/
static void cread_free(struct cread_job* j)
{
	int i;
	for (i = 0; i < j->w_num; i++)
		if (j->w[i].then)
			j->w[i].then(j->key, -1, j->w[i].arg);
	aFree(j->data);
	if (j->w)
		aFree(j->w);
	aFree(j);
}

static void cread_answer(struct cread_job* j, const void* data)
{
	int i, n = j->w_num;
	struct cread_waiter* w = j->w;
	// first: a reply may save the key (the status changes are cleared), which comes here again, or ask for it
	j->w = NULL;
	j->w_num = j->w_max = 0;
	for (i = 0; i < n; i++)
		if (w[i].then)
			w[i].then(j->key, 1, w[i].arg);
		else if (w[i].fd == CREAD_NO_FD || session_isActive(w[i].fd))
			kinds[j->kind].d.reply(w[i].fd, w[i].a, w[i].b, j->kind, data);
	if (w)
		aFree(w);
}

static int cread_retry_timer(int tid, t_tick tick, intptr_t id, intptr_t data);

static void cread_lane_done(void* ctx);

static void cread_order(struct cread_job* j)
{
	memset(j->data, 0, kinds[j->kind].d.size);
	j->ok = 0;
	j->err[0] = '\0';
	j->stale = 0;
	j->at_lane = 1;
	m_read++;
	if (!acl_submit_job(lane, j, j->kind, cread_lane_work, cread_lane_done)) { // 65536 reads are queued
		j->at_lane = 0;
		add_timer(gettick() + CREAD_RETRY_MS, cread_retry_timer, j->key, j->kind);
	}
}

static void cread_drop(struct cread_job* j)
{
	idb_remove(kinds[j->kind].jobs, j->key);
	cread_free(j);
}

static void cread_lane_done(void* ctx)
{
	struct cread_job* j = (struct cread_job*)ctx;
	struct cread_kind* k = &kinds[j->kind];
	const void* newest;
	int i;

	j->at_lane = 0;
	if (j->w_num == 0) { // answered by a save meanwhile, or the map-server is gone
		cread_drop(j);
		return;
	}
	if ((newest = k->d.newest(j->kind, j->key)) != NULL) {
		idb_remove(k->jobs, j->key); // first: who asks for it again while it is answered starts a new read
		cread_answer(j, newest);
		cread_free(j);
		return;
	}
	if (j->stale) { // changed while it was read, and the change is in the DB by now
		m_reread++;
		cread_order(j);
		return;
	}
	if (!j->ok) {
		m_failed++;
		if (++j->tries < k->d.tries) {
			if (j->tries == 1)
				ShowError("char_read: reading the %s of %d failed, trying again: %s\n", k->d.name, j->key, j->err);
			add_timer(gettick() + CREAD_RETRY_MS, cread_retry_timer, j->key, j->kind);
			return;
		}
		ShowError("char_read: reading the %s of %d failed %d times, no answer: %s\n", k->d.name, j->key, j->tries, j->err);
		idb_remove(k->jobs, j->key); // (as above)
		for (i = 0; i < j->w_num; i++)
			if (j->w[i].then)
				j->w[i].then(j->key, 0, j->w[i].arg);
			else if (k->d.failed && (j->w[i].fd == CREAD_NO_FD || session_isActive(j->w[i].fd)))
				k->d.failed(j->w[i].fd, j->w[i].a, j->w[i].b, j->kind, j->key);
		j->w_num = 0;
		cread_free(j);
		return;
	}
	{
		unsigned int ms = (unsigned int)DIFF_TICK(gettick_nocache(), j->t_start);
		m_sum_ms += ms;
		if (ms > m_max_ms)
			m_max_ms = ms;
		if (j->warned || j->tries)
			ShowInfo("char_read: the %s of %d came after %u ms.\n", k->d.name, j->key, ms);
	}
	if (k->d.loaded)
		k->d.loaded(j->kind, j->key, j->data);
	idb_remove(k->jobs, j->key); // (as above)
	cread_answer(j, j->data);
	cread_free(j);
}

static int cread_retry_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	struct cread_job* j;
	if (lane == NULL || (j = (struct cread_job*)idb_get(kinds[data].jobs, (int)id)) == NULL || j->at_lane)
		return 0;
	if (j->w_num == 0)
		cread_drop(j);
	else
		cread_order(j);
	return 0;
}

static int cread_ask(int kind, int key, const struct cread_waiter* who)
{
	struct cread_kind* k = &kinds[kind];
	struct cread_job* j;
	const void* newest;
	int i;

	if (lane == NULL || k->d.work == NULL)
		return 0;
	m_req++;
	if ((newest = k->d.newest(kind, key)) != NULL) {
		m_mem++;
		if (who->then)
			who->then(key, 1, who->arg);
		else
			k->d.reply(who->fd, who->a, who->b, kind, newest);
		return 1;
	}
	j = (struct cread_job*)idb_get(k->jobs, key);
	if (j != NULL) {
		m_joined++;
		for (i = 0; !who->then && i < j->w_num; i++)
			if (!j->w[i].then && j->w[i].fd == who->fd && j->w[i].a == who->a && j->w[i].b == who->b)
				return 1; // the same question again: one answer
	} else {
		CREATE(j, struct cread_job, 1);
		j->kind = kind;
		j->key = key;
		j->data = aCalloc(1, k->d.size);
		j->t_start = gettick_nocache();
		idb_put(k->jobs, key, j);
		cread_order(j);
	}
	if (j->w_num == j->w_max) {
		j->w_max += 2;
		RECREATE(j->w, struct cread_waiter, j->w_max);
	}
	j->w[j->w_num++] = *who;
	return 1;
}

int cread_request(int kind, int key, int fd, int a, int b)
{
	struct cread_waiter w = { fd, a, b, NULL, NULL };
	return cread_ask(kind, key, &w);
}

int cread_known(int kind)
{
	return kinds[kind].d.work != NULL;
}

void cread_then(int kind, int key, cread_then_fn fn, void* arg)
{
	struct cread_def* d = &kinds[kind].d;
	struct cread_waiter w = { CREAD_NO_FD, 0, 0, fn, arg };
	int ok = 1;
	if (cread_ask(kind, key, &w))
		return;
	if (d->newest(kind, key) == NULL) {
		void* data = aCalloc(1, d->size);
		ok = d->work(csql_main(), kind, key, data) == 0;
		if (ok && d->loaded)
			d->loaded(kind, key, data);
		aFree(data);
	}
	fn(key, ok, arg);
}

void cread_task(int cls, void* ctx, void (*work)(MYSQL* conn, void* ctx), void (*done)(void* ctx))
{
	if (lane != NULL && acl_submit_job(lane, ctx, cls, work, done))
		return;
	work(csql_main()->h, ctx);
	done(ctx);
}

struct cread_probe { int* busy; int any; void (*fn)(void); char q[1]; };

static void cread_probe_work(MYSQL* conn, void* ctx)
{
	struct cread_probe* p = (struct cread_probe*)ctx;
	MYSQL_RES* res;
	if (conn == NULL || mysql_query(conn, p->q) || (res = mysql_store_result(conn)) == NULL)
		return; // the next call asks again
	p->any = mysql_num_rows(res) > 0;
	mysql_free_result(res);
}

static void cread_probe_done(void* ctx)
{
	struct cread_probe* p = (struct cread_probe*)ctx;
	*p->busy = 0;
	if (p->any)
		p->fn();
	aFree(p);
}

void cread_if_any(int* busy, const char* q, void (*fn)(void))
{
	struct cread_probe* p;
	if (*busy)
		return;
	*busy = 1;
	p = (struct cread_probe*)aCalloc(1, sizeof(struct cread_probe) + strlen(q));
	p->busy = busy;
	p->fn = fn;
	strcpy(p->q, q);
	cread_task(CREAD_TASK_LOOKUP, p, cread_probe_work, cread_probe_done);
}

unsigned int cread_conn(int fd)
{
	return session_isActive(fd) ? session[fd]->conn_serial : 0;
}

int cread_conn_alive(int fd, unsigned int conn)
{
	return conn != 0 && cread_conn(fd) == conn;
}

void cread_load(int kind, int key, int fd, int a, int b)
{
	struct cread_def* d = &kinds[kind].d;
	const void* newest;
	void* data;
	if (cread_request(kind, key, fd, a, b))
		return;
	if ((newest = d->newest(kind, key)) != NULL) {
		d->reply(fd, a, b, kind, newest);
		return;
	}
	data = aCalloc(1, d->size);
	if (d->work(csql_main(), kind, key, data) == 0) {
		if (d->loaded)
			d->loaded(kind, key, data);
		d->reply(fd, a, b, kind, data);
	} else if (d->failed)
		d->failed(fd, a, b, kind, key);
	aFree(data);
}

static void cread_touch_job(struct cread_job* j)
{
	const void* newest = kinds[j->kind].d.newest(j->kind, j->key);
	j->stale = 1;
	if (newest != NULL)
		cread_answer(j, newest); // the job itself goes when it comes back from the lane (or its timer runs)
}

void cread_touch(int kind, int key)
{
	struct cread_job* j;
	if (lane != NULL && (j = (struct cread_job*)idb_get(kinds[kind].jobs, key)) != NULL)
		cread_touch_job(j);
}

static int cread_touch_sub(DBKey key, void* data, va_list ap)
{
	cread_touch_job((struct cread_job*)data);
	return 0;
}

void cread_touch_all(void)
{
	int k;
	if (lane == NULL)
		return;
	for (k = 1; k <= CREAD_LAST; k++)
		kinds[k].jobs->foreach(kinds[k].jobs, cread_touch_sub);
}

static int cread_fd_closed_sub(DBKey key, void* data, va_list ap)
{
	struct cread_job* j = (struct cread_job*)data;
	int fd = va_arg(ap, int), i, n = 0;
	for (i = 0; i < j->w_num; i++)
		if (j->w[i].fd != fd)
			j->w[n++] = j->w[i];
	j->w_num = n;
	return 0;
}

void cread_fd_closed(int fd)
{
	int k;
	if (lane == NULL)
		return;
	for (k = 1; k <= CREAD_LAST; k++)
		kinds[k].jobs->foreach(kinds[k].jobs, cread_fd_closed_sub, fd);
}

static int cread_slow_sub(DBKey key, void* data, va_list ap)
{
	struct cread_job* j = (struct cread_job*)data;
	if (!j->warned && j->w_num > 0 && DIFF_TICK(gettick(), j->t_start) >= CREAD_SLOW_MS) {
		j->warned = 1;
		ShowWarning("char_read: the %s of %d is not here after %d ms (the DB is slow or does not answer).\n",
			kinds[j->kind].d.name, j->key, DIFF_TICK32(gettick(), j->t_start));
	}
	return 0;
}

static int cread_slow_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	int k;
	for (k = 1; lane != NULL && k <= CREAD_LAST; k++)
		kinds[k].jobs->foreach(kinds[k].jobs, cread_slow_sub);
	return 0;
}

// [READMETRIC] asked = answered from an unsaved copy (memory) + waited for a running read (joined) + new reads;
// read counts the DB reads, with the repeated ones: reread (the rows changed meanwhile), failed.
static void cread_metric(void)
{
	unsigned int done = m_req - m_mem - m_joined;
	if (metrics_log && m_req > 0)
		ShowInfo("[READMETRIC] asked=%u memory=%u joined=%u read=%u reread=%u failed=%u avg_ms=%u max_ms=%u queued=%u parallel=%d/%d\n",
			m_req, m_mem, m_joined, m_read, m_reread, m_failed, done ? m_sum_ms / done : 0, m_max_ms, acl_pending(lane), acl_busy_max(lane), char_read_threads);
	m_req = m_mem = m_joined = m_read = m_reread = m_failed = m_sum_ms = m_max_ms = 0;
}

static int cread_metric_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	if (lane != NULL)
		cread_metric();
	return 0;
}

static int cread_lane_wake(int fd)
{
	acl_wake_drain(lane);
	acl_poll(lane);
	return 0;
}

static int cread_poll_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	if (lane != NULL)
		acl_poll(lane);
	return 0;
}

struct ACharLane* cread_pool(void)
{
	return lane;
}

void cread_register(int kind, const struct cread_def* def)
{
	kinds[kind].d = *def;
}

void cread_init(const char* ip, const char* user, const char* pw, const char* db, int port, const char* codepage)
{
	int k;
	if (!char_read_thread) {
		ShowStatus("char_read: off (char_read_thread: 0), the reads run on the main loop.\n");
		return;
	}
	for (k = 1; k <= CREAD_LAST; k++)
		kinds[k].jobs = db_alloc(__FILE__, __LINE__, DB_INT, DB_OPT_BASE, sizeof(int));
	char_read_threads = max(1, min(char_read_threads, ACL_MAX_THREADS));
	lane = acl_create_pool("char_read", ip, user, pw, db, port, codepage, cread_lane_work, cread_lane_done, char_read_threads);
	if (lane == NULL) {
		ShowWarning("char_read: the read thread is unavailable - the reads run on the main loop.\n");
		for (k = 1; k <= CREAD_LAST; k++) {
			kinds[k].jobs->destroy(kinds[k].jobs, NULL);
			kinds[k].jobs = NULL;
		}
		return;
	}
	add_timer_func_list(cread_retry_timer, "cread_retry_timer");
	add_timer_func_list(cread_slow_timer, "cread_slow_timer");
	add_timer_func_list(cread_metric_timer, "cread_metric_timer");
	add_timer_func_list(cread_poll_timer, "cread_poll_timer");
	add_timer_interval(gettick() + CREAD_SLOW_MS, cread_slow_timer, 0, 0, CREAD_SLOW_MS);
	add_timer_interval(gettick() + CREAD_METRIC_MS, cread_metric_timer, 0, 0, CREAD_METRIC_MS);
	if (socket_watch_fd(acl_wake_fd(lane), cread_lane_wake) != 0)
		add_timer_interval(gettick() + 20, cread_poll_timer, 0, 0, 20);
	ShowStatus("char_read: what the map-servers and the logins ask for is read by %d threads.\n", char_read_threads);
}

static int cread_final_sub(DBKey key, void* data, va_list ap)
{
	cread_free((struct cread_job*)data);
	return 0;
}

// Before the stop: what was asked for is read and answered, with the saves that come from it and what they ask for.
void cread_drain(void)
{
	t_tick t0 = gettick_nocache();
	while (lane != NULL && (acl_pending(lane) > 0 || csave_pending_all() > 0)) {
		if (DIFF_TICK(gettick_nocache(), t0) > 30000) {
			ShowWarning("char_read: %d questions to the DB are not answered after 30 s, stopping without them.\n", acl_pending(lane));
			return;
		}
		csave_wait_all();
		acl_poll(lane);
		usleep(1000);
	}
}

void cread_final(void)
{
	int k;
	if (lane == NULL)
		return;
	cread_metric();
	socket_unwatch_fd(acl_wake_fd(lane));
	acl_destroy(lane); // waits for the reads that run; the jobs are freed below
	lane = NULL;
	for (k = 1; k <= CREAD_LAST; k++) {
		kinds[k].jobs->foreach(kinds[k].jobs, cread_final_sub);
		kinds[k].jobs->destroy(kinds[k].jobs, NULL);
		kinds[k].jobs = NULL;
	}
}
