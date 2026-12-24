/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dp_v22.cpp - ITU V.22 / Bell 212A (1200 bit/s DPSK) and
 *               ITU V.22bis (2400 bit/s 16-QAM) data pump
 *
 *    600 baud, calling side transmits on 1200 Hz, answering side on
 *    2400 Hz.  Constellation and differential quadrant coding follow
 *    the tables of the original library (SMCv22_*): first quadrant
 *    points 00 (1,1), 01 (3,1), 10 (1,3), 11 (3,3); 1200 bit/s uses the
 *    01 point of each quadrant; dibit 00 -> +90, 01 -> 0, 10 -> +180,
 *    11 -> +270 degrees.
 *
 *    Fast connect (S49 bit 0, docs/dsp/fastpos.md): the point of sale
 *    terminals' short handshake, which no Recommendation describes (V.22
 *    FastConnect is Hypercom's, a de facto one).  The answerer sends a
 *    short answer tone (S50); the caller, whose call progress heard
 *    300 ms of it, sends scrambled ones at once (V.22, Bell 212A) or S1
 *    once it hears the unscrambled ones (V.22bis); either side goes on
 *    after 50 ms of the other's scrambled ones, and data begins 150 ms
 *    later.  With S49 bit 1 each side sends HDLC flags, scrambled, for
 *    its scrambled ones at 1200 bit/s (what some point of sale hosts
 *    send and expect); the receivers take either.
 *
 *    Transmitter: QamTx (root raised cosine pulses on our carrier).
 *    Receiver: band pass, down conversion, root raised cosine matched
 *    filter, AGC, cubic interpolator driven by a Gardner timing loop,
 *    T/2 spaced LMS equalizer and a decision directed carrier PLL: its
 *    own, not QamRx, for the AGC on every sample, the interpolation after
 *    a fixed matched filter and the equalizer that trains on scrambled
 *    signals only, which the interop tests with the other modems were
 *    tuned on.
 *
 */

#include <cinttypes>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <vector>

#include "dm_types.h"
#include "dsp.h"
#include "pump.h"
#include "qam.h"
#include "dsp_kernels.h"

namespace dsp {

#define V22_BAUD      600
#define V22_ALPHA     0.75f
#define V22_SPAN      3                 /* pulse half length, symbols */
#define V22_EQ_LEN    16                /* T/2 spaced taps */
#define V22_SYM_POWER 10.0f             /* mean power of both constellations */

#define MS2SYM(ms) (static_cast<s32>(ms) * V22_BAUD / 1000)

/* fast connect (S49): the remote's scrambled ones (or flags) heard this
   long, then this much more of ours before the data; the caller's
   unscrambled ones before its S1 (V.22bis), and the scrambled ones at
   1200 bit/s that each V.22bis side sends before 2400; the answer tone
   by default (S50 0) */
#define FAST_SB1_MS     50
#define FAST_DATA_MS    150
#define FAST_USB1_MS    50
#define FAST_BIS_SB1_MS 250
#define FAST_ANS_MS     400

enum v22_tx {
	TX_SILENCE,
	TX_ANSTONE,
	TX_USB1,        /* unscrambled binary ones at 1200 bit/s */
	TX_S1,          /* unscrambled 00/11 dibits: V.22bis capability */
	TX_SB1_1200,    /* scrambled binary ones at 1200 bit/s */
	TX_SB1_2400,    /* scrambled binary ones at 2400 bit/s */
	TX_FLAGS,       /* scrambled HDLC flags at 1200 bit/s (fast
			   connect, S49 bit 1) */
	TX_DATA,
	/* remote loop 2 (7.1/V.22, 7.1/V.22 bis), at the data rate:
	   unscrambled binary ones, scrambled reversals, scrambled
	   binary ones, no line signal */
	TX_L2_USB1,
	TX_L2_REV,
	TX_L2_SB1,
	TX_L2_GAP,
};

/* remote loop 2 in data (7.1/V.22, 7.1/V.22 bis): none; DCE A's
   unscrambled ones (the initiation), its scrambled ones, the loop up,
   its 77 ms without line signal (the termination); DCE B's scrambled
   reversals, its loop */
enum v22_loop2 { L2_IDLE, L2_A_USB1, L2_A_SB1, L2_A_UP, L2_A_GAP,
		 L2_B_REV, L2_B_LOOP };

enum v22_state {
	/* answering side */
	A_SILENCE,
	A_ANSTONE,
	A_GAP,
	A_USB1,
	A_S1_END,       /* the caller's S1 heard: wait for its end */
	A_S1,
	A_SB1_1200,
	A_SB1_2400,
	A_V22_SB1,
	/* calling side */
	C_WAIT_USB1,
	C_GAP,
	C_S1,
	C_SB1_1200,
	C_SB1_2400,
	C_V22_SB1,
	/* both */
	V22_WAIT_RX,
	V22_DATA,
};

struct V22Pump : PumpBase<V22Pump, v22_state> {
	static constexpr const char *name = "V.22/V.22bis data pump";

	s16 bis;                /* we offer V.22bis */
	s16 remote_bis;         /* remote sent S1 */
	s16 automode;           /* fallen back from V.32bis: V.21 next */
	/* a Bell 103 caller takes our unscrambled ones (2250 Hz) for its
	   answerer's 2225 Hz mark and answers with its own, 1270 Hz: 100 ms
	   of it before its data (only a pure tone, a V.22 caller never
	   sends one) */
	Bell103Detect bell;
	f32 sps;              /* samples per symbol */
	s16 fast;               /* the short handshake (S49 bit 0) */
	s16 flags_hs;           /* HDLC flags for its scrambled ones at
				   1200 bit/s (S49 bit 1) */
	s32 ans_ms;             /* the answer tone's length, ms */
	f32 dec_mse = 1;      /* the decision error over the point's
				   power, averaged */

	/* transmitter */
	enum v22_tx tx_mode;
	s32 tx_rate;
	s16 tx_quad;
	s16 tx_s1_phase;
	s16 tx_flag_bit;        /* the next bit of the flag (TX_FLAGS) */
	V22Scrambler tx_scr;
	QamTx tx;               /* on our carrier (1200 Hz calling, 2400 Hz
				   answering) */
	Osc ans;

	/* receiver front end */
	Biquad rx_bp;
	Osc rx_lo;
	/* matched filter taps, oldest sample first, then zeros up to
	   mf_stride (a multiple of 4) */
	std::vector<f32> mf;
	std::vector<f32> mf_re, mf_im;   /* the input, real and imaginary */
	s16 mf_len, mf_pos, mf_stride;
	Circuit109 carrier;
	f32 agc_pwr, agc_alpha;

