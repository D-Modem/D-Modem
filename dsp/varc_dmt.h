/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_dmt.h - V.ARC/DMT (docs/varc-spec-details.md, 9): the
 *                 multicarrier mode.  Symbols of n samples with a guard
 *                 of n/16 in front, 33 to a superframe (a sync symbol and
 *                 32 data symbols), a QAM point or a known point on each
 *                 carrier, and a table of bits for each carrier that the
 *                 receiver selects from what it measures.
 *
 *    D-Modem's own code, written from the specification.  The
 *    transmitter is the specification's; the receiver is D-Modem's.
 *
 */

#ifndef DSP_VARC_DMT_H
#define DSP_VARC_DMT_H

#include <complex>
#include <deque>
#include <vector>

#include "varc.h"
#include "varc_map.h"
#include "vwb.h"

namespace dsp {
namespace varc {

/* the marks that a sync symbol tells apart */
const s32 DMT_TABLES = 4;
/* the points of the starting table, each on many carriers */
const s32 DMT_SPREAD = 48;
/* check octets: the starting table, a loaded table */
const u8 DMT_START_CHECK = 64;
const u8 DMT_LOADED_CHECK = 16;
/* the octets that a group of symbols holds at least */
const s32 DMT_GROUP_OCTETS = 200;
/* the level: RMS against full scale */
const double DMT_LEVEL = 0.16;
/* the margin under the Shannon bound, dB */
const double DMT_GAP_DB = 8.0;

/* The shape of the signal at one sample rate (9.1). */
struct DmtPlan {
	double fs = 8000;
	s32 n = 512;            /* samples of a symbol's body */
	s32 cp = 32;            /* samples of its guard */
	s32 symbols = 32;       /* data symbols in a superframe */
	u8 colour = 0;          /* the set of known points */

	/* The plan for fs samples a second. */
	static DmtPlan for_rate(double fs);
	/* The carriers there are numbers for (0 is DC). */
	s32 half() const { return n / 2; }
	/* Samples from one symbol to the next. */
	s32 span() const { return n + cp; }
	/* The highest carrier that can have bits. */
	s32 top() const { return half() * 43 / 50; }
	/* True for a carrier that always carries its known point. */
	static bool is_pilot(s32 k) { return k % 32 == 16; }
	/* Samples a superframe. */
	s32 superframe() const { return (symbols + 1) * span(); }
	/* For each carrier: which point of the starting table it carries,
	   -1 for none. */
	std::vector<s16> spread() const;
	/* The starting table (mark 0). */
	Table start_table() const;
	/* The data symbols in each group of table t. */
	s32 group(const Table &t) const;
	/* The layout of a group of table t: false if it holds nothing. */
	bool layout(const Table &t, Layout *l) const;
	/* The payload bit/s of table t. */
	s32 net(const Table &t) const;
	/* The known points: a row for each sync sequence (DMT_TABLES),
	   then a row for each data symbol; half() points a row. */
	std::vector<std::vector<std::complex<double>>> known() const;
};

/* The bits of all the carriers of a table. */
s32 table_bits(const Table &t);

/* The transmitter (9.2 to 9.4). */
class DmtTx : public Sender {
public:
	/* A transmitter of plan p. */
	explicit DmtTx(const DmtPlan &p);
	/* See Sender. */
	bool wants(Layout *l) const override;
	/* See Sender. */
	void give(const u8 *line) override;
	/* See Sender: a level. */
	double next() override;
	/* See Sender. */
	void adopt(u8 mark, const Table &t) override;
	/* See Sender. */
	void reset() override;
	/* See Sender. */
	u8 id() const override { return next_ >= 0 ? static_cast<u8>(next_) :
					   id_; }
	/* See Sender: the rate of the table that id() names (a new table
	   waits for the next superframe). */
	s32 bps() const override
	{
		return plan_.net(next_ >= 0 ? next_table_ : table_);
	}
	/* See Sender. */
	void trim(double db) override;
	/* See Sender. */
	u64 clipped() const override { return clipped_; }

private:
	void build();

