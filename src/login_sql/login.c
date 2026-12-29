// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#include "../common/sqlid.h"
#include "../common/sqlarchive.h"
#include "../common/attacklog.h"
#include "../common/authguard.h"
#include "../common/cbasetypes.h"
#include "../common/mmo.h"
#include "../common/core.h"
#include "../common/socket.h"
#include "../common/db.h"
#include "../common/timer.h"
#include "../common/malloc.h"
#include "../common/strlib.h"
#include "../common/showmsg.h"
#include "../common/regparse.h"
#include "../common/version.h"
#include "../common/random.h"
#include "../common/md5calc.h"
#include "../common/async_db.h"
#include "../char_sql/char_async_load.h" // the pool of reader threads
#include "login.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h> // for stat/lstat/fstat
#include <signal.h>
#include <fcntl.h>
#include <string.h>
#include <pthread.h>
#include <errno.h>
#include <time.h>

//add include for DBMS(mysql)
#include <mysql.h>

struct Login_Config {

	uint32 login_ip;								// the address to bind to
	uint16 login_port;								// the port to bind to
	bool log_login;									// whether to log login server actions or not
	char date_format[32];							// date format used in messages
	bool console;									// console input system enabled?
	unsigned int ip_sync_interval;					// interval (in minutes) to execute a DNS/IP update (for dynamic IPs)
	int min_level_to_connect;						// minimum level of player/GM (0: player, 1-99: gm) to connect
	bool new_account_flag;							// autoregistration via _M/_F ?
	bool case_sensitive;							// are logins case sensitive ?
	bool use_md5_passwds;							// work with password hashes instead of plaintext passwords?
	bool login_gm_read;								// should the login server handle info about gm accounts?
	bool online_check;								// reject incoming players that are already registered as online ?
	bool check_client_version;						// check the clientversion set in the clientinfo ?
	unsigned int client_version_to_connect;			// the client version needed to connect (if checking is enabled)
	bool ipban;										// perform IP blocking (via contents of `ipbanlist`) ?
	bool dynamic_pass_failure_ban;					// automatic IP blocking due to failed login attemps ?
	unsigned int dynamic_pass_failure_ban_interval;	// how far to scan the loginlog for password failures
	unsigned int dynamic_pass_failure_ban_limit;	// number of failures needed to trigger the ipban
	unsigned int dynamic_pass_failure_ban_duration;	// duration of the ipban
	bool account_fail_ban;							// [authguard] lock an account after wrong passwords from any addresses
	struct ag_config account_fail;					// [authguard] its limit/window/lock times (seconds)
	bool hide_unknown_account;						// [authguard] an unknown name gets "incorrect password" (code 1)
	bool use_dnsbl;									// dns blacklist blocking ?
	char dnsbl_servs[1024];							// comma-separated list of dnsbl servers

} login_config;

int login_fd; // login server socket
int server_num; // number of connected char servers
int server_fd[MAX_SERVERS]; // char server sockets
struct mmo_char_server server[MAX_SERVERS]; // char server data

// Advanced subnet check [LuzZza]
struct _subnet {
	uint32 subnet;
	uint32 mask;
	uint32 char_ip;
	uint32 map_ip;
} subnet[16];

int subnet_count = 0;


struct gm_account* gm_account_db = NULL;
unsigned int GM_num = 0; // number of gm accounts

//Account registration flood protection [Kevin]
int allowed_regs = 1;
int time_allowed = 10; //in seconds
int num_regs = 0;
t_tick new_reg_tick = 0;

MYSQL mysql_handle;
MYSQL_RES* 	sql_res ;
MYSQL_ROW	sql_row ;
char tmpsql[65535];

// database parameters
int login_server_port = 3306;
char login_server_ip[32] = "127.0.0.1";
char login_server_id[32] = "ragnarok";
char login_server_pw[32] = "ragnarok";
char login_server_db[32] = "ragnarok";
char default_codepage[32] = "";

char login_db[256] = "login";
char loginlog_db[256] = "loginlog";
char reg_db[256] = "global_reg_value";

// added to help out custom login tables, without having to recompile
// source so options are kept in the login_athena.conf or the inter_athena.conf
char login_db_account_id[256] = "account_id";
char login_db_userid[256] = "userid";
char login_db_user_pass[256] = "user_pass";
char login_db_level[256] = "level";

//-----------------------------------------------------

struct login_session_data {
	uint16 md5keylen;
	char md5key[20];
};

#define AUTH_FIFO_SIZE 8192 // logged in, not at the char-server yet (256 is little when everybody comes back at once)
struct {
	int account_id, login_id1, login_id2;
	uint32 ip;
	char sex;
	bool delflag;
} auth_fifo[AUTH_FIFO_SIZE];

int auth_fifo_pos = 0;

struct online_login_data {
	int account_id;
	int waiting_disconnect;
	short char_server;
};

//-----------------------------------------------------

struct dbt *online_db;

static void* create_online_user(DBKey key, va_list args)
{
	struct online_login_data *p;
	p = aCalloc(1, sizeof(struct online_login_data));
	p->account_id = key.i;
	p->char_server = -1;
	p->waiting_disconnect = -1;
	return p;
}

int charif_sendallwos(int sfd, unsigned char *buf, unsigned int len);
static int waiting_disconnect_timer(int tid, t_tick tick, intptr_t id, intptr_t data);

//-----------------------------------------------------
// Online User Database [Wizputer]
//-----------------------------------------------------

void add_online_user(int char_server, int account_id)
{
	struct online_login_data *p;
	if (!login_config.online_check)
		return;
	p = idb_ensure(online_db, account_id, create_online_user);
	p->char_server = char_server;
	if (p->waiting_disconnect != -1)
	{
		delete_timer(p->waiting_disconnect, waiting_disconnect_timer);
		p->waiting_disconnect = -1;
	}
}

void remove_online_user(int account_id)
{
	if(!login_config.online_check)
		return;
	if (account_id == 99) { // reset all to offline
		online_db->clear(online_db, NULL); // purge db
		return;
	}
	idb_remove(online_db,account_id);
}

//-----------------------------------------------------
// [dbasync] The main loop must not wait on the DB (S. 2026-11-28). The logs (loginlog), lastlogin and the ban-list
// writes go to a writer thread with its own connection (common/async_db.c); the ban list is read by a refresher
// thread and checked in memory; the password-failure ban counts in memory instead of reading loginlog back.
//-----------------------------------------------------
#define LOGIN_ADB_FLUSH_SEC 2		// the writer flushes this often: logs reach the table within seconds
#define IPBAN_REFRESH_SEC 60		// the refresher re-reads ipbanlist this often (rows the web site adds or removes)
#define PASSFAIL_MAX 64				// failures kept per address (dynamic_pass_failure_ban_limit is capped by it)
static AsyncDB* login_adb = NULL;
static void login_read_init(void);	// [loginread]
static void login_read_final(void);

// A write whose result the login-server does not need: queued, or run here if the writer could not start.
static void login_write(const char* sql)
{
	if (login_adb && async_db_submit(login_adb, sql))
		return;
	if (mysql_query(&mysql_handle, sql)) {
		ShowSQL("DB error - %s\n", mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__, __LINE__, sql);
	}
}

struct ipban_entry { uint32 net, mask; time_t until; unsigned int seq; }; // until 0 = no end; seq: local adds only
static pthread_mutex_t ipban_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ipban_cond = PTHREAD_COND_INITIALIZER;
static struct ipban_entry* ipban_db_list = NULL;	// the last read of ipbanlist (raw malloc: built by the thread)
static int ipban_db_count = 0;
static struct ipban_entry ipban_local[256];			// bans this server made, until the refresher has read their rows
static int ipban_local_count = 0;
static unsigned int ipban_local_seq = 0;		// numbers the local adds (a read drops those made before it)
static pthread_t ipban_tid;
static bool ipban_running = false, ipban_quit = false;

// "a.b.c.d" with '*' for whole bytes, as the ban list stores it -> net/mask. false = not such a pattern.
static bool ipban_parse(const char* s, uint32* net, uint32* mask)
{
	int i;
	uint32 n = 0, m = 0;
	for (i = 0; i < 4; i++) {
		if (*s == '*') {
			s++;
			n <<= 8; m <<= 8;
		} else {
			char* e;
			long v = strtol(s, &e, 10);
			if (e == s || v < 0 || v > 255)
				return false;
			s = e;
			n = (n << 8) | (uint32)v; m = (m << 8) | 0xFF;
		}
		if (i < 3 && *s++ != '.')
			return false;
	}
	*net = n; *mask = m;
	return true;
}

// Read the whole ban list over `h`; returns a malloc'd array (count in *n) or NULL on a DB error.
static struct ipban_entry* ipban_read(MYSQL* h, int* n)
{
	MYSQL_RES* res;
	MYSQL_ROW row;
	struct ipban_entry* list;
	int cap, k = 0;
	if (mysql_query(h, "SELECT `list`, IFNULL(UNIX_TIMESTAMP(`rtime`), 0) FROM `ipbanlist`") || (res = mysql_store_result(h)) == NULL)
		return NULL;
	cap = (int)mysql_num_rows(res) + 1;
	list = (struct ipban_entry*)malloc(sizeof(*list) * cap);
	while (list && (row = mysql_fetch_row(res)) != NULL)
		if (row[0] && ipban_parse(row[0], &list[k].net, &list[k].mask)) {
			list[k].until = (time_t)strtoll(row[1] ? row[1] : "0", NULL, 10);
			k++;
		}
	mysql_free_result(res);
	*n = k;
	return list;
}

// Install a fresh read; the local bans numbered up to `upto` were written to the table before it, the later ones stay.
static void ipban_swap(struct ipban_entry* list, int n, unsigned int upto)
{
	struct ipban_entry* old;
	int i, k = 0;
	pthread_mutex_lock(&ipban_mutex);
	old = ipban_db_list;
	ipban_db_list = list;
	ipban_db_count = n;
	for (i = 0; i < ipban_local_count; i++)
		if ((int)(ipban_local[i].seq - upto) > 0)
			ipban_local[k++] = ipban_local[i];
	ipban_local_count = k;
	pthread_mutex_unlock(&ipban_mutex);
	free(old);
}

static void* ipban_worker(void* arg)
{
	MYSQL h;
	bool connected = false;
	(void)arg;
	mysql_thread_init();
	for (;;) {
		struct timespec dl;
		struct ipban_entry* list;
		int n = 0;
		unsigned int upto;
		clock_gettime(CLOCK_REALTIME, &dl);
		dl.tv_sec += IPBAN_REFRESH_SEC;
		pthread_mutex_lock(&ipban_mutex);
		while (!ipban_quit && pthread_cond_timedwait(&ipban_cond, &ipban_mutex, &dl) != ETIMEDOUT)
			;
		if (ipban_quit) {
			pthread_mutex_unlock(&ipban_mutex);
			break;
		}
		upto = ipban_local_seq;
		pthread_mutex_unlock(&ipban_mutex);
		// the bans this server queued must be in the table before it is read, or the swap would drop them
		if (login_adb && !async_db_sync(login_adb, 10))
			continue;
		if (!connected) {
			mysql_init(&h);
			connected = mysql_real_connect(&h, login_server_ip, login_server_id, login_server_pw, login_server_db, login_server_port, NULL, 0) != NULL;
			if (!connected) {
				ShowSQL("[dbasync] ban list refresh: connect failed - %s\n", mysql_error(&h));
				mysql_close(&h);
				continue;
			}
		}
		if ((list = ipban_read(&h, &n)) != NULL)
			ipban_swap(list, n, upto);
		else {
			ShowSQL("[dbasync] ban list refresh: DB error - %s (keeping the last list)\n", mysql_error(&h));
			mysql_close(&h);
			connected = false;
		}
	}
	if (connected)
		mysql_close(&h);
	mysql_thread_end();
	return NULL;
}

// A ban this server just made: in force at once, before the writer has put its row in the table.
static void ipban_add_local(uint32 ip, uint32 mask, time_t until)
{
	pthread_mutex_lock(&ipban_mutex);
	if (ipban_local_count < (int)ARRAYLENGTH(ipban_local)) {
		ipban_local[ipban_local_count].net = ip & mask;
		ipban_local[ipban_local_count].mask = mask;
		ipban_local[ipban_local_count].until = until;
		ipban_local[ipban_local_count].seq = ++ipban_local_seq;
		ipban_local_count++;
	}
	pthread_mutex_unlock(&ipban_mutex);
}

static bool ipban_match(const struct ipban_entry* l, int n, uint32 ip, time_t now)
{
	int i;
	for (i = 0; i < n; i++)
		if ((ip & l[i].mask) == l[i].net && (l[i].until == 0 || l[i].until > now))
			return true;
	return false;
}

static bool ipban_banned(uint32 ip)
{
	bool hit;
	time_t now = time(NULL);
	pthread_mutex_lock(&ipban_mutex);
	hit = ipban_match(ipban_db_list, ipban_db_count, ip, now) || ipban_match(ipban_local, ipban_local_count, ip, now);
	pthread_mutex_unlock(&ipban_mutex);
	return hit;
}

static void ipban_init(void)
{
	int n = 0;
	struct ipban_entry* list = ipban_read(&mysql_handle, &n); // the first read here: the bans hold from the start
	if (list)
		ipban_swap(list, n, 0);
	else
		ShowSQL("[dbasync] ban list: DB error - %s\n", mysql_error(&mysql_handle));
	ipban_running = pthread_create(&ipban_tid, NULL, ipban_worker, NULL) == 0;
	if (!ipban_running)
		ShowWarning("[dbasync] the ban list refresher did not start: ipbanlist is read once, at start.\n");
}

static void ipban_final(void)
{
	if (ipban_running) {
		pthread_mutex_lock(&ipban_mutex);
		ipban_quit = true;
		pthread_cond_signal(&ipban_cond);
		pthread_mutex_unlock(&ipban_mutex);
		pthread_join(ipban_tid, NULL);
		ipban_running = false;
	}
	free(ipban_db_list);
	ipban_db_list = NULL;
	ipban_db_count = 0;
}

// Password failures per address within dynamic_pass_failure_ban_interval minutes (was a count(*) over loginlog).
struct passfail { time_t t[PASSFAIL_MAX]; int n, head; };
static DB passfail_db = NULL;

