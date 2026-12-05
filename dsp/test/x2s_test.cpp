/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    x2s_test.cpp - symmetric x2 (dsp/x2s.h): two X2Sym back to back on
 *                   octets, a delay between them and changes on the
 *                   line (robbed bits, errors); the start-up, the rate,
 *                   the D-Modem rule against a model of the I-modem's,
 *                   the frame, and the data both ways bit for bit
 *                   (docs/dsp/x2-symmetric-details.md)
 *
 */

#include <stdlib.h>

#include <bitset>
#include <deque>
#include <random>
#include <vector>

#include <gtest/gtest.h>

#include "dsplibs.h"
#include "g711.h"
#include "x2s.h"

using namespace dsp;

namespace {

/* DSP_DEBUG=<level>: the DSP's log to stderr */
const int debug_level = [] {
	const char *e = getenv("DSP_DEBUG");
	dsplibs_debug_level = e ? static_cast<unsigned>(atoi(e)) : 0;
	return 0;
}();

/* one end's data: what it sends (a pseudo-random sequence), and what it
   receives */
struct End {
	X2Sym x;
	std::mt19937 gen;
	std::vector<unsigned char> sent, got;

	/* the link's bits to send, recorded */
	static void get(void *ctx, unsigned char *bits, s32 n)
	{
		End *e = static_cast<End *>(ctx);
		for (s32 i = 0; i < n; i++) {
			bits[i] = static_cast<unsigned char>(e->gen() & 1);
			e->sent.push_back(bits[i]);
		}
	}
	/* the bits received */
	static void put(void *ctx, const unsigned char *bits, s32 n)
	{
		End *e = static_cast<End *>(ctx);
		e->got.insert(e->got.end(), bits, bits + n);
	}
	/* the originating end (orig) or the answering end; im: the model
	   of the I-modem */
	End(s16 orig, s16 im, unsigned seed) : gen(seed)
	{
		x.init(orig);
		x.imodem = im;
		if (im)
			x.dm_mark = 0x01;
		x.link.hget = get;
		x.link.hput = put;
		x.link.hctx = this;
	}
};

/* a change on the line in one direction: bit `bit` of one octet in
   each 6 forced to 1 (robbed-bit signalling), from octet `from` */
struct Line {
	s16 bit = -1;
	s32 from = 0;
	s32 delay = 40;         /* octets */
	std::deque<unsigned char> q;
	s32 n = 0;

	/* the delay full of the idle octet */
	Line() { q.assign(static_cast<size_t>(delay), 0xff); }
	/* an octet in, the octet that comes out */
	unsigned char run(unsigned char c)
	{
		if (bit >= 0 && n >= from && n % 6 == 2)
			c = static_cast<unsigned char>(c | (1 << bit));
		n++;
		q.push_back(c);
		c = q.front();
		q.pop_front();
		return c;
	}
};

/* the result of a call */
struct Call {
	s16 connect[2] = { 0, 0 };
	s16 fail[2] = { 0, 0 };
	s32 at[2] = { -1, -1 };
};

/* a call of n octets: a sends from octet 0, as the answering end; o
   (the originating end) only listens before; ab: a to o, oa: o to a */
Call run(End &o, End &a, Line &ab, Line &oa, s32 n)
{
	Call r;
	End *e[2] = { &o, &a };
	for (s32 i = 0; i < n; i++) {
		unsigned char c[2];
		for (int k = 0; k < 2; k++) {
			s16 ev;
			c[k] = e[k]->x.tx(&ev);
			if (ev == X2S_CONNECT && !r.connect[k]) {
				r.connect[k] = 1;
				r.at[k] = i;
			}
			if (ev == X2S_FAIL)
				r.fail[k] = 1;
		}
		unsigned char in[2] = { ab.run(c[1]), oa.run(c[0]) };
		for (int k = 0; k < 2; k++) {
			s16 ev = e[k]->x.rx(in[k]);
			if (ev == X2S_CONNECT && !r.connect[k]) {
				r.connect[k] = 1;
				r.at[k] = i;
			}
			if (ev == X2S_FAIL)
				r.fail[k] = 1;
		}
		if (r.fail[0] || r.fail[1])
			break;
	}
	return r;
}

/* the bits that came, against those sent: the same from the first,
   all but the last few in flight */
void expect_data(const End &from, const End &to)
{
	ASSERT_GT(to.got.size(), 8000u);
	ASSERT_LE(to.got.size(), from.sent.size());
	for (size_t i = 0; i < to.got.size(); i++)
		ASSERT_EQ(to.got[i], from.sent[i]) << "bit " << i;
}

}  // namespace

