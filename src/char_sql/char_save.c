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

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define CSAVE_WAIT_TIMEOUT_MS 60000	// a wait gives up after this (the DB is down): the job stays queued

static ACharLane* lane = NULL;
static struct dbt* pend_char = NULL;	// char_id -> jobs in flight
static struct dbt* pend_acc = NULL;	// account_id -> jobs in flight
static struct dbt* last_seq[CSAVE_KEY_LAST + 1];	// key -> seq of the newest job with that key
static unsigned int seq_counter = 0;
static int pend_total = 0;
static unsigned int m_submitted = 0, m_failed = 0, m_waits = 0;
static int m_max_ms = 0;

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

// The transaction is tied to the connection it began on (thread id): a connection re-opened in between (the
// game connection reconnects by itself) continues in autocommit mode, a partial save, so it counts as failed.
int csql_tx_begin(struct csql* c)
{
	unsigned long id = c->h ? mysql_thread_id(c->h) : 0;
	if (csql_query_str(c, "START TRANSACTION", __FILE__, __LINE__))
		return 0;
	return id ? (int)(id & 0x7fffffff) : 0;
}

int csql_tx_end(struct csql* c, int tx, int ok)
{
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
static char worker_buf[65535]; // used by the single worker thread only

static void csave_lane_work(MYSQL* conn, void* ctx)
{
	struct csave_job* j = (struct csave_job*)ctx;
	struct csql c;
	c.h = conn;
	c.buf = worker_buf;
	c.capture = 1;
	c.err[0] = '\0';
	j->ok = (conn != NULL && j->work(&c, j) == 0);
	if (!j->ok)
		safestrncpy(j->err, c.err[0] ? c.err : "no DB connection", sizeof(j->err));
}

static void csave_lane_done(void* ctx)
{
	csave_finish((struct csave_job*)ctx);
}

static int csave_lane_wake(int fd)
{
	acl_wake_drain(lane);
	acl_poll(lane);
	return 0;
}

static int csave_poll_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	if (lane)
		acl_poll(lane);
	return 0;
}

// Run a job right here on the game thread (no lane, or its queue is full and has been drained first).
static void csave_run_here(struct csave_job* j)
{
	struct csql* m = csql_main();
	struct csql c = *m;
	c.capture = 1;
	c.err[0] = '\0';
	j->ok = (j->work(&c, j) == 0);
	if (!j->ok)
		safestrncpy(j->err, c.err[0] ? c.err : "failed", sizeof(j->err));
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
	if (lane && acl_submit(lane, j))
		return;
	if (lane) { // queue full (65536 jobs): let it drain, then keep the order by running this one here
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
	if (lane == NULL || cond(a, key) <= 0)
		return 1;
	m_waits++;
	t0 = gettick_nocache();
	for (;;) {
		acl_poll(lane);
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
	csave_dbs();
	lane = acl_create("char_save", ip, user, pw, db, port, codepage, csave_lane_work, csave_lane_done);
	if (lane == NULL) {
		ShowWarning("csave: the save lane is unavailable - saves run on the main loop.\n");
		return;
	}
	add_timer_func_list(csave_poll_timer, "csave_poll_timer");
	if (socket_watch_fd(acl_wake_fd(lane), csave_lane_wake) != 0)
		add_timer_interval(gettick() + 20, csave_poll_timer, 0, 0, 20);
	ShowStatus("csave: character, variable, pet, storage and party saves run on their own DB connection.\n");
}

void csave_final(void)
{
	int k;
	if (lane) {
		if (pend_total > 0) // char_pending_final has normally written everything already
			ShowWarning("csave: %d saves still queued at the lane stop, writing them...\n", pend_total);
		csave_wait_all();
		socket_unwatch_fd(acl_wake_fd(lane));
		acl_destroy(lane);
		lane = NULL;
	}
	if (pend_char) { pend_char->destroy(pend_char, NULL); pend_char = NULL; }
	if (pend_acc) { pend_acc->destroy(pend_acc, NULL); pend_acc = NULL; }
	for (k = 1; k <= CSAVE_KEY_LAST; k++)
		if (last_seq[k]) { last_seq[k]->destroy(last_seq[k], NULL); last_seq[k] = NULL; }
}