// Note one failure from `ip` now; returns the failures within the window, this one included.
static unsigned int passfail_count(uint32 ip)
{
	struct passfail* f;
	time_t now = time(NULL), from = now - 60 * (time_t)login_config.dynamic_pass_failure_ban_interval;
	int i, k = 0;
	if (passfail_db == NULL)
		passfail_db = db_alloc(__FILE__, __LINE__, DB_UINT, DB_OPT_RELEASE_DATA, sizeof(int));
	f = (struct passfail*)idb_get(passfail_db, (int)ip);
	if (f == NULL) {
		CREATE(f, struct passfail, 1);
		idb_put(passfail_db, (int)ip, f);
	}
	f->t[f->head] = now;
	f->head = (f->head + 1) % PASSFAIL_MAX;
	if (f->n < PASSFAIL_MAX)
		f->n++;
	for (i = 0; i < f->n; i++)
		if (f->t[i] > from)
			k++;
	return (unsigned int)k;
}

static void passfail_forget(uint32 ip)
{
	if (passfail_db)
		idb_remove(passfail_db, (int)ip);
}

static int passfail_prune_sub(DBKey key, void* data, va_list ap)
{
	struct passfail* f = (struct passfail*)data;
	time_t from = va_arg(ap, time_t);
	int i;
	for (i = 0; i < f->n; i++)
		if (f->t[i] > from)
			return 0;
	idb_remove(passfail_db, key.i);
	return 0;
}

static void passfail_prune(void)
{
	if (passfail_db)
		passfail_db->foreach(passfail_db, passfail_prune_sub, time(NULL) - 60 * (time_t)login_config.dynamic_pass_failure_ban_interval);
}

//-----------------------------------------------------
// [authguard] Account lock against password guessing from many addresses (S. 2026-11-21, rules in
// common/authguard.h). Kept in memory: a restart forgets the counts, which only gives a guesser `limit` tries.
//-----------------------------------------------------
static DB authguard_db = NULL;

// [playlimit] accounts refused for a while after they kept coming back past their play-limit kick (S. 2026-11-24:
// 10 kicks -> 1 hour). In memory only, not the ban list: a restart forgets them. account_id -> until (time_t).
static DB playlimit_block_db = NULL;
static time_t playlimit_block_shown = 0; // the time the last refusal named (the reply's "prohibited until")
static time_t playlimit_blocked_until(int account_id)
{
	time_t until;
	if (playlimit_block_db == NULL)
		return 0;
	until = (time_t)(intptr_t)idb_get(playlimit_block_db, account_id);
	if (until != 0 && until <= time(NULL)) {
		idb_remove(playlimit_block_db, account_id);
		return 0;
	}
	return until;
}
#define AUTHGUARD_MAX_ENTRIES 200000 // names tried that have no state yet are not tracked beyond this (a flood of made-up names)

// The entry holds its own key (the name): the db neither copies nor frees keys (DB_OPT_DUP_KEY|RELEASE_KEY freed
// the caller's buffer on put, see the sprite name table in npc.c), and releasing the entry frees both.
struct authguard_entry {
	struct ag_state st; // first: the entry is the state
	char name[NAME_LENGTH];
};

static struct ag_state* authguard_get(const char* userid, bool create)
{
	struct authguard_entry* e;
	if (authguard_db == NULL)
		return NULL;
	if ((e = (struct authguard_entry*)strdb_get(authguard_db, userid)) == NULL && create
	 && authguard_db->size(authguard_db) < AUTHGUARD_MAX_ENTRIES) {
		e = (struct authguard_entry*)aCalloc(1, sizeof(struct authguard_entry));
		safestrncpy(e->name, userid, sizeof(e->name));
		strdb_put(authguard_db, e->name, e);
	}
	return e ? &e->st : NULL;
}

// Before the password is checked: a locked account is refused (code 6, "until <time>") unless the address is one
// it logged in from. Returns true when refused (the reply is sent). last_ip: the last login address in the DB, so the
// owner gets in even when the server restarted since.
static bool authguard_refuse(int fd, const char* userid, uint32 ipl, const char* last_ip)
{
	struct ag_state* st = authguard_get(userid, false);
	time_t now = time(NULL);
	char until[24], who[NAME_LENGTH + 8], ip[16];
	if (!login_config.account_fail_ban || st == NULL || !ag_locked(st, now))
		return false;
	sprintf(ip, "%u.%u.%u.%u", CONVIP(ipl));
	if (ag_trusted(st, &login_config.account_fail, ipl, now) || strcmp(last_ip, ip) == 0)
		return false;
	strftime(until, 20, login_config.date_format, localtime(&st->lock_until));
	until[19] = '\0';
	WFIFOHEAD(fd,23);
	memset(WFIFOP(fd,0), '\0', 23);
	WFIFOW(fd,0) = 0x6a;
	WFIFOB(fd,2) = 6; // 6 = You are prohibited to log in until %s
	strncpy((char*)WFIFOP(fd,3), until, 20);
	WFIFOSET(fd,23);
	snprintf(who, sizeof(who), "acc='%s'", userid);
	attacklog(ipl, who, "bruteforce_refused: the account is locked until %s (password guessing)", until);
	return true;
}

// After the password check: a wrong password (or an unknown name) counts, a success clears.
static void authguard_result(const char* userid, uint32 ipl, int result)
{
	struct ag_state* st;
	time_t now = time(NULL);
	if (!login_config.account_fail_ban)
		return;
	if (result == -1) {
		if ((st = authguard_get(userid, true)) != NULL)
			ag_success(st, ipl, now);
	} else if (result == 0 || result == 1) {
		int secs;
		if ((st = authguard_get(userid, true)) == NULL)
			return;
		if ((secs = ag_fail(st, &login_config.account_fail, ipl, now)) > 0) {
			char who[NAME_LENGTH + 8];
			snprintf(who, sizeof(who), "acc='%s'", userid);
			attacklog(ipl, who, "bruteforce: %d wrong password(s) from %d address(es) in %d min, the account is locked %d min (lock %d today)",
				st->lock_fails, st->lock_ips, login_config.account_fail.window / 60, secs / 60, st->locks);
			ShowWarning("[AUTHGUARD] account '%s' locked %d min: %d wrong passwords from %d addresses (the last from %u.%u.%u.%u)\n",
				userid, secs / 60, st->lock_fails, st->lock_ips, CONVIP(ipl));
		}
	}
}

static int authguard_prune_sub(DBKey key, void* data, va_list ap)
{
	time_t now = va_arg(ap, time_t);
	if (ag_idle((struct ag_state*)data, &login_config.account_fail, now))
		db_remove(authguard_db, key);
	return 0;
}

static int authguard_prune(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	authguard_db->foreach(authguard_db, authguard_prune_sub, time(NULL));
	return 0;
}

static void authguard_init(void)
{
	authguard_db = db_alloc(__FILE__, __LINE__, login_config.case_sensitive ? DB_STRING : DB_ISTRING,
		DB_OPT_RELEASE_DATA, NAME_LENGTH);
	add_timer_func_list(authguard_prune, "authguard_prune");
	add_timer_interval(gettick() + 60*1000, authguard_prune, 0, 0, 60*1000);
	if (login_config.account_fail_ban)
		ShowStatus("[AUTHGUARD] an account is locked after %d wrong passwords in %d min (%d..%d min); its own addresses (%d days) still get in.\n",
			login_config.account_fail.limit, login_config.account_fail.window / 60, login_config.account_fail.base / 60,
			login_config.account_fail.max / 60, login_config.account_fail.trusted / 86400);
}

static int waiting_disconnect_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	struct online_login_data *p;
	// The stored timer id is compared, not the account id: comparing `id` never matched, so the 30 s
	// cleanup of a kicked session never ran and the fired timer's id stayed stored - later delete_timer
	// calls on it hit whatever timer had reused that id (char.c's chardb_waiting_disconnect does it right).
	if ((p= idb_get(online_db, id)) != NULL && p->waiting_disconnect == tid)
	{
		p->waiting_disconnect = -1;
		remove_online_user(id);
	}
	return 0;
}

static int sync_ip_addresses(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	unsigned char buf[2];
	ShowInfo("IP Sync in progress...\n");
	WBUFW(buf,0) = 0x2735;
	charif_sendallwos(-1, buf, 2);
	return 0;
}

