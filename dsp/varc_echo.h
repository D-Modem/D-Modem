/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_echo.h - the echo canceller of a sound card on one pair of
 *                  wires (docs/varc-spec-details.md, 4.8): in its own
 *                  turn an end finds where its echo comes back and fits
 *                  a filter to it; then it takes its echo out of what it
 *                  hears.
 *
 *    D-Modem's own code, written from the specification.
 *
 */

#ifndef DSP_VARC_ECHO_H
#define DSP_VARC_ECHO_H

#include <vector>

#include "dm_types.h"

namespace dsp {
namespace varc {

/* The echo canceller of one channel. */
class Echo {
public:
	/* A canceller for a line of fs samples a second, off. */
	void init(double fs);
	/* One sample heard (before the sample sent at the same time):
	   the sample less the echo. */
	double clean(double heard);
	/* The sample sent after the sample heard. */
	void said(double sent);
	/* While on, keep what is sent and heard (this end alone on the
	   line) for fit(). */
	void record(bool on) { recording_ = on; }
	/* Find the echo in what was kept and fit the filter to it; the
	   kept samples go.  True if an echo was found. */
	bool fit();
	/* True if the canceller takes an echo out. */
	bool on() const { return on_; }
	/* The samples from a sample sent to its echo (the strongest part),
	   once found. */
	s32 delay() const { return delay_; }
	/* How far down the fit took the echo over the samples kept, dB. */
	double down_db() const { return down_db_; }

private:
	double fs_ = 48000;
	s32 taps_ = 0, furthest_ = 0, first_ = 0, delay_ = 0;
	bool on_ = false, recording_ = false;
	double down_db_ = 0;
	/* the filter: tap k for the sample sent first_ + k ago */
	std::vector<double> g_;
	/* what was sent, a ring of a power of two */
	std::vector<double> ring_;
	size_t at_ = 0, mask_ = 0;
	/* kept for fit(): sample j heard, then sample j sent */
	std::vector<double> heard_, sent_;
};

/* The solution of T g = b, T the symmetric Toeplitz matrix of r (r[0]
   on the diagonal): Levinson's recursion. False if T is singular. */
bool toeplitz_solve(const std::vector<double> &r,
		    const std::vector<double> &b, std::vector<double> *g);

} // namespace varc
} // namespace dsp

#endif /* DSP_VARC_ECHO_H */
