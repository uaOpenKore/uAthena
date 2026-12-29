// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#ifndef	_SOCKET_H_
#define _SOCKET_H_

#ifndef _CBASETYPES_H_
#include "../common/cbasetypes.h"
#endif

#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>

#include <time.h>

// Maximum socket fd the server can hold. Replaces the old FD_SETSIZE (1024)
// ceiling that select() imposed; with epoll the limit is just this array size
// (and the OS open-file limit, which socket_init raises via setrlimit).
#define SOCKET_MAX 32768


// socket I/O macros
#define RFIFOHEAD(fd)
// Also for fd 0, the "vacuum" of map-server players whose client is gone (prevent_logout, autotrade): what is
// written there is never sent, but it is written, so its buffer must fit the largest packet (a storage list
// chunk is 18 KB; it used to overrun the 16 KB buffer into the next memory block).
#define WFIFOHEAD(fd, size) do{ if( session[fd]->wdata_size + (size) > session[fd]->max_wdata ) realloc_writefifo(fd, size); }while(0)
#define RFIFOP(fd,pos) (session[fd]->rdata + session[fd]->rdata_pos + (pos))
#define WFIFOP(fd,pos) (session[fd]->wdata + session[fd]->wdata_size + (pos))

// Unaligned-safe 16/32-bit field access for packet buffers. Reading/writing a
// member of a __packed__ struct is well-defined for ANY address (the member has
// alignment 1), unlike *(uint16*)ptr which is undefined behaviour on a
// misaligned address. It stays an lvalue and compiles to the same instruction on
// x86, while being correct on strict-alignment CPUs (ARM/MIPS/SPARC) too.
struct s_unaligned_u16 { uint16 v; } __attribute__((packed));
struct s_unaligned_u32 { uint32 v; } __attribute__((packed));

#define RFIFOB(fd,pos) (*(uint8*)RFIFOP(fd,pos))
#define WFIFOB(fd,pos) (*(uint8*)WFIFOP(fd,pos))
#define RFIFOW(fd,pos) (((struct s_unaligned_u16*)RFIFOP(fd,pos))->v)
#define WFIFOW(fd,pos) (((struct s_unaligned_u16*)WFIFOP(fd,pos))->v)
#define RFIFOL(fd,pos) (((struct s_unaligned_u32*)RFIFOP(fd,pos))->v)
#define WFIFOL(fd,pos) (((struct s_unaligned_u32*)WFIFOP(fd,pos))->v)
#define RFIFOSPACE(fd) (session[fd]->max_rdata - session[fd]->rdata_size)
#define WFIFOSPACE(fd) (session[fd]->max_wdata - session[fd]->wdata_size)

#define RFIFOREST(fd)  (session[fd]->eof ? 0 : session[fd]->rdata_size - session[fd]->rdata_pos)
#define RFIFOFLUSH(fd) \
	do { \
		if(session[fd]->rdata_size == session[fd]->rdata_pos){ \
			session[fd]->rdata_size = session[fd]->rdata_pos = 0; \
		} else { \
			session[fd]->rdata_size -= session[fd]->rdata_pos; \
			memmove(session[fd]->rdata, session[fd]->rdata+session[fd]->rdata_pos, session[fd]->rdata_size); \
			session[fd]->rdata_pos = 0; \
		} \
	} while(0)

// buffer I/O macros
#define RBUFP(p,pos) (((uint8*)(p)) + (pos))
#define RBUFB(p,pos) (*(uint8*)RBUFP((p),(pos)))
#define RBUFW(p,pos) (((struct s_unaligned_u16*)RBUFP((p),(pos)))->v)
#define RBUFL(p,pos) (((struct s_unaligned_u32*)RBUFP((p),(pos)))->v)

#define WBUFP(p,pos) (((uint8*)(p)) + (pos))
#define WBUFB(p,pos) (*(uint8*)WBUFP((p),(pos)))
#define WBUFW(p,pos) (((struct s_unaligned_u16*)WBUFP((p),(pos)))->v)
#define WBUFL(p,pos) (((struct s_unaligned_u32*)WBUFP((p),(pos)))->v)

#define TOB(n) ((uint8)((n)&UINT8_MAX))
#define TOW(n) ((uint16)((n)&UINT16_MAX))
#define TOL(n) ((uint32)((n)&UINT32_MAX))


