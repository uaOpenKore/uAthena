// [perf] Off-thread socket send worker.
//
// Moves the send() syscalls (and the kernel TCP/IP/qdisc work they drive) off
// the single game-loop thread onto threads of its own, so a burst of outbound
// traffic no longer steals CPU from the tick. OFF by default; the game loop's
// inline send path is unchanged unless this is enabled.
//
// Threading contract (mirrors log_async/async_db): the worker NEVER touches live
// game state. The game thread hands it OWNED COPIES of already-built packet bytes
// via sendworker_send(); the worker only owns those copies and the raw fd number.
// Per-fd send state lives in a stable fd-indexed array (never freed with the
// session), so freeing a session can't dangle the worker. The game thread keeps
// ownership of close(): sendworker_release() makes the worker drop/finish any
// work for an fd and blocks until nothing is in-flight, so close()+fd-reuse can
// never race a send to the wrong client.
#ifndef _SEND_WORKER_H_
#define _SEND_WORKER_H_

#include <stddef.h>

// Unsent bytes one client connection may have waiting (send worker queue, or the write buffer when sending
// inline). More means it does not read what it is sent: the connection is closed (eAthena's WFIFO_MAX idea).
#define SW_QUEUE_MAX (2*1024*1024)

// How many send threads run (S. 2026-12-28): a thread more when the running ones are SW_LOAD_HIGH % busy, one less
// at SW_LOAD_LOW %, held for so many seconds. SW_LOAD_AFTER keeps it from flapping: a thread is only removed when
// the others would stay under that load (from 2 to 1: at 35 %, since 40 % of two threads is 80 % of one).
#define SW_THREADS_MAX 16
#define SW_LOAD_HIGH 80
#define SW_LOAD_LOW 40
#define SW_LOAD_AFTER 70
#define SW_HIGH_SEC 3
#define SW_LOW_SEC 60

#ifdef MINICORE
// MINICORE tools (e.g. ladmin) never send off-thread — stub everything inline so
// they don't have to link the worker.
static inline void sendworker_init(void) {}
static inline void sendworker_final(void) {}
static inline int sendworker_send(int fd, const unsigned char *buf, size_t len) { (void)fd; (void)buf; (void)len; return 0; }
static inline void sendworker_release(int fd) { (void)fd; }
static inline void sendworker_reset(int fd) { (void)fd; }
static inline void sendworker_set_coalesce(int ms) { (void)ms; }
static inline void sendworker_set_pool(int on) { (void)on; }
static inline size_t sendworker_qbytes(int fd) { (void)fd; return 0; }
static inline int sendworker_balance(int max, int *load) { (void)max; *load = 0; return 0; }
#else

// Start/stop the worker thread. Idempotent. Call before accepting clients.
void sendworker_init(void);
void sendworker_final(void);

// Hand off len bytes to be sent on fd (a private copy is made). FIFO per fd.
int sendworker_send(int fd, const unsigned char *buf, size_t len); // -1: over SW_QUEUE_MAX, nothing queued

// [metrics] Unsent bytes the worker holds for fd (queued or mid-send).
size_t sendworker_qbytes(int fd);

// Call once a second from the game thread: measures how busy the threads were since the last call (*load, % of one
// core per thread) and starts or stops one, up to max. Returns the number of threads that run now.
int sendworker_balance(int max, int *load);
// The decision alone (tests), called once a second: the number of threads wanted. hi/lo: seconds held so far.
int sendworker_decide(int n, int max, int load, int *hi, int *lo);
int sendworker_set_threads(int n);

// Before closing fd: drop queued data, wait until the worker is not mid-send on
// it. After this returns the caller may safely close()/reuse the fd.
void sendworker_release(int fd);

// Before reusing fd for a new connection: clear any residual state.
void sendworker_reset(int fd);

// Send-coalescing window in milliseconds: 0 or negative = off; >0 = hold an fd's
// lone sub-segment dribble up to this long so the small packets that pile up go
// out as one send(). Bulk (>= ~1 segment) and EAGAIN drains always flush at once.
void sendworker_set_coalesce(int ms);

// [perf 5a] Chunk recycling pool: 1 = recycle freed send buffers (default), 0 =
// plain malloc/free per send. Behaviour-identical; for A/B and as a kill-switch.
void sendworker_set_pool(int on);

#endif /* MINICORE */
#endif /* _SEND_WORKER_H_ */
