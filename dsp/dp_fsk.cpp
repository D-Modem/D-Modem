/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dp_fsk.cpp - FSK data pumps: ITU V.21 (300 bit/s), ITU V.23
 *               (1200/75 bit/s), Bell 103 (300 bit/s) and Bell 202
 *               (1200 bit/s both ways on a 4-wire leased line)
 *
 */

#include <cinttypes>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "dm_types.h"
#include "dsp.h"
#include "pump.h"

namespace dsp {

/*
 *    FSK modulator
 */

/* mark m and space s (Hz), peak amplitude a, at rate samples/s */
void FskMod::init(float m, float s, float a, s32 rate)
{
	*this = FskMod();
	mark = m;
	space = s;
	amp = a;
	srate = rate;
}

/* the next sample of the mark (bit 1) or space (bit 0) tone, phase
   continuous */
float FskMod::next(s16 bit)
{
	osc.set_freq(bit ? mark : space, srate);
	return amp * osc.next();
}

/*
 *    FSK demodulator: band pass, complex down conversion to the centre
 *    of the channel, low pass, phase difference discriminator and a
 *    simple bit clock DPLL that locks to the data transitions.
 */

/* mark and space (Hz), baud (bit/s): pre filter around the channel
   centre, base band low pass of shift / 2 + 0.6 baud, carrier on and off
   levels for 145 and 100 amplitude tones: about -43 and -47 dBm0 (the
   peak of 0 dBm0 is 22300).  8.3/V.21 and 4.3/V.23: on above -43 dBm,
   off below -48 dBm, at least 2 dB of hysteresis */
void FskDemod::init(float mark, float space, float baud, s32 rate)
{
	float fc = (mark + space) / 2;
	float shift = fabsf(mark - space);
	float bw = shift / 2 + baud * 0.6f;
	s16 i;

	*this = FskDemod();
	srate = rate;
	sign = mark > space ? 1 : -1;
	half_shift = shift / 2;
	pre.bandpass(fc, fc / (2 * bw + 1), srate);
	lo.set_freq(-fc, srate);
	for (i = 0; i < 2; i++) {
		lp_re[i].lowpass(bw, 0.707f, srate);
		lp_im[i].lowpass(bw, 0.707f, srate);
	}
	/* the level meter: 8 bits, 20 ms at least and 50 ms at most.  At
	   75 baud (V.23's backward channel) circuit 122 must turn ON in
	   less than 80 ms (8.3.2/V.23) */
	float tc = 8.0f / baud;
	tc = tc < 0.02f ? 0.02f : tc > 0.05f ? 0.05f : tc;
	pwr.init(tc, srate);
	/* circuit 109 ON to OFF: 20 to 80 ms at 300 baud (8.2.2/V.21), 5 to
	   15 ms at 1200 baud and 15 to 80 ms at 75 baud (8.3.2/V.23).  The
	   end of the carrier on a meter of one bit (4 ms at most), held for
	   5.4 bits (20 ms at most) */
	float hold = 5.4f / baud;
	hold = hold > 0.02f ? 0.02f : hold;
	fast.init(1.0f / baud < 0.004f ? 1.0f / baud : 0.004f, srate);
	low_n = 0;
	low_max = static_cast<s32>(hold * srate);
	/* circuit 109 OFF to ON in 10 to 20 ms at 1200 baud (8.3.2/V.23,
	   after the call set up): at 600 baud and more, ON after 12 ms of
	   the fast meter over the ON level, at all levels */
	on_n = 0;
	on_min = baud >= 600 ? static_cast<s32>(0.012f * srate) : 0;
	dev_alpha = 1.0f / (0.02f * srate);
	/* base band power of a tone of amplitude A is A^2/4 */
	on_level = 145.0f * 145.0f / 4;
	off_level = 100.0f * 100.0f / 4;
	bit_inc = baud / srate;
	bit_gain = 0.25f;
	dev_avg = half_shift * 4;
}

/* one sample x: updates carrier (on with level and a deviation near
   +-shift / 2) and last_dec (1: mark); returns the bit decided at the
   centre of a bit, or -1 */
s16 FskDemod::run(float x)
{
	cplx z, d;
	float dev, p, f;
	s16 dec, bit = -1, i;

	x = pre.run(x);
	z = cplx_scale(lo.next_cplx(), x);
	for (i = 0; i < 2; i++) {
		z.re = lp_re[i].run(z.re);
		z.im = lp_im[i].run(z.im);
	}

	/* instantaneous frequency relative to the channel centre */
	d = cplx_mulc(z, prev);
	prev = z;
	dev = dsp_atan2f(d.im, d.re) * srate / (2 * static_cast<float>(M_PI));

	/* carrier detector: level plus a sane frequency deviation, so that
	   e.g. a 2100 Hz answer tone is not taken for a V.21 carrier */
	p = pwr.run(sqrtf(cplx_pow(z)));
	f = fast.run(sqrtf(cplx_pow(z)));
	low_n = f < off_level ? low_n + 1 : 0;
	on_n = f > on_level ? on_n + 1 : 0;
	dev_avg += dev_alpha * (fabsf(fabsf(dev) - half_shift) - dev_avg);
	if (!carrier) {
		if ((on_min ? on_n >= on_min : p > on_level) &&
		    dev_avg < half_shift * 0.75f + 40)
			carrier = 1;
	} else if (low_n >= low_max || dev_avg > half_shift * 1.5f + 80)
		carrier = 0;

	dec = dev * sign > 0;

	/* bit clock: transitions should happen at phase 0 */
	if (dec != last_dec) {
		if (bit_phase < 0.5f)
			bit_phase -= bit_gain * bit_phase;
		else
			bit_phase += bit_gain * (1 - bit_phase);
		last_dec = dec;
	}
	p = bit_phase;
	bit_phase += bit_inc;
	if (p < 0.5f && bit_phase >= 0.5f)
		bit = dec;
	if (bit_phase >= 1)
		bit_phase -= 1;
	return bit;
}

/*
 *    FSK data pump
 */

enum fsk_state {
	FSK_ANS_SILENCE,
	FSK_ANS_TONE,
	FSK_ANS_GAP,
	FSK_WAIT_CARRIER,
	FSK_TRAIN,
	FSK_DATA,
};

struct fsk_params {
	const char *name;
	float tx_mark, tx_space, tx_baud;
	float rx_mark, rx_space, rx_baud;
};

/* index 0: caller, 1: answerer */
static const struct fsk_params v21_params[2] = {
	{ "V21", 980, 1180, 300, 1650, 1850, 300 },
	{ "V21", 1650, 1850, 300, 980, 1180, 300 },
};
static const struct fsk_params b103_params[2] = {
	{ "Bell103", 1270, 1070, 300, 2225, 2025, 300 },
	{ "Bell103", 2225, 2025, 300, 1270, 1070, 300 },
};
/* V.23: the answering side sends the 1200 bit/s forward channel */
static const struct fsk_params v23_params[2] = {
	{ "V23", 390, 450, 75, 1300, 2100, 1200 },
	{ "V23", 1300, 2100, 1200, 390, 450, 75 },
};

/* Bell 202 on 4 wires: each end sends 1200 bit/s on its own pair, mark
   1200 Hz, space 2200 Hz */
static const struct fsk_params b202_params[2] = {
	{ "Bell202", 1200, 2200, 1200, 1200, 2200, 1200 },
	{ "Bell202", 1200, 2200, 1200, 1200, 2200, 1200 },
};

struct FskPump : PumpBase<FskPump, fsk_state> {
	static constexpr const char *name = "FSK (V.21/V.23/Bell103/Bell202) data pump";

