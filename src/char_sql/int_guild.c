// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "../common/sqlid.h"
#include "../common/mmo.h"
#include "../common/cbasetypes.h"
#include "../common/strlib.h"
#include "../common/showmsg.h"
#include "../common/db.h"
#include "../common/malloc.h"
#include "../common/socket.h"
#include "inter.h"
#include "char_save.h"
#include "char_read.h"
#include "int_guild.h"
#include "int_storage.h"
#include "char.h"

#define GS_MEMBER_UNMODIFIED 0x00
#define GS_MEMBER_MODIFIED 0x01
#define GS_MEMBER_NEW 0x02

#define GS_POSITION_UNMODIFIED 0x00
#define GS_POSITION_MODIFIED 0x01

// LSB = 0 => Alliance, LSB = 1 => Opposition
#define GUILD_ALLIANCE_TYPE_MASK 0x01
#define GUILD_ALLIANCE_REMOVE 0x08

static const char dataToHex[] = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'A', 'B', 'C', 'D', 'E', 'F'};

#ifndef TXT_SQL_CONVERT
//Guild cache
static struct dbt *guild_db_;

struct guild_castle castles[MAX_GUILDCASTLE];

static unsigned int guild_exp[100];

int mapif_parse_GuildLeave(int fd,int guild_id,int account_id,int char_id,int flag,const char *mes);
int mapif_guild_broken(int guild_id,int flag);
int guild_check_empty(struct guild *g);
int guild_calcinfo(struct guild *g);
int mapif_guild_basicinfochanged(int guild_id,int type,const void *data,int len);
int mapif_guild_info(int fd,struct guild *g);
int guild_break_sub(int key,void *data,va_list ap);
int inter_guild_tosql(struct guild *g,int flag);
static void guild_read_register(void);
static int guild_char_is_online(int char_id, int guild_id);
static int guild_char_is_offline(int char_id, int guild_id);
static void guild_packet_take(int fd, int id1, int id2, int len, const unsigned char* p);
int mapif_guild_created(int fd,int account_id,struct guild *g);

static int guild_save(DBKey key, void *data, va_list ap) {
	struct guild *g = (struct guild*) data;
	int *last_id = (int *)va_arg(ap, intptr_t);
	int *state = (int *)va_arg(ap, intptr_t);
	
	if ((*state) == 0 && g->guild_id == (*last_id))
		(*state)++; //Save next guild in the list.
	else if (g->save_flag&GS_MASK && (*state) == 1) {
		//Clear the dirty bits only if the save fully succeeded; on a DB error
		//keep them set so the guild is retried next cycle (no silent data loss).
		if (inter_guild_tosql(g, g->save_flag&GS_MASK))
			g->save_flag &= ~GS_MASK;

		//Some guild saved (or attempted).
		(*last_id) = g->guild_id;
		(*state)++;
	}
	
   if(g->save_flag == GS_REMOVE) { //Nothing to save, guild is ready for removal.
		if (save_log)
			ShowInfo("Guild Unloaded (%d - %s)\n", g->guild_id, g->name);
		db_remove(guild_db_, key);
		cread_touch(CREAD_GUILD, key.i); // [cread] a read on its way is from before its saves
   }
	return 0;
}

#ifndef TXT_SQL_CONVERT
// [dbasync] The guilds live in memory (guild_db_); the tables are their copy. Writes to them are queued to the char-server's
// writer thread (inter_write: FIFO on one connection), so a slow DB no longer stalls the main loop on a guild save
// (prod 28.11: 2-4 s in guild_save_timer). A read, or a write whose result is needed (the new guild's id), first waits
// for the queue, so it sees everything queued before it. A queued write reports no error here (the writer logs it).
static int guild_sql(const char* q)
{
	if (strncmpi(q, "SELECT", 6) == 0) {
		inter_write_sync();
		return mysql_query(&mysql_handle, q);
	}
	inter_write(q);
	return 0;
}
static int guild_sql_now(const char* q)
{
	inter_write_sync();
	return mysql_query(&mysql_handle, q);
}
#else
#define guild_sql(q) mysql_query(&mysql_handle, (q))
#define guild_sql_now(q) mysql_query(&mysql_handle, (q))
#endif

static int guild_save_timer(int tid, t_tick tick, intptr_t id, intptr_t data) {
	static int last_id = 0; //To know in which guild we were.
	int state = 0; //0: Have not reached last guild. 1: Reached last guild, ready for save. 2: Some guild saved, don't do further saving.
	if (!last_id) //Save the first guild in the list.
		state = 1;
	guild_db_->foreach(guild_db_, guild_save, &last_id, &state);
	if (state != 2) //Reached the end of the guild db without saving.
		last_id = 0; //Reset guild saved, return to beginning.

	state = guild_db_->size(guild_db_);
	if (state < 1) state = 1; //Calculate the time slot for the next save.
	add_timer(tick  + autosave_interval/state, guild_save_timer, 0, 0);
	return 0;
}

