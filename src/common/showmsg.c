// Copyright (c) Athena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#include "../common/cbasetypes.h"
#include "../common/utils.h"
#include "showmsg.h"

#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>
#include <stdlib.h> // atexit

#include <unistd.h>
#include <pthread.h>
#include <signal.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>

#ifdef DEBUGLOGMAP
	#define DEBUGLOGPATH "log/map-server.log"
#else
	#ifdef DEBUGLOGCHAR
		#define DEBUGLOGPATH "log/char-server.log"
	#else
		#ifdef DEBUGLOGLOGIN
			#define DEBUGLOGPATH "log/login-server.log"
		#endif
	#endif
#endif

///////////////////////////////////////////////////////////////////////////////
/// behavioral parameter.
/// when redirecting output:
/// if true prints escape sequences
/// if false removes the escape sequences
int stdout_with_ansisequence = 0;

int msg_silent = 0; //Specifies how silent the console is.

///////////////////////////////////////////////////////////////////////////////
/// static/dynamic buffer for the messages

#define SBUF_SIZE 2048 // never put less that what's required for the debug message

#define NEWBUF(buf)				\
	struct {					\
		char s_[SBUF_SIZE];		\
		struct StringBuf *d_;	\
		char *v_;				\
		int l_;					\
	} buf ={"",NULL,NULL,0};	\
//define NEWBUF

// The static buffer try formats from a copy of `args`: a message that does not fit is formatted again from
// `args` itself (vsnprintf uses up the va_list it is given; reusing it printed garbage arguments, or crashed
// on a %s, for every message of 2048 bytes or more - e.g. a long SQL statement in a ShowDebug).
#define BUFVPRINTF(buf,fmt,args)						\
	{													\
		va_list args_try_;								\
		va_copy(args_try_, args);						\
		buf.l_ = vsnprintf(buf.s_, SBUF_SIZE, fmt, args_try_);	\
		va_end(args_try_);								\
	}													\
	if( buf.l_ >= 0 && buf.l_ < SBUF_SIZE )				\
	{/* static buffer */								\
		buf.v_ = buf.s_;								\
	}													\
	else												\
	{/* dynamic buffer */								\
		buf.d_ = StringBuf_Malloc();					\
		buf.l_ = StringBuf_Vprintf(buf.d_, fmt, args);	\
		buf.v_ = StringBuf_Value(buf.d_);				\
		ShowDebug("showmsg: dynamic buffer used, increase the static buffer size to %d or more.", buf.l_+1);\
	}													\
//define BUFVPRINTF

#define BUFVAL(buf) buf.v_
#define BUFLEN(buf) buf.l_

#define FREEBUF(buf)			\
	if( buf.d_ )				\
	{							\
		StringBuf_Free(buf.d_);	\
		buf.d_ = NULL;			\
	}							\
	buf.v_ = NULL;				\
//define FREEBUF

#define is_console(file) (0!=isatty(fileno(file)))


//#define VPRINTF	vprintf
//#define PRINTF	printf

#define is_console(file) (0!=isatty(fileno(file)))

