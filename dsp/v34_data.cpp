/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    v34_data.cpp - V.34 data mode (section 9/V.34): framing, shell
 *                 mapping, differential encoding, the 16, 32 and 64
 *                 state 4D trellis codes and superframe
 *                 synchronisation
 *
 *    With precoding and non-linear encoding when the remote asks for
 *    them (9.6.2, 9.7/V.34).  As the original library does:
 *    - the trellis output Y0 of a 4D symbol is the low bit of the
 *      encoder state before that symbol's labels are shifted in, with
 *      the state recursions of Figures 10 to 12/V.34 (for the 32 and
 *      64 state codes the original's Convolve32/Convolve64 tables give
 *      the same encoder inputs as Table 13/V.34)
 *    - the superframe inversion pattern starts at its bit 2J - 2 with
 *      the first 4D symbol of the data signal
 *
 *    The receiver decodes the trellis code with a Viterbi decoder.
 *
 */

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

#include "dm_types.h"
#include "bits.h"
#include "v34.h"

namespace dsp {

/* 0x5FEE, least significant bit first: the superframe inversions */
static const unsigned char v34_sync_pattern[16] = {
	0, 1, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 0
};

/* the bit of it that the data signal starts at, 2J - 2, for J data frames
   in a superframe (0 for V.FC, which has none and does not use it) */
static s16 sync_start(s16 J)
{
	return J > 0 ? static_cast<s16>(2 * J - 2) : 0;
}

/* 2D subset labels by ((x - 1) & 6) / 2 + 2 * ((y - 1) & 6) */
static constexpr unsigned char v34_subset[16] = {
	0, 7, 4, 3, 5, 2, 1, 6, 4, 3, 0, 7, 1, 6, 5, 2
};

/* the encoder inputs from the subset labels of a 4D symbol:
   Y1 | Y2 << 1 | Y3 << 2 | Y4 << 3 */
static constexpr s16 conv_in(s16 s0, s16 s1)
{
	constexpr unsigned char row[4][8] = {
		{ 0, 0, 1, 1, 0, 0, 1, 1 },
		{ 3, 2, 2, 3, 3, 2, 2, 3 },
		{ 1, 1, 0, 0, 1, 1, 0, 0 },
		{ 2, 3, 3, 2, 2, 3, 3, 2 },
	};
	return row[s0 & 3][s1] | (s0 & 2) << 1 | ((s0 ^ s1) & 4) << 1;
}

/* the next encoder state; its low bit is Y0.  Only to build
   v34_trellis (below): the coders look it up there */
static constexpr s16 trellis_calc(s16 states, s16 st, s16 y)
{
	s16 y0 = st & 1, y1 = y & 1, y2 = (y >> 1) & 1;
	s16 y3 = (y >> 2) & 1, y4 = (y >> 3) & 1;
	s16 r[6] = {}, i = 0;

	switch (states) {
	case 16:        /* Figure 10 */
		return (st >> 1) ^ (y1 | y2 << 1 | y2 << 2) ^
		       (y0 << 2) ^ (y0 << 3);
	case 32:        /* Figure 11 */
		return (st >> 1) ^ (y2 | y4 << 1 | y1 << 2 | y2 << 3 |
				    y0 << 4);
	}
	/* Figure 12 */
	for (i = 0; i < 6; i++)
		r[i] = (st >> i) & 1;
	return (r[1] ^ r[3] ^ y2) |
	       r[0] << 1 |
	       r[3] << 2 |
	       (r[3] ^ y1 ^ r[4]) << 3 |
	       (r[2] ^ y3 ^ (r[3] & y2) ^ r[4] ^ r[5]) << 4 |
	       (y4 ^ r[4] ^ r[5] ^ (r[3] & (y1 ^ r[4]))) << 5;
}

/* the 16, 32 and 64 state codes' next states, all of them: 3 kB,
   built at compile time (see v34.h) */
static constexpr V34TrellisTab trellis_tab()
{
	V34TrellisTab t = {};
	for (s16 c = 0; c < 3; c++) {
		const s16 states = static_cast<s16>(16 << c);
		for (s16 st = 0; st < states; st++)
			for (s16 y = 0; y < 16; y++)
				t.next[c][st][y] = static_cast<unsigned char>(
					trellis_calc(states, st, y));
	}
	/* the decoder's groups (see v34.h) */
	t.ok = true;
	for (s16 c = 0; c < 3; c++) {
		const s16 states = static_cast<s16>(16 << c), ny = c ? 16 : 4;
		const s16 gs = static_cast<s16>(states / 4);
		s16 key[4] = {}, cnt[4] = {}, groups = 0, seen[64] = {};
		for (s16 y = 0; y < 16; y++)
			t.red[c][y] = static_cast<unsigned char>(
				c == 1 ? (y & 3) | (y >> 3) << 2 : y);
		/* the states that go to the same states are a group */
		for (s16 st = 0; st < states; st++) {
			s16 low = 64, g = 0;
			for (s16 y = 0; y < ny; y++)
				if (t.next[c][st][y] < low)
					low = t.next[c][st][y];
			while (g < groups && key[g] != low)
				g++;
			if (g == groups) {
				if (groups == 4) {
					t.ok = false;
					continue;
				}
				key[groups++] = low;
			}
			if (cnt[g] == gs) {
				t.ok = false;
				continue;
			}
			t.grp_src[c][g][cnt[g]++] = static_cast<unsigned char>(st);
		}
		for (s16 g = 0; g < 4; g++) {
			if (cnt[g] != gs) {
				t.ok = false;
				continue;
			}
			const s16 s0 = t.grp_src[c][g][0];
			for (s16 y = 0; y < ny; y++)
				t.grp_dst[c][g][t.red[c][y]] = t.next[c][s0][y];
			for (s16 u = 0; u < gs; u++)
				seen[t.grp_dst[c][g][u]]++;
			for (s16 i = 0; i < gs; i++) {
				const s16 st = t.grp_src[c][g][i];
				s16 w = -1;
				for (s16 y = 0; y < ny; y++)
					if (t.next[c][st][y] == t.grp_dst[c][g][0])
						w = t.red[c][y];
				if (w < 0) {
					t.ok = false;
					continue;
				}
				t.grp_w[c][g][i] = static_cast<unsigned char>(
					w | (st & 1) << 4);
				for (s16 y = 0; y < ny; y++)
					if (t.red[c][y] >= gs ||
					    t.next[c][st][y] !=
					    t.grp_dst[c][g][t.red[c][y] ^ w])
						t.ok = false;
			}
		}
		for (s16 ns = 0; ns < states; ns++)
			if (seen[ns] != 1)
				t.ok = false;
	}
	for (s16 l0 = 0; l0 < 8; l0++)
		for (s16 l1 = 0; l1 < 8; l1++)
			t.conv[l0 * 8 + l1] =
				static_cast<unsigned char>(conv_in(l0, l1));
	/* the decoder's pairs of labels (see v34.h) */
	for (s16 n = 0; n < 2; n++) {
		const s16 ny = n ? 16 : 4;
		s16 cnt[32] = {};
		for (s16 l = 0; l < 64; l++) {
			const s16 g = static_cast<s16>(
				(t.conv[l] & (ny - 1)) +
				(((l >> 3) ^ l) & 1) * ny);
			if (cnt[g] == 32 / ny) {
				t.ok = false;
				continue;
			}
			t.pair[n][g][cnt[g]++] = static_cast<unsigned char>(l);
		}
		for (s16 g = 0; g < 2 * ny; g++)
			if (cnt[g] != 32 / ny)
				t.ok = false;
	}
	return t;
}
static constexpr V34TrellisTab v34_trellis_c = trellis_tab();
static_assert(v34_trellis_c.ok, "a trellis code without the group form");
const V34TrellisTab v34_trellis = v34_trellis_c;

/* the next encoder state; its low bit is Y0 */
static inline s16 trellis_next(s16 states, s16 st, s16 y)
{
	return v34_trellis_rows(states)[st][y];
}

/* the 2D subset label (0..7) of the point (x, y), odd coordinates */
static s16 subset_label(s16 x, s16 y)
{
	return v34_subset[((x - 1) & 6) / 2 + 2 * ((y - 1) & 6)];
}

/* for V.92's trellis code (6.4.4/V.92): the same converter and encoders */
s16 v34_conv_in(s16 s0, s16 s1) { return conv_in(s0, s1); }
/* (see v34.h) */
s16 v34_trellis_next(s16 states, s16 st, s16 y)
{
	return trellis_next(states, st, y);
}
/* (see v34.h) */
s16 v34_subset_label(s16 x, s16 y) { return subset_label(x, y); }

/* clockwise by k quarter turns */
static void rotate(s16 *x, s16 *y, s16 k)
{
	s16 t;
	for (k &= 3; k; k--) {
		t = *x;
		*x = *y;
		*y = -t;
	}
}


/*
 *    parameters and shell mapping (9.2, 9.4/V.34)
 */

/* the shell mapping tables of 9.4/V.34 for M rings: g2 and g4, the
   numbers of ring pairs and quadruples with each sum, and z8, the number
   of ring 8-tuples with a sum below each value; -1 when M is out of
   range */
s16 V34Params::shell_tables()
{
	s16 M_ = M, i, j;
	if (M_ < 1 || 2 * M_ - 1 > V34_G2_LEN || 8 * M_ - 6 > V34_Z8_LEN)
		return -1;
	zero(g2);
	zero(g4);
	for (i = 0; i < M_; i++)
		for (j = 0; j < M_; j++)
			g2[i + j]++;
	for (i = 0; i < 2 * M_ - 1; i++)
		for (j = 0; j < 2 * M_ - 1; j++)
			g4[i + j] += g2[i] * g2[j];
	z8[0] = 0;
	for (i = 0; i < 8 * M_ - 7; i++) {
		u64 g8 = 0;
		for (j = 0; j <= i; j++)
			if (j < 4 * M_ - 3 && i - j < 4 * M_ - 3)
				g8 += g4[j] * g4[i - j];
		z8[i + 1] = z8[i] + g8;
	}
	return 0;
}

/* g2(i), 0 outside the table */
u64 V34Params::g2p(s16 i) const
{
	return i >= 0 && i < 2 * M - 1 ? g2[i] : 0;
}

/* g4(i), 0 outside the table */
u64 V34Params::g4p(s16 i) const
{
	return i >= 0 && i < 4 * M - 3 ? g4[i] : 0;
}

/* the mean power of the points of a frame with k shell mapping bits;
   with theta, of the points through the non-linear encoder (9.7/V.34)
   for points of mean power e0 */
f64 V34Params::frame_power(s16 k, f64 theta, f64 e0) const
{
	s16 M_ = M, m;
	s32 i;
	f64 ringp[V34_MAX_RINGS];

	for (m = 0; m < M_; m++) {
		f64 s = 0;
		for (i = 0; i < 1 << q; i++) {
			const signed char *v = v34_quarter[(m << q) + i];
			f64 e = v[0] * v[0] + v[1] * v[1], z;
			z = theta * e / e0;
			z = 1 + z / 6 + z * z / 120;
			s += e * z * z;
		}
		ringp[m] = s / (1 << q);
	}
	if (k == 0)
		return ringp[0];
	return shell_power(ringp, k);
}

/* (see v34.h) */
f64 V34Params::shell_power(const f64 *ringp, s16 k) const
{
	s16 M_ = M;
	s32 a, m, i;
	f64 left = ldexp(1, k), e = 0;
	f64 g7[8 * V34_MAX_RINGS];

	/* 7-tuples of rings by their sum */
	for (a = 0; a <= 7 * (M_ - 1); a++) {
		g7[a] = 0;
		for (i = 0; i <= a; i++) {
			f64 g3 = 0;
			for (m = 0; m < M_ && m <= a - i; m++)
				g3 += static_cast<f64>(g2p(a - i - m));
			g7[a] += static_cast<f64>(g4p(i)) * g3;
		}
	}
	for (a = 0; a <= 8 * (M_ - 1) && left > 0; a++) {
		f64 g8 = static_cast<f64>(z8[a + 1] - z8[a]), take,
		       ea = 0;
		take = g8 < left ? g8 : left;
		for (m = 0; m < M_ && m <= a; m++)
			if (a - m <= 7 * (M_ - 1))
				ea += g7[a - m] * ringp[m];
		e += take * ea / g8;
		left -= take;
	}
	return e / ldexp(1, k);
}

/* the data mode parameters at symbol rate baud (V34_BAUD_*) and n *
   2400 bit/s (and the auxiliary channel's 200 when aux_), minimum or
   expanded shaping (Table 10/V.34): frame
   sizes, the switching pattern, the point spacing at the training
   power; 16 states, no precoding, no non-linear encoding.  Returns -1
   when the rate is not allowed at that symbol rate. */
s16 V34Params::init(s16 baud, s16 n, s16 expanded, s16 aux_)
{
	const struct v34_rate *rt;
	f64 pw;

	reinit(*this);
	if (baud < 0 || baud >= V34_NBAUDS || n < 1 || n > 14)
		return -1;
	rt = aux_ ? &v34_aux_rates[baud][n - 1] : &v34_rates[baud][n - 1];
	if (!rt->b)
		return -1;
	rate = 2400 * n;
	aux = aux_ ? 1 : 0;
	W = v34_aux_w(baud);
	states = 16;
	theta = 0;
	nl_gain = 1;
	b = rt->b;
	M = expanded ? rt->m_exp : rt->m_min;
	J = v34_bauds[baud].J;
	P = v34_bauds[baud].P;
	if (b > 12) {
		K = b - 12;
		while (K >= 32) {
			K -= 8;
			q++;
		}
	}
	/* high mapping frames per data frame (8.2/V.34), of the bits of
	   both channels */
	r = (rate + (aux ? 200 : 0)) * 28 / (J * 100) - (b - 1) * P;
	if (shell_tables() || (M << q) > 416)
		return -1;
	pw = frame_power(K);
	if (b > 12)
		pw = (r * pw + (P - r) * frame_power(K - 1)) / P;
	/* the same power as the 4 point training signals */
	g = static_cast<f32>(sqrt(2 / pw));
	pw_ = pw;
	w = b < 56 ? 1 : 2;
	return 0;
}

/* 9.7/V.34 with theta = 0.3125: the transmitter keeps its power (the
   note in 10.1.3), the receiver scales back before decoding */
void V34Params::set_nonlinear(f64 theta_)
{
	f64 pw;

	theta = static_cast<f32>(theta_);
	nl_gain = 1;
	if (theta <= 0)
		return;
	pw = frame_power(K, theta, pw_);
	if (b > 12)
		pw = (r * pw + (P - r) * frame_power(K - 1, theta, pw_)) / P;
	nl_gain = static_cast<f32>(sqrt(pw_ / pw));
}

/* precoding with the coefficients h_ of an MP sequence (14 fractional
   bits; all zero: none), the point spacing g made smaller for the same
   power */
void V34Params::set_precoder(const s16 h_[6])
{
	f64 pw = 2 / (g * g);
	s16 i;

	precode = 0;
	for (i = 0; i < 6; i++) {
		h[i] = h_[i];
		if (h_[i])
			precode = 1;
	}
	/* x(n) = u(n) + c(n) - p(n): u(n) plus a component uniform over
	   a 2^w square; the same power as without precoding */
	if (precode)
		g = static_cast<f32>(sqrt(2 / (pw + (1 << 2 * w) / 6.0)));
}

/* to the nearest multiple of 2^s; half way: to the smaller magnitude */
static s32 round_shift(s64 v, s16 s)
{
	return static_cast<s32>((v + (1LL << (s - 1)) - 1 + (v < 0)) >> s);
}

/* x(n) = y(n) - p(n) goes in: p(n + 1) and c(n + 1) */
void V34Params::precoder_push(V34Precoder *pc, s16 yr, s16 yi) const
{
	s64 qr = 0, qi = 0;
	s16 k;

	for (k = 2; k > 0; k--) {
		pc->x[k][0] = pc->x[k - 1][0];
		pc->x[k][1] = pc->x[k - 1][1];
	}
	pc->x[0][0] = static_cast<s32>(yr) * 128 - pc->p[0];
	pc->x[0][1] = static_cast<s32>(yi) * 128 - pc->p[1];
	for (k = 0; k < 3; k++) {
		s64 xr = pc->x[k][0], xi = pc->x[k][1];
		s16 hr = h[2 * k], hi = h[2 * k + 1];
		qr += xr * hr - xi * hi;
		qi += xr * hi + xi * hr;
	}
	pc->p[0] = round_shift(qr, 14);
	pc->p[1] = round_shift(qi, 14);
	pc->c[0] = round_shift(pc->p[0], 7 + w) << w;
	pc->c[1] = round_shift(pc->p[1], 7 + w) << w;
}

/* the bit of the modulo encoder (9.6.3.3) for c(n) */
s16 V34Precoder::c_parity() const
{
	return ((c[0] + c[1]) >> 1) & 1;
}

/* the shell mapper (9.4/V.34): the rings m[0..7] of a mapping frame
   from the value r0 of its shell mapping bits */
void V34Params::shell_map(u32 r0, s16 m[8]) const
{
	u64 r1, r2, r3, r4, r5, t;
	s16 b_, c, d, e, f, g_, h_, M_ = M;
	s32 a;

	for (a = 1; a < 8 * M_ - 6 && z8[a] <= r0; a++)
		;
	a--;
	r1 = r0 - z8[a];
	for (b_ = 0; ; b_++) {
		t = g4p(b_) * g4p(a - b_);
		if (r1 < t)
			break;
		r1 -= t;
	}
	r2 = r1 % g4p(b_);
	r3 = r1 / g4p(b_);
	for (c = 0; ; c++) {
		t = g2p(c) * g2p(b_ - c);
		if (r2 < t)
			break;
		r2 -= t;
	}
	r4 = r2;
	for (d = 0; ; d++) {
		t = g2p(d) * g2p(a - b_ - d);
		if (r3 < t)
			break;
		r3 -= t;
	}
	r5 = r3;
	e = static_cast<s16>(r4 % g2p(c));
	f = static_cast<s16>(r4 / g2p(c));
	g_ = static_cast<s16>(r5 % g2p(d));
	h_ = static_cast<s16>(r5 / g2p(d));
/* m[i], m[i + 1]: the pair of rings with index v among those with that
   sum */
#define PAIR(i, sum, v) do { \
		if ((sum) < M_) { m[i] = (v); m[(i) + 1] = (sum) - (v); } \
		else { m[(i) + 1] = M_ - 1 - (v); m[i] = (sum) - m[(i) + 1]; } \
	} while (0)
	PAIR(0, c, e);
	PAIR(2, b_ - c, f);
	PAIR(4, d, g_);
	PAIR(6, a - b_ - d, h_);
#undef PAIR
}

