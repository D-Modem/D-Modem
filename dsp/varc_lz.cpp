/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_lz.cpp - V.ARC's LZ (varc_lz.h, docs/varc-spec-details.md,
 *                  12.2)
 *
 */

#include "varc_lz.h"

#include <algorithm>

namespace dsp {
namespace varc {

namespace {

const u64 MASK = LZ_WINDOW - 1;
const u32 TOP = 1u << 24;
const s32 MOVE = 5;
const s32 HASH_BITS = 16;
/* the places that the encoder tries for a match */
const s32 CHAIN = 48;

/* the range coder's encoder */
class RangeOut {
public:
	/* Bit b with the probability *p of a 0 (in 2048ths), which then
	   moves toward b. */
	void bit(u16 *p, u32 b)
	{
		u32 bound = (range_ >> 11) * *p;
		if (b == 0) {
			range_ = bound;
			*p = static_cast<u16>(*p + ((2048 - *p) >> MOVE));
		} else {
			low_ += bound;
			range_ -= bound;
			*p = static_cast<u16>(*p - (*p >> MOVE));
		}
		normalize();
	}

	/* The low bits bits of v, each with even odds, the highest
	   first. */
	void direct(u32 v, s32 bits)
	{
		for (s32 i = bits - 1; i >= 0; i--) {
			range_ >>= 1;
			if ((v >> i) & 1)
				low_ += range_;
			normalize();
		}
	}

	/* The low bits bits of v through the tree of probabilities p, the
	   highest bit first. */
	void tree(u16 *p, s32 bits, u32 v)
	{
		u32 node = 1;
		for (s32 i = bits - 1; i >= 0; i--) {
			u32 b = (v >> i) & 1;
			bit(&p[node], b);
			node = node << 1 | b;
		}
	}

	/* The end: what was coded, in *out. */
	void finish(std::vector<u8> *out)
	{
		for (s32 i = 0; i < 5; i++)
			shift();
		*out = std::move(out_);
	}

private:
	/* range_ back to 2^24 or more, an octet out for each 8 bits */
	void normalize()
	{
		while (range_ < TOP) {
			range_ <<= 8;
			shift();
		}
	}

	/* the top octet of low_ out (held while a carry can change it) */
	void shift()
	{
		if (low_ < 0xFF000000ull || low_ > 0xFFFFFFFFull) {
			u8 carry = static_cast<u8>(low_ >> 32);
			u8 o = cache_;
			do {
				out_.push_back(static_cast<u8>(o + carry));
				o = 0xFF;
			} while (--pending_ != 0);
			cache_ = static_cast<u8>(low_ >> 24);
		}
		pending_++;
		low_ = (low_ & 0x00FFFFFFull) << 8;
	}

	u64 low_ = 0;
	u32 range_ = 0xFFFFFFFFu;
	u8 cache_ = 0;
	u64 pending_ = 1;
	std::vector<u8> out_;
};

/* the range coder's decoder */
class RangeIn {
public:
	/* A decoder of coded. */
	explicit RangeIn(const std::vector<u8> &coded) : in_(coded)
	{
		/* the first octet is the encoder's cache, always 0 */
		at_ = 1;
		for (s32 i = 0; i < 4; i++)
			code_ = code_ << 8 | next();
	}

	/* A bit with the probability *p of a 0, which then moves. */
	u32 bit(u16 *p)
	{
		u32 bound = (range_ >> 11) * *p;
		u32 b;
		if (code_ < bound) {
			range_ = bound;
			*p = static_cast<u16>(*p + ((2048 - *p) >> MOVE));
			b = 0;
		} else {
			code_ -= bound;
			range_ -= bound;
			*p = static_cast<u16>(*p - (*p >> MOVE));
			b = 1;
		}
		normalize();
		return b;
	}

	/* bits bits with even odds, the highest first. */
	u32 direct(s32 bits)
	{
		u32 v = 0;
		for (s32 i = 0; i < bits; i++) {
			range_ >>= 1;
			u32 b = code_ >= range_ ? 1 : 0;
			if (b)
				code_ -= range_;
			v = v << 1 | b;
			normalize();
		}
		return v;
	}

