// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#include "../common/cbasetypes.h"
#include "../common/socket.h"
#include "../common/timer.h"
#include "../common/malloc.h"
#include "../common/version.h"
#include "../common/nullpo.h"
#include "../common/showmsg.h"
#include "../common/strlib.h"
#include "../common/utils.h"

#include "map.h"
#include "pc.h"
#include "npc.h"
#include "itemdb.h"
#include "script.h"
#include "intif.h"
#include "battle.h"
#include "mob.h"
#include "party.h"
#include "unit.h"
#include "log.h"
#include "clif.h"
#include "quest.h"
#include "achievement.h"
#include "intif.h"
#include "chrif.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>


struct s_quest_db quest_db[MAX_QUEST_DB];


int quest_search_db(int quest_id)
{
	int i;

	ARR_FIND(0, MAX_QUEST_DB,i,quest_id == quest_db[i].id);
	if( i == MAX_QUEST_DB )
		return -1;

	return i;
}

//Send quest info on login
int quest_pc_login(TBL_PC * sd)
{
	if(sd->avail_quests == 0)
		return 1;

	clif_quest_send_list(sd);
	clif_quest_send_mission(sd);

	return 0;
}

int quest_add(TBL_PC * sd, int quest_id)
{

	int i, j;

	if( sd->num_quests >= MAX_PC_QUESTS )
	{
		ShowError("quest_add: Character %d has got all the quests.(max quests: %d)\n", sd->status.char_id, MAX_PC_QUESTS);
		return 1;
	}

	if( quest_check(sd, quest_id, HAVEQUEST) >= 0 )
	{
		ShowError("quest_add: Character %d already has quest %d.\n", sd->status.char_id, quest_id);
		return -1;
	}

	if( (j = quest_search_db(quest_id)) < 0 )
	{
		ShowError("quest_add: quest %d not found in DB.\n", quest_id);
		return -1;
	}

	i = sd->avail_quests;
	memmove(&sd->quest_log[i+1], &sd->quest_log[i], sizeof(struct quest)*(sd->num_quests-sd->avail_quests));
	memmove(sd->quest_index+i+1, sd->quest_index+i, sizeof(int)*(sd->num_quests-sd->avail_quests));

	memset(&sd->quest_log[i], 0, sizeof(struct quest));
	sd->quest_log[i].quest_id = quest_db[j].id;
	if( quest_db[j].time )
		sd->quest_log[i].time = (unsigned int)(time(NULL) + quest_db[j].time);
	sd->quest_log[i].state = Q_ACTIVE;

	sd->quest_index[i] = j;
	sd->num_quests++;
	sd->avail_quests++;
	sd->save_quest = true;

	clif_quest_add(sd, &sd->quest_log[i], sd->quest_index[i]);

	if( save_settings&64 )
		chrif_save(sd,0);

	return 0;
}

int quest_change(TBL_PC * sd, int qid1, int qid2)
{

	int i, j;

	if( quest_check(sd, qid2, HAVEQUEST) >= 0 )
	{
		ShowError("quest_change: Character %d already has quest %d.\n", sd->status.char_id, qid2);
		return -1;
	}

	if( quest_check(sd, qid1, HAVEQUEST) < 0 )
	{
		// [questchange] The script keeps the quest's real progress in its own variable; a character whose log lacks
		// the previous step (taken before that step was in quest_db, or a log lost on the way) would never see the
		// quest again: give it the next step instead of refusing (S. 2026-12-08: 37496, quests 3051 / 3052).
		ShowInfo("quest_change: character %d doesn't have quest %d, adding quest %d.\n", sd->status.char_id, qid1, qid2);
		return quest_add(sd, qid2);
	}

	if( (j = quest_search_db(qid2)) < 0 )
	{
		ShowError("quest_change: quest %d not found in DB.\n",qid2);
		return -1;
	}

	ARR_FIND(0, sd->avail_quests, i, sd->quest_log[i].quest_id == qid1);
	if(i == sd->avail_quests)
	{
		ShowError("quest_change: Character %d has completed quests %d.\n", sd->status.char_id, qid1);
		return -1;
	}

	memset(&sd->quest_log[i], 0, sizeof(struct quest));
	sd->quest_log[i].quest_id = quest_db[j].id;
	if( quest_db[j].time )
		sd->quest_log[i].time = (unsigned int)(time(NULL) + quest_db[j].time);
	sd->quest_log[i].state = Q_ACTIVE;

	sd->quest_index[i] = j;
	sd->save_quest = true;

	clif_quest_delete(sd, qid1);
	clif_quest_add(sd, &sd->quest_log[i], sd->quest_index[i]);

	if( save_settings&64 )
		chrif_save(sd,0);

	return 0;
}