//vprintf_without_ansiformats
int	VFPRINTF(FILE *file, const char *fmt, va_list argptr)
{
	char *p, *q;
	NEWBUF(tempbuf); // temporary buffer

	if(!fmt || !*fmt)
		return 0;

	if( is_console(file) || stdout_with_ansisequence )
	{
		vfprintf(file, fmt, argptr);
		return 0;
	}

	// Print everything to the buffer
	BUFVPRINTF(tempbuf,fmt,argptr);

	// start with processing
	p = BUFVAL(tempbuf);
	while ((q = strchr(p, 0x1b)) != NULL)
	{	// find the escape character
		fprintf(file, "%.*s", (int)(q-p), p); // write up to the escape
		if( q[1]!='[' )
		{	// write the escape char (whatever purpose it has)
			fprintf(file, "%.*s", 1, q);
			p=q+1;	//and start searching again
		}
		else
		{	// from here, we will skip the '\033['
			// we break at the first unprocessible position
			// assuming regular text is starting there

			// skip escape and bracket
			q=q+2;
			while(1)
			{
				if( ISDIGIT(*q) )
				{
					++q;
					// and next character
					continue;
				}
				else if( *q == ';' )
				{	// delimiter
					++q;
					// and next number
					continue;
				}
				else if( *q == 'm' )
				{	// \033[#;...;#m - Set Graphics Rendition (SGR)
					// set the attributes
				}
				else if( *q=='J' )
				{	// \033[#J - Erase Display (ED)
				}
				else if( *q=='K' )
				{	// \033[K  : clear line from actual position to end of the line
				}
				else if( *q == 'H' || *q == 'f' )
				{	// \033[#;#H - Cursor Position (CUP)
					// \033[#;#f - Horizontal & Vertical Position
				}
				else if( *q=='s' )
				{	// \033[s - Save Cursor Position (SCP)
				}
				else if( *q=='u' )
				{	// \033[u - Restore cursor position (RCP)
				}
				else if( *q == 'A' )
				{	// \033[#A - Cursor Up (CUU)
					// Moves the cursor UP # number of lines
				}
				else if( *q == 'B' )
				{	// \033[#B - Cursor Down (CUD)
					// Moves the cursor DOWN # number of lines
				}
				else if( *q == 'C' )
				{	// \033[#C - Cursor Forward (CUF)
					// Moves the cursor RIGHT # number of columns
				}
				else if( *q == 'D' )
				{	// \033[#D - Cursor Backward (CUB)
					// Moves the cursor LEFT # number of columns
				}
				else if( *q == 'E' )
				{	// \033[#E - Cursor Next Line (CNL)
					// Moves the cursor down the indicated # of rows, to column 1
				}
				else if( *q == 'F' )
				{	// \033[#F - Cursor Preceding Line (CPL)
					// Moves the cursor up the indicated # of rows, to column 1.
				}
				else if( *q == 'G' )
				{	// \033[#G - Cursor Horizontal Absolute (CHA)
					// Moves the cursor to indicated column in current row.
				}
				else if( *q == 'L' || *q == 'M' || *q == '@' || *q == 'P')
				{	// not implemented, just skip
				}
				else
				{	// no number nor valid sequencer
					// something is fishy, we break and give the current char free
					--q;
				}
				// skip the sequencer and search again
				p = q+1;
				break;
			}// end while
		}
	}
	if (*p)	// write the rest of the buffer
		fprintf(file, "%s", p);
	FREEBUF(tempbuf);
	return 0;
}
int	FPRINTF(FILE *file, const char *fmt, ...)
{
	int ret;
	va_list argptr;
	va_start(argptr, fmt);
	ret = VFPRINTF(file,fmt,argptr);
	va_end(argptr);
	return ret;
}

#define FFLUSH fflush

#define STDOUT stdout
#define STDERR stderr











///////////////////////////////////////////////////////////////////////////////
/// [conasync] Console output off the main loop (S. 2026-11-28). The servers' stdout/stderr go to log files; a write()
/// there blocks while the kernel throttles dirty pages (prod 28.11 11:18: the map-server stood 1.4 s in its parse
/// phase, no DB involved). showmsg_async_start() puts a pipe under fd 1 and 2: everything printed (Show*, the old
/// printf progress bars, libraries) lands in the pipe; a reader thread empties it into memory at once, a writer
/// thread puts it in the real files. The main loop only ever writes to a pipe that is being emptied.
/// A crash (SIGSEGV...) writes what is still queued or in the pipe before the core dump; exit() drains it (atexit).
/// Raw malloc/free: these threads must not use the memory manager.

#define CONASYNC_MAX_BYTES (64 * 1024 * 1024) // beyond this queued, new output is dropped (and counted)

struct conasync_chunk {
	struct conasync_chunk* next;
	int fd;			// the real descriptor it goes to
	size_t len;
	char data[1];
};

