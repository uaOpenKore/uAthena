// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#include "cores.h"
#include <sys/types.h>

#include "../common/cbasetypes.h"
#include "../common/malloc.h"
#include "../common/showmsg.h"
#include "timer.h"

#include <sys/socket.h>
#include <sys/time.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// ^C}[ulBX^[ANCAg
// T[o[ATIMER_MIN_INTERVAL B

// If the server shows no reaction when processing thousands of monsters
// or connected by many clients, please increase TIMER_MIN_INTERVAL.

#define TIMER_MIN_INTERVAL 50

// timers. [multicore] The table grows by chunks and never moves, so a timer keeps its id and its address for life:
// a player changing maps takes its timers along (timer_unit_moved) without one field holding a timer id changing.
#define TIMER_CHUNK_BITS 10
#define TIMER_CHUNK (1<<TIMER_CHUNK_BITS)
#define TIMER_CHUNK_MAX 16384 // 16M timers
static struct TimerData* timer_chunk[TIMER_CHUNK_MAX];
#define TD(tid) (timer_chunk[(tid)>>TIMER_CHUNK_BITS][(tid)&(TIMER_CHUNK-1)])
static int timer_data_num	= 0; // ids given out so far (a new one is taken only when the free list is empty)

// free timers
static int* free_timer_list		= NULL;
static int free_timer_list_max	= 0;
static int free_timer_list_pos	= 0;

// timer min-heap: timer_heap[] holds tid's ordered so the soonest-to-expire
// sits at the root (index 0). heap_pos is the back-reference to
// each tid's slot, so settick/delete can relocate a timer in O(log n).
// Replaces the old O(n) insertion-sorted array (the [FlavioJS] TODO).
// [multicore] One heap per world. A world is what one core works on at a time: 0 = the server itself, m+1 = map m.
// Login and char servers have world 0 only. world_next[] keeps the root's tick side by side for do_timer's scan.
struct timer_world { int* heap; int num, max; };
#define TIMER_NEVER INT64_MAX
static struct timer_world world0;
static struct timer_world* worlds = &world0;
static t_tick world_next0 = TIMER_NEVER;
static t_tick* world_next = &world_next0;
static int worlds_num = 1;
static int due0, *due = &due0, due_num;      // timer_scan: the worlds where something is due
static pthread_mutex_t timer_lock = PTHREAD_MUTEX_INITIALIZER; // [multicore] the ids and the heap of world 0
static int timer_total = 0;                // timers in all heaps
WORLD_LOCAL int timer_cur_world = 0;                   // the world whose code runs now
WORLD_LOCAL TimerFunc timer_cur_func = NULL;            // the callback that runs now, NULL outside of do_timer
WORLD_LOCAL void (*timer_after_hook)(void) = NULL;     // set only while there is something to do after a callback
bool (*timer_round_hook)(void) = NULL;
TimerWorldHook timer_world_hook = NULL;    // map-server: which world a new timer belongs to

// [metrics] LOOPMETRIC (core.c): 0 off, 1 summaries, 2 summaries + events. Set from the server's main conf.
int metrics_log = 2;
double timer_metric_world_ms[2];
unsigned int timer_metric_run = 0;        // timer callbacks run
t_tick timer_metric_slow_ms = 0;           // slowest callback since timer_metric_reset_slow()
TimerFunc timer_metric_slow_func = NULL;

// for debug
struct timer_func_list {
	struct timer_func_list* next;
	TimerFunc func;
	char* name;
};
static struct timer_func_list* tfl_root = NULL;

time_t start_time;

/// Sets the name of a timer function.
int add_timer_func_list(TimerFunc func, char* name)
{
	struct timer_func_list* tfl;

	if (name) {
		for( tfl=tfl_root; tfl != NULL; tfl=tfl->next )
		{// check suspicious cases
			if( func == tfl->func )
				ShowWarning("add_timer_func_list: duplicating function %p(%s) as %s.\n",(void*)tfl->func,tfl->name,name);
			else if( strcmp(name,tfl->name) == 0 )
				ShowWarning("add_timer_func_list: function %p has the same name as %p(%s)\n",(void*)func,(void*)tfl->func,tfl->name);
		}
		CREATE(tfl,struct timer_func_list,1);
		tfl->next = tfl_root;
		tfl->func = func;
		tfl->name = aStrdup(name);
		tfl_root = tfl;
	}
	return 0;
}

