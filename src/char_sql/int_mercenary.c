// [Backport] Hired Mercenary Soldier storage. Ported from eAthena int_mercenary.c
// but rewritten to uAthena's char_sql raw-mysql idiom (mysql_handle / tmp_sql /
// sql_res / sql_row), mirroring int_quest.c / int_achievement.c — char_sql here
// has no Sql_* API. Two tables: `mercenary` (instance) + `mercenary_owner` (per-char
// loyalty/calls, loaded with the character).

#include "../common/sqlid.h"
#include "../common/mmo.h"
#include "../common/db.h"
#include "../common/malloc.h"
#include "../common/showmsg.h"
#include "../common/socket.h"
#include "../common/strlib.h"

#include "char.h"
#include "inter.h"
#include "int_mercenary.h"
#include "char_snap.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

// Loaded as part of the character: mer_id + per-guild loyalty/calls.
bool mercenary_owner_delete(int char_id)
{
	sprintf(tmp_sql, "DELETE FROM `mercenary_owner` WHERE `char_id` = '%d'", char_id);
	if( mysql_query(&mysql_handle, tmp_sql) )
	{
		ShowSQL("DB error - %s\n", mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__, __LINE__, tmp_sql);
	}

	sprintf(tmp_sql, "DELETE FROM `mercenary` WHERE `char_id` = '%d'", char_id);
	if( mysql_query(&mysql_handle, tmp_sql) )
	{
		ShowSQL("DB error - %s\n", mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__, __LINE__, tmp_sql);
	}

	return true;
}

// [csave] A new contract: written on the save lane, the map-server gets the id when it is in the DB.
struct csave_newmerc {
	struct csave_job job;
	int fd, create;	// create 1: answer 0x3870, 0: a save of one without an id
	unsigned int conn;
	struct s_mercenary m;
};

static int newmerc_work(struct csql* c, struct csave_job* job)
{
	struct csave_newmerc* j = (struct csave_newmerc*)job;
	const struct s_mercenary* m = &j->m;
	int id;
	sprintf(c->buf, "INSERT INTO `mercenary` (`char_id`,`class`,`hp`,`sp`,`kill_counter`,`life_time`) VALUES ('%d','%d','%d','%d','%u','%u')",
		m->char_id, m->class_, m->hp, m->sp, m->kill_count, m->life_time);
	if( (id = csql_insert_id(c, "mercenary", "mer_id")) < 0 )
		return 1;
	j->m.mercenary_id = id;
	return 0;
}

static void newmerc_done(struct csave_job* job, int latest);

static void mercenary_create(int fd, const struct s_mercenary* merc, int create)
{
	struct csave_newmerc* j = (struct csave_newmerc*)aCalloc(1, sizeof(struct csave_newmerc));
	j->job.key_kind = CSAVE_KEY_MERCENARY; // (0 is no contract)
	j->job.char_id = merc->char_id;
	j->job.work = newmerc_work;
	j->job.done = newmerc_done;
	j->fd = fd;
	j->conn = cread_conn(fd);
	j->create = create;
	memcpy(&j->m, merc, sizeof(struct s_mercenary));
	csave_submit(&j->job);
}

// [csnap] save lane
static int mercenary_write(struct csql* c, int merc_id, const void* data)
{
	const struct s_mercenary* merc = (const struct s_mercenary*)data;
	if( merc == NULL )
		sprintf(c->buf, "DELETE FROM `mercenary` WHERE `mer_id` = '%d'", merc_id);
	else
		sprintf(c->buf, "UPDATE `mercenary` SET `char_id`='%d', `class`='%d', `hp`='%d', `sp`='%d', `kill_counter`='%u', `life_time`='%u' WHERE `mer_id`='%d'",
			merc->char_id, merc->class_, merc->hp, merc->sp, merc->kill_count, merc->life_time, merc_id);
	return CSQL_QUERY(c);
}

// [cread] read thread. No such mercenary: it stays zeroed. (A DB error gets no answer: the map-server must not hear
// "no mercenary" then, it would drop the character's contract.)
static int mercenary_read_work(struct csql* c, int kind, int merc_id, void* data)
{
	struct s_mercenary* merc = (struct s_mercenary*)data;
	MYSQL_RES* res;
	MYSQL_ROW row;

	sprintf(c->buf, "SELECT `class`, `hp`, `sp`, `kill_counter`, `life_time`, `char_id` FROM `mercenary` WHERE `mer_id` = '%d'", merc_id);
	if( (res = CSQL_SELECT(c)) == NULL )
		return 1;
	if( (row = mysql_fetch_row(res)) != NULL )
	{
		merc->mercenary_id = merc_id;
		merc->class_     = atoi(row[0]);
		merc->hp         = atoi(row[1]);
		merc->sp         = atoi(row[2]);
		merc->kill_count = atoi(row[3]);
		merc->life_time  = atoi(row[4]);
		merc->char_id    = atoi(row[5]);
	}
	mysql_free_result(res);
	return 0;
}