//-----------------------------------------------------
// Read GM accounts
//-----------------------------------------------------
void read_gm_account(void)
{
	if(!login_config.login_gm_read)
		return;
	sprintf(tmpsql, "SELECT `%s`,`%s` FROM `%s` WHERE `%s`> '0'",login_db_account_id,login_db_level,login_db,login_db_level);
	if (mysql_query(&mysql_handle, tmpsql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
		return; //Failed to read GM list!
	}

	if (gm_account_db != NULL)
	{
		aFree(gm_account_db);
		gm_account_db = NULL;
	}
	GM_num = 0;

	sql_res = mysql_store_result(&mysql_handle);
	if (sql_res) {
		gm_account_db = (struct gm_account*)aCalloc((size_t)mysql_num_rows(sql_res), sizeof(struct gm_account));
		while ((sql_row = mysql_fetch_row(sql_res))) {
			gm_account_db[GM_num].account_id = atoi(sql_row[0]);
			gm_account_db[GM_num].level = atoi(sql_row[1]);
			GM_num++;
		}
		mysql_free_result(sql_res);
	}
}

//-----------------------------------------------------
// Send GM accounts to one or all char-servers
//-----------------------------------------------------
void send_GM_accounts(int fd)
{
	unsigned int i;
	uint8 buf[32767];
	uint16 len;

	if(!login_config.login_gm_read)
		return;

	len = 4;
	WBUFW(buf,0) = 0x2732;
	for(i = 0; i < GM_num; i++)
		// send only existing accounts. We can not create a GM account when server is online.
		if (gm_account_db[i].level > 0) {
			WBUFL(buf,len) = gm_account_db[i].account_id;
			WBUFB(buf,len+4) = (uint8)gm_account_db[i].level;
			len += 5;
			if (len >= 32000) {
				ShowWarning("send_GM_accounts: Too many accounts! Only %d out of %d were sent.\n", i, GM_num);
				break;
			}
		}

	WBUFW(buf,2) = len;
	if (fd == -1) // send to all charservers
		charif_sendallwos(-1, buf, len);
	else { // send only to target
		WFIFOHEAD(fd,len);
		memcpy(WFIFOP(fd,0), buf, len);
		WFIFOSET(fd,len);
	}

	return;
}

/*=============================================
 * Does a mysql_ping to all connection handles
 *---------------------------------------------*/
int login_sql_ping(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	ShowInfo("Pinging SQL server to keep connection alive...\n");
	mysql_ping(&mysql_handle);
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

	// establish keepalive -- ping at half the timeout so at least two pings fit each idle window
	// (the old timeout-30 was razor-thin: one late/missed ping let the connection lapse). (S.)
	connection_ping_interval = connection_timeout / 2;
	add_timer_func_list(login_sql_ping, "login_sql_ping");
	add_timer_interval(gettick() + connection_ping_interval*1000, login_sql_ping, 0, 0, connection_ping_interval*1000);

	return 0;
}

//-----------------------------------------------------
// Read Account database - mysql db
//-----------------------------------------------------
int mmo_auth_sqldb_init(void)
{
	ShowStatus("Login server init....\n");

	mysql_init(&mysql_handle);

	// Auto-reconnect a dropped connection (idle > wait_timeout, MySQL restart, network blip). Without
	// this, mysql_ping()/mysql_query() on a dead handle only report the error and never reconnect, so
	// after an idle timeout every auth returns "no such account" until the server is restarted. (S.)
	{ my_bool reconnect = 1; mysql_options(&mysql_handle, MYSQL_OPT_RECONNECT, &reconnect); }

	// DB connection start
	ShowStatus("Connect Login Database Server....\n");
	if (!mysql_real_connect(&mysql_handle, login_server_ip, login_server_id, login_server_pw, login_server_db, login_server_port, (char *)NULL, 0)) {
		ShowFatalError("%s\n", mysql_error(&mysql_handle));
		exit(1);
	} else {
		ShowStatus("Connect success!\n");
	}
	if( strlen(default_codepage) > 0 ) {
		sprintf( tmpsql, "SET NAMES %s", default_codepage );
		if (mysql_query(&mysql_handle, tmpsql)) {
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
		}
	}

	login_adb = async_db_create("login", login_server_ip, login_server_id, login_server_pw, login_server_db,
		login_server_port, default_codepage, LOGIN_ADB_FLUSH_SEC); // NULL: login_write runs the queries here
	if (login_config.ipban)
		ipban_init();

	if (login_config.log_login)
	{
		sprintf(tmpsql, "INSERT INTO `%s`(`time`,`ip`,`user`,`rcode`,`log`) VALUES (NOW(), '0', 'lserver','100','login server started')", loginlog_db);

		login_write(tmpsql);
	}

	sql_ping_init();
	login_read_init();

	return 0;
}


//-----------------------------------------------------
// close DB
//-----------------------------------------------------
void mmo_db_close(void)
{
	int i, fd;

	//set log.
	if (login_config.log_login)
	{
		sprintf(tmpsql,"INSERT INTO `%s`(`time`,`ip`,`user`,`rcode`,`log`) VALUES (NOW(), '0', 'lserver','100', 'login server shutdown')", loginlog_db);

		login_write(tmpsql);
	}

	for (i = 0; i < MAX_SERVERS; i++) {
		if ((fd = server_fd[i]) >= 0)
		{	//Clean only data related to servers we are connected to. [Skotlex]
			sprintf(tmpsql,"DELETE FROM `sstatus` WHERE `index` = '%d'", i);
			if (mysql_query(&mysql_handle, tmpsql))
			{
				ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
				ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
			}
			do_close(fd);
		}
	}
	login_read_final();
	ipban_final();
	async_db_destroy(login_adb); // [dbasync] writes the queued logs and ban rows, joins the writer
	login_adb = NULL;
	mysql_close(&mysql_handle);
	ShowStatus("close DB connect....\n");
	if (login_fd > 0)
		do_close(login_fd);
}

//-----------------------------------------------------
// [loginread] The reads of a login and of the char-servers' questions go to a pool of threads, each with its own DB
// connection (S. 2026-12-27, Doc/login_read_threads.md): a DB that hangs does not stop the login-server.
// The threads only fill the job; every check, reply and write stays on the main loop. A row that this server changed
// while it was read (a ban, an unban, the ## variables) is read again: an answer is never older than its own writes.
//-----------------------------------------------------
enum { LRC_LOGIN, LRC_REG }; // the tables, see acl_submit_job
static int login_read_threads = 4; // login_athena.conf: 0 = on the main loop, as before
static ACharLane* login_lane = NULL;
static unsigned int login_seq = 0;		// this server changed a row of `login` that a login looks at
static unsigned int accreg_seq[256];	// the same for the ## variables, by account id
static unsigned int lr_read, lr_failed, lr_reread, lr_sum_ms, lr_max_ms; // [LOGINREADMETRIC]

struct lr_job { struct lr_job *prev, *next; }; // first in every job: what is still on its way is freed at the end
static struct lr_job lr_jobs = { &lr_jobs, &lr_jobs };

static void* lr_new(size_t size)
{
	struct lr_job* j = (struct lr_job*)aCalloc(1, size);
	j->next = &lr_jobs;
	j->prev = lr_jobs.prev;
	j->prev->next = lr_jobs.prev = j;
	return j;
}

static void lr_free(void* job)
{
	struct lr_job* j = (struct lr_job*)job;
	j->prev->next = j->next;
	j->next->prev = j->prev;
	aFree(j);
}

static void login_read_count(t_tick asked, bool ok)
{
	unsigned int ms = (unsigned int)DIFF_TICK(gettick_nocache(), asked);
	lr_read++;
	if (!ok)
		lr_failed++;
	lr_sum_ms += ms;
	if (ms > lr_max_ms)
		lr_max_ms = ms;
}

// ---- the account of a login
enum { LR_FAILED, LR_NONE, LR_FOUND };
struct login_row {
	int state;
	int account_id, status, level;
	char sex;
	long connect_until, ban_until;
	char pass[256], lastlogin[24], last_ip[16];
	char err[256];
};

// Any thread, its own connection. h NULL: no connection.
static void login_row_read(MYSQL* h, const char* esc_uid, struct login_row* r)
{
	char q[2048];
	MYSQL_RES* res;
	MYSQL_ROW row;
	memset(r, 0, sizeof(*r)); // LR_FAILED
	snprintf(q, sizeof(q), "SELECT `%s`,`%s`,`lastlogin`,`sex`,`connect_until`,`ban_until`,`state`,`%s`,`last_ip`"
		" FROM `%s` WHERE `%s`= %s '%s'", login_db_account_id, login_db_user_pass, login_db_level, login_db, login_db_userid,
		login_config.case_sensitive ? "BINARY" : "", esc_uid);
	if (h == NULL || mysql_query(h, q) || (res = mysql_store_result(h)) == NULL) {
		snprintf(r->err, sizeof(r->err), "%s", h ? mysql_error(h) : "no DB connection");
		return;
	}
	if ((row = mysql_fetch_row(res)) == NULL)
		r->state = LR_NONE;
	else {
		r->state = LR_FOUND;
		r->account_id = atoi(row[0]);
		snprintf(r->pass, sizeof(r->pass), "%s", row[1] ? row[1] : "");
		snprintf(r->lastlogin, sizeof(r->lastlogin), "%s", row[2] ? row[2] : "");
		r->sex = row[3] ? row[3][0] : 'M';
		r->connect_until = row[4] ? atol(row[4]) : 0;
		r->ban_until = row[5] ? atol(row[5]) : 0;
		r->status = row[6] ? atoi(row[6]) : 0;
		r->level = row[7] ? atoi(row[7]) : 0;
		snprintf(r->last_ip, sizeof(r->last_ip), "%s", row[8] ? row[8] : "");
	}
	mysql_free_result(res);
}

struct login_ask {
	struct lr_job job;
	int fd;			// -1: nobody waits for it any more
	int at_lane;	// a thread has it: row is not to be touched
	unsigned int seq;
	t_tick asked;
	char uid[NAME_LENGTH], esc_uid[NAME_LENGTH * 2 + 1];
	struct login_row row;
};
static struct dbt* login_asks = NULL; // fd -> the read its login packet waits for (the packet stays in the buffer)

static void login_ask_done(void* ctx);
int parse_login(int fd);

static void login_ask_work(MYSQL* conn, void* ctx)
{
	struct login_ask* a = (struct login_ask*)ctx;
	login_row_read(conn, a->esc_uid, &a->row);
}

static bool login_ask_submit(struct login_ask* a)
{
	a->seq = login_seq;
	a->at_lane = 1;
	if (acl_submit_job(login_lane, a, LRC_LOGIN, login_ask_work, login_ask_done))
		return true;
	a->at_lane = 0;
	return false;
}

static void login_ask_done(void* ctx)
{
	struct login_ask* a = (struct login_ask*)ctx;
	int fd = a->fd;
	a->at_lane = 0;
	if (fd >= 0 && a->seq != login_seq) {
		lr_reread++;
		if (login_ask_submit(a))
			return;
		login_row_read(&mysql_handle, a->esc_uid, &a->row);
	}
	login_read_count(a->asked, a->row.state != LR_FAILED);
	if (fd >= 0) {
		if (session_isActive(fd) && session[fd]->func_parse == parse_login)
			parse_login(fd); // the packet again: login_ask_row has the row now
		if (idb_get(login_asks, fd) == a) // not used: another packet, or the player is gone
			idb_remove(login_asks, fd);
	}
	lr_free(a);
}

// The account the login packet of fd names. false: it is being read, the packet waits.
static bool login_ask_row(int fd, const char* uid, const char* esc_uid, struct login_row* r)
{
	struct login_ask* a;
	if (login_lane == NULL) {
		login_row_read(&mysql_handle, esc_uid, r);
		return true;
	}
	if ((a = (struct login_ask*)idb_get(login_asks, fd)) != NULL) {
		if (strcmp(a->uid, uid) == 0) {
			if (a->at_lane)
				return false;
			*r = a->row;
			idb_remove(login_asks, fd); // login_ask_done frees it
			return true;
		}
		a->fd = -1; // of a player who left; the number of the connection is in use again
		idb_remove(login_asks, fd);
	}
	a = (struct login_ask*)lr_new(sizeof(*a));
	a->fd = fd;
	a->asked = gettick_nocache();
	safestrncpy(a->uid, uid, sizeof(a->uid));
	safestrncpy(a->esc_uid, esc_uid, sizeof(a->esc_uid));
	if (!login_ask_submit(a)) {
		lr_free(a);
		login_row_read(&mysql_handle, esc_uid, r);
		return true;
	}
	idb_put(login_asks, fd, a);
	return false;
}

// ---- what a char-server asks about an account
static unsigned int server_gen[MAX_SERVERS]; // the connection of the slot: an answer for an older one is dropped
struct acc_ask {
	struct lr_job job;
	int cmd;		// 0x2712, 0x2716, 0x272e
	int id;			// the char-server
	unsigned int gen;
	int account_id, char_id;
	bool refused;	// 0x2712: the ids are wrong, nothing to read
	bool ready;
	unsigned int *seq_of, seq;
	t_tick asked;
	bool ok;		// below: filled by the thread
	char email[40], err[256];
	long connect_until;
	int len;		// 0x272e: the pairs
	bool cut;
	char reg[10000];
	struct acc_ask* next;
};
static struct acc_ask *ack_head = NULL, *ack_tail = NULL; // the 0x2712 questions, in the order they came

static void acc_ask_work(MYSQL* conn, void* ctx)
{
	struct acc_ask* a = (struct acc_ask*)ctx;
	char q[1024];
	MYSQL_RES* res;
	MYSQL_ROW row;
	a->ok = false;
	a->email[0] = '\0';
	a->connect_until = 0;
	a->len = 0;
	a->cut = false;
	if (a->cmd == 0x272e)
		snprintf(q, sizeof(q), "SELECT `str`,`value` FROM `%s` WHERE `type`='1' AND `account_id`='%d'", reg_db, a->account_id);
	else
		snprintf(q, sizeof(q), "SELECT `email`,`connect_until` FROM `%s` WHERE `%s`='%d'", login_db, login_db_account_id, a->account_id);
	if (conn == NULL || mysql_query(conn, q) || (res = mysql_store_result(conn)) == NULL) {
		snprintf(a->err, sizeof(a->err), "%s", conn ? mysql_error(conn) : "no DB connection");
		return;
	}
	a->ok = true;
	if (a->cmd == 0x272e) {
		while ((row = mysql_fetch_row(res)) != NULL) {
			if (!row[0] || !row[0][0])
				continue;
			if (a->len >= 9000 - 13) {
				a->cut = true;
				break;
			}
			a->len += snprintf(a->reg + a->len, 256, "%s", row[0]) + 1;
			a->len += snprintf(a->reg + a->len, 512, "%s", row[1] ? row[1] : "") + 1;
		}
	} else if ((row = mysql_fetch_row(res)) != NULL) {
		snprintf(a->email, sizeof(a->email), "%s", row[0] ? row[0] : "");
		a->connect_until = row[1] ? atol(row[1]) : 0;
	}
	mysql_free_result(res);
}

static void acc_ask_reply(struct acc_ask* a)
{
	int fd = server_fd[a->id];
	if (fd < 0 || server_gen[a->id] != a->gen || !session_isActive(fd))
		return;
	switch (a->cmd) {
	case 0x2712:
		WFIFOHEAD(fd,51);
		memset(WFIFOP(fd,0), 0, 51);
		WFIFOW(fd,0) = 0x2713;
		WFIFOL(fd,2) = a->account_id;
		WFIFOB(fd,6) = a->refused ? 1 : 0;
		memcpy(WFIFOP(fd,7), a->email, 40);
		WFIFOL(fd,47) = (unsigned int)a->connect_until;
		WFIFOSET(fd,51);
		break;
	case 0x2716:
		WFIFOHEAD(fd,50);
		WFIFOW(fd,0) = 0x2717;
		WFIFOL(fd,2) = a->account_id;
		memcpy(WFIFOP(fd,6), a->email, 40);
		WFIFOL(fd,46) = (unsigned int)a->connect_until;
		WFIFOSET(fd,50);
		break;
	case 0x272e:
		// No answer on an error: an empty one would make the map-server's next save delete the account's ## variables.
		if (!a->ok)
			break;
		if (a->cut)
			ShowWarning("Too many account2 registries for AID %d. Some registries were not sent.\n", a->account_id);
		WFIFOHEAD(fd,13 + a->len);
		WFIFOW(fd,0) = 0x2729;
		WFIFOW(fd,2) = 13 + a->len;
		WFIFOL(fd,4) = a->account_id;
		WFIFOL(fd,8) = a->char_id;
		WFIFOB(fd,12) = 1; //Type 1 for Account2 registry
		memcpy(WFIFOP(fd,13), a->reg, a->len);
		WFIFOSET(fd,WFIFOW(fd,2));
		break;
	}
}

// The char-server gives the answer to the oldest connection that asked for the account, so the answers of one account
// keep the order of the questions: a refusal that needs no read waits for the question before it.
static void acc_ack_send(void)
{
	struct acc_ask **pp = &ack_head, *a, *e, *last = NULL;
	while ((a = *pp) != NULL) {
		for (e = ack_head; e != a && !(e->id == a->id && e->account_id == a->account_id); e = e->next)
			;
		if (a->ready && e == a) {
			*pp = a->next;
			acc_ask_reply(a);
			lr_free(a);
		} else {
			last = a;
			pp = &a->next;
		}
	}
	ack_tail = last;
}

static void acc_ask_done(void* ctx)
{
	struct acc_ask* a = (struct acc_ask*)ctx;
	if (a->seq != *a->seq_of && server_gen[a->id] == a->gen) {
		lr_reread++;
		a->seq = *a->seq_of;
		if (acl_submit_job(login_lane, a, a->cmd == 0x272e ? LRC_REG : LRC_LOGIN, acc_ask_work, acc_ask_done))
			return;
		acc_ask_work(&mysql_handle, a);
	}
	login_read_count(a->asked, a->ok);
	if (!a->ok)
		ShowSQL("DB error - %s (account %d, request 0x%04x of a char-server)\n", a->err, a->account_id, a->cmd);
	a->ready = true;
	if (a->cmd == 0x2712)
		acc_ack_send();
	else {
		acc_ask_reply(a);
		lr_free(a);
	}
}

static void acc_ask(int cmd, int id, int account_id, int char_id, bool refused)
{
	struct acc_ask* a;
	a = (struct acc_ask*)lr_new(sizeof(*a));
	a->cmd = cmd;
	a->id = id;
	a->gen = server_gen[id];
	a->account_id = account_id;
	a->char_id = char_id;
	a->refused = refused;
	a->asked = gettick_nocache();
	a->seq_of = cmd == 0x272e ? &accreg_seq[account_id & 255] : &login_seq;
	a->seq = *a->seq_of;
	if (cmd == 0x2712) {
		if (ack_tail) ack_tail->next = a;
		else          ack_head = a;
		ack_tail = a;
		if (refused) {
			a->ready = true;
			acc_ack_send();
			return;
		}
	}
	if (login_lane && acl_submit_job(login_lane, a, cmd == 0x272e ? LRC_REG : LRC_LOGIN, acc_ask_work, acc_ask_done))
		return;
	acc_ask_work(&mysql_handle, a);
	acc_ask_done(a);
}

static int login_read_wake(int fd)
{
	acl_wake_drain(login_lane);
	acl_poll(login_lane);
	return 0;
}

static int login_read_poll_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	acl_poll(login_lane);
	return 0;
}

static int login_read_metric_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	unsigned int waiting = acl_pending(login_lane);
	int busy = acl_busy_max(login_lane);
	if (metrics_log && (lr_read || waiting))
		ShowInfo("[LOGINREADMETRIC] read=%u failed=%u reread=%u avg_ms=%u max_ms=%u waiting=%u parallel=%d/%d\n",
			lr_read, lr_failed, lr_reread, lr_read ? lr_sum_ms / lr_read : 0, lr_max_ms, waiting, busy, login_read_threads);
	lr_read = lr_failed = lr_reread = lr_sum_ms = lr_max_ms = 0;
	return 0;
}

static void login_read_init(void)
{
	if (login_read_threads <= 0)
		return;
	if (login_read_threads > ACL_MAX_THREADS)
		login_read_threads = ACL_MAX_THREADS;
	login_lane = acl_create_pool("login_read", login_server_ip, login_server_id, login_server_pw, login_server_db,
		login_server_port, default_codepage, login_ask_work, login_ask_done, login_read_threads);
	if (login_lane == NULL)
		return; // the reads run on the main loop
	login_asks = db_alloc(__FILE__, __LINE__, DB_INT, DB_OPT_BASE, sizeof(int));
	if (socket_watch_fd(acl_wake_fd(login_lane), login_read_wake) != 0) {
		add_timer_func_list(login_read_poll_timer, "login_read_poll_timer");
		add_timer_interval(gettick() + 10, login_read_poll_timer, 0, 0, 10);
	}
	add_timer_func_list(login_read_metric_timer, "login_read_metric_timer");
	add_timer_interval(gettick() + 600 * 1000, login_read_metric_timer, 0, 0, 600 * 1000);
}

static void login_read_final(void)
{
	if (login_lane == NULL)
		return;
	socket_unwatch_fd(acl_wake_fd(login_lane)); // before acl_destroy closes it
	acl_destroy(login_lane); // what is still being read is dropped: its player gets no answer from a stopped server
	login_lane = NULL;
	while (lr_jobs.next != &lr_jobs)
		lr_free(lr_jobs.next);
	login_asks->destroy(login_asks, NULL);
	login_asks = NULL;
}

