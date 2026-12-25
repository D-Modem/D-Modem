/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    qam.h - generic QAM transmitter and receiver, trellis coding,
 *            echo canceller: the building blocks of the V.32/V.32bis,
 *            V.17, V.29 and V.27ter data pumps
 *
 */

#ifndef __QAM_H__
#define __QAM_H__

#include <cstring>
#include <vector>

#include "dm_types.h"
#include "dsp.h"

namespace dsp {

#define QAM_MAX_SPAN 16         /* pulse half length, symbols */
#define QAM_PULSE_RES 64        /* pulse table points per symbol */
#define QAM_MF_RES 64           /* receive filter table points per sample */
#define QAM_MAX_EQ 64           /* T/2 spaced equalizer taps */
#define QAM_JIT_LEN 32          /* the phase jitter predictor's symbols */

/*
 *    transmitter: pulse shaping and modulation of complex symbols, each
 *    from the source sample() is given, at the symbol rate
 */
struct QamTx {
	s32 srate;
	f32 sps;
	f32 t;
	s16 span;
	s16 taps;               /* 2 * span, up to a multiple of 4 */
	/* the symbols in flight, newest first (zero after 2 * span) */
	f32 sym_re[2 * QAM_MAX_SPAN], sym_im[2 * QAM_MAX_SPAN];
	Osc carrier;
	f32 scale;
	/* the pulse: row r, tap k is the point r + k * QAM_PULSE_RES of
	   the pulse table (zero after 2 * span taps) */
	f32 pulse[(QAM_PULSE_RES + 1) * 2 * QAM_MAX_SPAN];
	f32 step;             /* symbol periods a sample: 1 / (sps + dt) */

	/* carrier (Hz), baud, root raised cosine roll off alpha over span
	   symbols each side; symbols of rms rms_symbol give a pass band rms
	   of amplitude / sqrt(2) (that of a sine of amplitude amplitude) */
	void  init(s32 srate, f32 carrier, f32 baud, f32 alpha,
		   s16 span, f32 rms_symbol, f32 amplitude);
	/* the next line sample; at a symbol boundary the next symbol from
	   next() */
	template <class Next> f32 sample(Next next)
	{
		t += step;
		if (t >= 1) {
			t -= 1;
			cplx z = next();
			std::copy_backward(sym_re, sym_re + 2 * span - 1,
					   sym_re + 2 * span);
			std::copy_backward(sym_im, sym_im + 2 * span - 1,
					   sym_im + 2 * span);
			sym_re[0] = z.re;
			sym_im[0] = z.im;
		}
		return out();
	}
	void  flush();          /* forget symbols in flight */
	/* the symbol period dt samples longer than sps (loop timing: the
	   remote's clock, as our receiver measures it) */
	void  set_clock(f32 dt) { step = 1.0f / (sps + dt); }
private:
	/* the symbols in flight shaped and up converted: the sample */
	f32 out();
};

/*
 *    receiver: down conversion, matched filter, AGC, Gardner timing,
 *    T/2 spaced equalizer and carrier phase rotation.  The caller
 *    decides on each symbol (slicer or known training symbol) and
 *    calls adapt() with that decision.
 */
struct QamRx {
	s32 srate;
	f32 sps;
	f32 baud;
	Osc lo;
	/* the matched filter table, one row of mf_stride taps for each
	   of the QAM_MF_RES + 2 phases (zero after the mf_len taps) */
	std::vector<f32> mf;
	std::vector<f32> mf_re, mf_im;   /* the input, real and imaginary */
	s16 mf_len, mf_pos;
	s16 mf_stride;          /* mf_len, up to a multiple of 4 */
	/* level */
	f32 power;            /* input power (tc 20 ms) */
	f32 power_alpha;
	f32 agc_pwr, agc_alpha, agc_target;
	f32 agc_gain;
	s16 agc_hold;           /* keep the gain fixed */
	/* timing */
	f32 t_next, t_adj;
	f32 kt_p, kt_i, kt_gi;  /* proportional gain, integrator range and gain */
	s16 timing_hold;        /* no timing corrections (but the frequency) */
	s16 timing_freeze;      /* none at all */
	s16 drop_hold;          /* a short drop of the line signal
				   (drop_hold.h): no AGC, timing, carrier or
				   equalizer adaptation */
	s16 half;
	cplx mid, prev_sym;
	/* equalizer and carrier */
	s16 eq_len;
	cplx eq[QAM_MAX_EQ];
	cplx eq_buf[QAM_MAX_EQ];
	f32 theta, dtheta;
	/* the phase jitter of the line (a carrier system's, at the
	   supply's frequency and its harmonics: too fast for the loop).
	   With jit_on, a linear predictor (jit_w, normalized LMS) of the
	   carrier phase from its last QAM_JIT_LEN values (jit_hist: each
	   symbol's phase error and what was turned for it) gives the
	   phase of the next symbol (jit_psi).  jit_p_in and jit_p_res are
	   the powers of the phase and of what the predictor leaves of it;
	   the symbols are turned by jit_psi too (jit_use) while the
	   predictor leaves QAM_JIT_USE of the phase's power or less
	   (until QAM_JIT_DROP).  Without jitter it turns nothing.  The
	   predictor has the phase through a high pass (jit_hp, jit_raw):
	   what is slow is the loop's. */
	s16 jit_on, jit_use, jit_pos;
	f32 jit_w[QAM_JIT_LEN], jit_hist[2 * QAM_JIT_LEN];
	f32 jit_psi, jit_turned, jit_p_in, jit_p_res, jit_hp, jit_raw;
	/* outputs of the last symbol */
	cplx y;                 /* equalizer input (symbol sample) */
	cplx eq_out;            /* equalizer output before rotation */
	cplx z;                 /* rotated equalizer output */
	cplx rot;
	s32 symbols;

