/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    v34_echo.h - the echo canceller of V.34 (dp_v34.cpp has its code),
 *                 with a near and a far part; V.32bis has it after its
 *                 own canceller, for the far echo (dp_v32.cpp)
 */

#ifndef V34_ECHO_H
#define V34_ECHO_H

#include <vector>

#include "dm_types.h"

namespace dsp {

#define EC_NEAR_LEN     256     /* 27 ms */
#define EC_FAR_LEN      256     /* 27 ms around the round trip delay */
#define EC_HIST         16384   /* up to 1.7 s of round trip delay */
#define EC_SEARCH       1024    /* samples correlated for the far echo */
#define EC_TRACK_MU     0.0f
/* the far echo's phase roll: the taps of the Hilbert transformer that
   gives our signal's quadrature (odd), and its delay */
/* the least roll (rad a sample: 0.03 Hz) that counts as one, and the
   samples of the loop after which that is decided (0.6 s) */
#define EC_ROLL_MIN     2e-5f
#define EC_ROLL_DECIDE  5760
/* the samples that the far part trains before the loop starts: the taps
   alone first (with the loop from the start, the two pull at each other
   and a short training ends worse than without the loop) */
#define EC_ROLL_WAIT    2400
/* the least roll after a training of 4800 samples only (1.5 Hz) */
#define EC_ROLL_SHORT   1e-3f
#define EC_HILB         63
#define EC_HILB_DELAY   (EC_HILB / 2)
/* hist and hq are newest first: the sample of ring index p is at
   ec_at(p), and the EC_MIRROR values after the end of the ring repeat
   its first values.  Thus the EC_NEAR_LEN, EC_FAR_LEN or EC_HILB values
   before any sample are one run of memory (dsp_kernels.h) */
#define EC_MIRROR       512

struct V34Echo {
	f32 hist[EC_HIST + EC_MIRROR], wn[EC_NEAR_LEN], wf[EC_FAR_LEN];
	/* the far echo's phase roll.  The far echo crosses the network
	   two times; when the network has carrier systems whose carriers
	   differ (a frequency offset), the echo's spectrum is moved, and
	   against our signal its phase turns all the time (ETS 300 114's
	   test line: 0.2 Hz).  Taps that stand still cannot hold it: in
	   the data, with no adaptation, the echo came back.  The far
	   part's estimate is that of our signal's analytic form (hist and
	   its quadrature hq, EC_HILB_DELAY samples late), turned by
	   roll_th; a second order loop (roll_th, roll_dth: rad, rad a
	   sample) follows the phase from the error and the estimate's
	   quadrature.  roll_hold: it does not roll, the taps alone
	   have it (roll_n: the loop's samples so far). */
	f32 hq[EC_HIST + EC_MIRROR];
	/* the taps of the quadrature filter: hilb[j] is tap 2 j (the odd
	   taps are 0) */
	f32 hilb[(EC_HILB + 1) / 2];
	f32 roll_th, roll_dth;
	s16 roll_hold;
	s32 roll_n;
	f32 rxh[EC_SEARCH];   /* received samples, for the delay search */
	f32 corr[EC_HIST], win[EC_HIST];      /* scratch of the search */
	/* the log's name for its modem (0: "v34"); set after init() */
	const char *who;
	s16 pos, rpos;
	s16 on, far_on, far_delay, trained;
	s16 judged, bypass;     /* the echo was measured; none: off */
	/* the caller: the training held for the remote's J */
	s16 waited;
	s32 n, since, filled, far_since;
	f32 mu, dbg_rx, dbg_err, dbg_tx, dbg_est;
	f32 pw_rx, pw_err;    /* in and out while training */
	f32 es;               /* the error's short term power */
	f32 pw_est;           /* the echo taken away */
	f32 pw_near, pw_far;  /* that of the near, the far part */
	s32 dt;                 /* samples frozen for the remote's signal */
	/* ls: the near part solved by least squares at the end of the
	   training (V.90's analogue modem: its PCM receiver wants more of
	   the echo away than NLMS takes in the time) on what it stored of
	   it: our samples (EC_NEAR_LEN - 1 before its first too) */
	s16 ls;
	std::vector<f32> ls_tx;
	s32 ls_n;
	/* the first row of the normal equations, their right side and the
	   line's power, added up as each sample is stored: ls_solve() then
	   has no pass over the samples in the one frame that it runs in */
	std::vector<f64> ls_r, ls_p;
	f64 ls_yy;

	void init();
	/* on, from nothing, for a training (ls_: store it for ls_solve()) */
	void start(s16 ls_);
	/* the training's step size after n samples of it at srate: fast
	   at first, also for a far part found late; and the far echo
	   looked for at its times */
	void train_step(s32 srate);
	/* the end of the training: the roll that the loop found counts,
	   or not (roll_hold); returns it in Hz at srate */
	f32 roll_decide(s32 srate);
	void search();
	f32 run(f32 tx, f32 rx);
	/* the least squares solution in place of NLMS's when it leaves
	   less: the dB it takes away, or 0 (none stored, or a far part) */
	f32 ls_solve();
	void ls_store(f32 tx, f32 rx);
	void ls_free();         /* what was stored */
};

}

#endif
