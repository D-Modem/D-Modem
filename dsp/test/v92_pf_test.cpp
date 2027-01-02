/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    v92_pf_test.cpp - the prefilter design of the V.92 digital modem
 *    in parts (issue 388), on the simulated lines of v92_pf_line.h:
 *
 *    - the design in parts gives the same CPd as the design in one
 *      piece, and the rates and delays that the design had before;
 *    - one part tries V92_PF_RATES rates at most;
 *    - design_ready() makes one part each V92_PF_PACE samples, and
 *      then design() takes its result.
 */

#include <string.h>

#include <gtest/gtest.h>

#include "v92_pf_line.h"

using namespace dsp;

namespace {

/* the result of the design in one piece on a copy of s */
std::unique_ptr<V92Up> one_piece(const V92Up &s)
{
	auto u = std::make_unique<V92Up>();
	memcpy(static_cast<void *>(u.get()), &s, sizeof(V92Up));
	u->pf_design(-1);
	return u;
}

/* the rates (drn) and delays of the lines, from the design before
   issue 388 */
struct Expect {
	const char *line;
	s16 drn, d;
};

const Expect expects[] = {
	{ "clean", 14, 24 },
	{ "lp3000_n10", 12, 23 },
	{ "lp3000_n20", 11, 40 },
	{ "lp1500_n30", 6, 24 },
};

} // namespace

/* the parts, one after the other, give the CPd of the one piece */
TEST(V92Pf, PartsSameAsOnePiece)
{
	for (const V92PfLine &l : v92_pf_lines) {
		auto s = v92_pf_make(l, 1);
		auto ref = one_piece(*s);
		s->pfj_fix = -1;
		s->pfj = V92_PFJ_FIT;
		int parts = 0;
		while (s->pfj < V92_PFJ_YES) {
			s16 before = s->pfj_drn;
			s->pf_part();
			parts++;
			/* (a part of rates goes down V92_PF_RATES at most,
			   and 1 more for the rate it refuses last) */
			if (parts > 2)
				EXPECT_LE(before - s->pfj_drn, V92_PF_RATES)
					<< l.name;
		}
		EXPECT_EQ(s->pfj, V92_PFJ_YES) << l.name;
		EXPECT_EQ(s->pf, 1) << l.name;
		EXPECT_EQ(memcmp(&s->cpd, &ref->cpd, sizeof(V92Cpd)), 0)
			<< l.name;
		EXPECT_EQ(v92_pf_print(*s), v92_pf_print(*ref)) << l.name;
		EXPECT_LE(parts, 2 + (V92_DRN_MAX + V92_PF_RATES - 1) /
				       V92_PF_RATES) << l.name;
	}
}

/* the rates and delays that the design had before the changes for
   speed */
TEST(V92Pf, RatesAsBefore)
{
	for (const Expect &e : expects)
		for (const V92PfLine &l : v92_pf_lines) {
			if (strcmp(l.name, e.line))
				continue;
			auto u = one_piece(*v92_pf_make(l, 1));
			EXPECT_EQ(u->pf, 1) << l.name;
			EXPECT_EQ(u->cpd.drn, e.drn) << l.name;
			EXPECT_EQ(u->pf_d, e.d) << l.name;
		}
}

/* design_ready(): a part each V92_PF_PACE samples, false until the
   last; then design() takes the result without a new design */
TEST(V92Pf, ReadyPaced)
{
	auto s = v92_pf_make(v92_pf_lines[0], 1);
	auto ref = one_piece(*s);
	s->rx = V92R_TRN2;
	s->pf_parts = 1;
	s->n = 100000;
	s16 last = s->pfj;
	s32 last_n = -1;
	int calls = 0;
	while (!s->design_ready()) {
		ASSERT_LT(++calls, 1000);
		if (s->pfj != last) {
			if (last_n >= 0)
				EXPECT_GE(s->n - last_n, V92_PF_PACE);
			last = s->pfj;
			last_n = s->n;
		}
		s->n += 12;     /* (a sequence of SUVd) */
	}
	EXPECT_EQ(s->pfj, V92_PFJ_YES);
	EXPECT_TRUE(s->design_due());
	s->design();
	EXPECT_EQ(s->pfj, V92_PFJ_IDLE);
	EXPECT_FALSE(s->design_due());
	EXPECT_EQ(s->pf, 1);
	EXPECT_EQ(memcmp(&s->cpd, &ref->cpd, sizeof(V92Cpd)), 0);
}

/* DSP_V92_PF_PARTS=0 (pf_parts 0): ready at once, design() in one
   piece */
TEST(V92Pf, ReadyOnePiece)
{
	auto s = v92_pf_make(v92_pf_lines[0], 1);
	auto ref = one_piece(*s);
	s->rx = V92R_TRN2;
	s->pf_parts = 0;
	EXPECT_TRUE(s->design_ready());
	EXPECT_EQ(s->pfj, V92_PFJ_IDLE);
	s->design();
	EXPECT_EQ(s->pf, 1);
	EXPECT_EQ(memcmp(&s->cpd, &ref->cpd, sizeof(V92Cpd)), 0);
}
