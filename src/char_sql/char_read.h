// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

// [cread] Character-server reads off the main loop (S. 2026-12-27).
//
// What a map-server asks for (variables 0x3005, storage 0x3010, guild storage 0x3018, guild 0x3031, party 0x302x, quests 0x3060,
// achievements 0x3062, mercenary 0x3071, pet 0x3081, homunculus 0x3091, status changes 0x2afc) and the character list of a login
// used to be read from the DB on the game thread: while the DB hung, the whole char-server waited. Now a pool of
// threads (char_read_threads, each with its own DB connection) reads; the game thread goes on and answers when the result is
// there. The character loads (char select, autotrade shops after a restart) run on the same pool.
//
// A question goes to the first free thread. One kind of data never takes more than half of them: a table that hangs does not
// stop the reads of the others.
//
// A worker ONLY reads, into the buffer of its job. Everything else is the game thread's: which jobs there are, who
// waits for them and which data is the newest. The rules:
//   * Memory is newer than the DB. Each kind has a newest() that returns the data whose save has not reached the DB
//     yet (queued at the save lane, or failed and kept for a retry). While there is some, it is the answer and the DB
//     is not asked.
//   * Whoever changes the rows of a key calls cread_touch() (a save: after newest() knows its data). A read running at
//     that moment is not used: the waiters get the newest data at once, or the rows are read again.
//   * Nothing is kept once it is in the DB: other programs change these tables too, and an old copy here would hide
//     their change until the next save wrote over it.
//   * A read that fails is repeated; it is never answered as if there was no data (the map-server's next save would
//     delete the stored rows).
//   * One read per key at a time: the same question asked meanwhile waits for it.
//
// Without the thread (char_read_thread: 0, or it could not be started) cread_request returns 0 and the caller reads
// on the game thread, as before.

#ifndef _CHAR_READ_H_
#define _CHAR_READ_H_

#include "char_save.h" // struct csql

enum { CREAD_CHARREG = 1, CREAD_ACCREG, CREAD_STORAGE, CREAD_GSTORAGE, CREAD_GUILD, CREAD_QUEST, CREAD_ACHIEVEMENT,
	CREAD_PET, CREAD_HOMUN, CREAD_MERCENARY, CREAD_SCDATA, CREAD_PARTY, CREAD_CHARLIST, CREAD_SHOPCHAR,
	CREAD_CHARNAME, CREAD_LAST = CREAD_CHARNAME };

// WORKER thread: read the key's data into data (zeroed), through c only. 0 = ok.
typedef int (*cread_work_fn)(struct csql* c, int kind, int key, void* data);
// Game thread: the data of the key that is not in the DB yet, NULL if the DB is up to date.
typedef const void* (*cread_newest_fn)(int kind, int key);
// Game thread: answer the map-server connection fd; a and b are what it asked with.
typedef void (*cread_reply_fn)(int fd, int a, int b, int kind, const void* data);
// Game thread, optional: the data has been read and is about to be the answer (it may be corrected here).
typedef void (*cread_loaded_fn)(int kind, int key, void* data);
// Game thread, optional: the reads were given up, this one gets no data.
typedef void (*cread_failed_fn)(int fd, int a, int b, int kind, int key);

struct cread_def {
	const char* name;
	size_t size;	// of the data
	int tries;	// a read that fails is repeated once a second, this often in all
	cread_work_fn work;
	cread_newest_fn newest;
	cread_reply_fn reply;
	cread_loaded_fn loaded;
	cread_failed_fn failed;
};

extern int char_read_thread, char_read_threads;	// char_athena.conf
struct ACharLane* cread_pool(void);	// for the character loads (class 0); NULL = there is none

void cread_register(int kind, const struct cread_def* def);
void cread_init(const char* ip, const char* user, const char* pw, const char* db, int port, const char* codepage);
void cread_drain(void);
void cread_final(void);	// before what the newest functions use goes away

// The char-server itself goes on when the key's data is in memory (what loaded() put there) or known to be missing:
// fn(key, 1, arg), at once or later; 0 = the read failed for good; -1 = the server stops: only free arg.
typedef void (*cread_then_fn)(int key, int ok, void* arg);
void cread_then(int kind, int key, cread_then_fn fn, void* arg);
int cread_known(int kind);	// has the kind been registered?
// Work of another sort on the pool: work(conn, ctx) on a thread, then done(ctx) on the game thread (it frees ctx).
#define CREAD_TASK_CREATE 30	// classes: one never takes more than half of the threads
#define CREAD_TASK_LOOKUP 31
void cread_task(int cls, void* ctx, void (*work)(MYSQL* conn, void* ctx), void (*done)(void* ctx));
// A timer that looks whether there is something to do: ask on the pool, fn() on the game thread only if q has a row. *busy
// (static, 0) is 1 while it is asked: another call does nothing then.
void cread_if_any(int* busy, const char* q, void (*fn)(void));
// Which connection asked: a reply must not go to the next one that got the same fd. 0 = none.
unsigned int cread_conn(int fd);
int cread_conn_alive(int fd, unsigned int conn);
#define CREAD_NO_FD (-1)	// the request of the char-server itself: it has no connection that can go away
// 1 = answered or will be, 0 = no read thread: the caller reads and answers itself.
int cread_request(int kind, int key, int fd, int a, int b);
// The same, and without the thread it reads and answers right here.
void cread_load(int kind, int key, int fd, int a, int b);
void cread_touch(int kind, int key);
void cread_touch_all(void);
// The map-server connection fd is gone: its questions are dropped (the next connection may get the same fd).
void cread_fd_closed(int fd);

#endif /* _CHAR_READ_H_ */
