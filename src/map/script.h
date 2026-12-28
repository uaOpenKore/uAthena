// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#ifndef _SCRIPT_H_
#define _SCRIPT_H_

extern WORLD_LOCAL int potion_flag; //For use on Alchemist improved potions/Potion Pitcher. [Skotlex]
extern WORLD_LOCAL int potion_hp, potion_per_hp, potion_sp, potion_per_sp;
extern WORLD_LOCAL int potion_target;

extern struct Script_Config {
	unsigned verbose_mode : 1;
	unsigned warn_func_mismatch_paramnum : 1;
	int check_cmdcount;
	int check_gotocount;

	unsigned event_script_type : 1;
	unsigned event_requires_trigger : 1;
	char die_event_name[NAME_LENGTH];
	char kill_pc_event_name[NAME_LENGTH];
	char kill_mob_event_name[NAME_LENGTH];
	char login_event_name[NAME_LENGTH];
	char logout_event_name[NAME_LENGTH];
	char loadmap_event_name[NAME_LENGTH];
	char baselvup_event_name[NAME_LENGTH];
	char joblvup_event_name[NAME_LENGTH];
} script_config;

struct script_data {
	int type;
	union script_data_val {
		intptr_t num;
		char *str;
	} u;
	struct linkdb_node** ref;
};

// Moved defsp from script_state to script_stack since
// it must be saved when script state is RERUNLINE. [Eoe / jA 1094]
struct script_code {
	int script_size;
	unsigned char* script_buf;
	struct linkdb_node* script_vars;
};

struct script_stack {
	int sp;// number of entries in the stack
	int sp_max;// capacity of the stack
	int defsp;
	struct script_data *stack_data;// stack
	struct linkdb_node **var_function;	//
};

struct script_state {
	struct script_stack* stack;
	int start,end;
	int pos,state;
	int rid,oid;
	struct script_code *script, *scriptroot;
	struct sleep_data {
		int tick,timer,charid,world;
	} sleep;
	int freeloop; // [rcmds] freeloop(1): the infinite-loop guard allows 100x the commands and jumps
	int sql_wait; // [dbread] waiting for this query_sql read (0 = none): only its rows resume the script
	int nested; // runs over another script of the player: it must not stop halfway
	int wait_next; // [dialog] stopped at 'next': a CZ_CLOSE_DIALOG now aborts the script (S. 2026-12-20)
};

enum script_parse_options {
	SCRIPT_USE_LABEL_DB = 0x1
};

struct script_code* parse_script(const char* src,const char* file,int line,int options);
void run_script_sub(struct script_code *rootscript,int pos,int rid,int oid, char* file, int lineno);
void run_script(struct script_code*,int,int,int);
struct map_session_data;
// [dialog] CZ_CLOSE_DIALOG at a 'next' or an open menu / input: the script ends on its continuation (S. 2026-12-20)
void script_dialog_cancel(struct map_session_data* sd, int npcid);
void script_run_autobonus(const char *autobonus, int id, int pos);

int set_var(struct map_session_data *sd, char *name, void *val);
intptr_t conv_num(struct script_state *st,struct script_data *data);
const char* conv_str(struct script_state *st,struct script_data *data);

int run_script_timer(int tid, t_tick tick, intptr_t id, intptr_t data);
void run_script_main(struct script_state *st);
int script_waits_sql(struct map_session_data* sd); // [dbread] the player's dialog waits for rows from the DB

void script_stop_sleeptimers(int id);
void script_sleeper_leave(struct script_state* st); // [multicore]
void script_sleeper_arrive(struct script_state* st, int world);
int refine20_skill(struct map_session_data* sd, int idx, int ore); // [refine20] Whitesmith's Weapon Refine
struct linkdb_node* script_erase_sleepdb(struct linkdb_node **list, struct linkdb_node *n);
void script_free_stack(struct script_stack*);
void script_free_code(struct script_code* code);
void script_free_vars(struct linkdb_node **node);

struct dbt* script_get_label_db(void);
struct dbt* script_get_userfunc_db(void);

int script_config_read(char *cfgName);
int do_init_script(void);
// [lang] NPC dialog translation (db/lang_<code>.txt; Ukrainian db/lang_ua.txt)
void script_lang_load(void);
const char* script_lang_text(struct map_session_data* sd, const char* text);
const char* script_lang_menu(struct map_session_data* sd, int npcid, const char* menu, char* out, size_t outlen);
const char* script_lang_npc(struct map_session_data* sd, int npcid, const char* text, char* out, size_t outlen);
const char* script_lang_chat(struct map_session_data* sd, const char* text, char* out, size_t outlen);
int do_final_script(void);
int add_str(const char *p);
int script_reload(void);



#endif /* _SCRIPT_H_ */