int inter_guild_removemember_tosql(int account_id, int char_id)
{
	sprintf(tmp_sql,"DELETE from `%s` where `account_id` = '%d' and `char_id` = '%d'", guild_member_db, account_id, char_id);
	if(guild_sql(tmp_sql))
	{
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	sprintf(tmp_sql,"UPDATE `%s` SET `guild_id` = '0' WHERE `char_id` = '%d'", char_db, char_id);
	if(guild_sql(tmp_sql))
	{
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	return 0;
}
#endif //TXT_SQL_CONVERT
// Save guild into sql
int inter_guild_tosql(struct guild *g,int flag)
{
	// Table guild (GS_BASIC_MASK)
	// GS_EMBLEM `emblem_len`,`emblem_id`,`emblem_data`
	// GS_CONNECT `connect_member`,`average_lv`
	// GS_MES `mes1`,`mes2`
	// GS_LEVEL `guild_lv`,`max_member`,`exp`,`next_exp`,`skill_point`
	// GS_BASIC `name`,`master`,`char_id`

	// GS_MEMBER `guild_member` (`guild_id`,`account_id`,`char_id`,`hair`,`hair_color`,`gender`,`class`,`lv`,`exp`,`exp_payper`,`online`,`position`,`rsv1`,`rsv2`,`name`)
	// GS_POSITION `guild_position` (`guild_id`,`position`,`name`,`mode`,`exp_mode`)
	// GS_ALLIANCE `guild_alliance` (`guild_id`,`opposition`,`alliance_id`,`name`)
	// GS_EXPULSION `guild_expulsion` (`guild_id`,`name`,`mes`,`acc`,`account_id`,`rsv1`,`rsv2`,`rsv3`)
	// GS_SKILL `guild_skill` (`guild_id`,`id`,`lv`) 

	// temporary storage for str convertion. They must be twice the size of the
	// original string to ensure no overflows will occur. [Skotlex]
	char t_name[NAME_LENGTH*2],
		t_master[NAME_LENGTH*2],
		t_mes1[120],
		t_mes2[240],
		t_member[NAME_LENGTH*2],
		t_position[NAME_LENGTH*2],
		t_alliance[NAME_LENGTH*2],
		t_ename[NAME_LENGTH*2],
		t_emes[80],
		t_info[240];
	char emblem_data[sizeof(g->emblem_data)*2+1]; //2 hex chars per emblem byte + NUL (g->emblem_data is 2048 -> 4097)
	int i=0, sql_index;
	int errors = 0; //count failed queries; the guild stays dirty for retry if any fail

	if (g->guild_id<=0) return 0;

#ifdef NOISY
	ShowInfo("Save guild request ("CL_BOLD"%d"CL_RESET" - flag 0x%x).",g->guild_id, flag);
#endif

	jstrescapecpy(t_name, g->name);

	t_info[0]='\0';

#ifdef TXT_SQL_CONVERT
	// Insert a new guild the guild
	if (flag&GS_BASIC)
	{
		strcat(t_info, " guild_create");
		// Since the PK is guild id + master id, a replace will not be enough if we are overwriting data, we need to wipe the previous guild.
		sprintf(tmp_sql,"DELETE FROM `%s` where `guild_id` = '%d'", guild_db,g->guild_id);
		if(guild_sql(tmp_sql) )
		{
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		}
		// Create a new guild
		sprintf(tmp_sql,"REPLACE INTO `%s` "
			"(`guild_id`,`name`,`master`,`guild_lv`,`max_member`,`average_lv`,`char_id`) "
			"VALUES ('%d', '%s', '%s', '%d', '%d', '%d', '%d')",
			guild_db,g->guild_id,t_name,jstrescapecpy(t_master,g->master),g->guild_lv,g->max_member,g->average_lv,g->member[0].char_id);
		if(guild_sql(tmp_sql) )
		{
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
			return 0; //Failed to create guild.
		}
	}
#endif //TXT_SQL_CONVERT
	// If we need an update on an existing guild or more update on the new guild
	if (flag & GS_BASIC_MASK)
	{
		sql_index = sprintf(tmp_sql,"UPDATE `%s` SET ", guild_db);

		if (flag & GS_EMBLEM)
		{
			char * pData = emblem_data;
			strcat(t_info, " emblem");
			// Convert emblem_data to hex
			for(i=0; i<g->emblem_len; i++){
				*pData++ = dataToHex[(g->emblem_data[i] >> 4) & 0x0F];
				*pData++ = dataToHex[g->emblem_data[i] & 0x0F];
			}
			*pData = 0;
			sql_index += sprintf(tmp_sql + sql_index,"`emblem_len`=%d,`emblem_id`=%d,`emblem_data`='%s',",g->emblem_len,g->emblem_id,emblem_data);
		}
		if (flag & GS_BASIC)
		{
			strcat(t_info, " basic");
			sql_index += sprintf(tmp_sql + sql_index,"`name`='%s', `master`='%s', `char_id`=%d,",t_name,jstrescapecpy(t_master,g->master),g->member[0].char_id);
		}
		if (flag & GS_CONNECT)
		{
			strcat(t_info, " connect");
			sql_index += sprintf(tmp_sql + sql_index,"`connect_member`=%d,`average_lv`=%d,",g->connect_member, g->average_lv);
		}
		if (flag & GS_MES)
		{
			strcat(t_info, " mes");
			sql_index += sprintf(tmp_sql + sql_index,"`mes1`='%s',`mes2`='%s',",jstrescapecpy(t_mes1,g->mes1),jstrescapecpy(t_mes2,g->mes2));
		}
		if (flag & GS_LEVEL)
		{
			strcat(t_info, " level");
			sql_index += sprintf(tmp_sql + sql_index,"`guild_lv`=%d,`skill_point`=%d,`exp`=%u,`next_exp`=%u,`max_member`=%d,",g->guild_lv, g->skill_point, g->exp, g->next_exp, g->max_member);
		}
		sprintf(tmp_sql + sql_index -1," WHERE `guild_id`=%d", g->guild_id);
		if(guild_sql(tmp_sql))
		{
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
			errors++;
		}
	}

	if (flag&GS_MEMBER)
	{
		struct guild_member *m;
		strcat(t_info, " members");
		// Update only needed players
		for(i=0;i<g->max_member;i++){
			m = &g->member[i];
#ifndef TXT_SQL_CONVERT
			if (!m->modified)
				continue;
#endif
			if(m->account_id) {
				int member_ok = 1;
				//Since nothing references guild member table as foreign keys, it's safe to use REPLACE INTO
				sprintf(tmp_sql,"REPLACE INTO `%s` (`guild_id`,`account_id`,`char_id`,`hair`,`hair_color`,`gender`,`class`,`lv`,`exp`,`exp_payper`,`online`,`position`,`name`) "
					"VALUES ('%d','%d','%d','%d','%d','%d','%d','%d','%u','%d','%d','%d','%s')",
				       guild_member_db, g->guild_id, m->account_id,m->char_id,
				       m->hair,m->hair_color,m->gender,
				       m->class_,m->lv,m->exp,m->exp_payper,m->online,m->position,
				       jstrescapecpy(t_member,m->name));
				if(guild_sql(tmp_sql))
				{
					ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
					ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
					errors++; member_ok = 0;
				}
				if (m->modified & GS_MEMBER_NEW)
				{
					sprintf(tmp_sql,"UPDATE `%s` SET `guild_id` = '%d' WHERE `char_id` = '%d'",
						char_db, g->guild_id, m->char_id);
					if(guild_sql(tmp_sql))
					{
						ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
						ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
						errors++; member_ok = 0;
					}
				}
				if (member_ok) //only mark the member saved if its queries succeeded
					m->modified = GS_MEMBER_UNMODIFIED;
			}
		}
	}

	if (flag&GS_POSITION){
		strcat(t_info, " positions");
		//printf("- Insert guild %d to guild_position\n",g->guild_id);
		for(i=0;i<MAX_GUILDPOSITION;i++){
			struct guild_position *p = &g->position[i];
#ifndef TXT_SQL_CONVERT
			if (!p->modified)
				continue;
#endif
			sprintf(tmp_sql,"REPLACE INTO `%s` (`guild_id`,`position`,`name`,`mode`,`exp_mode`) VALUES ('%d','%d', '%s','%d','%d')",
				guild_position_db, g->guild_id, i, jstrescapecpy(t_position,p->name),p->mode,p->exp_mode);
			//printf(" %s\n",tmp_sql);
			if(guild_sql(tmp_sql) ) {
				ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
				ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
				errors++;
			}
			else
				p->modified = GS_POSITION_UNMODIFIED;
		}
	}

	if (flag&GS_ALLIANCE)
	{
		// Delete current alliances
		// NOTE: no need to do it on both sides since both guilds in memory had
		// their info changed, not to mention this would also mess up oppositions!
		// [Skotlex]
//		sprintf(tmp_sql, "DELETE FROM `%s` WHERE `guild_id`='%d' OR `alliance_id`='%d'",guild_alliance_db, g->guild_id,g->guild_id);
		sprintf(tmp_sql, "DELETE FROM `%s` WHERE `guild_id`='%d'",guild_alliance_db, g->guild_id);
		if(guild_sql(tmp_sql) )
		{
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
			errors++;
		}
		else
		{
			//printf("- Insert guild %d to guild_alliance\n",g->guild_id);
			for(i=0;i<MAX_GUILDALLIANCE;i++)
			{
				struct guild_alliance *a=&g->alliance[i];
				if(a->guild_id>0)
				{
					sprintf(tmp_sql,"REPLACE INTO `%s` (`guild_id`,`opposition`,`alliance_id`,`name`) "
						"VALUES ('%d','%d','%d','%s')",
						guild_alliance_db, g->guild_id,a->opposition,a->guild_id,jstrescapecpy(t_alliance,a->name));
					//printf(" %s\n",tmp_sql);
					if(guild_sql(tmp_sql) )
					{
						ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
						ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
						errors++;
					}
				}
			}
		}
	}

	if (flag&GS_EXPULSION){
		strcat(t_info, " expulsions");
		//printf("- Insert guild %d to guild_expulsion\n",g->guild_id);
		for(i=0;i<MAX_GUILDEXPULSION;i++){
			struct guild_expulsion *e=&g->expulsion[i];
			if(e->account_id>0){
				sprintf(tmp_sql,"REPLACE INTO `%s` (`guild_id`,`name`,`mes`,`acc`,`account_id`,`rsv1`,`rsv2`,`rsv3`) "
					"VALUES ('%d','%s','%s','%s','%d','%d','%d','%d')",
					guild_expulsion_db, g->guild_id,
					jstrescapecpy(t_ename,e->name),jstrescapecpy(t_emes,e->mes),e->acc,e->account_id,e->rsv1,e->rsv2,e->rsv3 );
				//printf(" %s\n",tmp_sql);
				if(guild_sql(tmp_sql) ) {
					ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
					ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
					errors++;
				}
			}
		}
	}

	if (flag&GS_SKILL){
		strcat(t_info, " skills");
		//printf("- Insert guild %d to guild_skill\n",g->guild_id);
		for(i=0;i<MAX_GUILDSKILL;i++){
			if (g->skill[i].id>0 && g->skill[i].lv>0){
				sprintf(tmp_sql,"REPLACE INTO `%s` (`guild_id`,`id`,`lv`) VALUES ('%d','%d','%d')",
					guild_skill_db, g->guild_id,g->skill[i].id,g->skill[i].lv);
				//printf("%s\n",tmp_sql);
				if(guild_sql(tmp_sql) ) {
					ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
					ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
					errors++;
				}
			}
		}
	}

	if (save_log)
		ShowInfo("Saved guild (%d - %s):%s\n",g->guild_id,g->name,t_info);
	return errors == 0; //1 only if every query succeeded; else caller keeps it dirty for retry
}
#ifndef TXT_SQL_CONVERT
// Read guild from sql
// Set by inter_guild_fromsql when it returned NULL because of a DB error rather than a missing guild: the
// callers must then not act as if the guild did not exist (telling the map-server so, or clearing the
// members' guild_id, drops the membership of a guild that is still there).
static int guild_load_failed = 0;

static MYSQL_RES* guild_result(struct csql* c)
{
	MYSQL_RES* r = mysql_store_result(c->h);
	if (r == NULL) {
		if (c->capture)
			snprintf(c->err, sizeof(c->err), "%s (at %s - %.300s)", mysql_error(c->h), __FILE__, c->buf);
		else
			ShowSQL("DB error - %s\n", mysql_error(c->h));
	}
	return r;
}

// The guild's rows into *g (zeroed by the caller), over the connection c: the read thread or the game thread.
// 1 = loaded, 0 = no such guild, -1 = a query failed: a part-loaded guild must not be used, its next save would write
// it back. capacity: the stored max_member when it is over MAX_GUILD. Everything queued at the writer (inter_write)
// must be in the DB before.
static int guild_load_core(struct csql* c, int guild_id, struct guild* g, int* capacity)
{
	int i;
	char * pstr, * pEmblemData;
	MYSQL_RES* sql_res;
	MYSQL_ROW sql_row;

	sprintf(c->buf,"SELECT `name`,`master`,`guild_lv`,`connect_member`,`max_member`,`average_lv`,`exp`,`next_exp`,`skill_point`,`mes1`,`mes2`,`emblem_len`,`emblem_id`,`emblem_data` "
		"FROM `%s` WHERE `guild_id`='%d'",guild_db, guild_id);
	//printf("  %s\n",c->buf);
	if (CSQL_QUERY(c))
		return -1;

	if ((sql_res = guild_result(c)) == NULL)
		return -1;
	if (mysql_num_rows(sql_res)<1) {
		//Guild does not exists.
		mysql_free_result(sql_res);
		return 0;
	}
	
	sql_row = mysql_fetch_row(sql_res);
	if (sql_row==NULL) {
		mysql_free_result(sql_res);
		return 0;
	}

	g->guild_id=guild_id;
	strncpy(g->name,sql_row[0],NAME_LENGTH-1);
	strncpy(g->master,sql_row[1],NAME_LENGTH-1);
	g->guild_lv=atoi(sql_row[2]);
	g->connect_member=atoi(sql_row[3]);
	g->max_member = atoi(sql_row[4]);
	if (g->max_member > MAX_GUILD)
	{	// Fix reduction of MAX_GUILD [PoW]
		*capacity = g->max_member;
		g->max_member = MAX_GUILD;
	}
	g->average_lv=atoi(sql_row[5]);
	g->exp=(unsigned int)atof(sql_row[6]);
	g->next_exp=(unsigned int)atof(sql_row[7]);
	g->skill_point=atoi(sql_row[8]);
	//There shouldn't be a need to copy the very last char, as it's the \0 [Skotlex]
	strncpy(g->mes1,sql_row[9],59);
	strncpy(g->mes2,sql_row[10],119);
	g->emblem_len=atoi(sql_row[11]);
	g->emblem_id=atoi(sql_row[12]);
	{	// as many bytes as fit and are really there
		int have = sql_row[13] ? (int)strlen(sql_row[13]) / 2 : 0;
		g->emblem_len = cap_value(g->emblem_len, 0, (int)sizeof(g->emblem_data));
		if (g->emblem_len > have)
			g->emblem_len = have;
	}
	for(i=0,pstr=sql_row[13],pEmblemData=g->emblem_data; i < g->emblem_len; i++,pstr+=2){
		int c1=pstr[0],c2=pstr[1],x1=0,x2=0;
		if(c1>='0' && c1<='9')
			x1=c1-'0';
		else if(c1>='a' && c1<='f')
			x1=c1-'a'+10;
		else if(c1>='A' && c1<='F')
			x1=c1-'A'+10;
		if(c2>='0' && c2<='9')
			x2=c2-'0';
		else if(c2>='a' && c2<='f')
			x2=c2-'a'+10;
		else if(c2>='A' && c2<='F')
			x2=c2-'A'+10;
		*pEmblemData++=(x1<<4)|x2;
	}
	mysql_free_result(sql_res);

	//printf("- Read guild_member %d from sql \n",guild_id);
	sprintf(c->buf,"SELECT `guild_id`,`account_id`,`char_id`,`hair`,`hair_color`,`gender`,`class`,`lv`,`exp`,`exp_payper`,`online`,`position`,`rsv1`,`rsv2`,`name` "
		"FROM `%s` WHERE `guild_id`='%d'  ORDER BY `position`", guild_member_db, guild_id);
	//printf("  %s\n",c->buf);
	if (CSQL_QUERY(c))
		return -1;
	if ((sql_res = guild_result(c)) == NULL)
		return -1;
	if (sql_res) {
		for(i=0;((sql_row = mysql_fetch_row(sql_res))&&i<g->max_member);i++){
			struct guild_member *m = &g->member[i];
			m->account_id=atoi(sql_row[1]);
			m->char_id=atoi(sql_row[2]);
			m->hair=atoi(sql_row[3]);
			m->hair_color=atoi(sql_row[4]);
			m->gender=atoi(sql_row[5]);
			m->class_=atoi(sql_row[6]);
			m->lv=atoi(sql_row[7]);
			m->exp=strtoul(sql_row[8],NULL,10);
			m->exp_payper=atoi(sql_row[9]);
			m->online=atoi(sql_row[10]);
			m->position = atoi(sql_row[11]);
			if (m->position < 0 || m->position >= MAX_GUILDPOSITION) // Fix reduction of MAX_GUILDPOSITION [PoW]
				m->position = MAX_GUILDPOSITION - 1;

			strncpy(m->name,sql_row[14],NAME_LENGTH-1);
			m->modified = GS_MEMBER_UNMODIFIED;
		}
		mysql_free_result(sql_res);
	}

	//printf("- Read guild_position %d from sql \n",guild_id);
	sprintf(c->buf,"SELECT `guild_id`,`position`,`name`,`mode`,`exp_mode` FROM `%s` WHERE `guild_id`='%d'",guild_position_db, guild_id);
	//printf("  %s\n",c->buf);
	if (CSQL_QUERY(c))
		return -1;
	if ((sql_res = guild_result(c)) == NULL)
		return -1;
	if (sql_res) {
		for(i=0;((sql_row = mysql_fetch_row(sql_res))&&i<MAX_GUILDPOSITION);i++){
			int position = atoi(sql_row[1]);
			struct guild_position *p;
			if (position < 0 || position >= MAX_GUILDPOSITION)
				continue;
			p = &g->position[position];
			strncpy(p->name,sql_row[2],NAME_LENGTH-1);
			p->mode=atoi(sql_row[3]);
			p->exp_mode=atoi(sql_row[4]);
			p->modified = GS_POSITION_UNMODIFIED;
		}
		mysql_free_result(sql_res);
	}

	//printf("- Read guild_alliance %d from sql \n",guild_id);
	sprintf(c->buf,"SELECT `guild_id`,`opposition`,`alliance_id`,`name` FROM `%s` WHERE `guild_id`='%d'",guild_alliance_db, guild_id);
	if (CSQL_QUERY(c))
		return -1;
	if ((sql_res = guild_result(c)) == NULL)
		return -1;
	if (sql_res) {
		for(i=0;((sql_row = mysql_fetch_row(sql_res))&&i<MAX_GUILDALLIANCE);i++){
			struct guild_alliance *a = &g->alliance[i];
			a->opposition=atoi(sql_row[1]);
			a->guild_id=atoi(sql_row[2]);
			strncpy(a->name,sql_row[3],NAME_LENGTH-1);
		}
		mysql_free_result(sql_res);
	}

	//printf("- Read guild_expulsion %d from sql \n",guild_id);
	sprintf(c->buf,"SELECT `guild_id`,`name`,`mes`,`acc`,`account_id`,`rsv1`,`rsv2`,`rsv3` FROM `%s` WHERE `guild_id`='%d'",guild_expulsion_db, guild_id);
	if (CSQL_QUERY(c))
		return -1;
	if ((sql_res = guild_result(c)) == NULL)
		return -1;
	if (sql_res) {
		for(i=0;((sql_row = mysql_fetch_row(sql_res))&&i<MAX_GUILDEXPULSION);i++){
			struct guild_expulsion *e = &g->expulsion[i];

			strncpy(e->name,sql_row[1],NAME_LENGTH-1);
			//No need to copy char 40, the null terminator. [Skotlex]
			strncpy(e->mes,sql_row[2],39);
			strncpy(e->acc,sql_row[3],39);
			e->account_id=atoi(sql_row[4]);
			e->rsv1=atoi(sql_row[5]);
			e->rsv2=atoi(sql_row[6]);
			e->rsv3=atoi(sql_row[7]);
		}
		mysql_free_result(sql_res);
	}

	//printf("- Read guild_skill %d from sql \n",guild_id);
	sprintf(c->buf,"SELECT `guild_id`,`id`,`lv` FROM `%s` WHERE `guild_id`='%d' ORDER BY `id`",guild_skill_db, guild_id);
	if (CSQL_QUERY(c))
		return -1;
	
	for(i = 0; i < MAX_GUILDSKILL; i++)
	{	//Skill IDs must always be initialized. [Skotlex]
		g->skill[i].id = i + GD_SKILLBASE;
	}

	if ((sql_res = guild_result(c)) == NULL)
		return -1;
	if (sql_res) {
		while ((sql_row = mysql_fetch_row(sql_res))){
			int id = atoi(sql_row[1])-GD_SKILLBASE;
			if (id >= 0 && id < MAX_GUILDSKILL)
			//I know this seems ridiculous, but the skills HAVE to be placed on their 'correct' array slot or things break x.x [Skotlex]
				g->skill[id].lv=atoi(sql_row[2]);
		}
		mysql_free_result(sql_res);
	}

	return 1;
}

// While a packet that waited for its guilds runs: those a read did not find (or could not read), not to be read again.
static struct { int id, failed; } guild_absent[2];
static int guild_absent_num = 0;

// A loaded guild goes to the cache.
static struct guild* guild_install(int guild_id, struct guild* g, int capacity)
{
	if (capacity)
		ShowWarning("Guild %d:%s specifies higher capacity (%d) than MAX_GUILD (%d)\n", guild_id, g->name, capacity, MAX_GUILD);
	idb_put(guild_db_, guild_id, g); //Add to cache
	g->save_flag |= GS_REMOVE; //But set it to be removed, in case it is not needed for long.
	if (save_log)
		ShowInfo("Guild loaded (%d - %s)\n", guild_id, g->name);
	return g;
}

struct guild * inter_guild_fromsql(int guild_id)
{
	struct guild *g;
	int r, capacity = 0;

	guild_load_failed = 0;
	if (guild_id<=0) return NULL;

	g = idb_get(guild_db_,guild_id);
	if (g) return g;
	for (r = 0; r < guild_absent_num; r++) // [cread] the packet that runs waited for the read of this one
		if (guild_absent[r].id == guild_id) {
			guild_load_failed = guild_absent[r].failed;
			return NULL;
		}

	g = (struct guild*)aCalloc(sizeof(struct guild), 1);
	inter_write_sync(); // [dbasync] the guild's queued writes first
	r = guild_load_core(csql_main(), guild_id, g, &capacity);
	if (r <= 0) {
		aFree(g);
		guild_load_failed = (r < 0);
		return NULL;
	}
	return guild_install(guild_id, g, capacity);
}

// [cread] A guild that is not in memory yet, read on the read thread (S. 2026-12-27). Once it is in guild_db_ that is the
// guild, whoever loaded it: an answer never uses the read rows when the guild is there.
struct cread_guild { struct guild g; int found, capacity; };

static int guild_read_work(struct csql* c, int kind, int guild_id, void* data)
{
	struct cread_guild* r = (struct cread_guild*)data;
	if (!inter_write_sync_any(30)) {
		snprintf(c->err, sizeof(c->err), "the queued guild writes did not reach the DB within 30 s");
		return 1;
	}
	r->found = guild_load_core(c, guild_id, &r->g, &r->capacity);
	return r->found < 0;
}

static const void* guild_newest(int kind, int guild_id)
{
	return idb_get(guild_db_, guild_id);
}

static void guild_read_loaded(int kind, int guild_id, void* data)
{
	struct cread_guild* r = (struct cread_guild*)data;
	if (r->found) {
		struct guild* g = (struct guild*)aMalloc(sizeof(struct guild));
		memcpy(g, &r->g, sizeof(struct guild));
		guild_install(guild_id, g, r->capacity);
	}
}

#endif //TXT_SQL_CONVERT
int inter_guildcastle_tosql(struct guild_castle *gc){
	// `guild_castle` (`castle_id`, `guild_id`, `economy`, `defense`, `triggerE`, `triggerD`, `nextTime`, `payTime`, `createTime`, `visibleC`, `visibleG0`, `visibleG1`, `visibleG2`, `visibleG3`, `visibleG4`, `visibleG5`, `visibleG6`, `visibleG7`)

	if (gc==NULL) return 0;
	#ifdef GUILD_DEBUG
ShowDebug("Save guild_castle (%d)\n", gc->castle_id);
	#endif

//	sql_query("DELETE FROM `%s` WHERE `castle_id`='%d'",guild_castle_db, gc->castle_id);

	sprintf(tmp_sql,"REPLACE INTO `%s` "
		"(`castle_id`, `guild_id`, `economy`, `defense`, `triggerE`, `triggerD`, `nextTime`, `payTime`, `createTime`,"
		"`visibleC`, `visibleG0`, `visibleG1`, `visibleG2`, `visibleG3`, `visibleG4`, `visibleG5`, `visibleG6`, `visibleG7`,"
		"`Ghp0`, `Ghp1`, `Ghp2`, `Ghp3`, `Ghp4`, `Ghp5`, `Ghp6`, `Ghp7`)"
		"VALUES ('%d','%d','%d','%d','%d','%d','%d','%d','%d','%d','%d','%d','%d','%d','%d','%d','%d','%d','%d','%d','%d','%d','%d','%d','%d','%d')",
		guild_castle_db, gc->castle_id, gc->guild_id,  gc->economy, gc->defense, gc->triggerE, gc->triggerD, gc->nextTime, gc->payTime,
		gc->createTime, gc->visibleC,
		gc->guardian[0].visible, gc->guardian[1].visible, gc->guardian[2].visible, gc->guardian[3].visible, gc->guardian[4].visible, gc->guardian[5].visible, gc->guardian[6].visible, gc->guardian[7].visible,
		gc->guardian[0].hp, gc->guardian[1].hp, gc->guardian[2].hp, gc->guardian[3].hp, gc->guardian[4].hp, gc->guardian[5].hp, gc->guardian[6].hp, gc->guardian[7].hp);

	if(guild_sql(tmp_sql) ) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

#ifndef TXT_SQL_CONVERT
	memcpy(&castles[gc->castle_id],gc,sizeof(struct guild_castle));
#endif //TXT_SQL_CONVERT
	return 0;
}
#ifndef TXT_SQL_CONVERT

// Read guild_castle from sql
int inter_guildcastle_fromsql(int castle_id,struct guild_castle *gc)
{
	static int castles_init=0;
	if (gc==NULL) return 0;
	if (castle_id < 0 || castle_id >= MAX_GUILDCASTLE) return 0;

	if(!castles_init)
	{
		int i;
		for(i=0;i<MAX_GUILDCASTLE;i++)
			castles[i].castle_id=-1;
		castles_init = 1;
	}

	if(castles[castle_id].castle_id == castle_id)
	{
		memcpy(gc,&castles[castle_id],sizeof(struct guild_castle));
		return 1;
	}

	memset(gc,0,sizeof(struct guild_castle));
	sprintf(tmp_sql,"SELECT `castle_id`, `guild_id`, `economy`, `defense`, `triggerE`, `triggerD`, `nextTime`, `payTime`, `createTime`, "
		"`visibleC`, `visibleG0`, `visibleG1`, `visibleG2`, `visibleG3`, `visibleG4`, `visibleG5`, `visibleG6`, `visibleG7`,"
		"`Ghp0`, `Ghp1`, `Ghp2`, `Ghp3`, `Ghp4`, `Ghp5`, `Ghp6`, `Ghp7`"
        	" FROM `%s` WHERE `castle_id`='%d'",guild_castle_db, castle_id);
	if(guild_sql(tmp_sql) ) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		return 0;
	}
	// ARU: This needs to be set even if there are no SQL results
	gc->castle_id=castle_id;
	sql_res = mysql_store_result(&mysql_handle) ;
	if (sql_res == NULL) { // not an empty castle: that one would be cached and saved over the real one
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		return 0;
	}
	if (mysql_num_rows(sql_res)>0) {
		sql_row = mysql_fetch_row(sql_res);
		if (sql_row==NULL){
			mysql_free_result(sql_res);
			return 1; //Assume empty castle.
		}
		gc->guild_id =  atoi (sql_row[1]);
		gc->economy = atoi (sql_row[2]);
		gc->defense = atoi (sql_row[3]);
		gc->triggerE = atoi (sql_row[4]);
		gc->triggerD = atoi (sql_row[5]);
		gc->nextTime = atoi (sql_row[6]);
		gc->payTime = atoi (sql_row[7]);
		gc->createTime = atoi (sql_row[8]);
		gc->visibleC = atoi (sql_row[9]);
		gc->guardian[0].visible = atoi (sql_row[10]);
		gc->guardian[1].visible = atoi (sql_row[11]);
		gc->guardian[2].visible = atoi (sql_row[12]);
		gc->guardian[3].visible = atoi (sql_row[13]);
		gc->guardian[4].visible = atoi (sql_row[14]);
		gc->guardian[5].visible = atoi (sql_row[15]);
		gc->guardian[6].visible = atoi (sql_row[16]);
		gc->guardian[7].visible = atoi (sql_row[17]);
		gc->guardian[0].hp = atoi (sql_row[18]);
		gc->guardian[1].hp = atoi (sql_row[19]);
		gc->guardian[2].hp = atoi (sql_row[20]);
		gc->guardian[3].hp = atoi (sql_row[21]);
		gc->guardian[4].hp = atoi (sql_row[22]);
		gc->guardian[5].hp = atoi (sql_row[23]);
		gc->guardian[6].hp = atoi (sql_row[24]);
		gc->guardian[7].hp = atoi (sql_row[25]);
	
		if (save_log)
			ShowInfo("Loaded Castle %d (guild %d)\n",castle_id,gc->guild_id);

	}
	mysql_free_result(sql_res) ; //resource free

	memcpy(&castles[castle_id],gc,sizeof(struct guild_castle));

	return 1;
}


// Read exp_guild.txt
int inter_guild_ReadEXP(void)
{
	int i;
	FILE *fp;
	char line[1024];
	for (i=0;i<100;i++) guild_exp[i]=0;

	sprintf(line, "%s/exp_guild.txt", db_path);
	fp=fopen(line,"r");
	if(fp==NULL){
		ShowError("can't read %s\n", line);
		return 1;
	}
	i=0;
	while(fgets(line, sizeof(line), fp) && i < 100)
	{
		if(line[0]=='/' && line[1]=='/')
			continue;
		guild_exp[i]=(unsigned int)atof(line);
		i++;
	}
	fclose(fp);

	return 0;
}


static void guild_char_online(struct guild* g, int char_id)
{
	int i;
	//Member has logged in before saving, tell saver not to delete
	if(g->save_flag & GS_REMOVE)
		g->save_flag &= ~GS_REMOVE;

	//Set member online
	for(i=0; i<g->max_member; i++) {
		if (g->member[i].char_id == char_id) {
			g->member[i].online = 1;
			g->member[i].modified = GS_MEMBER_MODIFIED;
			break;
		}
	}
}

// [cread] Characters that went online or offline and are not in memory: their guild ids are asked for on the read pool, many
// at once. (A map-server that connects again names everybody: each took a query and a wait for the queued writes, 3.5 ms,
// S. 2026-12-29.) As long as one waits all the others wait behind it, so that the order stays.
struct guild_seek { int num, max; struct guild_seek_char { int char_id, guild_id, online; } *c; };
static struct guild_seek* seek_next = NULL;	// those that wait
static int seek_runs = 0;

static void guild_seek_work(MYSQL* conn, void* ctx)
{
	struct guild_seek* s = (struct guild_seek*)ctx;
	char q[8192];
	int from, i, n;
	if (conn == NULL)
		return;
	inter_write_sync_any(30); // [dbasync] the queued writes first
	for (from = 0; from < s->num; from += 500) {
		int end = min(from + 500, s->num);
		MYSQL_RES* res;
		MYSQL_ROW row;
		n = snprintf(q, sizeof(q), "SELECT `char_id`,`guild_id` FROM `%s` WHERE `guild_id`<>'0' AND `char_id` IN (0", char_db);
		for (i = from; i < end; i++)
			if (s->c[i].guild_id == -1)
				n += snprintf(q + n, sizeof(q) - n, ",%d", s->c[i].char_id);
		snprintf(q + n, sizeof(q) - n, ")");
		if (mysql_query(conn, q) || (res = mysql_store_result(conn)) == NULL) {
			ShowSQL("DB error - %s\n", mysql_error(conn));
			return;
		}
		while ((row = mysql_fetch_row(res)) != NULL)
			for (n = atoi(row[0]), i = from; i < end; i++)
				if (s->c[i].char_id == n && s->c[i].guild_id == -1)
					s->c[i].guild_id = atoi(row[1]);
		mysql_free_result(res);
	}
}

static void guild_seek_start(void);
static void guild_seek_done(void* ctx)
{
	struct guild_seek* s = (struct guild_seek*)ctx;
	int i;
	for (i = 0; i < s->num; i++)
		if (s->c[i].guild_id > 0) {
			if (s->c[i].online)
				guild_char_is_online(s->c[i].char_id, s->c[i].guild_id);
			else
				guild_char_is_offline(s->c[i].char_id, s->c[i].guild_id);
		}
	aFree(s->c);
	aFree(s);
	seek_runs = 0;
	if (seek_next != NULL)
		guild_seek_start();
}

static void guild_seek_start(void)
{
	struct guild_seek* s = seek_next;
	seek_next = NULL;
	seek_runs = 1;
	cread_task(CREAD_TASK_LOOKUP, s, guild_seek_work, guild_seek_done);
}

/// guild_id -1: not known. 1 = it waits.
static int guild_seek(int char_id, int guild_id, int online)
{
	struct guild_seek* s = seek_next;
	if (guild_id != -1 && !seek_runs)
		return 0;
	if (s == NULL)
		s = seek_next = (struct guild_seek*)aCalloc(1, sizeof(struct guild_seek));
	if (s->num == s->max) {
		s->max = s->max ? s->max * 2 : 16;
		RECREATE(s->c, struct guild_seek_char, s->max);
	}
	s->c[s->num].char_id = char_id;
	s->c[s->num].guild_id = guild_id;
	s->c[s->num++].online = online;
	if (!seek_runs)
		guild_seek_start();
	return 1;
}

int inter_guild_CharOnline(int char_id, int guild_id)
{
	return guild_seek(char_id, guild_id, 1) ? 1 : guild_char_is_online(char_id, guild_id);
}

int inter_guild_CharOffline(int char_id, int guild_id)
{
	return guild_seek(char_id, guild_id, 0) ? 1 : guild_char_is_offline(char_id, guild_id);
}

static int guild_char_is_online(int char_id, int guild_id)
{
	struct guild *g;

	if (guild_id == 0)
		return 0; //No guild...
	
	if (guild_id > 0 && cread_request(CREAD_GUILD, guild_id, CREAD_NO_FD, char_id, 0))
		return 1; // [cread] guild_char_online now (in memory) or when it has been read
	g = inter_guild_fromsql(guild_id);
	if(!g) {
		ShowError("Character %d's guild %d not found!\n", char_id, guild_id);
		return 0;
	}
	guild_char_online(g, char_id);
	return 1;
}

static void guild_char_offline(struct guild* g, int char_id)
{
	int online_count=0, i;
	//Set member offline
	for(i=0; i<g->max_member; i++) {
		if(g->member[i].char_id == char_id)
		{
			g->member[i].online = 0;
			g->member[i].modified = GS_MEMBER_MODIFIED;
		}
		if(g->member[i].online && !online_count)
			online_count++;
	}

	// Remove guild from memory if no players online
	if(online_count == 0)
		g->save_flag |= GS_REMOVE;
}

static int guild_char_is_offline(int char_id, int guild_id)
{
	struct guild *g=NULL;

	if (guild_id == 0)
		return 0; //No guild...
	
	if (guild_id > 0 && idb_get(guild_db_, guild_id) == NULL && cread_request(CREAD_GUILD, guild_id, CREAD_NO_FD, char_id, 1))
		return 1; // [cread] guild_char_offline when it has been read
	//Character has a guild, set character offline and check if they were the only member online
	g = inter_guild_fromsql(guild_id);
	if (g == NULL) //Guild not found?
		return 0;
	guild_char_offline(g, char_id);
	return 1;
}

// Initialize guild sql
int inter_guild_sql_init(void)
{
	//Initialize the guild cache
   guild_db_= db_alloc(__FILE__,__LINE__,DB_INT,DB_OPT_RELEASE_DATA,sizeof(int));

	guild_read_register(); // [cread]
   //Read exp file
	inter_guild_ReadEXP();
   
	add_timer_func_list(guild_save_timer, "guild_save_timer");
	add_timer(gettick() + 10000, guild_save_timer, 0, 0);
	return 0;
}

static int guild_db_final(DBKey key, void *data, va_list ap)
{
	struct guild *g = (struct guild*)data;
	if (g->save_flag&GS_MASK) {
	   inter_guild_tosql(g, g->save_flag&GS_MASK);
		return 1;
	}
	return 0;
}

void inter_guild_sql_final(void)
{
	guild_db_->destroy(guild_db_, guild_db_final);
	return;
}

// Check if guild is empty
int guild_check_empty(struct guild *g)
{
	int i;
	for(i=0;i<g->max_member;i++){
		if(g->member[i].account_id>0){
			return 0;
		}
	}
	//Let the calling function handle the guild removal in case they need
	//to do something else with it before freeing the data. [Skotlex]
	return 1;
}

unsigned int guild_nextexp(int level)
{
	if (level == 0)
		return 1;
	if (level < 100 && level > 0) // Change by hack
		return guild_exp[level-1];

	return 0;
}

int guild_checkskill(struct guild *g,int id) {

	int idx = id - GD_SKILLBASE;

	if(idx < 0 || idx >= MAX_GUILDSKILL)
		return 0;

	return g->skill[idx].lv;
}

int guild_calcinfo(struct guild *g)
{
	int i,c;
	unsigned int nextexp;
	struct guild before = *g; // Save guild current values

	if(g->guild_lv<=0)
		g->guild_lv = 1;
	nextexp = guild_nextexp(g->guild_lv);

	// Consume guild exp and increase guild level
	while(g->exp >= nextexp && nextexp > 0){	//fixed guild exp overflow [Kevin]
		g->exp-=nextexp;
		g->guild_lv++;
		g->skill_point++;
		nextexp = guild_nextexp(g->guild_lv);
	}

	// Save next exp step
	g->next_exp = nextexp;

	// Set the max number of members, Guild Extention skill - currently adds 6 to max per skill lv.
	g->max_member = 16 + guild_checkskill(g, GD_EXTENSION) * 6;
	if(g->max_member > MAX_GUILD)
	{
		ShowError("Guild %d:%s has capacity for too many guild members (%d), max supported is %d\n", g->guild_id, g->name, g->max_member, MAX_GUILD);
		g->max_member = MAX_GUILD;
	}

	// Compute the guild average level level
	g->average_lv=0;
	g->connect_member=0;
	for(i=c=0;i<g->max_member;i++)
	{
		if(g->member[i].account_id>0)
		{
			if (g->member[i].lv >= 0)
			{
				g->average_lv+=g->member[i].lv;
				c++;
			}
			else
			{
				ShowWarning("Guild %d:%s, member %d:%s has an invalid level %d\n", g->guild_id, g->name, g->member[i].char_id, g->member[i].name, g->member[i].lv);
			}

			if(g->member[i].online)
				g->connect_member++;
		}
	}
	if(c)
		g->average_lv /= c;

	// Check if guild stats has change
	if(g->max_member != before.max_member || g->guild_lv != before.guild_lv || g->skill_point != before.skill_point	)
	{
		g->save_flag |= GS_LEVEL;
		mapif_guild_info(-1,g);
		return 1;
	}

	return 0;
}

//-------------------------------------------------------------------
// Packet sent to map server

int mapif_guild_created(int fd,int account_id,struct guild *g)
{
	WFIFOHEAD(fd, 10);
	WFIFOW(fd,0)=0x3830;
	WFIFOL(fd,2)=account_id;
	if(g != NULL)
	{
		WFIFOL(fd,6)=g->guild_id;
		ShowInfo("int_guild: Guild created (%d - %s)\n",g->guild_id,g->name);
	} else
		WFIFOL(fd,6)=0;

	WFIFOSET(fd,10);
	return 0;
}
// Guild not found
int mapif_guild_noinfo(int fd,int guild_id)
{
	unsigned char buf[12];
	WBUFW(buf,0)=0x3831;
	WBUFW(buf,2)=8;
	WBUFL(buf,4)=guild_id;
	ShowWarning("int_guild: info not found %d\n",guild_id);
	if(fd<0)
		mapif_sendall(buf,8);
	else
		mapif_send(fd,buf,8);
	return 0;
}

// Send guild info
int mapif_guild_info(int fd,struct guild *g)
{
	unsigned char buf[8+sizeof(struct guild)];
	WBUFW(buf,0)=0x3831;
	WBUFW(buf,2)=4+sizeof(struct guild);
	memcpy(buf+4,g,sizeof(struct guild));
	if(fd<0)
		mapif_sendall(buf,WBUFW(buf,2));
	else
		mapif_send(fd,buf,WBUFW(buf,2));
	return 0;
}

// ACK member add
int mapif_guild_memberadded(int fd,int guild_id,int account_id,int char_id,int flag)
{
	WFIFOHEAD(fd, 15);
	WFIFOW(fd,0)=0x3832;
	WFIFOL(fd,2)=guild_id;
	WFIFOL(fd,6)=account_id;
	WFIFOL(fd,10)=char_id;
	WFIFOB(fd,14)=flag;
	WFIFOSET(fd,15);
	return 0;
}

// ACK member leave
int mapif_guild_leaved(int guild_id,int account_id,int char_id,int flag, const char *name, const char *mes)
{
	unsigned char buf[55+NAME_LENGTH];
	WBUFW(buf, 0)=0x3834;
	WBUFL(buf, 2)=guild_id;
	WBUFL(buf, 6)=account_id;
	WBUFL(buf,10)=char_id;
	WBUFB(buf,14)=flag;
	memcpy(WBUFP(buf,15),mes,40);
	memcpy(WBUFP(buf,55),name,NAME_LENGTH);
	mapif_sendall(buf,55+NAME_LENGTH);
	ShowInfo("int_guild: guild leaved (%d - %d: %s - %s)\n",guild_id,account_id,name,mes);
	return 0;
}

// Send short member's info
int mapif_guild_memberinfoshort(struct guild *g,int idx)
{
	unsigned char buf[19];
	WBUFW(buf, 0)=0x3835;
	WBUFL(buf, 2)=g->guild_id;
	WBUFL(buf, 6)=g->member[idx].account_id;
	WBUFL(buf,10)=g->member[idx].char_id;
	WBUFB(buf,14)=(unsigned char)g->member[idx].online;
	WBUFW(buf,15)=g->member[idx].lv;
	WBUFW(buf,17)=g->member[idx].class_;
	mapif_sendall(buf,19);
	return 0;
}

// Send guild broken
int mapif_guild_broken(int guild_id,int flag)
{
	unsigned char buf[7];
	WBUFW(buf,0)=0x3836;
	WBUFL(buf,2)=guild_id;
	WBUFB(buf,6)=flag;
	mapif_sendall(buf,7);
	ShowInfo("int_guild: Guild broken (%d)\n",guild_id);
	return 0;
}

// Send guild message
int mapif_guild_message(int guild_id,int account_id,char *mes,int len, int sfd)
{
	unsigned char buf[512];
	if (len > 500)
		len = 500;
	WBUFW(buf,0)=0x3837;
	WBUFW(buf,2)=len+12;
	WBUFL(buf,4)=guild_id;
	WBUFL(buf,8)=account_id;
	memcpy(WBUFP(buf,12),mes,len);
	mapif_sendallwos(sfd, buf,len+12);
	return 0;
}

// Send basic info
int mapif_guild_basicinfochanged(int guild_id,int type,const void *data,int len)
{
	unsigned char buf[2048];
	if (len > 2038)
		len = 2038;
	WBUFW(buf, 0)=0x3839;
	WBUFW(buf, 2)=len+10;
	WBUFL(buf, 4)=guild_id;
	WBUFW(buf, 8)=type;
	memcpy(WBUFP(buf,10),data,len);
	mapif_sendall(buf,len+10);
	return 0;
}

// Send member info
int mapif_guild_memberinfochanged(int guild_id,int account_id,int char_id, int type,const void *data,int len)
{
	unsigned char buf[2048];
	if (len > 2030)
		len = 2030;
	WBUFW(buf, 0)=0x383a;
	WBUFW(buf, 2)=len+18;
	WBUFL(buf, 4)=guild_id;
	WBUFL(buf, 8)=account_id;
	WBUFL(buf,12)=char_id;
	WBUFW(buf,16)=type;
	memcpy(WBUFP(buf,18),data,len);
	mapif_sendall(buf,len+18);
	return 0;
}

// ACK guild skill up
int mapif_guild_skillupack(int guild_id,int skill_num,int account_id)
{
	unsigned char buf[14];
	WBUFW(buf, 0)=0x383c;
	WBUFL(buf, 2)=guild_id;
	WBUFL(buf, 6)=skill_num;
	WBUFL(buf,10)=account_id;
	mapif_sendall(buf,14);
	return 0;
}

// ACK guild alliance
int mapif_guild_alliance(int guild_id1,int guild_id2,int account_id1,int account_id2,
	int flag,const char *name1,const char *name2)
{
	unsigned char buf[19+2*NAME_LENGTH];
	WBUFW(buf, 0)=0x383d;
	WBUFL(buf, 2)=guild_id1;
	WBUFL(buf, 6)=guild_id2;
	WBUFL(buf,10)=account_id1;
	WBUFL(buf,14)=account_id2;
	WBUFB(buf,18)=flag;
	memcpy(WBUFP(buf,19),name1,NAME_LENGTH);
	memcpy(WBUFP(buf,19+NAME_LENGTH),name2,NAME_LENGTH);
	mapif_sendall(buf,19+2*NAME_LENGTH);
	return 0;
}

// Send a guild position desc
int mapif_guild_position(struct guild *g,int idx)
{
	unsigned char buf[12 + sizeof(struct guild_position)];
	WBUFW(buf,0)=0x383b;
	WBUFW(buf,2)=sizeof(struct guild_position)+12;
	WBUFL(buf,4)=g->guild_id;
	WBUFL(buf,8)=idx;
	memcpy(WBUFP(buf,12),&g->position[idx],sizeof(struct guild_position));
	mapif_sendall(buf,WBUFW(buf,2));
	return 0;
}

// Send the guild notice
int mapif_guild_notice(struct guild *g)
{
	unsigned char buf[256];
	WBUFW(buf,0)=0x383e;
	WBUFL(buf,2)=g->guild_id;
	memcpy(WBUFP(buf,6),g->mes1,60);
	memcpy(WBUFP(buf,66),g->mes2,120);
	mapif_sendall(buf,186);
	return 0;
}

// Send emblem data
int mapif_guild_emblem(struct guild *g)
{
	unsigned char buf[12 + sizeof(g->emblem_data)];
	WBUFW(buf,0)=0x383f;
	WBUFW(buf,2)=g->emblem_len+12;
	WBUFL(buf,4)=g->guild_id;
	WBUFL(buf,8)=g->emblem_id;
	memcpy(WBUFP(buf,12),g->emblem_data,g->emblem_len);
	mapif_sendall(buf,WBUFW(buf,2));
	return 0;
}

int mapif_guild_master_changed(struct guild *g, int aid, int cid)
{
	unsigned char buf[14];
	WBUFW(buf,0)=0x3843;
	WBUFL(buf,2)=g->guild_id;
	WBUFL(buf,6)=aid;
	WBUFL(buf,10)=cid;
	mapif_sendall(buf,14);
	return 0;
}

int mapif_guild_castle_dataload(int castle_id,int index,int value)      // <Agit>
{
	unsigned char buf[9];
	WBUFW(buf, 0)=0x3840;
	WBUFW(buf, 2)=castle_id;
	WBUFB(buf, 4)=index;
	WBUFL(buf, 5)=value;
	mapif_sendall(buf,9);
	return 0;
}

int mapif_guild_castle_datasave(int castle_id,int index,int value)      // <Agit>
{
	unsigned char buf[9];
	WBUFW(buf, 0)=0x3841;
	WBUFW(buf, 2)=castle_id;
	WBUFB(buf, 4)=index;
	WBUFL(buf, 5)=value;
	mapif_sendall(buf,9);
	return 0;
}

int mapif_guild_castle_alldataload(int fd) {
	struct guild_castle* gc = (struct guild_castle *)aMalloc(sizeof(struct guild_castle));
	int i, len = 4;
	WFIFOHEAD(fd, len + MAX_GUILDCASTLE*sizeof(struct guild_castle));
	WFIFOW(fd,0) = 0x3842;
	sprintf(tmp_sql,"SELECT * FROM `%s` ORDER BY `castle_id`", guild_castle_db);
	if(guild_sql(tmp_sql) ) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}
	sql_res = mysql_store_result(&mysql_handle);
	if (sql_res) {
		for(i = 0; ((sql_row = mysql_fetch_row(sql_res)) && i < MAX_GUILDCASTLE); i++) {
			memset(gc, 0, sizeof(struct guild_castle));
			gc->castle_id = atoi(sql_row[0]);
			gc->guild_id =  atoi(sql_row[1]);
			gc->economy = atoi(sql_row[2]);
			gc->defense = atoi(sql_row[3]);
			gc->triggerE = atoi(sql_row[4]);
			gc->triggerD = atoi(sql_row[5]);
			gc->nextTime = atoi(sql_row[6]);
			gc->payTime = atoi(sql_row[7]);
			gc->createTime = atoi(sql_row[8]);
			gc->visibleC = atoi(sql_row[9]);
			gc->guardian[0].visible = atoi(sql_row[10]);
			gc->guardian[1].visible = atoi(sql_row[11]);
			gc->guardian[2].visible = atoi(sql_row[12]);
			gc->guardian[3].visible = atoi(sql_row[13]);
			gc->guardian[4].visible = atoi(sql_row[14]);
			gc->guardian[5].visible = atoi(sql_row[15]);
			gc->guardian[6].visible = atoi(sql_row[16]);
			gc->guardian[7].visible = atoi(sql_row[17]);
			gc->guardian[0].hp = atoi(sql_row[18]);
			gc->guardian[1].hp = atoi(sql_row[19]);
			gc->guardian[2].hp = atoi(sql_row[20]);
			gc->guardian[3].hp = atoi(sql_row[21]);
			gc->guardian[4].hp = atoi(sql_row[22]);
			gc->guardian[5].hp = atoi(sql_row[23]);
			gc->guardian[6].hp = atoi(sql_row[24]);
			gc->guardian[7].hp = atoi(sql_row[25]);
			memcpy(WFIFOP(fd,len), gc, sizeof(struct guild_castle));
			len += sizeof(struct guild_castle);
		}
		mysql_free_result(sql_res);
	}
	WFIFOW(fd,2) = len;
	WFIFOSET(fd,len);
	
	aFree(gc);

	return 0;
}


