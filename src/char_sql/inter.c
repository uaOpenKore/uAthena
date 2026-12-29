// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "char.h"
#include "../common/malloc.h"
#include "../common/strlib.h"
#include "../common/showmsg.h"
#include "../common/regparse.h"
#include "../common/async_db.h"
#include "char_idcompact.h"
#include "inter.h"
#include "char_read.h"
#include "char_save.h"	// [csave]
#include "int_party.h"
#include "int_guild.h"
#include "int_storage.h"
#include "int_pet.h"
#include "int_homun.h" //albator
#include "int_mercenary.h"	// [Backport] hired mercenary soldier
#include "int_quest.h"
#include "int_achievement.h"

#define WISDATA_TTL (60*1000)	// Wisf[^(60b)
#define WISDELLIST_MAX 256			// Wisf[^Xgvf


MYSQL mysql_handle;
MYSQL_RES* 	sql_res ;
MYSQL_ROW	sql_row ;
int sql_fields, sql_cnt;
char tmp_sql[65535];

MYSQL lmysql_handle;
MYSQL_RES* 	lsql_res ;
MYSQL_ROW	lsql_row ;

int char_server_port = 3306;
char char_server_ip[32] = "127.0.0.1";
char char_server_id[32] = "ragnarok";
char char_server_pw[32] = "ragnarok";
char char_server_db[32] = "ragnarok";
char default_codepage[32] = ""; //Feature by irmin.

int login_server_port = 3306;
char login_server_ip[32] = "127.0.0.1";
char login_server_id[32] = "ragnarok";
char login_server_pw[32] = "ragnarok";
char login_server_db[32] = "ragnarok";

#ifndef TXT_SQL_CONVERT

static struct accreg *accreg_pt;
unsigned int party_share_level = 10;
int guild_storage_lock = 0; // cross-map-server guild storage lock (inter_athena.conf); 0 = off
char main_chat_nick[16] = "Main";

// sending packet list
// NOTE: This variable ain't used at all! And it's confusing.. where do I add that the length of packet 0x2b07 is 10? x.x [Skotlex]
int inter_send_packet_length[] = {
	-1,-1,27,-1, -1, 0, 0, 0,  0, 0, 0, 0,  0, 0,  0, 0,	// 3800-
	-1, 7, 0, 0,  0, 0, 0, 0, -1,11, 0, 0,  0, 0,  0, 0,	// 3810-
	35,-1,11,15, 34,29, 7,-1,  0, 0, 0, 0,  0, 0,  0, 0,	// 3820-
	10,-1,15, 0, 79,19, 7,-1,  0,-1,-1,-1, 14,67,186,-1,	// 3830-
	 9, 9,-1, 0,  0, 0, 0, 0,  0, 0, 0, 0,  0, 0,  0, 0,	// 3840-
	 0, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, 0,  0, 0,  0, 0,	// 3850-
	 0, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, 0,  0, 0,  0, 0,	// 3860-
	 0, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, 0,  0, 0,  0, 0,	// 3870-
	11,-1, 7, 3, 36, 0, 0, 0,  0, 0, 0, 0,  0, 0,  0, 0,	// 3880-
};
// recv. packet list
int inter_recv_packet_length[] = {
	-1,-1, 7,-1, -1,13,36, 0,  0, 0, 0, 0,  0, 0,  0, 0,	// 3000-
	 6,-1, 0, 0,  0, 0, 0, 0, 10,-1, 6, 0,  0, 0,  0, 0,	// 3010-
	-1, 6,-1,14, 14,19, 6,-1, 14,14, 0, 0,  0, 0,  0, 0,	// 3020-
	-1, 6,-1,-1, 55,19, 6,-1, 14,-1,-1,-1, 18,19,186,-1,	// 3030-
	 5, 9, 0, 0,  0, 0, 0, 0,  0, 0, 0, 0,  0, 0,  0, 0,	// 3040-
	 0, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, 0,  0, 0,  0, 0,	// 3050-
	 6,-1, 6,-1,  0, 0, 0, 0,  0, 0, 0, 0,  0, 0,  0, 0,	// 3060-  Quests [Kevin][Inkfish] + Achievements [Backport]
	-1,10, 6,-1,  0, 0, 0, 0,  0, 0, 0, 0,  0, 0,  0, 0,	// 3070-  Mercenary Soldier [Backport]
	48,14,-1, 6,  0, 0, 0, 0,  0, 0, 0, 0,  0, 0,  0, 0,	// 3080-
	-1,10,-1, 6,  0, 0, 0, 0,  0, 0, 0, 0,  0, 0,  0, 0,	// 3090-  Homunculus packets [albator]
};

struct WisData {
	int id, fd, count, len;
	t_tick tick;
	unsigned char src[24], dst[24], msg[512];
};
static struct dbt * wis_db = NULL;
static int wis_dellist[WISDELLIST_MAX], wis_delnum;

int inter_sql_test (void);

#endif //TXT_SQL_CONVERT
//--------------------------------------------------------
// One save = one transaction (InnoDB): all of its statements reach the DB or none does, so an error or a
// crash halfway through a "delete the rows, insert the new ones" save no longer leaves the rows deleted.
// sql_tx_end() commits only when ok and the connection was not re-opened in between (with
// MYSQL_OPT_RECONNECT a dropped connection continues in a new session in autocommit mode: what ran before
// is rolled back and what ran after is already committed, a partial save), else it rolls back.
// Returns 1 when the save is committed.
static unsigned long sql_tx_conn = 0;

int sql_tx_begin(void)
{
	sql_tx_conn = mysql_thread_id(&mysql_handle);
	if (mysql_query(&mysql_handle, "START TRANSACTION")) {
		ShowSQL("DB error - %s\n", mysql_error(&mysql_handle));
		return 0;
	}
	return 1;
}

