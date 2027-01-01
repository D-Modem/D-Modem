/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    v34.h - ITU V.34 data pump: shared definitions
 *
 */

#ifndef __V34_H__
#define __V34_H__

#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include "dm_types.h"
#include "bits.h"
#include "qam.h"

namespace dsp {

/* symbol rates, in the order of the INFO and MP fields */
enum {
	V34_BAUD_2400,
	V34_BAUD_2743,
	V34_BAUD_2800,
	V34_BAUD_3000,
	V34_BAUD_3200,
	V34_BAUD_3429,
	V34_NBAUDS
};

struct v34_baud {
	s16 nominal;            /* rounded symbol rate */
	s16 a, c;               /* symbol rate = 2400 * a / c */
	s16 d[2], e[2];         /* carrier = symbol rate * d / e (low, high) */
	s16 J, P;               /* data frame: J mapping frames, P per frame */
};
extern const struct v34_baud v34_bauds[V34_NBAUDS];

/* the symbol rate of V34_BAUD_* b, in symbols/s */
static inline f32 v34_symbol_rate(s16 b)
{
	return 2400.0f * v34_bauds[b].a / v34_bauds[b].c;
}

/* the carrier of symbol rate b, low (0) or high (1), in Hz */
static inline f32 v34_carrier(s16 b, s16 high)
{
	return v34_symbol_rate(b) * v34_bauds[b].d[high] / v34_bauds[b].e[high];
}

struct v34_rate {
	s16 b, m_min, m_exp;
};
extern const struct v34_rate v34_rates[V34_NBAUDS][14];
/* and with the auxiliary channel: N * 2400 + 200 bit/s in all */
extern const struct v34_rate v34_aux_rates[V34_NBAUDS][14];
/* the auxiliary channel's bits per data frame W (8.3/V.34) */
static inline s16 v34_aux_w(s16 baud)
{
	return baud == V34_BAUD_2743 || baud == V34_BAUD_3429 ? 7 : 8;
}

/* the auxiliary channel's 200 bit/s (8.3/V.34; unscrambled): get() the
   next bit to send, put() one received; with no get(), ones (an idle
   clear secondary channel, Annex A.3.1.1), with no put() nothing */
struct V34Aux {
	void *ctx = nullptr;
	s16 (*get)(void *ctx) = nullptr;
	void (*put)(void *ctx, s16 bit) = nullptr;
};
extern const signed char v34_quarter[416][2];
extern const cplx v34_trn4[4];
cplx v34_pp(s32 i);

/* MP style frames coming in (bits.h): V.90's Ja and CP, V.92's Ja,
   CPt, CPu, CPus and SUVu.  After a sync of 17 ones and a zero their
   bits go into b, their length from their header, their CRC checked at
   the end (v90.cpp) */
#define SYNC_FRAME_MAX  3000
struct SyncFrames {
	enum Kind {
		DIL90,          /* V.90's Ja: its length at bit 50 */
		DIL92,          /* V.92's Ja */
		CP90,           /* V.90's CP and CPt: at bit 129 */
		CP92,           /* V.92's CPt and CPu, and CPus and SUVu of 51
				   bits */
	};
	/* add() and bit() */
	enum { NONE = 0, GOOD = 1, BAD_CRC = -1, BAD_LENGTH = -2 };

	Kind kind;
	s16 max;                /* the longest frame taken */
	u32 sr;                 /* bit()'s last bits, the newest in bit 0 */
	unsigned char b[SYNC_FRAME_MAX];
	s16 n;                  /* bits in b: 0, none (looking for a sync) */
	s16 len;                /* the frame's length, 0 until known */

	/* cleared, for frames of kind k of max_len bits at most */
	void init(Kind k, s16 max_len = SYNC_FRAME_MAX);
	/* a frame begins: its sync in b */
	void start();
	/* in a frame */
	bool busy() const { return n != 0; }
	/* the frame in progress dropped */
	void drop() { n = 0; }
	/* a bit of the frame start() began: GOOD when it ends with a good
	   CRC (len bits in b), BAD_CRC with a bad one, BAD_LENGTH when its
	   header gives no length it may have (the frame dropped), NONE
	   until then */
	s16 add(s16 x);
	/* a bit, the sync looked for in them (sr) while not busy(); as
	   add() */
	s16 bit(s16 x);
};

/* MP sequence contents (10.1.3.12/V.34) */
struct V34Mp {
	s16 type;
	s16 rate_ca, rate_ac;   /* maximum data rates, N * 2400 */
	s16 aux, trellis, nonlinear, expanded, ack;
	s16 rate_mask;          /* bit 0: 2400 .. bit 13: 33600 */
	s16 asym;
	s16 vfc;                /* bit 34 (reserved in V.34): V.FC's data
				   mode, D-Modem's own */
	s16 h[6];               /* precoding coefficients (type 1) */

