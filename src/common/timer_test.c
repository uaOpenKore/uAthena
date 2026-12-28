// Standalone regression harness for the timer min-heap (timer.c).
// Drives the public API with controlled tick values to verify heap correctness:
// ordering, selective expiry, interval re-arm, lazy delete, settick relocation,
// 2000-timer stress, tick wraparound, and add-during-callback re-entrancy.
//
// Not wired into the default build. To run (after `make sql`):
//   cd src/common
//   gcc -O2 -o /tmp/timer_test timer_test.c \
//       obj/timer.o obj/showmsg.o obj/malloc.o obj/strlib.o obj/utils.o
//   /tmp/timer_test    # prints per-test results; exit 0 = all pass
#include "timer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// stubs for common/malloc.o link deps
char* SERVER_NAME = "test_timer";
const char* get_svn_revision(void) { return "test"; }

#define MAXREC 8192
static intptr_t fire_id[MAXREC];
static int fire_n = 0;
static int rec_func(int tid, t_tick tick, intptr_t id, intptr_t data) {
	if (fire_n < MAXREC) fire_id[fire_n++] = id;
	return 0;
}
static void reset(void) { fire_n = 0; }

// callback that, on its first fire, schedules a follow-up timer from *inside*
// do_timer() — exercises push-during-pop on the heap (the AI re-arm pattern)
static int chain_added = 0;
static int rec_chain(int tid, t_tick tick, intptr_t id, intptr_t data) {
	if (fire_n < MAXREC) fire_id[fire_n++] = id;
	if (data && !chain_added) { chain_added = 1; add_timer((unsigned int)data, rec_func, 999, 0); }
	return 0;
}

static int failures = 0;
#define CHECK(cond, msg) do { \
	if (!(cond)) { printf("  FAIL: %s\n", msg); failures++; } \
} while(0)

// fire everything by pushing the clock far ahead, in one sweep
#define BIG 0x40000000u

static bool want_low(struct TimerData* td, void* arg) { return td->id < (intptr_t)arg; }
static bool want_odd(struct TimerData* td, void* arg) { return td->id & 1; }
static int hook_low(TimerFunc f, intptr_t id) { return id == 999 ? 1 : 5; }
static int soak_now, soak_n, soak_early;
static int soak_func(int tid, t_tick tick, intptr_t id, intptr_t data) { soak_n++; if (get_timer(tid)->tick > soak_now) soak_early++; return 0; }

