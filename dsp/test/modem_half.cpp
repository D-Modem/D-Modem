/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    modem_half.cpp - what the test peers' harnesses share (see
 *                     modem_half.hpp)
 *
 */

#include "modem_half.hpp"

#include "line_frames.h"
#include "line_flow.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace half {

/*
 *    the stack before a call into a closed module
 */

/* see modem_half.hpp */
void __attribute__((noinline)) stack_clear()
{
	static int fill = -1;
	char z[8192];

	if (fill < 0)
		fill = getenv("HALF_STACK_FILL") ?
			atoi(getenv("HALF_STACK_FILL")) & 0xff : 0;
	memset(z, fill, sizeof(z));
	__asm__ volatile("" : : "r"(z) : "memory");
}

/*
 *    the pty
 */

/* the queue freed */
Pty::~Pty()
{
	free(q_);
}

/* see modem_half.hpp */
int Pty::open()
{
	struct termios t;

	fd_ = posix_openpt(O_RDWR | O_NOCTTY);
	if (fd_ < 0 || grantpt(fd_) || unlockpt(fd_)) {
		perror("pty");
		return -1;
	}
	tcgetattr(fd_, &t);
	cfmakeraw(&t);
	tcsetattr(fd_, TCSANOW, &t);
	fcntl(fd_, F_SETFL, O_NONBLOCK);
	name_ = ptsname(fd_);
	return 0;
}

/* see modem_half.hpp */
void Pty::flush()
{
	while (n_) {
		ssize_t w = ::write(fd_, q_ + head_, n_);
		if (w <= 0) {
			if (w < 0 && errno != EAGAIN && errno != EINTR)
				n_ = 0;         /* (no DTE: the pty gone) */
			break;
		}
		head_ += (size_t)w;
		n_ -= (size_t)w;
		written_ += (unsigned long long)w;
	}
	if (!n_)
		head_ = 0;
}

/* see modem_half.hpp */
long Pty::take(void *p, size_t n)
{
	ssize_t r = ::read(fd_, p, n);
	if (r > 0)
		taken_ += (unsigned long long)r;
	return (long)r;
}

/* see modem_half.hpp */
unsigned long long Pty::seen() const
{
	int n = 0;
	if (ioctl(fd_, FIONREAD, &n) < 0 || n < 0)
		n = 0;
	return taken_ + (unsigned long long)n;
}

/* see modem_half.hpp */
void Pty::write(const void *p, size_t n)
{
	if (!n)
		return;
	flush();
	if (!n_) {
		ssize_t w = ::write(fd_, p, n);
		if (w > 0) {
			p = (const byte *)p + w;
			n -= (size_t)w;
			written_ += (unsigned long long)w;
		}
		if (!n)
			return;
	}
	if (head_ + n_ + n > size_) {
		memmove(q_, q_ + head_, n_);
		head_ = 0;
		if (n_ + n > size_) {
			size_t size = size_ ? size_ : 65536;
			while (size < n_ + n)
				size *= 2;
			q_ = (byte *)realloc(q_, size);
			if (!q_) {
				perror("pty");
				exit(1);
			}
			size_ = size;
		}
	}
	memcpy(q_ + head_ + n_, p, n);
	n_ += n;
}

/* see modem_half.hpp */
void Pty::read(int room, const std::function<int(const void *p, int n)> &put)
{
	int k;

	while (room > 0) {
		if (!in_n_) {
			ssize_t r = ::read(fd_, in_, room < (int)sizeof(in_) ?
					   (size_t)room : sizeof(in_));
			if (r <= 0)
				return;
			taken_ += (unsigned long long)r;
			in_head_ = 0;
			in_n_ = (int)r;
		}
		k = put(in_ + in_head_, in_n_ < room ? in_n_ : room);
		if (k <= 0)
			return;
		in_head_ += k;
		in_n_ -= k;
		room -= k;
	}
}

/*
 *    the result codes
 */

/* octet c of the output: online on CONNECT, offline on NO
   CARRIER or OK */
void Results::scan(byte c)
{
	static const char *const pat[] = { "CONNECT", "NO CARRIER",
					   "\r\nOK\r\n" };
	int i;

	for (i = 0; i < 3; i++) {
		if (c != (byte)pat[i][at_[i]])
			at_[i] = c == (byte)pat[i][0];
		else
			at_[i]++;
		if (!pat[i][at_[i]]) {
			at_[i] = 0;
			online_ = i == 0;
		}
	}
}