	s16 build(unsigned char *b) const;
	s16 parse(const unsigned char *b, s16 len);
};

/*
 *    data mode (v34_data.cpp)
 */
#define V34_MAX_RINGS   18
#define V34_G2_LEN      (2 * V34_MAX_RINGS - 1)
#define V34_G4_LEN      (4 * V34_MAX_RINGS - 3)
#define V34_Z8_LEN      (8 * V34_MAX_RINGS - 6)
#define V34_MAX_B       80

struct V34Precoder;

struct V34Params {
	s32 rate;               /* bit/s */
	s16 b;                  /* bits in a high mapping frame */
	s16 K, q, M;            /* shell mapping bits, uncoded bits, rings */
	s16 J, P, r;            /* data frames per superframe, mapping frames
				   per data frame, high frames among them */
	s16 aux, W;             /* the auxiliary channel is on: its bits per
				   data frame */
	f32 g;                /* half the point spacing, in units of the
				   training points */
	s16 states;             /* of the trellis code: 16, 32 or 64 */
	s16 h[6];               /* precoding coefficients, 14 fractional
				   bits: h(1) re, im, h(2) re, ... */
	s16 precode, w;         /* h is not zero; c(n) in multiples of
				   2^w */
	f32 theta;            /* non-linear encoder (9.7/V.34): 0 or
				   0.3125 (the receiver undoes it) */
	f32 nl_gain;          /* after it: the power without it */
	f64 pw_;             /* mean power of the points (integers) */
	u64 g2[V34_G2_LEN], g4[V34_G4_LEN], z8[V34_Z8_LEN];
	/* V.FC's data mode instead (vfc_data.cpp): b bits in a long
	   frame, K = 16 + vfc_k of them shell mapped, the short frames'
	   pattern (bit 1: one bit short; vfc_pat, then each cycle of it
	   from the low bit), states 8 or 32 */
	s16 vfc, vfc_k, vfc_pat;

	s16 shell_tables();
	u64 g2p(s16 i) const;
	u64 g4p(s16 i) const;
	f64 frame_power(s16 k, f64 theta = 0, f64 e0 = 1) const;
	/* the mean power of a frame of k shell mapping bits whose ring m
	   has the mean power ringp[m] */
	f64 shell_power(const f64 *ringp, s16 k) const;
	/* V.FC's data mode at symbol rate baud and n * 2400 bit/s (6 to
	   12), its 8 or 32 state code; -1 when not allowed */
	s16 vfc_init(s16 baud, s16 n, s16 states_);
	/* V.FC: the nearest point of each subset to (u, v), in the
	   constellation's units: its distance squared and index << 3 |
	   subset (or -1) */
	void vfc_subsets(f32 u, f32 v, f32 dist[8], s16 pt[8]) const;
	void set_nonlinear(f64 theta_);
	/* n: the primary channel's rate in units of 2400 bit/s, aux: the
	   auxiliary channel's 200 bit/s on top; returns -1 when not
	   allowed */
	s16 init(s16 baud, s16 n, s16 expanded, s16 aux = 0);
	/* precoding with the coefficients of an MP sequence */
	void set_precoder(const s16 h_[6]);
	void precoder_push(V34Precoder *pc, s16 yr, s16 yi) const;
	void shell_map(u32 r0, s16 m[8]) const;
	s16 pair_index(s16 x, s16 y) const;
	u32 shell_demap(const s16 m[8]) const;
	s16 decide(cplx z, s16 *px, s16 *py) const;
	void subset_points(f32 u, f32 v, f32 dist[8],
			   s32 pt[8]) const;
};

/* the precoder's tap delay line (9.6.2/V.34) */
struct V34Precoder {
	s32 x[3][2];            /* x(n - 1) .. x(n - 3), units of 2^-7 */
	s32 p[2], c[2];         /* p(n) (units of 2^-7) and c(n) */

	s16 c_parity() const;
};

struct V34DataTx {
	V34Params p;
	CoreBits link;          /* the data */
	V34Aux aux;             /* the auxiliary channel's (p.aux) */
	s16 sbc;                /* high/low frame switching */
	s16 abc;                /* auxiliary channel multiplexing */
	s16 z, state, v0;       /* differential, trellis and sync state */
	s16 half, pat;          /* 4D symbols in the half data frame, sync
				   pattern position */
	V34Precoder pc;
	cplx sym[8];
	s16 pos;
	s16 b1_left;            /* B1's mapping frames still to send: ones
				   in place of the link's bits (0: the
				   link's bits from the first frame) */

	s16 vfc_sh;             /* V.FC: the short frame pattern's state */