//-----------------------------------------------------
// Make new account
//-----------------------------------------------------
bool check_password(struct login_session_data* ld, int passwdenc, const char* passwd, const char* refpass);

// [archive] An archived account's login name stays taken (char_archive.c makes arc_<login>).
static int archive_userid_taken(const char* esc_userid)
{
	char q[1024];
	MYSQL_RES* res;
	int n = 0;
	snprintf(q, sizeof(q), "SELECT 1 FROM `arc_%s` WHERE `%s` = '%s' LIMIT 1", login_db, login_db_userid, esc_userid);
	if (mysql_query(&mysql_handle, q)) // no archive table yet: nothing archived
		return 0;
	if ((res = mysql_store_result(&mysql_handle)) != NULL) {
		n = (int)mysql_num_rows(res);
		mysql_free_result(res);
	}
	return n > 0;
}

// [archive] A login name that is not in `login`: an archived account with it and this password comes back under a
// new account id (S. 2026-11-22); the char-server brings its characters back when it reaches the character select.
// 1 = restored (look the account up again), 0 = no such archived account, -1 = archived, wrong password.
static int archive_try_restore(int fd, struct mmo_account* account, const char* t_uid)
{
	char q[1280], arc[300], pass[256], user_password[256], w[64];
	MYSQL_RES* res;
	MYSQL_ROW row;
	int arc_no = 0, aid;

	snprintf(arc, sizeof(arc), "arc_%s", login_db);
	snprintf(q, sizeof(q), "SELECT `arc_no`,`%s` FROM `%s` WHERE `%s` = %s '%s' AND `arc_new_aid` = '0' ORDER BY `arc_no` DESC LIMIT 1",
		login_db_user_pass, arc, login_db_userid, login_config.case_sensitive ? "BINARY" : "", t_uid);
	if (mysql_query(&mysql_handle, q)) // no archive table yet
		return 0;
	if ((res = mysql_store_result(&mysql_handle)) == NULL)
		return 0;
	if ((row = mysql_fetch_row(res)) != NULL) {
		arc_no = atoi(row[0]);
		snprintf(pass, sizeof(pass), "%s", row[1] ? row[1] : "");
	}
	mysql_free_result(res);
	if (arc_no <= 0)
		return 0;
	if (login_config.use_md5_passwds)
		MD5_String(account->passwd, user_password);
	else
		memcpy(user_password, account->passwd, NAME_LENGTH);
	if (!check_password(session[fd]->session_data, account->passwdenc, user_password, pass))
		return -1;
	snprintf(w, sizeof(w), "`arc_no` = '%d'", arc_no);
	if (sqlarc_copy(&mysql_handle, login_db, arc, w, NULL, 1) != 1) {
		ShowError("[ARCHIVE] the archived account '%s' (arc_no %d) could not be restored.\n", account->userid, arc_no);
		return 0;
	}
	aid = (int)mysql_insert_id(&mysql_handle);
	snprintf(q, sizeof(q), "UPDATE `%s` SET `arc_new_aid` = '%d' WHERE `arc_no` = '%d'", arc, aid, arc_no);
	sqlarc_query(&mysql_handle, q);
	ShowInfo("[ARCHIVE] account '%s' restored from the archive (arc_no %d): new account id %d.\n", account->userid, arc_no, aid);
	return 1;
}

int mmo_auth_new(struct mmo_account* account, char sex)
{
	t_tick tick = gettick();
	char user_password[256];
	// Escaped copies for the queries. The name and password come straight from the client's login packet, so
	// they are escaped before any query sees them; account->userid/passwd stay as typed for the login that follows.
	char esc_userid[NAME_LENGTH*2+1], esc_passwd[NAME_LENGTH*2+1];
	//Account Registration Flood Protection by [Kevin]
	if(DIFF_TICK(tick, new_reg_tick) < 0 && num_regs >= allowed_regs) {
		ShowNotice("Account registration denied (registration limit exceeded)\n");
		return 3;
	}

	mysql_real_escape_string(&mysql_handle, esc_userid, account->userid, (unsigned long)strlen(account->userid));
	mysql_real_escape_string(&mysql_handle, esc_passwd, account->passwd, (unsigned long)strlen(account->passwd));

	//Check for preexisting account
	sprintf(tmpsql, "SELECT `%s` FROM `%s` WHERE `userid` = '%s'", login_db_userid, login_db, esc_userid);
	if(mysql_query(&mysql_handle, tmpsql)){
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
		return 3; // the DB, not the password: 1 would count as a wrong password and could ban the address
	}

	sql_res = mysql_store_result(&mysql_handle);
	if(sql_res == NULL){
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
		return 3;
	}
	if(mysql_num_rows(sql_res) > 0){
		mysql_free_result(sql_res);
		return 1; //Already exists, return incorrect user/pass.
	}
	mysql_free_result(sql_res); //Only needed for the already-exists check...
	if (archive_userid_taken(esc_userid)) {
		ShowNotice("Account registration denied: the name '%s' belongs to an archived account.\n", account->userid);
		return 1; // [archive] taken: its owner gets it back by logging in
	}

	sex = TOUPPER(sex);

	if (login_config.use_md5_passwds)
		MD5_String(account->passwd, user_password);
	else
		strcpy(user_password, esc_passwd);

	ShowInfo("New account: user: %s sex: %c\n", account->userid, sex); // the password is never logged

	sprintf(tmpsql, "INSERT INTO `%s` (`%s`, `%s`, `sex`, `email`) VALUES ('%s', '%s', '%c', '%s')", login_db, login_db_userid, login_db_user_pass, esc_userid, user_password, sex, "a@a.com");

	if(mysql_query(&mysql_handle, tmpsql)){
		//Failed to insert new acc :/
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowError("The account '%s' could not be created.\n", account->userid); // not the query: it holds the password
		return 3;
	}

	// [counters] an account id is also the player's id on the map: it must stay below END_ACCOUNT_NUM (1,000M; the
	// NPC/mob ids start at 1,100M). Over it the registration is refused and the row removed.
	if (mysql_field_count(&mysql_handle) == 0 &&
		!sql_new_id_ok(mysql_insert_id(&mysql_handle), END_ACCOUNT_NUM - 1, "mmo_auth_new")) {
		if (mysql_insert_id(&mysql_handle) > 0) {
			sprintf(tmpsql, "DELETE FROM `%s` WHERE `%s`='%llu'", login_db, login_db_account_id, (unsigned long long)mysql_insert_id(&mysql_handle));
			mysql_query(&mysql_handle, tmpsql);
		}
		return 1;
	}
	if(mysql_field_count(&mysql_handle) == 0 &&
		mysql_insert_id(&mysql_handle) < START_ACCOUNT_NUM) {
		//Invalid Account ID! Must update it.
		int id = (int)mysql_insert_id(&mysql_handle);
		sprintf(tmpsql, "UPDATE `%s` SET `%s`='%d' WHERE `%s`='%d'", login_db, login_db_account_id, START_ACCOUNT_NUM, login_db_account_id, id);
		if(mysql_query(&mysql_handle, tmpsql)){
			ShowError("New account %s has an invalid account ID [%d] which could not be updated (account_id must be %d or higher).", account->userid, id, START_ACCOUNT_NUM);
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
			//Just delete it and fail.
			sprintf(tmpsql, "DELETE FROM `%s` WHERE `%s`='%d'", login_db, login_db_account_id, id);
			if(mysql_query(&mysql_handle, tmpsql)){
				ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
				ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
			}
			return 1;
		}
		ShowNotice("Updated New account %s's ID %d->%d (account_id must be %d or higher).", account->userid, id, START_ACCOUNT_NUM, START_ACCOUNT_NUM);
	}
	if(DIFF_TICK(tick, new_reg_tick) > 0)
	{	//Update the registration check.
		num_regs=0;
		new_reg_tick=tick+time_allowed*1000;
	}
	num_regs++;

	return 0;
}


//--------------------------------------------------------------------
// Packet send to all char-servers, except one (wos: without our self)
//--------------------------------------------------------------------
int charif_sendallwos(int sfd, unsigned char *buf, unsigned int len)
{
	int i, c, fd;

	for(i = 0, c = 0; i < MAX_SERVERS; i++) {
		if ((fd = server_fd[i]) > 0 && fd != sfd) {
			WFIFOHEAD(fd,len);
			memcpy(WFIFOP(fd,0), buf, len);
			WFIFOSET(fd,len);
			c++;
		}
	}

	return c;
}


//-----------------------------------------------------
// encrypted/unencrypted password check
//-----------------------------------------------------
bool check_encrypted(const char* str1, const char* str2, const char* passwd)
{
	char md5str[64], md5bin[32];
	snprintf(md5str, sizeof(md5str), "%s%s", str1, str2); md5str[sizeof(md5str)-1] = '\0';
	MD5_String2binary(md5str, md5bin);

	return (0==memcmp(passwd, md5bin, 16));
}

bool check_password(struct login_session_data* ld, int passwdenc, const char* passwd, const char* refpass)
{
	if(passwdenc == 0)
	{
		return (0==strcmp(passwd, refpass));
	}
	else if (ld)
	{
		// password mode set to 1 -> (md5key, refpass) enable with <passwordencrypt></passwordencrypt>
		// password mode set to 2 -> (refpass, md5key) enable with <passwordencrypt2></passwordencrypt2>

		return ((passwdenc&0x01) && check_encrypted(ld->md5key, refpass, passwd)) ||
		       ((passwdenc&0x02) && check_encrypted(refpass, ld->md5key, passwd));
	}
	return false;
}


//-----------------------------------------------------
// Check/authentication of a connection
//-----------------------------------------------------
static time_t auth_ban_until = 0; // the ban of the account of the last mmo_auth (the reply's "prohibited until")

