/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dsp.h - internal definitions of the open data pump library
 *
 *    This is a from-scratch C replacement for the interface exported by
 *    the binary-only dsplibs.o.  It provides the same entry points
 *    (prop_dp_init, dcr_*, dp_runtime_*, RD_*, CID_*, VOICE_*, FAX_*)
 *    and implements the low-speed data pumps: call progress, V.21,
 *    V.23, Bell 103, V.22, Bell 212A and V.22bis.
 *
 */

#ifndef __DSP_H__
#define __DSP_H__

/* the interface to the modem core: the data pumps register and exchange
   bits through modem_dp.h, read and set parameters through modem_param.h,
   and dsplibs.h is the rest of the library's interface (both ways) */
#include <algorithm>
#include <cmath>
#include <cstring>

#include "dm_types.h"
#include "reinit.h"
#include "dsp_kernels.h"

#include <modem_dp.h>
#include <modem_param.h>
#include <dsplibs.h>

namespace dsp {

/* debug output (dsplibs_debug_printf), routed through modem_debug.cpp like
   the original library; the format, a literal, comes first.  The
   arguments are evaluated only at a debug level above 1 (DSP_TRACE:
   above 4): put no increment or other call that changes state in them */
#define DSP_DBG(...) do { if (dsplibs_debug_level > 1) \
	dsplibs_debug_printf("dsp: " __VA_ARGS__); } while (0)
/* per symbol traces, only for development */
#define DSP_TRACE(...) do { if (dsplibs_debug_level > 4) \
	dsplibs_debug_printf("dsp: " __VA_ARGS__); } while (0)

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* nominal transmit amplitude for 16 bit linear samples (about -12 dBFS) */
#define DSP_TX_AMPLITUDE 8000.0f

/*
 *    shared runtime object (dp_runtime_create)
 *
 *    It survives the switch from the call progress pump to the
 *    modulation pump, so the call progress pump can tell the data pump
 *    which answer tone it already heard.
 */
#define ANSTONE_NONE  0
#define ANSTONE_2100  1   /* ITU V.25 ANS / V.8 ANSam */
#define ANSTONE_2225  2   /* Bell answer tone */
#define ANSTONE_V8BIS 3   /* V.8bis's MRe or CRe (a K56flex digital modem) */
#define ANSTONE_PEP   4   /* PEP's timing tones, 1437.5 + 1687.5 Hz (Telebit) */

struct dp_runtime {
	struct modem *modem;
	s16 answer_tone;
	s32 answer_tone_end;       /* sample counter when the tone was seen */
	s16 ans_sent;           /* the answer tone is already sent: an
				   automode fallback skips it */
	s16 v32_automode;       /* V.32bis started by the V.8/V.34 pump:
				   keep the V.22bis fallback */
	s16 after_v8;           /* the modulation was agreed in V.8: the
				   caller starts at once after CJ */
	s16 v8_for;             /* a forced V.21 caller heard 2100 Hz: V.8
				   (if it is ANSam) for V.21 alone, then
				   back to it */
	s16 v8_tried;
	s16 law;                /* the G.711 network: 1 mu-law, 2 A-law, 0
				   unknown (then $DSP_G711); 4 a line of
				   16-bit linear samples (L16) */
	s16 pcm;                /* V.91: the received codes as they are
				   (no DC removal) */
	s16 pcm_tx;             /* the pump sends exact PCM codes (the
				   digital modem's V.90 and V.92, V.91,
				   x2, a clear channel): no gain on them
				   (dp_runtime_pcm_tx()) */
	s16 analog;             /* an analogue line (dp_runtime_set_analog) */
	s16 framed;             /* the link frames its bits
				   (dp_runtime_set_framed) */
	s32 v110;               /* a clear channel's V.110 user rate
				   (+CBST), 0 for none (the answerer then
				   finds one the caller sends) */
	s32 v110_rate;          /* the clear pump's: the V.110 user rate
				   the call runs at, 0 for none */
	s16 vcvm_peer;          /* V.8 agreed on V.cvm: the peer's ... */
	unsigned char vcvm_info[2];     /* ... information field (Annex A) */
	s16 v8bis_sig;          /* V.8 bis: the initiating signal call
				   progress heard (v8bis::Sig), for
				   DP_V8BIS */
	/* remote loop 2 of V.22 and V.22 bis (7.1), signalled by the
	   pump (dp_runtime_loop2()): the core's command (LOOP2_START,
	   LOOP2_END), the far end may have it here, the pump's last
	   event (LOOP2_EV_*), and the pump does it (in data) */
	s16 loop2_cmd;
	s16 loop2_grant;
	s16 loop2_event;
	s16 loop2_own;
};