/// Returns the name of the timer function.
char* search_timer_func_list(TimerFunc func)
{
	struct timer_func_list* tfl;

	for( tfl=tfl_root; tfl != NULL; tfl=tfl->next )
		if (func == tfl->func)
			return tfl->name;

	return "unknown timer function";
}

/*----------------------------
 * 	Get tick time
 *----------------------------*/
static WORLD_LOCAL t_tick gettick_cache;
static WORLD_LOCAL int gettick_count;

// [clock] The tick is a MONOTONIC millisecond clock, so a wall-clock step -- an NTP step, a VM clock catching
// up after a pause, a manual date change -- does not move it. A forward step used to make every pending timer
// due at once (a do_timer storm); a backward step froze all timers (mob AI, walking, regen, skill delays) for
// the length of the step.
// It starts at TICK_START_MS when the process starts and is 64-bit [tick64]: it never wraps (the 32-bit one,
// anchored to the wall clock, wrapped every 49.7 days at a fixed moment and spent half of that time where
// DIFF_TICK against a field still 0 is negative). Nothing compares ticks across processes or restarts
// (inter-server packets carry none, sc_data saves the time left, scripts do not keep gettimetick(0)). One day
// rather than 0, so that "tick - delay" taken right after the start stays positive.
static int64 gettick_mono_offset;
static bool gettick_mono_anchored = false;

int64 thread_cpu_us(void)
{
#if defined(CLOCK_THREAD_CPUTIME_ID)
	struct timespec ts;
	if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0)
		return (int64)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
#endif
	return 0;
}

t_tick gettick_nocache(void)
{
	struct timeval tval;
	struct timespec ts;
	int64 mono;

	gettick_count = 256;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) { // never fails on Linux; keep the old clock just in case
		gettimeofday(&tval, NULL);
		return gettick_cache = (t_tick)tval.tv_sec * 1000 + tval.tv_usec / 1000;
	}
	mono = (int64)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
	if (!gettick_mono_anchored) {
		gettick_mono_offset = (int64)TICK_START_MS - mono;
		gettick_mono_anchored = true;
	}
	return gettick_cache = mono + gettick_mono_offset;
}

t_tick gettick(void)
{
	if (--gettick_count < 0)
		return gettick_nocache();

	return gettick_cache;
}

/*======================================
 * 	CORE : Timer min-heap
 *--------------------------------------*/
#define SOONER(a,b) (DIFF_TICK(TD(a).tick, TD(b).tick) < 0)
#define PLACE(w,pos,tid) do { (w)->heap[pos] = (tid); TD(tid).heap_pos = (pos); } while(0)

/// Moves the timer at heap position pos up toward the root until the heap property holds.
static void heap_sift_up(struct timer_world* w, int pos)
{
	int tid = w->heap[pos];
	while (pos > 0) {
		int parent = (pos - 1) / 2;
		if (!SOONER(tid, w->heap[parent]))
			break; // parent already expires no later -> heap ok
		PLACE(w, pos, w->heap[parent]);
		pos = parent;
	}
	PLACE(w, pos, tid);
}

/// Moves the timer at heap position pos down toward the leaves until the heap property holds.
static void heap_sift_down(struct timer_world* w, int pos)
{
	int tid = w->heap[pos];
	int half = w->num / 2; // first leaf index
	while (pos < half) {
		int child = 2 * pos + 1; // left child
		if (child + 1 < w->num && SOONER(w->heap[child+1], w->heap[child]))
			child++; // right child expires sooner
		if (!SOONER(w->heap[child], tid))
			break; // soonest child expires no sooner -> heap ok
		PLACE(w, pos, w->heap[child]);
		pos = child;
	}
	PLACE(w, pos, tid);
}

static void world_next_update(int wi)
{
	world_next[wi] = worlds[wi].num ? TD(worlds[wi].heap[0]).tick : TIMER_NEVER;
}

/// Adds a timer to the heap of its world. O(log n).
static void push_timer_heap(int tid)
{
	int wi = TD(tid).world;
	struct timer_world* w = &worlds[wi];

	if (w->num >= w->max) {
		w->max = w->max ? w->max * 2 : 16;
		RECREATE(w->heap, int, w->max);
	}
	w->heap[w->num] = tid;
	heap_sift_up(w, w->num++);
	__atomic_add_fetch(&timer_total, 1, __ATOMIC_RELAXED);
	world_next_update(wi);
}