/* the index of the ring pair (x, y) among those with its sum, as
   shell_map() numbers them */
s16 V34Params::pair_index(s16 x, s16 y) const
{
	return x + y < M ? x : M - 1 - y;
}

/* the inverse of shell_map(): r0 from the rings m[0..7] */
u32 V34Params::shell_demap(const s16 m[8]) const
{
	s16 a = 0, b_, c, d, i;
	u64 r_;

	for (i = 0; i < 8; i++)
		a += m[i];
	b_ = m[0] + m[1] + m[2] + m[3];
	c = m[0] + m[1];
	d = m[4] + m[5];
	r_ = z8[a];
	for (i = 0; i < b_; i++)
		r_ += g4p(i) * g4p(a - i);
	/* r1 = r2 + r3 g4(b) */
	{
		u64 r2 = 0, r3 = 0;
		for (i = 0; i < c; i++)
			r2 += g2p(i) * g2p(b_ - i);
		r2 += pair_index(m[0], m[1]) +
		      static_cast<u64>(pair_index(m[2], m[3])) *
			      g2p(c);
		for (i = 0; i < d; i++)
			r3 += g2p(i) * g2p(a - b_ - i);
		r3 += pair_index(m[4], m[5]) +
		      static_cast<u64>(pair_index(m[6], m[7])) *
			      g2p(d);
		r_ += r2 + r3 * g4p(b_);
	}
	return static_cast<u32>(r_);
}


