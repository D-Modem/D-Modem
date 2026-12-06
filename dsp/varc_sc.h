/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_sc.h - V.ARC/QAM and V.ARC/PCM as waveforms
 *                (docs/varc-spec-details.md, 11): one carrier (QAM) or
 *                none (PCM, levels on one axis), built for 48000 Hz at
 *                three samples a symbol (16000 baud) and run at the rate
 *                of the line.  A superframe is a sync word of 128 known
 *                symbols, then 16 groups of 248 data symbols.
 *
 *    D-Modem's own code, written from the specification.  The
 *    transmitter is the specification's; the receiver is D-Modem's.
 *
 */

#ifndef DSP_VARC_SC_H
#define DSP_VARC_SC_H

#include <complex>
#include <deque>
#include <memory>
#include <vector>

#include "varc.h"
#include "varc_ldpc.h"
#include "varc_map.h"
#include "varc_trellis.h"

namespace dsp {
namespace varc {

/* the rate the modes are built for, and their baud and samples a symbol
   there */
const double SC_BUILT = 48000;
const double SC_BAUD = 16000;
const s32 SC_SPS = 3;
/* the symbols of a sync word, of a group, the groups of a superframe */
const s32 SC_SYNC = 128;
const s32 SC_GROUP = 248;
const s32 SC_GROUPS = 16;
const s32 SC_SUPER = SC_SYNC + SC_GROUP * SC_GROUPS;
/* the symbols that share one polarity flag (PCM) */
const s32 SC_DC_BLOCK = 8;
/* the level: RMS against full scale */
const double SC_LEVEL = 0.2;
/* the most bits a point: QAM, PCM */
const u8 SC_MAX_QAM = 24;
const u8 SC_MAX_PAM = 16;

/* A fit of V.ARC/QAM to a narrow line (11.8): the baud and the carrier
   as fractions of the line's rate, and the rolloff. */
struct Fit {
	double baud, carrier, rolloff;
};
/* fits 1 to 3 (4.4) */
const Fit FITS[3] = { { 0.4625, 0.25, 0.05 }, { 3.0 / 7.0, 0.25, 0.1 },
		      { 0.375, 0.2375, 0.2 } };
/* the wide fits 1 and 2, for a line between two sound cards that the
   probe of the whole band measured (4.8, 11.8) */
const Fit WIDE_FITS[2] = { { 0.4, 43000.0 / 192000.0, 0.07 },
			   { 0.375, 0.215625, 0.1 } };

/* The shape of the signal (11.1). */
struct ScShape {
	double carrier = 10500;  /* Hz at SC_BUILT; 0 for PCM */
	bool real = false;       /* PCM: levels on one axis */
	u8 colour = 0;           /* the set of known symbols */
	double rolloff = 0.2;    /* of the root raised cosine */
	double pace = 1;         /* its samples go by pace times faster
				    than at SC_BUILT */

	/* V.ARC/QAM as built. */
	static ScShape qam();
	/* V.ARC/PCM as built. */
	static ScShape pcm();
	/* V.ARC/QAM with the carrier (Hz at SC_BUILT) and rolloff of a
	   fit. */
	static ScShape fitted(double carrier, double rolloff);
	/* The symbols of the pulse each side of its middle. */
	s32 half_span() const;

	/* The starting table. */
	Table start_table() const;
	/* The bits a point of table t (plain grid). */
	u8 bits_of(const Table &t) const;
	/* The data bits a frame of eight symbols of a trellis table t, 0
	   if t is not one. */
	u16 coded(const Table &t) const;
	/* True if t is a table of the low-density code. */
	bool ldpc(const Table &t) const;
	/* The data bits a frame of eight symbols of a table t of the
	   low-density code, 0 if t is not one. */
	u16 ldpc_frame(const Table &t) const;
	/* The bits a group with a plain grid of bits bits. */
	s32 group_bits(u8 bits) const;
	/* The groups of each block of table t. */
	s32 block(const Table &t) const;
	/* The data bits of a block of table t. */
	s32 block_bits(const Table &t) const;
	/* The layout of a block of table t: false if it holds nothing. */
	bool layout(const Table &t, Layout *l) const;
	/* The payload bit/s of table t. */
	s32 net(const Table &t) const;
	/* The baud on the line. */
	double baud() const { return SC_BAUD * pace; }
	/* The sync word of mark m: SC_SYNC unit-power symbols. */
	std::vector<std::complex<double>> sync(u8 m) const;
	/* The shaping filter: 144 taps at SC_SPS a symbol, unit power out
	   for unit-power symbols in; for a receiver, shift samples later
	   (its matched filter then gives the line shift samples on). */
	std::vector<double> pulse(double shift = 0) const;
	/* The unit-power point of value on a grid of bits bits. */
	std::complex<double> point(u32 value, u8 bits) const;
	/* The value of the point of a grid of bits bits nearest to z, and
	   that point in *p. */
	u32 slice(std::complex<double> z, u8 bits,
		  std::complex<double> *p) const;
};

/* The sign of each quarter of the sync word of mark m. */
void sc_quarters(u8 m, double *signs);

/* The transmitter (11.2 to 11.6). */
class ScTx : public Sender {
public:
	/* A transmitter of shape s. */
	explicit ScTx(const ScShape &s);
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
	/* See Sender. */
	s32 bps() const override
	{
		return shape_.net(next_ >= 0 ? next_table_ : table_);
	}
	/* See Sender. */
	void trim(double db) override;
	/* See Sender. */
	u64 clipped() const override { return clipped_; }

private:
	std::complex<double> symbol();
	void polarity_block(u8 bits);

