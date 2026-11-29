// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

// [rx] Receive thread for client sessions. See rxthread.h for the contract and map-rx-thread-design.md for the
// algorithm (sync points S1-S14, the K/F findings and the M/D marks referred to in the comments).

#ifndef MINICORE

#ifndef _GNU_SOURCE
#define _GNU_SOURCE // pthread_setname_np, pthread_timedjoin_np
#endif
#include "cbasetypes.h"
#include "showmsg.h"
#include "socket.h"
#include "timer.h"
#include "rxthread.h"

#include <pthread.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <sched.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>

#define RX_READY_PAUSE  (64 * 1024)	// S4: over this queued for one session its reading pauses
#define RX_READY_RESUME (32 * 1024)	// ... and resumes once the main thread took it below this
#define RX_EVENTS       256
#define RX_CTL_KEY      0xFFFFFFFFu	// epoll key of the thread's own control eventfd
#define RX_STALL_SEC    5			// watchdog: the thread made no round this long with sessions attached

enum { RX_FREE = 0, RX_ACTIVE, RX_PAUSED, RX_CLOSING };

struct rx_slot {
	// --- exchange: only under the slot lock ---
	uint32 serial;				// conn_serial of the attached session; 0 = free (S9)
	uint8 state;
	uint8 in_list;				// in the ready list (F5)
	uint8 ver_locked;			// the main thread set the version (S5)
	uint8 note_pause;			// a pause to report as [RXFLOOD] (main thread, outside the lock)
	int packet_ver;				// -1 = not known yet
	unsigned char* ready;		// records [uint16 len][len bytes] (F2: whole packets, boundaries kept)
	uint32 r_head, r_tail, r_cap, r_pkts;
	t_tick t_first;				// rx clock: when the oldest queued packet came (M5)
	time_t last_rx;				// socket_now() of the last received byte (S11)
	struct rx_event ev;			// one pending event; a closing one is never overwritten
	// --- the thread's side (still under the lock, the main thread frees them in rx_detach) ---
	unsigned char* ibuf;		// bytes not cut into packets yet
	uint32 ilen, icap;
	struct rx_flood fl;
} __attribute__((aligned(64)));

struct rx_lock_line { pthread_mutex_t m; } __attribute__((aligned(64)));

static struct rx_slot* rx_slots = NULL;
static struct rx_lock_line rx_lock[256];
#define SLOT_LOCK(fd) (&rx_lock[(fd) & 255].m)

static struct {
	pthread_mutex_t m;
	int* fds;
	int n;
} rx_list = { PTHREAD_MUTEX_INITIALIZER, NULL, 0 };

static struct {
	int on;
	pthread_t tid;
	int running, quit;
	int epfd, ctl_fd, wake_fd;
	rx_frame_fn frame;
	rx_event_fn on_event;
	rx_note_fn on_pause;
	int debug;
	int attached;				// main thread only
	void* takes_parse;			// sessions whose func_parse is this go to the thread (K10)
	uint64 loops_seen; time_t loops_seen_at; int stall_reported;
} rx = { 0 };

// --- metrics (M): written by their own thread, summed once a minute; relaxed atomics, no locks ---
static struct {
	uint64 loops, wait_ms, recvs, bytes, pkts, frame_us;
	uint64 ev[RXE_NOMEM + 1];
	uint64 pauses, wakes, foreign, deferred_ev, deferred_pkt, attach, detach, nomem;
	uint64 lock_wait_max_us_rx, lock_wait_max_us_main;
	uint64 drain_rounds, drain_fds, drain_us, drain_max_us, lat_n, lat_sum_ms, lat_max_ms;
	uint64 mem_now, mem_peak, readylist_max, lock_waits_1ms;
} M;
#define MADD(f, v) __atomic_add_fetch(&M.f, (uint64)(v), __ATOMIC_RELAXED)
#define MGET(f) __atomic_load_n(&M.f, __ATOMIC_RELAXED)
#define MZERO(f) __atomic_store_n(&M.f, 0, __ATOMIC_RELAXED)
static void mmax(uint64* f, uint64 v)
{
	uint64 o = __atomic_load_n(f, __ATOMIC_RELAXED);
	while (v > o && !__atomic_compare_exchange_n(f, &o, v, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
		;
}
static void mem_add(int64 d)
{
	uint64 now = __atomic_add_fetch(&M.mem_now, (uint64)d, __ATOMIC_RELAXED);
	if (d > 0) mmax(&M.mem_peak, now);
}

/// The receive thread's clock: CLOCK_MONOTONIC in ms. gettick_nocache() writes the main thread's tick cache, so
/// the thread must not call it (F1); both threads use this one where they compare times (M5).
t_tick rx_now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (t_tick)((int64)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}
static uint64 now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64)ts.tv_sec * 1000000u + (uint64)ts.tv_nsec / 1000u;
}

