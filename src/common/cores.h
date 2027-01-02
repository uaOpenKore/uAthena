// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder
//
// [multicore] Several cores for the maps of one server. The main loop does the server's own work alone, then cores_run
// lets every core work on its maps at the same time and waits for all of them. Whatever the maps share is behind a
// lock that costs one test of cores_on while only one core works.
// A core that needs what belongs to another one calls cores_alone: the others stop at the end of the callback they
// are in (or where they ask for the same), it goes on alone until its own callback ends (cores_point).
#ifndef _CORES_H_
#define _CORES_H_

#include "cbasetypes.h"
#include <pthread.h>
#include <time.h>

#define CORES_MAX 16

/// Another core may be running right now. Changes only while all the others stand still.
extern bool cores_on;
/// Inside of cores_run: what is freed now may still be in somebody's hands on another core.
extern bool cores_active;
extern WORLD_LOCAL int core_id; // 0 = the main thread

#define CORES_LOCK(m) do { if (cores_on) pthread_mutex_lock(m); } while (0)
#define CORES_UNLOCK(m) do { if (cores_on) pthread_mutex_unlock(m); } while (0)

/// Starts n - 1 threads; thread_init runs in each of them first, thread_final last. Returns how many cores there are.
int cores_init(int n, void (*thread_init)(void), void (*thread_final)(void));
void cores_final(void);
int cores_num(void);

/// Which core works on a world (timer.h); the server itself is always the main thread's. NULL = all on core 0.
extern unsigned char* cores_of_world;
/// What each world has cost so far, in ns: only its core adds to it. NULL = nobody asks.
extern int64* cores_world_ns;
static inline int64 cores_clock(void)
{
	struct timespec t;
	if (cores_world_ns == NULL)
		return 0;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64)t.tv_sec * 1000000000 + t.tv_nsec;
}
#define CORES_SPENT(w, since) do { if (cores_world_ns) cores_world_ns[w] += cores_clock() - (since); } while (0)
#define CORE_OF(w) (cores_of_world && (w) > 0 ? cores_of_world[w] : 0)

/// Less work than this many callbacks, packets or messages is not worth waking the other cores: the main thread does it
/// alone, sooner than they would be up. (A build for the race tests sets it to 1: then every round is shared.)
#ifndef CORES_FEW
#define CORES_FEW 16
#endif

/// work(core) on every core at once; returns when the last one is done.
void cores_run(void (*work)(int core));

/// From here to the next cores_point nobody else runs. Never call it with a lock held.
void cores_alone(void);
/// Called when a core is alone (begin) and right before the others go on.
extern void (*cores_alone_hook)(bool begin);
/// Called at the end of cores_run, when all of them are done.
extern void (*cores_end_hook)(void);
/// A callback is over: lets the others go on, or stands still for one that has to be alone.
void cores_point(void);
/// How often and how long (us) cores had to wait for each other to be alone; resets the counters.
void cores_metric(unsigned int* times, unsigned int* us);

#endif /* _CORES_H_ */