/* dp_runtime's loop2_cmd and loop2_event */
enum {
	LOOP2_START = 1, LOOP2_END = 2,
	LOOP2_EV_UP = 1,        /* A: the far end loops */
	LOOP2_EV_FAILED = 2,    /* A: no answer */
	LOOP2_EV_ENDED = 3,     /* A: the termination sent */
	LOOP2_EV_LOOP = 4,      /* B: loop 2 here */
	LOOP2_EV_UNLOOP = 5,    /* B: the loop is over */
	LOOP2_EV_ASKED = 6,     /* B: the far end asks for it */
};

/*
 *    small DSP helpers (dsp_util.cpp)
 */

typedef struct {
	f32 re, im;
} cplx;

/* the complex number re + j im */
static inline cplx cplx_make(f32 re, f32 im) { cplx c = { re, im }; return c; }
/* a + b */
static inline cplx cplx_add(cplx a, cplx b) { return cplx_make(a.re + b.re, a.im + b.im); }
/* a - b */
static inline cplx cplx_sub(cplx a, cplx b) { return cplx_make(a.re - b.re, a.im - b.im); }
/* a * b */
static inline cplx cplx_mul(cplx a, cplx b)
{
	return cplx_make(a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re);
}
/* a times the conjugate of b */
static inline cplx cplx_mulc(cplx a, cplx b) /* a * conj(b) */
{
	return cplx_make(a.re * b.re + a.im * b.im, a.im * b.re - a.re * b.im);
}
/* a times the real s */
static inline cplx cplx_scale(cplx a, f32 s) { return cplx_make(a.re * s, a.im * s); }
/* the power |a|^2 */
static inline f32 cplx_pow(cplx a) { return a.re * a.re + a.im * a.im; }

/*
 *    The building blocks below are classes with plain data: an object of
 *    one is ready to use zeroed (as part of a pump allocated with calloc)
 *    and is set up by its init method.
 */

/* sine oscillator with phase continuity across frequency changes */
struct Osc {
	f64 phase;   /* cycles, 0..1 */
	f64 inc;     /* cycles per sample */

	/* freq in Hz (negative: the other way round), srate in samples/s;
	   the phase goes on from where it is */
	void  set_freq(f32 freq, s32 srate);
	f32 next();           /* sin(), then advance */
	cplx  next_cplx();      /* exp(j phase), then advance */
};

/* second order IIR section */
struct Biquad {
	f32 b0, b1, b2, a1, a2;
	f32 z1, z2;

	/* design for a centre or corner freq (Hz) and q at srate, and
	   clear the state */
	void bandpass(f32 freq, f32 q, s32 srate);
	void lowpass(f32 freq, f32 q, s32 srate);
	void highpass(f32 freq, f32 q, s32 srate);
	/* one sample through the section (transposed direct form II) */
	f32 run(f32 x)
	{
		f32 y = b0 * x + z1;
		z1 = b1 * x - a1 * y + z2;
		z2 = b2 * x - a2 * y;
		return y;
	}
private:
	/* coefficients normalized by a0, state cleared */
	void set(f64 b0, f64 b1, f64 b2, f64 a0, f64 a1,
		 f64 a2);
};

/* a forced V.21 caller's first block: after a 2100 Hz answer tone, once
   a call, to the V.8 pump (dsp_glue.cpp) */
s16 dp_v8_first(struct modem *m, enum DP_ID id);

/* block Goertzel tone power estimator */
struct Goertzel {
	f32 coef;
	f32 s1, s2;
	s16 n, len;
	f32 power;    /* last complete block: mean square of the tone */

	/* tone freq (Hz), block of len samples at srate */
	void init(f32 freq, s16 len, s32 srate);
	s16  run(f32 x);      /* 1 when a block is complete */
};

/* returns the coefficient of a Goertzel filter: 2 cos(2 pi freq /
   srate) */
f32 goertzel_coef(f32 freq, s32 srate);

/* returns the mean square of the tone at the end of a block of len
   samples, from the filter's coefficient and its two states (a sine of
   amplitude A gives A^2 / 2) */
