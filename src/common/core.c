// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE  // cpu_set_t / CPU_SET / sched_setaffinity (CPU affinity, #switch-cpu)
#endif

#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <string.h>
#if defined(__linux__)
#include <sched.h>  // sched_setaffinity — pin the server off the client's CPU core (Switch, #switch-cpu)
#include <sys/resource.h>  // getrusage(RUSAGE_THREAD) — [stallmetric] forced context switches, page faults
#endif

#include "core.h"
#include "../common/mmo.h"
#include "../common/version.h"
#include "../common/showmsg.h"
#include "../common/malloc.h"
#ifndef MINICORE
#include "../common/db.h"
#include "../common/socket.h"
#include "../common/timer.h"
#include "../common/plugins.h"
#endif

#include "svnversion.h"

int runflag = 1;
int arg_c = 0;
char **arg_v = NULL;

char *SERVER_NAME = NULL;
char SERVER_TYPE = ATHENA_SERVER_NONE;
#ifndef SVNVERSION
	static char eA_svn_version[10];
#endif

#ifndef MINICORE	// minimalist Core
// Added by Gabuzomeu
//
// This is an implementation of signal() using sigaction() for portability.
// (sigaction() is POSIX; signal() is not.)  Taken from Stevens' _Advanced
// Programming in the UNIX Environment_.
//
typedef void sigfunc(int);

sigfunc *compat_signal(int signo, sigfunc *func)
{
	struct sigaction sact, oact;

	sact.sa_handler = func;
	sigemptyset(&sact.sa_mask);
	sact.sa_flags = 0;
#ifdef SA_INTERRUPT
	sact.sa_flags |= SA_INTERRUPT;	/* SunOS */
#endif

	if (sigaction(signo, &sact, &oact) < 0)
		return (SIG_ERR);

	return (oact.sa_handler);
}

/*======================================
 *	CORE : Signal Sub Function
 *--------------------------------------*/
static void sig_proc(int sn)
{
	static int is_called = 0;

	switch (sn) {
	case SIGINT:
	case SIGTERM:
		if (++is_called > 3)
			exit(0);
		runflag = 0;
		break;
	case SIGXFSZ:
		// ignore and allow it to set errno to EFBIG
		ShowWarning ("Max file size reached!\n");
		//run_flag = 0;	// should we quit?
		break;
	case SIGPIPE:
		ShowMessage ("Broken pipe found... closing socket\n");	// set to eof in socket.c
		break;	// does nothing here
	}
}

void signals_init (void)
{
	compat_signal(SIGTERM, sig_proc);
	compat_signal(SIGINT, sig_proc);

	// Signal to create coredumps by system when necessary (crash)
	compat_signal(SIGSEGV, SIG_DFL);
	compat_signal(SIGFPE, SIG_DFL);
	compat_signal(SIGILL, SIG_DFL);
	compat_signal(SIGXFSZ, sig_proc);
	compat_signal(SIGPIPE, sig_proc);
	compat_signal(SIGBUS, SIG_DFL);
	compat_signal(SIGTRAP, SIG_DFL);
}
#endif

#ifdef SVNVERSION
	#define xstringify(x) stringify(x)
	#define stringify(x) #x
	const char *get_svn_revision(void)
	{
		return xstringify(SVNVERSION);
	}
#else// not SVNVERSION
const char* get_svn_revision(void)
{
	FILE *fp;

	if(*eA_svn_version)
		return eA_svn_version;

	if ((fp = fopen(".svn/entries", "r")) != NULL)
	{
		char line[1024];
		int rev;
		// Check the version
		if (fgets(line, sizeof(line), fp))
		{
			if(!ISDIGIT(line[0]))
			{
				// XML File format
				while (fgets(line,sizeof(line),fp))
					if (strstr(line,"revision=")) break;
				if (sscanf(line," %*[^\"]\"%d%*[^\n]", &rev) == 1) {
					snprintf(eA_svn_version, sizeof(eA_svn_version), "%d", rev);
				}
			}
			else
			{
				// Bin File format
				fgets(line, sizeof(line), fp); // Get the name
				fgets(line, sizeof(line), fp); // Get the entries kind
				if(fgets(line, sizeof(line), fp)) // Get the rev numver
				{
					snprintf(eA_svn_version, sizeof(eA_svn_version), "%d", atoi(line));
				}
			}
		}
		fclose(fp);
	}

	if(!(*eA_svn_version))
		snprintf(eA_svn_version, sizeof(eA_svn_version), "Unknown");

	return eA_svn_version;
}
#endif

