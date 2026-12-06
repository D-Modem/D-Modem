/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dp_callprog.cpp - call progress data pump (DP_CALLPROG)
 *
 *    Runs on the calling side between going off hook and the start of
 *    the modulation handshake: optional dial tone detection, DTMF or
 *    pulse dialing, the V.25 calling tone, busy tone detection and
 *    answer tone detection.  When an answer tone is found it returns
 *    DPSTAT_CHANGEDP and the modem core switches to the configured
 *    data pump.  A ';' in the dial string returns DPSTAT_DIALED, and
 *    the pump holds the line, silent, until the core adds more to the
 *    dial string (ATD) or replaces it (ATA).
 *
 */

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "dm_types.h"
#include "dsp.h"
#include "pump.h"
#include "tones.h"
#include "v8bis.h"

namespace dsp {

#define BLOCK_MS 10
/* the dial tone's detectors: together they cover E.180's accepted
   340 Hz to 500 Hz and TBR 21's 300 Hz to 500 Hz (each about 100 Hz
   wide on a 10 ms block) */
#define DT_N 4
/* the least wait before a blind dial (TBR 21 4.8.1.1, ES 203 021,
   AS/CA S002 5.3.5.4.1: 2.7 s) */
#define BLIND_MS 2700
/* the special information tone (ITU-T E.180 6, Q.35): three tones in
   the order 950, 1400 and 1800 Hz (each +-50 Hz), each 330 ms +-70 ms
   (North America's: 274 ms or 380 ms), with gaps of 30 ms at most.
   A tone counts from SIT_MIN_MS to SIT_MAX_MS; a gap is SIT_GAP_MS at
   most. */
#define SIT_N 3
#define SIT_MIN_MS 200
#define SIT_MAX_MS 450
#define SIT_GAP_MS 50

enum cp_state {
	CP_DIALTONE,
	CP_DIAL,
	CP_WAIT_DIALTONE,       /* W */
	CP_WAIT_QUIET,          /* @ */
	CP_HOLD,                /* ; */
	CP_WAIT_ANSWER,
	CP_DONE,
};

struct cp_tone {
	Goertzel g;
	s16 blocks;             /* consecutive blocks where the tone is on */
};

/* (S10's carrier_loss and carrier_run are not used) */
struct CallProgPump : PumpBase<CallProgPump, cp_state> {
	static constexpr const char *name = "Call progress";

	/* dialing: the core's dial string (more comes after a ';'), the
	   network dialed it (created with it hidden), a ';' to report */
	const char *dial;
	s16 dial_pos;
	s32 dial_on, dial_off;
	s32 digit_left, pause_left;
	s16 digit_on;
	DtmfGen dtmf;
	/* pulse dialing (ATP, P in the dial string): the country's make,
	   break and gap between digits (samples) and its digit pattern
	   (1: n pulses, 0 ten; 2: n + 1; 3: 10 - n); the line's hook
	   broken (1) or made (0) through MDMPRM_PULSE_HOOK; pulses left of
	   the digit, the samples left of the break or make; the line
	   cannot (DTMF then) */
	s16 pulse;
	s32 pulse_make, pulse_break, pulse_gap;
	s16 pulse_pattern;
	s16 pulses_left, pulse_broken;
	s32 pulse_left;
	s16 pulse_unable;
	s16 pulse_dialling;     /* MDMPRM_PULSE_DIALLING said 1 */
	s16 net_dialed;
	s16 dialed;
	/* @: remote ringing heard, blocks of sound and of quiet */
	s16 rang;
	s32 sound_blocks, quiet_blocks;