static pthread_mutex_t conasync_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t conasync_cond = PTHREAD_COND_INITIALIZER;
static struct conasync_chunk* conasync_head = NULL;
static struct conasync_chunk* conasync_tail = NULL;
static size_t conasync_bytes = 0;
static unsigned long conasync_dropped = 0;
static int conasync_running = 0, conasync_eof = 0;
static int conasync_real[2] = { -1, -1 };	// the original stdout / stderr
static int conasync_pipe[2] = { -1, -1 };	// read ends of the stdout / stderr pipes
static pthread_t conasync_reader_tid, conasync_writer_tid;

static void conasync_write(int fd, const char* p, size_t n)
{
	while (n > 0) {
		ssize_t w = write(fd, p, n);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			break;
		p += w; n -= (size_t)w;
	}
}

static void conasync_queue(int fd, const char* data, size_t len)
{
	struct conasync_chunk* c = (struct conasync_chunk*)malloc(sizeof(*c) + len);
	pthread_mutex_lock(&conasync_mutex);
	if (c == NULL || conasync_bytes + len > CONASYNC_MAX_BYTES) {
		conasync_dropped++;
		pthread_mutex_unlock(&conasync_mutex);
		free(c);
		return;
	}
	c->next = NULL; c->fd = fd; c->len = len;
	memcpy(c->data, data, len);
	if (conasync_tail) conasync_tail->next = c; else conasync_head = c;
	conasync_tail = c;
	conasync_bytes += len;
	pthread_cond_signal(&conasync_cond);
	pthread_mutex_unlock(&conasync_mutex);
}

// Empties both pipes as fast as they fill; ends when both are closed (showmsg_async_stop restores fd 1/2).
static void* conasync_reader(void* arg)
{
	char buf[65536];
	int open_n = 2;
	(void)arg;
	while (open_n > 0) {
		struct pollfd pf[2];
		int i, n = 0, idx[2];
		for (i = 0; i < 2; i++)
			if (conasync_pipe[i] >= 0) { pf[n].fd = conasync_pipe[i]; pf[n].events = POLLIN; idx[n++] = i; }
		if (poll(pf, n, -1) < 0) {
			if (errno == EINTR) continue;
			break;
		}
		for (i = 0; i < n; i++) {
			ssize_t r;
			if (!(pf[i].revents & (POLLIN | POLLHUP | POLLERR)))
				continue;
			r = read(pf[i].fd, buf, sizeof(buf));
			if (r > 0)
				conasync_queue(conasync_real[idx[i]], buf, (size_t)r);
			else if (r == 0 || (errno != EINTR && errno != EAGAIN)) {
				close(conasync_pipe[idx[i]]);
				conasync_pipe[idx[i]] = -1;
				open_n--;
			}
		}
	}
	pthread_mutex_lock(&conasync_mutex);
	conasync_eof = 1;
	pthread_cond_signal(&conasync_cond);
	pthread_mutex_unlock(&conasync_mutex);
	return NULL;
}

static void* conasync_writer(void* arg)
{
	(void)arg;
	for (;;) {
		struct conasync_chunk* batch;
		unsigned long dropped;
		pthread_mutex_lock(&conasync_mutex);
		while (conasync_head == NULL && !conasync_eof)
			pthread_cond_wait(&conasync_cond, &conasync_mutex);
		if (conasync_head == NULL) { // eof and nothing left
			pthread_mutex_unlock(&conasync_mutex);
			break;
		}
		batch = conasync_head;
		conasync_head = conasync_tail = NULL;
		conasync_bytes = 0;
		dropped = conasync_dropped;
		conasync_dropped = 0;
		pthread_mutex_unlock(&conasync_mutex);
		if (dropped) {
			char m[112];
			int n = snprintf(m, sizeof(m), "\n[Warning]: showmsg: the console queue was full, %lu pieces of output dropped.\n", dropped);
			conasync_write(conasync_real[1], m, (size_t)n);
		}
		while (batch) {
			struct conasync_chunk* next = batch->next;
			conasync_write(batch->fd, batch->data, batch->len);
			free(batch);
			batch = next;
		}
	}
	return NULL;
}

