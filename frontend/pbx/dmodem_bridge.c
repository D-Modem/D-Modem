/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 * dmodem_bridge.c - the modem call of the PBX modules on libdmodem's C
 *                   API (see dmodem_bridge.h)
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE             /* posix_openpt(), ptsname_r() */
#endif

#include "dmodem_bridge.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#ifndef __HAIKU__
#include <sys/syscall.h>
#endif
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

/* (sends without SIGPIPE: where there is no MSG_NOSIGNAL, the host
   ignores SIGPIPE as Asterisk, FreeSWITCH and dmodem-ari do) */
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

/* a line for the PBX's log */
static void log_line(const struct dmbridge_host *h, void *call,
		     enum dmbridge_level level, const char *fmt, ...)
	__attribute__ ((format (printf, 4, 5)));
/* (see the declaration above) */
static void log_line(const struct dmbridge_host *h, void *call,
		     enum dmbridge_level level, const char *fmt, ...)
{
	char line[512];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	h->log(call, level, line);
}

/* src into dst of size n, cut to fit */
static void copy(char *dst, const char *src, size_t n)
{
	snprintf(dst, n, "%s", src);
}

/*
 *    the profile
 */

/* (see dmodem_bridge.h) */
int dmbridge_option_is(const char *name, const char *key)
{
	for (;; name++, key++) {
		int a = tolower((unsigned char)*name),
			b = tolower((unsigned char)*key);
		if (a == '_')
			a = '-';
		if (b == '_')
			b = '-';
		if (a != b)
			return 0;
		if (!a)
			return 1;
	}
}

/* (see dmodem_bridge.h) */
void dmbridge_fax_defaults(struct dmbridge_fax *f, const char *dir)
{
	f->on = 1;
	copy(f->dir, dir, sizeof(f->dir));
	f->ident[0] = 0;
	f->header[0] = 0;
	f->max_bps = 14400;
	f->min_bps = 0;
	f->ecm = 1;
	f->modems = 0;
	f->t38 = 1;
	f->t38_timeout = 6000;
	f->res_vars = 1;
}

/* (see dmodem_bridge.h) */
int dmbridge_fax_option(const struct dmbridge_host *h,
			struct dmbridge_fax *f, const char *name,
			const char *value)
{
	if (dmbridge_option_is(name, "fax"))
		f->on = h->is_true(value);
	else if (dmbridge_option_is(name, "fax-dir"))
		copy(f->dir, value, sizeof(f->dir));
	else if (dmbridge_option_is(name, "fax-ident"))
		copy(f->ident, value, sizeof(f->ident));
	else if (dmbridge_option_is(name, "fax-header"))
		copy(f->header, value, sizeof(f->header));
	else if (dmbridge_option_is(name, "fax-max-rate"))
		f->max_bps = atoi(value);
	else if (dmbridge_option_is(name, "fax-min-rate"))
		f->min_bps = atoi(value);
	else if (dmbridge_option_is(name, "fax-t38-timeout"))
		f->t38_timeout = atoi(value) > 0 ? atoi(value) : 6000;
	else if (dmbridge_option_is(name, "fax-res-vars"))
		f->res_vars = h->is_true(value);
	else if (dmbridge_option_is(name, "fax-modems")) {
		int m = dmbridge_fax_modems(value);
		if (m < 0)
			log_line(h, NULL, DMBRIDGE_WARNING,
				 "fax_modems: not valid: %s", value);
		else
			f->modems = m;
	} else if (dmbridge_option_is(name, "fax-ecm"))
		f->ecm = h->is_true(value);
	else if (dmbridge_option_is(name, "fax-t38"))
		f->t38 = h->is_true(value);
	else
		return 0;
	return 1;
}

/* (see dmodem_bridge.h) */
const char *const dmbridge_faxopt_items[] = {
	"ecm", "maxrate", "minrate", "t38timeout", "localstationid",
	"headerinfo", "modems", NULL
};

/* (see dmodem_bridge.h) */
int dmbridge_fax_modems(const char *list)
{
	int m = 0, any = 0;
	const char *p = list;

	if (!p || !*p || !strcasecmp(p, "all"))
		return 0;
	while (*p) {
		size_t n = strcspn(p, ", |");
		if (n == 3 && !strncasecmp(p, "v17", 3))
			m |= DMODEM_FAX_V17;
		else if (n == 3 && !strncasecmp(p, "v27", 3))
			m |= DMODEM_FAX_V27;
		else if (n == 3 && !strncasecmp(p, "v29", 3))
			m |= DMODEM_FAX_V29;
		else if (n == 3 && !strncasecmp(p, "v34", 3))
			any = 1;
		else if (n)
			return -1;
		p += n;
		if (*p)
			p++;
	}
	if (!m)
		return any ? -1 : 0;
	return m;
}

/* (see dmodem_bridge.h) */
void dmbridge_fax_modems_text(int m, char *buf, size_t len)
{
	if (!m)
		m = DMODEM_FAX_V17 | DMODEM_FAX_V27 | DMODEM_FAX_V29;
	snprintf(buf, len, "%s%s%s%s%s",
		 m & DMODEM_FAX_V17 ? "v17" : "",
		 m & DMODEM_FAX_V17 && m & (DMODEM_FAX_V27 | DMODEM_FAX_V29) ?
		 "," : "",
		 m & DMODEM_FAX_V27 ? "v27" : "",
		 m & DMODEM_FAX_V27 && m & DMODEM_FAX_V29 ? "," : "",
		 m & DMODEM_FAX_V29 ? "v29" : "");
}

/* a fax rate that T.30 has: 2400 to 14400 in steps of 2400; 0 if not */
static int fax_rate_value(const char *value)
{
	int r = atoi(value);
	return r >= 2400 && r <= 14400 && r % 2400 == 0 ? r : 0;
}

/* (see dmodem_bridge.h) */
int dmbridge_faxopt(const struct dmbridge_host *h, struct dmbridge_fax *f,
		    const char *item, const char *value)
{
	int v;

	if (!item || !value)
		return -1;
	if (!strcasecmp(item, "ecm")) {
		f->ecm = h->is_true(value) ? 1 : 0;
	} else if (!strcasecmp(item, "maxrate")) {
		if (!(v = fax_rate_value(value)))
			return -1;
		f->max_bps = v;
	} else if (!strcasecmp(item, "minrate")) {
		if (!(v = fax_rate_value(value)))
			return -1;
		f->min_bps = v;
	} else if (!strcasecmp(item, "t38timeout")) {
		if ((v = atoi(value)) <= 0)
			return -1;
		f->t38_timeout = v;
	} else if (!strcasecmp(item, "localstationid")) {
		if (strlen(value) >= sizeof(f->ident))
			return -1;
		copy(f->ident, value, sizeof(f->ident));
	} else if (!strcasecmp(item, "modems")) {
		if ((v = dmbridge_fax_modems(value)) < 0)
			return -1;
		f->modems = v;
	} else if (!strcasecmp(item, "headerinfo")) {
		if (strlen(value) >= sizeof(f->header))
			return -1;
		copy(f->header, value, sizeof(f->header));
	} else {
		return -1;
	}
	return 0;
}

/* (see dmodem_bridge.h) */
void dmbridge_profile_init(struct dmbridge_profile *p)
{
	memset(p, 0, sizeof(*p));
	p->mode = DMBRIDGE_TCP;
	copy(p->answer, "ATA", sizeof(p->answer));
	p->timeout = 60;
	p->voice_listen = 3;
}

