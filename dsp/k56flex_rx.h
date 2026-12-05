/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    k56flex_rx.h - K56flex's analogue modem: the PCM receiver
 *
 *    The digital modem's training (K56Train's codes, as their voltages
 *    through the network's codec and our line), then its data frames
 *    (K56Dec).  R's reversal gives the symbols' grid; from there on the
 *    training up to Js is known code for code, so the equaliser (T/2,
 *    as V.90's analogue modem's) is solved on TRN1A and follows TRN1A,
 *    TRN1B and TRN1C, and Js's bits are decoded from the signs.  After
 *    the silence the second R, TRN2A, MARK and TRN2B on the decisions;
 *    the MP and MP' frames from TRN2B's magnitudes (2 bits a symbol),
 *    and the data from 12 symbols after the last MP'.  See
 *    docs/dsp/k56flex-details.md.
 *
 */

#ifndef K56FLEX_RX_H
#define K56FLEX_RX_H


#include "dm_types.h"
#include "k56flex.h"
#include "v34.h"
#include "v90a.h"

namespace dsp {

#define K56RX_HIST      2048    /* samples kept at 16 000 Hz */
#define K56RX_HIST8     1024    /* R's: every other one */
#define K56RX_TAPS      128     /* T/2: 64 symbols */
#define K56RX_EQ_D      (K56RX_TAPS / 2)
#define K56RX_LS        1020    /* symbols the equaliser is solved on */
#define K56RX_Q         1024    /* data bits held for the caller */

struct K56Rx : PcmEqualizer<K56Rx, K56RX_TAPS> {
	enum Stage {
		WAIT_R,         /* until R and its reversal */
		TRAIN,          /* R-bar, TRN1A: the equaliser's solution */
		RUN,            /* symbols decided */
	};

	s16 alaw;
	s16 lin[128];           /* code magnitude -> linear value */
	enum Stage stage;

	V90Interp ip;
	float x[2 * K56RX_HIST];
	s32 n;
	float x8[K56RX_HIST8];
	s32 n8;

	/* R (+ + - -, 2000 Hz): its sums over 16 samples at lag 4 */
	ReversalSums<4, 16> rev;
	s16 r_run, r_dip;
	double dip;
	s32 dip_at;

	/* symbol k (0: R's first reversed one, its 265th) at sample
	   b + 2 k */
	s32 b, k;
	s16 refined;
	/* the digital modem's training as it sends it, from R's 265th
	   symbol to Js; its first TRN1A values (refine()) */
	K56Train ref;
	float trn0[96];
	float level;            /* TRN1A's: lin[0x4f] */
	double err_sum;
	s32 err_n;
	float mse;              /* of late, to level's power */
	/* (the equaliser and the timing loop: PcmEqualizer) */
	s16 ls2_n;

	/* TRN1B: each of its 6 magnitudes' mean at each symbol of the 24
	   symbol cycle (from TRN1B's start), the equaliser held; then
	   (rbs_detect) the pad and the robbed bits that fit them best,
	   our J's octet, the equaliser's gain taken out of it, and what
	   each code comes to at each symbol (rv), either sign */
	double rb_sum[24][6];
	s32 rb_n[24][6];
	s16 det;                /* found */
	s16 pad;                /* 0, 1: 3 dB, 2: 6 dB */
	s16 rb_a[24], rb_b[24]; /* the models (k56_rbs_value) */
	unsigned char robbed;   /* bit k: symbol k in 6 robbed */
	unsigned char j_rbs;    /* pad << 6 | robbed */
	float gain;
	float rv[2][24][128];   /* [negative][symbol][magnitude] */

	/* where the segments start (symbols); -1 not yet known */
	s32 k_js, k_sil2, k_r2, k_trn2a, k_trn2b, k_mp, k_data;
	K56Train r2;            /* the second R's codes */
	u32 dscr;               /* the descrambler */
	u16 js_sr;
	s16 js_n;
	u16 js;                 /* Js: J's 16 bits, the first the lowest */
	s16 ones;               /* TRN2A's descrambled ones in a row */
	s16 zeros;              /* and then zeros (MARK) */
	/* TRN2B on: the descrambled bits (2 a symbol), the last 88 for
	   the MP frames */
	unsigned char mpw[88];
	s32 mp_bits;
	s32 mp_last;            /* the last MP frame's first symbol */
	V34Mp mp;

