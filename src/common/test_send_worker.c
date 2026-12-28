// Standalone correctness test for the off-thread send worker. Not in the build.
// Uses real socketpairs so send()/EAGAIN/partial paths are exercised for real.
//
//   gcc -O1 -g -fsanitize=thread   -I. -o /tmp/tsw_tsan test_send_worker.c send_worker.c -lpthread && /tmp/tsw_tsan
//   gcc -O1 -g -fsanitize=address  -I. -o /tmp/tsw_asan test_send_worker.c send_worker.c -lpthread && /tmp/tsw_asan
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <sys/socket.h>
#include "send_worker.h"

static int fails = 0;

static void set_nonblock(int fd){ int fl=fcntl(fd,F_GETFL,0); fcntl(fd,F_SETFL,fl|O_NONBLOCK); }

// read exactly n bytes (or until timeout); returns bytes read
static size_t read_n(int fd, unsigned char *buf, size_t n, int tmo_ms)
{
	size_t got = 0;
	while( got < n ) {
		struct pollfd p; ssize_t k;
		p.fd = fd; p.events = POLLIN; p.revents = 0;
		if( poll(&p, 1, tmo_ms) <= 0 ) break;
		k = read(fd, buf + got, n - got);
		if( k <= 0 ) { if(k<0 && errno==EINTR) continue; break; }
		got += (size_t)k;
	}
	return got;
}

// fill chunk i with a deterministic pattern
static void pat(unsigned char *b, size_t len, unsigned id){ size_t j; for(j=0;j<len;j++) b[j]=(unsigned char)(id*7u + j); }

// Test 1: many chunks on one fd arrive in order, byte-exact.
static void t_order(void)
{
	int sv[2]; unsigned char sent[200000], *rcv; size_t total=0; int i;
	socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
	set_nonblock(sv[0]);
	for(i=0;i<300;i++){
		size_t len = 1 + ((i*37)%900);
		unsigned char tmp[1024];
		pat(tmp, len, (unsigned)i);
		memcpy(sent+total, tmp, len);
		sendworker_send(sv[0], tmp, len);
		total += len;
	}
	rcv = malloc(total);
	{ size_t got = read_n(sv[1], rcv, total, 3000);
	  int ok = (got==total) && (memcmp(sent, rcv, total)==0);
	  printf("1. ordered integrity (300 chunks, %zuB) : %s (got %zu)\n", total, ok?"ok":"FAIL", got);
	  fails += !ok; }
	free(rcv); close(sv[0]); close(sv[1]);
}

// Test 2: backpressure — tiny SO_SNDBUF + delayed reader forces EAGAIN/partial;
//         all bytes must still arrive exactly once, in order.
static void t_backpressure(void)
{
	int sv[2]; int sndbuf=2048; size_t total=0,i; unsigned char *sent,*rcv; size_t got;
	socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
	set_nonblock(sv[0]);
	setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
	sent = malloc(400000);
	for(i=0;i<400;i++){
		size_t len = 800 + (i%200);
		pat(sent+total, len, (unsigned)(i+1));
		sendworker_send(sv[0], sent+total, len);  // floods past SO_SNDBUF -> EAGAIN in worker
		total += len;
	}
	// now drain slowly; worker must retry the backlog and deliver everything
	rcv = malloc(total);
	got = read_n(sv[1], rcv, total, 5000);
	{ int ok = (got==total) && (memcmp(sent, rcv, total)==0);
	  printf("2. backpressure no loss/dup (%zuB)       : %s (got %zu)\n", total, ok?"ok":"FAIL", got);
	  fails += !ok; }
	free(sent); free(rcv); close(sv[0]); close(sv[1]);
}

// Test 3: release while data may be in flight must not crash/hang.
static void t_release(void)
{
	int sv[2]; int i;
	for(i=0;i<50;i++){
		unsigned char tmp[512];
		socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
		set_nonblock(sv[0]);
		pat(tmp,sizeof tmp,(unsigned)i);
		sendworker_send(sv[0], tmp, sizeof tmp);
		sendworker_send(sv[0], tmp, sizeof tmp);
		sendworker_release(sv[0]);   // must return promptly, no UAF
		sendworker_reset(sv[0]);
		close(sv[0]); close(sv[1]);
	}
	printf("3. release+reset x50 (no crash/hang)     : ok\n");
}

