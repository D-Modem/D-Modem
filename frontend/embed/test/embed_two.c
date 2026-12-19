/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    embed_two.c - a test of dmodem_embed.h, in C: one modem at a time in
 *                  the process.  Two modems, A and B, each on an anonymous
 *                  SIP line on a port of its own.
 *
 *    Each turn: A starts, and at once (before A's thread can run) B's
 *    start must fail with "another modem runs in this program".  A
 *    answers AT.  A stops.  Then B starts, answers AT, and A's start
 *    fails.  B stops.  The next turn starts A again.
 *
 *    usage: embed_two [turns]
 *
 *    Exit status 0, or 1 with the cause on stderr.
 */
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "dmodem_embed.h"

static const char OTHER[] = "another modem runs in this program";

/* the cause on stderr, and the end (with the modems' threads as they
   are: _exit()) */
static void fail(const char *what, const char *why)
{
	fprintf(stderr, "FAIL: %s%s%s\n", what, why ? ": " : "",
		why ? why : "");
	fflush(stderr);
	_exit(1);
}

/* a UDP port that no program has now */
static int free_port(void)
{
	struct sockaddr_in a;
	socklen_t n = sizeof(a);
	int s = socket(AF_INET, SOCK_DGRAM, 0), port;

	if (s < 0)
		fail("socket", NULL);
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	if (bind(s, (struct sockaddr *)&a, sizeof(a)) < 0 ||
	    getsockname(s, (struct sockaddr *)&a, &n) < 0)
		fail("bind", NULL);
	port = ntohs(a.sin_port);
	close(s);
	return port;
}

/* the modem on fd answers AT with OK, within 10 s */
static int at_ok(int fd)
{
	char buf[512];
	size_t len = 0;
	time_t end = time(NULL) + 10;

	if (write(fd, "AT\r", 3) != 3)
		return 0;
	while (time(NULL) < end) {
		struct pollfd p = { fd, POLLIN, 0 };
		ssize_t n;

		if (poll(&p, 1, 200) <= 0)
			continue;
		n = read(fd, buf + len, sizeof(buf) - 1 - len);
		if (n <= 0)
			return 0;
		len += (size_t)n;
		buf[len] = 0;
		if (strstr(buf, "OK"))
			return 1;
		if (len == sizeof(buf) - 1)
			len = 0;
	}
	return 0;
}

/* e started on cfg, and running: its descriptor */
static int start(dmodem_embed *e, const dmodem_embed_config *cfg,
		 const char *name)
{
	int fd = dmodem_embed_start(e, cfg);

	if (fd < 0)
		fail(name, dmodem_embed_error(e));
	return fd;
}

/* e's start refused while the other modem runs */
static void refused(dmodem_embed *e, const dmodem_embed_config *cfg,
		    const char *name)
{
	int fd = dmodem_embed_start(e, cfg);

	if (fd >= 0)
		fail(name, "it started while the other modem runs");
	if (strcmp(dmodem_embed_error(e), OTHER))
		fail(name, dmodem_embed_error(e));
}

/* A and B, one at a time, turns times */
int main(int argc, char *argv[])
{
	dmodem_embed_config ca, cb;
	dmodem_embed *a, *b;
	int turns = argc > 1 ? atoi(argv[1]) : 10, i;

	dmodem_embed_config_init(&ca);
	ca.sip_tcp = 0;
	ca.sip_log_level = 0;
	cb = ca;
	ca.sip_port = free_port();
	cb.sip_port = free_port();
	a = dmodem_embed_new();
	b = dmodem_embed_new();
	if (!a || !b)
		fail("dmodem_embed_new", NULL);
	for (i = 0; i < turns; i++) {
		int fd = start(a, &ca, "A");

		/* (at once: before A's thread can run) */
		refused(b, &cb, "B");
		if (!dmodem_embed_running(a))
			fail("A", "its thread ended");
		if (!at_ok(fd))
			fail("A", "no OK to AT");
		refused(b, &cb, "B, A answering");
		dmodem_embed_stop(a);
		close(fd);

		fd = start(b, &cb, "B, A stopped");
		refused(a, &ca, "A");
		if (!at_ok(fd))
			fail("B", "no OK to AT");
		dmodem_embed_stop(b);
		close(fd);
	}
	dmodem_embed_free(a);
	dmodem_embed_free(b);
	printf("PASS: %d turns\n", turns);
	return 0;
}