/* the X.25 CRC: the check value of "123456789" (CRC-16/X.25 is 906E
   after the complement), and the good residue */
TEST(X2Sym, Crc)
{
	u16 c = 0xffff;
	for (const char *p = "123456789"; *p; p++)
		c = x2s_crc(c, static_cast<unsigned char>(*p));
	EXPECT_EQ(static_cast<u16>(~c), 0x906e);
	u16 f = static_cast<u16>(~c);
	c = x2s_crc(c, f & 0xff);
	c = x2s_crc(c, f >> 8);
	EXPECT_EQ(c, 0xf0b8);
	EXPECT_EQ(x2s_reverse(0x01), 0x80);
	EXPECT_EQ(x2s_reverse(0x7e), 0x7e);
	EXPECT_EQ(x2s_reverse(0xc4), 0x23);
}

/* the source as section 4.1 gives it, and the frame: ff 81 81 01 03 01
   0b 03 and the CRC, which the receiver of the frame takes */
TEST(X2Sym, SourceAndFrame)
{
	X2Sym a;
	a.init(0);
	s16 ev;
	std::vector<unsigned char> s;
	for (int i = 0; i < X2S_SOURCE_N + 3; i++)
		s.push_back(a.tx(&ev));
	for (int i = 0; i < X2S_RUN_N; i++)
		ASSERT_EQ(s[i], 0x7e) << i;
	for (int i = 0; i < 7; i++)
		ASSERT_EQ(s[X2S_RUN_N + i], 0x00);
	for (int k = 0; k < 128; k++) {
		ASSERT_EQ(s[X2S_RUN_N + 7 + 2 * k], k);
		ASSERT_EQ(s[X2S_RUN_N + 8 + 2 * k], 0xff - k);
	}
	/* (again from the run) */
	EXPECT_EQ(s[X2S_SOURCE_N], 0x7e);

	a.make_frame();
	const unsigned char head[8] = { 0xff, 0x81, 0x81, 0x01, 0x03, 0x01,
					0x0b, 0x03 };
	for (int i = 0; i < 8; i++)
		EXPECT_EQ(a.frame[i], head[i]) << i;
	for (int i = 8; i < X2S_FRAME_N; i++)
		EXPECT_EQ(a.frame[i] & 0xe1, 0x01) << i;

	/* the receiver of another end, past a source, takes the frame */
	X2Sym b;
	b.init(1);
	for (int i = 0; i < X2S_SOURCE_N; i++)
		b.rx(s[i]);
	ASSERT_EQ(b.rx_state, X2SR_FSTART);
	for (int i = 0; i < X2S_FRAME_N; i++)
		b.rx(a.frame[i]);
	EXPECT_EQ(b.rx_state, X2SR_END);
	EXPECT_TRUE(b.merged);
	EXPECT_TRUE(b.dm_peer);
	EXPECT_EQ(b.rate, 64000);
}

