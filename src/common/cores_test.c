// [multicore] Several cores hammer what the maps share. Best with -fsanitize=thread. After `make sql`:
//   cd src/common && gcc -g -O1 -fsanitize=thread -w -D_GNU_SOURCE -I. -o /tmp/cores_test cores_test.c cores.c timer.c
//     db.c ers.c random.c showmsg.c malloc.c strlib.c utils.c -lpthread -lm
//   /tmp/cores_test   (exit 0 = all pass, no ThreadSanitizer report)
#include "cores.h"
#include "db.h"
#include "ers.h"
#include "random.h"
#include "timer.h"
#include "malloc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char* SERVER_NAME = "test_cores";
const char* get_svn_revision(void) { return "test"; }

#define N 4
#define ROUNDS 300
static DB db;
static ERS ers;
static int bad, fired[N + 1], added[N + 1], inside, alones[N];
static int foreign[N]; // foreign[k] belongs to core k; others touch it only alone
#define CHECK(c) do { if (!(c)) { __atomic_add_fetch(&bad, 1, __ATOMIC_RELAXED); printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

static int fire(int tid, t_tick tick, intptr_t id, intptr_t data) { fired[id]++; return 0; }
static void* make(DBKey key, va_list ap) { return (void*)(intptr_t)(key.i + 1); }
static int count(DBKey key, void* data, va_list ap) { return 1; }

static void work(int core)
{
	int i, base = 1 + core * 100000;
	timer_cur_world = core + 1;
	for (i = 0; i < 200; i++) {
		int k = base + rnd() % 500, w = rnd() % N;
		void* e = ers_alloc(ers, void*);
		void* p = aMalloc(20 + rnd() % 100);
		memset(e, core, 32);
		idb_put(db, k, (void*)(intptr_t)(k + 1));
		CHECK(idb_get(db, k) == (void*)(intptr_t)(k + 1));
		idb_get(db, 1 + w * 100000 + rnd() % 500); // whatever it is
		if (rnd() % 2) { idb_remove(db, k); CHECK(idb_get(db, k) == NULL); }
		CHECK(idb_ensure(db, 900000 + rnd() % 50, make) != NULL);
		CHECK(((char*)e)[31] == core);
		aFree(p);
		ers_free(ers, e);
		if (rnd() % 4 == 0) { delete_timer(add_timer(gettick() + 50, fire, core + 1, 0), fire); }
		if (rnd() % 3 == 0) { add_timer(0, fire, core + 1, 0); added[core + 1]++; }
		foreign[core]++;
		if (rnd() % 100 == 0) {
			int v;
			cores_alone();
			CHECK(__atomic_add_fetch(&inside, 1, __ATOMIC_RELAXED) == 1 && !cores_on);
			v = ++foreign[w];
			db->foreach(db, count);
			CHECK(foreign[w] == v);
			__atomic_sub_fetch(&inside, 1, __ATOMIC_RELAXED);
			alones[core]++;
		}
		cores_point();
	}
}

int main(void)
{
	int i, sum = 0, want = 0;
	unsigned int times, us;

	timer_init();
	db_init();
	rnd_init();
	timer_set_worlds(N + 1);
	add_timer_func_list(fire, "fire");
	add_timer(gettick_nocache() + 86400000, fire, 0, 0); // id 0 cannot be deleted: the server gives it to its first timer
	db = db_alloc(__FILE__, __LINE__, DB_INT, DB_OPT_BASE, sizeof(int));
	ers = ers_new(32);
	CHECK(cores_init(N, rnd_init, NULL) == N);
	for (i = 0; i < ROUNDS; i++) {
		cores_run(work);
		CHECK(!cores_on && !cores_active);
		timer_cur_world = 0;
		do_timer(gettick_nocache());
	}
	cores_final();
	for (i = 1; i <= N; i++)
		if (fired[i] != added[i]) { printf("core %d: %d added, %d fired\n", i, added[i], fired[i]); bad++; }
	for (i = 0; i < N; i++) { sum += foreign[i]; want += 200 * ROUNDS + alones[i]; }
	CHECK(sum == want);
	cores_metric(&times, &us);
	printf("alone %u times, waited %u us each; %s\n", times, times ? us / times : 0, bad ? "FAILED" : "ALL OK");
	return bad != 0;
}
