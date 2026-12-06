/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_map.h - V.ARC's points (docs/varc-spec-details.md, 9.2): the
 *                 Gray-coded ladder of levels, the square or 2:1 grid of
 *                 a QAM point, and the bits of a block in the order the
 *                 modulations take them
 *
 *    D-Modem's own code, written from the specification.
 *
 */

#ifndef DSP_VARC_MAP_H
#define DSP_VARC_MAP_H

#include <cmath>
#include <complex>
#include <vector>

#include "dm_types.h"

namespace dsp {
namespace varc {

/* the most bits on one carrier or symbol */
const u8 MAX_BITS = 24;

/* The level (odd, -(2^bits - 1) to 2^bits - 1) of the Gray-coded value
   on a ladder of 2^bits levels. */
inline s32 pam_level(u32 value, u32 bits)
{
	if (!bits)
		return 0;
	u32 index = value;
	for (u32 shift = 1; shift < bits; shift <<= 1)
		index ^= index >> shift;
	s32 m = 1 << bits;
	return 2 * static_cast<s32>(index) - (m - 1);
}

/* The value of the level nearest to x on a ladder of 2^bits levels, and
   that level in *level. */
inline u32 pam_slice(double x, u32 bits, s32 *level)
{
	if (!bits) {
		*level = 0;
		return 0;
	}
	s64 m = static_cast<s64>(1) << bits;
	s64 index = static_cast<s64>(std::lround((x + (m - 1)) / 2.0));
	index = index < 0 ? 0 : index > m - 1 ? m - 1 : index;
	*level = static_cast<s32>(2 * index - (m - 1));
	return static_cast<u32>(index ^ (index >> 1));
}

/* The bits on the I axis and on the Q axis of a point of bits bits. */
inline void qam_split(u8 bits, u32 *bi, u32 *bq)
{
	*bi = (bits + 1u) / 2;
	*bq = bits / 2u;
}

/* The factor that gives a grid of bits bits a mean power of 1. */
inline double qam_scale(u8 bits)
{
	u32 bi, bq;
	qam_split(bits, &bi, &bq);
	double mi = static_cast<double>(1ull << bi);
	double mq = static_cast<double>(1ull << bq);
	double p = ((mi * mi - 1) + (mq * mq - 1)) / 3;
	return p > 0 ? 1 / std::sqrt(p) : 1;
}

/* The point of value on a grid of bits bits: the high bits on the I
   axis, the low bits on the Q axis. */
inline std::complex<double> qam_point(u32 value, u8 bits)
{
	u32 bi, bq;
	qam_split(bits, &bi, &bq);
	double s = qam_scale(bits);
	s32 q = pam_level(value & ((1u << bq) - 1), bq);
	s32 i = pam_level(value >> bq, bi);
	return { i * s, q * s };
}

/* The value of the point of a grid of bits bits nearest to z, and that
   point in *p (if p is not null). */
inline u32 qam_slice(std::complex<double> z, u8 bits,
		     std::complex<double> *p = nullptr)
{
	u32 bi, bq;
	qam_split(bits, &bi, &bq);
	double s = qam_scale(bits);
	s32 li, lq;
	u32 vi = pam_slice(z.real() / s, bi, &li);
	u32 vq = pam_slice(z.imag() / s, bq, &lq);
	if (p)
		*p = { li * s, lq * s };
	return vi << bq | vq;
}

/* The bits of a block, the first bit of a value first, each octet from
   its bit 0. */
class BitReader {
public:
	/* Read from the octets of o. */
	void init(const u8 *o, size_t n)
	{
		octets_.assign(o, o + n);
		at_ = 0;
	}
	/* The next count bits (0 after the end). */
	u32 take(u32 count)
	{
		u32 v = 0;
		for (u32 i = 0; i < count; i++, at_++) {
			size_t b = at_ / 8;
			if (b < octets_.size() && (octets_[b] >> (at_ % 8)) & 1)
				v |= 1u << i;
		}
		return v;
	}

private:
	std::vector<u8> octets_;
	size_t at_ = 0;
};

/* The reverse of BitReader. */
class BitWriter {
public:
	/* The count low bits of value. */
	void put(u32 value, u32 count)
	{
		for (u32 i = 0; i < count; i++, at_++) {
			if (at_ % 8 == 0)
				octets_.push_back(0);
			if ((value >> i) & 1)
				octets_.back() |= static_cast<u8>(1 << (at_ % 8));
		}
	}
	/* The octets so far, to len octets (cut or filled with 0); the
	   writer starts again. */
	std::vector<u8> finish(size_t len)
	{
		std::vector<u8> o;
		o.swap(octets_);
		o.resize(len, 0);
		at_ = 0;
		return o;
	}

private:
	std::vector<u8> octets_;
	size_t at_ = 0;
};

} // namespace varc
} // namespace dsp

#endif /* DSP_VARC_MAP_H */