// Test 4: stress across many fds concurrently.
static void t_many(void)
{
	enum { NF = 40 };
	int sv[NF][2]; size_t tot[NF]; unsigned char *snt[NF]; int f,i; int ok=1;
	for(f=0;f<NF;f++){
		socketpair(AF_UNIX, SOCK_STREAM, 0, sv[f]);
		set_nonblock(sv[f][0]);
		snt[f]=malloc(60000); tot[f]=0;
	}
	for(i=0;i<200;i++) for(f=0;f<NF;f++){
		size_t len = 50 + ((i*13+f)%250);
		pat(snt[f]+tot[f], len, (unsigned)(i*NF+f));
		sendworker_send(sv[f][0], snt[f]+tot[f], len);
		tot[f]+=len;
	}
	for(f=0;f<NF;f++){
		unsigned char *r=malloc(tot[f]);
		size_t got=read_n(sv[f][1], r, tot[f], 5000);
		if(got!=tot[f] || memcmp(snt[f],r,tot[f])!=0) ok=0;
		free(r); free(snt[f]); close(sv[f][0]); close(sv[f][1]);
	}
	printf("4. %d concurrent fds integrity          : %s\n", NF, ok?"ok":"FAIL");
	fails += !ok;
}

// elapsed-ms helper for the timing tests
static long ms_since(struct timespec t0)
{
	struct timespec t1; clock_gettime(CLOCK_MONOTONIC, &t1);
	return (t1.tv_sec - t0.tv_sec)*1000L + (t1.tv_nsec - t0.tv_nsec)/1000000L;
}

// Test 5: with a coalesce window, a lone sub-segment packet is HELD for ~the
//         window (not sent immediately) but still arrives byte-exact afterwards.
static void t_window(void)
{
	int sv[2]; unsigned char msg[64], rcv[64]; int win = 80; struct timespec t0;
	socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
	set_nonblock(sv[0]);
	sendworker_set_coalesce(win);
	pat(msg, sizeof msg, 123u);
	clock_gettime(CLOCK_MONOTONIC, &t0);
	sendworker_send(sv[0], msg, sizeof msg);
	// a fraction into the window: nothing should have arrived yet
	{ size_t early = read_n(sv[1], rcv, sizeof msg, win/4);
	  int ok = (early == 0);
	  printf("5. sub-seg packet held for window (%dms): %s (early %zu)\n", win, ok?"ok":"FAIL", early);
	  fails += !ok; }
	// well past it: must arrive, byte-exact, and not before the window
	{ size_t got = read_n(sv[1], rcv, sizeof msg, win*5); long dt = ms_since(t0);
	  int ok = (got==sizeof msg) && (memcmp(msg,rcv,sizeof msg)==0) && (dt >= win/2);
	  printf("   ...then flushed after ~%ldms          : %s (got %zu)\n", dt, ok?"ok":"FAIL", got);
	  fails += !ok; }
	sendworker_set_coalesce(0);
	close(sv[0]); close(sv[1]);
}

// Test 6: a bulk packet (>= ~1 TCP segment) is sent IMMEDIATELY despite the
//         window, so map-entry/spawn bursts are never throttled (the regression
//         that the old timer-based coalescing caused).
static void t_window_bulk(void)
{
	int sv[2]; unsigned char *msg, *rcv; size_t len = 2000; int win = 300; struct timespec t0;
	socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
	set_nonblock(sv[0]);
	sendworker_set_coalesce(win);
	msg = malloc(len); rcv = malloc(len);
	pat(msg, len, 77u);
	clock_gettime(CLOCK_MONOTONIC, &t0);
	sendworker_send(sv[0], msg, len);
	{ size_t got = read_n(sv[1], rcv, len, win); long dt = ms_since(t0);
	  int ok = (got==len) && (memcmp(msg,rcv,len)==0) && (dt < win/2);
	  printf("6. bulk packet bypasses window (%dms)  : %s (got %zu, %ldms)\n", win, ok?"ok":"FAIL", got, dt);
	  fails += !ok; }
	sendworker_set_coalesce(0);
	free(msg); free(rcv); close(sv[0]); close(sv[1]);
}

