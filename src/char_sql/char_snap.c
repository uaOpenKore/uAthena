// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

// [csnap] Whole-state saves, kept until they are in the DB. See char_snap.h. Everything runs on the game thread
// but csnap_work.

#include "../common/cbasetypes.h"
#include "../common/db.h"
#include "../common/malloc.h"
#include "../common/showmsg.h"
#include "../common/timer.h"
#include "char_snap.h"

#include <string.h>

#define CSNAP_RETRY_MS 10000

struct csnap {
	struct csave_job job;
	int kind;
	int char_id;
	int failed;		// not at the lane: waits for the retry
	int deleted;
	struct csnap* next_dead;
	long long data[1];	// size bytes
};

static struct csnap_def defs[CREAD_LAST + 1];
static const char* names[CREAD_LAST + 1];
static struct dbt* snaps[CREAD_LAST + 1];	// key -> the newest struct csnap
static struct csnap* dead = NULL;	// freed by the timer: a reply may still be reading one that was replaced under it

static void csnap_bury(struct csnap* s)
{
	s->next_dead = dead;
	dead = s;
}

static void csnap_free_dead(void)
{
	while (dead) {
		struct csnap* s = dead;
		dead = s->next_dead;
		aFree(s);
	}
}

static int csnap_work(struct csql* c, struct csave_job* job)
{
	struct csnap* s = (struct csnap*)job;
	return defs[s->kind].write(c, job->key, s->deleted ? NULL : s->data);
}

static void csnap_done(struct csave_job* job, int latest)
{
	struct csnap* s = (struct csnap*)job;
	int newest = (idb_get(snaps[s->kind], job->key) == s);
	if (!job->ok) {
		ShowError("char_snap: saving the %s of %d failed%s: %s\n", names[s->kind], job->key,
			newest ? ", it is written again in 10 s" : "", job->err);
		if (newest) {
			s->failed = 1;
			return;
		}
	} else if (newest)
		idb_remove(snaps[s->kind], job->key);
	csnap_bury(s);
}

static void csnap_drop(struct csnap* s)
{
	idb_remove(snaps[s->kind], s->job.key);
	if (s->failed) // else the lane has it: csnap_done
		csnap_bury(s);
}

const void* csnap_newest(int kind, int key)
{
	struct csnap* s = (struct csnap*)idb_get(snaps[kind], key);
	return s ? s->data : NULL;
}

void csnap_save(int kind, int key, int account_id, int char_id, const void* data)
{
	struct csnap* s = (struct csnap*)idb_get(snaps[kind], key);
	if (s != NULL)
		csnap_drop(s);
	s = (struct csnap*)aCalloc(1, sizeof(struct csnap) + defs[kind].size);
	s->kind = kind;
	s->char_id = char_id;
	s->deleted = (data == NULL);
	if (data)
		memcpy(s->data, data, defs[kind].size);
	s->job.account_id = account_id;
	s->job.char_id = char_id;
	s->job.key_kind = defs[kind].save_key;
	s->job.key = key;
	s->job.work = csnap_work;
	s->job.done = csnap_done;
	idb_put(snaps[kind], key, s);
	cread_touch(kind, key);
	csave_submit(&s->job);
}

void csnap_forget(int kind, int key)
{
	struct csnap* s = (struct csnap*)idb_get(snaps[kind], key);
	if (s != NULL)
		csnap_drop(s);
}

static int csnap_collect_sub(DBKey key, void* data, va_list ap)
{
	struct csnap* s = (struct csnap*)data;
	int char_id = va_arg(ap, int); // 0: the failed ones
	int* keys = va_arg(ap, int*);
	int* n = va_arg(ap, int*);
	int max = va_arg(ap, int);
	if ((char_id ? s->char_id == char_id : s->failed) && *n < max)
		keys[(*n)++] = key.i;
	return 0;
}

static int csnap_collect(int kind, int char_id, int* keys, int max)
{
	int n = 0;
	snaps[kind]->foreach(snaps[kind], csnap_collect_sub, char_id, keys, &n, max);
	return n;
}

void csnap_forget_char(int char_id)
{
	int keys[64], n, i, k;
	for (k = 1; k <= CREAD_LAST; k++) {
		if (snaps[k] == NULL || !defs[k].of_char)
			continue;
		n = csnap_collect(k, char_id, keys, 64);
		for (i = 0; i < n; i++)
			csnap_forget(k, keys[i]);
	}
}

static void csnap_retry(void)
{
	int keys[256], n, i, k;
	for (k = 1; k <= CREAD_LAST; k++) {
		if (snaps[k] == NULL)
			continue;
		n = csnap_collect(k, 0, keys, 256);
		for (i = 0; i < n; i++) {
			struct csnap* s = (struct csnap*)idb_get(snaps[k], keys[i]);
			if (s == NULL || !s->failed)
				continue;
			s->failed = 0;
			csave_submit(&s->job);
		}
	}
}

static int csnap_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	csnap_free_dead();
	csnap_retry();
	return 0;
}

void csnap_register(int kind, const struct csnap_def* save, const struct cread_def* read)
{
	static int timer = 0;
	struct cread_def r = *read;
	r.newest = csnap_newest;
	r.size = save->size;
	cread_register(kind, &r);
	defs[kind] = *save;
	names[kind] = read->name;
	snaps[kind] = db_alloc(__FILE__, __LINE__, DB_INT, DB_OPT_BASE, sizeof(int));
	if (!timer) {
		timer = 1;
		add_timer_func_list(csnap_timer, "csnap_timer");
		add_timer_interval(gettick() + CSNAP_RETRY_MS, csnap_timer, 0, 0, CSNAP_RETRY_MS);
	}
}

void csnap_final(void)
{
	csave_wait_all();
	csnap_retry();
	csave_wait_all();
}

static int csnap_lost_sub(DBKey key, void* data, va_list ap)
{
	struct csnap* s = (struct csnap*)data;
	ShowError("char_snap: the %s of %d could not be saved before shutdown.\n", names[s->kind], key.i);
	csnap_bury(s);
	return 0;
}

void csnap_destroy(void)
{
	int k;
	for (k = 1; k <= CREAD_LAST; k++) {
		if (snaps[k] == NULL)
			continue;
		snaps[k]->foreach(snaps[k], csnap_lost_sub);
		snaps[k]->destroy(snaps[k], NULL);
		snaps[k] = NULL;
	}
	csnap_free_dead();
}