int sql_tx_end(int ok)
{
	if (ok && mysql_thread_id(&mysql_handle) != sql_tx_conn) {
		ShowSQL("sql_tx_end: the DB connection was re-opened during the save, so it counts as failed.\n");
		ok = 0;
	}
	if (ok && !mysql_query(&mysql_handle, "COMMIT"))
		return 1;
	if (ok)
		ShowSQL("DB error - %s\n", mysql_error(&mysql_handle));
	if (mysql_query(&mysql_handle, "ROLLBACK"))
		ShowSQL("DB error - %s\n", mysql_error(&mysql_handle));
	return 0;
}

//--------------------------------------------------------
// [csave] The SQL of one variable save, one transaction, on connection c (the save lane or the game thread).
// 0 = stored, 1 = rolled back (the stored variables are as they were before it).
static int accreg_core(struct csql* c, int account_id, int char_id, const struct accreg *reg, int type)
{
	int j, tx, errors = 0;
	char temp_str[64]; //Needs be twice the source to ensure it fits [Skotlex]
	char temp_str2[512];

	switch (type) {
		case 3: //Char Reg
			sprintf(c->buf,"DELETE FROM `%s` WHERE `type`=3 AND `char_id`='%d'",reg_db, char_id);
			break;
		case 2: //Account Reg
			sprintf(c->buf,"DELETE FROM `%s` WHERE `type`=2 AND `account_id`='%d'",reg_db, account_id);
			break;
		default:
			return 1;
	}
	tx = csql_tx_begin(c); // the DELETE and the INSERTs below go in together or not at all
	if (CSQL_QUERY(c))
		errors++;
	for(j=0;j<reg->reg_num && !errors;j++){
		{
			sprintf(c->buf,"INSERT INTO `%s` (`type`, `account_id`, `char_id`, `str`, `value`) VALUES ('%d','%d','%d','%s','%s')",
				reg_db, type, type!=3?account_id:0, type==3?char_id:0,
				jstrescapecpy(temp_str,reg->reg[j].str), jstrescapecpy(temp_str2,reg->reg[j].value));
			if (CSQL_QUERY(c))
				errors++;
		}
	}
	return csql_tx_end(c, tx, tx && !errors) ? 0 : 1;
}

// Save registry to sql on the game thread. Returns -1 when the save failed and was rolled back.
int inter_accreg_tosql(int account_id, int char_id, struct accreg *reg, int type){
	if (account_id<=0) return 0;
	reg->account_id=account_id;
	reg->char_id = char_id;
	if (type == 1) {
		ShowError("inter_accreg_tosql: Char server shouldn't handle type 1 registry values (##). That is the login server's work!\n");
		return 0;
	}
	if (type != 2 && type != 3) {
		ShowError("inter_accreg_tosql: Invalid type %d\n", type);
		return 0;
	}
	if (accreg_core(csql_main(), account_id, char_id, reg, type)) {
		ShowError("inter_accreg_tosql: saving the %s variables of %d failed and was rolled back.\n",
			type == 3 ? "character" : "account", type == 3 ? char_id : account_id);
		return -1;
	}
	return 1;
}

#ifndef TXT_SQL_CONVERT
//--------------------------------------------------------
// Variable saves that failed (rolled back) are kept here and written again by a timer, and before those
// variables are read again (a read in between would hand out the old ones), so a failed save is not lost.
// Keyed by char_id for character variables (type 3), by account_id for account variables (type 2).
static struct dbt* accreg_pending_db[2] = { NULL, NULL };

static struct dbt* accreg_pending(int type) { return accreg_pending_db[type == 3 ? 1 : 0]; }

static void accreg_pending_keep(int type, int key, const struct accreg* reg)
{
	struct accreg* copy = (struct accreg*)idb_get(accreg_pending(type), key);
	if (copy == NULL) {
		CREATE(copy, struct accreg, 1);
		idb_put(accreg_pending(type), key, copy);
	}
	memcpy(copy, reg, sizeof(struct accreg));
}

static void accreg_pending_drop(int type, int key)
{
	struct accreg* copy = (struct accreg*)idb_remove(accreg_pending(type), key);
	if (copy)
		aFree(copy);
}

// 1 when nothing is pending for these variables or they have been written now.
static int accreg_pending_flush(int type, int key)
{
	struct accreg* copy = (struct accreg*)idb_get(accreg_pending(type), key);
	if (copy == NULL)
		return 1;
	if (!csave_wait_account(copy->account_id)) // [csave] not past a queued save of the account
		return 0;
	if ((copy = (struct accreg*)idb_get(accreg_pending(type), key)) == NULL)
		return 1; // the wait finished a newer save, which dropped it
	if (inter_accreg_tosql(copy->account_id, copy->char_id, copy, type) < 0)
		return 0;
	ShowInfo("inter_accreg: the failed save of the %s variables of %d is written now.\n", type == 3 ? "character" : "account", key);
	accreg_pending_drop(type, key);
	return 1;
}

static void inter_accreg_save_async(int account_id, int char_id, const struct accreg* reg, int type);

static int accreg_pending_ids_sub(DBKey key, void* data, va_list ap)
{
	int* ids = va_arg(ap, int*);
	int* n = va_arg(ap, int*);
	int max = va_arg(ap, int);
	if (*n < max)
		ids[(*n)++] = key.i;
	return 0;
}

// The failed saves go to the save lane again: the main loop does not wait for the DB.
static int accreg_pending_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	static struct accreg copy; // the submit frees the pending one
	int ids[256], n, i, type;
	for (type = 2; type <= 3; type++) {
		n = 0;
		accreg_pending(type)->foreach(accreg_pending(type), accreg_pending_ids_sub, ids, &n, 256);
		for (i = 0; i < n; i++) {
			memcpy(&copy, idb_get(accreg_pending(type), ids[i]), sizeof(copy));
			ShowInfo("inter_accreg: the failed save of the %s variables of %d is written again.\n", type == 3 ? "character" : "account", ids[i]);
			inter_accreg_save_async(copy.account_id, copy.char_id, &copy, type);
		}
	}
	return 0;
}

static int accreg_pending_final_sub(DBKey key, void* data, va_list ap)
{
	int type = va_arg(ap, int);
	if (!accreg_pending_flush(type, key.i)) {
		ShowError("inter_accreg: the %s variables of %d could not be saved before shutdown.\n", type == 3 ? "character" : "account", key.i);
		aFree(data);
	}
	return 0;
}
#endif //TXT_SQL_CONVERT
#ifndef TXT_SQL_CONVERT