static inline f32 goertzel_power(f32 coef, f32 s1, f32 s2, s16 len)
{
	return (s1 * s1 + s2 * s2 - coef * s1 * s2) * 2 /
		(static_cast<f32>(len) * len);
}

/* N Goertzel filters on the same samples, with the same block length.
   The bank keeps each value of the filters in an array (one element for
   each filter), thus one vec4 operation (dsp_kernels.h) steps four
   filters.
   Each filter gives the same values bit for bit as a Goertzel of its
   own. */
template <int N>
struct GoertzelBank {
	enum { LANES = (N + 3) / 4 * 4 };
	f32 coef[LANES];
	f32 s1[LANES], s2[LANES];
	f32 power[LANES];    /* last complete block of each filter */
	s16 n, len;

	/* the tones freq[0] to freq[N - 1] (Hz), blocks of len samples at
	   srate, nothing heard */
	void init(const f32 *freq, s16 len_, s32 srate)
	{
		*this = GoertzelBank();
		for (int k = 0; k < N; k++)
			coef[k] = goertzel_coef(freq[k], srate);
		len = len_;
	}

	/* one sample into each filter; returns 1 when a block is complete
	   (power has the block's values), else 0 */
	s16 run(f32 x)
	{
		DSPK(goertzel)(coef, s1, s2, LANES, x);
		if (++n < len)
			return 0;
		for (int k = 0; k < N; k++)
			power[k] = goertzel_power(coef[k], s1[k], s2[k], len);
		for (int k = 0; k < LANES; k++)
			s1[k] = s2[k] = 0;
		n = 0;
		return 1;
	}
};

/* single pole power tracker */
struct PowerMeter {
	f32 alpha;
	f32 power;

	/* time constant in seconds at srate; power back to 0 */
	void init(f32 time_const_sec, s32 srate);
	/* one sample in, the running mean of x^2 out */
	f32 run(f32 x)
	{
		power += alpha * (x * x - power);
		return power;
	}
};

/* V.22 / V.22bis scrambler (1 + x^-14 + x^-17) */
struct V22Scrambler {
	u32 reg;
	s16 ones;

	/* one bit (0/1) in, the line bit out */
	s16 scramble(s16 bit);
	/* one line bit in, the data bit out */
	s16 descramble(s16 bit);
};

/* root raised cosine impulse response, t in symbol periods */
f32 rrc_pulse(f32 t, f32 alpha);

/* rational sample rate converter L/M (polyphase FIR, 70 dB stop band,
   cut off at 3870 Hz: 0.484 of 8000 Hz) */
#define RESAMPLER_MAX_TAPS 160
struct Resampler {
	s16 L, M, taps, t;
	const f32 *h;         /* L * taps, phase major */
	f32 hist[2 * RESAMPLER_MAX_TAPS];
	s16 pos;
	s16 zeros;              /* inputs in a row that were 0 (to taps) */

	/* 8000 <-> 9600 Hz: (L, M) = (6, 5) or (5, 6); 9600 <-> 16000 Hz:
	   (5, 3) or (3, 5) */
	s16 init(s16 L, s16 M);
	/* one input sample in; returns the number of outputs (0 to 2) */
	s16 run(f32 x, f32 out[2]);
};

/* sin, cos and atan2 of floats, calculated in double and rounded once:
   the same on every C library (their float functions can differ in the
   last bit, and an adaptive receiver then goes another way).  For the
   receivers' carrier and clock loops. */
static inline f32 dsp_sinf(f32 x)
{
	return static_cast<f32>(sin(static_cast<f64>(x)));
}
/* (see dsp_sinf()) */
static inline f32 dsp_cosf(f32 x)
{
	return static_cast<f32>(cos(static_cast<f64>(x)));
}
/* atan2(y, x) in double from a table and a short series, without the C
   library: the same on every platform (see dsp_util.cpp) */
f64 dsp_atan2(f64 y, f64 x);
/* (see dsp_sinf()) */
static inline f32 dsp_atan2f(f32 y, f32 x)
{
	return static_cast<f32>(dsp_atan2(static_cast<f64>(y),
					    static_cast<f64>(x)));
}

/* dB helper: power of a sine of amplitude 'a' */
static inline f32 tone_power(f32 a) { return a * a / 2; }

