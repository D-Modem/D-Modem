/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_ldpc.cpp - the low-density parity-check code of V.ARC/QAM on a
 *                    wide line, and its grid of cells (varc_ldpc.h)
 *
 *    D-Modem's own code, written from the specification.
 *
 */

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <tuple>

#include "varc_ldpc.h"

namespace dsp {
namespace varc {

namespace {

using cd = std::complex<f64>;

/* the check matrix of 11.10: for each row of squares, the column and
   the turn of each square */
const std::vector<LdpcSquare> MATRIX[LDPC_ROWS] = {
	{ { 0, 226 }, { 2, 34 }, { 3, 125 }, { 5, 200 }, { 6, 11 },
	  { 9, 208 }, { 10, 226 }, { 12, 237 }, { 13, 151 }, { 15, 177 },
	  { 16, 118 }, { 19, 154 }, { 20, 58 }, { 22, 55 }, { 23, 124 },
	  { 25, 114 }, { 26, 30 }, { 27, 1 }, { 28, 0 } },
	{ { 0, 201 }, { 1, 168 }, { 3, 172 }, { 4, 143 }, { 6, 149 },
	  { 8, 221 }, { 10, 140 }, { 11, 245 }, { 13, 208 }, { 14, 98 },
	  { 16, 61 }, { 18, 183 }, { 20, 49 }, { 21, 114 }, { 23, 114 },
	  { 24, 169 }, { 26, 239 }, { 28, 0 }, { 29, 0 } },
	{ { 0, 92 }, { 1, 97 }, { 2, 241 }, { 7, 186 }, { 8, 240 },
	  { 9, 226 }, { 10, 14 }, { 11, 26 }, { 12, 149 }, { 17, 219 },
	  { 18, 131 }, { 19, 195 }, { 20, 35 }, { 21, 126 }, { 22, 81 },
	  { 27, 0 }, { 29, 0 }, { 30, 0 } },
	{ { 3, 13 }, { 4, 9 }, { 5, 201 }, { 7, 221 }, { 8, 9 },
	  { 9, 154 }, { 13, 69 }, { 14, 200 }, { 15, 73 }, { 17, 213 },
	  { 18, 121 }, { 19, 9 }, { 23, 6 }, { 24, 139 }, { 25, 188 },
	  { 30, 0 }, { 31, 0 } },
	{ { 1, 105 }, { 2, 245 }, { 4, 112 }, { 5, 0 }, { 6, 210 },
	  { 7, 179 }, { 11, 4 }, { 12, 201 }, { 14, 194 }, { 15, 124 },
	  { 16, 183 }, { 17, 62 }, { 21, 170 }, { 22, 218 }, { 24, 245 },
	  { 25, 67 }, { 26, 189 }, { 27, 1 }, { 31, 0 } },
};

/* the first column of checks */
const s32 FIRST_CHECK = LDPC_COLUMNS - LDPC_ROWS;
/* the turns a reading is given, and what the least of the others is
   multiplied by (min-sum) */
const s32 TURNS = 40;
const f32 SCALE = 0.8f;

/* the kind (0 to 3) along an axis of the two bits b (first bit as bit
   1), and the two bits of a kind: neighbours differ in one bit */
const s32 KIND[4] = { 0, 1, 3, 2 };
const s32 LABEL[4] = { 0, 1, 3, 2 };

/* the bit of square sq of row z of its row of squares */
inline s32 bit_of(const LdpcSquare &sq, s32 z)
{
	return sq.column * LDPC_SIDE + (z + sq.turn) % LDPC_SIDE;
}

/* the polynomial product of a and b */
std::vector<u64> convolve(const std::vector<u64> &a, const std::vector<u64> &b)
{
	std::vector<u64> out(a.size() + b.size() - 1, 0);
	for (size_t i = 0; i < a.size(); i++)
		for (size_t j = 0; j < b.size(); j++)
			out[i + j] += a[i] * b[j];
	return out;
}

/* a / d rounded down (d > 0) */
inline s32 floor_div(s32 a, s32 d)
{
	return a >= 0 ? a / d : -((-a + d - 1) / d);
}

/* how sure the receiver is of the two bits of an axis (the first as
   [0]): t is where the symbol fell in steps between points, sharp what
   a squared step is worth; positive for a 0 */
void axis_sure(f64 t, f64 sharp, f32 *out)
{
	f64 off[4];
	for (s32 k = 0; k < 4; k++) {
		/* t - k to -2 ... 2 (mod 4) */
		f64 d = t - k + 2;
		d -= 4 * std::floor(d / 4);
		d -= 2;
		off[k] = d * d;
	}
	for (s32 bit = 1; bit >= 0; bit--) {
		f64 least[2] = { DBL_MAX, DBL_MAX };
		for (s32 k = 0; k < 4; k++) {
			s32 v = (LABEL[k] >> bit) & 1;
			least[v] = std::min(least[v], off[k]);
		}
		out[1 - bit] = static_cast<f32>(sharp *
						  (least[1] - least[0]));
	}
}

} // namespace

/* See varc_ldpc.h. */
const std::vector<LdpcSquare> &ldpc_row(s32 r)
{
	return MATRIX[r];
}

/* See varc_ldpc.h. */
std::vector<u8> ldpc_encode(const std::vector<u8> &data)
{
	/* what the data's columns add up to in each row of squares */
	std::vector<std::vector<u8>> sum(LDPC_ROWS,
					 std::vector<u8>(LDPC_SIDE, 0));
	for (s32 r = 0; r < LDPC_ROWS; r++)
		for (const LdpcSquare &sq : MATRIX[r])
			if (sq.column < FIRST_CHECK)
				for (s32 z = 0; z < LDPC_SIDE; z++)
					sum[r][z] ^= data[bit_of(sq, z)] & 1;
	std::vector<u8> word(data.begin(), data.begin() + LDPC_DATA);
	for (u8 &b : word)
		b &= 1;
	/* the first check column: the sum of all the rows (its squares
	   in rows 0 and 4 cancel, and its square in row 2 is left) */
	std::vector<u8> lead(LDPC_SIDE, 0);
	for (s32 z = 0; z < LDPC_SIDE; z++)
		for (s32 r = 0; r < LDPC_ROWS; r++)
			lead[z] ^= sum[r][z];
	word.insert(word.end(), lead.begin(), lead.end());
	/* then down the staircase: column 28 meets row 0, 29 row 1, 30
	   row 2 and 31 row 3 (and row 4 holds by itself) */
	std::vector<u8> last(LDPC_SIDE);
	for (s32 z = 0; z < LDPC_SIDE; z++)
		last[z] = sum[0][z] ^ lead[(z + 1) % LDPC_SIDE];
	word.insert(word.end(), last.begin(), last.end());
	for (s32 r = 1; r < LDPC_ROWS - 1; r++) {
		for (s32 z = 0; z < LDPC_SIDE; z++)
			last[z] = sum[r][z] ^ last[z] ^
				(r == LDPC_ROWS / 2 ? lead[z] : 0);
		word.insert(word.end(), last.begin(), last.end());
	}
	return word;
}

/* See varc_ldpc.h. */
bool ldpc_holds(const std::vector<u8> &word)
{
	for (s32 r = 0; r < LDPC_ROWS; r++)
		for (s32 z = 0; z < LDPC_SIDE; z++) {
			u8 s = 0;
			for (const LdpcSquare &sq : MATRIX[r])
				s ^= word[bit_of(sq, z)] & 1;
			if (s)
				return false;
		}
	return true;
}

/* See varc_ldpc.h. */
bool ldpc_decode(const std::vector<f32> &sure, std::vector<u8> *word)
{
	LdpcDecoder d;
	d.start(sure);
	d.step(LDPC_ROWS * TURNS);
	*word = d.word();
	return d.read();
}

/* See varc_ldpc.h. */
void LdpcDecoder::start(const std::vector<f32> &sure)
{
	total_.assign(sure.begin(), sure.end());
	told_.assign(LDPC_ROWS, std::vector<f32>());
	for (s32 r = 0; r < LDPC_ROWS; r++)
		told_[r].assign(MATRIX[r].size() * LDPC_SIDE, 0.0f);
	q_.assign(LDPC_COLUMNS, 0.0f);
	word_.assign(LDPC_LENGTH, 0);
	turn_ = row_ = 0;
	done_ = read_ = false;
}

/* See varc_ldpc.h: layered min-sum, each check of a row in turn tells
   each of its bits the least sure of the others */
bool LdpcDecoder::step(s32 n)
{
	for (; n > 0 && !done_; n--) {
		const s32 r = row_;
		const std::vector<LdpcSquare> &row = MATRIX[r];
		size_t width = row.size();
		for (s32 z = 0; z < LDPC_SIDE; z++) {
			f32 *t = &told_[r][static_cast<size_t>(z) * width];
			f32 least = FLT_MAX, next = FLT_MAX;
			size_t where = 0;
			bool odd = false;
			for (size_t e = 0; e < width; e++) {
				q_[e] = total_[bit_of(row[e], z)] - t[e];
				f32 m = std::fabs(q_[e]);
				if (m < least) {
					next = least;
					least = m;
					where = e;
				} else if (m < next) {
					next = m;
				}
				odd ^= q_[e] < 0;
			}
			for (size_t e = 0; e < width; e++) {
				f32 m = SCALE * (e == where ? next : least);
				t[e] = odd ^ (q_[e] < 0) ? -m : m;
				total_[bit_of(row[e], z)] = q_[e] + t[e];
			}
		}
		if (++row_ < LDPC_ROWS)
			continue;
		/* the end of a turn: the word, and its checks */
		row_ = 0;
		for (s32 i = 0; i < LDPC_LENGTH; i++)
			word_[i] = total_[i] < 0;
		read_ = ldpc_holds(word_);
		done_ = read_ || ++turn_ >= TURNS;
	}
	return done_;
}

/* See varc_ldpc.h. */
CellGrid::CellGrid(u16 frame_bits)
{
	frame_bits = std::min(std::max(frame_bits, CELLS_LEAST), CELLS_MOST);
	u32 free = frame_bits - CELLS_CODED;
	/* past a list, each cell becomes a tile of 4^fine cells */
	fine_ = free > CELLS_LISTED ?
		(free - CELLS_LISTED + CELLS_QUARTER - 1) / CELLS_QUARTER : 0;
	u32 rest = free - fine_ * CELLS_QUARTER;
	inner_bits_ = rest / CELLS_FRAME > 3 ? rest / CELLS_FRAME - 3 : 0;
	shell_bits_ = rest - CELLS_FRAME * inner_bits_;
	rings_ = shell_bits_ == 0 ? 1 :
		static_cast<s32>(std::ceil(1.2 * std::pow(2.0, shell_bits_ /
							  8.0)));
	s32 each = rings_ << inner_bits_;

	/* the cells near the middle, by the distance of their middles */
	half_ = (static_cast<s32>(std::ceil(std::sqrt(each / M_PI))) + 3) & ~1;
	auto key = [](const std::pair<s16, s16> &c) {
		s32 x = 8 * c.first + 4, y = 8 * c.second + 4;
		return std::make_tuple(x * x + y * y, c.first, c.second);
	};
	for (s32 a = -half_; a < half_; a++)
		for (s32 b = -half_; b < half_; b++)
			cells_.emplace_back(static_cast<s16>(a),
					    static_cast<s16>(b));
	std::sort(cells_.begin(), cells_.end(),
		  [&](const std::pair<s16, s16> &p,
		      const std::pair<s16, s16> &q) { return key(p) < key(q); });
	cells_.resize(static_cast<size_t>(each));
	s32 side = 2 * half_;
	rank_.assign(static_cast<size_t>(side * side), -1);
	for (size_t i = 0; i < cells_.size(); i++)
		rank_[static_cast<size_t>((cells_[i].first + half_) * side +
					  cells_[i].second + half_)] =
			static_cast<s32>(i);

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
	f64 part = static_cast<f64>(frames - below_[last]) /
		static_cast<f64>(g8_[last]);
	std::vector<f64> used(static_cast<size_t>(rings_), 0.0);
	f64 all = 0;
	for (s32 ring = 0; ring < rings_; ring++) {
		for (size_t total = static_cast<size_t>(ring); total <= last;
		     total++) {
			size_t at = total - static_cast<size_t>(ring);
			f64 ways = at < g7.size() ?
				static_cast<f64>(g7[at]) : 0;
			used[static_cast<size_t>(ring)] += total == last ?
				part * ways : ways;
		}
		all += used[static_cast<size_t>(ring)];
	}
	/* a tile's points are the odd numbers across it each way: their
	   energy is that of its middle and their spread about it */
	f64 across = static_cast<f64>(4u << fine_);
	f64 spread = 2 * (across * across - 1) / 3;
	f64 grown = static_cast<f64>(1u << (2 * fine_));
	f64 power = 0;
	for (s32 ring = 0; ring < rings_; ring++) {
		f64 energy = 0;
		for (s32 i = ring << inner_bits_;
		     i < (ring + 1) << inner_bits_; i++) {
			const auto &c = cells_[static_cast<size_t>(i)];
			f64 x = 8 * c.first + 4, y = 8 * c.second + 4;
			energy += grown * (x * x + y * y) + spread;
		}
		power += used[static_cast<size_t>(ring)] / all * energy /
			static_cast<f64>(1u << inner_bits_);
	}
	scale_ = 1 / std::sqrt(power);
}

/* See varc_ldpc.h. */
std::array<s32, CELLS_FRAME> CellGrid::rings_for(u64 n) const
{
	size_t total = 0;
	for (size_t t = 0; t < below_.size(); t++)
		if (below_[t] <= n)
			total = t;
	total = std::min(total, g8_.size() - 1);
	n -= below_[total];
	std::array<s32, CELLS_FRAME> out{};
	halve(g4_, static_cast<s32>(total), n, 4, out.data());
	return out;
}

/* the rings of 2 half symbols of total total, number n, to out: the
   first half's total first, then the number of each half */
void CellGrid::halve(const std::vector<u64> &ways, s32 total, u64 n,
		     s32 half, s32 *out) const
{
	auto count = [&](s32 p) {
		return p >= 0 && static_cast<size_t>(p) < ways.size() ?
			ways[static_cast<size_t>(p)] : 0;
	};
	s32 first = 0;
	for (;;) {
		u64 here = count(first) * count(total - first);
		if (n < here)
			break;
		n -= here;
		first++;
	}
	/* (not 0: here was more than n) */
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

/* the rings of two symbols of total total, number n */
void CellGrid::pair(s32 total, u64 n, s32 *out) const
{
	s32 least = std::max(0, total - (rings_ - 1));
	out[0] = least + static_cast<s32>(n);
	out[1] = total - out[0];
}

/* See varc_ldpc.h. */
u64 CellGrid::number_of(const std::array<s32, CELLS_FRAME> &r) const
{
	auto pair_of = [&](s32 a, s32 b) {
		return std::make_pair(a + b, static_cast<u64>(
			a - std::max(0, a + b - (rings_ - 1))));
	};
	auto join = [](const std::vector<u64> &ways, std::pair<s32, u64> x,
		       std::pair<s32, u64> y) {
		auto count = [&](s32 p) {
			return p >= 0 && static_cast<size_t>(p) < ways.size() ?
				ways[static_cast<size_t>(p)] : 0;
		};
		s32 total = x.first + y.first;
		u64 before = 0;
		for (s32 p = 0; p < x.first; p++)
			before += count(p) * count(total - p);
		return std::make_pair(total, before + x.second +
				      y.second * count(x.first));
	};
	auto first = join(g2_, pair_of(r[0], r[1]), pair_of(r[2], r[3]));
	auto second = join(g2_, pair_of(r[4], r[5]), pair_of(r[6], r[7]));
	auto all = join(g4_, first, second);
	return below_[static_cast<size_t>(all.first)] + all.second;
}

/* See varc_ldpc.h. */
std::vector<cd> CellGrid::encode(BitReader *r) const
{
	std::vector<u8> data(LDPC_DATA);
	for (u8 &b : data)
		b = static_cast<u8>(r->take(1));
	std::vector<u8> word = ldpc_encode(data);
	std::vector<cd> out;
	out.reserve(CELLS_BLOCK);
	s32 places = (1 << fine_) - 1;
	for (s32 f = 0; f < CELLS_FRAMES; f++) {
		std::array<s32, CELLS_FRAME> rings = rings_for(
			r->take(shell_bits_));
		for (s32 i = 0; i < CELLS_FRAME; i++) {
			s32 at = f * CELLS_FRAME + i;
			u32 inner = r->take(inner_bits_);
			s32 place = static_cast<s32>(r->take(2 * fine_));
			const auto &c = cells_[static_cast<size_t>(
				(rings[static_cast<size_t>(i)] << inner_bits_) |
				static_cast<s32>(inner))];
			s32 a = c.first * (1 << fine_) +
				((place >> fine_) & places);
			s32 b = c.second * (1 << fine_) + (place & places);
			const u8 *w = &word[static_cast<size_t>(4 * at)];
			s32 ka = KIND[w[0] << 1 | w[1]], kb = KIND[w[2] << 1 | w[3]];
			out.emplace_back((8 * a + 2 * ka + 1) * scale_,
					 (8 * b + 2 * kb + 1) * scale_);
		}
	}
	return out;
}

/* the rank of cell (a, b), -1 if it is not listed */
s32 CellGrid::rank_at(s32 a, s32 b) const
{
	if (a < -half_ || a >= half_ || b < -half_ || b >= half_)
		return -1;
	return rank_[static_cast<size_t>((a + half_) * 2 * half_ + b + half_)];
}

/* See varc_ldpc.h. */
bool CellGrid::decode(const std::vector<cd> &heard, f64 noise,
		      BitWriter *w) const
{
	std::vector<u8> word;
	bool read = ldpc_decode(sure(heard, noise), &word);
	unmap(heard, word, w);
	return read;
}

/* See varc_ldpc.h. */
std::vector<f32> CellGrid::sure(const std::vector<cd> &heard,
				f64 noise) const
{
	/* a step between points is twice the scale */
	f64 sharp = 4 * scale_ * scale_ / std::max(noise, 1e-30);
	std::vector<f32> s(LDPC_LENGTH);
	for (s32 i = 0; i < CELLS_BLOCK; i++) {
		const cd &z = heard[static_cast<size_t>(i)];
		axis_sure((z.real() / scale_ - 1) / 2, sharp, &s[4 * i]);
		axis_sure((z.imag() / scale_ - 1) / 2, sharp, &s[4 * i + 2]);
	}
	return s;
}

/* See varc_ldpc.h. */
void CellGrid::unmap(const std::vector<cd> &heard,
		     const std::vector<u8> &word, BitWriter *w) const
{
	for (s32 i = 0; i < LDPC_DATA; i++)
		w->put(word[static_cast<size_t>(i)], 1);
	u32 mask = (1u << inner_bits_) - 1;
	s32 places = (1 << fine_) - 1;
	f64 grown = static_cast<f64>(1 << fine_);
	for (s32 f = 0; f < CELLS_FRAMES; f++) {
		std::array<s32, CELLS_FRAME> ranks{}, rings{};
		std::array<u32, CELLS_FRAME> tiles{};
		for (s32 i = 0; i < CELLS_FRAME; i++) {
			s32 at = f * CELLS_FRAME + i;
			const u8 *wd = &word[static_cast<size_t>(4 * at)];
			s32 ka = KIND[wd[0] << 1 | wd[1]], kb = KIND[wd[2] << 1 | wd[3]];
			f64 u = heard[static_cast<size_t>(at)].real() / scale_;
			f64 v = heard[static_cast<size_t>(at)].imag() / scale_;
			/* the nearest point of this kind, by its cell */
			s32 a = static_cast<s32>(std::lround((u - (2 * ka + 1)) / 8));
			s32 b = static_cast<s32>(std::lround((v - (2 * kb + 1)) / 8));
			s32 rank = rank_at(floor_div(a, 1 << fine_),
					   floor_div(b, 1 << fine_));
			if (rank < 0) {
				/* outside: the nearest listed cell, and the
				   nearest place in its tile */
				f64 best = DBL_MAX;
				for (size_t k = 0; k < cells_.size(); k++) {
					f64 du = u - grown * (8 * cells_[k].first + 4);
					f64 dv = v - grown * (8 * cells_[k].second + 4);
					if (du * du + dv * dv < best) {
						best = du * du + dv * dv;
						rank = static_cast<s32>(k);
					}
				}
				const auto &c = cells_[static_cast<size_t>(rank)];
				a = std::min(std::max(a, c.first * (1 << fine_)),
					     c.first * (1 << fine_) + places);
				b = std::min(std::max(b, c.second * (1 << fine_)),
					     c.second * (1 << fine_) + places);
			}
			ranks[static_cast<size_t>(i)] = rank;
			rings[static_cast<size_t>(i)] = std::min(
				rank >> inner_bits_, rings_ - 1);
			tiles[static_cast<size_t>(i)] = static_cast<u32>(
				((a & places) << fine_) | (b & places));
		}
		w->put(static_cast<u32>(number_of(rings)), shell_bits_);
		for (s32 i = 0; i < CELLS_FRAME; i++) {
			w->put(static_cast<u32>(ranks[static_cast<size_t>(i)]) & mask,
			       inner_bits_);
			w->put(tiles[static_cast<size_t>(i)], 2 * fine_);
		}
	}
}

} // namespace varc
} // namespace dsp