static void lock_slot(int fd, int main_side)
{
	pthread_mutex_t* m = SLOT_LOCK(fd);
	uint64 t0, w;
	if (pthread_mutex_trylock(m) == 0)
		return;
	t0 = now_us();
	pthread_mutex_lock(m);
	w = now_us() - t0;
	mmax(main_side ? &M.lock_wait_max_us_main : &M.lock_wait_max_us_rx, w); // D1: the minute line shows the maximum
	if (w > 1000)
		MADD(lock_waits_1ms, 1);
}
static void unlock_slot(int fd) { pthread_mutex_unlock(SLOT_LOCK(fd)); }

// --- the ready queue of a slot (records of whole packets); caller holds the slot lock ---
static bool ready_put(struct rx_slot* s, const unsigned char* p, uint32 len, t_tick now)
{
	uint32 need = 2 + len;
	if (s->r_tail + need > s->r_cap && s->r_head > 0) { // compact first
		memmove(s->ready, s->ready + s->r_head, s->r_tail - s->r_head);
		s->r_tail -= s->r_head;
		s->r_head = 0;
	}
	if (s->r_tail + need > s->r_cap) {
		uint32 cap = s->r_cap ? s->r_cap : 4096;
		unsigned char* nb;
		while (cap < s->r_tail + need) cap *= 2;
		nb = (unsigned char*)realloc(s->ready, cap);
		if (nb == NULL)
			return false;
		mem_add((int64)cap - (int64)s->r_cap);
		s->ready = nb;
		s->r_cap = cap;
	}
	s->ready[s->r_tail] = (unsigned char)(len & 0xff);
	s->ready[s->r_tail + 1] = (unsigned char)(len >> 8);
	memcpy(s->ready + s->r_tail + 2, p, len);
	s->r_tail += need;
	if (s->r_pkts++ == 0)
		s->t_first = now;
	return true;
}
static uint32 ready_bytes(const struct rx_slot* s) { return s->r_tail - s->r_head; }
static uint32 ready_front_len(const struct rx_slot* s) { return s->ready[s->r_head] | (s->ready[s->r_head + 1] << 8); }

static void slot_free_buffers(struct rx_slot* s)
{
	if (s->ibuf) { free(s->ibuf); mem_add(-(int64)s->icap); }
	if (s->ready) { free(s->ready); mem_add(-(int64)s->r_cap); }
	s->ibuf = NULL; s->ilen = s->icap = 0;
	s->ready = NULL; s->r_head = s->r_tail = s->r_cap = s->r_pkts = 0;
}

// Queue fd for the main thread (S3). Caller holds the slot lock: order slot -> list (F3).
static void push_ready(int fd, struct rx_slot* s)
{
	int was_empty;
	if (s->in_list)
		return;
	s->in_list = 1;
	pthread_mutex_lock(&rx_list.m);
	was_empty = (rx_list.n == 0);
	rx_list.fds[rx_list.n++] = fd;
	if ((uint64)rx_list.n > MGET(readylist_max)) mmax(&M.readylist_max, (uint64)rx_list.n);
	pthread_mutex_unlock(&rx_list.m);
	if (was_empty) {
		uint64 one = 1;
		if (write(rx.wake_fd, &one, sizeof(one)) < 0) { /* the counter is already set: the main thread wakes anyway */ }
		MADD(wakes, 1);
	}
}

