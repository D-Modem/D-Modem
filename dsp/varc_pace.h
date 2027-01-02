/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_pace.h - a V.ARC mode at a rate other than the line's
 *                  (docs/varc-spec-details.md, 11.8): twice as fast
 *                  (V.ARC/PCM), a whole number of times slower (a slowed
 *                  mode), or at any rate through a resampler (a fit).
 *                  Each wraps a transmitter or a receiver.
 *
 *    D-Modem's own code, written from the specification.
 *
 */

#ifndef DSP_VARC_PACE_H
#define DSP_VARC_PACE_H

#include <deque>
#include <memory>
#include <vector>

#include "varc.h"

namespace dsp {
namespace varc {

/* The low-pass between a rate and times that rate: a windowed sinc of
   64 * times + 1 taps that adds up to 1. */
std::vector<f64> pace_filter(s32 times);

/* A transmitter that passes everything to the one it wraps. */
class SenderWrap : public Sender {
public:
	/* A wrapper of inner. */
	explicit SenderWrap(std::unique_ptr<Sender> inner)
		: inner_(std::move(inner)) {}
	/* See Sender. */
	bool wants(Layout *l) const override { return inner_->wants(l); }
	/* See Sender. */
	void give(const u8 *line) override { inner_->give(line); }
	/* See Sender. */
	void adopt(u8 mark, const Table &t) override { inner_->adopt(mark, t); }
	/* See Sender. */
	void reset() override { inner_->reset(); }
	/* See Sender. */
	u8 id() const override { return inner_->id(); }
	/* See Sender. */
	s32 bps() const override { return inner_->bps(); }
	/* See Sender. */
	void trim(f64 db) override { inner_->trim(db); }
	/* See Sender. */
	u64 clipped() const override { return inner_->clipped(); }

protected:
	std::unique_ptr<Sender> inner_;
};

/* A receiver that passes everything to the one it wraps. */
class ReceiverWrap : public Receiver {
public:
	/* A wrapper of inner. */
	explicit ReceiverWrap(std::unique_ptr<Receiver> inner)
		: inner_(std::move(inner)) {}
	/* See Receiver. */
	bool take(Arrived *a) override { return inner_->take(a); }
	/* See Receiver. */
	bool proposal(Table *t) override { return inner_->proposal(t); }
	/* See Receiver. */
	void expect(u8 mark, const Table &t) override
	{
		inner_->expect(mark, t);
	}
	/* See Receiver. */
	s16 id() const override { return inner_->id(); }
	/* See Receiver. */
	void back_off(f64 db) override { inner_->back_off(db); }
	/* See Receiver. */
	void remeasure(f64 db) override { inner_->remeasure(db); }
	/* See Receiver. */
	Health health() const override { return inner_->health(); }
	/* See Receiver. */
	s32 bps() const override { return inner_->bps(); }
	/* The receiver that it wraps. */
	const Receiver &inner() const { return *inner_; }
	/* See Receiver: in the samples of this wrapper's line. */
	bool late(f64 *samples) override
	{
		if (!inner_->late(samples))
			return false;
		*samples *= late_scale();
		return true;
	}
	/* See Receiver. */
	void steer(bool found) override { inner_->steer(found); }
	/* See Receiver. */
	bool smooth_late() const override { return inner_->smooth_late(); }
	/* The samples of this wrapper's line for one of the inner
	   receiver's. */
	virtual f64 late_scale() const { return 1; }

protected:
	std::unique_ptr<Receiver> inner_;
};

/* Twice as fast: every other sample of the mode, after the low-pass. */
class Twice final : public SenderWrap {
public:
	/* A wrapper of inner. */
	explicit Twice(std::unique_ptr<Sender> inner);
	/* See Sender. */
	f64 next() override;

private:
	std::vector<f64> taps_;
	Recent<f64> past_;
};

/* The receiver of Twice: each sample becomes two of the mode's. */
class Half final : public ReceiverWrap {
public:
	/* A wrapper of inner. */
	explicit Half(std::unique_ptr<Receiver> inner);
	/* See Receiver. */
	void feed(f64 x) override;
	/* See ReceiverWrap: two samples of the mode a sample. */
	f64 late_scale() const override { return 0.5; }

private:
	std::vector<f64> taps_, phased_[2];
	Recent<f64> past_;
};

/* times times slower: each sample of the mode becomes times samples of
   the line. */
class Faster final : public SenderWrap {
public:
	/* A wrapper of inner, times (1 or more) samples a sample; its
	   rate is inner's times scale (1/times for a mode that does not
	   know that it is slowed). */
	Faster(std::unique_ptr<Sender> inner, s32 times, f64 scale = 1);
	/* See Sender. */
	f64 next() override;
	/* See Sender. */
	s32 bps() const override
	{
		return static_cast<s32>(inner_->bps() * scale_);
	}

private:
	s32 times_, phase_ = 0;
	f64 scale_;
	std::vector<f64> taps_;
	/* the taps of each phase (a polyphase filter) */
	std::vector<std::vector<f64>> phased_;
	Recent<f64> past_;
};

/* The receiver of Faster: times samples of the line become one of the
   mode's. */
class Slower final : public ReceiverWrap {
public:
	/* A wrapper of inner, times (1 or more) samples a sample; its
	   rate is inner's times scale (see Faster). */
	Slower(std::unique_ptr<Receiver> inner, s32 times, f64 scale = 1);
	/* See Receiver. */
	void feed(f64 x) override;
	/* See ReceiverWrap: times samples a sample of the mode. */
	f64 late_scale() const override { return times_; }
	/* See Receiver. */
	s32 bps() const override
	{
		return static_cast<s32>(inner_->bps() * scale_);
	}

private:
	s32 times_, count_ = 0;
	f64 scale_;
	std::vector<f64> taps_;
	Recent<f64> past_;
};

/* The last samples of a line, oldest first, in one block of memory, so
   that a filter reads them as one array. */
class Window {
public:
	/* n samples of v. */
	void assign(size_t n, f64 v)
	{
		buf_.assign(n, v);
		head_ = 0;
	}
	/* One sample more, the newest. */
	void push_back(f64 x) { buf_.push_back(x); }
	/* Let go of the n oldest samples. */
	void drop(size_t n);
	/* The samples held. */
	size_t size() const { return buf_.size() - head_; }
	/* The oldest sample held; the others follow it. */
	const f64 *data() const { return buf_.data() + head_; }

private:
	std::vector<f64> buf_;
	size_t head_ = 0;
};

/* The sum of x[j] (a[j] + part (b[j] - a[j])) for j below n: a filter
   between two phases of a table. */
f64 lerp_dot(const f64 *x, const f64 *a, const f64 *b, s32 n,
		f64 part);

/* From one rate to another, at any ratio: a windowed sinc. */
class Resampler {
public:
	/* From from samples a second to to. */
	Resampler(f64 from, f64 to);
	/* One sample in: the samples that it completes, at the end of
	   *out. */
	void feed(f64 x, std::vector<f64> *out);
	/* True if one more sample in is necessary for the next out. */
	bool wants() const;

private:
	/* the taps of each phase (sinc_table() in varc_pace.cpp) */
	std::shared_ptr<const std::vector<f64>> table_;
	s32 half_ = 0;
	Window past_;
	f64 step_ = 1, at_ = 0;
};

/* A mode at own samples a second on a line of line samples a
   second (a fit). */
class Fitted final : public SenderWrap {
public:
	/* A wrapper of inner. */
	Fitted(std::unique_ptr<Sender> inner, f64 own, f64 line);
	/* See Sender. */
	f64 next() override;

private:
	Resampler r_;
	std::deque<f64> ready_;
	std::vector<f64> out_;
};

/* The receiver of Fitted. */
class Unfitted final : public ReceiverWrap {
public:
	/* A wrapper of inner. */
	Unfitted(std::unique_ptr<Receiver> inner, f64 own, f64 line);
	/* See Receiver. */
	void feed(f64 x) override;
	/* See ReceiverWrap: line / own samples a sample of the mode. */
	f64 late_scale() const override { return line_ / own_; }

private:
	f64 own_, line_;
	Resampler r_;
	std::vector<f64> out_;
};

/* A receiver on the far end's clock: the line read through a windowed
   sinc at a rate that a loop on the inner receiver's late() steers.
   Two sound cards are some 50 parts in a million apart. */
class Clocked final : public ReceiverWrap {
public:
	/* A wrapper of inner. */
	explicit Clocked(std::unique_ptr<Receiver> inner);
	/* See Receiver. */
	void feed(f64 x) override;
	/* See Receiver: the loop uses each measure; none is passed on. */
	bool late(f64 *samples) override
	{
		(void)samples;
		return false;
	}
	/* The far clock against this end's, less 1 (+50e-6: the far end
	   sends 50 parts in a million more samples a second). */
	f64 offset() const { return rate_; }

private:
	/* the taps of each phase (sinc_table() in varc_pace.cpp) */
	std::shared_ptr<const std::vector<f64>> table_;
	Window past_;
	/* left_: the error of the last measure that the loop left */
	f64 at_ = 0, rate_ = 0, slew_ = 0, left_ = 0;
	u64 since_ = 0, fed_ = 0;
	s32 measures_ = 0;
	bool found_ = false;
};

} // namespace varc
} // namespace dsp

#endif /* DSP_VARC_PACE_H */
