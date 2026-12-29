// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "char.h"
#include "char_snap.h"
#include "../common/sqlid.h"
#include "../common/malloc.h"
#include "../common/strlib.h"
#include "../common/showmsg.h"

struct s_homunculus *homun_pt;

void inter_homunculus_sql_final(void){
	if (homun_pt) aFree(homun_pt);
	return;
}

int mapif_saved_homunculus(int fd, int account_id, unsigned char flag)
{
	WFIFOHEAD(fd, 7);
	WFIFOW(fd,0) = 0x3892;
	WFIFOL(fd,2) = account_id;
	WFIFOB(fd,6) = flag;
	WFIFOSET(fd, 7);
	return 0;
}
int mapif_info_homunculus(int fd, int account_id, struct s_homunculus *hd)
{
	WFIFOHEAD(fd, sizeof(struct s_homunculus)+9);
	WFIFOW(fd,0) = 0x3891;
	WFIFOW(fd,2) = sizeof(struct s_homunculus)+9;
	WFIFOL(fd,4) = account_id;
	WFIFOB(fd,8) = 1; // account loaded with success

	memcpy(WFIFOP(fd,9), hd, sizeof(struct s_homunculus));
	WFIFOSET(fd, sizeof(struct s_homunculus)+9);
	return 0;
}

int mapif_homunculus_deleted(int fd, int flag)
{
	WFIFOHEAD(fd, 3);
	WFIFOW(fd, 0) = 0x3893;
	WFIFOB(fd,2) = flag; //Flag 1 = success
	WFIFOSET(fd, 3);
	return 0;

}
int mapif_homunculus_created(int fd, int account_id, struct s_homunculus *sh, unsigned char flag)
{
	WFIFOHEAD(fd, sizeof(struct s_homunculus)+9);
	WFIFOW(fd,0) = 0x3890;
	WFIFOW(fd,2) = sizeof(struct s_homunculus)+9;
	WFIFOL(fd,4) = account_id;
	WFIFOB(fd,8)= flag;
	memcpy(WFIFOP(fd,9),sh,sizeof(struct s_homunculus));
	WFIFOSET(fd, WFIFOW(fd,2));
	return 0;
}

// [csave] A new homunculus: written on the save lane of its owner, the map-server gets the id when it is in the DB.
struct csave_newhomun {
	struct csave_job job;
	int fd, account_id, create;	// create 1: answer 0x3890, 0: a save of one without an id
	unsigned int conn;
	struct s_homunculus h;
};

static int newhomun_work(struct csql* c, struct csave_job* job)
{
	struct csave_newhomun* j = (struct csave_newhomun*)job;
	const struct s_homunculus* hd = &j->h;
	char t_name[NAME_LENGTH*2];
	int id;
	jstrescapecpy(t_name, (char*)hd->name);
	sprintf(c->buf, "INSERT INTO `homunculus` "
		"(`char_id`, `class`,`name`,`level`,`exp`,`intimacy`,`hunger`, `str`, `agi`, `vit`, `int`, `dex`, `luk`, `hp`,`max_hp`,`sp`,`max_sp`,`skill_point`, `rename_flag`, `vaporize`) "
		"VALUES ('%d', '%d', '%s', '%d', '%u', '%u', '%d', '%d', %d, '%d', '%d', '%d', '%d', '%d', '%d', '%d', '%d', '%d', '%d', '%d')",
		hd->char_id, hd->class_,t_name,hd->level,hd->exp,hd->intimacy,hd->hunger, hd->str, hd->agi, hd->vit, hd->int_, hd->dex, hd->luk,
		hd->hp,hd->max_hp,hd->sp,hd->max_sp, hd->skillpts, hd->rename_flag, hd->vaporize);
	if ((id = csql_insert_id(c, "homunculus", "homun_id")) < 0)
		return 1;
	j->h.hom_id = id;
	return 0;
}

static void newhomun_done(struct csave_job* job, int latest)
{
	struct csave_newhomun* j = (struct csave_newhomun*)job;
	int ok = job->ok && j->h.hom_id > 0;
	if (!ok) {
		j->h.hom_id = 0;
		ShowError("int_homun: the homunculus of character %d was not created: %s\n", j->h.char_id, job->ok ? "no id left" : job->err);
	}
	if (cread_conn_alive(j->fd, j->conn)) {
		if (j->create)
			mapif_homunculus_created(j->fd, j->account_id, &j->h, ok);
		else
			mapif_saved_homunculus(j->fd, j->account_id, ok);
	}
	aFree(j);
}

static void homunculus_create(int fd, int account_id, const struct s_homunculus* hd, int create)
{
	struct csave_newhomun* j = (struct csave_newhomun*)aCalloc(1, sizeof(struct csave_newhomun));
	j->job.account_id = account_id;
	j->job.char_id = hd->char_id;
	j->job.work = newhomun_work;
	j->job.done = newhomun_done;
	j->fd = fd;
	j->conn = cread_conn(fd);
	j->account_id = account_id;
	j->create = create;
	memcpy(&j->h, hd, sizeof(struct s_homunculus));
	j->h.name[NAME_LENGTH-1] = '\0'; // the name can fill all 24 bytes without a NUL
	csave_submit(&j->job);
}