/* (see dmodem_bridge.h) */
int dmbridge_profile_option(const struct dmbridge_host *h,
			    struct dmbridge_profile *p, const char *where,
			    const char *name, const char *value)
{
	if (dmbridge_fax_option(h, &p->fax, name, value))
		return 1;
	if (dmbridge_option_is(name, "mode")) {
		if (!strcasecmp(value, "tcp"))
			p->mode = DMBRIDGE_TCP;
		else if (!strcasecmp(value, "unix"))
			p->mode = DMBRIDGE_UNIX;
		else if (!strcasecmp(value, "exec"))
			p->mode = DMBRIDGE_EXEC;
		else
			log_line(h, NULL, DMBRIDGE_WARNING,
				 "%s: unknown mode %s", where, value);
	} else if (dmbridge_option_is(name, "host")) {
		copy(p->host, value, sizeof(p->host));
	} else if (dmbridge_option_is(name, "port")) {
		copy(p->port, value, sizeof(p->port));
	} else if (dmbridge_option_is(name, "path")) {
		if (strlen(value) >= sizeof(p->path))
			log_line(h, NULL, DMBRIDGE_WARNING,
				 "%s: path too long", where);
		copy(p->path, value, sizeof(p->path));
	} else if (dmbridge_option_is(name, "header")) {
		p->header = h->is_true(value);
	} else if (dmbridge_option_is(name, "handoff")) {
		p->handoff = h->is_true(value);
	} else if (dmbridge_option_is(name, "command")) {
		copy(p->command, value, sizeof(p->command));
	} else if (dmbridge_option_is(name, "init")) {
		if (!strncasecmp(value, "AT", 2))
			value += 2;
		copy(p->init, value, sizeof(p->init));
	} else if (dmbridge_option_is(name, "answer")) {
		/* a command line, AT and all (A alone is ATA; none: ATA) */
		if (!strncasecmp(value, "AT", 2))
			value += 2;
		snprintf(p->answer, sizeof(p->answer), "AT%s",
			 *value ? value : "A");
	} else if (dmbridge_option_is(name, "law")) {
		if (!strcasecmp(value, "ulaw"))
			p->law = DMODEM_LAW_ULAW;
		else if (!strcasecmp(value, "alaw"))
			p->law = DMODEM_LAW_ALAW;
		else
			p->law = DMODEM_LAW_UNKNOWN;
	} else if (dmbridge_option_is(name, "clear")) {
		/* auto, or a boolean */
		if (!strcasecmp(value, "auto"))
			p->clear = DMBRIDGE_CLEAR_AUTO;
		else
			p->clear = h->is_true(value) ? DMBRIDGE_CLEAR_YES :
						       DMBRIDGE_CLEAR_NO;
	} else if (dmbridge_option_is(name, "timeout")) {
		p->timeout = atoi(value);
	} else if (dmbridge_option_is(name, "voice")) {
		if (strlen(value) >= sizeof(p->voice))
			log_line(h, NULL, DMBRIDGE_WARNING,
				 "%s: voice too long", where);
		copy(p->voice, value, sizeof(p->voice));
	} else if (dmbridge_option_is(name, "voice_listen")) {
		p->voice_listen = atoi(value);
		if (p->voice_listen < 0 || p->voice_listen > 30)
			p->voice_listen = 3;
	} else if (dmbridge_option_is(name, "voice_dsvd")) {
		/* (open: ours opened at once, see dmodem_bridge.h) */
		p->voice_dsvd = !strcasecmp(value, "open") ?
			DMBRIDGE_DSVD_OPENS : h->is_true(value) != 0;
	} else {
		return 0;
	}
	return 1;
}

/* (see dmodem_bridge.h) */
int dmbridge_profile_check(const struct dmbridge_host *h,
			   const struct dmbridge_profile *p,
			   const char *where)
{
	if (p->mode == DMBRIDGE_TCP && (!*p->host || !*p->port)) {
		log_line(h, NULL, DMBRIDGE_ERROR,
			 "%s: mode tcp needs host and port", where);
		return -1;
	}
	if (p->mode == DMBRIDGE_UNIX && !*p->path) {
		log_line(h, NULL, DMBRIDGE_ERROR, "%s: mode unix needs path",
			 where);
		return -1;
	}
	if (p->handoff && (p->mode != DMBRIDGE_UNIX || !p->header)) {
		log_line(h, NULL, DMBRIDGE_ERROR,
			 "%s: handoff needs mode unix and header", where);
		return -1;
	}
	if (p->mode == DMBRIDGE_EXEC && !*p->command) {
		log_line(h, NULL, DMBRIDGE_ERROR, "%s: mode exec needs command",
			 where);
		return -1;
	}
	return 0;
}

/*
 *    descriptors
 */

/* O_NONBLOCK on fd; -1 on failure */
static int nonblock(int fd)
{
	int fl = fcntl(fd, F_GETFL);
	return fl < 0 ? -1 : fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

/* what fd has, read and thrown away */
static void drain(int fd)
{
	char buf[256];
	while (read(fd, buf, sizeof(buf)) > 0)
		;
}

/* relay()'s most: no limit but the room in the buffer */
#define RELAY_ALL INT32_MAX

/* move what is there from one fd to the other through b (from -1: only
   what b holds), reading at most most bytes (RELAY_ALL: as much as b
   has room for); -1 when the source is closed */
static int relay(const struct dmbridge_host *h, int from, int to,
		 struct dmbridge_pipe *b, int most)
{
	int n, eof = 0, room = (int)sizeof(b->data) - b->len;

	if (most < room)
		room = most;
	if (from >= 0 && room > 0) {
		n = read(from, b->data + b->len, room);
		if (n > 0)
			b->len += n;
		else if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
			eof = 1;        /* a pty master reads EIO at the end */
			log_line(h, NULL, DMBRIDGE_DEBUG, "fd %d read %d (%s)",
				 from, n, n ? strerror(errno) : "end of file");
		}
	}
	if (b->len > 0) {
		n = write(to, b->data, b->len);
		if (n > 0) {
			memmove(b->data, b->data + n, b->len - n);
			b->len -= n;
		}
	}
	return eof ? -1 : 0;
}

/*
 *    flow control: the server held to the line's rate
 */

/* The bridge is the DTE of its modem, as a host on a serial port with
   RTS/CTS flow control.  A modem's firmware has a DTE buffer of a fixed
   size, in bytes, and drops CTS when the buffer is almost full; it
   raises CTS again only when the buffer is half empty.  The USRobotics
   Courier's ROM, for example, has a 16 KB ring, CTS off at 15872 bytes
   (97%) and on at 8192 (50%).  The bridge does the same with the
   modem's own DTE buffer (the core's: 4096 bytes): it takes no more
   from the server while CTS is off.  Without this the bridge took all
   that the server wrote, and a server wrote minutes ahead of a slow
   line: its idle timers expired while its data still went out, and a
   caller's cancel waited behind all of it (issue #312) */
#define DTE_BUF 4096                    /* the core's XMIT_SIZE */
#define DTE_CTS_OFF (DTE_BUF * 31 / 32) /* 97%, as the Courier */
#define DTE_CTS_ON (DTE_BUF / 2)        /* 50%, as the Courier */
/* the send buffer of the bridge's end of the DTE's socketpair (the
   serial line between): where FIONREAD cannot say what waits in it
   (dte_cts()), it still cannot hold much of the server's data */
#define DTE_SNDBUF 4096
/* the TCP segment size that the bridge asks for: the server's TCP sizes
   its send buffer in segments, and a server on this host would else
   use 64 KiB segments (loopback) and have megabytes in that buffer, on
   their way to the line (more segments do not matter at a modem's
   rate) */
#define BRIDGE_MSS 536

/* the bytes the modem has yet to take from its DTE (what the server
   wrote last); 0 where the system cannot say */
static int dte_unread(int fd)
{
	int n = 0;

#ifdef FIONREAD
	if (ioctl(fd, FIONREAD, &n))
		n = 0;
#else
	(void)fd;
#endif
	return n;
}

/* the modem's CTS, from what waits for the line: in to_line, in the
   DTE's socketpair and in the modem's DTE buffer (st.tx_pending); off
   at DTE_CTS_OFF, on again at DTE_CTS_ON.  How many bytes the bridge
   may take from the server now: 0 while CTS is off, else the room left
   in DTE_BUF */
static int dte_cts(struct dmbridge_call *c)
{
	int waiting = c->to_line.len + dte_unread(c->dte[0]) +
		(int)c->st.tx_pending;

	if (!c->cts_off && waiting >= DTE_CTS_OFF) {
		c->cts_off = 1;
		log_line(c->h, c->call, DMBRIDGE_DEBUG,
			 "CTS off: %d bytes wait for the line", waiting);
	} else if (c->cts_off && waiting <= DTE_CTS_ON) {
		c->cts_off = 0;
		log_line(c->h, c->call, DMBRIDGE_DEBUG,
			 "CTS on: %d bytes wait for the line", waiting);
	}
	return c->cts_off || waiting >= DTE_BUF ? 0 : DTE_BUF - waiting;
}