// Test 7 [perf 5a]: mixed small (pooled, <= SW_SLAB) and large (> SW_SLAB, never
// pooled) chunks across many fds, under whatever pool mode is currently set. Every
// byte must still arrive exactly once, in order — proves the recycling pool and the
// large-chunk bypass both preserve integrity.
static void t_pool_mix(const char *tag)
{
	enum { NF = 16 };
	int sv[NF][2]; size_t tot[NF]; unsigned char *snt[NF]; int f,i; int ok=1;
	for(f=0;f<NF;f++){
		socketpair(AF_UNIX, SOCK_STREAM, 0, sv[f]);
		set_nonblock(sv[f][0]);
		snt[f]=malloc(2000000); tot[f]=0;
	}
	for(i=0;i<150;i++) for(f=0;f<NF;f++){
		// every 10th is a large (> 4096B SW_SLAB) chunk -> malloc/free bypass; the
		// rest are small -> recycling-pool path.
		size_t len = (i%10==0) ? (5000 + ((size_t)(i*31+f)%4000)) : (1 + ((size_t)(i*17+f)%600));
		pat(snt[f]+tot[f], len, (unsigned)(i*NF+f+1));
		sendworker_send(sv[f][0], snt[f]+tot[f], len);
		tot[f]+=len;
	}
	for(f=0;f<NF;f++){
		unsigned char *r=malloc(tot[f]);
		size_t got=read_n(sv[f][1], r, tot[f], 6000);
		if(got!=tot[f] || memcmp(snt[f],r,tot[f])!=0) ok=0;
		free(r); free(snt[f]); close(sv[f][0]); close(sv[f][1]);
	}
	printf("7. pool mix small+large [%-9s]      : %s\n", tag, ok?"ok":"FAIL");
	fails += !ok;
}


