/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_hello.h - the V.ARC handshake (4 of docs/varc-spec-details.md):
 *                   300 bit/s DBPSK with a root raised cosine pulse,
 *                   the caller's carrier at 1200 Hz and the answerer's at
 *                   2400 Hz, HDLC frames, and the CL, MS and ACK
 *                   transaction
 *
 *    The receiver turns the line down by the carrier, filters it with
 *    the pulse, and compares each symbol with the one before.  It does
 *    not recover the symbol clock: it reads the bits at eight phases of
 *    the symbol at the same time, each with its own HDLC receiver, and
 *    takes each frame whose FCS is correct.  The handshake repeats its
 *    messages, so a frame that one phase reads is enough.
 *
 */

#ifndef DSP_VARC_HELLO_H
#define DSP_VARC_HELLO_H

#include <deque>
#include <vector>

#include "dm_types.h"
#include "varc.h"

namespace dsp {
namespace varc {

const f32 HELLO_BAUD = 300;
const f32 CALLER_HZ = 1200;
const f32 ANSWERER_HZ = 2400;

/* The transmitter: bits to the shaped carrier. */
class HelloVoice {
public:
	/* A transmitter at fs samples/s on the carrier fc Hz. */
	void init(f32 fs, f32 fc);
	/* Bits to send, after the others. */
	void bits(const std::vector<u8> &b);
	/* n flags to send, after the others. */
	void flags(s16 n);
	/* A frame (its FCS added and its bits stuffed), after the others. */
	void frame(const std::vector<u8> &octets);
	/* The bits that wait. */
	size_t waiting() const { return bits_.size(); }
	/* Send no more bits: the last pulses end. */
	void clear() { bits_.clear(); }
	/* True when no bits wait and the last pulse has ended. */
	bool silent() const { return bits_.empty() && live_ == 0; }
	/* The next sample (full scale 1). */
	f32 sample();

private:
	static const s16 SPAN = 10;     /* symbols in a pulse */
	f32 step_ = 0, turn_ = 0, pace_ = 0, into_ = 1;
	f32 past_[SPAN] = {};         /* the newest first */
	s16 live_ = 0;
	f32 sign_ = 1;
	std::deque<u8> bits_;
};

/* The receiver: the frames of the far carrier. */
class HelloEar {
public:
	/* A receiver at fs samples/s for the carrier fc Hz. */
	void init(f32 fs, f32 fc);
	/* One sample (full scale 1): true when a frame with a correct FCS
	   ends at it, and its octets without the FCS in *f. */
	bool sample(f32 x, std::vector<u8> *f);
	/* The flags received (any phase). */
	u32 flags = 0;

private:
	/* One phase's HDLC receiver. */
	struct Hdlc {
		s16 ones = 0;
		bool synced = false;
		std::vector<u8> bits;
		/* one bit: true and the frame's octets when a frame
		   ends */
		bool bit(u8 b, std::vector<u8> *f, u32 *flags);
	};
	static const s16 PHASES = 8;

	f32 fs_ = 8000, sps_ = 0;
	/* the samples in for each one filtered, and their sum so far */
	s32 down_ = 1, summed_ = 0;
	f32 sum_r_ = 0, sum_i_ = 0;
	f32 cs_ = 1, sn_ = 0, dc_ = 1, ds_ = 0;       /* the carrier */
	std::vector<f32> h_;          /* the pulse's filter */
	std::vector<f32> zr_, zi_;    /* turned down, a ring */
	std::vector<f32> yr_, yi_;    /* filtered, a ring */
	size_t at_ = 0, yat_ = 0;
	u64 n_ = 0;
	f64 next_[PHASES] = {};
	Hdlc hdlc_[PHASES];
	std::vector<u8> last_;
	u64 last_at_ = 0;
};

/* The ear for the far end's probe tones (4.2): the power of each tone
   in each tenth of a second (a whole number of cycles of each), and from
   the last three, the fit for V.ARC/QAM that the line passes. */
class ProbeEar {
public:
	/* An ear at fs samples/s. */
	void init(f32 fs);
	/* One sample (full scale 1). */
	void sample(f32 x);
	/* The fit (0 to 3) once the probe was heard whole and steady, else
	   -1. */
	s16 fit() const { return fit_; }
	/* The power of tone k (as PROBE) over the last three tenths,
	   against the two tones in the middle (dB); for the log. */
	f64 level_db(s16 k) const;

private:
	void block();

