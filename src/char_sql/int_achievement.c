// Achievement storage. Mirrors int_quest.c using uAthena's char_sql raw-mysql
// API: loads on the read thread, saves on the save lane. uAthena SP.

#include "../common/mmo.h"
#include "../common/db.h"
#include "../common/malloc.h"
#include "../common/showmsg.h"
#include "../common/socket.h"
#include "../common/strlib.h"

#include "char.h"
#include "inter.h"
#include "int_achievement.h"
#include "char_snap.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

// What is read, saved and kept until it is in the DB (char_snap.h).
struct char_achievements { int num; struct achievement a[MAX_ACHIEVEMENT]; };

// Load all achievements for a character (read thread / save lane). Returns the count read, -1 on a DB error.
static int achievements_fromsql(struct csql* c, int char_id, struct achievement log[])
{
	int i = 0;
	MYSQL_RES* res;
	MYSQL_ROW row;

	sprintf(c->buf, "SELECT `achievement_id`, `count`, `completed`, `rewarded` FROM `achievement` WHERE `char_id`='%d' LIMIT %d", char_id, MAX_ACHIEVEMENT);
	if( (res = CSQL_SELECT(c)) == NULL )
		return -1;
	while( i < MAX_ACHIEVEMENT && (row = mysql_fetch_row(res)) )
	{
		memset(&log[i], 0, sizeof(struct achievement));
		log[i].achievement_id = atoi(row[0]);
		log[i].count          = atoi(row[1]);
		log[i].completed      = (unsigned int)strtoul(row[2], NULL, 10);
		log[i].rewarded       = atoi(row[3]);
		i++;
	}
	mysql_free_result(res);
	return i;
}

static int achievement_read_work(struct csql* c, int kind, int char_id, void* data)
{
	struct char_achievements* r = (struct char_achievements*)data;
	r->num = achievements_fromsql(c, char_id, r->a);
	return r->num < 0;
}

// These three: 0 = ok
static int achievement_delete(struct csql* c, int char_id, int achievement_id)
{
	sprintf(c->buf, "DELETE FROM `achievement` WHERE `achievement_id`='%d' AND `char_id`='%d'", achievement_id, char_id);
	return CSQL_QUERY(c);
}

static int achievement_add(struct csql* c, int char_id, const struct achievement* ad)
{
	sprintf(c->buf, "INSERT INTO `achievement`(`achievement_id`, `char_id`, `count`, `completed`, `rewarded`) VALUES ('%d', '%d', '%d', '%u', '%d')", ad->achievement_id, char_id, ad->count, ad->completed, ad->rewarded);
	return CSQL_QUERY(c);
}

static int achievement_update(struct csql* c, int char_id, const struct achievement* ad)
{
	sprintf(c->buf, "UPDATE `achievement` SET `count`='%d', `completed`='%u', `rewarded`='%d' WHERE `achievement_id`='%d' AND `char_id`='%d'", ad->count, ad->completed, ad->rewarded, ad->achievement_id, char_id);
	return CSQL_QUERY(c);
}

// Save achievements (save lane): diff the map's log against the DB (idempotent by char_id+achievement_id).
static int achievement_write(struct csql* c, int char_id, const void* data)
{
	static const struct char_achievements none; // data NULL: all of them go
	const struct char_achievements* s = data ? (const struct char_achievements*)data : &none;
	struct achievement ad_old[MAX_ACHIEVEMENT];
	int i, j, tx, errors = 0;
	int old_n = achievements_fromsql(c, char_id, ad_old);
	if( old_n < 0 )
		return 1; // the stored log can't be read: change nothing (diffing against "no entries" would add them all again)

	tx = csql_tx_begin(c);
	for( i = 0; i < s->num; i++ )
	{
		const struct achievement* ad = &s->a[i];
		ARR_FIND( 0, old_n, j, ad->achievement_id == ad_old[j].achievement_id );
		if( j < old_n ) // update existing
		{
			if( ad->count != ad_old[j].count || ad->completed != ad_old[j].completed || ad->rewarded != ad_old[j].rewarded )
				errors += achievement_update(c, char_id, ad);

			if( j < (--old_n) ) // drop matched row from ad_old
				memmove(&ad_old[j], &ad_old[j+1], sizeof(struct achievement)*(old_n-j));
		}
		else // add new
			errors += achievement_add(c, char_id, ad);
	}

	for( i = 0; i < old_n; i++ ) // rows still in ad_old were removed on the map -> delete
		errors += achievement_delete(c, char_id, ad_old[i].achievement_id);

	return !csql_tx_end(c, tx, errors == 0);
}

static int mapif_parse_achievement_save(int fd)
{
	int char_id = RFIFOL(fd,4), n = (RFIFOW(fd,2)-8)/sizeof(struct achievement);
	struct char_achievements* s = (struct char_achievements*)aCalloc(1, sizeof(struct char_achievements));

	s->num = cap_value(n, 0, MAX_ACHIEVEMENT);
	if( s->num )
		memcpy(s->a, RFIFOP(fd,8), s->num*sizeof(struct achievement));
	csnap_save(CREAD_ACHIEVEMENT, char_id, 0, char_id, s);
	aFree(s);

	// saved as far as the map-server goes: it is kept here until it is in the DB
	WFIFOHEAD(fd,7);
	WFIFOW(fd,0) = 0x3863;
	WFIFOL(fd,2) = char_id;
	WFIFOB(fd,6) = 1;
	WFIFOSET(fd,7);

	return 0;
}

// Send the achievement log to the map server.
// (a DB error: no reply - an empty log would be completed (rewards paid) and saved over the stored one)
static void achievement_read_reply(int fd, int char_id, int b, int kind, const void* data)
{
	const struct char_achievements* r = (const struct char_achievements*)data;

	WFIFOHEAD(fd, r->num*sizeof(struct achievement)+8);
	WFIFOW(fd,0) = 0x3862;
	WFIFOW(fd,2) = r->num*sizeof(struct achievement)+8;
	WFIFOL(fd,4) = char_id;
	if( r->num )
		memcpy(WFIFOP(fd,8), r->a, r->num*sizeof(struct achievement));
	WFIFOSET(fd, r->num*sizeof(struct achievement)+8);
}

void inter_achievement_sql_init(void)
{
	struct csnap_def s = { CSAVE_KEY_ACHIEVEMENT, sizeof(struct char_achievements), 1, achievement_write };
	struct cread_def r = { "achievements", 0, 30, achievement_read_work, NULL, achievement_read_reply, NULL, NULL };
	csnap_register(CREAD_ACHIEVEMENT, &s, &r);
}

int inter_achievement_parse_frommap(int fd)
{
	switch(RFIFOW(fd,0))
	{
		case 0x3062: cread_load(CREAD_ACHIEVEMENT, RFIFOL(fd,2), fd, RFIFOL(fd,2), 0); break;
		case 0x3063: mapif_parse_achievement_save(fd); break;
		default:
			return 0;
	}
	return 1;
}
