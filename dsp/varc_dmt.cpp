/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_dmt.cpp - V.ARC/DMT (varc_dmt.h, docs/varc-spec-details.md, 9)
 *
 */

#include "varc_dmt.h"

#include <algorithm>
#include <cmath>

namespace dsp {
namespace varc {

using cd = std::complex<double>;

static const double TAU = 6.283185307179586;

/* symbols after the first sync before the receiver measures, and the
   symbols that it measures over */
static const s32 SETTLE = 12;
static const s32 MEASURE = 64;
/* the sync symbol: the match that finds it, and that keeps it */
static const double SYNC_FIND = 0.5;
static const double SYNC_KEEP = 0.35;
/* superframes of missed sync symbols before the receiver hunts again */
static const s32 SYNC_MISSES = 3;
/* superframes in a row that a better table must look good for */
static const s32 BETTER = 4;

/* See varc_dmt.h. */
DmtPlan DmtPlan::for_rate(double fs)
{
	DmtPlan p;
	p.fs = fs;
	p.n = fs < 30000 ? 512 : fs < 60000 ? 1024 : fs < 120000 ? 2048 : 4096;
	p.cp = p.n / 16;
	p.symbols = 32;
	return p;
}

/* See varc_dmt.h. */
std::vector<s16> DmtPlan::spread() const
{
	std::vector<s16> s(static_cast<size_t>(half()), -1);
	s32 turn = 0;
	for (s32 k = 2; k < half() && k <= top(); k++) {
		if (is_pilot(k))
			continue;
		s[static_cast<size_t>(k)] = static_cast<s16>(turn++ % DMT_SPREAD);
	}
	return s;
}

/* See varc_dmt.h. */
Table DmtPlan::start_table() const
{
	Table t;
	t.check = DMT_START_CHECK;
	t.entries.assign(static_cast<size_t>(half()), 0);
	std::vector<s16> s = spread();
	s32 seen = 0;
	for (size_t k = 0; k < s.size() && seen < DMT_SPREAD; k++) {
		if (s[k] >= 0) {
			t.entries[k] = 2;
			seen++;
		}
	}
	return t;
}

/* See varc_dmt.h. */
s32 table_bits(const Table &t)
{
	s32 b = 0;
	for (u8 e : t.entries)
		b += e;
	return b;
}

/* See varc_dmt.h. */
s32 DmtPlan::group(const Table &t) const
{
	s32 total = table_bits(t);
	s32 g = 1;
	while (g < symbols && g * total / 8 < DMT_GROUP_OCTETS)
		g *= 2;
	return g;
}

/* See varc_dmt.h. */
bool DmtPlan::layout(const Table &t, Layout *l) const
{
	return l->init(group(t) * table_bits(t) / 8, t.check);
}

/* See varc_dmt.h. */
s32 DmtPlan::net(const Table &t) const
{
	Layout l;
	if (!layout(t, &l))
		return 0;
	double groups = symbols / group(t);
	return static_cast<s32>(groups * l.payload * 8 * fs / superframe());
}

/* See varc_dmt.h. */
std::vector<std::vector<cd>> DmtPlan::known() const
{
	u32 x = 0x5EEDA5C1u ^ (colour * 0x9E3779B9u);
	const double r = std::sqrt(0.5);
	std::vector<std::vector<cd>> rows(static_cast<size_t>(DMT_TABLES +
							      symbols));
	for (auto &row : rows) {
		row.resize(static_cast<size_t>(half()));
		for (auto &p : row) {
			x ^= x << 13;
			x ^= x >> 17;
			x ^= x << 5;
			p = cd(x & 0x100 ? r : -r, x & 0x200 ? r : -r);
		}
	}
	return rows;
}

/*
 *    The transmitter
 */

/* See varc_dmt.h. */
DmtTx::DmtTx(const DmtPlan &p)
	: plan_(p), known_(p.known()), spread_(p.spread()),
	  table_(p.start_table())
{
	fft_.init(p.n);
	buf_.resize(static_cast<size_t>(p.n));
	/* each carrier and its image: two units of power */
	scale_ = DMT_LEVEL / std::sqrt(2.0 * (p.half() - 1));
}

/* See varc_dmt.h. */
bool DmtTx::wants(Layout *l) const
{
	return wanting_ && plan_.layout(table_, l);
}

/* See varc_dmt.h. */
void DmtTx::give(const u8 *line)
{
	Layout l;
	plan_.layout(table_, &l);
	reader_.init(line, static_cast<size_t>(l.room));
	wanting_ = false;
}

/* the samples of the next symbol: guard and body */
void DmtTx::build()
{
	const s32 n = plan_.n, half = plan_.half();
	size_t row = static_cast<size_t>(symbol_ == 0 ? id_ :
					 DMT_TABLES + symbol_ - 1);
	bool spreading = symbol_ > 0 && id_ == 0;
	cd spoken[DMT_SPREAD];
	if (spreading)
		for (auto &p : spoken)
			p = qam_point(reader_.take(2), 2);
	std::fill(buf_.begin(), buf_.end(), cf(0, 0));
	for (s32 k = 1; k < half; k++) {
		size_t kk = static_cast<size_t>(k);
		u8 bits = kk < table_.entries.size() ? table_.entries[kk] : 0;
		cd x;
		if (spreading)
			x = spread_[kk] >= 0 ?
				spoken[spread_[kk]] * known_[row][kk] :
				known_[row][kk];
		else if (symbol_ > 0 && bits > 0)
			x = qam_point(reader_.take(bits), bits);
		else
			x = known_[row][kk];
		buf_[kk] = cf(static_cast<float>(x.real()),
			      static_cast<float>(x.imag()));
		buf_[static_cast<size_t>(n - k)] = std::conj(buf_[kk]);
	}
	fft_.inverse(buf_.data());
	out_.clear();
	cursor_ = 0;
	for (s32 i = n - plan_.cp; i < n; i++)
		out_.push_back(buf_[static_cast<size_t>(i)].real());
	for (s32 i = 0; i < n; i++)
		out_.push_back(buf_[static_cast<size_t>(i)].real());
	for (double &s : out_) {
		s *= scale_ * trim_;
		if (std::fabs(s) >= 1) {
			clipped_++;
			s = s < 0 ? -1 : 1;
		}
	}
	/* a group's octets are asked for after its last symbol; a new
	   table starts with a superframe */
	s32 done = symbol_;
	s32 group = plan_.group(table_);
	if (++symbol_ > plan_.symbols) {
		symbol_ = 0;
		if (next_ >= 0) {
			id_ = static_cast<u8>(next_);
			table_ = next_table_;
			next_ = -1;
		}
	}
	if (done > 0 && done % group == 0) {
		reader_.init(nullptr, 0);
		wanting_ = true;
	}
}

/* See varc_dmt.h. */
double DmtTx::next()
{
	if (cursor_ >= out_.size())
		build();
	return out_[cursor_++];
}

/* See varc_dmt.h. */
void DmtTx::adopt(u8 mark, const Table &t)
{
	next_table_ = t;
	next_table_.entries.resize(static_cast<size_t>(plan_.half()), 0);
	for (s32 k = 0; k < plan_.half(); k++) {
		u8 &b = next_table_.entries[static_cast<size_t>(k)];
		if (k == 0 || DmtPlan::is_pilot(k))
			b = 0;
		b = std::min(b, MAX_BITS);
	}
	next_ = mark & 3;
}

/* See varc_dmt.h. */
void DmtTx::reset()
{
	next_table_ = plan_.start_table();
	next_ = 0;
}

/* See varc_dmt.h. */
void DmtTx::trim(double db)
{
	trim_ = std::pow(10.0, -std::max(0.0, db) / 20);
}

/*
 *    The receiver
 */

/* See varc_dmt.h. */
DmtRx::DmtRx(const DmtPlan &p)
	: plan_(p), known_(p.known()), spread_(p.spread())
{
	fft_.init(p.n);
	buf_.resize(static_cast<size_t>(p.n));
	hist_.init(4 * p.span());
	tables_[0] = p.start_table();
	size_t half = static_cast<size_t>(p.half());
	h_.assign(half, cd(0, 0));
	h0_ = h_;
	noise_.assign(half, 1);
	measured_.assign(half, 0);
	hunt_again();
}

/* back to the hunt for the rhythm of guard and body */
void DmtRx::hunt_again()
{
	stage_ = HUNT;
	locked_ = false;
	size_t span = static_cast<size_t>(plan_.span());
	prod_.assign(static_cast<size_t>(plan_.cp), 0);
	pow_.assign(static_cast<size_t>(plan_.cp), 0);
	fold_c_.assign(span, 0);
	fold_p_.assign(span, 0);
	sum_c_ = sum_p_ = 0;
	hunted_ = 0;
	refined_ = false;
	writer_.finish(0);
	in_group_ = 0;
}

/* sample at of the hunt: the guard's match folded onto a span; after
   five spans, the start of the symbols if the match is good */
void DmtRx::hunt(s64 at)
{
	const s32 n = plan_.n, cp = plan_.cp, span = plan_.span();
	double x = hist_(at), y = hist_(at - n);
	size_t j = static_cast<size_t>(at % cp);
	double c = x * y, p = (x * x + y * y) / 2;
	sum_c_ += c - prod_[j];
	sum_p_ += p - pow_[j];
	prod_[j] = c;
	pow_[j] = p;
	size_t f = static_cast<size_t>(at % span);
	fold_c_[f] = 0.75 * fold_c_[f] + sum_c_;
	fold_p_[f] = 0.75 * fold_p_[f] + sum_p_;
	if (++hunted_ < 5 * span || hunted_ % span)
		return;
	size_t best = 0;
	for (size_t i = 1; i < fold_c_.size(); i++)
		if (fold_c_[i] > fold_c_[best])
			best = i;
	/* a signal, and a guard that copies its body */
	if (fold_p_[best] < 1e-6 * cp || fold_c_[best] < 0.6 * fold_p_[best])
		return;
	/* the sum ends at the last sample of a body: the next symbol
	   starts one later; the window starts half a guard into it */
	s64 start = static_cast<s64>(best) + 1 + cp / 2;
	s64 from = at + 1 - span;
	s64 w = from + ((start - from) % span + span) % span;
	next_start_ = w;
	stage_ = FRAME;
	searched_ = 0;
}

/* how well the n carriers at y match sync row (0 to 1), by the
   change from each carrier to the next, which a smooth channel keeps */
double DmtRx::sync_match(const cf *y, s32 row) const
{
	const auto &k_ = known_[static_cast<size_t>(row)];
	cd num(0, 0);
	double den = 0;
	cd prev(0, 0);
	for (s32 k = 1; k <= plan_.top(); k++) {
		size_t kk = static_cast<size_t>(k);
		cd z = cd(y[kk].real(), y[kk].imag()) * std::conj(k_[kk]);
		if (k > 1) {
			num += z * std::conj(prev);
			den += std::abs(z) * std::abs(prev);
		}
		prev = z;
	}
	return den > 0 ? std::abs(num) / den : 0;
}

/* the samples that a channel z is late against a channel h, by the
   turn from each carrier to the next: good to half a symbol */
static double drift(const std::vector<cd> &z, const std::vector<cd> &h,
		    s32 top, s32 n)
{
	cd turn(0, 0);
	for (s32 k = 3; k <= top; k++) {
		size_t kk = static_cast<size_t>(k);
		turn += z[kk] * std::conj(h[kk]) *
			std::conj(z[kk - 1] * std::conj(h[kk - 1]));
	}
	return -std::arg(turn) * n / TAU;
}

/* the channel from the sync symbol y of row; the timing, by the slope
   of its phase against the first one.  The line can move some samples
   from one sync to the next (two sound cards on clocks apart): the
   channel held moves with it first.  A channel far from the one held
   then (the far transmitter started again) is taken as it is, with the
   window placed again: true then. */
bool DmtRx::track(const cf *y, s32 row)
{
	const s32 half = plan_.half();
	const s32 top = plan_.top();
	const auto &kn = known_[static_cast<size_t>(row)];
	std::vector<cd> z(static_cast<size_t>(half), cd(0, 0));
	for (s32 k = 1; k < half; k++) {
		size_t kk = static_cast<size_t>(k);
		z[kk] = cd(y[kk].real(), y[kk].imag()) / kn[kk];
	}
	/* the move since the last sync, on the channel held */
	double moved = drift(z, h_, top, plan_.n);
	double miss = 0, held = 0;
	cd turn(0, 0);
	for (s32 k = 1; k < half; k++) {
		size_t kk = static_cast<size_t>(k);
		cd h = h_[kk] * std::polar(1.0, -TAU * k * moved / plan_.n);
		if (k >= 2 && k <= top) {
			miss += std::norm(z[kk] - h);
			held += std::norm(h);
			turn += z[kk] * std::conj(z[kk - 1]);
		}
	}
	if (miss > 0.1 * held) {
		double delay = -std::arg(turn) * plan_.n / TAU;
		s64 shift = std::lround(delay - plan_.cp / 3.0);
		next_start_ += shift;
		for (s32 k = 1; k < half; k++) {
			size_t kk = static_cast<size_t>(k);
			h_[kk] = z[kk] * std::polar(1.0, TAU * k * shift /
						    plan_.n);
		}
		h0_ = h_;
		return true;
	}
	for (s32 k = 1; k < half; k++) {
		size_t kk = static_cast<size_t>(k);
		h_[kk] *= std::polar(1.0, -TAU * k * moved / plan_.n);
		h_[kk] += 0.5 * (z[kk] - h_[kk]);
	}
	/* against the first channel: roughly by the turns, then by the
	   slope of what is left */
	double rough = drift(h_, h0_, top, plan_.n);
	double num = 0, den = 0;
	for (s32 k = 2; k <= top; k++) {
		size_t kk = static_cast<size_t>(k);
		double w = std::norm(h_[kk]) / noise_[kk];
		num += w * k * std::arg(h_[kk] * std::conj(h0_[kk]) *
					std::polar(1.0, TAU * k * rough /
						   plan_.n));
		den += w * k * k;
	}
	double late = rough + (den > 0 ? -num / den * plan_.n / TAU : 0);
	late_owed_ = true;
	late_ = late;
	/* a loop outside moves the line for less than 4 samples */
	if (std::fabs(late) < (steered_ ? 4 : 0.6))
		return false;
	s32 d = static_cast<s32>(std::lround(late));
	late_ -= d;
	next_start_ += d;
	for (s32 k = 1; k < half; k++)
		h_[static_cast<size_t>(k)] *= std::polar(1.0, d * TAU * k /
							  plan_.n);
	return false;
}

/* the next symbol: framing, sync, or data */
void DmtRx::symbol()
{
	const s32 n = plan_.n;
	const s64 start = next_start_;
	for (s32 i = 0; i < n; i++)
		buf_[static_cast<size_t>(i)] = cf(hist_(next_start_ + i), 0);
	next_start_ += plan_.span();
	fft_.forward(buf_.data());
	const cf *y = buf_.data();
	if (stage_ == FRAME) {
		s32 best = 0;
		double m = 0;
		for (s32 r = 0; r < DMT_TABLES; r++) {
			double v = sync_match(y, r);
			if (v > m) {
				m = v;
				best = r;
			}
		}
		/* a sync symbol has power on all its carriers: a tone, with
		   an eighth of the power on one carrier, is not one */
		double total = 0, most = 0;
		for (s32 k = 1; k < plan_.half(); k++) {
			double p = std::norm(buf_[static_cast<size_t>(k)]);
			total += p;
			most = std::max(most, p);
		}
		if (m < SYNC_FIND || 8 * most > total) {
			if (++searched_ > 3 * (plan_.symbols + 1))
				hunt_again();
			return;
		}
		const auto &kn = known_[static_cast<size_t>(best)];
		double mean = 0;
		cd turn(0, 0);
		for (s32 k = 1; k < plan_.half(); k++) {
			size_t kk = static_cast<size_t>(k);
			h_[kk] = cd(y[kk].real(), y[kk].imag()) / kn[kk];
			mean += std::norm(h_[kk]);
			if (k >= 2)
				turn += h_[kk] * std::conj(h_[kk - 1]);
		}
		mean /= plan_.half();
		/* the guard's match is good to a few samples; the channel
		   tells where the window must start: with the signal a third
		   of a guard into it */
		if (!refined_) {
			refined_ = true;
			double delay = -std::arg(turn) * n / TAU;
			s64 shift = std::lround(delay - plan_.cp / 3.0);
			if (shift && start + shift > hist_.end() - 3 * plan_.span()) {
				next_start_ = start + shift;
				return;
			}
		}
		std::fill(noise_.begin(), noise_.end(), std::max(1e-12,
								 mean * 0.01));
		h0_ = h_;
		id_ = static_cast<s16>(best);
		locked_ = true;
		syncs++;
		missed_ = 0;
		stage_ = TRAIN;
		trained_ = measured_n_ = 0;
		rows_.clear();
		std::fill(measured_.begin(), measured_.end(), 0.0);
		symbol_ = 1;
		in_group_ = 0;
		writer_.finish(0);
		return;
	}
	if (symbol_ == 0) {
		s32 best = 0;
		double m = 0;
		for (s32 r = 0; r < DMT_TABLES; r++) {
			double v = sync_match(y, r);
			if (v > m) {
				m = v;
				best = r;
			}
		}
		if (m >= SYNC_KEEP) {
			id_ = static_cast<s16>(best);
			missed_ = 0;
			syncs++;
			if (track(y, best) && stage_ == TRAIN) {
				trained_ = measured_n_ = 0;
				rows_.clear();
			}
			if (best == 0 && remeasure_) {
				remeasure_ = false;
				stage_ = TRAIN;
				trained_ = measured_n_ = 0;
		rows_.clear();
				std::fill(measured_.begin(), measured_.end(), 0.0);
			}
		} else if (++missed_ < SYNC_MISSES) {
			/* a sync missed while measuring: measure again */
			if (stage_ == TRAIN) {
				trained_ = measured_n_ = 0;
		rows_.clear();
				std::fill(measured_.begin(), measured_.end(),
					  0.0);
			}
		} else {
			losses++;
			Arrived a;
			a.lost = true;
			arrived_.push_back(a);
			hunt_again();
			return;
		}
		/* a line that looks good for a twelfth more bits, superframe
		   after superframe, is asked for them */
		if (stage_ == STEADY && proposed_ > 0) {
			s32 now = table_bits(load());
			if (now * 12 >= proposed_ * 13) {
				if (++better_ >= BETTER) {
					better_ = 0;
					propose();
				}
			} else {
				better_ = 0;
			}
		}
		symbol_ = 1;
		in_group_ = 0;
		writer_.finish(0);
		return;
	}
	demodulate(y);
	if (++symbol_ > plan_.symbols)
		symbol_ = 0;
}

/* a data symbol: its bits, the channel and the noise */
void DmtRx::demodulate(const cf *y)
{
	const s32 half = plan_.half();
	size_t row = static_cast<size_t>(DMT_TABLES + symbol_ - 1);
	const auto &kn = known_[row];
	bool have = have_[id_];
	const Table &t = tables_[id_];
	bool spreading = id_ == 0;
	std::vector<cd> x(static_cast<size_t>(half), cd(0, 0));
	if (spreading) {
		cd acc[DMT_SPREAD];
		double nrm[DMT_SPREAD] = {};
		for (s32 k = 1; k < half; k++) {
			size_t kk = static_cast<size_t>(k);
			if (spread_[kk] < 0)
				continue;
			cd g = h_[kk] * kn[kk];
			cd yy(y[kk].real(), y[kk].imag());
			acc[spread_[kk]] += std::conj(g) * yy / noise_[kk];
			nrm[spread_[kk]] += std::norm(g) / noise_[kk];
		}
		cd p[DMT_SPREAD];
		for (s32 i = 0; i < DMT_SPREAD; i++) {
			cd z = nrm[i] > 0 ? acc[i] / nrm[i] : cd(0, 0);
			writer_.put(qam_slice(z, 2, &p[i]), 2);
		}
		for (s32 k = 1; k < half; k++) {
			size_t kk = static_cast<size_t>(k);
			x[kk] = spread_[kk] >= 0 ? p[spread_[kk]] * kn[kk] :
				kn[kk];
		}
	} else {
		for (s32 k = 1; k < half; k++) {
			size_t kk = static_cast<size_t>(k);
			u8 bits = have && kk < t.entries.size() ?
				t.entries[kk] : 0;
			if (bits && std::norm(h_[kk]) > 0) {
				cd z = cd(y[kk].real(), y[kk].imag()) / h_[kk];
				cd pt;
				writer_.put(qam_slice(z, bits, &pt), bits);
				x[kk] = pt;
			} else {
				x[kk] = kn[kk];
			}
		}
	}
	/* the noise and the channel, by the points decided */
	bool measuring = stage_ == TRAIN && have && !finding_ &&
		++trained_ > SETTLE;
	double snr_sum = 0;
	s32 snr_n = 0;
	std::vector<double> row_eq;
	if (measuring)
		row_eq.assign(static_cast<size_t>(half), 0.0);
	/* a symbol that was not read (a click, the far end starting
	   again) does not move the channel or the noise */
	double err = 0, sig = 0;
	for (s32 k = 2; k <= plan_.top(); k++) {
		size_t kk = static_cast<size_t>(k);
		cd yy(y[kk].real(), y[kk].imag());
		err += std::norm(yy - h_[kk] * x[kk]);
		sig += std::norm(h_[kk] * x[kk]);
	}
	bool read = err < 0.25 * sig;
	for (s32 k = 1; k < half; k++) {
		size_t kk = static_cast<size_t>(k);
		cd yy(y[kk].real(), y[kk].imag());
		cd e = yy - h_[kk] * x[kk];
		double en = std::norm(e);
		if (read)
			noise_[kk] = std::max(1e-15, 0.9 * noise_[kk] +
					      0.1 * en);
		if (have && read)
			h_[kk] += 0.05 * e * std::conj(x[kk]);
		double g = std::norm(h_[kk]);
		double eq = g > 0 ? en / g : 1;
		if (measuring)
			row_eq[kk] = eq;
		else if (stage_ == STEADY && have && read)
			measured_[kk] = std::max(1e-12, measured_[kk] +
						 (eq - measured_[kk]) / 64);
		if (have && k >= 2 && k <= plan_.top() && g > 0) {
			snr_sum += 10 * std::log10(std::max(1e-3,
							    g / noise_[kk]));
			snr_n++;
		}
	}
	if (snr_n)
		mean_snr_db_ = snr_sum / snr_n;
	if (measuring) {
		rows_.push_back(std::move(row_eq));
		if (++measured_n_ == MEASURE)
			finish_measure();
	}
	/* the group's octets after its last symbol */
	if (!have) {
		if (symbol_ == plan_.symbols) {
			Arrived a;
			a.lost = true;
			arrived_.push_back(a);
			writer_.finish(0);
		}
		return;
	}
	s32 group = plan_.group(t);
	if (++in_group_ < group)
		return;
	in_group_ = 0;
	Arrived a;
	if (!plan_.layout(t, &a.layout)) {
		writer_.finish(0);
		return;
	}
	a.line = writer_.finish(static_cast<size_t>(a.layout.room));
	arrived_.push_back(std::move(a));
}

/* See varc_dmt.h. */
void DmtRx::feed(double x)
{
	hist_.push(static_cast<float>(x));
	s64 at = hist_.end() - 1;
	if (stage_ == HUNT) {
		hunt(at);
		return;
	}
	while (stage_ != HUNT && hist_.end() >= next_start_ + plan_.n)
		symbol();
}

/* See varc_dmt.h. */
bool DmtRx::take(Arrived *a)
{
	if (arrived_.empty())
		return false;
	*a = std::move(arrived_.front());
	arrived_.pop_front();
	return true;
}

/* See varc_dmt.h. */
double DmtRx::snr_db(s32 k) const
{
	return -10 * std::log10(measured_[static_cast<size_t>(k)]);
}

/* See varc_dmt.h. */
bool DmtRx::late(double *samples)
{
	if (!late_owed_)
		return false;
	late_owed_ = false;
	*samples = late_;
	return true;
}

/* See varc_dmt.h. */
Table DmtRx::load() const
{
	double extra = gap_db_ - DMT_GAP_DB;
	Table best;
	s32 most = -1;
	for (const Code &c : CODES) {
		double gap = std::pow(10.0, (c.gap_db + extra) / 10);
		Table t;
		t.check = DMT_LOADED_CHECK;
		t.entries.assign(static_cast<size_t>(plan_.half()), 0);
		for (s32 k = 1; k <= plan_.top() && k < plan_.half(); k++) {
			if (DmtPlan::is_pilot(k))
				continue;
			double snr = 1 / measured_[static_cast<size_t>(k)];
			double b = std::floor(std::log2(1 + snr / gap));
			t.entries[static_cast<size_t>(k)] = static_cast<u8>(
				std::max(0.0, std::min<double>(b, MAX_BITS)));
		}
		if (c.rate > 0)
			t.check = checks_for(c.rate, plan_.group(t) *
					     table_bits(t) / 8);
		s32 net = plan_.net(t);
		if (net > most) {
			most = net;
			best = t;
		}
	}
	return best;
}

/* the noise of each carrier from the symbols measured: the mean over
   the three quarters of them with the least noise, so that a few
   symbols that were not read (the far end starting again) do not count
   (9.5) */
void DmtRx::finish_measure()
{
	std::vector<std::pair<double, size_t>> by;
	for (size_t i = 0; i < rows_.size(); i++) {
		double sum = 0;
		for (s32 k = 2; k <= plan_.top(); k++)
			sum += rows_[i][static_cast<size_t>(k)];
		by.push_back({ sum, i });
	}
	std::sort(by.begin(), by.end());
	size_t keep = std::max<size_t>(1, by.size() * 3 / 4);
	std::fill(measured_.begin(), measured_.end(), 0.0);
	for (size_t j = 0; j < keep; j++)
		for (size_t k = 0; k < measured_.size(); k++)
			measured_[k] += rows_[by[j].second][k];
	for (double &m : measured_)
		m = std::max(1e-12, m / static_cast<double>(keep));
	rows_.clear();
	stage_ = STEADY;
	propose();
}

/* a table from what was measured, to ask for */
void DmtRx::propose()
{
	proposal_ = load();
	have_proposal_ = true;
	proposed_ = table_bits(proposal_);
	better_ = 0;
}

/* See varc_dmt.h. */
bool DmtRx::proposal(Table *t)
{
	if (!have_proposal_)
		return false;
	have_proposal_ = false;
	*t = proposal_;
	return true;
}

/* See varc_dmt.h. */
void DmtRx::expect(u8 mark, const Table &t)
{
	mark &= 3;
	if (!mark)
		return;
	tables_[mark] = t;
	tables_[mark].entries.resize(static_cast<size_t>(plan_.half()), 0);
	have_[mark] = true;
}

/* See varc_dmt.h. */
void DmtRx::back_off(double db)
{
	gap_db_ += db;
	if (stage_ == STEADY)
		propose();
}

/* See varc_dmt.h. */
void DmtRx::remeasure(double db)
{
	gap_db_ += db;
	remeasure_ = true;
}

/* See varc_dmt.h. */
Health DmtRx::health() const
{
	Health h;
	h.locked = locked_;
	h.steady = locked_ && stage_ == STEADY;
	h.snr_db = h.steady ? mean_snr_db_ : 0;
	return h;
}

/* See varc_dmt.h. */
s32 DmtRx::bps() const
{
	return locked_ && have_[id_] ? plan_.net(tables_[id_]) : 0;
}

} // namespace varc
} // namespace dsp
