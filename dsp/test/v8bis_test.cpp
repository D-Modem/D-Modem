/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    v8bis_test.cpp - V.8 bis's pieces (v8bis.cpp): the parameter trees
 *                     and messages against known encodings, the signals
 *                     through their detector, the messages through V.21
 *                     and HDLC
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <vector>

#include "v8bis.h"

using namespace dsp;
using namespace dsp::v8bis;

/* an MS for data with V.34 and V.42, ACK(1) asked for, the V.8 start-up:
   its octets as clause 8 has them */
TEST(V8bis, MsEncoding)
{
	Caps c;
	c.id = ID_V8 | ID_ACK1;
	c.modes = MODE_DATA;
	c.data = DATA_V34 | DATA_V42;
	std::vector<u8> m = msg_encode(msg_of(MS, c));
	/* type and revision; I: NPar(1), SPar(1); S: NPar(1), SPar(1),
	   the data mode's NPar(2) in two octets, bits 7 and 8 in the last */
	const std::vector<u8> want = { 0x21, 0x89, 0x80, 0x80, 0x81, 0x02,
				       0xD0 };
	EXPECT_EQ(m, want);
	Msg back;
	ASSERT_TRUE(msg_decode(m.data(), m.size(), &back));
	EXPECT_EQ(back.type, MS);
	EXPECT_EQ(back.rev, REVISION);
	Caps d = caps_of(back);
	EXPECT_EQ(d.id, c.id);
	EXPECT_EQ(d.modes, c.modes);
	EXPECT_EQ(d.data, c.data);
}

/* ACK and NAK: the one octet */
TEST(V8bis, AckNak)
{
	EXPECT_EQ(msg_encode(msg_of(ACK1, Caps())), std::vector<u8>{ 0x24 });
	EXPECT_EQ(msg_encode(msg_of(NAK3, Caps())), std::vector<u8>{ 0x2A });
	Msg m;
	const u8 nak1 = 0x18;
	ASSERT_TRUE(msg_decode(&nak1, 1, &m));
	EXPECT_EQ(m.type, NAK1);
	EXPECT_EQ(m.rev, 1);
	/* a type Table 3 has not got */
	const u8 bad = 0x2F;
	EXPECT_FALSE(msg_decode(&bad, 1, &m));
}

/* a CL with an H.324 mode ahead of what we read (its SPar(2) and
   NPar(3)), SVD and data: the trees parsed past what is not ours */
TEST(V8bis, TreeWithLevel3)
{
	Msg m;
	m.type = CL;
	m.id.npar1 = { ID_V8 };
	m.id.spar1 = { 0x01 };          /* the network type */
	m.id.par2.push_back({ { 0x02 }, {}, {} });      /* ISDN */
	m.s.npar1 = { 0 };
	m.s.spar1 = { MODE_DATA | MODE_SVD | MODE_H324 };
	m.s.par2.push_back({ { 0x06, 0x30, 0x0F }, {}, {} });
	m.s.par2.push_back({ { 0x19, 0x02 }, {}, {} });
	/* H.324: video and audio, the data SPar(2) and its NPar(3) */
	m.s.par2.push_back({ { 0x03 }, { 0x01 }, { { 0x05, 0x01 } } });
	std::vector<u8> e = msg_encode(m);
	Msg back;
	ASSERT_TRUE(msg_decode(e.data(), e.size(), &back));
	ASSERT_EQ(back.s.par2.size(), 3u);
	EXPECT_EQ(back.s.par2[2].npar2, std::vector<u8>{ 0x03 });
	EXPECT_EQ(back.s.par2[2].spar2, std::vector<u8>{ 0x01 });
	ASSERT_EQ(back.s.par2[2].npar3.size(), 1u);
	EXPECT_EQ(back.s.par2[2].npar3[0], (std::vector<u8>{ 0x05, 0x01 }));
	EXPECT_EQ(back.id.par2[0].npar2, std::vector<u8>{ 0x02 });
	Caps c = caps_of(back);
	EXPECT_EQ(c.data, DATA_V42 | DATA_V42BIS | DATA_V34 | DATA_V32BIS |
		  DATA_V32 | DATA_V22BIS | DATA_V22 | DATA_V21);
	EXPECT_EQ(c.svd, SVD_V70 | SVD_V34 | SVD_V32BIS | SVD_V42);
	/* cut short anywhere: not a message */
	for (size_t n = 1; n < e.size(); n++)
		EXPECT_FALSE(msg_decode(e.data(), n, &back)) << n;
}

