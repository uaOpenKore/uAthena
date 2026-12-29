// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#include "../common/sqlid.h"
#include "../common/timer.h"
#include "../common/playlimit.h"
#include "../common/attacklog.h"
#include "../common/loginask.h"
#include "onlinestat.h"
#include "../common/cbasetypes.h"
#include "../common/mmo.h"
#include "../common/db.h"
#include "../common/malloc.h"
#include "../common/showmsg.h"
#include "../common/strlib.h"
#include "../common/utils.h"

#include "inter.h"
#include "int_guild.h"
#include "int_homun.h"
#include "int_mercenary.h"	// [Backport] hired mercenary soldier
#include "int_storage.h"
#include "itemdb.h"
#include "char_archive.h"
#include "char_idcompact.h"
#include "char_webstorage.h"
#include "char_rental.h"
#include "char.h"
#include "char_async_load.h"	// async character-load lane (auth-resilience)
#include "char_read.h"
#include "char_save.h"	// [csave] saves on their own DB connection
#include "char_snap.h"

#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <time.h>
#include <signal.h>
#include <fcntl.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

// private declarations
#define CHAR_CONF_NAME	"conf/char_athena.conf"
#define LAN_CONF_NAME	"conf/subnet_athena.conf"
#define SQL_CONF_NAME	"conf/inter_athena.conf"

char char_db[256] = "char";
// daily play-time limit (playlimit_init and the functions after it, below mmo_char_fromsql)
bool playlimit_on = false;
static int play_reset_date = 0;	// the date the current minutes belong to; 0 = limit off
static t_tick play_reset_tick = 0;	// monotonic time of the last reset
// [chardates] char.created / char.maxed (sql-files/upgrade_2026-11-28_char_dates.sql); off without the columns
static bool chardates_on = false;
#define CHARDATES_MAX_BASE 99
#define CHARDATES_MAX_JOB 70
void playlimit_stamp(struct mmo_charstatus* p);
char scdata_db[256] = "sc_data";
char cart_db[256] = "cart_inventory";
char inventory_db[256] = "inventory";
char charlog_db[256] = "charlog";
char storage_db[256] = "storage";
char interlog_db[256] = "interlog";
char reg_db[256] = "global_reg_value";
char skill_db[256] = "skill";
char memo_db[256] = "memo";
char quest_db[256] = "quest";
char guild_db[256] = "guild";
char guild_alliance_db[256] = "guild_alliance";
char guild_castle_db[256] = "guild_castle";
char guild_expulsion_db[256] = "guild_expulsion";
char guild_member_db[256] = "guild_member";
char guild_position_db[256] = "guild_position";
char guild_skill_db[256] = "guild_skill";
char guild_storage_db[256] = "guild_storage";
char party_db[256] = "party";
char pet_db[256] = "pet";
char friend_db[256] = "friends";
char hotkey_db[256] = "hotkey";

#ifndef TXT_SQL_CONVERT
static struct dbt *char_db_;

char db_path[1024] = "db";

int db_use_sqldbs;

char login_db[256] = "login";
char login_db_account_id[32] = "account_id";
char login_db_level[32] = "level";

int lowest_gm_level = 1;

struct mmo_map_server {
	uint32 ip;
	uint16 port;
	int users;
	unsigned short map[MAX_MAP_PER_SERVER];
} server[MAX_MAP_SERVERS];
int server_fd[MAX_MAP_SERVERS];

int login_fd, char_fd;
char userid[24];
char passwd[24];
char server_name[20];
char wisp_server_name[NAME_LENGTH] = "Server";
char login_ip_str[128];
uint32 login_ip = 0;
uint16 login_port = 6900;
char char_ip_str[128];
uint32 char_ip = 0;
char bind_ip_str[128];
uint32 bind_ip = INADDR_ANY;
uint16 char_port = 6121;
int char_maintenance = 0;
int char_new = 1;
int char_new_display = 0;

int name_ignoring_case = 0; // Allow or not identical name for characters but with a different case by [Yor]
int char_name_option = 0; // Option to know which letters/symbols are authorised in the name of a character (0: all, 1: only those in char_name_letters, 2: all EXCEPT those in char_name_letters) by [Yor]
char unknown_char_name[NAME_LENGTH] = "Unknown"; // Name to use when the requested name cannot be determined
#define TRIM_CHARS "\032\t\x0A\x0D " //The following characters are trimmed regardless because they cause confusion and problems on the servers. [Skotlex]
char char_name_letters[1024] = ""; // list of letters/symbols used to authorise or not a name of a character. by [Yor]
bool char_rename = true;

int char_per_account = 0; //Maximum charas per account (default unlimited) [Sirius]
int char_del_level = 0; //From which level u can delete character [Lupus]

int log_char = 1;	// loggin char or not [devil]
int log_inter = 1;	// loggin inter or not [devil]

#ifdef TXT_SQL_CONVERT
int save_log = 0; //Have the logs be off by default when converting
#else
int save_log = 1;
#endif

//These are used to aid the map server in identifying valid clients. [Skotlex]
static int max_account_id = DEFAULT_MAX_ACCOUNT_ID, max_char_id = DEFAULT_MAX_CHAR_ID;
static int online_check = 1; //If one, it won't let players connect when their account is already registered online and will send the relevant map server a kick user request. [Skotlex]

// Advanced subnet check [LuzZza]
struct _subnet {
	uint32 subnet;
	uint32 mask;
	uint32 char_ip;
	uint32 map_ip;
} subnet[16];
int subnet_count = 0;

struct char_session_data{
	int account_id, login_id1, login_id2, sex;
	int found_char[MAX_CHARS]; // the characters of the account, in no order
	int slot_char[MAX_CHARS];  // char_id by slot, 0 = empty
	char email[40]; // e-mail (default: a@a.com) by [Yor]
	int connect_until_time; // # of seconds 1/1/1970 (timestamp): Validity limit of the account (0 = unlimited)
	t_tick save_wait_tick; // [csave] when char_auth_ok started holding this login for the account's queued saves (0 = not held)
	t_tick auth_wait_tick; // [auth-queue] when char_auth_ok started holding this login because the account was still online (0 = not held)
	int auth_wait_tid;           // [auth-queue] pending re-check of a held login (char_auth_wait_timer), INVALID_TIMER if none
	unsigned authed : 1;         // [auth-queue] char_auth_ok let this login through (char list sent)
	unsigned char_load_pending : 1; // a char-select (0x66) load runs on the async lane: this session's next packets
	                                // wait for it, in order, as with the old synchronous load (parse_char)
	int save_sel_slot;           // [csave] slot+1 of a select held until the account's queued saves are written (0 = none)
	t_tick save_sel_tick;        // when that began
	int at_sel_slot;             // [autotrade] slot+1 of a select held while that character's shop leaves the map (0 = none)
	t_tick at_sel_tick;          // [autotrade] when that hold started
};

#define AUTH_FIFO_SIZE 256
struct {
	int account_id, char_id, login_id1, login_id2;
	uint32 ip;
	int delflag;
	int sex;
	int connect_until_time; // # of seconds 1/1/1970 (timestamp): Validity limit of the account (0 = unlimited)
} auth_fifo[AUTH_FIFO_SIZE];
int auth_fifo_pos = 0;
static struct loginask_queue login_asked; // [loginask] 0x2712 sent, 0x2713 not here yet

struct mmo_charstatus char_dat;
int char_num, char_max;
int max_connect_user = 0;
int gm_allow_level = 99;
int autosave_interval = DEFAULT_AUTOSAVE_INTERVAL;
int start_zeny = 0;
int start_weapon = 1201;
int start_armor = 2301;
int guild_exp_rate = 100;

//Custom limits for the fame lists. [Skotlex]
int fame_list_size_chemist = MAX_FAME_LIST;
int fame_list_size_smith = MAX_FAME_LIST;
int fame_list_size_taekwon = MAX_FAME_LIST;

// Char-server-side stored fame lists [DracoRPG]
struct fame_list smith_fame_list[MAX_FAME_LIST];
struct fame_list chemist_fame_list[MAX_FAME_LIST];
struct fame_list taekwon_fame_list[MAX_FAME_LIST];

// check for exit signal
// 0 is saving complete
// other is char_id
unsigned int save_flag = 0;

// Initial position (it's possible to set it in conf file)
struct point start_point = { 0, 53, 111 };

bool char_gm_read = false;
struct gm_account *gm_account = NULL;
int GM_num = 0;

int console = 0;

//Structure for holding in memory which characters are online on the map servers connected.
struct online_char_data {
	int account_id;
	int char_id;
	int fd;
	int waiting_disconnect;
	short server;
	t_tick confirm_tick; // (B3) last time a map-server's online-list (0x2aff) or set_char_online confirmed this char; 0 = never
	bool autotrade; // [autotrade] an autotrade shop: taken (its owner's login removes it first) but not online
};

// [metrics] SAVEMETRIC: map-server saves over 10 minutes (written, refused for an offline character, failed
// in SQL), the pending retries, and how long a final (logout) save takes; RELOGMETRIC: the accounts that select
// a character more than 10 times in an hour (bots in a reconnect loop).
static int savemetric_interval = 600, relogmetric_interval = 3600; // seconds (char_athena.conf)
static char map_server_ip_allow[256] = ""; // [s2s] more map-server addresses (char_athena.conf), besides this host
#define SM_SAMPLES 512
static int sm_final_ms[SM_SAMPLES];
static int sm_final_n = 0;
struct relog_count { int account_id; int n; uint32 ip; char name[NAME_LENGTH]; };
static struct dbt* relog_db = NULL;

static void savemetric_final(int ms)
{
	if (sm_final_n < SM_SAMPLES)
		sm_final_ms[sm_final_n++] = ms;
	else
		sm_final_ms[rand() % SM_SAMPLES] = ms; // keep a sample of a busy period
}

static int savemetric_cmp(const void* a, const void* b) { return *(const int*)a - *(const int*)b; }

static void relogmetric_count(int account_id, const char* name, uint32 ip)
{
	struct relog_count* c;
	if (!metrics_log || relog_db == NULL)
		return;
	if ((c = (struct relog_count*)idb_get(relog_db, account_id)) == NULL) {
		CREATE(c, struct relog_count, 1);
		c->account_id = account_id;
		idb_put(relog_db, account_id, c);
	}
	c->n++;
	c->ip = ip;
	safestrncpy(c->name, name, sizeof(c->name));
}

struct dbt *online_char_db; //Holds all online characters.

static void * create_online_char_data(DBKey key, va_list args)
{
	struct online_char_data* character;
	character = aCalloc(1, sizeof(struct online_char_data));
	character->account_id = key.i;
	character->char_id = -1;
	character->server = -1;
	character->fd = -1;
	character->waiting_disconnect = -1;
	character->confirm_tick = 0;
	return character;
}

static int chardb_waiting_disconnect(int tid, t_tick tick, intptr_t id, intptr_t data);

//-------------------------------------------------
// Set Character online/offline [Wizputer]
//-------------------------------------------------

static int char_is_online_sub(DBKey key, void* data, va_list ap)
{
	struct online_char_data* c = (struct online_char_data*)data;
	return c->char_id == va_arg(ap, int) && c->server > -1;
}

int char_is_online(int char_id)
{
	return online_char_db->foreach(online_char_db, char_is_online_sub, char_id) > 0;
}

void set_char_online(int map_id, int char_id, int account_id)
{
	struct online_char_data* character;

	if ( char_id != 99 ) {
		sprintf(tmp_sql, "UPDATE `%s` SET `online`='1' WHERE `char_id`='%d'",char_db,char_id);
		inter_write(tmp_sql); // [csave] queued: a save of this character in progress holds its row

		if (max_account_id < account_id || max_char_id < char_id)
		{	//Notify map-server of the new max IDs [Skotlex]
			if (account_id > max_account_id)
				max_account_id = account_id;
			if (char_id > max_char_id)
				max_char_id = char_id;
			mapif_send_maxid(max_account_id, max_char_id);
		}
	}

	character = idb_ensure(online_char_db, account_id, create_online_char_data);
	if (online_check && character->char_id != -1 && character->server > -1 && character->server != map_id)
	{
		//char == 99 <- Character logging in, so someone has logged in while one
		//char is still on map-server, so kick him out, but don't print "error"
		//as this is normal behaviour. [Skotlex]
		if (char_id != 99)
			ShowNotice("set_char_online: Character %d:%d marked in map server %d, but map server %d claims to have (%d:%d) online!\n",
				character->account_id, character->char_id, character->server, map_id, account_id, char_id);
		mapif_disconnectplayer(server_fd[character->server], character->account_id, character->char_id, 2);
	}

	character->char_id = (char_id==99)?-1:char_id;
	character->server = (char_id==99)?-1:map_id;
	character->autotrade = false; // [autotrade] a login (or a map-server confirming it online) is not a shop
	character->confirm_tick = gettick(); // (B3) freshly confirmed online

	if(character->waiting_disconnect != -1) {
		delete_timer(character->waiting_disconnect, chardb_waiting_disconnect);
		character->waiting_disconnect = -1;
	}
	if (char_id != 99)
	{	//Set char online in guild cache. If char is in memory, use the guild id on it, otherwise seek it.
		struct mmo_charstatus *cp;
		cp = idb_get(char_db_,char_id);
		inter_guild_CharOnline(char_id, cp?cp->guild_id:-1);
	}
	if (login_fd > 0 && !session[login_fd]->eof)
	{
		WFIFOHEAD(login_fd,6);
		WFIFOW(login_fd,0) = 0x272b;
		WFIFOL(login_fd,2) = account_id;
		WFIFOSET(login_fd,6);
	}
}

void set_char_offline(int char_id, int account_id)
{
	struct mmo_charstatus *cp;
	struct online_char_data* character;

	if ( char_id == 99 )
		sprintf(tmp_sql,"UPDATE `%s` SET `online`='0' WHERE `account_id`='%d'", char_db, account_id);
	else {
		cp = idb_get(char_db_,char_id);
		inter_guild_CharOffline(char_id, cp?cp->guild_id:-1);
		if (cp)
			idb_remove(char_db_,char_id);

		sprintf(tmp_sql,"UPDATE `%s` SET `online`='0' WHERE `char_id`='%d'", char_db, char_id);
		inter_write(tmp_sql); // [csave] queued: a save of this character in progress holds its row
	}

	if ((character = idb_get(online_char_db, account_id)) != NULL)
	{	//We don't free yet to avoid aCalloc/aFree spamming during char change. [Skotlex]
		character->char_id = -1;
		character->server = -1;
		character->autotrade = false; // [autotrade]
		if(character->waiting_disconnect != -1){
			delete_timer(character->waiting_disconnect, chardb_waiting_disconnect);
			character->waiting_disconnect = -1;
		}
	}

	if (IS_AUTOTRADE_ID(account_id))
		return; // [autotrade] a shop's entry (AUTOTRADE_ID): the login-server never knew it
	if (login_fd > 0 && !session[login_fd]->eof)
	{
		WFIFOHEAD(login_fd,6);
		WFIFOW(login_fd,0) = 0x272c;
		WFIFOL(login_fd,2) = account_id;
		WFIFOSET(login_fd,6);
	}
}

static int char_db_setoffline(DBKey key, void* data, va_list ap)
{
	struct online_char_data* character = (struct online_char_data*)data;
	int server = (int)va_arg(ap, intptr_t);
	if (server == -1) {
		character->char_id = -1;
		character->server = -1;
		if(character->waiting_disconnect != -1){
			delete_timer(character->waiting_disconnect, chardb_waiting_disconnect);
			character->waiting_disconnect = -1;
		}
	} else if (character->server == server)
		character->server = -2; //In some map server that we aren't connected to.
	return 0;
}

static int char_db_kickoffline(DBKey key, void* data, va_list ap)
{
	struct online_char_data* character = (struct online_char_data*)data;
	int server = (int)va_arg(ap, intptr_t);

	if (server > -1 && character->server != server)
		return 0;

	//Kick out any connected characters, and set them offline as appropiate.
	if (character->server > -1)
		mapif_disconnectplayer(server_fd[character->server],
			character->account_id, character->char_id, 1);
	else if (character->waiting_disconnect == -1)
		set_char_offline(character->char_id, character->account_id);
	else return 0;
	return 1;
}

// (B3) Online-flag stale-reap, correct for ANY number of map-servers.
// Every map-server re-confirms each of its online players on its periodic online-list sync (0x2aff).
// We stamp confirm_tick on every confirmation (and when a char goes online). A char whose server
// still says "online" but which NO map-server has confirmed within the grace window is a ghost (the
// player vanished without a clean disconnect) and is reaped. Because the grace window is comfortably
// larger than the sync interval, a live char - including one migrating between map-servers, which
// its new server re-confirms within one interval - is never dropped. 0 = never confirmed yet (freshly
// created placeholder), skip.
#define ONLINE_SYNC_INTERVAL_MS 60000   // must match CHECK_INTERVAL in map/chrif.c
#define ONLINE_STALE_GRACE_MS   (ONLINE_SYNC_INTERVAL_MS * 5 / 2) // 150s: >2 sync intervals of slack

static int online_stale_reap_sub(DBKey key, void* data, va_list ap)
{
	struct online_char_data* character = (struct online_char_data*)data;
	int* reaped = va_arg(ap, int*);
	if (character->server >= 0 && character->confirm_tick != 0
	 && DIFF_TICK(gettick(), character->confirm_tick) > ONLINE_STALE_GRACE_MS) {
		if (reaped) (*reaped)++;
		set_char_offline(character->char_id, character->account_id);
	}
	return 0;
}

static int online_stale_reap(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	int reaped = 0;
	online_char_db->foreach(online_char_db, online_stale_reap_sub, &reaped);
	if (reaped > 0)
		ShowInfo("Online stale-reap: %d ghost session(s) cleared (unconfirmed > %ds).\n", reaped, ONLINE_STALE_GRACE_MS/1000);
	return 0;
}

void set_all_offline(int id)
{
	if (id < 0)
		ShowNotice("Sending all users offline.\n");
	else
		ShowNotice("Sending users of map-server %d offline.\n",id);
	online_char_db->foreach(online_char_db,char_db_kickoffline,id);

	if (id >= 0 || login_fd <= 0 || session[login_fd]->eof)
		return;
	//Tell login-server to also mark all our characters as offline.
	WFIFOHEAD(login_fd,2);
	WFIFOW(login_fd,0) = 0x2737;
	WFIFOSET(login_fd,2);
}