/// Takes the timer at position pos out of the heap of world wi. O(log n).
static int heap_remove(int wi, int pos)
{
	struct timer_world* w = &worlds[wi];
	int tid = w->heap[pos], last = w->heap[--w->num];

	TD(tid).heap_pos = -1;
	if (pos < w->num) {
		PLACE(w, pos, last);
		if (pos > 0 && SOONER(last, w->heap[(pos-1)/2]))
			heap_sift_up(w, pos);
		else
			heap_sift_down(w, pos);
	}
	__atomic_sub_fetch(&timer_total, 1, __ATOMIC_RELAXED);
	world_next_update(wi);
	return tid;
}

/// Makes room for worlds 0..n-1. The timers already there stay where they are.
void timer_set_worlds(int n)
{
	struct timer_world* w;
	t_tick* next;
	int i, *d;

	if (n <= worlds_num)
		return;
	CREATE(d, int, n);
	if (due != &due0)
		aFree(due);
	due = d;
	CREATE(w, struct timer_world, n);
	CREATE(next, t_tick, n);
	memcpy(w, worlds, worlds_num * sizeof(*w));
	memcpy(next, world_next, worlds_num * sizeof(*next));
	for (i = worlds_num; i < n; i++)
		next[i] = TIMER_NEVER;
	if (worlds != &world0) {
		aFree(worlds);
		aFree(world_next);
	}
	worlds = w;
	world_next = next;
	worlds_num = n;
}

/// Moves the pending timers that want() accepts from one world to another; returns how many. Ids do not change.
int* timer_take(int from, int* count, bool (*want)(struct TimerData* td, void* arg), void* arg)
{
	struct timer_world* w;
	int i, n = 0, *list;

	*count = 0;
	if (from < 0 || from >= worlds_num || worlds[from].num == 0)
		return NULL;
	w = &worlds[from];
	// counted first: a big heap gives away a few. Collected before the first goes: taking one out reorders the heap
	for (i = 0; i < w->num; i++)
		if (TD(w->heap[i]).func != NULL && want(&TD(w->heap[i]), arg))
			n++;
	if (n == 0)
		return NULL;
	CREATE(list, int, n);
	for (i = n = 0; i < w->num; i++)
		if (TD(w->heap[i]).func != NULL && want(&TD(w->heap[i]), arg))
			list[n++] = w->heap[i];
	for (i = 0; i < n; i++) {
		heap_remove(from, TD(list[i]).heap_pos);
		TD(list[i]).world = -1;
	}
	*count = n;
	return list;
}

void timer_give(int to, const int* tids, int count)
{
	int i;
	if (to < 0 || to >= worlds_num)
		to = 0;
	for (i = 0; i < count; i++) {
		TD(tids[i]).world = to;
		push_timer_heap(tids[i]);
	}
}

int timer_move(int from, int to, bool (*want)(struct TimerData* td, void* arg), void* arg)
{
	int n, *list;

	if (from == to || to < 0 || to >= worlds_num)
		return 0;
	if ((list = timer_take(from, &n, want, arg)) != NULL) {
		timer_give(to, list, n);
		aFree(list);
	}
	return n;
}

/*==========================
 * 	Timer Management
 *--------------------------*/

/// Returns a free timer id.
static int acquire_timer(void)
{
	int tid;

	CORES_LOCK(&timer_lock);
	if (free_timer_list_pos) {
		tid = free_timer_list[--free_timer_list_pos];
		CORES_UNLOCK(&timer_lock);
		return tid;
	}
	tid = timer_data_num;
	if (tid >= TIMER_CHUNK_MAX * TIMER_CHUNK) {
		ShowFatalError("acquire_timer: %d timers in use, something adds them without end.\n", tid);
		exit(EXIT_FAILURE);
	}
	if (timer_chunk[tid>>TIMER_CHUNK_BITS] == NULL)
		CREATE(timer_chunk[tid>>TIMER_CHUNK_BITS], struct TimerData, TIMER_CHUNK);
	__atomic_store_n(&timer_data_num, timer_data_num + 1, __ATOMIC_RELAXED);
	CORES_UNLOCK(&timer_lock);
	return tid;
}