/*
 *    the TCP server
 */

/* a blocking connect() on fd given at most timeout seconds where the
   system honours SO_SNDTIMEO for it (Linux, for TCP and unix sockets: a
   server whose listen queue is full, or that has stopped accepting,
   would otherwise hold the connect for ever); 0, or -1 (errno) */
static int connect_within(int fd, const struct sockaddr *a, socklen_t len,
			  int timeout)
{
	struct timeval tv = { timeout > 0 ? timeout : 0, 0 }, none = { 0, 0 };
	int r, err;

	if (timeout > 0)
		setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	r = connect(fd, a, len);
	err = errno;
	if (timeout > 0)
		setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &none, sizeof(none));
	errno = err;
	return r;
}

/* host:port, the first address that takes it (a blocking connect, in
   tcp_thread(), of at most timeout seconds each), non-blocking once
   connected; its receive buffer rcvbuf bytes and its segments BRIDGE_MSS
   (set before the connect: the window and the segments it offers, for
   a server to write not much more than the line sends); -1 on
   failure */
static int connect_tcp(const struct dmbridge_host *h, const char *host,
		       const char *port, int timeout, int rcvbuf)
{
	struct addrinfo hints = { 0 }, *res, *ai;
	int fd = -1, err, mss = BRIDGE_MSS;

	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	err = getaddrinfo(host, port, &hints, &res);
	if (err) {
		log_line(h, NULL, DMBRIDGE_WARNING, "%s: %s", host,
			 gai_strerror(err));
		return -1;
	}
	for (ai = res; ai; ai = ai->ai_next) {
		fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
		if (fd < 0)
			continue;
		setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
#ifdef TCP_MAXSEG
		setsockopt(fd, IPPROTO_TCP, TCP_MAXSEG, &mss, sizeof(mss));
#endif
		if (!connect_within(fd, ai->ai_addr, ai->ai_addrlen, timeout))
			break;
		close(fd);
		fd = -1;
	}
	freeaddrinfo(res);
	if (fd < 0) {
		log_line(h, NULL, DMBRIDGE_WARNING,
			 "cannot connect to %s:%s: %s", host, port,
			 strerror(errno));
		return -1;
	}
	nonblock(fd);
	return fd;
}

/* the unix socket path (a connect of at most timeout seconds: each call
   has a connection of its own, and a busy server may not take it at
   once), non-blocking once connected; -1 on failure */
static int connect_unix(const struct dmbridge_host *h, const char *path,
			int timeout)
{
	struct sockaddr_un sun = { .sun_family = AF_UNIX };
	/* (closed on exec: fcntl(), as Haiku has no SOCK_CLOEXEC) */
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);

	if (fd >= 0)
		fcntl(fd, F_SETFD, FD_CLOEXEC);
	copy(sun.sun_path, path, sizeof(sun.sun_path));
	if (fd < 0 || connect_within(fd, (struct sockaddr *)&sun, sizeof(sun),
				     timeout)) {
		log_line(h, NULL, DMBRIDGE_WARNING, "cannot connect to %s: %s",
			 path, strerror(errno));
		if (fd >= 0)
			close(fd);
		return -1;
	}
	nonblock(fd);
	return fd;
}

/* the server's connect, in a thread of its own so that the line's audio
   goes on meanwhile (DNS and connect() can take seconds): the profile's
   host and port (or path), and the socket its result goes on */
struct tcp_job {
	const struct dmbridge_host *h;
	char host[256];
	char port[16];
	char path[108];         /* a unix socket instead */
	int timeout;            /* seconds the connect may take */
	int rcvbuf;             /* the TCP connection's receive buffer */
	int out;
};

/* the connect; its descriptor (-1: it failed) to the call, or closed if
   the call has gone */
static void *tcp_thread(void *arg)
{
	struct tcp_job *j = arg;
	int fd = *j->path ? connect_unix(j->h, j->path, j->timeout) :
			    connect_tcp(j->h, j->host, j->port, j->timeout,
					j->rcvbuf);

	if (send(j->out, &fd, sizeof(fd), MSG_NOSIGNAL) != (ssize_t)sizeof(fd) &&
	    fd >= 0)
		close(fd);
	close(j->out);
	free(j);
	return NULL;
}

/* fn(arg) in a detached thread: the host's, else pthread's; 0 or -1 */
static int start_thread(const struct dmbridge_host *h, void *(*fn)(void *),
			void *arg)
{
	pthread_t t;
	pthread_attr_t a;
	int err;

	if (h->thread)
		return h->thread(fn, arg);
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	err = pthread_create(&t, &a, fn, arg);
	pthread_attr_destroy(&a);
	return err ? -1 : 0;
}

/* the profile's connect started; the descriptor its result comes on
   (tcp_done()), or -1 */
static int tcp_start(const struct dmbridge_host *h,
		     const struct dmbridge_profile *p)
{
	struct tcp_job *j = calloc(1, sizeof(*j));
	int sv[2];

	if (!j || socketpair(AF_UNIX, SOCK_STREAM, 0, sv)) {
		free(j);
		return -1;
	}
	j->h = h;
	copy(j->host, p->host, sizeof(j->host));
	copy(j->port, p->port, sizeof(j->port));
	if (p->mode == DMBRIDGE_UNIX)
		copy(j->path, p->path, sizeof(j->path));
	j->timeout = p->timeout;
	j->rcvbuf = DTE_BUF;
	j->out = sv[1];
	if (start_thread(h, tcp_thread, j)) {
		close(sv[0]);
		close(sv[1]);
		free(j);
		return -1;
	}
	nonblock(sv[0]);
	return sv[0];
}

/* the connect's result, if it has come: 1 and *fd (-1: it failed), else
   0 */
static int tcp_done(int pending, int *fd)
{
	int r = recv(pending, fd, sizeof(*fd), 0);

	if (r == (int)sizeof(*fd))
		return 1;
	if (r == 0 || (r < 0 && errno != EAGAIN && errno != EINTR)) {
		*fd = -1;
		return 1;
	}
	return 0;
}

/* a connect the call no longer waits for: its result read when it comes
   (the thread always sends one) and the connection closed, then the
   socket; in a thread, as the connect can take its timeout */
static void *tcp_reap(void *arg)
{
	int pending = (int)(intptr_t)arg, fd = -1;
	ssize_t r;

	fcntl(pending, F_SETFL, fcntl(pending, F_GETFL) & ~O_NONBLOCK);
	while ((r = recv(pending, &fd, sizeof(fd), MSG_WAITALL)) < 0 &&
	       errno == EINTR)
		;
	if (r == (ssize_t)sizeof(fd) && fd >= 0)
		close(fd);
	close(pending);
	return NULL;
}

/* the connect under way abandoned: tcp_reap() closes what it brings.
   (Not shutdown(SHUT_RD) for the thread's send to fail: on macOS and
   the BSDs that send still succeeds, its descriptor then lost, and the
   server kept a connection open for ever.) */
static void tcp_abandon(const struct dmbridge_host *h, int pending)
{
	int fd;

	if (recv(pending, &fd, sizeof(fd), MSG_DONTWAIT) ==
	    (ssize_t)sizeof(fd)) {
		if (fd >= 0)
			close(fd);
		close(pending);
		return;
	}
	if (start_thread(h, tcp_reap, (void *)(intptr_t)pending)) {
		/* (no thread: the result waited for here) */
		tcp_reap((void *)(intptr_t)pending);
	}
}

/*
 *    the handoff: the modem's DTE to the server
 */

static enum dmbridge_event end(struct dmbridge_call *c, const char *s);

/* b's bytes (the header) on fd, the descriptor give attached to them
   (SCM_RIGHTS); what was sent of b, or -1 (errno) */
static int send_with_fd(int fd, const char *b, int len, int give)
{
	struct msghdr m = { 0 };
	struct iovec v = { (void *)b, (size_t)len };
	union {
		struct cmsghdr h;
		char buf[CMSG_SPACE(sizeof(int))];
	} u;
	struct cmsghdr *cm;

	memset(&u, 0, sizeof(u));
	m.msg_iov = &v;
	m.msg_iovlen = 1;
	m.msg_control = u.buf;
	m.msg_controllen = sizeof(u.buf);
	cm = CMSG_FIRSTHDR(&m);
	cm->cmsg_level = SOL_SOCKET;
	cm->cmsg_type = SCM_RIGHTS;
	cm->cmsg_len = CMSG_LEN(sizeof(int));
	memcpy(CMSG_DATA(cm), &give, sizeof(int));
	return (int)sendmsg(fd, &m, MSG_NOSIGNAL);
}

