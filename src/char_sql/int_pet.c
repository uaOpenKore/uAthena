// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "char.h"
#include "../common/sqlid.h"
#include "../common/malloc.h"
#include "../common/strlib.h"
#include "../common/showmsg.h"
#include "inter.h"
#include "char_snap.h"	// [cread] [csnap]

struct s_pet *pet_pt;

//---------------------------------------------------------
int inter_pet_tosql(int pet_id, struct s_pet *p) {
	//`pet` (`pet_id`, `class`,`name`,`account_id`,`char_id`,`level`,`egg_id`,`equip`,`intimate`,`hungry`,`rename_flag`,`incuvate`)
	char t_name[NAME_LENGTH*2];
	char name[NAME_LENGTH];

	safestrncpy(name, p->name, NAME_LENGTH); // a renamed pet's name can fill all 24 bytes without a NUL
	jstrescapecpy(t_name, name);

	if(p->hungry < 0)
		p->hungry = 0;
	else if(p->hungry > 100)
		p->hungry = 100;
	if(p->intimate < 0)
		p->intimate = 0;
	else if(p->intimate > 1000)
		p->intimate = 1000;
	if (pet_id == -1) //New pet.
		sprintf(tmp_sql,"INSERT INTO `%s` "
			"(`class`,`name`,`account_id`,`char_id`,`level`,`egg_id`,`equip`,`intimate`,`hungry`,`rename_flag`,`incuvate`) "
			"VALUES ('%d', '%s', '%d', '%d', '%d', '%d', '%d', '%d', '%d', '%d', '%d')",
			pet_db, p->class_, t_name, p->account_id, p->char_id, p->level, p->egg_id,
			p->equip, p->intimate, p->hungry, p->rename_flag, p->incuvate);

	else	//Update pet.
		sprintf(tmp_sql, "UPDATE `%s` SET `class`='%d',`name`='%s',`account_id`='%d',`char_id`='%d',`level`='%d',`egg_id`='%d',`equip`='%d',`intimate`='%d',`hungry`='%d',`rename_flag`='%d',`incuvate`='%d' WHERE `pet_id`='%d'",
			pet_db, p->class_, t_name, p->account_id, p->char_id, p->level, p->egg_id,
			p->equip, p->intimate, p->hungry, p->rename_flag, p->incuvate, p->pet_id);
	if(mysql_query(&mysql_handle, tmp_sql) ) {
		ShowSQL("DB error - %s\n",mysql_error(&mysql_handle));
		ShowDebug("at %s:%d - %s\n", __FILE__,__LINE__,tmp_sql);
		return 0;
	} else if (pet_id == -1) { //New pet inserted.
		if(mysql_field_count(&mysql_handle) == 0 &&
			sql_new_id_ok(mysql_insert_id(&mysql_handle), INT_MAX, "inter_pet_tosql")) { // [counters]
			p->pet_id = pet_id = (int)mysql_insert_id(&mysql_handle);
		} else {
			if (mysql_insert_id(&mysql_handle) > 0) {
				sprintf(tmp_sql, "DELETE FROM `%s` WHERE `pet_id`='%llu'", pet_db, (unsigned long long)mysql_insert_id(&mysql_handle));
				mysql_query(&mysql_handle, tmp_sql);
			}
			ShowError("inter_pet_tosql: Failed to retrieve new pet_id for '%s'. Pet creation aborted.\n", p->name);
			return 0;
		}
	}

	if (save_log)
		ShowInfo("Pet saved %d - %s.\n", pet_id, p->name);
	return 1;
}
#ifndef TXT_SQL_CONVERT
// [cread] read thread. No such pet: it stays zeroed.
static int pet_read_work(struct csql* c, int kind, int pet_id, void* data)
{
	struct s_pet* p = (struct s_pet*)data;
	MYSQL_RES* res;
	MYSQL_ROW row;

	//`pet` (`pet_id`, `class`,`name`,`account_id`,`char_id`,`level`,`egg_id`,`equip`,`intimate`,`hungry`,`rename_flag`,`incuvate`)
	sprintf(c->buf,"SELECT `pet_id`, `class`,`name`,`account_id`,`char_id`,`level`,`egg_id`,`equip`,`intimate`,`hungry`,`rename_flag`,`incuvate` FROM `%s` WHERE `pet_id`='%d'",pet_db, pet_id);
	if ((res = CSQL_SELECT(c)) == NULL)
		return 1;
	if ((row = mysql_fetch_row(res)) != NULL) {
		p->pet_id = pet_id;
		p->class_ = atoi(row[1]);
		safestrncpy(p->name, row[2], NAME_LENGTH);
		p->account_id = atoi(row[3]);
		p->char_id = atoi(row[4]);
		p->level = atoi(row[5]);
		p->egg_id = atoi(row[6]);
		p->equip = atoi(row[7]);
		p->intimate = atoi(row[8]);
		p->hungry = atoi(row[9]);
		p->rename_flag = atoi(row[10]);
		p->incuvate = atoi(row[11]);
	}
	mysql_free_result(res);
	return 0;
}
static void pet_register(void);
//----------------------------------------------