	void init(const V34Params *p_);
	void frame_bits(unsigned char *bits, s16 n);
	void encode_frame(u32 *scr, s16 tap);
	void vfc_frame(u32 *scr, s16 tap);
	cplx symbol(u32 *scr, s16 tap);
};


#define V34_STATES      64      /* at most */
#define V34_TB          32      /* Viterbi decoding delay, 4D symbols */

/* the trellis code (9.6.3/V.34): the subset label of a 2D point (odd
   coordinates), the encoder input Y1 | Y2 << 1 | Y3 << 2 | Y4 << 3 of a
   4D symbol from its two labels, and the next encoder state (16, 32 or 64
   states; its low bit is Y0) */
s16 v34_subset_label(s16 x, s16 y);
/* the nearest point of each 2D subset to (u, v) on the grid of odd
   coordinates up to lim, from the subsets' residues; false when a point
   it needs is past lim (the caller then searches) */
bool v34_subset_nearest_grid(f32 u, f32 v, s16 lim, f32 dist[8],
			     s32 pt[8]);
s16 v34_conv_in(s16 s0, s16 s1);
/* the non-linear encoder (9.7/V.34) on a point s in units of the
   training points (their mean energy 2), and its inverse */
cplx v34_nonlinear(cplx s, f32 theta);
cplx v34_nonlinear_inv(cplx w, f32 theta);
s16 v34_trellis_next(s16 states, s16 st, s16 y);
/* every next state of the three codes: next[c][state][Y1..Y4], c 0, 1, 2
   for 16, 32 and 64 states (the 16 and 32 state codes use the first 16
   and 32 rows); the same as v34_trellis_next(), looked up */
struct V34TrellisTab {
	unsigned char next[3][64][16];
	/* the Viterbi decoder's view (Viterbi4d::step()).  Each code is
	   four groups of states / 4 states: every state of a group goes
	   to every state of one group, and to no other.  red[c][y]: the
	   input y without the bits that do not change the next state
	   (the 32 state code's Y3; y itself else).  grp_src[c][g]: the
	   states of group g, lowest first.  grp_dst[c][g][u]: the state
	   that the first of them goes to with the input of red u.
	   grp_w[c][g][i]: state i of the group goes to grp_dst[c][g][u]
	   with the input of red u ^ (grp_w[c][g][i] & 15); bit 4 of
	   grp_w[c][g][i] is the state's Y0.  pair[n][g]: the pairs of
	   subset labels l0 * 8 + l1 of each input and Y0 (g: the input,
	   + ny with Y0 1), lowest first; n 0: the 16 state code (8
	   inputs with Y0, 8 pairs each), n 1: the others (32, 2 each) */
	unsigned char red[3][16];
	unsigned char pair[2][32][8];
	unsigned char grp_src[3][4][16], grp_dst[3][4][16], grp_w[3][4][16];
	/* v34_conv_in(l0, l1) by l0 * 8 + l1 */
	unsigned char conv[64];
	bool ok;                /* each code has that form */
};
extern const V34TrellisTab v34_trellis;
/* the rows of the code of states (16, 32 or 64) */
static inline const unsigned char (*v34_trellis_rows(s16 states))[16]
{
	return v34_trellis.next[states == 16 ? 0 : states == 32 ? 1 : 2];
}
/* the code (0, 1, 2) of states 16, 32 or 64 */
static inline s16 v34_trellis_code(s16 states)
{
	return states == 16 ? 0 : states == 32 ? 1 : 2;
}

/* the Viterbi decoder of the 4D trellis code (9.6.3/V.34; V.92's PCM
   upstream codes the same way), TB 4D symbols behind: in, each 2D half's
   best point in each of its 8 subsets and that point's metric; out, the
   points of the 4D symbol TB - 1 back on the best path */
template <s16 TB>
struct Viterbi4d {
	f32 metric[V34_STATES];
	unsigned char prev[TB][V34_STATES];
	/* the path into each state at each time: the state before, and
	   which of that time's points (ga, gb) the 4D symbol was */
	unsigned char sel[TB][V34_STATES];
	s32 ga[TB][32], gb[TB][32];
	s16 t;
	s32 n;                  /* symbols decoded (it grows with the call) */

	/* the paths cleared: from any state (start < 0: a receiver turned
	   by 90, 180 or 270 degrees sees the code sequence of another start
	   state), or from start alone */
	void init(s16 start)
	{
		for (s16 s = 0; s < V34_STATES; s++)
			metric[s] = start < 0 || s == start ? 0 : 1e30f;
		t = n = 0;
	}

	/* add, compare and select for step() on code c (groups of GS
	   states), a group at a time: each state of the group (lowest
	   first) to each state it goes to; that state keeps the first
	   strictly smallest under 1e30.  A state with no path (metric
	   1e30) gives none.  In: gx and gi of step();
	   out: the new metrics m2, and the paths at t.  GS is a constant,
	   thus the compiler opens the loops and keeps a group's best
	   metrics in registers */
	template <int GS>
	void acs(s16 c, s16 v0, const f32 gx[2][4][16],
		 const unsigned char gi[32], f32 *m2)
	{
		const s16 tt = t;
		v0 &= 1;
		for (s16 grp = 0; grp < 4; grp++) {
			const unsigned char *src = v34_trellis.grp_src[c][grp];
			const unsigned char *dst = v34_trellis.grp_dst[c][grp];
			const unsigned char *wt = v34_trellis.grp_w[c][grp];
			f32 bm[GS];
			s32 bk[GS];
			for (s32 u = 0; u < GS; u++) {
				bm[u] = 1e30f;
				bk[u] = -1;
			}
			for (s32 i = 0; i < GS; i++) {
				const s32 from = src[i];
				const f32 ms = metric[from];
				if (ms >= 1e29f)
					continue;
				/* U0 = Y0 ^ V0 (no precoding: C0 = 0) */
				const f32 *row =
					gx[(wt[i] >> 4) ^ v0][wt[i] & 3];
				const s32 wh = wt[i] & 12;
				for (s32 ub = 0; ub < GS; ub += 4) {
					const f32 *gp = row + (ub ^ wh);
					for (s32 e = 0; e < 4; e++) {
						/* (as masks, which vectorise) */
						const f32 cv = ms + gp[e];
						const f32 bv = bm[ub + e];
						const s32 lt =
							-static_cast<s32>(cv < bv);
						bm[ub + e] = cv < bv ? cv : bv;
						bk[ub + e] = (bk[ub + e] & ~lt) |
							     (i & lt);
					}
				}
			}
			for (s32 u = 0; u < GS; u++) {
				const s32 ns = dst[u];
				m2[ns] = bm[u];
				if (bk[u] < 0)
					continue;
				const s32 from = src[bk[u]];
				sel[tt][ns] = gi[u ^ wt[bk[u]] ^ v0 << 4];
				prev[tt][ns] = static_cast<unsigned char>(from);
			}
		}
	}

