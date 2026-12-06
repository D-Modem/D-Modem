/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_echo.cpp - the echo canceller of a sound card on one pair of
 *                    wires (4.8).  A sound card puts many samples
 *                    between a sample sent and its echo, and the echo
 *                    itself is short: the canceller first finds where
 *                    the echo is, by the match of what was sent with what
 *                    was heard at each lag (one FFT for all lags), then
 *                    fits a filter of 4 ms there by least squares, with
 *                    this end alone on the line.  The filter then stays
 *                    as it is: an echo of one sound card does not move.
 *
 *    D-Modem's own code, written from the specification.
 *
 */

#include "varc_echo.h"

#include <algorithm>
#include <cmath>

#include "vwb.h"

namespace dsp {
namespace varc {

namespace {

/* the span of the filter and the furthest echo, s */
const double SPAN_S = 0.004, FURTHEST_S = 0.34;
/* the line that the lags are found on, s, and the line that the filter
   is fitted to, s (the newest kept) */
const double FIND_S = 0.25, FIT_S = 0.5;
/* the strongest lag against the mean of all, as powers, for an echo */
const double SURE = 40.0;
/* the part of the filter before the strongest lag */
const s32 BEFORE = 8;
/* added to the diagonal, against it: the parts of the band with no
   signal leave the filter free there */
const double FLOOR = 1e-6;
/* the least that the fit must take the echo down, dB */
const double LEAST_DB = 3.0;

/* the smallest power of two that is n or more */
size_t pow2(size_t n)
{
	size_t m = 1;
	while (m < n)
		m <<= 1;
	return m;
}

} // namespace

/* See varc_echo.h. */
bool toeplitz_solve(const std::vector<double> &r,
		    const std::vector<double> &b, std::vector<double> *g)
{
	const size_t n = b.size();
	if (n == 0 || r.size() < n || r[0] <= 0)
		return false;
	std::vector<double> f(1, 1 / r[0]), x(1, b[0] / r[0]);
	f.reserve(n);
	x.reserve(n);
	for (size_t m = 1; m < n; m++) {
		/* the error of the step before in the new last row */
		double ef = 0, ex = 0;
		for (size_t i = 0; i < m; i++) {
			ef += r[m - i] * f[i];
			ex += r[m - i] * x[i];
		}
		double d = 1 - ef * ef;
		if (std::fabs(d) < 1e-15)
			return false;
		/* the forward vector of order m + 1; the backward vector is
		   the same reversed (T is symmetric) */
		std::vector<double> nf(m + 1);
		for (size_t i = 0; i <= m; i++) {
			double fwd = i < m ? f[i] : 0;
			double bwd = i > 0 ? f[m - i] : 0;
			nf[i] = (fwd - ef * bwd) / d;
		}
		f.swap(nf);
		x.push_back(0);
		double c = b[m] - ex;
		for (size_t i = 0; i <= m; i++)
			x[i] += c * f[m - i];
	}
	*g = std::move(x);
	return true;
}

/* See varc_echo.h. */
void Echo::init(double fs)
{
	fs_ = fs;
	taps_ = std::max<s32>(8, static_cast<s32>(std::lround(SPAN_S * fs)));
	furthest_ = static_cast<s32>(std::lround(FURTHEST_S * fs));
	size_t n = pow2(static_cast<size_t>(furthest_ + taps_ + 2));
	ring_.assign(n, 0.0);
	mask_ = n - 1;
	at_ = 0;
	g_.clear();
	first_ = delay_ = 0;
	on_ = recording_ = false;
	down_db_ = 0;
	heard_.clear();
	sent_.clear();
}

/* See varc_echo.h. */
double Echo::clean(double heard)
{
	if (recording_)
		heard_.push_back(heard);
	if (!on_)
		return heard;
	/* at_ is where the next sample sent goes: the one sent l ago is
	   at at_ - l */
	/* two sums at once: the processor need not wait for each add */
	double e0 = 0, e1 = 0;
	size_t from = at_ - static_cast<size_t>(first_);
	const double *g = g_.data();
	const double *ring = ring_.data();
	s32 k = 0;
	for (; k + 2 <= taps_; k += 2) {
		size_t a = from - static_cast<size_t>(k);
		e0 += g[k] * ring[a & mask_];
		e1 += g[k + 1] * ring[(a - 1) & mask_];
	}
	for (; k < taps_; k++)
		e0 += g[k] * ring[(from - static_cast<size_t>(k)) & mask_];
	return heard - (e0 + e1);
}

/* See varc_echo.h. */
void Echo::said(double sent)
{
	ring_[at_ & mask_] = sent;
	at_++;
	if (recording_)
		sent_.push_back(sent);
}

/* See varc_echo.h. */
bool Echo::fit()
{
	recording_ = false;
	std::vector<double> heard, sent;
	heard.swap(heard_);
	sent.swap(sent_);
	/* heard[j] is heard before sent[j]: its echo is of sent[j - l],
	   l at least 1 */
	const size_t kept = std::min(heard.size(), sent.size());
	const size_t lmax = static_cast<size_t>(furthest_);
	const size_t find = static_cast<size_t>(FIND_S * fs_);
	if (kept < find + lmax + static_cast<size_t>(taps_))
		return false;

	/* the match at each lag l: sum heard[t0 + j] sent[t0 + j - l],
	   over the newest stretch, by one FFT */
	const size_t t0 = kept - find;
	const size_t m = pow2(find + 2 * lmax + 1);
	VwbFft fft;
	fft.init(static_cast<s32>(m));
	std::vector<cf> s(m, cf(0, 0)), h(m, cf(0, 0));
	for (size_t i = 0; i < find + lmax; i++)
		s[i] = cf(static_cast<float>(sent[t0 - lmax + i]), 0);
	for (size_t j = 0; j < find; j++)
		h[lmax + j] = cf(static_cast<float>(heard[t0 + j]), 0);
	fft.forward(s.data());
	fft.forward(h.data());
	for (size_t i = 0; i < m; i++)
		h[i] *= std::conj(s[i]);
	fft.inverse(h.data());
	double best = 0, all = 0;
	size_t at = 0;
	for (size_t l = 1; l <= lmax; l++) {
		double p = std::norm(h[l]);
		all += p;
		if (p > best) {
			best = p;
			at = l;
		}
	}
	all /= static_cast<double>(lmax);
	if (at == 0 || best < SURE * all)
		return false;

	/* the filter's lags: from a little before the strongest */
	s32 first = std::max<s32>(1, static_cast<s32>(at) - taps_ / BEFORE);
	const size_t fit = std::min(kept - lmax - static_cast<size_t>(taps_),
				    static_cast<size_t>(FIT_S * fs_));
	const size_t f0 = kept - fit;
	const size_t n = static_cast<size_t>(taps_);
	/* the normal equations, with the sent line's own match taken as
	   one for each lag apart (Toeplitz) */
	std::vector<double> r(n, 0.0), b(n, 0.0);
	for (size_t j = f0; j < kept; j++) {
		const double *x = &sent[j - static_cast<size_t>(first)];
		double y = heard[j];
		for (size_t k = 0; k < n; k++) {
			r[k] += x[0] * *(x - k);
			b[k] += y * *(x - k);
		}
	}
	r[0] *= 1 + FLOOR;
	std::vector<double> g;
	if (!toeplitz_solve(r, b, &g))
		return false;

	/* how far down the echo is over the same line */
	double before = 0, after = 0;
	for (size_t j = f0; j < kept; j++) {
		const double *x = &sent[j - static_cast<size_t>(first)];
		double e = heard[j];
		for (size_t k = 0; k < n; k++)
			e -= g[k] * *(x - k);
		before += heard[j] * heard[j];
		after += e * e;
	}
	double down = 10 * std::log10(std::max(before, 1e-30) /
				      std::max(after, 1e-30));
	if (down < LEAST_DB)
		return false;
	g_.swap(g);
	first_ = first;
	delay_ = static_cast<s32>(at);
	down_db_ = down;
	on_ = true;
	return true;
}

} // namespace varc
} // namespace dsp