	/* carrier (Hz), baud, roll off alpha, matched filter span symbols
	   each side, eq_len T/2 taps, AGC to target_power at the symbol
	   instants; 0, or -1 when out of memory */
	s16   init(s32 srate, f32 carrier, f32 baud, f32 alpha,
		   s16 span, s16 eq_len, f32 target_power);
	void  release();        /* the buffers init took */
	void  reset();          /* eq to centre tap, PLL to 0 */
	/* returns 1 when a new symbol is available in z */
	s16   sample(f32 x);
	/* the matched filter output for the taps a of one phase (see
	   qam.cpp) */
	cplx  mf_dot(const f32 *a, f32 f, s32 pos);
	/* adapt equalizer (mu, normalized) and carrier loop toward
	   decision d: k1 the phase gain, k2 the frequency gain (rad per
	   symbol per radian of error), 0 leaves that part alone */
	void  adapt(cplx d, f32 mu, f32 k1, f32 k2);
	/* the phase jitter predictor on (from nothing) or off */
	void  jitter(bool on);
	/* the phase error perr of the symbol, to the predictor */
	void  jitter_step(f32 perr);
	/* recompute the current output after the equalizer was replaced */
	void  recompute();
	/* rotate the carrier phase so that the current output points at d */
	void  align_phase(cplx d);
};

/*
 *    V.17 / V.32bis trellis code (8 state, rotationally invariant)
 */
struct TrellisEnc {
	s16 diff;
	s16 conv;

	/* q: the scrambled bits of one symbol (Q1 first in bit 0); returns
	   the constellation index (bit 0 Y0, bits 1-2 Y1Y2, bits 3.. Q3...) */
	s16 encode(s16 q, s16 bits);
};

/* the index of the point nearest to z among pts[0], pts[step], ... below
   pts[n] (the first of equals): a slicer on a constellation's table */
inline s16 nearest_point(const cplx *pts, s16 n, cplx z, s16 step = 1)
{
	s16 best = 0;
	f32 bd = 1e30f;
	for (s16 k = 0; k < n; k += step) {
		f32 d = cplx_pow(cplx_sub(z, pts[k]));
		if (d < bd) {
			bd = d;
			best = k;
		}
	}
	return best;
}

#define VITERBI_DEPTH 16
#define VITERBI_SUB_MAX 64    /* points in a subset, at most */
struct Viterbi {
	s16 nbits;              /* bits per symbol */
	const cplx *points;     /* constellation, indexed like trellis_encode */
	s16 npoints;
	f32 metric[8];
	/* survivor paths: per state, the decided constellation index */
	s16 path[VITERBI_DEPTH][8];
	s16 prev[VITERBI_DEPTH][8];
	s16 pos;
	s16 filled;
	s16 last_y12;           /* differential decoder state */
	/* the points by subset (index bits 0-2), real and imaginary parts
	   apart: point j * 8 + k is sub_re[k][j], sub_im[k][j] */
	f32 sub_re[8][VITERBI_SUB_MAX], sub_im[8][VITERBI_SUB_MAX];
	/* nearest()'s results: the nearest point of each subset (its
	   index) and the square of its distance */
	f32 near_d[8];
	s16 near_i[8];