//-------------------------------------------------------------------
// Packet received from map server


// [cread] A new guild gets its id on the read pool (the save lanes must not wait for the queued guild writes, which
// wait for the rows they hold). Until it has it, its name is kept here: no second one gets it.
struct guild_new {
	struct guild_new* next;
	int fd, account_id, result;	// result: the new id, 0 = the name is taken, -1 = DB error
	unsigned int conn;
	int master_account;
	struct guild* g;
};
static struct guild_new* guilds_new = NULL;

static void guild_new_work(MYSQL* conn, void* ctx)
{
	struct guild_new* n = (struct guild_new*)ctx;
	const struct guild* g = n->g;
	char q[1024], t_name[NAME_LENGTH*2], t_master[NAME_LENGTH*2];
	MYSQL_RES* res;
	struct csql c = { 0 };
	int taken;

	n->result = -1;
	if (conn == NULL || !inter_write_sync_any(30)) // [dbasync] a guild broken just now: its row goes first
		return;
	jstrescapecpy(t_name, (char*)g->name);
	jstrescapecpy(t_master, (char*)g->master);
	c.h = conn;
	c.buf = q;
	c.capture = 1;
	sprintf(q, "SELECT `guild_id` FROM `%s` WHERE `name`='%s' LIMIT 1", guild_db, t_name);
	if ((res = CSQL_SELECT(&c)) == NULL)
		return;
	taken = mysql_num_rows(res) > 0;
	mysql_free_result(res);
	if (taken) {
		n->result = 0;
		return;
	}
	sprintf(q, "INSERT INTO `%s` (`name`,`master`,`guild_lv`,`max_member`,`average_lv`,`char_id`) VALUES ('%s', '%s', '%d', '%d', '%d', '%d')",
		guild_db, t_name, t_master, g->guild_lv, g->max_member, g->average_lv, g->member[0].char_id);
	taken = csql_insert_id(&c, guild_db, "guild_id");
	n->result = taken > 0 ? taken : -1;
}

