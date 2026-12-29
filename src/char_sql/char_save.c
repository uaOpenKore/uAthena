// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

// [csave] Character-server saves off the main loop. See char_save.h.

#include "../common/cbasetypes.h"
#include "../common/db.h"
#include "../common/mmo.h"
#include "../common/malloc.h"
#include "../common/showmsg.h"
#include "../common/socket.h"
#include "../common/strlib.h"
#include "../common/timer.h"
#include "char_async_load.h"
#include "inter.h"
#include "char_save.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CSAVE_WAIT_TIMEOUT_MS 60000	// a wait gives up after this (the DB is down): the job stays queued

int char_save_threads = 4;
int char_save_batch = 32;
#define CSAVE_MAX_LANES 16

struct csave_lane {
	ACharLane* acl;
	unsigned long conn_id;	// the connection that has been set up
	char buf[65535];
};
static struct csave_lane* lanes = NULL;
static int lanes_num = 0;
static struct dbt* pend_char = NULL;	// char_id -> jobs in flight
static struct dbt* pend_acc = NULL;	// account_id -> jobs in flight
static struct dbt* last_seq[CSAVE_KEY_LAST + 1];	// key -> seq of the newest job with that key
static unsigned int seq_counter = 0;
static int pend_total = 0;
static unsigned int m_submitted = 0, m_failed = 0, m_waits = 0;
static int m_max_ms = 0;
static unsigned int b_tx = 0, b_jobs = 0, b_broken = 0;	// [csave2] written by the lanes
static int b_most = 0;

/*==========================================
 * SQL helpers (any thread: they touch only c)
 *------------------------------------------*/
int csql_query_str(struct csql* c, const char* q, const char* file, int line)
{
	if (c->h == NULL) {
		if (c->err[0] == '\0')
			snprintf(c->err, sizeof(c->err), "no DB connection (at %s:%d)", file, line);
		return 1;
	}
	if (mysql_query(c->h, q) == 0)
		return 0;
	c->errnum = mysql_errno(c->h);
	if (c->capture) {
		if (c->err[0] == '\0')
			snprintf(c->err, sizeof(c->err), "%s (at %s:%d - %.300s)", mysql_error(c->h), file, line, q);
	} else {
		ShowSQL("DB error - %s\n", mysql_error(c->h));
		ShowDebug("at %s:%d - %s\n", file, line, q);
	}
	return 1;
}

int csql_query(struct csql* c, const char* file, int line)
{
	return csql_query_str(c, c->buf, file, line);
}

MYSQL_RES* csql_select(struct csql* c, const char* file, int line)
{
	MYSQL_RES* res;
	if (csql_query(c, file, line))
		return NULL;
	if ((res = mysql_store_result(c->h)) == NULL) {
		if (!c->capture)
			ShowSQL("DB error - %s\n", mysql_error(c->h));
		else if (c->err[0] == '\0')
			snprintf(c->err, sizeof(c->err), "%s (at %s:%d - %.300s)", mysql_error(c->h), file, line, c->buf);
	}
	return res;
}

int csql_insert_id(struct csql* c, const char* table, const char* id_column)
{
	unsigned long long id;
	if (CSQL_QUERY(c))
		return -1;
	id = mysql_insert_id(c->h);
	if (id > 0 && id <= INT_MAX)
		return (int)id;
	if (id > 0) {
		sprintf(c->buf, "DELETE FROM `%s` WHERE `%s`='%llu'", table, id_column, id);
		if (CSQL_QUERY(c))
			return -1;
	}
	return 0;
}

// The transaction is tied to the connection it began on (thread id): a connection re-opened in between (the
// game connection reconnects by itself) continues in autocommit mode, a partial save, so it counts as failed.
int csql_tx_begin(struct csql* c)
{
	unsigned long id = c->h ? mysql_thread_id(c->h) : 0;
	if (c->batch_tx)
		return c->batch_tx;
	if (csql_query_str(c, "START TRANSACTION", __FILE__, __LINE__))
		return 0;
	return id ? (int)(id & 0x7fffffff) : 0;
}

int csql_tx_end(struct csql* c, int tx, int ok)
{
	if (c->batch_tx) // committed or rolled back by csave_tx_run
		return ok && tx;
	if (ok && (!tx || c->h == NULL || (int)(mysql_thread_id(c->h) & 0x7fffffff) != tx)) {
		if (c->capture) {
			if (c->err[0] == '\0')
				snprintf(c->err, sizeof(c->err), "the DB connection was re-opened during the save");
		} else
			ShowSQL("csql_tx_end: the DB connection was re-opened during the save, so it counts as failed.\n");
		ok = 0;
	}
	if (ok && csql_query_str(c, "COMMIT", __FILE__, __LINE__) == 0)
		return 1;
	if (c->h)
		mysql_query(c->h, "ROLLBACK");
	return 0;
}