/* online, the server connected, the profile's handoff: the modem's DTE
   (the terminal of its pty) passed to the server with the header,
   then the connection kept only as the server's sign that the session
   goes on; when it closes, what the server wrote last goes out and the
   call ends (LOCAL) */
static enum dmbridge_event step_handoff(struct dmbridge_call *c)
{
	struct dmodem_status *st = &c->st;
	char buf[256];
	int n;

	if (!c->handed) {
		/* (the terminal blocking, as a session's programs expect
		   their tty; the flag is the open file's, the server's too) */
		fcntl(c->dte[1], F_SETFL, fcntl(c->dte[1], F_GETFL) & ~O_NONBLOCK);
		n = send_with_fd(c->fd, c->to_fd.data, c->to_fd.len, c->dte[1]);
		if (n < 0 && (errno == EAGAIN || errno == EINTR))
			return DMBRIDGE_RUN;
		if (n <= 0) {
			nonblock(c->dte[1]);
			log_line(c->h, c->call, DMBRIDGE_WARNING,
				 "cannot hand the line to the server: %s",
				 n ? strerror(errno) : "nothing sent");
			return end(c, "ERROR");
		}
		memmove(c->to_fd.data, c->to_fd.data + n, c->to_fd.len - n);
		c->to_fd.len -= n;
		/* the server's now: the modem's bytes go to it alone */
		close(c->dte[1]);
		c->dte[1] = -1;
		c->handed = 1;
		log_line(c->h, c->call, DMBRIDGE_INFO,
			 "the line handed to the server");
	}
	/* the rest of the header, if it did not all go at once */
	relay(c->h, -1, c->fd, &c->to_fd, RELAY_ALL);
	if (st->link != DMODEM_ONLINE)
		return end(c, "REMOTE");
	if (c->closing < 0) {
		/* (nothing comes on it but its end) */
		n = read(c->fd, buf, sizeof(buf));
		if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
			log_line(c->h, c->call, DMBRIDGE_INFO,
				 "the server ended the session");
			c->closing = c->samples;
		}
		return DMBRIDGE_RUN;
	}
	n = dte_unread(c->dte[0]);
	if ((!n && !st->tx_pending && c->samples - c->closing > DMODEM_RATE) ||
	    c->samples - c->closing > 30 * DMODEM_RATE) {
		if (n || st->tx_pending)
			log_line(c->h, c->call, DMBRIDGE_WARNING,
				 "%d bytes not sent at the hangup",
				 n + (int)st->tx_pending);
		return end(c, "LOCAL");
	}
	return DMBRIDGE_RUN;
}

/*
 *    the program
 */

/* in the child: none of the PBX's descriptors (sockets, files) from
   first on */
static void close_fds_from(unsigned first)
{
	long fd, max;

#ifdef SYS_close_range
	if (!syscall(SYS_close_range, first, ~0U, 0))
		return;
#endif
	max = sysconf(_SC_OPEN_MAX);
	if (max < 0 || max > 65536)
		max = 65536;
	for (fd = first; fd < max; fd++)
		close(fd);
}

/* the path of the slave of the master fd into path (size octets): 0,
   or -1.  ptsname_r(), or where there is none (Haiku) ptsname()'s copy */
static int pts_name(int fd, char *path, size_t size)
{
#ifdef __HAIKU__
	const char *p = ptsname(fd);

	if (!p || strlen(p) >= size)
		return -1;
	memcpy(path, p, strlen(p) + 1);
	return 0;
#else
	return ptsname_r(fd, path, size) ? -1 : 0;
#endif
}

/* a new pty for the modem's line: fd[0] its master, fd[1] its slave
   (raw, not our controlling tty), both closed on exec; 0, or -1 */
static int line_pty(const struct dmbridge_host *h, int fd[2])
{
	char slave[64];
	struct termios t;

	fd[0] = posix_openpt(O_RDWR | O_NOCTTY);
	fd[1] = -1;
	if (fd[0] < 0 || grantpt(fd[0]) || unlockpt(fd[0]) ||
	    pts_name(fd[0], slave, sizeof(slave)) ||
	    (fd[1] = open(slave, O_RDWR | O_NOCTTY)) < 0) {
		log_line(h, NULL, DMBRIDGE_WARNING, "no pty: %s",
			 strerror(errno));
		if (fd[0] >= 0)
			close(fd[0]);
		return -1;
	}
	fcntl(fd[0], F_SETFD, FD_CLOEXEC);
	fcntl(fd[1], F_SETFD, FD_CLOEXEC);
	if (!tcgetattr(fd[1], &t)) {
		cfmakeraw(&t);
		tcsetattr(fd[1], TCSANOW, &t);
	}
	return 0;
}

/* the program on the slave of a new pty, the master returned; the child
   is ours to reap (end_exec()).  *ctl: our end of the program's control
   channel (its descriptor 3, DMODEM_CONTROL=3), -1 if there is none */
static int start_exec(const struct dmbridge_host *h,
		      const struct dmbridge_profile *p, const char *const *env,
		      pid_t *pid, int *ctl)
{
	char slave[64];
	int master, i, sv[2] = { -1, -1 };

	master = posix_openpt(O_RDWR | O_NOCTTY);
	if (master < 0 || grantpt(master) || unlockpt(master) ||
	    pts_name(master, slave, sizeof(slave))) {
		log_line(h, NULL, DMBRIDGE_WARNING, "no pty: %s",
			 strerror(errno));
		if (master >= 0)
			close(master);
		return -1;
	}
	*ctl = -1;
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv))
		sv[0] = sv[1] = -1;
	*pid = h->fork ? h->fork() : fork();
	if (*pid < 0) {
		log_line(h, NULL, DMBRIDGE_WARNING, "fork: %s",
			 strerror(errno));
		if (h->fork_done)
			h->fork_done();
		close(master);
		if (sv[0] >= 0) {
			close(sv[0]);
			close(sv[1]);
		}
		return -1;
	}
	if (*pid == 0) {
		struct termios t;
		sigset_t none;
		int fd;
		/* the PBX's threads block signals and it has handlers of
		   its own: the program has the defaults */
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		for (i = 1; i < NSIG; i++)
			signal(i, SIG_DFL);
		setsid();
		/* the pty becomes the program's controlling tty: closing
		   the master hangs it up */
		fd = open(slave, O_RDWR);
		if (fd < 0)
			_exit(127);
		if (!tcgetattr(fd, &t)) {
			cfmakeraw(&t);
			tcsetattr(fd, TCSANOW, &t);
		}
		dup2(fd, 0);
		dup2(fd, 1);
		dup2(fd, 2);
		/* the control channel on 3 */
		if (sv[1] >= 0 && (sv[1] == 3 || dup2(sv[1], 3) == 3))
			setenv("DMODEM_CONTROL", "3", 1);
		close_fds_from(sv[1] >= 0 ? 4U : 3U);
		for (i = 0; env[i]; i += 2)
			setenv(env[i], env[i + 1], 1);
		execl("/bin/sh", "sh", "-c", p->command, (char *)NULL);
		_exit(127);
	}
	nonblock(master);
	if (sv[0] >= 0) {
		close(sv[1]);
		fcntl(sv[0], F_SETFD, FD_CLOEXEC);
		nonblock(sv[0]);
		*ctl = sv[0];
	}
	return master;
}

/* the program's end: SIGHUP (its pty is closed as well), then it is
   collected, by force (SIGKILL) after 5 s */
static void end_exec(const struct dmbridge_host *h, pid_t pid)
{
	int i;

	kill(pid, SIGHUP);
	for (i = 0; i < 50; i++) {
		pid_t r = waitpid(pid, NULL, WNOHANG);
		if (r == pid || (r < 0 && errno == ECHILD))
			goto done;
		usleep(100000);
	}
	log_line(h, NULL, DMBRIDGE_WARNING,
		 "program %d still there after SIGHUP: SIGKILL", (int)pid);
	kill(pid, SIGKILL);
	waitpid(pid, NULL, 0);
done:
	if (h->fork_done)
		h->fork_done();
}

