// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

// Asynchronous character-load lane for the char-server.
//
// This is the READ counterpart to the map server's async_db write line, built
// by the same proven pattern (worker thread + its own MySQL connection + a
// request queue drained FIFO + a completion queue), but generalised to run an
// arbitrary *job* so it can execute the 8 dependent SELECTs of a full character
// load in a single round-trip.
//
// A job has two halves:
//   * work_fn(conn, ctx) runs on the WORKER thread with the lane's OWN MySQL
//     connection. It may run any number of queries and must write its results
//     ONLY into ctx (a caller-owned struct). It must NEVER touch live game
//     state (no shared caches, no session[], no sending) - that is not thread
//     safe.
//   * done_fn(ctx) runs on the GAME thread when poll() dispatches the finished
//     job. All game-state mutation and all network sends happen here. done_fn
//     owns ctx and must free it.
//
// So the game loop is never blocked on a character load, yet every byte of
// game-state mutation still happens single-threaded on the game thread.

#ifndef _CHAR_ASYNC_LOAD_H_
#define _CHAR_ASYNC_LOAD_H_

#ifndef CHAR_ASYNC_LOAD_TEST
#include <mysql.h>
#endif

typedef struct ACharLane ACharLane;

#ifdef CHAR_ASYNC_LOAD_TEST
typedef void MYSQL; // test build: the worker never dereferences the connection
#endif

// Runs on the worker thread with the lane's own connection. Fill ctx only.
typedef void (*acl_work_fn)(MYSQL* conn, void* ctx);
// Runs on the game thread via acl_poll(). Owns ctx; must free it.
typedef void (*acl_done_fn)(void* ctx);

// Create and start the lane with its own DB connection. Returns NULL on failure
// (the caller should then fall back to a synchronous load).
ACharLane* acl_create(const char* name, const char* ip, const char* user,
                      const char* pw, const char* db, int port, const char* codepage,
                      acl_work_fn work_fn, acl_done_fn done_fn);

// The same with several threads, each with its own connection: a job goes to the first free one, so jobs may finish in
// another order than they were submitted.
#define ACL_MAX_THREADS 16
#define ACL_CLASSES 32
ACharLane* acl_create_pool(const char* name, const char* ip, const char* user,
                      const char* pw, const char* db, int port, const char* codepage,
                      acl_work_fn work_fn, acl_done_fn done_fn, int threads);
// One thread that is given everything queued, up to batch jobs at once, oldest first (acl_submit; done_fn as usual).
typedef void (*acl_batch_fn)(MYSQL* conn, void** ctx, int n);
#define ACL_MAX_BATCH 256
ACharLane* acl_create_batch(const char* name, const char* ip, const char* user,
                      const char* pw, const char* db, int port, const char* codepage,
                      acl_batch_fn batch_fn, acl_done_fn done_fn, int batch);
#define ACL_MAX_QUEUE 65536 // hard cap on queued jobs: acl_submit returns 0 then
// Enqueue a job with its own work and done. cls (0 .. ACL_CLASSES-1): the jobs of one class never take more than half of the
// threads (rounded up), so that a table that hangs leaves some to the others. Otherwise like acl_submit.
int acl_submit_job(ACharLane* h, void* ctx, int cls, acl_work_fn work_fn, acl_done_fn done_fn);
// The most threads that worked at the same time since the last call. For metrics.
int acl_busy_max(ACharLane* h);

// Enqueue one job. ctx is owned by the caller until done_fn frees it. Returns 1
// if queued, 0 if dropped (NULL lane/ctx or queue full). Game thread only.
int acl_submit(ACharLane* h, void* ctx);

// Dispatch all finished jobs to done_fn on the calling (game) thread. Returns
// the number dispatched. Call once per tick; cheap when nothing is ready.
int acl_poll(ACharLane* h);

// [wakeup] An eventfd that becomes readable when a finished job is waiting for acl_poll(), so the game
// loop can wake on it instead of polling on a timer. -1 if the lane has none (then poll on a timer).
// The lane owns it: stop watching it before acl_destroy() closes it.
int acl_wake_fd(ACharLane* h);
// Make the wake fd quiet again (call before acl_poll(); a job finishing after this signals it anew).
void acl_wake_drain(ACharLane* h);

// Jobs submitted but not yet dispatched by poll(). For metrics.
unsigned int acl_pending(ACharLane* h);

// Stop and join the worker, discard anything in flight WITHOUT calling done_fn
// (so the caller must not rely on done_fn for cleanup at shutdown). NULL-safe.
void acl_destroy(ACharLane* h);

#ifdef CHAR_ASYNC_LOAD_TEST
void     acl_test_run_worker_once(ACharLane* h); // process one queued job synchronously
unsigned acl_test_submitted(void);
#endif

#endif /* _CHAR_ASYNC_LOAD_H_ */