// pre: the account's row, read by login_ask_row; NULL = read it here
int mmo_auth(struct mmo_account* account, int fd, const struct login_row* pre)
{
	struct login_row r;
	time_t ban_until_time;
	char t_uid[256];
	char user_password[256];
	long connect_until;
	int state;

	char ip[16];
	uint32 ipl = session[fd]->client_addr;
	uint8* sin_addr = (uint8*)&ipl;
	sprintf(ip, "%d.%d.%d.%d", sin_addr[3], sin_addr[2], sin_addr[1], sin_addr[0]);
	auth_ban_until = 0;

	// DNS Blacklist check
	if(login_config.use_dnsbl)
	{
		char r_ip[16];
		char ip_dnsbl[256];
		char *dnsbl_serv;
		char servs[sizeof(login_config.dnsbl_servs)]; // strtok cuts the list: with the config itself only the first login was checked against all servers
		bool matched = false;

		sprintf(r_ip, "%d.%d.%d.%d", sin_addr[0], sin_addr[1], sin_addr[2], sin_addr[3]);

		safestrncpy(servs, login_config.dnsbl_servs, sizeof(servs));
		for (dnsbl_serv = strtok(servs,","); dnsbl_serv != NULL; dnsbl_serv = strtok(NULL,","))
		{
			if (!matched) {
				snprintf(ip_dnsbl, sizeof(ip_dnsbl), "%s.%s", r_ip, dnsbl_serv);
				if(host2ip(ip_dnsbl))
					matched = true;
			}
		}

		if (matched) {
			ShowInfo("DNSBL: (%s) Blacklisted. User Kicked.\n", r_ip);
			return 3;
		}
	}

	// Account creation with _M/_F
	if (login_config.new_account_flag)
	{
		int len = strlen(account->userid) - 2;
		if (account->passwdenc == 0 && account->userid[len] == '_' &&
		   (account->userid[len+1] == 'F' || account->userid[len+1] == 'M' ||
			account->userid[len+1] == 'f' || account->userid[len+1] == 'm') &&
			len >= 4 && strlen(account->passwd) >= 4)
		{
			int result;
			account->userid[len] = '\0'; //Terminating the name.
			if ((result = mmo_auth_new(account, account->userid[len+1])))
				return result; //Failed to make account. [Skotlex].
		}
	}

	jstrescapecpy(t_uid,account->userid);

	{ int archive_tried = 0, auto_created = 0;
	if (pre != NULL && pre->state != LR_NONE) {
		r = *pre;
		goto have_row;
	}
	// A name that is not there (it may have come since pre was read), an archived or a new account: rare, all of it is done
	// in one go here.
retry_lookup:
	login_row_read(&mysql_handle, t_uid, &r);
have_row:
	if (r.state == LR_FAILED) {
		ShowSQL("DB error - %s\n", r.err);
		ShowError("mmo_auth DB result error ! \n");
		return 3; // refused; 0 (no such account) counted as a failed password
	}
	if (r.state == LR_NONE) {
		int res;
		if (!archive_tried) { // [archive] an archived account: the right password brings it back
			archive_tried = 1;
			res = archive_try_restore(fd, account, t_uid);
			if (res > 0)
				goto retry_lookup;
			if (res < 0) {
				ShowInfo("Invalid password (archived account: %s, ip: %s)" RETCODE, account->userid, ip);
				return 1; // 1 = Incorrect Password
			}
		}
		// [autoreg] an unknown name creates a male account (S. 2026-12-09: new players typed their name without
		// _M/_F, got "Unregistered ID" again and again and left). Same rules as _M/_F: name and password of 4+.
		if (login_config.new_account_flag && !auto_created && account->passwdenc == 0 &&
		    strlen(account->userid) >= 4 && strlen(account->passwd) >= 4) {
			int result = mmo_auth_new(account, 'M');
			if (result)
				return result; // 3 = the registration limit; 1 = refused (an archived name, a DB error)
			auto_created = 1;
			ShowInfo("New account '%s' created by its first login (no _M/_F: male), ip: %s\n", account->userid, ip);
			goto retry_lookup;
		}
		//there's no id.
		ShowNotice("auth failed: no such account %s\n", account->userid);
		return 0;
	}
	}

	account->account_id = r.account_id;
	memcpy(account->lastlogin, r.lastlogin, sizeof(account->lastlogin));
	account->sex = r.sex == 'S' ? 2 : r.sex == 'M' ? 1 : 0;
	connect_until = r.connect_until;
	auth_ban_until = ban_until_time = r.ban_until;
	state = r.status;
	account->level = r.level;
	if (account->level > 99) account->level = 99;

	//Client Version check
	if(login_config.check_client_version && account->version != 0 &&
		account->version != login_config.client_version_to_connect)
		return 5;

	switch (state) {
	case -3: //id is banned
	case -2: //dynamic ban
		return state;
	}

	if (login_config.use_md5_passwds)
		MD5_String(account->passwd, user_password);
	else
		memcpy(user_password, account->passwd, NAME_LENGTH);

	if (!check_password(session[fd]->session_data, account->passwdenc, user_password, r.pass))
	{
		// [authguard] the account's real password is never logged (S. 2026-11-21: it was, in plain text)
		// nor the one typed: it is mostly the real one with a typo, or the player's password from another place
		ShowInfo("Invalid password (account: %s, ip: %s)" RETCODE, account->userid, ip);
		return 1; // 1 = Incorrect Password
	}

	playlimit_block_shown = playlimit_blocked_until(account->account_id);
	if (playlimit_block_shown != 0) { // [playlimit] kicked again and again for the day's limit
		ShowInfo("[PLAYLIMIT] login refused for '%s' (aid %d) until %ld (kicked too often for the play limit)\n",
			account->userid, account->account_id, (long)playlimit_block_shown);
		return 6;
	}

	if (ban_until_time != 0) { // if account is banned
		if (ban_until_time > time(NULL)) // always banned
			return 6; // 6 = Your are Prohibited to log in until %s

		sprintf(tmpsql, "UPDATE `%s` SET `ban_until`='0' %s WHERE `%s`= '%d'",
			login_db, state==7?",state='0'":"",
			login_db_account_id, account->account_id);
		if (mysql_query(&mysql_handle, tmpsql)) {
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
		}
		if (state == 7)
			state = 0; // the ban is over: this login goes on (it was refused once more)
	}

	if (state)
	switch(state) { // packet 0x006a value + 1
	case 1: // 0 = Unregistered ID
	case 2: // 1 = Incorrect Password
	case 3: // 2 = This ID is expired
	case 4: // 3 = Rejected from Server
	case 5: // 4 = You have been blocked by the GM Team
	case 6: // 5 = Your Game's EXE file is not the latest version
	case 7: // 6 = Your are Prohibited to log in until %s
	case 8: // 7 = Server is jammed due to over populated
	case 9: // 8 = No more accounts may be connected from this company
	case 10: // 9 = MSI_REFUSE_BAN_BY_DBA
	case 11: // 10 = MSI_REFUSE_EMAIL_NOT_CONFIRMED
	case 12: // 11 = MSI_REFUSE_BAN_BY_GM
	case 13: // 12 = MSI_REFUSE_TEMP_BAN_FOR_DBWORK
	case 14: // 13 = MSI_REFUSE_SELF_LOCK
	case 15: // 14 = MSI_REFUSE_NOT_PERMITTED_GROUP
	case 16: // 15 = MSI_REFUSE_NOT_PERMITTED_GROUP
	case 100: // 99 = This ID has been totally erased
	case 101: // 100 = Login information remains at %s.
	case 102: // 101 = Account has been locked for a hacking investigation. Please contact the GM Team for more information
	case 103: // 102 = This account has been temporarily prohibited from login due to a bug-related investigation
	case 104: // 103 = This character is being deleted. Login is temporarily unavailable for the time being
	case 105: // 104 = Your spouse character is being deleted. Login is temporarily unavailable for the time being
		ShowInfo("Auth Error #%d\n", state);
		return state - 1;
	default:
		return 99; // 99 = ID has been totally erased
	}

	if (connect_until != 0 && connect_until < time(NULL))
		return 2; // 2 = This ID is expired

	if (login_config.online_check) {
		struct online_login_data* data = idb_get(online_db,account->account_id);
		if (data && data->char_server > -1) {
			// (B1) The account still has an online (often GHOST) session. Previously we REJECTED the
			// new login (return 3), which forced the player to keep retrying -- exactly what fed the
			// relog storm. Per policy we never refuse a login: kick the old/stuck session out of all
			// char-servers and let THIS login proceed (last-login-wins). The map/char guards
			// (set_char_online) tear down any lingering map session for the same char, so there is no
			// double session. [auth-resilience, approved by S. 2026-10-19]
			unsigned char buf[8];
			ShowNotice("User [%s] already online - kicking old session, accepting new login.\n",account->userid);
			WBUFW(buf,0) = 0x2734;
			WBUFL(buf,2) = account->account_id;
			charif_sendallwos(-1, buf, 6);
			if (data->waiting_disconnect == -1)
				data->waiting_disconnect = add_timer(gettick()+30000, waiting_disconnect_timer, account->account_id, 0);
			// fall through -> new login accepted (no "Rejected")
		}
	}

	// Session auth tokens must be unpredictable (a guessed pair lets an attacker
	// hijack the char/map handoff) - draw from the kernel CSPRNG, not rand().
	{
		uint32 sid[2];
		if (!rnd_secure_fill(sid, sizeof(sid))) { sid[0] = rnd_u32(); sid[1] = rnd_u32(); }
		account->login_id1 = (int)(sid[0] & 0x7FFFFFFF);
		account->login_id2 = (int)(sid[1] & 0x7FFFFFFF);
	}

	if (account->sex != 2 && account->account_id < START_ACCOUNT_NUM)
		ShowWarning("Account %s has account id %d! Account IDs must be over %d to work properly!\n", account->userid, account->account_id, START_ACCOUNT_NUM);

	sprintf(tmpsql, "UPDATE `%s` SET `lastlogin` = NOW(), `logincount`=`logincount` +1, `last_ip`='%s'  WHERE `%s` = '%d'",
		login_db, ip, login_db_account_id, account->account_id);
	login_write(tmpsql);
	return -1;
}

static int online_db_setoffline(DBKey key, void* data, va_list ap)
{
	struct online_login_data *p = (struct online_login_data *)data;
	int server = (int)va_arg(ap, intptr_t);
	if (server == -1) {
		p->char_server = -1;
		if (p->waiting_disconnect != -1)
		{
			delete_timer(p->waiting_disconnect, waiting_disconnect_timer);
			p->waiting_disconnect = -1;
		}
	} else if (p->char_server == server)
		p->char_server = -2; //Char server disconnected.
	return 0;
}