int main(void) {
	timer_init();

	// ---- Test 1: scrambled adds fire in ascending tick order ----
	reset();
	{
		unsigned int ticks[] = {500,100,900,300,700,200,800,400,600,50};
		int i, n = (int)(sizeof(ticks)/sizeof(ticks[0]));
		for (i = 0; i < n; i++)
			add_timer(ticks[i], rec_func, (intptr_t)ticks[i], 0);
		do_timer(BIG);
		CHECK(fire_n == n, "test1: all timers fired");
		int ok = 1;
		for (i = 1; i < fire_n; i++) if (fire_id[i] < fire_id[i-1]) ok = 0;
		CHECK(ok, "test1: fired in non-decreasing tick order");
		CHECK(fire_n>0 && fire_id[0]==50, "test1: soonest (50) fired first");
	}
	printf("test1 (ordering): %s\n", failures==0?"ok":"see above");

	// ---- Test 2: selective expiry by tick threshold ----
	int f2 = failures; reset();
	{
		add_timer(100, rec_func, 100, 0);
		add_timer(200, rec_func, 200, 0);
		add_timer(300, rec_func, 300, 0);
		do_timer(150); // only 100 expired
		CHECK(fire_n == 1 && fire_id[0] == 100, "test2: only tick<=150 fired");
		do_timer(250); // 200 now expired
		CHECK(fire_n == 2 && fire_id[1] == 200, "test2: tick<=250 fired next");
		do_timer(BIG); // 300
		CHECK(fire_n == 3 && fire_id[2] == 300, "test2: remainder fired");
	}
	printf("test2 (selective expiry): %s\n", failures==f2?"ok":"see above");

	// ---- Test 3: interval timer re-arms repeatedly ----
	int f3 = failures; reset();
	{
		int tid = add_timer_interval(100, rec_func, 7, 0, 100);
		CHECK(tid >= 0, "test3: interval timer created");
		do_timer(100); // fires, re-arms to 200
		do_timer(200); // fires, re-arms to 300
		do_timer(300); // fires, re-arms to 400
		CHECK(fire_n == 3, "test3: interval fired 3 times");
		int ok = 1, i; for (i=0;i<fire_n;i++) if (fire_id[i]!=7) ok=0;
		CHECK(ok, "test3: same id each fire");
		delete_timer(tid, rec_func); // stop it leaking into later tests
		do_timer(BIG);
	}
	printf("test3 (interval re-arm): %s\n", failures==f3?"ok":"see above");

	// ---- Test 4: lazy delete — deleted timer never fires ----
	int f4 = failures; reset();
	{
		int a = add_timer(100, rec_func, 111, 0);
		int b = add_timer(200, rec_func, 222, 0);
		delete_timer(a, rec_func);
		do_timer(BIG);
		CHECK(fire_n == 1 && fire_id[0] == 222, "test4: only the non-deleted timer fired");
		(void)b;
	}
	printf("test4 (lazy delete): %s\n", failures==f4?"ok":"see above");

	// ---- Test 6: stress — 2000 scrambled timers stay ordered ----
	int f6 = failures; reset();
	{
		int i, N = 2000;
		for (i = 0; i < N; i++) {
			unsigned int t = (unsigned int)(((i * 2654435761u) >> 8) % 1000000u) + 1;
			add_timer(t, rec_func, (intptr_t)t, 0);
		}
		do_timer(1000001u); // just past the max tick, within the DIFF_TICK window
		CHECK(fire_n == N, "test6: all 2000 fired");
		int ok = 1; for (i=1;i<fire_n;i++) if (fire_id[i] < fire_id[i-1]) ok=0;
		CHECK(ok, "test6: 2000 timers fired in non-decreasing order");
	}
	printf("test6 (stress 2000): %s\n", failures==f6?"ok":"see above");

	// ---- Test 7 [tick64]: no wrap at 2^32 - ticks on both sides of it keep their order ----
	int f7 = failures; reset();
	{
		t_tick near = (t_tick)0xFFFFFF00u, after = (t_tick)0x100000010LL;
		add_timer(after, rec_func, 2, 0);   // add later-firing first
		add_timer(near,  rec_func, 1, 0);
		do_timer((t_tick)0xFFFFFFF0u); // between the two, still below 2^32
		CHECK(fire_n == 1 && fire_id[0] == 1, "test7: only the tick below 2^32 is due");
		do_timer((t_tick)0x100000020LL);
		CHECK(fire_n == 2 && fire_id[1] == 2, "test7: the tick above 2^32 fires after it, in order");
	}
	printf("test7 (past 2^32): %s\n", failures==f7?"ok":"see above");

	// ---- Test 8: a callback adds a new timer mid-do_timer (heap push-during-pop) ----
	int f8 = failures; reset(); chain_added = 0;
	{
		add_timer(100, rec_chain, 8, 150); // at 100, schedules a follow-up at 150
		do_timer(BIG);
		CHECK(fire_n == 2, "test8: original + chained timer both fired");
		CHECK(fire_n==2 && fire_id[0]==8 && fire_id[1]==999,
		      "test8: chained timer fired after its scheduler, in order");
	}
	printf("test8 (add during callback): %s\n", failures==f8?"ok":"see above");

	// ---- Test 5 (run LAST: settick corrupts the sorted-array baseline) ----
	// settick/addtick relocation — known-buggy in the baseline sorted array.
	int f5 = failures; reset();
	{
		int t1 = add_timer(100, rec_func, 1, 0);
		int t2 = add_timer(200, rec_func, 2, 0);
		int t3 = add_timer(300, rec_func, 3, 0);
		int t4 = add_timer(400, rec_func, 4, 0);
		int t5 = add_timer(500, rec_func, 5, 0);
		settick_timer(t5, 50);   // 500 -> 50: now soonest
		settick_timer(t1, 600);  // 100 -> 600: now latest
		do_timer(BIG);
		(void)t2;(void)t3;(void)t4;
		CHECK(fire_n == 5, "test5: all 5 fired after relocation");
		// expected fire order by new ticks: t5(50), t2(200), t3(300), t4(400), t1(600)
		int ok = (fire_n==5 && fire_id[0]==5 && fire_id[1]==2 &&
		          fire_id[2]==3 && fire_id[3]==4 && fire_id[4]==1);
		CHECK(ok, "test5: fired in relocated order [5,2,3,4,1]");
		if (!ok && fire_n>0) {
			int i; printf("    got order [");
			for (i=0;i<fire_n;i++) printf("%ld%s",(long)fire_id[i], i+1<fire_n?",":"");
			printf("]\n");
		}
	}
	printf("test5 (settick relocate): %s\n", failures==f5?"ok":"see above");

	{	// test9 [clock]: the tick starts at TICK_START_MS with the process, not at the wall clock's ms mod 2^32
		int f9 = failures;
		t_tick t = gettick_nocache();
		CHECK(t >= TICK_START_MS && t < TICK_START_MS + 60000, "test9: the first tick is one day (+ under a minute)");
		CHECK(DIFF_TICK(t, 0) > 0, "test9: a tick field still 0 lies in the past (DIFF_TICK(now, 0) > 0)");
		printf("test9 (tick start): %s (tick %lld)\n", failures==f9?"ok":"see above", (long long)t);
	}

	{	// test10 [tick64]: far-apart ticks - the 32-bit DIFF_TICK flipped its sign beyond 24.8 days
		int f10 = failures;
		const t_tick day = 86400000, now = TICK_START_MS;
		reset();
		CHECK(DIFF_TICK(now + 30 * day, now) == 30 * day, "test10: 30 days ahead is +30 days, not negative");
		CHECK(DIFF_TICK(now, now + 30 * day) < 0, "test10: and 30 days back is negative");
		CHECK(DIFF_TICK32(now + 30 * day, now) == INT_MAX, "test10: DIFF_TICK32 clamps it to INT_MAX");
		CHECK(DIFF_TICK32(now, now + 30 * day) == INT_MIN, "test10: ... and the other way to INT_MIN");
		CHECK(DIFF_TICK32(now + 1500, now) == 1500, "test10: a small difference is unchanged");
		add_timer(now + 30 * day, rec_func, 30, 0);
		do_timer(now); // the 32-bit heap saw it as long overdue and fired it at once
		CHECK(fire_n == 0, "test10: a timer 30 days ahead does not fire now");
		do_timer(now + 30 * day);
		CHECK(fire_n == 1 && fire_id[0] == 30, "test10: it fires 30 days later");
		CHECK(TICK32(((t_tick)1 << 32) + 5) == 5u, "test10: TICK32 keeps the low 32 bits for the client");
		printf("test10 (far apart): %s\n", failures==f10?"ok":"see above");
	}

	{	// test11 [multicore]: worlds - each has its heap, order holds inside one, moving keeps ids and nothing is lost
		int f11 = failures, i, k, tids[600], n0;
		reset();
		timer_set_worlds(6);
		for (i = 0; i < 600; i++) {
			timer_cur_world = i % 6;
			tids[i] = add_timer(1000 + (i * 7919) % 5000, rec_func, i, 0);
		}
		timer_cur_world = 0;
		CHECK(timer_live_count() == 600, "test11: 600 pending");
		n0 = timer_move(2, 4, want_low, (void*)300); // ids below 300 of world 2
		CHECK(n0 == 50, "test11: the 50 wanted ones moved");
		CHECK(timer_move(2, 4, want_low, (void*)300) == 0, "test11: none of them left behind");
		for (i = k = 0; i < 600; i++) {
			struct TimerData* td = get_timer(tids[i]);
			int w = i % 6 == 2 && i < 300 ? 4 : i % 6;
			if (td->id != i || td->world != w) k++;
		}
		CHECK(k == 0, "test11: ids and worlds are right after the move");
		settick_timer(tids[2], 10); // a moved one, now the soonest
		do_timer(500);
		CHECK(fire_n == 1 && fire_id[0] == 2, "test11: settick finds a moved timer");
		delete_timer(tids[8], rec_func);
		do_timer(BIG);
		CHECK(fire_n == 599, "test11: all others fired once, the deleted one not");
		CHECK(timer_live_count() == 0, "test11: nothing pending");
		printf("test11 (worlds): %s\n", failures==f11?"ok":"see above");
	}

	{	// test12 [multicore]: a timer added for a world whose turn has passed, due already, still fires in this call
		int f12 = failures;
		reset(); chain_added = 0;
		timer_world_hook = hook_low;  // the follow-up (id 999) goes to world 1, its scheduler is in world 5
		add_timer(100, rec_chain, 8, 150);
		CHECK(do_timer(200) == 1000 && fire_n == 2, "test12: both fired in one call");
		timer_world_hook = NULL;
		printf("test12 (due in an earlier world): %s\n", failures==f12?"ok":"see above");
	}

	{	// test13 [multicore]: random adds, deletes, moves, setticks against a plain list
		int f13 = failures, i, r, now = 1000, live[4000], ln = 0, fired = 0, dead = 0, added = 0;
		unsigned seed = 7;
		reset();
		for (r = 0; r < 20000; r++) {
			int x = rand_r(&seed) % 100;
			if (x < 45 && ln < 4000) {
				timer_cur_world = rand_r(&seed) % 6;
				live[ln++] = add_timer(now + 1 + rand_r(&seed) % 3000, soak_func, added++, 0);
				timer_cur_world = 0;
			} else if (x < 55 && ln) {
				i = rand_r(&seed) % ln;
				if (get_timer(live[i])->func == soak_func) settick_timer(live[i], now + 1 + rand_r(&seed) % 3000);
			} else if (x < 60 && ln) {
				i = rand_r(&seed) % ln;
				if (get_timer(live[i])->type && get_timer(live[i])->func == soak_func) { delete_timer(live[i], soak_func); dead++; }
				live[i] = live[--ln];
			} else if (x < 80)
				timer_move(rand_r(&seed) % 6, rand_r(&seed) % 6, want_odd, NULL);
			else { now += rand_r(&seed) % 200; soak_now = now; do_timer(now); for (i = 0; i < ln; ) if (!get_timer(live[i])->type) live[i] = live[--ln]; else i++; }
		}
		soak_now = now + 5000; do_timer(now + 5000); fired = soak_n;
		CHECK(fired + dead == added, "test13: every timer either fired once or was deleted");
		CHECK(soak_early == 0, "test13: none fired before its time");
		CHECK(timer_live_count() == 0, "test13: nothing left");
		printf("test13 (soak: %d added, %d fired, %d deleted): %s\n", added, fired, dead, failures==f13?"ok":"see above");
	}

	timer_final();
	printf(failures==0 ? "\nALL OK\n" : "\n%d FAILURES\n", failures);
	return failures ? 1 : 0;
}
