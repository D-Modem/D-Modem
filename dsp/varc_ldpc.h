/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_ldpc.h - the low-density parity-check code of V.ARC/QAM on a
 *                  wide line (docs/varc-spec-details.md, 11.10): a
 *                  quasi-cyclic code of 7936 bits with 6696 data bits,
 *                  and the grid of cells that it goes on.  Four bits of
 *                  each symbol are the code's: they select which of the
 *                  16 kinds of point the symbol is.  The other bits
 *                  select a cell of 16 points, with the shell mapper of
 *                  the trellis code's grid.
 *
 *    D-Modem's own code, written from the specification.
 *
 */

#ifndef DSP_VARC_LDPC_H
#define DSP_VARC_LDPC_H

#include <array>
#include <complex>
#include <vector>

#include "varc_map.h"

namespace dsp {
namespace varc {

/* the side of each square of the check matrix, its rows and columns of
   squares */
const s32 LDPC_SIDE = 248;
const s32 LDPC_ROWS = 5;
const s32 LDPC_COLUMNS = 32;
/* the bits of a codeword, and its data bits */
const s32 LDPC_LENGTH = LDPC_COLUMNS * LDPC_SIDE;
const s32 LDPC_DATA = (LDPC_COLUMNS - LDPC_ROWS) * LDPC_SIDE;

/* One square of the check matrix: in its row of squares, the column of
   squares and the turn of the identity. */
struct LdpcSquare {
	u8 column;
	u8 turn;
};

/* The squares of row r (0 to LDPC_ROWS - 1) of the check matrix. */
const std::vector<LdpcSquare> &ldpc_row(s32 r);

/* The codeword of data (LDPC_DATA bits, one a value): the data, then
   the check bits. */
std::vector<u8> ldpc_encode(const std::vector<u8> &data);

/* True if word (LDPC_LENGTH bits) meets every check. */
bool ldpc_holds(const std::vector<u8> &word);

/* The codeword nearest to sure (LDPC_LENGTH values: how sure the
   receiver is of each bit, positive for a 0) in *word: true if it meets
   every check. */
bool ldpc_decode(const std::vector<f32> &sure, std::vector<u8> *word);

/* The decoder of ldpc_decode() in steps, so that a receiver can spread
   a long decode over many calls (issue 388: one decode that does not
   meet its checks takes more time than an audio frame on a small CPU).
   One step is one row of squares of the check matrix; a turn is
   LDPC_ROWS steps.  The result is bit-exact with ldpc_decode(). */
class LdpcDecoder {
public:
	/* Start on sure (as ldpc_decode()). */
	void start(const std::vector<f32> &sure);
	/* Up to n steps more: true when the decode is over (the word meets
	   every check, or all of the turns are done). */
	bool step(s32 n);
	/* The decode is over. */
	bool done() const { return done_; }
	/* The word met every check. */
	bool read() const { return read_; }
	/* The word (LDPC_LENGTH bits, one a value). */
	const std::vector<u8> &word() const { return word_; }

private:
	std::vector<f32> total_, q_;
	std::vector<std::vector<f32>> told_;
	std::vector<u8> word_;
	s32 turn_ = 0, row_ = 0;
	bool done_ = false, read_ = false;
};

/* the symbols of a shell mapper's frame, and of a block (one codeword
   at four bits a symbol), and the frames of a block */
const s32 CELLS_FRAME = 8;
const s32 CELLS_BLOCK = LDPC_LENGTH / 4;
const s32 CELLS_FRAMES = CELLS_BLOCK / CELLS_FRAME;
/* the code's data bits of a frame, the fewest and the most data bits
   of a frame */
const u16 CELLS_CODED = LDPC_DATA / CELLS_FRAMES;
const u16 CELLS_LISTED = 80;
const u16 CELLS_QUARTER = 2 * CELLS_FRAME;
const u16 CELLS_LEAST = CELLS_CODED + 9;
const u16 CELLS_MOST = CELLS_CODED + CELLS_LISTED + 6 * CELLS_QUARTER;

/* The grid of the code for one number of data bits a frame. */
class CellGrid {
public:
	/* The grid of frame_bits data bits a frame (limited to
	   CELLS_LEAST to CELLS_MOST). */
	explicit CellGrid(u16 frame_bits);
	/* The data bits of a block of frame_bits bits a frame. */
	static s32 block_bits(u16 frame_bits)
	{
		return CELLS_FRAMES * frame_bits;
	}
	/* The CELLS_BLOCK symbols of a block from the bits of r: the
	   code's data first, then frame by frame the cells. */
	std::vector<std::complex<f64>> encode(BitReader *r) const;
	/* The bits of a block from its symbols heard (CELLS_BLOCK, at unit
	   power, with noise of power noise) to w: true if the codeword met
	   every check. */
	bool decode(const std::vector<std::complex<f64>> &heard,
		    f64 noise, BitWriter *w) const;
	/* decode() in its parts: how sure the receiver is of each bit of
	   the codeword (for LdpcDecoder), and the bits of the block from
	   the decoded word (the code's data, then the cells) to w. */
	std::vector<f32> sure(const std::vector<std::complex<f64>> &heard,
			      f64 noise) const;
	void unmap(const std::vector<std::complex<f64>> &heard,
		   const std::vector<u8> &word, BitWriter *w) const;
	/* The rings of the frame of number n. */
	std::array<s32, CELLS_FRAME> rings_for(u64 n) const;
	/* The number of the frame of rings r (rings_for() in reverse). */
	u64 number_of(const std::array<s32, CELLS_FRAME> &r) const;
	/* The bits that select the rings of a frame. */
	u32 shell_bits() const { return shell_bits_; }
	/* The number of rings. */
	s32 rings() const { return rings_; }
	/* What a point of whole odd numbers is multiplied by for unit
	   power. */
	f64 scale() const { return scale_; }

private:
	void halve(const std::vector<u64> &ways, s32 total, u64 n, s32 half,
		   s32 *out) const;
	void pair(s32 total, u64 n, s32 *out) const;
	s32 rank_at(s32 a, s32 b) const;
	u32 inner_bits_ = 0, shell_bits_ = 0, fine_ = 0;
	s32 rings_ = 1;
	/* the listed cells, innermost first, and the rank of each cell
	   of the square of 2 half_ a side (-1: not listed) */
	std::vector<std::pair<s16, s16>> cells_;
	std::vector<s32> rank_;
	s32 half_ = 0;
	f64 scale_ = 1;
	std::vector<u64> g2_, g4_, g8_, below_;
};

} // namespace varc
} // namespace dsp

#endif /* DSP_VARC_LDPC_H */