// [csave] A variable save on the save lane (char_save.h); a failed one is kept for accreg_pending_timer.
struct csave_reg { struct csave_job job; int type; struct accreg reg; };

// [cread] The newest save at the lane, per key: what the variables are until it is in the DB.
static struct dbt* accreg_queued_db[2] = { NULL, NULL };
static struct dbt* accreg_queued(int type) { return accreg_queued_db[type == 3 ? 1 : 0]; }

static const void* accreg_newest(int kind, int key)
{
	int type = kind == CREAD_CHARREG ? 3 : 2;
	struct csave_reg* j = (struct csave_reg*)idb_get(accreg_queued(type), key);
	return j ? &j->reg : (struct accreg*)idb_get(accreg_pending(type), key);
}

static int csave_reg_work(struct csql* c, struct csave_job* job)
{
	struct csave_reg* j = (struct csave_reg*)job;
	return accreg_core(c, j->reg.account_id, j->reg.char_id, &j->reg, j->type);
}

static void csave_reg_done(struct csave_job* job, int latest)
{
	struct csave_reg* j = (struct csave_reg*)job;
	if (idb_get(accreg_queued(j->type), job->key) == j)
		idb_remove(accreg_queued(j->type), job->key);
	if (!job->ok) {
		ShowError("inter_accreg: saving the %s variables of %d failed and was rolled back: %s\n",
			j->type == 3 ? "character" : "account", job->key, job->err);
		if (latest)
			accreg_pending_keep(j->type, job->key, &j->reg);
	}
	aFree(j);
}

static void inter_accreg_save_async(int account_id, int char_id, const struct accreg* reg, int type)
{
	struct csave_reg* j;
	if (account_id <= 0)
		return;
	j = (struct csave_reg*)aCalloc(1, sizeof(struct csave_reg));
	j->type = type;
	memcpy(&j->reg, reg, sizeof(struct accreg));
	j->reg.account_id = account_id;
	j->reg.char_id = char_id;
	j->job.account_id = account_id;
	j->job.char_id = type == 3 ? char_id : 0;
	j->job.key_kind = type == 3 ? CSAVE_KEY_CHARREG : CSAVE_KEY_ACCREG;
	j->job.key = type == 3 ? char_id : account_id;
	j->job.work = csave_reg_work;
	j->job.done = csave_reg_done;
	accreg_pending_drop(type, j->job.key); // this save carries all of them: it supersedes a failed older one
	idb_put(accreg_queued(type), j->job.key, j);
	cread_touch(type == 3 ? CREAD_CHARREG : CREAD_ACCREG, j->job.key);
	csave_submit(&j->job);
}

// Load the character (type 3) or account (type 2) variables over the connection c (the read thread or the game
// thread). A read that fails returns 0, never an empty list: the map-server's next save of an empty list would
// delete every stored variable of that type.
static int accreg_load_core(struct csql* c, int account_id, int char_id, struct accreg* reg, int type)
{
	int j;
	MYSQL_RES* res;
	MYSQL_ROW row;

	memset(reg, 0, sizeof(struct accreg));
	reg->account_id=account_id;
	reg->char_id=char_id;

	//`global_reg_value` (`type`, `account_id`, `char_id`, `str`, `value`)
	switch (type) {
	case 3: //char reg
		sprintf(c->buf, "SELECT `str`, `value` FROM `%s` WHERE `type`=3 AND `char_id`='%d'",reg_db, char_id);
	break;
	case 2: //account reg
		sprintf(c->buf, "SELECT `str`, `value` FROM `%s` WHERE `type`=2 AND `account_id`='%d'",reg_db, account_id);
	break;
	default: // type 1 (##) is the login server's work
		return 0;
	}
	if (CSQL_QUERY(c))
		return 0;
	res = mysql_store_result(c->h);
	if (res == NULL) {
		if (c->capture)
			snprintf(c->err, sizeof(c->err), "%s (at %s:%d - %s)", mysql_error(c->h), __FILE__, __LINE__, c->buf);
		else
			ShowSQL("DB error - %s\n",mysql_error(c->h));
		return 0;
	}

	for(j=0; j < MAX_REG_NUM && (row = mysql_fetch_row(res)); j++){
		safestrncpy(reg->reg[j].str, row[0], sizeof(reg->reg[j].str));
		safestrncpy(reg->reg[j].value, row[1], sizeof(reg->reg[j].value));
	}
	mysql_free_result(res);
	reg->reg_num=j;
	return 1;
}

int inter_accreg_fromsql(int account_id,int char_id, struct accreg *reg, int type)
{
	return reg != NULL && accreg_load_core(csql_main(), account_id, char_id, reg, type);
}

// [cread] on the read thread
static int accreg_read_work(struct csql* c, int kind, int key, void* data)
{
	int type = kind == CREAD_CHARREG ? 3 : 2;
	return accreg_load_core(c, type == 2 ? key : 0, type == 3 ? key : 0, (struct accreg*)data, type) ? 0 : 1;
}

static void mapif_account_reg_send(int fd, int account_id, int char_id, int type, const struct accreg* reg);
static void accreg_read_reply(int fd, int account_id, int char_id, int kind, const void* data)
{
	mapif_account_reg_send(fd, account_id, char_id, kind == CREAD_CHARREG ? 3 : 2, (const struct accreg*)data);
}

// Initialize
int inter_accreg_sql_init(void)
{
	CREATE(accreg_pt, struct accreg, 1);
	accreg_pending_db[0] = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_BASE,sizeof(int));
	accreg_pending_db[1] = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_BASE,sizeof(int));
	accreg_queued_db[0] = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_BASE,sizeof(int));
	accreg_queued_db[1] = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_BASE,sizeof(int));
	{
		struct cread_def d = { "character variables", sizeof(struct accreg), 30, accreg_read_work, accreg_newest, accreg_read_reply, NULL, NULL };
		cread_register(CREAD_CHARREG, &d);
		d.name = "account variables";
		cread_register(CREAD_ACCREG, &d);
	}
	add_timer_func_list(accreg_pending_timer, "accreg_pending_timer");
	add_timer_interval(gettick() + 10*1000, accreg_pending_timer, 0, 0, 10*1000);
	return 0;

}
#endif //TXT_SQL_CONVERT