// Test: the unsent backlog of one fd is capped (SW_QUEUE_MAX): a peer that never reads gets sendworker_send() = -1
// once ~2 MB wait (the caller closes it); a peer that reads is never refused however much goes through, and a
// released fd starts again from 0.
static void t_cap(void)
{
	int sv[2]; int sndbuf = 4096; size_t pushed = 0; int refused = 0;
	unsigned char *buf = malloc(4096);
	memset(buf, 0x5a, 4096);
	socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
	sendworker_reset(sv[0]);                       // as create_session does: the fd number may be a released one
	set_nonblock(sv[0]);
	setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
	while( pushed < 8u*1024*1024 ) {               // nobody reads sv[1]
		if( sendworker_send(sv[0], buf, 4096) < 0 ) { refused = 1; break; }
		pushed += 4096;
	}
	{ int ok = refused && pushed >= 2u*1024*1024 && pushed < 3u*1024*1024;
	  printf("cap: a peer that never reads is refused   : %s (after %zu bytes)\n", ok?"ok":"FAIL", pushed);
	  fails += !ok; }
	sendworker_release(sv[0]);
	close(sv[0]); close(sv[1]);
	sendworker_reset(sv[0]);                       // leave the fd number clean for the next test

	{   // a reading peer: 12 MB through a small buffer, read as it comes - never refused
		int r[2]; size_t total = 0, got = 0; int bad = 0; unsigned char *rb = malloc(65536);
		socketpair(AF_UNIX, SOCK_STREAM, 0, r);
		set_nonblock(r[0]);
		setsockopt(r[0], SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
		sendworker_reset(r[0]);                    // the fd number may be the one just released
		while( total < 12u*1024*1024 && !bad ) {
			if( sendworker_send(r[0], buf, 4096) < 0 ) bad = 1;
			total += 4096;
			while( total - got > 1024*1024 ) {     // keep the backlog under 1 MB by reading
				size_t k = read_n(r[1], rb, 65536 < total - got ? 65536 : total - got, 2000);
				if( k == 0 ) { bad = 1; break; }
				got += k;
			}
		}
		while( !bad && got < total ) {
			size_t k = read_n(r[1], rb, 65536 < total - got ? 65536 : total - got, 2000);
			if( k == 0 ) break;
			got += k;
		}
		{ int ok = !bad && got == total;
		  printf("cap: a reading peer is never refused (12MB): %s (sent %zu, read %zu)\n", ok?"ok":"FAIL", total, got);
		  fails += !ok; }
		sendworker_release(r[0]);
		close(r[0]); close(r[1]); free(rb);
		sendworker_reset(r[0]);
	}
	free(buf);
}

// Test: the number of threads changes while packets flow - nothing lost, nothing reordered, no fd left behind
static volatile int t_flip_stop;
static void *t_flipper_reader(void *arg)
{
	int *fds = arg, i, bad = 0, left = 32; unsigned want[32] = {0}; static unsigned char part[32][4]; int np[32] = {0};
	while( left > 0 && !bad )
		for( i = 0; i < 32; i++ ) {
			unsigned char b[8192]; ssize_t n, k;
			if( fds[i] < 0 ) continue;
			n = recv(fds[i], b, sizeof b, MSG_DONTWAIT);
			if( n == 0 ) { fds[i] = -1; left--; continue; }
			for( k = 0; k < n; k++ ) {
				part[i][np[i]++] = b[k];
				if( np[i] == 4 ) { unsigned v; memcpy(&v, part[i], 4); np[i] = 0; if( v != want[i]++ ) bad = 1; }
			}
		}
	for( i = 0; i < 32; i++ ) if( want[i] != 20000 ) bad = 1;
	return (void*)(long)bad;
}
static void t_flip(void)
{
	int sv[32][2], rd[32], i; unsigned n; pthread_t t; void *bad;
	for( i = 0; i < 32; i++ ) { socketpair(AF_UNIX, SOCK_STREAM, 0, sv[i]); set_nonblock(sv[i][0]); sendworker_reset(sv[i][0]); rd[i] = sv[i][1]; }
	pthread_create(&t, NULL, t_flipper_reader, rd);
	for( n = 0; n < 20000; n++ ) {
		if( n % 100 == 0 ) sendworker_set_threads(1 + (n / 100 * 7) % 5);
		for( i = 0; i < 32; i++ ) sendworker_send(sv[i][0], (unsigned char*)&n, 4);
	}
	for( i = 0; i < 32; i++ ) {
		int w; for( w = 0; w < 5000 && sendworker_qbytes(sv[i][0]); w++ ) usleep(1000);
		sendworker_release(sv[i][0]); shutdown(sv[i][0], SHUT_WR);
	}
	pthread_join(t, &bad);
	for( i = 0; i < 32; i++ ) { close(sv[i][0]); close(sv[i][1]); sendworker_reset(sv[i][0]); }
	if( bad ) fails++;
	printf("8. 1-5 threads, changing 200 times      : %s\n", bad ? "FAIL" : "ok");
}

static void t_decide(void)
{
	int hi = 0, lo = 0, n = 1, i, ok = 1;
#define STEP(load, sec) for( i = 0; i < (sec); i++ ) n = sendworker_decide(n, 4, load, &hi, &lo)
	STEP(79, 100); ok &= n == 1;
	STEP(85, 2); STEP(50, 1); STEP(85, 2); ok &= n == 1;  // not 3 s in a row
	STEP(85, 1); ok &= n == 2;
	STEP(42, 300); ok &= n == 2;                          // what 85 % became on two threads: stays
	STEP(38, 300); ok &= n == 2;                          // one thread would get 76 %
	STEP(34, 59); ok &= n == 2; STEP(34, 1); ok &= n == 1;
	STEP(95, 3); ok &= n == 2; STEP(95, 3); ok &= n == 3; STEP(95, 30); ok &= n == 4; // max
	STEP(40, 60); ok &= n == 3; STEP(0, 1000); ok &= n == 1;
	n = 3; hi = lo = 0; for( i = 0; i < 5; i++ ) n = sendworker_decide(n, 1, 95, &hi, &lo); ok &= n == 1; // max lowered
	if( !ok ) fails++;
	printf("9. when a thread is added or removed    : %s\n", ok ? "ok" : "FAIL");
}

int main(void)
{
	signal(SIGPIPE, SIG_IGN);  // a closed peer must not kill us (the server ignores it too)
	sendworker_init();

	int win[2] = { 0, 10 }, pass;
	for( pass = 0; pass < 2; pass++ ) {
		sendworker_set_coalesce(win[pass]);  // 0 = off, >0 = flush window in ms
		printf("--- coalesce_ms=%d ---\n", win[pass]);
		t_order();
		t_backpressure();
		t_release();
		t_many();
	}

	printf("--- backlog cap ---\n");
	sendworker_set_coalesce(10);
	t_cap();
	sendworker_set_coalesce(0);
	t_cap();

	printf("--- timing ---\n");
	t_window();
	t_window_bulk();

	// [perf 5a] recycling pool A/B + the large-chunk bypass; also flip the pool mode
	// across calls so chunks allocated in one mode are freed in the other (parity).
	printf("--- pool A/B ---\n");
	sendworker_set_coalesce(0);
	sendworker_set_pool(1); t_pool_mix("pool on");
	sendworker_set_pool(0); t_pool_mix("pool off");
	sendworker_set_pool(1); t_order(); sendworker_set_pool(0); t_many();
	sendworker_set_pool(1); t_pool_mix("toggled");

	printf("--- threads ---\n");
	t_decide();
	for( pass = 0; pass < 2; pass++ ) {
		sendworker_set_coalesce(win[pass]);
		t_flip();
		sendworker_set_threads(4); t_order(); t_backpressure(); t_release(); t_many(); t_cap();
	}
	t_window();

	sendworker_final();
	printf(fails ? "\nFAILED\n" : "\nALL PASSED\n");
	return fails;
}