/* timing helpers: ms milliseconds as a number of samples at srate */
static inline s32 ms2samples(s32 ms, s32 srate)
{
	return static_cast<s32>(s64{ms} * srate / 1000);
}

/*
 *    FSK modulator / demodulator (dp_fsk.cpp), also used for caller ID
 */
struct FskMod {
	Osc osc;
	f32 mark, space;
	f32 amp;
	s32 srate;

	/* mark and space in Hz, amp the peak sample value */
	void  init(f32 mark, f32 space, f32 amp, s32 srate);
	/* the next sample of the tone for bit (1 mark, 0 space) */
	f32 next(s16 bit);
};

struct FskDemod {
	s32 srate;
	f32 sign;             /* +1 if mark is above space */
	f32 half_shift;
	Biquad pre;             /* channel band pass */
	Osc lo;                 /* down converter */
	Biquad lp_re[2], lp_im[2];
	cplx prev;
	PowerMeter pwr;         /* base band power */
	PowerMeter fast;        /* the same, one bit (4 ms at most): the
				   carrier's end */
	s32 low_n, low_max;     /* samples of fast under off_level; the
				   samples for OFF (5.4 bits, 20 ms at most) */
	s32 on_n, on_min;       /* samples of fast over on_level; 0, or
				   the samples for ON from fast alone (12
				   ms at 600 baud and more) */
	f32 dev_avg;          /* average |frequency deviation| */
	f32 dev_alpha;
	f32 on_level, off_level;
	s16 carrier;
	/* bit clock recovery */
	f32 bit_phase, bit_inc, bit_gain;
	s16 last_dec;

	/* mark and space in Hz, baud in bit/s */
	void init(f32 mark, f32 space, f32 baud, s32 srate);
	/* returns the recovered bit (0/1) at the bit center, or -1 */
	s16  run(f32 x);
};

/* an FSK transmitter on its own bit clock: at each bit boundary the
   next bit from a source, next() (0 or 1; < 0 when it has no more,
   which ends the signal) */
struct FskBitTx {
	FskMod mod;
	f32 phase, inc;       /* the bit clock: a bit due at 1 */
	s16 bit;                /* the one going out */
	s16 ended;              /* the source had no more */

	/* mark and space (Hz), peak amplitude amp, baud bit/s at srate;
	   the clock from phase_ (1: the first bit at once), a mark until
	   then */
	void init(f32 mark, f32 space, f32 amp, f32 baud, s32 srate,
		  f32 phase_ = 0)
	{
		mod.init(mark, space, amp, srate);
		phase = phase_;
		inc = baud / srate;
		bit = 1;
		ended = 0;
	}
	/* the next sample begins a bit */
	bool edge() const { return phase + inc >= 1; }
	/* the next sample; 0 once ended */
	template <class Next> f32 sample(Next next)
	{
		phase += inc;
		if (phase >= 1) {
			s16 b;
			phase -= 1;
			b = next();
			if (b < 0) {
				ended = 1;
				return 0;
			}
			bit = b & 1;
		}
		return mod.next(bit);
	}
};

/* an asynchronous character receiver on a demodulator's decisions
   (the text telephones', fixed-line SMS's) */
struct Uart {
	f32 bit_len;          /* samples a bit */
	s16 nbits;              /* data bits a character (parity among
				   them) */
	s16 busy;               /* in a character */
	s16 n;                  /* the bit due next, -1 the start */
	s16 prev;               /* the last decision */
	f32 pos;              /* samples into the character */
	u16 bits;

	/* baud bit/s, nbits_ data bits, at srate; idle */
	void init(f32 baud, s16 nbits_, s32 srate)
	{
		*this = Uart();
		bit_len = srate / baud;
		nbits = nbits_;
		prev = 1;
	}
	/* a sample's decision dec (1: mark) while on (a carrier, the
	   receiver listening): a character's bits when its stop bit is
	   good, else -1 */
	s32 run(s16 dec, bool on)
	{
		if (!on) {
			busy = 0;
			prev = 1;
			return -1;
		}
		if (!busy) {
			if (prev && !dec) {
				busy = 1;
				pos = 0;
				n = -1;
				bits = 0;
			}
			prev = dec;
			return -1;
		}
		prev = dec;
		pos += 1;
		/* each bit at its middle */
		if (pos < (n + 1.5f) * bit_len)
			return -1;
		if (n < 0) {
			if (dec)
				busy = 0;       /* a glitch, not a start */
			else
				n = 0;
			return -1;
		}
		if (n < nbits) {
			bits |= static_cast<u16>((dec & 1) << n);
			n++;
			return -1;
		}
		busy = 0;
		return dec ? bits : -1;
	}
};