/* a clean line: 64000 bit/s both ways, and the data bit for bit */
TEST(X2Sym, Clean64000)
{
	End o(1, 0, 1), a(0, 0, 2);
	Line ab, oa;
	Call r = run(o, a, ab, oa, 40000);
	ASSERT_TRUE(r.connect[0] && r.connect[1]);
	EXPECT_EQ(o.x.rate, 64000);
	EXPECT_EQ(a.x.rate, 64000);
	EXPECT_EQ(o.x.map, 0);
	EXPECT_TRUE(o.x.scr && a.x.scr);
	/* the source of each end (2010 octets), the frames, the end
	   sequences and the delays: well under a second */
	EXPECT_LT(r.at[0], 8000);
	expect_data(o, a);
	expect_data(a, o);
}

/* robbed bits both ways (bit 0 of one octet in 6): the maps show it,
   56000 bit/s at 7 bits a word, no scrambler, bit 0 of the line's
   octets unused, and the data good */
TEST(X2Sym, RobbedBits56000)
{
	End o(1, 0, 3), a(0, 0, 4);
	Line ab, oa;
	ab.bit = oa.bit = 0;
	Call r = run(o, a, ab, oa, 40000);
	ASSERT_TRUE(r.connect[0] && r.connect[1]);
	EXPECT_EQ(o.x.rate, 56000);
	EXPECT_EQ(a.x.rate, 56000);
	EXPECT_FALSE(o.x.scr || a.x.scr);
	EXPECT_EQ(o.x.width, 7);
	/* one phase in 6, the same bit at each end */
	EXPECT_EQ(std::bitset<16>(o.x.own_map).count(), 1u);
	EXPECT_EQ(std::bitset<16>(a.x.own_map).count(), 1u);
	expect_data(o, a);
	expect_data(a, o);
}

/* an error in bit 1: the source is never received, and the start-up
   ends at its limit */
TEST(X2Sym, Bit1Fails)
{
	End o(1, 0, 5), a(0, 0, 6);
	Line ab, oa;
	ab.bit = 1;
	Call r = run(o, a, ab, oa, X2S_LIMIT + 100);
	EXPECT_FALSE(r.connect[0] || r.connect[1]);
	EXPECT_TRUE(r.fail[0] || r.fail[1]);
}

/* the rate rules (section 7) with robbed bits in one direction only:
   D-Modem's rule agrees with itself and with the I-modem's at each
   end; two I-modems do not agree when only the originating end
   receives errors */
TEST(X2Sym, RateRules)
{
	struct Case {
		s16 o_im, a_im;
		s16 to_o, to_a;         /* robbed bits toward the end */
		bool agree;
	};
	const Case cases[] = {
		{ 0, 0, 1, 0, true }, { 0, 0, 0, 1, true },
		{ 0, 1, 1, 0, true }, { 0, 1, 0, 1, true },
		{ 1, 0, 1, 0, true }, { 1, 0, 0, 1, true },
		{ 1, 1, 0, 1, true }, { 1, 1, 1, 0, false },
		{ 1, 1, 0, 0, true }, { 1, 1, 1, 1, true },
	};
	for (const Case &c : cases) {
		End o(1, c.o_im, 7), a(0, c.a_im, 8);
		Line ab, oa;
		ab.bit = c.to_o ? 0 : -1;
		oa.bit = c.to_a ? 0 : -1;
		Call r = run(o, a, ab, oa, 30000);
		SCOPED_TRACE(testing::Message() << "I-modem " << c.o_im
			     << c.a_im << ", errors to " << c.to_o << c.to_a);
		ASSERT_TRUE(o.x.merged && a.x.merged);
		EXPECT_EQ(o.x.rate == a.x.rate && o.x.scr == a.x.scr, c.agree);
		if (c.agree) {
			/* an I-modem originating end looks only at the
			   answering end's map: 64000 with errors toward
			   itself, and its data in error */
			bool low = c.o_im ? c.to_a : c.to_o || c.to_a;
			ASSERT_TRUE(r.connect[0] && r.connect[1]);
			EXPECT_EQ(o.x.rate, low ? 56000 : 64000);
			expect_data(o, a);
			if (!c.to_o || low)
				expect_data(a, o);
		}
	}
}

/* x2s_rate() itself: the merged map, or the answerer's own map with an
   I-modem at the other end; no rate without mask bit 0 */
