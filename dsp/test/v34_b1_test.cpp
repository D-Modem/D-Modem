/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    v34_b1_test.cpp - V.34's data transmitter (v34_data.cpp) sends B1:
 *    with b1_left set, the first data frame is ones whatever the link
 *    has, then the link's bits follow (issue #246: the x2 client's
 *    renegotiation)
 */

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

#include "dm_types.h"
#include "dsplibs.h"
#include "modem_dp.h"
#include "v34.h"

using namespace dsp;

/* the modem core the pumps link against: nothing registered, S
   registers and parameters 0, the bits all taken and given */
int modem_dp_register(enum DP_ID, struct dp_operations *) { return 0; }
/* (nothing to deregister) */
void modem_dp_deregister(enum DP_ID, struct dp_operations *) {}
/* an S register: 0 */
int modem_get_sreg(struct modem *, unsigned int) { return 0; }
/* a parameter set: 0 */
long modem_set_param(struct modem *, unsigned, int) { return 0; }
/* a parameter: 0 (none) */
intptr_t modem_get_param(struct modem *, unsigned) { return 0; }
/* the bits asked for: n */
int modem_get_bits(struct modem *, int, u8 *, int n) { return n; }
/* the bits given: n */
int modem_put_bits(struct modem *, int, u8 *, int n) { return n; }
/* no DTE */
int modem_send_to_tty(struct modem *, const char *, int n) { return n; }
/* (nothing from it) */
int modem_recv_from_tty(struct modem *, char *, int) { return 0; }

namespace {

/* the bits that the receiver gave */
struct Bits {
	std::vector<unsigned char> b;
};

/* n bits from the link: zeros only (as HDLC flags would be, not ones) */
void zeros_get(void *, unsigned char *bits, s32 n)
{
	for (s32 i = 0; i < n; i++)
		bits[i] = 0;
}

/* n bits that the receiver gave, kept */
void bits_put(void *ctx, const unsigned char *bits, s32 n)
{
	auto *s = static_cast<Bits *>(ctx);
	s->b.insert(s->b.end(), bits, bits + n);
}

/* the x2 client's upstream (3200 baud, n x 2400 bit/s, expanded, 64
   states, non-linear encoding) from a link of zeros, with b1 mapping
   frames of B1 first: the bits at the receiver */
std::vector<unsigned char> run(s16 n, s16 b1, V34Params *pp)
{
	V34Params &p = *pp;
	EXPECT_EQ(p.init(V34_BAUD_3200, n, 1), 0);
	p.states = 64;
	p.set_nonlinear(0.3125);
	V34DataTx tx;
	tx.init(&p);
	tx.link.hget = zeros_get;
	tx.b1_left = b1;
	V34DataRx rx;
	rx.init(&p);
	Bits out;
	rx.link.hput = bits_put;
	rx.link.hctx = &out;
	u32 st = 0, sr = 0;
	for (s32 i = 0; i < 8 * 40 + 64; i++)
		rx.symbol(tx.symbol(&st, SCR_GPA), &sr, SCR_GPA);
	return out.b;
}

} // namespace

/* B1 is P mapping frames of ones, then the link's zeros */
TEST(V34B1, OnesThenLink)
{
	for (s16 n = 2; n <= 12; n++) {
		V34Params p;
		ASSERT_EQ(p.init(V34_BAUD_3200, n, 1), 0) << "n " << n;
		std::vector<unsigned char> b = run(n, p.P, &p);
		/* the bits of P mapping frames: P x 8 symbols */
		size_t nb1 = static_cast<size_t>(lround(
			p.rate * 8.0 * p.P / v34_symbol_rate(V34_BAUD_3200)));
		ASSERT_GT(b.size(), nb1 + 200) << "n " << n;
		size_t ones = 0, zeros = 0;
		for (size_t i = 0; i < nb1; i++)
			ones += b[i];
		for (size_t i = nb1; i < nb1 + 200; i++)
			zeros += !b[i];
		EXPECT_EQ(ones, nb1) << "n " << n;
		EXPECT_EQ(zeros, 200u) << "n " << n;
	}
}

/* without B1, the link's bits from the first frame */
TEST(V34B1, NoneLinkFirst)
{
	V34Params p;
	std::vector<unsigned char> b = run(10, 0, &p);
	ASSERT_GT(b.size(), 200u);
	size_t zeros = 0;
	for (size_t i = 0; i < 200; i++)
		zeros += !b[i];
	EXPECT_EQ(zeros, 200u);
}