/*======================================
 *	CORE : Display title
 *--------------------------------------*/
static void display_title(void)
{
	//ClearScreen(); // clear screen and go up/left (0, 0 position in text)
	ShowMessage("\n");
	ShowMessage(""CL_WTBL"          (=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=)"CL_CLL""CL_NORMAL"\n"); // white writing (37) on blue background (44), \033[K clean until end of file
	ShowMessage(""CL_XXBL"          ("CL_BT_YELLOW"        (c)2005 eAthena Development Team presents        "CL_XXBL")"CL_CLL""CL_NORMAL"\n"); // yellow writing (33)
	ShowMessage(""CL_XXBL"          ("CL_BOLD"       ______  __    __                                  "CL_XXBL")"CL_CLL""CL_NORMAL"\n"); // 1: bold char, 0: normal char
	ShowMessage(""CL_XXBL"          ("CL_BOLD"      /\\  _  \\/\\ \\__/\\ \\                     v%2d.%02d.%02d   "CL_XXBL")"CL_CLL""CL_NORMAL"\n", ATHENA_MAJOR_VERSION, ATHENA_MINOR_VERSION, ATHENA_REVISION); // 1: bold char, 0: normal char
	ShowMessage(""CL_XXBL"          ("CL_BOLD"    __\\ \\ \\_\\ \\ \\ ,_\\ \\ \\___      __    ___      __      "CL_XXBL")"CL_CLL""CL_NORMAL"\n"); // 1: bold char, 0: normal char
	ShowMessage(""CL_XXBL"          ("CL_BOLD"  /'__`\\ \\  __ \\ \\ \\/\\ \\  _ `\\  /'__`\\/' _ `\\  /'__`\\    "CL_XXBL")"CL_CLL""CL_NORMAL"\n"); // 1: bold char, 0: normal char
	ShowMessage(""CL_XXBL"          ("CL_BOLD" /\\  __/\\ \\ \\/\\ \\ \\ \\_\\ \\ \\ \\ \\/\\  __//\\ \\/\\ \\/\\ \\_\\.\\_  "CL_XXBL")"CL_CLL""CL_NORMAL"\n"); // 1: bold char, 0: normal char
	ShowMessage(""CL_XXBL"          ("CL_BOLD" \\ \\____\\\\ \\_\\ \\_\\ \\__\\\\ \\_\\ \\_\\ \\____\\ \\_\\ \\_\\ \\__/.\\_\\ "CL_XXBL")"CL_CLL""CL_NORMAL"\n"); // 1: bold char, 0: normal char
	ShowMessage(""CL_XXBL"          ("CL_BOLD"  \\/____/ \\/_/\\/_/\\/__/ \\/_/\\/_/\\/____/\\/_/\\/_/\\/__/\\/_/ "CL_XXBL")"CL_CLL""CL_NORMAL"\n"); // 1: bold char, 0: normal char
	ShowMessage(""CL_XXBL"          ("CL_BOLD"   _   _   _   _   _   _   _     _   _   _   _   _   _   "CL_XXBL")"CL_CLL""CL_NORMAL"\n"); // 1: bold char, 0: normal char
	ShowMessage(""CL_XXBL"          ("CL_BOLD"  / \\ / \\ / \\ / \\ / \\ / \\ / \\   / \\ / \\ / \\ / \\ / \\ / \\  "CL_XXBL")"CL_CLL""CL_NORMAL"\n"); // 1: bold char, 0: normal char
	ShowMessage(""CL_XXBL"          ("CL_BOLD" ( e | n | g | l | i | s | h ) ( A | t | h | e | n | a ) "CL_XXBL")"CL_CLL""CL_NORMAL"\n"); // 1: bold char, 0: normal char
	ShowMessage(""CL_XXBL"          ("CL_BOLD"  \\_/ \\_/ \\_/ \\_/ \\_/ \\_/ \\_/   \\_/ \\_/ \\_/ \\_/ \\_/ \\_/  "CL_XXBL")"CL_CLL""CL_NORMAL"\n"); // 1: bold char, 0: normal char
	ShowMessage(""CL_XXBL"          ("CL_BOLD"                                                         "CL_XXBL")"CL_CLL""CL_NORMAL"\n"); // yellow writing (33)
	ShowMessage(""CL_WTBL"          (=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=)"CL_CLL""CL_NORMAL"\n\n"); // reset color

	ShowInfo("SVN Revision: '"CL_WHITE"%s"CL_RESET"'.\n", get_svn_revision());
}