static void guild_new_done(void* ctx)
{
	struct guild_new *n = (struct guild_new*)ctx, **p;
	struct guild* g = n->g;
	int alive = cread_conn_alive(n->fd, n->conn);

	for (p = &guilds_new; *p != n; p = &(*p)->next);
	*p = n->next;
	if (n->result > 0) {
		g->guild_id = n->result;
		inter_guild_tosql(g, GS_POSITION|GS_SKILL|GS_MEMBER);
		ShowInfo("Created Guild %d - %s (Guild Master: %s)\n", g->guild_id, g->name, g->master);
		idb_put(guild_db_, g->guild_id, g); //Add to cache
		if (alive) {
			mapif_guild_created(n->fd, n->account_id, g);
			mapif_guild_info(n->fd, g);
		}
		if (log_inter)
			inter_log("guild %s (id=%d) created by master %s (id=%d)" RETCODE, g->name, g->guild_id, g->master, n->master_account);
	} else {
		if (n->result == 0)
			ShowInfo("int_guild: guild with same name exists [%s]\n", g->name);
		else
			ShowError("Failed to create Guild %s (Guild Master: %s)\n", g->name, g->master);
		if (alive)
			mapif_guild_created(n->fd, n->account_id, NULL);
		aFree(g);
	}
	aFree(n);
}

