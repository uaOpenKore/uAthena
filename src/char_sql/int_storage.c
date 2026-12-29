// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

// original code from athena
// SQL conversion by Jioh L. Jung

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "char.h"
#include "itemdb.h"
#include "../common/malloc.h"
#include "../common/showmsg.h"
#include "char_read.h"
#include "char_save.h"	// [csave]

#define STORAGE_MEMINC	16

#ifndef TXT_SQL_CONVERT
// reset by inter_config_read()
struct storage *storage_pt=NULL;
struct guild_storage *guild_storage_pt=NULL;

// Cross-map-server guild storage lock: the char-server is the single arbiter, so
// a guild's storage can be checked out by only one map-server at a time. Maps
// guild_id -> owner map-server fd. Gated by inter_athena.conf 'guild_storage_lock'.
extern int guild_storage_lock;
static struct dbt *guild_storage_lock_db = NULL;

#endif //TXT_SQL_CONVERT
// The items of a storage as rows for memitemdata_core. Game thread only (item db). Returns how many.
static int storage_rows(const struct item* list, int max, struct itemtmp* mapitem)
{
	int i, j, count = 0;
	for (i = 0; i < max; i++) {
		if (list[i].nameid <= 0)
			continue;
		mapitem[count].flag = 0;
		mapitem[count].id = list[i].id;
		mapitem[count].nameid = list[i].nameid;
		mapitem[count].amount = list[i].amount;
		mapitem[count].equip = list[i].equip;
		mapitem[count].identify = list[i].identify;
		mapitem[count].refine = list[i].refine;
		mapitem[count].attribute = list[i].attribute;
		mapitem[count].expire_time = list[i].expire_time; // [Backport] rental
		for (j = 0; j < MAX_SLOTS; j++)
			mapitem[count].card[j] = list[i].card[j];
#ifndef TXT_SQL_CONVERT
		mapitem[count].isequip = itemdb_isequip(list[i].nameid) ? 1 : 0;
#endif
		count++;
	}
	return count;
}

// storage data -> DB conversion. One transaction; returns -1 when it failed and was rolled back.
int storage_tosql(int account_id,struct storage *p){
	int tx, count;
	struct itemtmp mapitem[MAX_STORAGE];
	count = storage_rows(p->storage_, MAX_STORAGE, mapitem);

	tx = sql_tx_begin();
	if (!sql_tx_end(tx && !memitemdata_to_sql(mapitem, count, account_id,TABLE_STORAGE))) {
		ShowError("storage_tosql: saving the storage of account %d failed and was rolled back.\n", account_id);
		return -1;
	}

	return 0;
}
#ifndef TXT_SQL_CONVERT

// The rows of a storage (table: TABLE_STORAGE, TABLE_GUILD_STORAGE) into list, over the connection c (the read
// thread or the game thread). Returns the number of rows, -1 when the read failed: that is never an empty storage,
// the map-server would open it and its save on close would delete every stored item. ex: the stacks over the limit,
// for item_excess_split on the game thread.
static int storage_load_core(struct csql* c, int table, int key, struct item* list, int max, struct item_excess* ex)
{
	int guild = (table == TABLE_GUILD_STORAGE);
	int i = 0, j;
	char* p = c->buf;
	MYSQL_RES* res;
	MYSQL_ROW row;

	ex->n = 0;
	// storage {`account_id`/`id`/`nameid`/`amount`/`equip`/`identify`/`refine`/`attribute`/`card0`/`card1`/`card2`/`card3`}
	p += sprintf(p, "SELECT `id`,`nameid`,`amount`,`equip`,`identify`,`refine`,`attribute`");
	for (j = 0; j < MAX_SLOTS; j++)
		p += sprintf(p, ", `card%d`", j);
	p += sprintf(p, ", `expire_time`"); // [Backport] rental
	p += sprintf(p, " FROM `%s` WHERE `%s`='%d' ORDER BY `nameid`", guild ? guild_storage_db : storage_db, guild ? "guild_id" : "account_id", key);

	if (CSQL_QUERY(c))
		return -1;
	res = mysql_store_result(c->h);
	if (res == NULL) {
		if (c->capture)
			snprintf(c->err, sizeof(c->err), "%s (at %s:%d - %s)", mysql_error(c->h), __FILE__, __LINE__, c->buf);
		else
			ShowSQL("DB error - %s\n", mysql_error(c->h));
		return -1;
	}
	while (i < max && (row = mysql_fetch_row(res)) != NULL) {
		list[i].id = atoi(row[0]);
		list[i].nameid = atoi(row[1]);
		list[i].amount = item_amount_load(row[2], i, ex);
		list[i].equip = atoi(row[3]);
		list[i].identify = atoi(row[4]);
		list[i].refine = atoi(row[5]);
		list[i].attribute = atoi(row[6]);
		for (j = 0; j < MAX_SLOTS; j++)
			list[i].card[j] = atoi(row[7+j]);
		list[i].expire_time = (unsigned int)strtoul(row[7+MAX_SLOTS], NULL, 10); // [Backport] rental
		i++;
	}
	mysql_free_result(res);
	return i;
}