// Record an event; a closing one is never replaced by a later one, an "unknown packet" note may be (K1/S13).
static void set_event(struct rx_slot* s, const struct rx_event* ev)
{
	if (s->ev.type == RXE_NONE || s->ev.type == RXE_UNKNOWN_PACKET)
		s->ev = *ev;
	MADD(ev[ev->type], 1);
}

static void rearm(int fd, uint32 serial)
{
	struct epoll_event e;
	memset(&e, 0, sizeof(e));
	e.events = EPOLLIN | EPOLLRDHUP | EPOLLONESHOT;
	e.data.u64 = ((uint64)serial << 32) | (uint32)fd;
	epoll_ctl(rx.epfd, EPOLL_CTL_MOD, fd, &e);
}

// Cut s->ibuf into packets. Returns false when the session is to be closed (the event is set).
static bool slot_frame(int fd, struct rx_slot* s, t_tick now)
{
	uint32 off = 0;
	bool alive = true;
	uint64 t0 = now_us();
	while (s->ilen - off >= 2) {
		struct rx_event ev;
		int r;
		memset(&ev, 0, sizeof(ev));
		r = rx.frame(s->ibuf + off, s->ilen - off, &s->packet_ver, &s->fl, now, &ev);
		if (r > 0) {
			if (!ready_put(s, s->ibuf + off, (uint32)r, now)) { // F7
				ev.type = RXE_NOMEM;
				set_event(s, &ev);
				MADD(nomem, 1);
				alive = false;
				break;
			}
			off += (uint32)r;
			MADD(pkts, 1);
			continue;
		}
		if (r == 0)
			break;
		// the frame callback filled ev; add what the attack log shows (K4)
		ev.head_n = (uint8)((s->ilen - off) < 16 ? (s->ilen - off) : 16);
		memcpy(ev.head, s->ibuf + off, ev.head_n);
		ev.waiting = s->ilen - off;
		if (ev.packet_ver == 0) ev.packet_ver = s->packet_ver;
		set_event(s, &ev);
		if (ev.type == RXE_UNKNOWN_PACKET) { // like RFIFOSKIP(fd, RFIFOREST(fd)): drop what is there, keep the session
			off = s->ilen;
			break;
		}
		alive = false;
		off = s->ilen;
		break;
	}
	if (off) {
		memmove(s->ibuf, s->ibuf + off, s->ilen - off);
		s->ilen -= off;
	}
	if (alive && s->ilen == s->icap) { // full and no whole packet in it (K14)
		struct rx_event ev;
		memset(&ev, 0, sizeof(ev));
		ev.type = RXE_UNPARSEABLE;
		ev.code = (int)s->icap;
		ev.head_n = 16;
		memcpy(ev.head, s->ibuf, 16);
		ev.waiting = s->ilen;
		set_event(s, &ev);
		alive = false;
	}
	MADD(frame_us, now_us() - t0);
	(void)fd;
	return alive;
}

