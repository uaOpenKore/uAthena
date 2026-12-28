// Copyright (c) uAthena / bornrok.com
// [dbread] The map-server's DB read thread, see db_read.h.
#include "../common/cores.h"
#include "../common/cbasetypes.h"
#include "../common/showmsg.h"
#include "../common/timer.h"
#include "../common/malloc.h"
#include "../common/utils.h"
#include "map.h"
#include "db_read.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define DBREAD_POLL_MS 5          // how often a finished read is looked for, only while one is on its way
#define DBREAD_METRIC_MS 600000

int map_read_thread = 1;
int map_read_threads = 4;

struct dbread_req {
	async_read_cb cb;
	int ctx;
	t_tick asked;
};

static AsyncRead* lane = NULL;
static bool polling = false;
static unsigned int m_read = 0, m_failed = 0, m_sum_ms = 0, m_max_ms = 0; // [DBREADMETRIC]

int dbread_is_plain(const char* q)
{
	static const char* const own[] = { "ROW_COUNT", "LAST_INSERT_ID", "FOUND_ROWS", "GET_LOCK", "RELEASE_LOCK",
		"FOR UPDATE", "LOCK IN", "INTO", "@" };
	size_t i, k, n;

	while (isspace((unsigned char)*q))
		q++;
	if (strncasecmp(q, "SELECT", 6) != 0 || !isspace((unsigned char)q[6]))
		return 0;
	// a word of the list inside a name or a string only keeps that read on the main loop
	for (i = 0; i < sizeof(own) / sizeof(own[0]); i++) {
		n = strlen(own[i]);
		for (k = 6; q[k]; k++)
			if (strncasecmp(q + k, own[i], n) == 0)
				return 0;
	}
	return 1;
}

static void dbread_done(void* ctx, const AsyncReadResult* res)
{
	struct dbread_req r = *(struct dbread_req*)ctx;
	unsigned int ms = (unsigned int)DIFF_TICK(gettick(), r.asked);

	aFree(ctx);
	m_read++;
	m_sum_ms += ms;
	if (ms > m_max_ms)
		m_max_ms = ms;
	if (res->err)
		m_failed++;
	r.cb((void*)(intptr_t)r.ctx, res);
}

static int dbread_poll_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	async_read_poll(lane);
	polling = async_read_pending(lane) > 0;
	if (polling)
		add_timer(gettick() + DBREAD_POLL_MS, dbread_poll_timer, 0, 0);
	return 0;
}

int dbread_submit(const char* sql, async_read_cb cb, int ctx)
{
	cores_alone(); // [multicore]
	struct dbread_req* r;

	if (lane == NULL)
		return 0;
	CREATE(r, struct dbread_req, 1);
	r->cb = cb;
	r->ctx = ctx;
	r->asked = gettick();
	if (!async_read_submit(lane, sql, dbread_done, r)) {
		aFree(r);
		return 0;
	}
	if (!polling) {
		polling = true;
		add_timer(gettick() + DBREAD_POLL_MS, dbread_poll_timer, 0, 0);
	}
	return 1;
}

static int dbread_metric_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	unsigned int waiting = async_read_pending(lane);
	int busy = async_read_busy_max(lane);
	if (metrics_log && (m_read || waiting))
		ShowInfo("[DBREADMETRIC] read=%u failed=%u avg_ms=%u max_ms=%u waiting=%u parallel=%d/%d\n",
			m_read, m_failed, m_read ? m_sum_ms / m_read : 0, m_max_ms, waiting, busy, map_read_threads);
	m_read = m_failed = m_sum_ms = m_max_ms = 0;
	return 0;
}

void dbread_init(const char* ip, const char* user, const char* pw, const char* db, int port, const char* codepage)
{
	if (!map_read_thread)
		return;
	lane = async_read_create("map_read", ip, user, pw, db, port, codepage, map_read_threads);
	if (lane == NULL)
		return; // every read stays on the main loop
	add_timer_func_list(dbread_poll_timer, "dbread_poll_timer");
	add_timer_func_list(dbread_metric_timer, "dbread_metric_timer");
	add_timer_interval(gettick() + DBREAD_METRIC_MS, dbread_metric_timer, 0, 0, DBREAD_METRIC_MS);
}

void dbread_final(void)
{
	async_read_destroy(lane); // reads still on their way are dropped with those who asked
	lane = NULL;
}
