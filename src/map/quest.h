// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder
// Ported from eAthena (quest-log system) for uAthena SP2.

#ifndef _QUEST_H_
#define _QUEST_H_

#define QUEST_TARGET_MOBS 32	// [questtarget] monsters one map-wide objective can list

struct s_quest_db {
	int id;
	unsigned int time;
	int mob[MAX_QUEST_OBJECTIVES];
	int count[MAX_QUEST_OBJECTIVES];
	int num_objectives;
	char name[64];
	// [questtarget] rAthena's wider targets (db/quest_db_targets.txt): an objective counts kills on a map, of any
	// monster or of the listed ones, instead of one monster id
	bool cond[MAX_QUEST_OBJECTIVES];
	unsigned short tmap[MAX_QUEST_OBJECTIVES];		// map index, 0 = any map
	unsigned short tmobs[MAX_QUEST_OBJECTIVES];		// entries in tmob, 0 = any monster
	int tmob[MAX_QUEST_OBJECTIVES][QUEST_TARGET_MOBS];
	char tlabel[MAX_QUEST_OBJECTIVES][NAME_LENGTH];	// what the quest window shows for it
};
extern struct s_quest_db quest_db[MAX_QUEST_DB];

typedef enum quest_check_type { HAVEQUEST, PLAYTIME, HUNTING } quest_check_type;

int quest_pc_login(TBL_PC * sd);

int quest_add(TBL_PC * sd, int quest_id);
int quest_delete(TBL_PC * sd, int quest_id);
int quest_change(TBL_PC * sd, int qid1, int qid2);
int quest_update_objective_sub(struct block_list *bl, va_list ap);
void quest_update_objective(TBL_PC * sd, int mob, int m);
int quest_update_status(TBL_PC * sd, int quest_id, quest_state status);
int quest_check(TBL_PC * sd, int quest_id, quest_check_type type);

int quest_search_db(int quest_id);

void do_init_quest();

#endif