	/* tone detectors on BLOCK_MS blocks */
	s16 block_len, block_n;
	float block_energy;
	struct cp_tone dialtone[DT_N];  /* 330, 440, 425, 480 Hz */
	struct cp_tone ans2100, ans2225, usb1;
	/* the special information tone: its three detectors, the tone
	   heard now (-1 none) and its blocks, the tones of the sequence
	   heard (0 to 3), the blocks of the gap after the last */
	struct cp_tone sit[SIT_N];
	s16 sit_tone, sit_step;
	s32 sit_blocks, sit_gap;
	/* K56flex (+MS=K56): V.8bis's MRe or CRe, 1375 + 2002 Hz, which a
	   K56flex digital modem sends before its answer tone */
	s16 k56;
	/* PEP (+MS=PEP): its start-up's timing tones, 1437.5 + 1687.5 Hz,
	   on the same detectors; 50 ms of them hand the call to its pump */
	s16 pep;
	Goertzel v8bis_g[2];
	s16 v8bis_blocks;
	/* 2225 Hz (Bell) and 2250 Hz (V.22 unscrambled ones) are too
	   close for the blocks: 200 ms ones tell them apart */
	Goertzel fine2225, fine2250;
	s16 need_dialtone;
	s32 blind_ms;           /* the wait before a blind dial */
	s16 busy_detect;        /* X3, X4: BUSY on a busy tone */
	s32 dialtone_blocks; /* of dial tone, with gaps of 1 s at most */
	s32 dialtone_gap;       /* blocks since the dial tone's last */

	/* busy tone cadence detector: the bounds of its on and off times
	   (ms), the cycles it takes (the country's, or 200 to 800 ms and
	   4) */
	s16 busy_on_min, busy_on_max, busy_off_min, busy_off_max;
	bool busy_bounds;               /* the country's bounds above */
	const tones::Tone *busy_tone[2]; /* its busy, congestion tone, if
					   it has them (MDMPRM_TONES) */
	s16 busy_need;
	Biquad cpt_bp;
	/* the high pass of the samples whose energy is the block's */
	Biquad energy_hp[2];
	float cpt_energy;
	s16 cpt_on;
	s32 cpt_run;            /* blocks in the current on/off run */
	s16 busy_cycles;

	/* V.25 calling tone, or the T.30 CNG of a fax call */
	s16 calling_tone;
	s16 text;               /* a text telephone call (MDMPRM_TEXT): no
				   answer tone to wait for */
	s16 fax;                /* 1 a fax call (CNG); -1 one without its
				   CNG (DSP_FAX_CNG=0); 0 data */
	s16 fastpos;            /* a V.29 FastPOS call (+MS=V29FP): its
				   980 Hz calling tone, all the time */
	s16 etc;                /* an ETC cellular caller (S116 bit 1): the
				   3Com firmware's 1500 Hz calling tone,
				   0.7 s in every 2.2 s */
	Osc ct;

	/* V.8 bis (MDMPRM_V8BIS): an initiating signal hands the call to
	   its pump (DP_V8BIS) */
	s16 v8bis;
	v8bis::SigRx v8b;

