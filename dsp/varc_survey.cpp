/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_survey.cpp - the probe of the whole band of a line between two
 *                      sound cards (4.8).  Each end sends a comb of
 *                      tones: the caller in slots 1, 5, 9 and on, the
 *                      answerer in slots 3, 7, 11 and on, no one in the
 *                      even slots.  An end looks at the line a sixth of a
 *                      second at a time, and finds the far comb by how
 *                      far its tones stand above the even slots.
 *
 */

#include <algorithm>
#include <cmath>

#include "varc_survey.h"

namespace dsp {
namespace varc {

namespace {

/* the shortest probe and the longest, s; the clear looks that end it
   after the shortest */
const double SHORTEST_S = 1.0, LONGEST_S = 2.0;
const s32 ENOUGH = 6;
/* the bins each side of a slot's own that count with it */
const s32 LOBE = 4;
/* how far the far tones stand above the even slots for a clear look,
   and for a vote */
const double PRESENT = 20.0;
/* the part of the far tones that one eighth has in a vote; the votes in
   a row that agree */
const double CHOSEN = 0.9;
const s32 AGREED = 3;
const double TAU = 6.283185307179586;

/* the first slot of an end; its slots are every fourth one from it */
s32 first_slot(bool caller)
{
	return caller ? 1 : 3;
}

/* the slots of an end */
std::vector<s32> slots_of(bool caller)
{
	std::vector<s32> v;
	for (s32 s = first_slot(caller); s <= SURVEY_TOP; s += 4)
		v.push_back(s);
	return v;
}

/* one period of a comb of the slots, each tone of amplitude a, the k-th
   at phase pi k^2 / n (Newman: the tones do not add to a peak) */
std::vector<double> comb(const std::vector<s32> &slots, double a, double n_all)
{
	std::vector<double> p(2 * SURVEY_SLOTS, 0.0);
	for (size_t k = 0; k < slots.size(); k++) {
		double ph = M_PI * static_cast<double>(k * k) / n_all;
		for (size_t n = 0; n < p.size(); n++)
			p[n] += a * std::sin(TAU * slots[k] *
					     static_cast<double>(n) /
					     static_cast<double>(p.size()) + ph);
	}
	return p;
}

} // namespace

/* See varc_survey.h. */
void Survey::init(bool caller, double fs, double level)
{
	caller_ = caller;
	fs_ = fs;
	level_ = level;
	std::vector<s32> own = slots_of(caller);
	double n = static_cast<double>(own.size());
	period_ = comb(own, level * std::sqrt(2.0 / n), n);
	at_ = 0;
	/* a sixth of a second a look: the slots are 16 bins apart and more
	   (4-term Blackman-Harris window) */
	s32 size = 1;
	while (size < static_cast<s32>(fs / 6))
		size <<= 1;
	window_.resize(static_cast<size_t>(size));
	for (s32 i = 0; i < size; i++) {
		double x = TAU * i / size;
		window_[static_cast<size_t>(i)] = 0.35875 - 0.48829 * std::cos(x) +
			0.14128 * std::cos(2 * x) - 0.01168 * std::cos(3 * x);
	}
	fft_.init(size);
	held_.clear();
	heard_ = 0;
	clear_ = 0;
	clearest_ = 0;
	choosing_ = false;
	votes_.clear();
	looks_.clear();
	hz_.clear();
	snr_db_.clear();
}

/* See varc_survey.h. */
double Survey::say()
{
	double y = period_[at_];
	at_ = (at_ + 1) % period_.size();
	return y;
}

/* See varc_survey.h. */
void Survey::hear(double x)
{
	heard_++;
	held_.push_back(x);
	if (held_.size() < window_.size())
		return;
	look();
	/* the next look starts half a look on */
	held_.erase(held_.begin(), held_.begin() +
		    static_cast<std::ptrdiff_t>(window_.size() / 2));
}

/* the power in each slot of the samples held, then what it tells */
void Survey::look()
{
	size_t size = window_.size();
	std::vector<cf> x(size);
	for (size_t i = 0; i < size; i++)
		x[i] = cf(static_cast<float>(held_[i] * window_[i]), 0.0f);
	fft_.forward(x.data());
	std::vector<double> p(SURVEY_TOP + 2, 0.0);
	for (s32 s = 0; s <= SURVEY_TOP + 1; s++) {
		s32 bin = static_cast<s32>(std::lround(
			static_cast<double>(s) * static_cast<double>(size) /
			(2 * SURVEY_SLOTS)));
		for (s32 b = std::max(0, bin - LOBE);
		     b <= std::min(static_cast<s32>(size / 2), bin + LOBE); b++)
			p[static_cast<size_t>(s)] +=
				std::norm(x[static_cast<size_t>(b)]);
	}
	if (choosing_) {
		votes_.push_back(vote(p));
		return;
	}
	double c = clearness(p);
	if (c > PRESENT)
		clear_++;
	clearest_ = std::max(clearest_, c);
	looks_.push_back(p);
}

/* See varc_survey.h. */
bool Survey::measure()
{
	std::vector<double> clear;
	for (const auto &p : looks_)
		clear.push_back(clearness(p));
	/* a look where a comb started or stopped has its splash in each
	   slot: only the looks near the clearest */
	std::vector<const std::vector<double> *> whole;
	for (size_t i = 0; i < looks_.size(); i++)
		if (clear[i] > PRESENT && clear[i] > 0.7 * clearest_)
			whole.push_back(&looks_[i]);
	hz_.clear();
	snr_db_.clear();
	if (whole.size() < 2)
		return false;
	auto mean = [&](s32 slot) {
		double t = 0;
		for (const auto *p : whole)
			t += (*p)[static_cast<size_t>(slot)];
		return t / static_cast<double>(whole.size());
	};
	double size = static_cast<double>(window_.size()), w2 = 0;
	for (double w : window_)
		w2 += w * w;
	each_hz_ = 4 * fs_ / (2 * SURVEY_SLOTS);
	for (s32 slot : slots_of(!caller_)) {
		/* the noise under a tone: the even slots each side */
		double under = 0.5 * (mean(slot - 1) + mean(slot + 1));
		double tone = std::max(mean(slot) - under, 1e-30);
		/* the tone's amplitude squared, and the noise in one Hz */
		double a2 = 4 * tone / (size * w2);
		double noise_hz = std::max(under / (2 * LOBE + 1) / w2 * 2 / fs_,
					   1e-30);
		hz_.push_back(slot * fs_ / (2 * SURVEY_SLOTS));
		/* the tone stands for the signal in its four slots */
		snr_db_.push_back(10 * std::log10(a2 / 2 / each_hz_ / noise_hz));
	}
	return true;
}

/* See varc_survey.h. */
double Survey::carries(double baud, double carrier, double gap_db) const
{
	double from = carrier - baud / 2, to = carrier + baud / 2;
	if (from < 0 || snr_db_.empty())
		return 0;
	double inverse = 0;
	s32 used = 0;
	for (size_t i = 0; i < hz_.size(); i++) {
		if (hz_[i] + each_hz_ / 2 > from && hz_[i] - each_hz_ / 2 < to) {
			inverse += std::pow(10.0, -snr_db_[i] / 10);
			used++;
		}
	}
	if (!used)
		return 0;
	/* the power of the comb in the band of the carrier; the noise
	   that an equaliser leaves is the mean of noise over signal */
	double denser = each_hz_ * (SURVEY_SLOTS / 4) / baud;
	double snr = denser / (inverse / used);
	return baud * std::log2(1 + snr / std::pow(10.0, gap_db / 10));
}

/* the far tones in the middle of the band over the even slots there,
   for as many slots */
double Survey::clearness(const std::vector<double> &p) const
{
	double far = 0, even = 0;
	s32 n_far = 0, n_even = 0;
	for (s32 s = SURVEY_TOP / 8 + 1; s < SURVEY_TOP / 2; s++) {
		if (s % 2 == 0) {
			even += p[static_cast<size_t>(s)];
			n_even++;
		} else if ((s - first_slot(!caller_)) % 4 == 0) {
			far += p[static_cast<size_t>(s)];
			n_far++;
		}
	}
	if (!n_far || !n_even)
		return 0;
	double e = even / n_even * n_far;
	return std::min(far / std::max(e, 1e-300), 1e9);
}

/* which eighth of the far comb one look has, -1 for none */
s32 Survey::vote(const std::vector<double> &p) const
{
	std::vector<s32> far = slots_of(!caller_);
	double by[SURVEY_CHOICES] = {};
	for (size_t k = 0; k < far.size(); k++)
		by[k % SURVEY_CHOICES] += p[static_cast<size_t>(far[k])];
	double total = 0;
	s32 most = 0;
	for (s32 c = 0; c < SURVEY_CHOICES; c++) {
		total += by[c];
		if (by[c] > by[most])
			most = c;
	}
	double even = 0;
	for (s32 s = 2; s <= SURVEY_TOP; s += 2)
		even += p[static_cast<size_t>(s)];
	even = even / (SURVEY_TOP / 2) *
		static_cast<double>(far.size() / SURVEY_CHOICES);
	return by[most] > CHOSEN * total && by[most] > PRESENT * even ? most :
		-1;
}

/* See varc_survey.h. */
bool Survey::done() const
{
	double t = static_cast<double>(heard_) / fs_;
	return t >= SHORTEST_S && (clear_ >= ENOUGH || t >= LONGEST_S);
}

/* See varc_survey.h. */
double Survey::clearest_db() const
{
	return clearest_ > 0 ? 10 * std::log10(clearest_) : 0;
}

/* See varc_survey.h. */
void Survey::choose(u8 choice)
{
	std::vector<s32> all = slots_of(caller_), some;
	for (size_t k = 0; k < all.size(); k++)
		if (static_cast<s32>(k % SURVEY_CHOICES) == choice % SURVEY_CHOICES)
			some.push_back(all[k]);
	/* an eighth of the tones, each twice as high: half the power */
	double n = static_cast<double>(all.size());
	period_ = comb(some, 2 * level_ * std::sqrt(2.0 / n),
		       static_cast<double>(some.size()));
	at_ = 0;
	held_.clear();
	choosing_ = true;
	votes_.clear();
}

/* See varc_survey.h. */
s32 Survey::chosen() const
{
	if (votes_.size() < static_cast<size_t>(AGREED))
		return -1;
	s32 v = votes_.back();
	for (size_t i = votes_.size() - AGREED; i < votes_.size(); i++)
		if (votes_[i] != v)
			return -1;
	return v;
}

} // namespace varc
} // namespace dsp