int inter_pet_sql_init(void){
	//memory alloc
	pet_pt = (struct s_pet*)aCalloc(sizeof(struct s_pet), 1);
	pet_register();
	return 0;
}
void inter_pet_sql_final(void){
	if (pet_pt) aFree(pet_pt);
	return;
}
//------------------------------------------------------
int mapif_pet_created(int fd, int account_id, struct s_pet *p)
{
	WFIFOHEAD(fd, 11);
	WFIFOW(fd, 0) =0x3880;
	WFIFOL(fd, 2) =account_id;
	if(p!=NULL){
		WFIFOB(fd, 6)=0;
		WFIFOL(fd, 7) =p->pet_id;
		ShowInfo("int_pet: created pet %d - %s\n", p->pet_id, p->name);
	}else{
		WFIFOB(fd, 6)=1;
		WFIFOL(fd, 7)=0;
	}
	WFIFOSET(fd, 11);

	return 0;
}

int mapif_pet_info(int fd, int account_id, struct s_pet *p){
	WFIFOHEAD(fd, sizeof(struct s_pet) + 9);
	WFIFOW(fd, 0) =0x3881;
	WFIFOW(fd, 2) =sizeof(struct s_pet) + 9;
	WFIFOL(fd, 4) =account_id;
	WFIFOB(fd, 8)=0;
	memcpy(WFIFOP(fd, 9), p, sizeof(struct s_pet));
	WFIFOSET(fd, WFIFOW(fd, 2));

	return 0;
}

int mapif_pet_noinfo(int fd, int account_id){
	WFIFOHEAD(fd, sizeof(struct s_pet) + 9);
	WFIFOW(fd, 0) =0x3881;
	WFIFOW(fd, 2) =sizeof(struct s_pet) + 9;
	WFIFOL(fd, 4) =account_id;
	WFIFOB(fd, 8)=1;
	memset(WFIFOP(fd, 9), 0, sizeof(struct s_pet));
	WFIFOSET(fd, WFIFOW(fd, 2));

	return 0;
}

int mapif_save_pet_ack(int fd, int account_id, int flag){
	WFIFOHEAD(fd, 7);
	WFIFOW(fd, 0) =0x3882;
	WFIFOL(fd, 2) =account_id;
	WFIFOB(fd, 6) =flag;
	WFIFOSET(fd, 7);

	return 0;
}

int mapif_delete_pet_ack(int fd, int flag){
	WFIFOHEAD(fd, 3);
	WFIFOW(fd, 0) =0x3883;
	WFIFOB(fd, 2) =flag;
	WFIFOSET(fd, 3);

	return 0;
}

int mapif_create_pet(int fd, int account_id, int char_id, short pet_class, short pet_lv, short pet_egg_id,
	short pet_equip, short intimate, short hungry, char rename_flag, char incuvate, char *pet_name)
{
	memset(pet_pt, 0, sizeof(struct s_pet));
	strncpy(pet_pt->name, pet_name, NAME_LENGTH);
	if(incuvate == 1)
		pet_pt->account_id = pet_pt->char_id = 0;
	else {
		pet_pt->account_id = account_id;
		pet_pt->char_id = char_id;
	}
	pet_pt->class_ = pet_class;
	pet_pt->level = pet_lv;
	pet_pt->egg_id = pet_egg_id;
	pet_pt->equip = pet_equip;
	pet_pt->intimate = intimate;
	pet_pt->hungry = hungry;
	pet_pt->rename_flag = rename_flag;
	pet_pt->incuvate = incuvate;

	if(pet_pt->hungry < 0)
		pet_pt->hungry = 0;
	else if(pet_pt->hungry > 100)
		pet_pt->hungry = 100;
	if(pet_pt->intimate < 0)
		pet_pt->intimate = 0;
	else if(pet_pt->intimate > 1000)
		pet_pt->intimate = 1000;

	pet_pt->pet_id = -1; //Signal NEW pet.
	if (inter_pet_tosql(pet_pt->pet_id,pet_pt))
		mapif_pet_created(fd, account_id, pet_pt);
	else	//Failed...
		mapif_pet_created(fd, account_id, NULL);

	return 0;
}

// [cread] Asked by the character (account_id, char_id): its own pet, or the egg of any.
// A DB error is answered with nothing: "not your pet" would make the map-server drop the character's pet.
static void pet_read_reply(int fd, int account_id, int char_id, int kind, const void* data)
{
	memcpy(pet_pt, data, sizeof(struct s_pet));
	pet_pt->hungry = cap_value(pet_pt->hungry, 0, 100);
	pet_pt->intimate = cap_value(pet_pt->intimate, 0, 1000);
	if (save_log)
		ShowInfo("Pet loaded (%d - %s).\n", pet_pt->pet_id, pet_pt->name);
	if (pet_pt->pet_id == 0)
		mapif_pet_noinfo(fd, account_id);
	else if (pet_pt->incuvate == 1) {
		pet_pt->account_id = pet_pt->char_id = 0;
		mapif_pet_info(fd, account_id, pet_pt);
	}
	else if (account_id == pet_pt->account_id && char_id == pet_pt->char_id)
		mapif_pet_info(fd, account_id, pet_pt);
	else
		mapif_pet_noinfo(fd, account_id);
}

