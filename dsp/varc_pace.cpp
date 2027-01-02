/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_pace.cpp - a V.ARC mode at a rate other than the line's
 *                    (varc_pace.h, docs/varc-spec-details.md, 11.8)
 *
 */

#include "varc_pace.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <tuple>

#include "dsp_kernels.h"

namespace dsp {
namespace varc {

/* the resampler: input samples that the kernel reaches each side at the
   input's half rate, the places between two inputs, its window */
static const s32 REACH = 72;
static const s32 PHASES = 256;
static const f64 BETA = 7.0;

/* I0, the modified Bessel function of order 0 */
static f64 i0(f64 x)
{
	f64 sum = 1, term = 1, q = x * x / 4;
	for (s32 k = 1; k < 60; k++) {
		term *= q / (static_cast<f64>(k) * k);
		sum += term;
		if (term < sum * 1e-17)
			break;
	}
	return sum;
}

/* The taps of a Kaiser windowed sinc, for a point between two samples:
   tap j of phase ph (0 to phases) weighs the sample j - (half - 1) on
   from the one at or before the point, ph / phases of a sample before
   the point.  cutoff is the band against the rate of the samples, beta
   the window's.  The table is the same read from each end (phase
   phases - ph, tap 2 half - 1 - j is at minus the same distance), thus
   only its first half is calculated.  All that ask for the same table
   share one (issue 388: each one takes some milliseconds). */
static std::shared_ptr<const std::vector<f64>> sinc_table(s32 half,
		s32 phases, f64 cutoff, f64 beta)
{
	static std::mutex lock;
	static std::map<std::tuple<s32, s32, f64, f64>,
			std::weak_ptr<const std::vector<f64>>> made;
	std::lock_guard<std::mutex> hold(lock);
	auto &slot = made[std::make_tuple(half, phases, cutoff, beta)];
	if (auto have = slot.lock())
		return have;
	const s32 taps = 2 * half;
	const size_t all = static_cast<size_t>((phases + 1) * taps);
	auto t = std::make_shared<std::vector<f64>>(all, 0.0);
	f64 norm = i0(beta);
	for (size_t k = 0; k < (all + 1) / 2; k++) {
		s32 ph = static_cast<s32>(k / static_cast<size_t>(taps));
		s32 j = static_cast<s32>(k % static_cast<size_t>(taps));
		f64 frac = static_cast<f64>(ph) / phases;
		f64 x = j - (half - 1.0) - frac;
		f64 sinc = std::fabs(x) < 1e-12 ? 1 :
			std::sin(M_PI * cutoff * x) / (M_PI * cutoff * x);
		f64 r = x / half;
		f64 w = std::fabs(r) >= 1 ? 0 :
			i0(beta * std::sqrt(1 - r * r)) / norm;
		(*t)[k] = (*t)[all - 1 - k] = cutoff * sinc * w;
	}
	slot = t;
	return t;
}

/* See varc_pace.h. */
std::vector<f64> pace_filter(s32 times)
{
	s32 len = 64 * times + 1;
	f64 mid = len / 2;
	f64 cutoff = 0.93 * 0.5 / times;
	f64 norm = i0(7.0), sum = 0;
	std::vector<f64> taps;
	for (s32 i = 0; i < len; i++) {
		f64 x = i - mid;
		f64 sinc = x == 0 ? 2 * cutoff :
			std::sin(2 * M_PI * cutoff * x) / (M_PI * x);
		f64 r = x / mid;
		taps.push_back(sinc * i0(7.0 * std::sqrt(std::max(0.0, 1 - r * r))) /
			       norm);
		sum += taps.back();
	}
	for (f64 &t : taps)
		t /= sum;
	return taps;
}

/* See varc_pace.h. */
Twice::Twice(std::unique_ptr<Sender> inner)
	: SenderWrap(std::move(inner)), taps_(pace_filter(2)),
	  past_(taps_.size())
{
}

/* See varc_pace.h. */
f64 Twice::next()
{
	for (s32 i = 0; i < 2; i++)
		past_.push(inner_->next());
	return dot_real(taps_.data(), past_.newest(), taps_.size());
}

/* See varc_pace.h. */
Half::Half(std::unique_ptr<Receiver> inner)
	: ReceiverWrap(std::move(inner)), taps_(pace_filter(2)),
	  past_(taps_.size() / 2 + 1)
{
	/* the taps of each phase */
	for (size_t phase = 0; phase < 2; phase++)
		for (size_t i = 0; phase + 2 * i < taps_.size(); i++)
			phased_[phase].push_back(taps_[phase + 2 * i]);
}

/* See varc_pace.h. */
void Half::feed(f64 x)
{
	past_.push(x);
	const f64 *p = past_.newest();
	for (size_t phase = 0; phase < 2; phase++) {
		const std::vector<f64> &h = phased_[phase];
		inner_->feed(2 * dot_real(h.data(), p, h.size()));
	}
}

/* See varc_pace.h. */
Faster::Faster(std::unique_ptr<Sender> inner, s32 times, f64 scale)
	: SenderWrap(std::move(inner)), times_(std::max(times, 1)),
	  scale_(scale), taps_(pace_filter(times_)),
	  past_(taps_.size() / static_cast<size_t>(times_) + 1)
{
	/* the taps of each phase: phase p's are taps_[p + times_ i] */
	phased_.resize(static_cast<size_t>(times_));
	for (size_t phase = 0; phase < phased_.size(); phase++)
		for (size_t i = phase; i < taps_.size();
		     i += static_cast<size_t>(times_))
			phased_[phase].push_back(taps_[i]);
}

/* See varc_pace.h. */
f64 Faster::next()
{
	if (times_ == 1)
		return inner_->next();
	if (phase_ == 0)
		past_.push(inner_->next());
	const std::vector<f64> &h = phased_[static_cast<size_t>(phase_)];
	f64 y = dot_real(h.data(), past_.newest(), h.size());
	phase_ = (phase_ + 1) % times_;
	return y * times_;
}

/* See varc_pace.h. */
Slower::Slower(std::unique_ptr<Receiver> inner, s32 times, f64 scale)
	: ReceiverWrap(std::move(inner)), times_(std::max(times, 1)),
	  scale_(scale), taps_(pace_filter(times_)), past_(taps_.size())
{
}

/* See varc_pace.h. */
void Slower::feed(f64 x)
{
	if (times_ == 1) {
		inner_->feed(x);
		return;
	}
	past_.push(x);
	if (++count_ < times_)
		return;
	count_ = 0;
	inner_->feed(dot_real(taps_.data(), past_.newest(), taps_.size()));
}

/* See varc_pace.h. */
void Window::drop(size_t n)
{
	head_ += n;
	/* move the samples down now and then, not at each sample */
	if (head_ >= 4096 && 2 * head_ >= buf_.size()) {
		buf_.erase(buf_.begin(), buf_.begin() + static_cast<long>(head_));
		head_ = 0;
	}
}

/* See varc_pace.h. */
f64 lerp_dot(const f64 *x, const f64 *a, const f64 *b, s32 n,
		f64 part)
{
	/* four sums of each phase, which the processor can do at once
	   (dsp_kernels.h) */
	return DSPK(lerp_dot_d)(x, a, b, n, part);
}

/* See varc_pace.h. */
Resampler::Resampler(f64 from, f64 to)
{
	f64 cutoff = std::min(to / from, 1.0);
	half_ = static_cast<s32>(std::ceil(REACH / cutoff));
	s32 taps = 2 * half_;
	table_ = sinc_table(half_, PHASES, cutoff, BETA);
	past_.assign(static_cast<size_t>(taps), 0.0);
	step_ = from / to;
	at_ = half_ - 1;
}

/* See varc_pace.h. */
void Resampler::feed(f64 x, std::vector<f64> *out)
{
	past_.push_back(x);
	s32 taps = 2 * half_;
	while (static_cast<size_t>(std::floor(at_)) + static_cast<size_t>(half_) <
	       past_.size()) {
		f64 whole = std::floor(at_);
		f64 place = (at_ - whole) * PHASES;
		s32 ph = std::min(static_cast<s32>(std::floor(place)),
				  PHASES - 1);
		f64 part = place - ph;
		size_t first = static_cast<size_t>(whole) + 1 -
			static_cast<size_t>(half_);
		const f64 *low = table_->data() + ph * taps;
		const f64 *high = low + taps;
		out->push_back(lerp_dot(past_.data() + first, low, high,
					taps, part));
		at_ += step_;
	}
	/* let go of what no later output reaches */
	s64 spare = static_cast<s64>(std::floor(at_)) + 1 - half_;
	if (spare > 0) {
		past_.drop(static_cast<size_t>(spare));
		at_ -= static_cast<f64>(spare);
	}
}

/* See varc_pace.h. */
bool Resampler::wants() const
{
	return static_cast<size_t>(std::floor(at_)) + static_cast<size_t>(half_) >=
		past_.size();
}

/* See varc_pace.h. */
Fitted::Fitted(std::unique_ptr<Sender> inner, f64 own, f64 line)
	: SenderWrap(std::move(inner)), r_(own, line)
{
}

/* See varc_pace.h. */
f64 Fitted::next()
{
	/* one sample of the mode at a time, so that it asks for its next
	   block no sooner than it would */
	if (ready_.empty() && r_.wants()) {
		out_.clear();
		r_.feed(inner_->next(), &out_);
		ready_.insert(ready_.end(), out_.begin(), out_.end());
	}
	while (ready_.empty()) {
		out_.clear();
		r_.feed(inner_->next(), &out_);
		ready_.insert(ready_.end(), out_.begin(), out_.end());
	}
	f64 y = ready_.front();
	ready_.pop_front();
	return std::max(-1.0, std::min(1.0, y));
}

/* See varc_pace.h. */
Unfitted::Unfitted(std::unique_ptr<Receiver> inner, f64 own,
		   f64 line)
	: ReceiverWrap(std::move(inner)), own_(own), line_(line), r_(line, own)
{
}

/* See varc_pace.h. */
void Unfitted::feed(f64 x)
{
	out_.clear();
	r_.feed(x, &out_);
	for (f64 y : out_)
		inner_->feed(y);
}

/* the clock's kernel: taps each side, phases between two samples */
static const s32 CLOCK_HALF = 64;
static const s32 CLOCK_PHASES = 512;
static const f64 CLOCK_BETA = 9.0;
/* the measures before the far clock can be found, the most, and the
   error under which it is found (samples) */
static const s32 CLOCK_FIRST = 6, CLOCK_MOST = 12;
/* the measures after which the far clock is found if the time stays
   within CLOCK_STILL_ERR of where the loop put it (it already runs at
   the far rate): a precise measure (DMT) finds it sooner */
static const s32 CLOCK_STILL = 3;
static const f64 CLOCK_STILL_ERR = 0.005;
static const f64 CLOCK_FOUND = 0.05;
/* the samples of line after the first measure after which the
   receiver measures without it */
static const u64 CLOCK_GIVE_UP = 200000;
/* the loop's gains on the time (kp) and on the rate (ki) of each
   measure: wide while it finds the far clock; then narrow, at once for
   a smooth measure (critically damped: ki = kp * kp / 4; the
   equaliser follows a time that moves this slowly), else after
   CLOCK_MOST measures */
static const f64 CLOCK_KP_FIND = 0.8, CLOCK_KI_FIND = 0.5;
static const f64 CLOCK_KP_NEAR = 0.3, CLOCK_KI_NEAR = 0.1;
static const f64 CLOCK_KP_ROUGH = 0.1, CLOCK_KI_ROUGH = 0.02;
static const f64 CLOCK_KP_SMOOTH = 0.15, CLOCK_KI_SMOOTH = 0.005625;

/* See varc_pace.h. */
Clocked::Clocked(std::unique_ptr<Receiver> inner)
	: ReceiverWrap(std::move(inner))
{
	const s32 taps = 2 * CLOCK_HALF;
	table_ = sinc_table(CLOCK_HALF, CLOCK_PHASES, 1.0, CLOCK_BETA);
	past_.assign(static_cast<size_t>(taps), 0.0);
	at_ = CLOCK_HALF - 1;
	inner_->steer(false);
}

/* See varc_pace.h. */
void Clocked::feed(f64 x)
{
	const s32 taps = 2 * CLOCK_HALF;
	past_.push_back(x);
	/* a loop that does not find the far clock some seconds after the
	   first measure lets the receiver measure all the same */
	if (!found_ && fed_ && ++fed_ > CLOCK_GIVE_UP) {
		found_ = true;
		inner_->steer(true);
	}
	while (static_cast<size_t>(std::floor(at_)) + CLOCK_HALF <
	       past_.size()) {
		f64 whole = std::floor(at_);
		f64 place = (at_ - whole) * CLOCK_PHASES;
		s32 ph = std::min(static_cast<s32>(std::floor(place)),
				  CLOCK_PHASES - 1);
		f64 part = place - ph;
		size_t first = static_cast<size_t>(whole) + 1 - CLOCK_HALF;
		const f64 *a = table_->data() + ph * taps;
		const f64 *b = a + taps;
		inner_->feed(lerp_dot(past_.data() + first, a, b, taps,
				      part));
		since_++;
		at_ += 1 + rate_ + slew_;
		f64 e;
		if (inner_->late(&e)) {
			fed_ = std::max<u64>(fed_, 1);
			/* a loop of the second order on the time of each
			   sync: wide while it finds the far clock, then
			   narrow, so that the time does not wander with the
			   noise of each measure */
			if (std::fabs(e) < 4 && since_ > 0) {
				f64 n = static_cast<f64>(since_);
				f64 kp, ki;
				if (measures_ < 4) {
					kp = CLOCK_KP_FIND;
					ki = CLOCK_KI_FIND;
				} else if (found_ && inner_->smooth_late()) {
					kp = CLOCK_KP_SMOOTH;
					ki = CLOCK_KI_SMOOTH;
				} else if (measures_ < CLOCK_MOST) {
					kp = CLOCK_KP_NEAR;
					ki = CLOCK_KI_NEAR;
				} else {
					kp = CLOCK_KP_ROUGH;
					ki = CLOCK_KI_ROUGH;
				}
				/* the time at once while finding, else spread
				   over the next measure */
				if (measures_ < 4) {
					at_ += kp * e;
					slew_ = 0;
				} else {
					slew_ = kp * e / n;
				}
				rate_ += ki * e / n;
				rate_ = std::max(-500e-6, std::min(500e-6, rate_));
				/* how far the line's time moved since the last
				   measure, less what the loop moved it */
				f64 moved = e - left_;
				left_ = e * (1 - kp);
				measures_++;
				bool still = measures_ >= CLOCK_STILL &&
					std::fabs(e) < CLOCK_STILL_ERR &&
					std::fabs(moved) < CLOCK_STILL_ERR;
				if (!found_ && (still ||
				    (measures_ >= CLOCK_FIRST &&
				     (std::fabs(e) < CLOCK_FOUND ||
				      measures_ >= CLOCK_MOST)))) {
					found_ = true;
					inner_->steer(true);
				}
			}
			since_ = 0;
		}
	}
	/* the line before the kernel's reach goes */
	size_t spare = 0;
	while (at_ >= CLOCK_HALF &&
	       past_.size() - spare > static_cast<size_t>(taps)) {
		spare++;
		at_ -= 1;
	}
	past_.drop(spare);
}

} // namespace varc
} // namespace dsp
