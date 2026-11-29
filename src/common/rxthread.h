// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

// [rx] Receive thread for client sessions (S. 2026-11-29; design: map-rx-thread-design.md).
//
// The thread owns recv() of the sessions attached to it, cuts the stream into whole packets through a framing
// callback the protocol layer registers (clif_rx_frame), drops what is invalid and counts the flood limit. The main
// thread takes the whole packets into the session's rdata (rx_drain at the start of do_parsepacket) and runs the
// packet handlers as before. Everything that changes game state stays on the main thread.
//
// Rules (see the design): the thread never touches session[], RFIFO*/WFIFO*, last_tick, gettick*() or game data;
// a slot is only read or written under its lock; the lock order is slot -> ready list; nothing foreign (logs,
// set_eof, handlers) runs under a lock.

#ifndef _RXTHREAD_H_
#define _RXTHREAD_H_

#include "cbasetypes.h"

enum rx_event_type {
	RXE_NONE = 0,
	RXE_EOF,            // the peer closed
	RXE_RECV_ERROR,     // recv() failed
	RXE_BAD_VERSION,    // not logged in, and no client version knows this login packet (code = guess error)
	RXE_BAD_LENGTH,     // variable-length packet with an impossible length (code = the length)
	RXE_FLOOD,          // over the packet flood limit in one second (ids = the packets of that second)
	RXE_UNPARSEABLE,    // the buffer is full and holds no whole packet
	RXE_UNKNOWN_PACKET, // a packet id the client's version does not have: the buffer is dropped, the session lives
	RXE_NOMEM,          // no memory for the session's buffers
};

struct rx_event {
	int type;              // rx_event_type
	int code;
	uint16 cmd;
	int packet_ver;
	uint8 head[16];        // the first bytes at the point of the error, for the attack log
	uint8 head_n;
	uint32 waiting;        // bytes that were waiting at that point
	char ids[160];         // RXE_FLOOD: " 0x0089 x120 0x007d x90 ..." like the old log line
};

// Flood window of one session (the fields clif_parse kept in socket_data).
struct rx_flood {
	t_tick tick;           // start of the second (rx clock, rx_now_ms)
	uint32 count;
	uint16 id[8], n[8];
};

// Framing callback, called by the receive thread with the slot locked. buf/len: the bytes not cut yet.
// *packet_ver: the session's version (-1 = not known yet: the callback may set it from the login packet).
// Returns >0: a whole packet of that many bytes starts at buf; 0: wait for more bytes; <0: *ev is filled.
typedef int (*rx_frame_fn)(const unsigned char* buf, uint32 len, int* packet_ver, struct rx_flood* fl, t_tick now_ms,
	struct rx_event* ev);
// Main thread, without locks: apply an event the thread found (logs, the 0x6a reply, set_eof...).
typedef void (*rx_event_fn)(int fd, const struct rx_event* ev);
// Main thread, without locks: a session's reading was paused (its queue over the limit) - the [RXFLOOD] line.
typedef void (*rx_note_fn)(int fd, uint32 queued_bytes);

#ifndef MINICORE
// takes_parse: sessions created with this func_parse (clif_parse) are attached to the thread.
int  rx_init(void* takes_parse, rx_frame_fn frame, rx_event_fn on_event, rx_note_fn on_pause, int debug);
int  rx_takes(void* parse);
void rx_final(void);
int  rx_enabled(void);
void rx_attach(int fd, uint32 serial);
void rx_detach(int fd);
int  rx_attached(int fd);
void rx_set_packetver(int fd, int ver);
int  rx_get_packetver(int fd);
void rx_drain(void);
t_tick rx_now_ms(void);
#else
static inline int  rx_enabled(void) { return 0; }
static inline int  rx_takes(void* parse) { (void)parse; return 0; }
static inline void rx_attach(int fd, uint32 serial) { (void)fd; (void)serial; }
static inline void rx_detach(int fd) { (void)fd; }
static inline int  rx_attached(int fd) { (void)fd; return 0; }
static inline void rx_drain(void) { }
#endif

#endif /* _RXTHREAD_H_ */