static void rx_handle(int fd, uint32 serial)
{
	struct rx_slot* s = &rx_slots[fd];
	t_tick now;
	ssize_t r;
	lock_slot(fd, 0);
	if (s->serial != serial || s->state != RX_ACTIVE) { // detached / re-attached meanwhile (S9), or paused
		unlock_slot(fd);
		return;
	}
	if (s->ibuf == NULL) { // lazy (10.2 p.8)
		s->icap = (uint32)rfifo_size;
		s->ibuf = (unsigned char*)malloc(s->icap);
		if (s->ibuf == NULL) {
			struct rx_event ev;
			memset(&ev, 0, sizeof(ev));
			ev.type = RXE_NOMEM;
			s->icap = 0;
			set_event(s, &ev);
			MADD(nomem, 1);
			s->state = RX_CLOSING;
			push_ready(fd, s);
			unlock_slot(fd);
			return;
		}
		mem_add(s->icap);
	}
	r = recv(fd, s->ibuf + s->ilen, s->icap - s->ilen, 0);
	MADD(recvs, 1);
	now = rx_now_ms();
	if (r > 0) {
		uint32 pk0 = s->r_pkts;
		s->ilen += (uint32)r;
		s->last_rx = socket_now();
		MADD(bytes, r);
		if (!slot_frame(fd, s, now))
			s->state = RX_CLOSING;
		if (s->r_pkts != pk0 || s->ev.type != RXE_NONE)
			push_ready(fd, s);
	} else if (r == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
		struct rx_event ev;
		memset(&ev, 0, sizeof(ev));
		ev.type = (r == 0) ? RXE_EOF : RXE_RECV_ERROR;
		ev.code = (r == 0) ? 0 : errno;
		set_event(s, &ev);
		s->state = RX_CLOSING; // no more reading; rx_detach comes with do_close (K11: out of the epoll until then)
		push_ready(fd, s);
	}
	if (s->state == RX_ACTIVE) {
		if (ready_bytes(s) > RX_READY_PAUSE) { // S4
			s->state = RX_PAUSED;
			s->note_pause = 1;
			MADD(pauses, 1);
			push_ready(fd, s); // the main thread logs it ([RXFLOOD], D2) outside the lock
		} else
			rearm(fd, serial);
	}
	unlock_slot(fd);
}

static void* rx_main(void* arg)
{
	struct epoll_event ev[RX_EVENTS];
	sigset_t all;
	(void)arg;
	sigfillset(&all);
	pthread_sigmask(SIG_BLOCK, &all, NULL); // SIGINT/SIGTERM/SIGPIPE go to the main thread (10.2 p.5)
	for (;;) {
		int n, i;
		uint64 t0 = now_us();
		MADD(loops, 1);
		n = epoll_wait(rx.epfd, ev, RX_EVENTS, 1000);
		MADD(wait_ms, (now_us() - t0) / 1000);
		if (n < 0 && errno != EINTR)
			break;
		for (i = 0; i < n; i++) {
			uint32 fd = (uint32)(ev[i].data.u64 & 0xffffffffu), serial = (uint32)(ev[i].data.u64 >> 32);
			if (fd == RX_CTL_KEY) {
				uint64 v;
				if (read(rx.ctl_fd, &v, sizeof(v)) < 0) { }
				continue;
			}
			if (fd > 0 && fd < SOCKET_MAX)
				rx_handle((int)fd, serial);
		}
		if (__atomic_load_n(&rx.quit, __ATOMIC_ACQUIRE))
			break;
	}
	return NULL;
}

/*==========================================
 * Main thread
 *------------------------------------------*/
static int rx_wake_parse(int fd) { (void)fd; return 0; } // the eventfd only ends epoll_wait; rx_drain does the work

int rx_enabled(void) { return rx.on; }
int rx_takes(void* parse) { return rx.on && parse != NULL && parse == rx.takes_parse; }

int rx_attached(int fd)
{
	int a;
	if (!rx.on || fd <= 0 || fd >= SOCKET_MAX)
		return 0;
	lock_slot(fd, 1);
	a = rx_slots[fd].serial != 0;
	unlock_slot(fd);
	return a;
}

/// S1: after create_session + client_addr (K10). The fd is not in the main epoll.
void rx_attach(int fd, uint32 serial)
{
	struct rx_slot* s;
	struct epoll_event e;
	if (!rx.on || fd <= 0 || fd >= SOCKET_MAX)
		return;
	s = &rx_slots[fd];
	lock_slot(fd, 1);
	if (s->serial != 0) { // never left by rx_detach: a bug (do_close skipped)
		ShowError("[RXMETRIC] rx_attach: fd %d still attached (serial %u, new %u), dropping the old state\n", fd, s->serial, serial);
		slot_free_buffers(s);
	}
	s->serial = serial;
	s->state = RX_ACTIVE;
	s->ver_locked = 0;
	s->note_pause = 0;
	s->packet_ver = -1;
	s->r_head = s->r_tail = s->r_pkts = 0;
	s->ilen = 0;
	memset(&s->ev, 0, sizeof(s->ev));
	memset(&s->fl, 0, sizeof(s->fl));
	s->last_rx = socket_now();
	unlock_slot(fd);
	memset(&e, 0, sizeof(e));
	e.events = EPOLLIN | EPOLLRDHUP | EPOLLONESHOT;
	e.data.u64 = ((uint64)serial << 32) | (uint32)fd;
	if (epoll_ctl(rx.epfd, EPOLL_CTL_ADD, fd, &e) != 0)
		ShowError("[RXMETRIC] rx_attach: EPOLL_CTL_ADD failed for fd %d (code %d)\n", fd, errno);
	rx.attached++;
	MADD(attach, 1);
	if (rx.debug >= 2)
		ShowDebug("[RXMETRIC] D10 attach fd %d serial %u\n", fd, serial);
}