// Warning if logged in as superuser (root)
void usercheck(void)
{
    if ((getuid() == 0) && (getgid() == 0)) {
	ShowWarning ("You are running eAthena as the root superuser.\n");
	ShowWarning ("It is unnecessary and unsafe to run eAthena with root privileges.\n");
	sleep(3);
    }
}

/*======================================
 * CPU affinity (#switch-cpu): pin the whole server process to a subset of CPU cores so, when the
 * server and the client run on the SAME machine (e.g. a Nintendo Switch under L4T Linux where only
 * 3 cores are free), the server stays off the core the client renders on. Set BEFORE any worker
 * thread is created so every thread inherits the mask.
 *
 * Config (first that is set wins), cores as a comma/space list, 0-based:
 *   - env  UATHENA_CPU_CORES   e.g.  UATHENA_CPU_CORES=1,2
 *   - file conf/cpu_affinity.conf  line  cpu_cores: 1,2
 * Not set -> no change (server may use every core, exactly as before). Linux-only; no-op elsewhere.
 *--------------------------------------*/
static void apply_cpu_affinity(void)
{
#if defined(__linux__)
	char buf[256] = {0};
	const char* env = getenv("UATHENA_CPU_CORES");
	if (env && env[0]) {
		strncpy(buf, env, sizeof(buf) - 1);
	} else {
		FILE* fp = fopen("conf/cpu_affinity.conf", "r");
		if (fp) {
			char line[256];
			while (fgets(line, sizeof(line), fp)) {
				char* p;
				if (line[0] == '/' || line[0] == '#') continue;  // comment
				if ((p = strstr(line, "cpu_cores:")) != NULL) { strncpy(buf, p + 10, sizeof(buf) - 1); break; }
			}
			fclose(fp);
		}
	}
	{	// trim the value (the conf line keeps its leading space and newline) so the status line stays whole
		char* s = buf;
		size_t len;
		while (*s == ' ' || *s == '\t') ++s;
		memmove(buf, s, strlen(s) + 1);
		len = strlen(buf);
		while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r' || buf[len - 1] == ' ' || buf[len - 1] == '\t'))
			buf[--len] = '\0';
	}
	if (!buf[0]) return;  // not configured

	cpu_set_t set;
	CPU_ZERO(&set);
	int n = 0;
	char list[256];
	strncpy(list, buf, sizeof(list) - 1); list[sizeof(list) - 1] = '\0';
	char* tok = strtok(list, " ,\t\r\n");
	while (tok) {
		int core = atoi(tok);
		if (core >= 0 && core < CPU_SETSIZE) { CPU_SET(core, &set); ++n; }
		tok = strtok(NULL, " ,\t\r\n");
	}
	if (n <= 0) return;
	if (sched_setaffinity(0, sizeof(set), &set) == 0)
		ShowStatus("CPU affinity: server pinned to %d core(s) [%s] (%s)\n", n, buf,
		           (env && env[0]) ? "env UATHENA_CPU_CORES" : "conf/cpu_affinity.conf");
	else
		ShowWarning("CPU affinity: sched_setaffinity failed for cores [%s]\n", buf);
#endif
}

/*======================================
 *	CORE : MAINROUTINE
 *--------------------------------------*/