// Crash: what is queued, then what is still in the pipes, straight to the files (no locks: the crashing thread may
// hold one); then the default action (core dump).
static void conasync_crash(int sn)
{
	struct conasync_chunk* c;
	int i;
	fflush(stdout); fflush(stderr); // into the pipes (best effort)
	for (c = conasync_head; c != NULL; c = c->next)
		conasync_write(c->fd, c->data, c->len);
	for (i = 0; i < 2; i++) {
		char buf[4096];
		ssize_t r;
		if (conasync_pipe[i] < 0)
			continue;
		fcntl(conasync_pipe[i], F_SETFL, O_NONBLOCK);
		while ((r = read(conasync_pipe[i], buf, sizeof(buf))) > 0)
			conasync_write(conasync_real[i], buf, (size_t)r);
	}
	signal(sn, SIG_DFL);
	raise(sn);
}

void showmsg_async_stop(void)
{
	if (!conasync_running)
		return;
	conasync_running = 0;
	fflush(stdout);
	fflush(stderr);
	dup2(conasync_real[0], 1); // the pipes' write ends go: the reader sees their end
	dup2(conasync_real[1], 2);
	pthread_join(conasync_reader_tid, NULL);
	pthread_join(conasync_writer_tid, NULL);
	close(conasync_real[0]); close(conasync_real[1]);
	conasync_real[0] = conasync_real[1] = -1;
}

void showmsg_async_start(void)
{
	static const int crash_signals[] = { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT };
	int po[2], pe[2];
	size_t i;
	if (conasync_running)
		return;
	if (isatty(1) || isatty(2))
		return; // an interactive console: nothing to gain, and the colours/cursor codes need the tty itself
	fflush(stdout);
	fflush(stderr);
	if (pipe(po) != 0)
		return;
	if (pipe(pe) != 0) { close(po[0]); close(po[1]); return; }
	conasync_real[0] = dup(1);
	conasync_real[1] = dup(2);
	conasync_pipe[0] = po[0];
	conasync_pipe[1] = pe[0];
	conasync_eof = 0;
	fcntl(po[0], F_SETFD, FD_CLOEXEC); fcntl(pe[0], F_SETFD, FD_CLOEXEC);
	fcntl(conasync_real[0], F_SETFD, FD_CLOEXEC); fcntl(conasync_real[1], F_SETFD, FD_CLOEXEC);
	dup2(po[1], 1); dup2(pe[1], 2);
	close(po[1]); close(pe[1]);
	if (pthread_create(&conasync_writer_tid, NULL, conasync_writer, NULL) != 0 ||
		pthread_create(&conasync_reader_tid, NULL, conasync_reader, NULL) != 0) {
		// cannot run it: back to the files as before (a started writer ends on eof)
		dup2(conasync_real[0], 1); dup2(conasync_real[1], 2);
		pthread_mutex_lock(&conasync_mutex); conasync_eof = 1; pthread_cond_signal(&conasync_cond); pthread_mutex_unlock(&conasync_mutex);
		return;
	}
	conasync_running = 1;
	atexit(showmsg_async_stop);
	for (i = 0; i < sizeof(crash_signals) / sizeof(crash_signals[0]); i++) {
		struct sigaction sa;
		memset(&sa, 0, sizeof(sa));
		sa.sa_handler = conasync_crash;
		sa.sa_flags = SA_RESETHAND;
		sigaction(crash_signals[i], &sa, NULL);
	}
}

// Wait until the writer has put everything printed so far in the files (best effort: what is still in the pipe
// is read within milliseconds).
void showmsg_async_flush(void)
{
	int k;
	if (!conasync_running)
		return;
	fflush(stdout);
	fflush(stderr);
	for (k = 0; k < 200; k++) { // up to 2 s
		int empty;
		pthread_mutex_lock(&conasync_mutex);
		empty = conasync_head == NULL;
		pthread_mutex_unlock(&conasync_mutex);
		if (empty) break;
		usleep(10000);
	}
}