//--------------------------------
// Packet parsing for char-servers
//--------------------------------
int parse_fromchar(int fd)
{
	int i, id;

	uint32 ipl = session[fd]->client_addr;
	char ip[16];
	ip2str(ipl, ip);

	for(id = 0; id < MAX_SERVERS; id++)
		if (server_fd[id] == fd)
			break;
	if (id == MAX_SERVERS) { // not a char server
		set_eof(fd);
		do_close(fd);
		return 0;
	}

	if(session[fd]->eof) {
		ShowStatus("Char-server '%s' has disconnected.\n", server[id].name);
		server_fd[id] = -1;
		server_gen[id]++; // [loginread] answers on their way are not for the next one
		memset(&server[id], 0, sizeof(struct mmo_char_server));
		online_db->foreach(online_db,online_db_setoffline,id); //Set all chars from this char server to offline.
		sprintf(tmpsql, "DELETE FROM `sstatus` WHERE `index`='%d'", id);
		if (mysql_query(&mysql_handle, tmpsql)) {
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
		}
		do_close(fd);
		return 0;
	}

	while (RFIFOREST(fd) >= 2)
	{
		uint16 command = RFIFOW(fd,0);

		switch (command)
		{

		case 0x2709: // request from map-server via char-server to reload GM accounts
			if (login_config.log_login)
			{
				sprintf(tmpsql,"INSERT INTO `%s`(`time`,`ip`,`user`,`log`) VALUES (NOW(), '%u', '%s', 'GM reload request')", loginlog_db, ipl, server[id].name);
				login_write(tmpsql);
			}
			read_gm_account();
			// send GM accounts to all char-servers
			send_GM_accounts(-1);
			RFIFOSKIP(fd,2);
		break;

		case 0x2712: // request from char-server to authenticate an account
			if (RFIFOREST(fd) < 19)
				return 0;
		{
			int account_id;
			account_id = RFIFOL(fd,2); // speed up
			for(i = 0; i < AUTH_FIFO_SIZE; i++) {
				if( auth_fifo[i].account_id == account_id &&
					auth_fifo[i].login_id1  == RFIFOL(fd,6) &&
					auth_fifo[i].login_id2  == RFIFOL(fd,10) &&
					auth_fifo[i].sex        == RFIFOB(fd,14) &&
					auth_fifo[i].ip         == ntohl(RFIFOL(fd,15)) &&
					!auth_fifo[i].delflag)
				{
					auth_fifo[i].delflag = 1;
					break;
				}
			}

			acc_ask(0x2712, id, account_id, 0, !(i != AUTH_FIFO_SIZE && account_id > 0)); // [loginread]

			RFIFOSKIP(fd,19);
		}
		break;

		case 0x2714:
			if (RFIFOREST(fd) < 6)
				return 0;

			// how many users on world? (update)
			if (server[id].users != RFIFOL(fd,2))
			{
				ShowStatus("set users %s : %d\n", server[id].name, RFIFOL(fd,2));

				server[id].users = RFIFOL(fd,2);
				sprintf(tmpsql,"UPDATE `sstatus` SET `user` = '%d' WHERE `index` = '%d'", server[id].users, id);
				// query
				login_write(tmpsql);
			}
			// send some answer
			WFIFOHEAD(fd,6);
			WFIFOW(fd,0) = 0x2718;
			WFIFOSET(fd,2);

			RFIFOSKIP(fd,6);
		break;

		case 0x2716: // received an e-mail/limited time request, because a player comes back from a map-server to the char-server
			if (RFIFOREST(fd) < 6)
				return 0;
		{
			int account_id = RFIFOL(fd,2);
			RFIFOSKIP(fd,6);
			acc_ask(0x2716, id, account_id, 0, false); // [loginread]
		}
		break;

		case 0x2720: // Request to become a GM (TXT only!)
			if (RFIFOREST(fd) < 4 || RFIFOREST(fd) < RFIFOW(fd,2))
				return 0;
			//oldacc = RFIFOL(fd,4);
			ShowWarning("change GM isn't supported in this login server version.\n");
			ShowError("change GM error 0 %s\n", RFIFOP(fd, 8));

			WFIFOHEAD(fd,10);
			WFIFOW(fd,0) = 0x2721;
			WFIFOL(fd,2) = RFIFOL(fd,4); // oldacc;
			WFIFOL(fd,6) = 0; // newacc;
			WFIFOSET(fd,10);

			RFIFOSKIP(fd, RFIFOW(fd, 2));
			return 0;

		// Map server send information to change an email of an account via char-server
		case 0x2722:	// 0x2722 <account_id>.L <actual_e-mail>.40B <new_e-mail>.40B
			if (RFIFOREST(fd) < 86)
				return 0;
		{
			int acc;
			// The addresses are what the player typed after @email: terminated here and escaped for the UPDATE.
			char actual_email[40+1], new_email[40+1], esc_email[40*2+1];
			acc = RFIFOL(fd,2);
			memcpy(actual_email, RFIFOP(fd,6), 40);
			actual_email[40] = '\0';
			memcpy(new_email, RFIFOP(fd,46), 40);
			new_email[40] = '\0';
			if (e_mail_check(actual_email) == 0)
				ShowWarning("Char-server '%s': Attempt to modify an e-mail on an account (@email GM command), but actual email is invalid (account: %d, ip: %s)" RETCODE,
				server[id].name, acc, ip);
			else if (e_mail_check(new_email) == 0)
				ShowWarning("Char-server '%s': Attempt to modify an e-mail on an account (@email GM command) with a invalid new e-mail (account: %d, ip: %s)" RETCODE,
				server[id].name, acc, ip);
			else if (strcmpi(new_email, "a@a.com") == 0)
				ShowWarning("Char-server '%s': Attempt to modify an e-mail on an account (@email GM command) with a default e-mail (account: %d, ip: %s)" RETCODE,
				server[id].name, acc, ip);
			else {
				sprintf(tmpsql, "SELECT `%s`,`email` FROM `%s` WHERE `%s` = '%d'", login_db_userid, login_db, login_db_account_id, acc);
				if (mysql_query(&mysql_handle, tmpsql))
				{
					ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
					ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
				}
				sql_res = mysql_store_result(&mysql_handle);
				if (sql_res) {
					sql_row = mysql_fetch_row(sql_res);	//row fetching

					if (sql_row && strcmpi(sql_row[1], actual_email) == 0) {
						mysql_real_escape_string(&mysql_handle, esc_email, new_email, (unsigned long)strlen(new_email));
						login_seq++; // [loginread]
						sprintf(tmpsql, "UPDATE `%s` SET `email` = '%s' WHERE `%s` = '%d'", login_db, esc_email, login_db_account_id, acc);
						// query
						if (mysql_query(&mysql_handle, tmpsql)) {
							ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
							ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
						}
						ShowInfo("Char-server '%s': Modify an e-mail on an account (@email GM command) (account: %d (%s), new e-mail: %s, ip: %s)." RETCODE,
							server[id].name, acc, sql_row[0], new_email, ip);
					}
					mysql_free_result(sql_res);
				}

			}

			RFIFOSKIP(fd, 86);
		}
		break;

		case 0x2724: // Receiving an account state update request from a map-server (relayed via char-server)
			if (RFIFOREST(fd) < 10)
				return 0;
		{
			int acc, statut;
			acc = RFIFOL(fd,2);
			statut = RFIFOL(fd,6);
			sprintf(tmpsql, "SELECT `state` FROM `%s` WHERE `%s` = '%d'", login_db, login_db_account_id, acc);
			if (mysql_query(&mysql_handle, tmpsql)) {
				ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
				ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
			}
			sql_res = mysql_store_result(&mysql_handle);
			sql_row = sql_res ? mysql_fetch_row(sql_res) : NULL;
			if (sql_row && atoi(sql_row[0]) != statut && statut != 0) {
				unsigned char buf[16];
				WBUFW(buf,0) = 0x2731;
				WBUFL(buf,2) = acc;
				WBUFB(buf,6) = 0; // 0: change of statut, 1: ban
				WBUFL(buf,7) = statut; // status or final date of a banishment
				charif_sendallwos(-1, buf, 11);
			}
			if (sql_res)
				mysql_free_result(sql_res);
			login_seq++; // [loginread]
			sprintf(tmpsql,"UPDATE `%s` SET `state` = '%d' WHERE `%s` = '%d'", login_db, statut,login_db_account_id,acc);
			//query
			if(mysql_query(&mysql_handle, tmpsql)) {
				ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
				ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
			}

			RFIFOSKIP(fd,10);
		}
		break;

		case 0x2725: // Receiving of map-server via char-server a ban request
			if (RFIFOREST(fd) < 18)
				return 0;
		{
			int acc;
			struct tm *tmtime;
			time_t timestamp, tmptime;
			acc = RFIFOL(fd,2);
			sprintf(tmpsql, "SELECT `ban_until` FROM `%s` WHERE `%s` = '%d'",login_db,login_db_account_id,acc);
			if (mysql_query(&mysql_handle, tmpsql)) {
				ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
				ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
			}
			sql_res = mysql_store_result(&mysql_handle);
			sql_row = sql_res ? mysql_fetch_row(sql_res) : NULL;
			tmptime = sql_row ? atol(sql_row[0]) : 0;
			if (sql_res)
				mysql_free_result(sql_res);
			if (tmptime == 0 || tmptime < time(NULL))
				timestamp = time(NULL);
			else
				timestamp = tmptime;
			tmtime = localtime(&timestamp);
			tmtime->tm_year = tmtime->tm_year + (short)RFIFOW(fd,6);
			tmtime->tm_mon = tmtime->tm_mon + (short)RFIFOW(fd,8);
			tmtime->tm_mday = tmtime->tm_mday + (short)RFIFOW(fd,10);
			tmtime->tm_hour = tmtime->tm_hour + (short)RFIFOW(fd,12);
			tmtime->tm_min = tmtime->tm_min + (short)RFIFOW(fd,14);
			tmtime->tm_sec = tmtime->tm_sec + (short)RFIFOW(fd,16);
			timestamp = mktime(tmtime);
			if (timestamp != -1) {
				if (timestamp <= time(NULL))
					timestamp = 0;
				if (tmptime != timestamp) {
					if (timestamp != 0) {
						unsigned char buf[16];
						WBUFW(buf,0) = 0x2731;
						WBUFL(buf,2) = acc;
						WBUFB(buf,6) = 1; // 0: change of statut, 1: ban
						WBUFL(buf,7) = (unsigned int)timestamp; // status or final date of a banishment
						charif_sendallwos(-1, buf, 11);
					}
					ShowNotice("Account: %d Banned until: %ld\n", acc, timestamp);
					login_seq++; // [loginread]
					sprintf(tmpsql, "UPDATE `%s` SET `ban_until` = '%ld' WHERE `%s` = '%d'", login_db, (unsigned long)timestamp, login_db_account_id, acc);
					// query
					if (mysql_query(&mysql_handle, tmpsql)) {
						ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
						ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
					}
				}
			}

			RFIFOSKIP(fd,18);
		}
		break;

		case 0x2727: // Change of sex (sex is reversed)
			if (RFIFOREST(fd) < 6)
				return 0;
		{
			int acc,sex;
			unsigned char buf[16];
			acc = RFIFOL(fd,2);
			sprintf(tmpsql,"SELECT `sex` FROM `%s` WHERE `%s` = '%d'",login_db,login_db_account_id,acc);

			// Every exit drops the packet: one left unread is parsed again and again and blocks everything
			// this char-server sends after it.
			if(mysql_query(&mysql_handle, tmpsql)) {
				ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
				ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
				RFIFOSKIP(fd,6);
				return 0;
			}

			sql_res = mysql_store_result(&mysql_handle) ;
			sql_row = sql_res ? mysql_fetch_row(sql_res) : NULL;
			if (sql_row == NULL) {
				if (sql_res)
					mysql_free_result(sql_res);
				RFIFOSKIP(fd,6);
				return 0;
			}

			if (strcmpi(sql_row[0], "M") == 0)
				sex = 0; //Change to female
			else
				sex = 1; //Change to make
			mysql_free_result(sql_res);
			login_seq++; // [loginread]
			sprintf(tmpsql,"UPDATE `%s` SET `sex` = '%c' WHERE `%s` = '%d'", login_db, (sex?'M':'F'), login_db_account_id, acc);
			//query
			if(mysql_query(&mysql_handle, tmpsql)) {
				ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
				ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
			}
			WBUFW(buf,0) = 0x2723;
			WBUFL(buf,2) = acc;
			WBUFB(buf,6) = sex;
			charif_sendallwos(-1, buf, 7);

			RFIFOSKIP(fd,6);
		}
		break;

		case 0x2728:	// save account_reg2
			if (RFIFOREST(fd) < 4 || RFIFOREST(fd) < RFIFOW(fd,2))
				return 0;
			if (RFIFOL(fd,4) > 0) {
				int acc,p,j,ok;
				char str[32];
				char temp_str[64]; //Needs twice as much space as the original string.
				char temp_str2[512];
				char value[256];
				unsigned char *buf;
				acc = RFIFOL(fd,4);
				buf = (unsigned char*)aCalloc(RFIFOW(fd,2)+1, sizeof(unsigned char));
				// The old list goes and the new one comes in one transaction: a DB error in between left the account without its variables.
				ok = !mysql_query(&mysql_handle, "START TRANSACTION");
				if (ok) {
					sprintf(tmpsql,"DELETE FROM `%s` WHERE `type`='1' AND `account_id`='%d';",reg_db,acc);
					ok = !mysql_query(&mysql_handle, tmpsql);
				}
				for (j = 0, p = 13; ok && j < ACCOUNT_REG2_NUM && regparse_next((const char*)RFIFOP(fd,0), RFIFOW(fd,2), &p,
					str, sizeof(str), value, sizeof(value)); j++) {
					sprintf(tmpsql,"INSERT INTO `%s` (`type`, `account_id`, `str`, `value`) VALUES ( 1 , '%d' , '%s' , '%s');",  reg_db, acc, jstrescapecpy(temp_str,str), jstrescapecpy(temp_str2,value));
					ok = !mysql_query(&mysql_handle, tmpsql);
					if (!ok && mysql_errno(&mysql_handle) == 1062) { // the name is taken by a variable of another type: only this one is left out
						ShowWarning("The ## variable '%s' of account %d is not saved: %s\n", str, acc, mysql_error(&mysql_handle));
						ok = 1;
					}
				}
				if (ok)
					ok = !mysql_query(&mysql_handle, "COMMIT");
				if (!ok) {
					ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
					ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
					ShowError("The ## variables of account %d were not saved, the stored ones stay.\n", acc);
					mysql_query(&mysql_handle, "ROLLBACK");
				}
				accreg_seq[acc & 255]++; // [loginread]

				// Send to char
				memcpy(WBUFP(buf,0),RFIFOP(fd,0),RFIFOW(fd,2));
				WBUFW(buf,0)=0x2729;
				charif_sendallwos(fd,buf,WBUFW(buf,2));
				if (buf) aFree(buf);
			}
			RFIFOSKIP(fd,RFIFOW(fd,2));
		break;

		case 0x272a:	// Receiving of map-server via char-server an unban request
			if (RFIFOREST(fd) < 6)
				return 0;
		{
			int acc;
			acc = RFIFOL(fd,2);
			sprintf(tmpsql,"SELECT `ban_until` FROM `%s` WHERE `%s` = '%d'",login_db,login_db_account_id,acc);
			if(mysql_query(&mysql_handle, tmpsql)) {
				ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
				ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
			}
			sql_res = mysql_store_result(&mysql_handle) ;
			if (sql_res && mysql_num_rows(sql_res) > 0) { //Found a match
				login_seq++; // [loginread]
				sprintf(tmpsql,"UPDATE `%s` SET `ban_until` = '0' WHERE `%s` = '%d'", login_db,login_db_account_id,acc);
				//query
				if(mysql_query(&mysql_handle, tmpsql)) {
					ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
					ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
				}
			}
			if (sql_res) mysql_free_result(sql_res);

			RFIFOSKIP(fd,6);
			return 0;
		}

		case 0x272b:    // Set account_id to online [Wizputer]
			if (RFIFOREST(fd) < 6)
				return 0;
			add_online_user(id, RFIFOL(fd,2));
			RFIFOSKIP(fd,6);
		break;

		case 0x272c:   // Set account_id to offline [Wizputer]
			if (RFIFOREST(fd) < 6)
				return 0;
			remove_online_user(RFIFOL(fd,2));
			RFIFOSKIP(fd,6);
		break;

		case 0x272d:	// Receive list of all online accounts. [Skotlex]
			if (RFIFOREST(fd) < 4 || RFIFOREST(fd) < RFIFOW(fd,2))
				return 0;
			if (login_config.online_check) {
				struct online_login_data *p;
				int aid, users;
				users = RFIFOL(fd,4);
				if (users & 0x40000000) // more of the same list
					users &= ~0x40000000;
				else
					online_db->foreach(online_db,online_db_setoffline,id); //Set all chars from this char-server offline first
				users = min(users, (RFIFOW(fd,2) - 8) / 4);
				for (i = 0; i < users; i++) {
					aid = RFIFOL(fd,8+i*4); // (from 6 on it read halves of two accounts)
					p = idb_ensure(online_db, aid, create_online_user);
					p->char_server = id;
					if (p->waiting_disconnect != -1)
					{
						delete_timer(p->waiting_disconnect, waiting_disconnect_timer);
						p->waiting_disconnect = -1;
					}
				}
			}
			RFIFOSKIP(fd,RFIFOW(fd,2));

		break;
		case 0x272e: //Request account_reg2 for a character.
			if (RFIFOREST(fd) < 10)
				return 0;
		{
			int account_id = RFIFOL(fd, 2);
			int char_id = RFIFOL(fd, 6);
			RFIFOSKIP(fd,10);
			acc_ask(0x272e, id, account_id, char_id, false); // [loginread]
		}
		break;

		case 0x2736: // WAN IP update from char-server
			if (RFIFOREST(fd) < 6)
				return 0;
			server[id].ip = ntohl(RFIFOL(fd,2));
			ShowInfo("Updated IP of Server #%d to %d.%d.%d.%d.\n",id, CONVIP(server[id].ip));
			RFIFOSKIP(fd,6);
		break;

		case 0x2738: // [playlimit] <aid>.L <seconds>.L: refuse the account for a while (in memory)
			if (RFIFOREST(fd) < 10)
				return 0;
		{
			int aid = RFIFOL(fd,2), secs = RFIFOL(fd,6);
			RFIFOSKIP(fd,10);
			if (playlimit_block_db == NULL)
				playlimit_block_db = db_alloc(__FILE__, __LINE__, DB_INT, DB_OPT_BASE, sizeof(int));
			if (aid > 0 && secs > 0) {
				idb_put(playlimit_block_db, aid, (void*)(intptr_t)(time(NULL) + secs));
				ShowInfo("[PLAYLIMIT] account %d: logins refused for %d min (kicked too often for the play limit)\n", aid, secs / 60);
			}
		}
		break;

		case 0x2737: //Request to set all offline.
			ShowInfo("Setting accounts from char-server %d offline.\n", id);
			online_db->foreach(online_db,online_db_setoffline,id);
			RFIFOSKIP(fd,2);
		break;

		default:
			ShowError("parse_fromchar: Unknown packet 0x%x from a char-server! Disconnecting!\n", RFIFOW(fd,0));
			attacklog_packet(fd, "char-server", "unknown_packet: 0x%04x from a char-server, disconnected", RFIFOW(fd,0)); // [attack]
			set_eof(fd);
			return 0;
		} // switch
	} // while

	RFIFOFLUSH(fd); // one byte of the next packet can be here already: it stays (skipped, it put the stream out of step)
	return 0;
}

//--------------------------------------------
// Test to know if an IP come from LAN or WAN.
//--------------------------------------------
int lan_subnetcheck(uint32 ip)
{
	int i;

	for(i = 0; i < subnet_count; i++) {
		if(subnet[i].subnet == (ip & subnet[i].mask)) {
			return subnet[i].char_ip;
		}
	}

	return 0;
}

int login_ip_ban_check(uint32 ip)
{
	if (!ipban_banned(ip)) // [dbasync] the list in memory (ipban_worker keeps it current)
		return 0;

	// ip ban ok.
	ShowInfo("Packet from banned ip : %d.%d.%d.%d\n" RETCODE, CONVIP(ip));

	if (login_config.log_login)
	{
		sprintf(tmpsql,"INSERT INTO `%s`(`time`,`ip`,`user`,`rcode`,`log`) VALUES (NOW(), '%u', 'unknown','-3', 'ip banned')", loginlog_db, ip);
		login_write(tmpsql);
	}
	return 1;
}

//----------------------------------------------------------------------------------------
// Default packet parsing (normal players or administation/char-server connection requests)
//----------------------------------------------------------------------------------------
static char char_server_ip_allow[256] = ""; // [s2s] more char-server addresses (login_athena.conf), besides this host