// DB -> storage data conversion
int storage_fromsql(int account_id, struct storage *p){
	struct item_excess ex = { 0 };
	int n, split;

	memset(p,0,sizeof(struct storage)); //clean up memory
	p->account_id = account_id;
	if ((n = storage_load_core(csql_main(), TABLE_STORAGE, account_id, p->storage_, MAX_STORAGE, &ex)) < 0)
		return 0;
	split = ex.n;
	p->storage_amount = item_excess_split(p->storage_, n, MAX_STORAGE, &ex, "storage of account", account_id);
	if (split) // write the split stacks now: the map-server saves a storage only when it changes
		storage_tosql(account_id, p);

	ShowInfo ("storage load complete from DB - id: %d (total: %d)\n", account_id, p->storage_amount);
	return 1;
}
#endif //TXT_SQL_CONVERT
// Save guild_storage data to sql. One transaction; returns -1 when it failed and was rolled back.
int guild_storage_tosql(int guild_id, struct guild_storage *p){
	int tx, count;
	struct itemtmp mapitem[MAX_GUILD_STORAGE];
	count = storage_rows(p->storage_, MAX_GUILD_STORAGE, mapitem);

	tx = sql_tx_begin();
	if (!sql_tx_end(tx && !memitemdata_to_sql(mapitem, count, guild_id,TABLE_GUILD_STORAGE))) {
		ShowError("guild_storage_tosql: saving the storage of guild %d failed and was rolled back.\n", guild_id);
		return -1;
	}

	ShowInfo ("guild storage save to DB - id: %d (total: %d)\n", guild_id,count);
	return 0;
}
#ifndef TXT_SQL_CONVERT
// Load guild_storage data to mem
int guild_storage_fromsql(int guild_id, struct guild_storage *p){
	struct item_excess ex = { 0 };
	int n, split;

	memset(p,0,sizeof(struct guild_storage)); //clean up memory
	p->guild_id = guild_id;
	if ((n = storage_load_core(csql_main(), TABLE_GUILD_STORAGE, guild_id, p->storage_, MAX_GUILD_STORAGE, &ex)) < 0)
		return 0;
	split = ex.n;
	p->storage_amount = item_excess_split(p->storage_, n, MAX_GUILD_STORAGE, &ex, "guild storage of guild", guild_id);
	if (split)
		guild_storage_tosql(guild_id, p);
	ShowInfo ("guild storage load complete from DB - id: %d (total: %d)\n", guild_id, p->storage_amount);
	return 1;
}

//---------------------------------------------------------
// Storage saves that failed (rolled back) are kept here and written again by a timer, and before that
// storage is loaded again (a load in between would hand out the old items), so a failed save - the final
// one on logout above all - is not lost. A later successful save of the same storage supersedes it.
static struct dbt* storage_pending_db = NULL;       // account_id -> struct storage*
static struct dbt* guild_storage_pending_db = NULL; // guild_id -> struct guild_storage*
// [cread] The newest save at the lane, per key (struct csave_storage*): what the storage is until it is in the DB.
static struct dbt* storage_queued_db = NULL;
static struct dbt* guild_storage_queued_db = NULL;

static void storage_pending_keep(struct dbt* db, int key, const void* data, size_t size)
{
	void* copy = idb_get(db, key);
	if (copy == NULL) {
		copy = aMalloc(size);
		idb_put(db, key, copy);
	}
	memcpy(copy, data, size);
}

