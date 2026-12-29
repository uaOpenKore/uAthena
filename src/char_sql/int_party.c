// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../common/sqlid.h"
#include "../common/cbasetypes.h"
#include "../common/db.h"
#include "../common/malloc.h"
#include "../common/strlib.h"
#include "../common/socket.h"
#include "../common/showmsg.h"

#include "char.h"
#ifndef TXT_SQL_CONVERT
#include "char_read.h"	// [cread]
#include "char_save.h"	// [csave]
#endif

#ifndef TXT_SQL_CONVERT
struct party_data {
	struct party party;
	unsigned int min_lv, max_lv;
	int family; //Is this party a family? if so, this holds the child id.
	unsigned char size; //Total size of party.
};

static struct dbt *party_db_;

int mapif_party_broken(int party_id,int flag);
int party_check_empty(struct party_data *p);
int mapif_parse_PartyLeave(int fd, int party_id, int account_id, int char_id);
int party_check_exp_share(struct party_data *p);
int mapif_party_optionchanged(int fd,struct party *p, int account_id, int flag);

//Updates party's level range and unsets even share if broken.
static int int_party_check_lv(struct party_data *p) {
	int i;
	unsigned int lv;
	p->min_lv = UINT_MAX;
	p->max_lv = 0;
	for(i=0;i<MAX_PARTY;i++){
		if(!p->party.member[i].online)
			continue;

		lv=p->party.member[i].lv;
		if (lv < p->min_lv) p->min_lv = lv;
		if (lv > p->max_lv) p->max_lv = lv;
	}

	if (p->party.exp && !party_check_exp_share(p)) {
		p->party.exp = 0;
		mapif_party_optionchanged(0, &p->party, 0, 0);
		return 0;
	}
	return 1;
}
//Calculates the state of a party. family: the child's char_id as char_family gives it, -1 = ask the DB.
static void int_party_calc_state(struct party_data *p, int family)
{
	int i;
	unsigned int lv;
	p->min_lv = UINT_MAX;
	p->max_lv = 0;
	p->party.count =
	p->size =
	p->family = 0;

	//Check party size
	for(i=0;i<MAX_PARTY;i++){
		if (!p->party.member[i].lv) continue;
		p->size++;
		if(p->party.member[i].online)
			p->party.count++;
	}
	if(p->size == 3 && family >= 0)
		p->family = family;
	else if(p->size == 3) {
		//Check Family State.
		p->family = char_family(
			p->party.member[0].char_id,
			p->party.member[1].char_id,
			p->party.member[2].char_id
		);
	}
	//max/min levels.
	for(i=0;i<MAX_PARTY;i++){
		lv=p->party.member[i].lv;
		if (!lv) continue;
		if(p->party.member[i].online &&
			//On families, the kid is not counted towards exp share rules.
			p->party.member[i].char_id != p->family)
		{
			if( lv < p->min_lv ) p->min_lv=lv;
			if( p->max_lv < lv ) p->max_lv=lv;
		}
	}

	if (p->party.exp && !party_check_exp_share(p)) {
		p->party.exp = 0; //Set off even share.
		mapif_party_optionchanged(0, &p->party, 0, 0);
	}
	return;
}
#endif //TXT_SQL_CONVERT
#ifndef TXT_SQL_CONVERT
// [csave] The changes of a party are written on the save lane (char_save.h), in order with the character saves, which
// write the same char.party_id: a select of the member's account waits for them like for its saves. The party in memory
// (party_db_) is the truth meanwhile. Only creating one stays on the main loop: it needs the id the DB gives.
struct csave_party {
	struct csave_job job;
	char name[NAME_LENGTH];
	char q[2][512];
};

static int csave_party_work(struct csql* c, struct csave_job* job)
{
	struct csave_party* j = (struct csave_party*)job;
	int i, errors = 0;
	for (i = 0; i < 2; i++)
		if (j->q[i][0] && csql_query_str(c, j->q[i], __FILE__, __LINE__))
			errors++;
	return errors;
}

static void csave_party_done(struct csave_job* job, int latest)
{
	struct csave_party* j = (struct csave_party*)job;
	if (!job->ok)
		ShowError("inter_party: a change of party %d was not saved: %s\n", job->key, job->err);
	else if (save_log && j->name[0])
		ShowInfo("Party Saved (%d - %s)\n", job->key, j->name);
	aFree(j);
}