/*
 *    transmitter
 */

/* the data transmitter with the parameters p_: differential, trellis
   and precoder states from zero, the superframe pattern from its bit
   2J - 2, a new mapping frame at the first symbol */
void V34DataTx::init(const V34Params *p_)
{
	reinit(*this);
	p = *p_;
	pat = sync_start(p_->J);
	v0 = v34_sync_pattern[pat];
	pos = 8;
	/* V.FC: its first frame is a short one */
	vfc_sh = p_->vfc_pat ? 1 : 0;
}

/* 9.7/V.34: x'(n) = (1 + z/6 + z^2/120) x(n), z = theta |x(n)|^2 over the
   average energy of x(n); the points are g x(n) and g^2 times that
   average is 2 */
cplx v34_nonlinear(cplx s, f32 theta)
{
	f32 z = theta * (s.re * s.re + s.im * s.im) / 2;
	return cplx_scale(s, 1 + z / 6 + z * z / 120);
}

/* the x(n) whose v34_nonlinear() is w: phi depends on |x| alone, so the
   magnitude r with r phi(r) = |w| (Newton's method from |w|: r phi(r)
   grows steadily), the direction w's */
cplx v34_nonlinear_inv(cplx w, f32 theta)
{
	f64 m = sqrt(static_cast<f64>(w.re) * w.re +
			static_cast<f64>(w.im) * w.im),
	       a = theta / 2.0, r = m;
	if (m <= 0 || theta <= 0)
		return w;
	for (s16 i = 0; i < 8; i++) {
		f64 r2 = r * r,
		       f = r * (1 + a * r2 / 6 + a * a * r2 * r2 / 120) - m,
		       df = 1 + a * r2 / 2 + a * a * r2 * r2 / 24;
		r -= f / df;
		if (fabs(f) < 1e-9)
			break;
	}
	return cplx_scale(w, static_cast<f32>(r / m));
}

