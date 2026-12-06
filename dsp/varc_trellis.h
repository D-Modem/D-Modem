/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_trellis.h - the trellis code and the shell mapper of V.ARC/QAM
 *                     (docs/varc-spec-details.md, 11.6): a grid of eight
 *                     subsets, a 64-state code of rate 2/3 that selects
 *                     the subset of each point, and the rings of a frame
 *                     of eight symbols from the number of the frame.  The
 *                     transmitter's half: a D-Modem receiver asks for
 *                     plain grids.
 *
 *    D-Modem's own code, written from the specification.
 *
 */

#ifndef DSP_VARC_TRELLIS_H
#define DSP_VARC_TRELLIS_H

#include <array>
#include <complex>
#include <vector>

#include "varc_map.h"

namespace dsp {
namespace varc {

/* the symbols of a frame, and at the end of a block that bring the code
   back to state 0 */
const s32 TRELLIS_FRAME = 8;
const s32 TRELLIS_TAIL = 4;
/* the data bits of a frame: the fewest, the most, the most of a listed
   grid */
const u16 TRELLIS_LEAST = 24;
const u16 TRELLIS_LISTED = 100;
const u16 TRELLIS_MOST = TRELLIS_LISTED + 6 * 2 * TRELLIS_FRAME;

/* The subset (0 to 7) of the point (x, y) of odd whole numbers. */
s32 trellis_subset(s32 x, s32 y);
/* One step of the encoder from state with the two bits read: the bit
   that it adds, and the next state in *next. */
u8 trellis_step(u8 state, u8 read, u8 *next);

/* The grid of one number of data bits a frame. */
class TrellisGrid {
public:
	/* The grid of frame_bits data bits a frame (limited to
	   TRELLIS_LEAST to TRELLIS_MOST). */
	explicit TrellisGrid(u16 frame_bits);
	/* The data bits of a block of symbols symbols of frame_bits bits a
	   frame. */
	static s32 block_bits(u16 frame_bits, s32 symbols);
	/* The symbols of a block of symbols symbols from the bits of r. */
	std::vector<std::complex<double>> encode(BitReader *r,
						 s32 symbols) const;
	/* The bits of a block of symbols symbols heard (at unit power)
	   to w: the Viterbi decoder of the code, then the nearest point of
	   each subset that it gives. */
	void decode(const std::vector<std::complex<double>> &heard,
		    s32 symbols, BitWriter *w) const;
	/* The rings of the frame of number n. */
	std::array<s32, TRELLIS_FRAME> rings_for(u64 n) const;
	/* The number of the frame of rings r (rings_for() in reverse). */
	u64 number_of(const std::array<s32, TRELLIS_FRAME> &r) const;
	/* What a point of whole odd numbers is multiplied by for unit
	   power. */
	double scale() const { return scale_; }
	/* The point of subset s, rank (in the subset) rank and place
	   (in its tile), at unit power. */
	std::complex<double> point(s32 s, s32 rank, u32 place) const;
	/* The bits that select the rings of a frame. */
	u32 shell_bits() const { return shell_bits_; }
	/* The number of rings. */
	s32 rings() const { return rings_; }

private:
	void halve(const std::vector<u64> &ways, s32 total, u64 n, s32 half,
		   s32 *out) const;
	void pair(s32 total, u64 n, s32 *out) const;
	void put(std::vector<std::complex<double>> *out, BitReader *r,
		 u8 *state, u8 read, s32 ring) const;
	double nearest(s32 w, double u, double v, s32 *x, s32 *y) const;
	void place_of(s32 w, double u, double v, s32 x, s32 y, s32 *rank,
		      u32 *place) const;

	u16 frame_bits_;
	u32 shell_bits_ = 0, inner_bits_ = 0, fine_ = 0;
	s32 rings_ = 1;
	std::vector<std::pair<s16, s16>> points_[8];
	double scale_ = 1;
	std::vector<u64> g2_, g4_, g8_, below_;
	std::vector<std::array<u8, TRELLIS_TAIL>> home_;
	/* the rank in its subset of each listed point of the square of 2
	   half_ points a side (-1: not listed) */
	std::vector<s32> rank_;
	s32 half_ = 0;
};

} // namespace varc
} // namespace dsp

#endif /* DSP_VARC_TRELLIS_H */