	/* timing recovery */
	cplx hist[4];
	f32 t_next;
	f32 t_adj;
	s16 half;
	cplx mid, prev_sym;

	/* equalizer and carrier recovery */
	cplx eq[V22_EQ_LEN];
	cplx eq_buf[V22_EQ_LEN];
	f32 eq_mu;
	s16 adapt;
	s16 eq_train;           /* remote sends scrambled data now */
	s16 eq_freeze;          /* remote is changing to 16 points */
	cplx facq;              /* the frequency acquisition: the mean of
				   the 4 points' phase steps, times 4 */
	f32 theta, dtheta;
	s32 rx_rate;            /* 1200 or 2400: slicer and data path */
	s16 rx_quad;

	/* pattern detectors */
	s32 run_usb1, run_s1, run_sb1_12, run_sb1_24;
	u8 rx_byte12;           /* the last 8 bits of the 1200 bit/s path */
	s32 run_flags12;        /* HDLC flags in a row on it */
	s16 since_flag12;       /* its bits since the last flag */
	s16 last_dibit;
	s16 dq1, dq2;
	s32 run_periodic;       /* tone like (period 1 or 2) input */
	cplx last_y;
	f32 rot_avg;          /* mean phase step per symbol of the input */
	s32 s1_seen;            /* sample time when remote S1 was detected */
	s16 sb1_seen;           /* remote scrambled ones at 1200 bit/s */
	s32 sb1_at;             /* when 270 ms of them were in */
	V22Scrambler rx_scr12, rx_scr24;

	/* remote loop 2 (loop2_symbol()) */
	enum v22_loop2 l2;
	s32 l2_n;               /* symbols in its step */
	s32 l2_usb1;            /* unscrambled ones at the data rate in a
				   row, symbols */
	s32 l2_quiet;           /* B: symbols without them */
	s32 l2_rev;             /* descrambled reversals in a row, bits */
	s16 l2_last;            /* the last descrambled bit */
	s16 l2_off;             /* B: the line signal went in the loop */
	f32 l2_fast, l2_ref;  /* the matched filter's power: now (2 ms),
				   and the line signal's (100 ms) */
	s32 l2_low, l2_high;    /* samples below and above it */
	s16 rx_hold;            /* the receiver does not adapt (AGC,
				   timing, carrier PLL, equalizer): B in
				   the loop with the line signal 20 dB down
				   (A's termination: what is left is our
				   own echo), or a short drop in data
				   (drop_n) */
	s32 drop_n;             /* samples to hold for after a drop of
				   the line signal in data */
	s32 drop_low;           /* samples of the drop so far */
	s16 tx_rev;             /* the next bit of TX_L2_REV */

