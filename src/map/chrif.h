// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#ifndef _CHRIF_H_
#define _CHRIF_H_

struct auth_node{
	int account_id, login_id1, login_id2, sex, fd;
	int connect_until_time; // # of seconds 1/1/1970 (timestamp): Validity limit of the account (0 = unlimited)
	struct map_session_data *sd;	//Data from logged on char.
	struct mmo_charstatus *char_dat;	//Data from char server.
	t_tick node_created; //For node auto-deleting
	unsigned int auth_seq; // [auth-queue] connection id (sd->auth_seq) of the waiting session; checked together with fd + sd
	unsigned retry : 1;    // [auth-queue] marker: this login's data arrived while the same char was still on the map (stale, discarded) -> its client gets code 8 to log in again
};

void chrif_setuserid(char* id);
void chrif_setpasswd(char* pwd);
void chrif_checkdefaultlogin(void);
int chrif_setip(const char* ip);
void chrif_setport(uint16 port);

int chrif_isconnected(void);
void chrif_wait_final_saves(int timeout_ms); // [finalsave] do_final
int chrif_autotrade_load(int account_id, int char_id, int sex); // [autotrade]
int chrif_playlimit_block(int account_id, int seconds); // [playlimit] the login-server refuses the account for a while
int chrif_autotrade_notonline(struct map_session_data* sd); // [autotrade]
int chrif_onlinestat_paid(struct map_session_data* sd, int minutes, int kind); // [onlinestat]

extern int chrif_connected;
extern int other_mapserver_count;

void chrif_authreq(struct map_session_data* sd);
void chrif_authok(int fd);
void chrif_auth_delete_sd(struct map_session_data* sd);
int chrif_scdata_request(int account_id, int char_id);
int chrif_save(struct map_session_data* sd, int flag);
int chrif_charselectreq(struct map_session_data* sd, uint32 s_ip);
void check_fake_id(int fd, struct map_session_data *sd, int target_id);
int chrif_changemapserver(struct map_session_data* sd, short map, int x, int y, uint32 ip, uint16 port);

int chrif_searchcharid(int char_id);
int chrif_changegm(int id,const char *pass,int len);
int chrif_changeemail(int id, const char *actual_email, const char *new_email);
int chrif_char_ask_name(int id, char * character_name, short operation_type, int year, int month, int day, int hour, int minute, int second);
int chrif_reloadGMdb(void);
int chrif_updatefamelist(struct map_session_data *sd);
int chrif_buildfamelist(void);
int chrif_save_scdata(struct map_session_data *sd);
int chrif_ragsrvinfo(int base_rate,int job_rate, int drop_rate);
int chrif_char_offline(struct map_session_data *sd);
int chrif_char_reset_offline(void);
int send_users_tochar(int tid, t_tick tick, intptr_t id, intptr_t data);
int chrif_char_online(struct map_session_data *sd);
int chrif_changesex(int id, int sex);
int chrif_chardisconnect(struct map_session_data *sd);
int check_connect_char_server(int tid, t_tick tick, intptr_t id, intptr_t data);

int do_final_chrif(void);
int do_init_chrif(void);

int chrif_flush_fifo(void);

extern int char_fd;
/// Where to write what goes to the char-server: while several cores run, each has a buffer of its own (world.c).
#define chrif_fd() (cores_active ? socket_side() : char_fd)
#include "../common/cores.h"

#endif /* _CHRIF_H_ */