/* the answerer's start (4.3/V.25, 8.2/V.8): 200 ms of silence (V.8's
   0.2 s at least; the core's answer delay, its S-register of 2 s, is
   V.25's silent interval of 1.8 to 2.5 s, the answer tone then within
   it), the 2100 Hz answer tone, 75 ms of silence */
#define ANS_SILENCE_MS  200
#define ANS_TONE_MS     3300
#define ANS_GAP_MS      75

/* a carrier detector with hysteresis on a power: on above one level,
   off below another */
struct CarrierDetect {
	f32 on_level, off_level;
	s16 on;

	/* the levels as the amplitudes of tones */
	void init(f32 on_amp, f32 off_amp)
	{
		on_level = tone_power(on_amp);
		off_level = tone_power(off_amp);
		on = 0;
	}
	/* the power now: 1 as the carrier comes, -1 as it goes, else 0 */
	s16 run(f32 power)
	{
		if (!on && power > on_level) {
			on = 1;
			return 1;
		}
		if (on && power < off_level) {
			on = 0;
			return -1;
		}
		return 0;
	}
};

/* V.22 and V.22 bis's circuit 109 (dp_v22.cpp): about -43.4 and -47 dBm0 (ON above -43 dBm, OFF below
   -48 dBm, 2 dB of hysteresis at least: 3.3/V.22, 3.3/V.22 bis); ON to
   OFF 10 to 24 ms at 1200 bit/s (Table 3/V.22), 40 to 65 ms at 2400
   (3.2/V.22 bis), after the level falls below the OFF level; after a
   dropout in data, OFF to ON in 105 to 205 ms (V.22) or 40 to 205 ms
   (V.22 bis) */
#define V22_ON_AMP      150.0f
#define V22_OFF_AMP     100.0f
#define V22_OFF_MS(rate) ((rate) == 2400 ? 45 : 11)
#define V22_BACK_MS     110

/* circuit 109 of a pump, from its band passed input: ON when a slow
   meter (30 ms unless set) is above the ON level, OFF when a fast meter
   (1.2 ms unless set) stays below the OFF level for off_ms; while
   hold_on is set (in data, after a dropout), ON only after back_ms
   above the ON level.  The Recommendations give the two levels and the
   two times (for example 3.2 and 3.3 of V.22 and V.22 bis, 3.3 of
   V.26 ter) */
struct Circuit109 {
	PowerMeter slow, fast;
	CarrierDetect cd;
	s32 srate, end_n, back_n;

	/* the levels as the amplitudes of tones (CarrierDetect's), at
	   rate; slow_tc, fast_tc: the meters' time constants (s) */
	void init(f32 on_amp, f32 off_amp, s32 rate, f32 slow_tc = 0.03f,
		  f32 fast_tc = 0.0012f)
	{
		slow.init(slow_tc, rate);
		fast.init(fast_tc, rate);
		cd.init(on_amp, off_amp);
		srate = rate;
		end_n = back_n = 0;
	}
	/* one sample x: 1 as 109 turns ON, -1 as it turns OFF, else 0 */
	s16 run(f32 x, s32 off_ms, bool hold_on, s32 back_ms)
	{
		slow.run(x);
		end_n = fast.run(x) < cd.off_level ? end_n + 1 : 0;
		f32 p = slow.power;
		/* ON to OFF on the fast meter alone */
		if (cd.on)
			p = end_n >= off_ms * srate / 1000 ? 0 :
				std::max(p, cd.off_level);
		if (cd.on && !p)
			slow.power = 0;
		if (hold_on && !cd.on) {
			back_n = p > cd.on_level ? back_n + 1 : 0;
			if (back_n < back_ms * srate / 1000)
				p = 0;
		} else {
			back_n = 0;
		}
		return cd.run(p);
	}
	/* 109 now */
	s16 on() const { return cd.on; }
};

