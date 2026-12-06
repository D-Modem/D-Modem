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
	void init(bool caller, double fs, double level);
	/* The next sample of this end's comb. */
	double say();
	/* One sample from the line. */
	void hear(double x);
	/* True when this end has probed for 1 s, and has heard the far
	   comb clearly 6 times or probed for 2 s. */
	bool done() const;
	/* True if the far comb was heard clearly. */
	bool heard_far() const { return clear_ >= 2; }
	/* The far comb's tones above the empty slots between them in the
	   middle of the band, dB (the clearest look). */
	double clearest_db() const;
	/* From now, send only the eighth of the comb that says choice, and
	   find which eighth the far end sends. */
	void choose(u8 choice);
	/* The far end's choice, -1 while it is not known: three looks in a
	   row that agree. */
	s32 chosen() const;

private:
	void look();
	double clearness(const std::vector<double> &p) const;
	s32 vote(const std::vector<double> &p) const;

	bool caller_ = false;
	double fs_ = 48000, level_ = 0.2;
	/* one period of this end's comb (2 * SURVEY_SLOTS samples) */
	std::vector<double> period_;
	size_t at_ = 0;
	/* the window of a look, the FFT, the samples held */
	std::vector<double> window_;
	VwbFft fft_;
	std::vector<double> held_;
	u64 heard_ = 0;
	s32 clear_ = 0;
	double clearest_ = 0;
	bool choosing_ = false;
	std::vector<s32> votes_;
};

} // namespace varc
} // namespace dsp

#endif /* DSP_VARC_SURVEY_H */