// Struct declaration
typedef int (*RecvFunc)(int fd);
typedef int (*SendFunc)(int fd);
typedef int (*ParseFunc)(int fd);

// [dc-log] Reason a client session closed, for diagnosing player disconnects. Set at the point the
// cause becomes known (idle sweep, recv/send error, quit packet); logged once in set_eof for real
// DROPS. Clean quits (player chose to leave) are excluded so the log shows only unexpected drops.
enum socket_dc_reason {
	SDC_UNKNOWN = 0,     // server-initiated kick / unclassified
	SDC_CLEAN_QUIT,      // client asked to quit or returned to char-select -- NOT a drop (excluded)
	SDC_IDLE_TIMEOUT,    // no data received for stall_time seconds
	SDC_PEER_CLOSE,      // TCP closed by the remote end (recv == 0): alt-F4 / client crash / NAT drop
	SDC_RECV_ERROR,      // recv() socket error
	SDC_SEND_ERROR,      // send() socket error
	SDC_INVALID_PACKET,  // oversized / unparseable packet -> closed
	// [dc-log] Closes decided by the server (ТЗ «разрывы связи» п.11). Each call site tags its own
	// reason before closing, so none of them is logged as "unknown" any more.
	SDC_SERVER_KICK,     // 0x81 auth refusal / kick sent to the client (the code goes to dc_code)
	SDC_GM_KICK,         // @kick by a GM
	SDC_ACCOUNT_CHANGE,  // account deleted / sex or status changed by the login-server
	SDC_BAN,             // account banned
	SDC_HACK_CHECK,      // bot / forged-packet checks
	SDC_NPC_ERROR,       // NPC shop sale error
	SDC_TIMEOUT,         // clif_timedout: the account timed out
	SDC_REJECTED,        // refused at connect, before authentication (client version, bad ids)
	SDC_SERVER_CLOSE,    // any other close decided by the server (clif_setwaitclose without a reason)
	SDC_SEND_BACKLOG,    // the client does not read: over SW_QUEUE_MAX bytes waiting to be sent
	SDC_PACKET_FLOOD,    // the client sent more packets per second than packet_flood_limit
};

struct socket_data {
	unsigned char eof;
	unsigned char disconnect_reason; // [dc-log] enum socket_dc_reason; why this session closed
	unsigned char dc_code; // [dc-log] 0x81 code sent to the client before closing, +1 (0 = none sent)
	unsigned char *rdata, *wdata;
	size_t max_rdata, max_wdata;
	size_t rdata_size, wdata_size;
	size_t rdata_pos;
	time_t rdata_tick; // time of last receive (for detecting timeouts)
	uint32 client_addr; // remote client address (zero for s2s connections)
	void* session_data;
	RecvFunc func_recv;
	SendFunc func_send;
	ParseFunc func_parse;
	unsigned char in_shortlist; // already queued in the send shortlist (dedup)
	unsigned char in_parselist; // [perf] already queued in the recv parse shortlist (dedup)
	unsigned int last_send_tick; // [perf] gettick() of last flush, for send coalescing
	t_tick flood_tick; unsigned int flood_count; // [flood] packets parsed in the second that began at flood_tick
	unsigned short flood_id[8], flood_n[8]; // [flood] the packet ids of that second and how many of each (for the log)
	uint32 conn_serial; // number of this connection, never 0 and not reused for ~4e9 connections (the fd and this
	                    // block are): a delayed close keyed on it cannot hit the next connection on the same fd
};


// Data prototype declaration

extern struct socket_data* session[SOCKET_MAX];

extern int fd_max;

extern time_t last_tick;
extern time_t stall_time;
extern int socket_log_disconnects; // [dc-log] 1 = log unexpected client DROPS (set on by the map-server)

extern int socket_send_coalesce_ms; // [perf] send coalescing window (ms); 0 disables
extern int socket_async_send;       // [perf] 1 = client send() runs on the send worker thread
extern int socket_sndbuf_size;      // [perf] >0 = SO_SNDBUF bytes per socket (0 = kernel default)
extern int recv_parse_shortlist;    // [perf] 1 = parse only fds that received data (vs scan all fds)

//////////////////////////////////
// some checking on sockets
extern int session_isValid(int fd);
extern int session_isActive(int fd);
//////////////////////////////////