/* each signal from its station, through the detector of the other: told
   apart, at the messages' level, at MRe's level and at MRe's level after
   12 dB of line loss; the other pair is not heard */
TEST(V8bis, Signals)
{
	struct Case {
		u8 sig;
		bool initiating;
	};
	static const Case cases[] = {
		{ SIG_MRE, true }, { SIG_MRD, true }, { SIG_CRE, true },
		{ SIG_CRD, true }, { SIG_MRD, false }, { SIG_CRD, false },
	};
	const s32 srate = 8000;
	for (const Case &c : cases) {
		for (float amp : { AMP_MSG, AMP_E, AMP_E / 4 }) {
			SigTx tx;
			SigRx rx, other;
			tx.init(c.sig, c.initiating, amp, srate);
			rx.init(srate, c.initiating ? SigRx::PAIR_INIT :
				SigRx::PAIR_RESP);
			other.init(srate, c.initiating ? SigRx::PAIR_RESP :
				   SigRx::PAIR_INIT);
			u8 got = SIG_NONE, other_got = SIG_NONE;
			unsigned seed = 1;
			for (s32 i = 0; i < srate; i++) {
				seed = seed * 1103515245 + 12345;
				float noise = static_cast<float>(
					(seed >> 16) % 61) - 30;
				float x = tx.next() + noise;
				u8 s = rx.run(x);
				if (s != SIG_NONE)
					got = s;
				s = other.run(x);
				if (s != SIG_NONE)
					other_got = s;
			}
			EXPECT_EQ(got, c.sig) << sig_name(c.sig) << " at " <<
				amp;
			EXPECT_EQ(other_got, SIG_NONE) << sig_name(c.sig);
		}
	}
}

/* the power of MRe's segment 1 and segment 2 at AMP_E: -21 to -25 dBm0,
   12 to 15 dB below the nominal permitted power of -9 to -10 dBm0
   (7.1.4); the messages' level above it (issue #119: MRe at -26.5 dBm0
   was below that range) */
TEST(V8bis, MreLevel)
{
	const s32 srate = 8000;
	const double dbm0 = 2.49e8; /* DP_DBM0_POWER */
	SigTx tx;
	tx.init(SIG_MRE, true, AMP_E, srate);
	double e1 = 0, e2 = 0;
	s32 n1 = 0, n2 = 0;
	while (!tx.done()) {
		bool seg1 = tx.n < tx.seg1;
		double x = tx.next();
		(seg1 ? e1 : e2) += x * x;
		(seg1 ? n1 : n2)++;
	}
	double l1 = 10 * std::log10(e1 / n1 / dbm0);
	double l2 = 10 * std::log10(e2 / n2 / dbm0);
	EXPECT_GE(l1, -25.0);
	EXPECT_LE(l1, -21.0);
	EXPECT_GE(l2, -25.0);
	EXPECT_LE(l2, -21.0);
	double lm = 10 * std::log10(AMP_MSG * AMP_MSG / 2 / dbm0);
	EXPECT_GT(lm, l1 + 6);
}

/* ESi: segment 1, then its message's preamble is segment 2 */
TEST(V8bis, EscapeAndMessage)
{
	const s32 srate = 8000;
	SigTx sig;
	MsgTx tx;
	SigRx srx;
	MsgRx mrx;
	sig.init(SIG_ESI, true, 4225, srate);
	tx.init(false, 4225, srate);
	srx.init(srate, SigRx::PAIR_INIT);
	mrx.init(false, srate);
	std::vector<u8> cl = msg_encode(msg_of(CL, Caps()));
	tx.send(cl);
	u8 got = SIG_NONE;
	for (s32 i = 0; i < 2 * srate; i++) {
		float x = !sig.done() ? sig.next() : tx.next();
		u8 s = srx.run(x);
		if (s != SIG_NONE)
			got = s;
		mrx.run(x);
	}
	EXPECT_EQ(got, SIG_ESI);
	ASSERT_EQ(mrx.msgs.size(), 1u);
	EXPECT_EQ(mrx.msgs[0], cl);
	EXPECT_EQ(mrx.bad, 0);
}

/* CL then MS straight after it (CL-MS), on each channel; a bit flipped
   in a frame is an invalid one */