/*==========================================
 * read config file
 *------------------------------------------*/
static int inter_config_read(const char* cfgName)
{
	int i;
	char line[1024], w1[1024], w2[1024];
	FILE* fp;

	fp = fopen(cfgName, "r");
	if(fp == NULL) {
		ShowError("file not found: %s\n", cfgName);
		return 1;
	}

	ShowInfo("reading file %s...\n", cfgName);

	while(fgets(line, sizeof(line), fp))
	{
		i = sscanf(line, "%[^:]: %[^\r\n]", w1, w2);
		if(i != 2)
			continue;

		if(!strcmpi(w1,"char_server_ip")) {
			strcpy(char_server_ip,w2);
			ShowStatus ("set char_server_ip : %s\n", w2);
		} else
		if(!strcmpi(w1,"char_server_port")) {
			char_server_port = atoi(w2);
			ShowStatus ("set char_server_port : %s\n", w2);
		} else
		if(!strcmpi(w1,"char_server_id")) {
			strcpy(char_server_id,w2);
			ShowStatus ("set char_server_id : %s\n", w2);
		} else
		if(!strcmpi(w1,"char_server_pw")) {
			strcpy(char_server_pw,w2);
			ShowStatus ("set char_server_pw : %s\n", w2);
		} else
		if(!strcmpi(w1,"char_server_db")) {
			strcpy(char_server_db,w2);
			ShowStatus ("set char_server_db : %s\n", w2);
		} else
		if(!strcmpi(w1,"default_codepage")) {
			strcpy(default_codepage,w2);
			ShowStatus ("set default_codepage : %s\n", w2);
		}
		//Logins information to be read from the inter_athena.conf
		//for character deletion (checks email in the loginDB)
		else
		if(!strcmpi(w1,"login_server_ip")) {
			strcpy(login_server_ip, w2);
			ShowStatus ("set login_server_ip : %s\n", w2);
		} else
		if(!strcmpi(w1,"login_server_port")) {
			login_server_port = atoi(w2);
			ShowStatus ("set login_server_port : %s\n", w2);
		} else
		if(!strcmpi(w1,"login_server_id")) {
			strcpy(login_server_id, w2);
			ShowStatus ("set login_server_id : %s\n", w2);
		} else
		if(!strcmpi(w1,"login_server_pw")) {
			strcpy(login_server_pw, w2);
			ShowStatus ("set login_server_pw : %s\n", w2);
		} else
		if(!strcmpi(w1,"login_server_db")) {
			strcpy(login_server_db, w2);
			ShowStatus ("set login_server_db : %s\n", w2);
		}
#ifndef TXT_SQL_CONVERT
		else if(!strcmpi(w1,"party_share_level"))
			party_share_level = atoi(w2);
		else if(!strcmpi(w1,"log_inter"))
			log_inter = atoi(w2);
		else if(!strcmpi(w1,"main_chat_nick"))
			strcpy(main_chat_nick, w2);
		else if(!strcmpi(w1,"guild_storage_lock"))
			guild_storage_lock = atoi(w2);
#endif //TXT_SQL_CONVERT
		else if(!strcmpi(w1,"import"))
			inter_config_read(w2);
	}
	fclose(fp);

	ShowInfo ("done reading %s.\n", cfgName);

	return 0;
}
#ifndef TXT_SQL_CONVERT

// Save interlog into sql
int inter_log(char* fmt, ...)
{
	char str[255];
	char temp_str[510]; //Needs be twice as long as str[] //Skotlex
	va_list ap;
	va_start(ap,fmt);

	vsnprintf(str,sizeof(str),fmt,ap);
	sprintf(tmp_sql,"INSERT INTO `%s` (`time`, `log`) VALUES (NOW(),  '%s')",interlog_db, jstrescapecpy(temp_str,str));
	inter_write(tmp_sql); // [dbasync]

	va_end(ap);
	return 0;
}

/*=============================================
 * Does a mysql_ping to all connection handles
 *---------------------------------------------*/
int inter_sql_ping(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	ShowInfo("Pinging SQL server to keep connection alive...\n");
	mysql_ping(&mysql_handle);
	if(char_gm_read)
		mysql_ping(&lmysql_handle);
	return 0;
}


int sql_ping_init(void)
{
	int connection_timeout, connection_ping_interval;

	// set a default value first
	connection_timeout = 28800; // 8 hours

	// ask the mysql server for the timeout value
	if (!mysql_query(&mysql_handle, "SHOW VARIABLES LIKE 'wait_timeout'")
	&& (sql_res = mysql_store_result(&mysql_handle)) != NULL) {
		sql_row = mysql_fetch_row(sql_res);
		if (sql_row)
			connection_timeout = atoi(sql_row[1]);
		if (connection_timeout < 60)
			connection_timeout = 60;
		mysql_free_result(sql_res);
	}

	// establish keepalive -- ping at half the timeout (see login sql_ping_init). (S.)
	connection_ping_interval = connection_timeout / 2;
	add_timer_func_list(inter_sql_ping, "inter_sql_ping");
	add_timer_interval(gettick() + connection_ping_interval*1000, inter_sql_ping, 0, 0, connection_ping_interval*1000);

	return 0;
}

#endif //TXT_SQL_CONVERT

#ifndef TXT_SQL_CONVERT
// [dbasync] Writes the char-server does not need an answer to (charlog, the guild tables) go to a writer thread with its
// own connection, so a slow DB does not stop the main loop (S. 2026-11-28). FIFO: they reach the DB in the order
// queued. Code that reads or rewrites those tables directly calls inter_write_sync() first.
#define INTER_ADB_FLUSH_SEC 2
static AsyncDB* inter_adb = NULL;