static void storage_pending_drop(struct dbt* db, int key)
{
	void* copy = idb_remove(db, key);
	if (copy)
		aFree(copy);
}

// [csave] The saves the map-servers send run on the save lane: a full guild storage (2338 rows compared with 2338
// items) held the whole char-server for 150-180 ms (S. 2026-12-25). A queued save is always newer than a pending
// (failed) one, which is dropped when the job is submitted, so there is never a pending one next to a queued one.
struct csave_storage {
	struct csave_job job;
	struct dbt* db;		// where the data is kept when the save fails
	int table;
	void* data;		// struct storage / struct guild_storage
	size_t size;
	int count;
	struct itemtmp rows[1];	// count of them
};

static int csave_storage_work(struct csql* c, struct csave_job* job)
{
	struct csave_storage* j = (struct csave_storage*)job;
	int i, tx;
	for (i = 0; i < j->count; i++)
		j->rows[i].flag = 0; // set by the run before this one, if it was rolled back
	tx = csql_tx_begin(c);
	return csql_tx_end(c, tx, tx && !memitemdata_core(c, j->rows, j->count, j->job.key, j->table)) ? 0 : 1;
}

static void csave_storage_done(struct csave_job* job, int latest)
{
	struct csave_storage* j = (struct csave_storage*)job;
	const char* what = j->table == TABLE_STORAGE ? "account" : "guild";
	struct dbt* queued = j->table == TABLE_STORAGE ? storage_queued_db : guild_storage_queued_db;
	if (idb_get(queued, job->key) == j)
		idb_remove(queued, job->key);
	if (!job->ok) {
		ShowError("inter_storage: saving the storage of %s %d failed and was rolled back: %s\n", what, job->key, job->err);
		if (latest) // written again by the timer (an older one has a newer save behind it)
			storage_pending_keep(j->db, job->key, j->data, j->size);
	} else if (j->table == TABLE_GUILD_STORAGE)
		ShowInfo("guild storage save to DB - id: %d (total: %d)\n", job->key, j->count);
	aFree(j->data);
	aFree(j);
}

static void storage_save_async(int table, int key, const void* data)
{
	int guild = (table == TABLE_GUILD_STORAGE);
	int max = guild ? MAX_GUILD_STORAGE : MAX_STORAGE;
	struct csave_storage* j = (struct csave_storage*)aCalloc(1, sizeof(struct csave_storage) + sizeof(struct itemtmp) * max);
	j->table = table;
	j->db = guild ? guild_storage_pending_db : storage_pending_db;
	j->size = guild ? sizeof(struct guild_storage) : sizeof(struct storage);
	j->data = aMalloc(j->size);
	memcpy(j->data, data, j->size);
	j->count = storage_rows(guild ? ((const struct guild_storage*)data)->storage_ : ((const struct storage*)data)->storage_, max, j->rows);
	j->job.account_id = guild ? 0 : key; // a login of the account waits for it
	j->job.key_kind = guild ? CSAVE_KEY_GSTORAGE : CSAVE_KEY_STORAGE;
	j->job.key = key;
	j->job.work = csave_storage_work;
	j->job.done = csave_storage_done;
	storage_pending_drop(j->db, key); // this newer save supersedes a failed older one
	idb_put(guild ? guild_storage_queued_db : storage_queued_db, key, j);
	cread_touch(guild ? CREAD_GSTORAGE : CREAD_STORAGE, key);
	csave_submit(&j->job);
}

// [cread] The storage as long as its last save is not in the DB: queued, or failed and kept for a retry.
static const void* storage_newest(int kind, int key)
{
	int guild = (kind == CREAD_GSTORAGE);
	struct csave_storage* j = (struct csave_storage*)idb_get(guild ? guild_storage_queued_db : storage_queued_db, key);
	return j ? j->data : idb_get(guild ? guild_storage_pending_db : storage_pending_db, key);
}

struct cread_storage {
	union { struct storage s; struct guild_storage g; } u;	// first: the reply gets the plain storage
	struct item_excess ex;
};

