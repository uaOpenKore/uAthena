// Copyright (c) uAthena / bornrok.com
// [dbread] The map-server's DB read threads (S. 2026-12-27, Doc/map_read_thread.md): a SELECT the game needs while it runs
// goes to a pool of threads, each with its own connection (async_read.c), and its callback runs on the main loop when the rows are here.
// Only reads: a write and what the game does with it (an item, zeny) stay together on the main loop.
#ifndef _DB_READ_H_
#define _DB_READ_H_

#include "async_read.h"

extern int map_read_thread; // conf/map_athena.conf: 1 = on, 0 = every read on the main loop as before
extern int map_read_threads; // how many

void dbread_init(const char* ip, const char* user, const char* pw, const char* db, int port, const char* codepage);
void dbread_final(void);

/// 1 = the rows will come to cb on the main loop (never from inside this call); 0 = no thread: read it here.
int dbread_submit(const char* sql, async_read_cb cb, int ctx);

/// 1 = a plain SELECT that any connection answers alike: no ROW_COUNT(), LAST_INSERT_ID(), variables or locks.
int dbread_is_plain(const char* sql);

#endif /* _DB_READ_H_ */