	/* a 4D symbol on a code of states (16, 32 or 64): its halves'
	   subset metrics da, db and points ca, cb; v0 inverts Y0 (V.34's
	   superframe sync, 0 else).  1 with out[] the points of the 4D
	   symbol TB - 1 back, 0 while the paths fill */
	s16 step(s16 states, s16 v0, const f32 da[8],
		 const s32 ca[8], const f32 db[8],
		 const s32 cb[8], s32 out[2])
	{
		f32 gm[32], m2[V34_STATES], best;
		s16 g, s, y, bs, k, tt = t;
		/* the 16 state code only uses Y1 and Y2 */
		s16 ny = states == 16 ? 4 : 16;

		/* the best pair of subsets for each encoder input (Y1 Y2,
		   or Y1 to Y4) and Y0: the first of the smallest */
		const unsigned char (*pair)[8] = v34_trellis.pair[ny == 16];
		const s16 np = 32 / ny;
		for (g = 0; g < 2 * ny; g++) {
			s32 bp = pair[g][0];
			f32 m = da[bp >> 3] + db[bp & 7];
			for (k = 1; k < np; k++) {
				const s32 q = pair[g][k];
				const f32 mq = da[q >> 3] + db[q & 7];
				bp = mq < m ? q : bp;
				m = mq < m ? mq : m;
			}
			gm[g] = m;
			ga[tt][g] = ca[bp >> 3];
			gb[tt][g] = cb[bp & 7];
		}
		/* the inputs that go to the same state (red): the better of
		   them, the lower input when they are equal.  gi: its place
		   in gm, by Y0 * 16 + red */
		const s16 c = v34_trellis_code(states);
		f32 gr[2][16];
		unsigned char gi[32];
		for (g = 0; g < 2; g++)
			for (y = 0; y < 16; y++)
				gr[g][y] = HUGE_VALF;
		if (c != 1) {
			for (g = 0; g < 2; g++)
				for (y = 0; y < ny; y++) {
					gr[g][y] = gm[g * ny + y];
					gi[g * 16 + y] = static_cast<
						unsigned char>(g * ny + y);
				}
		} else {
			const unsigned char *red = v34_trellis.red[c];
			for (g = 0; g < 2; g++) {
				for (y = 0; y < ny; y++) {
					const s16 r = red[y], i = g * ny + y;
					if (gm[i] < gr[g][r]) {
						gr[g][r] = gm[i];
						gi[g * 16 + r] = static_cast<
							unsigned char>(i);
					}
				}
			}
		}
		/* gx[y0][x][u] = gr[y0][u ^ x], x 0 to 3: a state's metrics
		   to the states of its group, in the order of u, are then
		   in rows of four */
		f32 gx[2][4][16];
		for (g = 0; g < 2; g++)
			for (s16 x = 0; x < 4; x++)
				for (s16 u = 0; u < 16; u++)
					gx[g][x][u] = gr[g][u ^ x];
		switch (c) {
		case 0:
			acs<4>(c, v0, gx, gi, m2);
			break;
		case 1:
			acs<8>(c, v0, gx, gi, m2);
			break;
		default:
			acs<16>(c, v0, gx, gi, m2);
		}
		best = m2[0];
		bs = 0;
		for (s = 1; s < states; s++)
			if (m2[s] < best) {
				best = m2[s];
				bs = s;
			}
		for (s = 0; s < states; s++)
			metric[s] = m2[s] - best;

		t = (tt + 1) % TB;
		if (++n < TB)
			return 0;
		/* trace back from the best state to the oldest symbol kept */
		s = bs;
		for (k = 0; k < TB - 1; k++) {
			s = prev[tt][s];
			tt = tt ? tt - 1 : TB - 1;
		}
		out[0] = ga[tt][sel[tt][s]];
		out[1] = gb[tt][sel[tt][s]];
		return 1;
	}

