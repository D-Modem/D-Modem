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
std::vector<double> pace_filter(s32 times);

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
	void trim(double db) override { inner_->trim(db); }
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
	void back_off(double db) override { inner_->back_off(db); }
	/* See Receiver. */
	void remeasure(double db) override { inner_->remeasure(db); }
	/* See Receiver. */
	Health health() const override { return inner_->health(); }
	/* See Receiver. */
	s32 bps() const override { return inner_->bps(); }
	/* The receiver that it wraps. */
	const Receiver &inner() const { return *inner_; }

protected:
	std::unique_ptr<Receiver> inner_;
};

/* Twice as fast: every other sample of the mode, after the low-pass. */
class Twice : public SenderWrap {
public:
	/* A wrapper of inner. */
	explicit Twice(std::unique_ptr<Sender> inner);
	/* See Sender. */
	double next() override;

private:
	std::vector<double> taps_;
	Recent<double> past_;
};

/* The receiver of Twice: each sample becomes two of the mode's. */
class Half : public ReceiverWrap {
public:
	/* A wrapper of inner. */
	explicit Half(std::unique_ptr<Receiver> inner);
	/* See Receiver. */
	void feed(double x) override;

private:
	std::vector<double> taps_, phased_[2];
	Recent<double> past_;
};

/* times times slower: each sample of the mode becomes times samples of
   the line. */
class Faster : public SenderWrap {
public:
	/* A wrapper of inner, times (1 or more) samples a sample; its
	   rate is inner's times scale (1/times for a mode that does not
	   know that it is slowed). */
	Faster(std::unique_ptr<Sender> inner, s32 times, double scale = 1);
	/* See Sender. */
	double next() override;
	/* See Sender. */
	s32 bps() const override
	{
		return static_cast<s32>(inner_->bps() * scale_);
	}

private:
	s32 times_, phase_ = 0;
	double scale_;
	std::vector<double> taps_;
	std::deque<double> past_;
};

/* The receiver of Faster: times samples of the line become one of the
   mode's. */
class Slower : public ReceiverWrap {
public:
	/* A wrapper of inner, times (1 or more) samples a sample; its
	   rate is inner's times scale (see Faster). */
	Slower(std::unique_ptr<Receiver> inner, s32 times, double scale = 1);
	/* See Receiver. */
	void feed(double x) override;
	/* See Receiver. */
	s32 bps() const override
	{
		return static_cast<s32>(inner_->bps() * scale_);
	}

private:
	s32 times_, count_ = 0;
	double scale_;
	std::vector<double> taps_;
	std::deque<double> past_;
};

/* From one rate to another, at any ratio: a windowed sinc. */
class Resampler {
public:
	/* From from samples a second to to. */
	Resampler(double from, double to);
	/* One sample in: the samples that it completes, at the end of
	   *out. */
	void feed(double x, std::vector<double> *out);
	/* True if one more sample in is necessary for the next out. */
	bool wants() const;

private:
	std::vector<double> table_;
	s32 half_ = 0;
	std::deque<double> past_;
	double step_ = 1, at_ = 0;
};

/* A mode at own samples a second on a line of line samples a
   second (a fit). */
class Fitted : public SenderWrap {
public:
	/* A wrapper of inner. */
	Fitted(std::unique_ptr<Sender> inner, double own, double line);
	/* See Sender. */
	double next() override;

private:
	Resampler r_;
	std::deque<double> ready_;
	std::vector<double> out_;
};

/* The receiver of Fitted. */
class Unfitted : public ReceiverWrap {
public:
	/* A wrapper of inner. */
	Unfitted(std::unique_ptr<Receiver> inner, double own, double line);
	/* See Receiver. */
	void feed(double x) override;

private:
	Resampler r_;
	std::vector<double> out_;
};

} // namespace varc
} // namespace dsp

#endif /* DSP_VARC_PACE_H */