void inter_write(const char* sql)
{
	if (inter_adb && async_db_submit(inter_adb, sql))
		return;
	if (mysql_query(&mysql_handle, sql)) { // no writer (or its queue is full): here, as before
		ShowSQL("DB error - %s\n", mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %.1800s\n", __FILE__, __LINE__, sql);
	}
}

void inter_write_sync(void)
{
	if (inter_adb && !async_db_sync(inter_adb, 30))
		ShowWarning("[dbasync] the queued writes did not reach the DB within 30 s, going on without them.\n");
}

int inter_write_threaded(void)
{
	return inter_adb == NULL || async_db_threaded(inter_adb);
}

int inter_write_sync_any(int timeout_sec)
{
	return inter_adb == NULL || async_db_sync(inter_adb, timeout_sec);
}
#endif

// initialize
int inter_init_sql(const char *file)
{
	//int i;

	ShowInfo ("interserver initialize...\n");
	inter_config_read(file);

	//DB connection initialized
	mysql_init(&mysql_handle);
	{ my_bool reconnect = 1; mysql_options(&mysql_handle, MYSQL_OPT_RECONNECT, &reconnect); }  // auto-reconnect dropped idle conn (S.)
	ShowInfo("Connect Character DB server.... (Character Server)\n");
	if(!mysql_real_connect(&mysql_handle, char_server_ip, char_server_id, char_server_pw,
		char_server_db ,char_server_port, (char *)NULL, 0)) {
			//pointer check
			ShowFatalError("%s\n",mysql_error(&mysql_handle));
			exit(1);
	}
#ifndef TXT_SQL_CONVERT
	else if (inter_sql_test()) {
		ShowStatus("Connect Success! (Character Server)\n");
	}

	if(char_gm_read) {
		mysql_init(&lmysql_handle);
		{ my_bool reconnect = 1; mysql_options(&lmysql_handle, MYSQL_OPT_RECONNECT, &reconnect); }  // auto-reconnect (S.)
		ShowInfo("Connect Character DB server.... (login server)\n");
		if(!mysql_real_connect(&lmysql_handle, login_server_ip, login_server_id, login_server_pw,
			login_server_db ,login_server_port, (char *)NULL, 0)) {
				//pointer check
				ShowFatalError("%s\n",mysql_error(&lmysql_handle));
				exit(1);
		}else {
			ShowStatus ("Connect Success! (Login Server)\n");
		}
	}
#endif //TXT_SQL_CONVERT
	if(strlen(default_codepage) > 0 ) {
		sprintf( tmp_sql, "SET NAMES %s", default_codepage );
		if (mysql_query(&mysql_handle, tmp_sql)) {
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		}
#ifndef TXT_SQL_CONVERT
		if(char_gm_read)
			if (mysql_query(&lmysql_handle, tmp_sql)) {
				ShowSQL("DB error - %s\n",mysql_error(&lmysql_handle));
				ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
			}
#endif //TXT_SQL_CONVERT
	}
#ifndef TXT_SQL_CONVERT
	inter_adb = async_db_create("char", char_server_ip, char_server_id, char_server_pw, char_server_db, char_server_port,
		default_codepage, INTER_ADB_FLUSH_SEC); // NULL: inter_write runs the queries here
	async_db_set_group(inter_adb, 32); // 220 a second by itself, not enough when 50000 players come online at once
#endif

#ifndef TXT_SQL_CONVERT
	wis_db = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_RELEASE_DATA,sizeof(int));
	char_idcompact_run(); // [idcompact] dense ids, before any guild/party/pet... is loaded and before anyone connects
	inter_guild_sql_init();
	inter_storage_sql_init();
	inter_party_sql_init();
	inter_pet_sql_init();
	inter_homunculus_sql_init(); // albator
	inter_mercenary_sql_init();	// [Backport] hired mercenary soldier
	inter_quest_sql_init();
	inter_achievement_sql_init();
	inter_accreg_sql_init();

	sql_ping_init();
#endif //TXT_SQL_CONVERT
	return 0;
}
#ifndef TXT_SQL_CONVERT