void set_all_offline_sql(void)
{
	inter_write_sync(); // [dbasync] the queued guild writes first: this resets guild_member.online after them
	//Set all players to 'OFFLINE'
	sprintf(tmp_sql, "UPDATE `%s` SET `online` = '0'", char_db);
	if(mysql_query(&mysql_handle, tmp_sql)){
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	sprintf(tmp_sql, "UPDATE `%s` SET `online` = '0'", guild_member_db);
	if(mysql_query(&mysql_handle, tmp_sql)){
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	sprintf(tmp_sql, "UPDATE `%s` SET `connect_member` = '0'", guild_db);
	if(mysql_query(&mysql_handle, tmp_sql)){
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
}

//----------------------------------------------------------------------
// Determine if an account (id) is a GM account
// and returns its level (or 0 if it isn't a GM account or if not found)
//----------------------------------------------------------------------
int isGM(int account_id)
{
	int i;

	for(i = 0; i < GM_num; i++)
		if (gm_account[i].account_id == account_id)
			return gm_account[i].level;
	return 0;
}

void read_gm_account(void)
{
	if(!char_gm_read)
		return;

	sprintf(tmp_sql, "SELECT `%s`,`%s` FROM `%s` WHERE `%s`>='%d'",login_db_account_id,login_db_level,login_db,login_db_level,lowest_gm_level);
	if (mysql_query(&lmysql_handle, tmp_sql) || (lsql_res = mysql_store_result(&lmysql_handle)) == NULL) {
		ShowSQL("DB error - %s\n",mysql_error(&lmysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		return; // the list read before stays (it was freed here and then used)
	}
	if (gm_account != NULL)
		aFree(gm_account);
	GM_num = 0;
	gm_account = (struct gm_account*)aCalloc(sizeof(struct gm_account) * ((size_t)mysql_num_rows(lsql_res) + 1), 1);
	while ((lsql_row = mysql_fetch_row(lsql_res)) && GM_num < 4000) { // 4000: what one packet to the map-servers takes
		gm_account[GM_num].account_id = atoi(lsql_row[0]);
		gm_account[GM_num].level = atoi(lsql_row[1]);
		GM_num++;
	}
	mysql_free_result(lsql_res);
	mapif_send_gmaccounts();
}
#endif //TXT_SQL_CONVERT
int compare_item(struct item *a, struct item *b)
{

	if(a->id == b->id &&
		a->nameid == b->nameid &&
		a->amount == b->amount &&
		a->equip == b->equip &&
		a->identify == b->identify &&
		a->refine == b->refine &&
		a->attribute == b->attribute &&
		a->expire_time == b->expire_time)
	{
		int i;
		for (i=0; i<MAX_SLOTS && a->card[i]==b->card[i]; i++);
		return (i == MAX_SLOTS);
	}
	return 0;
}

#ifndef TXT_SQL_CONVERT
static void* create_charstatus(DBKey key, va_list args)
{
	struct mmo_charstatus *cp;
	cp = (struct mmo_charstatus *) aCalloc(1,sizeof(struct mmo_charstatus));
	cp->char_id = key.i;
	return cp;
}
#endif //TXT_SQL_CONVERT
// [csave] The SQL of one character save, one transaction. Runs on the save lane (char_save.h) against the
// baseline the lane keeps for the character (cp: what the DB holds), on its own connection c. p may be changed
// (skill ids). save_status gets the sections written. 0 = stored, 1 = rolled back (c->err says why).
int memitemdata_core(struct csql* c, struct itemtmp mapitem[], int count, int char_id, int tableswitch);
static int char_save_core(struct csql* c, int char_id, struct mmo_charstatus *p, struct mmo_charstatus *cp,
	const unsigned char* eq_inv, const unsigned char* eq_cart, char* save_status)
{
	int i=0,j;
	int count = 0;
	int diff = 0;
	int errors = 0, tx; // one transaction: any failed statement rolls the whole save back
	char *tmp_ptr; //Building a single query should be more efficient than running
		//multiple queries for each thing about to be saved, right? [Skotlex]
	char* tmp_sql = c->buf; // shadows the global buffer: the worker thread has its own
	static __thread struct itemtmp mapitem[MAX_GUILD_STORAGE]; // each save lane runs one save at a time

	if (char_id!=p->char_id) return 0;

	tx = csql_tx_begin(c);

	save_status[0] = '\0';
	diff = 0;
	//map inventory data
	for(i=0;i<MAX_INVENTORY;i++){
		if (!compare_item(&p->inventory[i], &cp->inventory[i]))
			diff = 1;
		if(p->inventory[i].nameid>0){
			mapitem[count].flag=0;
			mapitem[count].isequip = eq_inv[i];
			mapitem[count].id = p->inventory[i].id;
			mapitem[count].nameid=p->inventory[i].nameid;
			mapitem[count].amount = p->inventory[i].amount;
			mapitem[count].equip = p->inventory[i].equip;
			mapitem[count].identify = p->inventory[i].identify;
			mapitem[count].refine = p->inventory[i].refine;
			mapitem[count].attribute = p->inventory[i].attribute;
			mapitem[count].expire_time = p->inventory[i].expire_time; // [Backport] rental
			for (j=0; j<MAX_SLOTS; j++)
				mapitem[count].card[j] = p->inventory[i].card[j];
			count++;
		}
	}
	//printf("- Save item data to MySQL!\n");
	if (diff) {
		if (!memitemdata_core(c, mapitem, count, p->char_id,TABLE_INVENTORY))
			strcat(save_status, " inventory");
		else
			errors++;
	}

	count = 0;
	diff = 0;

	//map cart data
	for(i=0;i<MAX_CART;i++){
		if (!compare_item(&p->cart[i], &cp->cart[i]))
			diff = 1;
		if(p->cart[i].nameid>0){
			mapitem[count].flag=0;
			mapitem[count].isequip = eq_cart[i];
			mapitem[count].id = p->cart[i].id;
			mapitem[count].nameid=p->cart[i].nameid;
			mapitem[count].amount = p->cart[i].amount;
			mapitem[count].equip = p->cart[i].equip;
			mapitem[count].identify = p->cart[i].identify;
			mapitem[count].refine = p->cart[i].refine;
			mapitem[count].attribute = p->cart[i].attribute;
			mapitem[count].expire_time = p->cart[i].expire_time; // [Backport] rental
			for (j=0; j<MAX_SLOTS; j++)
				mapitem[count].card[j] = p->cart[i].card[j];
			count++;
		}
	}

	if (diff) {
		if (!memitemdata_core(c, mapitem, count, p->char_id,TABLE_CART))
			strcat(save_status, " cart");
		else
			errors++;
	}
#ifdef TXT_SQL_CONVERT
{	//Insert the barebones to then update the rest.
	char t_name[NAME_LENGTH*2];
	jstrescapecpy(t_name, p->name);
	sprintf(tmp_sql, "REPLACE INTO `%s` (`char_id`, `account_id`, `char_num`, `name`)  VALUES ('%d', '%d', '%d', '%s')",
		char_db, p->char_id, p->account_id, p->char_num, t_name);
	if (CSQL_QUERY(c)) {
			errors++;
	} else
		strcat(save_status, " creation");
}
#endif

	if (
		(p->base_exp != cp->base_exp) || (p->base_level != cp->base_level) ||
		(p->job_level != cp->job_level) || (p->job_exp != cp->job_exp) ||
		(p->zeny != cp->zeny) ||
		(p->last_point.x != cp->last_point.x) || (p->last_point.y != cp->last_point.y) ||
		(p->max_hp != cp->max_hp) || (p->hp != cp->hp) ||
		(p->max_sp != cp->max_sp) || (p->sp != cp->sp) ||
		(p->status_point != cp->status_point) || (p->skill_point != cp->skill_point) ||
		(p->str != cp->str) || (p->agi != cp->agi) || (p->vit != cp->vit) ||
		(p->int_ != cp->int_) || (p->dex != cp->dex) || (p->luk != cp->luk) ||
		(p->option != cp->option) ||
		(p->party_id != cp->party_id) || (p->guild_id != cp->guild_id) ||
		(p->pet_id != cp->pet_id) || (p->weapon != cp->weapon) || (p->hom_id != cp->hom_id) ||
		(p->shield != cp->shield) || (p->head_top != cp->head_top) ||
		(p->head_mid != cp->head_mid) || (p->head_bottom != cp->head_bottom)
	)
	{	//Save status
		sprintf(tmp_sql ,"UPDATE `%s` SET `base_level`='%d', `job_level`='%d',"
			"`base_exp`='%u', `job_exp`='%u', `zeny`='%d',"
			"`max_hp`='%d',`hp`='%d',`max_sp`='%d',`sp`='%d',`status_point`='%d',`skill_point`='%d',"
			"`str`='%d',`agi`='%d',`vit`='%d',`int`='%d',`dex`='%d',`luk`='%d',"
			"`option`='%d',`party_id`='%d',`guild_id`='%d',`pet_id`='%d',`homun_id`='%d',"	//[orn] add homun_id (homunculus id)
			"`weapon`='%d',`shield`='%d',`head_top`='%d',`head_mid`='%d',`head_bottom`='%d',"
			"`last_map`='%s',`last_x`='%d',`last_y`='%d',`save_map`='%s',`save_x`='%d',`save_y`='%d'"
			" WHERE  `account_id`='%d' AND `char_id` = '%d'",
			char_db, p->base_level, p->job_level,
			p->base_exp, p->job_exp, p->zeny,
			p->max_hp, p->hp, p->max_sp, p->sp, p->status_point, p->skill_point,
			p->str, p->agi, p->vit, p->int_, p->dex, p->luk,
			p->option, p->party_id, p->guild_id, p->pet_id, p->hom_id,	//[orn] add homun_id (homunculus id)
			p->weapon, p->shield, p->head_top, p->head_mid, p->head_bottom,
			mapindex_id2name(p->last_point.map), p->last_point.x, p->last_point.y,
			mapindex_id2name(p->save_point.map), p->save_point.x, p->save_point.y,
			p->account_id, p->char_id
		);

		if (CSQL_QUERY(c)) {
			errors++;
		} else
			strcat(save_status, " status");
	}

	//Values that will seldom change (to speed up saving)
	if (
		(p->hair != cp->hair) || (p->hair_color != cp->hair_color) || (p->clothes_color != cp->clothes_color) ||
		(p->class_ != cp->class_) ||
		(p->partner_id != cp->partner_id) || (p->father != cp->father) ||
		(p->mother != cp->mother) || (p->child != cp->child) ||
 		(p->karma != cp->karma) || (p->manner != cp->manner) ||
		(p->fame != cp->fame)
	)
	{
		sprintf(tmp_sql ,"UPDATE `%s` SET `class`='%d',"
			"`hair`='%d',`hair_color`='%d',`clothes_color`='%d',"
			"`partner_id`='%d', `father`='%d', `mother`='%d', `child`='%d',"
			"`karma`='%d',`manner`='%d', `fame`='%d'"
			" WHERE  `account_id`='%d' AND `char_id` = '%d'",
			char_db, p->class_,
			p->hair, p->hair_color, p->clothes_color,
			p->partner_id, p->father, p->mother, p->child,
			// karma/manner are TINYINT: a mute over 127 minutes (manner -200) made strict SQL reject this whole
			// UPDATE (class, hair, family...). Clamped, a longer mute resumes at 128 minutes after a relog.
			cap_value(p->karma, -128, 127), cap_value(p->manner, -128, 127), p->fame,
			p->account_id, p->char_id
		);
		if (CSQL_QUERY(c)) {
			errors++;
		} else
			strcat(save_status, " status2");
	}

	// [chardates] the save that first brings the character to 99/70 stamps char.maxed; a stamp is never moved
	if (chardates_on && p->base_level >= CHARDATES_MAX_BASE && p->job_level >= CHARDATES_MAX_JOB &&
		(cp->base_level < CHARDATES_MAX_BASE || cp->job_level < CHARDATES_MAX_JOB)) {
		sprintf(tmp_sql, "UPDATE `%s` SET `maxed`=NOW() WHERE `char_id`='%d' AND `maxed` IS NULL", char_db, p->char_id);
		if (CSQL_QUERY(c)) {
			errors++;
		} else
			strcat(save_status, " maxed");
	}

	if (playlimit_on) {
		// (p->play_minutes / play_date were settled on the game thread: mmo_char_tosql)
		if (p->play_minutes != cp->play_minutes || p->play_date != cp->play_date) {
			sprintf(tmp_sql, "UPDATE `%s` SET `play_minutes`='%d', `play_date`='%d' WHERE `char_id`='%d'",
				char_db, p->play_minutes, p->play_date, p->char_id);
			if (CSQL_QUERY(c)) {
			errors++;
			} else
				strcat(save_status, " playtime");
		}
	}


	diff = 0;

	for(i=0;i<MAX_MEMOPOINTS;i++){
		if(p->memo_point[i].map == cp->memo_point[i].map && p->memo_point[i].x == cp->memo_point[i].x && p->memo_point[i].y == cp->memo_point[i].y)
			continue;
		diff = 1;
		break;
	}

	if (diff)
	{ //Save memo
		//`memo` (`memo_id`,`char_id`,`map`,`x`,`y`)
		sprintf(tmp_sql,"DELETE FROM `%s` WHERE `char_id`='%d'",memo_db, p->char_id);
		if (CSQL_QUERY(c)) {
			errors++;
		}

		//insert here.
		tmp_ptr = tmp_sql;
		tmp_ptr += sprintf(tmp_ptr, "INSERT INTO `%s`(`char_id`,`map`,`x`,`y`) VALUES ", memo_db);
		count = 0;
		for(i=0;i<MAX_MEMOPOINTS;i++){
			if(p->memo_point[i].map){
				tmp_ptr += sprintf(tmp_ptr,"('%d', '%s', '%d', '%d'),",
					char_id, mapindex_id2name(p->memo_point[i].map), p->memo_point[i].x, p->memo_point[i].y);
				count++;
			}
		}
		if (count)
		{	//Dangerous? Only if none of the above sprintf worked. [Skotlex]
			tmp_ptr[-1] = '\0'; //Remove the trailing comma.
			if (CSQL_QUERY(c)) {
			errors++;
			} else
				strcat(save_status, " memo");
		} else //Memo Points cleared (how is this possible?).
			strcat(save_status, " memo");
	}

	diff = 0;
	for(i=0;i<MAX_SKILL;i++) {
		if ((p->skill[i].lv != 0) && (p->skill[i].id == 0))
			p->skill[i].id = i; // Fix skill tree

		if((p->skill[i].id != cp->skill[i].id) || (p->skill[i].lv != cp->skill[i].lv) ||
			(p->skill[i].flag != cp->skill[i].flag))
		{
			diff = 1;
			break;
		}
	}

	if (diff)
	{	//Save skills
		
		//`skill` (`char_id`, `id`, `lv`)
		sprintf(tmp_sql,"DELETE FROM `%s` WHERE `char_id`='%d'",skill_db, p->char_id);
		if (CSQL_QUERY(c)) {
			errors++;
		}
		tmp_ptr = tmp_sql;
		tmp_ptr += sprintf(tmp_ptr,"INSERT INTO `%s`(`char_id`,`id`,`lv`) VALUES ", skill_db);
		count = 0;
		//insert here.
		for(i=0;i<MAX_SKILL;i++){
			if(p->skill[i].id && p->skill[i].flag!=1)
			{
				tmp_ptr += sprintf(tmp_ptr,"('%d','%d','%d'),",
					char_id, p->skill[i].id, (p->skill[i].flag==0)?p->skill[i].lv:p->skill[i].flag-2);
				count++;
			}
		}
	
		if (count)
		{
			tmp_ptr[-1] = '\0';	//Remove trailing comma.
			if (CSQL_QUERY(c)) {
			errors++;
			} else
				strcat(save_status, " skills");
		} else //Skills removed (reset?)
			strcat(save_status, " skills");
	}
	diff = 0;
	for(i = 0; i < MAX_FRIENDS; i++){
		if(p->friends[i].char_id != cp->friends[i].char_id ||
			p->friends[i].account_id != cp->friends[i].account_id){
			diff = 1;
			break;
		}
	}

	if(diff == 1)
	{	//Save friends	
		sprintf(tmp_sql, "DELETE FROM `%s` WHERE `char_id`='%d'", friend_db, char_id);
		if (CSQL_QUERY(c)) {
			errors++;
		}
		  
		tmp_ptr = tmp_sql;
		tmp_ptr += sprintf(tmp_ptr, "INSERT INTO `%s` (`char_id`, `friend_account`, `friend_id`) VALUES ", friend_db);
		count = 0;
		for(i = 0; i < MAX_FRIENDS; i++){
			if(p->friends[i].char_id > 0)
			{
				tmp_ptr += sprintf(tmp_ptr, "('%d','%d','%d'),", char_id, p->friends[i].account_id, p->friends[i].char_id);
				count++;
			}
		}
		if (count)
		{
			tmp_ptr[-1] = '\0';	//Remove the last comma. [Skotlex]
			if (CSQL_QUERY(c)) {
			errors++;
			} else
				strcat(save_status, " friends");
		} else //Friend list cleared.
			strcat(save_status, " friends");

	}
#ifdef HOTKEY_SAVING
	// hotkeys
	tmp_ptr = tmp_sql;
	tmp_ptr += sprintf(tmp_ptr, "REPLACE INTO `%s` (`char_id`, `hotkey`, `type`, `itemskill_id`, `skill_lvl`) VALUES ", hotkey_db);
	diff = 0;
	for(i = 0; i < ARRAYLENGTH(p->hotkeys); i++){
		if(memcmp(&p->hotkeys[i], &cp->hotkeys[i], sizeof(struct hotkey)))
		{
			tmp_ptr += sprintf(tmp_ptr, "('%d','%d','%d','%d','%d'),", char_id, i, p->hotkeys[i].type, p->hotkeys[i].id , p->hotkeys[i].lv);
			diff = 1;
		}
	}
	if(diff) {
		tmp_ptr[-1] = 0;
		if (CSQL_QUERY(c)) {
			errors++;
		} else {
			strcat(save_status, " hotkeys");
		}
	}
#endif

	// [Backport] hired mercenary soldier owner data (mer_id, loyalty, calls)
	// (written when it changed: it was a REPLACE on every save)
	if (p->mer_id != cp->mer_id || p->arch_calls != cp->arch_calls || p->arch_faith != cp->arch_faith
	 || p->spear_calls != cp->spear_calls || p->spear_faith != cp->spear_faith
	 || p->sword_calls != cp->sword_calls || p->sword_faith != cp->sword_faith) {
		sprintf(tmp_sql, "REPLACE INTO `mercenary_owner` (`char_id`, `merc_id`, `arch_calls`, `arch_faith`, `spear_calls`, `spear_faith`, `sword_calls`, `sword_faith`) VALUES ('%d', '%d', '%d', '%d', '%d', '%d', '%d', '%d')",
			char_id, p->mer_id, p->arch_calls, p->arch_faith, p->spear_calls, p->spear_faith, p->sword_calls, p->sword_faith);
		if (CSQL_QUERY(c))
			errors++;
		else
			strcat(save_status, " mercenary");
	}

	// Nothing of a failed save is stored and the baseline keeps the last stored state, so the next save of
	// this character writes all of it again (char_pending_keep keeps a failed final save).
	return csql_tx_end(c, tx, tx && !errors) ? 0 : 1;
}

//==========================================================================================================
// [csave] Character saves on the save lane (char_save.h).
// The lane keeps, per character, the state its last stored save left in the DB (the baseline) and writes the
// differences against it, like the char_db_ cache did; the cache here now holds the newest state handed to the
// lane. A failed save leaves the baseline as it was, so the next save of the character writes everything since.
//==========================================================================================================
static void char_pending_keep(const struct mmo_charstatus* p);
static void char_pending_drop(int char_id);
static unsigned int sm_ok = 0, sm_rejected = 0, sm_failed = 0;

enum { CSAVE_CHAR_SAVE = 0, CSAVE_CHAR_BASE };
struct csave_char {
	struct csave_job job;	// first: the lane hands the job back
	int kind;		// CSAVE_CHAR_SAVE / CSAVE_CHAR_BASE
	int final_;		// the save on logout: the baseline goes after it
	struct mmo_charstatus p;
	unsigned char eq_inv[MAX_INVENTORY], eq_cart[MAX_CART];
	char status[128];	// sections written (set by the lane)
};

// The baselines. One belongs to the save lane of its character's account and is changed only by it; the lock is for the
// lists, which hold characters of all lanes.
#define CSAVE_BASE_BUCKETS 16384
struct csave_base { int char_id; struct csave_base* next; struct mmo_charstatus st; };
static struct csave_base* csave_bases[CSAVE_BASE_BUCKETS];
static pthread_mutex_t csave_bases_lock = PTHREAD_MUTEX_INITIALIZER;
static struct mmo_charstatus csave_zero; // no baseline (the char-server restarted under an online character): write all

static struct csave_base** csave_base_slot(int char_id) // under the lock
{
	struct csave_base** b = &csave_bases[(unsigned int)char_id % CSAVE_BASE_BUCKETS];
	while (*b && (*b)->char_id != char_id)
		b = &(*b)->next;
	return b;
}

static struct csave_base* csave_base_get(int char_id)
{
	struct csave_base* b;
	pthread_mutex_lock(&csave_bases_lock);
	b = *csave_base_slot(char_id);
	pthread_mutex_unlock(&csave_bases_lock);
	return b;
}

static void csave_base_set(int char_id, const struct mmo_charstatus* st)
{
	struct csave_base** b;
	pthread_mutex_lock(&csave_bases_lock);
	b = csave_base_slot(char_id);
	if (*b == NULL) {
		*b = (struct csave_base*)malloc(sizeof(struct csave_base)); // plain malloc: not the game thread's memory manager
		if (*b != NULL) { // else no baseline: the next save writes everything
			(*b)->char_id = char_id;
			(*b)->next = NULL;
		}
	}
	if (*b != NULL)
		memcpy(&(*b)->st, st, sizeof(struct mmo_charstatus));
	pthread_mutex_unlock(&csave_bases_lock);
}

static void csave_base_drop(int char_id)
{
	struct csave_base** b;
	pthread_mutex_lock(&csave_bases_lock);
	b = csave_base_slot(char_id);
	if (*b) {
		struct csave_base* n = *b;
		*b = n->next;
		free(n);
	}
	pthread_mutex_unlock(&csave_bases_lock);
}

// LANE: one job.
static int csave_char_work(struct csql* c, struct csave_job* job)
{
	struct csave_char* j = (struct csave_char*)job;
	struct csave_base* b;
	if (j->kind == CSAVE_CHAR_BASE)
		return 0;
	b = csave_base_get(j->p.char_id);
	return char_save_core(c, j->p.char_id, &j->p, b ? &b->st : &csave_zero, j->eq_inv, j->eq_cart, j->status);
}

// LANE: it is in the DB. After a failure the baseline stays: the next save writes these changes too.
static void csave_char_stored(struct csave_job* job)
{
	struct csave_char* j = (struct csave_char*)job;
	if (j->kind == CSAVE_CHAR_SAVE && j->final_)
		csave_base_drop(j->p.char_id); // logged out: a new login brings a new baseline
	else
		csave_base_set(j->p.char_id, &j->p);
}

// GAME thread: the job is done.
static void csave_char_done(struct csave_job* job, int latest)
{
	struct csave_char* j = (struct csave_char*)job;
	cread_touch(CREAD_SHOPCHAR, j->p.char_id); // [cread]
	if (j->kind == CSAVE_CHAR_SAVE) {
		if (job->ok) {
			if (j->status[0] != '\0' && save_log)
				ShowInfo("Saved char %d - %s:%s.\n", j->p.char_id, j->p.name, j->status);
			char_pending_drop(j->p.char_id); // it wrote everything since the last stored state
			sm_ok++;
		} else {
			ShowError("Saving char %d - %s failed and was rolled back: %s\n", j->p.char_id, j->p.name, job->err);
			if (latest)
				char_pending_keep(&j->p); // written again by char_pending_timer (a newer save covers it otherwise)
			sm_failed++;
		}
		if (j->final_)
			savemetric_final(job->total_ms);
		if (job->total_ms >= 200 && metrics_log)
			ShowWarning("[SAVEMETRIC] slow_save cid=%d name='%s' ms=%d (in the save queue + the DB, the main loop did not wait)\n",
				j->p.char_id, j->p.name, job->total_ms);
	}
	aFree(j);
}

static struct csave_char* csave_char_new(int kind, const struct mmo_charstatus* p)
{
	struct csave_char* j = (struct csave_char*)aCalloc(1, sizeof(struct csave_char));
	j->kind = kind;
	memcpy(&j->p, p, sizeof(struct mmo_charstatus));
	j->job.account_id = p->account_id;
	j->job.char_id = p->char_id;
	j->job.key_kind = kind == CSAVE_CHAR_SAVE ? CSAVE_KEY_CHAR : 0;
	j->job.key = p->char_id;
	j->job.work = csave_char_work;
	j->job.done = csave_char_done;
	j->job.stored = csave_char_stored;
	cread_touch(CREAD_SHOPCHAR, p->char_id); // and again when it is written: a read on its way is not used
	return j;
}

// GAME thread: hand a character save to the lane. The playtime of an older day is settled here (it needs the
// cache), the cache takes the new state at once. Returns 0 (a failure is handled when the job is done).
static int mmo_char_tosql_ex(int char_id, struct mmo_charstatus *p, int final_)
{
	struct mmo_charstatus *cp;
	struct csave_char* j;
	int i;

	if (char_id != p->char_id)
		return 0;
	cp = idb_ensure(char_db_, char_id, create_charstatus);
	if (playlimit_on) {
		// daily play-time limit: a save of an older day (sent before a reset, arriving after it) keeps the
		// minutes the current day already has instead of bringing yesterday's back
		p->play_minutes = playlimit_saved_minutes(p->play_date, play_reset_date, p->play_minutes, cp->play_minutes);
		p->play_date = play_reset_date;
	}
	j = csave_char_new(CSAVE_CHAR_SAVE, p);
	j->final_ = final_;
	for (i = 0; i < MAX_INVENTORY; i++)
		j->eq_inv[i] = p->inventory[i].nameid > 0 && itemdb_isequip(p->inventory[i].nameid) ? 1 : 0;
	for (i = 0; i < MAX_CART; i++)
		j->eq_cart[i] = p->cart[i].nameid > 0 && itemdb_isequip(p->cart[i].nameid) ? 1 : 0;
	char_pending_drop(char_id); // this save carries everything since the last stored state
	memcpy(cp, p, sizeof(struct mmo_charstatus));
	csave_submit(&j->job);
	return 0;
}

int mmo_char_tosql(int char_id, struct mmo_charstatus *p)
{
	return mmo_char_tosql_ex(char_id, p, 0);
}

// GAME thread: a character was loaded from the DB: what the lane diffs its next save against.
static void csave_char_baseline(const struct mmo_charstatus* cp)
{
	csave_submit(&csave_char_new(CSAVE_CHAR_BASE, cp)->job);
}

#ifndef TXT_SQL_CONVERT
// Character saves that failed (rolled back) are kept here, keyed by char_id, and written again by
// char_pending_timer and before the account's characters are loaded again (a load in between would hand
// out the old data). Without this a failed final save on logout was simply lost. A later successful save
// of the character supersedes its pending one (it writes everything since the last stored state).
static struct dbt* char_pending_db = NULL;

static void char_pending_keep(const struct mmo_charstatus* p)
{
	struct mmo_charstatus* copy = (struct mmo_charstatus*)idb_get(char_pending_db, p->char_id);
	if (copy == NULL) {
		CREATE(copy, struct mmo_charstatus, 1);
		idb_put(char_pending_db, p->char_id, copy);
	}
	memcpy(copy, p, sizeof(struct mmo_charstatus));
}

static void char_pending_drop(int char_id)
{
	struct mmo_charstatus* copy = (struct mmo_charstatus*)idb_remove(char_pending_db, char_id);
	if (copy)
		aFree(copy);
}

// [archive] An account on this server now: in game, at the character select or an autotrade shop.
int char_archive_account_busy(int account_id)
{
	return idb_get(online_char_db, account_id) != NULL;
}

// [webstorage] May the site's request touch this OFFLINE character's inventory/cart while another character of its
// account plays? Only when that other one is in game on a map-server (not at the character select, where a load
// of any character of the account may start on the async lane at any moment), this one is not in the memory here
// and no failed save of it is pending. 1 = safe.
static int char_pending_flush(int char_id);
int char_webstorage_char_free(int account_id, int char_id)
{
	struct online_char_data* c = (struct online_char_data*)idb_get(online_char_db, account_id);
	if (c == NULL || c->autotrade || c->server < 0 || c->char_id <= 0 || c->char_id == char_id)
		return 0;
	if (c->fd >= 0 && session_isActive(c->fd) && session[c->fd]->session_data
	 && ((struct char_session_data*)session[c->fd]->session_data)->account_id == account_id)
		return 0; // a character-select connection of the account is open
	if (idb_get(char_db_, char_id) != NULL)
		return 0;
	return char_pending_flush(char_id);
}

// [rentmarket] May the char-server change this character's zeny and inventory rows in the database now?
// Only when the game holds neither in memory: the account is not on the server at all (or another character
// of it plays, as for web requests), the character is not cached here and no failed save of it is pending.
int char_rental_char_free(int account_id, int char_id)
{
	if (char_archive_account_busy(account_id))
		return char_webstorage_char_free(account_id, char_id);
	if (idb_get(char_db_, char_id) != NULL)
		return 0;
	return char_pending_flush(char_id);
}

// [archive] An archived character leaves the memory too: no failed save of it may write it back.
void char_archive_forget_char(int char_id)
{
	char_pending_drop(char_id);
	csnap_forget_char(char_id);
	if (idb_get(char_db_, char_id))
		idb_remove(char_db_, char_id);
}

// The newest state of a character whose last save failed, or NULL.
static struct mmo_charstatus* char_pending_get(int char_id)
{
	return (struct mmo_charstatus*)idb_get(char_pending_db, char_id);
}

// 1 when nothing is pending for the character or it has been written now.
// [csave] Hands a failed save of the character to the lane again (if there is one) and, with wait, waits until
// its queued saves are in the DB. 1 = nothing pending is left for it.
static int char_pending_flush_ex(int char_id, int wait)
{
	static struct mmo_charstatus tmp; // mmo_char_tosql drops (frees) the pending copy
	struct mmo_charstatus* copy = char_pending_get(char_id);
	if (copy != NULL && (wait || csave_pending_char(char_id) == 0)) {
		memcpy(&tmp, copy, sizeof(tmp));
		ShowInfo("char_pending: the failed save of char %d - %s is written again.\n", char_id, tmp.name);
		mmo_char_tosql(char_id, &tmp);
	}
	if (wait)
		csave_wait_char(char_id);
	return char_pending_get(char_id) == NULL && csave_pending_char(char_id) == 0;
}

static int char_pending_flush(int char_id)
{
	return char_pending_flush_ex(char_id, 1);
}

// The pending characters (of one account, or all with account_id 0): ids first, the flushes change the db.
static int char_pending_ids_sub(DBKey key, void* data, va_list ap)
{
	int account_id = va_arg(ap, int);
	int* ids = va_arg(ap, int*);
	int* n = va_arg(ap, int*);
	int max = va_arg(ap, int);
	if ((account_id == 0 || ((struct mmo_charstatus*)data)->account_id == account_id) && *n < max)
		ids[(*n)++] = key.i;
	return 0;
}

static int char_pending_ids(int account_id, int* ids, int max)
{
	int n = 0;
	char_pending_db->foreach(char_pending_db, char_pending_ids_sub, account_id, ids, &n, max);
	return n;
}

// 1 when no character of the account has a pending save left.
static int char_pending_flush_account(int account_id)
{
	int ids[64], n = char_pending_ids(account_id, ids, 64), i, failed = 0;
	for (i = 0; i < n; i++)
		if (!char_pending_flush(ids[i]))
			failed++;
	if (!csave_wait_account(account_id))
		failed++;
	return failed == 0;
}

// The failed saves of the account's characters go to the save lane again; does not wait for them.
static void char_pending_submit_account(int account_id)
{
	int ids[64], n = char_pending_ids(account_id, ids, 64), i;
	for (i = 0; i < n; i++)
		char_pending_flush_ex(ids[i], 0);
}

// [webstorage] 1 when no failed save of the account's characters is left (written now if it can be).
int char_webstorage_account_flush(int account_id)
{
	return char_pending_flush_account(account_id);
}

static int char_pending_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	int ids[256], n = char_pending_ids(0, ids, 256), i;
	for (i = 0; i < n; i++)
		char_pending_flush_ex(ids[i], 0); // no waiting on a timer: the lane writes it
	return 0;
}

// Shutdown: the last try for every pending save (logged when it fails).
static void char_pending_final(void)
{
	int ids[1024], n, i;
	// The queued saves first, while everything their done() handlers touch (char_pending_db, the accreg
	// pending db) still exists; a failed one comes back as pending and gets its last try below.
	if (csave_pending_all() > 0)
		ShowStatus("csave: writing %d queued saves before shutdown...\n", csave_pending_all());
	csave_wait_all();
	n = char_pending_ids(0, ids, 1024);
	for (i = 0; i < n; i++)
		if (!char_pending_flush(ids[i]))
			ShowError("char_pending: char %d could not be saved before shutdown.\n", ids[i]);
	csave_wait_all();
}
#endif //TXT_SQL_CONVERT

// [Ilpalazzo-sama]
/*==========================================
 * A row with more than MAX_AMOUNT (32766) of one item does not fit struct item's short amount: 34148 loaded as
 * -31388, and every save of that container then failed with "Out of range value for column 'amount'" and was
 * rolled back (prod 23-25.11: one storage, 2237 rollbacks a day). On load such a stack keeps MAX_AMOUNT and the
 * rest goes into new stacks while the container has room; what does not fit is logged. The save then updates the
 * row and inserts the new stacks. [S. 2026-11-25]
 *------------------------------------------*/
short item_amount_load(const char* raw, int idx, struct item_excess* ex)
{
	long v = strtol(raw ? raw : "0", NULL, 10);
	if (v <= MAX_AMOUNT)
		return (short)v;
	if (ex->n < (int)(sizeof(ex->idx) / sizeof(ex->idx[0]))) {
		ex->idx[ex->n] = idx;
		ex->rest[ex->n] = (int)(v - MAX_AMOUNT);
		ex->n++;
	} else
		ShowError("[ITEMAMOUNT] too many oversized stacks: %ld of the item at slot %d kept as %d\n", v, idx, MAX_AMOUNT);
	return MAX_AMOUNT;
}

// Appends the rest of each oversized stack after the `count` loaded items; returns the new count.
int item_excess_split(struct item* list, int count, int max, struct item_excess* ex, const char* what, int owner)
{
	int k;
	for (k = 0; k < ex->n; k++) {
		const struct item* src = &list[ex->idx[k]];
		int rest = ex->rest[k], added = 0;
		while (rest > 0 && count < max) {
			int a = rest > MAX_AMOUNT ? MAX_AMOUNT : rest;
			list[count] = *src;
			list[count].id = 0;
			list[count].amount = a;
			count++; rest -= a; added += a;
		}
		ShowWarning("[ITEMAMOUNT] %s %d: item %d had %d in one stack -> %d kept, %d moved to new stacks, %d lost (no room)\n",
			what, owner, src->nameid, MAX_AMOUNT + ex->rest[k], MAX_AMOUNT, added, rest);
	}
	ex->n = 0;
	return count;
}

// The char cache is the "already in the DB" copy the next save diffs against: stacks made by a split on load
// (id 0 -- every loaded row has its id) are left out of it, so that save writes them and the trimmed row.
void item_cache_mark_split(struct mmo_charstatus* cp, const struct mmo_charstatus* p)
{
	int i;
	for (i = 0; i < MAX_INVENTORY; i++)
		if (p->inventory[i].nameid > 0 && p->inventory[i].id == 0)
			memset(&cp->inventory[i], 0, sizeof(cp->inventory[i]));
	for (i = 0; i < MAX_CART; i++)
		if (p->cart[i].nameid > 0 && p->cart[i].id == 0)
			memset(&cp->cart[i], 0, sizeof(cp->cart[i]));
}

// [csave] The item rows of one container: runs on the save lane (character saves) or the game thread (storage).
// mapitem[].isequip must be filled in (itemdb_isequip is not for the worker thread).
int memitemdata_core(struct csql* c, struct itemtmp mapitem[], int count, int char_id, int tableswitch)
{
	MYSQL_RES* res;
	MYSQL_ROW row;
	char* tmp_sql = c->buf; // shadows the global buffer: the worker thread has its own
	int i,j, flag;
	unsigned int id; // the row id: int(11) UNSIGNED, past 2^31-1 an int went negative and every UPDATE/DELETE missed its row (dupes)
	int errors = 0; // failed statements: the caller rolls the save back
	char* tablename;
	char selectoption[16];
	char* str_p = tmp_sql;

	switch (tableswitch) {
	case TABLE_INVENTORY:     tablename = inventory_db;     sprintf(selectoption,"char_id"); break;
	case TABLE_CART:          tablename = cart_db;          sprintf(selectoption,"char_id"); break;
	case TABLE_STORAGE:       tablename = storage_db;       sprintf(selectoption,"account_id"); break;
	case TABLE_GUILD_STORAGE: tablename = guild_storage_db; sprintf(selectoption,"guild_id"); break;
	default:
		ShowError("Invalid table name!\n");
		return 1;
	}

	//=======================================mysql database data > memory===============================================

	str_p += sprintf(str_p, "SELECT `id`, `nameid`, `amount`, `equip`, `identify`, `refine`, `attribute`");

	for (j=0; j<MAX_SLOTS; j++)
		str_p += sprintf(str_p, ", `card%d`", j);

	str_p += sprintf(str_p, ", `expire_time`"); // [Backport] rental

	str_p += sprintf(str_p, " FROM `%s` WHERE `%s`='%d'", tablename, selectoption, char_id);

	if (CSQL_QUERY(c)) {
		return 1;
	}
	res = mysql_store_result(c->h);
	if (res == NULL) { // without the stored rows every item would be INSERTed again (a full dupe)
		c->buf[0] = '\0';
		if (c->capture) { if (c->err[0] == '\0') snprintf(c->err, sizeof(c->err), "%s (at %s:%d - item rows)", mysql_error(c->h), __FILE__, __LINE__); }
		else ShowSQL("DB error - %s\n", mysql_error(c->h));
		return 1;
	}
	if (res) {
		while ((row = mysql_fetch_row(res))) {
			flag = 0;
			id = (unsigned int)strtoul(row[0], NULL, 10);
			for(i = 0; i < count; i++) {
				if(mapitem[i].flag == 1)
					continue;
				if(mapitem[i].nameid == atoi(row[1])
					&& mapitem[i].card[0] == atoi(row[7])
					&& mapitem[i].card[2] == atoi(row[9])
					&& mapitem[i].card[3] == atoi(row[10])
					// a rental and a permanent stack of the same item are different items: matched to each other,
					// the quick update below swapped their amounts but kept each row's expire_time
					&& mapitem[i].expire_time == (unsigned int)strtoul(row[7+MAX_SLOTS],NULL,10)
				) {	//They are the same item.
					for (j = 0; j<MAX_SLOTS && mapitem[i].card[j] == atoi(row[7+j]); j++);
					if (j == MAX_SLOTS &&
						mapitem[i].amount == atoi(row[2]) &&
						mapitem[i].equip == atoi(row[3]) &&
						mapitem[i].identify == atoi(row[4]) &&
						mapitem[i].refine == atoi(row[5]) &&
						mapitem[i].attribute == atoi(row[6]) &&
						mapitem[i].expire_time == (unsigned int)strtoul(row[7+MAX_SLOTS],NULL,10))
					{ //Do nothing.
					} else
//==============================================Memory data > SQL ===============================
#ifndef TXT_SQL_CONVERT
					if(!mapitem[i].isequip)
					{	//Quick update of stackable items. Update Qty and Equip should be enough, but in case we are also updating identify
						sprintf(tmp_sql,"UPDATE `%s` SET `equip`='%d', `identify`='%d', `amount`='%d' WHERE `id`='%u' LIMIT 1",
							tablename, mapitem[i].equip, mapitem[i].identify,mapitem[i].amount, id);
						if (CSQL_QUERY(c)) {
		errors++;
						}
					} else
#endif //TXT_SQL_CONVERT
					{	//Equipment or Misc item, just update all fields.
						str_p = tmp_sql;
						str_p += sprintf(str_p,"UPDATE `%s` SET `equip`='%d', `identify`='%d', `refine`='%d',`attribute`='%d'",
							tablename, mapitem[i].equip, mapitem[i].identify, mapitem[i].refine, mapitem[i].attribute);
						
						for(j=0; j<MAX_SLOTS; j++)
							str_p += sprintf(str_p, ", `card%d`=%d", j, mapitem[i].card[j]);

						str_p += sprintf(str_p, ", `expire_time`='%u'", mapitem[i].expire_time); // [Backport] rental

						str_p += sprintf(str_p,", `amount`='%d' WHERE `id`='%u' LIMIT 1",
							mapitem[i].amount, id);
						
						if (CSQL_QUERY(c)) {
		errors++;
						}
					}
					flag = mapitem[i].flag = 1; //Item dealt with,
					break; //skip to next item in the db.
				}
			}
			if(!flag) { //Item not updated, remove it.
				sprintf(tmp_sql,"DELETE from `%s` where `id`='%u'", tablename, id);
				if (CSQL_QUERY(c)) {
		errors++;
				}
			}
		}
		mysql_free_result(res);
	}

	for(i = 0; i < count; i++) {
		if(!mapitem[i].flag) {
			str_p = tmp_sql;
			str_p += sprintf(str_p,"INSERT INTO `%s`(`%s`, `nameid`, `amount`, `equip`, `identify`, `refine`, `attribute`",
				tablename, selectoption);
			for(j=0; j<MAX_SLOTS; j++)
				str_p += sprintf(str_p,", `card%d`", j);
			str_p += sprintf(str_p,", `expire_time`"); // [Backport] rental

			str_p += sprintf(str_p,") VALUES ( '%d','%d', '%d', '%d', '%d', '%d', '%d'",
				char_id, mapitem[i].nameid, mapitem[i].amount, mapitem[i].equip, mapitem[i].identify, mapitem[i].refine,
				mapitem[i].attribute);

			for(j=0; j<MAX_SLOTS; j++)
				str_p +=sprintf(str_p,", '%d'",mapitem[i].card[j]);
			str_p +=sprintf(str_p,", '%u'",mapitem[i].expire_time); // [Backport] rental

			strcat(tmp_sql, ")");
			if (CSQL_QUERY(c)) {
		errors++;
			}
		}
	}
	return errors ? 1 : 0;
}

int memitemdata_to_sql(struct itemtmp mapitem[], int count, int char_id, int tableswitch)
{
	int i;
	for (i = 0; i < count; i++)
#ifndef TXT_SQL_CONVERT
		mapitem[i].isequip = itemdb_isequip(mapitem[i].nameid) ? 1 : 0;
#else
		mapitem[i].isequip = 1;
#endif
	return memitemdata_core(csql_main(), mapitem, count, char_id, tableswitch);
}

#ifndef TXT_SQL_CONVERT
//=====================================================================================================
// The row of `char` in a struct mmo_charstatus (zeroed before), any thread. The %s: the play limit's columns or "".
#define ACHAR_COLS \
		"`char_id`,`account_id`,`char_num`,`name`,`class`,`base_level`,`job_level`,`base_exp`,`job_exp`,`zeny`," \
		"`str`,`agi`,`vit`,`int`,`dex`,`luk`,`max_hp`,`hp`,`max_sp`,`sp`," \
		"`status_point`,`skill_point`,`option`,`karma`,`manner`,`party_id`,`guild_id`,`pet_id`,`homun_id`,`hair`," \
		"`hair_color`,`clothes_color`,`weapon`,`shield`,`head_top`,`head_mid`,`head_bottom`,`last_map`,`last_x`,`last_y`," \
		"`save_map`,`save_x`,`save_y`,`partner_id`,`father`,`mother`,`child`,`fame`%s"
static void achar_row(struct mmo_charstatus* cs, MYSQL_ROW row)
{
	cs->char_id = atoi(row[0]);
	cs->account_id = atoi(row[1]);
	cs->char_num = atoi(row[2]);
	strncpy(cs->name, row[3], NAME_LENGTH-1);
	cs->class_ = atoi(row[4]);
	cs->base_level = atoi(row[5]);
	cs->job_level = atoi(row[6]);
	cs->base_exp = (unsigned int)cap_value(atof(row[7]), 0, UINT_MAX);
	cs->job_exp = (unsigned int)cap_value(atof(row[8]), 0, UINT_MAX);
	cs->zeny = atoi(row[9]);
	cs->str = atoi(row[10]);
	cs->agi = atoi(row[11]);
	cs->vit = atoi(row[12]);
	cs->int_ = atoi(row[13]);
	cs->dex = atoi(row[14]);
	cs->luk = atoi(row[15]);
	cs->max_hp = atoi(row[16]);
	cs->hp = atoi(row[17]);
	cs->max_sp = atoi(row[18]);
	cs->sp = atoi(row[19]);
	cs->status_point = (unsigned short)cap_value(atoi(row[20]), 0, USHRT_MAX);
	cs->skill_point = (unsigned short)cap_value(atoi(row[21]), 0, USHRT_MAX);
	cs->option = atoi(row[22]);
	cs->karma = atoi(row[23]);
	cs->manner = atoi(row[24]);
	cs->party_id = atoi(row[25]);
	cs->guild_id = atoi(row[26]);
	cs->pet_id = atoi(row[27]);
	cs->hom_id = atoi(row[28]);
	cs->hair = atoi(row[29]);
	cs->hair_color = atoi(row[30]);
	cs->clothes_color = atoi(row[31]);
	cs->weapon = atoi(row[32]);
	cs->shield = atoi(row[33]);
	cs->head_top = atoi(row[34]);
	cs->head_mid = atoi(row[35]);
	cs->head_bottom = atoi(row[36]);
	cs->last_point.map = mapindex_name2id(row[37]); cs->last_point.x = atoi(row[38]); cs->last_point.y = atoi(row[39]);
	cs->save_point.map = mapindex_name2id(row[40]); cs->save_point.x = atoi(row[41]); cs->save_point.y = atoi(row[42]);
	cs->partner_id = atoi(row[43]);
	cs->father = atoi(row[44]);
	cs->mother = atoi(row[45]);
	cs->child = atoi(row[46]);
	cs->fame = atoi(row[47]);
	if (playlimit_on) { // raw: playlimit_stamp runs on the game thread (char_load_finish_ok)
		cs->play_minutes = atoi(row[48]);
		cs->play_date = atoi(row[49]);
	}
}

static int mmo_char_fromsql_full(int char_id, struct mmo_charstatus* p);
int mmo_char_fromsql(int char_id, struct mmo_charstatus* p, bool load_everything)
{
	if (load_everything)
		return mmo_char_fromsql_full(char_id, p);

	// The row of `char` alone, for the character list.
	csave_wait_char(char_id); // [csave] its queued saves first: a load must not overtake them

	memset(p, 0, sizeof(struct mmo_charstatus));
	if (save_log) ShowInfo("Char load request (%d)\n", char_id);
	{
		struct csql* c = csql_main();
		MYSQL_RES* res;
		MYSQL_ROW row;
		sprintf(c->buf, "SELECT " ACHAR_COLS " FROM `%s` WHERE `char_id` = '%d'", playlimit_on ? ",`play_minutes`,`play_date`" : "", char_db, char_id);
		if ((res = CSQL_SELECT(c)) == NULL)
			return 0;
		if ((row = mysql_fetch_row(res)) == NULL) { //Just how does this happens? [Skotlex]
			ShowError("Requested non-existant character id: %d!\n", char_id);
			mysql_free_result(res);
			return 0;
		}
		achar_row(p, row);
		mysql_free_result(res);
	}
	playlimit_stamp(p);
	return 1;
}

static int achar_fetch_char(MYSQL* conn, struct mmo_charstatus* cs, int char_id, char* err, size_t err_size);
// GAME thread: a whole character came from the DB, by whichever way.
static void char_loaded(struct mmo_charstatus* p)
{
	struct mmo_charstatus* cp;
	playlimit_stamp(p);
	if (save_log) ShowInfo("Loaded char (%d - %s)\n", p->char_id, p->name);
	cp = idb_ensure(char_db_, p->char_id, create_charstatus);
	memcpy(cp, p, sizeof(struct mmo_charstatus));
	item_cache_mark_split(cp, p);
	csave_char_baseline(cp); // [csave] what the next save of it is diffed against
}

// A whole character on the game thread, by the loader of the char-select lane. 0 = no such character or a query
// failed: *p is then zeroed. (This was a second copy of that loader. It went on after a failed query, so a
// character could come without its items and the next save deleted the stored ones.)
static int mmo_char_fromsql_full(int char_id, struct mmo_charstatus* p)
{
	char err[256] = "";

	if (!char_pending_flush(char_id)) { // [csave] its queued saves first: a load must not overtake them
		ShowError("Load char failed (%d): it has a save that is not written yet.\n", char_id);
		memset(p, 0, sizeof(struct mmo_charstatus));
		return 0;
	}
	if (save_log) ShowInfo("Char load request (%d)\n", char_id);
	if (!achar_fetch_char(&mysql_handle, p, char_id, err, sizeof(err))) {
		ShowError("Load char failed (%d): %s\n", char_id, err[0] ? err : "no such character");
		memset(p, 0, sizeof(struct mmo_charstatus));
		return 0;
	}
	char_loaded(p);
	return 1;
}

//==========================================================================================================
// Daily play-time limit (S. 2026-11-21, see common/playlimit.h). The char-server owns the reset: at 00:00 server
// time, or 24 h after the last reset by the monotonic clock, whichever comes first, it moves play_reset to the
// new date and tells the map-servers (0x2b24) to zero their online players. Character rows are not rewritten:
// minutes stamped with an older date count as 0 when the character loads. Without the columns (migration
// sql-files/upgrade_2026-11-21_playlimit.sql not run) the limit is off and nothing reads or writes them.
static bool playlimit_has(const char* q)
{
	bool found = false;
	if (mysql_query(&mysql_handle, q) == 0 && (sql_res = mysql_store_result(&mysql_handle)) != NULL) {
		found = mysql_fetch_row(sql_res) != NULL;
		mysql_free_result(sql_res);
	} else
		ShowSQL("DB error - %s\n", mysql_error(&mysql_handle));
	return found;
}

// Tell one map-server (fd) or all of them (fd < 0) the current reset date; 0 = the limit is off.
void playlimit_send_date(int fd)
{
	unsigned char buf[6];
	WBUFW(buf,0) = 0x2b24;
	WBUFL(buf,2) = playlimit_on ? play_reset_date : 0;
	if (fd < 0)
		mapif_sendall(buf, 6);
	else {
		WFIFOHEAD(fd,6);
		memcpy(WFIFOP(fd,0), buf, 6);
		WFIFOSET(fd,6);
	}
}

static int playlimit_zero_cached(DBKey key, void* data, va_list ap)
{
	struct mmo_charstatus* cp = (struct mmo_charstatus*)data;
	cp->play_minutes = 0;
	cp->play_date = va_arg(ap, int);
	return 0;
}

static void playlimit_reset(enum playlimit_reset why)
{
	time_t now = time(NULL);
	play_reset_date = playlimit_date(now);
	play_reset_tick = gettick();
	sprintf(tmp_sql, "REPLACE INTO `play_reset` (`id`,`reset_date`,`reset_at`) VALUES (0,'%d',FROM_UNIXTIME(%ld))",
		play_reset_date, (long)now);
	if (mysql_query(&mysql_handle, tmp_sql))
		ShowSQL("DB error - %s\n", mysql_error(&mysql_handle));
	// the cached copies are what the next save is compared with: zero them so it writes the new day's minutes
	char_db_->foreach(char_db_, playlimit_zero_cached, play_reset_date);
	playlimit_send_date(-1);
	ShowInfo("[PLAYLIMIT] reset (%s) date=%d\n", why == PLAYLIMIT_RESET_24H ? "24h timer" : "midnight", play_reset_date);
}

static int playlimit_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	enum playlimit_reset why;
	if (!playlimit_on)
		return 0;
	why = playlimit_reset_reason(play_reset_date, playlimit_date(time(NULL)), DIFF_TICK(gettick(), play_reset_tick));
	if (why != PLAYLIMIT_RESET_NONE)
		playlimit_reset(why);
	return 0;
}

static void playlimit_init(void)
{
	time_t reset_at = 0;
	sprintf(tmp_sql, "SHOW COLUMNS FROM `%s` LIKE 'play_date'", char_db);
	if (!playlimit_has(tmp_sql) || !playlimit_has("SHOW TABLES LIKE 'play_reset'")) {
		ShowWarning("[PLAYLIMIT] the daily play-time limit is OFF: the columns `play_minutes`/`play_date` or the table "
			"`play_reset` are missing (run sql-files/upgrade_2026-11-21_playlimit.sql).\n");
		return;
	}
	playlimit_on = true;
	if (mysql_query(&mysql_handle, "SELECT `reset_date`, UNIX_TIMESTAMP(`reset_at`) FROM `play_reset` WHERE `id`=0") == 0 &&
		(sql_res = mysql_store_result(&mysql_handle)) != NULL) {
		if ((sql_row = mysql_fetch_row(sql_res)) != NULL) {
			play_reset_date = atoi(sql_row[0]);
			reset_at = (time_t)strtoll(sql_row[1] ? sql_row[1] : "0", NULL, 10);
		}
		mysql_free_result(sql_res);
	}
	// the 24 h timer goes on from the stored reset; a restart does not give it a new day
	play_reset_tick = gettick() - playlimit_since_reset(reset_at, time(NULL));
	if (play_reset_date == 0)
		playlimit_reset(PLAYLIMIT_RESET_MIDNIGHT); // first start: today's counting begins now
	else
		playlimit_timer(INVALID_TIMER, gettick(), 0, 0); // down over midnight: reset at once
	add_timer_func_list(playlimit_timer, "playlimit_timer");
	add_timer_interval(gettick() + 60*1000, playlimit_timer, 0, 0, 60*1000);
	ShowStatus("[PLAYLIMIT] daily play-time limit: current date %d.\n", play_reset_date);
}

// [onlinestat] Every minute, each character on a map-server (not an autotrade shop) gets one online minute of
// today's date: no login/logout/map-change bookkeeping, what is on a map is counted (one minute either way a
// session). A character on a map-server we lost (-2) is not counted.
static int onlinestat_sample_sub(DBKey key, void* data, va_list ap)
{
	struct online_char_data* character = (struct online_char_data*)data;
	int date = va_arg(ap, int);
	struct mmo_charstatus* cp;
	if (character->server < 0 || character->char_id <= 0 || character->autotrade)
		return 0;
	cp = (struct mmo_charstatus*)idb_get(char_db_, character->char_id);
	onlinestat_add(date, character->char_id, character->account_id, cp ? cp->name : "", 1, 0, 0);
	return 0;
}

static int onlinestat_sample(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	online_char_db->foreach(online_char_db, onlinestat_sample_sub, playlimit_date(time(NULL)));
	return 0;
}

static void onlinestat_start(void)
{
	onlinestat_read_conf(ONLINESTAT_CONF_NAME, 0);
	onlinestat_init();
	add_timer_func_list(onlinestat_sample, "onlinestat_sample");
	add_timer_interval(gettick() + 60*1000, onlinestat_sample, 0, 0, 60*1000);
}

// A loaded character: minutes of another day count as 0, and it now belongs to the current date.
void playlimit_stamp(struct mmo_charstatus* p)
{
	if (!playlimit_on) {
		p->play_minutes = p->play_date = 0;
		return;
	}
	p->play_minutes = playlimit_loaded_minutes(p->play_date, play_reset_date, p->play_minutes);
	p->play_date = play_reset_date;
}

//==========================================================================================================
int mmo_char_sql_init(void)
{
	ShowInfo("Begin Initializing.......\n");
	char_db_= db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_RELEASE_DATA, sizeof(int));
	char_pending_db = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_BASE, sizeof(int));
	add_timer_func_list(char_pending_timer, "char_pending_timer");
	add_timer_interval(gettick() + 10*1000, char_pending_timer, 0, 0, 10*1000);
	// memory initialize
	memset(&char_dat, 0, sizeof(struct mmo_charstatus));
	if(char_per_account == 0){
	  ShowStatus("Chars per Account: 'Unlimited'.......\n");
	}else{
		ShowStatus("Chars per Account: '%d'.......\n", char_per_account);
	}

	//the 'set offline' part is now in check_login_conn ...
	//if the server connects to loginserver
	//it will dc all off players
	//and send the loginserver the new state....

	// Force all users offline in sql when starting char-server
	// (useful when servers crashs and don't clean the database)
	set_all_offline_sql();

	ShowInfo("Finished initilizing.......\n");

	return 0;
}

//==========================================================================================================

int make_new_char_sql(int fd, unsigned char *dat)
{
	struct char_session_data *sd;
	char name[NAME_LENGTH];
	char t_name[NAME_LENGTH*2];
	unsigned int i; // Used in for loop and comparing with strlen, safe to be unsigned. [Lance]
	int char_id, temp;

	strncpy(name, dat, NAME_LENGTH);
	name[NAME_LENGTH-1] = '\0'; //Always terminate string.
	normalize_name(name,TRIM_CHARS); //Normalize character name. [Skotlex]
	jstrescapecpy(t_name, name);

	// disabled until fixed >.>
	// Note: escape characters should be added to jstrescape()!
	//mysql_real_escape_string(&mysql_handle, t_name, t_name_temp, sizeof(t_name_temp));

	if (!session_isValid(fd) || !(sd = (struct char_session_data*)session[fd]->session_data))
		return -2;

	ShowInfo("New character request (%d)\n", sd->account_id);

	//check name != main chat nick [LuzZza]
	if(strcmpi(name, main_chat_nick) == 0) {
		ShowInfo("Create char failed (%d): this nick (%s) reserved for mainchat messages.\n", sd->account_id, name);
		return -2;
	}

	//check for charcount (maxchars) :)
	if(char_per_account != 0){
		sprintf(tmp_sql, "SELECT `account_id` FROM `%s` WHERE `account_id` = '%d'", char_db, sd->account_id);
		if(mysql_query(&mysql_handle, tmp_sql)){
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		}
		sql_res = mysql_store_result(&mysql_handle);
		if (sql_res == NULL)
			return -2; // not known how many there are
		{
			//ok
			temp = (int)mysql_num_rows(sql_res);
			if(temp >= char_per_account){
				//hehe .. limit exceeded :P
				ShowInfo("Create char failed (%d): charlimit exceeded.\n", sd->account_id);
				mysql_free_result(sql_res);
				return -2;
			}
			mysql_free_result(sql_res);
		}
	}

	// Check Authorised letters/symbols in the name of the character
	if (char_name_option == 1) { // only letters/symbols in char_name_letters are authorised
		for (i = 0; i < NAME_LENGTH && name[i]; i++)
			if (strchr(char_name_letters, name[i]) == NULL)
				return -2;
	} else if (char_name_option == 2) { // letters/symbols in char_name_letters are forbidden
		for (i = 0; i < NAME_LENGTH && name[i]; i++)
			if (strchr(char_name_letters, name[i]) != NULL)
				return -2;
	} // else, all letters/symbols are authorised (except control char removed before)

	//check stat error
	if ((dat[24]+dat[25]+dat[26]+dat[27]+dat[28]+dat[29]!=6*5 ) || // stats
		(dat[30] >= MAX_CHARS) || // slots (dat[30] can not be negativ)
		(dat[33] <= 0) || (dat[33] >= 24) || // hair style
		(dat[31] >= 9)) { // hair color (dat[31] can not be negativ)
		if (log_char) {
			// char.log to charlog
			sprintf(tmp_sql,"INSERT INTO `%s` (`time`, `char_msg`,`account_id`,`char_num`,`name`,`str`,`agi`,`vit`,`int`,`dex`,`luk`,`hair`,`hair_color`)"
				"VALUES (NOW(), '%s', '%d', '%d', '%s', '%d', '%d', '%d', '%d', '%d', '%d', '%d', '%d')",
				charlog_db,"make new char error", sd->account_id, dat[30], t_name, dat[24], dat[25], dat[26], dat[27], dat[28], dat[29], dat[33], dat[31]);
			inter_write(tmp_sql); // [dbasync]
		}
		ShowWarning("Create char failed (%d): stats error (bot cheat?!)\n", sd->account_id);
		return -2;
	} // for now we have checked: stat points used <31, char slot is less then 9, hair style/color values are acceptable

	// check individual stat value
	for(i = 24; i <= 29; i++) {
		if (dat[i] < 1 || dat[i] > 9) {
			if (log_char) {
				// char.log to charlog
				sprintf(tmp_sql,"INSERT INTO `%s` (`time`, `char_msg`,`account_id`,`char_num`,`name`,`str`,`agi`,`vit`,`int`,`dex`,`luk`,`hair`,`hair_color`)"
					"VALUES (NOW(), '%s', '%d', '%d', '%s', '%d', '%d', '%d', '%d', '%d', '%d', '%d', '%d')",
					charlog_db,"make new char error", sd->account_id, dat[30], t_name, dat[24], dat[25], dat[26], dat[27], dat[28], dat[29], dat[33], dat[31]);
				inter_write(tmp_sql); // [dbasync]
			}
			ShowWarning("Create char failed (%d): stats error (bot cheat?!)\n", sd->account_id);
				return -2;
		}
	} // now we know that every stat has proper value but we have to check if str/int agi/luk vit/dex pairs are correct

	if( ((dat[24]+dat[27]) > 10) || ((dat[25]+dat[29]) > 10) || ((dat[26]+dat[28]) > 10) ) {
		if (log_char) {
			// char.log to charlog
			sprintf(tmp_sql,"INSERT INTO `%s` (`time`, `char_msg`,`account_id`,`char_num`,`name`,`str`,`agi`,`vit`,`int`,`dex`,`luk`,`hair`,`hair_color`)"
					"VALUES (NOW(), '%s', '%d', '%d', '%s', '%d', '%d', '%d', '%d', '%d', '%d', '%d', '%d')",
					charlog_db,"make new char error", sd->account_id, dat[30], t_name, dat[24], dat[25], dat[26], dat[27], dat[28], dat[29], dat[33], dat[31]);
			inter_write(tmp_sql); // [dbasync]
		}
		ShowWarning("Create char failed (%d): stats error (bot cheat?!)\n", sd->account_id);
		return -2;
	} // now when we have passed all stat checks

	if (log_char) {
		// char.log to charlog
		sprintf(tmp_sql,"INSERT INTO `%s`(`time`, `char_msg`,`account_id`,`char_num`,`name`,`str`,`agi`,`vit`,`int`,`dex`,`luk`,`hair`,`hair_color`)"
			"VALUES (NOW(), '%s', '%d', '%d', '%s', '%d', '%d', '%d', '%d', '%d', '%d', '%d', '%d')",
			charlog_db,"make new char", sd->account_id, dat[30], t_name, dat[24], dat[25], dat[26], dat[27], dat[28], dat[29], dat[33], dat[31]);
		inter_write(tmp_sql); // [dbasync]
	}
	//printf("make new char %d-%d %s %d, %d, %d, %d, %d, %d - %d, %d" RETCODE,
	//	fd, dat[30], dat, dat[24], dat[25], dat[26], dat[27], dat[28], dat[29], dat[33], dat[31]);

	//Check Name (already in use?)
	sprintf(tmp_sql, "SELECT 1 FROM `%s` WHERE `name` = '%s'",char_db, t_name);
	if (mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		return -2;
	}
	sql_res = mysql_store_result(&mysql_handle);
	if(sql_res){
		temp = (int)mysql_num_rows(sql_res);
		mysql_free_result(sql_res);
		if (temp > 0) {
			ShowInfo("Create char failed: charname already in use\n");
			return -1;
		}
	}
	if (char_archive_name_taken(t_name)) { // [archive] the name of an archived character: it comes back on a login
		ShowInfo("Create char failed: charname '%s' belongs to an archived character\n", name);
		return -1;
	}

	// check char slot.
	sprintf(tmp_sql, "SELECT `account_id`, `char_num` FROM `%s` WHERE `account_id` = '%d' AND `char_num` = '%d'",char_db, sd->account_id, dat[30]);
	if (mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	sql_res = mysql_store_result(&mysql_handle);

	if (sql_res == NULL)
		return -2; // not known whether the slot is free
	{
		temp = (int)mysql_num_rows(sql_res);
		mysql_free_result(sql_res);
		if (temp > 0) {
			ShowWarning("Create char failed (%d, slot: %d), slot already in use\n", sd->account_id, dat[30]);
			return -2;
		}
	}

	//New Querys [Sirius]
	//Insert the char to the 'chardb' ^^
	sprintf(tmp_sql, "INSERT INTO `%s` (`account_id`, `char_num`, `name`, `zeny`, `str`, `agi`, `vit`, `int`, `dex`, `luk`, `max_hp`, `hp`,"
			"`max_sp`, `sp`, `hair`, `hair_color`, `last_map`, `last_x`, `last_y`, `save_map`, `save_x`, `save_y`) VALUES ("
			"'%d', '%d', '%s', '%d',  '%d', '%d', '%d', '%d', '%d', '%d', '%d', '%d','%d', '%d','%d', '%d', '%s', '%d', '%d', '%s', '%d', '%d')",
			char_db, sd->account_id , dat[30] , t_name, start_zeny, dat[24], dat[25], dat[26], dat[27], dat[28], dat[29],
			(40 * (100 + dat[26])/100) , (40 * (100 + dat[26])/100 ),  (11 * (100 + dat[27])/100), (11 * (100 + dat[27])/100), dat[33], dat[31],
			mapindex_id2name(start_point.map), start_point.x, start_point.y, mapindex_id2name(start_point.map), start_point.x, start_point.y);
	if(mysql_query(&mysql_handle, tmp_sql)){
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		return -2; //No, stop the procedure!
	}
	//Now we need the charid from sql!
	if(mysql_field_count(&mysql_handle) == 0 &&
		sql_new_id_ok(mysql_insert_id(&mysql_handle), INT_MAX, "make_new_char_sql")) // [counters]
		char_id = (int)mysql_insert_id(&mysql_handle);
	else {
		//delete the char ..(no trash in DB!) but how is this possible?
		sprintf(tmp_sql, "DELETE FROM `%s` WHERE `account_id` = '%d' AND `char_num` = '%d' AND `name` = '%s'", char_db, sd->account_id, dat[30], t_name);
		if(mysql_query(&mysql_handle, tmp_sql)){
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		}
		return -2; //XD end of the (World? :P) .. charcreate (denied)
	}
	//Give the char the default items
	//`inventory` (`id`,`char_id`, `nameid`, `amount`, `equip`, `identify`, `refine`, `attribute`, `card0`, `card1`, `card2`, `card3`)
	if (start_weapon > 0) { //add Start Weapon (Knife?)
		sprintf(tmp_sql,"INSERT INTO `%s` (`char_id`,`nameid`, `amount`, `equip`, `identify`) VALUES ('%d', '%d', '%d', '%d', '%d')", inventory_db, char_id, start_weapon,1,0x02,1);
		if (mysql_query(&mysql_handle, tmp_sql)){
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		}
	}
	if (start_armor > 0) { //Add default armor (cotton shirt?)
		sprintf(tmp_sql,"INSERT INTO `%s` (`char_id`,`nameid`, `amount`, `equip`, `identify`) VALUES ('%d', '%d', '%d', '%d', '%d')", inventory_db, char_id, start_armor,1,0x10,1);
		if (mysql_query(&mysql_handle, tmp_sql)){
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		}
	}

	ShowInfo("Created char: account: %d, char: %d, slot: %d, name: %s\n", sd->account_id, char_id, dat[30], name);
	return char_id;
}

/*----------------------------------------------------------------------------------------------------------*/
/* Delete char - davidsiaw */
/*----------------------------------------------------------------------------------------------------------*/
/* Returns 0 if successful
 * Returns < 0 for error
 */
int delete_char_sql(int char_id, int partner_id)
{
	char char_name[NAME_LENGTH], t_name[NAME_LENGTH*2]; //Name needs be escaped.
	int account_id, party_id, guild_id, hom_id, char_base_level;
	inter_write_sync(); // [dbasync] the queued guild writes reach guild_member before its rows are deleted here

	char_pending_drop(char_id); // the character goes away: a failed save of it must not bring it back
	csave_wait_char(char_id); // [csave] and its queued saves land before its rows are deleted
	csnap_forget_char(char_id);

	sprintf(tmp_sql, "SELECT `name`,`account_id`,`party_id`,`guild_id`,`base_level`,`homun_id` FROM `%s` WHERE `char_id`='%d'",char_db, char_id);

	if (mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	
	sql_res = mysql_store_result(&mysql_handle);
		
	if(sql_res)
		sql_row = mysql_fetch_row(sql_res);

	if (sql_res == NULL || sql_row == NULL)
	{
		ShowError("delete_char_sql: Unable to fetch character data, deletion aborted.\n");
		if (sql_res)
			mysql_free_result(sql_res);
		return -1;
	}
	strncpy(char_name, sql_row[0], NAME_LENGTH);
	char_name[NAME_LENGTH-1] = '\0';
	jstrescapecpy(t_name, char_name); //Escape string for sql use... [Skotlex]
	account_id = atoi(sql_row[1]);
	party_id = atoi(sql_row[2]);
	guild_id = atoi(sql_row[3]);
	char_base_level = atoi(sql_row[4]);
	hom_id = atoi(sql_row[5]);
	mysql_free_result(sql_res); //Let's free this as soon as possible to avoid problems later on.

	//check for config char del condition [Lupus]
	if( ( char_del_level > 0 && char_base_level >= char_del_level )
	 || ( char_del_level < 0 && char_base_level <= -char_del_level )
	) {
			ShowInfo("Char deletion aborted: %s, BaseLevel: %i\n",char_name,char_base_level);
			return -1;
	}

	/* Divorce [Wizputer] */
	if (partner_id) {
		sprintf(tmp_sql,"UPDATE `%s` SET `partner_id`='0' WHERE `char_id`='%d'",char_db,partner_id);
		if(mysql_query(&mysql_handle, tmp_sql)) {
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		}
		sprintf(tmp_sql,"DELETE FROM `%s` WHERE (`nameid`='%d' OR `nameid`='%d') AND `char_id`='%d'",inventory_db,WEDDING_RING_M,WEDDING_RING_F,partner_id);
		if(mysql_query(&mysql_handle, tmp_sql)) {
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		}
	}

	//Make the character leave the party [Skotlex]
	if (party_id)
		inter_party_leave(party_id, account_id, char_id);

	/* delete char's pet */
	//Delete the hatched pet if you have one...
	sprintf(tmp_sql,"DELETE FROM `%s` WHERE `char_id`='%d' AND `incuvate` = '0'",pet_db, char_id);
	if(mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	// Komurka's suggested way to clear pets, modified by [Skotlex] (because I always personalize what I do :X)
	//Removing pets that are in the char's inventory....
	// An egg keeps its pet_id as card1 = low word, card2 = high word (pet.c); the old card1|(card2<<2) missed
	// pets from 32768 on and from 65536 on hit another player's pet.
	{	//NOTE: The syntax for multi-table deletes is a bit changed between 4.0 and 4.1 regarding aliases, so we have to consider the version... [Skotlex]
		//Since we only care about the major and minor version, a double conversion is good enough. (4.1.20 -> 4.10000)
		double mysql_version = atof(mysql_get_server_info(&mysql_handle));
		
		sprintf(tmp_sql,
		"delete FROM `%s` USING `%s` as c LEFT JOIN `%s` as i ON c.char_id = i.char_id, `%s` as p WHERE c.char_id = '%d' AND i.card0 = -256 AND p.pet_id = ((i.card1 & 0xFFFF)|((i.card2 & 0xFFFF)<<16))",
			(mysql_version<4.1?pet_db:"p"), char_db, inventory_db, pet_db, char_id);
		
		if(mysql_query(&mysql_handle, tmp_sql)) {
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		}

		//Removing pets that are in the char's cart....
		sprintf(tmp_sql,
		"delete FROM `%s` USING `%s` as c LEFT JOIN `%s` as i ON c.char_id = i.char_id, `%s` as p WHERE c.char_id = '%d' AND i.card0 = -256 AND p.pet_id = ((i.card1 & 0xFFFF)|((i.card2 & 0xFFFF)<<16))",
			(mysql_version<4.1?pet_db:"p"), char_db, cart_db, pet_db, char_id);
		
		if(mysql_query(&mysql_handle, tmp_sql)) {
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		}
	}

	/* remove homunculus */
	if (hom_id)
		inter_delete_homunculus(hom_id);

	/* remove hired mercenary soldier data [Backport] */
	mercenary_owner_delete(char_id);

	/* delete char's friends list */
	sprintf(tmp_sql, "DELETE FROM `%s` WHERE `char_id` = '%d'",friend_db, char_id);
	if(mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	/* delete char from other's friend list */
	//NOTE: Won't this cause problems for people who are already online? [Skotlex]
	sprintf(tmp_sql, "DELETE FROM `%s` WHERE `friend_id` = '%d'",friend_db, char_id);
	if(mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

#ifdef HOTKEY_SAVING
	/* delete hotkeys */
	sprintf(tmp_sql, "DELETE FROM `%s` WHERE `char_id`='%d'", hotkey_db, char_id);
	if(mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
#endif

	/* delete inventory */
	sprintf(tmp_sql,"DELETE FROM `%s` WHERE `char_id`='%d'",inventory_db, char_id);
	if(mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	/* delete cart inventory */
	sprintf(tmp_sql,"DELETE FROM `%s` WHERE `char_id`='%d'",cart_db, char_id);
	if(mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	/* delete memo areas */
	sprintf(tmp_sql,"DELETE FROM `%s` WHERE `char_id`='%d'",memo_db, char_id);
	if(mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	/* delete character registry */
	sprintf(tmp_sql,"DELETE FROM `%s` WHERE `type`=3 AND `char_id`='%d'",reg_db, char_id);
	if(mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	cread_touch(CREAD_CHARREG, char_id);
	
	/* delete skills */
	sprintf(tmp_sql,"DELETE FROM `%s` WHERE `char_id`='%d'",skill_db, char_id);
	if(mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

#ifdef ENABLE_SC_SAVING
	/* status changes */
	sprintf(tmp_sql, "DELETE FROM `%s` WHERE `account_id` = '%d' AND `char_id`='%d'",
		scdata_db, account_id, char_id);
	if(mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
#endif

	if (log_char) {
		sprintf(tmp_sql,"INSERT INTO `%s`(`time`, `account_id`,`char_num`,`char_msg`,`name`) VALUES (NOW(), '%d', '%d', 'Deleted char (CID %d)', '%s')",
		charlog_db, account_id, 0, char_id, t_name);
		inter_write(tmp_sql); // [dbasync]
	}

	/* delete character */
	sprintf(tmp_sql,"DELETE FROM `%s` WHERE `char_id`='%d'",char_db, char_id);
	if(mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	/* No need as we used inter_guild_leave [Skotlex]
	// Also delete info from guildtables.
	sprintf(tmp_sql,"DELETE FROM `%s` WHERE `char_id`='%d'",guild_member_db, char_id);
	if (mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	*/

	// Break the character's guild only when it is that guild's master (guild.char_id). Matching some guild's
	// stored master *name* broke the character's own guild when an unrelated guild carried the same name.
	sprintf(tmp_sql, "SELECT `guild_id` FROM `%s` WHERE `guild_id` = '%d' AND `char_id` = '%d'", guild_db, guild_id, char_id);

	if (!guild_id)
		; // not in a guild: nothing to break or leave
	else if (mysql_query(&mysql_handle, tmp_sql))
	{
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	} else {
		sql_res = mysql_store_result(&mysql_handle);

		if (sql_res == NULL) {
			if (mysql_errno(&mysql_handle) != 0)
			{
				ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
				ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
			}
			return 0; // the character is deleted already
		} else {
			int rows = (int)mysql_num_rows(sql_res);
			mysql_free_result(sql_res);
			if (rows > 0) {
				mapif_parse_BreakGuild(0,guild_id);
			}
			else if (guild_id) //Leave your guild.
				inter_guild_leave(guild_id, account_id, char_id);
		} 
	}
	return 0;
}

//==========================================================================================================

int count_users(void)
{
	int i, users;

	if (login_fd > 0 && session[login_fd]){
		users = 0;
		for(i = 0; i < MAX_MAP_SERVERS; i++) {
			if (server_fd[i] > 0) {
				users += server[i].users;
			}
		}
		return users;
	}
	return 0;
}

/// Writes char data to the buffer in the format used by the client.
/// Used in packets 0x6b (chars info) and 0x6d (new char info)
/// Returns the size (106 or 108)
int mmo_char_tobuf(uint8* buf, struct mmo_charstatus* p)
{
	if( buf == NULL || p == NULL )
		return 0;

	WBUFL(buf,0) = p->char_id;
	WBUFL(buf,4) = p->base_exp;
	WBUFL(buf,8) = p->zeny;
	WBUFL(buf,12) = p->job_exp;
	WBUFL(buf,16) = p->job_level;
	WBUFL(buf,20) = 0; // probably opt1
	WBUFL(buf,24) = 0; // probably opt2
	WBUFL(buf,28) = p->option;
	WBUFL(buf,32) = p->karma;
	WBUFL(buf,36) = p->manner;
	WBUFW(buf,40) = min(p->status_point, SHRT_MAX);
	WBUFW(buf,42) = min(p->hp, SHRT_MAX);
	WBUFW(buf,44) = min(p->max_hp, SHRT_MAX);
	WBUFW(buf,46) = min(p->sp, SHRT_MAX);
	WBUFW(buf,48) = min(p->max_sp, SHRT_MAX);
	WBUFW(buf,50) = DEFAULT_WALK_SPEED; // p->speed;
	WBUFW(buf,52) = p->class_;
	WBUFW(buf,54) = p->hair;
	WBUFW(buf,56) = p->option&0x20 ? 0 : p->weapon; //When the weapon is sent and your option is riding, the client crashes on login!?
	WBUFW(buf,58) = p->base_level;
	WBUFW(buf,60) = min(p->skill_point, SHRT_MAX);
	WBUFW(buf,62) = p->head_bottom;
	WBUFW(buf,64) = p->shield;
	WBUFW(buf,66) = p->head_top;
	WBUFW(buf,68) = p->head_mid;
	WBUFW(buf,70) = p->hair_color;
	WBUFW(buf,72) = p->clothes_color;
	memcpy(WBUFP(buf,74), p->name, NAME_LENGTH);
	WBUFB(buf,98) = min(p->str, UCHAR_MAX);
	WBUFB(buf,99) = min(p->agi, UCHAR_MAX);
	WBUFB(buf,100) = min(p->vit, UCHAR_MAX);
	WBUFB(buf,101) = min(p->int_, UCHAR_MAX);
	WBUFB(buf,102) = min(p->dex, UCHAR_MAX);
	WBUFB(buf,103) = min(p->luk, UCHAR_MAX);
	WBUFW(buf,104) = p->char_num;
	if (char_rename) {
		WBUFW(buf,106) = 1;// Rename bit (0=rename,1=no rename)
		return 108;
	} else {
		return 106;
	}
}

// [cread] The character list of a login: read on the read thread, the packets after it wait (S. 2026-12-27).
struct char_list {
	int account_id, num;
	struct { int char_id, slot, len; uint8 buf[108]; } c[MAX_CHARS];
	struct mmo_charstatus cs;	// scratch
};

static int char_list_work(struct csql* c, int kind, int account_id, void* data)
{
	struct char_list* l = (struct char_list*)data;
	MYSQL_RES* res;
	MYSQL_ROW row;
	l->account_id = account_id;
	sprintf(c->buf, "SELECT " ACHAR_COLS " FROM `%s` WHERE `account_id` = '%d' AND `char_num` < '%d' ORDER BY `char_num`",
		playlimit_on ? ",`play_minutes`,`play_date`" : "", char_db, account_id, MAX_CHARS);
	if ((res = CSQL_SELECT(c)) == NULL)
		return 1;
	while (l->num < MAX_CHARS && (row = mysql_fetch_row(res)) != NULL) {
		memset(&l->cs, 0, sizeof(l->cs));
		achar_row(&l->cs, row);
		l->c[l->num].char_id = l->cs.char_id;
		l->c[l->num].slot = l->cs.char_num;
		l->c[l->num].len = mmo_char_tobuf(l->c[l->num].buf, &l->cs);
		l->num++;
	}
	mysql_free_result(res);
	return 0;
}

static const void* char_list_newest(int kind, int account_id) { return NULL; }

// The session that asked, NULL when it is gone (its fd may belong to another one).
static struct char_session_data* char_list_session(int fd, int login_id1, int account_id)
{
	struct char_session_data* sd;
	if (!session_isActive(fd) || (sd = (struct char_session_data*)session[fd]->session_data) == NULL
	 || sd->account_id != account_id || sd->login_id1 != login_id1 || !sd->char_load_pending)
		return NULL;
	sd->char_load_pending = 0; // its next packets are parsed again
	return sd;
}

static void char_list_reply(int none, int fd, int login_id1, int kind, const void* data)
{
	const struct char_list* l = (const struct char_list*)data;
	struct char_session_data* sd = char_list_session(fd, login_id1, l->account_id);
	int i, j = 24; // offset

	if (sd == NULL)
		return;
	if (save_log)
		ShowInfo("Loading Char Data ("CL_BOLD"%d"CL_RESET")\n",sd->account_id);
	WFIFOHEAD(fd,j + l->num*108); // or 106(!)
	WFIFOW(fd,0) = 0x6b;
	memset(WFIFOP(fd,4), 0, 20); // unknown bytes
	for (i = 0; i < l->num; i++) {
		sd->found_char[i] = l->c[i].char_id;
		if (l->c[i].slot >= 0)
			sd->slot_char[l->c[i].slot] = l->c[i].char_id;
		memcpy(WFIFOP(fd,j), l->c[i].buf, l->c[i].len);
		j += l->c[i].len;
	}
	WFIFOW(fd,2) = j; // packet len
	WFIFOSET(fd,j);
}

static void char_list_failed(int none, int fd, int login_id1, int kind, int account_id)
{
	if (char_list_session(fd, login_id1, account_id) == NULL)
		return;
	// Refused, not an empty list: the player would think the characters are gone.
	WFIFOHEAD(fd,3);
	WFIFOW(fd,0) = 0x6c;
	WFIFOB(fd,2) = 0;
	WFIFOSET(fd,3);
}

static void mmo_char_send006b(int fd, struct char_session_data* sd)
{
	int i;

	set_char_online(-1, 99, sd->account_id);

	for (i = 0; i < MAX_CHARS; i++) {
		sd->found_char[i] = -1;
		sd->slot_char[i] = 0;
	}
	sd->char_load_pending = 1;
	cread_load(CREAD_CHARLIST, sd->account_id, CREAD_NO_FD, fd, sd->login_id1);
}

#ifdef ENABLE_SC_SAVING
// [cread] [csnap] The status changes of a character: saved when it leaves, given once and cleared.
#define SCDATA_SAVED 512
#define SCDATA_SENT 50
struct char_scdata { int account_id, num; struct status_change_data sc[SCDATA_SAVED]; };

static int scdata_read_work(struct csql* c, int kind, int char_id, void* data)
{
	struct char_scdata* r = (struct char_scdata*)data;
	MYSQL_RES* res;
	MYSQL_ROW row;
	sprintf(c->buf, "SELECT type, tick, val1, val2, val3, val4, account_id from `%s` WHERE `char_id`='%d'", scdata_db, char_id);
	if ((res = CSQL_SELECT(c)) == NULL)
		return 1;
	while (r->num < SCDATA_SAVED && (row = mysql_fetch_row(res)) != NULL) {
		struct status_change_data* d = &r->sc[r->num++];
		d->type = atoi(row[0]);
		d->tick = atoi(row[1]);
		d->val1 = atoi(row[2]);
		d->val2 = atoi(row[3]);
		d->val3 = atoi(row[4]);
		d->val4 = atoi(row[5]);
		r->account_id = atoi(row[6]);
	}
	mysql_free_result(res);
	return 0;
}

static int scdata_write(struct csql* c, int char_id, const void* data)
{
	const struct char_scdata* s = (const struct char_scdata*)data;
	int i, tx, errors = 0;
	char* p = c->buf;
	tx = csql_tx_begin(c);
	sprintf(c->buf, "DELETE FROM `%s` WHERE `char_id`='%d'", scdata_db, char_id);
	errors += CSQL_QUERY(c);
	if (!errors && s != NULL && s->num > 0) {
		p += sprintf(p, "INSERT INTO `%s` (`account_id`, `char_id`, `type`, `tick`, `val1`, `val2`, `val3`, `val4`) VALUES ", scdata_db);
		for (i = 0; i < s->num; i++)
			p += sprintf(p, "%s('%d','%d','%hu','%d','%d','%d','%d','%d')", i ? "," : "", s->account_id, char_id,
				s->sc[i].type, s->sc[i].tick, s->sc[i].val1, s->sc[i].val2, s->sc[i].val3, s->sc[i].val4);
		errors += CSQL_QUERY(c);
	}
	return !csql_tx_end(c, tx, errors == 0);
}

static void scdata_read_reply(int fd, int aid, int cid, int kind, const void* data)
{
	const struct char_scdata* r = (const struct char_scdata*)data;
	int n = r->account_id == aid ? r->num : 0;
	if (n > SCDATA_SENT) {
		ShowWarning("Too many status changes for %d:%d, some of them were not loaded.\n", aid, cid);
		n = SCDATA_SENT;
	}
	// [xms] ALWAYS reply with 0x2b1d, even when n==0. The map-server uses this
	// reply as the "sc_data loaded" completion signal for its rAthena-style pc_loaded
	// gate (it defers the initial status block until this arrives so the client never
	// sees a buff-less short block on a cross-server hop). A char with no saved SC must
	// still get the signal, else its deferred status would never be sent.
	WFIFOHEAD(fd,14+n*sizeof(struct status_change_data));
	WFIFOW(fd,0) = 0x2b1d;
	WFIFOW(fd,2) = 14 + n*sizeof(struct status_change_data);
	WFIFOL(fd,4) = aid;
	WFIFOL(fd,8) = cid;
	WFIFOW(fd,12) = n;
	if (n > 0)
		memcpy(WFIFOP(fd,14), r->sc, n*sizeof(struct status_change_data));
	WFIFOSET(fd,WFIFOW(fd,2));
	if (n > 0) //Clear the data once loaded.
		csnap_save(CREAD_SCDATA, cid, aid, cid, NULL);
}
#endif

static void char_reads_register(void)
{
	struct cread_def l = { "character list of account", sizeof(struct char_list), 5, char_list_work, char_list_newest, char_list_reply, NULL, char_list_failed };
	cread_register(CREAD_CHARLIST, &l);
#ifdef ENABLE_SC_SAVING
	{
		struct csnap_def s = { CSAVE_KEY_SCDATA, sizeof(struct char_scdata), 1, scdata_write };
		struct cread_def r = { "status changes", 0, 30, scdata_read_work, NULL, scdata_read_reply, NULL, NULL };
		csnap_register(CREAD_SCDATA, &s, &r);
	}
#endif
}

// [auth-queue] (ТЗ п.8) How long a new login is held while its account is still online (the old map
// session in its 10 s prevent_logout delay + final save, or another char-select connection closing), and
// how often the hold is re-checked. Code 8 only if the old session is still there after that.
// One second longer than the 20 s chardb_waiting_disconnect armed on the first kick: when the map-server
// never answers (e.g. the char was selected but its client never reached the map), that timer marks the
// account offline at 20 s and the held login must still be waiting to take it, not race it to a code 8.
#define CHAR_AUTH_WAIT_MS      21000
#define CHAR_AUTH_WAIT_POLL_MS 250

static void char_auth_ok(int fd, struct char_session_data *sd);

// [auth-queue] Re-check a held login (see char_auth_ok).
static int char_auth_wait_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	int fd = (int)id;
	struct char_session_data* sd;
	if (!session_isActive(fd) || (sd = (struct char_session_data*)session[fd]->session_data) == NULL
		|| sd->account_id != (int)data || sd->auth_wait_tid != tid)
		return 0; // that connection is gone, or its fd now belongs to someone else
	sd->auth_wait_tid = INVALID_TIMER;
	char_auth_ok(fd, sd);
	return 0;
}

static void char_auth_ok(int fd, struct char_session_data *sd)
{
	struct online_char_data* character;
	if (sd->auth_wait_tid != INVALID_TIMER) { // re-entered (e.g. a repeated 0x2713) while held
		delete_timer(sd->auth_wait_tid, char_auth_wait_timer);
		sd->auth_wait_tid = INVALID_TIMER;
	}
	if (max_connect_user && count_users() >= max_connect_user &&
		isGM(sd->account_id) < gm_allow_level) {
		// refuse connection (over populated)
		// [DCMETRIC] ТЗ Причина 3: char-select refused because the server is at max_connect_user.
		ShowWarning("[DCMETRIC] charsel_overpop: aid=%d refused (users=%d >= max=%d) -> 0x6c\n",
			sd->account_id, count_users(), max_connect_user);
		WFIFOHEAD(fd,3);
		WFIFOW(fd,0) = 0x6c;
		WFIFOB(fd,2) = 0;
		WFIFOSET(fd,3);
		return;
	}

	if (online_check && (character = idb_get(online_char_db, sd->account_id)))
	{	// check if character is not online already. [Skotlex]
		// [auth-queue] (ТЗ п.8/9) The account is still online: on a map-server (the old session may stay up
		// to 10 s after the game was closed, prevent_logout, until its final save sets it offline), or
		// through another char-select connection that has not closed yet. The old session is kicked as
		// before, but the NEW login is no longer refused with code 8 at once ("Server still recognizes
		// your last login"): it is held and re-checked every 250 ms, and continues as soon as the account
		// is offline. Code 8 only if the old session is still there after 20 s; every code 8 is logged
		// with the check that fired and how long we waited.
		const char* busy = NULL;
		if (character->fd >= 0 && character->fd != fd) {
			// The recorded char-select connection must still be a live session of THIS account; a stale fd
			// (closed, or reused by someone else) would otherwise lock the account out for good.
			struct char_session_data* osd = session_isActive(character->fd) ? (struct char_session_data*)session[character->fd]->session_data : NULL;
			if (osd == NULL || osd->account_id != sd->account_id) {
				ShowWarning("[DCMETRIC] charsel_stale_fd: aid=%d recorded char-select fd=%d is not its connection any more -> cleared\n",
					sd->account_id, character->fd);
				character->fd = -1;
			}
		}
		if (character->server > -1)
			busy = "still online on a map-server";
		else if (character->fd >= 0 && character->fd != fd)
			busy = "another char-select connection is open"; //There's already a connection from this account that hasn't picked a char yet.

		if (busy != NULL) {
			t_tick now = gettick();
			if (sd->auth_wait_tick == 0) {
				sd->auth_wait_tick = now ? now : 1;
				if (character->server > -1)
				{	//Character already online. KICK KICK KICK
					mapif_disconnectplayer(server_fd[character->server],
						character->account_id, character->char_id, 2);
					if (character->waiting_disconnect == -1)
						character->waiting_disconnect = add_timer(gettick()+20000, chardb_waiting_disconnect, character->account_id, 0);
				}
				ShowInfo("[DCMETRIC] charsel_wait: aid=%d cid=%d %s (map-server %d) -> new login held until it is offline\n",
					sd->account_id, character->char_id, busy, character->server);
			}
			if (DIFF_TICK(now, sd->auth_wait_tick) < CHAR_AUTH_WAIT_MS) {
				sd->auth_wait_tid = add_timer(now + CHAR_AUTH_WAIT_POLL_MS, char_auth_wait_timer, fd, sd->account_id);
				return;
			}
			ShowWarning("[DCMETRIC] charsel_code8: aid=%d %s after %u ms of waiting -> 0x81/8\n",
				sd->account_id, busy, (unsigned int)DIFF_TICK(now, sd->auth_wait_tick));
			sd->auth_wait_tick = 0;
			WFIFOHEAD(fd,3);
			WFIFOW(fd,0) = 0x81;
			WFIFOB(fd,2) = 8;
			WFIFOSET(fd,3);
			return;
		}
		if (sd->auth_wait_tick != 0) {
			ShowInfo("[DCMETRIC] charsel_wait_done: aid=%d account went offline after %u ms -> login continues\n",
				sd->account_id, (unsigned int)DIFF_TICK(gettick(), sd->auth_wait_tick));
			sd->auth_wait_tick = 0;
		}
		character->fd = fd;
	}
	// [csave] The account's last saves are still queued (a relog during a DB stall): hold the login until they
	// are written instead of letting the character list wait for them on the main loop. After 30 s it goes
	// on (the load then waits by itself).
	if (csave_pending_account(sd->account_id) > 0) {
		t_tick now = gettick();
		if (sd->save_wait_tick == 0)
			sd->save_wait_tick = now ? now : 1;
		if (DIFF_TICK(now, sd->save_wait_tick) < 30000) {
			sd->auth_wait_tid = add_timer(now + 20, char_auth_wait_timer, fd, sd->account_id);
			return;
		}
	}
	if (sd->save_wait_tick != 0) {
		unsigned int ms = (unsigned int)DIFF_TICK(gettick(), sd->save_wait_tick);
		if (ms >= 100)
			ShowInfo("csave: login of account %d held %u ms for its queued saves.\n", sd->account_id, ms);
		sd->save_wait_tick = 0;
	}
	sd->authed = 1;
	if (login_fd > 0) {
		// request to login-server to obtain e-mail/time limit
		WFIFOHEAD(login_fd,6);
		WFIFOW(login_fd,0) = 0x2716;
		WFIFOL(login_fd,2) = sd->account_id;
		WFIFOSET(login_fd,6);
	}
	char_archive_restore(sd->account_id); // [archive] an account just brought back from the archive gets its characters
	// send characters to player
	mmo_char_send006b(fd, sd);
}

int send_accounts_tologin(int tid, t_tick tick, intptr_t id, intptr_t data);

int parse_char(int fd);
static void save_accreg2_flush(void);

int parse_fromlogin(int fd)
{
	int i;
	struct char_session_data *sd;
	// only login-server can have an access to here.
	// so, if it isn't the login-server, we disconnect the session.
	if(fd != login_fd)
		set_eof(fd);
	if(session[fd]->eof) {
		if (fd == login_fd) {
			ShowWarning("Connection to login-server lost (connection #%d).\n", fd);
			login_fd = -1;
			loginask_clear(&login_asked);
		}
		do_close(fd);
		return 0;
	}

	sd = (struct char_session_data*)session[fd]->session_data;

	// hehe. no need to set user limit on SQL version. :P
	// but char limitation is good way to maintain server. :D
	while(RFIFOREST(fd) >= 2)
	{
//		printf("parse_fromlogin : %d %d %x\n", fd, RFIFOREST(fd), RFIFOW(fd, 0));

		switch(RFIFOW(fd,0)) {
		case 0x2711:
			if (RFIFOREST(fd) < 3)
				return 0;
			if (RFIFOB(fd,2)) {
				//printf("connect login server error : %d\n", RFIFOB(fd, 2));
				ShowError("Can not connect to login-server.\n");
				ShowError("The server communication passwords (default s1/p1) are probably invalid.\n");
				ShowError("Also, please make sure your login db has the correct communication username/passwords and the gender of the account is S.\n");
				ShowError("The communication passwords are set in map_athena.conf and char_athena.conf\n");
				//exit(1); //fixed for server shutdown.
			}else {
				ShowStatus("Connected to login-server (connection #%d).\n", fd);
				save_accreg2_flush();
				
				//Send online accounts to login server.
				send_accounts_tologin(-1, gettick(), 0, 0);
			
				// if no map-server already connected, display a message...
				for(i = 0; i < MAX_MAP_SERVERS; i++)
					if (server_fd[i] > 0 && server[i].map[0]) // if map-server online and at least 1 map
						break;
				if (i == MAX_MAP_SERVERS)
					ShowStatus("Awaiting maps from map-server.\n");
			}
			RFIFOSKIP(fd,3);
		break;

		case 0x2713:
			if (RFIFOREST(fd) < 51)
				return 0;

			// [loginask] To the connection that asked, if it is still there: another connection that named the same
			// account must not get the confirmation (it was "the first one of the account that is not in yet").
			sd = NULL;
			{
				struct loginask ask;
				i = loginask_pop(&login_asked, RFIFOL(fd,2), &ask) ? ask.fd : -1;
				if (i >= 0 && session_isActive(i) && session[i]->func_parse == parse_char &&
					(sd = (struct char_session_data*)session[i]->session_data) != NULL &&
					(sd->authed || sd->account_id != ask.account_id || sd->login_id1 != ask.login_id1 || sd->login_id2 != ask.login_id2))
					sd = NULL;
			}

			if (sd != NULL) {
				if (RFIFOB(fd,6) != 0) {
					WFIFOHEAD(i,3);
					WFIFOW(i,0) = 0x6c;
					WFIFOB(i,2) = 0x42;
					WFIFOSET(i,3);
				} else {
					memcpy(sd->email, RFIFOP(fd, 7), 40);
					sd->connect_until_time = RFIFOL(fd,47);
					char_auth_ok(i, sd);
				}
			}
			RFIFOSKIP(fd,51);
		break;

		case 0x2717:
			if (RFIFOREST(fd) < 50)
				return 0;
			for(i = 0; i < fd_max; i++) {
				if (session[i] && (sd = (struct char_session_data*)session[i]->session_data)) {
					if (sd->authed && sd->account_id == RFIFOL(fd,2)) {
						memcpy(sd->email, RFIFOP(fd,6), 40);
						sd->connect_until_time = RFIFOL(fd,46);
						break;
					}
				}
			}
			RFIFOSKIP(fd,50);
		break;

		// login-server alive packet
		case 0x2718:
			if (RFIFOREST(fd) < 2)
				return 0;
			RFIFOSKIP(fd,2);
		break;

		// Receiving authentification from Freya-type login server (to avoid char->login->char)
		case 0x2719:
			if (RFIFOREST(fd) < 18)
				return 0;
			// to conserv a maximum of authentification, search if account is already authentified and replace it
			// that will reduce multiple connection too
			for(i = 0; i < AUTH_FIFO_SIZE; i++)
				if (auth_fifo[i].account_id == RFIFOL(fd,2))
					break;
			// if not found, use next value
			if (i == AUTH_FIFO_SIZE) {
				if (auth_fifo_pos >= AUTH_FIFO_SIZE)
					auth_fifo_pos = 0;
				i = auth_fifo_pos;
				auth_fifo_pos++;
			}
			//printf("auth_fifo set (auth #%d) - account: %d, secure: %08x-%08x\n", i, RFIFOL(fd,2), RFIFOL(fd,6), RFIFOL(fd,10));
			auth_fifo[i].account_id = RFIFOL(fd,2);
			auth_fifo[i].char_id = 0;
			auth_fifo[i].login_id1 = RFIFOL(fd,6);
			auth_fifo[i].login_id2 = RFIFOL(fd,10);
			auth_fifo[i].delflag = 2; // 0: auth_fifo canceled/void, 2: auth_fifo received from login/map server in memory, 1: connection authentified
			auth_fifo[i].connect_until_time = 0; // unlimited/unknown time by default (not display in map-server)
			auth_fifo[i].ip = ntohl(RFIFOL(fd,14));
			RFIFOSKIP(fd,18);
		break;

		case 0x2721:	// gm reply. I don't want to support this function.
			if (RFIFOREST(fd) < 10)
				return 0;
/*		Note that this is the code from char-txt! Even uncommenting it will not work.
			printf("0x2721:GM reply\n");
		  {
			int oldacc, newacc;
			unsigned char buf[64];
			if (RFIFOREST(fd) < 10)
				return 0;
			oldacc = RFIFOL(fd, 2);
			newacc = RFIFOL(fd, 6);
			RFIFOSKIP(fd, 10);
			if (newacc > 0) {
				for(i=0;i<char_num;i++){
					if(char_dat[i].account_id==oldacc)
						char_dat[i].account_id=newacc;
				}
			}
			WBUFW(buf,0)=0x2b0b;
			WBUFL(buf,2)=oldacc;
			WBUFL(buf,6)=newacc;
			mapif_sendall(buf,10);
//			printf("char -> map\n");
		  }
*/
			RFIFOSKIP(fd, 10);
		break;

		case 0x2723:	// changesex reply (modified by [Yor])
			if (RFIFOREST(fd) < 7)
				return 0;
		{
			int acc, sex;
			unsigned char buf[16];
			MYSQL_RES* sql_res2;
			acc = RFIFOL(fd,2);
			sex = RFIFOB(fd,6);
			if (acc > 0) {
				csave_wait_account(acc); // [csave] the queued saves of its characters first
				sprintf(tmp_sql, "SELECT `char_id`,`class`,`skill_point`,`guild_id` FROM `%s` WHERE `account_id` = '%d'",char_db, acc);
				if (mysql_query(&mysql_handle, tmp_sql)) {
					ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
					ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
				}
				sql_res2 = mysql_store_result(&mysql_handle);

				while(sql_res2 && (sql_row = mysql_fetch_row(sql_res2))) {
					int char_id, guild_id, jobclass, skill_point, class_;
					char_id = atoi(sql_row[0]);
					jobclass = atoi(sql_row[1]);
					skill_point = atoi(sql_row[2]);
					guild_id = atoi(sql_row[3]);
					class_ = jobclass;
					if (jobclass == JOB_BARD || jobclass == JOB_DANCER ||
					    jobclass == JOB_CLOWN || jobclass == JOB_GYPSY ||
					    jobclass == JOB_BABY_BARD || jobclass == JOB_BABY_DANCER) {
						// job modification
						if (jobclass == JOB_BARD || jobclass == JOB_DANCER) {
							class_ = (sex) ? JOB_BARD : JOB_DANCER;
						} else if (jobclass == JOB_CLOWN || jobclass == JOB_GYPSY) {
							class_ = (sex) ? JOB_CLOWN : JOB_GYPSY;
						} else if (jobclass == JOB_BABY_BARD || jobclass == JOB_BABY_DANCER) {
							class_ = (sex) ? JOB_BABY_BARD : JOB_BABY_DANCER;
						}
						// remove specifical skills of classes 19,20 4020,4021 and 4042,4043
						sprintf(tmp_sql, "SELECT `lv` FROM `%s` WHERE `char_id` = '%d' AND `id` >= '315' AND `id` <= '330'",skill_db, char_id);
						if (mysql_query(&mysql_handle, tmp_sql)) {
							ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
							ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
						}
						sql_res = mysql_store_result(&mysql_handle);
						if (sql_res) {
							while(( sql_row = mysql_fetch_row(sql_res))) {
								skill_point += atoi(sql_row[0]);
							}
							mysql_free_result(sql_res);
						}
						sprintf(tmp_sql, "DELETE FROM `%s` WHERE `char_id` = '%d' AND `id` >= '315' AND `id` <= '330'",skill_db, char_id);
						if (mysql_query(&mysql_handle, tmp_sql)) {
							ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
							ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
						}
					}
					// to avoid any problem with equipment and invalid sex, equipment is unequiped.
					sprintf(tmp_sql, "UPDATE `%s` SET `equip` = '0' WHERE `char_id` = '%d'",inventory_db, char_id);
					if (mysql_query(&mysql_handle, tmp_sql)) {
						ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
						ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
					}
					sprintf(tmp_sql, "UPDATE `%s` SET `class`='%d' , `skill_point`='%d' , `weapon`='0' , `shield`='0' , `head_top`='0' , `head_mid`='0' , `head_bottom`='0' WHERE `char_id` = '%d'",char_db, class_, skill_point, char_id);
					if (mysql_query(&mysql_handle, tmp_sql)) {
						ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
						ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
					}

					if (guild_id)	//If there is a guild, update the guild_member data [Skotlex]
						inter_guild_sex_changed(guild_id, acc, char_id, sex);
				}
				if (sql_res2)
					mysql_free_result(sql_res2);
			}
			// disconnect player if online on char-server
			for(i = 0; i < fd_max; i++) {
				if (session[i] && (sd = (struct char_session_data*)session[i]->session_data)) {
					if (sd->authed && sd->account_id == acc) {
						set_eof(i);
						break;
					}
				}
			}

			WBUFW(buf,0) = 0x2b0d;
			WBUFL(buf,2) = acc;
			WBUFB(buf,6) = sex;
			mapif_sendall(buf, 7);

			RFIFOSKIP(fd,7);
		}
		break;

		// account_reg2Xm
		case 0x2729:
			if (RFIFOREST(fd) < 4 || RFIFOREST(fd) < RFIFOW(fd,2))
				return 0;
		{	//Receive account_reg2 registry, forward to map servers.
			unsigned char buf[ACCOUNT_REG2_NUM*(256+32+2)+16];
			memcpy(buf,RFIFOP(fd,0), RFIFOW(fd,2));
//			WBUFW(buf,0) = 0x2b11;
			WBUFW(buf,0) = 0x3804; //Map server can now receive all kinds of reg values with the same packet. [Skotlex]
			mapif_sendall(buf, WBUFW(buf,2));
			RFIFOSKIP(fd, RFIFOW(fd,2));
		}
		break;

		// State change of account/ban notification (from login-server) by [Yor]
		case 0x2731:
			if (RFIFOREST(fd) < 11)
				return 0;
			// send to all map-servers to disconnect the player
		{
			unsigned char buf[11];
			WBUFW(buf,0) = 0x2b14;
			WBUFL(buf,2) = RFIFOL(fd,2);
			WBUFB(buf,6) = RFIFOB(fd,6); // 0: change of statut, 1: ban
			WBUFL(buf,7) = RFIFOL(fd,7); // status or final date of a banishment
			mapif_sendall(buf, 11);
		}
			// disconnect player if online on char-server
			for(i = 0; i < fd_max; i++) {
				if (session[i] && (sd = (struct char_session_data*)session[i]->session_data)) {
					if (sd->authed && sd->account_id == RFIFOL(fd,2)) {
						set_eof(i);
						break;
					}
				}
			}
			RFIFOSKIP(fd,11);
		break;

		case 0x2732:
			if (RFIFOREST(fd) < 4 || RFIFOREST(fd) < RFIFOW(fd,2))
				return 0;
			if(!char_gm_read) {
				unsigned char buf[32000];
				if (gm_account != NULL)
					aFree(gm_account);
				gm_account = (struct gm_account*)aCalloc(sizeof(struct gm_account) * ((RFIFOW(fd,2) - 4) / 5), 1);
				GM_num = 0;
				for (i = 4; i < RFIFOW(fd,2); i = i + 5) {
					gm_account[GM_num].account_id = RFIFOL(fd,i);
					gm_account[GM_num].level = (int)RFIFOB(fd,i+4);
					//printf("GM account: %d -> level %d\n", gm_account[GM_num].account_id, gm_account[GM_num].level);
					GM_num++;
				}
				ShowStatus("From login-server: receiving information of %d GM accounts.\n", GM_num);
				// send new gm acccounts level to map-servers
				memcpy(buf, RFIFOP(fd,0), RFIFOW(fd,2));
				WBUFW(buf,0) = 0x2b15;
				mapif_sendall(buf, RFIFOW(fd,2));
			}
			RFIFOSKIP(fd,RFIFOW(fd,2)); // also when it is not used: left unread it was parsed again without end
		break;

		// Receive GM accounts [Freya login server packet by Yor]
		case 0x2733:
			if (RFIFOREST(fd) < 7)
				return 0;
		{
			int new_level = 0;
			for(i = 0; i < GM_num; i++)
				if (gm_account[i].account_id == RFIFOL(fd,2)) {
					if (gm_account[i].level != (int)RFIFOB(fd,6)) {
						gm_account[i].level = (int)RFIFOB(fd,6);
						new_level = 1;
					}
					break;
				}
			// if not found, add it
			if (i == GM_num) {
				// limited to 4000, because we send information to char-servers (more than 4000 GM accounts???)
				// int (id) + int (level) = 8 bytes * 4000 = 32k (limit of packets in windows)
				if (((int)RFIFOB(fd,6)) > 0 && GM_num < 4000) {
					if (GM_num == 0) {
						gm_account = (struct gm_account*)aMalloc(sizeof(struct gm_account));
					} else {
						gm_account = (struct gm_account*)aRealloc(gm_account, sizeof(struct gm_account) * (GM_num + 1));
					}
					gm_account[GM_num].account_id = RFIFOL(fd,2);
					gm_account[GM_num].level = (int)RFIFOB(fd,6);
					new_level = 1;
					GM_num++;
					if (GM_num >= 4000)
						ShowWarning("4000 GM accounts found. Next GM accounts are not readed.\n");
				}
			}
			if (new_level == 1) {
				ShowStatus("From login-server: receiving GM account information (%d: level %d).\n", RFIFOL(fd,2), (int)RFIFOB(fd,6));
				//create_online_files(); // not change online file for only 1 player (in next timer, that will be done
				// send gm acccounts level to map-servers
				mapif_send_gmaccounts();
			}

			RFIFOSKIP(fd,7);
		}
		break;

		//Login server request to kick a character out. [Skotlex]
		case 0x2734:
			if (RFIFOREST(fd) < 6)
				return 0;
		{
			struct online_char_data* character;
			int aid = RFIFOL(fd,2);
			if ((character = idb_get(online_char_db, aid)) != NULL)
			{	//Kick out this player.
				if (character->server > -1)
				{	//Kick it from the map server it is on.
					mapif_disconnectplayer(server_fd[character->server], character->account_id, character->char_id, 2);
					if (character->waiting_disconnect == -1)
						character->waiting_disconnect = add_timer(gettick()+15000, chardb_waiting_disconnect, character->account_id, 0);
				} else { //Manual kick from char server.
					struct char_session_data *tsd;
					int i;
					for(i = 0; i < fd_max; i++) {
						if (session[i] && (tsd = (struct char_session_data*)session[i]->session_data) && tsd->authed && tsd->account_id == aid)
						{
							WFIFOHEAD(i,3);
							WFIFOW(i,0) = 0x81;
							WFIFOB(i,2) = 2;
							WFIFOSET(i,3);
							break;
						}
					}
					if (i == fd_max) //Shouldn't happen, but just in case.
						set_char_offline(99, aid);
				}
			}
			RFIFOSKIP(fd,6);
		}
		break;

		case 0x2735:
		{
			unsigned char buf[2];
			uint32 new_ip = 0;

			WBUFW(buf,0) = 0x2b1e;
			mapif_sendall(buf, 2);

			new_ip = host2ip(login_ip_str);
			if (new_ip && new_ip != login_ip) //Update login ip, too.
				login_ip = new_ip;

			new_ip = host2ip(char_ip_str);
			if (new_ip && new_ip != char_ip)
			{	//Update ip.
				char_ip = new_ip;
				ShowInfo("Updating IP for [%s].\n", char_ip_str);
				WFIFOHEAD(fd,6);
				WFIFOW(fd,0) = 0x2736;
				WFIFOL(fd,2) = htonl(char_ip);
				WFIFOSET(fd,6);
			}

			RFIFOSKIP(fd,2);
		}
		break;

		default:
			ShowError("Unknown packet 0x%04x received from login server, disconnecting.\n", RFIFOW(fd,0));
			set_eof(fd);
			return 0;
		}
	}

	RFIFOFLUSH(fd);
	return 0;
}

int request_accreg2(int account_id, int char_id)
{
	if (login_fd > 0) {
		WFIFOHEAD(login_fd,10);
		WFIFOW(login_fd,0) = 0x272e;
		WFIFOL(login_fd,2) = account_id;
		WFIFOL(login_fd,6) = char_id;
		WFIFOSET(login_fd,10);
		return 1;
	}
	return 0;
}

// The newest ## variables of an account that could not be handed to the login-server (it was restarting):
// account_id -> the packet. They were dropped, and the map-server had marked them saved.
static struct dbt* accreg2_pending = NULL;

static void send_accreg2(const unsigned char* packet)
{
	int len = WBUFW(packet,2);
	WFIFOHEAD(login_fd,len);
	memcpy(WFIFOP(login_fd,0), packet, len);
	WFIFOSET(login_fd,len);
}

//Send packet forward to login-server for account saving
int save_accreg2(unsigned char* buf, int len)
{
	unsigned char* packet;
	if (len < 9 || len > 0xffff - 4)
		return 0;
	packet = (unsigned char*)aMalloc(len+4);
	WBUFW(packet,0) = 0x2728;
	WBUFW(packet,2) = len+4;
	memcpy(WBUFP(packet,4), buf, len);
	if (login_fd > 0 && session[login_fd] && !session[login_fd]->eof) {
		send_accreg2(packet);
		aFree(packet);
		return 1;
	}
	if (accreg2_pending == NULL)
		accreg2_pending = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_RELEASE_DATA,sizeof(int));
	ShowWarning("save_accreg2: no login-server, the ## variables of account %d are kept until it is back.\n", WBUFL(buf,0));
	idb_put(accreg2_pending, WBUFL(buf,0), packet); // a whole list: it replaces an older one
	return 0;
}

static int save_accreg2_flush_sub(DBKey key, void* data, va_list ap)
{
	send_accreg2((const unsigned char*)data);
	return 0;
}

// The login-server is back: first what is waiting for it (before it answers any request for these variables).
static void save_accreg2_flush(void)
{
	if (accreg2_pending == NULL || accreg2_pending->size(accreg2_pending) == 0)
		return;
	ShowInfo("save_accreg2: sending the kept ## variables of %d account(s) to the login-server.\n", accreg2_pending->size(accreg2_pending));
	accreg2_pending->foreach(accreg2_pending, save_accreg2_flush_sub);
	accreg2_pending->clear(accreg2_pending, NULL);
}

void char_read_fame_list(void)
{
	int i;
	struct fame_list fame_item;

	// Empty ranking lists
	memset(smith_fame_list, 0, sizeof(smith_fame_list));
	memset(chemist_fame_list, 0, sizeof(chemist_fame_list));
	memset(taekwon_fame_list, 0, sizeof(taekwon_fame_list));
	// Build Blacksmith ranking list
	sprintf(tmp_sql, "SELECT `char_id`,`fame`, `name` FROM `%s` WHERE `fame`>0 AND (`class`='%d' OR `class`='%d' OR `class`='%d') ORDER BY `fame` DESC LIMIT 0,%d", char_db, JOB_BLACKSMITH, JOB_WHITESMITH, JOB_BABY_BLACKSMITH, fame_list_size_smith);
	if (mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	sql_res = mysql_store_result(&mysql_handle);
	if (sql_res) {
		i = 0;
		while((sql_row = mysql_fetch_row(sql_res))) {
			fame_item.id = atoi(sql_row[0]);
			fame_item.fame = atoi(sql_row[1]);
			strncpy(fame_item.name, sql_row[2], NAME_LENGTH);
			memcpy(&smith_fame_list[i], &fame_item, sizeof(struct fame_list));

			if (++i == fame_list_size_smith)
				break;
		}
		mysql_free_result(sql_res);
	}
	// Build Alchemist ranking list
	sprintf(tmp_sql, "SELECT `char_id`,`fame`, `name` FROM `%s` WHERE `fame`>0 AND (`class`='%d' OR `class`='%d' OR `class`='%d') ORDER BY `fame` DESC LIMIT 0,%d", char_db, JOB_ALCHEMIST, JOB_CREATOR, JOB_BABY_ALCHEMIST, fame_list_size_chemist);
	if (mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	sql_res = mysql_store_result(&mysql_handle);
	if (sql_res) {
		i = 0;
		while((sql_row = mysql_fetch_row(sql_res))) {
			fame_item.id = atoi(sql_row[0]);
			fame_item.fame = atoi(sql_row[1]);
			strncpy(fame_item.name, sql_row[2], NAME_LENGTH);

			memcpy(&chemist_fame_list[i], &fame_item, sizeof(struct fame_list));

			if (++i == fame_list_size_chemist)
				break;
		}
		mysql_free_result(sql_res);
	}
	// Build Taekwon ranking list
	sprintf(tmp_sql, "SELECT `char_id`,`fame`, `name` FROM `%s` WHERE `fame`>0 AND (`class`='%d') ORDER BY `fame` DESC LIMIT 0,%d", char_db, JOB_TAEKWON, fame_list_size_taekwon);
	if (mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	sql_res = mysql_store_result(&mysql_handle);
	if (sql_res) {
		i = 0;
		while((sql_row = mysql_fetch_row(sql_res))) {
			fame_item.id = atoi(sql_row[0]);
			fame_item.fame = atoi(sql_row[1]);
			strncpy(fame_item.name, sql_row[2], NAME_LENGTH);

			memcpy(&taekwon_fame_list[i], &fame_item, sizeof(struct fame_list));
			
			if (++i == fame_list_size_taekwon)
				break;
		}
		mysql_free_result(sql_res);
	}
}

// Send map-servers the fame ranking lists
int char_send_fame_list(int fd)
{
	int i, len = 8;
	unsigned char buf[32000];

	WBUFW(buf,0) = 0x2b1b;

	for(i = 0; i < fame_list_size_smith && smith_fame_list[i].id; i++) {
		memcpy(WBUFP(buf, len), &smith_fame_list[i], sizeof(struct fame_list));
		len += sizeof(struct fame_list);
	}
	// add blacksmith's block length
	WBUFW(buf, 6) = len;

	for(i = 0; i < fame_list_size_chemist && chemist_fame_list[i].id; i++) {
		memcpy(WBUFP(buf, len), &chemist_fame_list[i], sizeof(struct fame_list));
		len += sizeof(struct fame_list);
	}
	// add alchemist's block length
	WBUFW(buf, 4) = len;

	for(i = 0; i < fame_list_size_taekwon && taekwon_fame_list[i].id; i++) {
		memcpy(WBUFP(buf, len), &taekwon_fame_list[i], sizeof(struct fame_list));
		len += sizeof(struct fame_list);
	}
	// add total packet length
	WBUFW(buf, 2) = len;

	if (fd != -1)
		mapif_send(fd, buf, len);
	else
		mapif_sendall(buf, len);
	return 0;
}

void char_update_fame_list(int type, int index, int fame)
{
	char buf[9];
	WBUFW(buf,0) = 0x2b22;
	WBUFB(buf,2) = type;
	WBUFB(buf,3) = index;
	WBUFL(buf,4) = fame;
	mapif_sendall(buf, 8);
}

//Loads a character's name and stores it in the buffer given (must be NAME_LENGTH in size)
//Returns 1 on found, 0 on not found (buffer is filled with Unknown char name)
int char_loadName(int char_id, char* name)
{
	sprintf(tmp_sql, "SELECT `name` FROM `%s` WHERE `char_id`='%d'", char_db, char_id);
	if (mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	
	sql_res = mysql_store_result(&mysql_handle);
	sql_row = sql_res?mysql_fetch_row(sql_res):NULL;

	if (sql_row)
		safestrncpy(name, sql_row[0], NAME_LENGTH);
	else
		safestrncpy(name, unknown_char_name, NAME_LENGTH);
	if (sql_res) mysql_free_result(sql_res);

	return (sql_row) ? 1 : 0;
}

int search_mapserver(unsigned short map, uint32 ip, uint16 port);

// [autotrade] 0x2b25: a kept shop's character, without a login (map-server restart). Read on the pool (CREAD_SHOPCHAR).
struct shopchar { struct mmo_charstatus cs; int found; };

// 0x2b26. ok: 1 loaded, 0 no such character (the map-server drops the shop), 2 busy (it asks again later)
static void shopchar_send(int fd, int aid, int cid, int ok, const struct mmo_charstatus* cs)
{
	WFIFOHEAD(fd, 13 + sizeof(struct mmo_charstatus));
	WFIFOW(fd,0) = 0x2b26;
	WFIFOW(fd,2) = 13 + (ok == 1 ? sizeof(struct mmo_charstatus) : 0);
	WFIFOL(fd,4) = aid;
	WFIFOL(fd,8) = cid;
	WFIFOB(fd,12) = ok;
	if (ok == 1)
		memcpy(WFIFOP(fd,13), cs, sizeof(struct mmo_charstatus));
	WFIFOSET(fd, WFIFOW(fd,2));
}

// S. 2026-12-15: the shop is on the map under its own id (AUTOTRADE_ID), so its account may play another character
// meanwhile and keep several shops. Only the character itself in the game (its owner plays it, or its @autotrade logout
// is not through yet) or its shop on another map-server is "busy". A shop left on a map-server that went down (server
// -2) is free. So is a save that is not in the DB yet: the character would be read from before it.
static int shopchar_busy(int id, int aid, int cid)
{
	struct online_char_data* own = (struct online_char_data*)idb_get(online_char_db, aid);
	struct online_char_data* shop = (struct online_char_data*)idb_get(online_char_db, AUTOTRADE_ID(cid));
	if (own != NULL && own->char_id == cid && own->server != -1 && own->server != -2)
		return 1; // the character is in the game (or logging out)
	if (shop != NULL && shop->server > -1 && shop->server != id) {
		ShowInfo("[AUTOTRADE] cid=%d not loaded yet: its shop is on map-server %d\n", cid, shop->server);
		return 1;
	}
	return csave_pending_char(cid) > 0 || char_pending_get(cid) != NULL;
}

static void shopchar_ask(int fd, int id, int aid, int cid)
{
	if (char_pending_get(cid) != NULL)
		char_pending_flush_ex(cid, 0); // a save that failed: once more, without waiting for it
	if (shopchar_busy(id, aid, cid))
		shopchar_send(fd, aid, cid, 2, NULL);
	else
		cread_load(CREAD_SHOPCHAR, cid, fd, aid, cid); // shopchar_reply
}

static int shopchar_work(struct csql* c, int kind, int cid, void* data)
{
	struct shopchar* r = (struct shopchar*)data;
	char err[256] = "";
	r->found = achar_fetch_char(c->h, &r->cs, cid, err, sizeof(err));
	if (err[0])
		safestrncpy(c->err, err, sizeof(c->err));
	return err[0] != 0;
}

static const void* shopchar_newest(int kind, int cid)
{
	return NULL; // while there is a save on its way, the answer is "busy"
}

static void shopchar_reply(int fd, int aid, int cid, int kind, const void* data)
{
	const struct shopchar* r = (const struct shopchar*)data;
	struct online_char_data* shop;
	int id;

	ARR_FIND(0, MAX_MAP_SERVERS, id, server_fd[id] == fd);
	if (id == MAX_MAP_SERVERS)
		return;
	if (shopchar_busy(id, aid, cid)) { // its owner took it, or it was saved, while it was read
		shopchar_send(fd, aid, cid, 2, NULL);
		return;
	}
	if (!r->found || r->cs.account_id != aid) {
		ShowInfo("[AUTOTRADE] cid=%d not loaded: no such character of account %d\n", cid, aid);
		shopchar_send(fd, aid, cid, 0, NULL);
		return;
	}
	memcpy(&char_dat, &r->cs, sizeof(struct mmo_charstatus));
	char_loaded(&char_dat);
	shop = idb_ensure(online_char_db, AUTOTRADE_ID(cid), create_online_char_data);
	shop->char_id = cid;
	shop->server = id;
	shop->autotrade = true; // taken, not online: no char.online, no login-server notice
	shop->confirm_tick = gettick();
	shopchar_send(fd, aid, cid, 1, &char_dat);
}

// The DB does not answer: the map-server asks again. (This used to count as "no such character", and the shop was dropped.)
static void shopchar_failed(int fd, int aid, int cid, int kind, int key)
{
	shopchar_send(fd, aid, cid, 2, NULL);
}

static void shopchar_register(void)
{
	struct cread_def d = { "autotrade character", sizeof(struct shopchar), 5, shopchar_work, shopchar_newest, shopchar_reply, NULL, shopchar_failed };
	cread_register(CREAD_SHOPCHAR, &d);
}

int parse_frommap(int fd)
{
	int i = 0, j = 0;
	int id;

	// Sometimes fd=0, and it will cause server crash. Don't know why. :(
	if (fd <= 0) {
		ShowError("parse_frommap error fd=%d\n", fd);
		return 0;
	}

	for(id = 0; id < MAX_MAP_SERVERS; id++)
		if (server_fd[id] == fd)
			break;
	if(id == MAX_MAP_SERVERS)
		set_eof(fd);
	if(session[fd]->eof) {
		if (id < MAX_MAP_SERVERS) {
			unsigned char buf[16384];
			ShowStatus("Map-server %d (session #%d) has disconnected.\n", id, fd);
			//Notify other map servers that this one is gone. [Skotlex]
			WBUFW(buf,0) = 0x2b20;
			WBUFL(buf,4) = htonl(server[id].ip);
			WBUFW(buf,8) = htons(server[id].port);
			j = 0;
			for(i = 0; i < MAX_MAP_PER_SERVER; i++)
				if (server[id].map[i])
					WBUFW(buf,10+(j++)*4) = server[id].map[i];
			if (j > 0) {
				WBUFW(buf,2) = j * 4 + 10;
				mapif_sendallwos(fd, buf, WBUFW(buf,2));
			}
			memset(&server[id], 0, sizeof(struct mmo_map_server));
			sprintf(tmp_sql, "DELETE FROM `ragsrvinfo` WHERE `index`='%d'", server_fd[id]);
			if (mysql_query(&mysql_handle, tmp_sql)) {
				ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
				ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
			}
			server_fd[id] = -1;
			online_char_db->foreach(online_char_db,char_db_setoffline,id); //Tag relevant chars as 'in disconnected' server.
			inter_storage_guildlock_release(fd); //free any guild-storage locks this map-server held
			cread_fd_closed(fd); // [cread] nobody waits for its reads any more
		}
		do_close(fd);
		return 0;
	}

	while(RFIFOREST(fd) >= 2)
	{
		// [loopmetric] which map-server packet makes the char-server stall (S. 2026-11-21: parse loops up to 1.1 s)
		t_tick slow_t0 = gettick_nocache();
		unsigned char slow_head[12];
		size_t slow_n = RFIFOREST(fd) < sizeof(slow_head) ? RFIFOREST(fd) : sizeof(slow_head);
		memcpy(slow_head, RFIFOP(fd,0), slow_n);
		switch(RFIFOW(fd, 0))
		{

		case 0x2718: // map-server alive packet
			RFIFOSKIP(fd,2);
		break;

		case 0x2af7: // request from map-server to reload GM accounts. Transmission to login-server
			if(char_gm_read) //Re-read gm accounts.
				read_gm_account();
			//Send to login request to reload gm accounts.
			else if (login_fd > 0) { // don't send request if no login-server
				WFIFOHEAD(login_fd,2);
				WFIFOW(login_fd,0) = 0x2709;
				WFIFOSET(login_fd,2);
			}
			RFIFOSKIP(fd,2);
		break;

		case 0x2afa: // Receiving map names list from the map-server
			if (RFIFOREST(fd) < 4 || RFIFOREST(fd) < RFIFOW(fd,2))
				return 0;

			memset(server[id].map, 0, sizeof(server[id].map));
			j = 0;
			for(i = 4; i < RFIFOW(fd,2) && j < MAX_MAP_PER_SERVER; i += 4) {
				server[id].map[j] = RFIFOW(fd,i);
				j++;
			}

			ShowStatus("Map-Server %d connected: %d maps, from IP %d.%d.%d.%d port %d.\n",
						id, j, CONVIP(server[id].ip), server[id].port);
			ShowStatus("Map-server %d loading complete.\n", id);

			if (max_account_id != DEFAULT_MAX_ACCOUNT_ID || max_char_id != DEFAULT_MAX_CHAR_ID)
				mapif_send_maxid(max_account_id, max_char_id); //Send the current max ids to the server to keep in sync [Skotlex]

			WFIFOHEAD(fd, 3 + NAME_LENGTH);
			WFIFOW(fd,0) = 0x2afb;
			WFIFOB(fd,2) = 0;
			memcpy(WFIFOP(fd,3), wisp_server_name, NAME_LENGTH); // name for wisp to player
			WFIFOSET(fd,3+NAME_LENGTH);

			char_send_fame_list(fd); //Send fame list.
			playlimit_send_date(fd); // daily play-time limit: the current date (0 = off)

			{
			unsigned char buf[16384];
			int x;
			if (j == 0) {
				ShowWarning("Map-server %d has NO maps.\n", id);
			} else {
				// Transmitting maps information to the other map-servers
				WBUFW(buf,0) = 0x2b04;
				WBUFW(buf,2) = j * 4 + 10;
				WBUFL(buf,4) = htonl(server[id].ip);
				WBUFW(buf,8) = htons(server[id].port);
				memcpy(WBUFP(buf,10), RFIFOP(fd,4), j * 4);
				mapif_sendallwos(fd, buf, WBUFW(buf,2));
			}
			// Transmitting the maps of the other map-servers to the new map-server
			for(x = 0; x < MAX_MAP_SERVERS; x++) {
				if (server_fd[x] > 0 && x != id) {
					WFIFOHEAD(fd,10 +4*MAX_MAP_PER_SERVER);
					WFIFOW(fd,0) = 0x2b04;
					WFIFOL(fd,4) = htonl(server[x].ip);
					WFIFOW(fd,8) = htons(server[x].port);
					j = 0;
					for(i = 0; i < MAX_MAP_PER_SERVER; i++)
						if (server[x].map[i])
							WFIFOW(fd,10+(j++)*4) = server[x].map[i];
					if (j > 0) {
						WFIFOW(fd,2) = j * 4 + 10;
						WFIFOSET(fd,WFIFOW(fd,2));
					}
				}
			}
			}
			RFIFOSKIP(fd,RFIFOW(fd,2));
		break;

		case 0x2afc: //Packet command is now used for sc_data request. [Skotlex]
			if (RFIFOREST(fd) < 10)
				return 0;
		{
#ifdef ENABLE_SC_SAVING
			cread_load(CREAD_SCDATA, RFIFOL(fd,6), fd, RFIFOL(fd,2), RFIFOL(fd,6)); // scdata_read_reply
#endif
			RFIFOSKIP(fd, 10);
		}
		break;

		case 0x2afe: //set MAP user count
			if (RFIFOREST(fd) < 4)
				return 0;
			if (RFIFOW(fd,2) != server[id].users) {
				server[id].users = RFIFOW(fd,2);
				ShowInfo("User Count: %d (Server: %d)\n", server[id].users, id);
			}
			RFIFOSKIP(fd, 4);
			break;

		case 0x2aff: //set MAP users
			if (RFIFOREST(fd) < 6 || RFIFOREST(fd) < RFIFOW(fd,2))
				return 0;
		{
			//TODO: When data mismatches memory, update guild/party online/offline states.
			int i, aid, cid;
			struct online_char_data* character;

			int listed = RFIFOW(fd,4), shops = 0;
			online_char_db->foreach(online_char_db,char_db_setoffline,id); //Set all chars from this server as 'unknown'
			for(i = 0; i < listed; i++) {
				aid = RFIFOL(fd,6+i*8);
				cid = RFIFOL(fd,6+i*8+4);
				character = idb_ensure(online_char_db, aid, create_online_char_data);
				if (character->server > -1 && character->server != id)
				{
					ShowNotice("Set map user: Character (%d:%d) marked on map server %d, but map server %d claims to have (%d:%d) online!\n",
						character->account_id, character->char_id, character->server, id, aid, cid);
					mapif_disconnectplayer(server_fd[character->server], character->account_id, character->char_id, 2);
				}
				character->server = id;
				character->char_id = cid;
				character->confirm_tick = gettick(); // (B3) this map-server confirms the char is online NOW
				if (character->autotrade)
					shops++;
			}
			server[id].users = listed - shops; // [autotrade] the list keeps the shops taken, the count leaves them out
			//Any chars still in -2 are handled by the stale-reap / cleanup timers.
			RFIFOSKIP(fd,RFIFOW(fd,2));
		}
		break;

		case 0x2b01: // Receive character data from map-server for saving
			if (RFIFOREST(fd) < 4 || RFIFOREST(fd) < RFIFOW(fd,2))
				return 0;
		{
			int aid = RFIFOL(fd,4), cid = RFIFOL(fd,8), size = RFIFOW(fd,2);
			struct online_char_data* character;
			int key = aid; // [autotrade] a shop's online entry is under AUTOTRADE_ID(cid), not its account
			if ((character = (struct online_char_data*)idb_get(online_char_db, AUTOTRADE_ID(cid))) != NULL &&
				character->char_id == cid && character->server == id)
				key = AUTOTRADE_ID(cid);
			if (size - 13 != sizeof(struct mmo_charstatus))
			{
				ShowError("parse_from_map (save-char): Size mismatch! %d != %zu\n", size-13, sizeof(struct mmo_charstatus));
				RFIFOSKIP(fd,size);
				break;
			}
			//Check account only if this ain't final save. Final-save goes through because of the char-map reconnect
			if (RFIFOB(fd,12) || (
				(character = idb_get(online_char_db, key)) != NULL &&
				character->char_id == cid))
			{
				// [csave] queued on the save lane; a failure is kept for a retry when the job is done, and a load
				// of this character waits for its queued saves, so the ack below may go at once
				memcpy(&char_dat, RFIFOP(fd,13), sizeof(struct mmo_charstatus));
				mmo_char_tosql_ex(cid, &char_dat, RFIFOB(fd,12) ? 1 : 0);
			} else {	//This may be valid on char-server reconnection, when re-sending characters that already logged off.
				ShowError("parse_from_map (save-char): Received data for non-existant/offline character (%d:%d).\n", aid, cid);
				sm_rejected++;
				if (metrics_log >= 2) {
					character = (struct online_char_data*)idb_get(online_char_db, aid);
					ShowWarning("[SAVEMETRIC] rejected aid=%d cid=%d name='%s' from_map_server=%d online_state=%s online_cid=%d online_server=%d online_fd=%d\n",
						aid, cid, ((struct mmo_charstatus*)RFIFOP(fd,13))->name, id,
						character == NULL ? "offline" : character->char_id == -1 ? "charselect" : "other_char",
						character ? character->char_id : 0, character ? character->server : -1, character ? character->fd : -1);
				}
				if (!IS_AUTOTRADE_ID(key))
					set_char_online(id, cid, aid);
			}

			if (RFIFOB(fd,12))
			{ //Flag? Set character offline after saving [Skotlex]
				set_char_offline(cid, key);
				WFIFOHEAD(fd,10);
				WFIFOW(fd,0) = 0x2b21; //Save ack only needed on final save.
				WFIFOL(fd,2) = key; // the map-server finds the character by its unit id
				WFIFOL(fd,6) = cid;
				WFIFOSET(fd,10);
			}
			RFIFOSKIP(fd,size);
		}
		break;

		case 0x2b02: // req char selection
			if (RFIFOREST(fd) < 18)
				return 0;

			if (auth_fifo_pos >= AUTH_FIFO_SIZE)
				auth_fifo_pos = 0;

			auth_fifo[auth_fifo_pos].account_id = RFIFOL(fd,2);
			auth_fifo[auth_fifo_pos].char_id = 0;
			auth_fifo[auth_fifo_pos].login_id1 = RFIFOL(fd,6);
			auth_fifo[auth_fifo_pos].login_id2 = RFIFOL(fd,10);
			auth_fifo[auth_fifo_pos].delflag = 2;
			auth_fifo[auth_fifo_pos].connect_until_time = 0; // unlimited/unknown time by default (not display in map-server)
			auth_fifo[auth_fifo_pos].ip = ntohl(RFIFOL(fd,14));
			auth_fifo_pos++;
			WFIFOHEAD(fd,7);
			WFIFOW(fd,0) = 0x2b03;
			WFIFOL(fd,2) = RFIFOL(fd,2);
			WFIFOB(fd,6) = 0;
			WFIFOSET(fd,7);
			RFIFOSKIP(fd,18);
		break;

		case 0x2b05: // request "change map server"
			if (RFIFOREST(fd) < 35)
				return 0;
		{
			int map_id, map_fd = -1;
			struct online_char_data* data;
			struct mmo_charstatus* char_data;

			map_id = search_mapserver(RFIFOW(fd,18), ntohl(RFIFOL(fd,24)), ntohs(RFIFOW(fd,28))); //Locate mapserver by ip and port.
			if (map_id >= 0)
				map_fd = server_fd[map_id];
			//Char should just had been saved before this packet, so this should be safe. [Skotlex]
			// a save that failed holds the newest state (the cache keeps the last stored one)
			char_data = char_pending_get(RFIFOL(fd,14));
			if (char_data == NULL)
				char_data = uidb_get(char_db_,RFIFOL(fd,14));
			if (char_data == NULL)
			{	//Really shouldn't happen.
				if (mmo_char_fromsql(RFIFOL(fd,14), &char_dat, true)) // else refused below, not sent an empty character
					char_data = &char_dat;
			}
			//Tell the new map server about this player using Kevin's new auth packet. [Skotlex]
			if (map_fd >= 0 && session[map_fd] && char_data)
			{	//Send the map server the auth of this player.
				//Update the "last map" as this is where the player must be spawned on the new map server.
				char_data->last_point.map = RFIFOW(fd,18);
				char_data->last_point.x = RFIFOW(fd,20);
				char_data->last_point.y = RFIFOW(fd,22);
				char_data->sex = RFIFOB(fd,30);

				WFIFOHEAD(map_fd, 20 + sizeof(struct mmo_charstatus));
				WFIFOW(map_fd,0) = 0x2afd;
				WFIFOW(map_fd,2) = 20 + sizeof(struct mmo_charstatus);
				WFIFOL(map_fd,4) = RFIFOL(fd,2); //Account ID
				WFIFOL(map_fd,8) = RFIFOL(fd,6); //Login1
				WFIFOL(map_fd,16) = RFIFOL(fd,10); //Login2
				WFIFOL(map_fd,12) = 0; //TODO: connect_until_time, how do I figure it out right now?
				memcpy(WFIFOP(map_fd,20), char_data, sizeof(struct mmo_charstatus));
				WFIFOSET(map_fd, WFIFOW(map_fd,2));
				data = idb_ensure(online_char_db, RFIFOL(fd, 2), create_online_char_data);
				data->char_id = char_data->char_id;
				data->server = map_id; //Update server where char is.

				//Reply with an ack.
				WFIFOHEAD(fd,30);
				WFIFOW(fd,0) = 0x2b06;
				memcpy(WFIFOP(fd,2), RFIFOP(fd,2), 28);
				WFIFOSET(fd,30);
			} else { //Reply with nak
				WFIFOHEAD(fd,30);
				WFIFOW(fd,0) = 0x2b06;
				memcpy(WFIFOP(fd,2), RFIFOP(fd,2), 28);
				WFIFOL(fd,6) = 0; //Set login1 to 0.
				WFIFOSET(fd,30);
			}
			RFIFOSKIP(fd,35);
		}
		break;

		case 0x2b08: // char name request
			if (RFIFOREST(fd) < 6)
				return 0;

			WFIFOHEAD(fd,30);
			WFIFOW(fd,0) = 0x2b09;
			WFIFOL(fd,2) = RFIFOL(fd,2);
			char_loadName((int)RFIFOL(fd,2), (char*)WFIFOP(fd,6));
			WFIFOSET(fd,30);

			RFIFOSKIP(fd,6);
		break;

		case 0x2b0a: // request to become GM
			if (RFIFOREST(fd) < 4 || RFIFOREST(fd) < RFIFOW(fd,2))
				return 0;
			/*
			memcpy(WFIFOP(login_fd,2),RFIFOP(fd,2),RFIFOW(fd,2)-2);
			WFIFOW(login_fd,0)=0x2720;
			WFIFOSET(login_fd,RFIFOW(fd,2));
//			printf("char : change gm -> login %d %s %d\n", RFIFOL(fd, 4), RFIFOP(fd, 8), RFIFOW(fd, 2));
			*/
			ShowWarning("packet 0x2ba (become GM) is not supported by the Char-Server.\n");
			RFIFOSKIP(fd, RFIFOW(fd, 2));
		break;

		case 0x2b0c: // Map server send information to change an email of an account -> login-server
			if (RFIFOREST(fd) < 86)
				return 0;
			if (login_fd > 0) { // don't send request if no login-server
				WFIFOHEAD(login_fd,86);
				memcpy(WFIFOP(login_fd,0), RFIFOP(fd,0),86); // 0x2722 <account_id>.L <actual_e-mail>.40B <new_e-mail>.40B
				WFIFOW(login_fd,0) = 0x2722;
				WFIFOSET(login_fd,86);
			}
			RFIFOSKIP(fd, 86);
		break;

		case 0x2b0e: // Request from map-server to change an account's status (all operations are transmitted to login-server)
			if (RFIFOREST(fd) < 44)
				return 0;
		{
			char character_name[NAME_LENGTH], t_name[NAME_LENGTH*2];
			int acc = RFIFOL(fd,2); // account_id of who ask (-1 if nobody)
			memcpy(character_name, RFIFOP(fd,6), NAME_LENGTH);
			character_name[NAME_LENGTH-1] = '\0';
			jstrescapecpy(t_name, character_name); //Escape string for sql use... [Skotlex]
			// prepare answer
			WFIFOHEAD(fd,34);
			WFIFOW(fd,0) = 0x2b0f; // answer
			WFIFOL(fd,2) = acc; // who want do operation
			WFIFOW(fd,30) = RFIFOW(fd, 30); // type of operation: 1-block, 2-ban, 3-unblock, 4-unban
			sprintf(tmp_sql, "SELECT `account_id`,`name` FROM `%s` WHERE `name` = '%s'",char_db, t_name);

			if (mysql_query(&mysql_handle, tmp_sql)) {
				ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
				ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
			}

			sql_res = mysql_store_result(&mysql_handle);

			if (sql_res) {
				if (mysql_num_rows(sql_res)) {
					sql_row = mysql_fetch_row(sql_res);
					safestrncpy((char*)WFIFOP(fd,6), sql_row[1], NAME_LENGTH); // put correct name if found
					WFIFOW(fd,32) = 0; // answer: 0-login-server request done, 1-player not found, 2-gm level too low, 3-login-server offline
					switch(RFIFOW(fd, 30)) {
					case 1: // block
						if (acc == -1 || isGM(acc) >= isGM(atoi(sql_row[0]))) {
							if (login_fd > 0) { // don't send request if no login-server
								WFIFOHEAD(login_fd,10);
								WFIFOW(login_fd,0) = 0x2724;
								WFIFOL(login_fd,2) = atoi(sql_row[0]); // account value
								WFIFOL(login_fd,6) = 5; // status of the account
								WFIFOSET(login_fd,10);
							} else
								WFIFOW(fd,32) = 3; // answer: 0-login-server request done, 1-player not found, 2-gm level too low, 3-login-server offline
						} else
							WFIFOW(fd,32) = 2; // answer: 0-login-server request done, 1-player not found, 2-gm level too low, 3-login-server offline
						break;
					case 2: // ban
						if (acc == -1 || isGM(acc) >= isGM(atoi(sql_row[0]))) {
							if (login_fd > 0) { // don't send request if no login-server
								WFIFOHEAD(login_fd,18);
								WFIFOW(login_fd, 0) = 0x2725;
								WFIFOL(login_fd, 2) = atoi(sql_row[0]); // account value
								WFIFOW(login_fd, 6) = RFIFOW(fd,32); // year
								WFIFOW(login_fd, 8) = RFIFOW(fd,34); // month
								WFIFOW(login_fd,10) = RFIFOW(fd,36); // day
								WFIFOW(login_fd,12) = RFIFOW(fd,38); // hour
								WFIFOW(login_fd,14) = RFIFOW(fd,40); // minute
								WFIFOW(login_fd,16) = RFIFOW(fd,42); // second
								WFIFOSET(login_fd,18);
							} else
								WFIFOW(fd,32) = 3; // answer: 0-login-server request done, 1-player not found, 2-gm level too low, 3-login-server offline
						} else
							WFIFOW(fd,32) = 2; // answer: 0-login-server request done, 1-player not found, 2-gm level too low, 3-login-server offline
						break;
					case 3: // unblock
						if (acc == -1 || isGM(acc) >= isGM(atoi(sql_row[0]))) {
							if (login_fd > 0) { // don't send request if no login-server
								WFIFOHEAD(login_fd,10);
								WFIFOW(login_fd,0) = 0x2724;
								WFIFOL(login_fd,2) = atoi(sql_row[0]); // account value
								WFIFOL(login_fd,6) = 0; // status of the account
								WFIFOSET(login_fd,10);
							} else
								WFIFOW(fd,32) = 3; // answer: 0-login-server request done, 1-player not found, 2-gm level too low, 3-login-server offline
						} else
							WFIFOW(fd,32) = 2; // answer: 0-login-server request done, 1-player not found, 2-gm level too low, 3-login-server offline
						break;
					case 4: // unban
						if (acc == -1 || isGM(acc) >= isGM(atoi(sql_row[0]))) {
							if (login_fd > 0) { // don't send request if no login-server
								WFIFOHEAD(login_fd,6);
								WFIFOW(login_fd,0) = 0x272a;
								WFIFOL(login_fd,2) = atoi(sql_row[0]); // account value
								WFIFOSET(login_fd,6);
							} else
								WFIFOW(fd,32) = 3; // answer: 0-login-server request done, 1-player not found, 2-gm level too low, 3-login-server offline
						} else
							WFIFOW(fd,32) = 2; // answer: 0-login-server request done, 1-player not found, 2-gm level too low, 3-login-server offline
						break;
					case 5: // changesex
						if (acc == -1 || isGM(acc) >= isGM(atoi(sql_row[0]))) {
							if (login_fd > 0) { // don't send request if no login-server
								WFIFOHEAD(login_fd,6);
								WFIFOW(login_fd,0) = 0x2727;
								WFIFOL(login_fd,2) = atoi(sql_row[0]); // account value
								WFIFOSET(login_fd,6);
							} else
								WFIFOW(fd,32) = 3; // answer: 0-login-server request done, 1-player not found, 2-gm level too low, 3-login-server offline
						} else
							WFIFOW(fd,32) = 2; // answer: 0-login-server request done, 1-player not found, 2-gm level too low, 3-login-server offline
						break;
					}
				} else {
					// character name not found
					memcpy(WFIFOP(fd,6), character_name, NAME_LENGTH);
					WFIFOW(fd,32) = 1; // answer: 0-login-server request done, 1-player not found, 2-gm level too low, 3-login-server offline
				}
				// send answer if a player ask, not if the server ask
				if (acc != -1) {
					WFIFOSET(fd, 34);
				}
				mysql_free_result(sql_res);
			}

			RFIFOSKIP(fd, 44);
		}
		break;

//		case 0x2b0f: Not used anymore, available for future use

		case 0x2b10: // Update and send fame ranking list
			if (RFIFOREST(fd) < 11)
				return 0;
		{
			int cid = RFIFOL(fd, 2);
			int fame = RFIFOL(fd, 6);
			char type = RFIFOB(fd, 10);
			int size;
			struct fame_list* list;
			int player_pos;
			int fame_pos;

			switch(type)
			{
				case 1:  size = fame_list_size_smith;   list = smith_fame_list;   break;
				case 2:  size = fame_list_size_chemist; list = chemist_fame_list; break;
				case 3:  size = fame_list_size_taekwon; list = taekwon_fame_list; break;
				default: size = 0;                      list = NULL;              break;
			}

			ARR_FIND(0, size, player_pos, list[player_pos].id == cid);// position of the player
			ARR_FIND(0, size, fame_pos, list[fame_pos].fame <= fame);// where the player should be

			if( player_pos == size && fame_pos == size )
				;// not on list and not enough fame to get on it
			else if( fame_pos == player_pos )
			{// same position
				list[player_pos].fame = fame;
				char_update_fame_list(type, player_pos, fame);
			}
			else
			{// move in the list
				if( player_pos == size )
				{// new ranker - not in the list
					ARR_MOVE(size - 1, fame_pos, list, struct fame_list);
					list[fame_pos].id = cid;
					list[fame_pos].fame = fame;
					char_loadName(cid, list[fame_pos].name);
				}
				else
				{// already in the list
					if( fame_pos == size )
						--fame_pos;// move to the end of the list
					ARR_MOVE(player_pos, fame_pos, list, struct fame_list);
					list[fame_pos].fame = fame;
				}
				char_send_fame_list(-1);
			}

			RFIFOSKIP(fd,11);
		}
		break;

		case 0x2b16: // Receive rates [Wizputer]
			if (RFIFOREST(fd) < 10 || RFIFOREST(fd) < RFIFOW(fd,8))
				return 0;
		{
			char motd[256], t_name[2*sizeof(char)*sizeof(server_name)+1], t_motd[512]; //Required for jstrescapecpy [Skotlex]
			strncpy(motd, RFIFOP(fd,10), 255); //First copy it to make sure the motd fits.
			motd[255]='\0';
			jstrescapecpy(t_motd,motd);
			jstrescapecpy(t_name,server_name);

			sprintf(tmp_sql, "INSERT INTO `ragsrvinfo` SET `index`='%d',`name`='%s',`exp`='%d',`jexp`='%d',`drop`='%d',`motd`='%s'",
				fd, t_name, RFIFOW(fd,2), RFIFOW(fd,4), RFIFOW(fd,6), t_motd);
			if (mysql_query(&mysql_handle, tmp_sql)) {
				ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
				ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
			}
			RFIFOSKIP(fd,RFIFOW(fd,8));
		}
		break;

		case 0x2b25: // [autotrade] load a kept autotrade shop's character without a login (map-server restart)
			if (RFIFOREST(fd) < 11)
				return 0;
			shopchar_ask(fd, id, RFIFOL(fd,2), RFIFOL(fd,6)); // <sex>.B is not needed: the map-server has it with the shop
			RFIFOSKIP(fd,11);
		break;

		case 0x2b28: // [onlinestat] <aid>.L <cid>.L <minutes>.L <kind>.B: minutes paid (0 @buyplaytime, 1 @autopay)
			if (RFIFOREST(fd) < 15)
				return 0;
		{
			int aid = RFIFOL(fd,2), cid = RFIFOL(fd,6), minutes = (int)RFIFOL(fd,10), kind = RFIFOB(fd,14);
			struct mmo_charstatus* cp = (struct mmo_charstatus*)idb_get(char_db_, cid);
			RFIFOSKIP(fd,15);
			if (minutes > 0)
				onlinestat_add(playlimit_date(time(NULL)), cid, aid, cp ? cp->name : "", 0,
					kind == 0 ? minutes : 0, kind == 1 ? minutes : 0);
		}
		break;

		case 0x2b29: // [playlimit] <aid>.L <seconds>.L: refuse the account at the login-server for a while
			if (RFIFOREST(fd) < 10)
				return 0;
			if (login_fd > 0 && session[login_fd]) {
				WFIFOHEAD(login_fd, 10);
				WFIFOW(login_fd,0) = 0x2738;
				WFIFOL(login_fd,2) = RFIFOL(fd,2);
				WFIFOL(login_fd,6) = RFIFOL(fd,6);
				WFIFOSET(login_fd, 10);
			}
			RFIFOSKIP(fd,10);
		break;

		case 0x2b27: // [autotrade] the character is an autotrader now: taken, but not online
			if (RFIFOREST(fd) < 10)
				return 0;
		{
			int aid = RFIFOL(fd,2), cid = RFIFOL(fd,6);
			struct online_char_data* character = (struct online_char_data*)idb_get(online_char_db, aid);
			RFIFOSKIP(fd,10);
			if (character == NULL || character->char_id != cid)
				break;
			character->autotrade = true;
			sprintf(tmp_sql, "UPDATE `%s` SET `online`='0' WHERE `char_id`='%d'", char_db, cid);
			inter_write(tmp_sql); // [csave] queued: a save of this character in progress holds its row
			if (!IS_AUTOTRADE_ID(aid) && login_fd > 0 && !session[login_fd]->eof) { // the login-server: not online
				WFIFOHEAD(login_fd,6);
				WFIFOW(login_fd,0) = 0x272c;
				WFIFOL(login_fd,2) = aid;
				WFIFOSET(login_fd,6);
			}
		}
		break;

		case 0x2b17: // Character disconnected set online 0 [Wizputer]
			if (RFIFOREST(fd) < 10)
				return 0;
			set_char_offline(RFIFOL(fd,2),RFIFOL(fd,6));
			RFIFOSKIP(fd,10);
		break;

		case 0x2b18: // Reset all chars to offline [Wizputer]
			set_all_offline(id);
			RFIFOSKIP(fd,2);
		break;

		case 0x2b19: // Character set online [Wizputer]
			if (RFIFOREST(fd) < 10)
				return 0;
			set_char_online(id, RFIFOL(fd,2),RFIFOL(fd,6));
			RFIFOSKIP(fd,10);
		break;

		case 0x2b1a: // Build and send fame ranking lists [DracoRPG]
			if (RFIFOREST(fd) < 2)
				return 0;
			char_read_fame_list();
			char_send_fame_list(-1);
			RFIFOSKIP(fd,2);
		break;

		case 0x2b1c: //Request to save status change data. [Skotlex]
			if (RFIFOREST(fd) < 4 || RFIFOREST(fd) < RFIFOW(fd,2))
				return 0;
		{
#ifdef ENABLE_SC_SAVING
			struct char_scdata* sc = (struct char_scdata*)aCalloc(1, sizeof(struct char_scdata));
			sc->account_id = RFIFOL(fd, 4);
			sc->num = min(RFIFOW(fd, 12), SCDATA_SAVED);
			memcpy(sc->sc, RFIFOP(fd, 14), sc->num*sizeof(struct status_change_data));
			if (sc->num > 0)
				csnap_save(CREAD_SCDATA, RFIFOL(fd, 8), sc->account_id, RFIFOL(fd, 8), sc);
			aFree(sc);
#endif
			RFIFOSKIP(fd, RFIFOW(fd, 2));
		}
		break;

		case 0x2736: // ip address update
			if (RFIFOREST(fd) < 6) return 0;
			server[id].ip = ntohl(RFIFOL(fd, 2));
			ShowInfo("Updated IP address of map-server #%d to %d.%d.%d.%d.\n", id, CONVIP(server[id].ip));
			RFIFOSKIP(fd,6);
		break;

		default:
		{
			// inter server - packet
			int r = inter_parse_frommap(fd);
			if (r == 1) break;		// processed
			if (r == 2) return 0;	// need more packet

			// no inter server packet. no char server packet -> disconnect
			ShowError("Unknown packet 0x%04x from map server, disconnecting.\n", RFIFOW(fd,0));
			attacklog_packet(fd, "map-server", "unknown_packet: 0x%04x from a map-server, disconnected", RFIFOW(fd,0)); // [attack]
			set_eof(fd);
			return 0;
		}
		} // switch
		{	// [loopmetric] one packet over 200 ms: its id and first bytes (0x2b01 save: aid at 4, cid at 8)
			t_tick ms = DIFF_TICK(gettick_nocache(), slow_t0);
			if (ms >= 200) {
				char hex[3 * sizeof(slow_head) + 1];
				size_t h;
				for (h = 0; h < slow_n; h++)
					sprintf(hex + 3 * h, "%02x ", slow_head[h]);
				char at[16];
				time_t now = time(NULL);
				hex[3 * slow_n] = '\0';
				strftime(at, sizeof(at), "%H:%M:%S", localtime(&now));
				ShowWarning("[LOOPMETRIC] slow_packet at=%s from map-server #%d: 0x%04x took %d ms (aid=%d cid=%d) head=%s\n",
					at, id, slow_n >= 2 ? slow_head[0] | slow_head[1] << 8 : 0, (int)ms,
					slow_n >= 8 ? (int)(slow_head[4] | slow_head[5] << 8 | slow_head[6] << 16 | (unsigned)slow_head[7] << 24) : 0,
					slow_n >= 12 ? (int)(slow_head[8] | slow_head[9] << 8 | slow_head[10] << 16 | (unsigned)slow_head[11] << 24) : 0, hex);
			}
		}
	} // while

	return 0;
}

// Searches for the mapserver that has a given map (and optionally ip/port, if not -1).
// If found, returns the server's index in the 'server' array (otherwise returns -1).
int search_mapserver(unsigned short map, uint32 ip, uint16 port)
{
	int i, j;

	for(i = 0; i < MAX_MAP_SERVERS; i++)
	{
		if (server_fd[i] > 0
		&& (ip == (uint32)-1 || server[i].ip == ip)
		&& (port == (uint16)-1 || server[i].port == port))
		{
			for (j = 0; j < MAX_MAP_PER_SERVER && server[i].map[j]; j++)
				if (server[i].map[j] == map)
					return i;
		}
	}

	return -1;
}

int char_mapif_init(int fd)
{
	return inter_mapif_init(fd);
}

//--------------------------------------------
// Test to know if an IP come from LAN or WAN.
//--------------------------------------------
int lan_subnetcheck(uint32 ip)
{
	int i;

	for(i = 0; i < subnet_count; i++) {

		if((subnet[i].subnet & subnet[i].mask) == (ip & subnet[i].mask)) {

			ShowInfo("Subnet check [%u.%u.%u.%u]: Matches "CL_CYAN"%u.%u.%u.%u/%u.%u.%u.%u"CL_RESET"\n",
				CONVIP(ip), CONVIP(subnet[i].subnet), CONVIP(subnet[i].mask));

			return subnet[i].map_ip;
		}
	}

	ShowInfo("Subnet check [%u.%u.%u.%u]: "CL_CYAN"WAN"CL_RESET"\n", CONVIP(ip));
	return 0;
}

//==========================================================================================================
// Asynchronous character load on char-select (0x66). See char_async_load.h.
//
// The 8 SELECTs of a full character load used to run synchronously on the game
// thread, serialising every player's login behind the DB round-trips. Here the
// SELECTs run on a worker thread (its own connection) into a per-request ctx,
// and the game thread finishes the handoff (cache write + 0x71 + auth_fifo +
// 0x2afd + set_char_online) in char_load_done(), revalidating the session first.
//==========================================================================================================
extern char default_codepage[32]; // from inter.c (char DB SET NAMES)
ACharLane* char_load_lane = NULL;

struct achar_ctx {
	int fd;
	int account_id, char_num;
	int login_id1, login_id2, sex;
	int connect_until_time;
	uint32 ip;
	int ok;                 // worker result: 1 = char loaded, 0 = not found / error
	char err[256];          // worker result: what failed, empty when the character just wasn't found
	struct mmo_charstatus cs;
};

// WORKER thread: note a failed query; the whole load then fails. A character sent with a section it could
// not read left empty would have the stored rows deleted by its next save (skills at once, items at the
// first change), so no character at all is the better outcome.
static int achar_fail(MYSQL* conn, char* err, size_t err_size, const char* what)
{
	snprintf(err, err_size, "%s: %s", what, conn ? mysql_error(conn) : "no DB connection");
	return 0;
}

// Thread-safe full character load: runs on the WORKER thread with its own connection and LOCAL buffers only
// (and on the game thread for mmo_char_fromsql_full). Writes NO shared game state: the char_db_ cache write
// stays on the game thread. 0 = failed (err) or no such character (err empty).
static int achar_fetch_char(MYSQL* conn, struct mmo_charstatus* cs, int char_id, char* err, size_t err_size)
{
	char q[4096];
	char* p;
	MYSQL_RES* res;
	MYSQL_ROW row;
	int i, j, n;

	memset(cs, 0, sizeof(*cs));
	cs->char_id = char_id;

	// 1. char row
	snprintf(q, sizeof(q), "SELECT " ACHAR_COLS " FROM `%s` WHERE `char_id` = '%d'", playlimit_on ? ",`play_minutes`,`play_date`" : "", char_db, char_id);
	if (mysql_query(conn, q) || !(res = mysql_store_result(conn))) return achar_fail(conn, err, err_size, "char");
	row = mysql_fetch_row(res);
	if (!row) { mysql_free_result(res); return 0; }
	achar_row(cs, row);
	mysql_free_result(res);

	// 2. memo
	snprintf(q, sizeof(q), "SELECT `map`,`x`,`y` FROM `%s` WHERE `char_id`='%d' ORDER by `memo_id`", memo_db, char_id);
	if (mysql_query(conn, q) || !(res = mysql_store_result(conn))) return achar_fail(conn, err, err_size, "memo");
	{
		for (i = 0; (row = mysql_fetch_row(res)) && i < MAX_MEMOPOINTS; i++) {
			cs->memo_point[i].map = mapindex_name2id(row[0]);
			cs->memo_point[i].x = atoi(row[1]);
			cs->memo_point[i].y = atoi(row[2]);
		}
		mysql_free_result(res);
	}

	// 3. inventory
	p = q;
	p += sprintf(p, "SELECT `id`, `nameid`, `amount`, `equip`, `identify`, `refine`, `attribute`");
	for (j = 0; j < MAX_SLOTS; j++) p += sprintf(p, ", `card%d`", j);
	p += sprintf(p, ", `expire_time`");
	p += sprintf(p, " FROM `%s` WHERE `char_id`='%d'", inventory_db, char_id);
	if (mysql_query(conn, q) || !(res = mysql_store_result(conn))) return achar_fail(conn, err, err_size, "inventory");
	{
		struct item_excess ex = { 0 };
		for (i = 0; (row = mysql_fetch_row(res)) && i < MAX_INVENTORY; i++) {
			cs->inventory[i].id = atoi(row[0]);
			cs->inventory[i].nameid = atoi(row[1]);
			cs->inventory[i].amount = item_amount_load(row[2], i, &ex);
			cs->inventory[i].equip = atoi(row[3]);
			cs->inventory[i].identify = atoi(row[4]);
			cs->inventory[i].refine = atoi(row[5]);
			cs->inventory[i].attribute = atoi(row[6]);
			for (j = 0; j < MAX_SLOTS; j++) cs->inventory[i].card[j] = atoi(row[7+j]);
			cs->inventory[i].expire_time = (unsigned int)strtoul(row[7+MAX_SLOTS], NULL, 10);
		}
		item_excess_split(cs->inventory, i, MAX_INVENTORY, &ex, "inventory of char", char_id);
		mysql_free_result(res);
	}

	// 4. cart
	p = q;
	p += sprintf(p, "SELECT `id`, `nameid`, `amount`, `equip`, `identify`, `refine`, `attribute`");
	for (j = 0; j < MAX_SLOTS; j++) p += sprintf(p, ", `card%d`", j);
	p += sprintf(p, ", `expire_time`");
	p += sprintf(p, " FROM `%s` WHERE `char_id`='%d'", cart_db, char_id);
	if (mysql_query(conn, q) || !(res = mysql_store_result(conn))) return achar_fail(conn, err, err_size, "cart");
	{
		struct item_excess ex = { 0 };
		for (i = 0; (row = mysql_fetch_row(res)) && i < MAX_CART; i++) {
			cs->cart[i].id = atoi(row[0]);
			cs->cart[i].nameid = atoi(row[1]);
			cs->cart[i].amount = item_amount_load(row[2], i, &ex);
			cs->cart[i].equip = atoi(row[3]);
			cs->cart[i].identify = atoi(row[4]);
			cs->cart[i].refine = atoi(row[5]);
			cs->cart[i].attribute = atoi(row[6]);
			for (j = 0; j < MAX_SLOTS; j++) cs->cart[i].card[j] = atoi(row[7+j]);
			cs->cart[i].expire_time = (unsigned int)strtoul(row[7+MAX_SLOTS], NULL, 10);
		}
		item_excess_split(cs->cart, i, MAX_CART, &ex, "cart of char", char_id);
		mysql_free_result(res);
	}

	// 5. skills
	snprintf(q, sizeof(q), "SELECT `id`, `lv` FROM `%s` WHERE `char_id`='%d'", skill_db, char_id);
	if (mysql_query(conn, q) || !(res = mysql_store_result(conn))) return achar_fail(conn, err, err_size, "skill");
	{
		while ((row = mysql_fetch_row(res))) {
			n = atoi(row[0]);
			if (n >= 0 && n < MAX_SKILL) { cs->skill[n].id = n; cs->skill[n].lv = atoi(row[1]); }
		}
		mysql_free_result(res);
	}

	// 6. friends
	snprintf(q, sizeof(q), "SELECT f.friend_account, f.friend_id, c.name FROM `%s` f LEFT JOIN `%s` c ON f.friend_account=c.account_id AND f.friend_id=c.char_id WHERE f.char_id='%d'",
		friend_db, char_db, char_id);
	if (mysql_query(conn, q) || !(res = mysql_store_result(conn))) return achar_fail(conn, err, err_size, "friends");
	{
		for (i = 0; (row = mysql_fetch_row(res)) && i < MAX_FRIENDS; i++) {
			if (row[2]) {
				cs->friends[i].account_id = atoi(row[0]);
				cs->friends[i].char_id = atoi(row[1]);
				strncpy(cs->friends[i].name, row[2], NAME_LENGTH-1);
			}
		}
		mysql_free_result(res);
	}

#ifdef HOTKEY_SAVING
	// 7. hotkeys
	snprintf(q, sizeof(q), "SELECT `hotkey`, `type`, `itemskill_id`, `skill_lvl` FROM `%s` WHERE `char_id`='%d'", hotkey_db, char_id);
	if (mysql_query(conn, q) || !(res = mysql_store_result(conn))) return achar_fail(conn, err, err_size, "hotkey");
	{
		while ((row = mysql_fetch_row(res))) {
			n = atoi(row[0]);
			if (n < 0 || n >= MAX_HOTKEYS) continue;
			cs->hotkeys[n].type = atoi(row[1]);
			cs->hotkeys[n].id = atoi(row[2]);
			cs->hotkeys[n].lv = atoi(row[3]);
		}
		mysql_free_result(res);
	}
#endif

	// 8. hired mercenary owner data
	snprintf(q, sizeof(q), "SELECT `merc_id`, `arch_calls`, `arch_faith`, `spear_calls`, `spear_faith`, `sword_calls`, `sword_faith` FROM `mercenary_owner` WHERE `char_id` = '%d'", char_id);
	if (mysql_query(conn, q) || !(res = mysql_store_result(conn))) return achar_fail(conn, err, err_size, "mercenary_owner");
	{
		if ((row = mysql_fetch_row(res))) {
			cs->mer_id      = atoi(row[0]);
			cs->arch_calls  = atoi(row[1]);
			cs->arch_faith  = atoi(row[2]);
			cs->spear_calls = atoi(row[3]);
			cs->spear_faith = atoi(row[4]);
			cs->sword_calls = atoi(row[5]);
			cs->sword_faith = atoi(row[6]);
		}
		mysql_free_result(res);
	}

	return 1;
}

// WORKER thread: the character in the account's slot.
static int achar_fetch(MYSQL* conn, struct achar_ctx* r)
{
	char q[512];
	MYSQL_RES* res;
	MYSQL_ROW row;
	int char_id;

	if (conn == NULL)
		return achar_fail(conn, r->err, sizeof(r->err), "connect");
	snprintf(q, sizeof(q), "SELECT `char_id` FROM `%s` WHERE `account_id`='%d' AND `char_num`='%d'",
		char_db, r->account_id, r->char_num);
	if (mysql_query(conn, q) || !(res = mysql_store_result(conn))) return achar_fail(conn, r->err, sizeof(r->err), "char_id");
	row = mysql_fetch_row(res);
	if (!row) { mysql_free_result(res); return 0; } // no character in that slot
	char_id = atoi(row[0]);
	mysql_free_result(res);
	return achar_fetch_char(conn, &r->cs, char_id, r->err, sizeof(r->err));
}

// WORKER thread: run the load into the ctx. No game state touched here.
static void char_load_work(MYSQL* conn, void* ctx)
{
	struct achar_ctx* r = (struct achar_ctx*)ctx;
	r->ok = achar_fetch(conn, r);
}

// GAME thread: finish a successfully-loaded char-select exactly as the old
// synchronous 0x66 tail did. r->cs holds the loaded character.
static void char_load_finish_ok(struct achar_ctx* r)
{
	struct mmo_charstatus* cd = &r->cs;
	struct mmo_charstatus* cp;
	int i, map_fd;

	cd->sex = r->sex;
	playlimit_stamp(cd);

	// char_db_ cache (the shared-state write that mmo_char_fromsql does at its end)
	cp = idb_ensure(char_db_, cd->char_id, create_charstatus);
	memcpy(cp, cd, sizeof(struct mmo_charstatus));
	item_cache_mark_split(cp, cd);
	csave_char_baseline(cp); // [csave] what the next save of it is diffed against

	if (log_char) {
		char escaped_name[NAME_LENGTH*2];
		sprintf(tmp_sql, "INSERT INTO `%s`(`time`, `account_id`,`char_num`,`name`) VALUES (NOW(), '%d', '%d', '%s')",
			charlog_db, r->account_id, r->char_num, jstrescapecpy(escaped_name, cd->name));
		inter_write(tmp_sql); // [dbasync]
	}
	ShowInfo("Selected char: (Account %d: %d - %s)" RETCODE, r->account_id, r->char_num, cd->name);
	relogmetric_count(r->account_id, cd->name, r->ip);

	// locate the map server for the character's last map (with major-city fallback)
	i = search_mapserver(cd->last_point.map, -1, -1);
	if (i < 0) {
		unsigned short j;
		for (j = 0; j < MAX_MAP_SERVERS; j++)
			if (server_fd[j] >= 0 && server[j].map[0]) break;
		if (j == MAX_MAP_SERVERS) {
			WFIFOHEAD(r->fd,3); WFIFOW(r->fd,0) = 0x81; WFIFOB(r->fd,2) = 1; WFIFOSET(r->fd,3);
			return;
		}
		if ((i = search_mapserver((j=mapindex_name2id(MAP_PRONTERA)),-1,-1)) >= 0)      { cd->last_point.x = 273; cd->last_point.y = 354; }
		else if ((i = search_mapserver((j=mapindex_name2id(MAP_GEFFEN)),-1,-1)) >= 0)   { cd->last_point.x = 120; cd->last_point.y = 100; }
		else if ((i = search_mapserver((j=mapindex_name2id(MAP_MORROC)),-1,-1)) >= 0)   { cd->last_point.x = 160; cd->last_point.y = 94; }
		else if ((i = search_mapserver((j=mapindex_name2id(MAP_ALBERTA)),-1,-1)) >= 0)  { cd->last_point.x = 116; cd->last_point.y = 57; }
		else if ((i = search_mapserver((j=mapindex_name2id(MAP_PAYON)),-1,-1)) >= 0)    { cd->last_point.x = 87;  cd->last_point.y = 117; }
		else if ((i = search_mapserver((j=mapindex_name2id(MAP_IZLUDE)),-1,-1)) >= 0)   { cd->last_point.x = 94;  cd->last_point.y = 103; }
		else {
			WFIFOHEAD(r->fd,3); WFIFOW(r->fd,0) = 0x81; WFIFOB(r->fd,2) = 1; WFIFOSET(r->fd,3);
			return;
		}
		ShowWarning("Unable to find map-server for '%s', sending to major city '%s'.\n", mapindex_id2name(cd->last_point.map), mapindex_id2name(j));
		cd->last_point.map = j;
	}

	// send player to map (0x71)
	WFIFOHEAD(r->fd,28);
	WFIFOW(r->fd,0) = 0x71;
	WFIFOL(r->fd,2) = cd->char_id;
	{
		const char* cmap = mapindex_id2name(cd->last_point.map);
		mapindex_getmapname_ext(cmap, (char*)WFIFOP(r->fd,6));
	}
	{
		uint32 subnet_map_ip = lan_subnetcheck(r->ip);
		WFIFOL(r->fd,22) = htonl((subnet_map_ip) ? subnet_map_ip : server[i].ip);
		WFIFOW(r->fd,26) = ntows(htons(server[i].port));
		WFIFOSET(r->fd,28);
	}

	if (auth_fifo_pos >= AUTH_FIFO_SIZE)
		auth_fifo_pos = 0;
	auth_fifo[auth_fifo_pos].account_id = r->account_id;
	auth_fifo[auth_fifo_pos].char_id = cd->char_id;
	auth_fifo[auth_fifo_pos].login_id1 = r->login_id1;
	auth_fifo[auth_fifo_pos].login_id2 = r->login_id2;
	auth_fifo[auth_fifo_pos].delflag = 0;
	auth_fifo[auth_fifo_pos].sex = r->sex;
	auth_fifo[auth_fifo_pos].connect_until_time = r->connect_until_time;
	auth_fifo[auth_fifo_pos].ip = r->ip;

	if ((map_fd = server_fd[i]) < 1 || session[map_fd] == NULL) {
		ShowError("char_load_done: map server #%d session invalid.\n", i);
		server_fd[i] = -1;
		memset(&server[i], 0, sizeof(struct mmo_map_server));
		WFIFOHEAD(r->fd,3); WFIFOW(r->fd,0) = 0x81; WFIFOB(r->fd,2) = 1; WFIFOSET(r->fd,3);
		return;
	}

	// auth ok to map (0x2afd) with the full charstatus
	WFIFOHEAD(map_fd,20 + sizeof(struct mmo_charstatus));
	WFIFOW(map_fd,0) = 0x2afd;
	WFIFOW(map_fd,2) = 20 + sizeof(struct mmo_charstatus);
	WFIFOL(map_fd,4) = r->account_id;
	WFIFOL(map_fd,8) = r->login_id1;
	WFIFOL(map_fd,16) = r->login_id2;
	WFIFOL(map_fd,12) = r->connect_until_time;
	memcpy(WFIFOP(map_fd,20), cd, sizeof(struct mmo_charstatus));
	WFIFOSET(map_fd, WFIFOW(map_fd,2));

	set_char_online(i, cd->char_id, r->account_id);
	auth_fifo_pos++;
}

static void char_select_go(int fd, struct char_session_data* sd, int slot);
// GAME thread (via acl_poll): revalidate the session, then finish or drop. Frees ctx.
static void char_load_done(void* ctx)
{
	struct achar_ctx* r = (struct achar_ctx*)ctx;
	struct char_session_data* sd;

	// The client may have disconnected while the load was in flight, and its fd been reused - by another
	// account, or by the same account logging in again (Linux hands out the lowest free fd, so usually the
	// same one). Only the login session that asked gets the answer: the login ids are new on every login.
	// (Checking the account alone sent the new session a 0x71 it never asked for, with an auth for the old
	// session's ids, so its map login failed.)
	if (!session_isValid(r->fd) || session[r->fd]->eof
	 || (sd = (struct char_session_data*)session[r->fd]->session_data) == NULL
	 || sd->account_id != r->account_id
	 || sd->login_id1 != r->login_id1 || sd->login_id2 != r->login_id2) {
		aFree(r);
		return;
	}
	sd->char_load_pending = 0; // its next packets are parsed again

	if (r->ok) {
		struct online_char_data* shop = (struct online_char_data*)idb_get(online_char_db, AUTOTRADE_ID(r->cs.char_id));
		if (shop != NULL && shop->server > -1) { // its autotrade shop came back on a map meanwhile: it goes first
			int fd = r->fd, slot = r->char_num;
			aFree(r);
			char_select_go(fd, sd, slot);
			return;
		}
		char_load_finish_ok(r);
	}
	else if (r->err[0])
		ShowError("char_load_done: account %d slot %d not loaded, the DB read failed (%s).\n", r->account_id, r->char_num, r->err);
	// else: character not found / load error -> mirror old behaviour (no reply)
	aFree(r);
}

// Game-thread timer: dispatch finished char loads. Only used when the lane has no wake fd: then it runs
// often so a completed load turns into the map handoff with little added latency.
static int char_load_poll_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	acl_poll(char_load_lane);
	return 0;
}

// [wakeup] The lane signalled a finished load: the main loop woke at once (socket_watch_fd), dispatch it.
static int char_load_wake(int fd)
{
	acl_wake_drain(char_load_lane);
	acl_poll(char_load_lane);
	return 0;
}

static void char_select_load(int fd, struct char_session_data* sd, int slot);

// [csave] A select held for the account's queued saves (S. 2026-12-27; the main loop waited for them, up to 60 s).
static int char_select_save_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	int fd = (int)id, slot;
	unsigned int ms;
	struct char_session_data* sd;
	if (!session_isActive(fd) || (sd = (struct char_session_data*)session[fd]->session_data) == NULL
		|| sd->account_id != (int)data || sd->save_sel_slot == 0)
		return 0;
	ms = (unsigned int)DIFF_TICK(gettick(), sd->save_sel_tick);
	if (csave_pending_account(sd->account_id) > 0 && ms < 60000) {
		add_timer(gettick() + 20, char_select_save_timer, fd, sd->account_id);
		return 0;
	}
	slot = sd->save_sel_slot - 1;
	sd->save_sel_slot = 0;
	sd->char_load_pending = 0;
	if (ms >= 100)
		ShowInfo("csave: char select of account %d held %u ms for its queued saves.\n", sd->account_id, ms);
	char_select_load(fd, sd, slot);
	return 0;
}
// [autotrade] A held char select (its character's shop is leaving the map) tries again.
static int char_select_at_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	int fd = (int)id;
	struct char_session_data* sd;
	if (!session_isActive(fd) || (sd = (struct char_session_data*)session[fd]->session_data) == NULL
		|| sd->account_id != (int)data || sd->at_sel_slot == 0)
		return 0;
	char_select_go(fd, sd, sd->at_sel_slot - 1);
	return 0;
}

// Char select (0x66) of the character in <slot>.
static void char_select_go(int fd, struct char_session_data* sd, int slot)
{
	// [autotrade] The character stands in an autotrade shop (its own unit id, S. 2026-12-15): the shop goes
	// first, with its last save, and the select waits for it (polled every 250 ms, up to 20 s), so the
	// character is never loaded from before the shop's sales.
	if (slot >= 0 && slot < MAX_CHARS && sd->slot_char[slot] > 0) {
		int cid = sd->slot_char[slot];
		struct online_char_data* shop = (struct online_char_data*)idb_get(online_char_db, AUTOTRADE_ID(cid));
		if (shop != NULL && shop->server > -1) {
			t_tick now = gettick();
			if (sd->at_sel_slot == 0) {
				sd->at_sel_slot = slot + 1;
				sd->at_sel_tick = now;
				if (server_fd[shop->server] > 0)
					mapif_disconnectplayer(server_fd[shop->server], AUTOTRADE_ID(cid), cid, 2);
				ShowInfo("[AUTOTRADE] aid=%d selects cid=%d: its shop is taken off map-server %d first\n",
					sd->account_id, cid, shop->server);
			}
			if (DIFF_TICK(now, sd->at_sel_tick) < 20000) {
				add_timer(now + 250, char_select_at_timer, fd, sd->account_id);
				return;
			}
			ShowWarning("[AUTOTRADE] aid=%d cid=%d: its shop did not leave map-server %d in 20 s, select refused\n",
				sd->account_id, cid, shop->server);
			sd->at_sel_slot = 0;
			WFIFOHEAD(fd,3);
			WFIFOW(fd,0) = 0x6c;
			WFIFOB(fd,2) = 0;
			WFIFOSET(fd,3);
			return;
		}
	}
	sd->at_sel_slot = 0;
	// A failed save of this account's characters must reach the DB before one is loaded from it, else the old
	// data would be played (and saved over the pending one): it goes to the save lane again, once, and the
	// select waits for it as for the saves that are queued anyway.
	char_pending_submit_account(sd->account_id);
	if (csave_pending_account(sd->account_id) > 0) {
		sd->save_sel_slot = slot + 1;
		sd->save_sel_tick = gettick();
		sd->char_load_pending = 1; // the packets after the select wait
		add_timer(gettick() + 20, char_select_save_timer, fd, sd->account_id);
		return;
	}
	char_select_load(fd, sd, slot);
}

static void char_select_load(int fd, struct char_session_data* sd, int slot)
{
	{
		struct achar_ctx* r;
		int id;
		if (csave_pending_account(sd->account_id) > 0 || char_pending_ids(sd->account_id, &id, 1) > 0) { // no reply
			ShowError("char select: account %d has a character save that still fails, not loading.\n", sd->account_id);
			return;
		}
		r = (struct achar_ctx*)aCalloc(1, sizeof(struct achar_ctx));
		r->fd = fd;
		r->account_id = sd->account_id;
		r->char_num = slot;
		r->login_id1 = sd->login_id1;
		r->login_id2 = sd->login_id2;
		r->sex = sd->sex;
		r->connect_until_time = sd->connect_until_time;
		r->ip = session[fd]->client_addr;
		sd->char_load_pending = 1; // cleared by char_load_done for this session

		if (!acl_submit_job(cread_pool() ? cread_pool() : char_load_lane, r, 0, char_load_work, char_load_done)) {
			// synchronous fallback (lane disabled or queue full)
			r->ok = achar_fetch(&mysql_handle, r);
			char_load_done(r); // validates, finishes the handoff, frees r
		}
	}
}

int parse_char(int fd)
{
	int i, ch = 0;
	char email[40];
	unsigned char buf[64];
	unsigned short cmd;
	int map_fd;
	struct char_session_data *sd;
	uint32 ipl = session[fd]->client_addr;

	sd = (struct char_session_data*)session[fd]->session_data;

	if(login_fd < 0)
		set_eof(fd);
	if(session[fd]->eof) { // disconnect any player (already connected to char-server or coming back from map-server) if login-server is diconnected.
		if (fd == login_fd)
			login_fd = -1;
		if (sd != NULL)
		{
			struct online_char_data* data = idb_get(online_char_db, sd->account_id);
			if (sd->auth_wait_tid != INVALID_TIMER) { // [auth-queue] a held login gave up
				// [DCMETRIC] its connection closed (the client gave up waiting) before the login went through
				ShowInfo("[DCMETRIC] charsel_wait_abandoned: aid=%d connection closed after %u ms of waiting (map-server %d) -> login abandoned\n",
					sd->account_id, (unsigned int)DIFF_TICK(gettick(), sd->auth_wait_tick), data ? data->server : -1);
				delete_timer(sd->auth_wait_tid, char_auth_wait_timer);
				sd->auth_wait_tid = INVALID_TIMER;
			}
			if (sd->authed && (!data || data->server== -1)) //If it is not in any server, send it offline. [Skotlex]
				set_char_offline(99,sd->account_id);
			if (data && data->fd == fd)
				data->fd = -1;
		}
		do_close(fd);
		return 0;
	}

	while(RFIFOREST(fd) >= 2)
	{
		if (sd != NULL && sd->char_load_pending)
			return 0; // its char-select load runs on the async lane: the packets after it wait (char_load_done)
		//For use in packets that depend on an sd being present [Skotlex]
		// ...and let in: the session data exists from 0x65 on, before the login-server confirmed the login ids
		#define FIFOSD_CHECK(rest) { if(RFIFOREST(fd) < rest) return 0; if (sd==NULL || !sd->authed) { RFIFOSKIP(fd,rest); return 0; } }

		cmd = RFIFOW(fd,0);
		switch(cmd)
		{

		case 0x65: // request to connect
			if (RFIFOREST(fd) < 17)
				return 0;
			ShowInfo("request connect - account_id:%d/login_id1:%d/login_id2:%d\n", RFIFOL(fd,2), RFIFOL(fd,6), RFIFOL(fd,10));
		{
			if (sd) {
				//Received again auth packet for already authentified account?? Discard it.
				//TODO: Perhaps log this as a hack attempt?
				RFIFOSKIP(fd,17);
				break;
			}

			CREATE(session[fd]->session_data, struct char_session_data, 1);
			sd = (struct char_session_data*)session[fd]->session_data;
			sd->auth_wait_tid = INVALID_TIMER; // [auth-queue] 0 is a valid timer id
			sd->connect_until_time = 0; // unknow or illimited (not displaying on map-server)
			sd->account_id = RFIFOL(fd,2);
			sd->login_id1 = RFIFOL(fd,6);
			sd->login_id2 = RFIFOL(fd,10);
			sd->sex = RFIFOB(fd,16);
			// send back account_id
			WFIFOHEAD(fd,4);
			WFIFOL(fd,0) = RFIFOL(fd,2);
			WFIFOSET(fd,4);
			// search authentification
			for(i = 0; i < AUTH_FIFO_SIZE && !(
				auth_fifo[i].account_id == sd->account_id &&
				auth_fifo[i].login_id1 == sd->login_id1 &&
				auth_fifo[i].login_id2 == sd->login_id2 &&
				auth_fifo[i].ip == session[fd]->client_addr &&
				auth_fifo[i].delflag == 2)
				; i++);

			if (i < AUTH_FIFO_SIZE) {
				auth_fifo[i].delflag = 1;
				char_auth_ok(fd, sd);
			} else { // authentication not found
				if (login_fd > 0 && loginask_push(&login_asked, fd, sd->account_id, sd->login_id1, sd->login_id2)) { // don't send request if no login-server
					WFIFOHEAD(login_fd,19);
					WFIFOW(login_fd,0) = 0x2712; // ask login-server to authentify an account
					WFIFOL(login_fd,2) = sd->account_id;
					WFIFOL(login_fd,6) = sd->login_id1;
					WFIFOL(login_fd,10) = sd->login_id2;
					WFIFOB(login_fd,14) = sd->sex;
					WFIFOL(login_fd,15) = htonl(session[fd]->client_addr);
					WFIFOSET(login_fd,19);
				} else { // if no login-server, we must refuse connection
					WFIFOHEAD(fd,3);
					WFIFOW(fd,0) = 0x6c;
					WFIFOB(fd,2) = 0;
					WFIFOSET(fd,3);
				}
			}

			RFIFOSKIP(fd,17);
		}
		break;

		case 0x66: // char select
			FIFOSD_CHECK(3);
			{
				int slot = RFIFOB(fd, 2);
				RFIFOSKIP(fd, 3);
				if (sd->at_sel_slot == 0) // [autotrade] not while a select waits for its shop to leave
					char_select_go(fd, sd, slot);
			}
			break;

		case 0x67:	// make new
			FIFOSD_CHECK(37);

			if(char_new == 0) //turn character creation on/off [Kevin]
				i = -2;
			else
				i = make_new_char_sql(fd, RFIFOP(fd,2));

			//'Charname already exists' (-1), 'Char creation denied' (-2) and 'You are underaged' (-3)
			if (i < 0)
			{
				WFIFOHEAD(fd,3);
				WFIFOW(fd,0) = 0x6e;
				switch (i) {
				case -1: WFIFOB(fd,2) = 0x00; break;
				case -2: WFIFOB(fd,2) = 0x02; break;
				case -3: WFIFOB(fd,2) = 0x01; break;
				}
				WFIFOSET(fd,3);
				RFIFOSKIP(fd,37);
				break;
			}
		{	//Send to player.
			int len;
			WFIFOHEAD(fd,110);
			WFIFOW(fd,0) = 0x6d;
			if (!mmo_char_fromsql(i, &char_dat, false)) { //Only the short data is needed.
				WFIFOW(fd,0) = 0x6e; // it is there, but could not be read back: the player sees it after a relogin
				WFIFOB(fd,2) = 0x02;
				WFIFOSET(fd,3);
				RFIFOSKIP(fd,37);
				break;
			}
			if (char_dat.char_num < MAX_CHARS)
				sd->slot_char[char_dat.char_num] = char_dat.char_id;
			len = 2 + mmo_char_tobuf(WFIFOP(fd,2), &char_dat);
			WFIFOSET(fd,len);

			RFIFOSKIP(fd,37);
		}
			for(ch = 0; ch < MAX_CHARS; ch++) {
				if (sd->found_char[ch] == -1) {
					sd->found_char[ch] = char_dat.char_id;
					break;
				}
			}
		break;

		case 0x68:	// delete char
		case 0x1fb:	// 2004-04-19aSakexe+ langtype 12 char deletion packet
			if (cmd == 0x68) FIFOSD_CHECK(46);
			if (cmd == 0x1fb) FIFOSD_CHECK(56);
		{
			int cid = RFIFOL(fd,2);

			ShowInfo(CL_RED"Request Char Deletion: "CL_GREEN"%d (%d)"CL_RESET"\n", sd->account_id, cid);
			memcpy(email, RFIFOP(fd,6), 40);
			email[sizeof(email)-1] = '\0'; //packet field may not be NUL-terminated; strcmpi below would over-read
			RFIFOSKIP(fd,RFIFOREST(fd)); // hack to make the other deletion packet work

			// Check if e-mail is correct
			if(strcmpi(email, sd->email) && //email does not matches and
			(
				strcmp("a@a.com", sd->email) || //it is not default email, or
				(strcmp("a@a.com", email) && strcmp("", email)) //email sent does not matches default
			)) {	//Fail
				WFIFOHEAD(fd,3);
				WFIFOW(fd,0) = 0x70;
				WFIFOB(fd,2) = 0; // 00 = Incorrect Email address
				WFIFOSET(fd,3);
				break;
			}

			for (i = 0; i < MAX_CHARS && sd->found_char[i] != cid; i++);
			if (i == MAX_CHARS) { // Such a character does not exist in the account
				WFIFOHEAD(fd,3);
				WFIFOW(fd,0) = 0x70;
				WFIFOB(fd,2) = 0;
				WFIFOSET(fd,3);
				break;
			}
			{	// [autotrade] It stands in its shop: the shop would go on with a character that is gone (and its saves
				// would write the items back). The shop is taken off the map, the deletion works once it has left.
				struct online_char_data* shop = (struct online_char_data*)idb_get(online_char_db, AUTOTRADE_ID(cid));
				if (shop != NULL && shop->server > -1) {
					ShowInfo("[AUTOTRADE] aid=%d deletes cid=%d: refused, its shop is on map-server %d (taken off now)\n",
						sd->account_id, cid, shop->server);
					if (server_fd[shop->server] > 0)
						mapif_disconnectplayer(server_fd[shop->server], AUTOTRADE_ID(cid), cid, 2);
					WFIFOHEAD(fd,3);
					WFIFOW(fd,0) = 0x70;
					WFIFOB(fd,2) = 0;
					WFIFOSET(fd,3);
					break;
				}
			}
			{
				int char_pid = 0, ok = 0;
				/* Grab the partner id */
				sprintf(tmp_sql, "SELECT `partner_id` FROM `%s` WHERE `char_id`='%d'",char_db, cid);
				if (mysql_query(&mysql_handle, tmp_sql) || (sql_res = mysql_store_result(&mysql_handle)) == NULL) {
					ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
					ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
				} else {
					if ((sql_row = mysql_fetch_row(sql_res)) != NULL)
						char_pid = atoi(sql_row[0]);
					mysql_free_result(sql_res);
					/* Delete character and partner (if any) */
					ok = delete_char_sql(cid, char_pid) >= 0;
				}
				if (!ok) { // an SQL error, or some CONFIG condition: the character stays (this used to say "deleted" on a DB error)
					WFIFOHEAD(fd,3);
					WFIFOW(fd,0) = 0x70;
					WFIFOB(fd,2) = 0;
					WFIFOSET(fd,3);
					break;
				}
				if (char_pid != 0)
				{	/* If there is partner, tell map server to do divorce */
					WBUFW(buf,0) = 0x2b12;
					WBUFL(buf,2) = cid;
					WBUFL(buf,6) = char_pid;
					mapif_sendall(buf,10);
				}
			}
			for (ch = i; ch < MAX_CHARS-1; ch++)
				sd->found_char[ch] = sd->found_char[ch+1];
			sd->found_char[MAX_CHARS-1] = -1;
			for (ch = 0; ch < MAX_CHARS; ch++)
				if (sd->slot_char[ch] == cid)
					sd->slot_char[ch] = 0;
			/* Char successfully deleted.*/
			WFIFOHEAD(fd,2);
			WFIFOW(fd,0) = 0x6f;
			WFIFOSET(fd,2);
		}
		break;

		case 0x187:	// R 0187 <account ID>.l - client keep-alive packet (every 12 seconds)
			if (RFIFOREST(fd) < 6)
				return 0;
			RFIFOSKIP(fd,6);
		break;

		case 0x28d: // R 028d <account ID>.l <char ID>.l <new name>.24B - char rename request
			if (RFIFOREST(fd) < 34)
				return 0;
			//not implemented
			RFIFOSKIP(fd,34);
		break;

		case 0x2af8: // login as map-server
			if (RFIFOREST(fd) < 60)
				return 0;
		{
			char* l_user = RFIFOP(fd,2);
			char* l_pass = RFIFOP(fd,26);
			l_user[23] = '\0';
			l_pass[23] = '\0';
			for(i = 0; i < MAX_MAP_SERVERS; i++) {
				if (server_fd[i] <= 0)
					break;
			}
			// [s2s] A map-server writes any character and gets the players' auth data: only from this host or
			// map_server_ip_allow, and a refused try ends the connection (no more password guesses on it).
			if (i == MAX_MAP_SERVERS || strcmp(l_user, userid) || strcmp(l_pass, passwd) ||
				!socket_s2s_ip_allowed(session[fd]->client_addr, map_server_ip_allow)) {
				ShowWarning("parse_char: map-server login refused from %d.%d.%d.%d (%s)\n", CONVIP(session[fd]->client_addr),
					i == MAX_MAP_SERVERS ? "no free slot" : !socket_s2s_ip_allowed(session[fd]->client_addr, map_server_ip_allow) ? "address not allowed" : "wrong userid/passwd");
				attacklog(session[fd]->client_addr, "-", "s2s_login_refused: map-server login (0x2af8): %s", i == MAX_MAP_SERVERS ? "no free slot" :
					!socket_s2s_ip_allowed(session[fd]->client_addr, map_server_ip_allow) ? "address not allowed" : "wrong userid/passwd"); // [attack]
				WFIFOHEAD(fd,3);
				WFIFOW(fd,0) = 0x2af9;
				WFIFOB(fd,2) = 3;
				WFIFOSET(fd,3);
				RFIFOSKIP(fd,60);
				set_eof(fd);
				return 0;
			} else {
				WFIFOHEAD(fd,3);
				WFIFOW(fd,0) = 0x2af9;
				WFIFOB(fd,2) = 0;
				WFIFOSET(fd,3);

				session[fd]->func_parse = parse_frommap;
				server_fd[i] = fd;
				server[i].ip = ntohl(RFIFOL(fd,54));
				server[i].port = ntohs(RFIFOW(fd,58));
				server[i].users = 0;
				memset(server[i].map, 0, sizeof(server[i].map));
				realloc_fifo(fd, FIFOSIZE_SERVERLINK, FIFOSIZE_SERVERLINK);
				char_mapif_init(fd);
				// send gm acccounts level to map-servers
				WFIFOHEAD(fd,4+5*GM_num);
				WFIFOW(fd,0) = 0x2b15;
				for(i = 0; i < GM_num; i++) {
					WFIFOL(fd,4+5*i) = gm_account[i].account_id;
					WFIFOB(fd,4+5*i+4) = (unsigned char)gm_account[i].level;
				}
				WFIFOW(fd,2) = 4+5*GM_num;
				WFIFOSET(fd,WFIFOW(fd,2));
			}

			RFIFOSKIP(fd,60);
		}
		break;

		case 0x7530: // Athena info get
		{
			WFIFOHEAD(fd,10);
			WFIFOW(fd,0) = 0x7531;
			WFIFOB(fd,2) = ATHENA_MAJOR_VERSION;
			WFIFOB(fd,3) = ATHENA_MINOR_VERSION;
			WFIFOB(fd,4) = ATHENA_REVISION;
			WFIFOB(fd,5) = ATHENA_RELEASE_FLAG;
			WFIFOB(fd,6) = ATHENA_OFFICIAL_FLAG;
			WFIFOB(fd,7) = ATHENA_SERVER_INTER | ATHENA_SERVER_CHAR;
			WFIFOW(fd,8) = ATHENA_MOD_VERSION;
			WFIFOSET(fd,10);
			RFIFOSKIP(fd,2);
			return 0;
		}

		case 0x7532: // disconnect request from login server
			set_eof(fd);
			return 0;

		default: // unknown packet received
			ShowError("parse_char: Received unknown packet "CL_WHITE"0x%x"CL_RESET" from ip '"CL_WHITE"%s"CL_RESET"'! Disconnecting!\n", RFIFOW(fd,0), ip2str(ipl, NULL));
			attacklog_packet(fd, "-", "unknown_packet: 0x%04x, disconnected", RFIFOW(fd,0)); // [attack]
			set_eof(fd);
			return 0;
		}
	}

	RFIFOFLUSH(fd);
	return 0;
}

// Console Command Parser [Wizputer]
int parse_console(char* buf)
{
	char command[256];

	memset(command, 0, sizeof(command));

	sscanf(buf, "%[^\n]", command);

	//login_log("Console command :%s" RETCODE, command);

	if( strcmpi("shutdown", command) == 0 ||
		strcmpi("exit", command) == 0 ||
		strcmpi("quit", command) == 0 ||
		strcmpi("end", command) == 0 )
		runflag = 0;
	else if( strcmpi("alive", command) == 0 ||
			strcmpi("status", command) == 0 )
		ShowInfo(CL_CYAN"Console: "CL_BOLD"I'm Alive."CL_RESET"\n");
	else if( strcmpi("help", command) == 0 ){
		printf(CL_BOLD"Help of commands:"CL_RESET"\n");
		printf("  To shutdown the server:\n");
		printf("  'shutdown|exit|qui|end'\n");
		printf("  To know if server is alive:\n");
		printf("  'alive|status'\n");
	}

	return 0;
}

// MAP send all
int mapif_sendall(unsigned char *buf, unsigned int len)
{
	int i, c;

	c = 0;
	for(i = 0; i < MAX_MAP_SERVERS; i++) {
		int fd;
		if ((fd = server_fd[i]) > 0) {
			WFIFOHEAD(fd,len);
			memcpy(WFIFOP(fd,0), buf, len);
			WFIFOSET(fd,len);
			c++;
		}
	}

	return c;
}

int mapif_sendallwos(int sfd, unsigned char *buf, unsigned int len)
{
	int i, c;

	c = 0;
	for(i = 0; i < MAX_MAP_SERVERS; i++) {
		int fd;
		if ((fd = server_fd[i]) > 0 && fd != sfd) {
			WFIFOHEAD(fd,len);
			memcpy(WFIFOP(fd,0), buf, len);
			WFIFOSET(fd,len);
			c++;
		}
	}

	return c;
}

int mapif_send(int fd, unsigned char *buf, unsigned int len)
{
	int i;

	if (fd >= 0) {
		for(i = 0; i < MAX_MAP_SERVERS; i++) {
			if (fd == server_fd[i]) {
				WFIFOHEAD(fd,len);
				memcpy(WFIFOP(fd,0), buf, len);
				WFIFOSET(fd,len);
				return 1;
			}
		}
	}
	return 0;
}

int send_users_tologin(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	int users = count_users();
	unsigned char buf[16];

	if (login_fd > 0 && session[login_fd]) {
		// send number of user to login server
		WFIFOHEAD(login_fd,6);
		WFIFOW(login_fd,0) = 0x2714;
		WFIFOL(login_fd,2) = users;
		WFIFOSET(login_fd,6);
	}
	// send number of players to all map-servers
	WBUFW(buf,0) = 0x2b00;
	WBUFL(buf,2) = users;
	mapif_sendall(buf, 6);

	return 0;
}

static int send_accounts_tologin_sub(DBKey key, void* data, va_list ap)
{
	struct online_char_data* character = (struct online_char_data*)data;
	int *i = (int *)va_arg(ap, intptr_t);
	int count = (int)va_arg(ap, intptr_t);
	if ((*i) >= count)
		return 0; //This is an error that shouldn't happen....
	if(character->server > -1 && !character->autotrade) { // [autotrade] a shop is not an online account
		WFIFOHEAD(login_fd,8+count*4);
		WFIFOL(login_fd,8+(*i)*4) = character->account_id;
		(*i)++;
		return 1;
	}
	return 0;
}

int send_accounts_tologin(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	int users = count_users(), i=0;

	if (login_fd > 0 && session[login_fd]) {
		// send account list to login server
		WFIFOHEAD(login_fd,8+users*4);
		WFIFOW(login_fd,0) = 0x272d;
		WFIFOL(login_fd,4) = users;
		online_char_db->foreach(online_char_db, send_accounts_tologin_sub, &i, users);
		WFIFOW(login_fd,2) = 8+ i*4;
		WFIFOSET(login_fd,WFIFOW(login_fd,2));
	}
	return 0;
}

int check_connect_login_server(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	if (login_fd > 0 && session[login_fd] != NULL)
		return 0;

	ShowInfo("Attempt to connect to login-server...\n");
	login_fd = make_connection(login_ip, login_port);
	if (login_fd == -1)
	{	//Try again later. [Skotlex]
		login_fd = 0;
		return 0;
	}
	session[login_fd]->func_parse = parse_fromlogin;
	realloc_fifo(login_fd, FIFOSIZE_SERVERLINK, FIFOSIZE_SERVERLINK);

	WFIFOHEAD(login_fd,86);
	WFIFOW(login_fd,0) = 0x2710;
	memcpy(WFIFOP(login_fd,2), userid, 24);
	memcpy(WFIFOP(login_fd,26), passwd, 24);
	WFIFOL(login_fd,50) = 0;
	WFIFOL(login_fd,54) = htonl(char_ip);
	WFIFOL(login_fd,58) = htons(char_port);
	memcpy(WFIFOP(login_fd,60), server_name, 20);
	WFIFOW(login_fd,80) = 0;
	WFIFOW(login_fd,82) = char_maintenance;
	WFIFOW(login_fd,84) = char_new_display; //only display (New) if they want to [Kevin]
	WFIFOSET(login_fd,86);

	return 1;
}

//------------------------------------------------
//Invoked 15 seconds after mapif_disconnectplayer in case the map server doesn't
//replies/disconnect the player we tried to kick. [Skotlex]
//------------------------------------------------
static int chardb_waiting_disconnect(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	struct online_char_data* character;
	if ((character = idb_get(online_char_db, id)) != NULL && character->waiting_disconnect == tid)
	{	//Mark it offline due to timeout.
		character->waiting_disconnect = -1;
		set_char_offline(character->char_id, character->account_id);
	}
	return 0;
}

//----------------------------------
// Reading Lan Support configuration
// Rewrote: Anvanced subnet check [LuzZza]
//----------------------------------
int char_lan_config_read(const char *lancfgName)
{
	FILE *fp;
	int line_num = 0;
	char line[1024], w1[64], w2[64], w3[64], w4[64];
	
	if((fp = fopen(lancfgName, "r")) == NULL) {
		ShowWarning("LAN Support configuration file is not found: %s\n", lancfgName);
		return 1;
	}

	ShowInfo("Reading the configuration file %s...\n", lancfgName);

	while(fgets(line, sizeof(line), fp))
	{
		line_num++;
		if ((line[0] == '/' && line[1] == '/') || line[0] == '\n' || line[1] == '\n')
			continue;

		if(sscanf(line,"%[^:]: %[^:]:%[^:]:%[^\r\n]", w1, w2, w3, w4) != 4) {

			ShowWarning("Error syntax of configuration file %s in line %d.\n", lancfgName, line_num);
			continue;
		}

		remove_control_chars(w1);
		remove_control_chars(w2);
		remove_control_chars(w3);
		remove_control_chars(w4);

		if(strcmpi(w1, "subnet") == 0) {

			subnet[subnet_count].mask = str2ip(w2);
			subnet[subnet_count].char_ip = str2ip(w3);
			subnet[subnet_count].map_ip = str2ip(w4);
			subnet[subnet_count].subnet = subnet[subnet_count].char_ip&subnet[subnet_count].mask;
			if (subnet[subnet_count].subnet != (subnet[subnet_count].map_ip&subnet[subnet_count].mask)) {
				ShowError("%s: Configuration Error: The char server (%s) and map server (%s) belong to different subnetworks!\n", lancfgName, w3, w4);
				continue;
			}
				
			subnet_count++;
		}

		ShowStatus("Read information about %d subnetworks.\n", subnet_count);
	}

	fclose(fp);
	return 0;
}
#endif //TXT_SQL_CONVERT

void sql_config_read(const char* cfgName)
{
	char line[1024], w1[1024], w2[1024];
	FILE* fp;

	ShowInfo("Reading file %s...\n", cfgName);

	if ((fp = fopen(cfgName, "r")) == NULL) {
		ShowError("file not found: %s\n", cfgName);
		return;
	}

	while(fgets(line, sizeof(line), fp))
	{
		if(line[0] == '/' && line[1] == '/')
			continue;

		if (sscanf(line, "%[^:]: %[^\r\n]", w1, w2) != 2)
			continue;

		if(!strcmpi(w1,"char_db"))
			strcpy(char_db,w2);
#ifndef TXT_SQL_CONVERT
		else if(!strcmpi(w1,"gm_read_method"))
			char_gm_read = config_switch(w2);
		//custom columns for login database
		else if(!strcmpi(w1,"login_db"))
			strcpy(login_db,w2);
		else if(!strcmpi(w1,"login_db_level"))
			strcpy(login_db_level,w2);
		else if(!strcmpi(w1,"login_db_account_id"))
			strcpy(login_db_account_id,w2);
		else if(!strcmpi(w1,"lowest_gm_level")) {
			lowest_gm_level = atoi(w2);
			ShowStatus("set lowest_gm_level : %s\n", w2);
		}
#endif
		else if(!strcmpi(w1,"scdata_db"))
			strcpy(scdata_db,w2);
		else if(!strcmpi(w1,"cart_db"))
			strcpy(cart_db,w2);
		else if(!strcmpi(w1,"inventory_db"))
			strcpy(inventory_db, w2);
		else if(!strcmpi(w1,"charlog_db"))
			strcpy(charlog_db,w2);
		else if(!strcmpi(w1,"storage_db"))
			strcpy(storage_db,w2);
		else if(!strcmpi(w1,"reg_db"))
			strcpy(reg_db,w2);
		else if(!strcmpi(w1,"skill_db"))
			strcpy(skill_db,w2);
		else if(!strcmpi(w1,"interlog_db"))
			strcpy(interlog_db,w2);
		else if(!strcmpi(w1,"memo_db"))
			strcpy(memo_db,w2);
		else if(!strcmpi(w1,"guild_db"))
			strcpy(guild_db,w2);
		else if(!strcmpi(w1,"guild_alliance_db"))
			strcpy(guild_alliance_db,w2);
		else if(!strcmpi(w1,"guild_castle_db"))
			strcpy(guild_castle_db,w2);
		else if(!strcmpi(w1,"guild_expulsion_db"))
			strcpy(guild_expulsion_db,w2);
		else if(!strcmpi(w1,"guild_member_db"))
			strcpy(guild_member_db,w2);
		else if(!strcmpi(w1,"guild_skill_db"))
			strcpy(guild_skill_db,w2);
		else if(!strcmpi(w1,"guild_position_db"))
			strcpy(guild_position_db,w2);
		else if(!strcmpi(w1,"guild_storage_db"))
			strcpy(guild_storage_db,w2);
		else if(!strcmpi(w1,"party_db"))
			strcpy(party_db,w2);
		else if(!strcmpi(w1,"pet_db"))
			strcpy(pet_db,w2);
		else if(!strcmpi(w1,"friend_db"))
			strcpy(friend_db,w2);
		else if(!strcmpi(w1,"hotkey_db"))
			strcpy(hotkey_db,w2);
#ifndef TXT_SQL_CONVERT
		else if(!strcmpi(w1,"db_path"))
			strcpy(db_path,w2);
		//Map server option to use SQL item/mob-db or not
		else if(!strcmpi(w1,"use_sql_db")==0){
			db_use_sqldbs = config_switch(w2);
			ShowStatus("Using SQL dbs: %s\n",w2);
		}
		else if(!strcmpi(w1,"item_db_db"))
			strcpy(item_db_db,w2);
		else if(!strcmpi(w1,"item_db2_db"))
			strcpy(item_db2_db,w2);
#endif
		//support the import command, just like any other config
		else if(!strcmpi(w1,"import"))
			sql_config_read(w2);
	}
	fclose(fp);
	ShowInfo("Done reading %s.\n", cfgName);
}
#ifndef TXT_SQL_CONVERT

int char_config_read(const char* cfgName)
{
	char line[1024], w1[1024], w2[1024];
	FILE* fp = fopen(cfgName, "r");

	if (fp == NULL) {
		ShowError("Configuration file not found: %s.\n", cfgName);
		return 1;
	}

	ShowInfo("Reading configuration file %s...\n", cfgName);
	while(fgets(line, sizeof(line), fp))
	{
		if (line[0] == '/' && line[1] == '/')
			continue;

		if (sscanf(line, "%[^:]: %[^\r\n]", w1, w2) != 2)
			continue;

		remove_control_chars(w1);
		remove_control_chars(w2);
		if(strcmpi(w1,"timestamp_format") == 0) {
			strncpy(timestamp_format, w2, 20);
		} else if(strcmpi(w1,"console_silent")==0){
			ShowInfo("Console Silent Setting: %d\n", atoi(w2));
			msg_silent = atoi(w2);
		} else if(strcmpi(w1,"stdout_with_ansisequence")==0){
			stdout_with_ansisequence = config_switch(w2);
		} else if (strcmpi(w1, "userid") == 0) {
			strncpy(userid, w2, 24);
		} else if (strcmpi(w1, "passwd") == 0) {
			strncpy(passwd, w2, 24);
		} else if (strcmpi(w1, "server_name") == 0) {
			strncpy(server_name, w2, 20);
			server_name[sizeof(server_name) - 1] = '\0';
			ShowStatus("%s server has been initialized\n", w2);
		} else if (strcmpi(w1, "wisp_server_name") == 0) {
			if (strlen(w2) >= 4) {
				memcpy(wisp_server_name, w2, sizeof(wisp_server_name));
				wisp_server_name[sizeof(wisp_server_name) - 1] = '\0';
			}
		} else if (strcmpi(w1, "login_ip") == 0) {
			char ip_str[16];
			login_ip = host2ip(w2);
			if (login_ip) {
				strncpy(login_ip_str, w2, sizeof(login_ip_str));
				ShowStatus("Login server IP address : %s -> %s\n", w2, ip2str(login_ip, ip_str));
			}
		} else if (strcmpi(w1, "login_port") == 0) {
			login_port = atoi(w2);
		} else if (strcmpi(w1, "char_ip") == 0) {
			char ip_str[16];
			char_ip = host2ip(w2);
			if (char_ip){
				strncpy(char_ip_str, w2, sizeof(char_ip_str));
				ShowStatus("Character server IP address : %s -> %s\n", w2, ip2str(char_ip, ip_str));
			}
		} else if (strcmpi(w1, "bind_ip") == 0) {
			char ip_str[16];
			bind_ip = host2ip(w2);
			if (bind_ip) {
				strncpy(bind_ip_str, w2, sizeof(bind_ip_str));
				ShowStatus("Character server binding IP address : %s -> %s\n", w2, ip2str(bind_ip, ip_str));
			}
		} else if (strcmpi(w1, "char_port") == 0) {
			char_port = atoi(w2);
		} else if (strcmpi(w1, "char_maintenance") == 0) {
			char_maintenance = atoi(w2);
		} else if (strcmpi(w1, "char_new") == 0) {
			char_new = atoi(w2);
		} else if (strcmpi(w1, "char_new_display") == 0) {
			char_new_display = atoi(w2);
		} else if (strcmpi(w1, "max_connect_user") == 0) {
			max_connect_user = atoi(w2);
			if (max_connect_user < 0)
				max_connect_user = 0; // unlimited online players
		} else if(strcmpi(w1, "gm_allow_level") == 0) {
			gm_allow_level = atoi(w2);
			if(gm_allow_level < 0)
				gm_allow_level = 99;
		} else if (strcmpi(w1, "online_check") == 0) {
			online_check = config_switch(w2);
		} else if (strcmpi(w1, "autosave_time") == 0) {
			autosave_interval = atoi(w2)*1000;
			if (autosave_interval <= 0)
				autosave_interval = DEFAULT_AUTOSAVE_INTERVAL;
		} else if (strcmpi(w1, "save_log") == 0) {
			save_log = config_switch(w2);
		} else if (strcmpi(w1, "start_point") == 0) {
			char map[MAP_NAME_LENGTH_EXT];
			int x, y;
			if (sscanf(w2, "%15[^,],%d,%d", map, &x, &y) < 3)
				continue;
			start_point.map = mapindex_name2id(map);
			if (!start_point.map)
				ShowError("Specified start_point %s not found in map-index cache.\n", map);
			start_point.x = x;
			start_point.y = y;
		} else if (strcmpi(w1, "start_zeny") == 0) {
			start_zeny = atoi(w2);
			if (start_zeny < 0)
				start_zeny = 0;
		} else if (strcmpi(w1, "start_weapon") == 0) {
			start_weapon = atoi(w2);
			if (start_weapon < 0)
				start_weapon = 0;
		} else if (strcmpi(w1, "start_armor") == 0) {
			start_armor = atoi(w2);
			if (start_armor < 0)
				start_armor = 0;
		} else if(strcmpi(w1,"log_char")==0) {		//log char or not [devil]
			log_char = atoi(w2);
		} else if (strcmpi(w1, "unknown_char_name") == 0) {
			strcpy(unknown_char_name, w2);
			unknown_char_name[NAME_LENGTH-1] = '\0';
		} else if (strcmpi(w1, "name_ignoring_case") == 0) {
			name_ignoring_case = config_switch(w2);
		} else if (strcmpi(w1, "char_name_option") == 0) {
			char_name_option = atoi(w2);
		} else if (strcmpi(w1, "char_name_letters") == 0) {
			strcpy(char_name_letters, w2);
		} else if (strcmpi(w1, "char_rename") == 0) {
			char_rename = config_switch(w2);
		} else if (strcmpi(w1, "chars_per_account") == 0) { //maxchars per account [Sirius]
			char_per_account = atoi(w2);
		} else if (strcmpi(w1, "char_del_level") == 0) { //disable/enable char deletion by its level condition [Lupus]
			char_del_level = atoi(w2);
		} else if (strcmpi(w1, "console") == 0) {
			console = config_switch(w2);
		} else if (strcmpi(w1, "fame_list_alchemist") == 0) {
			fame_list_size_chemist = atoi(w2);
			if (fame_list_size_chemist > MAX_FAME_LIST) {
				ShowWarning("Max fame list size is %d (fame_list_alchemist)\n", MAX_FAME_LIST);
				fame_list_size_chemist = MAX_FAME_LIST;
			}
		} else if (strcmpi(w1, "fame_list_blacksmith") == 0) {
			fame_list_size_smith = atoi(w2);
			if (fame_list_size_smith > MAX_FAME_LIST) {
				ShowWarning("Max fame list size is %d (fame_list_blacksmith)\n", MAX_FAME_LIST);
				fame_list_size_smith = MAX_FAME_LIST;
			}
		} else if (strcmpi(w1, "fame_list_taekwon") == 0) {
			fame_list_size_taekwon = atoi(w2);
			if (fame_list_size_taekwon > MAX_FAME_LIST) {
				ShowWarning("Max fame list size is %d (fame_list_taekwon)\n", MAX_FAME_LIST);
				fame_list_size_taekwon = MAX_FAME_LIST;
			}
		} else if (strcmpi(w1, "guild_exp_rate") == 0) {
			guild_exp_rate = atoi(w2);
		} else if (strcmpi(w1, "metrics_log") == 0) {
			metrics_log = atoi(w2); // [metrics] LOOPMETRIC/SAVEMETRIC/RELOGMETRIC: 0 off, 1 summaries, 2 + events
		} else if (strcmpi(w1, "map_server_ip_allow") == 0) {
			safestrncpy(map_server_ip_allow, w2, sizeof(map_server_ip_allow));
		} else if (strcmpi(w1, "savemetric_interval") == 0) {
			savemetric_interval = max(10, atoi(w2));
		} else if (strcmpi(w1, "char_read_thread") == 0) {
			char_read_thread = config_switch(w2); // [cread]
		} else if (strcmpi(w1, "char_read_threads") == 0) {
			char_read_threads = atoi(w2);
		} else if (strcmpi(w1, "char_save_threads") == 0) {
			char_save_threads = atoi(w2); // [csave2]
		} else if (strcmpi(w1, "char_save_batch") == 0) {
			char_save_batch = atoi(w2);
		} else if (strcmpi(w1, "relogmetric_interval") == 0) {
			relogmetric_interval = max(10, atoi(w2));
		} else if (char_archive_config(w1, w2)) {
			; // [archive] account_archive_*
		} else if (char_idcompact_config(w1, w2)) {
			; // [idcompact] id_compact_*
		} else if (char_rental_config(w1, w2)) {	// [rentmarket]
			;
		} else if (char_webstorage_config(w1, w2)) {
			; // [webstorage] web_storage_*
		} else if (strcmpi(w1, "import") == 0) {
			char_config_read(w2);
		}
	}
	fclose(fp);

	ShowInfo("Done reading %s.\n", cfgName);
	return 0;
}

void do_final(void)
{
	ShowInfo("Doing final stage...\n");
	onlinestat_final(); // [onlinestat] the last minutes to the spool file (and Mongo when it answers)
	if (char_load_lane) {
		socket_unwatch_fd(acl_wake_fd(char_load_lane)); // [wakeup] before acl_destroy closes it
		acl_destroy(char_load_lane); // stop the async char-load worker + join
		char_load_lane = NULL;
	}
	cread_final();
	// a last try for character saves that failed (each failure is logged); needs the item db, so before it goes
	char_pending_final(); // [csave] through the save lane, waiting for it
	csnap_final();
	char_pending_db->destroy(char_pending_db, NULL);
	//check SQL save progress.
	//wait until save char complete

	set_all_offline(-1);
	set_all_offline_sql();

	inter_final();
	csave_final(); // [csave] everything queued is written, then the lane stops
	csnap_destroy();
	// after inter_final: its last try of the failed storage saves needs the item db too (prod 26.11: SIGSEGV here,
	// the item db was freed first and storage_tosql -> itemdb_isequip used it)
	do_final_itemdb();

	flush_fifos();

	mapindex_final();

	sprintf(tmp_sql,"DELETE FROM `ragsrvinfo`");
	if (mysql_query(&mysql_handle, tmp_sql))
	{
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	if(gm_account)  {
		aFree(gm_account);
		gm_account = 0;
	}

	if (login_fd > 0)
		do_close(login_fd);
	if (char_fd > 0)
		do_close(char_fd);
	char_db_->destroy(char_db_, NULL);
	online_char_db->destroy(online_char_db, NULL);
	if (accreg2_pending) {
		if (accreg2_pending->size(accreg2_pending) > 0)
			ShowError("save_accreg2: the ## variables of %d account(s) were not saved: the login-server did not come back.\n", accreg2_pending->size(accreg2_pending));
		accreg2_pending->destroy(accreg2_pending, NULL);
	}
	if (relog_db)
		relog_db->destroy(relog_db, NULL);

	mysql_close(&mysql_handle);
	if(char_gm_read)
		mysql_close(&lmysql_handle);

	ShowInfo("ok! all done...\n");
}

//------------------------------
// Function called when the server
// has received a crash signal.
//------------------------------
void do_abort(void)
{
}

void set_server_type(void)
{
	SERVER_TYPE = ATHENA_SERVER_CHAR;
}

static int online_data_cleanup_sub(DBKey key, void *data, va_list ap)
{
	struct online_char_data *character= (struct online_char_data*)data;
	int *online_cnt = va_arg(ap, int*);
	int *ghost_cnt  = va_arg(ap, int*);

	if (character->server == -2) //Unknown server.. set them offline
		set_char_offline(character->char_id, character->account_id);
	// (B2) Reap GHOST sessions: a character still flagged online on a map-server that is no longer
	// connected (server_fd gone, e.g. the map-server crashed/was restarted without a clean player
	// disconnect) would otherwise keep online=1 in the DB until the next full reboot. This is the
	// accumulation that used to force a manual reboot. We reconcile it here on a short interval so
	// the DB's online flags track reality without ever refusing anyone a login. [auth-resilience]
	else if (character->server >= 0 &&
	         (character->server >= MAX_MAP_SERVERS || server_fd[character->server] <= 0))
	{
		if (ghost_cnt) (*ghost_cnt)++;
		set_char_offline(character->char_id, character->account_id);
	}
	else if (character->server >= 0 && online_cnt && !character->autotrade) // [autotrade] shops are not online
		(*online_cnt)++;

	if (character->server < 0)
		//Free data from players that have not been online for a while.
		db_remove(online_char_db, key);
	return 0;
}

static int online_data_cleanup(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	int online_cnt = 0, ghost_cnt = 0;
	online_char_db->foreach(online_char_db, online_data_cleanup_sub, &online_cnt, &ghost_cnt);
	// (E) Observability: report the reconciled online count and how many ghost sessions were reaped.
	// (E) Regular pulse of the online count (every run) + ghost-reap count when any were cleared,
	// so the log carries a steady, greppable health signal. [auth-resilience]
	if (ghost_cnt > 0)
		ShowInfo("Online reconcile: %d account(s) online, %d ghost session(s) cleared.\n", online_cnt, ghost_cnt);
	else
		ShowInfo("Online status: %d account(s) online.\n", online_cnt);
	return 0;
}


// [metrics] SAVEMETRIC summary, every 10 minutes.
static int savemetric_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	int p50 = 0, p95 = 0;
	if (!metrics_log)
		return 0;
	if (sm_final_n > 0) {
		qsort(sm_final_ms, sm_final_n, sizeof(int), savemetric_cmp);
		p50 = sm_final_ms[sm_final_n / 2];
		p95 = sm_final_ms[(sm_final_n * 95) / 100 < sm_final_n ? (sm_final_n * 95) / 100 : sm_final_n - 1];
	}
	ShowInfo("[SAVEMETRIC] saves_ok=%u rejected_offline=%u failed_sql=%u pending=%d final_saves=%d final_save_ms_p50=%d p95=%d\n",
		sm_ok, sm_rejected, sm_failed, char_pending_db ? char_pending_db->size(char_pending_db) : 0, sm_final_n, p50, p95);
	{
		unsigned int tx, jobs, broken;
		int most;
		csave_batch_metrics(&tx, &jobs, &most, &broken);
		ShowInfo("[SAVEMETRIC] transactions=%u jobs=%u most_in_one=%d rolled_back=%u queued=%d threads=%d\n",
			tx, jobs, most, broken, csave_pending_all(), char_save_threads);
	}
	sm_ok = sm_rejected = sm_failed = 0;
	sm_final_n = 0;
	return 0;
}

static int relogmetric_top_sub(DBKey key, void* data, va_list ap)
{
	struct relog_count* c = (struct relog_count*)data;
	struct relog_count** top = va_arg(ap, struct relog_count**);
	int i, j;
	if (c->n <= 10)
		return 0;
	for (i = 0; i < 10 && top[i] && top[i]->n >= c->n; i++);
	if (i == 10)
		return 0;
	for (j = 9; j > i; j--)
		top[j] = top[j-1];
	top[i] = c;
	return 0;
}

// [metrics] RELOGMETRIC, every hour: the 10 accounts with the most character selects (over 10) in that hour.
static int relogmetric_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	struct relog_count* top[10];
	int i;
	if (!metrics_log || relog_db == NULL)
		return 0;
	memset(top, 0, sizeof(top));
	relog_db->foreach(relog_db, relogmetric_top_sub, top);
	for (i = 0; i < 10 && top[i]; i++)
		ShowInfo("[RELOGMETRIC] top aid=%d name='%s' logins=%d in %ds ip=%d.%d.%d.%d\n",
			top[i]->account_id, top[i]->name, top[i]->n, relogmetric_interval, CONVIP(top[i]->ip));
	ShowInfo("[RELOGMETRIC] accounts=%d over_10_logins=%d\n", relog_db->size(relog_db), i);
	relog_db->clear(relog_db, NULL);
	return 0;
}

int do_init(int argc, char **argv)
{
	int i;

	attacklog_init("char"); // [attack] log/attack-char.log

	for(i = 0; i < MAX_MAP_SERVERS; i++) {
		memset(&server[i], 0, sizeof(struct mmo_map_server));
		server_fd[i] = -1;
	}

	//Read map indexes
	mapindex_init();
	start_point.map = mapindex_name2id("new_zone01");

	char_config_read((argc < 2) ? CHAR_CONF_NAME : argv[1]);
	char_lan_config_read((argc > 3) ? argv[3] : LAN_CONF_NAME);
	sql_config_read(SQL_CONF_NAME);

	if (strcmp(userid, "s1")==0 && strcmp(passwd, "p1")==0) {
		ShowError("Using the default user/password s1/p1 is NOT RECOMMENDED.\n");
		ShowNotice("Please edit your 'login' table to create a proper inter-server user/password (gender 'S')\n");
		ShowNotice("And then change the user/password to use in conf/char_athena.conf (or conf/import/char_conf.txt)\n");
	}

	ShowInfo("Finished reading the char-server configuration.\n");

	inter_init_sql((argc > 2) ? argv[2] : inter_cfgName); // inter server
	ShowInfo("Finished reading the inter-server configuration.\n");

	//Read ItemDB
	do_init_itemdb();

	ShowInfo("Initializing char server.\n");
	online_char_db = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_RELEASE_DATA,sizeof(int));
	mmo_char_sql_init();
	playlimit_init();
	sprintf(tmp_sql, "SHOW COLUMNS FROM `%s` LIKE 'maxed'", char_db);
	chardates_on = playlimit_has(tmp_sql);
	if (!chardates_on)
		ShowWarning("[CHARDATES] the character dates are OFF: the columns `created`/`maxed` are missing in `%s` "
			"(run sql-files/upgrade_2026-11-28_char_dates.sql).\n", char_db);
	char_archive_init(); // [archive]
	char_webstorage_init(); // [webstorage]
	char_rental_init(); // [rentmarket]
	onlinestat_start(); // [onlinestat]
	ShowInfo("char server initialized.\n");

	set_defaultparse(parse_char);

	if ((naddr_ != 0) && (!login_ip || !char_ip))
	{
		char ip_str[16];
		ip2str(addr_[0], ip_str);

		if (naddr_ > 1)
			ShowStatus("Multiple interfaces detected..  using %s as our IP address\n", ip_str);
		else
			ShowStatus("Defaulting to %s as our IP address\n", ip_str);
		if (!login_ip) {
			strcpy(login_ip_str, ip_str);
			login_ip = str2ip(login_ip_str);
		}
		if (!char_ip) {
			strcpy(char_ip_str, ip_str);
			char_ip = str2ip(char_ip_str);
		}
	}

	add_timer_func_list(check_connect_login_server, "check_connect_login_server");
	add_timer_func_list(send_users_tologin, "send_users_tologin");
	add_timer_func_list(send_accounts_tologin, "send_accounts_tologin");
	add_timer_func_list(chardb_waiting_disconnect, "chardb_waiting_disconnect");
	add_timer_func_list(char_auth_wait_timer, "char_auth_wait_timer");
	add_timer_func_list(char_select_at_timer, "char_select_at_timer");
	add_timer_func_list(char_select_save_timer, "char_select_save_timer");

	add_timer_func_list(online_data_cleanup, "online_data_cleanup");
	// (B2) Reconcile online flags against reality every 120s (was 600s) so ghost sessions clear
	// within ~2 min instead of lingering until a reboot. [auth-resilience]
	add_timer_interval(gettick() + 120*1000, online_data_cleanup, 0, 0, 120 * 1000);
	relog_db = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_RELEASE_DATA,sizeof(int));
	add_timer_func_list(savemetric_timer, "savemetric_timer");
	add_timer_func_list(relogmetric_timer, "relogmetric_timer");
	add_timer_interval(gettick() + savemetric_interval*1000, savemetric_timer, 0, 0, savemetric_interval*1000);
	add_timer_interval(gettick() + relogmetric_interval*1000, relogmetric_timer, 0, 0, relogmetric_interval*1000);
	// (B3) Stale-reap per-player ghosts not confirmed by any map-server's online sync within the
	// grace window - correct for any number of map-servers. Runs every 30s. [auth-resilience]
	add_timer_func_list(online_stale_reap, "online_stale_reap");
	add_timer_interval(gettick() + 30*1000, online_stale_reap, 0, 0, 30 * 1000);

	// send ALIVE PING to login server.
	add_timer_interval(gettick() + 10, check_connect_login_server, 0, 0, 10 * 1000);
	// send USER COUNT PING to login server.
	add_timer_interval(gettick() + 10, send_users_tologin, 0, 0, 5 * 1000);
	add_timer_interval(gettick() + 3600*1000, send_accounts_tologin, 0, 0, 3600 * 1000); //Sync online accounts every hour.

	// (D1) Async character-load lane: its own DB connection on a worker thread, drained on the
	// game thread. If creation fails, char_load_lane stays NULL and char-select falls back to a
	// synchronous load. [auth-resilience]
	// [wakeup] A finished load wakes the main loop through the lane's eventfd, so the char-server sleeps
	// until there is work (it used to wake 20 times a second for a 20 ms poll timer, even when idle) and
	// hands a loaded character over at once instead of up to 50 ms later. The poll timer only stays as
	// the fallback when there is no eventfd.
	// [csave] the saves get their own lane (char_save.h)
	char_reads_register();
	shopchar_register();
	csave_init(char_server_ip, char_server_id, char_server_pw, char_server_db, char_server_port, default_codepage);
	// [cread] and so do the reads the map-servers ask for (char_read.h)
	cread_init(char_server_ip, char_server_id, char_server_pw, char_server_db, char_server_port, default_codepage);

	if (!cread_pool()) // else the pool loads the characters too
		char_load_lane = acl_create("char_load", char_server_ip, char_server_id, char_server_pw,
		char_server_db, char_server_port, default_codepage, char_load_work, char_load_done);
	if (char_load_lane) {
		add_timer_func_list(char_load_poll_timer, "char_load_poll_timer");
		if (socket_watch_fd(acl_wake_fd(char_load_lane), char_load_wake) != 0) {
			ShowWarning("char_async_load: no wake fd - finished loads are polled every 20 ms.\n");
			add_timer_interval(gettick() + 20, char_load_poll_timer, 0, 0, 20);
		}
	} else if (!cread_pool())
		ShowWarning("Async char-load lane unavailable - char-select will load synchronously.\n");

	char_read_fame_list(); //Read fame lists.

	if(char_gm_read)
		read_gm_account();

	if( console )
	{
		//##TODO invoke a CONSOLE_START plugin event
	}

	//Cleaning the tables for NULL entrys @ startup [Sirius]
	//Chardb clean
	ShowInfo("Cleaning the '%s' table...\n", char_db);
	sprintf(tmp_sql,"DELETE FROM `%s` WHERE `account_id` = '0'", char_db);
	if(mysql_query(&mysql_handle, tmp_sql)){
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	//guilddb clean
	ShowInfo("Cleaning the '%s' table...\n", guild_db);
	sprintf(tmp_sql,"DELETE FROM `%s` WHERE `guild_lv` = '0' AND `max_member` = '0' AND `exp` = '0' AND `next_exp` = '0' AND `average_lv` = '0'", guild_db);
	if(mysql_query(&mysql_handle, tmp_sql)){
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	//guildmemberdb clean
	ShowInfo("Cleaning the '%s' table...\n", guild_member_db);
	sprintf(tmp_sql,"DELETE FROM `%s` WHERE `guild_id` = '0' AND `account_id` = '0' AND `char_id` = '0'", guild_member_db);
	if(mysql_query(&mysql_handle, tmp_sql)){
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	ShowInfo("End of char server initilization function.\n");

	ShowInfo("open port %d.....\n",char_port);
	char_fd = make_listen_bind(bind_ip, char_port);
	ShowStatus("The char-server is "CL_GREEN"ready"CL_RESET" (Server is listening on the port %d).\n\n", char_port);
	return 0;
}

int char_child(int parent_id, int child_id)
{
	int tmp_id = 0;
	sprintf (tmp_sql, "SELECT `child` FROM `%s` WHERE `char_id` = '%d'", char_db, parent_id);
	if (mysql_query (&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	sql_res = mysql_store_result (&mysql_handle);
	sql_row = sql_res?mysql_fetch_row (sql_res):NULL;
	if (sql_row)
		tmp_id = atoi (sql_row[0]);
	else
		ShowError("CHAR: child Failed!\n");
	if (sql_res) mysql_free_result (sql_res);
	if ( tmp_id == child_id )
		return 1;
	else
		return 0;
}

int char_married(int pl1, int pl2)
{
	int tmp_id = 0;
	sprintf (tmp_sql, "SELECT `partner_id` FROM `%s` WHERE `char_id` = '%d'", char_db, pl1);
	if (mysql_query (&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	sql_res = mysql_store_result (&mysql_handle);
	sql_row = sql_res?mysql_fetch_row (sql_res):NULL;
	if (sql_row)
		tmp_id = atoi (sql_row[0]);
	else
		ShowError("CHAR: married Failed!\n");
	if (sql_res) mysql_free_result (sql_res);
	if ( tmp_id == pl2 )
		return 1;
	else
		return 0;
}

// The child's char_id when the three are a family, else 0 (also on a DB error). Any thread.
int char_family_core(struct csql* c, int pl1, int pl2, int pl3)
{
	int charid, partnerid, childid, child = 0;
	MYSQL_RES* res;
	MYSQL_ROW row;
	sprintf (c->buf, "SELECT `char_id`,`partner_id`,`child` FROM `%s` WHERE `char_id` IN ('%d','%d','%d')", char_db, pl1, pl2, pl3);
	if ((res = CSQL_SELECT(c)) == NULL)
		return 0;

	while (!child && (row = mysql_fetch_row(res)))
	{
		charid =  atoi(row[0]);
		partnerid = atoi(row[1]);
		childid = atoi(row[2]);
		if ((charid == pl1 && ((pl2 == partnerid && pl3 == childid) || (pl3 == partnerid && pl2 == childid)))
		 || (charid == pl2 && ((pl1 == partnerid && pl3 == childid) || (pl3 == partnerid && pl1 == childid)))
		 || (charid == pl3 && ((pl1 == partnerid && pl2 == childid) || (pl2 == partnerid && pl1 == childid))))
			child = childid;
	}
	mysql_free_result(res);
	return child;
}

int char_family(int pl1, int pl2, int pl3)
{
	return char_family_core(csql_main(), pl1, pl2, pl3);
}

#endif //TXT_SQL_CONVERT