/*
 *    the call
 */

/* (see dmodem_bridge.h) */
void dmbridge_ring_put(struct dmbridge_ring *r, const int16_t *pcm, int n)
{
	const int size = (int)(sizeof(r->buf) / sizeof(r->buf[0]));
	for (int i = 0; i < n; i++) {
		if (r->len == size) {
			r->head = (r->head + 1) % size;
			r->len--;
		}
		r->buf[(r->head + r->len) % size] = pcm[i];
		r->len++;
	}
}

/* (see dmodem_bridge.h) */
int dmbridge_ring_get(struct dmbridge_ring *r, int16_t *pcm, int max)
{
	const int size = (int)(sizeof(r->buf) / sizeof(r->buf[0]));
	int n = r->len < max ? r->len : max;
	for (int i = 0; i < n; i++) {
		pcm[i] = r->buf[r->head];
		r->head = (r->head + 1) % size;
	}
	r->len -= n;
	return n;
}

/* libdmodem's voice path (struct dmodem_voice): the channel opened or
   closed, told by the next dmbridge_call_step(); the rings emptied */
static void voice_state(void *arg, int on)
{
	struct dmbridge_call *c = arg;
	c->dsvd_changed = c->dsvd_on != on;
	c->dsvd_on = on;
	c->ear.len = c->mic.len = 0;
	log_line(c->h, c->call, DMBRIDGE_INFO, "the voice channel %s",
		 on ? "opened" : "closed");
}

/* (see voice_state()): the extension's speech */
static int voice_mic(void *arg, int16_t *pcm, int n)
{
	struct dmbridge_call *c = arg;
	return dmbridge_ring_get(&c->mic, pcm, n);
}

/* (see voice_state()): the far end's, for the extension */
static void voice_ear(void *arg, const int16_t *pcm, int n)
{
	struct dmbridge_call *c = arg;
	dmbridge_ring_put(&c->ear, pcm, n);
}

/* (see dmodem_bridge.h) */
int dmbridge_dsvd_ear(struct dmbridge_call *c, int16_t *pcm, int max)
{
	return dmbridge_ring_get(&c->ear, pcm, max);
}

/* (see dmodem_bridge.h) */
void dmbridge_dsvd_mic(struct dmbridge_call *c, const int16_t *pcm, int n)
{
	if (c->dsvd_on)
		dmbridge_ring_put(&c->mic, pcm, n);
}

/* (see dmodem_bridge.h) */
void dmbridge_dsvd_close(struct dmbridge_call *c)
{
	if (!c->d || !c->dsvd_on)
		return;
	log_line(c->h, c->call, DMBRIDGE_INFO,
		 "the extension hung up: the voice channel closed");
	c->mic.len = 0;
	dmodem_voice_close(c->d);
	/* (ASVD's stays open: silence from us) */
	c->dsvd_changed = 0;
}

/* (see dmodem_bridge.h) */
enum dmbridge_event dmbridge_voice_step(struct dmbridge_call *c, int n)
{
	struct dmodem_status *st = &c->st;

	c->samples += n;
	dmodem_status(c->d, st);
	if (st->caller_modem || st->fax_caller) {
		log_line(c->h, c->call, DMBRIDGE_INFO,
			 "the caller's modem asks for data");
		return DMBRIDGE_DATA;
	}
	return DMBRIDGE_RUN;
}

/* (see dmodem_bridge.h) */
void dmbridge_call_init(struct dmbridge_call *c)
{
	memset(c, 0, sizeof(*c));
	c->status = "ERROR";
	c->dte[0] = c->dte[1] = -1;
	c->fd = -1;
	c->ctl = -1;
	c->connecting = -1;
	c->closing = -1;
}

/* (see dmodem_bridge.h) */
int dmbridge_call_start(struct dmbridge_call *c,
			const struct dmbridge_host *h, void *call,
			const struct dmbridge_profile *p, const char *name,
			enum dmodem_law law, int orig)
{
	struct dmodem_config cfg = { 0 };
	struct dmodem_voice v = { 0 };
	char init[256];
	int voice;

	c->h = h;
	c->call = call;
	c->p = p;
	c->orig = orig;
	/* the modem's DTE: one end of a socketpair, the other end ours;
	   for the handoff a pty, the modem on its master, the terminal
	   the server's to have (a caller's session, pppd, on it as on a
	   serial line) */
	if (p->handoff ? line_pty(h, c->dte) :
			 socketpair(AF_UNIX, SOCK_STREAM, 0, c->dte)) {
		if (!p->handoff)
			log_line(h, call, DMBRIDGE_WARNING, "socketpair: %s",
				 strerror(errno));
		c->dte[0] = c->dte[1] = -1;
		return -1;
	}
	nonblock(c->dte[0]);
	nonblock(c->dte[1]);
	/* a small socketpair to the modem (DTE_SNDBUF) */
	if (!p->handoff) {
		int size = DTE_SNDBUF;
		setsockopt(c->dte[1], SOL_SOCKET, SO_SNDBUF, &size,
			   sizeof(size));
	}
	/* no echo, no result codes, no auto answer, no +++ escape; the call
	   is there already: no dial tone to wait for */
	/* (DSVD's and ASVD's voice to the extension: V.8 bis offering
	   both) */
	/* an ISDN data call: the clear channel, its octets as they are
	   (no one to speak on it: no voice) */
	cfg.clear = p->clear == DMBRIDGE_CLEAR_YES ||
		(p->clear == DMBRIDGE_CLEAR_AUTO && c->digital);
	voice = *p->voice && !cfg.clear;
	/* (S2=255 and ASCII commands again after the profile's init: its
	   init cannot turn the escape on) */
	snprintf(init, sizeof(init),
		 "ATE0Q1S0=0S2=255X3%s%s\rATS2=255+DEBC=0\r",
		 voice && p->voice_dsvd ? "+A8E=1,1,,1+DSVD=1+ASVD=1" : "",
		 p->init);
	cfg.name = name;
	cfg.law = law;
	cfg.dte_fd = c->dte[0];
	cfg.init = init;
	if (cfg.clear)
		log_line(h, call, DMBRIDGE_INFO,
			 "a clear 64 kbit/s channel (%s)",
			 c->digital ? "a digital bearer" : "clear = yes");
	c->d = dmodem_create(&cfg);
	if (!c->d) {
		log_line(h, call, DMBRIDGE_WARNING, "no modem");
		return -1;
	}
	if (voice && p->voice_dsvd) {
		v.state = voice_state;
		v.mic = voice_mic;
		v.ear = voice_ear;
		v.arg = c;
		/* (the far end asks for voice; we do only with open) */
		v.wait = p->voice_dsvd != DMBRIDGE_DSVD_OPENS;
		dmodem_set_voice(c->d, &v);
	}
	drain(c->dte[1]);
	if (orig) {
		dmodem_dial(c->d, "");
		c->deadline = (long long)p->timeout * DMODEM_RATE;
	} else if (voice && p->voice_listen > 0) {
		/* a person or a modem: the line listened to first, the
		   modem silent (dmbridge_call_step()) */
		c->listen_until = (long long)p->voice_listen * DMODEM_RATE;
		log_line(h, call, DMBRIDGE_DEBUG,
			 "listening %d s for a person", p->voice_listen);
	} else if (dmbridge_call_resume(c)) {
		return -1;
	}
	c->status = "NOCARRIER";
	return 0;
}

/* (see dmodem_bridge.h) */
int dmbridge_call_resume(struct dmbridge_call *c)
{
	struct dmodem_status st;

	c->listen_until = 0;
	c->voice_leg = 0;
	/* the profile's answer command line (ATA): the modem is
	   connecting after it, or the line was no answer */
	dmodem_command(c->d, c->p->answer);
	dmodem_status(c->d, &st);
	if (st.link != DMODEM_CONNECTING) {
		log_line(c->h, c->call, DMBRIDGE_WARNING,
			 "\"%s\" did not answer", c->p->answer);
		c->status = "ERROR";
		return -1;
	}
	c->status = "NOCARRIER";
	c->deadline = c->samples + (long long)c->p->timeout * DMODEM_RATE;
	return 0;
}

/* ms of a person's speech before the voice leg */
#define VOICE_SPEECH_MS 300