#ifndef MINICORE
/// [metrics] LOOPMETRIC: one line a minute about the main loop (rounds, the longest one and what it was spent on,
/// wake-ups, timers, client sessions and their unsent bytes, memory, the VM's steal time), and one line at once for
/// a round that worked over LOOPMETRIC_SLOW_MS (the socket wait does not count: that is idle time).
/// [stallmetric] (S. 2026-12-11: a 236 ms round on prod with nothing to say why) The slow_loop line also says how
/// much of the round the thread really computed (cpu_ms) and how long it was not running (offcpu_ms: preempted,
/// a VM pause, a page read from disk - nivcsw / majflt count the forced switches and the disk page faults), and how
/// long rx_drain took. A slow client packet is named by clif_parse (slow_packet). The lines go out through the
/// console writer thread (showmsg conasync): the loop only takes the clock readings.
#define LOOPMETRIC_SLOW_MS 100
// [trim] Every minute: give the memory freed since (a peak of mobs, players, script reloads) back to the
// system; the memory manager kept it until the restart (malloc.c memmgr_trim).
static int memtrim_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	size_t dropped = malloc_trim_unused();
	if (dropped >= 16 * 1024 * 1024)
		ShowInfo("[LOOPMETRIC] memtrim: %u MB of freed memory returned to the system\n", (unsigned int)(dropped >> 20));
	return 0;
}

int64 lm_cpu0; // CPU time of the main thread at the start of the round (also read by clif_parse)
static long lm_nivcsw0, lm_majflt0;

static void loopmetric_rusage(long* nivcsw, long* majflt)
{
#if defined(__linux__) && defined(RUSAGE_THREAD)
	struct rusage ru;
	if (getrusage(RUSAGE_THREAD, &ru) == 0) { *nivcsw = ru.ru_nivcsw; *majflt = ru.ru_majflt; return; }
#endif
	*nivcsw = 0; *majflt = 0;
}

/// [stallmetric] the readings at the start of a round
static void loopmetric_begin(t_tick now)
{
	static t_tick last = 0;
	// both are system calls, and only a round over LOOPMETRIC_SLOW_MS asks for them: a reading some ms old will do
	if (DIFF_TICK(now, last) < 10)
		return;
	last = now;
	lm_cpu0 = thread_cpu_us();
	loopmetric_rusage(&lm_nivcsw0, &lm_majflt0);
}

/// [stallmetric] the host's steal time of all CPUs so far, in ms (/proc/stat; -1 where there is none)
static long long loopmetric_steal_ms(void)
{
#if defined(__linux__)
	unsigned long long v[8] = { 0 };
	long hz = sysconf(_SC_CLK_TCK);
	FILE* f = fopen("/proc/stat", "r");
	int n;
	if (f == NULL) return -1;
	n = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
	fclose(f);
	if (n < 8 || hz <= 0) return -1;
	return (long long)(v[7] * 1000ULL / (unsigned long long)hz);
#else
	return -1;
#endif
}

