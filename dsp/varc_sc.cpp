/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_sc.cpp - V.ARC/QAM and V.ARC/PCM as waveforms (varc_sc.h,
 *                  docs/varc-spec-details.md, 11)
 *
 */

#include "varc_sc.h"

#include <algorithm>
#include <cmath>

#include "simd.h"

namespace dsp {
namespace varc {

using cd = std::complex<f64>;

/*
 *    The sums of the filters.  Each sum is two partial sums: the terms
 *    of even j in the first and of odd j in the second (one element of
 *    a vec2d each, simd.h), added at the end.  A term left over (an odd
 *    count) goes to the first.
 */

/* returns the two doubles of the complex value c */
static inline vec2d cd_load(const std::complex<f64> &c)
{
	return vec2d_load(reinterpret_cast<const f64 *>(&c));
}

/* returns the sum of h[j] * m[j], j 0 to len - 1 */
static inline f64 dot_real(const f64 *h, const f64 *m, size_t len)
{
	vec2d y = vec2d_splat(0);
	size_t j = 0;
	for (; j + 2 <= len; j += 2)
		y = y + vec2d_load(h + j) * vec2d_load(m + j);
	f64 y0 = vec2d_get(y, 0);
	for (; j < len; j++)
		y0 += h[j] * m[j];
	return y0 + vec2d_get(y, 1);
}

/* returns the sum of h[j] * m[j], j 0 to len - 1, h real */
static inline std::complex<f64> dot_cplx(const f64 *h,
					 const std::complex<f64> *m,
					 size_t len)
{
	vec2d y0 = vec2d_splat(0), y1 = y0;
	size_t j = 0;
	for (; j + 2 <= len; j += 2) {
		y0 = y0 + vec2d_splat(h[j]) * cd_load(m[j]);
		y1 = y1 + vec2d_splat(h[j + 1]) * cd_load(m[j + 1]);
	}
	for (; j < len; j++)
		y0 = y0 + vec2d_splat(h[j]) * cd_load(m[j]);
	const vec2d y = y0 + y1;
	return std::complex<f64>(vec2d_get(y, 0), vec2d_get(y, 1));
}

/* returns y0 plus the sum of h[j] * (m[mid - j] + m[mid + j]), j 1 to
   mid - 1 (a filter that is the same each side of its middle) */
static inline f64 dot_real_sym(const f64 *h, const f64 *m, size_t mid,
			       f64 y0)
{
	vec2d y = vec2d_make(y0, 0);
	size_t j = 1;
	for (; j + 2 <= mid; j += 2)
		y = y + vec2d_load(h + j) *
			(vec2d_make(m[mid - j], m[mid - j - 1]) +
			 vec2d_load(m + mid + j));
	f64 s = vec2d_get(y, 0);
	for (; j < mid; j++)
		s += h[j] * (m[mid - j] + m[mid + j]);
	return s + vec2d_get(y, 1);
}

/* the complex form of dot_real_sym() */
static inline std::complex<f64> dot_cplx_sym(const f64 *h,
					     const std::complex<f64> *m,
					     size_t mid, std::complex<f64> y)
{
	vec2d y0 = cd_load(y), y1 = vec2d_splat(0);
	size_t j = 1;
	for (; j + 2 <= mid; j += 2) {
		y0 = y0 + vec2d_splat(h[j]) *
			(cd_load(m[mid - j]) + cd_load(m[mid + j]));
		y1 = y1 + vec2d_splat(h[j + 1]) *
			(cd_load(m[mid - j - 1]) + cd_load(m[mid + j + 1]));
	}
	for (; j < mid; j++)
		y0 = y0 + vec2d_splat(h[j]) *
			(cd_load(m[mid - j]) + cd_load(m[mid + j]));
	const vec2d s = y0 + y1;
	return std::complex<f64>(vec2d_get(s, 0), vec2d_get(s, 1));
}

static const f64 TAU = 6.283185307179586;
/* the starting table's check octets before checks_for() */
static const u8 START_CHECK = 32;
/* the symbols of the pulse each side of its middle at rolloff 0.2 and
   more (a smaller rolloff has a longer pulse: half_span()), and its
   window */
static const s32 HALF_SPAN = 24;
static const f64 PULSE_BETA = 8.0;
/* the groups of a block of the low-density code */
static const s32 LDPC_GROUPS = 8;
/* the octets that a block holds at least */
static const s32 BLOCK_OCTETS = 200;
/* the gap of the low-density code, dB: D-Modem's decoder reads every
   block 2 dB from the limit, and this keeps 1 dB more in hand */
static const f64 LDPC_GAP_DB = 3.0;
/* the gap of the trellis code with no check octets and with those of
   rate 0.99, dB: D-Modem's decoder reads every block at 2.8 to 3.9 dB
   from the limit (no other code over it); the rest is in hand */
static const f64 TRELLIS_GAP_DB[2] = { 6.0, 5.0 };
/* the fewest data bits a frame that the receiver asks for with the
   low-density code: 13 a symbol, so that a block is soon over */
static const u16 LDPC_ASK_LEAST = 104;

/* the receiver: the samples of the line kept; the equaliser's reach
   each side of a symbol, in samples */
static const s32 RING = 1 << 14;
static const s32 REACH = 3 * 16;
/* the match that finds a sync word, and that keeps one */
static const f64 SYNC_FIND = 0.5;
static const f64 SYNC_KEEP = 0.4;
/* sync words in a row that can be missing */
static const s32 SYNC_MISSES = 3;
/* symbols after the sync word is found before the line is measured,
   and the symbols measured */
static const s32 SETTLE = 3000;
static const s32 MEASURE = 4000;
/* the margin above the gap of a code, dB: one carrier has no copies */
static const f64 SC_MARGIN_DB = 1.5;
/* superframes in a row that a better table must look good for */
static const s32 BETTER = 3;

/* I0, the modified Bessel function of order 0 */
static f64 bessel_i0(f64 x)
{
	f64 sum = 1, term = 1, q = x * x / 4;
	for (s32 k = 1; k < 60; k++) {
		term *= q / (static_cast<f64>(k) * k);
		sum += term;
		if (term < sum * 1e-17)
			break;
	}
	return sum;
}

/* the root raised cosine at t symbols from its middle */
static f64 rrc_at(f64 t, f64 beta)
{
	if (std::fabs(t) < 1e-9)
		return 1 + beta * (4 / M_PI - 1);
	if (beta > 0) {
		f64 edge = 1 / (4 * beta);
		if (std::fabs(std::fabs(t) - edge) < 1e-9) {
			f64 a = (1 + 2 / M_PI) * std::sin(M_PI / (4 * beta));
			f64 b = (1 - 2 / M_PI) * std::cos(M_PI / (4 * beta));
			return beta / std::sqrt(2.0) * (a + b);
		}
	}
	f64 num = std::sin(M_PI * t * (1 - beta)) +
		4 * beta * t * std::cos(M_PI * t * (1 + beta));
	f64 den = M_PI * t * (1 - (4 * beta * t) * (4 * beta * t));
	return num / den;
}

/* the factor that gives a ladder of bits bits a mean power of 1 */
static f64 pam_scale(u8 bits)
{
	f64 m = static_cast<f64>(1ull << bits);
	return std::sqrt(3 / (m * m - 1));
}

/* See varc_sc.h. */
ScShape ScShape::qam()
{
	return ScShape();
}

/* See varc_sc.h. */
ScShape ScShape::pcm()
{
	ScShape s;
	s.carrier = 0;
	s.real = true;
	return s;
}

/* See varc_sc.h. */
ScShape ScShape::fitted(f64 carrier, f64 rolloff)
{
	ScShape s;
	s.carrier = carrier;
	s.rolloff = rolloff;
	return s;
}

/* See varc_sc.h. */
Table ScShape::start_table() const
{
	Table t;
	t.check = START_CHECK;
	t.entries.assign(1, real ? 1 : 2);
	t.check = checks_for(0.5, block(t) * group_bits(bits_of(t)) / 8);
	return t;
}

/* See varc_sc.h. */
u8 ScShape::bits_of(const Table &t) const
{
	if (t.entries.empty())
		return 0;
	return std::min(t.entries[0], real ? SC_MAX_PAM : SC_MAX_QAM);
}

/* See varc_sc.h. */
u16 ScShape::coded(const Table &t) const
{
	if (real || t.entries.size() != 2)
		return 0;
	u16 f = static_cast<u16>(8 * t.entries[0] + (t.entries[1] & 7));
	return std::min(std::max(f, TRELLIS_LEAST), TRELLIS_MOST);
}

/* See varc_sc.h. */
bool ScShape::ldpc(const Table &t) const
{
	return !real && t.entries.size() == 3 && t.entries[2] == 1;
}

/* See varc_sc.h. */
u16 ScShape::ldpc_frame(const Table &t) const
{
	if (!ldpc(t))
		return 0;
	u16 f = static_cast<u16>(8 * t.entries[0] + (t.entries[1] & 7));
	return std::min(std::max(f, CELLS_LEAST), CELLS_MOST);
}

/* See varc_sc.h. */
s32 ScShape::group_bits(u8 bits) const
{
	if (!bits)
		return 0;
	/* PCM: one sign in eight is the polarity flag */
	return real ? SC_GROUP / SC_DC_BLOCK * (SC_DC_BLOCK * bits - 1) :
		SC_GROUP * bits;
}

/* See varc_sc.h. */
s32 ScShape::block(const Table &t) const
{
	if (ldpc(t))
		return LDPC_GROUPS;
	u16 f = coded(t);
	s32 per = f ? SC_GROUP / TRELLIS_FRAME * f : group_bits(bits_of(t));
	s32 groups = 1;
	while (groups < SC_GROUPS && groups * per / 8 < BLOCK_OCTETS)
		groups *= 2;
	return groups;
}

/* See varc_sc.h. */
s32 ScShape::block_bits(const Table &t) const
{
	if (ldpc(t))
		return CellGrid::block_bits(ldpc_frame(t));
	u16 f = coded(t);
	if (f)
		return TrellisGrid::block_bits(f, block(t) * SC_GROUP);
	return block(t) * group_bits(bits_of(t));
}

/* See varc_sc.h. */
bool ScShape::layout(const Table &t, Layout *l) const
{
	return l->init(block_bits(t) / 8, t.check);
}

/* See varc_sc.h. */
s32 ScShape::net(const Table &t) const
{
	Layout l;
	if (!layout(t, &l))
		return 0;
	f64 frame = SC_SUPER / baud();
	return static_cast<s32>(SC_GROUPS / block(t) * l.payload * 8 / frame);
}

/* See varc_sc.h. */
void sc_quarters(u8 m, f64 *signs)
{
	f64 a = m & 1 ? -1 : 1, b = m & 2 ? -1 : 1;
	signs[0] = 1;
	signs[1] = a;
	signs[2] = b;
	signs[3] = a * b;
}

/* See varc_sc.h. */
std::vector<cd> ScShape::sync(u8 m) const
{
	u32 x = 0x00C0FFEEu ^ (colour * 0x9E3779B9u);
	const f64 r = std::sqrt(0.5);
	f64 signs[4];
	sc_quarters(m, signs);
	std::vector<cd> s;
	for (s32 i = 0; i < SC_SYNC; i++) {
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		f64 a = x & 0x100 ? 1 : -1, b = x & 0x200 ? 1 : -1;
		cd p = real ? cd(a, 0) : cd(a * r, b * r);
		s.push_back(p * signs[i / (SC_SYNC / 4)]);
	}
	return s;
}

/* See varc_sc.h. */
s32 ScShape::half_span() const
{
	/* the tails of the pulse fall as slowly as the rolloff is small:
	   cut short, they leave the symbols on each other (about 50 dB
	   down at rolloff 0.07 with 24 symbols, 70 dB with 137) */
	if (rolloff >= 0.2)
		return HALF_SPAN;
	return static_cast<s32>(std::ceil(HALF_SPAN * 0.4 / rolloff));
}

/* See varc_sc.h. */
std::vector<f64> ScShape::pulse(f64 shift) const
{
	const s32 half = half_span();
	s32 len = static_cast<s32>(std::lround(2 * half * SC_SPS)) | 1;
	f64 mid = len / 2;
	std::vector<f64> taps;
	f64 e = 0;
	for (s32 i = 0; i < len; i++) {
		taps.push_back(rrc_at((i - mid + shift) / SC_SPS, rolloff));
		e += taps.back() * taps.back();
	}
	e = std::sqrt(e);
	for (f64 &t : taps)
		t /= e;
	taps.resize(static_cast<size_t>(2 * half * SC_SPS));
	/* a Kaiser window */
	f64 wmid = half * SC_SPS;
	f64 norm = bessel_i0(PULSE_BETA);
	f64 energy = 0;
	for (size_t i = 0; i < taps.size(); i++) {
		f64 r = (static_cast<f64>(i) - wmid + shift) / wmid;
		taps[i] *= bessel_i0(PULSE_BETA *
				     std::sqrt(std::max(0.0, 1 - r * r))) / norm;
		energy += taps[i] * taps[i];
	}
	f64 scale = std::sqrt(SC_SPS / energy);
	for (f64 &t : taps)
		t *= scale;
	return taps;
}

/* See varc_sc.h. */
cd ScShape::point(u32 value, u8 bits) const
{
	if (real)
		return { pam_level(value, bits) * pam_scale(bits), 0 };
	return qam_point(value, bits);
}

/* See varc_sc.h. */
u32 ScShape::slice(cd z, u8 bits, cd *p) const
{
	if (!real)
		return qam_slice(z, bits, p);
	f64 s = pam_scale(bits);
	s32 level;
	u32 v = pam_slice(z.real() / s, bits, &level);
	*p = { level * s, 0 };
	return v;
}

/*
 *    The transmitter
 */

/* See varc_sc.h. */
ScTx::ScTx(const ScShape &s)
	: shape_(s), table_(s.start_table()), recent_(2 * s.half_span()),
	  pulse_(s.pulse())
{
	for (u8 m = 0; m < 4; m++)
		sync_[m] = s.sync(m);
	carrier_.init(TAU * s.carrier / SC_BUILT);
	/* the taps of each phase, in the order of recent_ */
	for (s32 p = 0; p < SC_SPS; p++)
		for (size_t j = 0; j < recent_.size(); j++)
			phased_.push_back(pulse_[j * SC_SPS + static_cast<size_t>(p)]);
	/* the real part of a complex envelope has half its power */
	gain_ = s.real ? SC_LEVEL : SC_LEVEL * std::sqrt(2.0);
}

/* the next eight levels of PCM, inverted or not so that the running
   sum goes back towards 0 */
void ScTx::polarity_block(u8 bits)
{
	u32 top = 1u << (bits - 1);
	u32 v[SC_DC_BLOCK];
	f64 total = 0;
	auto level = [&](u32 x) {
		return pam_level(x, bits) * pam_scale(bits);
	};
	for (s32 i = 0; i < SC_DC_BLOCK; i++) {
		/* the first symbol's sign is the flag */
		v[i] = reader_.take(i == 0 ? bits - 1u : bits);
		total += level(v[i]);
	}
	bool flip = total * sum_ > 0 || (total == 0 && sum_ > 0);
	for (s32 i = 0; i < SC_DC_BLOCK; i++) {
		u32 x = flip ? v[i] ^ top : v[i];
		sum_ += level(x);
		queue_.push_back(cd(level(x), 0));
	}
}

/* the next symbol of the superframe */
cd ScTx::symbol()
{
	u8 bits = shape_.bits_of(table_);
	cd s;
	if (at_ < SC_SYNC) {
		s = sync_[id_][static_cast<size_t>(at_)];
		sum_ += s.real();
	} else {
		if (queue_.empty()) {
			if (!bits) {
				queue_.push_back(cd());
			} else if (cells_) {
				/* a block of the low-density code: one
				   codeword */
				std::vector<cd> b = cells_->encode(&reader_);
				queue_.insert(queue_.end(), b.begin(), b.end());
			} else if (grid_) {
				/* a block is coded whole */
				std::vector<cd> b = grid_->encode(
					&reader_, shape_.block(table_) * SC_GROUP);
				queue_.insert(queue_.end(), b.begin(), b.end());
			} else if (shape_.real) {
				polarity_block(bits);
			} else {
				queue_.push_back(shape_.point(
					reader_.take(bits), bits));
			}
		}
		s = queue_.front();
		queue_.pop_front();
	}
	if (++at_ == SC_SUPER) {
		at_ = 0;
		if (next_ >= 0) {
			id_ = static_cast<u8>(next_);
			next_ = -1;
			table_ = next_table_;
			u16 f = shape_.coded(table_);
			grid_.reset(f ? new TrellisGrid(f) : nullptr);
			u16 lf = shape_.ldpc_frame(table_);
			cells_.reset(lf ? new CellGrid(lf) : nullptr);
			queue_.clear();
		}
	}
	/* the next block's octets as the symbol before it goes out */
	s32 block = shape_.block(table_) * SC_GROUP;
	if (at_ >= SC_SYNC && (at_ - SC_SYNC) % block == 0) {
		reader_.init(nullptr, 0);
		wanting_ = true;
	}
	return s;
}

/* See varc_sc.h. */
bool ScTx::wants(Layout *l) const
{
	return wanting_ && shape_.layout(table_, l);
}

/* See varc_sc.h. */
void ScTx::give(const u8 *line)
{
	Layout l;
	shape_.layout(table_, &l);
	reader_.init(line, static_cast<size_t>(l.room));
	wanting_ = false;
}

/* See varc_sc.h. */
f64 ScTx::next()
{
	if (phase_ == 0)
		recent_.push(symbol());
	const cd *r = recent_.newest();
	const f64 *h = &phased_[static_cast<size_t>(phase_) *
				   recent_.size()];
	/* two sums of each part at once (dot_cplx()) */
	const cd sum = dot_cplx(h, r, recent_.size());
	f64 er = sum.real(), ei = sum.imag();
	phase_ = (phase_ + 1) % SC_SPS;
	f64 s;
	if (shape_.real) {
		s = er * gain_ * trim_;
	} else {
		cd c = carrier_.next();
		s = (er * c.real() - ei * c.imag()) * gain_ * trim_;
	}
	if (std::fabs(s) >= 1)
		clipped_++;
	return std::max(-1.0, std::min(1.0, s));
}

/* See varc_sc.h. */
void ScTx::adopt(u8 mark, const Table &t)
{
	Table n = t;
	u16 f = shape_.coded(t);
	if (u16 lf = shape_.ldpc_frame(t)) {
		/* the low-density code (11.10) */
		n.entries = { static_cast<u8>(lf / 8),
			      static_cast<u8>(lf % 8), 1 };
	} else if (f) {
		n.entries = { static_cast<u8>(f / 8), static_cast<u8>(f % 8) };
	} else {
		u8 least = shape_.real ? 1 : 2;
		n.entries = { std::max(shape_.bits_of(t), least) };
	}
	next_ = mark & 3;
	next_table_ = n;
}

/* See varc_sc.h. */
void ScTx::reset()
{
	next_ = 0;
	next_table_ = shape_.start_table();
}

/* See varc_sc.h. */
void ScTx::trim(f64 db)
{
	trim_ = std::pow(10.0, -std::max(db, 0.0) / 20);
}

/*
 *    The receiver
 */

/* See varc_sc.h. */
ScRx::ScRx(const ScShape &s)
	: shape_(s), sync0_(s.sync(0)), pulse_(s.pulse()),
	  mixed_(s.pulse().size()), mixed_real_(s.pulse().size()),
	  line_(RING), taps_(2 * REACH + 1), eq_in_(2 * REACH + 1)
{
	carrier_.init(TAU * s.carrier / SC_BUILT);
	tables_[0] = s.start_table();
}

/* the line after the matched filter at sample i */
cd ScRx::at(s64 i) const
{
	return line_[static_cast<size_t>(i & (RING - 1))];
}

/* See varc_sc.h. */
void ScRx::feed(f64 x)
{
	cd y;
	/* the pulse is the same each side of its middle: each tap but
	   the first and the middle serves two samples.  Two sums at once
	   (dot_real() and the others): the processor need not wait for
	   each add */
	const size_t mid = pulse_.size() / 2;
	const f64 *h = &pulse_[mid];
	if (!even_) {
		/* a shifted matched filter: each tap once */
		const size_t len = pulse_.size();
		if (shape_.real) {
			mixed_real_.push(x);
			y = cd(dot_real(pulse_.data(), mixed_real_.newest(),
					len), 0);
		} else {
			mixed_.push(x * std::conj(carrier_.next()));
			y = dot_cplx(pulse_.data(), mixed_.newest(), len);
		}
	} else if (shape_.real) {
		/* PCM: levels on one axis */
		mixed_real_.push(x);
		const f64 *m = mixed_real_.newest();
		y = cd(dot_real_sym(h, m, mid,
				    pulse_[0] * m[0] + h[0] * m[mid]), 0);
	} else {
		mixed_.push(x * std::conj(carrier_.next()));
		const cd *m = mixed_.newest();
		const cd y0(pulse_[0] * m[0].real() + h[0] * m[mid].real(),
			    pulse_[0] * m[0].imag() + h[0] * m[mid].imag());
		y = dot_cplx_sym(h, m, mid, y0);
	}
	line_[static_cast<size_t>(n_ & (RING - 1))] = y;
	n_++;
	if (stage_ == HUNT) {
		hunt();
		return;
	}
	while (stage_ != HUNT && n_ > centre_ + REACH)
		symbol();
}

/* the sync word of any mark ending at the newest sample: lock to the
   best match once it is two symbols past */
void ScRx::hunt()
{
	s64 t = n_ - 1;
	if (t < hunt_from_ + SC_SYNC * SC_SPS + static_cast<s64>(pulse_.size()))
		return;
	f64 most = 0;
	cd q[4];
	f64 e = 0;
	for (s32 i = 0; i < SC_SYNC; i++) {
		cd y = at(t - SC_SPS * (SC_SYNC - 1 - i));
		q[i / (SC_SYNC / 4)] += y * std::conj(sync0_[static_cast<size_t>(i)]);
		e += std::norm(y);
	}
	if (e > 0) {
		for (u8 m = 0; m < 4; m++) {
			f64 s[4];
			sc_quarters(m, s);
			cd c = s[0] * q[0] + s[1] * q[1] + s[2] * q[2] +
				s[3] * q[3];
			f64 match = std::norm(c) / (e * SC_SYNC);
			most = std::max(most, match);
			if (match > SYNC_FIND && match > best_) {
				match_before_ = before_;
				match_after_ = -1;
				best_ = match;
				best_at_ = t;
				best_gain_ = c / static_cast<f64>(SC_SYNC);
				best_mark_ = m;
			}
		}
	}
	if (best_at_ >= 0 && t == best_at_ + 1)
		match_after_ = most;
	before_ = most;
	if (best_at_ < 0 || t - best_at_ < 2 * SC_SPS)
		return;
	/* the peak of the match between two samples (a parabola through
	   three): the matched filter shifted to it, and the hunt again */
	if (shifts_ < 2 && match_before_ >= 0 && match_after_ >= 0) {
		f64 a = match_before_, b = best_, c = match_after_;
		f64 den = a - 2 * b + c;
		f64 d = den < 0 ? 0.5 * (a - c) / den : 0;
		shifts_++;
		if (std::fabs(d) > 0.02 && std::fabs(d) < 1) {
			shift_ += d;
			pulse_ = shape_.pulse(shift_);
			even_ = false;
			hunt_from_ = n_;
			best_ = 0;
			best_at_ = -1;
			return;
		}
	}
	/* in step: the next symbol is the first of the data */
	locked_ = true;
	id_ = best_mark_;
	centre_ = best_at_ + SC_SPS;
	symbol_ = SC_SYNC;
	std::fill(taps_.begin(), taps_.end(), cd());
	taps_[REACH] = 1.0 / best_gain_;
	missed_ = 0;
	block_.clear();
	for (cd &h : heard_)
		h = cd();
	for (cd &h : near_)
		h = cd();
	heard_e_ = 0;
	syncs++;
	if (stage_ == HUNT)
		stage_ = measured_n_ ? STEADY : TRAIN;
	if (stage_ == TRAIN) {
		settled_ = 0;
		noise_ = signal_ = 0;
	}
	best_ = 0;
	best_at_ = -1;
}

/* the equaliser at the symbol whose middle is sample centre; its
   samples and their power stay for adapt() */
cd ScRx::equalize(s64 centre)
{
	f64 zr = 0, zi = 0, p = 0;
	for (s32 k = -REACH; k <= REACH; k++) {
		cd x = at(centre + k);
		cd t = taps_[static_cast<size_t>(k + REACH)];
		eq_in_[static_cast<size_t>(k + REACH)] = x;
		zr += t.real() * x.real() - t.imag() * x.imag();
		zi += t.real() * x.imag() + t.imag() * x.real();
		p += x.real() * x.real() + x.imag() * x.imag();
	}
	eq_power_ = p;
	return cd(zr, zi);
}

/* the equaliser a step nearer, at the symbol of the last equalize():
   err is what it gave less what was sent */
void ScRx::adapt(cd err)
{
	if (eq_power_ <= 0)
		return;
	cd g = -(stage_ == TRAIN ? 0.05 : 0.01) / eq_power_ * err;
	for (size_t k = 0; k < taps_.size(); k++) {
		cd x = eq_in_[k];
		/* g times the conjugate of x */
		taps_[k] += cd(g.real() * x.real() + g.imag() * x.imag(),
			       g.imag() * x.real() - g.real() * x.imag());
	}
}

/* the delay of the equaliser, samples from its middle tap: the slope of
   its phase between two frequencies in the band */
f64 ScRx::eq_delay() const
{
	const f64 w = M_PI / (2 * SC_SPS);
	cd lo, hi;
	for (s32 k = -REACH; k <= REACH; k++) {
		cd t = taps_[static_cast<size_t>(k + REACH)];
		f64 a = w * k;
		cd turn(std::cos(a), std::sin(a));
		hi += t * std::conj(turn);
		lo += t * turn;
	}
	if (std::norm(lo) <= 0 || std::norm(hi) <= 0)
		return 0;
	return -std::arg(hi * std::conj(lo)) / (2 * w);
}

/* the end of a sync word: its mark, or a miss */
void ScRx::sync_check()
{
	u8 m = static_cast<u8>((std::real(heard_[1] * std::conj(heard_[0])) <
				0 ? 1 : 0) |
			       (std::real(heard_[2] * std::conj(heard_[0])) <
				0 ? 2 : 0));
	f64 s[4];
	sc_quarters(m, s);
	cd c = s[0] * heard_[0] + s[1] * heard_[1] + s[2] * heard_[2] +
		s[3] * heard_[3];
	/* the match against the power of what arrived: 1 for a clean
	   word at any level */
	f64 match = heard_e_ > 0 ? std::abs(c) /
		std::sqrt(heard_e_ * SC_SYNC) : 0;
	heard_e_ = 0;
	for (cd &h : heard_)
		h = cd();
	f64 near[5];
	for (s32 d = 0; d < 5; d++)
		near[d] = std::norm(near_[d]);
	for (cd &h : near_)
		h = cd();
	if (match < SYNC_KEEP || !have_[m]) {
		if (++missed_ > SYNC_MISSES)
			lose();
		return;
	}
	missed_ = 0;
	/* the peak of the word between two samples: a parabola through
	   the best of the three in the middle and its two neighbours */
	s32 top = 1;
	for (s32 d = 2; d <= 3; d++)
		if (near[d] > near[top])
			top = d;
	f64 a = near[top - 1], b = near[top], c3 = near[top + 1];
	f64 den = a - 2 * b + c3;
	if (!finding_) {
		/* on the far clock: the delay that the equaliser makes up,
		   which moves smoothly with the line's time */
		late_ = eq_delay();
		late_owed_ = true;
	} else if (den < 0) {
		late_ = top - 2 + 0.5 * (a - c3) / den;
		late_owed_ = true;
	}
	/* the far end can change its level (6.6): the equaliser to the
	   gain and the phase of the word */
	cd g = c / static_cast<f64>(SC_SYNC);
	if (std::abs(g) > 0)
		for (cd &t : taps_)
			t /= g;
	id_ = m;
	syncs++;
}

/* one symbol of the superframe */
void ScRx::symbol()
{
	cd z = equalize(centre_);
	if (symbol_ < SC_SYNC) {
		cd known = sync0_[static_cast<size_t>(symbol_)];
		heard_[symbol_ / (SC_SYNC / 4)] += z * std::conj(known);
		/* the timing: the matched filter's line each side, against
		   the first quarter (the same for each mark) */
		if (symbol_ < SC_SYNC / 4)
			for (s32 d = -2; d <= 2; d++)
				near_[d + 2] += at(centre_ + d) * std::conj(known);
		heard_e_ += std::norm(z);
		/* the first quarter is the same for each mark */
		if (symbol_ < SC_SYNC / 4)
			adapt(z - known);
		if (symbol_ == SC_SYNC - 1)
			sync_check();
	} else {
		data(z);
	}
	if (stage_ == HUNT)
		return;
	centre_ += SC_SPS;
	if (++symbol_ == SC_SUPER)
		symbol_ = 0;
}

/* a data symbol: its value, the equaliser, the noise */
void ScRx::data(cd z)
{
	const Table &t = tables_[id_ & 3];
	u8 bits = shape_.bits_of(t);
	const CellGrid *cells = cells_for(t);
	const TrellisGrid *trellis = cells ? nullptr : trellis_for(t);
	cd p;
	f64 d;
	if (cells || trellis) {
		/* the low-density code or the trellis code: the symbol is
		   kept for the decoder, and the nearest point of odd whole
		   numbers teaches the equaliser */
		f64 sc = cells ? cells->scale() : trellis->scale();
		auto odd = [sc](f64 x) {
			return sc * (2 * std::floor(x / (2 * sc)) + 1);
		};
		p = cd(odd(z.real()), odd(z.imag()));
		heard_block_.push_back(z);
		d = sc * sc;
	} else {
		block_.push_back(shape_.slice(z, bits, &p));
		/* a point that was not read teaches nothing */
		d = shape_.real ? pam_scale(bits) * pam_scale(bits) :
			qam_scale(bits) * qam_scale(bits);
	}
	cd err = z - p;
	f64 e = shape_.real ? err.real() * err.real() : std::norm(err);

	if (e < d) {
		adapt(err);
		if (id_ == 0 && stage_ == TRAIN && !finding_ &&
		    ++settled_ > SETTLE) {
			noise_ += e;
			signal_ += 1;
			if (signal_ >= MEASURE) {
				measured_ = signal_ / std::max(noise_, 1e-12);
				measured_n_++;
				stage_ = STEADY;
				propose();
			}
		} else if (stage_ == STEADY) {
			/* the noise of the line since, for a higher table
			   when the line stays better */
			noise_ = noise_ * (1 - 1.0 / 4096) + e / 4096;
		}
	}
	s32 held = static_cast<s32>(cells || trellis ? heard_block_.size() :
					    block_.size());
	if (held == shape_.block(t) * SC_GROUP)
		finish_block();
	if (stage_ == STEADY && symbol_ == SC_SUPER - 1 && noise_ > 0) {
		/* once a superframe: is the line better than the table? */
		f64 snr = 1 / noise_;
		Table next;
		f64 keep = measured_;
		measured_ = snr;
		next = load();
		measured_ = keep;
		s32 nb = shape_.net(next);
		if (proposed_bits_ && nb > proposed_bits_ * 13 / 12) {
			if (++better_ >= BETTER) {
				better_ = 0;
				measured_ = snr;
				propose();
			}
		} else {
			better_ = 0;
		}
	}
}

/* the block read: its bits, to the link layer */
void ScRx::finish_block()
{
	const Table &t = tables_[id_ & 3];
	u8 bits = shape_.bits_of(t);
	BitWriter w;
	Arrived a;
	if (const CellGrid *cells = cells_for(t)) {
		/* one codeword; if it does not meet its checks, the link
		   layer is told that each octet is unknown */
		f64 noise = noise_ > 0 ? noise_ :
			1 / std::max(measured_, 1e-12);
		bool read = cells->decode(heard_block_, noise, &w);
		heard_block_.clear();
		if (!shape_.layout(t, &a.layout))
			return;
		a.line = w.finish(static_cast<size_t>(a.layout.room));
		if (!read) {
			a.erased.assign(a.line.size(), 1);
			ldpc_unread++;
		}
		ldpc_blocks++;
		arrived_.push_back(std::move(a));
		return;
	}
	if (const TrellisGrid *grid = trellis_for(t)) {
		/* the Viterbi decoder; the check octets find its errors */
		grid->decode(heard_block_, shape_.block(t) * SC_GROUP, &w);
		heard_block_.clear();
		if (!shape_.layout(t, &a.layout))
			return;
		a.line = w.finish(static_cast<size_t>(a.layout.room));
		arrived_.push_back(std::move(a));
		return;
	}
	if (shape_.real) {
		u32 top = 1u << (bits - 1);
		for (size_t i = 0; i + SC_DC_BLOCK <= block_.size();
		     i += SC_DC_BLOCK) {
			bool flip = block_[i] & top;
			for (s32 k = 0; k < SC_DC_BLOCK; k++) {
				u32 v = block_[i + static_cast<size_t>(k)];
				if (flip)
					v ^= top;
				w.put(v, k == 0 ? bits - 1u : bits);
			}
		}
	} else {
		for (u32 v : block_)
			w.put(v, bits);
	}
	block_.clear();
	if (!shape_.layout(t, &a.layout))
		return;
	a.line = w.finish(static_cast<size_t>(a.layout.room));
	arrived_.push_back(std::move(a));
}

/* back to hunting */
void ScRx::lose()
{
	locked_ = false;
	stage_ = HUNT;
	block_.clear();
	heard_block_.clear();
	best_ = 0;
	best_at_ = -1;
	shifts_ = 0;
	losses++;
	Arrived a;
	a.lost = true;
	arrived_.push_back(a);
}

/* See varc_sc.h. */
bool ScRx::late(f64 *samples)
{
	if (!late_owed_)
		return false;
	late_owed_ = false;
	*samples = late_;
	return true;
}

/* See varc_sc.h. */
Table ScRx::load() const
{
	if (ask_code_ || ask_bits_)
		return asked();
	Table best = shape_.start_table();
	s32 most = -1;
	for (const Code &c : CODES) {
		f64 gap = std::pow(10.0, (c.gap_db + SC_MARGIN_DB + extra_db_) /
				      10);
		f64 b = std::log2(1 + measured_ / gap);
		if (shape_.real)
			b /= 2;
		u8 most_bits = shape_.real ? SC_MAX_PAM : SC_MAX_QAM;
		u8 least = shape_.real ? 1 : 2;
		Table t;
		t.check = 16;
		t.entries.assign(1, static_cast<u8>(std::max<f64>(
			least, std::min<f64>(std::floor(b), most_bits))));
		if (c.rate > 0)
			t.check = checks_for(c.rate, shape_.block(t) *
					     shape_.group_bits(t.entries[0]) / 8);
		s32 net = shape_.net(t);
		if (net > most) {
			most = net;
			best = t;
		}
	}
	/* the trellis code (11.6), with no check octets or with few: its
	   errors come in bursts that a weak Reed-Solomon code does not
	   mend */
	for (s32 k = 0; k < 2 && !shape_.real; k++) {
		f64 rate = k == 0 ? 1.0 : 0.99;
		f64 gap = std::pow(10.0, (TRELLIS_GAP_DB[k] + SC_MARGIN_DB +
					     extra_db_) / 10);
		f64 f = std::floor(8 * std::log2(1 + measured_ / gap));
		if (f < TRELLIS_LEAST)
			continue;
		u16 tf = static_cast<u16>(std::min<f64>(f, TRELLIS_MOST));
		Table t;
		t.entries = { static_cast<u8>(tf / 8), static_cast<u8>(tf % 8) };
		t.check = checks_for(rate, shape_.block_bits(t) / 8);
		s32 net = shape_.net(t);
		if (net > most) {
			most = net;
			best = t;
		}
	}
	if (!shape_.real) {
		/* the low-density code (11.10), on a line good for enough
		   bits a symbol */
		f64 gap = std::pow(10.0, (LDPC_GAP_DB + SC_MARGIN_DB +
					     extra_db_) / 10);
		f64 f = std::floor(8 * std::log2(1 + measured_ / gap));
		if (f >= LDPC_ASK_LEAST) {
			u16 lf = static_cast<u16>(std::min<f64>(f, CELLS_MOST));
			Table t;
			t.check = 0;
			t.entries = { static_cast<u8>(lf / 8),
				      static_cast<u8>(lf % 8), 1 };
			if (shape_.net(t) > most)
				best = t;
		}
	}
	return best;
}

/* the table that +VARC asks for: the bits a symbol and the code that it
   sets, the line's choice for the other (the code with its check
   octets, 6.9) */
Table ScRx::asked() const
{
	u8 most_bits = shape_.real ? SC_MAX_PAM : SC_MAX_QAM;
	u8 least = shape_.real ? 1 : 2;
	/* the code nearest to the one asked for, for its margin */
	const Code *near = nullptr;
	for (const Code &c : CODES)
		if (c.rate > 0 && (!near || std::fabs(c.rate - ask_code_ / 100.0) <
				   std::fabs(near->rate - ask_code_ / 100.0)))
			near = &c;
	Table best = shape_.start_table();
	s32 most = -1;
	for (const Code &c : CODES) {
		if (ask_code_ && &c != near)
			continue;
		f64 gap = std::pow(10.0, (c.gap_db + SC_MARGIN_DB +
					     extra_db_) / 10);
		f64 b = std::log2(1 + measured_ / gap);
		if (shape_.real)
			b /= 2;
		Table t;
		t.entries.assign(1, ask_bits_ ? std::max(least, std::min(
			ask_bits_, most_bits)) : static_cast<u8>(std::max<f64>(
			least, std::min<f64>(std::floor(b), most_bits))));
		f64 rate = ask_code_ ? ask_code_ / 100.0 : c.rate;
		t.check = rate > 0 ? checks_for(rate, shape_.block(t) *
				 shape_.group_bits(t.entries[0]) / 8) : 16;
		/* bits that the line bears with this code: the most; none
		   bears them: the strongest code */
		s32 net = shape_.net(t);
		if (ask_bits_ && ask_bits_ > b)
			net = c.rate > 0 ? static_cast<s32>(-1000 * c.rate) : -1000;
		if (net > most) {
			most = net;
			best = t;
		}
	}
	return best;
}

/* the grid of the trellis code for table t, 0 if t is not one */
const TrellisGrid *ScRx::trellis_for(const Table &t)
{
	u16 f = shape_.coded(t);
	if (!f)
		return nullptr;
	if (!trellis_ || trellis_frame_ != f) {
		trellis_.reset(new TrellisGrid(f));
		trellis_frame_ = f;
	}
	return trellis_.get();
}

/* the grid of the low-density code for table t, 0 if t is not one */
const CellGrid *ScRx::cells_for(const Table &t)
{
	u16 f = shape_.ldpc_frame(t);
	if (!f)
		return nullptr;
	if (!cells_ || cells_frame_ != f) {
		cells_.reset(new CellGrid(f));
		cells_frame_ = f;
	}
	return cells_.get();
}

/* ask for the table that the line bears */
void ScRx::propose()
{
	proposal_ = load();
	have_proposal_ = true;
	proposed_bits_ = shape_.net(proposal_);
	noise_ = 1 / std::max(measured_, 1e-12);
}

/* See varc_sc.h. */
bool ScRx::take(Arrived *a)
{
	if (arrived_.empty())
		return false;
	*a = std::move(arrived_.front());
	arrived_.pop_front();
	return true;
}

/* See varc_sc.h. */
bool ScRx::proposal(Table *t)
{
	if (!have_proposal_)
		return false;
	have_proposal_ = false;
	*t = proposal_;
	return true;
}

/* See varc_sc.h. */
void ScRx::expect(u8 mark, const Table &t)
{
	tables_[mark & 3] = t;
	have_[mark & 3] = true;
}

/* See varc_sc.h. */
void ScRx::back_off(f64 db)
{
	extra_db_ += db;
	if (measured_n_)
		propose();
}

/* See varc_sc.h. */
void ScRx::remeasure(f64 db)
{
	extra_db_ += db;
	if (locked_)
		stage_ = TRAIN;
	measured_n_ = 0;
	settled_ = 0;
	noise_ = signal_ = 0;
	have_proposal_ = false;
}

/* See varc_sc.h. */
Health ScRx::health() const
{
	Health h;
	h.locked = locked_;
	h.steady = locked_ && stage_ == STEADY;
	h.snr_db = measured_ > 0 ? 10 * std::log10(measured_) : 0;
	return h;
}

/* See varc_sc.h. */
s32 ScRx::bps() const
{
	return locked_ ? shape_.net(tables_[id_ & 3]) : 0;
}

} // namespace varc
} // namespace dsp