/* DMBRIDGE_END with status s */
static enum dmbridge_event end(struct dmbridge_call *c, const char *s)
{
	c->status = s;
	return DMBRIDGE_END;
}

#ifdef DMODEM_DIAG
/* Adds one NAME=value item to the line in buf (len octets).  It puts a
   space before the item when the line is not empty.  It does nothing
   when the item does not fit. */
static void stats_item(char *buf, size_t len, const char *name,
		       const char *fmt, ...)
{
	char value[128];
	va_list ap;
	size_t used = strlen(buf);
	int n;

	va_start(ap, fmt);
	vsnprintf(value, sizeof(value), fmt, ap);
	va_end(ap);
	/* (a value has no spaces: the items are split on them) */
	for (char *v = value; *v; v++)
		if (*v == ' ')
			*v = strcmp(name, "tried") ? '_' : ',';
	n = snprintf(buf + used, len - used, "%s%s=%s", used ? " " : "",
		     name, value);
	if (n < 0 || (size_t)n >= len - used)
		buf[used] = '\0';
}

/* Returns v, or 0 when v rounds to zero (less than half away from it),
   so that the line has no "-0" or "-0.0". */
static double unsigned_zero(float v, float half)
{
	return fabsf(v) < half ? 0.0 : (double)v;
}

/* Writes the statistics of the call (dmodem_stats()) into buf as
   NAME=value items.  The items that the modem does not have are not
   in the line. */
void dmbridge_stats_text(struct dmbridge_call *c, int final, char *buf,
			 size_t len)
{
	struct dmodem_stats s;
	char cause[24];
	size_t i;

	if (!len)
		return;
	buf[0] = '\0';
	if (!c->d)
		return;
	dmodem_stats(c->d, &s);
	stats_item(buf, len, "state", "%s", final || s.ended ? "ended" :
		   !s.call ? "idle" : s.connected ? "online" : "training");
	if (final && c->status)
		stats_item(buf, len, "status", "%s", c->status);
	if (!s.call)
		return;
	stats_item(buf, len, "role", "%s", s.caller ? "caller" : "answerer");
	stats_item(buf, len, "elapsed", "%.1f", s.elapsed_ms / 1000.0);
	if (s.tried[0])
		stats_item(buf, len, "tried", "%s", s.tried);
	if (s.have & DMODEM_HAVE_TRAIN)
		stats_item(buf, len, "trainpeak", "%.1f", s.train_peak);
	/* (at the end of a call that the modem has not yet seen end:
	   no carrier if it never connected, else the line dropped) */
	if (!s.cause[0] && final)
		snprintf(s.cause, sizeof(s.cause), "%s", !s.connected ?
			 "No carrier" : !strcmp(c->status, "LOCAL") ?
			 "Local hangup" : !strcmp(c->status, "REMOTE") ?
			 "Remote hangup" : "Line dropped");
	if (s.cause[0]) {
		for (i = 0; s.cause[i] && i < sizeof(cause) - 1; i++)
			cause[i] = (char)tolower((unsigned char)s.cause[i]);
		cause[i] = '\0';
		stats_item(buf, len, "cause", "%s", cause);
	}
	if (s.fax)
		stats_item(buf, len, "fax", "1");
	if (s.have & DMODEM_HAVE_NOISE) {
		char rx[16], tx[16];
		snprintf(rx, sizeof(rx), "%.0f", s.noise_rx);
		snprintf(tx, sizeof(tx), "%.0f", s.noise_tx);
		stats_item(buf, len, "noise", "%s/%s",
			   s.noise_rx < -100 ? "off" : rx,
			   s.noise_tx < -100 ? "off" : tx);
	}
	stats_item(buf, len, "v8", "%s", s.v8_cm && s.v8_jm ? "cm+jm" :
		   s.v8_cm ? "cm" : s.v8_jm ? "jm" : "none");
	if (!s.connected)
		return;
	if (!final && !s.ended)
		stats_item(buf, len, "pending", "%u", c->st.tx_pending);
	stats_item(buf, len, "modulation", "%s", s.modulation);
	stats_item(buf, len, "protocol", "%s", s.protocol);
	stats_item(buf, len, "compression", "%s", s.compression);
	stats_item(buf, len, "online", "%.1f", s.online_ms / 1000.0);
	stats_item(buf, len, "rate", "%u/%u", s.tx_rate, s.rx_rate);
	stats_item(buf, len, "rate0", "%u/%u", s.tx_rate0, s.rx_rate0);
	if (s.have & DMODEM_HAVE_LINE) {
		stats_item(buf, len, "symrate", "%.0f/%.0f", s.sym_tx,
			   s.sym_rx);
		stats_item(buf, len, "carrier", "%.0f/%.0f", s.carrier_tx,
			   s.carrier_rx);
		stats_item(buf, len, "symbols", "%llu",
			   (unsigned long long)s.symbols_rx);
	}
	if (s.have & DMODEM_HAVE_SNR)
		stats_item(buf, len, "snr", "%.1f", s.snr);
	if (s.have & DMODEM_HAVE_NMSE)
		stats_item(buf, len, "nmse", "%.4f", s.nmse);
	if (s.have & DMODEM_HAVE_LEVELS) {
		stats_item(buf, len, "rxlevel", "%.1f", s.rx_level);
		stats_item(buf, len, "txlevel", "%.1f", s.tx_level);
	}
	if (s.have & DMODEM_HAVE_RTD)
		stats_item(buf, len, "rtd", "%d", (int)s.rtd_ms);
	if (s.have & DMODEM_HAVE_ECHO) {
		stats_item(buf, len, "nearecho", "%.1f", s.near_echo);
		stats_item(buf, len, "farecho", "%.1f", s.far_echo);
	}
	if (s.have & DMODEM_HAVE_FREQ)
		stats_item(buf, len, "freqoffset", "%.1f",
			   unsigned_zero(s.freq_offset, 0.05f));
	if (s.have & DMODEM_HAVE_TIMING)
		stats_item(buf, len, "timingoffset", "%.0f",
			   unsigned_zero(s.timing_offset, 0.5f));
	if (s.have & DMODEM_HAVE_PCM)
		stats_item(buf, len, "law", "%s", s.pcm_alaw ? "alaw" : "ulaw");
	if (s.have & DMODEM_HAVE_DIL) {
		stats_item(buf, len, "digitalloss", "%.1f", s.digital_loss);
		stats_item(buf, len, "robbedbits", "%d", s.robbed_bits);
	}
	stats_item(buf, len, "retrains", "%u/%u", s.retrains_local,
		   s.retrains_remote);
	stats_item(buf, len, "renegs", "%u/%u", s.renegs_local,
		   s.renegs_remote);
	stats_item(buf, len, "carrierloss", "%u", s.carrier_losses);
	stats_item(buf, len, "chars", "%u/%u", s.tx_chars, s.rx_chars);
	if (s.tx_lost)
		stats_item(buf, len, "txlost", "%u", s.tx_lost);
	if (s.have & DMODEM_HAVE_LINK) {
		stats_item(buf, len, "frames", "%u/%u", s.tx_frames,
			   s.rx_frames);
		stats_item(buf, len, "resent", "%u", s.tx_resent);
		stats_item(buf, len, "rxerrors", "%u", s.rx_errors);
		stats_item(buf, len, "timeouts", "%u", s.timeouts);
		stats_item(buf, len, "naks", "%u", s.naks);
		stats_item(buf, len, "rxlost", "%u", s.rx_lost);
	}
}
#endif

/* V.110's user rate in +CBST's speed (GSM 07.07); -1 for one it does
   not have */
static int cbst_speed(long rate)
{
	switch (rate) {
	case 0: return 0;
	case 300: return 65;
	case 1200: return 66;
	case 2400: return 68;
	case 4800: return 70;
	case 9600: return 71;
	case 14400: return 75;
	case 19200: return 79;
	case 28800: return 80;
	case 38400: return 81;
	case 56000: return 83;
	default: return -1;
	}
}

/* Adds the AT command of an ISDN data call's protocol (D-PBX's bearer:
   "v120", "v110 <rate> async" or "v110 <rate> sync") to p->init.
   Returns 1 when it added one, 0 for no protocol or one that it does
   not know, -1 for a rate that +CBST does not have or no room in init. */
