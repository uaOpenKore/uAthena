// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

// [csave] Character-server saves off the main loop (S. 2026-12-07).
//
// The saves the map-servers send (character 0x2b01, variables 0x3004, pet 0x3082, since 2026-12-25 storage 0x3011 and guild storage 0x3019,
// since 2026-12-27 the party changes, quests, achievements, homunculus, mercenary and status changes) used to run their SQL on the
// game thread: when the shared MariaDB was slow (prod 6.12 14-21 h: 93 saves of 0.2-0.6 s) the whole char-server
// waited, and with it every login and map change. Now each save is a job on a "save lane": a worker thread with
// its own DB connection runs the jobs strictly in the order they were submitted (FIFO).
//
// [csave2] There are char_save_threads lanes (S. 2026-12-29). What belongs to an account always goes to the same one, so
// the order of its saves stays; quests, pets... go by their own key. A lane writes everything it finds queued, up to
// char_save_batch jobs, in ONE transaction: the wait for the disk at the COMMIT was most of the time of a save. It never
// waits for more jobs to come. If one job of a transaction fails, all of it is rolled back and each job is run again in a
// transaction of its own, so only the bad one fails. A job may thus run twice: work() starts from scratch, and whatever
// it remembers about the DB it sets in stored().
//
// A job has two halves, like the char-load lane it is built on (char_async_load.h):
//   * work(c, job) runs on the WORKER with the lane connection (c->h). It may only read the job and write the
//     job's result fields and the executor-only state of its kind (the character-save baseline in char.c).
//   * done(job, latest) runs on the GAME thread once the job is finished; latest = 1 when no newer job with the
//     same key was submitted after it. It handles a failure (keeps the data for a retry) and frees the job.
//
// Readers of what the lane writes must not overtake it: a character / account load first waits for that
// character's / account's queued jobs (csave_wait_char / csave_wait_account), maintenance that rewrites the
// tables (archive, id compaction, webstorage, rentals) waits for all of them (csave_wait_all). The waits only block
// when a save of exactly that character is still in the queue, e.g. a relog during a DB stall.
//
// Without the lane (it could not be created) a job runs at once on the game thread, as before.

#ifndef _CHAR_SAVE_H_
#define _CHAR_SAVE_H_

#include <mysql.h>

// One DB connection + a statement buffer. capture = 1: errors go into err (worker; printed later by done()),
// 0: printed at once (game thread, direct callers).
struct csql {
	MYSQL* h;
	char* buf;
	int capture;
	int batch_tx;		// not 0: inside the transaction of several saves, csql_tx_begin/end leave it alone
	unsigned int errnum;	// of the last statement that failed
	char err[512];
};

// Run c->buf. 0 = ok. file/line name the statement in the error text.
int csql_query(struct csql* c, const char* file, int line);
#define CSQL_QUERY(c) csql_query((c), __FILE__, __LINE__)
// The same with another text (not c->buf).
int csql_query_str(struct csql* c, const char* q, const char* file, int line);
// The same for a SELECT in c->buf: its rows (mysql_free_result them), NULL = error.
MYSQL_RES* csql_select(struct csql* c, const char* file, int line);
#define CSQL_SELECT(c) csql_select((c), __FILE__, __LINE__)
// One save = one transaction; csql_tx_end commits when ok and the connection was not re-opened in between.
int csql_tx_begin(struct csql* c);
int csql_tx_end(struct csql* c, int tx, int ok);
// The game-thread connection (mysql_handle + tmp_sql), errors printed.
struct csql* csql_main(void);

struct csave_job;
typedef int  (*csave_work_fn)(struct csql* c, struct csave_job* j);	// 0 = ok
typedef void (*csave_done_fn)(struct csave_job* j, int latest);	// must aFree(j) (and its data)

enum { CSAVE_KEY_CHAR = 1, CSAVE_KEY_CHARREG, CSAVE_KEY_ACCREG, CSAVE_KEY_PET, CSAVE_KEY_STORAGE, CSAVE_KEY_GSTORAGE,
	CSAVE_KEY_PARTY, CSAVE_KEY_QUEST, CSAVE_KEY_ACHIEVEMENT, CSAVE_KEY_HOMUN, CSAVE_KEY_MERCENARY, CSAVE_KEY_SCDATA,
	CSAVE_KEY_NEWCHAR, CSAVE_KEY_NEWPARTY, // key 0: all on one lane, each sees the names the ones before it took
	CSAVE_KEY_LAST = CSAVE_KEY_NEWPARTY };

struct csave_job {
	int account_id, char_id;	// what csave_wait_account / csave_wait_char wait for (0 = none)
	int key_kind, key;		// a newer job with the same key supersedes this one (see done's latest)
	csave_work_fn work;
	csave_done_fn done;
	void (*stored)(struct csave_job* j);	// WORKER, after the COMMIT, may be NULL: what the next save counts on being in the DB
	int barrier;		// 1: touches rows of other accounts: runs after everything submitted before it, before all after it
	int ok;			// result, set by the lane
	char err[512];		// the first failed statement, set by the lane
	unsigned int seq;	// internal
	int total_ms;		// queue + run time, set when finished
	long long t_submit;	// internal
};

// WORKER: run the INSERT in c->buf. The id it got, 0 = the id does not fit an int (the row is taken out again), -1 = DB error.
int csql_insert_id(struct csql* c, const char* table, const char* id_column);

extern int char_save_threads, char_save_batch;	// char_athena.conf
void csave_init(const char* ip, const char* user, const char* pw, const char* db, int port, const char* codepage);
void csave_final(void);	// waits for everything queued, then stops the lane

// Takes the job (allocate it with aMalloc/aCalloc; done frees it).
void csave_submit(struct csave_job* j);

int csave_pending_char(int char_id);
int csave_pending_account(int account_id);
int csave_pending_all(void);
// Block until the queued jobs are written (at most timeout). 1 = drained.
int csave_wait_char(int char_id);
int csave_wait_account(int account_id);
int csave_wait_all(void);
// The same for one key (a pet: CSAVE_KEY_PET, pet_id).
int csave_pending_key(int kind, int key);
int csave_wait_key(int kind, int key);

// Metrics: jobs submitted / failed / waits that blocked, slowest job (ms) since the last call (then reset).
void csave_batch_metrics(unsigned int* transactions, unsigned int* jobs, int* most, unsigned int* broken);	// since the last call
void csave_metrics(unsigned int* submitted, unsigned int* failed, unsigned int* waits, int* max_ms, int* queued);

#endif /* _CHAR_SAVE_H_ */