// [cread] on the read thread
static int storage_read_work(struct csql* c, int kind, int key, void* data)
{
	struct cread_storage* r = (struct cread_storage*)data;
	int n;
	if (kind == CREAD_GSTORAGE) {
		r->u.g.guild_id = key;
		n = storage_load_core(c, TABLE_GUILD_STORAGE, key, r->u.g.storage_, MAX_GUILD_STORAGE, &r->ex);
		r->u.g.storage_amount = n;
	} else {
		r->u.s.account_id = key;
		n = storage_load_core(c, TABLE_STORAGE, key, r->u.s.storage_, MAX_STORAGE, &r->ex);
		r->u.s.storage_amount = n;
	}
	return n < 0;
}

static void storage_read_loaded(int kind, int key, void* data)
{
	struct cread_storage* r = (struct cread_storage*)data;
	int split = r->ex.n;
	if (kind == CREAD_GSTORAGE) {
		r->u.g.storage_amount = item_excess_split(r->u.g.storage_, r->u.g.storage_amount, MAX_GUILD_STORAGE, &r->ex, "guild storage of guild", key);
		ShowInfo("guild storage load complete from DB - id: %d (total: %d)\n", key, r->u.g.storage_amount);
	} else {
		r->u.s.storage_amount = item_excess_split(r->u.s.storage_, r->u.s.storage_amount, MAX_STORAGE, &r->ex, "storage of account", key);
		ShowInfo("storage load complete from DB - id: %d (total: %d)\n", key, r->u.s.storage_amount);
	}
	if (split) // write the split stacks now: the map-server saves a storage only when it changes (this answers the waiters too)
		storage_save_async(kind == CREAD_GSTORAGE ? TABLE_GUILD_STORAGE : TABLE_STORAGE, key, data);
}

// 1 when nothing is pending for this storage or it has been written now.
static int storage_pending_flush(struct dbt* db, int key)
{
	int kind = db == storage_pending_db ? CSAVE_KEY_STORAGE : CSAVE_KEY_GSTORAGE;
	void* copy;
	int failed;
	csave_wait_key(kind, key); // [csave] a queued save first; if it fails it is pending now
	if (csave_pending_key(kind, key)) // still not written: the DB does not answer
		return 0;
	copy = idb_get(db, key);
	if (copy == NULL)
		return 1;
	if (db == storage_pending_db)
		failed = storage_tosql(key, (struct storage*)copy) < 0;
	else
		failed = guild_storage_tosql(key, (struct guild_storage*)copy) < 0;
	if (failed)
		return 0;
	ShowInfo("storage_pending: the failed save of %s storage %d is written now.\n", db == storage_pending_db ? "account" : "guild", key);
	storage_pending_drop(db, key);
	return 1;
}

static int storage_pending_flush_sub(DBKey key, void* data, va_list ap)
{
	struct dbt* db = va_arg(ap, struct dbt*);
	int final = va_arg(ap, int);
	if (!storage_pending_flush(db, key.i) && final) {
		ShowError("storage_pending: %s storage %d could not be saved before shutdown.\n", db == storage_pending_db ? "account" : "guild", key.i);
		aFree(data);
	}
	return 0;
}

static int storage_pending_ids_sub(DBKey key, void* data, va_list ap)
{
	int* ids = va_arg(ap, int*);
	int* n = va_arg(ap, int*);
	int max = va_arg(ap, int);
	if (*n < max)
		ids[(*n)++] = key.i;
	return 0;
}

// The failed saves go to the save lane again: the main loop does not wait for the DB.
static int storage_pending_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	int ids[256], n, i, guild;
	for (guild = 0; guild <= 1; guild++) {
		struct dbt* db = guild ? guild_storage_pending_db : storage_pending_db;
		n = 0;
		db->foreach(db, storage_pending_ids_sub, ids, &n, 256);
		for (i = 0; i < n; i++) {
			void* copy = idb_remove(db, ids[i]);
			ShowInfo("storage_pending: the failed save of %s storage %d is written again.\n", guild ? "guild" : "account", ids[i]);
			storage_save_async(guild ? TABLE_GUILD_STORAGE : TABLE_STORAGE, ids[i], copy);
			aFree(copy);
		}
	}
	return 0;
}

static void storage_read_register(void);