static void guild_create(int fd, int account_id, struct guild* g, const struct guild_member* master)
{
	struct guild_new* n;
	for (n = guilds_new; n != NULL; n = n->next)
		if (strcmpi(n->g->name, g->name) == 0 || n->g->member[0].char_id == master->char_id) {
			mapif_guild_created(fd, account_id, NULL);
			aFree(g);
			return;
		}
	n = (struct guild_new*)aCalloc(1, sizeof(struct guild_new));
	n->fd = fd;
	n->conn = cread_conn(fd);
	n->account_id = account_id;
	n->master_account = master->account_id;
	n->g = g;
	n->next = guilds_new;
	guilds_new = n;
	if (inter_write_threaded())
		cread_task(CREAD_TASK_CREATE, n, guild_new_work, guild_new_done);
	else {
		guild_new_work(csql_main()->h, n);
		guild_new_done(n);
	}
}

// Mhv
int mapif_parse_CreateGuild(int fd,int account_id,char *name,struct guild_member *master)
{
	struct guild *g;
	int i=0;
	char gname[NAME_LENGTH];
	// The 24-byte name comes from the client's packet and need not end in a NUL: everything below (the escaping
	// into 48-byte buffers above all) reads up to one, so cut it to 23 characters here.
	safestrncpy(gname, name, NAME_LENGTH);
	name = gname;
#ifdef NOISY
	ShowInfo("Creating Guild (%s)\n", name);
#endif
	// Check Authorised letters/symbols in the name of the character
	if (char_name_option == 1) { // only letters/symbols in char_name_letters are authorised
		for (i = 0; i < NAME_LENGTH && name[i]; i++)
			if (strchr(char_name_letters, name[i]) == NULL) {
				mapif_guild_created(fd,account_id,NULL);
				return 0;
			}
	} else if (char_name_option == 2) { // letters/symbols in char_name_letters are forbidden
		for (i = 0; i < NAME_LENGTH && name[i]; i++)
			if (strchr(char_name_letters, name[i]) != NULL) {
				mapif_guild_created(fd,account_id,NULL);
				return 0;
			}
	}

	g = (struct guild *)aMalloc(sizeof(struct guild));
	memset(g,0,sizeof(struct guild));

	memcpy(g->name,name,NAME_LENGTH);
	memcpy(g->master,master->name,NAME_LENGTH);
	memcpy(&g->member[0],master,sizeof(struct guild_member));
	g->member[0].modified = GS_MEMBER_MODIFIED;

	// Set default positions. Marked modified so the create below writes them: unwritten, they came back from
	// the DB as mode 0 after a restart and the master could no longer invite or expel.
	g->position[0].mode=0x11;
	strcpy(g->position[0].name,"GuildMaster");
	strcpy(g->position[MAX_GUILDPOSITION-1].name,"Newbie");
	for(i=1;i<MAX_GUILDPOSITION-1;i++)
		sprintf(g->position[i].name,"Position %d",i+1);
	for(i=0;i<MAX_GUILDPOSITION;i++)
		g->position[i].modified = GS_POSITION_MODIFIED;

	// Initialize guild property
	g->max_member=16;
	g->average_lv=master->lv;
	for(i=0;i<MAX_GUILDSKILL;i++)
		g->skill[i].id=i + GD_SKILLBASE;
	guild_create(fd, account_id, g, master);
	return 0;
}