int inter_sql_test (void)
{
	const char fields[][24] = {
		"father",	// version 1363
		"fame",		// version 1491
	};	
	char buf[1024] = "";
	int i;

	sprintf(tmp_sql, "EXPLAIN `%s`",char_db);
	if (mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	sql_res = mysql_store_result(&mysql_handle);
	// store DB fields
	if (sql_res) {
		while((sql_row = mysql_fetch_row(sql_res))) {
			strcat (buf, sql_row[0]);
			strcat (buf, " ");
		}
	}

	// check DB strings
	for (i = 0; i < (int)(sizeof(fields) / sizeof(fields[0])); i++) {
		if(!strstr(buf, fields[i])) {
			ShowSQL ("Field `%s` not be found in `%s`. Consider updating your database!\n", fields[i], char_db);
			exit(1);
		}
	}

	mysql_free_result(sql_res);

	return 1;
}

// finalize
void inter_final(void)
{
	wis_db->destroy(wis_db, NULL);

	// a last try for variable saves that failed (each failure is logged)
	accreg_pending_db[0]->foreach(accreg_pending_db[0], accreg_pending_final_sub, 2);
	accreg_pending_db[1]->foreach(accreg_pending_db[1], accreg_pending_final_sub, 3);
	accreg_pending_db[0]->destroy(accreg_pending_db[0], NULL);
	accreg_pending_db[1]->destroy(accreg_pending_db[1], NULL);
	accreg_queued_db[0]->destroy(accreg_queued_db[0], NULL);
	accreg_queued_db[1]->destroy(accreg_queued_db[1], NULL);

	inter_guild_sql_final();
	inter_storage_sql_final();
	inter_party_sql_final();
	inter_pet_sql_final();
	inter_homunculus_sql_final();	//[orn]
	inter_mercenary_sql_final();	// [Backport] hired mercenary soldier
	async_db_destroy(inter_adb); // [dbasync] after the last guild saves above: writes the queue, joins the writer
	inter_adb = NULL;

	if (accreg_pt) aFree(accreg_pt);
	return;
}

int inter_mapif_init(int fd)
{
	inter_guild_mapif_init(fd);

	return 0;
}


//--------------------------------------------------------

// GM message sending
int mapif_GMmessage(unsigned char *mes, int len, unsigned long color, int sfd)
{
	unsigned char buf[2048];

	if (len > 2048) len = 2047; //Make it fit to avoid crashes. [Skotlex]
	WBUFW(buf,0) = 0x3800;
	WBUFW(buf,2) = len;
	WBUFL(buf,4) = color;
	memcpy(WBUFP(buf,8), mes, len - 8);
	mapif_sendallwos(sfd, buf, len);
	return 0;
}

// Wis sending
int mapif_wis_message(struct WisData *wd)
{
	unsigned char buf[2048];
	if (wd->len > 2047-56) wd->len = 2047-56; //Force it to fit to avoid crashes. [Skotlex]

	WBUFW(buf, 0) = 0x3801;
	WBUFW(buf, 2) = 56 +wd->len;
	WBUFL(buf, 4) = wd->id;
	memcpy(WBUFP(buf, 8), wd->src, NAME_LENGTH);
	memcpy(WBUFP(buf,32), wd->dst, NAME_LENGTH);
	memcpy(WBUFP(buf,56), wd->msg, wd->len);
	wd->count = mapif_sendall(buf,WBUFW(buf,2));

	return 0;
}
// Wis sending result
int mapif_wis_end(struct WisData *wd,int flag)
{
	unsigned char buf[27];

	WBUFW(buf, 0)=0x3802;
	memcpy(WBUFP(buf, 2),wd->src,24);
	WBUFB(buf,26)=flag;
	mapif_send(wd->fd,buf,27);
//	printf("inter server wis_end %d\n",flag);
	return 0;
}

int mapif_account_reg(int fd,unsigned char *src)
{
//	unsigned char buf[WBUFW(src,2)]; <- Hey, can this really be done? [Skotlex]
	unsigned char *buf = aCalloc(1,WBUFW(src,2)); // [Lance] - Skot... Dynamic allocation is better :D
	memcpy(WBUFP(buf,0),src,WBUFW(src,2));
	WBUFW(buf, 0)=0x3804;
	mapif_sendallwos(fd, buf, WBUFW(buf,2));
	aFree(buf);
	return 0;
}

static void mapif_account_reg_send(int fd, int account_id, int char_id, int type, const struct accreg* reg)
{
	int i, p = 13;
	// Room for every variable (at most 13 + 96*288 bytes): the reply used to stop at 5000 bytes, and the
	// map-server's next save then deleted the variables it never got.
	WFIFOHEAD(fd, 13 + MAX_REG_NUM*(sizeof(reg->reg[0].str)+sizeof(reg->reg[0].value)));
	WFIFOW(fd,0)=0x3804;
	WFIFOL(fd,4)=account_id;
	WFIFOL(fd,8)=char_id;
	WFIFOB(fd,12)=type;
	for (i = 0; i < reg->reg_num; i++) {
		p+= sprintf((char*)WFIFOP(fd,p), "%s", reg->reg[i].str)+1; //We add 1 to consider the '\0' in place.
		p+= sprintf((char*)WFIFOP(fd,p), "%s", reg->reg[i].value)+1;
	}
	WFIFOW(fd,2)=p;
	WFIFOSET(fd,WFIFOW(fd,2));
}

// Send the requested account_reg
int mapif_account_reg_reply(int fd,int account_id,int char_id, int type)
{
	struct accreg *reg=accreg_pt;
	if (type != 2 && type != 3)
		return 0;
	if (cread_request(type == 3 ? CREAD_CHARREG : CREAD_ACCREG, type == 3 ? char_id : account_id, fd, account_id, char_id))
		return 0; // [cread] answered from the read thread
	if (!csave_wait_account(account_id)) // [csave] their queued saves first
		return 0;
	if (!accreg_pending_flush(type, type == 3 ? char_id : account_id)) // a failed save of these variables must reach the DB before they are read
		return 0; // still failing: no reply, as for a read error
	if (!inter_accreg_fromsql(account_id,char_id,reg,type))
		return 0; // DB error: no reply, so the map-server keeps refusing changes instead of saving over the stored ones
	mapif_account_reg_send(fd, account_id, char_id, type, reg);
	return 0;
}

int mapif_send_gmaccounts()
{
	int i, len = 4;
	unsigned char buf[32000];

	// forward the gm accounts to the map server
	len = 4;
	WBUFW(buf,0) = 0x2b15;

	for(i = 0; i < GM_num; i++) {
		WBUFL(buf,len) = gm_account[i].account_id;
		WBUFB(buf,len+4) = (uint8)gm_account[i].level;
		len += 5;
	}
	WBUFW(buf,2) = len;
	mapif_sendall(buf, len);

	return 0;
}

//Sends the current max account/char id to map server [Skotlex]
void mapif_send_maxid(int account_id, int char_id)
{
	unsigned char buf[12];

	WBUFW(buf,0) = 0x2b07;
	WBUFL(buf,2) = account_id;
	WBUFL(buf,6) = char_id;
	mapif_sendall(buf, 10);
}

//Request to kick char from a certain map server. [Skotlex]
int mapif_disconnectplayer(int fd, int account_id, int char_id, int reason)
{
	if (fd >= 0)
	{
		WFIFOHEAD(fd,7);
		WFIFOW(fd,0) = 0x2b1f;
		WFIFOL(fd,2) = account_id;
		WFIFOB(fd,6) = reason;
		WFIFOSET(fd,7);
		return 0;
	}
	return -1;
}

//--------------------------------------------------------

// Existence check of WISP data
int check_ttl_wisdata_sub(DBKey key, void *data, va_list ap)
{
	t_tick tick;
	struct WisData *wd = (struct WisData *)data;
	tick = va_arg(ap, t_tick);

	if (DIFF_TICK(tick, wd->tick) > WISDATA_TTL && wis_delnum < WISDELLIST_MAX)
		wis_dellist[wis_delnum++] = wd->id;

	return 0;
}

int check_ttl_wisdata(void)
{
	t_tick tick = gettick();
	int i;

	do {
		wis_delnum = 0;
		wis_db->foreach(wis_db, check_ttl_wisdata_sub, tick);
		for(i = 0; i < wis_delnum; i++) {
			struct WisData *wd = idb_get(wis_db, wis_dellist[i]);
			ShowWarning("inter: wis data id=%d time out : from %s to %s\n", wd->id, wd->src, wd->dst);
			// removed. not send information after a timeout. Just no answer for the player
			//mapif_wis_end(wd, 1); // flag: 0: success to send wisper, 1: target character is not loged in?, 2: ignored by target
			idb_remove(wis_db, wd->id);
		}
	} while(wis_delnum >= WISDELLIST_MAX);

	return 0;
}

//--------------------------------------------------------

// GM message sending
int mapif_parse_GMmessage(int fd)
{
	mapif_GMmessage(RFIFOP(fd,8), RFIFOW(fd,2), RFIFOL(fd,4), fd);
	return 0;
}


// [cread] Does the character a whisper is for exist? Asked on the read pool; the answers are used in the order the
// whispers came, so that two of one player do not change places.
struct wis_ask {
	struct wis_ask* next;
	int fd, ready, found;
	unsigned int conn;
	char name[NAME_LENGTH];		// as the client wrote it, then as it is in the DB
	struct WisData* wd;
};
static struct wis_ask *wis_first = NULL, *wis_last = NULL;

static void wis_ask_work(MYSQL* conn, void* ctx)
{
	struct wis_ask* a = (struct wis_ask*)ctx;
	char q[512], t_name[NAME_LENGTH*2];
	MYSQL_RES* res;
	MYSQL_ROW row;
	a->found = 0; // so it is after a DB error: "not logged in"
	if (conn == NULL)
		return;
	snprintf(q, sizeof(q), "SELECT `name` FROM `%s` WHERE `name`='%s'", char_db, jstrescapecpy(t_name, a->name));
	if (mysql_query(conn, q) || (res = mysql_store_result(conn)) == NULL)
		return;
	if ((row = mysql_fetch_row(res)) != NULL) {
		safestrncpy(a->name, row[0], NAME_LENGTH);
		a->found = 1;
	}
	mysql_free_result(res);
}

static void wis_ask_done(void* ctx)
{
	static int wisid = 0;
	struct wis_ask* a = (struct wis_ask*)ctx;
	a->ready = 1;
	while ((a = wis_first) != NULL && a->ready) {
		struct WisData* wd = a->wd;
		if ((wis_first = a->next) == NULL)
			wis_last = NULL;
		if (!cread_conn_alive(a->fd, a->conn))
			aFree(wd); // the map-server is gone
		else if (!a->found || strcmp(wd->src, a->name) == 0) { // nobody of that name, or the sender
			mapif_wis_end(wd, 1); // flag: 0: success to send wisper, 1: target character is not loged in?, 2: ignored by target
			aFree(wd);
		} else { // Character exists. So, ask all map-servers
			check_ttl_wisdata(); // Whether the failure of previous wisp/page transmission (timeout)
			wd->id = ++wisid;
			wd->tick = gettick();
			idb_put(wis_db, wd->id, wd);
			mapif_wis_message(wd);
		}
		aFree(a);
	}
}

// Wisp/page request to send
int mapif_parse_WisRequest(int fd)
{
	struct WisData* wd;
	struct wis_ask* a;

	if ( fd <= 0 ) {return 0;} // check if we have a valid fd

	if (RFIFOW(fd,2)-52 >= sizeof(wd->msg)) {
		ShowWarning("inter: Wis message size too long.\n");
		return 0;
	} else if (RFIFOW(fd,2)-52 <= 0) { // normaly, impossible, but who knows...
		ShowError("inter: Wis message doesn't exist.\n");
		return 0;
	}
	CREATE(wd, struct WisData, 1);
	wd->fd = fd;
	wd->len= RFIFOW(fd,2)-52;
	safestrncpy((char*)wd->src, (char*)RFIFOP(fd, 4), NAME_LENGTH);
	safestrncpy((char*)wd->dst, (char*)RFIFOP(fd,28), NAME_LENGTH); //Received name may be too large and not contain \0! [Skotlex]
	memcpy(wd->msg, RFIFOP(fd,52), wd->len);
	CREATE(a, struct wis_ask, 1);
	a->fd = fd;
	a->conn = cread_conn(fd);
	a->wd = wd;
	memcpy(a->name, wd->dst, NAME_LENGTH);
	if (wis_last)
		wis_last->next = a;
	else
		wis_first = a;
	wis_last = a;
	cread_task(CREAD_TASK_LOOKUP, a, wis_ask_work, wis_ask_done);
	return 0;
}


// Wisp/page transmission result
int mapif_parse_WisReply(int fd)
{
	int id, flag;
	struct WisData *wd;

	id = RFIFOL(fd,2);
	flag = RFIFOB(fd,6);
	wd = idb_get(wis_db, id);
	if (wd == NULL)
		return 0;	// This wisp was probably suppress before, because it was timeout of because of target was found on another map-server

	if ((--wd->count) <= 0 || flag != 1) {
		mapif_wis_end(wd, flag); // flag: 0: success to send wisper, 1: target character is not loged in?, 2: ignored by target
		idb_remove(wis_db, id);
	}

	return 0;
}

// Received wisp message from map-server for ALL gm (just copy the message and resends it to ALL map-servers)
int mapif_parse_WisToGM(int fd)
{
	unsigned char buf[2048]; // 0x3003/0x3803 <packet_len>.w <wispname>.24B <min_gm_level>.w <message>.?B

	if (RFIFOW(fd,2) > sizeof(buf)) {
		ShowWarning("inter: a whisper to the GMs is too long (%d), dropped.\n", RFIFOW(fd,2));
		return 0;
	}
	memcpy(WBUFP(buf,0), RFIFOP(fd,0), RFIFOW(fd,2));
	WBUFW(buf, 0) = 0x3803;
	mapif_sendall(buf, RFIFOW(fd,2));

	return 0;
}

// Save account_reg into sql (type=2)
int mapif_parse_Registry(int fd)
{
	int j,p, max;
	struct accreg *reg=accreg_pt;

	memset(accreg_pt,0,sizeof(struct accreg));
	switch (RFIFOB(fd, 12)) {
	case 3: //Character registry
		max = GLOBAL_REG_NUM;
	break;
	case 2: //Account Registry
		max = ACCOUNT_REG_NUM;
	break;
	case 1: //Account2 registry, must be sent over to login server.
		return save_accreg2(RFIFOP(fd,4), RFIFOW(fd,2)-4);
	default:
		return 1;
	}
	for (j = 0, p = 13; j < max && regparse_next((const char*)RFIFOP(fd,0), RFIFOW(fd,2), &p,
		reg->reg[j].str, sizeof(reg->reg[j].str), reg->reg[j].value, sizeof(reg->reg[j].value)); j++);
	reg->reg_num=j;

	// [csave] on the save lane; a read of these variables waits for it (mapif_account_reg_reply)
	inter_accreg_save_async(RFIFOL(fd,4), RFIFOL(fd,8), reg, RFIFOB(fd,12));
	mapif_account_reg(fd,RFIFOP(fd,0));	// Send updated accounts to other map servers.
	return 0;
}

// Request the value of all registries.
int mapif_parse_RegistryRequest(int fd)
{
	//Load Char Registry
	if (RFIFOB(fd,12)) mapif_account_reg_reply(fd,RFIFOL(fd,2),RFIFOL(fd,6),3);
	//Load Account Registry
	if (RFIFOB(fd,11)) mapif_account_reg_reply(fd,RFIFOL(fd,2),RFIFOL(fd,6),2);
	//Ask Login Server for Account2 values.
	if (RFIFOB(fd,10)) request_accreg2(RFIFOL(fd,2),RFIFOL(fd,6)-2);
	return 1;
}

static void mapif_namechange_ack(int fd, int account_id, int char_id, int type, int flag, char *name)
{
	WFIFOHEAD(fd, NAME_LENGTH+13);
	WFIFOW(fd, 0) = 0x3806;
	WFIFOL(fd, 2) = account_id;
	WFIFOL(fd, 6) = char_id;
	WFIFOB(fd,10) = type;
	WFIFOB(fd,11) = flag;
	memcpy(WFIFOP(fd, 12), name, NAME_LENGTH);
	WFIFOSET(fd, NAME_LENGTH+13);
}

int mapif_parse_NameChangeRequest(int fd)
{
	int account_id, char_id, type;
	char* name;
	char newname[NAME_LENGTH];
	int i;

	account_id = RFIFOL(fd,2);
	char_id = RFIFOL(fd,6);
	type = RFIFOB(fd,10);
	// The 24-byte name is what the player typed and need not end in a NUL. The ack below hands it back to the
	// map-server, which stores those 24 bytes as the pet's / homunculus' name, so terminate it here.
	safestrncpy(newname, (char*)RFIFOP(fd,11), NAME_LENGTH);
	name = newname;

	// Check Authorised letters/symbols in the name
	if (char_name_option == 1) { // only letters/symbols in char_name_letters are authorised
		for (i = 0; i < NAME_LENGTH && name[i]; i++)
		if (strchr(char_name_letters, name[i]) == NULL) {
			mapif_namechange_ack(fd, account_id, char_id, type, 0, name);
			return 0;
		}
	} else if (char_name_option == 2) { // letters/symbols in char_name_letters are forbidden
		for (i = 0; i < NAME_LENGTH && name[i]; i++)
		if (strchr(char_name_letters, name[i]) != NULL) {
			mapif_namechange_ack(fd, account_id, char_id, type, 0, name);
			return 0;
		}
	}
	//TODO: type holds the type of object to rename.
	//If it were a player, it needs to have the guild information and db information
	//updated here, because changing it on the map won't make it be saved [Skotlex]

	//name allowed.
	mapif_namechange_ack(fd, account_id, char_id, type, 1, name);
	return 0;
}

//--------------------------------------------------------
int inter_parse_frommap(int fd)
{
	int cmd;
	int len = 0;
	cmd = RFIFOW(fd,0);
	// interI
	if(cmd < 0x3000 || cmd >= 0x3000 + ARRAYLENGTH(inter_recv_packet_length) || inter_recv_packet_length[cmd - 0x3000] == 0)
		return 0;

	// pPbg
	if((len = inter_check_length(fd, inter_recv_packet_length[cmd - 0x3000])) == 0)
		return 2;

	switch(cmd) {
	case 0x3000: mapif_parse_GMmessage(fd); break;
	case 0x3001: mapif_parse_WisRequest(fd); break;
	case 0x3002: mapif_parse_WisReply(fd); break;
	case 0x3003: mapif_parse_WisToGM(fd); break;
	case 0x3004: mapif_parse_Registry(fd); break;
	case 0x3005: mapif_parse_RegistryRequest(fd); break;
	case 0x3006: mapif_parse_NameChangeRequest(fd); break;
	default:
		if(  inter_party_parse_frommap(fd)
		  || inter_guild_parse_frommap(fd)
		  || inter_storage_parse_frommap(fd)
		  || inter_pet_parse_frommap(fd)
		  || inter_homunculus_parse_frommap(fd)
		  || inter_quest_parse_frommap(fd)
		  || inter_achievement_parse_frommap(fd)
		  || inter_mercenary_parse_frommap(fd)	// [Backport] hired mercenary soldier
		   )
			break;
		else
			return 0;
	}

	RFIFOSKIP(fd, len);
	return 1;
}

// RFIFO check
int inter_check_length(int fd, int length)
{
	if(length == -1) {	// v-len packet
		if(RFIFOREST(fd) < 4)	// packet not yet
			return 0;
		length = RFIFOW(fd, 2);
	}

	if((int)RFIFOREST(fd) < length)	// packet not yet
		return 0;

	return length;
}
#endif //TXT_SQL_CONVERT