/* the n primary channel bits of the next mapping frame into bits:
   ones while B1 has frames to send (b1_left), else the link's.  The
   caller counts the frame (b1_left) once */
void V34DataTx::frame_bits(unsigned char *bits, s16 n)
{
	if (b1_left > 0)
		std::fill_n(bits, n, 1);
	else
		link.get(bits, n);
}

/* the 8 symbols of the next mapping frame into sym[]: high or low by
   the switching pattern, its bits from link scrambled (scr, tap:
   the primary channel's scrambler), shell mapped, coded differentially
   and by the trellis code, precoded and through the non-linear encoder
   as set */
void V34DataTx::encode_frame(u32 *scr, s16 tap)
{
	const V34Params *p_ = &p;
	unsigned char bits[V34_MAX_B];
	s16 bb = p_->b, kk = p_->K, n = 0, i, j, m[8], ib[4], qb[8];
	u32 r0 = 0;

	sbc += p_->r;
	if (sbc >= p_->P)
		sbc -= p_->P;
	else if (bb > 12) {
		bb--;
		kk--;
	}
	/* an auxiliary channel bit in I1(i,0) of this frame (8.3/V.34):
	   one primary channel bit less, the aux bit unscrambled */
	if (p_->aux && (abc += p_->W) >= p_->P) {
		abc -= p_->P;
		frame_bits(bits, bb - 1);
		for (i = 0; i < bb - 1; i++)
			bits[i] = static_cast<unsigned char>(
				scramble(scr, tap, bits[i]));
		memmove(bits + kk + 1, bits + kk, bb - 1 - kk);
		bits[kk] = static_cast<unsigned char>(
			aux.get ? aux.get(aux.ctx) & 1 : 1);
	} else {
		frame_bits(bits, bb);
		for (i = 0; i < bb; i++)
			bits[i] = static_cast<unsigned char>(
				scramble(scr, tap, bits[i]));
	}
	if (b1_left > 0)
		b1_left--;
	if (p_->K) {
		for (i = 0; i < kk; i++)
			r0 |= static_cast<u32>(bits[n++]) << i;
		for (i = 0; i < 4; i++) {
			ib[i] = bits[n] | bits[n + 1] << 1 | bits[n + 2] << 2;
			n += 3;
			for (j = 0; j < 2; j++) {
				s16 k, v = 0;
				for (k = 0; k < p_->q; k++)
					v |= bits[n++] << k;
				qb[2 * i + j] = v;
			}
		}
		p_->shell_map(r0, m);
	} else {
		/* 9.3.2/V.34: 3 I bits in the first b - 8 4D symbols, 2 in
		   the others */
		for (i = 0; i < 4; i++) {
			ib[i] = bits[n] | bits[n + 1] << 1;
			n += 2;
			if (i < bb - 8)
				ib[i] |= bits[n++] << 2;
		}
		zero(m);
		zero(qb);
	}

	for (i = 0; i < 4; i++) {
		s16 x[2], y[2], k, rot, u0 = 0, c0 = 0, lab[2];
		z = (z + (ib[i] >> 1)) & 3;
		/* in the order of Table 11/V.34 */
		for (k = 0; k < 2; k++) {
			const signed char *v = v34_quarter[(m[2 * i + k] << p_->q) +
							   qb[2 * i + k]];
			if (k) {
				c0 ^= pc.c_parity();
				u0 = (state ^ v0 ^ c0) & 1;
			} else
				c0 = pc.c_parity();
			rot = k ? z + 2 * (ib[i] & 1) + u0 : z;
			x[k] = v[0];
			y[k] = v[1];
			rotate(&x[k], &y[k], rot);
			if (p_->precode) {
				s32 px = pc.p[0], py = pc.p[1];
				/* y(n) = u(n) + c(n) */
				x[k] += pc.c[0];
				y[k] += pc.c[1];
				p_->precoder_push(&pc, x[k], y[k]);
				sym[2 * i + k] =
					cplx_make(p_->g * (x[k] - px / 128.0f),
						  p_->g * (y[k] - py / 128.0f));
			} else
				sym[2 * i + k] = cplx_make(p_->g * x[k],
							      p_->g * y[k]);
			if (p_->theta > 0)
				sym[2 * i + k] = cplx_scale(
					v34_nonlinear(sym[2 * i + k], p_->theta),
					p_->nl_gain);
			lab[k] = subset_label(x[k], y[k]);
		}
		state = trellis_next(p_->states, state,
					conv_in(lab[0], lab[1]));
		/* superframe synchronisation: the first 4D symbol of each
		   half data frame */
		if (++half >= 2 * p_->P) {
			half = 0;
			if (++pat >= 2 * p_->J)
				pat = 0;
			v0 = v34_sync_pattern[pat];
		} else
			v0 = 0;
	}
}

