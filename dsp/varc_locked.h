/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_locked.h - V.ARC/PCM locked to G.711 (docs/varc-spec-details.md,
 *                    10): each sample is one codeword of the sender's
 *                    law.  The sync word is in the signs, the starting
 *                    table is one bit a sample (the sign) and steps
 *                    through the 128 sizes, and the receiver selects a
 *                    set of codewords that arrive apart: 2 to 128, a
 *                    power of 2.
 *
 *    D-Modem's own code, written from the specification.
 *
 */

#ifndef DSP_VARC_LOCKED_H
#define DSP_VARC_LOCKED_H

#include <deque>
#include <vector>

#include "varc.h"

namespace dsp {
namespace varc {

/* the samples of a sync word, and of a block */
const s32 LOCKED_SYNC = 48;
const s32 LOCKED_BLOCK = 952;
/* the octets of a block for each bit a sample */
const s32 LOCKED_OCTETS_A_BIT = LOCKED_BLOCK / 8;
/* the most bits a sample, and the fewest that the mode is worth */
const u8 LOCKED_MOST = 7;
const u8 LOCKED_FEWEST = 3;
/* bits 0 to 6 of each codeword of a sync word */
const u8 LOCKED_SYNC_SIZE = 0x2A;

/* The signs of the sync word of mark m: 48 bits, the first sign in bit
   47 (1 is positive). */
u64 locked_sync(u8 mark);
/* Bits 0 to 6 of codeword place of a block of the starting table. */
u8 locked_size(s32 place);
/* The layout of a block of bits bits a sample and check check
   octets. */
Layout locked_layout(s32 bits, u8 check);
/* The payload bit/s at 8000 codewords a second. */
s32 locked_bps(s32 bits, u8 check);
/* The set of a table: its codewords, lowest first; empty if the table
   is not a set. */
std::vector<u8> locked_set(const Table &t);
/* The table of set s with check check octets. */
Table locked_table(u8 check, const std::vector<u8> &s);

/* The transmitter: the codewords of the sender's law. */
class LockedTx : public Sender {
public:
	/* See Sender. */
	bool wants(Layout *l) const override;
	/* See Sender. */
	void give(const u8 *line) override;
	/* See Sender: the next codeword. */
	double next() override { return next_octet(); }
	/* The next codeword. */
	u8 next_octet();
	/* See Sender. */
	void adopt(u8 mark, const Table &t) override;
	/* See Sender. */
	void reset() override { next_ = 0; }
	/* See Sender. */
	u8 id() const override
	{
		return next_ >= 0 ? static_cast<u8>(next_) : id_;
	}
	/* See Sender: of the mark of id(). */
	s32 bps() const override;

private:
	s32 bits() const;
	bool bit(s32 place) const;

	u8 id_ = 0;
	s16 next_ = -1;
	s32 at_ = 0;
	bool wanting_ = true;
	std::vector<u8> block_;
	std::vector<u8> sets_[4];
	u8 check_[4] = { 48, 48, 48, 48 };
};

/* The receiver: it learns what each codeword of the far end arrives
   as, and selects the set. */
class LockedRx : public Receiver {
public:
	/* The receiver of a line in A-law (alaw) or mu-law. */
	explicit LockedRx(bool alaw);
	/* See Receiver: the codeword. */
	void feed(double x) override { feed_octet(static_cast<u8>(x)); }
	/* One codeword off the line. */
	void feed_octet(u8 octet);
	/* See Receiver. */
	bool take(Arrived *a) override;
	/* See Receiver. */
	bool proposal(Table *t) override;
	/* See Receiver. */
	void expect(u8 mark, const Table &t) override;
	/* See Receiver. */
	s16 id() const override { return id_; }
	/* See Receiver: db 0 asks for the full code, more than 0 for a bit
	   a sample less. */
	void back_off(double db) override;
	/* See Receiver. */
	void remeasure(double db) override;
	/* See Receiver. */
	Health health() const override;
	/* See Receiver. */
	s32 bps() const override;
	/* See Receiver. */
	bool direct() const override { return true; }
	/* The bits a sample of the set last asked for, 0 for none. */
	s32 asked_bits() const;
	/* True if the line is learnt and has no set of LOCKED_FEWEST
	   bits. */
	bool hopeless() const { return hopeless_; }

	u64 blocks = 0, erased = 0, losses = 0;

private:
	/* what one codeword of the far end arrived as */
	struct Seen {
		u32 times = 0;
		double sum = 0, least = 0, most = 0;
		std::vector<double> ways;
		bool moves = false;

		/* One more arrival at level x. */
		void add(double x);
		/* The mean level. */
		double mean() const { return times ? sum / times : 0; }
		/* How far it moves: 0 for one of a few levels. */
		double spread() const { return moves ? (most - least) / 2 : 0; }
	};
	/* where each codeword of a set arrives, and how near a sample must
	   be */
	struct Slicer {
		std::vector<std::pair<double, s32>> at;
		double near = 0;
		s32 bits = 0;
	};

	s16 word(u32 slack) const;
	void found(u8 mark);
	std::vector<u8> select() const;
	void choose();
	void code(u8 check);
	void finish();

	double levels_[256] = {};
	double quiet_ = 0;
	u64 signs_ = 0;
	bool in_block_ = false;
	std::vector<double> block_;
	s32 between_ = 0;
	s16 id_ = -1;
	s32 missed_ = 0;
	std::deque<Arrived> arrived_;
	std::vector<Seen> seen_;
	s32 learnt_ = 0;
	u8 most_ = LOCKED_MOST;
	std::vector<u8> asked_set_;
	bool hopeless_ = false;
	bool have_proposal_ = false;
	Table proposal_;
	Slicer slicers_[4];
	u8 check_[4] = { 48, 48, 48, 48 };
	u8 asked_ = 48;
	s32 clean_ = 0;
};

} // namespace varc
} // namespace dsp

#endif /* DSP_VARC_LOCKED_H */