static void loopmetric_round(t_tick t0, t_tick t1, t_tick t2, t_tick t3)
{
	static long long steal0 = -2;
	static t_tick since = 0;
	static unsigned int loops = 0, run0 = 0;
	static int max_ms = 0;
	static const char* max_phase = "-";
	int timers_ms = DIFF_TICK32(t1, t0);
	int io_ms = DIFF_TICK32(t2, t1) - (int)socket_last_wait_ms;
	int parse_ms = DIFF_TICK32(t3, t2);
	int work, elapsed;
	const char* phase;

	if (io_ms < 0) io_ms = 0;
	work = timers_ms + io_ms + parse_ms;
	phase = timers_ms >= io_ms && timers_ms >= parse_ms ? "timers" : io_ms >= parse_ms ? "send/recv" : "parse";
	if (since == 0) { since = t0; run0 = timer_metric_run; }
	loops++;
	if (work > max_ms) { max_ms = work; max_phase = phase; }
	if (work > LOOPMETRIC_SLOW_MS) {
		char at[16]; // [loopmetric] the wall-clock time, to match the stall with the DB's slow query log (S. 22.11)
		time_t now = time(NULL);
		int cpu_ms = (int)min(work, (thread_cpu_us() - lm_cpu0) / 1000); // the socket wait uses no CPU
		int off_ms = work - cpu_ms;
		long nivcsw, majflt;
		loopmetric_rusage(&nivcsw, &majflt);
		if (off_ms < 0) off_ms = 0;
		strftime(at, sizeof(at), "%H:%M:%S", localtime(&now));
		ShowWarning("[LOOPMETRIC] slow_loop at=%s ms=%d phase=%s timers=%d send/recv=%d parse=%d drain=%u cpu_ms=%d"
			" offcpu_ms=%d nivcsw=%ld majflt=%ld top=%s(%dms)\n",
			at, work, phase, timers_ms, io_ms, parse_ms, socket_last_drain_ms, cpu_ms, off_ms,
			nivcsw - lm_nivcsw0, majflt - lm_majflt0,
			timer_metric_slow_func ? search_timer_func_list(timer_metric_slow_func) : "-", (int)timer_metric_slow_ms);
	}

	elapsed = DIFF_TICK32(t3, since);
	if (elapsed >= 60000) {
		int sessions, max_fd;
		size_t send_total, send_max;
		unsigned long up = get_uptime();
		long long steal = loopmetric_steal_ms(); // [stallmetric] the host took the CPUs from this VM (all CPUs summed)
		socket_metric_stats(&sessions, &send_total, &send_max, &max_fd);
		ShowInfo("[LOOPMETRIC] %s up=%lud%02luh loops=%u max_loop_ms=%d (%s) wakes_s=%.1f timers_run=%u timers_live=%d"
			" sessions=%d send_q_kb=%u send_q_max_kb=%u (fd %d) mem_mb=%u steal_ms=%lld tick=%lld\n",
			SERVER_NAME ? SERVER_NAME : "server", up / 86400, (up % 86400) / 3600, loops, max_ms, max_phase,
			loops * 1000.0 / elapsed, timer_metric_run - run0, timer_live_count(),
			sessions, (unsigned int)(send_total / 1024), (unsigned int)(send_max / 1024), max_fd,
			malloc_usage() / 1024, steal < 0 || steal0 < 0 ? 0LL : steal - steal0, (long long)t3);
		steal0 = steal;
		since = t3; run0 = timer_metric_run; loops = 0; max_ms = 0; max_phase = "-";
	}
}
#endif

int main (int argc, char **argv)
{

	{// initialize program arguments
		char *p1 = SERVER_NAME = argv[0];
		char *p2 = p1;
		while ((p1 = strchr(p2, '/')) != NULL || (p1 = strchr(p2, '\\')) != NULL)
		{
			SERVER_NAME = ++p1;
			p2 = p1;
		}
		arg_c = argc;
		arg_v = argv;
		#ifndef SVNVERSION
			*eA_svn_version = '\0';
		#endif
	}

	malloc_init();// needed for Show* in display_title() [FlavioJS]

	apply_cpu_affinity();// pin the server off the client's CPU core when co-hosted (Switch); no-op unless configured

#ifdef MINICORE // minimalist Core
	display_title();
	usercheck();
	do_init(argc,argv);
	do_final();
#else// not MINICORE
	set_server_type();
	display_title();
	usercheck();

	db_init();
	signals_init();
	showmsg_async_start(); // [conasync] after signals_init: it hooks the crash signals to write the queue first

	timer_init();
	socket_init();
	plugins_init();
	add_timer_func_list(memtrim_timer, "memtrim_timer");
	add_timer_interval(gettick() + 60 * 1000, memtrim_timer, 0, 0, 60 * 1000);

	do_init(argc,argv);
	plugin_event_trigger(EVENT_ATHENA_INIT);

	{// Main runtime cycle
		int next;
		while (runflag) {
			t_tick t0 = gettick_nocache(), t1, t2;
			timer_metric_reset_slow();
			if (metrics_log)
				loopmetric_begin(t0);
			next = do_timer(t0);
			t1 = gettick_nocache();
			do_sendrecv(next);
			t2 = gettick_nocache();
			do_parsepacket();
			if (metrics_log)
				loopmetric_round(t0, t1, t2, gettick_nocache());
		}
	}

	plugin_event_trigger(EVENT_ATHENA_FINAL);
	do_final();
	showmsg_async_stop(); // [conasync] everything logged so far reaches the file

	timer_final();
	plugins_final();
	socket_final();
	db_final();
#endif

	malloc_final();

	return 0;
}

#ifdef BCHECK
unsigned int __invalid_size_argument_for_IOC;
#endif