/* the next data symbol, in units of the training points: a new mapping
   frame every 8 */
cplx V34DataTx::symbol(u32 *scr, s16 tap)
{
	if (pos >= 8) {
		if (p.vfc)
			vfc_frame(scr, tap);
		else
			encode_frame(scr, tap);
		pos = 0;
	}
	return sym[pos++];
}



/*
 *    receiver
 */

/* rotation << 9 | index of each odd point with |x|, |y| <= 45 */
static s16 lookup[46][46];

/* lookup[] from the quarter superconstellation and its rotations */
static void make_lookup(void)
{
	s16 i, k;
	for (auto &row : lookup)
		std::fill(std::begin(row), std::end(row), -1);
	for (i = 0; i < 416; i++)
		for (k = 0; k < 4; k++) {
			s16 x = v34_quarter[i][0], y = v34_quarter[i][1];
			rotate(&x, &y, k);
			lookup[(x + 45) / 2][(y + 45) / 2] =
				static_cast<s16>(k << 9 | i);
		}
}


/* the data receiver with the parameters p_ (those of the remote's
   transmitter) */
void V34DataRx::init(const V34Params *p_)
{
	reinit(*this);
	p = *p_;
	{
		static std::once_flag once;
		std::call_once(once, make_lookup);
	}
	viterbi_init();
	vfc_sh = p.vfc_pat ? 1 : 0;
	vvit.init();
}