	/* data mode: the decoder, its frame's codes, frames decoded (the
	   first 6 B1's), the bits for the caller; the signal's power and
	   the decisions' error of late */
	K56Dec dec;
	s16 dec_on;
	unsigned char mags[128];        /* the rate's magnitudes, rising */
	s16 nmags;
	unsigned char code[8];
	s16 fpos;
	s32 frames;
	unsigned char q[K56RX_Q];
	s16 qh, qn;
	float dpow, de_mse;
	/* the data mode's gaps of silence (a lost SIP packet) */
	PcmGap<8, K56RX_TAPS / 2 + 8> gap;
	s32 dec_err0;
	/* data mode: the last 16 symbols (R's search), R2's first 16
	   codes; the error each rate allows (lim, as SM56's
	   MOD_rate_det: 0 none) */
	float dy[16];
	unsigned char r2c[16];
	double lim[K56_NRATES];

	/* events (cleared by the caller) */
	s16 ev_r;               /* R's reversal */
	s16 ev_trained;
	s16 ev_js;              /* Js decoded */
	s16 ev_r2;              /* the second R */
	s16 ev_trn2a;           /* TRN2A's ones */
	s16 ev_mp;              /* an MP frame (mp) */
	s16 ev_mpack;           /* an MP' frame */
	s16 ev_data;            /* the data frames have begun */
	s16 bad;                /* the MP's rate is not one we decode */
	s16 ev_reneg_r;         /* R in data mode: a rate renegotiation
				   (the digital modem's, or its answer to
				   our S); R2, TRN2A ... E follow */
	s32 renegs;             /* how many */

	/* the most we can take down (1: 32000 bit/s .. 13: 56000; 0:
	   none), from the pad, the robbed bits and the error of late, as
	   SM56's MOD_rate_det */
	s16 max_rate() const;
	/* data mode: the decisions' error of late in the units of the
	   limits (lim: the code values' steps, 14 bit mu-law, 13 bit
	   A-law, squared) */
	double data_err() const;
	/* the step of rate i's (0: 32000 bit/s) constellation at its
	   closest, in those units, with the pad and robbed bits found */
	double dmin(s16 i) const;

	/* the line at rate (9600 Hz), the law */
	void init(s16 alaw_, s16 rate = 9600);
	/* one sample of the line */
	void line(float v);
	/* data mode: up to n of its bits into b, oldest first (how many) */
	s16 take(unsigned char *b, s16 n);

private:
	friend struct PcmEqualizer<K56Rx, K56RX_TAPS>;
	/* the sample i of the history */
	float at(s32 i) const { return x[i & (K56RX_HIST - 1)]; }
	/* the sample i of the 8 kHz history */
	float at8(s32 i) const { return x8[i & (K56RX_HIST8 - 1)]; }
	/* tap i's input for symbol kk, d samples later */
	float xin(s32 kk, s16 i, s16 d = 0) const
	{
		return at(b + 2 * kk + K56RX_EQ_D + d - i);
	}
	/* the newest equaliser input for symbol kk, d samples later:
	   xin(kk, i, d) is xrow(kk, d)[-i] (x holds each sample twice) */
	const float *xrow(s32 kk, s16 d = 0) const
	{
		return &x[((b + 2 * kk + K56RX_EQ_D + d) & (K56RX_HIST - 1)) +
			  K56RX_HIST];
	}
	void sample(float v);
	void r_detect(float v);
	void refine();
	void timing_locked(double loop_ppm) const;
	float value(unsigned char code) const;
	float expect(unsigned char code, s32 kk) const;
	void rbs_detect();
	void symbol(float y);
	void mp_bit(s16 bit);
	void data(float y);
	void reneg_r(s32 s);
};

} // namespace dsp

#endif
