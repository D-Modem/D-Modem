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

namespace dsp {
namespace varc {

/* the resampler: input samples that the kernel reaches each side at the
   input's half rate, the places between two inputs, its window */
static const s32 REACH = 72;
static const s32 PHASES = 256;
static const double BETA = 7.0;

/* I0, the modified Bessel function of order 0 */
static double i0(double x)
{
	double sum = 1, term = 1, q = x * x / 4;
	for (s32 k = 1; k < 60; k++) {
		term *= q / (static_cast<double>(k) * k);
		sum += term;
		if (term < sum * 1e-17)
			break;
	}
	return sum;
}

/* See varc_pace.h. */
std::vector<double> pace_filter(s32 times)
{
	s32 len = 64 * times + 1;
	double mid = len / 2;
	double cutoff = 0.93 * 0.5 / times;
	double norm = i0(7.0), sum = 0;
	std::vector<double> taps;
	for (s32 i = 0; i < len; i++) {
		double x = i - mid;
		double sinc = x == 0 ? 2 * cutoff :
			std::sin(2 * M_PI * cutoff * x) / (M_PI * x);
		double r = x / mid;
		taps.push_back(sinc * i0(7.0 * std::sqrt(std::max(0.0, 1 - r * r))) /
			       norm);
		sum += taps.back();
	}
	for (double &t : taps)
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
double Twice::next()
{
	for (s32 i = 0; i < 2; i++)
		past_.push(inner_->next());
	const double *p = past_.newest();
	double y = 0;
	for (size_t i = 0; i < taps_.size(); i++)
		y += taps_[i] * p[i];
	return y;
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
void Half::feed(double x)
{
	past_.push(x);
	const double *p = past_.newest();
	for (size_t phase = 0; phase < 2; phase++) {
		const std::vector<double> &h = phased_[phase];
		double y = 0;
		for (size_t i = 0; i < h.size(); i++)
			y += h[i] * p[i];
		inner_->feed(2 * y);
	}
}

/* See varc_pace.h. */
Faster::Faster(std::unique_ptr<Sender> inner, s32 times, double scale)
	: SenderWrap(std::move(inner)), times_(std::max(times, 1)),
	  scale_(scale), taps_(pace_filter(times_)),
	  past_(taps_.size() / static_cast<size_t>(times_) + 1, 0.0)
{
}

/* See varc_pace.h. */
double Faster::next()
{
	if (times_ == 1)
		return inner_->next();
	if (phase_ == 0) {
		past_.pop_back();
		past_.push_front(inner_->next());
	}
	double y = 0;
	for (size_t i = 0; static_cast<size_t>(phase_) + i * times_ <
		     taps_.size(); i++)
		y += taps_[static_cast<size_t>(phase_) + i * times_] * past_[i];
	phase_ = (phase_ + 1) % times_;
	return y * times_;
}

/* See varc_pace.h. */
Slower::Slower(std::unique_ptr<Receiver> inner, s32 times, double scale)
	: ReceiverWrap(std::move(inner)), times_(std::max(times, 1)),
	  scale_(scale), taps_(pace_filter(times_)), past_(taps_.size(), 0.0)
{
}

/* See varc_pace.h. */
void Slower::feed(double x)
{
	if (times_ == 1) {
		inner_->feed(x);
		return;
	}
	past_.pop_back();
	past_.push_front(x);
	if (++count_ < times_)
		return;
	count_ = 0;
	double y = 0;
	for (size_t i = 0; i < taps_.size(); i++)
		y += taps_[i] * past_[i];
	inner_->feed(y);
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
double lerp_dot(const double *x, const double *a, const double *b, s32 n,
		double part)
{
	/* four sums of each phase, which the processor can do at once */
	double sa[4] = {0, 0, 0, 0}, sb[4] = {0, 0, 0, 0};
	s32 j = 0;
	for (; j + 4 <= n; j += 4)
		for (s32 k = 0; k < 4; k++) {
			sa[k] += x[j + k] * a[j + k];
			sb[k] += x[j + k] * b[j + k];
		}
	for (; j < n; j++) {
		sa[0] += x[j] * a[j];
		sb[0] += x[j] * b[j];
	}
	double ya = (sa[0] + sa[1]) + (sa[2] + sa[3]);
	double yb = (sb[0] + sb[1]) + (sb[2] + sb[3]);
	return ya + part * (yb - ya);
}

/* See varc_pace.h. */
Resampler::Resampler(double from, double to)
{
	double cutoff = std::min(to / from, 1.0);
	half_ = static_cast<s32>(std::ceil(REACH / cutoff));
	s32 taps = 2 * half_;
	double norm = i0(BETA);
	table_.assign(static_cast<size_t>((PHASES + 1) * taps), 0.0);
	for (s32 ph = 0; ph <= PHASES; ph++) {
		double frac = static_cast<double>(ph) / PHASES;
		for (s32 j = 0; j < taps; j++) {
			/* tap j is the input j - (half - 1) samples on from
			   the one at or before the point */
			double x = j - (half_ - 1.0) - frac;
			double sinc = std::fabs(x) < 1e-12 ? 1 :
				std::sin(M_PI * cutoff * x) / (M_PI * cutoff * x);
			double r = x / half_;
			double w = std::fabs(r) >= 1 ? 0 :
				i0(BETA * std::sqrt(1 - r * r)) / norm;
			table_[static_cast<size_t>(ph * taps + j)] =
				cutoff * sinc * w;
		}
	}
	past_.assign(static_cast<size_t>(taps), 0.0);
	step_ = from / to;
	at_ = half_ - 1;
}

/* See varc_pace.h. */
void Resampler::feed(double x, std::vector<double> *out)
{
	past_.push_back(x);
	s32 taps = 2 * half_;
	while (static_cast<size_t>(std::floor(at_)) + static_cast<size_t>(half_) <
	       past_.size()) {
		double whole = std::floor(at_);
		double place = (at_ - whole) * PHASES;
		s32 ph = std::min(static_cast<s32>(std::floor(place)),
				  PHASES - 1);
		double part = place - ph;
		size_t first = static_cast<size_t>(whole) + 1 -
			static_cast<size_t>(half_);
		const double *low = &table_[static_cast<size_t>(ph * taps)];
		const double *high = &table_[static_cast<size_t>((ph + 1) * taps)];
		out->push_back(lerp_dot(past_.data() + first, low, high,
					taps, part));
		at_ += step_;
	}
	/* let go of what no later output reaches */
	s64 spare = static_cast<s64>(std::floor(at_)) + 1 - half_;
	if (spare > 0) {
		past_.drop(static_cast<size_t>(spare));
		at_ -= static_cast<double>(spare);
	}
}

/* See varc_pace.h. */
bool Resampler::wants() const
{
	return static_cast<size_t>(std::floor(at_)) + static_cast<size_t>(half_) >=
		past_.size();
}

/* See varc_pace.h. */
Fitted::Fitted(std::unique_ptr<Sender> inner, double own, double line)
	: SenderWrap(std::move(inner)), r_(own, line)
{
}

/* See varc_pace.h. */
double Fitted::next()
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
	double y = ready_.front();
	ready_.pop_front();
	return std::max(-1.0, std::min(1.0, y));
}

/* See varc_pace.h. */
Unfitted::Unfitted(std::unique_ptr<Receiver> inner, double own,
		   double line)
	: ReceiverWrap(std::move(inner)), own_(own), line_(line), r_(line, own)
{
}

/* See varc_pace.h. */
void Unfitted::feed(double x)
{
	out_.clear();
	r_.feed(x, &out_);
	for (double y : out_)
		inner_->feed(y);
}

/* the clock's kernel: taps each side, phases between two samples */
static const s32 CLOCK_HALF = 64;
static const s32 CLOCK_PHASES = 512;
static const double CLOCK_BETA = 9.0;
/* the measures before the far clock can be found, the most, and the
   error under which it is found (samples) */
static const s32 CLOCK_FIRST = 6, CLOCK_MOST = 12;
/* the measures after which the far clock is found if the time stays
   within CLOCK_STILL_ERR of where the loop put it (it already runs at
   the far rate): a precise measure (DMT) finds it sooner */
static const s32 CLOCK_STILL = 3;
static const double CLOCK_STILL_ERR = 0.005;
static const double CLOCK_FOUND = 0.05;
/* the samples of line after the first measure after which the
   receiver measures without it */
static const u64 CLOCK_GIVE_UP = 200000;
/* the loop's gains on the time (kp) and on the rate (ki) of each
   measure: wide while it finds the far clock; then narrow, at once for
   a smooth measure (critically damped: ki = kp * kp / 4; the
   equaliser follows a time that moves this slowly), else after
   CLOCK_MOST measures */
static const double CLOCK_KP_FIND = 0.8, CLOCK_KI_FIND = 0.5;
static const double CLOCK_KP_NEAR = 0.3, CLOCK_KI_NEAR = 0.1;
static const double CLOCK_KP_ROUGH = 0.1, CLOCK_KI_ROUGH = 0.02;
static const double CLOCK_KP_SMOOTH = 0.15, CLOCK_KI_SMOOTH = 0.005625;

/* See varc_pace.h. */
Clocked::Clocked(std::unique_ptr<Receiver> inner)
	: ReceiverWrap(std::move(inner))
{
	/* phase ph, tap j: the line j - (CLOCK_HALF - 1) samples on from
	   the one at or before the point */
	const s32 taps = 2 * CLOCK_HALF;
	double norm = i0(CLOCK_BETA);
	table_.assign(static_cast<size_t>((CLOCK_PHASES + 1) * taps), 0.0);
	for (s32 ph = 0; ph <= CLOCK_PHASES; ph++) {
		double frac = static_cast<double>(ph) / CLOCK_PHASES;
		for (s32 j = 0; j < taps; j++) {
			double x = j - (CLOCK_HALF - 1.0) - frac;
			double sinc = std::fabs(x) < 1e-12 ? 1 :
				std::sin(M_PI * x) / (M_PI * x);
			double r = x / CLOCK_HALF;
			double w = std::fabs(r) >= 1 ? 0 :
				i0(CLOCK_BETA * std::sqrt(1 - r * r)) / norm;
			table_[static_cast<size_t>(ph * taps + j)] = sinc * w;
		}
	}
	past_.assign(static_cast<size_t>(taps), 0.0);
	at_ = CLOCK_HALF - 1;
	inner_->steer(false);
}

/* See varc_pace.h. */
void Clocked::feed(double x)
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
		double whole = std::floor(at_);
		double place = (at_ - whole) * CLOCK_PHASES;
		s32 ph = std::min(static_cast<s32>(std::floor(place)),
				  CLOCK_PHASES - 1);
		double part = place - ph;
		size_t first = static_cast<size_t>(whole) + 1 - CLOCK_HALF;
		const double *a = &table_[static_cast<size_t>(ph * taps)];
		const double *b = a + taps;
		inner_->feed(lerp_dot(past_.data() + first, a, b, taps,
				      part));
		since_++;
		at_ += 1 + rate_ + slew_;
		double e;
		if (inner_->late(&e)) {
			fed_ = std::max<u64>(fed_, 1);
			/* a loop of the second order on the time of each
			   sync: wide while it finds the far clock, then
			   narrow, so that the time does not wander with the
			   noise of each measure */
			if (std::fabs(e) < 4 && since_ > 0) {
				double n = static_cast<double>(since_);
				double kp, ki;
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
				double moved = e - left_;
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
