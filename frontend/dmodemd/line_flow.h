/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    line_flow.h - LINE_FLOW_FD: flow control of a test's line, as RTS
 *                  and CTS do it for a serial port
 *
 *    A test driver (interop_call) that carries the line itself gives it
 *    to a modem, a peer or netsim a step at a time.  It must know when
 *    each has done with a step before it sends more: only then does a
 *    call meet the same samples every time, whatever the machine does
 *    next to it.  LINE_FLOW_FD=<fd> is a socket (SOCK_SEQPACKET) to the
 *    driver, with two messages on it:
 *
 *    RTS (Rts), from the driver: it has more to send.  It names the
 *    samples that it has written to each line input and the octets that
 *    it has written to the DTE so far.
 *
 *    CTS (Cts), from the program: it is clear for more.  It answers an
 *    RTS once the program has read all that the RTS names, has done
 *    what it does with it and waits.  It names what the program has
 *    written to each line output and to the DTE, and what it has taken
 *    of the DTE's input.  The driver then reads exactly that much, and
 *    sends no more of the line before the CTS.
 *
 *    Without LINE_FLOW_FD nothing changes.
 *
 */

#ifndef DMODEMD_LINE_FLOW_H
#define DMODEMD_LINE_FLOW_H

#include <stdint.h>
#include <stdlib.h>

#include <sys/socket.h>
#include <sys/types.h>

/* (macOS has no MSG_NOSIGNAL: SIGPIPE is the caller's to ignore) */
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace dmd {

class LineFlow {
public:
	/* the driver's RTS (counts since the program's start) */
	struct Rts {
		uint64_t seq;           /* its CTS carries it */
		uint64_t line_rx[2];    /* samples written to each line input
					   (a modem has one) */
		uint64_t dte_tx;        /* octets written to the DTE's pty */
	};
	/* the program's CTS */
	struct Cts {
		uint64_t seq;
		uint64_t line_tx[2];    /* samples written to each line
					   output */
		uint64_t dte_in;        /* octets taken off the pty */
		uint64_t dte_out;       /* octets written to the pty */
	};

	/* the socket of LINE_FLOW_FD, if set */
	void open()
	{
		const char *s = getenv("LINE_FLOW_FD");
		fd_ = s ? atoi(s) : -1;
	}
	/* whether the line has flow control */
	bool on() const { return fd_ >= 0; }
	/* the socket, to wait on (-1: none) */
	int fd() const { return fd_; }
	/* an RTS waits for its CTS */
	bool pending() const { return pending_; }
	/* that RTS */
	const Rts &rts() const { return rts_; }

	/* the socket is readable: the RTS taken (the last one counts);
	   false at the driver's end */
	bool take()
	{
		Rts p;
		ssize_t n = recv(fd_, &p, sizeof(p), MSG_DONTWAIT);
		if (n == 0)
			return false;
		if (n == static_cast<ssize_t>(sizeof(p))) {
			rts_ = p;
			pending_ = true;
		}
		return true;
	}
	/* the CTS for the RTS that waits (its seq put in) */
	void cts(Cts t)
	{
		t.seq = rts_.seq;
		pending_ = false;
		(void)!send(fd_, &t, sizeof(t), MSG_NOSIGNAL);
	}

private:
	int fd_ = -1;
	bool pending_ = false;
	Rts rts_ = {};
};

} // namespace dmd

#endif