static struct csave_party* party_write(int party_id, int account_id, int char_id, const char* name)
{
	struct csave_party* j = (struct csave_party*)aCalloc(1, sizeof(struct csave_party));
	j->job.account_id = account_id; // a character select of the account waits for it
	j->job.char_id = char_id;
	j->job.key_kind = CSAVE_KEY_PARTY;
	j->job.key = party_id;
	j->job.work = csave_party_work;
	j->job.done = csave_party_done;
	if (name)
		safestrncpy(j->name, name, sizeof(j->name));
	return j;
}
#endif
// Save party to mysql
int inter_party_tosql(struct party *p, int flag, int index)
{
	// 'party' ('party_id','name','exp','item','leader_id','leader_char')
	char t_name[NAME_LENGTH*2]; //Required for jstrescapecpy [Skotlex]
	int party_id;
	if (p == NULL || p->party_id == 0)
		return 0;
	party_id = p->party_id;

#ifdef NOISY
	ShowInfo("Save party request ("CL_BOLD"%d"CL_RESET" - %s).\n", party_id, p->name);
#endif
	jstrescapecpy(t_name, p->name);

#ifndef TXT_SQL_CONVERT
	if (flag&PS_BREAK) { //Break the party
		// we'll skip name-checking and just reset everyone with the same party id [celest]
		struct csave_party* j = party_write(party_id, 0, 0, NULL);
		snprintf(j->q[0], sizeof(j->q[0]), "UPDATE `%s` SET `party_id`='0' WHERE `party_id`='%d'", char_db, party_id);
		snprintf(j->q[1], sizeof(j->q[1]), "DELETE FROM `%s` WHERE `party_id`='%d'", party_db, party_id);
		j->job.barrier = 1; // its members' rows
		csave_submit(&j->job);
		//Remove from memory
		idb_remove(party_db_, party_id);
		cread_touch(CREAD_PARTY, party_id);
		return 1;
	}
#endif //TXT_SQL_CONVERT
	if(flag&PS_CREATE) { //Create party
#ifdef TXT_SQL_CONVERT
		//During conversion, you want to specify the id, and allow overwriting
		//(in case someone is re-running the process.
		sprintf(tmp_sql, "REPLACE INTO `%s` "
			"(`party_id`, `name`, `exp`, `item`, `leader_id`, `leader_char`) "
			"VALUES ('%d', '%s', '%d', '%d', '%d', '%d')",
			party_db, p->party_id, t_name, p->exp, p->item, p->member[index].account_id, p->member[index].char_id);
		if (mysql_query(&mysql_handle, tmp_sql)) {
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
			return 0;
		}
#endif
	}

#ifndef TXT_SQL_CONVERT
	if (flag&PS_BASIC) {
		//Update party info.
		struct csave_party* j = party_write(party_id, 0, 0, p->name);
		snprintf(j->q[0], sizeof(j->q[0]), "UPDATE `%s` SET `name`='%s', `exp`='%d', `item`='%d' WHERE `party_id`='%d'",
			party_db, t_name, p->exp, p->item, party_id);
		csave_submit(&j->job);
	}

	if (flag&PS_LEADER) {
		//Update leader
		struct csave_party* j = party_write(party_id, 0, 0, p->name);
		snprintf(j->q[0], sizeof(j->q[0]), "UPDATE `%s`  SET `leader_id`='%d', `leader_char`='%d' WHERE `party_id`='%d'",
			party_db, p->member[index].account_id, p->member[index].char_id, party_id);
		csave_submit(&j->job);
	}

	if (flag&PS_ADDMEMBER) {
		//Add one party member.
		struct csave_party* j = party_write(party_id, p->member[index].account_id, p->member[index].char_id, p->name);
		snprintf(j->q[0], sizeof(j->q[0]), "UPDATE `%s` SET `party_id`='%d' WHERE `account_id`='%d' AND `char_id`='%d'",
			char_db, party_id, p->member[index].account_id, p->member[index].char_id);
		csave_submit(&j->job);
	}

	if (flag&PS_DELMEMBER) {
		//Remove one party member.
		struct csave_party* j = party_write(party_id, p->member[index].account_id, p->member[index].char_id, p->name);
		snprintf(j->q[0], sizeof(j->q[0]), "UPDATE `%s` SET `party_id`='0' WHERE `party_id`='%d' AND `account_id`='%d' AND `char_id`='%d'",
			char_db, party_id, p->member[index].account_id, p->member[index].char_id);
		csave_submit(&j->job);
	}
#endif //TXT_SQL_CONVERT
#ifdef TXT_SQL_CONVERT
	if (save_log)
		ShowInfo("Party Saved (%d - %s)\n", party_id, p->name);
#endif
	return 1;
}
#ifndef TXT_SQL_CONVERT
// Read party from mysql
// Set by inter_party_fromsql when it returned NULL because of a DB error rather than a missing party: the
// callers must then not act as if the party did not exist (that drops the members' party_id).
static int party_load_failed = 0;

// [cread] What a read of a party gives: found 0 = there is none.
struct cread_party { struct party_data p; int found, family; };

