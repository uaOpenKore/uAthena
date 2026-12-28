// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder
//
// See cores.h. [multicore]

#include "cores.h"
#include "showmsg.h"

#include <signal.h>
#include <string.h>
#include <time.h>

bool cores_on = false;
bool cores_active = false;
WORLD_LOCAL int core_id = 0;
unsigned char* cores_of_world = NULL;
int64* cores_world_ns = NULL;
void (*cores_alone_hook)(bool begin) = NULL;
void (*cores_end_hook)(void) = NULL;

static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv_work = PTHREAD_COND_INITIALIZER;  // a new round, or the end
static pthread_cond_t cv_still = PTHREAD_COND_INITIALIZER; // one more core stands still
static pthread_cond_t cv_go = PTHREAD_COND_INITIALIZER;    // nobody is alone any more

static int num = 1;                // cores, the main thread included
static pthread_t threads[CORES_MAX];
static void (*work_now)(int core);
static unsigned int round_no;
static bool stopping;
static int still;                  // cores that are done with the round or stand still
static int standing;               // of these: those that wait for the one that runs alone
static unsigned int turns;         // how often somebody was alone
static int alone = -1;             // the core that runs alone, or waits to
static bool alone_wanted;          // the same without the lock: asked at every cores_point
static unsigned int alone_times, alone_us;
static void (*thread_init_f)(void);
static void (*thread_final_f)(void);

// With mtx held: stands still until nobody is alone.
static void stand_still(void)
{
	unsigned int turn = turns;

	still++;
	standing++;
	pthread_cond_broadcast(&cv_still);
	while (turn == turns)
		pthread_cond_wait(&cv_go, &mtx);
}

static void go_on(void)
{
	cores_on = true;
	alone = -1;
	still -= standing; // from now on, not from when they wake up: the next one that has to be alone counts them
	standing = 0;
	turns++;
	__atomic_store_n(&alone_wanted, false, __ATOMIC_RELAXED);
	pthread_cond_broadcast(&cv_go);
}

void cores_alone(void)
{
	struct timespec a, b;

	if (!cores_on) // one core, or alone already
		return;
	clock_gettime(CLOCK_MONOTONIC, &a);
	pthread_mutex_lock(&mtx);
	while (alone >= 0)
		stand_still();
	alone = core_id;
	__atomic_store_n(&alone_wanted, true, __ATOMIC_RELAXED);
	while (still < num - 1)
		pthread_cond_wait(&cv_still, &mtx);
	cores_on = false;
	clock_gettime(CLOCK_MONOTONIC, &b);
	alone_times++;
	alone_us += (unsigned int)((b.tv_sec - a.tv_sec) * 1000000 + (b.tv_nsec - a.tv_nsec) / 1000);
	pthread_mutex_unlock(&mtx);
	if (cores_alone_hook)
		cores_alone_hook(true);
}

void cores_point(void)
{
	if (!cores_active)
		return;
	if (!cores_on) { // it was this core that ran alone
		if (cores_alone_hook)
			cores_alone_hook(false);
		pthread_mutex_lock(&mtx);
		go_on();
		pthread_mutex_unlock(&mtx);
	} else if (__atomic_load_n(&alone_wanted, __ATOMIC_RELAXED)) {
		pthread_mutex_lock(&mtx);
		while (alone >= 0)
			stand_still();
		pthread_mutex_unlock(&mtx);
	}
}

static void run_share(void)
{
	work_now(core_id);
	cores_point();
	pthread_mutex_lock(&mtx);
	still++;
	pthread_cond_broadcast(&cv_still);
	pthread_mutex_unlock(&mtx);
}

static void* core_main(void* arg)
{
	unsigned int seen = 0;

	core_id = (int)(intptr_t)arg;
	if (thread_init_f)
		thread_init_f();
	pthread_mutex_lock(&mtx);
	for (;;) {
		while (round_no == seen && !stopping)
			pthread_cond_wait(&cv_work, &mtx);
		if (stopping)
			break;
		seen = round_no;
		pthread_mutex_unlock(&mtx);
		run_share();
		pthread_mutex_lock(&mtx);
	}
	pthread_mutex_unlock(&mtx);
	if (thread_final_f)
		thread_final_f();
	return NULL;
}

int cores_init(int n, void (*thread_init)(void), void (*thread_final)(void))
{
	sigset_t all, old;

	if (n > CORES_MAX)
		n = CORES_MAX;
	thread_init_f = thread_init;
	thread_final_f = thread_final;
	sigfillset(&all); // signals are the main thread's
	pthread_sigmask(SIG_SETMASK, &all, &old);
	for (num = 1; num < n; num++)
		if (pthread_create(&threads[num], NULL, core_main, (void*)(intptr_t)num) != 0) {
			ShowError("cores: cannot start core %d of %d, going on with %d.\n", num + 1, n, num);
			break;
		}
	pthread_sigmask(SIG_SETMASK, &old, NULL);
	return num;
}

void cores_final(void)
{
	int i;

	pthread_mutex_lock(&mtx);
	stopping = true;
	pthread_cond_broadcast(&cv_work);
	pthread_mutex_unlock(&mtx);
	for (i = 1; i < num; i++)
		pthread_join(threads[i], NULL);
	num = 1;
	stopping = false;
}

int cores_num(void)
{
	return num;
}

void cores_run(void (*work)(int core))
{
	if (num <= 1) {
		work(0);
		return;
	}
	pthread_mutex_lock(&mtx);
	work_now = work;
	still = 0;
	cores_on = cores_active = true;
	round_no++;
	pthread_cond_broadcast(&cv_work);
	pthread_mutex_unlock(&mtx);
	run_share();
	pthread_mutex_lock(&mtx);
	while (still < num)
		pthread_cond_wait(&cv_still, &mtx);
	cores_on = cores_active = false;
	pthread_mutex_unlock(&mtx);
	if (cores_end_hook)
		cores_end_hook();
}

void cores_metric(unsigned int* times, unsigned int* us)
{
	pthread_mutex_lock(&mtx);
	*times = alone_times;
	*us = alone_us;
	alone_times = alone_us = 0;
	pthread_mutex_unlock(&mtx);
}