// [dc-log] Tag a session with why it is about to close (see enum socket_dc_reason). Callers that
// know the cause (e.g. clif's quit-packet handler = SDC_CLEAN_QUIT) call this before set_eof so the
// drop log can classify it. A no-op on invalid fds.
void socket_set_disconnect_reason(int fd, int reason);
// [dc-log] Record the 0x81 code sent to the client, shown in the DROP line. First one wins.
void socket_set_disconnect_code(int fd, int code);

// Function prototype declaration

int make_listen_bind(uint32 ip, uint16 port);
int make_connection(uint32 ip, uint16 port);
int realloc_fifo(int fd, unsigned int rfifo_size, unsigned int wfifo_size);
int realloc_writefifo(int fd, size_t addition);
int WFIFOSET(int fd, int len);

// [metrics] (core.c's LOOPMETRIC)
extern unsigned int socket_last_wait_ms;
extern unsigned int socket_last_drain_ms; // [stallmetric] how long the last round's rx_drain took
void socket_metric_stats(int *sessions, size_t *send_total, size_t *send_max, int *send_max_fd);
int RFIFOSKIP(int fd, int len);

int do_sendrecv(int next);
int do_parsepacket(void);
void do_close(int fd);

// [wakeup] Wake the main loop when a worker's eventfd becomes readable and run on_ready(fd) in do_parsepacket.
int socket_watch_fd(int fd, ParseFunc on_ready);
time_t socket_now(void);			// [rx] socket_clock(): the scale of rdata_tick
void socket_parse_mark(int fd);	// [rx] parse fd this round
extern size_t rfifo_size;
void socket_unwatch_fd(int fd);
void socket_init(void);
void socket_final(void);

extern void flush_fifo(int fd);
extern void flush_fifos(void);
extern void set_nonblocking(int fd, int yes);

void set_defaultparse(ParseFunc defaultparse);

// hostname/ip conversion functions
uint32 host2ip(const char* hostname);
const char* ip2str(uint32 ip, char ip_str[16]);
uint32 str2ip(const char* ip_str);
#define CONVIP(ip) (ip>>24)&0xFF,(ip>>16)&0xFF,(ip>>8)&0xFF,(ip>>0)&0xFF
uint16 ntows(uint16 netshort);

int socket_getips(uint32* ips, int max);

extern uint32 addr_[16];   // ip addresses of local host (host byte order)
extern int naddr_;   // # of ip addresses

// [s2s] May a server-to-server login (map->char 0x2af8, char->login 0x2710) come from this address? Yes for
// loopback (127.0.0.0/8), this host's own addresses, and the entries of `allow` ("a.b.c.d" or "a.b.c.d/nn",
// comma/space separated, "" = none). Any other host is refused even with the right userid/passwd.
bool socket_s2s_ip_allowed(uint32 ip, const char* allow);
// That login was right: from now on the connection is a link between servers (client_addr 0), not a client's: it is not
// closed because much waits to be sent on it. Call it before the answer is written.
void socket_set_s2s(int fd);

void set_eof(int fd);

/// Use a shortlist of sockets instead of iterating all sessions for sockets
/// that have data to send or need eof handling.
/// Adapted to use a static array instead of a linked list.
///
/// @author Buuyo-tama
#define SEND_SHORTLIST

#ifdef SEND_SHORTLIST
struct send_shortlist_node {
	struct send_shortlist_node *next; // Next node in the linked list
	struct send_shortlist_node *prev; // Previous node in the linked list
	int fd; // FD that needs sending.
};

// Add a fd to the shortlist so that it'll be recognized as a fd that needs
// sending done on it.
void send_shortlist_add_fd(int fd);

// [multicore] Which core may parse the packets of this connection; -1 = only the main loop, while no other core runs.
extern int (*socket_core_hook)(int fd);
#define SOCKET_SIDE (SOCKET_MAX - 16) // sessions without a socket: what a core writes to the char-server meanwhile
/// The one of this core.
int socket_side(void);
/// Copies it to connection `to`, over = nobody is writing into it any more. Only while no other core runs.
void socket_side_flush(int core, int to, bool over);
// Do pending network sends (and eof handling) from the shortlist.
void send_shortlist_do_sends();
#endif

#endif /* _SOCKET_H_ */