// Read thread, or the game thread for inter_party_fromsql.
static int party_read_work(struct csql* c, int kind, int party_id, void* data)
{
	struct cread_party* r = (struct cread_party*)data;
	struct party_data* p = &r->p;
	int leader_id, leader_char, i;
	MYSQL_RES* res;
	MYSQL_ROW row;

	sprintf(c->buf, "SELECT `party_id`, `name`,`exp`,`item`, `leader_id`, `leader_char` FROM `%s` WHERE `party_id`='%d'",
		party_db, party_id); // TBR
	if ((res = CSQL_SELECT(c)) == NULL)
		return 1;
	if ((row = mysql_fetch_row(res)) == NULL) {
		mysql_free_result(res);
		return 0;
	}
	p->party.party_id = party_id;
	safestrncpy(p->party.name, row[1], NAME_LENGTH);
	p->party.exp = atoi(row[2])?1:0;
	p->party.item = atoi(row[3]);
	leader_id = atoi(row[4]);
	leader_char = atoi(row[5]);
	mysql_free_result(res);

	// Load members (a party without its members must not be cached)
	sprintf(c->buf,"SELECT `account_id`,`char_id`,`name`,`base_level`,`last_map`,`online`,`class` FROM `%s` WHERE `party_id`='%d'",
		char_db, party_id); // TBR
	if ((res = CSQL_SELECT(c)) == NULL)
		return 1;
	for (i = 0; i<MAX_PARTY && (row = mysql_fetch_row(res)); i++) {
		struct party_member *m = &p->party.member[i];
		m->account_id = atoi(row[0]);
		m->char_id = atoi(row[1]);
		m->leader = (m->account_id == leader_id && m->char_id == leader_char)?1:0;
		safestrncpy(m->name, row[2], NAME_LENGTH);
		m->lv = atoi(row[3]);
		m->map = mapindex_name2id(row[4]);
		m->online = atoi(row[5])?1:0;
		m->class_ = atoi(row[6]);
	}
	mysql_free_result(res);
	if (i == 3)
		r->family = char_family_core(c, p->party.member[0].char_id, p->party.member[1].char_id, p->party.member[2].char_id);
	r->found = 1;
	return 0;
}

static void party_read_loaded(int kind, int party_id, void* data)
{
	struct cread_party* r = (struct cread_party*)data;
	struct party_data* p;
	if (!r->found)
		return;
	if (save_log)
		ShowInfo("Party loaded (%d - %s).\n",party_id, r->p.party.name);
	//Add party to memory.
	p = (struct party_data*)aCalloc(1, sizeof(struct party_data));
	memcpy(p, &r->p, sizeof(struct party_data));
	//init state
	int_party_calc_state(p, r->family);
	idb_put(party_db_, party_id, p);
}

// While the packets that waited for a party run: the read said there is none (or failed), so it is not read again.
static int party_absent_id = 0, party_absent_failed = 0;

struct party_data *inter_party_fromsql(int party_id)
{
	struct party_data *p;
	struct cread_party* r;
#ifdef NOISY
	ShowInfo("Load party request ("CL_BOLD"%d"CL_RESET")\n", party_id);
#endif
	party_load_failed = 0;
	if (party_id <=0)
		return NULL;
	
	//Load from memory
	if ((p = idb_get(party_db_, party_id)) != NULL)
		return p;
	// [csave] Not in memory but with a write under way: it was broken just now, its rows only wait to be deleted.
	if (csave_pending_key(CSAVE_KEY_PARTY, party_id))
		return NULL;
	if (party_id == party_absent_id) {
		party_load_failed = party_absent_failed;
		return NULL;
	}

	r = (struct cread_party*)aCalloc(1, sizeof(struct cread_party));
	if (party_read_work(csql_main(), CREAD_PARTY, party_id, r))
		party_load_failed = 1;
	else
		party_read_loaded(CREAD_PARTY, party_id, r);
	aFree(r);
	return (struct party_data*)idb_get(party_db_, party_id);
}

/*==========================================
 * [cread] A packet for a party that is not in memory waits until the read thread has it (S. 2026-12-27), then runs
 * as if it came now. The packets of one party keep their order.
 *------------------------------------------*/
struct party_packet { int fd; unsigned int conn; void (*then)(void*); void* arg; unsigned char p[1]; };
static struct dbt* party_packets = NULL;	// number -> struct party_packet
static int party_packet_no = 0;
static void inter_party_run(int fd, const unsigned char* p);

static const void* party_newest(int kind, int party_id)
{
	static struct cread_party none;
	const void* p = idb_get(party_db_, party_id);
	if (p == NULL && csave_pending_key(CSAVE_KEY_PARTY, party_id))
		return &none; // broken just now
	return p;
}