	/* the 4D symbols not yet out (up to TB - 1, fewer while the paths
	   were still filling), on the best path, oldest first, into out;
	   how many.  For a transmitter's encoder that starts anew (V.92's
	   B1u in a fast parameter exchange): then init(0) */
	s16 flush(s32 (*out)[2])
	{
		s16 m = static_cast<s16>(n < TB ? n : TB - 1), k, s, bs = 0,
		    tt = static_cast<s16>((t + TB - 1) % TB);
		for (s = 1; s < V34_STATES; s++)
			if (metric[s] < metric[bs])
				bs = s;
		s = bs;
		for (k = m - 1; k >= 0; k--) {
			out[k][0] = ga[tt][sel[tt][s]];
			out[k][1] = gb[tt][sel[tt][s]];
			s = prev[tt][s];
			tt = static_cast<s16>((tt + TB - 1) % TB);
		}
		return m;
	}
};

/* V.FC's 2D trellis code (vfc_data.cpp): the subset of a symbol from
   the encoder state's low bit and the quadrant z, and the next state
   (states 8 or 32; the state has 5 bits either way) */
s16 vfc_subset(s16 st, s16 z);
/* the most V.FC sends at symbol rate baud, in 2400 bit/s */
s16 vfc_max_n(s16 baud);
s16 vfc_next(s16 states, s16 st, s16 z);

/* its Viterbi decoder, TB symbols behind: in, each subset's best point
   (index << 3 | subset, or -1) and its metric; out, z << 9 | index of
   the symbol TB - 1 back on the best path */
template <s16 TB>
struct VfcViterbi {
	f32 metric[32];
	unsigned char prev[TB][32];
	s16 got[TB][32];
	s16 t;
	s32 n;

	/* from any state: a receiver turned by a quarter turn sees another
	   start state's code sequence */
	void init()
	{
		for (f32 &m : metric)
			m = 0;
		t = n = 0;
	}

	/* 1 with *out the symbol TB - 1 back, 0 while the paths fill */
	s16 step(s16 states, const f32 d[8], const s16 pt[8], s16 *out)
	{
		f32 m2[32], best;
		s16 s, z, bs, k, tt = t;

		for (s = 0; s < 32; s++)
			m2[s] = 1e30f;
		for (s = 0; s < 32; s++) {
			if (metric[s] >= 1e29f)
				continue;
			for (z = 0; z < 4; z++) {
				s16 c = vfc_subset(s, z),
				    ns = vfc_next(states, s, z);
				f32 m = metric[s] + d[c];
				if (pt[c] >= 0 && m < m2[ns]) {
					m2[ns] = m;
					prev[tt][ns] =
						static_cast<unsigned char>(s);
					got[tt][ns] = static_cast<s16>(
						z << 9 | pt[c] >> 3);
				}
			}
		}
		best = m2[0];
		bs = 0;
		for (s = 1; s < 32; s++)
			if (m2[s] < best) {
				best = m2[s];
				bs = s;
			}
		for (s = 0; s < 32; s++)
			metric[s] = m2[s] - best;
		t = (tt + 1) % TB;
		if (++n < TB)
			return 0;
		s = bs;
		for (k = 0; k < TB - 1; k++) {
			s = prev[tt][s];
			tt = (tt + TB - 1) % TB;
		}
		*out = got[tt][s];
		return 1;
	}
};

struct V34DataRx {
	V34Params p;
	CoreBits link;          /* the data */
	V34Aux aux;             /* the auxiliary channel's (p.aux) */
	s16 sbc, z;
	s16 abc;                /* auxiliary channel multiplexing */
	s16 e[8];               /* rotation << 9 | point index */
	s16 pos;
	Viterbi4d<V34_TB> vit;
	s16 half, pat, v0;      /* superframe inversions, as the transmitter */
	s16 half2;              /* the first 2D symbol of a 4D one is in: */
	f32 da[8];
	s32 ca[8];
	V34Precoder pc; /* the receiver's copy of the precoder */
	VfcViterbi<V34_TB> vvit; /* V.FC: its decoder, the short frame */
	s16 vfc_sh;             /* pattern's state; e[]: z << 9 | index */
	s16 b1_left;            /* B1's mapping frames still to come: ones
				   to link, whatever they decoded to */