int parse_login(int fd)
{
	char t_uid[100];
	struct mmo_account account;
	struct login_row row; // [loginread]
	int result, i;
	bool guarded = false; // [authguard]
	char guard_uid[NAME_LENGTH];
	uint32 ipl = session[fd]->client_addr;
	char ip[16];

	ip2str(ipl, ip);

	if (session[fd]->eof) {
		do_close(fd);
		return 0;
	}

	while (RFIFOREST(fd) >= 2)
	{
		uint16 command = RFIFOW(fd,0);

		switch(command)
		{
		case 0x0200:		// New alive packet: structure: 0x200 <account.userid>.24B. used to verify if client is always alive.
			if (RFIFOREST(fd) < 26)
				return 0;
			RFIFOSKIP(fd,26);
		break;

		case 0x0204:		// New alive packet: structure: 0x204 <encrypted.account.userid>.16B. (new ragexe from 22 june 2004)
			if (RFIFOREST(fd) < 18)
				return 0;
			RFIFOSKIP(fd,18);
		break;

		case 0x0064:		// request client login
		case 0x01dd:		// request client login (encryption mode)
		case 0x0277:		// New login packet (kRO 2006-04-24aSakexe langtype 0)
		case 0x02b0:		// New login packet (kRO 2007-05-14aSakexe langtype 0)
		{
			int packet_len = RFIFOREST(fd);

			//Perform ip-ban check
			if (login_config.ipban && login_ip_ban_check(ipl))
			{
				WFIFOHEAD(fd,23);
				memset(WFIFOP(fd,0), 0, 23);
				WFIFOW(fd,0) = 0x6a;
				WFIFOB(fd,2) = 3; // 3 = Rejected from Server
				WFIFOSET(fd,23);
				RFIFOSKIP(fd,packet_len);
				set_eof(fd);
				break;
			}

			if( (command == 0x0064 && packet_len < 55)
			||  (command == 0x01dd && packet_len < 47)
			||  (command == 0x0277 && packet_len < 84)
			||  (command == 0x02b0 && packet_len < 85) )
				return 0;

			// S 0064 <version>.l <account name>.24B <password>.24B <version2>.B
			// S 01dd <version>.l <account name>.24B <md5 binary>.16B <version2>.B
			// S 0277 <version>.l <account name>.24B <password>.24B <junk?>.29B <version2>.B
			// S 02b0 <version>.l <account name>.24B <password>.24B <junk?>.30B <version2>.B

			memset(&account, 0, sizeof(account));
			account.version = RFIFOL(fd,2);
			if (!account.version) account.version = 1; //Force some version...
			memcpy(account.userid,RFIFOP(fd,6),NAME_LENGTH); account.userid[23] = '\0';
			memcpy(account.passwd,RFIFOP(fd,30),NAME_LENGTH); account.passwd[23] = '\0';
			account.passwdenc = (command != 0x01dd) ? 0 : PASSWORDENC;
			jstrescapecpy(t_uid, account.userid);

			{	// [authguard] a locked account is refused before its password is even looked at (not for "<name>_M/_F" registrations)
				size_t ul = strlen(account.userid);
				guarded = !(login_config.new_account_flag && ul > 2 && account.userid[ul - 2] == '_'
					&& strchr("MFmf", account.userid[ul - 1]) != NULL);
				safestrncpy(guard_uid, account.userid, sizeof(guard_uid));
			}
			// [loginread] the account is read by a thread: the packet stays here and is parsed again when the row has come
			if (guarded && !login_ask_row(fd, account.userid, t_uid, &row))
				return 0;
			if (guarded && authguard_refuse(fd, guard_uid, ipl, row.last_ip)) {
				RFIFOSKIP(fd,packet_len);
				break;
			}

			result = mmo_auth(&account, fd, guarded ? &row : NULL);
			if (guarded)
				authguard_result(guard_uid, ipl, result);
			if (result == -1) { // auth success
				if (login_config.min_level_to_connect > account.level) {
					WFIFOHEAD(fd,3);
					WFIFOW(fd,0) = 0x81;
					WFIFOB(fd,2) = 1; // 01 = Server closed
					WFIFOSET(fd,3);
				} else {
					if (login_config.log_login) {
						sprintf(tmpsql,"INSERT INTO `%s`(`time`,`ip`,`user`,`rcode`,`log`) VALUES (NOW(), '%u', '%s','100', 'login ok')", loginlog_db, ipl, t_uid);
						login_write(tmpsql);
					}
					if (account.level)
						ShowStatus("Connection of the GM (level:%d) account '%s' accepted.\n", account.level, account.userid);
					else
						ShowStatus("Connection of the account '%s' accepted.\n", account.userid);

					server_num = 0;
					WFIFOHEAD(fd,47+32*MAX_SERVERS);
					for(i = 0; i < MAX_SERVERS; i++) {
						if (server_fd[i] >= 0) {
							// Advanced subnet check [LuzZza]
							uint32 subnet_char_ip = lan_subnetcheck(ipl);
							WFIFOL(fd,47+server_num*32) = htonl((subnet_char_ip) ? subnet_char_ip : server[i].ip);
							WFIFOW(fd,47+server_num*32+4) = ntows(htons(server[i].port)); // [!] LE byte order here [!]
							memcpy(WFIFOP(fd,47+server_num*32+6), server[i].name, 20);
							WFIFOW(fd,47+server_num*32+26) = server[i].users;
							WFIFOW(fd,47+server_num*32+28) = server[i].maintenance;
							WFIFOW(fd,47+server_num*32+30) = server[i].new_;
							server_num++;
						}
					}
					if (server_num > 0) { // if at least 1 char-server
						WFIFOW(fd,0) = 0x69;
						WFIFOW(fd,2) = 47+32*server_num;
						WFIFOL(fd,4) = account.login_id1;
						WFIFOL(fd,8) = account.account_id;
						WFIFOL(fd,12) = account.login_id2;
						WFIFOL(fd,16) = 0; // in old version, that was for ip (not more used)
						memset(WFIFOP(fd,20), 0, 26); // lastlogin.24B and 2 more, not used
						WFIFOB(fd,46) = account.sex;
						WFIFOSET(fd,47+32*server_num);
						if (auth_fifo_pos >= AUTH_FIFO_SIZE)
							auth_fifo_pos = 0;
						auth_fifo[auth_fifo_pos].account_id = account.account_id;
						auth_fifo[auth_fifo_pos].login_id1 = account.login_id1;
						auth_fifo[auth_fifo_pos].login_id2 = account.login_id2;
						auth_fifo[auth_fifo_pos].sex = account.sex;
						auth_fifo[auth_fifo_pos].delflag = 0;
						auth_fifo[auth_fifo_pos].ip = session[fd]->client_addr;
						auth_fifo_pos++;
					} else { // if no char-server, don't send void list of servers, just disconnect the player with proper message
						WFIFOW(fd,0) = 0x81;
						WFIFOB(fd,2) = 1; // 01 = Server closed
						WFIFOSET(fd,3);
					}
				}
			} else { // auth failed
				if (login_config.log_login)
				{
					const char* error;
					switch ((result + 1)) {
					case  -2: error = "Account banned."; break; //-3 = Account Banned
					case  -1: error = "dynamic ban (ip and account)."; break; //-2 = Dynamic Ban
					case   1: error = "Unregistered ID."; break; // 0 = Unregistered ID
					case   2: error = "Incorrect Password."; break; // 1 = Incorrect Password
					case   3: error = "Account Expired."; break; // 2 = This ID is expired
					case   4: error = "Rejected from server."; break; // 3 = Rejected from Server
					case   5: error = "Blocked by GM."; break; // 4 = You have been blocked by the GM Team
					case   6: error = "Not latest game EXE."; break; // 5 = Your Game's EXE file is not the latest version
					case   7: error = "Banned."; break; // 6 = Your are Prohibited to log in until %s
					case   8: error = "Server Over-population."; break; // 7 = Server is jammed due to over populated
					case   9: error = "Account limit from company"; break; // 8 = No more accounts may be connected from this company
					case  10: error = "Ban by DBA"; break; // 9 = MSI_REFUSE_BAN_BY_DBA
					case  11: error = "Email not confirmed"; break; // 10 = MSI_REFUSE_EMAIL_NOT_CONFIRMED
					case  12: error = "Ban by GM"; break; // 11 = MSI_REFUSE_BAN_BY_GM
					case  13: error = "Working in DB"; break; // 12 = MSI_REFUSE_TEMP_BAN_FOR_DBWORK
					case  14: error = "Self Lock"; break; // 13 = MSI_REFUSE_SELF_LOCK
					case  15: error = "Not Permitted Group"; break; // 14 = MSI_REFUSE_NOT_PERMITTED_GROUP
					case  16: error = "Not Permitted Group"; break; // 15 = MSI_REFUSE_NOT_PERMITTED_GROUP
					case 100: error = "Account gone."; break; // 99 = This ID has been totally erased
					case 101: error = "Login info remains."; break; // 100 = Login information remains at %s
					case 102: error = "Hacking investigation."; break; // 101 = Account has been locked for a hacking investigation. Please contact the GM Team for more information
					case 103: error = "Bug investigation."; break; // 102 = This account has been temporarily prohibited from login due to a bug-related investigation
					case 104: error = "Deleting char."; break; // 103 = This character is being deleted. Login is temporarily unavailable for the time being
					case 105: error = "Deleting spouse char."; break; // 104 = This character is being deleted. Login is temporarily unavailable for the time being
					default : error = "Unknown Error."; break;
					}

					sprintf(tmpsql, "INSERT INTO `%s`(`time`,`ip`,`user`,`rcode`,`log`) VALUES (NOW(), '%u', '%s', '%d','login failed : %s')", loginlog_db, ipl, t_uid, result, error);

					login_write(tmpsql);
				}

				if ((result == 1 || result == 0) && login_config.dynamic_pass_failure_ban && login_config.log_login) {	// failed password (or [authguard] an unknown name)
					// [dbasync] counted in memory: loginlog is written by the writer thread, a read-back would miss
					// the latest failures (and block the loop on the DB)
					if (passfail_count(ipl) >= login_config.dynamic_pass_failure_ban_limit) {
						uint8* p = (uint8*)&ipl;
						// Ban this one address, not its /24: behind a shared NAT the whole subnet is other players (S.).
						ipban_add_local(ipl, 0xFFFFFFFF, time(NULL) + 60 * login_config.dynamic_pass_failure_ban_duration);
						passfail_forget(ipl);
						sprintf(tmpsql,"INSERT INTO `ipbanlist`(`list`,`btime`,`rtime`,`reason`) VALUES ('%d.%d.%d.%d', NOW() , NOW() +  INTERVAL %d MINUTE ,'Password error ban: %s')", (uint8)p[3], (uint8)p[2], (uint8)p[1], (uint8)p[0], login_config.dynamic_pass_failure_ban_duration, t_uid);
						login_write(tmpsql);
					}
				}
				else if (result == -2){	//dynamic banned - add ip to ban list.
					uint8* p = (uint8*)&ipl;
					ipban_add_local(ipl, 0xFFFFFFFF, time(NULL) + 31 * 86400); // [dbasync] in force before the row is written
					sprintf(tmpsql,"INSERT INTO `ipbanlist`(`list`,`btime`,`rtime`,`reason`) VALUES ('%d.%d.%d.%d', NOW() , NOW() +  INTERVAL 1 MONTH ,'Dynamic banned user id : %s')", (uint8)p[3], (uint8)p[2], (uint8)p[1], (uint8)p[0], t_uid);
					login_write(tmpsql);
					result = -3;
				}else if(result == 6){ //not lastet version ..
					//result = 5;
				}

				//cannot connect login failed
				WFIFOHEAD(fd,23);
				memset(WFIFOP(fd,0), '\0', 23);
				WFIFOW(fd,0) = 0x6a;
				// [authguard] an unknown name gets "incorrect password": guessing cannot tell which names exist
				WFIFOB(fd,2) = (uint8)(result == 0 && login_config.hide_unknown_account ? 1 : result);
				if (result == 6) { // 6 = Your are Prohibited to log in until %s
					char tmpstr[20];
					time_t ban_until_time = auth_ban_until;
					if (playlimit_block_shown > ban_until_time) // [playlimit] the in-memory refusal
						ban_until_time = playlimit_block_shown;
					playlimit_block_shown = 0;
					strftime(tmpstr, 20, login_config.date_format, localtime(&ban_until_time)); tmpstr[19] = '\0';
					strncpy(WFIFOP(fd,3), tmpstr, 20); // ban timestamp goes here
				}
				WFIFOSET(fd,23);
			}

			RFIFOSKIP(fd,packet_len);
		}
		break;

		case 0x01db:	// Sending request of the coding key
		{
			struct login_session_data* ld;
			if (session[fd]->session_data) {
				ShowWarning("login: abnormal request of MD5 key (already opened session).\n");
				set_eof(fd);
				return 0;
			}

			ld = (struct login_session_data*)aCalloc(1, sizeof(struct login_session_data));
			session[fd]->session_data = ld;

			// Creation of the coding key
			memset(ld->md5key, '\0', sizeof(ld->md5key));
			ld->md5keylen = (uint16)(12 + rnd() % 4); // length 12-15 (not secret)
			rnd_secure_fill(ld->md5key, ld->md5keylen); // the challenge key must be unpredictable
			for(i = 0; i < ld->md5keylen; i++)
				ld->md5key[i] = (char)(1 + ((unsigned char)ld->md5key[i] % 255)); // [1,255], no NUL byte

			WFIFOHEAD(fd,4 + ld->md5keylen);
			WFIFOW(fd,0) = 0x01dc;
			WFIFOW(fd,2) = 4 + ld->md5keylen;
			memcpy(WFIFOP(fd,4), ld->md5key, ld->md5keylen);
			WFIFOSET(fd,WFIFOW(fd,2));

			RFIFOSKIP(fd,2);
		}
		break;

		case 0x2710:	// Connection request of a char-server
			if (RFIFOREST(fd) < 86)
				return 0;
		{
			char* server_name;
			uint32 server_ip;
			uint16 server_port;

			memset(&account, 0, sizeof(account));
			memcpy(account.userid,RFIFOP(fd,2),NAME_LENGTH); account.userid[23] = '\0';
			memcpy(account.passwd,RFIFOP(fd,26),NAME_LENGTH); account.passwd[23] = '\0';
			account.passwdenc = 0;
			server_name = (char*)RFIFOP(fd,60); server_name[20] = '\0';
			server_ip = ntohl(RFIFOL(fd,54));
			server_port = ntohs(RFIFOW(fd,58));
			ShowInfo("Connection request of the char-server '%s' @ %d.%d.%d.%d:%d (ip: %s)\n",
				server_name, CONVIP(server_ip), server_port, ip);
			jstrescapecpy(t_uid, server_name);
			if (login_config.log_login)
			{
				char t_login[50];
				jstrescapecpy(t_login,account.userid);
				sprintf(tmpsql,"INSERT INTO `%s`(`time`,`ip`,`user`,`rcode`,`log`) VALUES (NOW(), '%u', '%s@%s','100', 'charserver - %s@%u.%u.%u.%u:%d')",
					loginlog_db, ipl, t_login, t_uid, t_uid, CONVIP(server_ip), server_port);

				login_write(tmpsql);
			}

			// [s2s] A char-server gets every account's auth and can send players to any address: only from this
			// host or char_server_ip_allow (a remote one took the free slot while the char-server restarted), and
			// a refused try ends the connection (no more password guesses on it).
			if (!socket_s2s_ip_allowed(ipl, char_server_ip_allow)) {
				ShowWarning("parse_login: char-server login refused from %s (address not allowed)\n", ip);
				attacklog(ipl, "-", "s2s_login_refused: char-server login (0x2710) from an address not allowed"); // [attack]
				result = 0;
			} else
				result = mmo_auth(&account, fd, NULL);
			if (result == -1 && account.sex == 2 && account.account_id < MAX_SERVERS && server_fd[account.account_id] == -1) {
				ShowStatus("Connection of the char-server '%s' accepted.\n", server_name);
				memset(&server[account.account_id], 0, sizeof(struct mmo_char_server));
				server[account.account_id].ip = ntohl(RFIFOL(fd,54));
				server[account.account_id].port = ntohs(RFIFOW(fd,58));
				memcpy(server[account.account_id].name, server_name, 20);
				server[account.account_id].users = 0;
				server[account.account_id].maintenance = RFIFOW(fd,82);
				server[account.account_id].new_ = RFIFOW(fd,84);
				server_fd[account.account_id] = fd;
				sprintf(tmpsql,"DELETE FROM `sstatus` WHERE `index`='%d'", account.account_id);
				//query
				if(mysql_query(&mysql_handle, tmpsql)) {
					ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
					ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
				}

				sprintf(tmpsql,"INSERT INTO `sstatus`(`index`,`name`,`user`) VALUES ( '%d', '%s', '%d')",
					account.account_id, t_uid,0);
				//query
				if(mysql_query(&mysql_handle, tmpsql)) {
					ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
					ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmpsql);
				}
				WFIFOHEAD(fd,3);
				WFIFOW(fd,0) = 0x2711;
				WFIFOB(fd,2) = 0;
				WFIFOSET(fd,3);
				session[fd]->func_parse = parse_fromchar;
				realloc_fifo(fd, FIFOSIZE_SERVERLINK, FIFOSIZE_SERVERLINK);

				send_GM_accounts(fd); // send GM account to char-server
			} else {
				WFIFOHEAD(fd,3);
				WFIFOW(fd,0) = 0x2711;
				WFIFOB(fd,2) = 3;
				WFIFOSET(fd,3);
				set_eof(fd);
			}

			RFIFOSKIP(fd,86);
			return 0;
		}

		case 0x7530:	// Server version information request
		{
			ShowInfo ("Athena version check...\n");
			WFIFOHEAD(fd,10);
			WFIFOW(fd,0) = 0x7531;
			WFIFOB(fd,2) = ATHENA_MAJOR_VERSION;
			WFIFOB(fd,3) = ATHENA_MINOR_VERSION;
			WFIFOB(fd,4) = ATHENA_REVISION;
			WFIFOB(fd,5) = ATHENA_RELEASE_FLAG;
			WFIFOB(fd,6) = ATHENA_OFFICIAL_FLAG;
			WFIFOB(fd,7) = ATHENA_SERVER_LOGIN;
			WFIFOW(fd,8) = ATHENA_MOD_VERSION;
			WFIFOSET(fd,10);

			RFIFOSKIP(fd,2);
		}
		break;

		case 0x7532:	// Request to end connection
			ShowStatus ("End of connection (ip: %s)" RETCODE, ip);
			set_eof(fd);
		break;

		default:
			ShowStatus ("Abnormal end of connection (ip: %s): Unknown packet 0x%x " RETCODE, ip, RFIFOW(fd,0));
			attacklog_packet(fd, "-", "unknown_packet: 0x%04x, disconnected", RFIFOW(fd,0)); // [attack]
			set_eof(fd);
			return 0;
		}
	}

	RFIFOFLUSH(fd); // one byte of the next packet can be here already: it stays (skipped, it put the stream out of step)
	return 0;
}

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

