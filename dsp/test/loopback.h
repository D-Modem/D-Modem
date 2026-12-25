/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    loopback.h - two of the open data pumps back to back through a
 *    simulated line (gain, delay, white noise, a tilt, a clock offset,
 *    near and far echoes), with a fake modem core: PRBS bits both ways,
 *    the bit errors of the data phase counted (loopback.cpp)
 */
#ifndef DMODEM_LOOPBACK_H
#define DMODEM_LOOPBACK_H

#include <string>
#include <utility>
#include <vector>

#include "dm_types.h"

struct LoopbackConfig {
	int dp;                 /* the answerer's data pump (DP_ID) */
	int caller_dp = 0;      /* the caller's after the call progress, if
				   another (automode) */
	f32 snr = 40;         /* dB below the received signal */
	f32 secs = 20;
	int srate = 9600;
	f32 gain = 0.5f;      /* of the line */
	f32 ppm = 0;          /* sample clock offset, each way */
	f32 echo_db = 0;      /* < 0: each modem's own signal at its input
				   (hybrid echo, about 2 ms) */
	f32 far_db = 0;       /* < 0: the echo of the far end's hybrid */
	int far_delay = 0;      /* samples more for the far echo (VoIP) */
	int line_delay = 0;     /* samples more to the answerer (VoIP) */
	int line_delay_c = -1;  /* to the caller (< 0: line_delay) */
	bool flat = false;      /* no band limitation */
	f32 tilt = 0;         /* > 0: the loss rises with the frequency,
				   tilt + z^-1 + tilt z^-2 after the band
				   limit (linear phase; 0.3: about 8 dB
				   more at 3400 Hz than at 300 Hz) */
	f32 cut_s = 0;        /* > 0: what the pumps receive from then
				   on dropped (a call that stalls) */
	f32 hole_s = 0;       /* > 0: the answerer's input is silent */
	f32 hole_ms = 0;      /* from then on for this long (a lost
				   packet) */
	f32 hole_gain = 0;    /* the gain in it (0: silence) */
	bool ulaw = false;      /* each way through G.711 mu-law (the
				   network's PCM, its noise in step with
				   the signal), at 8000 Hz alone */
	const char *codec = nullptr;    /* a speech codec each way on the
					   line (codec_sim.h's spec, at 8000
					   Hz alone), e.g. "amr:12.2" */
	const char *dump = nullptr;     /* what each side hears: <dump>.a
					   (answerer), <dump>.c (caller) */
	/* a voice path at each side (MDMPRM_VOICE: V.61's speech), the
	   caller's first: 0 none, > 0 a tone of that many Hz into its
	   microphone, < 0 a silent microphone */
	int voice_hz[2] = { 0, 0 };
	/* S-registers both sides' pumps read, as register and value
	   (S49=1: fast connect), over the defaults */
	std::vector<std::pair<int, int>> sregs;
	/* S-registers one side's pumps read (the caller's first), over
	   sregs */
	std::vector<std::pair<int, int>> side_sregs[2];
	/* both sides' highest rate (MDMPRM_MAX_RATE, bit/s; 0: none) */
	int max_rate = 0;
	/* each side's MDMPRM_V34_AUX (AT*S1: V.34's auxiliary channel
	   asked for), the caller's first */
	int v34_aux[2] = { 0, 0 };
	/* each side's MDMPRM_QUIRKS (AT+QRK: MODEM_QUIRK_* bits), the
	   caller's first */
	int quirks[2] = { 0, 0 };
};

struct LoopbackSide {
	bool connected = false;
	f64 connect_s = 0;   /* when */
	int tx_rate = 0, rx_rate = 0;
	long received = 0;      /* bits */
	/* of them, since the CONNECT; and what rx_rate carries from the
	   CONNECT to the end (the bits kept at most) */
	long carried = 0, expected = 0;
	long checked = 0, errors = 0, resyncs = 0;
	/* the first and the last bit error, counted from the first bit
	   checked (-1: no error) */
	long first_error = -1, last_error = -1;
	/* with a voice path: whether the pump turned it on, the far end's
	   speech it played (samples), the share of its last second's
	   energy at the far end's tone (voice_hz) */
	bool voice_on = false;
	long ear = 0;
	f64 tone_share = 0;
	/* connected, CARRIED_MIN of the bits expected carried (a call
	   that stalls is no good however few errors its first bits have),
	   and a bit error rate of 1e-3 at most */
	bool ok() const;
	/* the side's result on one line, name first */
	std::string text(const char *name) const;
};

struct LoopbackResult {
	bool dp_failed = false; /* a pump ended with an error status */
	LoopbackSide side[2];   /* the caller, the answerer */
};

/* the caller from call progress on and the answerer at cfg.dp, back to
   back for cfg.secs of line time; their results */
LoopbackResult loopback_run(const LoopbackConfig &cfg);

#endif
