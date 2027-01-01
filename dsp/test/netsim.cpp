/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    netsim.cpp - the digital network between two modem processes:
 *    G.711 at 8000 Hz, with sample rate conversion for a modem that
 *    runs at 9600 Hz (as if its codec were on an analogue line).
 *
 *    netsim <rate a> <rate b> <ulaw|alaw|l16> <a in> <a out> <b in> <b out>
 *
 *    l16 is a line of 16-bit linear samples (an L16 call): the samples
 *    cross it as they are.
 *
 *    reads A's samples (16 bit) from fd <a in>, writes them to B on
 *    fd <b out>, and the other way round.  Each impairment is a class
 *    of its own (Drop, Slip, Step, Noise, Echo, Loop, Moh: NET_DROP,
 *    NET_SLIP, NET_STEP, NET_NOISE and NET_FLOOR, NET_ECHO, NET_LOOP,
 *    NET_MOH), its members named for it, set from the environment by
 *    its init(); the network
 *    (Net) derives from them all and runs a direction's samples through
 *    them in turn.  NET_CODEC=amr:12.2 (or amrwb:23.85, ...: codec_sim.h)
 *    puts a mobile network's speech codec on the 8000 Hz line in place
 *    of G.711, NET_CODEC_LOSS=<percent> erases that many of its frames
 *    at random (NET_CODEC_SEED).  Toward a 9600 Hz modem (an analogue
 *    line's) the codes may cross a digital loss pad (NET_PAD=<dB>: each
 *    sample re-encoded that much lower) and robbed bit signalling
 *    (NET_RBS=<mask>: in the samples whose count mod 6 has its bit in
 *    the mask, the octet's least significant bit forced to 1, as T1
 *    trunks rob it every sixth frame), as V.90's DIL finds them.
 *    NET_PHASE=<fraction> and NET_PPM=<ppm>: the 9600 Hz modem's codec
 *    samples that fraction of a network sample late, its clock that
 *    many parts per million fast (both directions: frac_rs), where
 *    otherwise its samples fall on the network's.  NET_ANALOG=1 (or a,
 *    or b for B) with NET=8000:8000: A is an analogue modem with a
 *    codec at 8000 Hz, on
 *    the same line as a 9600 Hz one (the raised cosine, NET_PHASE and
 *    NET_PPM, the pad and robbed bits), its samples on the network's
 *    clock only at phase 0 and no ppm.  NET_RBS_TO=a (or b): the pad
 *    and the robbed bits on the codes to A (or B) at 8000 Hz with no
 *    analogue line (no codec's filter): a PCM client, such as a K56flex
 *    one, that samples the codes as they are.
 *
 *    An analogue network's impairments (line_impair.h), each direction
 *    its own: NET_FREQ=<Hz>[:<Hz of B's to A>] and NET_JITTER=<degrees
 *    peak to peak>:<Hz>, the frequency offset and the phase jitter of a
 *    carrier system, on the line's linear samples before its law (the
 *    direction 8 ms late: Carrier::DELAY); NET_IMPULSE=<at s>:<peak>
 *    [:<ms>[:<every s>]], impulse noise; NET_HUM=<rms>[:<Hz>], the
 *    supply's hum; NET_TONE=<rms>:<Hz>[:<to Hz>[:<at s>[:<for s>]]][,...],
 *    single tones, one that sweeps too; these three where NET_NOISE's
 *    noise comes, NET_SYNC's time for the impulses and the tones, and
 *    NET_IMPULSE_DIR, NET_HUM_DIR and NET_TONE_DIR=ab (A's to B only) or
 *    ba.  NET_PHASE_HIT=<at s>:<degrees>: the carrier system's phase
 *    that much further from then on, both ways (NET_SYNC's time).
 *    NET_LOSS=<dB>: the line's loss, each direction that much lower
 *    before its noise (the noise's level as it was: the ratio falls).
 *    NET_ECHO_B=<dB>:<ms> is NET_ECHO at B's line: the far echo of A, as
 *    NET_ECHO's is B's (through the network both ways, NET_DELAY and
 *    NET_FREQ with it).
 *
 *    NET_RING=<country> (tones.h's names: USA, UK, GERMANY, ...):
 *    the call is put through as that country's exchange puts it.  The
 *    modems say their hook on NET_HOOK_A and NET_HOOK_B (fds: '1' off
 *    hook, '0' on, as PipeModem's MODEM_HOOK_FD writes it).  A off hook
 *    hears the country's dial tone until its first digit (DTMF, or a
 *    dial pulse: a break of under 0.5 s); NET_RING_DELAY seconds (2)
 *    after its last digit (NET_DIAL_TIMEOUT, 4, of dial tone if it
 *    dials none), B's line has the country's ring signal (its frequency,
 *    in the cadence of its ringing tone) while B is on hook, and A hears
 *    the ringing tone; B off hook answers, and the line is through.
 *    With B off hook already, or NET_BUSY=1, A hears the busy tone in
 *    place of the ringing; with NET_CONGESTION=1 the congestion tone
 *    (until it hangs up).  Until then neither hears the other; A on hook
 *    for 0.5 s ends the call.
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <string>

#include "codec_sim.h"
#include "line_flow.h"
#include "line_impair.h"
#include "dsp.h"
#include "g711.h"
#include "qam.h"
#include "tones.h"
#include "v34.h"

using namespace dsp;

/* (the DSP code's log: test_util.cpp's, never at level 0) */

static int alaw;
static int l16;         /* the law is l16: no G.711 on the line */

/* NET_DROP=<at s>:<ms>[:a|b]: the line goes silent for a while (a hit),
   both ways, or only toward modem A (or B), as a lost packet does */
struct Drop {
	f32 drop_at = -1, drop_ms = 0;
	char drop_to = 0;       /* 'a' or 'b': toward that modem only */

	/* NET_DROP's value e: the drop's start, length and direction */
	void drop_init(const char *e)
	{
		sscanf(e, "%f:%f:%c", &drop_at, &drop_ms, &drop_to);
	}
	/* silent at t, in the direction toward A (to_a) or toward B */
	bool drop_on(f32 t, int to_a) const
	{
		if ((drop_to == 'a' && !to_a) || (drop_to == 'b' && to_a))
			return false;
		return drop_at >= 0 && t >= drop_at &&
			t < drop_at + drop_ms / 1000;
	}
};

/* NET_SLIP=<at s>:<samples>[:a|b]: a slip on the digital line toward
   modem A (or B): that many samples of silence put in (a positive
   count) or samples left out (a negative count), once.  This is what a
   SIP jitter buffer does when it starts over (dmodemd's sip.cpp) */
struct Slip {
	f32 slip_at = -1;
	int slip_n = 0, slip_to_b = 0, slip_done = 0;
	int slip_skip = 0;      /* samples still to leave out */

	/* NET_SLIP's value e: its time, count and direction */
	void slip_init(const char *e)
	{
		char w = 'a';
		sscanf(e, "%f:%d:%c", &slip_at, &slip_n, &w);
		slip_to_b = w == 'b';
	}
	/* at t in the direction toward A (to_a) or B: the samples of
	   silence to put in before this one (0 if none); with skip set,
	   this sample is left out */
	int slip_run(f32 t, int to_a, int *skip)
	{
		int put = 0;
		*skip = 0;
		if (slip_at < 0 || to_a == slip_to_b)
			return 0;
		if (!slip_done && t >= slip_at) {
			slip_done = 1;
			if (slip_n > 0)
				put = slip_n;
			else
				slip_skip = -slip_n;
		}
		if (slip_skip > 0) {
			slip_skip--;
			*skip = 1;
		}
		return put;
	}
};

/* NET_STEP=<at s>:<dB>: its loss changes for good (a reroute) */
struct Step {
	f32 step_at = -1, step_g = 1;

	/* NET_STEP's value e: the step's time and its gain */
	void step_init(const char *e)
	{
		f32 db = 0;
		sscanf(e, "%f:%f", &step_at, &db);
		step_g = powf(10, db / 20);
	}
	/* x at t */
	short step(short x, f32 t) const
	{
		return step_at >= 0 && t >= step_at ?
			(short)lrintf(x * step_g) : x;
	}
};

/* Gaussian (Box-Muller), the second uniform from [0, 1): not
   test_util.h's gauss(), so that the interop tests' noise stays the
   same */
static f64 noise_gauss()
{
	f64 u1 = (rand() + 1.0) / (RAND_MAX + 2.0);
	f64 u2 = rand() / (RAND_MAX + 1.0);
	return sqrt(-2 * log(u1)) * cos(2 * M_PI * u2);
}

/* NET_NOISE=<at s>:<rms>[:<ramp s>[:<until s>]]: white noise from then
   on (rising over the ramp, stopping at until), both ways.
   NET_NOISE_QUIET=<ms>: the noise stops for good once the signal it is
   added to has been silent that long (a V.92 rate renegotiation's
   silent period: what follows it is to come through clean).
   NET_NOISE_DIR: ab A -> B only, ba B -> A, bacodes B -> A on the codes.
   NET_FLOOR=<rms>: white noise all the time (NET_NOISE adds to it) */
struct Noise {
	f32 noise_at = -1, noise_rms, noise_ramp, noise_end = -1;
	f32 noise_quiet_ms;
	long noise_quiet_n;
	int noise_dir;          /* 1 A -> B only, 2 B -> A, 3 B -> A on
				   the codes */
	f32 floor_rms;

	/* the noise's settings from NET_NOISE, NET_NOISE_QUIET, NET_NOISE_DIR
	   and NET_FLOOR */
	void noise_init()
	{
		if (getenv("NET_NOISE"))
			sscanf(getenv("NET_NOISE"), "%f:%f:%f:%f", &noise_at,
			       &noise_rms, &noise_ramp, &noise_end);
		if (getenv("NET_NOISE_QUIET"))
			noise_quiet_ms = atof(getenv("NET_NOISE_QUIET"));
		if (getenv("NET_NOISE_DIR"))
			noise_dir = !strcmp(getenv("NET_NOISE_DIR"), "ab") ? 1 :
				!strcmp(getenv("NET_NOISE_DIR"), "ba") ? 2 :
				!strcmp(getenv("NET_NOISE_DIR"), "bacodes") ?
				3 : 0;
		if (getenv("NET_FLOOR"))
			floor_rms = atof(getenv("NET_FLOOR"));
	}
	/* NET_NOISE's at t */
	bool noisy(f32 t) const
	{
		return noise_at >= 0 && t >= noise_at &&
			(noise_end < 0 || t < noise_end);
	}
	/* the noise's rms at t (noisy: noisy(t)) A -> B (a_out) or B -> A;
	   0 if none */
	f32 noise_level(f32 t, int noisy, int a_out) const
	{
		return ((noisy || floor_rms) &&
			!(noise_dir == 1 && !a_out) &&
			!(noise_dir >= 2 && a_out)) ?
			(noisy ?
			 sqrtf(noise_rms * noise_rms *
			       (noise_ramp > 0 && t - noise_at < noise_ramp ?
				(t - noise_at) * (t - noise_at) /
				(noise_ramp * noise_ramp) : 1) +
			       floor_rms * floor_rms) :
			 floor_rms) : 0;
	}
	/* NET_NOISE_QUIET: x, at t of a signal at rate, is the noise's last
	   sample if it ends a silence that long */
	void noise_quiet(short x, f32 t, int rate)
	{
		noise_quiet_n = abs(x) <= 8 ? noise_quiet_n + 1 : 0;
		if (noise_quiet_n >= noise_quiet_ms * rate / 1000) {
			noise_end = t;
			fprintf(stderr, "netsim: noise off at %.2f s\n", t);
		}
	}
};

/* NET_LOOP=<fraction>: on an 8000 Hz line, B's signal reaches A through
   an analogue loop as A's codec samples it: a delay of that fraction of
   a sample (windowed sinc) and a high pass at 300 Hz; else A gets B's
   G.711 values as they are */
struct Loop {
	static constexpr int LOOP_TAPS = 32;
	f32 loop_h[LOOP_TAPS], loop_hist[2 * LOOP_TAPS];
	int loop_on, loop_pos;
	f32 loop_hp_x, loop_hp_y;

	/* the fractional delay: LOOP_TAPS of Hann windowed sinc, frac of a
	   sample later than its middle */
	void loop_init(f32 frac)
	{
		int n;
		for (n = 0; n < LOOP_TAPS; n++) {
			f64 t = n - LOOP_TAPS / 2 + 1 - frac;
			f64 h = fabs(t) < 1e-9 ? 1 :
				sin(M_PI * t) / (M_PI * t);
			h *= 0.5 - 0.5 * cos(2 * M_PI * (n + 0.5) / LOOP_TAPS);
			loop_h[n] = (f32)h;
		}
		loop_on = 1;
	}
	/* a sample of B's through the loop: the fractional delay, then the
	   high pass */
	f32 loop_run(f32 x)
	{
		f32 y = 0, a = 0.79f;  /* exp(-2 pi 300 / 8000) */
		int k;
		if (--loop_pos < 0)
			loop_pos = LOOP_TAPS - 1;
		loop_hist[loop_pos] = loop_hist[loop_pos + LOOP_TAPS] = x;
		for (k = 0; k < LOOP_TAPS; k++)
			y += loop_h[k] * loop_hist[loop_pos + k];
		/* one pole high pass */
		loop_hp_y = a * (loop_hp_y + y - loop_hp_x);
		loop_hp_x = y;
		return loop_hp_y;
	}
};

/* NET_ECHO=<dB>:<ms>: the hybrid at A's line reflects what A receives
   back towards B: what A received <ms> before, counted in A's samples
   (from the line, before A's codec clips it); with a soft modem as A,
   that has to be more than A sends ahead of what it receives (some
   20 ms for the HSF), else some samples go without their echo.
   NET_ECHO_B: the same at B's line (Net's echo_b; "A" here is then B) */
struct Echo {
	enum { ECHO_MAX = 16384 };
	f32 echo_g, echo_buf[ECHO_MAX];
	long echo_d, echo_w, echo_r;    /* samples to A, from A */
	long echo_early;                /* of A's without their echo */
	char echo_who = 'A';            /* the modem at its line (A or B) */

	/* the gain and delay; ra: A's rate */
	void echo_init(const char *e, int ra)
	{
		f32 db = 0, ms = 0;
		sscanf(e, "%f:%f", &db, &ms);
		echo_g = powf(10, db / 20);
		echo_d = (int)(ms * ra / 1000);
		if (echo_d >= ECHO_MAX)
			echo_d = ECHO_MAX - 1;
	}
	/* A sends its sample k as it receives its sample k: x, A's next
	   sample, with the echo of what it received echo_d before */
	short echo_add(short x)
	{
		long k = echo_r - echo_d;
		/* (A sends ahead of what it has received by more than the
		   echo's delay: no echo then) */
		if (k >= echo_w && ++echo_early &&
		    !(echo_early & (echo_early - 1)))
			fprintf(stderr, "netsim: %ld samples without their "
				"echo (%c sends %ld samples ahead; NET_ECHO%s's "
				"delay is too short)\n", echo_early, echo_who,
				k - echo_w + echo_d + 1,
				echo_who == 'B' ? "_B" : "");
		if (k >= 0 && k < echo_w && echo_w - k < ECHO_MAX) {
			/* the codec clips the sum */
			long y = lrintf(x + echo_g * echo_buf[k % ECHO_MAX]);
			x = (short)(y > 32767 ? 32767 :
				    y < -32768 ? -32768 : y);
		}
		return x;
	}
	/* n samples A received (on the line) */
	void echo_received(const f32 *l, int n)
	{
		for (int i = 0; i < n; i++)
			echo_buf[echo_w++ % ECHO_MAX] = l[i];
	}
};

/* NET_SYNC=1: these times count from a SIGUSR1 (interop_call sends it at
   CONNECT) instead of from the start; nothing happens before it */
static int sync_on;
static volatile sig_atomic_t synced;
/* NET_CLOCK_FD=<fd>: the line's clock for interop_call (the modems
   unpaced keep time by the line, not the wall clock): A's samples so
   far in microseconds, at the start of the 8 bytes that fd maps (a
   memfd) */
static long long *line_clock;

/* x (clipped to 16 bits) through the network's law, there and back */
static int g711_line(int x)
{
	if (x > 32767)
		x = 32767;
	if (x < -32768)
		x = -32768;
	if (l16)
		return x;
	return g711::decode(alaw, g711::encode(alaw, x));
}

/* 8000 -> 9600 Hz like a codec on an analogue line: a raised cosine
   (Nyquist at 4000 Hz, roll-off 0.15) at 48 kHz, so that the PCM
   samples stay free of intersymbol interference; the converter of
   dsp_util cuts below 4000 Hz, which takes away part of the PCM signal */
#define RC_TAPS 240             /* per phase, 6 phases: 30 ms */
struct rc_up {
	f32 h[6][RC_TAPS];
	f32 hist[2 * RC_TAPS];
	int pos, t;
};

/* the raised cosine at 48 kHz (roll-off NET_RC, 0.15 by default), Hann
   windowed, as 6 phases of RC_TAPS taps; the history cleared */
static void rc_init(struct rc_up *r)
{
	const f64 a = getenv("NET_RC") ? atof(getenv("NET_RC")) : 0.15;
	const f64 fs = 8000;
	int n, len = 6 * RC_TAPS;
	memset(r, 0, sizeof(*r));
	for (n = 0; n < len; n++) {
		f64 t = (n - len / 2) / 48000.0, x = fs * t, h;
		f64 d = 1 - (2 * a * x) * (2 * a * x);
		h = x == 0 ? 1 : sin(M_PI * x) / (M_PI * x);
		h *= fabs(d) < 1e-9 ? M_PI / 4 : cos(M_PI * a * x) / d;
		/* Hann window */
		h *= 0.5 - 0.5 * cos(2 * M_PI * (n + 0.5) / len);
		r->h[n % 6][n / 6] = (f32)h;
	}
}

/* one 8000 Hz sample in, 1 or 2 samples at 9600 Hz out */
static int rc_run(struct rc_up *r, f32 x, f32 *out)
{
	int n = 0;
	if (--r->pos < 0)
		r->pos = RC_TAPS - 1;
	r->hist[r->pos] = r->hist[r->pos + RC_TAPS] = x;
	while (r->t < 6) {
		const f32 *h = r->h[r->t], *b = r->hist + r->pos;
		f32 y = 0;
		int k;
		for (k = 0; k < RC_TAPS; k++)
			y += h[k] * b[k];
		out[n++] = y;
		r->t += 5;
	}
	r->t -= 6;
	return n;
}

/* NET_PHASE, NET_PPM: a converter between the network's 8000 Hz and a
   9600 Hz codec whose clock is not the network's.  Output m is at
   input time t0 + m * step (input samples); its value the inputs
   through a kernel g (in input samples), tabulated at FRAC_P phases
   and interpolated between them.  Toward the codec g is netsim's
   raised cosine (Nyquist at 4000 Hz, the codes free of intersymbol
   interference), Hann windowed over +-FRAC_T; from it a low pass at
   3900 Hz (the codec's own anti-aliasing filter) */
#define FRAC_T  64
#define FRAC_P  256
struct frac_rs {
	f32 g[FRAC_P + 1][2 * FRAC_T];
	f32 hist[4 * FRAC_T];
	long nin;               /* inputs so far */
	f64 t, step;         /* the next output's input time */
};

/* the converter: up (from the network's 8000 Hz to a codec, the raised
   cosine) or down (a codec's rate_in to 8000 Hz, its low pass); ratio:
   output samples per input sample, phase the first output's input
   time */
static void frac_init(struct frac_rs *r, int up, f64 ratio,
		      f64 phase, int rate_in)
{
	const f64 a = getenv("NET_RC") ? atof(getenv("NET_RC")) : 0.15;
	int p, j;
	memset(r, 0, sizeof(*r));
	for (p = 0; p <= FRAC_P; p++)
		for (j = 0; j < 2 * FRAC_T; j++) {
			/* the output's time less the input's: g[p][j] for
			   input FRAC_T - 1 - j after the output's floor */
			f64 u = (f64)p / FRAC_P + j - FRAC_T, h;
			f64 w = fabs(u) >= FRAC_T ? 0 :
				0.5 + 0.5 * cos(M_PI * u / FRAC_T);
			if (up) {
				f64 d = 1 - (2 * a * u) * (2 * a * u);
				h = fabs(u) < 1e-12 ? 1 :
					sin(M_PI * u) / (M_PI * u);
				h *= fabs(d) < 1e-9 ? M_PI / 4 :
					cos(M_PI * a * u) / d;
			} else {
				f64 f = 2 * 3900.0 / rate_in, x = f * u;
				h = f * (fabs(x) < 1e-12 ? 1 :
					 sin(M_PI * x) / (M_PI * x));
			}
			r->g[p][j] = (f32)(h * w);
		}
	r->step = 1 / ratio;
	/* as if 2 FRAC_T zeros had come before: the first input gives
	   the first output (FRAC_T inputs late), as the modems at either
	   end each wait for the other's samples */
	r->nin = 2 * FRAC_T;
	r->t = phase + FRAC_T;
}

/* one input sample in; the outputs it completes into out (at most 3) */
static int frac_run(struct frac_rs *r, f32 x, f32 *out)
{
	int m = 0;
	r->hist[r->nin % (2 * FRAC_T)] = x;
	r->hist[r->nin % (2 * FRAC_T) + 2 * FRAC_T] = x;
	r->nin++;
	/* output at t needs the inputs up to floor(t) + FRAC_T */
	while (r->t + FRAC_T <= r->nin - 1 && m < 3) {
		long n0 = (long)floor(r->t);
		f64 f = r->t - n0, fp = f * FRAC_P, y = 0;
		int p = (int)fp, j;
		f32 w = (f32)(fp - p);
		/* inputs n0 - FRAC_T + 1 .. n0 + FRAC_T */
		const f32 *b = r->hist + (n0 - FRAC_T + 1) % (2 * FRAC_T);
		for (j = 0; j < 2 * FRAC_T; j++) {
			f32 g = r->g[p][2 * FRAC_T - 1 - j] * (1 - w) +
				r->g[p + 1][2 * FRAC_T - 1 - j] * w;
			y += static_cast<f64>(g) * b[j];
		}
		out[m++] = (f32)y;
		r->t += r->step;
	}
	return m;
}

struct dir {
	int in, out, rate_in, rate_out;
	int rbs_pad;            /* NET_RBS_TO: on the way to a modem at
				   8000 Hz with no analogue line, the pad
				   and the robbed bits all the same */
	int to_codec;           /* to an analogue modem's codec: 8000 Hz to
				   9600, or to 8000 with NET_ANALOG */
	int from_codec;         /* from one, to the network's 8000 Hz */
	struct frac_rs *frac;   /* NET_PHASE, NET_PPM: the 9600 Hz codec's
				   clock */
	SpeechCodec *codec;     /* NET_CODEC's, in place of the law */
	Resampler rs;
	struct rc_up rc;
	short obuf[8192];
	f32 lbuf[8192];        /* the same on the line: the hybrid's echo
				   (before A's codec clips it) */
	int on;
	long nin;               /* input samples so far */
	long t0;                /* NET_SYNC: nin at the SIGUSR1, -1 before */
	unsigned long long flow_rx, flow_tx;    /* LINE_FLOW_FD: samples
						   read and written */
};

/* NET_WAV=<file>: the line as it crosses the network (8000 Hz, after
   G.711), A -> B left and B -> A right, from the first SIGUSR2 to the
   second (interop_call: from the dial to the end of the data); the header
   is kept up to date, so the file is whole wherever it stops */
static FILE *wav;
static volatile sig_atomic_t wav_sig;   /* SIGUSR2s so far */
static short *wav_q[2];
static long wav_n[2], wav_cap[2], wav_frames;

/* the header for wav_frames frames, at the file's start (and back to its
   end) */
static void wav_header(void)
{
	unsigned char h[44];
	unsigned long data = (unsigned long)wav_frames * 4;
	static const unsigned char fmt[16] = {
		1, 0, 2, 0, 0x40, 0x1f, 0, 0,   /* PCM, 2 ch, 8000 Hz */
		0, 0x7d, 0, 0, 4, 0, 16, 0 };   /* 32000 B/s, 4, 16 bit */
	memcpy(h, "RIFF", 4);
	h[4] = (data + 36) & 255; h[5] = (data + 36) >> 8 & 255;
	h[6] = (data + 36) >> 16 & 255; h[7] = (data + 36) >> 24 & 255;
	memcpy(h + 8, "WAVEfmt ", 8);
	h[16] = 16; h[17] = h[18] = h[19] = 0;
	memcpy(h + 20, fmt, 16);
	memcpy(h + 36, "data", 4);
	h[40] = data & 255; h[41] = data >> 8 & 255;
	h[42] = data >> 16 & 255; h[43] = data >> 24 & 255;
	fseek(wav, 0, SEEK_SET);
	fwrite(h, 1, 44, wav);
	fseek(wav, 0, SEEK_END);
}

/* a network sample of one direction (ch 0: A -> B) */
static void wav_put(int ch, int v)
{
	if (!wav || wav_sig != 1)
		return;
	if (wav_n[ch] == wav_cap[ch]) {
		wav_cap[ch] = wav_cap[ch] ? 2 * wav_cap[ch] : 8192;
		wav_q[ch] = (short *)realloc(wav_q[ch],
					     wav_cap[ch] * sizeof(short));
	}
	wav_q[ch][wav_n[ch]++] = (short)v;
}

/* both directions' samples so far, side by side; at the end, the one
   behind padded with silence */
static void wav_flush(int end)
{
	long n = wav_n[0] < wav_n[1] ? wav_n[0] : wav_n[1], i;
	if (!wav)
		return;
	if (end)
		n = wav_n[0] > wav_n[1] ? wav_n[0] : wav_n[1];
	for (i = 0; i < n; i++) {
		short f[2];
		f[0] = i < wav_n[0] ? wav_q[0][i] : 0;
		f[1] = i < wav_n[1] ? wav_q[1][i] : 0;
		fwrite(f, 2, 2, wav);
	}
	wav_frames += n;
	for (i = 0; i < 2; i++) {
		long k = wav_n[i] > n ? wav_n[i] - n : 0;
		memmove(wav_q[i], wav_q[i] + n, k * sizeof(short));
		wav_n[i] = k;
	}
	if (n)
		wav_header();
	fflush(wav);
	if (end) {
		fclose(wav);
		wav = NULL;
		fprintf(stderr, "netsim: %.1f s of the line in NET_WAV\n",
			wav_frames / 8000.0);
	}
}

/* SIGUSR2: the first starts NET_WAV's recording, the second ends it */
static void on_wav(int sig)
{
	(void)sig;
	wav_sig = wav_sig + 1;
}

/* NET_MOH=ack[:<T1 code>]@<s> or nack@<s>: a V.92 analogue modem's answer
   to the digital modem's modem-on-hold request (9.10.2.1/V.92), for the
   modems we test with do not give one.  Once B's tone B (1200 Hz) has
   been there 50 ms, s seconds or more into the line (phase 2 has tone B
   too; before A answers it with a retrain's
   tone A, from about 160 ms on), A is cut off both ways and this sends
   its tone A for 150 ms, then MHack (T1 code, Table 33/V.92; 1 = 10 s by
   default) or MHnack, repeated, until B is silent 200 ms (on hold) or
   sends ANSam (2100 Hz, its fast reconnect after an MHnack); then
   silence, and A gets the line back with B's ANSam. */
struct Moh {
	int moh_mode;           /* 0 off, 1 MHack, 2 MHnack */
	f32 moh_at;
	int moh_t1 = 1;
	int moh_st;             /* 0 watching, 1 answering, 2 silent,
				   3 done */
	int moh_tone, moh_quiet, moh_ans, moh_blk;
	f32 moh_e, moh_g1200[3], moh_g2100[3];
	QamTx moh_tx;
	unsigned char moh_bits[40];
	int moh_pos, moh_n;
	long moh_syms;
	f32 moh_sym = 1;

	/* the answer and when; ra: A's rate */
	void moh_init(const char *e, int ra)
	{
		moh_mode = !strncmp(e, "ack", 3) ? 1 :
			!strncmp(e, "nack", 4) ? 2 : 0;
		if (moh_mode == 1 && e[3] == ':')
			moh_t1 = atoi(e + 4) & 15;
		if (strchr(e, '@'))
			moh_at = atof(strchr(e, '@') + 1);
		/* A's INFO modulation: 600 baud DPSK at 2400 Hz (the
		   analogue modem answers in phase 2), at INFO's level */
		moh_tx.init(ra, 2400, 600, 0.5f, 4, 1, 2988 * 1.41421f);
	}
	/* A cut off both ways: it is answering, or on hold */
	bool moh_cut() const { return moh_st == 1 || moh_st == 2; }
	/* A's next sample while cut off (a_out: A -> B) */
	short moh_sample(int a_out)
	{
		return a_out && moh_st == 1 ?
			(short)lrintf(moh_tx.sample([this] {
				return moh_symbol();
			})) : 0;
	}

	/* moh_tx's next symbol: 90 (150 ms) of tone A, then moh_make's
	   bits as phase reversals, round and round */
	cplx moh_symbol()
	{
		cplx z = { 0, 0 };
		/* 150 ms of the tone (90 symbols), then the sequence,
		   repeated */
		if (moh_syms++ >= 90) {
			if (moh_pos == moh_n)
				moh_pos = 0;
			if (moh_bits[moh_pos++])
				moh_sym = -moh_sym;
		}
		z.re = moh_sym;
		return z;
	}

	/* Table 32/V.92: fill, frame sync, the signal and its information
	   (first bit first in time), the CRC of 10.1.2.3.2/V.34, fill */
	void moh_make(int sig, int info)
	{
		int i;
		moh_n = 0;
		for (i = 0; i < 4; i++)
			moh_bits[moh_n++] = 1;
		for (i = 7; i >= 0; i--)
			moh_bits[moh_n++] = (0x72 >> i) & 1;
		for (i = 3; i >= 0; i--)
			moh_bits[moh_n++] = (sig >> i) & 1;
		for (i = 3; i >= 0; i--)
			moh_bits[moh_n++] = (info >> i) & 1;
		unsigned crc = v34_crc_bits(moh_bits + 12, moh_n - 12, 0xFFFF);
		for (i = 15; i >= 0; i--)
			moh_bits[moh_n++] = (crc >> i) & 1;
		for (i = 0; i < 4; i++)
			moh_bits[moh_n++] = 1;
		moh_pos = 0;
	}

	/* a Goertzel step at f; g: s1, s2, coefficient */
	static void moh_goertzel(f32 *g, f32 x)
	{
		f32 s0 = x + g[2] * g[0] - g[1];
		g[1] = g[0];
		g[0] = s0;
	}

	/* the power at the Goertzel's frequency over its block; s1, s2
	   reset */
	static f32 moh_power(f32 *g)
	{
		f32 p = g[0] * g[0] + g[1] * g[1] - g[2] * g[0] * g[1];
		g[0] = g[1] = 0;
		return p;
	}

	/* B's signal, on its way to A: what it does about the request */
	void moh_watch(f32 x, int rate, f32 t)
	{
		if (t < moh_at)
			return;
		int n = rate / 100;     /* 10 ms blocks */
		if (!moh_g1200[2]) {
			moh_g1200[2] = 2 * cosf(2 * (f32)M_PI * 1200 / rate);
			moh_g2100[2] = 2 * cosf(2 * (f32)M_PI * 2100 / rate);
		}
		moh_e += x * x;
		moh_goertzel(moh_g1200, x);
		moh_goertzel(moh_g2100, x);
		if (++moh_blk < n)
			return;
		/* the share of the block's energy at the tone */
		f32 e = moh_e, t1200 = 2 * moh_power(moh_g1200) / n,
			t2100 = 2 * moh_power(moh_g2100) / n;
		moh_blk = 0;
		moh_e = 0;
		moh_tone = e > n * 1e4f && t1200 > 0.6f * e ? moh_tone + 1 : 0;
		moh_ans = e > n * 1e4f && t2100 > 0.6f * e ? moh_ans + 1 : 0;
		moh_quiet = e < n * 1e3f ? moh_quiet + 1 : 0;
		if (moh_st == 0 && moh_tone >= 5) {
			moh_st = 1;
			moh_syms = 0;
			moh_sym = 1;
			moh_make(moh_mode == 1 ? 0x5 : 0x7,
				 moh_mode == 1 ? moh_t1 : 0x7);
			fprintf(stderr, "netsim: modem-on-hold request: %s\n",
				moh_mode == 1 ? "MHack" : "MHnack");
		} else if (moh_st == 1 && moh_quiet >= 20) {
			moh_st = 2;
			fprintf(stderr, "netsim: on hold\n");
		} else if ((moh_st == 1 || moh_st == 2) && moh_ans >= 5) {
			moh_st = 3;
			fprintf(stderr, "netsim: ANSam: the line back to A\n");
		}
	}
};

/* NET_RING=<country>, NET_HOOK_A, NET_HOOK_B, NET_RING_DELAY,
   NET_DIAL_TIMEOUT: the call put through as the country's exchange puts
   it (above) */
struct Ring {
	const tones::Country *ring_c = nullptr;
	int ring_fd[2] = { -1, -1 };    /* A's hook, B's */
	bool ring_off[2] = {};          /* off hook */
	enum { IDLE, DIAL_TONE, DIALLING, RINGING, ANSWERED, BUSY,
	       CONGESTION } ring_st = IDLE;
	bool ring_busy = false;         /* NET_BUSY: B's line busy */
	bool ring_congestion = false;   /* NET_CONGESTION: no way to it */
	f64 ring_delay = 2;          /* s from the last digit to ringing */
	f64 ring_timeout = 4;        /* s of dial tone with no digit */
	f64 ring_now = 0;            /* s: A -> B's samples out */
	f64 ring_at = 0;             /* the state's start */
	f64 ring_digit_at = 0;       /* the last digit's (or pulse's) */
	f64 ring_a_on = -1;          /* since when A is on hook (its
					   dial pulses and flashes, shorter
					   than 0.5 s, end no call) */
	int ring_pulses = 0;            /* of the digit being pulsed */
	std::string ring_number;        /* the digits dialled */
	DtmfDetect ring_dtmf;           /* on A's samples */
	long ring_n[2] = {};            /* samples out, each direction */

	/* from the environment, A's rate ra; false (said) if the country
	   is none */
	bool ring_init(int ra)
	{
		const char *c = getenv("NET_RING");
		if (!c)
			return true;
		ring_c = tones::find(c);
		if (!ring_c) {
			fprintf(stderr, "netsim: NET_RING=%s: no such country "
				"(tones.cpp)\n", c);
			return false;
		}
		const char *h[2] = { getenv("NET_HOOK_A"), getenv("NET_HOOK_B") };
		for (int k = 0; k < 2; k++)
			if (h[k]) {
				ring_fd[k] = atoi(h[k]);
				fcntl(ring_fd[k], F_SETFL,
				      fcntl(ring_fd[k], F_GETFL) | O_NONBLOCK);
			}
		if (getenv("NET_RING_DELAY"))
			ring_delay = atof(getenv("NET_RING_DELAY"));
		if (getenv("NET_DIAL_TIMEOUT"))
			ring_timeout = atof(getenv("NET_DIAL_TIMEOUT"));
		ring_busy = getenv("NET_BUSY") && atoi(getenv("NET_BUSY"));
		ring_congestion = getenv("NET_CONGESTION") &&
			atoi(getenv("NET_CONGESTION"));
		ring_dtmf.init(ra);
		char r[64], d[64], b[64], g[64];
		fprintf(stderr, "netsim: the line as in %s: dial tone %s, "
			"ringing tone %s, ring signal %d Hz, busy tone %s, "
			"congestion tone %s%s\n", ring_c->name,
			tone_name(ring_c->dial, d, sizeof(d)),
			tone_name(ring_c->ringing, r, sizeof(r)),
			ring_c->ring_hz, tone_name(ring_c->busy, b, sizeof(b)),
			tone_name(ring_c->congestion, g, sizeof(g)),
			ring_congestion ? " (congested)" : ring_busy ?
			" (B busy)" : "");
		return true;
	}
	/* "425 Hz", "350 + 440 Hz", "400 x 25 Hz", "... in a cadence" */
	static const char *tone_name(const tones::Tone &t, char *b, size_t n)
	{
		int k = snprintf(b, n, "%d", t.f1);
		if (t.f2)
			k += snprintf(b + k, n - k, " + %d", t.f2);
		else if (t.mod > 0)
			k += snprintf(b + k, n - k, " x %g", t.mod);
		snprintf(b + k, n - k, " Hz%s", t.n ? " in a cadence" : "");
		return b;
	}
	/* the state to s from now on */
	void ring_to(int s)
	{
		static const char *const name[] = { "idle", "dial tone",
			"dialling", "ringing", "answered", "busy",
			"congestion" };
		if (s == ring_st)
			return;
		char what[96] = "";
		if (s == RINGING || s == BUSY || s == CONGESTION)
			snprintf(what, sizeof(what), " (dialled %s)",
				 ring_number.empty() ? "nothing" :
				 ring_number.c_str());
		else if (s == ANSWERED && ring_st == RINGING)
			snprintf(what, sizeof(what), " after %.1f s of ringing",
				 ring_now - ring_at);
		fprintf(stderr, "netsim: %.2f s: %s%s\n", ring_now, name[s],
			what);
		if (s == IDLE || s == DIAL_TONE) {
			ring_number.clear();
			ring_pulses = 0;
		}
		ring_st = (decltype(ring_st))s;
		ring_at = ring_now;
	}
	/* a digit (or a dial pulse) at ring_now: the dial tone over */
	void ring_digit(char c)
	{
		if (ring_st != DIAL_TONE && ring_st != DIALLING)
			return;
		if (c)
			ring_number += c;
		ring_digit_at = ring_now;
		ring_to(DIALLING);
	}
	/* the hooks' news, and the call's state at ring_now */
	void ring_poll()
	{
		bool was = ring_off[0];
		for (int k = 0; k < 2; k++) {
			char b[64];
			ssize_t n;
			while (ring_fd[k] >= 0 &&
			       (n = read(ring_fd[k], b, sizeof(b))) > 0)
				ring_off[k] = b[n - 1] == '1';
		}
		/* A's breaks: under 0.5 s a dial pulse, a digit their count
		   (10 for 0) once 0.3 s go by without one */
		if (!ring_off[0] && was)
			ring_a_on = ring_now;
		if (ring_off[0] && !was && ring_a_on >= 0) {
			if (ring_now - ring_a_on < 0.5 &&
			    (ring_st == DIAL_TONE || ring_st == DIALLING)) {
				ring_pulses++;
				ring_digit(0);
			}
			ring_a_on = -1;
		}
		if (ring_pulses && ring_off[0] &&
		    ring_now - ring_digit_at >= 0.3) {
			ring_number += (char)('0' + ring_pulses % 10);
			ring_pulses = 0;
		}
		if (!ring_off[0] && ring_a_on < 0)
			ring_a_on = ring_now;
		if (!ring_off[0] && ring_now - ring_a_on >= 0.5)
			ring_to(IDLE);
		else if (ring_off[0] && ring_st == IDLE)
			ring_to(DIAL_TONE);
		/* the number: the call rings B, or B's line is busy (off hook,
		   or NET_BUSY), or the network is (NET_CONGESTION) */
		if ((ring_st == DIAL_TONE && ring_now - ring_at >= ring_timeout) ||
		    (ring_st == DIALLING && !ring_pulses &&
		     ring_now - ring_digit_at >= ring_delay))
			ring_to(ring_congestion ? CONGESTION :
				ring_busy || ring_off[1] ? BUSY : RINGING);
		if (ring_st == RINGING && ring_off[1])
			ring_to(ANSWERED);
	}
	/* A's samples in (before the network): its DTMF digits */
	void ring_listen(const short *s, int n)
	{
		if (ring_st != DIAL_TONE && ring_st != DIALLING)
			return;
		for (int i = 0; i < n; i++)
			if (ring_dtmf.sample(s[i]) == DtmfDetect::ON)
				ring_digit(ring_dtmf.digit);
	}
	/* a sample of tone t, at t s of it, peak level a */
	static short ring_tone(const tones::Tone &c, f64 t, f64 a)
	{
		if (!tones::on_at(c, t))
			return 0;
		f64 x = sin(2 * M_PI * c.f1 * t);
		if (c.f2)
			x = (x + sin(2 * M_PI * c.f2 * t)) / 2;
		if (c.mod > 0)
			x *= 0.6 + 0.4 * sin(2 * M_PI * c.mod * t);
		return (short)lrint(a * x);
	}
	/* the ring signal at t s of it, on B's line on hook */
	short ring_signal(f64 t) const
	{
		if (!tones::on_at(ring_c->ringing, t))
			return 0;
		return (short)lrint(24000 * sin(2 * M_PI * ring_c->ring_hz * t));
	}
	/* a direction's n samples out (to B: a_out) at rate: the line's
	   until the call is answered */
	void ring_line(short *s, int n, int a_out, int rate)
	{
		int k = a_out ? 0 : 1;
		for (int i = 0; i < n; i++) {
			f64 t = (f64)ring_n[k]++ / rate;
			if (a_out) {
				ring_now = t;
				if ((i & 63) == 0)
					ring_poll();
			}
			if (ring_st == ANSWERED)
				continue;
			f64 r = t - ring_at;
			if (a_out)
				s[i] = ring_st == RINGING && !ring_off[1] ?
					ring_signal(r) : 0;
			else
				s[i] = ring_st == DIAL_TONE ?
					ring_tone(ring_c->dial, r, 5000) :
					ring_st == RINGING ?
					ring_tone(ring_c->ringing, r, 5000) :
					ring_st == BUSY ?
					ring_tone(ring_c->busy, r, 5000) :
					ring_st == CONGESTION ?
					ring_tone(ring_c->congestion, r, 5000) : 0;
		}
	}
};

/* the network: the law (alaw) or a speech codec (NET_CODEC), the far
   codec of a 9600 Hz modem and the gains on the way (NET_PLAIN, NET_GAIN,
   NET_GAIN_UP), the impairments */
struct Net : Drop, Slip, Step, Noise, Loop, Echo, Moh, Ring {
	int plain;      /* NET_PLAIN=1: 8000 -> 9600 Hz with the short
			   resampler of dsp_util, not the raised cosine (the
			   law still on the 8000 Hz samples) */
	f32 gain = 1;
	f32 loss = 1;         /* NET_LOSS: each direction's samples, before
				   the noise and the rest */
	f32 gain_up = 1;      /* NET_GAIN_UP: on the way up from a 9600 Hz
				   modem */
	long clipped;           /* samples at the far codec */
	const char *codec_spec = nullptr;       /* NET_CODEC */
	f64 codec_loss = 0;                  /* NET_CODEC_LOSS, percent */
	unsigned codec_seed = 1;                /* NET_CODEC_SEED */
	f64 pad = 1;         /* NET_PAD: the digital loss, a factor */
	int rbs = 0;            /* NET_RBS: the robbed positions mod 6 */
	Echo echo_b;            /* NET_ECHO_B: the hybrid at B's line */
	/* (line_impair.h) NET_FREQ and NET_JITTER, A's to B and B's to A;
	   NET_IMPULSE and NET_HUM, and their directions (0 both, 1 A's to B
	   only, 2 B's to A) */
	impair::Carrier carrier[2];
	impair::Impulse impulse;
	impair::Hum hum;
	impair::Tones tones;
	int impulse_dir = 0, hum_dir = 0, tones_dir = 0;
	/* NET_PHASE_HIT: its time (s, NET_SYNC's) and degrees, done */
	f64 hit_at = -1, hit_deg = 0;
	bool hit_done[2] = { false, false };

	/* NET_..._DIR's value e: 1 ab, 2 ba, 0 both */
	static int dir_of(const char *e)
	{
		return !e ? 0 : !strcmp(e, "ab") ? 1 : !strcmp(e, "ba") ? 2 : 0;
	}
	/* the analogue impairments from the environment (NET_FREQ,
	   NET_JITTER, NET_IMPULSE, NET_HUM, NET_ECHO_B); ra, rb: the modems'
	   rates; false with a message if one is not as it must be */
	bool analog_init(int ra, int rb)
	{
		/* the line's rate: 8000 Hz between a 9600 Hz modem's codec
		   and the other modem */
		int rate = ra < rb ? ra : rb;
		f64 hz[2] = { 0, 0 }, deg = 0, jhz = 0;
		if (getenv("NET_FREQ") &&
		    sscanf(getenv("NET_FREQ"), "%lf:%lf", &hz[0], &hz[1]) == 1)
			hz[1] = hz[0];
		if (getenv("NET_JITTER") &&
		    sscanf(getenv("NET_JITTER"), "%lf:%lf", &deg, &jhz) != 2) {
			fprintf(stderr, "netsim: NET_JITTER=<degrees>:<Hz>\n");
			return false;
		}
		for (int k = 0; k < 2; k++)
			carrier[k].init(hz[k], deg, jhz, rate);
		if (getenv("NET_IMPULSE") && !impulse.init(getenv("NET_IMPULSE"))) {
			fprintf(stderr, "netsim: NET_IMPULSE=<at s>:<peak>"
				"[:<ms>[:<every s>]]\n");
			return false;
		}
		if (getenv("NET_HUM") && !hum.init(getenv("NET_HUM"))) {
			fprintf(stderr, "netsim: NET_HUM=<rms>[:<Hz>]\n");
			return false;
		}
		if (getenv("NET_TONE") && !tones.init(getenv("NET_TONE"))) {
			fprintf(stderr, "netsim: NET_TONE=<rms>:<Hz>[:<to Hz>"
				"[:<at s>[:<for s>]]][,...]\n");
			return false;
		}
		tones_dir = dir_of(getenv("NET_TONE_DIR"));
		if (getenv("NET_PHASE_HIT")) {
			if (sscanf(getenv("NET_PHASE_HIT"), "%lf:%lf", &hit_at,
				   &hit_deg) != 2) {
				fprintf(stderr, "netsim: NET_PHASE_HIT=<at s>:"
					"<degrees>\n");
				return false;
			}
			for (int k = 0; k < 2; k++)
				carrier[k].keep_on();
		}
		impulse_dir = dir_of(getenv("NET_IMPULSE_DIR"));
		hum_dir = dir_of(getenv("NET_HUM_DIR"));
		if (getenv("NET_ECHO_B")) {
			echo_b.echo_init(getenv("NET_ECHO_B"), rb);
			echo_b.echo_who = 'B';
		}
		return true;
	}
	/* NET_HUM, NET_IMPULSE and NET_TONE on a direction (A's to B:
	   a_out): their sum at abs s of the line (the hum) and at t s by
	   NET_SYNC's time (the impulses, the tones) */
	f32 analog_add(int a_out, f64 abs, f64 t) const
	{
		int dir = a_out ? 1 : 2;
		f32 x = 0;
		if (hum.on() && (!hum_dir || hum_dir == dir))
			x += hum.at(abs);
		if (impulse.on() && (!impulse_dir || impulse_dir == dir))
			x += impulse.at(t);
		if (tones.on() && (!tones_dir || tones_dir == dir))
			x += tones.at(t);
		return x;
	}
	/* a linear sample of the line through its direction's carrier
	   system (A's to B: a_out), in the 16 bits */
	int carried(int a_out, int x)
	{
		impair::Carrier &c = carrier[a_out ? 0 : 1];
		if (!c.on())
			return x;
		long y = lrintf(c.run((f32)x));
		return (int)(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
	}
	/* from the environment; ra: A's rate */
	void init(int ra)
	{
		plain = getenv("NET_PLAIN") != NULL;
		codec_spec = getenv("NET_CODEC");
		if (getenv("NET_CODEC_LOSS"))
			codec_loss = atof(getenv("NET_CODEC_LOSS"));
		if (getenv("NET_CODEC_SEED"))
			codec_seed = (unsigned)atoi(getenv("NET_CODEC_SEED"));
		if (getenv("NET_GAIN"))
			gain = atof(getenv("NET_GAIN"));
		if (getenv("NET_GAIN_UP"))
			gain_up = atof(getenv("NET_GAIN_UP"));
		if (getenv("NET_LOSS"))
			loss = pow(10, -atof(getenv("NET_LOSS")) / 20);
		if (getenv("NET_PAD"))
			pad = pow(10, -atof(getenv("NET_PAD")) / 20);
		if (getenv("NET_RBS"))
			rbs = (int)strtol(getenv("NET_RBS"), NULL, 0) & 63;
		if (getenv("NET_DROP"))
			drop_init(getenv("NET_DROP"));
		if (getenv("NET_SLIP"))
			slip_init(getenv("NET_SLIP"));
		noise_init();
		if (getenv("NET_LOOP"))
			loop_init(atof(getenv("NET_LOOP")));
		if (getenv("NET_MOH"))
			moh_init(getenv("NET_MOH"), ra);
		if (getenv("NET_STEP"))
			step_init(getenv("NET_STEP"));
		if (getenv("NET_ECHO"))
			echo_init(getenv("NET_ECHO"), ra);
	}
	/* an 8000 Hz sample across the network: through the law, or the
	   speech codec */
	static int line_sample(struct dir *d, int x)
	{
		return d->codec ? d->codec->sample(x) : g711_line(x);
	}
	/* a code on its way to an analogue line's codec (sample n of the
	   direction): the pad, then the robbed bit */
	int digital(int s, long n) const
	{
		if (pad != 1)
			s = g711_line((int)lrint(s * pad));
		if (rbs & (1 << (n % 6)))
			s = g711::decode(alaw, g711::encode(alaw, s) | 1);
		return s;
	}
	int run(struct dir *d, int a_out, int a_in);
};

static Net net;
static SpeechCodec codecs[2];

/* samples of one direction: to 8000 Hz G.711 and on */
int Net::run(struct dir *d, int a_out, int a_in)
{
	short ibuf[2048];
	f32 noise;
	int n = read(d->in, ibuf, sizeof(ibuf)), i, k, m, o = 0;
	f32 y[3];
	if (n <= 0)
		return n == 0 || errno != EINTR ? -1 : 0;
	n /= 2;
	d->flow_rx += (unsigned long long)n;
	if (ring_c && a_out)
		ring_listen(ibuf, n);
	for (i = 0; i < n; i++) {
		f32 t = (f32)d->nin++ / d->rate_in;
		/* (the same times with all their digits, for the hum and the
		   impulses) */
		f64 t_abs = (f64)(d->nin - 1) / d->rate_in, t_sync = t_abs;
		if (sync_on) {
			if (synced && d->t0 < 0)
				d->t0 = d->nin;
			t = d->t0 < 0 ? -1e9f : (f32)(d->nin - d->t0) /
				d->rate_in;
			t_sync = d->t0 < 0 ? -1e9 : (f64)(d->nin - d->t0) /
				d->rate_in;
		}
		if (drop_on(t, a_in))
			ibuf[i] = 0;
		/* NET_MOH: A cut off, both ways, while it answers */
		if (moh_mode && a_in)
			moh_watch(ibuf[i], d->rate_in, t);
		if (moh_cut())
			ibuf[i] = moh_sample(a_out);
		ibuf[i] = step(ibuf[i], t);
		/* the noise of an analogue line: on a 8000 Hz G.711
		   signal on its way to a 9600 Hz modem it comes after the
		   codec (below), not on the codes */
		if (loss != 1)
			ibuf[i] = (short)lrintf(ibuf[i] * loss);
		int is_noisy = noisy(t);
		noise = noise_level(t, is_noisy, a_out);
		if (noise && is_noisy && noise_quiet_ms > 0)
			noise_quiet(ibuf[i], t, d->rate_in);
		if (noise && (noise_dir == 3 || !d->to_codec)) {
			f64 x = ibuf[i] + noise * noise_gauss();
			ibuf[i] = (short)(x > 32767 ? 32767 : x < -32768 ?
					  -32768 : lrint(x));
		}
		/* NET_HUM and NET_IMPULSE come where the noise does */
		bool extra = hum.on() || impulse.on() || tones.on();
		/* NET_PHASE_HIT: once, each direction */
		if (hit_at >= 0 && !hit_done[a_out] && t_sync >= hit_at) {
			hit_done[a_out] = true;
			carrier[a_out ? 0 : 1].hit(hit_deg);
		}
		if (extra && !d->to_codec) {
			f64 x = ibuf[i] + analog_add(a_out, t_abs, t_sync);
			ibuf[i] = (short)(x > 32767 ? 32767 : x < -32768 ?
					  -32768 : lrint(x));
		}
		/* A sends its sample k as it receives its sample k: the
		   hybrid's echo comes in A's own sample clock */
		if (a_out && echo_g)
			ibuf[i] = echo_add(ibuf[i]);
		if (a_out)
			echo_r++;
		/* (and B's, NET_ECHO_B) */
		if (a_in && echo_b.echo_g)
			ibuf[i] = echo_b.echo_add(ibuf[i]);
		if (a_in)
			echo_b.echo_r++;
		if (!d->to_codec && !d->from_codec) {
			/* NET_SLIP: silence put in, or this sample left
			   out */
			int skip, put = slip_run(t, a_in, &skip);
			for (; put > 0 && o < 8192; put--) {
				int z = line_sample(d, 0);
				d->lbuf[o] = (f32)z;
				d->obuf[o++] = (short)z;
				wav_put(!a_out, z);
			}
			if (skip)
				continue;
			int s = line_sample(d, carried(a_out, ibuf[i]));
			if (d->rbs_pad && !d->codec)
				s = digital(s, d->nin - 1);
			if (loop_on && a_in) {
				f32 v = loop_run((f32)s);
				d->lbuf[o] = v;
				d->obuf[o++] = (short)(v > 32767 ? 32767 :
						       v < -32768 ? -32768 : v);
			} else {
				d->lbuf[o] = (f32)s;
				d->obuf[o++] = (short)s;
			}
			wav_put(!a_out, s);
			continue;
		}
		if (d->to_codec) {
			/* the network, then the far codec (with the
			   analogue loss or gain NET_GAIN on the way): the
			   raised cosine, or NET_PLAIN's short resampler */
			int s = line_sample(d, carried(a_out, ibuf[i]));
			f32 x;
			if (!d->codec)
				s = digital(s, d->nin - 1);
			x = s * gain;
			wav_put(!a_out, s);
			m = d->frac ? frac_run(d->frac, x, y) :
				plain ? d->rs.run(x, y) : rc_run(&d->rc, x, y);
			for (k = 0; k < m; k++) {
				if (noise && noise_dir != 3)
					y[k] += noise * (f32)noise_gauss();
				if (extra)
					y[k] += analog_add(a_out, t_abs +
						(f64)k / d->rate_out, t_sync +
						(f64)k / d->rate_out);
				if ((y[k] > 32767 || y[k] < -32768) &&
				    ++clipped && !(clipped & (clipped - 1)))
					fprintf(stderr, "netsim: %ld samples "
						"clipped at the far codec\n",
						clipped);
				d->lbuf[o] = y[k];
				d->obuf[o++] = (short)(y[k] > 32767 ? 32767 :
						       y[k] < -32768 ? -32768 : y[k]);
			}
		} else {
			/* up from a 9600 Hz modem: its codec to 8000 Hz,
			   then the network */
			m = d->frac ? frac_run(d->frac, ibuf[i] * gain_up, y) :
				d->rs.run(ibuf[i] * gain_up, y);
			for (k = 0; k < m; k++) {
				d->obuf[o] = (short)line_sample(d,
					carried(a_out, (int)lrintf(y[k])));
				d->lbuf[o] = d->obuf[o];
				wav_put(!a_out, d->obuf[o]);
				o++;
			}
		}
	}
	if (a_in)
		echo_received(d->lbuf, o);
	else
		echo_b.echo_received(d->lbuf, o);
	if (a_out && line_clock)
		__atomic_store_n(line_clock, (long long)d->nin * 1000000 /
				 d->rate_in, __ATOMIC_RELAXED);
	if (ring_c)
		ring_line(d->obuf, o, a_out, d->rate_out);
	if (wav)
		wav_flush(wav_sig > 1);
	for (i = 0; i < o * 2; ) {
		k = write(d->out, (char *)d->obuf + i, o * 2 - i);
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			return -1;
		i += k;
	}
	d->flow_tx += (unsigned long long)o;
	return 0;
}

/* SIGUSR1: NET_SYNC's times count from now */
static void on_sync(int sig)
{
	(void)sig;
	synced = 1;
}

/* netsim <rate a> <rate b> <law> <fds> (or netsim test: every code
   through its law and back); the two directions as their input comes;
   0 when an input ends, 1 on an error */
int main(int argc, char **argv)
{
	struct dir d[2];
	struct pollfd p[3];
	int ra, rb, k;

	if (argc == 2 && !strcmp(argv[1], "test")) {
		/* every code back to itself */
		int c, bad = 0;
		for (c = 0; c < 256; c++) {
			if (g711::lin2ulaw(g711::ulaw2lin(c)) != c)
				bad++;
			if (g711::lin2alaw(g711::alaw2lin(c)) != c)
				bad++;
		}
		printf("ulaw FE %d 80 %d, alaw D5 %d AA %d, bad %d\n",
		       g711::ulaw2lin(0xFE), g711::ulaw2lin(0x80), g711::alaw2lin(0xD5),
		       g711::alaw2lin(0xAA), bad);
		return bad != 0;
	}
	if (argc < 8) {
		fprintf(stderr, "usage: netsim <rate a> <rate b> <ulaw|alaw|l16> "
			"<a in> <a out> <b in> <b out>\n");
		return 1;
	}
	ra = atoi(argv[1]);
	rb = atoi(argv[2]);
	alaw = !strcmp(argv[3], "alaw");
	l16 = !strcmp(argv[3], "l16");
	if (getenv("NET_WAV")) {
		wav = fopen(getenv("NET_WAV"), "wb");
		if (!wav)
			perror(getenv("NET_WAV"));
		else {
			wav_header();
			signal(SIGUSR2, on_wav);
			atexit([] { wav_flush(1); });
		}
	}
	if (getenv("NET_SYNC")) {
		sync_on = 1;
		signal(SIGUSR1, on_sync);
	}
	net.init(ra);
	if (!net.analog_init(ra, rb) || !net.ring_init(ra))
		return 1;
	if (getenv("NET_CLOCK_FD")) {
		void *m = mmap(NULL, sizeof(*line_clock), PROT_READ |
			       PROT_WRITE, MAP_SHARED,
			       atoi(getenv("NET_CLOCK_FD")), 0);
		if (m == MAP_FAILED)
			perror("netsim: NET_CLOCK_FD");
		else
			line_clock = (long long *)m;
	}
	memset(d, 0, sizeof(d));
	if (net.codec_spec) {
		/* the speech codec, each direction its own, on the 8000 Hz
		   samples: the line (NET=8000:8000) or the far side of a
		   9600 Hz modem's codec (NET=9600:8000) */
		const char *err;
		if (ra == rb && ra != 8000) {
			fprintf(stderr, "netsim: NET_CODEC needs the line at "
				"8000 Hz (NET=8000:8000 or 9600:8000)\n");
			return 1;
		}
		for (k = 0; k < 2; k++) {
			if (codecs[k].init(net.codec_spec, net.codec_loss,
					   net.codec_seed + k, &err)) {
				fprintf(stderr, "netsim: NET_CODEC: %s\n", err);
				return 1;
			}
			d[k].codec = &codecs[k];
		}
		fprintf(stderr, "netsim: %s on the line%s\n",
			codecs[0].name(), net.codec_loss > 0 ?
			", frames erased" : "");
	}
	/* A -> B */
	d[0].in = atoi(argv[4]);
	d[0].out = atoi(argv[7]);
	d[0].rate_in = ra;
	d[0].rate_out = rb;
	/* B -> A */
	d[1].in = atoi(argv[6]);
	d[1].out = atoi(argv[5]);
	d[1].rate_in = rb;
	d[1].rate_out = ra;
	/* NET_ANALOG: A (1 or a) or B (b) an analogue modem at 8000 Hz:
	   the direction to it k_to, from it the other */
	const char *an = getenv("NET_ANALOG");
	int analog = an && (atoi(an) == 1 || *an == 'a' || *an == 'b');
	int k_to = an && *an == 'b' ? 0 : 1;
	if (analog && (ra != 8000 || rb != 8000)) {
		fprintf(stderr, "netsim: NET_ANALOG needs NET=8000:8000\n");
		return 1;
	}
	/* NET_RBS_TO=a or b: NET_PAD and NET_RBS on the codes to that
	   modem at 8000 Hz, its line digital (no codec's filter): a
	   PCM client that samples the codes as they are */
	const char *rt = getenv("NET_RBS_TO");
	for (k = 0; k < 2; k++) {
		d[k].rbs_pad = rt && (k == (*rt == 'b' ? 0 : 1));
		d[k].to_codec = d[k].rate_in == 8000 &&
			(d[k].rate_out == 9600 || (analog && k == k_to));
		d[k].from_codec = d[k].rate_out == 8000 &&
			(d[k].rate_in == 9600 || (analog && k != k_to));
		if (d[k].rate_in != d[k].rate_out &&
		    d[k].rs.init(d[k].rate_out / 1600,
				   d[k].rate_in / 1600)) {
			fprintf(stderr, "netsim: rates %d/%d\n",
				d[k].rate_in, d[k].rate_out);
			return 1;
		}
		rc_init(&d[k].rc);
		if ((d[k].to_codec || d[k].from_codec) &&
		    (getenv("NET_PHASE") || getenv("NET_PPM") || analog)) {
			/* the codec's clock: ppm fast, its samples phase
			   late (in network samples); NET_ANALOG's at 8000 Hz
			   always this way (rc_run and the resampler are
			   for 9600) */
			f64 ppm = getenv("NET_PPM") ?
				atof(getenv("NET_PPM")) : 0;
			f64 ph = getenv("NET_PHASE") ?
				atof(getenv("NET_PHASE")) : 0;
			f64 r = (analog ? 1.0 : 1.2) * (1 + ppm * 1e-6);
			int up = d[k].to_codec;
			d[k].frac = static_cast<struct frac_rs *>(
				calloc(1, sizeof(struct frac_rs)));
			frac_init(d[k].frac, up, up ? r : 1 / r,
				  up ? ph : 0, d[k].rate_in);
		}
		d[k].t0 = -1;
		p[k].fd = d[k].in;
		p[k].events = POLLIN;
	}
	/* NET_DELAY=<ms>: transport delay each way (a VoIP path's
	   packetization and jitter buffers): the streams start with it */
	if (getenv("NET_DELAY"))
		for (k = 0; k < 2; k++) {
			int n = (int)(atof(getenv("NET_DELAY")) *
				      d[k].rate_out / 1000);
			memset(d[k].obuf, 0, sizeof(d[k].obuf));
			while (n > 0) {
				int w = n < 4096 ? n : 4096;
				if (write(d[k].out, d[k].obuf, w * 2) != w * 2)
					return 1;
				d[k].flow_tx += (unsigned long long)w;
				n -= w;
			}
		}
	/* LINE_FLOW_FD (line_flow.h): the flow control of the test's driver:
	   CTS for its RTS when all that it wrote is through */
	dmd::LineFlow flow;
	flow.open();
	p[2].fd = flow.fd();
	p[2].events = POLLIN;
	p[2].revents = 0;
	for (;;) {
		if (poll(p, flow.on() ? 3 : 2, -1) < 0) {
			if (errno == EINTR)
				continue;
			return 1;
		}
		for (k = 0; k < 2; k++)
			if (p[k].revents & (POLLIN | POLLHUP))
				if (net.run(&d[k], k == 0, k == 1))
					return 0;
		if (flow.on() && (p[2].revents & (POLLIN | POLLHUP)) &&
		    !flow.take())
			return 0;
		if (flow.pending() &&
		    d[0].flow_rx >= flow.rts().line_rx[0] &&
		    d[1].flow_rx >= flow.rts().line_rx[1]) {
			dmd::LineFlow::Cts t = {};
			t.line_tx[0] = d[0].flow_tx;
			t.line_tx[1] = d[1].flow_tx;
			flow.cts(t);
		}
	}
}