	DmtPlan plan_;
	VwbFft fft_;
	std::vector<std::vector<std::complex<double>>> known_;
	std::vector<s16> spread_;
	Table table_;
	u8 id_ = 0;
	s16 next_ = -1;
	Table next_table_;
	s32 symbol_ = 0;
	BitReader reader_;
	bool wanting_ = true;
	Layout layout_;
	std::vector<double> out_;
	size_t cursor_ = 0;
	double scale_ = 0, trim_ = 1;
	std::vector<cf> buf_;
	u64 clipped_ = 0;
};

/* The receiver: D-Modem's own (9.5 tells what it must do). */
class DmtRx : public Receiver {
public:
	/* A receiver of plan p. */
	explicit DmtRx(const DmtPlan &p);
	/* See Receiver: a level. */
	void feed(double x) override;
	/* See Receiver. */
	bool take(Arrived *a) override;
	/* See Receiver. */
	bool proposal(Table *t) override;
	/* See Receiver. */
	void expect(u8 mark, const Table &t) override;
	/* See Receiver. */
	s16 id() const override { return locked_ ? id_ : -1; }
	/* See Receiver. */
	void back_off(double db) override;
	/* See Receiver. */
	void remeasure(double db) override;
	/* See Receiver. */
	Health health() const override;
	/* See Receiver. */
	s32 bps() const override;
	/* The table that the line bears, from what was measured. */
	Table load() const;
	/* The SNR of carrier k, dB. */
	double snr_db(s32 k) const;
	/* See Receiver: by the slope of the phase of each sync symbol. */
	bool late(double *samples) override;
	/* See Receiver: the window moves only for 4 samples or more. */
	void steer(bool found) override
	{
		steered_ = true;
		finding_ = !found;
	}

	u64 losses = 0, syncs = 0;

private:
	enum Stage { HUNT, FRAME, TRAIN, STEADY };

	void hunt_again();
	void hunt(s64 at);
	double sync_match(const cf *y, s32 row) const;
	void symbol();
	void demodulate(const cf *y);
	bool track(const cf *y, s32 row);
	void propose();
	void finish_measure();

	DmtPlan plan_;
	VwbFft fft_;
	std::vector<std::vector<std::complex<double>>> known_;
	std::vector<s16> spread_;
	VwbHistory hist_;
	Stage stage_ = HUNT;
	/* hunting: the guard against the end of its body, a guard's sum,
	   folded onto a span */
	std::vector<double> prod_, pow_, fold_c_, fold_p_;
	double sum_c_ = 0, sum_p_ = 0;
	s64 hunted_ = 0;
	/* framing and after */
	s64 next_start_ = 0;
	s32 symbol_ = 0;        /* of the superframe: 0 is the sync */
	s32 searched_ = 0, missed_ = 0;
	bool locked_ = false;
	bool refined_ = false;  /* the window placed by the channel */
	s16 id_ = 0;
	std::vector<std::complex<double>> h_, h0_;
	std::vector<double> noise_, measured_;
	s32 trained_ = 0, measured_n_ = 0;
	std::vector<std::vector<double>> rows_; /* each symbol measured */
	Table tables_[DMT_TABLES];
	bool have_[DMT_TABLES] = { true, false, false, false };
	BitWriter writer_;
	s32 in_group_ = 0;
	std::deque<Arrived> arrived_;
	bool have_proposal_ = false;
	Table proposal_;
	double gap_db_ = DMT_GAP_DB;
	bool remeasure_ = false;
	double mean_snr_db_ = 0;
	s32 proposed_ = 0, better_ = 0;     /* bits of the last proposal */
	std::vector<cf> buf_;
	/* the measure of late() that waits */
	bool late_owed_ = false, steered_ = false, finding_ = false;
	double late_ = 0;
};

} // namespace varc
} // namespace dsp

#endif /* DSP_VARC_DMT_H */