static void party_packet_run(int no, int party_id, int failed)
{
	struct party_packet* w = (struct party_packet*)idb_get(party_packets, no);
	if (w == NULL)
		return;
	party_absent_id = party_id;
	party_absent_failed = failed;
	// the map-server that sent it is gone: fd 0, what is written there is never sent
	inter_party_run(w->fd <= 0 || cread_conn_alive(w->fd, w->conn) ? w->fd : 0, w->p);
	party_absent_id = 0;
	if (w->then)
		w->then(w->arg);
	idb_remove(party_packets, no); // frees it
}

static void party_read_reply(int fd, int no, int party_id, int kind, const void* data)
{	// data is not used: a packet before this one may have broken the party
	party_packet_run(no, party_id, 0);
}

static void party_read_failed(int fd, int no, int party_id, int kind, int key)
{
	party_packet_run(no, party_id, 1);
}

static void party_packet_wait(int fd, int party_id, int len, const unsigned char* p, void (*then)(void*), void* arg)
{
	struct party_packet* w = (struct party_packet*)aMalloc(sizeof(struct party_packet) + len);
	int no = ++party_packet_no;
	w->fd = fd;
	w->conn = fd > 0 ? cread_conn(fd) : 0;
	w->then = then;
	w->arg = arg;
	memcpy(w->p, p, len);
	idb_put(party_packets, no, w);
	cread_load(CREAD_PARTY, party_id, CREAD_NO_FD, no, party_id);
}

int inter_party_sql_init(void)
{
	//memory alloc
	struct cread_def d = { "party", sizeof(struct cread_party), 30, party_read_work, party_newest, party_read_reply, party_read_loaded, party_read_failed };
	party_db_ = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_RELEASE_DATA,sizeof(int));
	party_packets = db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_RELEASE_DATA,sizeof(int));
	cread_register(CREAD_PARTY, &d);

	/* Uncomment the following if you want to do a party_db cleanup (remove parties with no members) on startup.[Skotlex]
	ShowStatus("cleaning party table...\n");
	sprintf (tmp_sql,
		"DELETE FROM `%s` USING `%s` LEFT JOIN `%s` ON `%s`.leader_id =`%s`.account_id AND `%s`.leader_char = `%s`.char_id WHERE `%s`.account_id IS NULL",
		party_db, party_db, char_db, party_db, char_db, party_db, char_db, char_db);
	if (mysql_query(&mysql_handle, tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	*/
	return 0;
}

void inter_party_sql_final(void)
{
	party_db_->destroy(party_db_, NULL);
	party_packets->destroy(party_packets, NULL);
	return;
}

// Returns whether this party can keep having exp share or not.
int party_check_exp_share(struct party_data *p)
{
	return (p->party.count < 2 || p->max_lv - p->min_lv <= party_share_level);
}

// Is there any member in the party?
int party_check_empty(struct party_data *p)
{
	int i;
	if (p==NULL||p->party.party_id==0) return 1;
	for(i=0;i<MAX_PARTY && !p->party.member[i].account_id;i++);
	if (i < MAX_PARTY) return 0;
	// If there is no member, then break the party
	mapif_party_broken(p->party.party_id,0);
	inter_party_tosql(&p->party, PS_BREAK, 0);
	return 1;
}


// Check if a member is in two party, not necessary :)
int party_check_conflict(int party_id,int account_id,int char_id)
{
	return 0;
}

//-------------------------------------------------------------------
// map serverM

// p[eB
int mapif_party_created(int fd,int account_id,int char_id,struct party *p)
{
	WFIFOHEAD(fd, 39);
	WFIFOW(fd,0)=0x3820;
	WFIFOL(fd,2)=account_id;
	WFIFOL(fd,6)=char_id;
	if(p!=NULL){
		WFIFOB(fd,10)=0;
		WFIFOL(fd,11)=p->party_id;
		memcpy(WFIFOP(fd,15),p->name,NAME_LENGTH);
		ShowInfo("int_party: Party created (%d - %s)\n",p->party_id,p->name);
	}else{
		WFIFOB(fd,10)=1;
		WFIFOL(fd,11)=0;
		memset(WFIFOP(fd,15),0,NAME_LENGTH);
	}
	WFIFOSET(fd,39);

	return 0;
}