TEST(V8bis, Messages)
{
	const s32 srate = 8000;
	Caps c;
	c.id = ID_V8;
	c.modes = MODE_DATA | MODE_SVD;
	c.data = DATA_V42 | DATA_V34;
	c.svd = SVD_V70 | SVD_V34 | SVD_V76;
	std::vector<u8> cl = msg_encode(msg_of(CL, c));
	c.modes = MODE_SVD;
	std::vector<u8> ms = msg_encode(msg_of(MS, c));
	for (bool high : { false, true }) {
		MsgTx tx;
		MsgRx rx, other;
		tx.init(high, 4225, srate);
		rx.init(high, srate);
		other.init(!high, srate);
		tx.send(cl);
		tx.send(ms);
		s32 n = 0;
		for (; n < 3 * srate && !tx.idle(); n++) {
			float x = tx.next();
			rx.run(x);
			other.run(x);
		}
		EXPECT_TRUE(tx.idle());
		/* 100 ms, 3 flags, the frame, 2 flags each: about 170
		   bits */
		EXPECT_LT(n, 360 * srate / 300);
		for (s32 i = 0; i < srate / 10; i++)
			rx.run(0), other.run(0);
		ASSERT_EQ(rx.msgs.size(), 2u) << high;
		EXPECT_EQ(rx.msgs[0], cl);
		EXPECT_EQ(rx.msgs[1], ms);
		EXPECT_EQ(rx.bad, 0);
		EXPECT_TRUE(other.msgs.empty());
		Msg m;
		ASSERT_TRUE(msg_decode(rx.msgs[1].data(), rx.msgs[1].size(),
				       &m));
		EXPECT_EQ(caps_of(m).svd, SVD_V70 | SVD_V34 | SVD_V76);
	}

	/* the FCS catches a bit flipped on the way: the frame's second
	   bit (a one: CL's type) sent as space */
	MsgTx tx;
	MsgRx rx;
	tx.init(false, 4225, srate);
	rx.init(false, srate);
	tx.send(cl);
	s32 from = (30 + 24 + 1) * srate / 300 + 4;
	for (s32 n = 0; n < srate && !tx.idle(); n++) {
		float x = tx.next();
		/* a tone at the other frequency for a moment */
		if (n >= from && n < from + 20)
			x = 4225 * std::sin(2 * 3.14159265f * 1180 * n /
					    srate);
		rx.run(x);
	}
	for (s32 i = 0; i < srate / 10; i++)
		rx.run(0);
	EXPECT_TRUE(rx.msgs.empty());
	EXPECT_EQ(rx.bad, 1);
}

/* the K56flex block of a CL and an MS (issue #246): the I and S fields
   are parsed as trees, so the Par(2) block of the data mode in the S
   field (`81 c2`, as in the CL of libv90modem and of a Conexant server)
   is not read as the non-standard field */
TEST(V8bis, K56flexBlock)
{
	/* D-Modem's CL (dsp/v34_k56.h) and SM56's MS: no Par(2) block */
	const u8 dm_cl[] = { 0x12, 0xc9, 0x80, 0x80, 0x80,
			     0x07, 0xb5, 0x02, 0x00, 0x94, 0x81, 0x83, 0xe1 };
	const u8 sm56_ms[] = { 0x11, 0xc9, 0x80, 0x80, 0x80,
			       0x07, 0xb5, 0x02, 0x00, 0x94, 0x81, 0x83, 0x21 };
	EXPECT_EQ(k56flex_block(dm_cl, sizeof(dm_cl), CL), 5);
	EXPECT_EQ(k56flex_block(sm56_ms, sizeof(sm56_ms), MS), 5);
	/* libv90modem's CL (modem/v8bismsg.c, versions 1 and 2) and the
	   real client's MS: a data Par(2) block before the NS field */
	const u8 lv_cl[] = { 0x12, 0xc9, 0x80, 0x80, 0x81, 0xc2,
			     0x09, 0xb5, 0x02, 0x00, 0x94, 0x81, 0x83, 0x43,
			     0x46, 0xe0 };
	const u8 rc_ms[] = { 0x11, 0xc9, 0x80, 0x80, 0x81, 0xc2,
			     0x09, 0xb5, 0x02, 0x00, 0x94, 0x81, 0x81, 0x02,
			     0x47, 0x85 };
	EXPECT_EQ(k56flex_block(lv_cl, sizeof(lv_cl), CL), 6);
	EXPECT_EQ(lv_cl[6 + 7], 0x43);
	EXPECT_EQ(k56flex_block(rc_ms, sizeof(rc_ms), MS), 6);
	/* the incorrect type */
	EXPECT_EQ(k56flex_block(lv_cl, sizeof(lv_cl), MS), -1);
	/* the block is not all in the message */
	EXPECT_EQ(k56flex_block(lv_cl, sizeof(lv_cl) - 1, CL), -1);
	/* no NS field in the I field's NPar(1) */
	u8 no_ns[sizeof(lv_cl)];
	std::copy(std::begin(lv_cl), std::end(lv_cl), no_ns);
	no_ns[1] = 0x89;
	EXPECT_EQ(k56flex_block(no_ns, sizeof(no_ns), CL), -1);
	/* the product's K56flex bit is not set */
	u8 no_k56[sizeof(lv_cl)];
	std::copy(std::begin(lv_cl), std::end(lv_cl), no_k56);
	no_k56[6 + 6] = 0x82;
	EXPECT_EQ(k56flex_block(no_k56, sizeof(no_k56), CL), -1);
	/* another vendor's block first, then K56flex's */
	const u8 two[] = { 0x12, 0xc9, 0x80, 0x80, 0x80,
			   0x03, 0x00, 0x01, 0x22,
			   0x07, 0xb5, 0x02, 0x00, 0x94, 0x81, 0x83, 0x61 };
	EXPECT_EQ(k56flex_block(two, sizeof(two), CL), 9);
}

