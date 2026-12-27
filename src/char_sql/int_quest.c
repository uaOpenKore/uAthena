// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder
// Quest-log storage. Ported from eAthena and adapted to uAthena's char_sql
// raw-mysql API. Loads run on the read thread (char_read.h), saves on the save lane (char_snap.h).

#include "../common/mmo.h"
#include "../common/db.h"
#include "../common/malloc.h"
#include "../common/showmsg.h"
#include "../common/socket.h"
#include "../common/strlib.h"

#include "char.h"
#include "inter.h"
#include "int_quest.h"
#include "char_snap.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

// What is read, saved and kept until it is in the DB (char_snap.h).
struct char_quests { int num; struct quest q[MAX_PC_QUESTS]; };

//Load entire questlog for a character (read thread / save lane). Returns the number of quests read, -1 on a DB error.
static int quests_fromsql(struct csql* c, int char_id, struct quest questlog[])
{
	int i = 0;
	MYSQL_RES* res;
	MYSQL_ROW row;

	sprintf(c->buf, "SELECT `quest_id`, `state`, `time`, `count1`, `count2`, `count3` FROM `%s` WHERE `char_id`='%d' LIMIT %d", quest_db, char_id, MAX_PC_QUESTS);
	if( (res = CSQL_SELECT(c)) == NULL )
		return -1;
	while( i < MAX_PC_QUESTS && (row = mysql_fetch_row(res)) )
	{
		memset(&questlog[i], 0, sizeof(struct quest));
		questlog[i].quest_id = atoi(row[0]);
		questlog[i].state    = (quest_state)atoi(row[1]);
		questlog[i].time     = (unsigned int)strtoul(row[2], NULL, 10);
		questlog[i].count[0] = atoi(row[3]);
		questlog[i].count[1] = atoi(row[4]);
		questlog[i].count[2] = atoi(row[5]);
		i++;
	}
	mysql_free_result(res);
	return i;
}

static int quest_read_work(struct csql* c, int kind, int char_id, void* data)
{
	struct char_quests* r = (struct char_quests*)data;
	r->num = quests_fromsql(c, char_id, r->q);
	return r->num < 0;
}

//Delete a quest. These three: 0 = ok
static int quest_delete(struct csql* c, int char_id, int quest_id)
{
	sprintf(c->buf, "DELETE FROM `%s` WHERE `quest_id`='%d' AND `char_id`='%d'", quest_db, quest_id, char_id);
	return CSQL_QUERY(c);
}

//Add a quest to a questlog
static int quest_add(struct csql* c, int char_id, const struct quest* qd)
{
	sprintf(c->buf, "INSERT INTO `%s`(`quest_id`, `char_id`, `state`, `time`, `count1`, `count2`, `count3`) VALUES ('%d', '%d', '%d', '%u', '%d', '%d', '%d')", quest_db, qd->quest_id, char_id, qd->state, qd->time, qd->count[0], qd->count[1], qd->count[2]);
	return CSQL_QUERY(c);
}

//Update a questlog (only state and counts are mutable)
static int quest_update(struct csql* c, int char_id, const struct quest* qd)
{
	sprintf(c->buf, "UPDATE `%s` SET `state`='%d', `count1`='%d', `count2`='%d', `count3`='%d' WHERE `quest_id`='%d' AND `char_id`='%d'", quest_db, qd->state, qd->count[0], qd->count[1], qd->count[2], qd->quest_id, char_id);
	return CSQL_QUERY(c);
}

//Save quests (save lane): diff the map's questlog against the DB (idempotent by char_id+quest_id)
static int quest_write(struct csql* c, int char_id, const void* data)
{
	static const struct char_quests none; // data NULL: all of them go
	const struct char_quests* s = data ? (const struct char_quests*)data : &none;
	struct quest qd_old[MAX_PC_QUESTS];
	int i, j, k, tx, errors = 0;
	int old_n = quests_fromsql(c, char_id, qd_old);
	if( old_n < 0 )
		return 1; // the stored log can't be read: change nothing (diffing against "no entries" would add them all again)

	tx = csql_tx_begin(c);
	for( i = 0; i < s->num; i++ )
	{
		ARR_FIND( 0, old_n, j, s->q[i].quest_id == qd_old[j].quest_id );
		if( j < old_n ) // Update existing quest
		{
			ARR_FIND( 0, MAX_QUEST_OBJECTIVES, k, s->q[i].count[k] != qd_old[j].count[k] );
			if( k != MAX_QUEST_OBJECTIVES || s->q[i].state != qd_old[j].state )
				errors += quest_update(c, char_id, &s->q[i]);

			if( j < (--old_n) ) // drop matched row from qd_old
				memmove(&qd_old[j], &qd_old[j+1], sizeof(struct quest)*(old_n-j));
		}
		else // Add new quest
			errors += quest_add(c, char_id, &s->q[i]);
	}

	for( i = 0; i < old_n; i++ ) // Quests still in qd_old were removed on the map -> delete
		errors += quest_delete(c, char_id, qd_old[i].quest_id);

	return !csql_tx_end(c, tx, errors == 0);
}

static int mapif_parse_quest_save(int fd)
{
	int char_id = RFIFOL(fd,4), n = (RFIFOW(fd,2)-8)/sizeof(struct quest);
	struct char_quests* s = (struct char_quests*)aCalloc(1, sizeof(struct char_quests));

	s->num = cap_value(n, 0, MAX_PC_QUESTS);
	if( s->num )
		memcpy(s->q, RFIFOP(fd,8), s->num*sizeof(struct quest));
	csnap_save(CREAD_QUEST, char_id, 0, char_id, s);
	aFree(s);

	// saved as far as the map-server goes: it is kept here until it is in the DB
	WFIFOHEAD(fd,7);
	WFIFOW(fd,0) = 0x3861;
	WFIFOL(fd,2) = char_id;
	WFIFOB(fd,6) = 1;
	WFIFOSET(fd,7);

	return 0;
}

//Send questlog to the map server (active/inactive first, completed last)
//(a DB error: no reply - an empty log would make the next save delete the stored quests)
static void quest_read_reply(int fd, int char_id, int b, int kind, const void* data)
{
	const struct char_quests* r = (const struct char_quests*)data;
	int i, pass, n = 0;

	WFIFOHEAD(fd, r->num*sizeof(struct quest)+8);
	WFIFOW(fd,0) = 0x3860;
	WFIFOW(fd,2) = r->num*sizeof(struct quest)+8;
	WFIFOL(fd,4) = char_id;
	for( pass = 0; pass < 2; pass++ )
		for( i = 0; i < r->num; i++ )
			if( (r->q[i].state == Q_COMPLETE) == pass )
				memcpy(WFIFOP(fd,(n++)*sizeof(struct quest)+8), &r->q[i], sizeof(struct quest));
	WFIFOSET(fd, r->num*sizeof(struct quest)+8);
}

void inter_quest_sql_init(void)
{
	struct csnap_def s = { CSAVE_KEY_QUEST, sizeof(struct char_quests), 1, quest_write };
	struct cread_def r = { "quest log", 0, 30, quest_read_work, NULL, quest_read_reply, NULL, NULL };
	csnap_register(CREAD_QUEST, &s, &r);
}

int inter_quest_parse_frommap(int fd)
{
	switch(RFIFOW(fd,0))
	{
		case 0x3060: cread_load(CREAD_QUEST, RFIFOL(fd,2), fd, RFIFOL(fd,2), 0); break;
		case 0x3061: mapif_parse_quest_save(fd); break;
		default:
			return 0;
	}
	return 1;
}