	void viterbi_init();
	void init(const V34Params *p_);
	void decode_frame(u32 *scr, s16 tap);
	void vfc_decode(u32 *scr, s16 tap);
	cplx vfc_symbol(cplx z_, u32 *scr, s16 tap);
	void point(s32 pt, u32 *scr, s16 tap);
	cplx symbol(cplx z_, u32 *scr, s16 tap);
};


/*
 *    primary channel transmitter (v34_modem.cpp)
 */
enum v34_txseg {
	V34_TX_SILENCE,
	V34_TX_S,
	V34_TX_SBAR,
	V34_TX_PP,
	V34_TX_TRN,
	V34_TX_J,
	V34_TX_JP,
	V34_TX_MP,
	V34_TX_JA,      /* V.90's analogue modem: Ja, the DIL descriptor in
			   bits (repeated) */
	V34_TX_CP,      /* V.90's analogue modem: CP frames (repeated), the
			   next one or E after a whole frame */
	V34_TX_E,
	V34_TX_DATA,
};

/* pre-emphasis (5.4/V.34): the filters of indices 1 to 10, linear phase
   FIRs on the line samples at 9600 Hz */
#define V34_PE_TAPS     47
#define V34_PE_MAX      10
/* the template's magnitude (dB) of filter index (0 to 10) at the
   normalized frequency v = f / S (Figures 1 and 2, Tables 3 and 4/V.34);
   0 at v = 0 */
f64 v34_preemph_db(s16 index, f64 v);
/* the taps of filter index at symbol rate baud on its low or high
   carrier, at the signal's power of no pre-emphasis; 0, or -1 when there
   is no filter (index 0, or out of range) */
s16 v34_preemph_design(s16 index, s16 baud, s16 high,
		       f32 h[V34_PE_TAPS]);

struct V34Tx {
	QamTx qam;
	s16 baud;
	s16 high;
	/* pre-emphasis: the remote's index (0: none), the filter's taps
	   and its last inputs */
	s16 preemph;
	f32 pe_h[V34_PE_TAPS], pe_x[V34_PE_TAPS];
	s16 pe_pos;
	u32 scr;
	s16 tap;
	enum v34_txseg seg;
	s32 n;                  /* symbols sent in this segment */
	s16 idx;                /* last training point, for differential coding */
	s16 s_odd;              /* S-bar after an S of odd length */
	s16 trn16;              /* phase 4 TRN, MP and E of 16 points (the
				   remote's J asked for them) */
	/* K56flex's analogue modem: J of 24 bits (12 symbols), jword's 16
	   (0: V.34's 4 point J) and the robbed-bit octet j_rbs */
	s16 j24;
	u16 jword;
	unsigned char j_rbs;
	unsigned char bits[2800];       /* MP, or Ja (V90_JA_MAX) */
	s16 nbits, pos;
	V34Mp mp;       /* the MP we send */
	s16 mp_sent;            /* complete MP / MP' sequences sent */
	s16 ack_mp;             /* set the acknowledge bit from the next MP on */
	/* x2's client: the MP is a record of these 4 words (x2.h), the
	   acknowledge bit word 0's bit 15, and 2 zeros after it */
	s16 x2;
	u16 x2_w[4];
	/* CP: the frame to send from the end of the current one on (0
	   bits: the same again), whole frames of it sent, E instead */
	unsigned char cp_next[1024];
	s16 cp_next_n;
	s32 cp_frames;
	s16 cp_to_e;
	V34DataTx dtx;     /* data mode, when data_on */
	s16 data_on;

	s16 dibit(s16 b0, s16 b1);
	void init(s16 baud_, s16 high, s16 caller);
	/* pre-emphasis filter index (5.4/V.34) from the next sample on */
	void set_preemph(s16 index);
	void segment(enum v34_txseg seg_);
	void start_data(const V34Params *p, CoreBits link, V34Aux aux = {});
	f32 sample();
};

/*
 *    primary channel receiver
 */
enum v34_rxstage {
	V34_RX_IDLE,            /* waiting for S */
	V34_RX_S,               /* in S, waiting for S-bar */
	V34_RX_SBAR,
	V34_RX_PP,
	V34_RX_TRN,             /* trained on the 4 point signals */
	V34_RX_DATA,
};

/* V.90: the DIL descriptor of Ja (Table 12/V.90) */
struct V90Dil {
	s16 n, lsp, ltp;
	unsigned char sp[128], tp[128];
	s16 h[8], ref[8];
	unsigned char ucode[255];