// [cread] fd: the map-server that asked for the guild (0x3031); CREAD_NO_FD: the character a came (b 0) or went (b 1).
static void guild_read_reply(int fd, int a, int b, int kind, const void* data)
{
	const struct cread_guild* r = (const struct cread_guild*)data; // first member: the guild, from memory or as read
	int guild_id = r->g.guild_id;
	struct guild* g = guild_id > 0 ? (struct guild*)idb_get(guild_db_, guild_id) : NULL;
	if (fd == CREAD_NO_FD) {
		if (g == NULL)
			ShowError("Character %d's guild not found!\n", a);
		else if (char_is_online(a)) // as it is now: it may have come or left while the guild was read
			guild_char_online(g, a);
		else
			guild_char_offline(g, a);
	} else if (g == NULL)
		mapif_guild_noinfo(fd, b);
	else if (!guild_calcinfo(g))
		mapif_guild_info(fd, g);
}

static void guild_read_register(void)
{
	struct cread_def d = { "guild", sizeof(struct cread_guild), 30, guild_read_work, guild_newest, guild_read_reply, guild_read_loaded, NULL };
	if (inter_write_threaded())
		cread_register(CREAD_GUILD, &d);
}

// Return guild info to client
int mapif_parse_GuildInfo(int fd,int guild_id)
{
	struct guild * g;
	if (guild_id > 0 && cread_request(CREAD_GUILD, guild_id, fd, 0, guild_id))
		return 0; // [cread] guild_read_reply
	g = inter_guild_fromsql(guild_id); //We use this because on start-up the info of castle-owned guilds is requied. [Skotlex]
	if(g)
	{
		if (!guild_calcinfo(g))
			mapif_guild_info(fd,g);
	}
	else if (!guild_load_failed) // on a DB error the map-server would drop the members' guild
		mapif_guild_noinfo(fd,guild_id); // Failed to load info
	return 0;
}

// Add member to guild
int mapif_parse_GuildAddMember(int fd,int guild_id,struct guild_member *m)
{
	struct guild * g;
	int i;

	g = inter_guild_fromsql(guild_id);
	if(g==NULL){
		// Failed to add
		mapif_guild_memberadded(fd,guild_id,m->account_id,m->char_id,1);
		return 0;
	}

	// Find an empty slot
	for(i=0;i<g->max_member;i++)
	{
		if(g->member[i].account_id==0)
		{
			memcpy(&g->member[i],m,sizeof(struct guild_member));
			g->member[i].modified = (GS_MEMBER_NEW | GS_MEMBER_MODIFIED);
			mapif_guild_memberadded(fd,guild_id,m->account_id,m->char_id,0);
			if (!guild_calcinfo(g)) //Send members if it was not invoked.
				mapif_guild_info(-1,g);

			g->save_flag |= GS_MEMBER;
			if (g->save_flag&GS_REMOVE)
				g->save_flag&=~GS_REMOVE;
			return 0;
		}
	}

	// Failed to add
	mapif_guild_memberadded(fd,guild_id,m->account_id,m->char_id,1);
	return 0;
}

// Delete member from guild
int mapif_parse_GuildLeave(int fd,int guild_id,int account_id,int char_id,int flag,const char *mes)
{
	struct guild * g = inter_guild_fromsql(guild_id);

	if(g){
		int i;
		// Find the member
		for(i=0;i<g->max_member;i++){
			if( g->member[i].account_id==account_id && g->member[i].char_id==char_id)
			{
				if(flag)
				{
					// Write expulsion reason
					int j;
					// Find an empty slot
					for(j=0;j<MAX_GUILDEXPULSION;j++){
						if(g->expulsion[j].account_id==0)
							break;
					}
					// Expulsion list is full, flush the oldest one
					if(j==MAX_GUILDEXPULSION){
						for(j=0;j<MAX_GUILDEXPULSION-1;j++)
							g->expulsion[j]=g->expulsion[j+1];
						j=MAX_GUILDEXPULSION-1;
					}
					// Save the expulsion
					g->expulsion[j].account_id=account_id;
					strncpy(g->expulsion[j].acc,"dummy",NAME_LENGTH);
					memcpy(g->expulsion[j].name,g->member[i].name,NAME_LENGTH);
					memcpy(g->expulsion[j].mes,mes,40);
					g->expulsion[j].mes[39] = '\0'; // the reason is 40 raw bytes from the client
				}

				mapif_guild_leaved(guild_id,account_id,char_id,flag,g->member[i].name,mes);
				inter_guild_removemember_tosql(g->member[i].account_id,g->member[i].char_id);

				memset(&g->member[i],0,sizeof(struct guild_member));

				if(!guild_check_empty(g)) {
					break;
				}
				//Guild empty? break it.	
				mapif_parse_BreakGuild(-1,guild_id); //Break the guild.
				return 0;
			}
		}
		//Update member info.
		if (!guild_calcinfo(g))
			mapif_guild_info(fd,g);
		g->save_flag |= GS_EXPULSION;
	}else if (!guild_load_failed) {
		// Unknown guild, just update the player
		sprintf(tmp_sql, "UPDATE `%s` SET `guild_id`='0' WHERE `account_id`='%d' AND `char_id`='%d'",char_db, account_id,char_id);
		if(guild_sql(tmp_sql) ) {
			ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
			ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		}
		/* mapif_guild_leaved(guild_id,account_id,char_id,flag,g->member[i].name,mes);	*/
	}

	return 0;
}

// Change member info
int mapif_parse_GuildChangeMemberInfoShort(int fd,int guild_id,
	int account_id,int char_id,int online,int lv,int class_)
{
	// Could speed up by manipulating only guild_member
	struct guild * g;
	int i,alv,c;
	int prev_count;

	g = inter_guild_fromsql(guild_id);
	if(g==NULL)
		return 0;
	
	prev_count = g->connect_member;
	g->connect_member=0;

	for(i=0,alv=0,c=0;i<g->max_member;i++)
	{
		// Found the member
		if(g->member[i].account_id==account_id && g->member[i].char_id==char_id)
		{
			g->member[i].online=online;
			g->member[i].lv=lv;
			g->member[i].class_=class_;
			g->member[i].modified = GS_MEMBER_MODIFIED;
			mapif_guild_memberinfoshort(g,i);
		}
		if( g->member[i].account_id>0 )
		{
			if (g->member[i].lv > 0)
			{
				alv+=g->member[i].lv;
				c++;
			}
			else
			{
				ShowWarning("Guild %d:%s, member %d:%s has an invalid level %d\n", g->guild_id, g->name, g->member[i].char_id, g->member[i].name, g->member[i].lv);
			}
		}
		if( g->member[i].online )
			g->connect_member++;
	}

	if (c)
	{
		alv = alv/c;
		if (g->connect_member != prev_count || g->average_lv != alv)
		{
			g->average_lv=alv;
			g->save_flag |= GS_CONNECT;
		}
		if (g->save_flag & GS_REMOVE)
			g->save_flag &= ~GS_REMOVE;
	}
	g->save_flag |= GS_MEMBER; //Update guild member data
	return 0;
}

