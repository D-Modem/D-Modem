/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    playout_test.cpp - tests of dmodem-ari's playout by RTP timestamp
 *                       (frontend/ari/playout.h, issue #309)
 *
 *    A virtual RTP line sends 20 ms packets.  Each packet has its index in
 *    the samples.  The line loses and reorders packets with a fixed seed.
 *    The test pulls blocks as next_block() does, on a virtual clock, and
 *    checks that each block is in its correct time position (its own
 *    samples or silence).  The same line in arrival order (the old
 *    next_block()) shows the time slips of the issue.  A gap with no
 *    packets (the follow-up to the issue) must not slip either.
 *
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <vector>

#include "playout.h"

namespace {

const s16 FRAME = 160;
const s64 PERIOD_US = 20000;
const u8 ULAW_SILENCE = 0xff;

/* A small deterministic random number generator (xorshift64). */
struct Rng {
	u64 s;
	/* Return the next value in [0, 1). */
	f64 next()
	{
		s ^= s << 13;
		s ^= s >> 7;
		s ^= s << 17;
		return static_cast<f64>(s >> 11) / 9007199254740992.0;
	}
};

/* A packet on the virtual line. */
struct Pkt {
	s64 at;         /* arrival time, microseconds */
	u32 index;      /* its position in the sender's timeline */
};

/* The settings of the virtual line. */
struct LineCfg {
	u32 packets = 3000;     /* 60 s */
	f64 loss = 0;           /* the probability of a loss */
	f64 reorder = 0;        /* the probability of an extra delay */
	s64 reorder_us = 30000; /* the extra delay */
	u64 seed = 1;
	u32 gap_at = 0;         /* the first packet of a gap (0: no gap) */
	u32 gap_packets = 0;    /* the number of packets in the gap */
};

/* Make the arrivals of the virtual line, in arrival order. */
std::vector<Pkt> make_line(const LineCfg &cfg)
{
	Rng r{cfg.seed};
	std::vector<Pkt> v;

	/* (the first packet always comes first: it starts the timeline) */
	for (u32 i = 0; i < cfg.packets; i++) {
		if (cfg.gap_packets && i >= cfg.gap_at &&
		    i < cfg.gap_at + cfg.gap_packets)
			continue;
		if (i && r.next() < cfg.loss)
			continue;
		s64 at = static_cast<s64>(i) * PERIOD_US + 5000;
		if (i && r.next() < cfg.reorder)
			at += cfg.reorder_us;
		v.push_back({at, i});
	}
	std::stable_sort(v.begin(), v.end(),
			 [](const Pkt &a, const Pkt &b) { return a.at < b.at; });
	return v;
}

/* Fill a packet's payload with its index: two octets of the index, then
   octets that are not silence. */
void fill(u8 *p, u32 index)
{
	memset(p, 0x55, FRAME);
	p[0] = static_cast<u8>(index >> 8);
	p[1] = static_cast<u8>(index);
}

/* The result of a call on the virtual line. */
struct Result {
	u32 slips = 0;          /* blocks with the wrong index for their
				   position */
	u32 silence = 0;        /* silence blocks */
	u32 blocks = 0;
	u32 restarts = 0;       /* timeline restarts of the playout */
	u32 gaps = 0;           /* gaps of the playout */
};

/* Check one block of the modem's input against its time position (in
   samples from the start).  A block must have the index of its position,
   or be silence. */
void check_block(const u8 *b, s16 n, u64 pos, Result *res)
{
	res->blocks++;
	bool quiet = true;
	for (s16 k = 0; k < n; k++)
		quiet = quiet && b[k] == ULAW_SILENCE;
	if (quiet) {
		res->silence++;
		return;
	}
	u32 index = static_cast<u32>(b[0]) << 8 | b[1];
	if (n != FRAME || pos != static_cast<u64>(index) * FRAME)
		res->slips++;
}

/* Run the virtual line through the playout, as next_block() does, on a
   virtual clock.  Stop when the line has no more packets and the
   playout has no block ready. */
Result run_playout(const std::vector<Pkt> &line, u32 ssrc = 0x1234)
{
	ari::Playout po(ULAW_SILENCE);
	Result res;
	size_t next = 0;
	s64 now = 0;
	u64 pos = 0;
	u8 out[ari::Playout::MAX_SAMPLES], pkt[FRAME];

	for (;;) {
		s64 wait;
		s16 n = po.take(out, ari::Playout::MAX_SAMPLES, now, &wait);
		if (n > 0) {
			check_block(out, n, pos, &res);
			pos += static_cast<u64>(n);
			continue;
		}
		if (next >= line.size())
			break;
		if (line[next].at <= now + wait) {
			now = std::max(now, line[next].at);
			fill(pkt, line[next].index);
			po.put(ssrc, line[next].index * FRAME, pkt, FRAME);
			next++;
		} else {
			now += wait;
		}
	}
	res.restarts = po.stats().restarts;
	res.gaps = po.stats().gaps;
	return res;
}

/* Run the virtual line in arrival order, as the old next_block() did. */
Result run_arrival_order(const std::vector<Pkt> &line)
{
	Result res;
	u64 pos = 0;
	u8 pkt[FRAME];

	for (const Pkt &p : line) {
		fill(pkt, p.index);
		check_block(pkt, FRAME, pos, &res);
		pos += FRAME;
	}
	return res;
}

/* The line with no loss: every block in place, no silence. */
TEST(Playout, CleanLine)
{
	Result r = run_playout(make_line(LineCfg{}));
	EXPECT_EQ(r.slips, 0u);
	EXPECT_EQ(r.silence, 0u);
	EXPECT_EQ(r.blocks, 3000u);
}

/* 1 % and 5 % loss: the old intake slips; the playout does not. */
TEST(Playout, LossMakesNoSlips)
{
	for (f64 loss : {0.01, 0.05}) {
		LineCfg cfg;
		cfg.loss = loss;
		std::vector<Pkt> line = make_line(cfg);
		EXPECT_GT(run_arrival_order(line).slips, 0u) << loss;
		Result r = run_playout(line);
		EXPECT_EQ(r.slips, 0u) << loss;
		EXPECT_EQ(r.blocks, line.size() + r.silence) << loss;
		EXPECT_EQ(r.silence, cfg.packets - line.size()) << loss;
	}
}

/* 5 % reordering (30 ms extra delay: the packet comes after the next
   one): the old intake slips; the playout plays all of the packets in
   place (the hold waits for them). */
TEST(Playout, ReorderMakesNoSlipsAndNoLoss)
{
	LineCfg cfg;
	cfg.reorder = 0.05;
	cfg.reorder_us = 30000;
	std::vector<Pkt> line = make_line(cfg);
	EXPECT_GT(run_arrival_order(line).slips, 0u);
	Result r = run_playout(line);
	EXPECT_EQ(r.slips, 0u);
	EXPECT_EQ(r.silence, 0u);
}

/* Reordering longer than the hold: the late packets become silence, but
   the timeline does not slip. */
TEST(Playout, LongReorderMakesNoSlips)
{
	LineCfg cfg;
	cfg.reorder = 0.05;
	cfg.reorder_us = 50000;
	Result r = run_playout(make_line(cfg));
	EXPECT_EQ(r.slips, 0u);
	EXPECT_GT(r.silence, 0u);
}

/* Loss and reordering together. */
TEST(Playout, LossAndReorder)
{
	LineCfg cfg;
	cfg.loss = 0.02;
	cfg.reorder = 0.05;
	cfg.reorder_us = 30000;
	cfg.seed = 7;
	EXPECT_EQ(run_playout(make_line(cfg)).slips, 0u);
}

/* A 300 ms gap in a 60 s call (the follow-up to issue #309): the
   timeline continues through the gap.  No block slips. */
TEST(Playout, LongGapMakesNoSlips)
{
	LineCfg cfg;
	cfg.gap_at = 1500;
	cfg.gap_packets = 15;
	Result r = run_playout(make_line(cfg));
	EXPECT_EQ(r.slips, 0u);
	EXPECT_EQ(r.restarts, 0u);
	EXPECT_EQ(r.gaps, 1u);
	EXPECT_EQ(r.blocks, 3000u);
	EXPECT_EQ(r.silence, 15u);
}

/* Gaps of 1 s and 3 s (more than JUMP) with loss and reordering: the
   timeline continues through each gap. */
TEST(Playout, VeryLongGapsMakeNoSlips)
{
	for (u32 gap : {50u, 150u}) {
		LineCfg cfg;
		cfg.packets = 6000;
		cfg.loss = 0.01;
		cfg.reorder = 0.02;
		cfg.gap_at = 2000;
		cfg.gap_packets = gap;
		Result r = run_playout(make_line(cfg));
		EXPECT_EQ(r.slips, 0u) << gap;
		EXPECT_EQ(r.restarts, 0u) << gap;
		EXPECT_EQ(r.blocks, 6000u) << gap;
	}
}

/* In a gap, the silence comes by the clock: none before IDLE_US, then
   the frames that are GAP_LAG_US behind the clock at once, then one
   frame each 20 ms. */
TEST(Playout, GapSilenceByTheClock)
{
	ari::Playout po;
	u8 p[FRAME], out[ari::Playout::MAX_SAMPLES];
	s64 wait;

	fill(p, 0);
	po.put(1, 0, p, FRAME);
	EXPECT_EQ(po.take(out, sizeof(out), 0, &wait), FRAME);
	EXPECT_EQ(po.take(out, sizeof(out), 1000, &wait), 0);
	EXPECT_EQ(wait, ari::Playout::IDLE_US - 1000);
	s64 t = ari::Playout::IDLE_US;
	s16 burst = 0;
	while (po.take(out, sizeof(out), t, &wait) == FRAME) {
		EXPECT_EQ(out[0], ULAW_SILENCE);
		burst++;
	}
	EXPECT_EQ(burst, (ari::Playout::IDLE_US - ari::Playout::GAP_LAG_US) /
		  PERIOD_US);
	EXPECT_EQ(wait, PERIOD_US);
	EXPECT_EQ(po.take(out, sizeof(out), t + PERIOD_US, &wait), FRAME);
	EXPECT_EQ(po.take(out, sizeof(out), t + PERIOD_US, &wait), 0);
	/* The packet for the next position after the silence plays in
	   place, with no restart. */
	fill(p, static_cast<u32>(burst + 2));
	po.put(1, static_cast<u32>(burst + 2) * FRAME, p, FRAME);
	EXPECT_EQ(po.take(out, sizeof(out), t + PERIOD_US, &wait), FRAME);
	EXPECT_EQ(out[1], burst + 2);
	EXPECT_EQ(po.stats().restarts, 0u);
	EXPECT_EQ(po.stats().gaps, 1u);
	EXPECT_EQ(po.stats().lost, static_cast<u32>(burst + 1));
}

/* A far end whose clock stopped in the gap: its first packet after the
   gap is late, and it starts the timeline again at once. */
TEST(Playout, StoppedClockRestartsAfterGap)
{
	ari::Playout po;
	u8 p[FRAME], out[ari::Playout::MAX_SAMPLES];
	s64 wait;

	fill(p, 0);
	po.put(1, 0, p, FRAME);
	EXPECT_EQ(po.take(out, sizeof(out), 0, &wait), FRAME);
	EXPECT_GT(po.take(out, sizeof(out), ari::Playout::IDLE_US, &wait), 0);
	fill(p, 1);
	po.put(1, FRAME, p, FRAME);
	EXPECT_EQ(po.stats().restarts, 1u);
	EXPECT_EQ(po.stats().late, 0u);
	EXPECT_EQ(po.take(out, sizeof(out), ari::Playout::IDLE_US, &wait),
		  FRAME);
	EXPECT_EQ(out[1], 1);
}

/* A late packet and a repeat are dropped and counted. */
TEST(Playout, LateAndRepeatDropped)
{
	ari::Playout po;
	u8 p[FRAME], out[ari::Playout::MAX_SAMPLES];
	s64 wait;

	fill(p, 0);
	po.put(1, 0, p, FRAME);
	EXPECT_EQ(po.take(out, sizeof(out), 0, &wait), FRAME);
	po.put(1, 0, p, FRAME);         /* late */
	fill(p, 1);
	po.put(1, FRAME, p, FRAME);
	po.put(1, FRAME, p, FRAME);     /* a repeat */
	EXPECT_EQ(po.take(out, sizeof(out), 0, &wait), FRAME);
	EXPECT_EQ(out[1], 1);
	EXPECT_EQ(po.take(out, sizeof(out), 0, &wait), 0);
	EXPECT_EQ(wait, ari::Playout::IDLE_US);
	EXPECT_EQ(po.stats().late, 2u);
	EXPECT_EQ(po.stats().restarts, 0u);
}

/* A gap waits for HOLD_US, then plays as silence in the call's law. */
TEST(Playout, HoldThenSilence)
{
	ari::Playout po(0xd5);
	u8 p[FRAME], out[ari::Playout::MAX_SAMPLES];
	s64 wait;

	fill(p, 0);
	po.put(1, 0, p, FRAME);
	EXPECT_EQ(po.take(out, sizeof(out), 0, &wait), FRAME);
	fill(p, 2);
	po.put(1, 2 * FRAME, p, FRAME);
	EXPECT_EQ(po.take(out, sizeof(out), 1000, &wait), 0);
	EXPECT_EQ(wait, ari::Playout::HOLD_US);
	EXPECT_EQ(po.take(out, sizeof(out), 1000 + ari::Playout::HOLD_US,
			  &wait), FRAME);
	EXPECT_EQ(out[0], 0xd5);
	EXPECT_EQ(out[FRAME - 1], 0xd5);
	EXPECT_EQ(po.take(out, sizeof(out), 1000 + ari::Playout::HOLD_US,
			  &wait), FRAME);
	EXPECT_EQ(out[1], 2);
	EXPECT_EQ(po.stats().lost, 1u);
}

/* A new SSRC, a large jump and a run of late packets start the timeline
   again.  (A late packet after a gap: StoppedClockRestartsAfterGap.) */
TEST(Playout, Restarts)
{
	ari::Playout po;
	u8 p[FRAME], out[ari::Playout::MAX_SAMPLES];
	s64 wait;

	fill(p, 0);
	po.put(1, 1000, p, FRAME);
	EXPECT_EQ(po.take(out, sizeof(out), 0, &wait), FRAME);
	po.put(2, 50, p, FRAME);                /* another source */
	EXPECT_EQ(po.take(out, sizeof(out), 0, &wait), FRAME);
	po.put(2, 50 + FRAME + 100000, p, FRAME);       /* a jump */
	EXPECT_EQ(po.take(out, sizeof(out), 0, &wait), FRAME);
	EXPECT_EQ(po.stats().restarts, 2u);
	/* a constant new delay: three packets from before the timeline */
	for (u32 k = 0; k < ari::Playout::LATE_RUN; k++)
		po.put(2, 50 + 100000 - 2000 + k * FRAME, p, FRAME);
	EXPECT_EQ(po.stats().restarts, 3u);
	EXPECT_EQ(po.take(out, sizeof(out), 0, &wait), FRAME);
	EXPECT_EQ(po.take(out, sizeof(out), 0, &wait), 0);
}

} /* namespace */