int quest_delete(TBL_PC * sd, int quest_id)
{
	int i;

	//Search for quest
	ARR_FIND(0, sd->num_quests, i, sd->quest_log[i].quest_id == quest_id);
	if(i == sd->num_quests)
	{
		ShowError("quest_delete: Character %d doesn't have quest %d.\n", sd->status.char_id, quest_id);
		return -1;
	}

	if( sd->quest_log[i].state != Q_COMPLETE )
		sd->avail_quests--;
	if( sd->num_quests-- < MAX_PC_QUESTS && sd->quest_log[i+1].quest_id )
	{
		memmove(&sd->quest_log[i], &sd->quest_log[i+1], sizeof(struct quest)*(sd->num_quests-i));
		memmove(sd->quest_index+i, sd->quest_index+i+1, sizeof(int)*(sd->num_quests-i));
	}
	memset(&sd->quest_log[sd->num_quests], 0, sizeof(struct quest));
	sd->quest_index[sd->num_quests] = 0;
	sd->save_quest = true;

	clif_quest_delete(sd, quest_id);

	if( save_settings&64 )
		chrif_save(sd,0);

	return 0;
}

int quest_update_objective_sub(struct block_list *bl, va_list ap)
{
	struct map_session_data * sd;
	int mob, party;

	nullpo_ret(bl);
	nullpo_ret(sd = (struct map_session_data *)bl);

	party = va_arg(ap,int);
	mob = va_arg(ap,int);

	if( !sd->avail_quests )
		return 0;
	if( sd->status.party_id != party )
		return 0;

	quest_update_objective(sd, mob, -1);

	return 1;
}

/// [questtarget] Does a kill of monster <mob> on map <m> (-1 = unknown) count for objective j of quest_db[idx]?
static bool quest_objective_matches(int idx, int j, int mob, int m)
{
	struct s_quest_db *q = &quest_db[idx];
	int k;

	if( !q->cond[j] )
		return q->mob[j] == mob;
	if( q->tmap[j] && (m < 0 || map[m].index != q->tmap[j]) )
		return false;
	if( q->tmobs[j] == 0 )
		return true;
	ARR_FIND(0, q->tmobs[j], k, q->tmob[j][k] == mob);
	return k < q->tmobs[j];
}

void quest_update_objective(TBL_PC * sd, int mob, int m)
{
	int i,j;

	for( i = 0; i < sd->avail_quests; i++ )
	{
		if( sd->quest_log[i].state != Q_ACTIVE )
			continue;

		for( j = 0; j < MAX_QUEST_OBJECTIVES; j++ )
			if( j < quest_db[sd->quest_index[i]].num_objectives && quest_objective_matches(sd->quest_index[i], j, mob, m)
				&& sd->quest_log[i].count[j] < quest_db[sd->quest_index[i]].count[j] )
			{
				sd->quest_log[i].count[j]++;
				sd->save_quest = true;
				clif_quest_update_objective(sd,&sd->quest_log[i],sd->quest_index[i]);

				if( battle_config.quest_progress_notify )
				{
					int qidx = sd->quest_index[i];
					int reqd = quest_db[qidx].count[j];
					int cur  = sd->quest_log[i].count[j];
					struct mob_db *mb = mob_db(mob);
					char buf[128];

					if( battle_config.quest_progress_notify == 1 || cur >= reqd )
					{
						snprintf(buf, sizeof(buf), "[Quest] %s: %d/%d (%s)",
							mb ? mb->jname : "?", cur, reqd,
							quest_db[qidx].name[0] ? quest_db[qidx].name : "?");
						clif_displaymessage(sd->fd, buf);
					}
					if( cur >= reqd )
					{
						int k, alldone = 1;
						for( k = 0; k < quest_db[qidx].num_objectives; k++ )
							if( sd->quest_log[i].count[k] < quest_db[qidx].count[k] ) { alldone = 0; break; }
						if( alldone )
						{
							snprintf(buf, sizeof(buf), "[Quest] \"%s\" - all objectives complete!",
								quest_db[qidx].name[0] ? quest_db[qidx].name : "?");
							clif_displaymessage(sd->fd, buf);
						}
					}
				}
			}
	}
}