static int timer_put(t_tick tick, TimerFunc func, intptr_t id, intptr_t data, int type, int interval)
{
	int tid = acquire_timer();
	int world = timer_world_hook ? timer_world_hook(func, id) : timer_cur_world;
	struct TimerData* td = &TD(tid);

	td->tick = tick;
	td->func = func;
	td->id = id;
	td->data = data;
	td->type = type;
	td->interval = interval;
	td->world = world >= 0 && world < worlds_num ? world : 0;
	if (cores_on && td->world != 0 && td->world != timer_cur_world && CORE_OF(td->world) != core_id)
		cores_alone(); // the heap of a map another core works on
	if (cores_on && td->world == 0) { // the server's own heap: any core may add to it, none runs it now
		pthread_mutex_lock(&timer_lock);
		push_timer_heap(tid);
		pthread_mutex_unlock(&timer_lock);
	} else
		push_timer_heap(tid);
	return tid;
}

int add_timer(t_tick tick,TimerFunc func, intptr_t id, intptr_t data)
{
	return timer_put(tick, func, id, data, TIMER_ONCE_AUTODEL, 1000);
}

int add_timer_interval(t_tick tick, TimerFunc func, intptr_t id, intptr_t data, int interval)
{
	if (interval < 1) {
		ShowError("add_timer_interval : function %p(%s) has invalid interval %d!\n",
			 (void*)func, search_timer_func_list(func), interval);
		return -1;
	}
	return timer_put(tick, func, id, data, TIMER_INTERVAL, interval);
}

int delete_timer(int id, TimerFunc func)
{
	if (id <= 0 || id >= __atomic_load_n(&timer_data_num, __ATOMIC_RELAXED)) {
		ShowError("delete_timer error : no such timer %d (%p(%s))\n", id, (void*)func, search_timer_func_list(func));
		return -1;
	}
	if (TD(id).func != func) {
		ShowError("delete_timer error : function mismatch %p(%s) != %p(%s)\n",
			 (void*)TD(id).func, search_timer_func_list(TD(id).func),
			 (void*)func, search_timer_func_list(func));
		return -2;
	}
	// it stays in the heap without a function and is freed when its time comes
	TD(id).func = NULL;
	TD(id).type = TIMER_ONCE_AUTODEL;

	return 0;
}

t_tick addtick_timer(int tid, t_tick tick)
{
	// Doesn't adjust the timer position. Might be the root of the FIXME in settick_timer. [FlavioJS]
	return settick_timer(tid, TD(tid).tick+tick);
}

//Sets the tick at which the timer triggers directly (a replacement of delete_timer + add_timer) [Skotlex]
//Reworked for the min-heap: the timer is located in O(1) via its heap_pos
//back-reference, then sifted up or down in O(log n). (The old sorted-array
//version was buggy - it did not reorganize the heap correctly.)
static t_tick settick_locked(int tid, t_tick tick);

t_tick settick_timer(int tid, t_tick tick)
{
	t_tick r;
	if (!cores_on || TD(tid).world != 0)
		return settick_locked(tid, tick);
	pthread_mutex_lock(&timer_lock);
	r = settick_locked(tid, tick);
	pthread_mutex_unlock(&timer_lock);
	return r;
}

static t_tick settick_locked(int tid, t_tick tick)
{
	struct timer_world* w;
	int pos;

	if( TD(tid).tick == tick )
		return tick;

	if (TD(tid).world < 0) // on its way to another world: it goes into that heap with the new tick
		return TD(tid).tick = tick;

	w = &worlds[TD(tid).world];
	pos = TD(tid).heap_pos;
	if( pos < 0 || pos >= w->num || w->heap[pos] != tid )
	{
		ShowError("settick_timer: no such timer %d (%p(%s))\n", tid, (void*)TD(tid).func, search_timer_func_list(TD(tid).func));
		return -1;
	}

	TD(tid).tick = tick;
	// If the new tick is sooner than the parent's, the timer rises toward the
	// root; otherwise it may sink toward the leaves (sift_down is a no-op if it
	// is already correctly placed).
	if( pos > 0 && SOONER(tid, w->heap[(pos-1)/2]) )
		heap_sift_up(w, pos);
	else
		heap_sift_down(w, pos);
	world_next_update(TD(tid).world);
	return tick;
}

