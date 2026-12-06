/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    qam.cpp - generic QAM transmitter and receiver, V.17/V.32bis trellis
 *            coding with a Viterbi decoder, line echo canceller
 *
 */

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "dm_types.h"
#include "qam.h"
#include "vec4.h"
#include "cplx_vec.h"

namespace dsp {


/*
 *    transmitter
 */

/* pulse table and carrier; scale so that the symbols' rms rms_symbol
   gives a pass band rms of amplitude / sqrt(2) */
void QamTx::init(s32 srate_, float carrier_, float baud,
		 float alpha, s16 span_, float rms_symbol, float amplitude)
{
	s32 r, k;

	reinit(*this);
	srate = srate_;
	sps = srate_ / baud;
	step = 1.0f / sps;
	span = span_ > QAM_MAX_SPAN ? QAM_MAX_SPAN : span_;
	taps = static_cast<s16>((2 * span + 3) & ~3);
	for (r = 0; r <= QAM_PULSE_RES; r++)
		for (k = 0; k < 2 * span; k++)
			pulse[r * 2 * QAM_MAX_SPAN + k] = rrc_pulse(
				static_cast<float>(r + k * QAM_PULSE_RES) /
				QAM_PULSE_RES - span, alpha);
	/* unit energy pulses: the pass band rms is amplitude / sqrt(2) */
	scale = amplitude / rms_symbol;
	carrier.set_freq(carrier_, srate_);
}

/* the symbols still in the pulse shaping filter are dropped */
void QamTx::flush()
{
	zero(sym_re);
	zero(sym_im);
}

/* the pass band sample at t: the sum of the 2 * span symbols in flight
   (symbol k went out k periods ago, delayed by span), up converted (real
   part).  The pulse is interpolated between two rows of the table; the
   sum uses four partial sums (vec4.h) */
float QamTx::out()
{
	float p = t * QAM_PULSE_RES, fr;
	s32 r;
	cplx c;

	if (p < 0)
		p = 0;
	r = static_cast<s32>(p);
	if (r > QAM_PULSE_RES - 1)
		r = QAM_PULSE_RES - 1;
	fr = p - r;
	{
		const float *a = &pulse[r * 2 * QAM_MAX_SPAN];
		const float *b = a + 2 * QAM_MAX_SPAN;
		const vec4 fv = vec4_splat(fr);
		vec4 re = vec4_splat(0), im = vec4_splat(0);
		const s32 nt = taps;
		for (s32 j = 0; j < nt; j += 4) {
			vec4 ga = vec4_load(a + j);
			vec4 g = ga + fv * (vec4_load(b + j) - ga);
			re = re + g * vec4_load(sym_re + j);
			im = im + g * vec4_load(sym_im + j);
		}
		c = carrier.next_cplx();
		return scale * (vec4_sum(re) * c.re - vec4_sum(im) * c.im);
	}
}


/*
 *    receiver
 */

/* allocates the matched filter table (QAM_MF_RES points per sample, unit
   energy) and its delay line; sets the loop gains and the AGC target
   (target_power less the roll off's share); 0, or -1 when out of memory */
s16 QamRx::init(s32 srate_, float carrier, float baud_,
		float alpha, s16 span, s16 eq_len_, float target_power)
{
	s32 i;
	float sum;

	reinit(*this);
	srate = srate_;
	baud = baud_;
	sps = srate_ / baud_;
	lo.set_freq(-carrier, srate_);
	mf_len = static_cast<s16>(2 * span * sps) | 1;
	mf_stride = static_cast<s16>((mf_len + 3) & ~3);
	/* the matched filter is evaluated at the T/2 instants themselves,
	   from a table of QAM_MF_RES points per sample */
	/* the last mf_len + 1 samples, twice, and space for the taps of
	   the padding */
	if (!alloc_zeroed(mf, (QAM_MF_RES + 2) * mf_stride) ||
	    !alloc_zeroed(mf_re, 2 * (mf_len + 1) + 4) ||
	    !alloc_zeroed(mf_im, 2 * (mf_len + 1) + 4)) {
		release();
		return -1;
	}
	for (i = 0, sum = 0; i < mf_len; i++) {
		float h = rrc_pulse((i - mf_len / 2) / sps, alpha);
		sum += h * h;
	}
	/* point n of the pulse (QAM_MF_RES points per sample) goes to
	   phase n % QAM_MF_RES, tap n / QAM_MF_RES */
	for (i = 0; i < (QAM_MF_RES + 2) * mf_len; i++) {
		s32 ph = i / mf_len, tap = i % mf_len;
		s32 n = ph + tap * QAM_MF_RES;
		mf[ph * mf_stride + tap] =
			rrc_pulse((static_cast<float>(n) / QAM_MF_RES - 1 -
				   mf_len / 2) / sps, alpha) / sqrtf(sum);
	}
	power_alpha = 1.0f / (0.02f * srate_);
	agc_alpha = 1.0f / (0.03f * 2 * baud_);
	/* the mean power of the matched filter output is lower than at the
	   symbol instants by the roll off */
	agc_target = target_power * (1 - alpha / 4);
	kt_p = 0.03f * sps;
	kt_i = 0.001f * sps;
	kt_gi = 0.03f;
	eq_len = eq_len_ > QAM_MAX_EQ ? QAM_MAX_EQ : eq_len_;
	t_next = sps / 2;
	reset();
	return 0;
}

/* frees the matched filter buffers (also after a failed init) */
void QamRx::release()
{
	free_buffer(mf);
	free_buffer(mf_re);
	free_buffer(mf_im);
}

/* equalizer back to a single (even, centre) tap, carrier phase and
   frequency and the timing integrator to 0, the jitter predictor off;
   AGC and buffers are kept */
void QamRx::reset()
{
	zero(eq);
	eq[eq_len / 2 & ~1].re = 1;
	theta = dtheta = 0;
	t_adj = 0;
	jitter(false);
}

/*
 *    Returns the matched filter output for one table phase.  a holds the
 *    taps of the phase and a + mf_stride the taps of the next phase; f
 *    is the fraction between them.  pos is the index of the first
 *    sample in mf_re and mf_im.  The sum uses four partial sums, so
 *    that the compiler can use vector instructions on all targets that
 *    have them (and plain code on the others).
 */
cplx QamRx::mf_dot(const float *a, float f, s32 pos)
{
	const float *b = a + mf_stride;
	const float *xr = mf_re.data() + pos, *xi = mf_im.data() + pos;
	const vec4 fv = vec4_splat(f);
	vec4 re = vec4_splat(0), im = vec4_splat(0);
	const s32 n = mf_stride;
	s32 i;

	/* element j of re and im is the partial sum of taps j, j + 4,
	   j + 8 ... */
	for (i = 0; i < n; i += 4) {
		vec4 ha = vec4_load(a + i);
		vec4 h = ha + fv * (vec4_load(b + i) - ha);
		re = re + h * vec4_load(xr + i);
		im = im + h * vec4_load(xi + i);
	}
	cplx s = { vec4_sum(re), vec4_sum(im) };
	return s;
}

/* one line sample x: power meter, down conversion, then at each T/2
   instant the interpolated matched filter output, AGC, the equalizer
   delay line; every second instant the Gardner timing update, the
   equalizer output and its rotation by the carrier phase (y, eq_out, z,
   rot).  Returns 1 when a new symbol is in z. */
s16 QamRx::sample(float x)
{
	cplx b;
	s16 ret = 0;

	power += power_alpha * (x * x - power);

	b = cplx_scale(lo.next_cplx(), x);
	/* newest sample at mf_re/mf_im[mf_pos], kept twice for a
	   contiguous run */
	if (--mf_pos < 0)
		mf_pos = mf_len;
	mf_re[mf_pos] = mf_re[mf_pos + mf_len + 1] = b.re;
	mf_im[mf_pos] = mf_im[mf_pos + mf_len + 1] = b.im;

	t_next -= 1;
	while (t_next <= 0) {
		/* the matched filter output at t_next (<= 0) samples before
		   the previous sample (the latency the handshake timings
		   were tuned with) */
		float p = (1 + t_next) * QAM_MF_RES, f;
		s32 k;
		cplx s;
		if (p < 0)
			p = 0;
		k = static_cast<s32>(p);
		f = p - k;
		s = mf_dot(&mf[static_cast<size_t>(k) * mf_stride], f,
			   mf_pos + 1);
		if (!agc_hold) {
			agc_pwr += agc_alpha * (cplx_pow(s) - agc_pwr);
			agc_gain = agc_pwr > 1e-3f ?
				sqrtf(agc_target / agc_pwr) : 0;
		}
		s = cplx_scale(s, agc_gain);

		std::copy_backward(eq_buf, eq_buf + eq_len - 1,
				   eq_buf + eq_len);
		eq_buf[0] = s;
		t_next += sps / 2;

		if (half) {
			cplx out = { 0, 0 };
			if (!timing_hold && !timing_freeze) {
				/* Gardner timing error detector */
				float e = (mid.re * (prev_sym.re - s.re) +
					   mid.im * (prev_sym.im - s.im)) /
					(agc_target + 1e-3f);
				if (e > 1)
					e = 1;
				else if (e < -1)
					e = -1;
				t_adj += kt_gi * kt_i * e;
				if (t_adj > kt_i)
					t_adj = kt_i;
				else if (t_adj < -kt_i)
					t_adj = -kt_i;
				t_next += kt_p * e;
			}
			if (!timing_freeze)
				t_next += t_adj;
			prev_sym = s;
			y = s;
			out = cplx_dot(eq, eq_buf, eq_len);
			eq_out = out;
			/* (the jitter's predicted phase with the loop's) */
			jit_turned = jit_use ? jit_psi : 0;
			if (jit_use)
				rot = cplx_make(dsp_cosf(theta + jit_psi),
						-dsp_sinf(theta + jit_psi));
			else
				rot = cplx_make(dsp_cosf(theta), -dsp_sinf(theta));
			z = cplx_mul(out, rot);
			theta += dtheta;
			theta = remainderf(theta, 2 * static_cast<float>(M_PI));
			symbols++;
			ret = 1;
		} else
			mid = s;
		half ^= 1;
	}
	return ret;
}

/* decision directed update toward d: carrier phase (k1) and frequency
   (k2, clamped to +-0.05 rad per symbol) from the phase error of z, and
   normalized LMS on the equalizer (mu) with the error rotated back to
   the equalizer output */
void QamRx::adapt(cplx d, float mu, float k1, float k2)
{
	float p = cplx_pow(d), perr;

	if (p > 0 && (k1 > 0 || k2 > 0)) {
		perr = (z.im * d.re - z.re * d.im) / p;
		if (perr > 0.5f)
			perr = 0.5f;
		else if (perr < -0.5f)
			perr = -0.5f;
		if (jit_on)
			jitter_step(perr);
		theta += k1 * perr;
		dtheta += k2 * perr;
		if (dtheta > 0.05f)
			dtheta = 0.05f;
		else if (dtheta < -0.05f)
			dtheta = -0.05f;
	}
	if (mu > 0) {
		cplx e = cplx_mulc(cplx_sub(d, z), rot);
		const float norm = 1e-3f + cplx_pow_sum(eq_buf, eq_len);
		mu /= norm;
		cplx_lms(eq, eq_buf, e, mu, eq_len);
	}
}

/* the predictor of the line's phase jitter on (its weights and powers
   from nothing) or off (nothing turned) */
void QamRx::jitter(bool on)
{
	jit_on = on;
	jit_use = 0;
	jit_pos = 0;
	zero(jit_w);
	zero(jit_hist);
	jit_psi = jit_turned = jit_p_in = jit_p_res = jit_hp = jit_raw = 0;
}

/* the predictor's share of the phase's power at which the symbols are
   turned by it, and that at which they are no more */
#define QAM_JIT_USE  0.5f
#define QAM_JIT_DROP 0.8f

/* a symbol's phase error perr (after the loop and what the predictor
   turned): the phase the predictor had to give (perr and what was
   turned), its weights toward it, the powers with and without it, and
   its phase for the next symbol */
void QamRx::jitter_step(float perr)
{
	/* the phase the line gave this symbol, less what is slow (below some
	   15 Hz: a high pass of one pole): the carrier's own phase and its
	   wander are the loop's, and a predictor that held them too worked
	   against the loop */
	const float raw = perr + jit_turned;
	const float a = 1 - 2 * static_cast<float>(M_PI) * 15 / baud;
	const float phase = a * (jit_hp + raw - jit_raw);
	jit_hp = phase;
	jit_raw = raw;
	const float res = phase - jit_psi;
	const float *h = &jit_hist[jit_pos];
	float norm = 1e-6f, psi = 0;
	s16 i;

	for (i = 0; i < QAM_JIT_LEN; i++)
		norm += h[i] * h[i];
	const float g = 0.02f * res / norm;
	for (i = 0; i < QAM_JIT_LEN; i++)
		jit_w[i] += g * h[i];
	jit_p_in += 0.002f * (phase * phase - jit_p_in);
	jit_p_res += 0.002f * (res * res - jit_p_res);
	if (jit_p_res <= QAM_JIT_USE * jit_p_in)
		jit_use = 1;
	else if (jit_p_res >= QAM_JIT_DROP * jit_p_in)
		jit_use = 0;
	if (--jit_pos < 0)
		jit_pos = QAM_JIT_LEN - 1;
	jit_hist[jit_pos] = jit_hist[jit_pos + QAM_JIT_LEN] = phase;
	h = &jit_hist[jit_pos];
	for (i = 0; i < QAM_JIT_LEN; i++)
		psi += jit_w[i] * h[i];
	/* (a phase of half a radian or more is no jitter) */
	jit_psi = psi > 0.5f ? 0.5f : psi < -0.5f ? -0.5f : psi;
}

/* turns theta so that the last output z points the way d does */
void QamRx::align_phase(cplx d)
{
	float a = dsp_atan2f(z.im, z.re) - dsp_atan2f(d.im, d.re);
	theta = remainderf(theta + a, 2 * static_cast<float>(M_PI));
}


/*
 *    trellis code: differential encoding of Y1Y2 (addition mod 4) and
 *    the 8 state convolutional encoder producing Y0
 */

static const unsigned char conv_next[8][4] = {
	{ 0, 2, 3, 1 }, { 4, 7, 5, 6 }, { 1, 3, 2, 0 }, { 7, 4, 6, 5 },
	{ 2, 0, 1, 3 }, { 6, 5, 7, 4 }, { 3, 1, 0, 2 }, { 5, 6, 4, 7 },
};

/* one symbol: Q1Q2 added to the differential state, which drives the
   convolutional encoder; returns Y0 | Y1Y2 << 1 | Q3.. << 3 (bits data
   bits per symbol) */
s16 TrellisEnc::encode(s16 q, s16 bits)
{
	diff = (diff + (q & 3)) & 3;
	conv = conv_next[conv][diff];
	return ((q << 1) & ~7 & ((1 << (bits + 1)) - 1)) |
		(diff << 1) | ((conv >> 2) & 1);
}

/* a new decoder for the 2^(nbits_ + 1) points of points_ */
void Viterbi::init(const cplx *points_, s16 nbits_)
{
	reinit(*this);
	points = points_;
	nbits = nbits_;
	npoints = 1 << (nbits_ + 1);
	/* (V.32terbo's 512 points are the most) */
	if (npoints > 8 * VITERBI_SUB_MAX)
		npoints = 8 * VITERBI_SUB_MAX;
	/* (a point far away where a subset has none: its distance is
	   above 1e30, the decoder never takes it) */
	for (s16 k = 0; k < 8; k++)
		for (s16 j = 0; j < VITERBI_SUB_MAX; j++) {
			sub_re[k][j] = 1e18f;
			sub_im[k][j] = 0;
		}
	for (s16 i = 0; i < npoints; i++) {
		sub_re[i & 7][i >> 3] = points_[i].re;
		sub_im[i & 7][i >> 3] = points_[i].im;
	}
}

/* one received point z: branch metrics from the nearest point of each
   of the 8 subsets, add compare select over the 8 states, then a trace
   back of VITERBI_DEPTH - 1 symbols from the best state.  Returns the
   data bits of that old symbol (Q1Q2 differentially decoded, Q3.. in
   bits 2..), its point in *decided (if not NULL), or -1 while the paths
   fill */
s16 Viterbi::decode(cplx z, cplx *decided)
{
	nearest(z);
	return decode_nearest(decided);
}

/* (see qam.h) A subset at a time, four points side by side: each of the
   four keeps the first of its smallest (as masks, which vectorise);
   then the first of the smallest of the four.  The subsets are filled
   up to fours with points far away. */
s16 Viterbi::nearest(cplx z)
{
	const s16 n8 = static_cast<s16>(((npoints >> 3) + 3) & ~3);
	s16 k, best = 0;
	for (k = 0; k < 8; k++) {
		const float *pr = sub_re[k], *pi = sub_im[k];
		float bd4[4] = { 1e30f, 1e30f, 1e30f, 1e30f };
		s32 bj4[4] = { 0, 1, 2, 3 };
		for (s32 j = 0; j < n8; j += 4)
			for (s32 e = 0; e < 4; e++) {
				const float dr = z.re - pr[j + e];
				const float di = z.im - pi[j + e];
				const float d = dr * dr + di * di;
				const float bv = bd4[e];
				const s32 lt = -static_cast<s32>(d < bv);
				bd4[e] = d < bv ? d : bv;
				bj4[e] = (bj4[e] & ~lt) | ((j + e) & lt);
			}
		float bd = bd4[0];
		s32 bj = bj4[0];
		for (s32 e = 1; e < 4; e++)
			if (bd4[e] < bd || (bd4[e] == bd && bj4[e] < bj)) {
				bd = bd4[e];
				bj = bj4[e];
			}
		near_d[k] = bd;
		near_i[k] = static_cast<s16>(bj * 8 + k);
	}
	for (k = 1; k < 8; k++)
		if (near_d[k] < near_d[best] ||
		    (near_d[k] == near_d[best] && near_i[k] < near_i[best]))
			best = k;
	return near_i[best];
}

/* (see qam.h) The branch metrics are the distances of nearest(); add,
   compare and select, then the trace back. */
s16 Viterbi::decode_nearest(cplx *decided)
{
	const float *best_d = near_d;
	const s16 *best_i = near_i;
	float m[8];
	s16 i, s, k, pos_, ret = -1;
	float bm;

	pos_ = pos;
	for (s = 0; s < 8; s++)
		m[s] = 1e30f;
	for (s = 0; s < 8; s++) {
		for (k = 0; k < 4; k++) {
			s16 ns = conv_next[s][k];
			s16 sub = (k << 1) | ((ns >> 2) & 1);
			float metric_ = metric[s] + best_d[sub];
			if (metric_ < m[ns]) {
				m[ns] = metric_;
				prev[pos_][ns] = s;
				path[pos_][ns] = best_i[sub];
			}
		}
	}
	bm = m[0];
	for (s = 1; s < 8; s++)
		if (m[s] < bm)
			bm = m[s];
	for (s = 0; s < 8; s++)
		metric[s] = m[s] - bm;

	if (++filled >= VITERBI_DEPTH) {
		s16 idx, y12, q;
		/* trace back from the best state */
		for (s = 0, k = 0; k < 8; k++)
			if (metric[k] == 0)
				s = k;
		for (i = 0, k = pos_; i < VITERBI_DEPTH - 1; i++) {
			s = prev[k][s];
			k = k ? k - 1 : VITERBI_DEPTH - 1;
		}
		idx = path[k][s];
		if (decided)
			*decided = points[idx];
		y12 = (idx >> 1) & 3;
		q = (y12 - last_y12) & 3;
		last_y12 = y12;
		ret = q | ((idx >> 3) << 2);
		filled = VITERBI_DEPTH;
	}
	pos = (pos_ + 1) % VITERBI_DEPTH;
	return ret;
}


/*
 *    echo canceller
 */

/* len_ taps, all 0; 0, or -1 when out of memory */
s16 EchoCanceller::init(s16 len_)
{
	reinit(*this);
	len = len_;
	if (!alloc_zeroed(w, len_) || !alloc_zeroed(hist, 2 * len_)) {
		release();
		return -1;
	}
	return 0;
}

/* frees the taps and the history (also after a failed init) */
void EchoCanceller::release()
{
	free_buffer(w);
	free_buffer(hist);
}

/* tx the sample we send, rx the one received at the same time: returns
   rx less the echo estimate (rx itself while off); with mu > 0 it starts
   or goes on with a training (NLMS normalized by the tx power) and
   measures the power before and after for judge() */
float EchoCanceller::run(float tx, float rx, float mu)
{
	float est = 0, err, *h;
	s16 i;

	if (mu > 0 && !training) {
		training = 1;
		off = 0;
		pw_rx = pw_err = 0;
	}
	if (off)
		return rx;
	/* history kept twice so that it can be read linearly */
	if (--pos < 0)
		pos = len - 1;
	hist[pos] = hist[pos + len] = tx;
	tx_power += 0.001f * (tx * tx - tx_power);
	h = hist.data() + pos;
	for (i = 0; i < len; i++)
		est += w[i] * h[i];
	err = rx - est;
	if (mu > 0) {
		pw_rx += 0.001f * (rx * rx - pw_rx);
		pw_err += 0.001f * (err * err - pw_err);
	}
	if (mu > 0 &&tx_power > 1) {
		float g = mu * err / (len * tx_power);
		for (i = 0; i < len; i++)
			w[i] += g * h[i];
	}
	return err;
}

/* the training is over: the echo return loss enhancement in dB; below
   6 dB the taps are cleared and the canceller turned off */
float EchoCanceller::judge()
{
	float erle = 10 * log10f((pw_rx + 1) / (pw_err + 1));
	training = 0;
	if (erle < 6) {
		off = 1;
		std::fill(w.begin(), w.end(), 0.0f);
	}
	return erle;
}

/* eq_out and z again from the current eq_buf, after eq was changed */
void QamRx::recompute()
{
	const cplx out = cplx_dot(eq, eq_buf, eq_len);
	eq_out = out;
	z = cplx_mul(out, rot);
}


/*
 *    tone tracker
 */

/* tracks a tone at freq Hz: two pole low pass of 1.5 ms after the down
   conversion, phase compared with 10 ms ago */
void ToneTrk::init(float freq, s32 srate)
{
	reinit(*this);
	lo.set_freq(-freq, srate);
	/* a tone of a whole number of Hz comes round after srate /
	   gcd(freq, srate) samples: the oscillator's values of one
	   period in a table, then run() does not calculate them */
	const s32 hz = static_cast<s32>(freq);
	if (hz > 0 && static_cast<float>(hz) == freq && srate > 0) {
		s32 g = hz, r = srate;
		while (r) {
			const s32 t = g % r;
			g = r;
			r = t;
		}
		if (srate / g <= TONETRK_LO_MAX) {
			lo_n = static_cast<s16>(srate / g);
			for (s16 i = 0; i < lo_n; i++)
				lo_tab[i] = lo.next_cplx();
		}
	}
	a = 1.0f / (0.0015f * srate);
	lag = srate / 100;   /* compare with 10 ms ago */
	if (lag > 127)
		lag = 127;
}

/* returns 1 on a phase reversal; the tone has to carry a fair part of
   the total input power (in_power), noise alone does not turn it on */
s16 ToneTrk::run(float x, float in_power, s32 srate)
{
	cplx v, old;
	if (lo_n) {
		v = cplx_scale(lo_tab[lo_i], x);
		if (++lo_i == lo_n)
			lo_i = 0;
	} else
		v = cplx_scale(lo.next_cplx(), x);
	float p, po;
	s16 rev = 0;

	lp1.re += a * (v.re - lp1.re);
	lp1.im += a * (v.im - lp1.im);
	lp2.re += a * (lp1.re - lp2.re);
	lp2.im += a * (lp1.im - lp2.im);
	old = hist[(pos - lag) & 255];
	cplx older = hist[(pos - 2 * lag) & 255];
	hist[pos++ & 255] = lp2;
	p = cplx_pow(lp2);
	po = cplx_pow(old);
	/* tone amplitude A gives |lp|^2 = A^2 / 4 */
	if (p > 120.0f * 120.0f / 4 && 2 * p > 0.15f * in_power)
		on_count = on_count > 0 ? on_count + 1 : 1;
	else
		on_count = on_count < 0 ? on_count - 1 : -1;
	/* 20 ms to switch on or off: a phase reversal dips the level */
	if (on_count > srate / 50)
		on = 1;
	else if (on_count < -srate / 50)
		on = 0;
	if (hold > 0)
		hold--;
	else if (on && po > p * 0.25f && p > po * 0.25f) {
		/* turned over against 10 ms ago, steady the 10 ms before:
		   a tone a little off freq turns too, but all the while */
		cplx c = cplx_mulc(lp2, old), c2 = cplx_mulc(old, older);
		float pe = cplx_pow(older);
		if (c.re < -0.7f * sqrtf(p * po) &&
		    c2.re > 0.7f * sqrtf(po * pe)) {
			rev = 1;
			hold = srate / 20;
		}
	}
	return rev;
}

} // namespace dsp