/// S6: the first thing do_close does (K8), before the linger recv and before close(). No-op for an fd without a slot.
void rx_detach(int fd)
{
	struct rx_slot* s;
	uint64 t0;
	if (!rx.on || fd <= 0 || fd >= SOCKET_MAX)
		return;
	s = &rx_slots[fd];
	t0 = now_us();
	lock_slot(fd, 1);
	if (s->serial == 0) {
		unlock_slot(fd);
		return;
	}
	s->state = RX_CLOSING;
	epoll_ctl(rx.epfd, EPOLL_CTL_DEL, fd, NULL);
	if (rx.debug >= 2)
		ShowDebug("[RXMETRIC] D10 detach fd %d serial %u (%u packets dropped)\n", fd, s->serial, s->r_pkts);
	slot_free_buffers(s);
	memset(&s->ev, 0, sizeof(s->ev));
	s->serial = 0;
	s->packet_ver = -1;
	s->state = RX_FREE; // in_list may stay set: rx_drain drops the stale entry (serial 0) and clears it
	unlock_slot(fd);
	rx.attached--;
	MADD(detach, 1);
	(void)t0;
}

/// S5: the version the main thread accepted at the map login.
void rx_set_packetver(int fd, int ver)
{
	if (!rx.on || fd <= 0 || fd >= SOCKET_MAX)
		return;
	lock_slot(fd, 1);
	if (rx_slots[fd].serial != 0) {
		rx_slots[fd].packet_ver = ver;
		rx_slots[fd].ver_locked = 1;
	}
	unlock_slot(fd);
}

int rx_get_packetver(int fd)
{
	int v;
	if (!rx.on || fd <= 0 || fd >= SOCKET_MAX)
		return -1;
	lock_slot(fd, 1);
	v = rx_slots[fd].serial ? rx_slots[fd].packet_ver : -1;
	unlock_slot(fd);
	return v;
}