// [csnap] A pet save (an UPDATE of its row) or its deletion (data NULL) on the save lane.
static int pet_write(struct csql* c, int pet_id, const void* data)
{
	const struct s_pet* p = (const struct s_pet*)data;
	char t_name[NAME_LENGTH*2];
	char name[NAME_LENGTH];
	if (p == NULL) {
		sprintf(c->buf, "DELETE FROM `%s` WHERE `pet_id`='%d'", pet_db, pet_id);
		return CSQL_QUERY(c);
	}
	safestrncpy(name, p->name, NAME_LENGTH); // a renamed pet's name can fill all 24 bytes without a NUL
	jstrescapecpy(t_name, name);
	sprintf(c->buf, "UPDATE `%s` SET `class`='%d',`name`='%s',`account_id`='%d',`char_id`='%d',`level`='%d',`egg_id`='%d',`equip`='%d',`intimate`='%d',`hungry`='%d',`rename_flag`='%d',`incuvate`='%d' WHERE `pet_id`='%d'",
		pet_db, p->class_, t_name, p->account_id, p->char_id, p->level, p->egg_id,
		p->equip, p->intimate, p->hungry, p->rename_flag, p->incuvate, pet_id);
	return CSQL_QUERY(c);
}

static void pet_register(void)
{
	struct csnap_def s = { CSAVE_KEY_PET, sizeof(struct s_pet), 0, pet_write };
	struct cread_def r = { "pet", 0, 30, pet_read_work, NULL, pet_read_reply, NULL, NULL };
	csnap_register(CREAD_PET, &s, &r);
}

int mapif_save_pet(int fd, int account_id, struct s_pet *data) {
	//here process pet save request.
	int len;
	RFIFOHEAD(fd);
	len=RFIFOW(fd, 2);
	if(sizeof(struct s_pet)!=len-8) {
		ShowError("inter pet: data size error %zu %d\n", sizeof(struct s_pet), len-8);
	}

	else{
		if(data->hungry < 0)
			data->hungry = 0;
		else if(data->hungry > 100)
			data->hungry = 100;
		if(data->intimate < 0)
			data->intimate = 0;
		else if(data->intimate > 1000)
			data->intimate = 1000;
		if (data->pet_id > 0) { // an existing pet: on the save lane
			csnap_save(CREAD_PET, data->pet_id, account_id, 0, data);
			if (save_log)
				ShowInfo("Pet saved %d - %s.\n", data->pet_id, data->name);
		} else
			inter_pet_tosql(data->pet_id,data);
		mapif_save_pet_ack(fd, account_id, 0);
	}

	return 0;
}

int mapif_delete_pet(int fd, int pet_id){
	ShowInfo("delete pet request: %d...\n",pet_id);
	csnap_save(CREAD_PET, pet_id, 0, 0, NULL); // after its queued save
	mapif_delete_pet_ack(fd, 0);

	return 0;
}

int mapif_parse_CreatePet(int fd){
	RFIFOHEAD(fd);
	mapif_create_pet(fd, RFIFOL(fd, 2), RFIFOL(fd, 6), RFIFOW(fd, 10), RFIFOW(fd, 12), RFIFOW(fd, 14), RFIFOW(fd, 16), RFIFOW(fd, 18),
		RFIFOW(fd, 20), RFIFOB(fd, 22), RFIFOB(fd, 23), (char*)RFIFOP(fd, 24));
	return 0;
}

int mapif_parse_SavePet(int fd){
	RFIFOHEAD(fd);
	mapif_save_pet(fd, RFIFOL(fd, 4), (struct s_pet *) RFIFOP(fd, 8));
	return 0;
}

int mapif_parse_DeletePet(int fd){
	RFIFOHEAD(fd);
	mapif_delete_pet(fd, RFIFOL(fd, 2));
	return 0;
}

int inter_pet_parse_frommap(int fd){
	RFIFOHEAD(fd);
	switch(RFIFOW(fd, 0)){
	case 0x3080: mapif_parse_CreatePet(fd); break;
	case 0x3081: cread_load(CREAD_PET, RFIFOL(fd,10), fd, RFIFOL(fd,2), RFIFOL(fd,6)); break;
	case 0x3082: mapif_parse_SavePet(fd); break;
	case 0x3083: mapif_parse_DeletePet(fd); break;
	default:
		return 0;
	}
	return 1;
}
#endif //TXT_SQL_CONVERT
