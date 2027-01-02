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

/* with precoding, symbols that no transmitter sends: each point that the
   receiver gives to its shell demapper is in the constellation */
TEST(V34Data, PrecodedNoiseInConstellation)
{
	for (s16 n = 2; n <= 12; n++) {
		V34Params p;
		ASSERT_EQ(p.init(V34_BAUD_3200, n, 1), 0) << "n " << n;
		p.precode = 1;
		V34DataRx rx;
		rx.init(&p);
		Bits out;
		rx.link.hput = bits_put;
		rx.link.hctx = &out;
		u32 sr = 0, seed = 1;
		/* -1 to 1, the same in each run */
		auto noise = [&seed]() {
			seed = seed * 1664525u + 1013904223u;
			return static_cast<f32>(seed >> 8) / 8388608.0f - 1;
		};
		for (s32 i = 0; i < 4000; i++) {
			f32 re = 40 * p.g * noise(), im = 40 * p.g * noise();
			rx.symbol(cplx_make(re, im), &sr, SCR_GPA);
			for (s16 v : rx.e)
				ASSERT_LT(v & 511, p.M << p.q)
					<< "n " << n << " symbol " << i;
		}
		EXPECT_GT(out.b.size(), 1000u) << "n " << n;
	}
}

namespace {

/* the link's bits taken so far, as the encoder's frames asked */
struct Taken {
	s32 n = 0;
};

/* n bits from the link: zeros, and n counted */
void count_get(void *ctx, unsigned char *bits, s32 n)
{
	static_cast<Taken *>(ctx)->n += n;
	for (s32 i = 0; i < n; i++)
		bits[i] = 0;
}

} // namespace

/* V34Tx::start_data() (every V.34 data mode: AT+MS=34, V.90's and
   x2's upstream) sends B1 first: the link gives no bits for the first
   P mapping frames, then gives bits (issue #274: V.42 started in the
   last third of B1) */
TEST(V34B1, StartDataSendsB1)
{
	static const s16 bauds[] = { V34_BAUD_3200, V34_BAUD_3429 };
	for (s16 baud : bauds)
		for (s16 n = 2; n <= 14; n++) {
			V34Params p;
			if (!v34_rates[baud][n - 1].b ||
			    p.init(baud, n, 1))
				continue;
			Taken t;
			V34Tx tx;
			tx.init(baud, 0, 1);
			tx.start_data(&p, CoreBits{ nullptr, count_get,
						    nullptr, &t });
			EXPECT_EQ(tx.dtx.b1_left, p.P) << "n " << n;
			u32 st = 0;
			for (s32 i = 0; i < 8 * p.P; i++)
				tx.dtx.symbol(&st, SCR_GPC);
			EXPECT_EQ(t.n, 0) << "baud " << baud << " n " << n;
			for (s32 i = 0; i < 8; i++)
				tx.dtx.symbol(&st, SCR_GPC);
			EXPECT_GT(t.n, 0) << "baud " << baud << " n " << n;
		}
}
