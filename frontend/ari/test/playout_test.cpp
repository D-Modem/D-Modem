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
 *    next_block()) shows the time slips of the issue.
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
const s64 IDLE_US = 200000;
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
};

/* Make the arrivals of the virtual line, in arrival order. */
std::vector<Pkt> make_line(const LineCfg &cfg)
{
	Rng r{cfg.seed};
	std::vector<Pkt> v;

	/* (the first packet always comes first: it starts the timeline) */
	for (u32 i = 0; i < cfg.packets; i++) {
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
   virtual clock. */
Result run_playout(const std::vector<Pkt> &line, u32 ssrc = 0x1234)
{
	ari::Playout po(ULAW_SILENCE);
	Result res;
	size_t next = 0;
	s64 now = 0;
	u64 pos = 0;
	u8 out[ari::Playout::MAX_SAMPLES], pkt[FRAME];

	while (next < line.size()) {
		s64 idle_end = now + IDLE_US;
		for (;;) {
			s64 wait;
			s16 n = po.take(out, ari::Playout::MAX_SAMPLES, now,
					&wait);
			if (n > 0) {
				check_block(out, n, pos, &res);
				pos += static_cast<u64>(n);
				break;
			}
			if (wait < 0) {
				if (now >= idle_end) {
					po.idle();
					res.blocks++;
					res.silence++;
					break;
				}
				wait = idle_end - now;
			}
			if (next < line.size() && line[next].at <= now + wait) {
				now = std::max(now, line[next].at);
				fill(pkt, line[next].index);
				po.put(ssrc, line[next].index * FRAME, pkt,
				       FRAME);
				next++;
			} else {
				now += wait;
			}
		}
	}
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
	EXPECT_EQ(wait, -1);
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
   again. */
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
	/* the idle line */
	po.idle();
	po.put(2, 7, p, FRAME);
	EXPECT_EQ(po.stats().restarts, 4u);
	EXPECT_EQ(po.take(out, sizeof(out), 0, &wait), FRAME);
}

} /* namespace */