// [csnap] save lane
static int homunculus_write(struct csql* c, int hom_id, const void* data)
{
	const struct s_homunculus* hd = (const struct s_homunculus*)data;
	char t_name[NAME_LENGTH*2];
	char name[NAME_LENGTH];
	int i, tx, errors = 0;

	tx = csql_tx_begin(c);
	if (hd == NULL) {
		sprintf(c->buf, "DELETE FROM `homunculus` WHERE `homun_id` = '%u'", hom_id);
		errors += CSQL_QUERY(c);
		sprintf(c->buf, "DELETE FROM `skill_homunculus` WHERE `homun_id` = '%u'", hom_id);
		errors += CSQL_QUERY(c);
		return !csql_tx_end(c, tx, errors == 0);
	}
	safestrncpy(name, hd->name, NAME_LENGTH); // a renamed homunculus' name can fill all 24 bytes without a NUL
	jstrescapecpy(t_name, name);
	sprintf(c->buf, "UPDATE `homunculus` SET `char_id`='%d', `class`='%d',`name`='%s',`level`='%d',`exp`='%u',`intimacy`='%u',`hunger`='%d', `str`='%d', `agi`='%d', `vit`='%d', `int`='%d', `dex`='%d', `luk`='%d', `hp`='%d',`max_hp`='%d',`sp`='%d',`max_sp`='%d',`skill_point`='%d', `rename_flag`='%d', `vaporize`='%d' WHERE `homun_id`='%d'",
		hd->char_id, hd->class_,t_name,hd->level,hd->exp,hd->intimacy,hd->hunger, hd->str, hd->agi, hd->vit, hd->int_, hd->dex, hd->luk,
		hd->hp,hd->max_hp,hd->sp,hd->max_sp, hd->skillpts, hd->rename_flag, hd->vaporize, hom_id);
	errors += CSQL_QUERY(c);
	for(i=0; i<MAX_HOMUNSKILL; i++)
	{
		if(hd->hskill[i].id != 0 && hd->hskill[i].lv != 0 )
		{
			sprintf(c->buf,"REPLACE INTO `skill_homunculus` (`homun_id`, `id`, `lv`) VALUES (%d, %d, %d)",
				hom_id, hd->hskill[i].id, hd->hskill[i].lv);
			errors += CSQL_QUERY(c);
		}
	}
	return !csql_tx_end(c, tx, errors == 0);
}

static void mapif_save_homunculus(int fd, int account_id, struct s_homunculus *hd)
{
	if(hd->hom_id==0) {
		homunculus_create(fd, account_id, hd, 0);
		return;
	}
	csnap_save(CREAD_HOMUN, hd->hom_id, account_id, hd->char_id, hd);
	mapif_saved_homunculus(fd, account_id, 1);
}

// [cread] read thread. No such homunculus: it stays zeroed. (A DB error gets no answer, the homunculus just does not
// come; without its skills it would be saved without them.)
static int homunculus_read_work(struct csql* c, int kind, int hom_id, void* data)
{
	struct s_homunculus* hd = (struct s_homunculus*)data;
	MYSQL_RES* res;
	MYSQL_ROW row;
	int i;

	sprintf(c->buf,"SELECT `homun_id`,`char_id`,`class`,`name`,`level`,`exp`,`intimacy`,`hunger`, `str`, `agi`, `vit`, `int`, `dex`, `luk`, `hp`,`max_hp`,`sp`,`max_sp`,`skill_point`,`rename_flag`, `vaporize` FROM `homunculus` WHERE `homun_id`='%u'", hom_id);
	if ((res = CSQL_SELECT(c)) == NULL)
		return 1;
	if ((row = mysql_fetch_row(res)) != NULL) {
		hd->hom_id = hom_id;
		hd->char_id = atoi(row[1]);
		hd->class_ = atoi(row[2]);
		safestrncpy(hd->name, row[3], NAME_LENGTH);
		hd->level = atoi(row[4]);
		hd->exp = atoi(row[5]);
		hd->intimacy = atoi(row[6]);
		hd->hunger = atoi(row[7]);
		hd->str = atoi(row[8]);
		hd->agi = atoi(row[9]);
		hd->vit = atoi(row[10]);
		hd->int_ = atoi(row[11]);
		hd->dex = atoi(row[12]);
		hd->luk = atoi(row[13]);
		hd->hp = atoi(row[14]);
		hd->max_hp = atoi(row[15]);
		hd->sp = atoi(row[16]);
		hd->max_sp = atoi(row[17]);
		hd->skillpts = atoi(row[18]);
		hd->rename_flag = atoi(row[19]);
		hd->vaporize = atoi(row[20]);
	}
	mysql_free_result(res);
	if (hd->hom_id == 0)
		return 0;

	sprintf(c->buf,"SELECT `id`,`lv` FROM `skill_homunculus` WHERE `homun_id`=%d",hom_id);
	if ((res = CSQL_SELECT(c)) == NULL)
		return 1;
	while ((row = mysql_fetch_row(res))) {
		i = (atoi(row[0])-HM_SKILLBASE-1);
		if (i < 0 || i >= MAX_HOMUNSKILL) continue; //skip corrupt/out-of-range skill ids
		hd->hskill[i].id = atoi(row[0]);
		hd->hskill[i].lv = atoi(row[1]);
	}
	mysql_free_result(res);
	return 0;
}