struct csql* csql_main(void)
{
	static struct csql m;
	m.h = &mysql_handle;
	m.buf = tmp_sql;
	m.capture = 0;
	m.err[0] = '\0';
	return &m;
}

/*==========================================
 * Bookkeeping (game thread)
 *------------------------------------------*/
static int pend_get(struct dbt* db, int key)
{
	return key ? (int)(intptr_t)idb_get(db, key) : 0;
}

static void pend_add(struct dbt* db, int key, int d)
{
	int n;
	if (!key)
		return;
	n = (int)(intptr_t)idb_get(db, key) + d;
	if (n > 0)
		idb_put(db, key, (void*)(intptr_t)n);
	else
		idb_remove(db, key);
}

int csave_pending_char(int char_id)       { return pend_char ? pend_get(pend_char, char_id) : 0; }
int csave_pending_account(int account_id) { return pend_acc ? pend_get(pend_acc, account_id) : 0; }
int csave_pending_all(void)               { return pend_total; }

static void csave_finish(struct csave_job* j)
{
	int latest = 1;
	int ms = (int)DIFF_TICK(gettick_nocache(), (t_tick)j->t_submit);
	pend_add(pend_char, j->char_id, -1);
	pend_add(pend_acc, j->account_id, -1);
	pend_total--;
	if (j->key_kind > 0 && j->key_kind <= CSAVE_KEY_LAST && last_seq[j->key_kind]) {
		unsigned int last = (unsigned int)(uintptr_t)idb_get(last_seq[j->key_kind], j->key);
		latest = (last == j->seq);
		if (latest)
			idb_remove(last_seq[j->key_kind], j->key);
	}
	j->total_ms = ms;
	if (ms > m_max_ms)
		m_max_ms = ms;
	if (!j->ok)
		m_failed++;
	j->done(j, latest);
}

/*==========================================
 * Lane
 *------------------------------------------*/
// A job that touches rows of other accounts (csave_job.barrier) is put on every lane: the last lane to reach it runs it,
// the others wait there. They all meet the barriers in the same order, the game thread queues them.
struct csave_barrier;
struct csave_stop {
	struct csave_job job;	// first; work == csave_stop_work marks it
	struct csave_barrier* b;
};
struct csave_barrier {
	pthread_mutex_t mutex;
	pthread_cond_t cond;
	int lanes, arrived, finished;
	int left;		// GAME thread: stops not back yet
	struct csave_job* j;
	struct csave_stop stop[1];	// one per lane
};

static int csave_stop_work(struct csql* c, struct csave_job* job) { return 0; }

/// One job in a transaction of its own (work() opens it).
static void csave_run_one(struct csql* c, struct csave_job* j)
{
	int i;
	for (i = 0; i < 3; i++) {
		c->err[0] = '\0';
		c->errnum = 0;
		j->ok = (c->h != NULL && j->work(c, j) == 0);
		if (j->ok || (c->errnum != 1213 && c->errnum != 1205)) // deadlock, lock wait: the other one is through by now
			break;
	}
	if (j->ok && j->stored)
		j->stored(j);
	if (!j->ok)
		safestrncpy(j->err, c->err[0] ? c->err : "no DB connection", sizeof(j->err));
}

/// n jobs in one transaction. If anything fails, nothing is stored and each is run by itself.
static void csave_run_batch(struct csql* c, struct csave_job** j, int n)
{
	int i, ok;

	if (n == 1 || c->h == NULL) {
		for (i = 0; i < n; i++)
			csave_run_one(c, j[i]);
		return;
	}
	c->err[0] = '\0';
	c->batch_tx = csql_tx_begin(c);
	ok = c->batch_tx != 0;
	for (i = 0; ok && i < n; i++)
		ok = j[i]->work(c, j[i]) == 0;
	i = c->batch_tx;
	c->batch_tx = 0;
	if (csql_tx_end(c, i, ok)) {
		for (i = 0; i < n; i++) {
			j[i]->ok = 1;
			if (j[i]->stored)
				j[i]->stored(j[i]);
		}
		return;
	}
	__atomic_fetch_add(&b_broken, 1, __ATOMIC_RELAXED);
	for (i = 0; i < n; i++)
		csave_run_one(c, j[i]);
}