// p[eB
int mapif_party_noinfo(int fd,int party_id)
{
	WFIFOHEAD(fd,8);
	WFIFOW(fd,0)=0x3821;
	WFIFOW(fd,2)=8;
	WFIFOL(fd,4)=party_id;
	WFIFOSET(fd,8);
	ShowWarning("int_party: info not found %d\n",party_id);
	return 0;
}
// p[eB
int mapif_party_info(int fd,struct party *p)
{
	unsigned char buf[5+sizeof(struct party)];
	WBUFW(buf,0)=0x3821;
	WBUFW(buf,2)=4+sizeof(struct party);
	memcpy(buf+4,p,sizeof(struct party));

	if(fd<0)
		mapif_sendall(buf,WBUFW(buf,2));
	else
		mapif_send(fd,buf,WBUFW(buf,2));
	return 0;
}
// p[eBo
int mapif_party_memberadded(int fd, int party_id, int account_id, int char_id, int flag) {
	WFIFOHEAD(fd, 15);
	WFIFOW(fd,0) = 0x3822;
	WFIFOL(fd,2) = party_id;
	WFIFOL(fd,6) = account_id;
	WFIFOL(fd,10) = char_id;
	WFIFOB(fd,14) = flag;
	WFIFOSET(fd,15);

	return 0;
}

// p[eBXm
int mapif_party_optionchanged(int fd,struct party *p,int account_id,int flag)
{
	unsigned char buf[16];
	WBUFW(buf,0)=0x3823;
	WBUFL(buf,2)=p->party_id;
	WBUFL(buf,6)=account_id;
	WBUFW(buf,10)=p->exp;
	WBUFW(buf,12)=p->item;
	WBUFB(buf,14)=flag;
	if(flag==0)
		mapif_sendall(buf,15);
	else
		mapif_send(fd,buf,15);
	return 0;
}

// p[eBEm
int mapif_party_leaved(int party_id,int account_id, int char_id) {
	unsigned char buf[16];

	WBUFW(buf,0) = 0x3824;
	WBUFL(buf,2) = party_id;
	WBUFL(buf,6) = account_id;
	WBUFL(buf,10) = char_id;
	mapif_sendall(buf, 14);
	return 0;
}

// p[eB}bvXVm
int mapif_party_membermoved(struct party *p,int idx)
{
	unsigned char buf[20];

	WBUFW(buf,0) = 0x3825;
	WBUFL(buf,2) = p->party_id;
	WBUFL(buf,6) = p->member[idx].account_id;
	WBUFL(buf,10) = p->member[idx].char_id;
	WBUFW(buf,14) = p->member[idx].map;
	WBUFB(buf,16) = p->member[idx].online;
	WBUFW(buf,17) = p->member[idx].lv;
	mapif_sendall(buf, 19);
	return 0;
}

// p[eBUm
int mapif_party_broken(int party_id,int flag)
{
	unsigned char buf[16];
	WBUFW(buf,0)=0x3826;
	WBUFL(buf,2)=party_id;
	WBUFB(buf,6)=flag;
	mapif_sendall(buf,7);
	//printf("int_party: broken %d\n",party_id);
	return 0;
}
// p[eB
int mapif_party_message(int party_id,int account_id,char *mes,int len, int sfd)
{
	unsigned char buf[512];
	if (len < 0 || len > (int)sizeof(buf)-12)
		return 0; //reject malformed length to avoid buf[] overflow
	WBUFW(buf,0)=0x3827;
	WBUFW(buf,2)=len+12;
	WBUFL(buf,4)=party_id;
	WBUFL(buf,8)=account_id;
	memcpy(WBUFP(buf,12),mes,len);
	mapif_sendallwos(sfd, buf,len+12);
	return 0;
}

//-------------------------------------------------------------------
// map serverM


// [csave] A new party gets its id on the save lane: all new parties on the same one, so no two get the same name.
struct csave_newparty {
	struct csave_job job;
	int fd, taken;
	unsigned int conn;
	struct party_data p;
};

static int newparty_work(struct csql* c, struct csave_job* job)
{
	struct csave_newparty* j = (struct csave_newparty*)job;
	const struct party_member* m = &j->p.party.member[0];
	char t_name[NAME_LENGTH*2];
	MYSQL_RES* res;
	MYSQL_ROW row;
	int id;

	j->taken = 0;
	jstrescapecpy(t_name, j->p.party.name);
	sprintf(c->buf, "SELECT `party_id` FROM `%s` WHERE `name`='%s' LIMIT 1", party_db, t_name);
	if ((res = CSQL_SELECT(c)) == NULL)
		return 1;
	if ((row = mysql_fetch_row(res)) != NULL)
		j->taken = 1;
	mysql_free_result(res);
	if (j->taken)
		return 0;
	sprintf(c->buf, "INSERT INTO `%s` (`name`, `exp`, `item`, `leader_id`, `leader_char`) VALUES ('%s', '%d', '%d', '%d', '%d')",
		party_db, t_name, j->p.party.exp, j->p.party.item, m->account_id, m->char_id);
	if ((id = csql_insert_id(c, party_db, "party_id")) < 0)
		return 1;
	j->p.party.party_id = id;
	return 0;
}