/* V.26 ter's circuit 109 in data (3.3): the levels of the start-up's
   detector (-43.4 and -47.9 dBm0); OFF after 5 ms under the OFF level
   on a meter of 0.5 ms (6 to 11 ms in all: 5 to 15); ON 40 ms after a
   dropout (40 to 50) on a meter of 5 ms */
#define V26_ON_AMP      150.0f
#define V26_OFF_AMP     90.0f
#define V26_OFF_MS      5
#define V26_BACK_MS     40
#define V26_SLOW_TC     0.005f
#define V26_FAST_TC     0.0005f

/* a Bell 103 caller's mark and space (1270 and 1070 Hz, its originate
   band) with most of the power in them, in blocks of 20 ms */
struct Bell103Detect {
	Goertzel g1270, g1070;
	f32 energy;           /* of the block so far */
	s32 blocks;             /* in a row with the tones */

	/* at srate, nothing found yet */
	void init(s32 srate)
	{
		g1270.init(1270, srate / 50, srate);
		g1070.init(1070, srate / 50, srate);
		energy = 0;
		blocks = 0;
	}
	/* a sample in: a block's end counted if it had the tones */
	void run(f32 x)
	{
		energy += x * x;
		g1070.run(x);
		if (g1270.run(x)) {
			f32 mean = energy / g1270.len;
			blocks = g1270.power + g1070.power > 0.6f * mean &&
				mean > tone_power(150) ? blocks + 1 : 0;
			energy = 0;
		}
	}
	/* 100 ms of it */
	bool found() const { return blocks >= 5; }
};

/* the data bits' end in the modem core, for the parts of a pump that
   send or receive them: get() what to send (ones when the core has
   none), put() what came */
struct CoreBits {
	struct modem *modem;
	/* instead of the core: a host's bits (V.34 half-duplex for a fax
	   machine, v34.h), from hget(hctx, ...) and to hput(hctx, ...) */
	void (*hget)(void *ctx, unsigned char *bits, s32 n) = nullptr;
	void (*hput)(void *ctx, const unsigned char *bits, s32 n) = nullptr;
	void *hctx = nullptr;

	/* n bits to send into bits (ones where the core has none) */
	void get(unsigned char *bits, s32 n) const
	{
		std::fill_n(bits, n, 1);
		if (hget)
			hget(hctx, bits, n);
		else
			modem_get_bits(modem, 1, bits, n);
	}
	/* n bits received to the core */
	void put(const unsigned char *bits, s32 n) const
	{
		if (hput)
			hput(hctx, bits, n);
		else
			modem_put_bits(modem, 1, const_cast<u8 *>(bits), n);
	}
};

/*
 *    data pump registration helpers: *_init registers the pump's DP_IDs
 *    with the modem core (prop_dp_init), *_exit takes them back
 */
s16 dp_callprog_init(void);
void dp_callprog_exit(void);
s16 dp_fsk_init(void);
void dp_fsk_exit(void);
/* the text telephone pumps (dp_text.cpp) */
s16 dp_text_init(void);
s16 dp_contactid_init(void);
void dp_contactid_exit(void);
s16 dp_sms_init(void);
void dp_sms_exit(void);
s16 dp_relay_init(void);
void dp_relay_exit(void);
s16 dp_v8bis_init(void);
void dp_v8bis_exit(void);
void dp_text_exit(void);
s16 dp_v22_init(void);
void dp_v22_exit(void);
s16 dp_v32_init(void);
void dp_v32_exit(void);
s16 dp_v26_init(void);
void dp_v26_exit(void);
s16 dp_v26bis_init(void);
void dp_v26bis_exit(void);
s16 dp_hst_init(void);
void dp_hst_exit(void);
s16 dp_vfc_init(void);
void dp_vfc_exit(void);
s16 dp_v29fp_init(void);
void dp_v29fp_exit(void);
s16 dp_v61_init(void);
void dp_v61_exit(void);
s16  dp_v34_init(void);
void dp_v34_exit(void);
s16  dp_vcvm_init(void);
void dp_vcvm_exit(void);
s16  dp_varc_init(void);
void dp_varc_exit(void);
s16  dp_vwb_init(void);
void dp_vwb_exit(void);
s16  dp_pep_init(void);
void dp_pep_exit(void);
s16  dp_clear_init(void);
void dp_clear_exit(void);
s16  dp_4wire_init(void);
void dp_4wire_exit(void);

/* whether modem m is on a digital line (MDMPRM_ANALOG 0: SIP, ISDN),
   not an analogue one */