/* the nearest point of the constellation in use to z (in units of the
   training points): its coordinates into *px, *py; returns its
   rotation << 9 | index, as lookup[] */
s16 V34Params::decide(cplx z, s16 *px, s16 *py) const
{
	f32 u = z.re / g, v = z.im / g, best = 1e9f;
	s32 x0 = 2 * static_cast<s32>(floorf(u / 2)) + 1,
	    y0 = 2 * static_cast<s32>(floorf(v / 2)) + 1;
	s16 dx, dy, ret = -1, lim = M << q;

	for (dx = -2; dx <= 2; dx += 2)
		for (dy = -2; dy <= 2; dy += 2) {
			s32 x = x0 + dx, y = y0 + dy;
			s16 e;
			f32 dd;
			if (x < -45 || x > 45 || y < -45 || y > 45)
				continue;
			e = lookup[(x + 45) / 2][(y + 45) / 2];
			if (e < 0 || (e & 511) >= lim)
				continue;
			dd = (u - x) * (u - x) + (v - y) * (v - y);
			if (dd < best) {
				best = dd;
				ret = e;
				*px = x;
				*py = y;
			}
		}
	if (ret < 0) {
		/* far outside: the outermost points nearby */
		f32 s = 45 / (fabsf(u) > fabsf(v) ? fabsf(u) : fabsf(v));
		cplx wz = cplx_make(z.re * s * 0.9f, z.im * s * 0.9f);
		if (s < 1)
			return decide(wz, px, py);
		*px = *py = 1;
		return 0;
	}
	return ret;
}

/* the bits of the mapping frame of the 8 decided points in e[]: shell
   demapping, the differential decoding of the rotations, descrambling
   (scr, tap), out to link */
