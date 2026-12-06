/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_locked.cpp - V.ARC/PCM locked to G.711 (varc_locked.h,
 *                      docs/varc-spec-details.md, 10)
 *
 */

#include "varc_locked.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "g711.h"

namespace dsp {
namespace varc {

/* the check octets at the start and after a block with an erasure, and
   after LOCKED_CLEAN clean blocks */
static const u8 FULL = 48;
static const u8 LIGHT = 0;
static const s32 CLEAN = 40;
/* silence codewords in a row that are a hole */
static const s32 HOLE = 8;
/* sync words that can be missing in a row */
static const s32 MISSED = 4;
/* wrong signs in a sync word where one is expected */
static const u32 SLACK = 4;
/* blocks of the starting table before a set is selected, and the
   arrivals that a codeword needs to go in a set */
static const s32 LEARNT = 8;
static const u32 SEEN = 3;
/* how far apart two codewords of a set arrive, against their spread */
static const double CLEAR = 3.0;
/* the most levels that one codeword arrives as before it "moves" */
static const size_t WAYS = 4;

/* See varc_locked.h. */
u64 locked_sync(u8 mark)
{
	u64 x = 0x9E3779B97F4A7C15ull ^ (mark * 0xBF58476D1CE4E5B9ull);
	for (s32 i = 0; i < 4; i++) {
		x ^= x << 13;
		x ^= x >> 7;
		x ^= x << 17;
	}
	return x >> 16;
}

/* See varc_locked.h. */
u8 locked_size(s32 place)
{
	return static_cast<u8>(((place + place / 128) * 53) % 128);
}

/* See varc_locked.h. */
Layout locked_layout(s32 bits, u8 check)
{
	Layout l;
	if (!l.init(LOCKED_OCTETS_A_BIT * bits, check))
		l.init(LOCKED_OCTETS_A_BIT * bits, 16);
	return l;
}

/* See varc_locked.h. */
s32 locked_bps(s32 bits, u8 check)
{
	/* 8 superframes a second */
	return locked_layout(bits, check).payload * 8 * 8;
}

/* See varc_locked.h. */
std::vector<u8> locked_set(const Table &t)
{
	std::vector<u8> s;
	if (t.entries.size() != 32)
		return s;
	for (u32 c = 0; c < 256; c++)
		if ((t.entries[c >> 3] >> (c & 7)) & 1)
			s.push_back(static_cast<u8>(c));
	size_t n = s.size();
	if (n < 2 || n > (1u << LOCKED_MOST) || (n & (n - 1)))
		s.clear();
	return s;
}

/* See varc_locked.h. */
Table locked_table(u8 check, const std::vector<u8> &s)
{
	Table t;
	t.check = check;
	t.entries.assign(32, 0);
	for (u8 c : s)
		t.entries[c >> 3] |= static_cast<u8>(1 << (c & 7));
	return t;
}

/* the bits a sample of a set of n codewords */
static s32 bits_of(size_t n)
{
	s32 b = 0;
	while (n > 1) {
		n >>= 1;
		b++;
	}
	return b;
}

/* the bits a sample of the mark in use: 1 for the starting table */
s32 LockedTx::bits() const
{
	const std::vector<u8> &s = sets_[id_ & 3];
	return id_ == 0 || s.empty() ? 1 : bits_of(s.size());
}

/* bit place of the block, each octet from its bit 0; without a block,
   1 and 0 in turn */
bool LockedTx::bit(s32 place) const
{
	size_t o = static_cast<size_t>(place / 8);
	if (o >= block_.size())
		return place % 2 == 0;
	return (block_[o] >> (place % 8)) & 1;
}

/* See varc_locked.h. */
bool LockedTx::wants(Layout *l) const
{
	if (!wanting_)
		return false;
	*l = locked_layout(bits(), check_[id_ & 3]);
	return true;
}

/* See varc_locked.h. */
void LockedTx::give(const u8 *line)
{
	Layout l = locked_layout(bits(), check_[id_ & 3]);
	block_.assign(line, line + l.room);
	wanting_ = false;
}

/* See varc_locked.h. */
u8 LockedTx::next_octet()
{
	u8 o;
	if (at_ < LOCKED_SYNC) {
		bool sign = (locked_sync(id_) >> (LOCKED_SYNC - 1 - at_)) & 1;
		o = static_cast<u8>(sign << 7 | LOCKED_SYNC_SIZE);
	} else {
		s32 place = at_ - LOCKED_SYNC;
		const std::vector<u8> &s = sets_[id_ & 3];
		if (id_ == 0 || s.empty()) {
			o = static_cast<u8>(bit(place) << 7 | locked_size(place));
		} else {
			s32 b = bits_of(s.size());
			u32 which = 0;
			for (s32 i = 0; i < b; i++)
				which |= static_cast<u32>(bit(place * b + i)) << i;
			o = s[which];
		}
	}
	if (++at_ == LOCKED_SYNC + LOCKED_BLOCK) {
		at_ = 0;
		if (next_ >= 0) {
			id_ = static_cast<u8>(next_);
			next_ = -1;
		}
		block_.clear();
		wanting_ = true;
	}
	return o;
}

/* See varc_locked.h. */
void LockedTx::adopt(u8 mark, const Table &t)
{
	mark &= 3;
	if (!mark) {
		next_ = 0;
		return;
	}
	std::vector<u8> s = locked_set(t);
	if (s.empty())
		return;
	sets_[mark] = s;
	check_[mark] = t.check;
	next_ = mark;
}

/* See varc_locked.h: of the mark of id(), as CONNECT tells it. */
s32 LockedTx::bps() const
{
	u8 m = id() & 3;
	s32 b = m == 0 || sets_[m].empty() ? 1 :
		bits_of(sets_[m].size());
	return locked_bps(b, check_[m]);
}

/* See varc_locked.h. */
void LockedRx::Seen::add(double x)
{
	if (!times)
		least = most = x;
	times++;
	sum += x;
	least = std::min(least, x);
	most = std::max(most, x);
	if (moves || std::find(ways.begin(), ways.end(), x) != ways.end())
		return;
	if (ways.size() == WAYS) {
		moves = true;
		ways.clear();
	} else {
		ways.push_back(x);
	}
}

/* See varc_locked.h. */
LockedRx::LockedRx(bool alaw) : seen_(256)
{
	for (u32 c = 0; c < 256; c++)
		levels_[c] = g711::decode(alaw, static_cast<u8>(c));
	quiet_ = levels_[alaw ? 0xD5 : 0xFF];
	block_.reserve(LOCKED_BLOCK);
}

/* the mark of the last 48 signs if they are its sync word with no more
   than slack wrong, -1 for none */
s16 LockedRx::word(u32 slack) const
{
	u64 s = signs_ & ((1ull << LOCKED_SYNC) - 1);
	for (u8 m = 0; m < 4; m++) {
		u64 d = s ^ locked_sync(m);
		u32 wrong = 0;
		for (; d; d &= d - 1)
			wrong++;
		if (wrong <= slack)
			return m;
	}
	return -1;
}

/* a sync word of mark found: a block follows */
void LockedRx::found(u8 mark)
{
	id_ = mark;
	missed_ = 0;
	in_block_ = true;
	block_.clear();
	between_ = 0;
}

/* the largest set of codewords that arrive apart, a power of 2 of them
   (at most 2^most_) */
std::vector<u8> LockedRx::select() const
{
	struct Heard {
		double least, most, spread;
		u8 c;
	};
	std::vector<Heard> heard;
	for (u32 c = 0; c < 256; c++) {
		const Seen &s = seen_[c];
		/* never one that arrives as silence: a hole looks like it */
		if (s.times < SEEN || (s.least <= quiet_ && quiet_ <= s.most))
			continue;
		heard.push_back({ s.least, s.most, s.spread(),
				  static_cast<u8>(c) });
	}
	std::sort(heard.begin(), heard.end(),
		  [](const Heard &a, const Heard &b) {
			  return a.least != b.least ? a.least < b.least :
				  a.most < b.most;
		  });
	std::vector<Heard> kept;
	for (const Heard &h : heard)
		if (kept.empty() || h.least > kept.back().most +
		    CLEAR * (h.spread + kept.back().spread))
			kept.push_back(h);
	size_t want = static_cast<size_t>(1) << std::min(most_, LOCKED_MOST);
	if (kept.size() < want)
		want = kept.empty() ? 0 : static_cast<size_t>(1) <<
			bits_of(kept.size());
	const double far = std::numeric_limits<double>::max();
	auto gap = [&](size_t i) {
		return i + 1 < kept.size() ? kept[i + 1].least - kept[i].most :
			far;
	};
	while (kept.size() > want) {
		/* one of the closest pair: the one nearer its other
		   neighbour */
		size_t closest = 0;
		for (size_t i = 1; i + 1 < kept.size(); i++)
			if (gap(i) < gap(closest))
				closest = i;
		double below = closest > 0 ? gap(closest - 1) : far;
		double above = gap(closest + 1);
		kept.erase(kept.begin() + static_cast<long>(below < above ?
							    closest :
							    closest + 1));
	}
	std::vector<u8> s;
	for (const Heard &h : kept)
		s.push_back(h.c);
	std::sort(s.begin(), s.end());
	return s;
}

/* select the set, and ask for it if it is new */
void LockedRx::choose()
{
	std::vector<u8> s = select();
	if (s.size() < (1u << LOCKED_FEWEST)) {
		hopeless_ = true;
		return;
	}
	hopeless_ = false;
	if (s != asked_set_) {
		asked_set_ = s;
		proposal_ = locked_table(asked_, asked_set_);
		have_proposal_ = true;
	}
}

/* ask for check check octets on the set in use */
void LockedRx::code(u8 check)
{
	if (asked_ == check)
		return;
	asked_ = check;
	if (!asked_set_.empty()) {
		proposal_ = locked_table(check, asked_set_);
		have_proposal_ = true;
	}
}

/* the end of a block: its bits, its erasures, and what it says of the
   line */
void LockedRx::finish()
{
	std::vector<bool> hole(LOCKED_BLOCK, false);
	s32 run = 0;
	for (s32 i = 0; i < LOCKED_BLOCK; i++) {
		run = block_[static_cast<size_t>(i)] == quiet_ ? run + 1 : 0;
		if (run == HOLE) {
			for (s32 k = i + 1 - HOLE; k <= i; k++)
				hole[static_cast<size_t>(k)] = true;
		} else if (run > HOLE) {
			hole[static_cast<size_t>(i)] = true;
		}
	}
	u8 mark = static_cast<u8>(id_ & 3);
	const Slicer &sl = slicers_[mark];
	bool start = mark == 0 || sl.bits == 0;
	s32 bits = start ? 1 : sl.bits;
	Arrived a;
	a.line.assign(static_cast<size_t>(LOCKED_OCTETS_A_BIT * bits), 0);
	a.erased.assign(a.line.size(), 0);
	u64 bad = 0;
	for (s32 place = 0; place < LOCKED_BLOCK; place++) {
		double x = block_[static_cast<size_t>(place)];
		bool gone = hole[static_cast<size_t>(place)];
		u32 which;
		bool wrong;
		if (start) {
			/* the sign is the bit; the size tells what that
			   codeword arrives as */
			bool sign = x >= 0;
			if (!gone)
				seen_[static_cast<size_t>(sign << 7 |
							  locked_size(place))]
					.add(x);
			which = sign;
			wrong = gone;
		} else {
			auto it = std::partition_point(
				sl.at.begin(), sl.at.end(),
				[x](const std::pair<double, s32> &p) {
					return p.first < x;
				});
			std::pair<double, s32> near(0.0, 0);
			if (it != sl.at.end() && it != sl.at.begin())
				near = x - (it - 1)->first < it->first - x ?
					*(it - 1) : *it;
			else if (it != sl.at.end())
				near = *it;
			else if (it != sl.at.begin())
				near = *(it - 1);
			which = static_cast<u32>(near.second);
			wrong = gone || std::fabs(x - near.first) > sl.near;
		}
		for (s32 i = 0; i < bits; i++) {
			s32 b = place * bits + i;
			a.line[static_cast<size_t>(b / 8)] |=
				static_cast<u8>(((which >> i) & 1) << (b % 8));
			if (wrong)
				a.erased[static_cast<size_t>(b / 8)] = 1;
		}
		bad += wrong;
	}
	blocks++;
	erased += bad;
	if (bad) {
		clean_ = 0;
		code(FULL);
	} else if (++clean_ >= CLEAN) {
		code(LIGHT);
	}
	if (mark == 0 && ++learnt_ >= LEARNT && learnt_ % LEARNT == 0)
		choose();
	a.layout = locked_layout(bits, check_[mark]);
	block_.clear();
	arrived_.push_back(std::move(a));
}

/* See varc_locked.h. */
void LockedRx::feed_octet(u8 octet)
{
	double x = levels_[octet];
	signs_ = signs_ << 1 | (x >= 0 ? 1u : 0u);
	if (in_block_) {
		block_.push_back(x);
		if (static_cast<s32>(block_.size()) == LOCKED_BLOCK) {
			in_block_ = false;
			finish();
			between_ = LOCKED_SYNC;
		}
		return;
	}
	if (between_ > 0) {
		/* the sync word after a block */
		if (--between_ > 0)
			return;
		s16 m = word(SLACK);
		if (m >= 0) {
			found(static_cast<u8>(m));
		} else if (missed_ < MISSED) {
			/* a hole where the word is: the block is still where
			   it would be */
			missed_++;
			in_block_ = true;
			block_.clear();
		} else {
			losses++;
			id_ = -1;
			Arrived a;
			a.lost = true;
			arrived_.push_back(a);
		}
		return;
	}
	/* hunting: a sync word with all its signs right */
	s16 m = word(0);
	if (m >= 0)
		found(static_cast<u8>(m));
}

/* See varc_locked.h. */
bool LockedRx::take(Arrived *a)
{
	if (arrived_.empty())
		return false;
	*a = std::move(arrived_.front());
	arrived_.pop_front();
	return true;
}

/* See varc_locked.h. */
bool LockedRx::proposal(Table *t)
{
	if (!have_proposal_)
		return false;
	have_proposal_ = false;
	*t = proposal_;
	return true;
}

/* See varc_locked.h. */
void LockedRx::expect(u8 mark, const Table &t)
{
	mark &= 3;
	std::vector<u8> s = locked_set(t);
	if (!mark || s.empty())
		return;
	Slicer sl;
	double spread = 0;
	for (size_t w = 0; w < s.size(); w++) {
		const Seen &seen = seen_[s[w]];
		spread = std::max(spread, seen.spread());
		if (seen.moves)
			sl.at.emplace_back(seen.mean(), static_cast<s32>(w));
		else
			for (double x : seen.ways)
				sl.at.emplace_back(x, static_cast<s32>(w));
	}
	std::sort(sl.at.begin(), sl.at.end(),
		  [](const std::pair<double, s32> &a,
		     const std::pair<double, s32> &b) {
			  return a.first < b.first;
		  });
	/* a sample further than this from its codeword is an erasure */
	double gap = std::numeric_limits<double>::max();
	for (size_t i = 0; i + 1 < sl.at.size(); i++)
		if (sl.at[i].second != sl.at[i + 1].second)
			gap = std::min(gap, sl.at[i + 1].first - sl.at[i].first);
	sl.near = std::min(1.5 * spread + 1e-9, gap / 2);
	sl.bits = bits_of(s.size());
	slicers_[mark] = sl;
	check_[mark] = t.check;
}

/* See varc_locked.h. */
void LockedRx::back_off(double db)
{
	/* the full code first, then a bit a sample less */
	if (asked_ != FULL) {
		clean_ = 0;
		code(FULL);
	} else if (db > 0 && most_ > 1 && !asked_set_.empty()) {
		most_ = static_cast<u8>(std::max(asked_bits() - 1, 1));
		choose();
	}
}

/* See varc_locked.h. */
void LockedRx::remeasure(double db)
{
	if (db > 0 && !asked_set_.empty())
		most_ = static_cast<u8>(std::max(asked_bits() - 1, 1));
	seen_.assign(256, Seen());
	learnt_ = 0;
	asked_set_.clear();
	asked_ = FULL;
	clean_ = 0;
}

/* See varc_locked.h. */
s32 LockedRx::asked_bits() const
{
	return asked_set_.empty() ? 0 : bits_of(asked_set_.size());
}

/* See varc_locked.h. */
Health LockedRx::health() const
{
	Health h;
	h.locked = id_ >= 0;
	h.steady = h.locked && !asked_set_.empty();
	/* what the number of levels is worth as an SNR */
	h.snr_db = h.locked ? 8.0 + 6.02 * asked_bits() : 0;
	return h;
}

/* See varc_locked.h. */
s32 LockedRx::bps() const
{
	if (id_ < 0)
		return 0;
	u8 mark = static_cast<u8>(id_ & 3);
	s32 bits = mark == 0 ? 1 : std::max(slicers_[mark].bits, 1);
	return locked_bps(bits, check_[mark]);
}

} // namespace varc
} // namespace dsp