char timestamp_format[20] = ""; //For displaying Timestamps

// Optional sink for critical messages (see showmsg.h). NULL = disabled.
static void (*error_hook)(const char* msg) = NULL;
void showmsg_set_error_hook(void (*hook)(const char* msg)) { error_hook = hook; }

// by MC Cameri
int _vShowMessage(enum msg_type flag, const char *string, va_list ap)
{
	// _ShowMessage MUST be used instead of printf as of 10/24/2004.
	// Return: 0 = Successful, 1 = Failed.
//	int ret = 0;
	char prefix[100];
#if defined(DEBUGLOGMAP) || defined(DEBUGLOGCHAR) || defined(DEBUGLOGLOGIN)
	FILE *fp;
#endif

	if (!string || *string == '\0') {
		ShowError("Empty string passed to _vShowMessage().\n");
		return 1;
	}
	if ((flag == MSG_DEBUG && !SHOW_DEBUG_MSG) ||
	    (flag == MSG_INFORMATION && msg_silent&1) ||
	    (flag == MSG_STATUS && msg_silent&2) ||
	    (flag == MSG_NOTICE && msg_silent&4) ||
	    (flag == MSG_WARNING && msg_silent&8) ||
	    (flag == MSG_ERROR && msg_silent&16) ||
	    (flag == MSG_SQL && msg_silent&16))
		return 0; //Do not print it.

	if (timestamp_format[0])
	{	//Display time format. [Skotlex]
		time_t t = time(NULL);
		strftime(prefix, 80, timestamp_format, localtime(&t));
	} else prefix[0]='\0';

	switch (flag) {
		case MSG_NONE: // direct printf replacement
			break;
		case MSG_STATUS: //Bright Green (To inform about good things)
			strcat(prefix,CL_GREEN"[Status]"CL_RESET":");
			break;
		case MSG_SQL: //Bright Violet (For dumping out anything related with SQL) <- Actually, this is mostly used for SQL errors with the database, as successes can as well just be anything else... [Skotlex]
			strcat(prefix,CL_MAGENTA"[SQL]"CL_RESET":");
			break;
		case MSG_INFORMATION: //Bright White (Variable information)
			strcat(prefix,CL_WHITE"[Info]"CL_RESET":");
			break;
		case MSG_NOTICE: //Bright White (Less than a warning)
			strcat(prefix,CL_WHITE"[Notice]"CL_RESET":");
			break;
		case MSG_WARNING: //Bright Yellow
			strcat(prefix,CL_YELLOW"[Warning]"CL_RESET":");
			break;
		case MSG_DEBUG: //Bright Cyan, important stuff!
			strcat(prefix,CL_CYAN"[Debug]"CL_RESET":");
			break;
		case MSG_ERROR: //Bright Red  (Regular errors)
			strcat(prefix,CL_RED"[Error]"CL_RESET":");
			break;
		case MSG_FATALERROR: //Bright Red (Fatal errors, abort(); if possible)
			strcat(prefix,CL_RED"[Fatal Error]"CL_RESET":");
			break;
		default:
			ShowError("In function _vShowMessage() -> Invalid flag passed.\n");
			return 1;
	}

	if (flag == MSG_ERROR || flag == MSG_FATALERROR || flag == MSG_SQL)
	{	//Send Errors to StdErr [Skotlex]
		// Mirror the critical message to the optional hook (e.g. Discord relay). Snapshot the
		// args with va_copy FIRST, since VFPRINTF below consumes `ap`. A reentrancy guard keeps
		// a hook that itself logs an error from recursing forever.
		if (error_hook) {
			static int in_hook = 0;
			if (!in_hook) {
				va_list ap2;
				char ebuf[512];
				const char* tag = (flag == MSG_SQL) ? "SQL" : (flag == MSG_FATALERROR) ? "FATAL" : "ERROR";
				int n = snprintf(ebuf, sizeof(ebuf), "%s: ", tag);
				if (n < 0 || n > (int)sizeof(ebuf) - 1) n = (int)sizeof(ebuf) - 1;
				va_copy(ap2, ap);
				vsnprintf(ebuf + n, sizeof(ebuf) - n, string, ap2);
				va_end(ap2);
				in_hook = 1;
				error_hook(ebuf);
				in_hook = 0;
			}
		}
		FPRINTF(STDERR, "%s ", prefix);
		VFPRINTF(STDERR, string, ap);
		FFLUSH(STDERR);
	} else {
		if (flag != MSG_NONE)
			FPRINTF(STDOUT, "%s ", prefix);
		VFPRINTF(STDOUT, string, ap);
		FFLUSH(STDOUT);
	}

#if defined(DEBUGLOGMAP) || defined(DEBUGLOGCHAR) || defined(DEBUGLOGLOGIN)
	if(strlen(DEBUGLOGPATH) > 0) {
		fp=fopen(DEBUGLOGPATH,"a");
		if (fp == NULL)	{
			FPRINTF(STDERR, CL_RED"[ERROR]"CL_RESET": Could not open '"CL_WHITE"%s"CL_RESET"', access denied.\n", DEBUGLOGPATH);
			FFLUSH(STDERR);
		} else {
			fprintf(fp,"%s ", prefix);
			vfprintf(fp,string,ap);
			fclose(fp);
		}
	} else {
		FPRINTF(STDERR, CL_RED"[ERROR]"CL_RESET": DEBUGLOGPATH not defined!\n");
		FFLUSH(STDERR);
	}
#endif

	va_end(ap);
	return 0;
}