//---------------------------------------------------------
// storage data initialize
int inter_storage_sql_init(void){

	//memory alloc
	ShowDebug("interserver storage memory initialize....(%zu byte)\n",sizeof(struct storage));
	storage_pt = (struct storage*)aCalloc(sizeof(struct storage), 1);
	guild_storage_pt = (struct guild_storage*)aCalloc(sizeof(struct guild_storage), 1);
	guild_storage_lock_db = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_BASE,sizeof(int));
	storage_pending_db = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_BASE,sizeof(int));
	guild_storage_pending_db = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_BASE,sizeof(int));
	storage_queued_db = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_BASE,sizeof(int));
	guild_storage_queued_db = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_BASE,sizeof(int));
	storage_read_register();
	add_timer_func_list(storage_pending_timer, "storage_pending_timer");
	add_timer_interval(gettick() + 10*1000, storage_pending_timer, 0, 0, 10*1000);
//	memset(storage_pt,0,sizeof(struct storage)); //Calloc sets stuff to 0 already. [Skotlex]
//	memset(guild_storage_pt,0,sizeof(struct guild_storage));

	return 1;
}
// storage data finalize
void inter_storage_sql_final(void)
{
	csave_wait_all(); // [csave] the queued ones first: one that fails becomes pending
	// a last try for storage saves that failed (each failure is logged)
	storage_pending_db->foreach(storage_pending_db, storage_pending_flush_sub, storage_pending_db, 1);
	guild_storage_pending_db->foreach(guild_storage_pending_db, storage_pending_flush_sub, guild_storage_pending_db, 1);
	storage_pending_db->destroy(storage_pending_db, NULL);
	guild_storage_pending_db->destroy(guild_storage_pending_db, NULL);
	storage_queued_db->destroy(storage_queued_db, NULL);
	guild_storage_queued_db->destroy(guild_storage_queued_db, NULL);
	if (storage_pt) aFree(storage_pt);
	if (guild_storage_pt) aFree(guild_storage_pt);
	if (guild_storage_lock_db) guild_storage_lock_db->destroy(guild_storage_lock_db, NULL);
	return;
}
// q?f[^?
int inter_storage_delete(int account_id)
{
	csave_wait_key(CSAVE_KEY_STORAGE, account_id); // [csave] its queued save must not come after the DELETE
	storage_pending_drop(storage_pending_db, account_id); // a failed save must not bring the items back
		sprintf(tmp_sql, "DELETE FROM `%s` WHERE `account_id`='%d'",storage_db, account_id);
	if(mysql_query(&mysql_handle, tmp_sql) ) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	cread_touch(CREAD_STORAGE, account_id);
	return 0;
}
// [webstorage] 1 = nobody has the guild storage open and no failed save of it is pending (written now if it can
// be), 0 = busy, -1 = guild_storage_lock is off (the char-server cannot know whether it is open).
int inter_guild_storage_ready(int guild_id)
{
	if (!guild_storage_lock)
		return -1;
	if (idb_get(guild_storage_lock_db, guild_id) != NULL)
		return 0;
	return storage_pending_flush(guild_storage_pending_db, guild_id);
}

// [webstorage] 1 = no failed save of the account's storage is pending (written now if it can be).
int inter_storage_ready(int account_id)
{
	return storage_pending_flush(storage_pending_db, account_id);
}

int inter_guild_storage_delete(int guild_id)
{
	csave_wait_key(CSAVE_KEY_GSTORAGE, guild_id); // [csave] its queued save must not come after the DELETE
	if (guild_storage_lock_db)
		idb_remove(guild_storage_lock_db, guild_id);
	storage_pending_drop(guild_storage_pending_db, guild_id); // the guild is gone: so is its failed save
	sprintf(tmp_sql, "DELETE FROM `%s` WHERE `guild_id`='%d'",guild_storage_db, guild_id);
	if(mysql_query(&mysql_handle, tmp_sql) ) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	cread_touch(CREAD_GSTORAGE, guild_id);
	return 0;
}

//---------------------------------------------------------
// packet from map server

// recive packet about storage data
static void mapif_storage_send(int fd, int account_id, const struct storage* s)
{
	WFIFOHEAD(fd, sizeof(struct storage)+8);
	WFIFOW(fd,0)=0x3810;
	WFIFOW(fd,2)=sizeof(struct storage)+8;
	WFIFOL(fd,4)=account_id;
	memcpy(WFIFOP(fd,8),s,sizeof(struct storage));
	WFIFOSET(fd,WFIFOW(fd,2));
}