	ScShape shape_;
	std::vector<std::complex<double>> sync_[4];
	Table table_;
	u8 id_ = 0;
	s16 next_ = -1;
	Table next_table_;
	s32 at_ = 0;
	BitReader reader_;
	bool wanting_ = false;
	std::deque<std::complex<double>> queue_;
	std::unique_ptr<TrellisGrid> grid_;
	std::unique_ptr<CellGrid> cells_;
	double sum_ = 0;
	Recent<std::complex<double>> recent_;
	/* the pulse's taps of each phase of a symbol */
	std::vector<double> phased_;
	Turning carrier_;
	s32 phase_ = 0;
	std::vector<double> pulse_;
	double gain_ = 0, trim_ = 1;
	u64 clipped_ = 0;
};

/* The receiver: D-Modem's own (11.7 tells what it must do).  It asks
   for the plain grid, the trellis code or the low-density code that
   carries the most. */
class ScRx : public Receiver {
public:
	/* A receiver of shape s. */
	explicit ScRx(const ScShape &s);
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
	/* See Receiver: the time of each sync word between two samples. */
	bool late(double *samples) override;
	/* See Receiver. */
	void steer(bool found) override { finding_ = !found; }
	/* See Receiver: once the far clock is found, late() is the delay
	   of the equaliser. */
	bool smooth_late() const override { return !finding_; }
	/* The table that the line bears, from what was measured. */
	Table load() const;
	/* From now, ask for code (the percentage of each codeword that is
	   data) and bits a symbol, as +VARC sets them; 0 for either leaves
	   it to the line. */
	void ask(u8 code, u8 bits)
	{
		ask_code_ = code;
		ask_bits_ = bits;
	}

	u64 losses = 0, syncs = 0;
	/* the blocks of the low-density code read, and those that did
	   not meet their checks */
	u64 ldpc_blocks = 0, ldpc_unread = 0;

private:
	enum Stage { HUNT, TRAIN, STEADY };
	using cd = std::complex<double>;

	cd at(s64 i) const;
	void hunt();
	void symbol();
	cd equalize(s64 centre);
	void adapt(cd err);
	void sync_check();
	void data(cd z);
	void finish_block();
	void propose();
	void lose();
	const CellGrid *cells_for(const Table &t);
	const TrellisGrid *trellis_for(const Table &t);

	ScShape shape_;
	std::vector<cd> sync0_;
	std::vector<double> pulse_;
	Turning carrier_;
	/* the line at baseband, and after the matched filter */
	Recent<cd> mixed_;
	Recent<double> mixed_real_;
	std::vector<cd> line_;
	s64 n_ = 0;
	Stage stage_ = HUNT;
	/* hunting: the best match so far */
	double best_ = 0;
	s64 best_at_ = -1;
	cd best_gain_;
	u8 best_mark_ = 0;
	/* the timing of the sync word between two samples: the best match
	   of the sample before, at and after the best one, and the shift
	   of the matched filter (samples); hunting starts at hunt_from_ */
	double before_ = 0, match_before_ = -1, match_after_ = -1;
	double shift_ = 0;
	s32 shifts_ = 0;
	s64 hunt_from_ = 0;
	bool even_ = true;      /* the matched filter is even (no shift) */
	/* the sync word two samples before the symbols' middles to two
	   after; the measure of late() that waits */
	cd near_[5];
	bool late_owed_ = false, finding_ = false;
	double late_ = 0;
	/* in step */
	bool locked_ = false;
	s16 id_ = 0;
	s64 centre_ = 0;        /* the sample of the next symbol */
	s32 symbol_ = 0;        /* of the superframe */
	std::vector<cd> taps_;
	/* the delay that the equaliser makes up, samples (see late()) */
	double eq_delay() const;
	/* the samples of the last equalize(), and their power */
	std::vector<cd> eq_in_;
	double eq_power_ = 0;
	cd heard_[4];
	double heard_e_ = 0;
	s32 missed_ = 0;
	/* the noise of each symbol measured */
	double noise_ = 0, signal_ = 0;
	s32 settled_ = 0, measured_n_ = 0;
	double measured_ = 0;   /* the SNR measured, power ratio */
	Table tables_[4];
	bool have_[4] = { true, false, false, false };
	/* the values of the block being read */
	std::vector<u32> block_;
	/* the symbols of the block being read, for the low-density code or
	   the trellis code, and their grids */
	std::vector<cd> heard_block_;
	std::unique_ptr<CellGrid> cells_;
	u16 cells_frame_ = 0;
	std::unique_ptr<TrellisGrid> trellis_;
	u16 trellis_frame_ = 0;
	std::deque<Arrived> arrived_;
	bool have_proposal_ = false;
	Table proposal_;
	double extra_db_ = 0;
	u8 ask_code_ = 0, ask_bits_ = 0;
	Table asked() const;
	s32 proposed_bits_ = 0, better_ = 0;
};

} // namespace varc
} // namespace dsp

#endif /* DSP_VARC_SC_H */