	s16 parse(const unsigned char *b, s16 len);
	/* the descriptor's bits into b (the analogue modem's Ja): how
	   many (even) */
	s16 build(unsigned char *b) const;
};

typedef struct { f64 re, im; } lscplx;

struct V34Rx {
	QamRx qam;
	s16 baud;
	s16 tap;                /* the remote's scrambler */
	s16 phase4;             /* the next S starts phase 4 (no PP) */
	s16 hdx;                /* half-duplex: PP after each S-bar, and
				   in a resynchronization (12.5/V.34, data
				   set up) data straight after it */
	s16 sbar_run;           /* (half-duplex) reversed symbols in a row */
	enum v34_rxstage stage;
	s32 n;                  /* symbols in this stage */
	s32 sym;
	cplx z1, z2;            /* the last symbols, for S detection */
	f32 s_score, sbar_score;
	s16 s_count;
	s16 on;                 /* signal present */
	s16 drop_syms;          /* TRN: symbols since the signal went in a
				   short drop (a lost packet), 0 if none */
	s16 s_after_drop;       /* TRN: a drop went by, so S may follow
				   directly (the drop can hide the end of
				   the remote's TRN) */
	f32 mse;
	f32 sig;              /* data mode: the points' power, in the
				   units of mse (its SNR: sig / mse) */
	f32 ref_power;        /* input power when trained */
	cplx good_eq[QAM_MAX_EQ];       /* the equalizer at its best */
	cplx pp_buf[48];        /* the first PP symbols, for the alignment */
	s16 pp_off;
	s16 have_good;
	s16 timing_fixed;       /* the timing follows the equalizer */
	f32 c0, t_freq;       /* trained equalizer delay, clock offset */
	std::vector<lscplx> ls_r, ls_p; /* least squares training */
	s16 phase4_ls, have_ls;
	f32 ls_d;             /* delay of the last solution */
	s32 ls_sym;             /* at this symbol */
	s32 ls_n;               /* TRN symbols */
	f32 x_ref;            /* equalizer input energy when trained */
	/* differential decoder for J, MP and E */
	s16 idx;
	u32 scr;
	u32 sr;                 /* last decoded bits, newest in bit 0 */
	s16 j_count, ev_j, ev_jp, ev_s, ev_e;
	/* the bits decoded; the last J's (it repeats every 16 bits: two in
	   a row are J, and J' right after one; TRN's random bits matched it
	   now and then) */
	s32 bit_n = 0, j_last = 0;
	u32 j_word = 0;
	s16 j16;                /* the remote asked for 16 point TRN */
	s16 j24;                /* K56flex: J every 24 bits, its third
				   octet (j_rbs) the line's robbed bits */
	u16 j_rbs;
	s16 trn16;              /* K56flex: the remote's TRN, MP and E of
				   16 points after its J' (our Js asked) */
	s16 i16, q16;           /* the 16 point decision's turn and
				   quarter point */
	s16 x2;                 /* x2's client: its MP is a record of 4
				   words (x2.h) */
	u16 x2_w[4];            /* the last good one's */
	s16 jword;
	unsigned char mpbits[200];
	/* V.90 digital modem: Ja carries the DIL descriptor */
	s16 v90, ev_ja;
	s16 sbar_count;         /* S to S-bar transitions seen */
	s16 s_in_trn;           /* V.90: S may follow TRN directly (the
				   analogue modem's TRN1a during DIL) */
	/* and CP in phase 4 */
	s16 ev_cpt, ev_cp, ev_cpack;
	s16 cp_count;           /* good CP frames (not CPt) so far */
	s16 cp_silence;         /* the last one asked for silence (CPs) */
	unsigned char cpraw[1800];      /* the last good CP frame */
	std::unique_ptr<SyncFrames> fr; /* Ja, then CP (set_v90()) */
	V90Dil dil;
	s16 mp_n, mp_len;       /* collecting an MP frame */
	s16 ones;               /* ones since the end of the last MP frame */
	s16 after_mp;
	s16 x2_e_n, x2_e_ones;  /* x2: bits and ones since the last MP
				   frame (E through a burst) */
	s16 ev_mp;
	V34Mp mp;       /* the remote's MP */
	s32 mp_end;             /* symbol of the end of the last MP frame */
	V34DataRx drx;     /* data mode, when data_on */
	cplx last_d[3];         /* the last symbols before data mode */
	f64 err_r[8];        /* error autocorrelation, lags 0 to 3 */
	cplx err_h[3];
	s32 err_n;
	s16 data_on;
	/* non-linear decoding (9.7/V.34, drx.p.theta): the decoder's last
	   outputs x(n - 1) .. x(n - 3) and the precoder's p(n) from them */
	cplx nl_x[3], nl_p;
	cplx nl_decode(cplx z);
	cplx nl_target(cplx d) const;
	/* rate renegotiation (11.6/V.34): the remote's S in data mode */
	s16 ev_reneg;
	f32 mse_mid, mse_old; /* data mode mse 64 and 128 symbols ago */

	s16 init(s16 baud_, s16 high, s16 caller);
	s16 set_v90();
	void release();
	void set_stage(enum v34_rxstage s);
	void restart();
	void frame_start();
	void ja_bit(s16 bit);
	void cp_bit(s16 bit);
	void got_bit(s16 bit);
	void diff_decode(cplx z);
	cplx nearest16(cplx z);
	void pp_align();
	f32 eq_delay() const;
	void timing_fix();
	void ls_collect(cplx d);
	s16 ls_solve();
	void ls_window(cplx d, s32 start);
	void ls_train(cplx d);
	void timing_dd(cplx d);
	s16 level_ok();
	void precode_eq(const V34Params *p);
	void reneg_s();
	void err_collect(cplx e);
	cplx precode_start(cplx z);
	void symbol();
	f32 precoder(s16 h[6]) const;
	/* clears the error autocorrelation that precoder() works from */
	void err_reset()
	{
		zero(err_r);
		zero(err_h);
		err_n = 0;
	}
	void start_data(const V34Params *p, CoreBits link, V34Aux aux = {});
	void sample(f32 x);
	void signal_lost();
	void drop_start();
	void drop_run(s16 on_);
};


/*
 *    half-duplex: the control channel (10.2.4/V.34, v34_cc.cpp), 600
 *    symbols/s at 1200 bit/s both ways at once, the caller on 1200 Hz,
 *    the answerer on 2400 Hz with an 1800 Hz guard tone
 */
enum v34_ccseg {
	V34CC_SILENCE,
	V34CC_PPH,      /* 32 symbols (10.2.4.5/V.34) */
	V34CC_ALT,      /* scrambled 0 1 alternations, the scrambler from 0 */
	V34CC_MPH,      /* MPh again and again, E after the one sent when
			   mp_to_e is set (one at least) */
	V34CC_E,        /* 20 scrambled ones, then data */
	V34CC_DATA,
	V34CC_SH,       /* Sh, then S-bar h (10.2.3.3/V.34) */
	V34CC_SHBAR,
	V34CC_AC,
	V34CC_ONES,     /* scrambled ones: the turn-off */
};

struct V34CcTx {
	QamTx qam;
	Osc guard;              /* the answerer's 1800 Hz guard tone */
	f32 guard_amp;
	u32 scr;
	s16 tap;
	s16 z;                  /* the differential encoder's state */
	enum v34_ccseg seg;
	s32 n;                  /* symbols of the segment sent */
	V34Mp mp;               /* the MPh we send */
	unsigned char bits[188];
	s16 nbits, pos;
	s16 mp_sent;            /* whole MPh sequences sent */
	s16 mp_to_e;
	CoreBits link;          /* the data */