// BreakGuild
int mapif_parse_BreakGuild(int fd,int guild_id)
{
	struct guild * g;
	int i;

	g = inter_guild_fromsql(guild_id);
	if(g==NULL)
		return 0;

	// Delete guild from sql
	//printf("- Delete guild %d from guild\n",guild_id);
	sprintf(tmp_sql, "DELETE FROM `%s` WHERE `guild_id`='%d'",guild_db, guild_id);
	if(guild_sql(tmp_sql) ) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	sprintf(tmp_sql,"DELETE FROM `%s` WHERE `guild_id` = '%d'", guild_member_db, guild_id);
	if (guild_sql(tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	sprintf(tmp_sql,"DELETE FROM `%s` WHERE `guild_id` = '%d'", guild_castle_db, guild_id);
	if (guild_sql(tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	for (i = 0; i < MAX_GUILDCASTLE; i++)
		if (castles[i].guild_id == guild_id)
			castles[i].castle_id = -1; // read again: the cached castle still belonged to the broken guild

	inter_guild_storage_delete(guild_id); // with a save of it that is queued or failed (it would write the items back)

	sprintf(tmp_sql,"DELETE FROM `%s` WHERE `guild_id` = '%d' OR `alliance_id` = '%d'", guild_alliance_db, guild_id, guild_id);
	if (guild_sql(tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	sprintf(tmp_sql,"DELETE FROM `%s` WHERE `guild_id` = '%d'", guild_position_db, guild_id);
	if (guild_sql(tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	sprintf(tmp_sql,"DELETE FROM `%s` WHERE `guild_id` = '%d'", guild_skill_db, guild_id);
	if (guild_sql(tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	sprintf(tmp_sql,"DELETE FROM `%s` WHERE `guild_id` = '%d'", guild_expulsion_db, guild_id);
	if (guild_sql(tmp_sql)) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	//printf("- Update guild %d of char\n",guild_id);
	sprintf(tmp_sql, "UPDATE `%s` SET `guild_id`='0' WHERE `guild_id`='%d'",char_db, guild_id);
	if(guild_sql(tmp_sql) ) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
	}

	mapif_guild_broken(guild_id,0);
	
	if(log_inter)
		inter_log("guild %s (id=%d) broken" RETCODE,g->name,guild_id);

	//Remove the guild from memory. [Skotlex]
	idb_remove(guild_db_, guild_id);
	cread_touch(CREAD_GUILD, guild_id); // [cread]
	return 0;
}

// Forward Guild message to others map servers
int mapif_parse_GuildMessage(int fd,int guild_id,int account_id,char *mes,int len)
{
	return mapif_guild_message(guild_id,account_id,mes,len, fd);
}

// Modification of the guild
int mapif_parse_GuildBasicInfoChange(int fd,int guild_id,int type,const char *data,int len)
{
	struct guild * g;
	short dw=*((short *)data);
	g = inter_guild_fromsql(guild_id);
	if(g==NULL)
		return 0;

	switch(type)
	{
		case GBI_GUILDLV:
			ShowDebug("GBI_GUILDLV\n");
			if(dw>0 && g->guild_lv+dw<=50)
			{
				g->guild_lv+=dw;
				g->skill_point+=dw;
			}
			else if(dw<0 && g->guild_lv+dw>=1)
				g->guild_lv+=dw;
			mapif_guild_info(-1,g);
			g->save_flag |= GS_LEVEL;
			return 0;
		default:
			ShowError("int_guild: GuildBasicInfoChange: Unknown type %d\n",type);
			break;
	}
	mapif_guild_basicinfochanged(guild_id,type,data,len);
	return 0;
}

// Modification of the guild
int mapif_parse_GuildMemberInfoChange(int fd,int guild_id,int account_id,int char_id,
	int type,const char *data,int len)
{
	// Could make some improvement in speed, because only change guild_member
	int i;
	struct guild * g;

	g = inter_guild_fromsql(guild_id);
	if(g==NULL)
		return 0;

	// Search the member
	for(i=0;i<g->max_member;i++)
		if(	g->member[i].account_id==account_id &&
			g->member[i].char_id==char_id )
				break;

	// Not Found
	if(i==g->max_member){
		ShowWarning("int_guild: GuildMemberChange: Not found %d,%d in guild (%d - %s)\n",
			account_id,char_id,guild_id,g->name);
		return 0;
	}

	switch(type)
	{
		case GMI_POSITION:
		  {
			int pos = *((int *)data);
			//Untrusted (client-controlled): a bad position is later used as a
			//g->position[] subscript on the map side -> reject out-of-range.
			if( pos < 0 || pos >= MAX_GUILDPOSITION )
				break;
			g->member[i].position=pos;
			g->member[i].modified = GS_MEMBER_MODIFIED;
			mapif_guild_memberinfochanged(guild_id,account_id,char_id,type,data,len);
			g->save_flag |= GS_MEMBER;
			break;
		  }
		case GMI_EXP:
		{	// EXP
			unsigned int exp, old_exp=g->member[i].exp;
			g->member[i].exp=*((unsigned int *)data);
			g->member[i].modified = GS_MEMBER_MODIFIED;
			if (g->member[i].exp > old_exp)
			{
				exp = g->member[i].exp - old_exp;

				// Compute gained exp
				if (guild_exp_rate != 100)
					exp = exp*guild_exp_rate/100;

				// Update guild exp
				if (exp > UINT_MAX - g->exp)
					g->exp = UINT_MAX;
				else
					g->exp+=exp;

				guild_calcinfo(g);
				mapif_guild_basicinfochanged(guild_id,GBI_EXP,&g->exp,4);
				g->save_flag |= GS_LEVEL;
			}
			mapif_guild_memberinfochanged(guild_id,account_id,char_id,type,data,len);
			g->save_flag |= GS_MEMBER;
			break;
		}
		case GMI_HAIR:
		{
			g->member[i].hair=*((int *)data);
			g->member[i].modified = GS_MEMBER_MODIFIED;
			mapif_guild_memberinfochanged(guild_id,account_id,char_id,type,data,len);
			g->save_flag |= GS_MEMBER; //Save new data.
			break;
		}
		case GMI_HAIR_COLOR:
		{
			g->member[i].hair_color=*((int *)data);
			g->member[i].modified = GS_MEMBER_MODIFIED;
			mapif_guild_memberinfochanged(guild_id,account_id,char_id,type,data,len);
			g->save_flag |= GS_MEMBER; //Save new data.
			break;
		}
		case GMI_GENDER:
		{
			g->member[i].gender=*((int *)data);
			g->member[i].modified = GS_MEMBER_MODIFIED;
			mapif_guild_memberinfochanged(guild_id,account_id,char_id,type,data,len);
			g->save_flag |= GS_MEMBER; //Save new data.
			break;
		}
		case GMI_CLASS:
		{
			g->member[i].class_=*((int *)data);
			g->member[i].modified = GS_MEMBER_MODIFIED;
			mapif_guild_memberinfochanged(guild_id,account_id,char_id,type,data,len);
			g->save_flag |= GS_MEMBER; //Save new data.
			break;
		}
		case GMI_LEVEL:
		{
			g->member[i].lv=*((int *)data);
			g->member[i].modified = GS_MEMBER_MODIFIED;
			mapif_guild_memberinfochanged(guild_id,account_id,char_id,type,data,len);
			g->save_flag |= GS_MEMBER; //Save new data.
			break;
		}
		default:
		  ShowError("int_guild: GuildMemberInfoChange: Unknown type %d\n",type);
		  break;
	}
	return 0;
}

int inter_guild_sex_changed(int guild_id,int account_id,int char_id, int gender)
{
	unsigned char p[22];
	WBUFW(p,0) = 0x303A;
	WBUFW(p,2) = sizeof(p);
	WBUFL(p,4) = guild_id;
	WBUFL(p,8) = account_id;
	WBUFL(p,12) = char_id;
	WBUFW(p,16) = GMI_GENDER;
	WBUFL(p,18) = gender;
	guild_packet_take(0, guild_id, 0, sizeof(p), p);
	return 0;
}

// Change a position desc
int mapif_parse_GuildPosition(int fd,int guild_id,int idx,struct guild_position *p)
{
	// Could make some improvement in speed, because only change guild_position
	struct guild * g;

	g = inter_guild_fromsql(guild_id);
	if(g==NULL || idx<0 || idx>=MAX_GUILDPOSITION)
		return 0;

	memcpy(&g->position[idx],p,sizeof(struct guild_position));
	mapif_guild_position(g,idx);
	g->position[idx].modified = GS_POSITION_MODIFIED;
	g->save_flag |= GS_POSITION; // Change guild_position
	return 0;
}

// Guild Skill UP
int mapif_parse_GuildSkillUp(int fd,int guild_id,int skill_num,int account_id,int max)
{
	struct guild * g;
	int idx = skill_num - GD_SKILLBASE;

	g = inter_guild_fromsql(guild_id);
	if(g == NULL || idx < 0 || idx >= MAX_GUILDSKILL)
		return 0;

	if(g->skill_point>0 && g->skill[idx].id>0 && g->skill[idx].lv<max )
	{
		g->skill[idx].lv++;
		g->skill_point--;
		if (!guild_calcinfo(g))
			mapif_guild_info(-1,g);
		mapif_guild_skillupack(guild_id,skill_num,account_id);
		g->save_flag |= (GS_LEVEL|GS_SKILL); // Change guild & guild_skill
	}
	return 0;
}

//Manual deletion of an alliance when partnering guild does not exists. [Skotlex]
static int mapif_parse_GuildDeleteAlliance(struct guild *g, int guild_id, int account_id1, int account_id2, int flag)
{
	int i;
	char name[NAME_LENGTH];
	for(i=0;i<MAX_GUILDALLIANCE;i++)
		if(g->alliance[i].guild_id == guild_id)
		{
			strcpy(name, g->alliance[i].name);
			g->alliance[i].guild_id=0;
			break;
		}
	if (i == MAX_GUILDALLIANCE)
		return -1;
	
	mapif_guild_alliance(g->guild_id,guild_id,account_id1,account_id2,flag,g->name,name);
	g->save_flag |= GS_ALLIANCE;
	return 0;
}

// Alliance modification
int mapif_parse_GuildAlliance(int fd,int guild_id1,int guild_id2,
	int account_id1,int account_id2,int flag)
{
	// Could speed up
	struct guild *g[2];
	int j,i;
	g[0] = inter_guild_fromsql(guild_id1);
	g[1] = inter_guild_fromsql(guild_id2);
	if (g[1] == NULL && guild_load_failed)
		return 0; // a DB error, not a missing guild: don't remove the alliance

	if(g[0] && g[1]==NULL && (flag & GUILD_ALLIANCE_REMOVE)) //Requested to remove an alliance with a not found guild.
		return mapif_parse_GuildDeleteAlliance(g[0], guild_id2,	account_id1, account_id2, flag); //Try to do a manual removal of said guild.

	if(g[0]==NULL || g[1]==NULL)
		return 0;

	if(flag&GUILD_ALLIANCE_REMOVE)
	{
		// Remove alliance/opposition, in case of alliance, remove on both side
		for(i=0;i<2-(flag&GUILD_ALLIANCE_TYPE_MASK);i++)
		{
			for(j=0;j<MAX_GUILDALLIANCE;j++)
			{
				if(g[i]->alliance[j].guild_id == g[1-i]->guild_id && g[i]->alliance[j].opposition == (flag&GUILD_ALLIANCE_TYPE_MASK))
				{
						g[i]->alliance[j].guild_id=0;
						break;
				}
			}
		}
	}
	else
	{
		// Add alliance, in case of alliance, add on both side
		for(i=0;i<2-(flag&GUILD_ALLIANCE_TYPE_MASK);i++)
		{
			// Search an empty slot
			for(j=0;j<MAX_GUILDALLIANCE;j++)
			{
				if(g[i]->alliance[j].guild_id==0)
				{
					g[i]->alliance[j].guild_id=g[1-i]->guild_id;
					memcpy(g[i]->alliance[j].name,g[1-i]->name,NAME_LENGTH);
					// Set alliance type
					g[i]->alliance[j].opposition = flag&GUILD_ALLIANCE_TYPE_MASK;
					break;
				}
			}
		}
	}

	// Send on all map the new alliance/opposition
	mapif_guild_alliance(guild_id1,guild_id2,account_id1,account_id2,flag,g[0]->name,g[1]->name);

	// Mark the two guild to be saved
	g[0]->save_flag |= GS_ALLIANCE;
	g[1]->save_flag |= GS_ALLIANCE;
	return 0;
}

// Change guild message
int mapif_parse_GuildNotice(int fd,int guild_id,const char *mes1,const char *mes2)
{
	struct guild *g;

	g = inter_guild_fromsql(guild_id);
	if(g==NULL)
		return 0;

	memcpy(g->mes1,mes1,60);
	g->mes1[sizeof(g->mes1)-1] = '\0'; //the wire field is fixed-size and may not be NUL-terminated
	memcpy(g->mes2,mes2,120);
	g->mes2[sizeof(g->mes2)-1] = '\0';
	g->save_flag |= GS_MES;	//Change mes of guild
	return mapif_guild_notice(g);
}

int mapif_parse_GuildEmblem(int fd,int len,int guild_id,int dummy,const char *data)
{
	struct guild * g;

	g = inter_guild_fromsql(guild_id);
	if(g==NULL)
		return 0;

	if (len < 0)
		return 0; //malformed packet: don't over-read the RFIFO buffer
	if (len > (int)sizeof(g->emblem_data))
		len = sizeof(g->emblem_data);

	memcpy(g->emblem_data,data,len);
	g->emblem_len=len;
	g->emblem_id++;
	g->save_flag |= GS_EMBLEM;	//Change guild
	return mapif_guild_emblem(g);
}

int mapif_parse_GuildCastleDataLoad(int fd,int castle_id,int index)     // <Agit>
{
	struct guild_castle gc;
	if (!inter_guildcastle_fromsql(castle_id, &gc)) {
		return mapif_guild_castle_dataload(castle_id,0,0);
	}
	switch(index){
	case 1: return mapif_guild_castle_dataload(gc.castle_id,index,gc.guild_id); break;
	case 2: return mapif_guild_castle_dataload(gc.castle_id,index,gc.economy); break;
	case 3: return mapif_guild_castle_dataload(gc.castle_id,index,gc.defense); break;
	case 4: return mapif_guild_castle_dataload(gc.castle_id,index,gc.triggerE); break;
	case 5: return mapif_guild_castle_dataload(gc.castle_id,index,gc.triggerD); break;
	case 6: return mapif_guild_castle_dataload(gc.castle_id,index,gc.nextTime); break;
	case 7: return mapif_guild_castle_dataload(gc.castle_id,index,gc.payTime); break;
	case 8: return mapif_guild_castle_dataload(gc.castle_id,index,gc.createTime); break;
	case 9: return mapif_guild_castle_dataload(gc.castle_id,index,gc.visibleC); break;
	case 10:
	case 11:
	case 12:
	case 13:
	case 14:
	case 15:
	case 16:
	case 17:
		return mapif_guild_castle_dataload(gc.castle_id,index,gc.guardian[index-10].visible); break;
	case 18:
	case 19:
	case 20:
	case 21:
	case 22:
	case 23:
	case 24:
	case 25:
		return mapif_guild_castle_dataload(gc.castle_id,index,gc.guardian[index-18].hp); break;
	default:
		ShowError("mapif_parse_GuildCastleDataLoad ERROR!! (Not found index=%d)\n", index);
		return 0;
	}
}

int mapif_parse_GuildCastleDataSave(int fd,int castle_id,int index,int value)   // <Agit>
{
	struct guild_castle gc;
	if(!inter_guildcastle_fromsql(castle_id, &gc))
		return mapif_guild_castle_datasave(castle_id,index,value);

	switch(index){
	case 1:
		if( gc.guild_id!=value ){
			int gid=(value)?value:gc.guild_id;
			struct guild *g=idb_get(guild_db_, gid);
			if(log_inter)
				inter_log("guild %s (id=%d) %s castle id=%d" RETCODE,
					(g)?g->name:"??" ,gid, (value)?"occupy":"abandon", castle_id);
		}
		gc.guild_id = value;
		if(gc.guild_id == 0) {
			//Delete guardians.
			memset(&gc.guardian, 0, sizeof(gc.guardian));
		}
		break;
	case 2: gc.economy = value; break;
	case 3: gc.defense = value; break;
	case 4: gc.triggerE = value; break;
	case 5: gc.triggerD = value; break;
	case 6: gc.nextTime = value; break;
	case 7: gc.payTime = value; break;
	case 8: gc.createTime = value; break;
	case 9: gc.visibleC = value; break;
	case 10:
	case 11:
	case 12:
	case 13:
	case 14:
	case 15:
	case 16:
	case 17:
		gc.guardian[index-10].visible = value; break;
	case 18:
	case 19:
	case 20:
	case 21:
	case 22:
	case 23:
	case 24:
	case 25:
		gc.guardian[index-18].hp = value; break;	// end additions [Valaris]
	default:
		ShowError("mapif_parse_GuildCastleDataSave ERROR!! (Not found index=%d)\n", index);
		return 0;
	}
	inter_guildcastle_tosql(&gc);
	mapif_guild_castle_datasave(gc.castle_id,index,value);
	return 0;
}

int mapif_parse_GuildMasterChange(int fd, int guild_id, const char* name, int len)
{
	struct guild * g;
	struct guild_member gm;
	int pos;
	char gmname[NAME_LENGTH];

	g = inter_guild_fromsql(guild_id);

	if(g==NULL || len > NAME_LENGTH)
		return 0;

	// Find member (name). The map sends the name's length without the NUL: compare whole names, a prefix match
	// made "Alex" find "Alexander" (who became master while `master` read "Alex").
	safestrncpy(gmname, name, (len < NAME_LENGTH) ? len + 1 : NAME_LENGTH);
	for (pos = 0; pos < g->max_member && strcmp(g->member[pos].name, gmname); pos++);

	if (pos == g->max_member)
		return 0; //Character not found??

	// Switch current and old GM
	memcpy(&gm, &g->member[pos], sizeof (struct guild_member));
	memcpy(&g->member[pos], &g->member[0], sizeof(struct guild_member));
	memcpy(&g->member[0], &gm, sizeof(struct guild_member));

	// Switch positions
	g->member[pos].position = g->member[0].position;
	g->member[pos].modified = GS_MEMBER_MODIFIED;
	g->member[0].position = 0; //Position 0: guild Master.
	g->member[0].modified = GS_MEMBER_MODIFIED;

	safestrncpy(g->master, gmname, NAME_LENGTH);

	ShowInfo("int_guild: Guildmaster Changed to %s (Guild %d - %s)\n",g->master, guild_id, g->name);
	g->save_flag |= (GS_BASIC|GS_MEMBER); //Save main data and member data.
	return mapif_guild_master_changed(g, g->member[0].account_id, g->member[0].char_id);
}

// Mh`FbNv
int mapif_parse_GuildCheck(int fd,int guild_id,int account_id,int char_id)
{
	// What does this mean? Check if belong to another guild?
	return 0;
}

// map server M
// EPpPbg
// EpPbgf[^inter.cZbg
// EpPbg`FbNARFIFOSKIPoss
// EG[0(false)A1(true)
#define GUILD_CHAR_DELETED 1 // not a packet: inter_guild_char_deleted
static void guild_packet_read(int guild_id, int ok, void* arg);
static void inter_guild_run(int fd, const unsigned char* p)
{
	switch(RBUFW(p,0)){
	case 0x3031: mapif_parse_GuildInfo(fd,RBUFL(p,2)); break;
	case 0x3032: mapif_parse_GuildAddMember(fd,RBUFL(p,4),(struct guild_member *)RBUFP(p,8)); break;
	case 0x3033: mapif_parse_GuildMasterChange(fd,RBUFL(p,4),(const char*)RBUFP(p,8),RBUFW(p,2)-8); break;
	case 0x3034: mapif_parse_GuildLeave(fd,RBUFL(p,2),RBUFL(p,6),RBUFL(p,10),RBUFB(p,14),(const char*)RBUFP(p,15)); break;
	case 0x3035: mapif_parse_GuildChangeMemberInfoShort(fd,RBUFL(p,2),RBUFL(p,6),RBUFL(p,10),RBUFB(p,14),RBUFW(p,15),RBUFW(p,17)); break;
	case 0x3036: mapif_parse_BreakGuild(fd,RBUFL(p,2)); break;
	case 0x3039: mapif_parse_GuildBasicInfoChange(fd,RBUFL(p,4),RBUFW(p,8),(const char*)RBUFP(p,10),RBUFW(p,2)-10); break;
	case 0x303A: mapif_parse_GuildMemberInfoChange(fd,RBUFL(p,4),RBUFL(p,8),RBUFL(p,12),RBUFW(p,16),(const char*)RBUFP(p,18),RBUFW(p,2)-18); break;
	case 0x303B: mapif_parse_GuildPosition(fd,RBUFL(p,4),RBUFL(p,8),(struct guild_position *)RBUFP(p,12)); break;
	case 0x303C: mapif_parse_GuildSkillUp(fd,RBUFL(p,2),RBUFL(p,6),RBUFL(p,10),RBUFL(p,14)); break;
	case 0x303D: mapif_parse_GuildAlliance(fd,RBUFL(p,2),RBUFL(p,6),RBUFL(p,10),RBUFL(p,14),RBUFB(p,18)); break;
	case 0x303E: mapif_parse_GuildNotice(fd,RBUFL(p,2),(const char*)RBUFP(p,6),(const char*)RBUFP(p,66)); break;
	case 0x303F: mapif_parse_GuildEmblem(fd,RBUFW(p,2)-12,RBUFL(p,4),RBUFL(p,8),(const char*)RBUFP(p,12)); break;

	case GUILD_CHAR_DELETED: {
		struct guild* g = inter_guild_fromsql(RBUFL(p,2));
		if (g != NULL && g->member[0].account_id == (int)RBUFL(p,6) && g->member[0].char_id == (int)RBUFL(p,10))
			mapif_parse_BreakGuild(0, g->guild_id); // its master
		else
			inter_guild_leave(RBUFL(p,2), RBUFL(p,6), RBUFL(p,10));
		} break;
	}
}

// [cread] A packet for a guild that is not in memory waits until the read pool has it (S. 2026-12-29), then runs as if it
// came now. The packets of one guild keep their order.
struct guild_packet { int fd; unsigned int conn; int id[2], state[2]; unsigned char p[1]; }; // state: 0 not asked for, 1 asked, 2 read, 3 failed

static void guild_packet_go(struct guild_packet* w)
{
	int i;
	for (i = 0; i < 2; i++)
		if (w->id[i] > 0 && w->state[i] == 0 && idb_get(guild_db_, w->id[i]) == NULL) {
			w->state[i] = 1;
			cread_then(CREAD_GUILD, w->id[i], guild_packet_read, w);
			return;
		}
	guild_absent_num = 0;
	for (i = 0; i < 2; i++)
		if (w->state[i] >= 2) {
			guild_absent[guild_absent_num].id = w->id[i];
			guild_absent[guild_absent_num++].failed = w->state[i] == 3;
		}
	// the map-server that sent it is gone: fd 0, what is written there is never sent
	inter_guild_run(w->fd <= 0 || cread_conn_alive(w->fd, w->conn) ? w->fd : 0, w->p);
	guild_absent_num = 0;
	aFree(w);
}

static void guild_packet_read(int guild_id, int ok, void* arg)
{
	struct guild_packet* w = (struct guild_packet*)arg;
	int i = w->state[1] == 1;
	if (ok < 0) { // the server stops
		aFree(w);
		return;
	}
	w->state[i] = ok ? 2 : 3;
	guild_packet_go(w);
}

static void guild_packet_take(int fd, int id1, int id2, int len, const unsigned char* p)
{
	struct guild_packet* w;
	if (((id1 <= 0 || idb_get(guild_db_, id1)) && (id2 <= 0 || idb_get(guild_db_, id2))) || !cread_known(CREAD_GUILD)) {
		inter_guild_run(fd, p);
		return;
	}
	w = (struct guild_packet*)aCalloc(1, sizeof(struct guild_packet) + len);
	w->fd = fd;
	w->conn = fd > 0 ? cread_conn(fd) : 0;
	w->id[0] = id1;
	w->id[1] = id2 != id1 ? id2 : 0;
	memcpy(w->p, p, len);
	guild_packet_go(w);
}

int inter_guild_parse_frommap(int fd)
{
	int id1, id2 = 0, len;
	RFIFOHEAD(fd);
	switch(RFIFOW(fd,0)){
	case 0x3030: mapif_parse_CreateGuild(fd,RFIFOL(fd,4),(char*)RFIFOP(fd,8),(struct guild_member *)RFIFOP(fd,32)); return 1;
	case 0x3037: mapif_parse_GuildMessage(fd,RFIFOL(fd,4),RFIFOL(fd,8),(char*)RFIFOP(fd,12),RFIFOW(fd,2)-12); return 1;
	case 0x3038: mapif_parse_GuildCheck(fd, RFIFOL(fd,2), RFIFOL(fd,6), RFIFOL(fd,10)); return 1;
	case 0x3040: mapif_parse_GuildCastleDataLoad(fd,RFIFOW(fd,2),RFIFOB(fd,4)); return 1;
	case 0x3041: mapif_parse_GuildCastleDataSave(fd,RFIFOW(fd,2),RFIFOB(fd,4),RFIFOL(fd,5)); return 1;
	case 0x3031: mapif_parse_GuildInfo(fd,RFIFOL(fd,2)); return 1; // it waits by itself
	case 0x3032: case 0x3033: case 0x3039: case 0x303A: case 0x303B: case 0x303F:
		id1 = RFIFOL(fd,4);
		break;
	case 0x303D:
		id2 = RFIFOL(fd,6);
	case 0x3034: case 0x3035: case 0x3036: case 0x303C: case 0x303E:
		id1 = RFIFOL(fd,2);
		break;
	default:
		return 0;
	}
	len = inter_check_length(fd, inter_recv_packet_length[RFIFOW(fd,0) - 0x3000]);
	guild_packet_take(fd, id1, id2, len, RFIFOP(fd,0));
	return 1;
}

// The character is deleted: its guild is broken if it was the master, else it leaves it. At once or when the guild has been read.
void inter_guild_char_deleted(int guild_id, int account_id, int char_id)
{
	unsigned char p[14];
	WBUFW(p,0) = GUILD_CHAR_DELETED;
	WBUFL(p,2) = guild_id;
	WBUFL(p,6) = account_id;
	WBUFL(p,10) = char_id;
	guild_packet_take(-1, guild_id, 0, sizeof(p), p);
}

int inter_guild_mapif_init(int fd)
{
	return mapif_guild_castle_alldataload(fd);
}

// T[o[EviLpj
int inter_guild_leave(int guild_id,int account_id,int char_id)
{
	return mapif_parse_GuildLeave(-1,guild_id,account_id,char_id,0,"** Character Deleted **");
}

int inter_guild_broken(int guild_id)
{
	return mapif_guild_broken(guild_id, 0);
}
#endif //TXT_SQL_CONVERT