void V34DataRx::decode_frame(u32 *scr, s16 tap)
{
	const V34Params *p_ = &p;
	unsigned char bits[V34_MAX_B];
	s16 bb = p_->b, kk = p_->K, n = 0, i, j, m[8];
	u32 r0;

	sbc += p_->r;
	if (sbc >= p_->P)
		sbc -= p_->P;
	else if (bb > 12) {
		bb--;
		kk--;
	}
	for (i = 0; i < 8; i++)
		m[i] = (e[i] & 511) >> p_->q;
	if (p_->K) {
		r0 = p_->shell_demap(m);
		for (i = 0; i < kk; i++)
			bits[n++] = (r0 >> i) & 1;
	}
	for (i = 0; i < 4; i++) {
		s16 re = e[2 * i] >> 9, ro = e[2 * i + 1] >> 9;
		s16 i32 = (re - z) & 3, rel = (ro - re) & 3;
		s16 nb = p_->K || i < bb - 8 ? 3 : 2;
		z = re;
		bits[n++] = rel >> 1;
		bits[n++] = i32 & 1;
		if (nb == 3)
			bits[n++] = i32 >> 1;
		for (j = 0; j < 2 && p_->K; j++) {
			s16 k, v = e[2 * i + j] & ((1 << p_->q) - 1);
			for (k = 0; k < p_->q; k++)
				bits[n++] = (v >> k) & 1;
		}
	}
	/* the auxiliary channel's bit in I1(i,0) (8.3/V.34): out of the
	   primary channel's, not scrambled */
	if (p_->aux && (abc += p_->W) >= p_->P) {
		abc -= p_->P;
		if (aux.put)
			aux.put(aux.ctx, bits[kk]);
		memmove(bits + kk, bits + kk + 1, n - kk - 1);
		n--;
	}
	for (i = 0; i < n; i++)
		bits[i] = static_cast<unsigned char>(
			descramble(scr, tap, bits[i]));
	/* B1 is ones (10.1.3.10/V.34): the first frames' bits as the
	   remote's change to data left them (the 3Com TC110's gave the
	   DTE a few octets of junk) */
	if (b1_left > 0) {
		b1_left--;
		std::fill_n(bits, n, 1);
	}
	link.put(bits, n);
}

/*
 *    Viterbi decoder for the 16 state code
 */

/* a point (x, y) as one int, and back */
#define PACK(x, y)      ((s32)(((x) & 0xFFFF) | (u32)(y) << 16))
#define UNPACK_X(v)     ((s16)((v) & 0xFFFF))
#define UNPACK_Y(v)     ((v) >> 16)

/* for each 2D subset label, the two residues (x mod 8, y mod 8) of its
   points, from v34_subset[] by the compiler */
struct SubsetCosets {
	s16 rx[8][2]{}, ry[8][2]{};

	/* fills the table */
	constexpr SubsetCosets()
	{
		s16 n[8]{};
		for (s16 i = 0; i < 16; i++) {
			s16 l = v34_subset[i];
			rx[l][n[l]] = static_cast<s16>(2 * (i % 4) + 1);
			ry[l][n[l]] = static_cast<s16>(2 * (i / 4) + 1);
			n[l]++;
		}
	}
};
static constexpr SubsetCosets subset_cosets;

/* the point of residue r (mod 8) nearest to u (the lower one of two at
   the same distance, as the searches) */
static inline s32 coset_nearest(f32 u, s16 r)
{
	return r + 8 * static_cast<s32>(ceilf((u - r) / 8 - 0.5f));
}

/*
 *    The nearest point of each 2D subset to (u, v) into dist[] and pt[]:
 *    the nearer of the nearest points of its two residues (8 apart each
 *    way), the same as a search of the 7 by 7 points around (u, v).
 *    valid(x, y) says whether a point is in use; false (and dist[], pt[]
 *    left as they may be) when one of the 16 is not, for the search.
 */
template <class Valid>
static bool subset_cosets_nearest(f32 u, f32 v, Valid valid,
				  f32 dist[8], s32 pt[8])
{
	s32 px[8][2], py[8][2];
	s16 i, j;

	for (i = 0; i < 8; i++)
		for (j = 0; j < 2; j++) {
			px[i][j] = coset_nearest(u, subset_cosets.rx[i][j]);
			py[i][j] = coset_nearest(v, subset_cosets.ry[i][j]);
			if (!valid(px[i][j], py[i][j]))
				return false;
		}
	for (i = 0; i < 8; i++) {
		f32 d0 = (u - px[i][0]) * (u - px[i][0]) +
			   (v - py[i][0]) * (v - py[i][0]),
		      d1 = (u - px[i][1]) * (u - px[i][1]) +
			   (v - py[i][1]) * (v - py[i][1]);
		/* (on a tie, the first in the search's order: x, then y) */
		bool first0 = px[i][0] < px[i][1] ||
			      (px[i][0] == px[i][1] && py[i][0] < py[i][1]);
		s16 k = d0 < d1 || (d0 == d1 && first0) ? 0 : 1;
		dist[i] = k ? d1 : d0;
		pt[i] = static_cast<s32>((px[i][k] & 0xFFFF) |
					 static_cast<u32>(py[i][k]) << 16);
	}
	return true;
}

/* (see v34.h) */
bool v34_subset_nearest_grid(f32 u, f32 v, s16 lim, f32 dist[8],
			     s32 pt[8])
{
	s32 x0 = 2 * static_cast<s32>(floorf(u / 2)) + 1,
	    y0 = 2 * static_cast<s32>(floorf(v / 2)) + 1;
	if (x0 < -lim + 6 || x0 > lim - 6 || y0 < -lim + 6 || y0 > lim - 6)
		return false;
	return subset_cosets_nearest(
		u, v,
		[lim](s32 x, s32 y) {
			return x >= -lim && x <= lim && y >= -lim && y <= lim;
		},
		dist, pt);
}

/* the nearest point of each 2D subset to (u, v) (in units of the grid):
   among the points in use, or with precoding on the whole grid */