int quest_update_status(TBL_PC * sd, int quest_id, quest_state status)
{
	int i;

	//Only status of active and inactive quests can be updated. Completed quests can't (for now). [Inkfish]
	ARR_FIND(0, sd->avail_quests, i, sd->quest_log[i].quest_id == quest_id);
	if(i == sd->avail_quests)
	{
		ShowError("quest_update_status: Character %d doesn't have quest %d.\n", sd->status.char_id, quest_id);
		return -1;
	}

	sd->quest_log[i].state = status;
	sd->save_quest = true;

	if( status < Q_COMPLETE )
	{
		clif_quest_update_status(sd, quest_id, (bool)status);
		return 0;
	}

	if( i != (--sd->avail_quests) )
	{	// move the completed quest behind the active ones; its quest_db index goes with it (it used to stay, so
		// the active quest swapped into slot i counted the completed quest's monsters, not its own) [questhunt]
		struct quest tmp_quest;
		int tmp_index = sd->quest_index[i];
		memcpy(&tmp_quest, &sd->quest_log[i],sizeof(struct quest));
		memcpy(&sd->quest_log[i], &sd->quest_log[sd->avail_quests],sizeof(struct quest));
		memcpy(&sd->quest_log[sd->avail_quests], &tmp_quest,sizeof(struct quest));
		sd->quest_index[i] = sd->quest_index[sd->avail_quests];
		sd->quest_index[sd->avail_quests] = tmp_index;
	}

	clif_quest_delete(sd, quest_id);
	achievement_progress(sd, AG_QUEST, quest_id, 1);

	if( save_settings&64 )
		chrif_save(sd,0);

	return 0;
}

int quest_check(TBL_PC * sd, int quest_id, quest_check_type type)
{
	int i;

	ARR_FIND(0, sd->num_quests, i, sd->quest_log[i].quest_id == quest_id);
	if(i == sd->num_quests)
		return -1;

	switch( type )
	{
	case HAVEQUEST:		
		return sd->quest_log[i].state;
	case PLAYTIME:
		return (sd->quest_log[i].time < (unsigned int)time(NULL) ? 2 : sd->quest_log[i].state == Q_COMPLETE ? 1 : 0);
	case HUNTING:
		{
			int j;
			// [questhunt] a quest without objectives (rAthena map / level / race targets this file can't hold) is never
			// "hunted": it used to report done at once, so its reward came for nothing (S. 2026-12-01)
			if( quest_db[sd->quest_index[i]].num_objectives == 0 )
				return 0;
			ARR_FIND(0, MAX_QUEST_OBJECTIVES, j, sd->quest_log[i].count[j] < quest_db[sd->quest_index[i]].count[j]);
			if( j == MAX_QUEST_OBJECTIVES )
				return 2;
			if( sd->quest_log[i].time < (unsigned int)time(NULL) )
				return 1;
			return 0;
		}
	default:
		ShowError("quest_check_quest: Unknown parameter %d",type);
		break;
	}

	return -1;
}

static void quest_read_targets(void);