int mapif_load_storage(int fd,int account_id){
	if (cread_request(CREAD_STORAGE, account_id, fd, account_id, 0))
		return 0; // [cread] answered from the read thread
	//load from DB
	if (!storage_pending_flush(storage_pending_db, account_id) // a failed save of it must reach the DB first
	 || !storage_fromsql(account_id, storage_pt))
		return 0; // DB error: no reply, the storage just doesn't open
	mapif_storage_send(fd, account_id, storage_pt);
	return 0;
}
// send ack to map server which is "storage data save ok."
int mapif_save_storage_ack(int fd,int account_id){
	WFIFOHEAD(fd, 7);
	WFIFOW(fd,0)=0x3811;
	WFIFOL(fd,2)=account_id;
	WFIFOB(fd,6)=0;
	WFIFOSET(fd,7);
	return 0;
}

// g NULL: "no guild storage", which the map-server ignores (nothing opens).
static void mapif_guild_storage_send(int fd, int account_id, int guild_id, const struct guild_storage* g)
{
	int len = g ? (int)sizeof(struct guild_storage)+12 : 12;
	WFIFOHEAD(fd, len);
	WFIFOW(fd,0)=0x3818;
	WFIFOW(fd,2)=len;
	WFIFOL(fd,4)=account_id;
	WFIFOL(fd,8)=g ? guild_id : 0;
	if (g)
		memcpy(WFIFOP(fd,12),g,sizeof(struct guild_storage));
	WFIFOSET(fd,len);
}

static void storage_read_reply(int fd, int account_id, int b, int kind, const void* data)
{
	if (kind == CREAD_GSTORAGE) {
		const struct guild_storage* g = (const struct guild_storage*)data;
		// the lock was given back while the DB was read (the player left): nobody would give it back after an open now
		if (guild_storage_lock && (int)(intptr_t)idb_get(guild_storage_lock_db, g->guild_id) != fd)
			return;
		mapif_guild_storage_send(fd, account_id, g->guild_id, g);
	} else
		mapif_storage_send(fd, account_id, (const struct storage*)data);
}

static void guild_storage_read_failed(int fd, int account_id, int locked, int kind, int guild_id)
{
	if (locked && (int)(intptr_t)idb_get(guild_storage_lock_db, guild_id) == fd)
		idb_remove(guild_storage_lock_db, guild_id); // taken for this read; nothing was opened, so nothing will unlock it
	mapif_guild_storage_send(fd, account_id, guild_id, NULL);
}

static void storage_read_register(void)
{
	// a player waits at the Kafra: only a few repeats
	struct cread_def d = { "storage", sizeof(struct cread_storage), 5, storage_read_work, storage_newest, storage_read_reply, storage_read_loaded, NULL };
	cread_register(CREAD_STORAGE, &d);
	d.name = "guild storage";
	d.failed = guild_storage_read_failed;
	cread_register(CREAD_GSTORAGE, &d);
}

// locked: the guild's lock was taken for this request. Returns 0 when nothing was and will be opened.
int mapif_load_guild_storage(int fd,int account_id,int guild_id,int locked)
{
	int ok;
	if (guild_id > 0 && cread_request(CREAD_GSTORAGE, guild_id, fd, account_id, locked))
		return 1; // [cread] answered from the read thread
	ok = storage_pending_flush(guild_storage_pending_db, guild_id) // a failed save first
		&& guild_storage_fromsql(guild_id,guild_storage_pt);
	mapif_guild_storage_send(fd, account_id, guild_id, ok ? guild_storage_pt : NULL);
	return ok;
}
int mapif_save_guild_storage_ack(int fd,int account_id,int guild_id,int fail)
{
	WFIFOHEAD(fd,11);
	WFIFOW(fd,0)=0x3819;
	WFIFOL(fd,2)=account_id;
	WFIFOL(fd,6)=guild_id;
	WFIFOB(fd,10)=fail;
	WFIFOSET(fd,11);
	return 0;
}

//---------------------------------------------------------
// packet from map server