static void homunculus_read_reply(int fd, int account_id, int b, int kind, const void* data)
{
	memcpy(homun_pt, data, sizeof(struct s_homunculus));
	if(homun_pt->hunger < 0)
		homun_pt->hunger = 0;
	else if(homun_pt->hunger > 100)
		homun_pt->hunger = 100;
	if(homun_pt->intimacy > 100000)
		homun_pt->intimacy = 100000;
	if (save_log)
		ShowInfo("Homunculus loaded (%d - %s).\n", homun_pt->hom_id, homun_pt->name);
	mapif_info_homunculus(fd, account_id, homun_pt);
}

// At once, on the game thread: its character is deleted or archived.
int inter_delete_homunculus(int hom_id)
{
	csave_wait_key(CSAVE_KEY_HOMUN, hom_id);
	csnap_forget(CREAD_HOMUN, hom_id);
	sprintf(tmp_sql, "DELETE FROM `homunculus` WHERE `homun_id` = '%u'", hom_id);
	if(mysql_query(&mysql_handle, tmp_sql))
	{
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		return 0;
	}

	sprintf(tmp_sql, "DELETE FROM `skill_homunculus` WHERE `homun_id` = '%u'", hom_id);
	if(mysql_query(&mysql_handle, tmp_sql))
	{
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		return 0;
	}
	return 1;
}

int mapif_delete_homunculus(int fd)
{
	RFIFOHEAD(fd);
	csnap_save(CREAD_HOMUN, RFIFOL(fd,2), 0, 0, NULL);
	mapif_homunculus_deleted(fd, 1);
	return 1;
}

int mapif_rename_homun_ack(int fd, int account_id, int char_id, unsigned char flag, char *name){
	WFIFOHEAD(fd, NAME_LENGTH+12);
	WFIFOW(fd, 0) =0x3894;
	WFIFOL(fd, 2) =account_id;
	WFIFOL(fd, 6) =char_id;
	WFIFOB(fd, 10) =flag;
	memcpy(WFIFOP(fd, 11), name, NAME_LENGTH);
	WFIFOSET(fd, NAME_LENGTH+12);

	return 0;
}

int mapif_rename_homun(int fd, int account_id, int char_id, char *name){
	int i;

	// Check Authorised letters/symbols in the name of the homun
	if (char_name_option == 1) { // only letters/symbols in char_name_letters are authorised
		for (i = 0; i < NAME_LENGTH && name[i]; i++)
		if (strchr(char_name_letters, name[i]) == NULL) {
			mapif_rename_homun_ack(fd, account_id, char_id, 0, name);
			return 0;
		}
	} else if (char_name_option == 2) { // letters/symbols in char_name_letters are forbidden
		for (i = 0; i < NAME_LENGTH && name[i]; i++)
		if (strchr(char_name_letters, name[i]) != NULL) {
			mapif_rename_homun_ack(fd, account_id, char_id, 0, name);
			return 0;
		}
	}

	mapif_rename_homun_ack(fd, account_id, char_id, 1, name);
	return 0;
}

int mapif_parse_CreateHomunculus(int fd)
{
	RFIFOHEAD(fd);
	memcpy(homun_pt, RFIFOP(fd,8), sizeof(struct s_homunculus));
	homunculus_create(fd, RFIFOL(fd,4), homun_pt, 1);
	return 0;
}

int inter_homunculus_sql_init(void){
	//memory alloc
	struct csnap_def s = { CSAVE_KEY_HOMUN, sizeof(struct s_homunculus), 1, homunculus_write };
	struct cread_def r = { "homunculus", 0, 30, homunculus_read_work, NULL, homunculus_read_reply, NULL, NULL };
	homun_pt = (struct s_homunculus*)aCalloc(sizeof(struct s_homunculus), 1);
	csnap_register(CREAD_HOMUN, &s, &r);
	return 0;
}

int inter_homunculus_parse_frommap(int fd){
	RFIFOHEAD(fd);
	switch(RFIFOW(fd, 0)){
	case 0x3090: mapif_parse_CreateHomunculus(fd); break;
	case 0x3091: cread_load(CREAD_HOMUN, RFIFOL(fd,6), fd, RFIFOL(fd,2), 0); break;
	case 0x3092: mapif_save_homunculus(fd, RFIFOL(fd,4), (struct s_homunculus*) RFIFOP(fd, 8)); break;
	case 0x3093: mapif_delete_homunculus(fd); break;  // doesn't need to be parse, very simple packet...
	case 0x3094: mapif_rename_homun(fd, RFIFOL(fd, 2), RFIFOL(fd, 6), RFIFOP(fd, 10)); break;
	default:
		return 0;
	}
	return 1;
}