/// Take the whole packets into the sessions' rdata, apply the events. Start of do_parsepacket.
void rx_drain(void)
{
	static int* work = NULL;
	int n, i, keep = 0;
	uint64 t0;
	if (!rx.on)
		return;
	t0 = now_us();
	if (work == NULL)
		work = (int*)malloc(sizeof(int) * SOCKET_MAX);
	pthread_mutex_lock(&rx_list.m);
	n = rx_list.n;
	memcpy(work, rx_list.fds, sizeof(int) * n);
	rx_list.n = 0;
	pthread_mutex_unlock(&rx_list.m);
	for (i = 0; i < n; i++) {
		int fd = work[i], moved = 0, take_ev = 0, note = 0, stay = 0, resumed = 0;
		struct rx_slot* s = &rx_slots[fd];
		struct socket_data* ss = session[fd];
		struct rx_event ev;
		uint32 queued = 0;
		t_tick now = rx_now_ms();
		lock_slot(fd, 1);
		if (ss == NULL || s->serial == 0 || s->serial != ss->conn_serial) { // S9: not this session (D4)
			uint32 slot_serial = s->serial;
			s->in_list = 0;
			unlock_slot(fd);
			if (slot_serial != 0) {
				MADD(foreign, 1);
				if (rx.debug >= 1)
					ShowDebug("[RXMETRIC] D4 fd %d: slot serial %u, session serial %u - dropped\n", fd, slot_serial, ss ? ss->conn_serial : 0);
			}
			continue;
		}
		if (!ss->eof) {
			RFIFOFLUSH(fd);
			while (s->r_pkts > 0) { // F2: whole packets only
				uint32 len = ready_front_len(s);
				if (len > RFIFOSPACE(fd)) {
					MADD(deferred_pkt, 1);
					break;
				}
				memcpy(ss->rdata + ss->rdata_size, s->ready + s->r_head + 2, len);
				ss->rdata_size += len;
				s->r_head += 2 + len;
				s->r_pkts--;
				moved++;
			}
			if (s->r_pkts == 0)
				s->r_head = s->r_tail = 0;
			if (moved) {
				uint64 lat = (uint64)DIFF_TICK(now, s->t_first);
				MADD(lat_n, 1); MADD(lat_sum_ms, lat); mmax(&M.lat_max_ms, lat);
				s->t_first = s->r_pkts ? now : 0;
			}
		} else if (s->r_pkts) { // the main thread closes it anyway: what is queued goes with rx_detach
			s->r_head = s->r_tail = 0; s->r_pkts = 0;
		}
		if (ss->rdata_tick < s->last_rx) // K2: forward only (the stall guard may have credited it)
			ss->rdata_tick = s->last_rx;
		if (s->ev.type != RXE_NONE) {
			// K1/S13: only in a round that moved nothing - the packets moved now are parsed in this round's
			// do_parsepacket, and clif_parse closes an eof session before it parses anything
			if (s->r_pkts == 0 && moved == 0) { take_ev = 1; ev = s->ev; memset(&s->ev, 0, sizeof(s->ev)); }
			else MADD(deferred_ev, 1);
		}
		if (s->state == RX_PAUSED && ready_bytes(s) < RX_READY_RESUME) {
			s->state = RX_ACTIVE;
			rearm(fd, s->serial);
			resumed = 1;
		}
		note = s->note_pause; s->note_pause = 0;
		queued = ready_bytes(s);
		if (s->r_pkts > 0 || s->ev.type != RXE_NONE) { // F3: slot -> list
			pthread_mutex_lock(&rx_list.m);
			rx_list.fds[rx_list.n++] = fd;
			pthread_mutex_unlock(&rx_list.m);
			stay = 1;
			keep++;
		} else
			s->in_list = 0;
		unlock_slot(fd);
		// --- outside the lock: foreign code ---
		if (moved)
			socket_parse_mark(fd);
		if (note && rx.on_pause)
			rx.on_pause(fd, queued);
		if (rx.debug >= 1 && (note || resumed)) // D2
			ShowDebug("[RXMETRIC] D2 fd %d %s (%u bytes queued)\n", fd, note ? "paused" : "resumed", queued);
		if (take_ev && rx.on_event)
			rx.on_event(fd, &ev);
		(void)stay;
	}
	if (keep) { // left for the next round: wake the loop at once instead of at its timer
		uint64 one = 1;
		if (write(rx.wake_fd, &one, sizeof(one)) < 0) { }
	}
	{
		uint64 d = now_us() - t0;
		MADD(drain_rounds, 1); MADD(drain_fds, n); MADD(drain_us, d); mmax(&M.drain_max_us, d);
	}
}