	/* points: the 2^(nbits + 1) point constellation; clears the paths */
	void init(const cplx *points, s16 nbits);
	/* feed one received point; returns the decoded data bits (Q1 in bit
	   0) of the symbol VITERBI_DEPTH-1 periods ago, or -1 while filling */
	s16  decode(cplx z, cplx *decided);
	/* the first half of decode(): finds the nearest point of each
	   subset to z, and returns the index of the nearest of all points
	   (the first of equals, as nearest_point() on points) */
	s16  nearest(cplx z);
	/* the second half of decode(), on the point of the last nearest() */
	s16  decode_nearest(cplx *decided);
};

/*
 *    line echo canceller (real pass band, NLMS)
 */
struct EchoCanceller {
	s16 len;
	std::vector<f32> w;
	std::vector<f32> hist;
	s16 pos;
	f32 tx_power;
	f32 pw_rx, pw_err;    /* in and out while it adapts */
	s16 training, off;

	/* len taps (samples); 0, or -1 when out of memory */
	s16   init(s16 len);
	/* the end of the training: what did it take away (dB)?  Below 6 dB
	   there was no echo to cancel (a 4-wire network, or the remote was
	   not silent) and the canceller stays off rather than add noise */
	f32 judge() { return judge_out(pw_err); }
	/* judge() with the power of the output given: the power after a
	   second canceller (the far echo canceller) after this one.  The
	   far echo that this one cannot reach stays in its own output: on
	   that it would go off with the near echo still on the line */
	f32 judge_out(f32 pw_out);
	void  release();        /* the buffers init took */
	/* returns rx with the echo of the transmitted signal removed; adapts
	   when mu > 0 */
	f32 run(f32 tx, f32 rx, f32 mu);
};

/*
 *    constellations built from the original library's tables
 *    (scaled to the V.32bis grid units)
 */
extern const cplx v32_points_7200[16];
extern const cplx v32_points_9600[32];
extern const cplx v32_points_12000[64];
extern const cplx v32_points_14400[128];
extern const cplx v32_points_4800[4];
/* V.32terbo's, through its non-linear encoder (constant initialized:
   ready before any static constructor) */
template <s32 N> struct V32tPoints {
	cplx p[N];
};
extern const V32tPoints<256> v32_points_16800;
extern const V32tPoints<512> v32_points_19200;
extern const cplx v32_abcd[4];
/* USRobotics HST's 16800 bit/s constellation (256 points, indexed as
   V.32bis's) */
extern const cplx hst_points_16800[256];

/* narrow band tone tracker for a tone and its phase reversals (V.32's
   AA / AC, V.61's tones) */
#define TONETRK_LO_MAX  256     /* the oscillator's table, samples */
struct ToneTrk {
	Osc lo;
	/* the oscillator's values over one period, when the tone has a
	   period of lo_n samples (lo_n 0: none, lo runs) */
	cplx lo_tab[TONETRK_LO_MAX];
	s16 lo_n, lo_i;
	cplx lp1, lp2;
	f32 a;
	cplx hist[256];
	u32 pos;
	s16 lag;
	s16 on;
	s32 on_count;
	s16 hold;

	void init(f32 freq, s32 srate);
	s16 run(f32 x, f32 in_power, s32 srate);
};

} // namespace dsp

#endif /* __QAM_H__ */