bool digital_line(struct modem *m);

/* DTMF generator used by the call progress pump and the voice object */
struct DtmfGen {
	Osc lo, hi;
	f32 amp_lo, amp_hi;

	/* 0-9, *, #, A-D (or a-d); -1 for anything else.  digital: the
	   levels of a digital line (ES 201 235-2 4.2.2: -6 dBm0 and
	   -4 dBm0), else -11.5 dBm0 and -9.5 dBm0 */
	s16   set(char digit, s32 srate, bool digital = false);
	/* the next sample of the dual tone */
	f32 next();
};

/* DTMF detector (the voice object, and Contact ID's receiver with
   blocks of 16 ms): Goertzel filters at the eight frequencies over
   blocks of 25.6 ms, two sets of them half a block apart, thus a block
   ends each 12.8 ms.  A digit is on after two blocks of it in a row
   (ES 201 235-4 4.2.2: a signal of 40 ms operates it, one of less than
   20 ms does not).  It is off after two blocks in a row that do not
   hold it (a break of 40 ms ends it, one of less than 20 ms does not),
   or at a quarter of its level. */
struct DtmfDetect {
	enum Event { NONE, ON, OFF };

	s16 n_block;            /* samples a block */
	f32 coef[8];          /* 2 cos(2 pi f / srate) */
	f32 s1[2][8], s2[2][8];       /* each set's filters */
	f32 energy[2];
	s16 n[2];               /* each set's samples (< 0: not started) */
	char last;              /* the last block's digit, 0 if none */
	char digit;             /* the digit on, 0 if none */
	f32 ref;              /* its first block's energy */
	s16 misses;             /* blocks in a row that do not hold it */

	/* at srate, blocks of block8k samples at 8000 Hz (as many ms at
	   srate; 205 by default), nothing on */
	void init(s32 srate, s16 block8k = 205);
	/* one sample: ON when a digit comes on (digit has it), OFF when it
	   goes, else NONE */
	Event sample(f32 x);
	/* the digit of a block of energy e and Goertzel powers p, 0 if it
	   has none; hold: the looser test of a digit already on (its two
	   tones 30 per cent of the energy, no least level) */
	char classify(f32 e, const f32 *p, bool hold = false) const;
};

/* call progress tones (E.180) after dialling (the voice object, V.253
   9.1.1): the ringing tone, steady 400 to 480 Hz (alone, or 440 + 480 Hz
   or 400 + 450 Hz) on for 0.6 s or more (the UK's 0.4 + 0.4 s with its
   0.2 s gap is one ring), off 0.3 s or more between rings; and a busy
   or congestion tone's cadence, four rounds of 0.2 to 0.8 s on and off
   in the band of call progress tones; and an answer tone, 2100 Hz (ANS,
   ANSam: a fax or data answer) or 2225 Hz (Bell's, or V.22's unscrambled
   ones: a data answer), 0.3 s of it.  On blocks of 20 ms. */
struct CallToneDetect {
	Goertzel g[5];          /* 400, 425, 440, 450, 480 Hz */
	Goertzel ans[2];        /* 2100, 2225 Hz */
	s32 ans_run[2], ans_drop[2];
	Biquad band;            /* the busy tones' band, around 480 Hz */
	f32 energy, band_energy;
	s16 n, len;
	/* the ringing tone: blocks of the segment that goes on (gaps of 40
	   ms at most), off since its last block, of segments of 0.3 s or
	   more in the burst; blocks since the ring sounded last */
	s32 seg, drop, burst;
	s32 since_ring;
	/* the busy tone's cadence: the band on, blocks of its run, rounds */
	s32 band_on, band_run, rounds;

	u16 rings;              /* rings heard */
	bool ringing;           /* one sounds */
	u16 busy;               /* busy cadences heard (each four rounds) */
	u16 answer[2];          /* answer tones heard: 2100, 2225 Hz */

	/* at srate, nothing heard */
	void init(s32 srate);
	/* one sample of the line */
	void sample(f32 x);
	/* ms since a ring sounded last (since the start if none did) */
	s32 quiet_ms() const { return since_ring * 20; }
	/* one block's verdicts */
	void block();
};