int dmbridge_bearer_init(struct dmbridge_profile *p, const char *bearer)
{
	char at[32], mode[8];
	long rate;
	size_t n;

	if (!bearer || !*bearer)
		return 0;
	if (!strcmp(bearer, "v120")) {
		snprintf(at, sizeof(at), "+B2=9");
	} else if (sscanf(bearer, "v110 %ld %7s", &rate, mode) == 2 &&
		   (!strcmp(mode, "async") || !strcmp(mode, "sync"))) {
		int speed = cbst_speed(rate);
		if (speed < 0)
			return -1;
		/* +CBST's name: 0 asynchronous, 1 synchronous */
		snprintf(at, sizeof(at), "+CBST=%d,%d", speed,
			 mode[0] == 's');
	} else {
		return 0;
	}
	n = strlen(p->init);
	if (n + strlen(at) >= sizeof(p->init))
		return -1;
	memcpy(p->init + n, at, strlen(at) + 1);
	return 1;
}

#ifdef DMODEM_DIAG
/* Adds the debug line's commands to p->init.  It keeps letters, digits
   and + = , & % * # . : only, so that a variable cannot add a command
   line of its own. */
void dmbridge_diag_init(struct dmbridge_profile *p, const char *extra)
{
	size_t n = strlen(p->init);

	if (!extra || !*extra)
		return;
	for (; *extra && n < sizeof(p->init) - 1; extra++)
		if (isalnum((unsigned char)*extra) || strchr("+=,&%*#.:", *extra))
			p->init[n++] = *extra;
	p->init[n] = '\0';
}
#endif

/* one command line of the program's control channel, done: X2UP=<mode>,
   <enable>,<disable> (dmodem_x2up(), as AT+X2UP; the result comes
   to the program as the modem's +X2UP: line); the answer OK or ERROR.
   The diagnostic build also has STATS, RETRAIN, RENEG, RATE=<tx>,<rx>
   and NOISE=<rx>,<tx> (docs/debug-line.md) */
static void control_command(struct dmbridge_call *c, const char *line)
{
	int mode, enable = 16, disable = 0, n = 0, ok = 0;
	const char *answer;

	if (!strncasecmp(line, "AT", 2))
		line += 2;
#ifdef DMODEM_DIAG
	if (!strcasecmp(line, "STATS")) {
		/* the answer is one line: STATS <items> */
		char buf[1024];
		size_t used;
		strcpy(buf, "STATS ");
		dmbridge_stats_text(c, 0, buf + 6, sizeof(buf) - 7);
		used = strlen(buf);
		buf[used++] = '\n';
		if (write(c->ctl, buf, used) < 0)
			log_line(c->h, c->call, DMBRIDGE_DEBUG,
				 "control: write: %s", strerror(errno));
		return;
	}
	if (!strncasecmp(line, "RETRAIN", 7) && !line[7]) {
		ok = c->online && c->st.link == DMODEM_ONLINE &&
			!dmodem_retrain(c->d, 0);
		goto reply;
	}
	if (!strncasecmp(line, "RATE=", 5)) {
		unsigned tx = 0, rx = 0;
		int k = 0;
		ok = sscanf(line + 5, "%u,%u%n", &tx, &rx, &k) == 2 &&
			!line[5 + k] && c->online &&
			c->st.link == DMODEM_ONLINE &&
			!dmodem_rate_limit(c->d, tx, rx);
		goto reply;
	}
	if (!strncasecmp(line, "NOISE=", 6)) {
		/* NOISE=<rx dBm0>,<tx dBm0> ("off" for none) */
		char rx[16], tx[16];
		float r = -999, t = -999;
		int k = 0;
		ok = sscanf(line + 6, "%15[^,],%15s%n", rx, tx, &k) == 2 &&
			!line[6 + k] &&
			(!strcasecmp(rx, "off") || sscanf(rx, "%f", &r) == 1) &&
			(!strcasecmp(tx, "off") || sscanf(tx, "%f", &t) == 1) &&
			r <= 0 && t <= 0;
		if (ok)
			dmodem_set_noise(c->d, r, t);
		goto reply;
	}
	if (!strncasecmp(line, "RENEG", 5) && !line[5]) {
		ok = c->online && c->st.link == DMODEM_ONLINE &&
			!dmodem_retrain(c->d, 1);
		goto reply;
	}
#endif
	if (*line == '+')
		line++;
	if (!strncasecmp(line, "X2UP=", 5) &&
	    sscanf(line + 5, "%d%n,%d%n,%d%n", &mode, &n, &enable, &n,
		   &disable, &n) >= 1 && !line[5 + n] &&
	    c->online && c->st.link == DMODEM_ONLINE)
		ok = !dmodem_x2up(c->d, mode, enable, disable);
#ifdef DMODEM_DIAG
reply:
#endif
	log_line(c->h, c->call, DMBRIDGE_INFO, "control: %s: %s", line,
		 ok ? "OK" : "ERROR");
	answer = ok ? "OK\n" : "ERROR\n";
	if (write(c->ctl, answer, strlen(answer)) < 0)
		log_line(c->h, c->call, DMBRIDGE_DEBUG, "control: write: %s",
			 strerror(errno));
}

/* the program's control channel: its command lines (\n or \r\n each),
   done as they come; closed when the program closes it */
static void control_poll(struct dmbridge_call *c)
{
	char buf[64];
	ssize_t n;

	if (c->ctl < 0)
		return;
	while ((n = read(c->ctl, buf, sizeof(buf))) > 0) {
		for (ssize_t i = 0; i < n; i++) {
			char ch = buf[i];
			if (ch == '\r')
				continue;
			if (ch != '\n') {
				/* a line too long: kept to its start */
				if (c->ctl_len < (int)sizeof(c->ctl_line) - 1)
					c->ctl_line[c->ctl_len++] = ch;
				continue;
			}
			c->ctl_line[c->ctl_len] = '\0';
			c->ctl_len = 0;
			control_command(c, c->ctl_line);
		}
	}
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
		close(c->ctl);
		c->ctl = -1;
	}
}

/* the descriptors of the call, for the log */
static void log_fds(struct dmbridge_call *c)
{
	log_line(c->h, c->call, DMBRIDGE_DEBUG, "server fd %d, dte fds %d %d",
		 c->fd, c->dte[0], c->dte[1]);
}

/* the modulation, error correction and compression the modems agreed
   on, into the call (for the module's variables and the program's
   environment) */
static void connection(struct dmbridge_call *c)
{
	struct dmodem_connection k;

	dmodem_connection(c->d, &k);
	copy(c->modulation, k.modulation, sizeof(c->modulation));
	copy(c->protocol, k.protocol, sizeof(c->protocol));
	copy(c->compression, k.compression, sizeof(c->compression));
	log_line(c->h, c->call, DMBRIDGE_DEBUG, "connected: %s %s/%s",
		 c->modulation, c->protocol, c->compression);
}

/* the modem takes what the server or program wrote to the DTE only
   while the data link is on.  Before the link is online, the DTE gets
   nothing to send.  When the link is no longer online (the carrier
   gone, the modem in command state again), the bytes that wait in the
   DTE's socketpair or pty and in to_line are discarded: the modem
   must not read them as commands */
static void dte_step(struct dmbridge_call *c)
{
	struct dmodem_status st;

	dmodem_status(c->d, &st);
	if (c->online && st.link == DMODEM_ONLINE) {
		dmodem_poll_dte(c->d);
		return;
	}
	if (!c->online)
		return;
	if (c->to_line.len)
		log_line(c->h, c->call, DMBRIDGE_DEBUG,
			 "the link is down: %d bytes to the line discarded",
			 c->to_line.len);
	c->to_line.len = 0;
	drain(c->dte[0]);
}

/* (see dmodem_bridge.h) */
enum dmbridge_event dmbridge_call_step(struct dmbridge_call *c, int n)
{
	struct dmodem_status *st = &c->st;