static void newparty_done(struct csave_job* job, int latest)
{
	struct csave_newparty* j = (struct csave_newparty*)job;
	struct party_member* leader = &j->p.party.member[0];
	int alive = cread_conn_alive(j->fd, j->conn);
	if (job->ok && !j->taken && j->p.party.party_id > 0) {
		struct party_data* p = (struct party_data*)aMalloc(sizeof(struct party_data));
		memcpy(p, &j->p, sizeof(struct party_data));
		int_party_calc_state(p, -1);
		idb_put(party_db_, p->party.party_id, p);
		inter_party_tosql(&p->party, PS_ADDMEMBER, 0);
		if (alive) {
			mapif_party_created(j->fd, leader->account_id, leader->char_id, &p->party);
			mapif_party_info(j->fd, &p->party);
		}
	} else {
		if (!j->taken)
			ShowError("inter_party: party '%s' was not created: %s\n", j->p.party.name, job->ok ? "no id left" : job->err);
		if (alive)
			mapif_party_created(j->fd, leader->account_id, leader->char_id, NULL);
	}
	aFree(j);
}

// Create Party
int mapif_parse_CreateParty(int fd, char *name, int item, int item2, struct party_member *leader)
{
	struct party_data *p;
	int i;
	struct csave_newparty* j;
	char pname[NAME_LENGTH];
	// The 24-byte name comes from the client's packet and need not end in a NUL: everything below (the escaping
	// into 48-byte buffers above all) reads up to one, so cut it to 23 characters here.
	safestrncpy(pname, name, NAME_LENGTH);
	name = pname;
	// Check Authorised letters/symbols in the name of the character
	if (char_name_option == 1) { // only letters/symbols in char_name_letters are authorised
		for (i = 0; i < NAME_LENGTH && name[i]; i++)
			if (strchr(char_name_letters, name[i]) == NULL) {
				mapif_party_created(fd,leader->account_id,leader->char_id,NULL);
				return 0;
			}
	} else if (char_name_option == 2) { // letters/symbols in char_name_letters are forbidden
		for (i = 0; i < NAME_LENGTH && name[i]; i++)
			if (strchr(char_name_letters, name[i]) != NULL) {
				mapif_party_created(fd,leader->account_id,leader->char_id,NULL);
				return 0;
			}
	}

	j = (struct csave_newparty*)aCalloc(1, sizeof(struct csave_newparty));
	p = &j->p;

	memcpy(p->party.name,name,NAME_LENGTH);
	p->party.exp=0;
	p->party.item=(item?1:0)|(item2?2:0);

	memcpy(&p->party.member[0], leader, sizeof(struct party_member));
	p->party.member[0].leader=1;
	p->party.member[0].online=1;

	j->fd = fd;
	j->conn = cread_conn(fd);
	j->job.key_kind = CSAVE_KEY_NEWPARTY;
	j->job.account_id = leader->account_id; // a character select of the leader waits for it
	j->job.char_id = leader->char_id;
	j->job.work = newparty_work;
	j->job.done = newparty_done;
	csave_submit(&j->job);
	return 0;
}
// p[eBv
int mapif_parse_PartyInfo(int fd,int party_id)
{
	struct party_data *p;
	p = inter_party_fromsql(party_id);

	if (p)
		mapif_party_info(fd,&p->party);
	else if (!party_load_failed) // on a DB error the map-server would drop the members' party
		mapif_party_noinfo(fd,party_id);
	return 0;
}
// p[eBv
int mapif_parse_PartyAddMember(int fd, int party_id, struct party_member *member) {
	struct party_data *p;
	int i;

	p = inter_party_fromsql(party_id);

	if(!p || p->size == MAX_PARTY){
		mapif_party_memberadded(fd,party_id,member->account_id,member->char_id,1);
		return 0;
	}

	for(i=0;i<MAX_PARTY;i++){
		if(p->party.member[i].account_id)
			continue;

		memcpy(&p->party.member[i], member, sizeof(struct party_member));
		p->party.member[i].leader=0;
		if (p->party.member[i].online) p->party.count++;
		p->size++;
		if (p->size == 3) //Check family state.
			int_party_calc_state(p, -1);
		else //Check even share range.
		if (member->lv < p->min_lv || member->lv > p->max_lv || p->family) {
			if (p->family) p->family = 0; //Family state broken.
			int_party_check_lv(p);
		}

		mapif_party_memberadded(fd,party_id,member->account_id,member->char_id,0);
		mapif_party_info(-1,&p->party);
		inter_party_tosql(&p->party, PS_ADDMEMBER, i);
		return 0;
	}
	//Party full
	mapif_party_memberadded(fd,party_id,member->account_id,member->char_id,1);
	return 0;
}
// p[eB[Xv
int mapif_parse_PartyChangeOption(int fd,int party_id,int account_id,int exp,int item)
{
	struct party_data *p;
	int flag = 0;
	p = inter_party_fromsql(party_id);

	if(!p)
		return 0;

	p->party.exp=exp;
	if( exp && !party_check_exp_share(p) ){
		flag|=0x01;
		p->party.exp=0;
	}
	p->party.item = item&0x3; //Filter out invalid values.
	mapif_party_optionchanged(fd,&p->party,account_id,flag);
	inter_party_tosql(&p->party, PS_BASIC, 0);
	return 0;
}
// p[eBEv
int mapif_parse_PartyLeave(int fd, int party_id, int account_id, int char_id)
{
	struct party_data *p;
	int i,j=-1;

	p = inter_party_fromsql(party_id);
	if (!p && party_load_failed)
		return 0; // a DB error, not a missing party: don't take every member out of it
	if (!p) { //Party does not exists?
		struct csave_party* w = party_write(party_id, account_id, char_id, NULL);
		snprintf(w->q[0], sizeof(w->q[0]), "UPDATE `%s` SET `party_id`='0' WHERE `party_id`='%d'", char_db, party_id);
		w->job.barrier = 1; // everybody's rows
		csave_submit(&w->job);
		return 0;
	}

	for (i = 0; i < MAX_PARTY; i++) {
		if(p->party.member[i].account_id == account_id &&
			p->party.member[i].char_id == char_id) {
			break;
		}
	}
	if (i >= MAX_PARTY)
		return 0; //Member not found?

	mapif_party_leaved(party_id, account_id, char_id);

	if (p->party.member[i].leader){
		p->party.member[i].account_id = 0;
		for (j = 0; j < MAX_PARTY; j++) {
			if (!p->party.member[j].account_id)
				continue;
			mapif_party_leaved(party_id, p->party.member[j].account_id, p->party.member[j].char_id);
			p->party.member[j].account_id = 0;
		}
		//Party gets deleted on the check_empty call below.
	} else {
		inter_party_tosql(&p->party,PS_DELMEMBER,i);
		j = p->party.member[i].lv;
		if(p->party.member[i].online) p->party.count--;
		memset(&p->party.member[i], 0, sizeof(struct party_member));
		p->size--;
		if (j == p->min_lv || j == p->max_lv || p->family)
		{
			if(p->family) p->family = 0; //Family state broken.
			int_party_check_lv(p);
		}
	}
		
	if (party_check_empty(p) == 0)
		mapif_party_info(-1,&p->party);
	return 0;
}
// When member goes to other map or levels up.
int mapif_parse_PartyChangeMap(int fd, int party_id, int account_id, int char_id, unsigned short map, int online, unsigned int lv)
{
	struct party_data *p;
	int i;

	p = inter_party_fromsql(party_id);
	if (p == NULL)
		return 0;

	for(i = 0; i < MAX_PARTY &&
		(p->party.member[i].account_id != account_id ||
		p->party.member[i].char_id != char_id); i++);

	if (i == MAX_PARTY) return 0;

	if (p->party.member[i].online != online)
	{
		p->party.member[i].online = online;
		if (online)
			p->party.count++;
		else
			p->party.count--;
		// Even share check situations: Family state (always breaks)
		// character logging on/off is max/min level (update level range)
		// or character logging on/off has a different level (update level range using new level)
		if (p->family ||
			(p->party.member[i].lv <= p->min_lv || p->party.member[i].lv >= p->max_lv) ||
			(p->party.member[i].lv != lv && (lv <= p->min_lv || lv >= p->max_lv))
			)
		{
			p->party.member[i].lv = lv;
			int_party_check_lv(p);
		}
		//Send online/offline update.
		mapif_party_membermoved(&p->party, i);
	}

	if (p->party.member[i].lv != lv) {
		if(p->party.member[i].lv == p->min_lv ||
			p->party.member[i].lv == p->max_lv)
		{
			p->party.member[i].lv = lv;
			int_party_check_lv(p);
		} else
			p->party.member[i].lv = lv;
		//There is no need to send level update to map servers
		//since they do nothing with it.
	}

	if (p->party.member[i].map != map) {
		p->party.member[i].map = map;
		mapif_party_membermoved(&p->party, i);
	}
	return 0;
}