	const struct fsk_params *par;
	s32 mark_count;         /* consecutive samples of steady mark */
	Osc ans;         /* answer tone */
	FskBitTx tx;
	FskDemod rx;
	s16 automode;           /* answering after V.22bis: V.23, Bell 103
				   next */
	s16 after_v8;           /* calling after V.8: the answerer's JM may
				   still be in its channel */
	s16 adaptive;           /* answering adaptively (+FAA=1): a caller
				   silent through the whole automode chain
				   is a fax machine */
	s16 fax_told;           /* DPSTAT_FAX returned */
	Bell103Detect bell;     /* a Bell 103 caller */
	/* the caller's check that the mark is really at its frequency:
	   another answerer's (V.21's 1650 Hz for V.23's 1300) demodulates
	   as a mark too */
	Goertzel g_mark, g_lo, g_hi;
	s16 mark_true;

	/* its name in the log (the mode's) */
	const char *tag() const { return par->name; }
	/* in data mode (the carrier watched, no handshake timeout) */
	bool in_data() const { return state == FSK_DATA; }
	/* V.21 or V.23 (the ITU modes, with the times of 8.2.2/V.21 and
	   8.3.2/V.23) */
	bool itu() const { return dp.id == DP_V21 || dp.id == DP_V23; }
	/* the least time in FSK_TRAIN (ms): 350 for an ITU caller, which
	   so links up after the answerer; else 200 */
	s32 train_ms() const { return caller && itu() && !after_v8 ? 350 : 200; }
	/* the far mark (or carrier) that FSK_TRAIN waits for (ms): 400
	   after V.8, 300 for a V.21 answerer (circuit 109 ON 300 to 700
	   ms after the far mark starts), else 150.  (A V.23 answerer
	   receives the backward channel: its detector is circuit 122,
	   ON in less than 80 ms) */
	s32 mark_ms() const
	{
		if (after_v8)
			return 400;
		return !caller && dp.id == DP_V21 ? 300 : 150;
	}
	float tx_sample(s16 data);
	s16 start(struct modem *m, enum DP_ID id, s16 caller_, s32 srate_,
		  s32 max_frag);
	s16 block_start();
	s16 sample(float x, float *y);
	/* cnt samples in and out, through sample() */
	s16 process(void *in, void *out, s32 cnt) override
	{
		return pump_loop(in, out, cnt);
	}
};

/* V.21, V.23 or Bell 103 by id, the channels by caller_; timeouts from
   S7 and S10; the first state from the runtime (after V.8, after a Bell
   212A or automode fallback the answer tone or the mark is already
   there).  0, or -1 for another id. */
s16 FskPump::start(struct modem *m, enum DP_ID id, s16 caller_,
		   s32 srate_, s32 max_frag)
{
	const struct fsk_params *par_;

	switch (id) {
	case DP_V21:  par_ = v21_params; break;
	case DP_V23:  par_ = v23_params; break;
	case DP_B103: par_ = b103_params; break;
	case DP_B202: par_ = b202_params; break;
	default: return -1;
	}
	par_ += caller_ ? 0 : 1;

	pump_setup(m, srate_, caller_);
	par = par_;

	tx.init(par_->tx_mark, par_->tx_space, DSP_TX_AMPLITUDE,
		par_->tx_baud, srate_);
	rx.init(par_->rx_mark, par_->rx_space, par_->rx_baud, srate_);
	ans.set_freq(2100, srate_);
	g_mark.init(par_->rx_mark, srate_ / 100, srate_);
	g_lo.init(par_->rx_mark - 350, srate_ / 100, srate_);
	g_hi.init(par_->rx_mark + 350, srate_ / 100, srate_);

	if (id == DP_B202) {
		/* a leased line's ends alike: the mark at once, the data
		   when the far end's is steady */
		state = FSK_TRAIN;
	} else if (caller_) {
		state = FSK_WAIT_CARRIER;
		if (rt && rt->after_v8) {
			/* after V.8's CJ the caller's carrier comes first
			   (the answerer waits for it) */
			rt->after_v8 = 0;
			after_v8 = 1;
			state = FSK_TRAIN;
		} else if (rt && rt->ans_sent && id == DP_B103) {
			/* Bell 212A fell back: the answerer's 2225 Hz mark
			   was heard, answer it at once */
			rt->ans_sent = 0;
			state = FSK_TRAIN;
		}
	} else {
		state = FSK_ANS_SILENCE;
		if (rt && rt->after_v8) {
			/* after V.8: our mark at once, the caller's
			   carrier comes */
			rt->after_v8 = rt->ans_sent = 0;
			state = FSK_TRAIN;
		} else if (rt && rt->ans_sent) {
			/* automode fallback: the answer tone was sent */
			rt->ans_sent = 0;
			state = FSK_ANS_GAP;
			automode = 1;
			bell.init(srate_);
			adaptive = modem_get_param(m, MDMPRM_ADAPTIVE) != 0;
		}
	}
	DSP_DBG("%s: create %s, srate %" PRId32 "\n", par_->name,
		caller_ ? "caller" : "answerer", srate_);
	return 0;
}

/* the next transmit sample; at each bit boundary a new bit from the
   link layer when data, else a mark */
float FskPump::tx_sample(s16 data)
{
	return tx.sample([&] {
		u8 b = 1;
		if (data)
			modem_get_bits(modem, 1, &b, 1);
		return static_cast<s16>(b);
	});
}

/* before a block: V.21 only, after V.8 the PCTel modem takes V.23's
   75 bit/s side as the answerer, the HSF modem the 1200 bit/s one, and
   both answer V.22, V.22bis and V.23 without V.8: DPSTAT_CHANGEDP to
   another pump, else DPSTAT_OK */
s16 FskPump::block_start()
{
	if (caller && !total && state == FSK_WAIT_CARRIER &&
	    dp.id == DP_V21 && dp_v8_first(modem, dp.id))
		return DPSTAT_CHANGEDP;
	return DPSTAT_OK;
}

/* a sample x in, *y out: the receiver and the detectors, then the
   handshake (answerer: 1 s silence, 3.3 s of 2100 Hz, 75 ms gap; both:
   the mark until the remote's carrier or mark is steady) and data.
   DPSTAT_CONNECT once, DPSTAT_CHANGEDP for an automode fallback (the
   time limit, S7, and the loss of carrier, S10, are pump_loop()'s) */
s16 FskPump::sample(float x, float *y)
{
	s16 ret = DPSTAT_OK, bit;

	bit = rx.run(x);
	carrier_tick(rx.carrier);

	if (automode && !caller)
		bell.run(x);
	g_lo.run(x);
	g_hi.run(x);
	if (g_mark.run(x))
		mark_true = g_mark.power > 4 * g_lo.power &&
			g_mark.power > 4 * g_hi.power;
	if (rx.carrier && rx.last_dec &&
	    (!caller || state != FSK_WAIT_CARRIER || mark_true))
		mark_count++;
	else
		mark_count = 0;

	switch (state) {
	case FSK_ANS_SILENCE:
		if (count >= ms2samples(ANS_SILENCE_MS, srate)) {
			/* Bell 103 uses its 2225 Hz mark as answer tone */
			set_state(dp.id == DP_B103 ?
				      FSK_TRAIN : FSK_ANS_TONE);
		}
		break;
	case FSK_ANS_TONE:
		*y = DSP_TX_AMPLITUDE * ans.next();
		if (count >= ms2samples(ANS_TONE_MS, srate))
			set_state(FSK_ANS_GAP);
		break;
	case FSK_ANS_GAP:
		if (count >= ms2samples(ANS_GAP_MS, srate))
			set_state(FSK_TRAIN);
		break;
	case FSK_WAIT_CARRIER:
		/* caller: silent until the answerer's mark is heard;
		   for V.23 the 2100 Hz answer tone is a valid space
		   tone, so only a steady mark counts */
		if (mark_count >= ms2samples(150, srate))
			set_state(FSK_TRAIN);
		break;
	case FSK_TRAIN:
		*y = tx_sample(0);
		/* the caller already saw the answerer's steady mark,
		   which may be data by now; the answerer waits for
		   the caller's mark */
		/* (a Bell 103 caller found in automode may be online
		   already, sending data: its carrier will do) */
		/* (after V.8 the caller too waits for the mark: the
		   answerer's JM, in the same channel, is carrier;
		   and 400 ms of it, the answerer starting its own as
		   it starts listening to ours, which it needs 150
		   ms of) */
		/* (V.21 8.2.2 and V.23 8.3.2: during the call set up,
		   circuit 109 comes ON 300 to 700 ms after the far
		   mark starts.  A V.21 answerer waits for 300 ms of
		   the caller's mark; the caller, which starts its mark
		   150 ms into the answerer's, stays in its mark for
		   350 ms, thus it is ON 500 ms after the answerer's
		   mark, and after the answerer) */
		if (count >= ms2samples(train_ms(), srate) &&
		    ((caller && !after_v8) ||
		     (automode && dp.id == DP_B103) ?
		     carrier_run : mark_count) >=
		    ms2samples(mark_ms(), srate)) {
			set_state(FSK_DATA);
			ret = connect_at(static_cast<s32>(par->tx_baud),
					 static_cast<s32>(par->rx_baud));
		} else if (!caller && automode &&
			   dp.id != DP_B103 &&
			   (bell.found() ||
			    (count >= ms2samples(3000, srate) &&
			     !rx.carrier))) {
			/* a Bell 103 caller's mark; or no caller:
			   after V.21 a V.23 one waits for our 1300 Hz
			   mark, after V.23 a Bell 103 one for 2225 Hz */
			enum DP_ID next = bell.found() ||
				dp.id == DP_V23 ? DP_B103 : DP_V23;
			DSP_DBG("%s: %s, falling back to %s\n",
				par->name, bell.found() ?
				"Bell 103 caller" : "no answer",
				next == DP_B103 ? "Bell 103" : "V.23");
			return hand_over(next, 1);
		} else if (!caller && automode && adaptive && !fax_told &&
			   dp.id == DP_B103 && !bell.found() &&
			   count >= ms2samples(3000, srate) &&
			   !rx.carrier && carrier_run <= 0) {
			/* the chain's end: no V.32, V.22, V.21, V.23 or
			   Bell 103 caller answered its tone, so the
			   silent caller is a fax machine waiting for
			   the DIS */
			DSP_DBG("%s: no answer to any automode stage: "
				"a fax call\n", par->name);
			fax_told = 1;
			ret = DPSTAT_FAX;
		}
		break;
	case FSK_DATA:
		/* the answerer keeps its mark for a second: the
		   caller links up only 0.8 s after it starts its own
		   carrier and would miss the first characters */
		*y = tx_sample(caller ||
			       count >= ms2samples(1000, srate));
		if (bit >= 0 && rx.carrier) {
			u8 b = bit;
			modem_put_bits(modem, 1, &b, 1);
		}
		break;
	}
	return ret;
}

/* registers the pump as DP_V21, DP_V23, DP_B103 and DP_B202; 0 */
s16 dp_fsk_init(void)
{
	modem_dp_register(DP_V21, &PumpOps<FskPump>::ops);
	modem_dp_register(DP_V23, &PumpOps<FskPump>::ops);
	modem_dp_register(DP_B103, &PumpOps<FskPump>::ops);
	modem_dp_register(DP_B202, &PumpOps<FskPump>::ops);
	return 0;
}

/* deregisters them */
void dp_fsk_exit(void)
{
	modem_dp_deregister(DP_V21, &PumpOps<FskPump>::ops);
	modem_dp_deregister(DP_V23, &PumpOps<FskPump>::ops);
	modem_dp_deregister(DP_B103, &PumpOps<FskPump>::ops);
	modem_dp_deregister(DP_B202, &PumpOps<FskPump>::ops);
}

} // namespace dsp
