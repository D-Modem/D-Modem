/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_survey.h - the probe of the whole band of a line between two
 *                    sound cards (docs/varc-spec-details.md, 4.8): a comb
 *                    of tones from each end after the handshake, then,
 *                    for V.ARC/QAM, the fit that each end asks for.
 *
 */

#ifndef DSP_VARC_SURVEY_H
#define DSP_VARC_SURVEY_H

#include <vector>

#include "dm_types.h"
#include "vwb.h"

namespace dsp {
namespace varc {

/* the slots of the band of a direction, 0 to half of its rate */
const s32 SURVEY_SLOTS = 256;
/* the highest slot with a tone */
const s32 SURVEY_TOP = 246;
/* the things that an end can say with its comb after the probe */
const s32 SURVEY_CHOICES = 8;

/* One end of the probe of the whole band (4.8). */
class Survey {
public:
	/* The probe of the caller or the answerer: it hears at fs samples
	   a second and sends at fs, with each tone at level (RMS of the
	   whole comb against full scale). */
	void init(bool caller, f64 fs, f64 level);
	/* The next sample of this end's comb. */
	f64 say();
	/* One sample from the line. */
	void hear(f64 x);
	/* True when this end has probed for 1 s, and has heard the far
	   comb clearly 6 times or probed for 2 s. */
	bool done() const;
	/* True if the far comb was heard clearly. */
	bool heard_far() const { return clear_ >= 2; }
	/* The far comb's tones above the empty slots between them in the
	   middle of the band, dB (the clearest look). */
	f64 clearest_db() const;
	/* What a single carrier of baud (Hz) about carrier (Hz) would
	   carry by the probe, bit/s, with a code gap_db from the limit
	   after an equaliser that flattens the line; 0 if the far comb
	   was not heard. */
	f64 carries(f64 baud, f64 carrier, f64 gap_db) const;
	/* The signal to noise of a signal at the level of the mode over
	   the whole band, at slot k of the far comb (dB); measure()
	   first. */
	f64 snr_db(size_t k) const { return snr_db_[k]; }
	/* The number of slots of the far comb that measure() gave. */
	size_t slots() const { return snr_db_.size(); }
	/* The signal to noise of each slot of the far comb, from the
	   clearest looks: false if fewer than two. */
	bool measure();
	/* From now, send only the eighth of the comb that says choice, and
	   find which eighth the far end sends. */
	void choose(u8 choice);
	/* The far end's choice, -1 while it is not known: three looks in a
	   row that agree. */
	s32 chosen() const;

private:
	void look();
	f64 clearness(const std::vector<f64> &p) const;
	s32 vote(const std::vector<f64> &p) const;

	bool caller_ = false;
	f64 fs_ = 48000, level_ = 0.2;
	/* one period of this end's comb (2 * SURVEY_SLOTS samples) */
	std::vector<f64> period_;
	size_t at_ = 0;
	/* the window of a look, the FFT, the samples held */
	std::vector<f64> window_;
	VwbFft fft_;
	std::vector<f64> held_;
	u64 heard_ = 0;
	s32 clear_ = 0;
	f64 clearest_ = 0;
	bool choosing_ = false;
	std::vector<s32> votes_;
	/* the looks before the choice: the power in each slot */
	std::vector<std::vector<f64>> looks_;
	std::vector<f64> hz_, snr_db_;
	f64 each_hz_ = 0;
};

} // namespace varc
} // namespace dsp

#endif /* DSP_VARC_SURVEY_H */