static void mapif_mercenary_send(int fd, struct s_mercenary *merc, unsigned char flag)
{
	int size = sizeof(struct s_mercenary) + 5;

	WFIFOHEAD(fd,size);
	WFIFOW(fd,0) = 0x3870;
	WFIFOW(fd,2) = size;
	WFIFOB(fd,4) = flag;
	memcpy(WFIFOP(fd,5), merc, sizeof(struct s_mercenary));
	WFIFOSET(fd,size);
}

static void mapif_parse_mercenary_create(int fd, struct s_mercenary* merc)
{
	mercenary_create(fd, merc, 1);
}

static void mercenary_read_reply(int fd, int merc_id, int char_id, int kind, const void* data)
{
	struct s_mercenary merc;
	int found;
	memcpy(&merc, data, sizeof(merc));
	found = (merc.mercenary_id == merc_id && merc.char_id == char_id);
	if( !found )
	{
		memset(&merc, 0, sizeof(merc));
		merc.mercenary_id = merc_id;
		merc.char_id = char_id;
	}
	mapif_mercenary_send(fd, &merc, found);
}

static void mapif_mercenary_deleted(int fd, unsigned char flag)
{
	WFIFOHEAD(fd,3);
	WFIFOW(fd,0) = 0x3871;
	WFIFOB(fd,2) = flag;
	WFIFOSET(fd,3);
}

static void mapif_parse_mercenary_delete(int fd, int merc_id)
{
	csnap_save(CREAD_MERCENARY, merc_id, 0, 0, NULL);
	mapif_mercenary_deleted(fd, 1);
}

static void mapif_mercenary_saved(int fd, unsigned char flag)
{
	WFIFOHEAD(fd,3);
	WFIFOW(fd,0) = 0x3872;
	WFIFOB(fd,2) = flag;
	WFIFOSET(fd,3);
}

static void mapif_parse_mercenary_save(int fd, struct s_mercenary* merc)
{
	if( merc->mercenary_id == 0 )
	{
		mercenary_create(fd, merc, 0);
		return;
	}
	csnap_save(CREAD_MERCENARY, merc->mercenary_id, 0, merc->char_id, merc);
	mapif_mercenary_saved(fd, 1);
}

static void newmerc_done(struct csave_job* job, int latest)
{
	struct csave_newmerc* j = (struct csave_newmerc*)job;
	int ok = job->ok && j->m.mercenary_id > 0;
	if( !ok )
	{
		j->m.mercenary_id = 0;
		ShowError("int_mercenary: the mercenary of character %d was not created: %s\n", j->m.char_id, job->ok ? "no id left" : job->err);
	}
	if( cread_conn_alive(j->fd, j->conn) )
	{
		if( j->create )
			mapif_mercenary_send(j->fd, &j->m, ok);
		else
			mapif_mercenary_saved(j->fd, 1);
	}
	aFree(j);
}

int inter_mercenary_sql_init(void)
{
	struct csnap_def s = { CSAVE_KEY_MERCENARY, sizeof(struct s_mercenary), 1, mercenary_write };
	struct cread_def r = { "mercenary", 0, 30, mercenary_read_work, NULL, mercenary_read_reply, NULL, NULL };
	csnap_register(CREAD_MERCENARY, &s, &r);
	return 0;
}

void inter_mercenary_sql_final(void)
{
	return;
}

/*==========================================
 * Inter Packets (map -> char)
 *------------------------------------------*/
int inter_mercenary_parse_frommap(int fd)
{
	unsigned short cmd = RFIFOW(fd,0);

	switch( cmd )
	{
		case 0x3070: mapif_parse_mercenary_create(fd, (struct s_mercenary*)RFIFOP(fd,4)); break;
		case 0x3071: cread_load(CREAD_MERCENARY, (int)RFIFOL(fd,2), fd, (int)RFIFOL(fd,2), (int)RFIFOL(fd,6)); break;
		case 0x3072: mapif_parse_mercenary_delete(fd, (int)RFIFOL(fd,2)); break;
		case 0x3073: mapif_parse_mercenary_save(fd, (struct s_mercenary*)RFIFOP(fd,4)); break;
		default:
			return 0;
	}
	return 1;
}