// recive request about storage data
int mapif_parse_LoadStorage(int fd){
	RFIFOHEAD(fd);
	mapif_load_storage(fd,RFIFOL(fd,2));
	return 0;
}
// storage data recive and save
int mapif_parse_SaveStorage(int fd){
	int account_id;
	int len;
	RFIFOHEAD(fd);
	account_id=RFIFOL(fd,4);
	len=RFIFOW(fd,2);
	if(sizeof(struct storage)!=len-8){
		ShowError("inter storage: data size error %zu %d\n",sizeof(struct storage),len-8);
	}else{
		storage_save_async(TABLE_STORAGE, account_id, RFIFOP(fd,8));
		mapif_save_storage_ack(fd,account_id);
	}
	return 0;
}

// Tell a map-server its guild-storage open was denied (held by another server).
static int mapif_guild_storage_busy(int fd, int account_id, int guild_id)
{
	WFIFOHEAD(fd,10);
	WFIFOW(fd,0) = 0x381a;
	WFIFOL(fd,2) = account_id;
	WFIFOL(fd,6) = guild_id;
	WFIFOSET(fd,10);
	return 0;
}

int mapif_parse_LoadGuildStorage(int fd)
{
	int account_id, guild_id, locked = 0;
	RFIFOHEAD(fd);
	account_id = RFIFOL(fd,2);
	guild_id = RFIFOL(fd,6);
	if(guild_storage_lock && guild_id > 0)
	{	// enforce the cross-server lock: only the holder (or a free guild) may load
		int owner = (int)(intptr_t)idb_get(guild_storage_lock_db, guild_id);
		if(owner && owner != fd)
			return mapif_guild_storage_busy(fd, account_id, guild_id);
		locked = (owner == 0);
		idb_put(guild_storage_lock_db, guild_id, (void*)(intptr_t)fd);
	}
	if(!mapif_load_guild_storage(fd, account_id, guild_id, locked) && locked)
		idb_remove(guild_storage_lock_db, guild_id); // nothing was opened, so nothing will unlock it
	return 0;
}

// Release the lock on a guild's storage (sent by the map-server when it closes).
int mapif_parse_GuildStorageUnlock(int fd)
{
	int guild_id;
	RFIFOHEAD(fd);
	guild_id = RFIFOL(fd,2);
	if(guild_storage_lock && guild_id > 0)
	{
		int owner = (int)(intptr_t)idb_get(guild_storage_lock_db, guild_id);
		if(owner == fd)
			idb_remove(guild_storage_lock_db, guild_id);
	}
	return 0;
}

// Free every guild-storage lock held by a map-server fd, so a crashed map-server
// cannot wedge a guild's storage forever. Called from char.c on map disconnect.
static int guildlock_release_sub(DBKey key, void* data, va_list ap)
{
	int fd = va_arg(ap, int);
	if((int)(intptr_t)data == fd)
		idb_remove(guild_storage_lock_db, key.i);
	return 0;
}
void inter_storage_guildlock_release(int fd)
{
	if(guild_storage_lock_db)
		guild_storage_lock_db->foreach(guild_storage_lock_db, guildlock_release_sub, fd);
}

int mapif_parse_SaveGuildStorage(int fd)
{
	int guild_id;
	int len;
	RFIFOHEAD(fd);
	guild_id=RFIFOL(fd,8);
	len=RFIFOW(fd,2);
	if(sizeof(struct guild_storage)!=len-12){
		ShowError("inter storage: data size error %zu %d\n",sizeof(struct guild_storage),len-12);
	}
	else {
		storage_save_async(TABLE_GUILD_STORAGE, guild_id, RFIFOP(fd,12));
		mapif_save_guild_storage_ack(fd,RFIFOL(fd,4),guild_id,0); // the char-server has it: a failed write is repeated here
	}
	return 0;
}


int inter_storage_parse_frommap(int fd){
	RFIFOHEAD(fd);
	switch(RFIFOW(fd,0)){
	case 0x3010: mapif_parse_LoadStorage(fd); break;
	case 0x3011: mapif_parse_SaveStorage(fd); break;
	case 0x3018: mapif_parse_LoadGuildStorage(fd); break;
	case 0x3019: mapif_parse_SaveGuildStorage(fd); break;
	case 0x301a: mapif_parse_GuildStorageUnlock(fd); break;
	default:
		return 0;
	}
	return 1;
}
#endif //TXT_SQL_CONVERT