	/* bits bits through the tree p. */
	u32 tree(u16 *p, s32 bits)
	{
		u32 node = 1;
		for (s32 i = 0; i < bits; i++)
			node = node << 1 | bit(&p[node]);
		return node - (1u << bits);
	}

	/* True if the decoder read more than the block holds. */
	bool overran() const { return at_ > in_.size() + 4; }

private:
	/* the next octet of the block, 0 past its end */
	u8 next()
	{
		u8 o = at_ < in_.size() ? in_[at_] : 0;
		at_++;
		return o;
	}

	/* range_ back to 2^24 or more, an octet in for each 8 bits */
	void normalize()
	{
		while (range_ < TOP) {
			range_ <<= 8;
			code_ = code_ << 8 | next();
		}
	}

	const std::vector<u8> &in_;
	size_t at_ = 0;
	u32 range_ = 0xFFFFFFFFu, code_ = 0;
};

/* v as 7 bits an octet, the lowest first, bit 7 set on all but the
   last */
void put_varint(size_t v, std::vector<u8> *out)
{
	while (v >= 0x80) {
		out->push_back(static_cast<u8>(v | 0x80));
		v >>= 7;
	}
	out->push_back(static_cast<u8>(v));
}

/* the varint at q[from]: false if it is not all there; *v SIZE_MAX if
   longer than five octets */
bool get_varint(const std::deque<u8> &q, size_t from, size_t *v,
		size_t *used)
{
	size_t x = 0;
	for (size_t i = 0; i < 5; i++) {
		if (from + i >= q.size())
			return false;
		u8 o = q[from + i];
		x |= static_cast<size_t>(o & 0x7F) << (7 * i);
		if (!(o & 0x80)) {
			*v = x;
			*used = i + 1;
			return true;
		}
	}
	*v = SIZE_MAX;
	*used = 5;
	return true;
}

/* the number of bits of v (0 for 0) */
s32 bit_length(u32 v)
{
	s32 n = 0;
	while (v) {
		n++;
		v >>= 1;
	}
	return n;
}

} // namespace

/* See varc_lz.h. */
LzModel::LzModel()
{
	is_match.fill(1024);
	is_rep.fill(1024);
	len_choice.fill(1024);
	len_low.fill(1024);
	len_mid.fill(1024);
	len_high.fill(1024);
	for (auto &a : literal)
		a.fill(1024);
	for (auto &a : dist_bits)
		a.fill(1024);
	dist_next.fill(1024);
	dist_low.fill(1024);
}

/* See varc_lz.h. */
LzEncoder::LzEncoder()
	: ring_(LZ_WINDOW, 0), head_(1u << HASH_BITS, -1), prev_(LZ_WINDOW, -1)
{
}

/* the hash of three octets */
static u32 hash3(u8 a, u8 b, u8 c)
{
	u32 key = a | static_cast<u32>(b) << 8 | static_cast<u32>(c) << 16;
	return (key * 2654435761u) >> (32 - HASH_BITS);
}

/* n octets into the history, each three a place to find a match */
void LzEncoder::keep(const u8 *in, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		ring_[pos_ & MASK] = in[i];
		pos_++;
		if (pos_ >= 3) {
			u64 p = pos_ - 3;
			u32 h = hash3(ring_[p & MASK], ring_[(p + 1) & MASK],
				      ring_[(p + 2) & MASK]);
			prev_[p & MASK] = head_[h];
			head_[h] = static_cast<s64>(p);
		}
	}
}

/* octet pos of the stream: in the history, or in[i] on (pos_ is the
   place of in[i]) */
u8 LzEncoder::at(u64 pos, const u8 *in, size_t i) const
{
	return pos < pos_ ? ring_[pos & MASK] : in[i + (pos - pos_)];
}

/* the longest match for in[i] on, of the n of in: its length (0 for
   none) and its distance in *dist */
s32 LzEncoder::longest(const u8 *in, size_t n, size_t i, u32 *dist) const
{
	size_t left = n - i;
	if (left < static_cast<size_t>(LZ_MIN_MATCH))
		return 0;
	s32 most = static_cast<s32>(std::min<size_t>(left, LZ_MAX_MATCH));
	s32 best = 0;
	auto try_from = [&](u64 from) {
		/* a match that differs at the length of the best so far is
		   not longer: most candidates go on one octet */
		if (best > 0 && at(from + static_cast<u64>(best), in, i) !=
		    in[i + static_cast<size_t>(best)])
			return;
		s32 k = 0;
		while (k < most && at(from + static_cast<u64>(k), in, i) ==
		       in[i + static_cast<size_t>(k)])
			k++;
		if (k >= LZ_MIN_MATCH && k > best) {
			best = k;
			*dist = static_cast<u32>(pos_ - from);
		}
	};
	/* the last distance first: it costs the least */
	if (m_.rep <= pos_ && m_.rep < static_cast<u32>(LZ_WINDOW))
		try_from(pos_ - m_.rep);
	s64 from = head_[hash3(in[i], in[i + 1], in[i + 2])];
	for (s32 c = 0; c < CHAIN && best < most; c++) {
		if (from < 0 || static_cast<u64>(from) >= pos_ ||
		    pos_ - static_cast<u64>(from) >=
			    static_cast<u64>(LZ_WINDOW - LZ_MAX_MATCH))
			break;
		try_from(static_cast<u64>(from));
		from = prev_[static_cast<u64>(from) & MASK];
	}
	return best;
}

/* See varc_lz.h. */
void LzEncoder::encode(const u8 *in, size_t n, std::vector<u8> *out)
{
	for (size_t i = 0; i < n; i += LZ_BLOCK)
		block(in + i, std::min<size_t>(n - i, LZ_BLOCK), out);
}

/* one block of n octets */
void LzEncoder::block(const u8 *in, size_t n, std::vector<u8> *out)
{
	if (n == 0)
		return;
	if (n < static_cast<size_t>(LZ_STORED_UNDER)) {
		put_varint(n << 1, out);
		out->insert(out->end(), in, in + n);
		keep(in, n);
		m_.before = in[n - 1];
		m_.after_match = 0;
		return;
	}
	RangeOut rc;
	size_t i = 0;
	while (i < n) {
		u32 dist = 0;
		s32 len = longest(in, n, i, &dist);
		s32 st = m_.after_match;
		if (len == 0) {
			rc.bit(&m_.is_match[st], 0);
			rc.tree(m_.literal[m_.before >> 5].data(), 8, in[i]);
			keep(in + i, 1);
			m_.before = in[i];
			m_.after_match = 0;
			i++;
			continue;
		}
		rc.bit(&m_.is_match[st], 1);
		bool again = dist == m_.rep;
		rc.bit(&m_.is_rep[st], again ? 1 : 0);
		u32 k = static_cast<u32>(len - LZ_MIN_MATCH);
		if (k < 8) {
			rc.bit(&m_.len_choice[0], 0);
			rc.tree(m_.len_low.data(), 3, k);
		} else if (k < 16) {
			rc.bit(&m_.len_choice[0], 1);
			rc.bit(&m_.len_choice[1], 0);
			rc.tree(m_.len_mid.data(), 3, k - 8);
		} else {
			rc.bit(&m_.len_choice[0], 1);
			rc.bit(&m_.len_choice[1], 1);
			rc.tree(m_.len_high.data(), 8, k - 16);
		}
		if (!again) {
			s32 bits = bit_length(dist);
			rc.tree(m_.dist_bits[std::min<u32>(k, 3)].data(), 5,
				static_cast<u32>(bits));
			if (bits >= 2) {
				s32 below = bits - 1;
				u32 rest = dist & ((1u << below) - 1);
				rc.bit(&m_.dist_next[static_cast<size_t>(bits)],
				       (rest >> (below - 1)) & 1);
				s32 left = below - 1;
				u32 low = rest & ((1u << left) - 1);
				if (left > 4) {
					rc.direct(low >> 4, left - 4);
					rc.tree(m_.dist_low.data(), 4, low & 15);
				} else if (left > 0) {
					rc.direct(low, left);
				}
			}
			m_.rep = dist;
		}
		keep(in + i, static_cast<size_t>(len));
		i += static_cast<size_t>(len);
		m_.before = in[i - 1];
		m_.after_match = 1;
	}
	std::vector<u8> coded;
	rc.finish(&coded);
	put_varint(n << 1 | 1, out);
	put_varint(coded.size(), out);
	out->insert(out->end(), coded.begin(), coded.end());
}

/* See varc_lz.h. */
LzDecoder::LzDecoder() : ring_(LZ_WINDOW, 0)
{
}

/* one octet of the stream out, and into the history */
void LzDecoder::put(u8 o, std::vector<u8> *out)
{
	ring_[pos_ & MASK] = o;
	pos_++;
	out->push_back(o);
}

/* See varc_lz.h. */
bool LzDecoder::decode(const u8 *in, size_t n, std::vector<u8> *out)
{
	if (broken_)
		return false;
	waiting_.insert(waiting_.end(), in, in + n);
	for (;;) {
		size_t head, used;
		if (!get_varint(waiting_, 0, &head, &used))
			return true;
		size_t len = head >> 1;
		if (head == SIZE_MAX || len == 0 ||
		    len > static_cast<size_t>(LZ_BLOCK)) {
			broken_ = true;
			return false;
		}
		if (!(head & 1)) {
			if (waiting_.size() < used + len)
				return true;
			waiting_.erase(waiting_.begin(),
				       waiting_.begin() +
					       static_cast<long>(used));
			for (size_t i = 0; i < len; i++) {
				u8 o = waiting_.front();
				waiting_.pop_front();
				put(o, out);
				m_.before = o;
			}
			m_.after_match = 0;
			continue;
		}
		size_t size, more;
		if (!get_varint(waiting_, used, &size, &more))
			return true;
		if (size == SIZE_MAX || size > 2 * len + 64) {
			broken_ = true;
			return false;
		}
		if (waiting_.size() < used + more + size)
			return true;
		waiting_.erase(waiting_.begin(),
			       waiting_.begin() + static_cast<long>(used + more));
		std::vector<u8> coded(waiting_.begin(),
				      waiting_.begin() + static_cast<long>(size));
		waiting_.erase(waiting_.begin(),
			       waiting_.begin() + static_cast<long>(size));
		if (!block(coded, len, out)) {
			broken_ = true;
			return false;
		}
	}
}

/* one coded block of len octets of the stream */
bool LzDecoder::block(const std::vector<u8> &coded, size_t len,
		      std::vector<u8> *out)
{
	RangeIn rc(coded);
	size_t done = 0;
	while (done < len) {
		s32 st = m_.after_match;
		if (rc.bit(&m_.is_match[st]) == 0) {
			u8 o = static_cast<u8>(
				rc.tree(m_.literal[m_.before >> 5].data(), 8));
			put(o, out);
			m_.before = o;
			m_.after_match = 0;
			done++;
			continue;
		}
		bool again = rc.bit(&m_.is_rep[st]) == 1;
		u32 k;
		if (rc.bit(&m_.len_choice[0]) == 0)
			k = rc.tree(m_.len_low.data(), 3);
		else if (rc.bit(&m_.len_choice[1]) == 0)
			k = 8 + rc.tree(m_.len_mid.data(), 3);
		else
			k = 16 + rc.tree(m_.len_high.data(), 8);
		size_t count = k + LZ_MIN_MATCH;
		if (!again) {
			u32 bits = rc.tree(
				m_.dist_bits[std::min<u32>(k, 3)].data(), 5);
			u32 d = bits >= 1 ? 1 : 0;
			if (bits >= 2) {
				u32 below = bits - 1;
				u32 rest = rc.bit(&m_.dist_next[bits]) <<
					(below - 1);
				s32 left = static_cast<s32>(below) - 1;
				if (left > 4) {
					rest |= rc.direct(left - 4) << 4;
					rest |= rc.tree(m_.dist_low.data(), 4);
				} else if (left > 0) {
					rest |= rc.direct(left);
				}
				d = 1u << below | rest;
			}
			m_.rep = d;
		}
		u64 dist = m_.rep;
		if (dist == 0 || dist > pos_ ||
		    dist >= static_cast<u64>(LZ_WINDOW) || done + count > len ||
		    rc.overran())
			return false;
		for (size_t i = 0; i < count; i++)
			put(ring_[(pos_ - dist) & MASK], out);
		m_.before = ring_[(pos_ - 1) & MASK];
		m_.after_match = 1;
		done += count;
	}
	return !rc.overran();
}

} // namespace varc
} // namespace dsp