/// May j be written together with the n jobs before it? Not a second one that builds on the stored() of the first.
static int csave_fits(struct csave_job** jobs, int n, const struct csave_job* j)
{
	int i;
	if (j->stored)
		for (i = 0; i < n; i++)
			if (jobs[i]->stored && jobs[i]->char_id == j->char_id)
				return 0;
	return 1;
}

static void csave_barrier_wait(struct csql* c, struct csave_barrier* b)
{
	pthread_mutex_lock(&b->mutex);
	if (++b->arrived == b->lanes) {
		csave_run_one(c, b->j); // the others sleep
		b->finished = 1;
		pthread_cond_broadcast(&b->cond);
	} else
		while (!b->finished)
			pthread_cond_wait(&b->cond, &b->mutex);
	pthread_mutex_unlock(&b->mutex);
}

/// The rows of two accounts are neighbours in the index: with the gap locks of REPEATABLE READ, two lanes that delete and
/// insert there would lock each other out. READ COMMITTED has none; a statement-based binary log does not allow it.
static void csave_conn_setup(struct csql* c)
{
	MYSQL_RES* res;
	MYSQL_ROW row;
	int rc = 0;
	if (csql_query_str(c, "SELECT @@log_bin AND @@binlog_format='STATEMENT'", __FILE__, __LINE__) == 0 && (res = mysql_store_result(c->h)) != NULL) {
		if ((row = mysql_fetch_row(res)) != NULL && row[0] && atoi(row[0]) == 0)
			rc = 1;
		mysql_free_result(res);
	}
	if (rc)
		csql_query_str(c, "SET SESSION TRANSACTION ISOLATION LEVEL READ COMMITTED", __FILE__, __LINE__);
}