// p[eBUv
int mapif_parse_BreakParty(int fd,int party_id)
{
	struct party_data *p;

	p = inter_party_fromsql(party_id);

	if(!p)
		return 0;
	inter_party_tosql(&p->party,PS_BREAK,0);
	mapif_party_broken(party_id,0);
	return 0;
}
// p[eBbZ[WM
int mapif_parse_PartyMessage(int fd,int party_id,int account_id,char *mes,int len)
{
	return mapif_party_message(party_id,account_id,mes,len, fd);
}
// p[eB`FbNv
int mapif_parse_PartyCheck(int fd,int party_id,int account_id,int char_id)
{
	return party_check_conflict(party_id,account_id,char_id);
}

int mapif_parse_PartyLeaderChange(int fd,int party_id,int account_id,int char_id)
{
	struct party_data *p;
	int i;

	p = inter_party_fromsql(party_id);

	if(!p)
		return 0;

	for (i = 0; i < MAX_PARTY && !(p->party.member[i].account_id == account_id && p->party.member[i].char_id == char_id); i++);
	if (i == MAX_PARTY)
		return 0; // not in the party (any more): the leader stays

	for (i = 0; i < MAX_PARTY; i++)
	{
		if(p->party.member[i].leader) 
			p->party.member[i].leader = 0;
		if(p->party.member[i].account_id == account_id &&
			p->party.member[i].char_id == char_id)
		{
			p->party.member[i].leader = 1;
			inter_party_tosql(&p->party,PS_LEADER, i);
		}
	}
	return 1;
}