	/* its name in the log */
	const char *tag() const { return "callprog"; }
	s16 block();
	bool sit_block(float bp, float min);
	bool busy_part(bool on, s32 len) const;
	float dial_sample();
	bool pulse_digit(char ch);
	void pulse_dialling_now(s16 on);
	void hook_pulse(s16 broken);
	s16 start(struct modem *m, enum DP_ID id, s16 caller, s32 srate_,
		  s32 max_frag);
	s16 process(void *in, void *out, s32 cnt) override;
};

/* sets up the detectors on BLOCK_MS blocks, the dial string and its
   timings (S11 DTMF ms, S8 comma pause), dial tone wait (X2/X4), the
   answer timeout (S7 s) and the calling tone (V.25 1300 Hz, the 1100
   Hz CNG in fax mode, V.29 FastPOS's steady 980 Hz, or an ETC cellular
   caller's 1500 Hz); forgets any answer tone in the runtime; 0 */
s16 CallProgPump::start(struct modem *m, enum DP_ID id, s16 caller,
			 s32 srate_, s32 max_frag)
{
	const char *dial_;
	s16 i, v;
	static const float dt_freq[DT_N] = { 330, 440, 425, 480 };

	pump_setup(m, srate_, caller);
	if (rt) {
		rt->answer_tone = ANSTONE_NONE;
		rt->answer_tone_end = 0;
	}

	block_len = srate_ * BLOCK_MS / 1000;
	for (i = 0; i < DT_N; i++)
		dialtone[i].g.init(dt_freq[i], block_len, srate_);
	ans2100.g.init(2100, block_len, srate_);
	ans2225.g.init(2225, block_len, srate_);
	usb1.g.init(2250, block_len, srate_);
	{
		static const float sit_freq[SIT_N] = { 950, 1400, 1800 };
		for (i = 0; i < SIT_N; i++)
			sit[i].g.init(sit_freq[i], block_len, srate_);
	}
	sit_tone = -1;
	sit_step = 0;
	sit_blocks = sit_gap = 0;
	k56 = modem_get_sreg(m, SREG_DP) == DP_K56;
	pep = modem_get_sreg(m, SREG_DP) == DP_PEP;
	v8bis_g[0].init(pep ? 1437.5f : 1375, block_len, srate_);
	v8bis_g[1].init(pep ? 1687.5f : 2002, block_len, srate_);
	v8bis_blocks = 0;
	fine2225.init(2225, srate_ / 5, srate_);
	fine2250.init(2250, srate_ / 5, srate_);
	cpt_bp.bandpass(480, 1.2f, srate_);
	/* (Butterworth, 4th order) */
	energy_hp[0].highpass(200, 0.5412f, srate_);
	energy_hp[1].highpass(200, 1.3066f, srate_);
	{
		long vb = modem_get_param(m, MDMPRM_V8BIS);
		v8bis = vb > 0 && (vb & 1);
	}
	if (v8bis)
		v8b.init(srate_, v8bis::SigRx::PAIR_INIT);

	v = modem_get_sreg(m, SREG_DTMF_DURATION);
	dial_on = ms2samples(v > 40 ? v : 95, srate_);
	dial_off = dial_on;

	/* pulse dialing: ATP (the core's flag), the country's times */
	pulse = modem_get_param(m, GetPulseDialingFlag) > 0;
	v = static_cast<s16>(modem_get_param(m, GetPulseDialMakeTime));
	pulse_make = ms2samples(v > 0 ? v : 40, srate_);
	v = static_cast<s16>(modem_get_param(m, GetPulseDialBreakTime));
	pulse_break = ms2samples(v > 0 ? v : 60, srate_);
	v = static_cast<s16>(modem_get_param(m, GetPulseBetweenDigitsInterval));
	pulse_gap = ms2samples(v > 0 ? 10 * v : 800, srate_);
	v = static_cast<s16>(modem_get_param(m, GetPulseDialDigitPattern));
	pulse_pattern = v >= 1 && v <= 3 ? v : 1;

	/* busy tone: the country's cadence (10 ms), 20 ms either side for
	   the blocks */
	busy_on_min = 10 * static_cast<s16>(
				   modem_get_param(m, GetMinBusyCadenceOnTime));
	busy_on_max = 10 * static_cast<s16>(
				   modem_get_param(m, GetMaxBusyCadenceOnTime));
	busy_off_min =
		10 *
		static_cast<s16>(modem_get_param(m, GetMinBusyCadenceOffTime));
	busy_off_max =
		10 *
		static_cast<s16>(modem_get_param(m, GetMaxBusyCadenceOffTime));
	/* or rather the country's own busy and congestion tones of the
	   ITU's list (tones.h), if it has them: a part of either's cadence,
	   15% or 80 ms either side (the bounds above, Smart Link's table,
	   are only for a country with neither; with no bounds either, 0.2
	   to 0.8 s) */
	{
		intptr_t t = modem_get_param(m, MDMPRM_TONES);
		const tones::Country *c = t > 0 ?
			reinterpret_cast<const tones::Country *>(t) : nullptr;
		busy_tone[0] = c && c->busy.n ? &c->busy : nullptr;
		busy_tone[1] = c && c->congestion.n ? &c->congestion : nullptr;
	}
	busy_bounds = !busy_tone[0] && !busy_tone[1] &&
		!(busy_on_max <= 0 || busy_off_max <= 0 ||
		  busy_on_min > busy_on_max || busy_off_min > busy_off_max);
	if (!busy_bounds && !busy_tone[0] && !busy_tone[1]) {
		busy_on_min = busy_off_min = 200;
		busy_on_max = busy_off_max = 800;
		busy_bounds = true;
	} else if (busy_bounds) {
		busy_on_min -= 2 * BLOCK_MS;
		busy_off_min -= 2 * BLOCK_MS;
		busy_on_max += 2 * BLOCK_MS;
		busy_off_max += 2 * BLOCK_MS;
	}
	v = static_cast<s16>(modem_get_param(m, GetBusyDetectionCyclesNumber));
	busy_need = v >= 2 && v <= 8 ? v : 4;

	dial_ = reinterpret_cast<const char *>(
		modem_get_param(m, MDMPRM_DIALSTR));
	dial = dial_ ? dial_ : "";
	/* X2 and X4 wait for a dial tone, the others dial blindly; X3
	   and X4 report a busy tone, the others take no notice of it (a
	   ringing tone of 0.4 s on and 0.2 off, as some countries', has
	   the cadence of a busy tone) */
	v = modem_get_sreg(m, SREG_X_CODE);
	need_dialtone = (v == 2 || v == 4);
	busy_detect = v >= 3;
	v = static_cast<s16>(modem_get_sreg(m, SREG_DIAL_TONE_WAIT_TIME));
	blind_ms = v > 2 ? v * 1000 : BLIND_MS;
	/* a leased line (AT&L1, AT&L2) has no exchange: no dial tone or
	   busy tone, only the answerer's tone to listen for */
	if (modem_get_sreg(m, SREG_LEASED) > 0) {
		need_dialtone = 0;
		busy_detect = 0;
	}

	calling_tone = modem_get_param(m, GetCallingToneFlag) > 0;
	/* (and Contact ID's panel and fixed-line SMS's caller, whose
	   answerers have no answer tone either) */
	text = modem_get_param(m, MDMPRM_TEXT) > 0 ||
		modem_get_sreg(m, SREG_DP) == DP_CONTACTID ||
		modem_get_sreg(m, SREG_DP) == DP_SMS;
	fax = modem_get_param(m, MDMPRM_MODE) == MODEM_MODE_FAX;
	/* (tests: DSP_FAX_CNG=0, a fax caller that sends no CNG) */
	if (fax && env_off("DSP_FAX_CNG"))
		fax = -1;
	fastpos = !fax && modem_get_sreg(m, SREG_DP) == DP_V29FP;
	etc = !fax && !fastpos && caller &&
		(modem_get_sreg(m, SREG_ETC) & 2);
	ct.set_freq(fax ? 1100 : fastpos ? 980 : etc ? 1500 : 1300, srate_);

	/* like the original, X2/X4 insist on a dial tone even when there
	   is nothing to dial (D-Modem users run ATX3 for SIP lines); the
	   core hides the dial string the network dials (SIP) */
	if (*dial || need_dialtone)
		state = CP_DIALTONE;
	else {
		state = CP_WAIT_ANSWER;
		net_dialed = 1;
	}
	DSP_DBG("callprog: create, dial '%s'%s, srate %" PRId32 "\n", dial,
		pulse ? " (pulse)" : "", srate_);
	return 0;
}

/* one tone is "on" when it dominates the block energy */
static s16 cp_tone_block(struct cp_tone *t, float block_power, float min_power)
{
	if (t->g.power > min_power && t->g.power > 0.5f * block_power)
		t->blocks++;
	else
		t->blocks = 0;
	return t->blocks;
}

/* whether an on (or off) of len ms is a busy tone's: near a part of the
   country's busy or congestion tone, or within its bounds */
bool CallProgPump::busy_part(bool on, s32 len) const
{
	if (busy_bounds && (on ? len >= busy_on_min && len <= busy_on_max :
			    len >= busy_off_min && len <= busy_off_max))
		return true;
	for (const tones::Tone *t : busy_tone) {
		if (!t)
			continue;
		for (s16 k = on ? 0 : 1; k < t->n; k += 2) {
			s32 ms = static_cast<s32>(
				t->cadence[k] * 1000 + 0.5f);
			s32 tol = ms * 15 / 100 > 80 ? ms * 15 / 100 : 80;
			if (len >= ms - tol && len <= ms + tol)
				return true;
		}
	}
	return false;
}

/* the special information tone on one block of power bp (min: the
   least power of a tone): true when its third tone is complete after
   the first two in order */
bool CallProgPump::sit_block(float bp, float min)
{
	s16 now = -1;
	for (s16 k = 0; k < SIT_N; k++)
		if (sit[k].g.power > min && sit[k].g.power > 0.5f * bp)
			now = k;
	if (now == sit_tone && now >= 0) {
		sit_blocks++;
	} else {
		/* the tone that stopped: the next of the sequence, if its
		   length and the gap before it are right */
		if (sit_tone >= 0) {
			s32 ms = sit_blocks * BLOCK_MS;
			if (ms >= SIT_MIN_MS && ms <= SIT_MAX_MS &&
			    sit_tone == sit_step &&
			    (sit_step == 0 || sit_gap * BLOCK_MS <= SIT_GAP_MS))
				sit_step++;
			else
				sit_step = sit_tone == 0 && ms >= SIT_MIN_MS &&
					ms <= SIT_MAX_MS ? 1 : 0;
			sit_gap = 0;
		}
		if (now < 0 && sit_step > 0 &&
		    ++sit_gap * BLOCK_MS > SIT_GAP_MS)
			sit_step = 0;
		sit_tone = now;
		sit_blocks = now >= 0 ? 1 : 0;
	}
	/* (the third tone: complete when it is long enough; no wait for
	   its end, the announcement follows it) */
	return sit_step == SIT_N - 1 && sit_tone == SIT_N - 1 &&
		sit_blocks * BLOCK_MS >= SIT_MIN_MS &&
		sit_gap * BLOCK_MS <= SIT_GAP_MS;
}

/* process one complete detector block, returns a DPSTAT_ code */
s16 CallProgPump::block()
{
	float bp = block_energy / block_len;
	float min = tone_power(150);    /* about -43 dBm0 */
	float dt;
	s16 i, on;

	block_energy = 0;

	/* dial tone: any of the usual frequencies (or the 350+440 pair,
	   or any one from 300 Hz to 500 Hz: E.180, TBR 21),
	   steady or in a cadence whose gaps are 1 s at most (Italy's 0.2 s
	   on, 0.2 off, 0.6 on, 1 off): its blocks added up across them */
	dt = 0;
	for (i = 0; i < DT_N; i++)
		dt += dialtone[i].g.power;
	if (dt > 0.6f * bp && bp > min) {
		dialtone_blocks++;
		dialtone_gap = 0;
	} else if (++dialtone_gap * BLOCK_MS > 1000) {
		dialtone_blocks = 0;
	}

	/* @: remote ringing (0.5 s of sound at least), then the quiet
	   after it */
	if (state == CP_WAIT_QUIET) {
		if (bp > min) {
			quiet_blocks = 0;
			if (++sound_blocks >= 500 / BLOCK_MS)
				rang = 1;
		} else {
			sound_blocks = 0;
			if (rang)
				quiet_blocks++;
		}
	}

	if (state != CP_WAIT_ANSWER)
		return DPSTAT_OK;

	/* the special information tone: the call cannot be completed */
	if (sit_block(bp, min)) {
		DSP_DBG("callprog: special information tone\n");
		set_state(CP_DONE);
		return DPSTAT_SIT;
	}

	/* answer tones: 300 ms of 2100 Hz, 2225 Hz or V.22 unscrambled ones */
	if (cp_tone_block(&ans2100, bp, min) >= 300 / BLOCK_MS ||
	    cp_tone_block(&ans2225, bp, min) >= 300 / BLOCK_MS ||
	    cp_tone_block(&usb1, bp, min) >= 300 / BLOCK_MS) {
		s16 tone = ans2225.blocks >= 300 / BLOCK_MS &&
			fine2225.power > fine2250.power ? ANSTONE_2225 :
			ANSTONE_2100;
		DSP_DBG("callprog: answer tone %s detected\n",
			tone == ANSTONE_2225 ? "2225" : "2100");
		/* the runtime comes with modem_start(), after we were
		   created for a dial */
		if (!rt)
			rt = reinterpret_cast<struct dp_runtime *>(
				modem_get_param(modem, MDMPRM_DPRUNTIME));
		if (rt) {
			rt->answer_tone = tone;
			rt->answer_tone_end = total;
		}
		set_state(CP_DONE);
		return DPSTAT_CHANGEDP;
	}

	/* K56flex: V.8bis's dual tone, 150 ms of it (its MRe lasts 400):
	   the V.34 pump answers it; PEP: its timing tones, 50 ms of them
	   (the start-up's epoch of them lasts 136) */
	if (k56 || pep) {
		float p0 = v8bis_g[0].power, p1 = v8bis_g[1].power;
		v8bis_blocks = p0 > min && p1 > min && p0 > 0.2f * bp &&
			p1 > 0.2f * bp && p0 + p1 > 0.6f * bp ?
			static_cast<s16>(v8bis_blocks + 1) : 0;
		if (v8bis_blocks >= (pep ? 50 : 150) / BLOCK_MS) {
			DSP_DBG("callprog: %s detected\n", pep ?
				"PEP's timing tones" : "V.8bis initiating tone");
			if (!rt)
				rt = reinterpret_cast<struct dp_runtime *>(
					modem_get_param(modem,
							MDMPRM_DPRUNTIME));
			if (rt) {
				rt->answer_tone = pep ? ANSTONE_PEP :
					ANSTONE_V8BIS;
				rt->answer_tone_end = total;
			}
			set_state(CP_DONE);
			return DPSTAT_CHANGEDP;
		}
	}

	/* busy / congestion: busy_need cycles of the cadence on and off */
	on = cpt_energy / block_len > min &&
		cpt_energy > 0.5f * block_len * bp;
	cpt_energy = 0;
	if (on == cpt_on) {
		cpt_run++;
	} else {
		s32 len = cpt_run * BLOCK_MS;
		if (busy_part(cpt_on, len))
			busy_cycles += cpt_on ? 1 : 0;
		else
			busy_cycles = 0;
		cpt_on = on;
		cpt_run = 1;
		if (busy_detect && busy_cycles >= busy_need) {
			DSP_DBG("callprog: busy\n");
			return DPSTAT_BUSY;
		}
	}
	return DPSTAT_OK;
}

/* the line's hook broken (1) or made (0) for a pulse */
void CallProgPump::hook_pulse(s16 broken)
{
	pulse_broken = broken;
	modem_set_param(modem, MDMPRM_PULSE_HOOK, broken);
}

/* pulse dialling begun (on) or over, told the line (MDMPRM_PULSE_DIALLING)
   once each */
void CallProgPump::pulse_dialling_now(s16 on)
{
	if (on == pulse_dialling)
		return;
	pulse_dialling = on;
	modem_set_param(modem, MDMPRM_PULSE_DIALLING, on);
}

/* a digit dialed in pulses (the country's pattern): the first break
   now; false (DTMF instead, from now on) if the line cannot, or if ch
   is no digit 0 to 9 (*, #, A to D have no pulses: skipped) */
bool CallProgPump::pulse_digit(char ch)
{
	s16 n;

	if (pulse_unable || ch < '0' || ch > '9')
		return false;
	n = ch == '0' ? 10 : ch - '0';
	if (pulse_pattern == 2)
		n = ch == '0' ? 1 : n + 1;
	else if (pulse_pattern == 3)
		n = ch == '0' ? 10 : 10 - n;
	pulse_dialling_now(1);
	if (modem_set_param(modem, MDMPRM_PULSE_HOOK, 1) < 0) {
		DSP_DBG("callprog: the line has no pulse dialing: DTMF\n");
		pulse_unable = 1;
		pulse_dialling_now(0);
		return false;
	}
	pulse_broken = 1;
	pulses_left = n;
	pulse_left = pulse_break;
	return true;
}

/* the next dialing sample: DTMF digits (S11 ms on and off) or pulses
   (the country's break and make, then its gap between digits; the
   line silent), ',' a pause of S8 s, 'P' and 'T' pulse and tone from
   there on, 'W' to CP_WAIT_DIALTONE, '@' to CP_WAIT_QUIET, ';' to
   CP_HOLD (DPSTAT_DIALED due), other characters skipped; at the end of
   the string to CP_WAIT_ANSWER */
float CallProgPump::dial_sample()
{
	char ch;

	for (;;) {
		if (pulses_left > 0) {
			if (--pulse_left > 0)
				return 0;
			if (pulse_broken) {
				hook_pulse(0);
				if (--pulses_left > 0)
					pulse_left = pulse_make;
				else
					pause_left = pulse_gap;
			} else {
				hook_pulse(1);
				pulse_left = pulse_break;
			}
			return 0;
		}
		if (pause_left > 0) {
			pause_left--;
			return 0;
		}
		if (digit_left > 0) {
			digit_left--;
			if (digit_on) {
				if (digit_left == 0) {
					digit_on = 0;
					digit_left = dial_off;
				}
				return dtmf.next();
			}
			return 0;
		}
		ch = dial[dial_pos];
		if (!ch) {
			pulse_dialling_now(0);
			modem_set_param(modem, MDMPRM_DIAL_DONE, 1);
			set_state(CP_WAIT_ANSWER);
			return 0;
		}
		dial_pos++;
		if (ch == ',') {
			s16 s8 = modem_get_sreg(modem, SREG_DIAL_PAUSE_TIME);
			pause_left = static_cast<long>(s8 > 0 ? s8 : 2) * srate;
		} else if (ch == 'W' || ch == 'w') {
			dialtone_blocks = dialtone_gap = 0;
			set_state(CP_WAIT_DIALTONE);
			return 0;
		} else if (ch == '@') {
			rang = sound_blocks = quiet_blocks = 0;
			set_state(CP_WAIT_QUIET);
			return 0;
		} else if (ch == ';') {
			pulse_dialling_now(0);
			dialed = 1;
			set_state(CP_HOLD);
			return 0;
		} else if (ch == 'P' || ch == 'p') {
			pulse = 1;
		} else if (ch == 'T' || ch == 't') {
			pulse_dialling_now(0);
			pulse = 0;
		} else if (pulse && pulse_digit(ch)) {
			return 0;
		} else if (pulse && !pulse_unable && !strchr("0123456789", ch)) {
			/* (no pulses for *, #, A to D) */
		} else if (!dtmf.set(ch, srate, digital_line(modem))) {
			digit_on = 1;
			digit_left = dial_on;
		}
		/* other modifiers (!, spaces, ...) are ignored */
	}
}

/* cnt samples: all the detectors on the input, then per state the dial
   tone wait (DPSTAT_NODIALTONE after S6 s, 2 s at least), dialing, W's
   dial tone wait (DPSTAT_NODIALTONE after S7 s), @'s wait for 5 s of
   quiet after ringing (DPSTAT_NOANSWER after S7 s), the hold after a
   ';' (DPSTAT_DIALED once; dialing again when the dial string grows),
   or the wait for an answer with the calling tone (DPSTAT_NOANSWER
   after S7 s); block() adds DPSTAT_CHANGEDP or DPSTAT_BUSY.  The first
   non OK status of the block is returned. */
s16 CallProgPump::process(void *in, void *out, s32 cnt)
{
	s16 *src = static_cast<s16*>(in), *dst = static_cast<s16*>(out);
	s16 ret = DPSTAT_OK;
	s32 i;

	/* the network dialed the number up to a ';': held at once */
	if (net_dialed) {
		const char *semi = strchr(dial, ';');
		net_dialed = 0;
		if (semi) {
			dial_pos = semi + 1 - dial;
			dialed = 1;
			set_state(CP_HOLD);
		}
	}

	for (i = 0; i < cnt; i++) {
		float x = src[i], y = 0, b;
		s16 k;

		for (k = 0; k < DT_N; k++)
			dialtone[k].g.run(x);
		ans2100.g.run(x);
		ans2225.g.run(x);
		usb1.g.run(x);
		for (k = 0; k < SIT_N; k++)
			sit[k].g.run(x);
		if (k56 || pep) {
			v8bis_g[0].run(x);
			v8bis_g[1].run(x);
		}
		fine2225.run(x);
		fine2250.run(x);
		b = cpt_bp.run(x);
		cpt_energy += b * b;
		/* (under 200 Hz there is no tone of ours: the hum of the
		   supply, a railway's 16 2/3 Hz or a ring signal beside,
		   at -20 dBm0 as in ETS 300 114, kept the answer tone
		   from being most of the block) */
		b = energy_hp[1].run(energy_hp[0].run(x));
		block_energy += b * b;
		if (++block_n >= block_len) {
			block_n = 0;
			k = block();
			if (k != DPSTAT_OK && ret == DPSTAT_OK)
				ret = k;
		}

		switch (state) {
		case CP_DIALTONE:
			/* (blind: 2.7 s at least after off hook, TBR 21
			   4.8.1.1 and AS/CA S002 5.3.5.4.1; more with
			   S6 above 2) */
			if (dialtone_blocks * BLOCK_MS >= 1000 ||
			    (!need_dialtone &&
			     count >= ms2samples(blind_ms, srate)))
				set_state(CP_DIAL);
			else if (need_dialtone &&
				 count >= static_cast<long>(modem_get_sreg(
						  modem,
						  SREG_DIAL_TONE_WAIT_TIME)) *
						  srate &&
				 count >= ms2samples(2000, srate) &&
				 /* (a dial tone in a cadence being heard:
				    2 s more for it) */
				 (!dialtone_blocks ||
				  count >= static_cast<long>(modem_get_sreg(
						   modem,
						   SREG_DIAL_TONE_WAIT_TIME)) *
							   srate +
						   ms2samples(2000, srate))) {
				DSP_DBG("callprog: no dial tone\n");
				if (ret == DPSTAT_OK)
					ret = DPSTAT_NODIALTONE;
			}
			break;
		case CP_DIAL:
			y = dial_sample();
			break;
		case CP_WAIT_DIALTONE:
			if (dialtone_blocks * BLOCK_MS >= 1000)
				set_state(CP_DIAL);
			else if (count >= timeout && ret == DPSTAT_OK) {
				DSP_DBG("callprog: no dial tone (W)\n");
				ret = DPSTAT_NODIALTONE;
			}
			break;
		case CP_WAIT_QUIET:
			if (quiet_blocks * BLOCK_MS >= 5000)
				set_state(CP_DIAL);
			else if (count >= timeout && ret == DPSTAT_OK) {
				DSP_DBG("callprog: no quiet answer (@)\n");
				ret = DPSTAT_NOANSWER;
			}
			break;
		case CP_HOLD:
			if (dialed) {
				if (ret == DPSTAT_OK) {
					dialed = 0;
					ret = DPSTAT_DIALED;
				}
			} else if (dial[dial_pos])
				set_state(CP_DIAL);
			break;
		case CP_WAIT_ANSWER:
			/* V.8 bis's initiating signal (10.2.1): its pump
			   answers it */
			if (v8bis && ret == DPSTAT_OK) {
				u8 s = v8b.run(x);
				if (s != v8bis::SIG_NONE) {
					DSP_DBG("callprog: V.8 bis %s\n",
						v8bis::sig_name(s));
					if (!rt)
						rt = reinterpret_cast<
							struct dp_runtime *>(
							modem_get_param(modem,
							MDMPRM_DPRUNTIME));
					if (rt)
						rt->v8bis_sig = s;
					set_state(CP_DONE);
					std::fill(dst + i, dst + cnt, s16{0});
					return hand_over(DP_V8BIS, 0);
				}
			}
			/* a text telephone has no answer tone: its pump
			   from the dialling's end */
			if (text && ret == DPSTAT_OK) {
				set_state(CP_DONE);
				std::fill(dst + i, dst + cnt, s16{0});
				return DPSTAT_CHANGEDP;
			}
			if (fax > 0) {
				/* CNG: 0.5 s of 1100 Hz every 3.5 s */
				if (count % ms2samples(3500, srate) <
				    ms2samples(500, srate))
					y = 0.5f * DSP_TX_AMPLITUDE * ct.next();
			} else if (fastpos)
				y = 0.5f * DSP_TX_AMPLITUDE * ct.next();
			else if (etc) {
				if (count % ms2samples(2200, srate) <
				    ms2samples(700, srate))
					y = 0.5f * DSP_TX_AMPLITUDE * ct.next();
			}
			else if (!fax && calling_tone &&
				   count >= ms2samples(500, srate) &&
				   (count % ms2samples(2500, srate)) <
				   ms2samples(600, srate))
				y = 0.5f * DSP_TX_AMPLITUDE * ct.next();
			if (count >= timeout && ret == DPSTAT_OK) {
				DSP_DBG("callprog: no answer\n");
				ret = DPSTAT_NOANSWER;
			}
			break;
		case CP_DONE:
			break;
		}
		dst[i] = dsp_clip16(y);
		count++;
		total++;
	}
	return ret;
}

/* registers the pump as DP_CALLPROG: modem_dp_register()'s result */
s16 dp_callprog_init(void)
{
	return modem_dp_register(DP_CALLPROG, &PumpOps<CallProgPump>::ops);
}

/* deregisters it */
void dp_callprog_exit(void)
{
	modem_dp_deregister(DP_CALLPROG, &PumpOps<CallProgPump>::ops);
}

} // namespace dsp