struct TimerData* get_timer(int tid)
{
	return &TD(tid);
}

/// Runs what is due in one world.
static void do_timer_world(int wi, t_tick tick)
{
	t_tick t0 = metrics_log ? gettick_nocache() : 0; // the end of a callback is the start of the next one

	while (world_next[wi] <= tick) {
		int i = worlds[wi].heap[0]; // soonest-to-expire (heap root)
		struct TimerData* td = &TD(i);
		t_tick diff = DIFF_TICK(td->tick, tick);

		heap_remove(wi, 0);
		td->type |= TIMER_REMOVE_HEAP;
		if (td->func) {
			TimerFunc f = td->func;
			timer_cur_world = wi;
			timer_cur_func = f;
			// fired far too late: pass the current tick rather than the
			// (long past) scheduled one, so the callback doesn't over-rewind
			f(i, diff < -1000 ? tick : td->tick, td->id, td->data);
			if (timer_after_hook)
				timer_after_hook();
			cores_point();
			__atomic_add_fetch(&timer_metric_run, 1, __ATOMIC_RELAXED);
			if (metrics_log) {
				t_tick t1 = gettick_nocache(), took = DIFF_TICK(t1, t0);
				t0 = t1;
				if (took > __atomic_load_n(&timer_metric_slow_ms, __ATOMIC_RELAXED)) {
					CORES_LOCK(&timer_lock);
					__atomic_store_n(&timer_metric_slow_ms, took, __ATOMIC_RELAXED);
					timer_metric_slow_func = f;
					CORES_UNLOCK(&timer_lock);
				}
			}
		}
		if (td->type & TIMER_REMOVE_HEAP) {
			switch(td->type & ~TIMER_REMOVE_HEAP) {
			case TIMER_ONCE_AUTODEL:
				td->type = 0;
				CORES_LOCK(&timer_lock);
				if (free_timer_list_pos >= free_timer_list_max) {
					free_timer_list_max += 256;
					RECREATE(free_timer_list,int,free_timer_list_max);
				}
				free_timer_list[free_timer_list_pos++] = i;
				CORES_UNLOCK(&timer_lock);
				break;
			case TIMER_INTERVAL:
				if (DIFF_TICK(td->tick , tick) < -1000) {
					td->tick = tick + td->interval;
				} else {
					td->tick += td->interval;
				}
				td->type &= ~TIMER_REMOVE_HEAP;
				push_timer_heap(i);
				break;
			}
		}
	}
}

static t_tick run_tick; // the tick of the round the cores work on
static int run_first;   // and the first of due[] for them

static int64 timer_clock(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64)t.tv_sec * 1000000000 + t.tv_nsec;
}

/// The worlds due[from..to) of one core (-1 = of all), with the time each took.
static void do_timer_worlds(int from, int to, int core, t_tick tick)
{
	bool timed = metrics_log || cores_world_ns;
	int64 t0 = timed ? timer_clock() : 0, t1, ns = 0;
	int k;

	for (k = from; k < to; k++) {
		if (core >= 0 && CORE_OF(due[k]) != core)
			continue;
		do_timer_world(due[k], tick);
		if (!timed)
			continue;
		t1 = timer_clock();
		if (cores_world_ns)
			cores_world_ns[due[k]] += t1 - t0;
		ns += t1 - t0;
		t0 = t1;
	}
	if (metrics_log && ns) {
		CORES_LOCK(&timer_lock);
		timer_metric_world_ms[due[from] != 0] += ns / 1e6;
		CORES_UNLOCK(&timer_lock);
	}
}

/// The share of one core: its maps.
static void do_timer_core(int core)
{
	gettick_nocache();
	do_timer_worlds(run_first, due_num, core, run_tick);
	timer_cur_world = 0;
	timer_cur_func = NULL;
}

/// How many timers of the heap from pos down are due, counted up to max.
static int heap_due(const struct timer_world* w, int pos, t_tick tick, int max)
{
	int n = 1;

	if (max <= 0 || pos >= w->num || TD(w->heap[pos]).tick > tick)
		return 0;
	n += heap_due(w, 2 * pos + 1, tick, max - n);
	return n + heap_due(w, 2 * pos + 2, tick, max - n);
}