	s32 block_ = 800, in_ = 0;
	u32 blocks_ = 0;
	/* the 7 tones, then a frequency with none (0.4 of the rate), for
	   the noise */
	f64 step_[8] = {}, at_[8] = {}, re_[8] = {}, im_[8] = {};
	/* the power of each in each of the last three tenths */
	f64 last_[3][8] = {};
	s16 fit_ = -1;
};

/* The transaction of one end (4.6). */
class Hello {
public:
	enum State { RUNNING, DONE, FAILED };

	/* The handshake of the caller (caller) or the answerer at fs
	   samples/s, with the capabilities own. */
	void init(bool caller, f32 fs, const Caps &own);
	/* One sample in (full scale 1), one out. */
	f32 sample(f32 x);
	/* (see State) */
	State state() const { return state_; }
	/* The selected mode (when DONE), and the far capabilities. */
	u8 selected() const { return sel_; }
	/* (see selected()) */
	const Caps &far() const { return far_; }
	/* A line for the log when something occurs (empty: none). */
	const char *why() const { return why_; }
	/* The fit that this end asks for (own capabilities), and the ear
	   of the far probe (for the log). */
	u8 own_fit() const { return own_.fit; }
	/* (see own_fit()) */
	const ProbeEar &probe() const { return probe_ear_; }
	/* True if this end measured the far end's probe (else it took fit
	   0 without it). */
	bool probed() const { return measuring_ && probe_ear_.fit() >= 0; }

private:
	enum Stage { ZEROS, FLAGS, CL, MS, REPLY, CLOSING };
	void received(const std::vector<u8> &m);

	bool caller_ = false;
	f32 fs_ = 8000;
	Caps own_, far_;
	bool have_far_ = false;
	u8 sel_ = NO_MODE;
	bool refused_ = false;
	Stage stage_ = ZEROS;
	State state_ = RUNNING;
	HelloVoice voice_;
	HelloEar ear_;
	u64 n_ = 0, since_ = 0;
	f32 probe_[7] = {};
	bool probe_on_ = true;
	/* V.ARC/QAM on a narrow line: the far end's probe measured before
	   this end's capabilities go (4.2); ready_ when they can */
	ProbeEar probe_ear_;
	bool measuring_ = false, ready_ = true;
	u64 carrier_at_ = 0;
	const char *why_ = "";
};

/* The handshake's carrier for the rest of a call in a modulated mode
   (4.7): an ear for the far carrier and a voice on this end's own, for
   SLOWED and AGAIN. */
class Watch {
public:
	/* What the far end said. */
	enum Said { NOTHING, SLOWED, AGAIN };

	/* The watch of the caller or the answerer, at fs samples/s. */
	void init(bool caller, f32 fs);
	/* One sample from the line: what the far end said, if a message
	   ends at it (the new speed of SLOWED in *speed). */
	Said hear(f32 x, u8 *speed);
	/* Say SLOWED with speed: three times, about 0.6 s. */
	void tell(u8 speed);
	/* Say AGAIN: three times. */
	void tell_again();
	/* True while a message is said. */
	bool saying() const { return !voice_.silent(); }
	/* The next sample of what is said; 0 when nothing is. */
	f32 say() { return voice_.silent() ? 0 : voice_.sample(); }

private:
	void three(const std::vector<u8> &m);

	HelloEar ear_;
	HelloVoice voice_;
};

/* The turns of a sound card on one pair of wires (4.8), after the
   handshake and before the mode: the caller sends alone, then the
   answerer, then the two send together.  BinModem learns its echo in
   its own turn; D-Modem has no echo canceller and keeps to the turns so
   that BinModem can.  The end is muted while it is not its turn. */
class Turns {
public:
	/* The steps of the turns. */
	enum Step { QUIET, MINE, THEIRS, BOTH };

	/* The turns of the caller or the answerer, at fs samples/s, after a
	   handshake whose far signal had the mean power spoke. */
	void init(bool caller, f64 fs, f64 spoke);
	/* One sample from the line: the step after it. */
	Step hear(f64 x);
	/* The step now. */
	Step step() const { return step_; }
	/* True while this end must not send. */
	bool muted() const { return step_ != MINE && step_ != BOTH; }
	/* True if the far end was heard in its turn. */
	bool heard_far() const { return heard_; }

private:
	void to(Step s);

	bool caller_ = false;
	f64 fs_ = 8000;
	Step step_ = BOTH;
	f64 spoke_ = 0, loud_ = 0, floor_ = 0, level_ = 0;
	/* samples: in this step, still or gone, left of a turn */
	f64 waited_ = 0, still_ = 0, left_ = 0;
	bool armed_ = false, heard_ = false;
};

} // namespace varc
} // namespace dsp

#endif /* DSP_VARC_HELLO_H */