// map server M
// EPpPbg
// EpPbgf[^inter.cZbg
// EpPbg`FbNARFIFOSKIPoss
// EG[0(false)A1(true)
static void inter_party_run(int fd, const unsigned char* p)
{
	switch(RBUFW(p,0)) {
	case 0x3021: mapif_parse_PartyInfo(fd, RBUFL(p,2)); break;
	case 0x3022: mapif_parse_PartyAddMember(fd, RBUFL(p,4), (struct party_member*)RBUFP(p,8)); break;
	case 0x3023: mapif_parse_PartyChangeOption(fd, RBUFL(p,2), RBUFL(p,6), RBUFW(p,10), RBUFW(p,12)); break;
	case 0x3024: mapif_parse_PartyLeave(fd, RBUFL(p,2), RBUFL(p,6), RBUFL(p,10)); break;
	case 0x3025: mapif_parse_PartyChangeMap(fd, RBUFL(p,2), RBUFL(p,6), RBUFL(p,10), RBUFW(p,14), RBUFB(p,16), RBUFW(p,17)); break;
	case 0x3026: mapif_parse_BreakParty(fd, RBUFL(p,2)); break;
	case 0x3029: mapif_parse_PartyLeaderChange(fd, RBUFL(p,2), RBUFL(p,6), RBUFL(p,10)); break;
	}
}

int inter_party_parse_frommap(int fd)
{
	int party_id, len;
	RFIFOHEAD(fd);
	switch(RFIFOW(fd,0)) {
	case 0x3020: mapif_parse_CreateParty(fd, (char*)RFIFOP(fd,4), RFIFOB(fd,28), RFIFOB(fd,29), (struct party_member*)RFIFOP(fd,30)); return 1;
	case 0x3027: mapif_parse_PartyMessage(fd, RFIFOL(fd,4), RFIFOL(fd,8), (char*)RFIFOP(fd,12), RFIFOW(fd,2)-12); return 1;
	case 0x3028: mapif_parse_PartyCheck(fd, RFIFOL(fd,2), RFIFOL(fd,6), RFIFOL(fd,10)); return 1;
	case 0x3021: party_id = RFIFOL(fd,2); len = 6; break;
	case 0x3022: party_id = RFIFOL(fd,4); len = 8 + sizeof(struct party_member); break;
	case 0x3023:
	case 0x3024:
	case 0x3029: party_id = RFIFOL(fd,2); len = 14; break;
	case 0x3025: party_id = RFIFOL(fd,2); len = 19; break;
	case 0x3026: party_id = RFIFOL(fd,2); len = 6; break;
	default:
		return 0;
	}
	if (party_id <= 0 || idb_get(party_db_, party_id) != NULL)
		inter_party_run(fd, RFIFOP(fd,0));
	else
		party_packet_wait(fd, party_id, len, RFIFOP(fd,0), NULL, NULL);
	return 1;
}

// T[o[EviLpj
// A character that is deleted leaves its party, then then(arg) runs, at once or when the party has been read.
void inter_party_leave(int party_id,int account_id, int char_id, void (*then)(void* arg), void* arg)
{
	unsigned char p[14];
	WBUFW(p,0) = 0x3024;
	WBUFL(p,2) = party_id;
	WBUFL(p,6) = account_id;
	WBUFL(p,10) = char_id;
	if (then == NULL || party_id <= 0 || idb_get(party_db_, party_id) != NULL) {
		inter_party_run(-1, p);
		if (then)
			then(arg);
	} else
		party_packet_wait(-1, party_id, sizeof(p), p, then, arg);
}

#endif //TXT_SQL_CONVERT