/// WORKER: what a lane found queued.
static void csave_lane_batch(struct csave_lane* l, MYSQL* conn, struct csave_job** jobs, int n)
{
	struct csql c = { 0 };
	int from = 0, i, most;

	c.h = conn;
	c.buf = l->buf;
	c.capture = 1;
	if (conn != NULL && lanes_num > 1 && l->conn_id != mysql_thread_id(conn)) {
		csave_conn_setup(&c);
		l->conn_id = mysql_thread_id(conn);
	}
	for (i = 0; i <= n; i++) {
		int stop = i < n && jobs[i]->work == csave_stop_work;
		if (i < n && !stop && csave_fits(jobs + from, i - from, jobs[i]))
			continue;
		if (i > from) {
			csave_run_batch(&c, jobs + from, i - from);
			__atomic_fetch_add(&b_tx, 1, __ATOMIC_RELAXED);
			__atomic_fetch_add(&b_jobs, i - from, __ATOMIC_RELAXED);
			most = __atomic_load_n(&b_most, __ATOMIC_RELAXED);
			while (i - from > most && !__atomic_compare_exchange_n(&b_most, &most, i - from, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
				;
		}
		from = i;
		if (stop) {
			csave_barrier_wait(&c, ((struct csave_stop*)jobs[i])->b);
			jobs[i]->ok = 1;
			from = i + 1;
		}
	}
}

// Each lane has one thread, which knows its lane by this.
static __thread struct csave_lane* my_lane = NULL;
static int lanes_taken = 0;
static struct csave_lane* csave_my_lane(void)
{
	if (my_lane == NULL) // any free buffer will do: what counts is that nobody else has it
		my_lane = &lanes[__atomic_fetch_add(&lanes_taken, 1, __ATOMIC_RELAXED)];
	return my_lane;
}

static void csave_lane_work(MYSQL* conn, void** ctx, int n)
{
	csave_lane_batch(csave_my_lane(), conn, (struct csave_job**)ctx, n);
}

static void csave_lane_done(void* ctx)
{
	struct csave_job* j = (struct csave_job*)ctx;
	if (j->work == csave_stop_work) {
		struct csave_barrier* b = ((struct csave_stop*)j)->b;
		if (--b->left > 0)
			return;
		j = b->j;
		pthread_mutex_destroy(&b->mutex);
		pthread_cond_destroy(&b->cond);
		aFree(b);
	}
	csave_finish(j);
}

static int csave_poll_lanes(void)
{
	int i, n = 0;
	for (i = 0; i < lanes_num; i++)
		n += acl_poll(lanes[i].acl);
	return n;
}

static int csave_lane_wake(int fd)
{
	int i;
	for (i = 0; i < lanes_num; i++)
		if (acl_wake_fd(lanes[i].acl) == fd) {
			acl_wake_drain(lanes[i].acl);
			acl_poll(lanes[i].acl);
		}
	return 0;
}

/// The lane of a job: always the same one for the same key, and for everything of an account that has an order.
static int csave_lane_of(const struct csave_job* j)
{
	int by = j->key;
	switch (j->key_kind) {
	case 0: case CSAVE_KEY_CHAR: case CSAVE_KEY_CHARREG: case CSAVE_KEY_ACCREG: case CSAVE_KEY_STORAGE:
		by = j->account_id;
		break;
	case CSAVE_KEY_PARTY: // a member: char.party_id, which the saves of the character write too
		if (j->account_id)
			by = j->account_id;
		break;
	}
	return (int)((unsigned int)by % lanes_num);
}

static int csave_submit_barrier(struct csave_job* j)
{
	struct csave_barrier* b;
	int i;
	for (i = 0; i < lanes_num; i++)
		if (acl_pending(lanes[i].acl) >= ACL_MAX_QUEUE - 1) // it has to get into all of them or none
			return 0;
	b = (struct csave_barrier*)aCalloc(1, sizeof(struct csave_barrier) + sizeof(struct csave_stop) * lanes_num);
	pthread_mutex_init(&b->mutex, NULL);
	pthread_cond_init(&b->cond, NULL);
	b->lanes = b->left = lanes_num;
	b->j = j;
	for (i = 0; i < lanes_num; i++) {
		b->stop[i].b = b;
		b->stop[i].job.work = csave_stop_work;
		while (!acl_submit(lanes[i].acl, &b->stop[i])) // out of memory: the lanes before this one wait for it already
			usleep(1000);
	}
	return 1;
}

static int csave_poll_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	csave_poll_lanes();
	return 0;
}

// Run a job right here on the game thread (no lane, or its queue is full and has been drained first).
static void csave_run_here(struct csave_job* j)
{
	struct csql* m = csql_main();
	struct csql c = *m;
	c.capture = 1;
	csave_run_one(&c, j);
	csave_finish(j);
}

static void csave_dbs(void)
{
	int k;
	if (pend_char)
		return;
	pend_char = db_alloc(__FILE__, __LINE__, DB_INT, DB_OPT_BASE, sizeof(int));
	pend_acc = db_alloc(__FILE__, __LINE__, DB_INT, DB_OPT_BASE, sizeof(int));
	for (k = 1; k <= CSAVE_KEY_LAST; k++)
		last_seq[k] = db_alloc(__FILE__, __LINE__, DB_INT, DB_OPT_BASE, sizeof(int));
}

void csave_submit(struct csave_job* j)
{
	csave_dbs();
	j->seq = ++seq_counter;
	j->ok = 0;
	j->err[0] = '\0';
	j->t_submit = (long long)gettick_nocache();
	pend_add(pend_char, j->char_id, 1);
	pend_add(pend_acc, j->account_id, 1);
	pend_total++;
	m_submitted++;
	if (j->key_kind > 0 && j->key_kind <= CSAVE_KEY_LAST && last_seq[j->key_kind])
		idb_put(last_seq[j->key_kind], j->key, (void*)(uintptr_t)j->seq);
	if (lanes_num > 1 && j->barrier ? csave_submit_barrier(j) : lanes_num > 0 && acl_submit(lanes[csave_lane_of(j)].acl, j))
		return;
	if (lanes_num > 0) { // queue full (65536 jobs): let it drain, then keep the order by running this one here
		ShowWarning("csave: the save queue is full, waiting for it.\n");
		pend_total--; // this job is not in the lane: do not wait for it
		csave_wait_all();
		pend_total++;
	}
	csave_run_here(j);
}

typedef int (*csave_cond)(int, int);
static int csave_wait(csave_cond cond, int a, int key, const char* what)
{
	t_tick t0;
	if (lanes_num == 0 || cond(a, key) <= 0)
		return 1;
	m_waits++;
	t0 = gettick_nocache();
	for (;;) {
		csave_poll_lanes();
		if (cond(a, key) <= 0)
			break;
		if (DIFF_TICK(gettick_nocache(), t0) > CSAVE_WAIT_TIMEOUT_MS) {
			ShowWarning("csave: gave up waiting for the saves of %s %d after %d s (%d queued in all).\n",
				what, key, CSAVE_WAIT_TIMEOUT_MS / 1000, pend_total);
			return 0;
		}
		usleep(1000);
	}
	{
		int ms = (int)DIFF_TICK(gettick_nocache(), t0);
		if (ms >= 100)
			ShowInfo("csave: waited %d ms for the queued saves of %s %d.\n", ms, what, key);
	}
	return 1;
}

static int cond_char(int a, int key) { return csave_pending_char(key); }
static int cond_acc(int a, int key)  { return csave_pending_account(key); }
static int cond_all(int a, int key)  { return pend_total; }
static int cond_key(int kind, int key) { return csave_pending_key(kind, key); }

int csave_pending_key(int kind, int key)
{
	if (kind <= 0 || kind > CSAVE_KEY_LAST || last_seq[kind] == NULL)
		return 0;
	return idb_get(last_seq[kind], key) != NULL;
}

int csave_wait_char(int char_id)       { return csave_wait(cond_char, 0, char_id, "char"); }
int csave_wait_account(int account_id) { return csave_wait(cond_acc, 0, account_id, "account"); }
int csave_wait_all(void)               { return csave_wait(cond_all, 0, 0, "all"); }
int csave_wait_key(int kind, int key)  { return csave_wait(cond_key, kind, key, "key"); }

void csave_metrics(unsigned int* submitted, unsigned int* failed, unsigned int* waits, int* max_ms, int* queued)
{
	*submitted = m_submitted; *failed = m_failed; *waits = m_waits; *max_ms = m_max_ms; *queued = pend_total;
	m_submitted = m_failed = m_waits = 0;
	m_max_ms = 0;
}

void csave_init(const char* ip, const char* user, const char* pw, const char* db, int port, const char* codepage)
{
	int i, poll = 0;
	csave_dbs();
	char_save_threads = cap_value(char_save_threads, 1, CSAVE_MAX_LANES);
	char_save_batch = cap_value(char_save_batch, 1, ACL_MAX_BATCH);
	lanes = (struct csave_lane*)aCalloc(char_save_threads, sizeof(struct csave_lane));
	for (i = 0; i < char_save_threads; i++) {
		lanes[i].acl = acl_create_batch("char_save", ip, user, pw, db, port, codepage, csave_lane_work, csave_lane_done, char_save_batch);
		if (lanes[i].acl == NULL)
			break;
	}
	lanes_num = i; // before the first job: the lanes read it
	if (lanes_num == 0) {
		aFree(lanes);
		lanes = NULL;
		ShowWarning("csave: the save lane is unavailable - saves run on the main loop.\n");
		return;
	}
	add_timer_func_list(csave_poll_timer, "csave_poll_timer");
	for (i = 0; i < lanes_num; i++)
		if (socket_watch_fd(acl_wake_fd(lanes[i].acl), csave_lane_wake) != 0)
			poll = 1;
	if (poll)
		add_timer_interval(gettick() + 20, csave_poll_timer, 0, 0, 20);
	ShowStatus("csave: character, variable, pet, storage and party saves run on %d threads, up to %d in a transaction.\n", lanes_num, char_save_batch);
}

void csave_batch_metrics(unsigned int* transactions, unsigned int* jobs, int* most, unsigned int* broken)
{
	*transactions = __atomic_exchange_n(&b_tx, 0, __ATOMIC_RELAXED);
	*jobs = __atomic_exchange_n(&b_jobs, 0, __ATOMIC_RELAXED);
	*most = __atomic_exchange_n(&b_most, 0, __ATOMIC_RELAXED);
	*broken = __atomic_exchange_n(&b_broken, 0, __ATOMIC_RELAXED);
}

void csave_final(void)
{
	int k, i;
	if (lanes_num > 0) {
		if (pend_total > 0) // char_pending_final has normally written everything already
			ShowWarning("csave: %d saves still queued at the lane stop, writing them...\n", pend_total);
		csave_wait_all();
		for (i = 0; i < lanes_num; i++) {
			socket_unwatch_fd(acl_wake_fd(lanes[i].acl));
			acl_destroy(lanes[i].acl);
		}
		lanes_num = 0;
		aFree(lanes);
		lanes = NULL;
	}
	if (pend_char) { pend_char->destroy(pend_char, NULL); pend_char = NULL; }
	if (pend_acc) { pend_acc->destroy(pend_acc, NULL); pend_acc = NULL; }
	for (k = 1; k <= CSAVE_KEY_LAST; k++)
		if (last_seq[k]) { last_seq[k]->destroy(last_seq[k], NULL); last_seq[k] = NULL; }
}
