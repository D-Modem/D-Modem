/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    drop_hold.h - the receivers' hold through a short drop of the line
 *                  signal in data: a lost packet over VoIP (20 to 60 ms
 *                  of silence or of a much lower level).
 *
 *    The decisions on the silence are not data.  Decision directed
 *    loops (the carrier PLL, a normalized LMS equalizer, whose step
 *    grows as the input falls, the AGC and the timing loop) that adapt
 *    on them move far from their solution, and a pump that watches its
 *    mse starts a retrain for a drop it can go through.  While a
 *    DropHold says "hold", the receiver does not adapt, and the pump
 *    does not count the drop's errors as a loss of equalization.
 *
 *    DropHold decides from two powers that the pump gives (V.22 bis:
 *    its matched filter's).  LevelDropHold measures the two powers
 *    itself, from the line samples (the QAM pumps, the fax receiver).
 *    Both are plain data: init() sets them up, also in a pump that is
 *    created zeroed.
 *
 */

#ifndef DSP_DROP_HOLD_H
#define DSP_DROP_HOLD_H

#include "dm_types.h"
#include "dsp.h"

namespace dsp {

/* the defaults: a drop is a power 10 dB below the line signal's, for
   DROP_MAX_MS at most (longer is no lost packet: the signal is gone, or
   the line's level fell), and the hold goes on for DROP_HOLD_MS after
   the signal is back (the receive filter and the equalizer's delay line
   are full of it again) */
#define DROP_LEVEL   0.1f
#define DROP_MAX_MS  60
#define DROP_HOLD_MS 30

class DropHold {
public:
	/* srate: samples a second; level: the part of the line signal's
	   power below which a drop starts; max_ms, hold_ms: see above */
	void init(s32 srate, f32 level = DROP_LEVEL,
		  s32 max_ms = DROP_MAX_MS, s32 hold_ms = DROP_HOLD_MS)
	{
		level_ = level;
		max_ = ms2samples(max_ms, srate);
		hold_ = ms2samples(hold_ms, srate);
		reset();
	}
	/* no drop and no hold */
	void reset()
	{
		low_ = left_ = 0;
		over_ = false;
	}
	/* one sample: fast, the power now (a time constant of about 2 ms),
	   and ref, the line signal's.  Returns whether the receiver holds.
	   over() is true for a sample in a drop longer than max_ms: the
	   caller then takes fast as its new ref */
	bool run(f32 fast, f32 ref)
	{
		over_ = false;
		if (fast >= level_ * ref) {
			low_ = 0;
			if (left_ > 0)
				left_--;
			return left_ > 0;
		}
		if (low_ < max_) {
			low_++;
			left_ = hold_;
			return true;
		}
		left_ = 0;
		over_ = true;
		return false;
	}
	/* (see run()) */
	bool over() const { return over_; }

protected:
	f32 level_;

private:
	s32 max_, hold_;
	s32 low_;               /* samples of the drop so far */
	s32 left_;              /* samples of the hold still to go */
	bool over_;
};

/* a DropHold with its own powers, from the line samples: the power now
   (2 ms) and the line signal's.  The line signal's follows in 100 ms,
   not while the power is low (a drop) and not while it is more than
   3 dB higher (a burst of noise, whose end is no drop, or a step up in
   the level: a lost packet's silence is still far below the old
   level) */
class LevelDropHold : public DropHold {
public:
	/* see DropHold::init(); the powers from nothing */
	void init(s32 srate, f32 level = DROP_LEVEL,
		  s32 max_ms = DROP_MAX_MS, s32 hold_ms = DROP_HOLD_MS)
	{
		DropHold::init(srate, level, max_ms, hold_ms);
		fast_a_ = 1000.0f / (2.0f * srate);
		ref_a_ = 1000.0f / (100.0f * srate);
		fast_ = ref_ = 0;
	}
	/* one line sample x; watch: in data (else the powers only follow
	   the line, and there is no hold).  Returns whether the receiver
	   holds */
	bool run(f32 x, bool watch)
	{
		const f32 p = x * x;
		fast_ += (p - fast_) * fast_a_;
		if (!watch) {
			DropHold::reset();
			ref_ += (p - ref_) * ref_a_;
			return false;
		}
		const bool hold = DropHold::run(fast_, ref_);
		if (over())
			ref_ = fast_;
		else if (fast_ >= level_ * ref_ && fast_ <= 2 * ref_)
			ref_ += (p - ref_) * ref_a_;
		return hold;
	}

private:
	f32 fast_a_, ref_a_;
	f32 fast_, ref_;
};

} // namespace dsp

#endif