static int online_data_cleanup_sub(DBKey key, void *data, va_list ap)
{
	struct online_login_data *character= (struct online_login_data*)data;
	if (character->char_server == -2) //Unknown server.. set them offline
		remove_online_user(character->account_id);
	else if (character->char_server < 0)
		//Free data from players that have not been online for a while.
		db_remove(online_db, key);
	return 0;
}

static int online_data_cleanup(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	online_db->foreach(online_db, online_data_cleanup_sub);
	return 0;
}

//----------------------------------
// Reading Lan Support configuration
//----------------------------------
int login_lan_config_read(const char *lancfgName)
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

//-----------------------------------------------------
// clear expired ip bans
//-----------------------------------------------------
int ip_ban_flush(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	login_write("DELETE FROM `ipbanlist` WHERE `rtime` <= NOW()");
	passfail_prune(); // [dbasync] drop the failure counters older than the window

	return 0;
}

//-----------------------------------
// Reading main configuration file
//-----------------------------------
int login_config_read(const char* cfgName)
{
	char line[1024], w1[1024], w2[1024];
	FILE* fp = fopen(cfgName, "r");
	if (fp == NULL) {
		ShowError("Configuration file (%s) not found.\n", cfgName);
		return 1;
	}
	ShowInfo("Reading configuration file %s...\n", cfgName);
	while(fgets(line, sizeof(line), fp))
	{
		if (line[0] == '/' && line[1] == '/')
			continue;

		if (sscanf(line, "%[^:]: %[^\r\n]", w1, w2) < 2)
			continue;

		remove_control_chars(w1);
		remove_control_chars(w2);

		if(!strcmpi(w1,"timestamp_format")) {
			strncpy(timestamp_format, w2, 20);
		} else if(!strcmpi(w1,"stdout_with_ansisequence")) {
			stdout_with_ansisequence = config_switch(w2);
		} else if(!strcmpi(w1,"console_silent")) {
			ShowInfo("Console Silent Setting: %d\n", atoi(w2));
			msg_silent = atoi(w2);
		}
		else if (!strcmpi(w1, "bind_ip")) {
			char ip_str[16];
			login_config.login_ip = host2ip(w2);
			if (login_config.login_ip)
				ShowStatus("Login server binding IP address : %s -> %s\n", w2, ip2str(login_config.login_ip, ip_str));
		} else if(!strcmpi(w1,"login_port")) {
			login_config.login_port = (uint16)atoi(w2);
			ShowStatus("set login_port : %s\n",w2);
		}
		else if (!strcmpi(w1, "log_login"))
			login_config.log_login = config_switch(w2);

		else if (!strcmpi(w1, "ipban"))
			login_config.ipban = config_switch(w2);
		else if (!strcmpi(w1, "dynamic_pass_failure_ban"))
			login_config.dynamic_pass_failure_ban = config_switch(w2);
		else if (!strcmpi(w1, "dynamic_pass_failure_ban_interval"))
			login_config.dynamic_pass_failure_ban_interval = atoi(w2);
		else if (!strcmpi(w1, "dynamic_pass_failure_ban_limit"))
			login_config.dynamic_pass_failure_ban_limit = atoi(w2);
		else if (!strcmpi(w1, "account_fail_ban"))
			login_config.account_fail_ban = config_switch(w2);
		else if (!strcmpi(w1, "account_fail_ban_limit"))
			login_config.account_fail.limit = atoi(w2);
		else if (!strcmpi(w1, "account_fail_ban_interval"))
			login_config.account_fail.window = atoi(w2) * 60;
		else if (!strcmpi(w1, "account_fail_ban_duration"))
			login_config.account_fail.base = atoi(w2) * 60;
		else if (!strcmpi(w1, "account_fail_ban_max"))
			login_config.account_fail.max = atoi(w2) * 60;
		else if (!strcmpi(w1, "account_fail_ban_trusted_days"))
			login_config.account_fail.trusted = atoi(w2) * 86400;
		else if (!strcmpi(w1, "hide_unknown_account"))
			login_config.hide_unknown_account = config_switch(w2);
		else if (!strcmpi(w1, "dynamic_pass_failure_ban_duration"))
			login_config.dynamic_pass_failure_ban_duration = atoi(w2);

		else if (!strcmpi(w1, "new_account"))
			login_config.new_account_flag=config_switch(w2);
		else if (!strcmpi(w1, "check_client_version"))
			login_config.check_client_version=config_switch(w2);
		else if (!strcmpi(w1, "client_version_to_connect"))
			login_config.client_version_to_connect=atoi(w2);
		else if (!strcmpi(w1, "use_MD5_passwords"))
			login_config.use_md5_passwds = config_switch(w2);
		else if (!strcmpi(w1, "min_level_to_connect"))
			login_config.min_level_to_connect = atoi(w2);
		else if (!strcmpi(w1, "date_format"))
			strncpy(login_config.date_format, w2, sizeof(login_config.date_format));
		else if (!strcmpi(w1, "console"))
			login_config.console = config_switch(w2);
		else if (!strcmpi(w1, "case_sensitive"))
			login_config.case_sensitive = config_switch(w2);
		else if (!strcmpi(w1, "allowed_regs")) //account flood protection system
			allowed_regs = atoi(w2);
		else if (!strcmpi(w1, "time_allowed"))
			time_allowed = atoi(w2);
		else if (!strcmpi(w1, "online_check"))
			login_config.online_check = config_switch(w2);
		else if (!strcmpi(w1, "use_dnsbl"))
			login_config.use_dnsbl = config_switch(w2);
		else if (!strcmpi(w1, "dnsbl_servers"))
			{ strncpy(login_config.dnsbl_servs, w2, 1023); login_config.dnsbl_servs[1023] = '\0'; }
		else if (!strcmpi(w1, "ip_sync_interval"))
			login_config.ip_sync_interval = 1000*60*atoi(w2); //w2 comes in minutes.
		else if (!strcmpi(w1, "char_server_ip_allow"))
			safestrncpy(char_server_ip_allow, w2, sizeof(char_server_ip_allow));
		else if (!strcmpi(w1, "login_read_threads"))
			login_read_threads = atoi(w2);
		else if (!strcmpi(w1, "metrics_log"))
			metrics_log = atoi(w2); // [metrics] LOOPMETRIC: 0 off, 1 summaries, 2 + events
		else if (!strcmpi(w1, "import"))
			login_config_read(w2);
	}
	fclose(fp);
	ShowInfo("Finished reading %s.\n", cfgName);
	return 0;
}

void sql_config_read(const char* cfgName)
{
	char line[1024], w1[1024], w2[1024];
	FILE* fp = fopen(cfgName, "r");
	if(fp == NULL) {
		ShowError("file not found: %s\n", cfgName);
		return;
	}
	ShowInfo("reading configuration file %s...\n", cfgName);
	while(fgets(line, sizeof(line), fp))
	{
		if (line[0] == '/' && line[1] == '/')
			continue;
		if (sscanf(line, "%[^:]: %[^\r\n]", w1, w2) < 2)
			continue;

		if (!strcmpi(w1, "gm_read_method"))
			login_config.login_gm_read = (atoi(w2) == 0);
		else if (!strcmpi(w1, "login_db"))
			strcpy(login_db, w2);
		else if (!strcmpi(w1, "login_server_ip"))
			strcpy(login_server_ip, w2);
		else if (!strcmpi(w1, "login_server_port"))
			login_server_port = atoi(w2);
		else if (!strcmpi(w1, "login_server_id"))
			strcpy(login_server_id, w2);
		else if (!strcmpi(w1, "login_server_pw"))
			strcpy(login_server_pw, w2);
		else if (!strcmpi(w1, "login_server_db"))
			strcpy(login_server_db, w2);
		else if (!strcmpi(w1, "default_codepage"))
			strcpy(default_codepage, w2);
		else if (!strcmpi(w1, "login_db_account_id"))
			strcpy(login_db_account_id, w2);
		else if (!strcmpi(w1, "login_db_userid"))
			strcpy(login_db_userid, w2);
		else if (!strcmpi(w1, "login_db_user_pass"))
			strcpy(login_db_user_pass, w2);
		else if (!strcmpi(w1, "login_db_level"))
			strcpy(login_db_level, w2);
		else if (!strcmpi(w1, "loginlog_db"))
			strcpy(loginlog_db, w2);
		else if (!strcmpi(w1, "reg_db"))
			strcpy(reg_db, w2);
		else if (!strcmpi(w1, "import"))
			sql_config_read(w2);
	}
	fclose(fp);
	ShowInfo("Done reading %s.\n", cfgName);
}

void login_set_defaults()
{
	login_config.log_login = true;
	login_config.case_sensitive = true;
	login_config.min_level_to_connect = 0;
	login_config.check_client_version = false;
	login_config.client_version_to_connect = 20;
	login_config.new_account_flag = true;
	login_config.online_check = true;
	login_config.ipban = true;
	login_config.dynamic_pass_failure_ban = true;
	login_config.dynamic_pass_failure_ban_interval = 5;
	login_config.dynamic_pass_failure_ban_limit = 7;
	login_config.dynamic_pass_failure_ban_duration = 5;
	login_config.account_fail_ban = true;
	login_config.account_fail.limit = 10;
	login_config.account_fail.window = 10 * 60;
	login_config.account_fail.base = 5 * 60;
	login_config.account_fail.max = 60 * 60;
	login_config.account_fail.trusted = 30 * 86400;
	login_config.hide_unknown_account = true;
	login_config.ip_sync_interval = 0;
	login_config.use_dnsbl = false;
	strcpy(login_config.dnsbl_servs, "");
	login_config.use_md5_passwds = false;
	login_config.login_gm_read = true;
	login_config.login_ip = INADDR_ANY;
	login_config.login_port = 6900;
	login_config.console = false;
	strcpy(login_config.date_format, "%Y-%m-%d %H:%M:%S");
}

//--------------------------------------
// Function called at exit of the server
//--------------------------------------
void do_final(void)
{
	//sync account when terminating.
	//but no need when you using DBMS (mysql)
	ShowStatus("Terminating...\n");
	mmo_db_close();
	online_db->destroy(online_db, NULL);
	if (authguard_db) // [authguard] the lock entries (RELEASE_DATA frees them)
		authguard_db->destroy(authguard_db, NULL);
	authguard_db = NULL;
	if (passfail_db)
		passfail_db->destroy(passfail_db, NULL);
	passfail_db = NULL;
	if (playlimit_block_db) // [leak] prod 12.12: the only login db never destroyed
		playlimit_block_db->destroy(playlimit_block_db, NULL);
	playlimit_block_db = NULL;
	if (gm_account_db)
		aFree(gm_account_db);
}

void set_server_type(void)
{
	SERVER_TYPE = ATHENA_SERVER_LOGIN;
}

int do_init(int argc, char** argv)
{
	// initialize login server
	int i;

	login_set_defaults();
	attacklog_init("login"); // [attack] log/attack-login.log

	// read login-server configuration
	login_config_read((argc > 1) ? argv[1] : LOGIN_CONF_NAME);
	sql_config_read(SQL_CONF_NAME);
	login_lan_config_read((argc > 2) ? argv[2] : LAN_CONF_NAME);

	rnd_init(); // seed the game PRNG; auth tokens/keys use the CSPRNG (rnd_secure_fill) directly

	for(i=0;i<AUTH_FIFO_SIZE;i++)
		auth_fifo[i].delflag=1;

	for(i=0;i<MAX_SERVERS;i++)
		server_fd[i]=-1;

	// Online user database init
	online_db = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_RELEASE_DATA,sizeof(int));
	authguard_init(); // [authguard]
	add_timer_func_list(waiting_disconnect_timer, "waiting_disconnect_timer");

	// Auth init
	mmo_auth_sqldb_init();

	// Read account information.
	if(login_config.login_gm_read)
		read_gm_account();

	// set default parser as parse_login function
	set_defaultparse(parse_login);

	// ban deleter timer
	add_timer_func_list(ip_ban_flush, "ip_ban_flush");
	add_timer_interval(gettick()+10, ip_ban_flush, 0, 0, 60*1000);

	// every 10 minutes cleanup online account db.
	add_timer_func_list(online_data_cleanup, "online_data_cleanup");
	add_timer_interval(gettick() + 600*1000, online_data_cleanup, 0, 0, 600*1000);

	if (login_config.ip_sync_interval) {
		add_timer_func_list(sync_ip_addresses, "sync_ip_addresses");
		add_timer_interval(gettick() + login_config.ip_sync_interval, sync_ip_addresses, 0, 0, login_config.ip_sync_interval);
	}

	if( login_config.console )
	{
		//##TODO invoke a CONSOLE_START plugin event
	}

	new_reg_tick = gettick();

	// server port open & binding
	login_fd = make_listen_bind(login_config.login_ip, login_config.login_port);

	ShowStatus("The login-server is "CL_GREEN"ready"CL_RESET" (Server is listening on the port %u).\n\n", login_config.login_port);

	return 0;
}