	/* silent, the caller's or the answerer's */
	void init(s16 caller);
	/* the next segment, from its next symbol */
	void segment(enum v34_ccseg s);
	/* the next symbol of the segment */
	cplx symbol();
	/* the next line sample, at 9600 Hz */
	f32 sample();
};

#define V34CC_HIST      32      /* phase steps kept, for the signals */

struct V34CcRx {
	QamRx qam;
	s16 tap;                /* the remote's scrambler */
	u32 scr;
	s16 q;                  /* the last symbol's quarter turns */
	unsigned char steps[V34CC_HIST];        /* between symbols, the
						   newest at steps[0] */
	s16 nsteps;
	s16 on;                 /* the remote's signal is there */
	s16 hold;               /* the line goes by (the primary channel's
				   turn): the symbol timing kept, nothing
				   else */
	s16 ended;              /* the remote's signal went after E:
				   nothing taken (the primary channel's
				   signal is not ours) until resync() */
	f32 pin;              /* the power in the band (fast) */
	f32 level;            /* and its level when there (slow) */
	s16 level_n;            /* the symbols in level (to V34CC_LEVEL_N) */
	/* the start of the signal (acquire()): the shares of the power
	   between the symbol instants less those at them, for the
	   timing's phase; the symbols to the fourth power, for the
	   carrier's phase */
	f32 tdiff;
	cplx z4;
	s32 sym;
	f32 mse;
	/* what came: PPh, Sh then S-bar h, AC, an MPh, E */
	s16 ev_pph, ev_shbar, ev_ac, ev_mp, ev_e;
	s16 decoding;           /* bits from the symbols (after PPh or Sh) */
	s16 data_on;            /* E is in: the bits go to link */
	unsigned char mpbits[188];
	s16 mp_n, mp_len, ones;
	u32 sr;                 /* the last bits, the newest in bit 0 */
	V34Mp mp;               /* the remote's */
	CoreBits link;

	/* the remote's (we are the caller: the answerer's) channel; -1
	   when out of memory */
	s16 init(s16 caller);
	void release();
	/* wait for PPh or Sh again, the equalizer and the carrier kept */
	void resync();
	void bit(s16 b);
	s16 new_start(s16 on_) const;
	void acquire();
	void symbol();
	void sample(f32 x);
};

/* V.34 half-duplex (clause 12/V.34) for a fax machine (T.30 Annex F):
   V.8 with a fax call's CM (T.30 sending or polling, V.34 half-duplex
   alone), phase 2's probing one way, the source's training, then the
   control channel, and the primary channel from the source whenever it
   asks for it (v34_hdx_primary()).  Its bits and what happens go to
   the host */
struct V34HdxHost {
	void *ctx;
	/* the next bit to send: on the control channel (primary 0), or on
	   the primary channel, -1 at its end */
	s16 (*get_bit)(void *ctx, s16 primary);
	void (*put_bit)(void *ctx, s16 primary, s16 bit);
	void (*event)(void *ctx, s16 ev);       /* enum v34hdx_event */
};

enum v34hdx_event {
	V34HDX_CC_UP,           /* the control channel carries data */
	V34HDX_PRIMARY_UP,      /* the primary channel does (both sides) */
	V34HDX_PRIMARY_DOWN,    /* and has stopped */
};

struct V34Hdx;
/* a half-duplex modem calling or answering on modem m (its S registers;
   NULL: none), at srate (9600, or 8000); sending: a caller's CM says
   it sends the document (else it polls).  NULL when it can't start */
V34Hdx *v34_hdx_create(struct modem *m, s16 caller, s16 sending,
		       s32 srate, const V34HdxHost *host);
/* n samples in and out: DPSTAT_OK, DPSTAT_CONNECT once the control
   channel is up, DPSTAT_ERROR when it fails */
s16 v34_hdx_process(V34Hdx *h, s16 *in, s16 *out, s32 n);
/* the source: the primary channel from now on, until its get_bit()
   says -1; then the control channel again */
void v34_hdx_primary(V34Hdx *h);
/* the primary channel's rates between minp and maxp * 2400 bit/s (0:
   any), before V.8 */
void v34_hdx_rates(V34Hdx *h, s16 maxp, s16 minp);
/* V.8 chose V.34 half-duplex (both have it) */
s16 v34_hdx_on(const V34Hdx *h);
/* we are the source (once V.8 is over) */
s16 v34_hdx_source(const V34Hdx *h);
/* the primary channel's rate, bit/s (0 until it is known) */
s32 v34_hdx_rate(const V34Hdx *h);
void v34_hdx_free(V34Hdx *h);


} // namespace dsp

#endif /* __V34_H__ */