void ClearScreen(void)
{
	ShowMessage(CL_CLS);	// to prevent empty string passed messages
}
int _ShowMessage(enum msg_type flag, const char *string, ...)
{
	int ret;
	va_list ap;
	va_start(ap, string);
	ret = _vShowMessage(flag, string, ap);
	va_end(ap);
	return ret;
}

// direct printf replacement
int ShowMessage(const char *string, ...) {
	int ret;
	va_list ap;
	va_start(ap, string);
	ret = _vShowMessage(MSG_NONE, string, ap);
	va_end(ap);
	return ret;
}
int ShowStatus(const char *string, ...) {
	int ret;
	va_list ap;
	va_start(ap, string);
	ret = _vShowMessage(MSG_STATUS, string, ap);
	va_end(ap);
	return ret;
}
int ShowSQL(const char *string, ...) {
	int ret;
	va_list ap;
	va_start(ap, string);
	ret = _vShowMessage(MSG_SQL, string, ap);
	va_end(ap);
	return ret;
}
int ShowInfo(const char *string, ...) {
	int ret;
	va_list ap;
	va_start(ap, string);
	ret = _vShowMessage(MSG_INFORMATION, string, ap);
	va_end(ap);
	return ret;
}
int ShowNotice(const char *string, ...) {
	int ret;
	va_list ap;
	va_start(ap, string);
	ret = _vShowMessage(MSG_NOTICE, string, ap);
	va_end(ap);
	return ret;
}
int ShowWarning(const char *string, ...) {
	int ret;
	va_list ap;
	va_start(ap, string);
	ret = _vShowMessage(MSG_WARNING, string, ap);
	va_end(ap);
	return ret;
}
int ShowDebug(const char *string, ...) {
	int ret;
	va_list ap;
	va_start(ap, string);
	ret = _vShowMessage(MSG_DEBUG, string, ap);
	va_end(ap);
	return ret;
}
int ShowError(const char *string, ...) {
	int ret;
	va_list ap;
	va_start(ap, string);
	ret = _vShowMessage(MSG_ERROR, string, ap);
	va_end(ap);
	return ret;
}
int ShowFatalError(const char *string, ...) {
	int ret;
	va_list ap;
	va_start(ap, string);
	ret = _vShowMessage(MSG_FATALERROR, string, ap);
	va_end(ap);
	return ret;
}
