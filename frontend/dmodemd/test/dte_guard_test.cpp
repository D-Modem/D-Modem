/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dte_guard_test.cpp - the TCP DTE's check of an HTTP request
 *                         (dte_guard.h), with the modem core behind it
 *                         as windows_dte.cpp's TcpDte gives it the
 *                         characters
 *
 */

#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "dte_guard.h"
#include "script.h"

namespace {

/* the result of one connection: refused or not, and the modem after
   it */
struct Result {
	bool refused = false;
	std::string out;
	bool started = false;
	int link_state = 0;
};

/* send text to a new modem through a DteGuard, in pieces of chunk
   characters, as TcpDte::serve() does; stop at a refusal */
Result connect(const std::string &text, size_t chunk = 4096)
{
	static bool once = false;
	static unsigned long clk = 0;
	if (!once) {
		core_init();
		once = true;
	}
	std::unique_ptr<Core> c(core_create("t", &clk));
	dmd::DteGuard g;
	Result r;

	for (size_t i = 0; i < text.size(); i += chunk) {
		std::string piece = text.substr(i, chunk), in;
		if (!g.feed(piece.data(), piece.size(), &in)) {
			r.refused = true;
			break;
		}
		size_t at = 0;
		while (at < in.size()) {
			int t = c->dte_in(in.data() + at,
					  static_cast<int>(in.size() - at));
			if (t > 0)
				at += t;
			for (int k = 0; k < 20; k++) {
				clk += 20;
				c->poll();
			}
		}
		for (int k = 0; k < 20; k++) {
			clk += 20;
			c->poll();
		}
		r.out += c->dte_out();
	}
	r.started = c->started();
	r.link_state = c->link_state();
	return r;
}

const char POST[] = "POST / HTTP/1.1\r\n"
		    "Host: 127.0.0.1:2323\r\n"
		    "User-Agent: Mozilla/5.0\r\n"
		    "Content-Type: text/plain\r\n"
		    "Content-Length: 20\r\n"
		    "\r\n"
		    "ATI3\r\nATDT5551234\r\n";

} // namespace

/* a browser's POST: the connection is refused, and the modem gets no
   character of it and does not dial */
TEST(DteGuard, HttpPostRefused)
{
	Result r = connect(POST);
	EXPECT_TRUE(r.refused);
	EXPECT_EQ(r.out, "");
	EXPECT_FALSE(r.started);
	EXPECT_EQ(r.link_state, 0);
}

/* the same, one character at a time */
TEST(DteGuard, HttpPostRefusedInPieces)
{
	Result r = connect(POST, 1);
	EXPECT_TRUE(r.refused);
	EXPECT_EQ(r.out, "");
	EXPECT_FALSE(r.started);
}

/* each method that the check knows, after empty lines too */
TEST(DteGuard, RequestLines)
{
	for (const char *m : { "GET", "PUT", "HEAD", "OPTIONS", "DELETE",
			       "PATCH", "CONNECT" }) {
		std::string t = std::string("\r\n") + m +
				" /x HTTP/1.0\r\n\r\nATDT1\r\n";
		EXPECT_TRUE(connect(t).refused) << m;
	}
	EXPECT_TRUE(dmd::DteGuard::request_line("GET / HTTP/1.1"));
	EXPECT_TRUE(dmd::DteGuard::request_line(
		"CONNECT 127.0.0.1:2323 HTTP/1.0"));
	EXPECT_FALSE(dmd::DteGuard::request_line("GET  HTTP/1.1"));
	EXPECT_FALSE(dmd::DteGuard::request_line("GET / HTTP/2"));
	EXPECT_FALSE(dmd::DteGuard::request_line("get / HTTP/1.1"));
}

/* a "Host:" line before the first AT command, in any case */
TEST(DteGuard, HostHeaderRefused)
{
	EXPECT_TRUE(connect("hello\r\nhOsT: x\r\nATDT1\r\n").refused);
	EXPECT_TRUE(connect("Host: x\r\n", 1).refused);
}

/* a terminal: AT commands go to the modem, it answers, and a "Host:"
   line after the first command is only text */
TEST(DteGuard, TerminalAllowed)
{
	Result r = connect("ATI3\r\nHost: x\r\n", 1);
	EXPECT_FALSE(r.refused);
	EXPECT_NE(r.out.find("OK"), std::string::npos);
}

/* lines that are almost a request go to the modem unchanged */
TEST(DteGuard, NearMissesPass)
{
	dmd::DteGuard g;
	std::string out;
	const char t[] = "GETTY\r\nHos\r\nPOST x\r\n";
	ASSERT_TRUE(g.feed(t, sizeof(t) - 1, &out));
	EXPECT_EQ(out, t);
	EXPECT_EQ(g.held(), 0u);
}

/* the start of a line that can be a request is held, and stop() gives
   it */
TEST(DteGuard, HoldAndStop)
{
	dmd::DteGuard g;
	std::string out;
	ASSERT_TRUE(g.feed("PO", 2, &out));
	EXPECT_EQ(out, "");
	EXPECT_EQ(g.held(), 2u);
	g.stop(&out);
	EXPECT_EQ(out, "PO");
	EXPECT_TRUE(g.done());
	ASSERT_TRUE(g.feed("Host: x\r\n", 9, &out));
	EXPECT_EQ(out, "POHost: x\r\n");
}

/* a request line longer than HOLD_MAX is refused */
TEST(DteGuard, LongRequestLine)
{
	dmd::DteGuard g;
	std::string out,
		t = "GET /" + std::string(dmd::DteGuard::HOLD_MAX, 'a');
	EXPECT_FALSE(g.feed(t.data(), t.size(), &out));
}
