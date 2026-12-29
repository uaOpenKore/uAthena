// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#ifndef _INTER_SQL_H_
#define _INTER_SQL_H_

#ifndef _CBASETYPES_H_
#include "../common/cbasetypes.h"
#endif

int inter_init_sql(const char *file);
void inter_final(void);
void inter_write(const char* sql);	// [dbasync] queued write (charlog, guild tables)
void inter_write_sync(void);
int inter_write_sync_any(int timeout_sec); // [cread] from any thread: 1 = everything queued by now is in the DB
int inter_write_threaded(void); // 0: inter_write_sync_any is not to be used	// [dbasync] wait until the queued writes are in the DB
int inter_parse_frommap(int fd);
int inter_mapif_init(int fd);
int mapif_send_gmaccounts(void);
void mapif_send_maxid(int, int);
int mapif_disconnectplayer(int fd, int account_id, int char_id, int reason);

int inter_check_length(int fd,int length);
extern int inter_recv_packet_length[]; // by packet id - 0x3000

int inter_log(char *fmt,...);

#define inter_cfgName "conf/inter_athena.conf"

extern unsigned int party_share_level;
extern char inter_log_filename[1024];

//add include for DBMS(mysql)
#include <mysql.h>

extern MYSQL mysql_handle;
extern char tmp_sql[65535];
extern MYSQL_RES* 	sql_res ;
extern MYSQL_ROW	sql_row ;
extern int 	sql_cnt;

extern MYSQL lmysql_handle;
extern MYSQL_RES* 	lsql_res ;
extern MYSQL_ROW	lsql_row ;

extern int char_server_port;
extern char char_server_ip[32];
extern char char_server_id[32];
extern char char_server_pw[32];
extern char char_server_db[32];

extern int login_db_server_port;
extern char login_db_server_ip[32];
extern char login_db_server_id[32];
extern char login_db_server_pw[32];
extern char login_db_server_db[32];

extern char main_chat_nick[16];

int inter_accreg_tosql(int account_id, int char_id, struct accreg *reg, int type);

// One save = one transaction: sql_tx_begin() before its statements, sql_tx_end(no statement failed) after
// them; returns 1 when committed, 0 when rolled back.
int sql_tx_begin(void);
int sql_tx_end(int ok);

#endif /* _INTER_SQL_H_ */