TEST(X2Sym, RateFunction)
{
	EXPECT_EQ(x2s_rate(1, 0, 0, 0, 0x41), 64000);
	EXPECT_EQ(x2s_rate(1, 0, 0, 0x04, 0x01), 56000);
	EXPECT_EQ(x2s_rate(0, 0, 0, 0x04, 0x41), 64000);
	EXPECT_EQ(x2s_rate(0, 1, 0, 0x04, 0x01), 56000);
	EXPECT_EQ(x2s_rate(0, 0, 0x02, 0x02, 0x01), 56000);
	EXPECT_EQ(x2s_rate(1, 0, 0x02, 0x02, 0x00), 0);
}

/* a frame with an error: the receiver waits for the next, and the call
   connects */
TEST(X2Sym, BadFrame)
{
	End o(1, 0, 9), a(0, 0, 10);
	Line ab, oa;
	Call r;
	/* the answerer's first frame: a bit of w2 changed on its way */
	bool done = false;
	End *e[2] = { &o, &a };
	for (s32 i = 0; i < 40000; i++) {
		unsigned char c[2];
		for (int k = 0; k < 2; k++) {
			s16 ev;
			c[k] = e[k]->x.tx(&ev);
			if (ev == X2S_CONNECT)
				r.connect[k] = 1;
		}
		if (!done && a.x.tx_state == X2ST_FRAME && a.x.tn == 6) {
			c[1] ^= 0x10;
			done = true;
		}
		unsigned char in[2] = { ab.run(c[1]), oa.run(c[0]) };
		for (int k = 0; k < 2; k++)
			if (e[k]->x.rx(in[k]) == X2S_CONNECT)
				r.connect[k] = 1;
	}
	EXPECT_TRUE(done);
	ASSERT_TRUE(r.connect[0] && r.connect[1]);
	EXPECT_EQ(o.x.map, 0);
	EXPECT_EQ(o.x.rate, 64000);
	expect_data(o, a);
}

/* the data through the 16 bit linear audio of D-Modem (g711.h): all 256
   mu-law octets survive, mu-law's -0 (7F) too */
TEST(X2Sym, ThroughLinearAudio)
{
	End o(1, 0, 11), a(0, 0, 12);
	Line ab, oa;
	End *e[2] = { &o, &a };
	Call r;
	for (s32 i = 0; i < 40000; i++) {
		unsigned char c[2];
		for (int k = 0; k < 2; k++) {
			s16 ev;
			c[k] = e[k]->x.tx(&ev);
			if (ev == X2S_CONNECT)
				r.connect[k] = 1;
			/* out as 16 bit linear, and back */
			c[k] = g711::encode(0, g711::decode(0, c[k]));
		}
		unsigned char in[2] = { ab.run(c[1]), oa.run(c[0]) };
		for (int k = 0; k < 2; k++)
			if (e[k]->x.rx(in[k]) == X2S_CONNECT)
				r.connect[k] = 1;
	}
	ASSERT_TRUE(r.connect[0] && r.connect[1]);
	EXPECT_EQ(o.x.rate, 64000);
	expect_data(o, a);
	expect_data(a, o);
}

/* in data mode at 64000 bit/s, the peer gone (ff from the line): the
   call ends after 1 s */
TEST(X2Sym, PeerGone)
{
	End o(1, 0, 13), a(0, 0, 14);
	Line ab, oa;
	Call r = run(o, a, ab, oa, 20000);
	ASSERT_TRUE(r.connect[0]);
	s16 ev = X2S_NONE;
	s32 n = 0;
	while (ev != X2S_FAIL && n < 20000) {
		ev = o.x.rx(0xff);
		n++;
	}
	EXPECT_EQ(ev, X2S_FAIL);
	/* (the first ff can differ from the octet before it) */
	EXPECT_GE(n, X2S_SAME_MAX);
	EXPECT_LE(n, X2S_SAME_MAX + 1);
}