/// The maps with a timer that is due, due[first..]: side by side if they belong to more than one core and there is
/// enough to do for the others to get up.
static void do_timer_maps(int first, t_tick tick)
{
	int k, n = 0;
	bool many = false;

	for (k = first + 1; k < due_num && !many; k++)
		many = CORE_OF(due[k]) != CORE_OF(due[first]);
	if (many)
		for (k = first; k < due_num && n < CORES_FEW; k++)
			n += heap_due(&worlds[due[k]], 0, tick, CORES_FEW - n);
	if (many && n >= CORES_FEW) {
		run_tick = tick;
		run_first = first;
		cores_run(do_timer_core);
	} else if (first < due_num)
		do_timer_worlds(first, due_num, -1, tick);
}

/// Finds the worlds where something is due (due[]) and returns the soonest tick of the others.
static t_tick timer_scan(t_tick tick)
{
	t_tick next = TIMER_NEVER;
	int wi, n = 0;

	for (wi = 0; wi < worlds_num; wi++) {
		t_tick t = world_next[wi];
		if (t <= tick)
			due[n++] = wi;
		else if (t < next)
			next = t;
	}
	due_num = n;
	return next;
}

int do_timer(t_tick tick)
{
	t_tick next;
	int nextmin;

	// a callback may add a timer that is due already to a world that has had its turn: go round until nothing is due
	for (;;) {
		bool did = timer_round_hook && timer_round_hook();
		next = timer_scan(tick);
		if (due_num == 0) {
			if (!did)
				break;
			continue;
		}
		if (due[0] == 0)
			do_timer_worlds(0, 1, -1, tick); // the server itself: alone
		do_timer_maps(due[0] == 0, tick);
		timer_cur_world = 0;
		timer_cur_func = NULL;
	}

	// ms to the next timer (the socket wait is cut to 1 s anyway: stallguard.h)
	nextmin = next == TIMER_NEVER || DIFF_TICK(next, tick) > 1000 ? 1000 : (int)DIFF_TICK(next, tick);
	if (nextmin < TIMER_MIN_INTERVAL)
		nextmin = TIMER_MIN_INTERVAL;
	return nextmin;
}

/// [metrics] Call cb for every pending timer of func (MOBMETRIC: respawn timers).
void timer_foreach_func(TimerFunc func, void (*cb)(int tid, struct TimerData* td, void* arg), void* arg)
{
	int k, wi;
	for (wi = 0; wi < worlds_num; wi++)
		for (k = 0; k < worlds[wi].num; k++) {
			int tid = worlds[wi].heap[k];
			if (TD(tid).func == func)
				cb(tid, &TD(tid), arg);
		}
}

/// Call cb for every pending timer.
void timer_foreach_any(void (*cb)(int tid, struct TimerData* td, void* arg), void* arg)
{
	int k, wi;
	for (wi = 0; wi < worlds_num; wi++)
		for (k = 0; k < worlds[wi].num; k++)
			cb(worlds[wi].heap[k], &TD(worlds[wi].heap[k]), arg);
}

int timer_live_count(void)
{
	return timer_total;
}

void timer_metric_reset_slow(void)
{
	timer_metric_slow_ms = 0;
	timer_metric_slow_func = NULL;
}

unsigned long get_uptime(void)
{
	return (unsigned long)difftime(time(NULL), start_time);
}

void timer_init(void)
{
	time(&start_time);
}

void timer_final(void)
{
	struct timer_func_list *tfl;
	struct timer_func_list *next;
	int i;

	for( tfl=tfl_root; tfl != NULL; tfl = next ) {
		next = tfl->next;	// copy next pointer
		aFree(tfl->name);	// free structures
		aFree(tfl);
	}

	for (i = 0; i < TIMER_CHUNK_MAX && timer_chunk[i]; i++) {
		aFree(timer_chunk[i]);
		timer_chunk[i] = NULL;
	}
	for (i = 0; i < worlds_num; i++)
		if (worlds[i].heap) aFree(worlds[i].heap);
	if (worlds != &world0) {
		aFree(worlds);
		aFree(world_next);
	}
	if (due != &due0) aFree(due);
	if (free_timer_list) aFree(free_timer_list);
}