static int rx_metric_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	uint64 loops = MGET(loops), rounds = MGET(drain_rounds), lat_n = MGET(lat_n);
	ShowInfo("[RXMETRIC] sessions=%d loops=%llu wait_s=%llu recv=%llu bytes=%llu pkts=%llu frame_ms=%llu "
		"ev(eof=%llu err=%llu ver=%llu len=%llu flood=%llu junk=%llu unknown=%llu nomem=%llu) pauses=%llu wakes=%llu "
		"drain_rounds=%llu fds=%llu drain_ms=%llu drain_max_us=%llu lat_avg_ms=%.2f lat_max_ms=%llu "
		"deferred_pkt=%llu deferred_ev=%llu foreign=%llu attach=%llu detach=%llu lockwait_max_us(rx=%llu main=%llu) "
		"readylist_max=%llu lockwaits_1ms=%llu mem_kb=%llu peak_kb=%llu\n",
		rx.attached, (unsigned long long)loops, (unsigned long long)MGET(wait_ms) / 1000, (unsigned long long)MGET(recvs),
		(unsigned long long)MGET(bytes), (unsigned long long)MGET(pkts), (unsigned long long)MGET(frame_us) / 1000,
		(unsigned long long)MGET(ev[RXE_EOF]), (unsigned long long)MGET(ev[RXE_RECV_ERROR]),
		(unsigned long long)MGET(ev[RXE_BAD_VERSION]), (unsigned long long)MGET(ev[RXE_BAD_LENGTH]),
		(unsigned long long)MGET(ev[RXE_FLOOD]), (unsigned long long)MGET(ev[RXE_UNPARSEABLE]),
		(unsigned long long)MGET(ev[RXE_UNKNOWN_PACKET]), (unsigned long long)MGET(ev[RXE_NOMEM]),
		(unsigned long long)MGET(pauses), (unsigned long long)MGET(wakes),
		(unsigned long long)rounds, (unsigned long long)MGET(drain_fds), (unsigned long long)MGET(drain_us) / 1000,
		(unsigned long long)MGET(drain_max_us), lat_n ? (double)MGET(lat_sum_ms) / lat_n : 0.0,
		(unsigned long long)MGET(lat_max_ms), (unsigned long long)MGET(deferred_pkt), (unsigned long long)MGET(deferred_ev),
		(unsigned long long)MGET(foreign), (unsigned long long)MGET(attach), (unsigned long long)MGET(detach),
		(unsigned long long)MGET(lock_wait_max_us_rx), (unsigned long long)MGET(lock_wait_max_us_main),
		(unsigned long long)MGET(readylist_max), (unsigned long long)MGET(lock_waits_1ms), (unsigned long long)MGET(mem_now) / 1024, (unsigned long long)MGET(mem_peak) / 1024);
	{ // reset the per-minute counters (memory stays)
		int k;
		MZERO(loops); MZERO(wait_ms); MZERO(recvs); MZERO(bytes); MZERO(pkts); MZERO(frame_us);
		for (k = 0; k <= RXE_NOMEM; k++) MZERO(ev[k]);
		MZERO(pauses); MZERO(wakes); MZERO(foreign); MZERO(deferred_ev); MZERO(deferred_pkt); MZERO(attach); MZERO(detach);
		MZERO(nomem); MZERO(lock_wait_max_us_rx); MZERO(lock_wait_max_us_main); MZERO(drain_rounds); MZERO(drain_fds);
		MZERO(drain_us); MZERO(drain_max_us); MZERO(lat_n); MZERO(lat_sum_ms); MZERO(lat_max_ms); MZERO(readylist_max); MZERO(lock_waits_1ms);
		__atomic_store_n(&M.mem_peak, MGET(mem_now), __ATOMIC_RELAXED);
	}
	rx.loops_seen = 0; // the watchdog restarts its count with the zeroed counter
	return 0;
}

// Watchdog (10.2 p.6): the thread made no round for RX_STALL_SEC with sessions attached.
static int rx_watchdog_timer(int tid, t_tick tick, intptr_t id, intptr_t data)
{
	uint64 loops = MGET(loops);
	time_t now = time(NULL);
	if (loops != rx.loops_seen || rx.attached == 0) {
		rx.loops_seen = loops;
		rx.loops_seen_at = now;
		rx.stall_reported = 0;
	} else if (!rx.stall_reported && now - rx.loops_seen_at >= RX_STALL_SEC) {
		ShowError("[RXMETRIC] rx_stall: the receive thread made no round for %d s with %d sessions attached\n",
			(int)(now - rx.loops_seen_at), rx.attached);
		rx.stall_reported = 1;
	}
	return 0;
}