	c->samples += n;
	dte_step(c);
	dmodem_status(c->d, st);
	if (c->listen_until) {
		/* a person speaking: the voice leg; a calling modem's or
		   fax machine's tone, or the time up: the modem answers */
		if (st->caller_speech_ms >= VOICE_SPEECH_MS &&
		    !st->caller_modem && !st->fax_caller) {
			log_line(c->h, c->call, DMBRIDGE_INFO,
				 "a person is calling: to %s", c->p->voice);
			c->listen_until = 0;
			c->voice_leg = 1;
			c->status = "VOICE";
			dmodem_listen(c->d);
			return DMBRIDGE_VOICE;
		}
		if (st->caller_modem || st->fax_caller ||
		    c->samples >= c->listen_until) {
			log_line(c->h, c->call, DMBRIDGE_DEBUG,
				 "no person (%s): the modem answers",
				 st->caller_modem || st->fax_caller ?
				 "a calling tone" : "no speech");
			if (dmbridge_call_resume(c))
				return DMBRIDGE_END;
		}
		return DMBRIDGE_RUN;
	}
	if (c->online && c->dsvd_changed) {
		c->dsvd_changed = 0;
		return c->dsvd_on ? DMBRIDGE_DSVD_OPEN : DMBRIDGE_DSVD_CLOSED;
	}
	if (!c->online) {
		/* (not what the link delivered with ONLINE: the remote's
		   first data) */
		if (st->link != DMODEM_ONLINE)
			drain(c->dte[1]);
		if (!c->orig && c->p->fax.on && st->fax_caller) {
			/* a fax machine calling: a fax receiver instead of
			   the modem */
			dmodem_destroy(c->d);
			c->d = NULL;
			c->status = "FAX";
			return DMBRIDGE_FAX;
		}
		if (st->link == DMODEM_ONLINE) {
			c->online = 1;
			/* no escape, whatever the profile's init or answer
			   set S2 to */
			dmodem_set_sreg(c->d, 2, 255);
			snprintf(c->rate, sizeof(c->rate), "%u/%u",
				 st->tx_rate, st->rx_rate);
			connection(c);
			return DMBRIDGE_CONNECTED;
		}
		if (st->link == DMODEM_IDLE || st->link == DMODEM_HANGUP ||
		    c->samples > c->deadline)
			return DMBRIDGE_END;
		return DMBRIDGE_RUN;
	}
	/* online; the server once it is connected (what the remote sends
	   meanwhile waits in the DTE's socketpair) */
	if (c->connecting >= 0) {
		if (st->link != DMODEM_ONLINE)
			return end(c, "REMOTE");
		if (!tcp_done(c->connecting, &c->fd)) {
			/* (where the system has no limit on the connect
			   itself: the thread's result is thrown away) */
			if (c->p->timeout > 0 && c->samples > c->connect_by) {
				log_line(c->h, c->call, DMBRIDGE_WARNING,
					 "the server did not take the call in %d s",
					 c->p->timeout);
				return end(c, "ERROR");
			}
			return DMBRIDGE_RUN;
		}
		close(c->connecting);
		c->connecting = -1;
		if (c->fd < 0)
			return end(c, "ERROR");
		log_fds(c);
	}
	if (c->p->handoff)
		return step_handoff(c);
	control_poll(c);
	relay(c->h, c->dte[1], c->fd, &c->to_fd, RELAY_ALL);
	if (st->link != DMODEM_ONLINE)
		return end(c, "REMOTE");
	if (c->closing < 0) {
		if (relay(c->h, c->fd, c->dte[1], &c->to_line,
			  dte_cts(c)) < 0) {
			log_line(c->h, c->call, DMBRIDGE_INFO,
				 "the server or program ended the session");
			c->closing = c->samples;
		}
		return DMBRIDGE_RUN;
	}
	/* the server is gone: once what it sent last is on the line, hang
	   up */
	relay(c->h, -1, c->dte[1], &c->to_line, RELAY_ALL);
	if ((!c->to_line.len && !st->tx_pending &&
	     c->samples - c->closing > DMODEM_RATE) ||
	    c->samples - c->closing > 30 * DMODEM_RATE) {
		if (c->to_line.len || st->tx_pending)
			log_line(c->h, c->call, DMBRIDGE_WARNING,
				 "%d bytes not sent at the hangup",
				 c->to_line.len + (int)st->tx_pending);
		return end(c, "LOCAL");
	}
	return DMBRIDGE_RUN;
}

/* the header of a server (header = yes): env's NAME=value lines, values
   on one line, then an empty line; into b, ahead of the caller's bytes */
static void put_header(struct dmbridge_pipe *b, const char *const *env)
{
	int i, n;

	for (i = 0; env[i]; i += 2) {
		char *at = b->data + b->len, *c;
		n = snprintf(at, sizeof(b->data) - b->len, "%s=%s\n", env[i],
			     env[i + 1]);
		if (n < 0 || n >= (int)sizeof(b->data) - b->len - 1)
			break;
		/* a value of more than one line would end the header */
		for (c = at + strlen(env[i]) + 1; c < at + n - 1; c++)
			if (*c == '\r' || *c == '\n')
				*c = ' ';
		b->len += n;
	}
	b->data[b->len++] = '\n';
}

/* (see dmodem_bridge.h) */
enum dmbridge_event dmbridge_call_serve(struct dmbridge_call *c,
					const char *const *env)
{
	if (c->p->mode != DMBRIDGE_EXEC) {
		c->connecting = tcp_start(c->h, c->p);
		if (c->connecting < 0)
			return end(c, "ERROR");
		/* a second more than the connect's own limit */
		c->connect_by = c->samples +
			((long long)c->p->timeout + 1) * DMODEM_RATE;
		/* sent once the server is connected, before what the
		   remote modem sends */
		if (c->p->header && env)
			put_header(&c->to_fd, env);
		return DMBRIDGE_RUN;
	}
	c->fd = start_exec(c->h, c->p, env, &c->pid, &c->ctl);
	if (c->fd < 0)
		return end(c, "ERROR");
	log_fds(c);
	return DMBRIDGE_RUN;
}

/* (see dmodem_bridge.h) */
int dmbridge_call_hangup(struct dmbridge_call *c)
{
	c->drain_until = c->drain_tail = 0;
	if (!c->d || !c->online)
		return 0;
	if (c->st.link == DMODEM_ONLINE)
		dmodem_hangup(c->d);
	/* (the channel gone: nothing can go on the line) */
	if (c->status && !strcmp(c->status, "HANGUP"))
		return 0;
	/* off hook still: our goodbye, or our part of the remote's
	   (V.34's MP' in its cleardown) */
	dmodem_status(c->d, &c->st);
	if (!c->st.offhook)
		return 0;
	c->drain_until = c->samples +
		(long long)DMBRIDGE_DRAIN_MS * DMODEM_RATE / 1000;
	return 1;
}

/* (see dmodem_bridge.h) */
int dmbridge_call_drain(struct dmbridge_call *c, int n)
{
	if (!c->d || !c->drain_until)
		return 0;
	c->samples += n;
	if (c->samples >= c->drain_until) {
		if (!c->drain_tail)
			log_line(c->h, c->call, DMBRIDGE_WARNING,
				 "the modem still off hook %d ms after the "
				 "hangup", DMBRIDGE_DRAIN_MS);
		c->drain_until = c->drain_tail = 0;
		return 0;
	}
	if (c->drain_tail)
		return 1;
	dmodem_status(c->d, &c->st);
	if (c->st.offhook)
		return 1;
	/* on hook: the line kept a little more, so that the last audio
	   is on the far end before the module hangs up the channel (a
	   SIP BYE can pass the RTP that is still in a jitter buffer) */
	c->drain_tail = 1;
	if (c->drain_until > c->samples +
	    (long long)DMBRIDGE_DRAIN_TAIL_MS * DMODEM_RATE / 1000)
		c->drain_until = c->samples +
			(long long)DMBRIDGE_DRAIN_TAIL_MS * DMODEM_RATE / 1000;
	return 1;
}

/* (see dmodem_bridge.h) */
void dmbridge_call_end(struct dmbridge_call *c)
{
	if (c->d)
		dmodem_destroy(c->d);
	c->d = NULL;
	if (c->fd >= 0)
		close(c->fd);
	if (c->ctl >= 0)
		close(c->ctl);
	c->ctl = -1;
	if (c->connecting >= 0)
		tcp_abandon(c->h, c->connecting);
	if (c->pid > 0)
		end_exec(c->h, c->pid);
	if (c->dte[0] >= 0)
		close(c->dte[0]);
	if (c->dte[1] >= 0)
		close(c->dte[1]);
	c->fd = c->connecting = c->dte[0] = c->dte[1] = -1;
	c->pid = 0;
}
