/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_trellis.cpp - the trellis code and the shell mapper of V.ARC/QAM
 *                       (varc_trellis.h, docs/varc-spec-details.md, 11.6)
 *
 */

#include "varc_trellis.h"

#include <algorithm>
#include <cmath>
#include <tuple>

namespace dsp {
namespace varc {

/* the delay elements of the encoder, and its parity-check polynomials
   (octal) */
static const u32 NU = 6;
static const u32 H0 = 0105, H1 = 032, H2 = 060;
/* the bits that a frame gains each time that a point becomes 4 */
static const u16 QUARTER = 2 * TRELLIS_FRAME;

/* See varc_trellis.h. */
s32 trellis_subset(s32 x, s32 y)
{
	s32 a = (x - 1) >> 1, b = (y - 1) >> 1;
	s32 alpha = a & 1, beta = b & 1;
	s32 gamma = ((a >> 1) + (b >> 1)) & 1;
	return (alpha ^ beta) | alpha << 1 | gamma << 2;
}

/* See varc_trellis.h. */
u8 trellis_step(u8 state, u8 read, u8 *next)
{
	u32 z1 = read & 1u, z2 = (read >> 1) & 1u, z0 = state & 1u;
	u32 n = state >> 1;
	for (u32 k = 1; k <= NU; k++) {
		u32 bit = ((H0 >> k) & 1 & z0) ^ ((H1 >> k) & 1 & z1) ^
			((H2 >> k) & 1 & z2);
		n ^= bit << (k - 1);
	}
	*next = static_cast<u8>(n);
	return static_cast<u8>(z0);
}

/* the three bits of subset w: the column of a pair, the row, and the
   colour of the chessboard of pairs */
static void subset_bits(s32 w, s32 *alpha, s32 *beta, s32 *gamma)
{
	*alpha = (w >> 1) & 1;
	*beta = ((w >> 1) ^ w) & 1;
	*gamma = (w >> 2) & 1;
}

/* the point (x, y) of subset w as a square (u, v) of its chessboard */
static void square_of(s32 w, s32 x, s32 y, s32 *u, s32 *v)
{
	s32 al, be, ga;
	subset_bits(w, &al, &be, &ga);
	s32 a = (x - 2 * al - 1) >> 2, b = (y - 2 * be - 1) >> 2;
	*u = (a + b - ga) >> 1;
	*v = (a - b - ga) >> 1;
}

/* square_of() in reverse */
static void point_of(s32 w, s32 u, s32 v, s32 *x, s32 *y)
{
	s32 al, be, ga;
	subset_bits(w, &al, &be, &ga);
	*x = 4 * (u + v + ga) + 2 * al + 1;
	*y = 4 * (u - v) + 2 * be + 1;
}

/* the point of a wide grid: the listed point (x, y) of subset w, place
   (px, py) in its tile of 2^fine points a side */
static void tiled(s32 w, u32 fine, s32 x, s32 y, s32 px, s32 py, s32 *ox,
		  s32 *oy)
{
	if (!fine) {
		*ox = x;
		*oy = y;
		return;
	}
	s32 u, v;
	square_of(w, x, y, &u, &v);
	s32 half = 1 << (fine - 1);
	point_of(w, (u << fine) + px - half, (v << fine) + py - half, ox, oy);
}

/* twice the middle of the tile of a listed point */
static void middle(s32 w, u32 fine, s32 x, s32 y, s32 *mx, s32 *my)
{
	if (!fine) {
		*mx = 2 * x;
		*my = 2 * y;
		return;
	}
	s32 half = 1 << (fine - 1), lx, ly, hx, hy;
	tiled(w, fine, x, y, half - 1, half - 1, &lx, &ly);
	tiled(w, fine, x, y, half, half, &hx, &hy);
	*mx = lx + hx;
	*my = ly + hy;
}

/* the polynomial product of a and b */
static std::vector<u64> convolve(const std::vector<u64> &a,
				 const std::vector<u64> &b)
{
	std::vector<u64> out(a.size() + b.size() - 1, 0);
	for (size_t i = 0; i < a.size(); i++)
		for (size_t j = 0; j < b.size(); j++)
			out[i + j] += a[i] * b[j];
	return out;
}

/* See varc_trellis.h. */
TrellisGrid::TrellisGrid(u16 frame_bits)
{
	frame_bits = std::min(std::max(frame_bits, TRELLIS_LEAST),
			      TRELLIS_MOST);
	frame_bits_ = frame_bits;
	/* past a list, each point becomes a tile of 4^fine points */
	fine_ = frame_bits > TRELLIS_LISTED ?
		(frame_bits - TRELLIS_LISTED + QUARTER - 1) / QUARTER : 0;
	u32 listed = frame_bits - fine_ * QUARTER;
	/* two bits a symbol for the code; of the rest, about three a
	   symbol select the rings */
	u32 rest = listed - 2 * TRELLIS_FRAME;
	inner_bits_ = rest / TRELLIS_FRAME > 3 ? rest / TRELLIS_FRAME - 3 : 0;
	shell_bits_ = rest - TRELLIS_FRAME * inner_bits_;
	rings_ = shell_bits_ == 0 ? 1 :
		static_cast<s32>(std::ceil(1.2 * std::pow(2.0, shell_bits_ /
							  8.0)));
	s32 each = rings_ << inner_bits_;

	/* the points near the middle, by subset, then by energy */
	s32 half = (static_cast<s32>(std::ceil(std::sqrt(
		4.0 * each * 8.0 / M_PI))) / 2 + 6) & ~1;
	for (s32 a = -half; a < half; a++)
		for (s32 b = -half; b < half; b++) {
			s32 x = 2 * a + 1, y = 2 * b + 1;
			points_[trellis_subset(x, y)].emplace_back(x, y);
		}
	for (s32 w = 0; w < 8; w++) {
		auto key = [&](const std::pair<s16, s16> &p) {
			s32 mx, my;
			middle(w, fine_, p.first, p.second, &mx, &my);
			return std::make_tuple(mx * mx + my * my, p.first,
					       p.second);
		};
		std::sort(points_[w].begin(), points_[w].end(),
			  [&](const std::pair<s16, s16> &p,
			      const std::pair<s16, s16> &q) {
				  return key(p) < key(q);
			  });
		points_[w].resize(static_cast<size_t>(each));
	}

	std::vector<u64> g1(static_cast<size_t>(rings_), 1);
	g2_ = convolve(g1, g1);
	g4_ = convolve(g2_, g2_);
	g8_ = convolve(g4_, g4_);
	u64 sum = 0;
	for (u64 c : g8_) {
		below_.push_back(sum);
		sum += c;
	}
	below_.push_back(sum);

	/* the power: how often each ring is used, from the frames that the
	   bits reach */
	std::vector<u64> g7 = convolve(g4_, convolve(g2_, g1));
	u64 frames = 1ull << shell_bits_;
	size_t last = 0;
	for (size_t t = 0; t < below_.size(); t++)
		if (below_[t] < frames)
			last = t;
	last = std::min(last, g8_.size() - 1);
	double part = static_cast<double>(frames - below_[last]) /
		static_cast<double>(g8_[last]);
	std::vector<double> used(static_cast<size_t>(rings_), 0.0);
	double all = 0;
	for (s32 ring = 0; ring < rings_; ring++) {
		for (size_t total = static_cast<size_t>(ring); total <= last;
		     total++) {
			size_t at = total - static_cast<size_t>(ring);
			double ways = at < g7.size() ?
				static_cast<double>(g7[at]) : 0;
			used[static_cast<size_t>(ring)] += total == last ?
				part * ways : ways;
		}
		all += used[static_cast<size_t>(ring)];
	}
	double power = 0;
	double spread = 32.0 * (static_cast<double>(1u << (2 * fine_)) - 1) /
		6.0;
	for (s32 ring = 0; ring < rings_; ring++) {
		double energy = 0;
		for (s32 w = 0; w < 8; w++)
			for (s32 i = ring << inner_bits_;
			     i < (ring + 1) << inner_bits_; i++) {
				const auto &p = points_[w][static_cast<size_t>(i)];
				s32 mx, my;
				middle(w, fine_, p.first, p.second, &mx, &my);
				energy += (static_cast<double>(mx) * mx +
					   static_cast<double>(my) * my) / 4 +
					spread;
			}
		power += used[static_cast<size_t>(ring)] / all * energy /
			static_cast<double>(8 << inner_bits_);
	}
	scale_ = 1 / std::sqrt(power);

	/* the four reads that bring each state back to 0 */
	for (u32 from = 0; from < (1u << NU); from++) {
		for (u32 run = 0; run < (1u << (2 * TRELLIS_TAIL)); run++) {
			std::array<u8, TRELLIS_TAIL> way;
			u8 s = static_cast<u8>(from);
			for (s32 i = 0; i < TRELLIS_TAIL; i++) {
				way[static_cast<size_t>(i)] =
					static_cast<u8>((run >> (2 * i)) & 3);
				trellis_step(s, way[static_cast<size_t>(i)], &s);
			}
			if (s == 0) {
				home_.push_back(way);
				break;
			}
		}
	}
}

/* See varc_trellis.h. */
s32 TrellisGrid::block_bits(u16 frame_bits, s32 symbols)
{
	s32 b = symbols / TRELLIS_FRAME * frame_bits - 2 * TRELLIS_TAIL;
	return std::max(b, 0);
}

/* See varc_trellis.h. */
std::complex<double> TrellisGrid::point(s32 s, s32 rank, u32 place) const
{
	const auto &p = points_[s][static_cast<size_t>(rank)];
	u32 mask = (1u << fine_) - 1;
	s32 x, y;
	tiled(s, fine_, p.first, p.second,
	      static_cast<s32>((place >> fine_) & mask),
	      static_cast<s32>(place & mask), &x, &y);
	return { x * scale_, y * scale_ };
}

/* See varc_trellis.h: the frames of least total first, and those of one
   total counted off by halves (V.34 9.4). */
std::array<s32, TRELLIS_FRAME> TrellisGrid::rings_for(u64 n) const
{
	size_t total = 0;
	for (size_t t = 0; t < below_.size(); t++)
		if (below_[t] <= n)
			total = t;
	total = std::min(total, g8_.size() - 1);
	n -= below_[total];
	std::array<s32, TRELLIS_FRAME> out{};
	halve(g4_, static_cast<s32>(total), n, 4, out.data());
	return out;
}

/* split total between the two halves of 2 * half rings, the nth way,
   and on down to pairs; ways: the ways to make each total from half
   rings */
void TrellisGrid::halve(const std::vector<u64> &ways, s32 total, u64 n,
			s32 half, s32 *out) const
{
	auto count = [&](s32 part) {
		return part >= 0 && static_cast<size_t>(part) < ways.size() ?
			ways[static_cast<size_t>(part)] : 0;
	};
	s32 first = 0;
	for (;;) {
		u64 here = count(first) * count(total - first);
		if (n < here)
			break;
		n -= here;
		first++;
	}
	/* (here > n >= 0, so count(first) is not 0) */
	u64 ways_first = count(first);
	if (ways_first == 0)
		ways_first = 1;
	u64 low = n % ways_first, high = n / ways_first;
	if (half == 2) {
		pair(first, low, out);
		pair(total - first, high, out + 2);
	} else {
		halve(g2_, first, low, half / 2, out);
		halve(g2_, total - first, high, half / 2, out + half);
	}
}

/* the nth pair of rings that add up to total */
void TrellisGrid::pair(s32 total, u64 n, s32 *out) const
{
	s32 least = std::max(total - (rings_ - 1), 0);
	out[0] = least + static_cast<s32>(n);
	out[1] = total - out[0];
}

/* one symbol: the code reads read, the rest of its bits come from r */
void TrellisGrid::put(std::vector<std::complex<double>> *out, BitReader *r,
		      u8 *state, u8 read, s32 ring) const
{
	u8 added = trellis_step(*state, read, state);
	s32 inner = static_cast<s32>(r->take(inner_bits_));
	u32 place = r->take(2 * fine_);
	out->push_back(point(added | read << 1, ring << inner_bits_ | inner,
			     place));
}

/* See varc_trellis.h. */
std::vector<std::complex<double>> TrellisGrid::encode(BitReader *r,
						      s32 symbols) const
{
	std::vector<std::complex<double>> out;
	out.reserve(static_cast<size_t>(symbols));
	u8 state = 0;
	s32 frames = symbols / TRELLIS_FRAME;
	for (s32 f = 0; f < frames; f++) {
		std::array<s32, TRELLIS_FRAME> rings =
			rings_for(r->take(shell_bits_));
		for (s32 i = 0; i < TRELLIS_FRAME; i++) {
			s32 at = f * TRELLIS_FRAME + i;
			if (at + TRELLIS_TAIL >= frames * TRELLIS_FRAME) {
				/* the way home: the code reads what brings it
				   to state 0 */
				const auto &way = home_[state];
				for (s32 k = 0; k < TRELLIS_TAIL; k++)
					put(&out, r, &state,
					    way[static_cast<size_t>(k)],
					    rings[static_cast<size_t>(i + k)]);
				break;
			}
			put(&out, r, &state, static_cast<u8>(r->take(2)),
			    rings[static_cast<size_t>(i)]);
		}
	}
	return out;
}

} // namespace varc
} // namespace dsp