int quest_read_db(void)
{
	FILE *fp;
	char line[1024];
	int i,j,k = 0;
	char *str[20],*p,*np;

	sprintf(line, "%s/quest_db.txt", db_path);
	if( (fp=fopen(line,"r"))==NULL ){
		ShowError("can't read %s\n", line);
		return -1;
	}
	
	while(fgets(line, sizeof(line), fp))
	{
		if (k == MAX_QUEST_DB) {
			ShowError("quest_read_db: Too many entries specified in %s/quest_db.txt!\n", db_path);
			break;
		}
		if(line[0]=='/' && line[1]=='/')
			continue;
		memset(str,0,sizeof(str));

		for( j = 0, p = line; j < 8;j++ )
		{
			if((np=strchr(p,','))!=NULL)
			{
				str[j] = p;
				*np = 0;
				p = np + 1;
			}
			else if (str[0] == NULL)
				continue;
			else
			{
				ShowError("quest_read_db: insufficient columns in line %s\n", line);
				continue;
			}
		}
		if(str[0]==NULL)
			continue;

		memset(&quest_db[k], 0, sizeof(quest_db[0]));

		quest_db[k].id = atoi(str[0]);
		quest_db[k].time = atoi(str[1]);
		for( i = 0; i < MAX_QUEST_OBJECTIVES; i++ )
		{
			quest_db[k].mob[i] = atoi(str[2*i+2]);
			quest_db[k].count[i] = atoi(str[2*i+3]);

			if( !quest_db[k].mob[i] || !quest_db[k].count[i] )
				break;
		}
		quest_db[k].num_objectives = i;
		// 9th field: quoted quest name (e.g. ...,"Transcend") - p points past the 8th comma
		{
			char *ns = strchr(p, '"');
			if( ns != NULL )
			{
				char *ne = strchr(ns + 1, '"');
				if( ne != NULL )
				{
					int nlen = (int)(ne - (ns + 1));
					if( nlen >= (int)sizeof(quest_db[k].name) )
						nlen = sizeof(quest_db[k].name) - 1;
					memcpy(quest_db[k].name, ns + 1, nlen);
					quest_db[k].name[nlen] = '\0';
				}
			}
		}
		k++;
	}
	fclose(fp);
	ShowStatus("Done reading '"CL_WHITE"%d"CL_RESET"' entries in '"CL_WHITE"%s"CL_RESET"'.\n", k, "quest_db.txt");
	quest_read_targets();
	return 0;
}

/// [questtarget] db/quest_db_targets.txt: <quest id>,<objective 1-3>,<count>,<map or ->,<mob id:mob id:... or ->,<label>
/// An objective there counts kills on that map (any map with "-") of the listed monsters (any monster with "-").
static void quest_read_targets(void)
{
	char line[1024], path[256];
	FILE *fp;
	int n = 0, ln = 0;

	sprintf(path, "%s/quest_db_targets.txt", db_path);
	if( (fp = fopen(path, "r")) == NULL )
		return;
	while( fgets(line, sizeof(line), fp) )
	{
		char *f[6], *p = line, *tok, *save;
		int i, idx, slot, count;
		struct s_quest_db *q;

		ln++;
		if( (line[0] == '/' && line[1] == '/') || line[0] == '\n' || line[0] == '\r' )
			continue;
		for( i = 0; i < 6; i++ )
		{
			f[i] = p;
			if( i < 5 )
			{
				if( (p = strchr(p, ',')) == NULL )
					break;
				*p++ = '\0';
			}
		}
		if( i < 6 )
		{
			ShowError("quest_read_targets: line %d: 6 columns expected\n", ln);
			continue;
		}
		f[5][strcspn(f[5], "\r\n")] = '\0';
		if( (idx = quest_search_db(atoi(f[0]))) < 0 )
		{
			ShowError("quest_read_targets: line %d: quest %d not in quest_db.txt\n", ln, atoi(f[0]));
			continue;
		}
		slot = atoi(f[1]) - 1;
		count = atoi(f[2]);
		if( slot < 0 || slot >= MAX_QUEST_OBJECTIVES || count <= 0 )
		{
			ShowError("quest_read_targets: line %d: bad objective / count\n", ln);
			continue;
		}
		q = &quest_db[idx];
		q->cond[slot] = true;
		q->count[slot] = count;
		q->mob[slot] = 0;
		q->tmap[slot] = 0;
		q->tmobs[slot] = 0;
		if( strcmp(f[3], "-") != 0 && (q->tmap[slot] = mapindex_name2id(f[3])) == 0 )
			ShowWarning("quest_read_targets: line %d: unknown map '%s' (counts on any map)\n", ln, f[3]);
		if( strcmp(f[4], "-") != 0 )
			for( tok = strtok_r(f[4], ":", &save); tok && q->tmobs[slot] < QUEST_TARGET_MOBS; tok = strtok_r(NULL, ":", &save) )
				q->tmob[slot][q->tmobs[slot]++] = atoi(tok);
		if( q->tmobs[slot] )
			q->mob[slot] = q->tmob[slot][0];	// the quest window's monster
		safestrncpy(q->tlabel[slot], f[5], NAME_LENGTH);
		if( q->num_objectives < slot + 1 )
			q->num_objectives = slot + 1;
		n++;
	}
	fclose(fp);
	ShowStatus("Done reading '"CL_WHITE"%d"CL_RESET"' entries in '"CL_WHITE"%s"CL_RESET"'.\n", n, "quest_db_targets.txt");
}

void do_init_quest(void)
{
	quest_read_db();
}