/* a calling tone heard by an answerer: a fax machine's CNG (4.2/T.30:
   1100 Hz +-38 Hz, 0.5 s on, 3 s off), or by init()'s freq the V.25
   calling tone of a data modem (1300 Hz +-15 Hz, 0.5 to 0.7 s on, 1.5
   to 2 s off).  On blocks of 20 ms: a block is on when freq - 25, freq
   or freq + 25 Hz (each filter some 25 Hz wide: T.30's tolerance) has
   60 per cent of its energy, less what an answer tone has (2100 Hz: our
   own, in an echo), that rest not too quiet (-50 dBFS rms); a burst is
   a run of 0.36 to 0.8 s of them (a block's dropout taken in) that
   ends.  A data modem's signals are no pure tone near 1100 Hz before
   its connection (V.22's unscrambled ones, 1050 Hz, come after the
   answer tone, and go on), and one tone held longer is no calling
   tone.  A run of 0.2 to 0.36 s is a burst cut short (cut): a caller
   that stops its tone on hearing the answer tone. */
struct CngDetect {
	enum { CNG_LO, CNG_MID, CNG_HI, CNG_ANS };
	/* freq - 25, freq, freq + 25; 2100 Hz (the answer tone) */
	GoertzelBank<4> g;
	f32 energy;
	s16 n, len;
	s32 run, drop;          /* blocks on in the run, off since */
	u16 bursts;             /* bursts heard */
	u16 cut;                /* bursts cut short */

	/* at srate, the tone at freq Hz, nothing heard */
	void init(s32 srate, s16 freq = 1100);
	/* one sample of the line */
	void sample(f32 x);
	/* ms of the tone in the run going on (0 when off) */
	s32 run_ms() const { return drop ? 0 : run * 20; }
	/* one block's verdict */
	void block();
};

/* who is calling, from what the caller sends before an answer tone (the
   line answered silently): a person's speech, or a calling modem's
   tones.  Blocks of 20 ms, each with Goertzel filters at the tones a
   calling modem or fax machine sends (V.25's CT 1300 Hz, V.8's CI on
   V.21's low channel 980 to 1180 Hz, CNG 1100 Hz, V.8 bis's 1375+2002
   Hz and its others, the answer tones): a block whose two strongest of
   them hold most of its energy is a tone's; one loud enough whose
   energy is spread wide is speech's.  A calling machine is CT, V.21's
   low channel (CI, and CNG, which lies in its band) or V.8 bis's CRe
   for 100 ms on end; speech counts block by block. */
struct CallerListen {
	enum { NTONES = 17 };
	GoertzelBank<NTONES> g;
	f32 energy;
	s16 n, len;
	s32 speech_blocks;      /* blocks of speech heard */
	s16 run_ct, run_ci, run_cre;  /* blocks on end of each */
	bool modem;             /* a calling machine's tone heard */

	/* at srate, nothing heard */
	void init(s32 srate);
	/* one sample of the line */
	void sample(f32 x);
	/* ms of speech heard so far */
	s32 speech_ms() const { return speech_blocks * 20; }
	/* one block's verdict */
	void block();
};

/* the ring signal of a line on hook, as a modem codec hears it with its
   line monitor (caller ID) path on: a large wave of 15 to 70 Hz (the
   bell's 20 or 25 Hz, Japan's 16 Hz, a few 50 Hz), at 90 V and more on
   the line, the codec's samples near or at full scale.  Low passed at
   80 Hz (the voice band gone); a burst starts after 50 ms of its
   envelope above 4000 and ends after 150 ms below 1500 (Smart Link's
   levels); in a burst each cycle (its rise through 0, at levels above
   100) is a pulse, as a ring indicator line gives them
   (dcore::Modem::ring()). */
struct RingDetect {
	Biquad lp[2];
	f32 env, decay;
	bool on;                /* a burst */
	s32 on_samples, off_samples;
	s16 sign;               /* the wave's last (1 up, -1 down, 0 none) */
	s32 srate;

	/* at srate, no burst */
	void init(s32 srate);
	/* one sample: true at a pulse */
	bool sample(f32 x);
};

/* sample format helpers: the modem core always uses S16_LE */
/* x saturated to the s16 range (and truncated toward 0) */
static inline s16 dsp_clip16(f32 x)
{
	if (x > 32767.0f)
		return 32767;
	if (x < -32768.0f)
		return -32768;
	return static_cast<s16>(x);
}

} // namespace dsp

#endif /* __DSP_H__ */