	const char *mode_name() const;
	/* its name in the log (the mode's) */
	const char *tag() const { return mode_name(); }
	/* in data mode (the carrier watched, no handshake timeout) */
	bool in_data() const { return state == V22_DATA; }
	void set_state(enum v22_state state_);
	cplx tx_symbol();
	f32 tx_sample();
	s16 slice(cplx z, cplx *d, s16 *q34);
	void rx_bits(s16 dquad, s16 q34_16, s16 dq_raw);
	void eq_reset();
	void freq_acquire(f32 step);
	void rx_symbol(cplx y);
	void rx_reset();
	void rx_sample(f32 x);
	void set_rx_rate(s32 rate);
	void set_tx(enum v22_tx mode);
	/* the 1200 bit/s scrambled ones (or flags) to send */
	enum v22_tx sb1_mode() const
	{
		return flags_hs ? TX_FLAGS : TX_SB1_1200;
	}
	bool remote_sb1(s32 sym) const;
	s16 connect();
	s16 handshake();
	s16 start(struct modem *m, enum DP_ID id, s16 caller_, s32 srate_,
		  s32 max_frag);
	/* the remote loop 2 of the call is gone with the pump */
	~V22Pump() override
	{
		if (rt)
			rt->loop2_own = 0;
	}
	void loop2_event(s16 ev);
	void loop2_cmd();
	void loop2_symbol(const u8 *bits, s16 n, s16 raw, s16 q34_raw);
	bool drop_hold();
	void loop2_level(f32 p);
	s16 sample(f32 x, f32 *y);
	/* cnt samples in and out, through sample() */
	s16 process(void *in, void *out, s32 cnt) override
	{
		return pump_loop(in, out, cnt);
	}
};

/* quadrant change for the first dibit (Q1 Q2, Q1 first in time) */
static const s16 dibit2quad[4] = { 1, 0, 2, 3 };
/* and back: quadrant change -> dibit, the table is an involution */
static const s16 quad2dibit[4] = { 1, 0, 2, 3 };

/* first quadrant constellation indexed by Q3 Q4 */
static const cplx v22_points[4] = {
	{ 1, 1 }, { 3, 1 }, { 1, 3 }, { 3, 3 }
};

/* c turned by quad * 90 degrees counter clockwise */
static cplx rot90(cplx c, s16 quad)
{
	switch (quad & 3) {
	case 1: return cplx_make(-c.im, c.re);
	case 2: return cplx_make(-c.re, -c.im);
	case 3: return cplx_make(c.im, -c.re);
	default: return c;
	}
}

/* the name for the debug output */
const char *V22Pump::mode_name() const
{
	return bis ? "V22bis" : "V22";
}

/* to state_, count from 0; from A_S1 / C_GAP on the remote's signal is
   scrambled and the equalizer may train */
void V22Pump::set_state(enum v22_state state_)
{
	PumpBase::set_state(state_);
	/* from here on the remote modem sends scrambled signals */
	if (state_ == A_S1 || state_ == C_GAP)
		eq_train = 1;
}

/*
 *    transmitter
 */

/* the next symbol of the current tx_mode: 0 in silence or during the
   answer tone, else the quadrant advanced by the (scrambled) dibit and
   the point of Q3Q4 (01 at 1200 bit/s); data bits from the link layer */
cplx V22Pump::tx_symbol()
{
	u8 bits[4] = { 1, 1, 1, 1 };
	s16 n = tx_rate == 2400 ? 4 : 2;
	s16 i, dibit, q34 = 1;

	switch (tx_mode) {
	case TX_SILENCE:
	case TX_ANSTONE:
		return cplx_make(0, 0);
	case TX_USB1:
		tx_quad = (tx_quad + dibit2quad[3]) & 3;
		return rot90(v22_points[1], tx_quad);
	case TX_S1:
		dibit = tx_s1_phase ? 3 : 0;
		tx_s1_phase ^= 1;
		tx_quad = (tx_quad + dibit2quad[dibit]) & 3;
		return rot90(v22_points[1], tx_quad);
	case TX_SB1_1200:
		n = 2;
		break;
	case TX_FLAGS:
		/* 01111110, the first bit first */
		n = 2;
		for (i = 0; i < n; i++) {
			bits[i] = tx_flag_bit == 0 || tx_flag_bit == 7 ? 0 : 1;
			tx_flag_bit = (tx_flag_bit + 1) & 7;
		}
		break;
	case TX_SB1_2400:
		n = 4;
		break;
	case TX_DATA:
		modem_get_bits(modem, 1, bits, n);
		break;
	case TX_L2_USB1:
		/* unscrambled ones at the data rate: dibit 11 (and Q3Q4 11
		   at 2400 bit/s) */
		tx_quad = (tx_quad + dibit2quad[3]) & 3;
		return rot90(v22_points[n == 4 ? 3 : 1], tx_quad);
	case TX_L2_REV:
		for (i = 0; i < n; i++) {
			bits[i] = static_cast<u8>(tx_rev);
			tx_rev ^= 1;
		}
		break;
	case TX_L2_SB1:
		break;
	case TX_L2_GAP:
		return cplx_make(0, 0);
	}
	for (i = 0; i < n; i++)
		bits[i] = tx_scr.scramble(bits[i] & 1);
	dibit = bits[0] << 1 | bits[1];
	if (n == 4)
		q34 = bits[2] << 1 | bits[3];
	tx_quad = (tx_quad + dibit2quad[dibit]) & 3;
	return rot90(v22_points[q34], tx_quad);
}

/* the next line sample: the answer tone, or the pulse shaped symbols
   on our carrier (1200 Hz calling, 2400 Hz answering) */
f32 V22Pump::tx_sample()
{
	if (tx_mode == TX_ANSTONE) {
		/* the symbols start afresh after it */
		tx.t = 0;
		tx.flush();
		return DSP_TX_AMPLITUDE * ans.next();
	}
	return tx.sample([this] { return tx_symbol(); });
}

/*
 *    receiver
 */

/* the decision for z: returns its quadrant, the point in *d and its
   Q3Q4 in *q34 (always 01 at 1200 bit/s) */
s16 V22Pump::slice(cplx z, cplx *d, s16 *q34)
{
	s16 quad;
	cplx r;

	/* 1200 bit/s has one point a quadrant, 01 (3 + j), 18 degrees off
	   the axes: decide around it, 45 degrees each way, not on the axes,
	   or a phase error of 18 degrees (a speech codec's) turns it into
	   its neighbour (z turned by 26.6 degrees, 2 + j, puts it on the
	   diagonal).  Only with a remote known to be V.22: as V.22bis
	   ourselves, before data a remote may yet turn out V.22bis (S1)
	   and change to all 16 points while we are at 1200; the axes then */
	r = z;
	if (rx_rate == 1200 && !remote_bis && (!bis || state == V22_DATA))
		r = cplx_mul(z, cplx_make(2, 1));
	if (r.re >= 0)
		quad = r.im >= 0 ? 0 : 3;
	else
		quad = r.im >= 0 ? 1 : 2;
	if (rx_rate == 2400) {
		r = rot90(z, -quad);
		*q34 = (r.im > 2) << 1 | (r.re > 2);
	} else
		*q34 = 1;
	*d = rot90(v22_points[*q34], quad);
	return quad;
}

/* dquad: the quadrant change of the decisions; dq_raw: the phase change
   from the last symbol, whatever the carrier phase (for the unscrambled
   patterns) */
void V22Pump::rx_bits(s16 dquad, s16 q34_16, s16 dq_raw)
{
	s16 dibit = quad2dibit[dquad], raw = quad2dibit[dq_raw];
	s16 b0 = dibit >> 1, b1 = dibit & 1;
	s16 ones12, ones24, i;
	u8 bits[4];

	/* raw (unscrambled) patterns, from the phase changes themselves: S1
	   is two points 90 degrees apart, which the decisions put in the same
	   quadrant while the carrier phase is near 45 degrees off, and there
	   its error averages out (the receiver of the answerer, which has
	   just the caller's 100 ms of S1 to find it in, took a V.22bis caller
	   for V.22) */
	run_usb1 = raw == 3 ? run_usb1 + 1 : 0;
	if ((raw == 0 && last_dibit == 3) || (raw == 3 && last_dibit == 0))
		run_s1++;
	else
		run_s1 = 0;
	last_dibit = raw;

	/* 1200 bit/s path */
	bits[0] = rx_scr12.descramble(b0);
	bits[1] = rx_scr12.descramble(b1);
	ones12 = bits[0] & bits[1];
	run_sb1_12 = ones12 ? run_sb1_12 + 1 : 0;
	/* HDLC flags (fast connect's handshake) on it, a flag every 8 bits */
	for (i = 0; i < 2; i++) {
		rx_byte12 = static_cast<u8>(rx_byte12 >> 1 | bits[i] << 7);
		if (rx_byte12 == 0x7E) {
			run_flags12 = since_flag12 == 7 ? run_flags12 + 1 : 1;
			since_flag12 = 0;
		} else if (++since_flag12 > 8)
			run_flags12 = 0;
	}

	/* 2400 bit/s path */
	{
		u8 b24[4];
		b24[0] = rx_scr24.descramble(b0);
		b24[1] = rx_scr24.descramble(b1);
		b24[2] = rx_scr24.descramble(q34_16 >> 1);
		b24[3] = rx_scr24.descramble(q34_16 & 1);
		ones24 = b24[0] & b24[1] & b24[2] & b24[3];
		run_sb1_24 = ones24 ? run_sb1_24 + 1 : 0;
		DSP_TRACE("%s: b24 %d%d%d%d run %d\n", caller ? "C" : "A",
			  b24[0], b24[1], b24[2], b24[3], run_sb1_24);
		if (rx_rate == 2400)
			memcpy(bits, b24, 4);
	}

	if (state == V22_DATA && carrier.on()) {
		if (dp.id != DP_B212)
			loop2_symbol(bits, rx_rate == 2400 ? 4 : 2, raw,
				     q34_16);
		modem_put_bits(modem, 1, bits, rx_rate == 2400 ? 4 : 2);
	}
}

/* a loop 2 event ev for the core (dp_runtime_loop2()) */
void V22Pump::loop2_event(s16 ev)
{
	DSP_DBG("%s: loop 2 event %d\n", mode_name(), ev);
	if (rt)
		rt->loop2_event = ev;
}

/* the core's loop 2 command, once per symbol in data: DCE A starts
   with unscrambled ones (7.1.1), or ends with 77 ms of no line signal
   (7.1.2); a test that is not up yet ends at once */
void V22Pump::loop2_cmd()
{
	s16 cmd = rt ? rt->loop2_cmd : 0;
	if (!cmd)
		return;
	rt->loop2_cmd = 0;
	if (cmd == LOOP2_START && l2 == L2_IDLE) {
		l2 = L2_A_USB1;
		l2_n = 0;
		l2_rev = 0;
		set_tx(TX_L2_USB1);
	} else if (cmd == LOOP2_END && l2 == L2_A_UP) {
		l2 = L2_A_GAP;
		l2_n = 0;
		set_tx(TX_L2_GAP);
	} else if (cmd == LOOP2_END &&
		   (l2 == L2_A_USB1 || l2 == L2_A_SB1)) {
		l2 = L2_IDLE;
		set_tx(TX_DATA);
		loop2_event(LOOP2_EV_ENDED);
	}
}

/* a symbol received in data (its n descrambled bits, the raw dibit and
   Q3Q4): remote loop 2's signals (7.1/V.22, 7.1/V.22 bis).  B: 190 ms
   of unscrambled ones (154 to 231) ask for the loop, if the core grants
   it; it answers with scrambled reversals, and loops when the ones
   stop.  A: 270 ms (231 to 308) of the reversals, then of its own
   scrambled ones back, and the loop is up */
void V22Pump::loop2_symbol(const u8 *bits, s16 n, s16 raw, s16 q34_raw)
{
	const bool usb1 = raw == 3 && (n == 2 || q34_raw == 3);
	l2_usb1 = usb1 ? l2_usb1 + 1 : 0;
	for (s16 i = 0; i < n; i++) {
		l2_rev = bits[i] != l2_last ? l2_rev + 1 : 0;
		l2_last = bits[i];
	}
	const s32 sb1 = n == 4 ? run_sb1_24 : run_sb1_12;
	const s32 limit = MS2SYM(3000);
	/* (A's gap counts samples: handshake()) */
	if (l2 != L2_A_GAP)
		l2_n++;
	switch (l2) {
	case L2_IDLE:
		if (rt && rt->loop2_grant && l2_usb1 >= MS2SYM(190)) {
			l2 = L2_B_REV;
			l2_n = l2_quiet = 0;
			tx_rev = 1;
			set_tx(TX_L2_REV);
			loop2_event(LOOP2_EV_ASKED);
		}
		break;
	case L2_A_USB1:
		if (l2_rev >= MS2SYM(270) * n) {
			l2 = L2_A_SB1;
			l2_n = 0;
			set_tx(TX_L2_SB1);
		} else if (l2_n >= limit) {
			l2 = L2_IDLE;
			set_tx(TX_DATA);
			loop2_event(LOOP2_EV_FAILED);
		}
		break;
	case L2_A_SB1:
		if (sb1 >= MS2SYM(270)) {
			l2 = L2_A_UP;
			set_tx(TX_DATA);
			loop2_event(LOOP2_EV_UP);
		} else if (l2_n >= limit) {
			l2 = L2_IDLE;
			set_tx(TX_DATA);
			loop2_event(LOOP2_EV_FAILED);
		}
		break;
	case L2_B_REV:
		l2_quiet = usb1 ? 0 : l2_quiet + 1;
		if (l2_quiet >= MS2SYM(20)) {
			l2 = L2_B_LOOP;
			l2_off = 0;
			set_tx(TX_DATA);
			loop2_event(LOOP2_EV_LOOP);
		} else if (l2_n >= limit) {
			l2 = L2_IDLE;
			set_tx(TX_DATA);
			loop2_event(LOOP2_EV_UNLOOP);
		}
		break;
	default:
		break;
	}
}

/* a short drop of the line signal in data: the matched filter's power
   below this part of the line signal's (10 dB down), for this long at
   most (circuit 109 is OFF after V22_OFF_MS), and the hold after the
   signal is back (the matched filter and the equalizer's delay line
   are full of it again) */
#define V22_DROP_LEVEL   0.1f
#define V22_DROP_MAX_MS  60
#define V22_DROP_HOLD_MS 30

/* whether the receiver holds for a short drop of the line signal in
   data (a sample, after l2_fast): a lost packet over VoIP, which
   circuit 109 does not see.  The decisions on the silence are not data,
   and the decision directed loops (the carrier PLL and the normalized
   LMS, whose step grows as the input falls) that adapt on them lose the
   16 point solution: wrong data for seconds, with no retrain.  A drop
   longer than V22_DROP_MAX_MS is no packet: the signal is gone
   (circuit 109) or the line's level fell, which is the reference from
   then on (not for B in the loop: the drop is A's termination) */
bool V22Pump::drop_hold()
{
	const s32 max = ms2samples(V22_DROP_MAX_MS, srate);

	if (l2_fast >= V22_DROP_LEVEL * l2_ref) {
		drop_low = 0;
		if (drop_n > 0)
			drop_n--;
		return drop_n > 0;
	}
	if (drop_low < max) {
		drop_low++;
		drop_n = ms2samples(V22_DROP_HOLD_MS, srate);
		return true;
	}
	drop_n = 0;
	if (l2 != L2_B_LOOP)
		l2_ref = l2_fast;
	return false;
}

/* the matched filter's power p, a sample in data: B in the loop finds
   A's termination (7.1.2/V.22, 7.1.2/V.22 bis), the line signal 20 dB
   down for 17 ms (V.22: 17 +- 7) or 45 ms (V.22 bis: 40 to 65), then
   back for 110 ms (155 +- 50 at the most), and leaves the loop.  (The
   matched filter, not circuit 109's band pass: our own signal's echo
   is far below the line signal there) */
void V22Pump::loop2_level(f32 p)
{
	l2_fast += (p - l2_fast) * (1000.0f / (2 * srate));
	const bool drop = drop_hold();
	const bool low = l2_fast < 0.01f * l2_ref;
	rx_hold = (low && l2 == L2_B_LOOP) || drop;
	if (!low && !l2_off)
		l2_ref += (p - l2_ref) * (1000.0f / (100 * srate));
	if (l2 != L2_B_LOOP) {
		l2_low = l2_high = 0;
		return;
	}
	if (!l2_off) {
		l2_low = low ? l2_low + 1 : 0;
		if (l2_low >= ms2samples(rx_rate == 2400 ? 45 : 17, srate)) {
			DSP_DBG("%s: loop 2: no line signal\n", mode_name());
			l2_off = 1;
			l2_high = 0;
		}
		return;
	}
	l2_high = l2_fast > 0.1f * l2_ref ? l2_high + 1 : 0;
	if (l2_high >= ms2samples(V22_BACK_MS, srate)) {
		l2 = L2_IDLE;
		l2_off = 0;
		loop2_event(LOOP2_EV_UNLOOP);
	}
}

/* the equalizer back to a single centre tap */
void V22Pump::eq_reset()
{
	zero(eq);
	eq[V22_EQ_LEN / 2].re = 1;
}

/* the least mean of the steps' unit vectors for which freq_acquire()
   takes its offset, and the least difference from the loop's own (rad a
   symbol: 2.9 Hz) */
#define V22_FACQ_MIN 0.6f
#define V22_FACQ_STEP 0.03f
/* the loop's limit (rad a symbol: 9.5 Hz; the line may have 7 Hz) */
#define V22_DTHETA_MAX 0.1f

/* the carrier's frequency offset found without the loop, before the
   data: the 4 points' phase steps are multiples of 90 degrees, so 4
   times the raw step of a symbol (step, rad) is 4 times the offset's
   turn in a symbol, whatever the dibit.  Its mean over some 100 symbols
   gives the offset, with the unscrambled sequences too.  The loop
   alone pulls in 3.8 Hz at most (its phase error is limited), and its
   frequency term learns on scrambled signals only; with more offset it
   locked late or not at all (no 2400 bit/s with -5 Hz).  When the mean
   is sure (V22_FACQ_MIN) and the loop's frequency is V22_FACQ_STEP or
   more from it, the loop takes it. */
void V22Pump::freq_acquire(f32 step)
{
	if (state == V22_DATA || rx_rate != 1200 || !carrier.on()) {
		facq = cplx_make(0, 0);
		return;
	}
	facq.re += 0.01f * (cosf(4 * step) - facq.re);
	facq.im += 0.01f * (sinf(4 * step) - facq.im);
	if (cplx_pow(facq) < V22_FACQ_MIN * V22_FACQ_MIN)
		return;
	const f32 est = atan2f(facq.im, facq.re) / 4;
	if (fabsf(est) <= V22_DTHETA_MAX &&
	    fabsf(est - dtheta) >= V22_FACQ_STEP) {
		DSP_DBG("%s: carrier offset %.1f Hz taken (the loop had "
			"%.1f)\n", mode_name(),
			est * V22_BAUD / (2 * static_cast<f32>(M_PI)),
			dtheta * V22_BAUD / (2 * static_cast<f32>(M_PI)));
		dtheta = est;
	}
}

/* one symbol sample y (the T/2 delay line already has it): the raw
   phase step for the pattern detectors, equalizer, slicer, carrier PLL
   and LMS (only on scrambled signals), then the bits (rx_bits) */
void V22Pump::rx_symbol(cplx y)
{
	cplx out = { 0, 0 }, z, d, e, rot;
	s16 i, quad, q34, q34_16, dq_raw;
	f32 perr, step;

	/* unscrambled ones step exactly -90 degrees per symbol; this tells
	   them from a 2225 Hz answer tone (-105 degrees) */
	d = cplx_mulc(y, last_y);
	last_y = y;
	step = atan2f(d.im, d.re);
	rot_avg += 0.1f * (step - rot_avg);
	freq_acquire(step);
	dq_raw = static_cast<s16>(
			 lrintf(step / (static_cast<f32>(M_PI) / 2))) &
		 3;

	/* equalizer (the delay line was fed with both half symbols) */
	for (i = 0; i < V22_EQ_LEN; i++)
		out = cplx_add(out, cplx_mul(eq[i], eq_buf[i]));
	rot = cplx_make(cosf(theta), -sinf(theta));
	z = cplx_mul(out, rot);

	quad = slice(z, &d, &q34);
	/* the decision error against the point's power, for the SNR */
	{
		const f32 pd = cplx_pow(d);
		if (pd > 1e-6f)
			dec_mse += 0.005f *
				(cplx_pow(cplx_sub(d, z)) / pd - dec_mse);
	}
	/* 16 point decision for the 2400 bit/s detector */
	if (rx_rate == 2400)
		q34_16 = q34;
	else {
		cplx r = rot90(z, -quad);
		q34_16 = (r.im > 2) << 1 | (r.re > 2);
	}

	if (adapt) {
		f32 norm = 1e-3f, mu;
		cplx pt = d;
		/* carrier PLL; while the remote changes from 4 to 16 points
		   track the phase on the 16 point grid, which holds both.
		   Not before that: the 4 points also fit the grid 37
		   degrees off (3 - j is 1 + 3j of the next quadrant), and
		   a PLL that locked there worked against the equalizer,
		   which trains on the 4 points: the 16 points then had too
		   much error, and the scrambled ones at 2400 bit/s were
		   not found (no connection with an HSF caller after V.8;
		   a Courier's ODP got no answer, so no HST) */
		if (eq_freeze)
			pt = rot90(v22_points[q34_16], quad);
		perr = (z.im * pt.re - z.re * pt.im) / cplx_pow(pt);
		if (perr > 0.5f)
			perr = 0.5f;
		else if (perr < -0.5f)
			perr = -0.5f;
		/* the frequency term only learns on scrambled signals, noise
		   or tones before the handshake would only mislead it */
		if (eq_train && run_periodic < 6)
			dtheta += 0.0005f * perr;
		/* a real channel has 7 Hz at most */
		if (dtheta > V22_DTHETA_MAX)
			dtheta = V22_DTHETA_MAX;
		else if (dtheta < -V22_DTHETA_MAX)
			dtheta = -V22_DTHETA_MAX;
		theta += 0.08f * perr;
		/* normalized LMS with the error rotated back to the eq output;
		   the unscrambled sequences are nearly pure tones and would
		   make the equalizer blow up out of band, so only train on
		   scrambled signals */
		for (i = 0; i < V22_EQ_LEN; i++)
			norm += cplx_pow(eq_buf[i]);
		mu = eq_mu / norm;
		if (run_periodic >= 6 || !eq_train || eq_freeze)
			mu = 0;
		e = cplx_sub(d, z);
		e = cplx_mulc(e, rot);
		for (i = 0; i < V22_EQ_LEN; i++) {
			cplx g = cplx_mulc(e, eq_buf[i]);
			eq[i].re += mu * g.re;
			eq[i].im += mu * g.im;
		}
	}
	theta += dtheta;
	theta = remainderf(theta, 2 * static_cast<f32>(M_PI));

	DSP_TRACE("%s: %" PRId32 " sym %6.2f %6.2f q %d dq %d th %5.2f c %d\n",
		 caller ? "C" : "A", total, z.re, z.im, quad,
		 (quad - rx_quad) & 3, theta, carrier.on());
	i = (quad - rx_quad) & 3;
	if (i == dq2)
		run_periodic++;
	else {
		/* a tone like sequence ended: anything the equalizer learned
		   on it is unreliable out of band, start over from a clean
		   centre tap */
		if (run_periodic >= 20 && rx_rate == 1200)
			eq_reset();
		run_periodic = 0;
	}
	dq2 = dq1;
	dq1 = i;
	rx_bits(i, q34_16, dq_raw);
	rx_quad = quad;
}

/* the receiver from scratch for a new carrier: equalizer, its delay
   line, carrier phase and frequency, timing integrator, AGC */
void V22Pump::rx_reset()
{
	eq_reset();
	zero(eq_buf);
	theta = dtheta = 0;
	facq = cplx_make(0, 0);
	t_adj = 0;
	agc_pwr = 0;
}

/* one line sample: carrier detector, down conversion, matched filter,
   AGC, cubic interpolation at the T/2 instants with the Gardner timing
   loop, and rx_symbol() at every symbol */
void V22Pump::rx_sample(f32 x)
{
	cplx b, y;
	f32 g, mu;

	/* carrier detector on the band passed input */
	x = rx_bp.run(x);
	switch (carrier.run(x, V22_OFF_MS(rx_rate), state == V22_DATA,
			    V22_BACK_MS)) {
	case 1:
		rx_reset();
		DSP_DBG("%s: carrier on at %" PRId32 "\n", mode_name(), total);
		break;
	case -1:
		DSP_DBG("%s: carrier off at %" PRId32 "\n", mode_name(), total);
		break;
	}
	carrier_tick(carrier.on());

	/* down conversion and matched filter */
	b = cplx_scale(rx_lo.next_cplx(), x);
	/* (each sample at mf_pos and at mf_pos + mf_len: the newest
	   mf_len samples, oldest first, are then x[0], x[1] ... with no
	   wrap.  Four partial sums, see dsp_kernels.h) */
	mf_re[mf_pos] = mf_re[mf_pos + mf_len] = b.re;
	mf_im[mf_pos] = mf_im[mf_pos + mf_len] = b.im;
	{
		const f32 *xr = &mf_re[mf_pos + 1], *xi = &mf_im[mf_pos + 1];
		f32 s[2];
		DSPK(dot_split)(mf.data(), xr, xi, mf_stride, s);
		y = cplx_make(s[0], s[1]);
	}
	if (++mf_pos >= mf_len)
		mf_pos = 0;
	if (state == V22_DATA)
		loop2_level(cplx_pow(y));

	/* AGC to the constellation power (held while the line signal is
	   gone in data: loop2_level()) */
	if (!rx_hold)
		agc_pwr += agc_alpha * (cplx_pow(y) - agc_pwr);
	g = agc_pwr > 1e-3f ?
		sqrtf(V22_SYM_POWER * (1 - V22_ALPHA / 4) / agc_pwr) : 0;
	y = cplx_scale(y, g);

	std::copy(hist + 1, hist + 4, hist);
	hist[3] = y;

	/* T/2 samples at t_next (in samples behind hist[2]) */
	t_next -= 1;
	while (t_next <= 0) {
		/* cubic Lagrange interpolation between hist[1] and hist[2] */
		f32 m = 1 + t_next;
		f32 c0 = -m * (m - 1) * (m - 2) / 6;
		f32 c1 = (m + 1) * (m - 1) * (m - 2) / 2;
		f32 c2 = -(m + 1) * m * (m - 2) / 2;
		f32 c3 = (m + 1) * m * (m - 1) / 6;
		cplx s;
		s.re = c0 * hist[0].re + c1 * hist[1].re +
			c2 * hist[2].re + c3 * hist[3].re;
		s.im = c0 * hist[0].im + c1 * hist[1].im +
			c2 * hist[2].im + c3 * hist[3].im;

		std::copy_backward(eq_buf, eq_buf + V22_EQ_LEN - 1,
				   eq_buf + V22_EQ_LEN);
		eq_buf[0] = s;
		t_next += sps / 2;

		if (half) {
			/* Gardner timing error detector */
			f32 e = (mid.re * (prev_sym.re - s.re) +
				   mid.im * (prev_sym.im - s.im)) /
				V22_SYM_POWER;
			if (e > 1) e = 1; else if (e < -1) e = -1;
			if (carrier.on() && !rx_hold) {
				t_adj += 0.001f * sps * e;
				/* +-1000 ppm at most */
				if (t_adj > 0.001f * sps)
					t_adj = 0.001f * sps;
				else if (t_adj < -0.001f * sps)
					t_adj = -0.001f * sps;
				t_next += 0.03f * sps * e + t_adj;
			}
			prev_sym = s;
			rx_symbol(s);
		} else
			mid = s;
		half ^= 1;
	}

	/* adaptation only with a carrier; the equalizer is frozen while
	   the slicer may not match what the remote sends (1200 -> 2400) */
	mu = state == V22_DATA ? 0.01f : 0.05f;
	adapt = carrier.on() && carrier_run > ms2samples(20, srate) &&
		!rx_hold;
	eq_freeze = remote_bis && rx_rate == 1200 &&
		total - s1_seen > ms2samples(350, srate);
	eq_mu = mu;
}

/* the receiver's slicer and bit path to rate (1200 or 2400) */
void V22Pump::set_rx_rate(s32 rate)
{
	DSP_DBG("%s: rx rate %" PRId32 "\n", mode_name(), rate);
	rx_rate = rate;
}

/* transmit mode; the rate follows it (data keeps the rate trained) */
void V22Pump::set_tx(enum v22_tx mode)
{
	tx_mode = mode;
	/* (loop 2's signals at the data rate) */
	if (mode >= TX_L2_USB1)
		return;
	if (mode == TX_SB1_2400 || (mode == TX_DATA && tx_rate == 2400))
		tx_rate = 2400;
	else if (mode != TX_DATA)
		tx_rate = 1200;
}

/* the remote's scrambled ones at 1200 bit/s, or its HDLC flags, for sym
   symbols in a row */
bool V22Pump::remote_sb1(s32 sym) const
{
	/* (unscrambled ones descramble as ones too: they are not, their
	   phase steps alike) */
	return (run_sb1_12 >= sym || run_flags12 * 4 >= sym) &&
		run_usb1 < sym;
}

/* to data: rates to the core, DPSTAT_CONNECT */
s16 V22Pump::connect()
{
	set_state(V22_DATA);
	set_tx(TX_DATA);
	/* V.22 and V.22 bis signal remote loop 2 themselves (not Bell
	   212A) */
	if (rt && dp.id != DP_B212) {
		rt->loop2_own = 1;
		rt->loop2_cmd = rt->loop2_event = 0;
	}
	return connect_at(tx_rate, rx_rate);
}

/* the handshake, run once per sample after the receiver: the answerer's
   and the caller's start-up sequences (6.3.1/V.22 and V.22bis), the
   Bell 212A variants and the automode fallbacks.  Returns DPSTAT_OK,
   DPSTAT_CONNECT or DPSTAT_CHANGEDP. */
s16 V22Pump::handshake()
{
	s32 ms = static_cast<s32>(s64{count} * 1000 / srate);

	switch (state) {
	/* answering modem */
	case A_SILENCE:
		if (ms >= ANS_SILENCE_MS) {
			set_state(A_ANSTONE);
			set_tx(TX_ANSTONE);
		}
		break;
	case A_ANSTONE:
		/* a Bell 212A caller answers the tone with scrambled ones
		   right away and expects the same back (fast connect: a
		   V.22 caller too, flags or ones, after 50 ms of them) */
		if (fast && !bis && remote_sb1(MS2SYM(FAST_SB1_MS))) {
			set_state(A_V22_SB1);
			set_tx(sb1_mode());
		} else if (run_sb1_12 >= MS2SYM(100)) {
			set_state(A_V22_SB1);
			set_tx(TX_SB1_1200);
		} else if (ms >= ans_ms) {
			set_state(A_GAP);
			set_tx(TX_SILENCE);
		}
		break;
	case A_GAP:
		if (fast && !bis && remote_sb1(MS2SYM(FAST_SB1_MS))) {
			set_state(A_V22_SB1);
			set_tx(sb1_mode());
		} else if (ms >= ANS_GAP_MS) {
			set_state(A_USB1);
			set_tx(TX_USB1);
		}
		break;
	case A_USB1:
		if (bis && run_s1 >= MS2SYM(40)) {
			DSP_DBG("%s: S1 received\n", mode_name());
			remote_bis = 1;
			s1_seen = total;
			set_state(A_S1_END);
		} else if (remote_sb1(MS2SYM(fast && !bis ? FAST_SB1_MS :
					      270))) {
			set_state(A_V22_SB1);
			set_tx(fast ? sb1_mode() : TX_SB1_1200);
		} else if (automode && bell.found()) {
			DSP_DBG("%s: Bell 103 caller, falling back to it\n",
				mode_name());
			return hand_over(DP_B103, 1);
		} else if (automode && ms >= 3000) {
			/* no V.22 caller: a V.21 one waits for our mark
			   (V.32bis Annex A) */
			DSP_DBG("%s: no answer, falling back to V.21\n",
				mode_name());
			return hand_over(DP_V21, 1);
		}
		break;
	case A_S1_END:
		/* 6.3.1.1.2 b)/V.22 bis: at the end of the caller's S1
		   (circuit 112 ON), our S1; 600 ms from then, 2400 bit/s.
		   The fast connect (not in V.22 bis) keeps its own times. */
		if (fast || run_s1 == 0 || ms >= 200) {
			s1_seen = total;
			set_state(A_S1);
			set_tx(TX_S1);
		}
		break;
	case A_S1:
		if (ms >= 100) {
			set_state(A_SB1_1200);
			set_tx(TX_SB1_1200);
		}
		break;
	case A_SB1_1200:
		if (ms >= (fast ? FAST_BIS_SB1_MS : 500)) {
			set_state(A_SB1_2400);
			set_tx(TX_SB1_2400);
		}
		break;
	case A_SB1_2400:
		if (ms >= 200)
			set_state(V22_WAIT_RX);
		break;
	case A_V22_SB1:
		if (ms >= (fast ? FAST_DATA_MS : 765))
			return connect();
		break;

	/* calling modem */
	case C_WAIT_USB1:
		if (run_usb1 >= MS2SYM(fast ? FAST_USB1_MS : 155) &&
		    fabsf(rot_avg + static_cast<f32>(M_PI) / 2) < 0.1f) {
			DSP_DBG("%s: unscrambled ones received\n", mode_name());
			set_state(C_GAP);
		} else if (run_sb1_12 >= MS2SYM(270)) {
			/* answerer skipped the unscrambled ones (Bell 212A) */
			sb1_seen = 1;
			sb1_at = total;
			set_state(C_V22_SB1);
			set_tx(TX_SB1_1200);
		}
		break;
	case C_GAP:
		if (fast || ms >= 456) {
			if (bis) {
				set_state(C_S1);
				set_tx(TX_S1);
			} else {
				set_state(C_V22_SB1);
				set_tx(TX_SB1_1200);
			}
		}
		break;
	case C_S1:
		if (ms >= 100) {
			set_state(C_SB1_1200);
			set_tx(TX_SB1_1200);
		}
		break;
	case C_SB1_1200:
		if (!remote_bis && run_s1 >= MS2SYM(40)) {
			DSP_DBG("%s: S1 received\n", mode_name());
			remote_bis = 1;
			s1_seen = total;
		}
		/* 6.3.1.1.1 c), d)/V.22 bis: 600 ms from the end of the
		   answerer's S1; a run of 10 ms cannot come from scrambled
		   data, so the last symbol of such a run marks the end */
		if (!fast && remote_bis && run_s1 >= MS2SYM(10))
			s1_seen = total;
		if (remote_bis) {
			if (total - s1_seen >=
			    ms2samples(fast ? FAST_BIS_SB1_MS + 100 : 600,
				       srate)) {
				set_state(C_SB1_2400);
				set_tx(TX_SB1_2400);
			}
		} else if (run_sb1_12 >= MS2SYM(270)) {
			/* V.22 answerer: stay at 1200 bit/s (fast connect too:
			   the answerer's unscrambled ones, which turn into its
			   S1, descramble as ones as well) */
			sb1_seen = 1;
			sb1_at = total;
			set_state(C_V22_SB1);
		}
		break;
	case C_SB1_2400:
		if (ms >= 200)
			set_state(V22_WAIT_RX);
		break;
	case C_V22_SB1:
		/* 6.3.1.2/V.22: data 765 ms after 270 ms of the answerer's
		   scrambled ones (an answerer that waits for ours to time its
		   own drops the call when data come sooner) */
		if (!sb1_seen &&
		    remote_sb1(MS2SYM(fast ? FAST_SB1_MS : 270))) {
			sb1_seen = 1;
			sb1_at = total;
		}
		if (sb1_seen && total - sb1_at >=
		    ms2samples(fast ? FAST_DATA_MS : 765, srate))
			return connect();
		/* a Bell 103 answerer only keeps its 2225 Hz mark */
		if (dp.id == DP_B212 && !sb1_seen && ms >= 1500) {
			DSP_DBG("%s: no 212A answer, falling back to Bell 103\n",
				mode_name());
			/* the answerer's mark is there already */
			return hand_over(DP_B103, 1);
		}
		break;

	case V22_WAIT_RX:
		/* the switch itself needed 40 ms of scrambled ones at 2400 */
		if (rx_rate == 2400)
			return connect();
		break;
	case V22_DATA:
		loop2_cmd();
		/* A: the 77 ms without line signal over */
		if (l2 == L2_A_GAP && ++l2_n >= ms2samples(77, srate)) {
			l2 = L2_IDLE;
			set_tx(TX_DATA);
			loop2_event(LOOP2_EV_ENDED);
		}
		/* the call's statistics: the carriers (the caller's 1200
		   Hz, the answerer's 2400), the receiver's carrier offset
		   (not its timing loop's, which wanders by some hundred
		   ppm on a perfect line) */
		if (count % ms2samples(100, srate) == 0) {
			stat_line(V22_BAUD, caller ? 1200 : 2400, V22_BAUD,
				  caller ? 2400 : 1200);
			stat_freq_offset(dtheta, V22_BAUD);
			stat_snr(-10 * log10f(dec_mse + 1e-6f));
		}
		break;
	}

	/* scrambled ones seen: safe to train the equalizer and PLL */
	if (run_sb1_12 >= 10 || run_sb1_24 >= 10 || run_flags12 >= 3)
		eq_train = 1;

	/* switch the receiver to 16 points once scrambled ones at 2400
	   bit/s are seen */
	if (remote_bis && rx_rate == 1200 && run_sb1_24 >= MS2SYM(40))
		set_rx_rate(2400);
	return DPSTAT_OK;
}

/* a sample x in, *y out: receiver, Bell 103 detector (automode),
   handshake and transmitter.  The handshake's status (the time limit,
   S7, and the loss of carrier in data, S10, are pump_loop()'s) */
s16 V22Pump::sample(f32 x, f32 *y)
{
	s16 r;

	rx_sample(x);
	if (automode)
		bell.run(x);
	r = handshake();
	if (r == DPSTAT_CHANGEDP)
		return r;       /* the rest of the block silent */
	*y = tx_sample();
	return r;
}

/* V.22 / Bell 212A (id DP_V22, DP_B212) or V.22bis, calling or
   answering: pulse and matched filter tables, timeouts from S7 and S10,
   and the first state (an automode answerer whose answer tone is sent
   starts at the gap; a Bell 212A caller after a 2225 Hz tone at once
   with scrambled ones); 0 */
s16 V22Pump::start(struct modem *m, enum DP_ID id, s16 caller_,
		   s32 srate_, s32 max_frag)
{
	s16 i;
	f32 sum;

	pump_setup(m, srate_, caller_);
	bis = !(id == DP_V22 || id == DP_B212);
	sps = static_cast<f32>(srate_) / V22_BAUD;
	i = static_cast<s16>(modem_get_sreg(m, SREG_FAST_CONNECT));
	fast = i & 1;
	flags_hs = fast && (i & 2);
	i = static_cast<s16>(modem_get_sreg(m, SREG_FAST_ANS_TONE));
	ans_ms = !fast ? ANS_TONE_MS : i > 0 ? 10 * i : FAST_ANS_MS;

	/* a pass band rms of DSP_TX_AMPLITUDE / sqrt(2) */
	tx.init(srate_, caller_ ? 1200 : 2400, V22_BAUD, V22_ALPHA, V22_SPAN,
		sqrtf(V22_SYM_POWER), DSP_TX_AMPLITUDE);
	ans.set_freq(id == DP_B212 ? 2225 : 2100, srate_);
	tx_rate = 1200;

	rx_bp.bandpass(caller_ ? 2400 : 1200, 1.0f, srate_);
	rx_lo.set_freq(caller_ ? -2400 : -1200, srate_);
	mf_len = static_cast<s16>(2 * V22_SPAN * sps) | 1;
	mf_stride = static_cast<s16>((mf_len + 3) & ~3);
	mf.assign(mf_stride, 0);
	/* twice (rx_sample()), and the samples under the zero taps */
	mf_re.assign(2 * mf_len + 3, 0);
	mf_im.assign(2 * mf_len + 3, 0);
	for (i = 0, sum = 0; i < mf_len; i++) {
		f32 h = rrc_pulse((i - mf_len / 2) / sps, V22_ALPHA);
		sum += h * h;
	}
	/* tap i applies to the sample i samples old */
	for (i = 0; i < mf_len; i++)
		mf[mf_len - 1 - i] = rrc_pulse((i - mf_len / 2) / sps,
					       V22_ALPHA) / sqrtf(sum);
	carrier.init(V22_ON_AMP, V22_OFF_AMP, srate_);
	agc_alpha = 1.0f / (0.05f * srate_);
	t_next = sps / 2;
	rx_rate = 1200;
	rx_reset();

	tx_mode = TX_SILENCE;
	if (!caller_ && rt && rt->ans_sent) {
		/* automode fallback from V.32bis: the answer tone was sent
		   (after V.8, agreed: no automode) */
		rt->ans_sent = 0;
		automode = !rt->after_v8;
		rt->after_v8 = 0;
		bell.init(srate_);
		state = A_GAP;
	} else if (!caller_)
		state = A_SILENCE;
	else if ((id == DP_B212 &&
		  !(rt && rt->answer_tone == ANSTONE_2100)) || (fast && !bis)) {
		/* Bell 212A: answer the 2225 Hz tone with scrambled ones (an
		   ITU answer tone: the V.22 handshake, the same modulation);
		   fast connect's V.22 the answer tone too, at once */
		state = C_WAIT_USB1;
		set_state(C_V22_SB1);
		set_tx(fast ? sb1_mode() : TX_SB1_1200);
	} else
		state = C_WAIT_USB1;
	DSP_DBG("%s: create %s (dp %d), srate %" PRId32 "%s\n", mode_name(),
		caller_ ? "caller" : "answerer", id, srate_,
		!fast ? "" : flags_hs ? ", fast connect with flags" :
		", fast connect");
	return 0;
}

static const enum DP_ID v22_ids[] = {
	DP_V22, DP_V22BIS, DP_B212,
};

/* registers the pump as DP_V22, DP_V22BIS and DP_B212; 0 */
s16 dp_v22_init(void)
{
	u16 i;
	for (i = 0; i < std::size(v22_ids); i++)
		modem_dp_register(v22_ids[i], &PumpOps<V22Pump>::ops);
	return 0;
}

/* deregisters them */
void dp_v22_exit(void)
{
	u16 i;
	for (i = 0; i < std::size(v22_ids); i++)
		modem_dp_deregister(v22_ids[i], &PumpOps<V22Pump>::ops);
}

} // namespace dsp