void V34Params::subset_points(f32 u, f32 v, f32 dist[8],
			      s32 pt[8]) const
{
	s32 x0 = 2 * static_cast<s32>(floorf(u / 2)) + 1,
	    y0 = 2 * static_cast<s32>(floorf(v / 2)) + 1;
	s16 dx, dy, i, lim = M << q, edge = precode ? 261 : 45;

	/* inside: each subset's nearest point is the nearer of the
	   nearest points of its two residues, if all of them are in the
	   constellation; else the search below */
	if (x0 >= -edge + 6 && x0 <= edge - 6 && y0 >= -edge + 6 &&
	    y0 <= edge - 6 &&
	    subset_cosets_nearest(
		    u, v,
		    [this, lim](s32 x, s32 y) {
			    s16 e;
			    if (precode)
				    return true;
			    if (x < -45 || x > 45 || y < -45 || y > 45)
				    return false;
			    e = lookup[(x + 45) / 2][(y + 45) / 2];
			    return e >= 0 && (e & 511) < lim;
		    },
		    dist, pt))
		return;

	/* outside: from the edge */
	if (x0 > edge) x0 = edge;
	if (x0 < -edge) x0 = -edge;
	if (y0 > edge) y0 = edge;
	if (y0 < -edge) y0 = -edge;
	for (i = 0; i < 8; i++) {
		dist[i] = 1e30f;
		pt[i] = PACK(1, 1);
	}
	for (dx = -6; dx <= 6; dx += 2)
		for (dy = -6; dy <= 6; dy += 2) {
			s16 x = x0 + dx, y = y0 + dy, l;
			f32 dd;
			if (!precode) {
				s16 e;
				if (x < -45 || x > 45 || y < -45 || y > 45)
					continue;
				e = lookup[(x + 45) / 2][(y + 45) / 2];
				if (e < 0 || (e & 511) >= lim)
					continue;
			}
			l = subset_label(x, y);
			dd = (u - x) * (u - x) + (v - y) * (v - y);
			if (dd < dist[l]) {
				dist[l] = dd;
				pt[l] = PACK(x, y);
			}
		}
}

/* the Viterbi decoder and the superframe pattern at the start of the
   data signal */
void V34DataRx::viterbi_init()
{
	/* the encoder starts at 0, but a receiver rotated by 90, 180 or
	   270 degrees sees the code sequence of another start state */
	vit.init(-1);
	half = 0;
	pat = sync_start(p.J);
	v0 = v34_sync_pattern[pat];
}

/* a decided channel output point y(n): with precoding u(n) = y(n) - c(n),
   as the transmitter's precoder had it */
void V34DataRx::point(s32 pt, u32 *scr, s16 tap)
{
	s16 x = UNPACK_X(pt), y = UNPACK_Y(pt), e_ = -1;

	if (p.precode) {
		s32 cx = pc.c[0], cy = pc.c[1];
		p.precoder_push(&pc, x, y);
		x -= cx;
		y -= cy;
	}
	if (x >= -45 && x <= 45 && y >= -45 && y <= 45)
		e_ = lookup[(x + 45) / 2][(y + 45) / 2];
	/* (after an error u(n) can be out of the constellation: the shell
	   demapper's tables end at its last ring) */
	if (e_ >= 0 && (e_ & 511) >= p.M << p.q)
		e_ &= ~511;
	e[pos++] = e_ < 0 ? 0 : e_;
	if (pos == 8) {
		decode_frame(scr, tap);
		pos = 0;
	}
}

/* z: the equalized symbol, in units of the training points (with
   precoding: equalized to 1 + H(z)); returns the (tentative) decided
   point for the adaptation */
cplx V34DataRx::symbol(cplx z_, u32 *scr, s16 tap)
{
	const V34Params *p_ = &p;
	f32 u = z_.re / p_->g, v = z_.im / p_->g;
	cplx ret;
	s32 out[2];

	if (p_->vfc)
		return vfc_symbol(z_, scr, tap);

	if (p_->precode) {
		/* z is y(n) + noise (the receiver's equalizer includes
		   1 + H(z)): the nearest point of the grid */
		f32 yu = 2 * floorf(u / 2) + 1, yv = 2 * floorf(v / 2) + 1;
		yu = yu > 261 ? 261 : yu < -261 ? -261 : yu;
		yv = yv > 261 ? 261 : yv < -261 ? -261 : yv;
		ret = cplx_make(p_->g * yu, p_->g * yv);
	} else {
		s16 x, y;
		p_->decide(z_, &x, &y);
		ret = cplx_make(p_->g * x, p_->g * y);
	}
	if (!half2) {
		p_->subset_points(u, v, da, ca);
		half2 = 1;
	} else {
		f32 db[8];
		s32 cb[8];
		p_->subset_points(u, v, db, cb);
		half2 = 0;
		s16 got = vit.step(p.states, v0, da, ca, db, cb, out);
		/* the superframe inversions, as the transmitter */
		if (++half >= 2 * p.P) {
			half = 0;
			if (++pat >= 2 * p.J)
				pat = 0;
			v0 = v34_sync_pattern[pat];
		} else
			v0 = 0;
		if (got) {
			point(out[0], scr, tap);
			point(out[1], scr, tap);
		}
	}
	return ret;
}

} // namespace dsp