int rx_init(void* takes_parse, rx_frame_fn frame, rx_event_fn on_event, rx_note_fn on_pause, int debug)
{
	struct epoll_event e;
	int i;
	if (rx.on)
		return 0;
	rx_slots = (struct rx_slot*)calloc(SOCKET_MAX, sizeof(struct rx_slot));
	rx_list.fds = (int*)malloc(sizeof(int) * SOCKET_MAX * 2);
	if (rx_slots == NULL || rx_list.fds == NULL) {
		ShowError("[RXMETRIC] no memory for the receive thread, staying on the main thread.\n");
		free(rx_slots); free(rx_list.fds); rx_slots = NULL; rx_list.fds = NULL;
		return -1;
	}
	for (i = 0; i < 256; i++)
		pthread_mutex_init(&rx_lock[i].m, NULL);
	rx.takes_parse = takes_parse;
	rx.frame = frame; rx.on_event = on_event; rx.on_pause = on_pause; rx.debug = debug;
	rx.epfd = epoll_create1(EPOLL_CLOEXEC);
	rx.ctl_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	rx.wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	if (rx.epfd < 0 || rx.ctl_fd < 0 || rx.wake_fd < 0) {
		ShowError("[RXMETRIC] epoll/eventfd failed (%d), staying on the main thread.\n", errno);
		return -1;
	}
	memset(&e, 0, sizeof(e));
	e.events = EPOLLIN;
	e.data.u64 = RX_CTL_KEY;
	epoll_ctl(rx.epfd, EPOLL_CTL_ADD, rx.ctl_fd, &e);
	if (socket_watch_fd(rx.wake_fd, rx_wake_parse) != 0) {
		ShowError("[RXMETRIC] cannot watch the wake eventfd, staying on the main thread.\n");
		return -1;
	}
	rx.quit = 0;
	if (pthread_create(&rx.tid, NULL, rx_main, NULL) != 0) {
		socket_unwatch_fd(rx.wake_fd);
		ShowError("[RXMETRIC] pthread_create failed, staying on the main thread.\n");
		return -1;
	}
	pthread_setname_np(rx.tid, "map-rx");
	rx.running = 1;
	rx.on = 1;
	add_timer_func_list(rx_metric_timer, "rx_metric_timer");
	add_timer_interval(gettick() + 60 * 1000, rx_metric_timer, 0, 0, 60 * 1000);
	add_timer_func_list(rx_watchdog_timer, "rx_watchdog_timer");
	add_timer_interval(gettick() + 1000, rx_watchdog_timer, 0, 0, 1000);
	return 0;
}

/// S10: at the end of the map-server's do_final (before socket_final, K9).
void rx_final(void)
{
	uint64 one = 1;
	int i;
	struct timespec dl;
	if (!rx.on)
		return;
	__atomic_store_n(&rx.quit, 1, __ATOMIC_RELEASE);
	if (write(rx.ctl_fd, &one, sizeof(one)) < 0) { }
	clock_gettime(CLOCK_REALTIME, &dl);
	dl.tv_sec += 5;
	if (pthread_timedjoin_np(rx.tid, NULL, &dl) != 0) { // F10
		ShowError("[RXMETRIC] the receive thread did not stop within 5 s.\n");
		return; // leave its memory: it may still be using it
	}
	rx.running = 0;
	rx.on = 0;
	for (i = 1; i < SOCKET_MAX; i++)
		if (rx_slots[i].serial != 0 || rx_slots[i].ibuf || rx_slots[i].ready)
			slot_free_buffers(&rx_slots[i]);
	if (MGET(mem_now) != 0)
		ShowError("[RXMETRIC] %llu bytes of receive buffers were not freed.\n", (unsigned long long)MGET(mem_now));
	socket_unwatch_fd(rx.wake_fd);
	close(rx.wake_fd); close(rx.ctl_fd); close(rx.epfd);
	free(rx_slots); rx_slots = NULL;
	free(rx_list.fds); rx_list.fds = NULL;
	ShowStatus("[RXMETRIC] receive thread stopped.\n");
}

#endif /* MINICORE */
