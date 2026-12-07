/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_lz.h - V.ARC's LZ (docs/varc-spec-details.md, 12.2): matches
 *                against the last 256 KiB of the stream and a range
 *                coder with adaptive probabilities, in blocks that the
 *                far end can read as soon as each arrives.
 *
 *    D-Modem's own code, written from the specification.  The encoder's
 *    search for matches is D-Modem's; the format is the specification's.
 *
 */

#ifndef DSP_VARC_LZ_H
#define DSP_VARC_LZ_H

#include <array>
#include <deque>
#include <vector>

#include "dm_types.h"

namespace dsp {
namespace varc {

/* the history, the shortest and longest match, and the smallest block
   that the encoder codes (a shorter one goes as it is) */
const s32 LZ_WINDOW = 1 << 18;
const s32 LZ_MIN_MATCH = 3;
const s32 LZ_MAX_MATCH = LZ_MIN_MATCH + 255;
const s32 LZ_STORED_UNDER = 24;
/* the most octets in a block */
const s32 LZ_BLOCK = LZ_WINDOW / 4;

/* What both ends learn of the stream: the same at each end. */
struct LzModel {
	using Probs8 = std::array<u16, 8>;
	std::array<u16, 2> is_match, is_rep, len_choice;
	Probs8 len_low, len_mid;
	std::array<u16, 256> len_high;
	std::array<std::array<u16, 256>, 8> literal;
	std::array<std::array<u16, 32>, 4> dist_bits;
	std::array<u16, 32> dist_next;
	std::array<u16, 16> dist_low;
	u32 rep = 1;            /* the last distance */
	s32 after_match = 0;    /* 1 if the last item was a match */
	u8 before = 0;          /* the last octet */

	/* The model at the start: each probability one half. */
	LzModel();
};

/* The encoder. */
class LzEncoder {
public:
	/* An encoder at the start of the stream. */
	LzEncoder();
	/* n octets of the stream: the blocks for them at the end of
	   *out. */
	void encode(const u8 *in, size_t n, std::vector<u8> *out);

private:
	void block(const u8 *in, size_t n, std::vector<u8> *out);
	void keep(const u8 *in, size_t n);
	s32 longest(const u8 *in, size_t n, size_t i, u32 *dist) const;
	u8 at(u64 pos, const u8 *in, size_t i) const;

	LzModel m_;
	std::vector<u8> ring_;
	u64 pos_ = 0;
	std::vector<s64> head_, prev_;
};

/* The decoder. */
class LzDecoder {
public:
	/* A decoder at the start of the stream. */
	LzDecoder();
	/* n octets as they arrived, cut anywhere: the stream of each whole
	   block at the end of *out.  False if the octets are not a stream
	   of this format (the decoder then stays broken). */
	bool decode(const u8 *in, size_t n, std::vector<u8> *out);

private:
	bool block(const std::vector<u8> &coded, size_t len,
		   std::vector<u8> *out);
	void put(u8 o, std::vector<u8> *out);

	LzModel m_;
	std::vector<u8> ring_;
	u64 pos_ = 0;
	std::deque<u8> waiting_;
	bool broken_ = false;
};

} // namespace varc
} // namespace dsp

#endif /* DSP_VARC_LZ_H */