/* n octets of it at p */
void Results::scan(const void *p, size_t n)
{
	for (size_t k = 0; k < n; k++)
		scan(((const byte *)p)[k]);
}

/*
 *    the program
 */

/* see modem_half.hpp */
HalfModem::HalfModem(const char *name, const char *prefix) :
	name_(name), prefix_(prefix)
{
}

/* see modem_half.hpp */
const char *HalfModem::env(const char *what) const
{
	char v[64];
	snprintf(v, sizeof(v), "%s_%s", prefix_, what);
	return getenv(v);
}

/* see modem_half.hpp */
void HalfModem::log(const char *fmt, ...) const
{
	va_list ap;
	fprintf(stderr, "%s: ", name_);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
}

/* see modem_half.hpp */
short HalfModem::line_sample(short in)
{
	(void)in;
	line_n++;
	return 0;
}

/* see modem_half.hpp */
int HalfModem::line_block(const short *in, short *out, int n)
{
	int i = 0;
	while (i < n) {
		out[i] = line_sample(in[i]);
		i++;
		if (line_n % 48 == 0)
			break;
	}
	return i;
}

/* see modem_half.hpp */
void HalfModem::after_read()
{
	if (!sync_n)
		dte_poll();
}

/* see modem_half.hpp */
int HalfModem::run()
{
	short out[480];
	dmd::LineFrames line(3, 48);
	dmd::LineFlow flow;
	unsigned long long rx = 0, tx = 0;      /* the line's samples read
						   and written */
	const char *s;

	dbg = (s = env("DEBUG")) ? atoi(s) : 0;
	if ((s = env("RATE")))
		line_rate = atoi(s);
	sync_n = (s = env("SYNC")) ? (atol(s) + 47) / 48 * 48 : 0;
	sync_phase = (s = env("SYNC_PHASE")) ?
		atol(s) / 48 * 48 % (sync_n ? sync_n : 1) : 0;
	setvbuf(stdout, NULL, _IONBF, 0);

	if (pty.open() || start())
		return 1;
	printf("created %s: %s\n", name_, pty.name());

	/* the other side waits for us first */
	memset(out, 0, sizeof(out));
	if (::write(4, out, 48 * 2 * 4) < 0) {
		perror("the line (fd 4)");
		return 1;
	}
	tx = 48 * 4;
	flow.open();
	/* what comes (an odd octet waits for its other half), in blocks
	   to each 48th sample of line_n, the DTE between them; a modem's
	   delay runs line_n on as well, so a block can end early (what it
	   left goes in the next) */
	for (;;) {
		const short *in;
		int n = 0, k, done;
		/* LINE_FLOW_FD: the driver's RTS answered with CTS once all
		   it names is read (the line) or there (the DTE's octets,
		   which the kernel passes on a moment after the driver
		   wrote them), until the line has more */
		while (flow.on()) {
			struct pollfd p[2] = { { 3, POLLIN, 0 },
					       { flow.fd(), POLLIN, 0 } };
			bool late = false;
			if (flow.pending() && rx >= flow.rts().line_rx[0]) {
				if (pty.seen() >= flow.rts().dte_tx) {
					dmd::LineFlow::Cts t = {};
					pty.flush();
					t.line_tx[0] = tx;
					t.dte_in = pty.taken();
					t.dte_out = pty.written();
					flow.cts(t);
				} else
					late = true;
			}
			if (poll(p, 2, late ? 1 : -1) < 0) {
				if (errno == EINTR)
					continue;
				return 1;
			}
			if ((p[1].revents & (POLLIN | POLLHUP)) && !flow.take())
				return 0;
			if (p[0].revents & (POLLIN | POLLHUP))
				break;
		}
		k = line.read(sizeof(out));
		if (k <= 0)
			break;
		rx += (unsigned long long)k / 2;
		while ((k = line.block(&in, 48, line_n)) > 0) {
			done = line_block(in, out + n, k);
			line.unget(k - done);
			n += done;
			if (line_n % 48 == 0)
				dte_poll();
		}
		if (::write(4, out, n * 2) != n * 2)
			break;
		tx += (unsigned long long)n;
		after_read();
	}
	return 0;
}

}