/* V.ARC's block (3.4 of docs/varc-spec-details.md): BinModem's CL with
   the block, octet for octet; it reads back; a block of another provider
   and a cut block are not V.ARC's */
TEST(V8bis, VarcBlock)
{
	/* BinModem's own test vector: V.8, ACK(1), data with transparent,
	   V.42 and V.34, V.ARC/QAM on two wires */
	const u8 bm_cl[] = { 0x22, 0xc9, 0x80, 0x80, 0x81, 0x23, 0xd0,
			     9, 0xff, 0xff, 4, 'B', 'i', 'n', 'M', 1, 0x05 };
	Caps c;
	c.id = ID_V8 | ID_ACK1;
	c.modes = MODE_DATA;
	c.data = DATA_TRANSPARENT | DATA_V42 | DATA_V34;
	Msg m = msg_of(CL, c);
	add_varc(&m, 0x05);
	std::vector<u8> enc = msg_encode(m);
	EXPECT_EQ(enc, std::vector<u8>(std::begin(bm_cl), std::end(bm_cl)));
	Msg back;
	ASSERT_TRUE(msg_decode(bm_cl, sizeof(bm_cl), &back));
	EXPECT_EQ(varc_of(back), 0x05);
	EXPECT_TRUE(caps_of(back).data & DATA_NS);
	/* the block cut short: no block */
	ASSERT_TRUE(msg_decode(bm_cl, sizeof(bm_cl) - 1, &back));
	EXPECT_EQ(varc_of(back), -1);
	/* no NS field in the I field: the octets after the trees are not
	   read */
	u8 no_ns[sizeof(bm_cl)];
	std::copy(std::begin(bm_cl), std::end(bm_cl), no_ns);
	no_ns[1] = 0x89;
	ASSERT_TRUE(msg_decode(no_ns, sizeof(no_ns), &back));
	EXPECT_EQ(varc_of(back), -1);
	/* K56flex's block first, then V.ARC's */
	Msg two = msg_of(CL, c);
	const u8 k56[] = { 0x07, 0xb5, 0x02, 0x00, 0x94, 0x81, 0x83, 0xe1 };
	two.ns.assign(std::begin(k56), std::end(k56));
	add_varc(&two, 0x02);
	std::vector<u8> t = msg_encode(two);
	ASSERT_TRUE(msg_decode(t.data(), t.size(), &back));
	EXPECT_EQ(varc_of(back), 0x02);
	EXPECT_GE(k56flex_block(t.data(), t.size(), CL), 0);
	/* the MS that selects V.ARC (BinModem's select_varc()): ACK(1),
	   data with transparent and the NS bit, no modulation */
	Caps s;
	s.id = ID_ACK1;
	s.modes = MODE_DATA;
	s.data = DATA_TRANSPARENT;
	Msg ms = msg_of(MS, s);
	add_varc(&ms, 0);
	const u8 bm_ms[] = { 0x21, 0xc8, 0x80, 0x80, 0x81, 0xe1,
			     9, 0xff, 0xff, 4, 'B', 'i', 'n', 'M', 1, 0x00 };
	EXPECT_EQ(msg_encode(ms),
		  std::vector<u8>(std::begin(bm_ms), std::end(bm_ms)));
}
