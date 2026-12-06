/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_hello.cpp - the V.ARC handshake: the DBPSK transmitter and
 *                     receiver, and the CL, MS and ACK transaction
 *                     (varc_hello.h)
 *
 */

#include "varc_hello.h"

#include <algorithm>
#include <cmath>

namespace dsp {
namespace varc {

/* the level at the centre of a symbol (4.1) */
static const float LEVEL = 0.25f;
/* the roll-off, and the symbols of the pulse each side of its centre */
static const double ROLLOFF = 0.5;
static const s16 HALF = 5;
/* the probe tones (4.2), as fractions of the sample rate */
static const float PROBE[7] = { 0.225f, 0.375f, 0.0125f, 0.025f, 0.45f,
				0.475f, 0.4875f };
static const float PROBE_LEVEL = 0.04f;
/* the answerer's patience for the ACK, s (4.6) */
static const float PATIENCE = 4;
/* the far carrier heard this long with no probe under it: the far end
   sends none, s; the most that an end waits for the probe, s (4.2) */
static const float BARE = 0.8f, UNPROBED = 6;
/* an edge tone this far down from the middle still passes (6 dB, as
   powers) */
static const double PASSES = 0.25;
/* a frequency with no tone, a fraction of the rate; how far the middle
   tones stand above the line there (20 dB, as powers) */
static const double QUIET = 0.4, ABOVE = 100;

/* The root raised cosine pulse x symbols from its centre, tapered with a
   raised cosine over its last 2 symbols each side (4.1). */
static double pulse(double x)
{
	const double a = ROLLOFF, pi = M_PI;
	double t = std::fabs(x);
	if (t >= HALF)
		return 0;
	double r;
	if (t < 1e-9)
		r = 1 - a + 4 * a / pi;
	else if (std::fabs(t - 1 / (4 * a)) < 1e-9)
		r = a / std::sqrt(2.0) * ((1 + 2 / pi) * std::sin(pi / (4 * a)) +
					   (1 - 2 / pi) * std::cos(pi / (4 * a)));
	else
		r = (std::sin(pi * t * (1 - a)) +
		     4 * a * t * std::cos(pi * t * (1 + a))) /
			(pi * t * (1 - (4 * a * t) * (4 * a * t)));
	double taper = t <= HALF - 2 ? 1 :
		0.5 + 0.5 * std::cos(pi * (t - (HALF - 2)) / 2);
	return r * taper;
}

/* See varc_hello.h. */
void HelloVoice::init(float fs, float fc)
{
	*this = HelloVoice();
	step_ = static_cast<float>(2 * M_PI * fc / fs);
	pace_ = HELLO_BAUD / fs;
}

/* See varc_hello.h. */
void HelloVoice::bits(const std::vector<u8> &b)
{
	bits_.insert(bits_.end(), b.begin(), b.end());
}

/* See varc_hello.h. */
void HelloVoice::flags(s16 n)
{
	for (s16 i = 0; i < n; i++)
		for (s16 k = 0; k < 8; k++)
			bits_.push_back(k != 0 && k != 7);
}

/* See varc_hello.h. */
void HelloVoice::frame(const std::vector<u8> &octets)
{
	std::vector<u8> o = octets;
	u16 fcs = crc16(o.data(), o.size());
	o.push_back(static_cast<u8>(fcs));
	o.push_back(static_cast<u8>(fcs >> 8));
	s16 ones = 0;
	for (u8 c : o) {
		for (s16 k = 0; k < 8; k++) {
			u8 b = (c >> k) & 1;
			bits_.push_back(b);
			ones = b ? ones + 1 : 0;
			if (ones == 5) {
				bits_.push_back(0);
				ones = 0;
			}
		}
	}
	flags(1);
}

/* See varc_hello.h. */
float HelloVoice::sample()
{
	if (silent())
		return 0;
	into_ += pace_;
	if (into_ >= 1) {
		into_ -= 1;
		float s = 0;
		if (!bits_.empty()) {
			if (!bits_.front())
				sign_ = -sign_;
			bits_.pop_front();
			s = sign_;
		}
		if (past_[SPAN - 1] != 0)
			live_--;
		for (s16 k = SPAN - 1; k > 0; k--)
			past_[k] = past_[k - 1];
		past_[0] = s;
		if (s != 0)
			live_++;
	}
	double v = 0;
	for (s16 k = 0; k < SPAN; k++)
		if (past_[k] != 0)
			v += past_[k] * pulse(into_ + k - HALF);
	turn_ += step_;
	if (turn_ > 2 * M_PI)
		turn_ -= static_cast<float>(2 * M_PI);
	return LEVEL * static_cast<float>(v) * std::sin(turn_);
}

/* See varc_hello.h. */
void HelloEar::init(float fs, float fc)
{
	*this = HelloEar();
	/* above 8000 samples/s: the mean of each `down_` samples turned
	   down, at 8000 samples/s; the band of the carrier is 300 Hz each
	   side, and the sum has a null at each multiple of 8000 Hz */
	s32 k = static_cast<s32>(std::lround(fs / 8000));
	if (k > 1 && std::fabs(fs - 8000.0f * k) < 0.5f) {
		down_ = k;
	}
	fs_ = fs;
	sps_ = fs / down_ / HELLO_BAUD;
	dc_ = static_cast<float>(std::cos(2 * M_PI * fc / fs));
	ds_ = static_cast<float>(std::sin(2 * M_PI * fc / fs));
	/* the pulse over 3 symbols each side, as the matched filter */
	s32 l = static_cast<s32>(std::ceil(3 * sps_));
	for (s32 i = -l; i <= l; i++)
		h_.push_back(static_cast<float>(pulse(i / sps_)));
	zr_.assign(h_.size(), 0);
	zi_.assign(h_.size(), 0);
	size_t ny = static_cast<size_t>(sps_) + 4;
	yr_.assign(ny, 0);
	yi_.assign(ny, 0);
	for (s16 p = 0; p < PHASES; p++)
		next_[p] = p * sps_ / PHASES + h_.size();
}

/* See varc_hello.h. */
bool HelloEar::Hdlc::bit(u8 b, std::vector<u8> *f, u32 *nflags)
{
	if (b) {
		if (++ones >= 7) {
			synced = false;
			bits.clear();
			return false;
		}
		bits.push_back(1);
		return false;
	}
	if (ones == 5) {
		/* a stuffed bit */
		ones = 0;
		return false;
	}
	if (ones == 6) {
		ones = 0;
		bool got = false;
		(*nflags)++;
		if (synced && bits.size() >= 7) {
			bits.resize(bits.size() - 7);
			if (bits.size() >= 24 && bits.size() % 8 == 0) {
				std::vector<u8> o(bits.size() / 8, 0);
				for (size_t i = 0; i < bits.size(); i++)
					o[i / 8] |= static_cast<u8>(bits[i]
								    << (i % 8));
				size_t n = o.size() - 2;
				u16 fcs = crc16(o.data(), n);
				if (o[n] == static_cast<u8>(fcs) &&
				    o[n + 1] == static_cast<u8>(fcs >> 8)) {
					o.resize(n);
					*f = std::move(o);
					got = true;
				}
			}
		}
		bits.clear();
		synced = true;
		return got;
	}
	ones = 0;
	bits.push_back(0);
	if (bits.size() > 8 * 64) {
		bits.clear();
		synced = false;
	}
	return false;
}

/* See varc_hello.h. */
bool HelloEar::sample(float x, std::vector<u8> *f)
{
	/* turned down by the carrier */
	float c = cs_, s = sn_;
	cs_ = c * dc_ - s * ds_;
	sn_ = s * dc_ + c * ds_;
	if ((n_ & 1023) == 0) {
		float g = 1 / std::sqrt(cs_ * cs_ + sn_ * sn_);
		cs_ *= g;
		sn_ *= g;
	}
	const size_t nh = h_.size();
	if (down_ > 1) {
		sum_r_ += x * c;
		sum_i_ -= x * s;
		if (++summed_ < down_)
			return false;
		zr_[at_] = sum_r_ / down_;
		zi_[at_] = sum_i_ / down_;
		sum_r_ = sum_i_ = 0;
		summed_ = 0;
	} else {
		zr_[at_] = x * c;
		zi_[at_] = -x * s;
	}
	at_ = (at_ + 1) % nh;
	/* the pulse's filter */
	float yr = 0, yi = 0;
	for (size_t i = 0, k = at_; i < nh; i++, k = k + 1 == nh ? 0 : k + 1) {
		yr += h_[i] * zr_[k];
		yi += h_[i] * zi_[k];
	}
	const size_t ny = yr_.size();
	yr_[yat_] = yr;
	yi_[yat_] = yi;
	/* the filtered value one symbol before, between two samples */
	double back = sps_;
	size_t b0 = static_cast<size_t>(back);
	float fr = static_cast<float>(back - b0);
	auto past = [&](size_t d, float *r, float *i) {
		size_t k = (yat_ + ny - d) % ny;
		*r = yr_[k];
		*i = yi_[k];
	};
	float ar, ai, br, bi;
	past(b0, &ar, &ai);
	past(b0 + 1, &br, &bi);
	float pr = ar + (br - ar) * fr, pi = ai + (bi - ai) * fr;
	float d = yr * pr + yi * pi;
	yat_ = (yat_ + 1) % ny;
	bool got = false;
	for (s16 p = 0; p < PHASES; p++) {
		if (static_cast<double>(n_) < next_[p])
			continue;
		next_[p] += sps_;
		std::vector<u8> o;
		if (hdlc_[p].bit(d > 0, &o, &flags)) {
			/* the same frame from another phase: once */
			if (o == last_ && n_ - last_at_ < sps_ * 3)
				continue;
			last_ = o;
			last_at_ = n_;
			*f = std::move(o);
			got = true;
		}
	}
	n_++;
	return got;
}

/* See varc_hello.h. */
void Hello::init(bool caller, float fs, const Caps &own)
{
	*this = Hello();
	caller_ = caller;
	fs_ = fs;
	own_ = own;
	voice_.init(fs, caller ? CALLER_HZ : ANSWERER_HZ);
	ear_.init(fs, caller ? ANSWERER_HZ : CALLER_HZ);
	/* 16 bits 0 for the far symbol clock, then flags (4.6) */
	voice_.bits(std::vector<u8>(16, 0));
	voice_.flags(1);
	stage_ = FLAGS;
	probe_on_ = fs <= 16000;
	/* the fit is only for V.ARC/QAM on a narrow line */
	measuring_ = probe_on_ && own.mod == MOD_QAM;
	ready_ = !measuring_;
	own_.fit = 0;
	carrier_at_ = 0;
	probe_ear_.init(fs);
}

/* See varc_hello.h. */
void ProbeEar::init(float fs)
{
	block_ = std::max<s32>(1, static_cast<s32>(std::lround(fs / 10)));
	in_ = 0;
	blocks_ = 0;
	for (s16 k = 0; k < 8; k++) {
		step_[k] = 2 * M_PI * (k < 7 ? PROBE[k] : QUIET);
		at_[k] = re_[k] = im_[k] = 0;
	}
	for (auto &b : last_)
		for (double &p : b)
			p = 0;
	fit_ = -1;
}

/* See varc_hello.h. */
void ProbeEar::sample(float x)
{
	for (s16 k = 0; k < 8; k++) {
		re_[k] += x * std::cos(at_[k]);
		im_[k] -= x * std::sin(at_[k]);
		at_[k] += step_[k];
		if (at_[k] > 2 * M_PI)
			at_[k] -= 2 * M_PI;
	}
	if (++in_ == block_)
		block();
}

/* a tenth of a second: its powers, then the fit by the last three */
void ProbeEar::block()
{
	for (s16 r = 0; r < 2; r++)
		for (s16 k = 0; k < 8; k++)
			last_[r][k] = last_[r + 1][k];
	for (s16 k = 0; k < 8; k++) {
		last_[2][k] = re_[k] * re_[k] + im_[k] * im_[k];
		re_[k] = im_[k] = 0;
	}
	in_ = 0;
	blocks_++;
	if (fit_ >= 0 || blocks_ < 3)
		return;
	/* the middle of the band in each of the three, there and steady:
	   the far probe whole */
	double least = 1e300, most = 0;
	for (auto &b : last_) {
		double m = (b[0] + b[1]) / 2;
		least = std::min(least, m);
		most = std::max(most, m);
	}
	/* 90 dB under a tone of the probe's level, as these powers */
	double tone = 0.5 * PROBE_LEVEL * block_;
	double floor = 1e-9 * tone * tone;
	if (least < floor || most > 2 * least)
		return;
	auto mean = [this](s16 k) {
		return (last_[0][k] + last_[1][k] + last_[2][k]) / 3;
	};
	/* the two in the middle arrive alike, and well above the line's
	   noise, or it is not a probe */
	if (mean(0) > 8 * mean(1) || mean(1) > 8 * mean(0) ||
	    mean(0) + mean(1) < 2 * ABOVE * mean(7))
		return;
	double ref = (mean(0) + mean(1)) / 2;
	auto passes = [&](s16 k) { return mean(k) >= PASSES * ref; };
	fit_ = passes(2) && passes(6) ? 1 : passes(3) && passes(5) ? 2 :
		passes(3) && passes(4) ? 3 : 0;
}

/* See varc_hello.h. */
double ProbeEar::level_db(s16 k) const
{
	double m = 0, ref = 0;
	for (auto &b : last_) {
		m += b[k];
		ref += (b[0] + b[1]) / 2;
	}
	return 10 * std::log10(std::max(m, 1e-30) / std::max(ref, 1e-30));
}

/* a message that arrived */
void Hello::received(const std::vector<u8> &m)
{
	if (m.empty() || (m[0] >> 4) != 1)
		return;
	u8 type = m[0] & 15;
	if (!caller_ && type == M_CL && m.size() == 1 + CAPS_OCTETS &&
	    (stage_ == FLAGS || stage_ == MS)) {
		Caps c;
		if (!Caps::decode(&m[1], &c))
			return;
		far_ = c;
		have_far_ = true;
		sel_ = agree(own_, far_);
		since_ = 0;
		/* the MS once this end's fit is known */
		if (stage_ == FLAGS && ready_)
			stage_ = MS;
		return;
	}
	if (!caller_ && (type == M_ACK || type == M_NAK) && m.size() == 1 &&
	    stage_ == MS) {
		refused_ = type == M_NAK;
		voice_.clear();
		stage_ = CLOSING;
		why_ = refused_ ? "NAK received" : "ACK received";
		return;
	}
	if (caller_ && type == M_MS && m.size() == 2 + CAPS_OCTETS &&
	    stage_ == CL) {
		Caps c;
		if (!Caps::decode(&m[1], &c))
			return;
		far_ = c;
		have_far_ = true;
		sel_ = agree(own_, far_);
		refused_ = m[1 + CAPS_OCTETS] != sel_;
		voice_.clear();
		stage_ = REPLY;
		why_ = refused_ ? "MS received, NAK sent" :
			"MS received, ACK sent";
	}
}

/* See varc_hello.h. */
float Hello::sample(float x)
{
	if (state_ != RUNNING)
		return 0;
	std::vector<u8> m;
	bool got = ear_.sample(x, &m);
	since_++;
	n_++;
	if (!ready_) {
		/* the far probe measured; or the far carrier heard a while
		   with nothing under it (a far end that sends none); or
		   nothing in a long time: fit 0 */
		probe_ear_.sample(x);
		if (!carrier_at_ && (got || ear_.flags >= 3))
			carrier_at_ = n_;
		bool bare = carrier_at_ &&
			n_ - carrier_at_ > static_cast<u64>(BARE * fs_);
		if (probe_ear_.fit() >= 0 || bare ||
		    n_ > static_cast<u64>(UNPROBED * fs_)) {
			own_.fit = static_cast<u8>(std::max<s16>(0,
				probe_ear_.fit()));
			ready_ = true;
			if (have_far_)
				sel_ = agree(own_, far_);
		}
	}
	if (got) {
		since_ = 0;
		received(m);
	}
	if (stage_ == MS && since_ > static_cast<u64>(PATIENCE * fs_)) {
		why_ = "no ACK in 4 s: the mode starts";
		voice_.clear();
		stage_ = CLOSING;
	}
	if (voice_.waiting() == 0) {
		switch (stage_) {
		case FLAGS:
			if (caller_ && ready_)
				stage_ = CL;
			else if (!caller_ && ready_ && have_far_)
				stage_ = MS;
			else
				voice_.flags(1);
			break;
		case MS:
			voice_.frame(message(M_MS, &own_, sel_));
			voice_.flags(1);
			break;
		case REPLY:
			voice_.flags(1);
			for (s16 i = 0; i < 3; i++)
				voice_.frame(message(refused_ ? M_NAK : M_ACK));
			stage_ = CLOSING;
			break;
		default:
			break;
		}
		if (stage_ == CL && voice_.waiting() == 0) {
			voice_.frame(message(M_CL, &own_));
			voice_.flags(1);
		}
	}
	float y = voice_.sample();
	if (stage_ == CLOSING && voice_.silent()) {
		if (refused_ || sel_ == NO_MODE || !have_far_) {
			state_ = FAILED;
			if (!have_far_)
				why_ = "no capabilities from the far end";
			else if (sel_ == NO_MODE)
				why_ = "no agreement";
			else
				why_ = "the far end did not agree";
		} else {
			state_ = DONE;
		}
		return 0;
	}
	if (probe_on_)
		for (s16 i = 0; i < 7; i++) {
			probe_[i] += static_cast<float>(2 * M_PI) * PROBE[i];
			if (probe_[i] > 2 * M_PI)
				probe_[i] -= static_cast<float>(2 * M_PI);
			y += PROBE_LEVEL * std::sin(probe_[i]);
		}
	return y;
}

/* See varc_hello.h. */
void Watch::init(bool caller, float fs)
{
	ear_.init(fs, caller ? ANSWERER_HZ : CALLER_HZ);
	voice_.init(fs, caller ? CALLER_HZ : ANSWERER_HZ);
}

/* See varc_hello.h. */
Watch::Said Watch::hear(float x, u8 *speed)
{
	std::vector<u8> f;
	if (!ear_.sample(x, &f) || f.empty() || f[0] >> 4 != 1)
		return NOTHING;
	if ((f[0] & 15) == M_SLOWED && f.size() == 2) {
		*speed = f[1];
		return SLOWED;
	}
	if ((f[0] & 15) == M_AGAIN && f.size() == 1)
		return AGAIN;
	return NOTHING;
}

/* m three times, after 16 zeros and two flags for the far end's
   clock */
void Watch::three(const std::vector<u8> &m)
{
	voice_.clear();
	voice_.bits(std::vector<u8>(16, 0));
	voice_.flags(2);
	for (s32 i = 0; i < 3; i++) {
		voice_.flags(1);
		voice_.frame(m);
		voice_.flags(1);
	}
}

/* See varc_hello.h. */
void Watch::tell(u8 speed)
{
	three({ static_cast<u8>(0x10 | M_SLOWED), speed });
}

/* See varc_hello.h. */
void Watch::tell_again()
{
	three({ static_cast<u8>(0x10 | M_AGAIN) });
}

namespace {
/* a turn alone on the line, s */
const double ALONE_S = 2.0;
/* the quiet that ends the handshake, s: the caller, the answerer; the
   least time before the caller's turn (the far end's probe of the
   line starts after the handshake); the most time */
const double QUIET_CALLER_S = 0.15, QUIET_ANSWERER_S = 0.05;
const double QUIET_LEAST_S = 0.5, QUIET_MOST_S = 4.0;
/* the far end's turn: the most time to wait for it, s */
const double THEIRS_MOST_S = 4.0;
} // namespace

/* See varc_hello.h. */
void Turns::init(bool caller, double fs, double spoke)
{
	caller_ = caller;
	fs_ = fs;
	spoke_ = spoke;
	loud_ = spoke;
	floor_ = level_ = 0;
	heard_ = false;
	to(QUIET);
}

/* the step s from now, with its counts at 0 */
void Turns::to(Step s)
{
	step_ = s;
	waited_ = still_ = 0;
	armed_ = false;
	left_ = s == MINE ? ALONE_S * fs_ : 0;
}

/* See varc_hello.h. */
Turns::Step Turns::hear(double x)
{
	/* the power over about 2 ms */
	loud_ += (x * x - loud_) / (0.002 * fs_);
	/* quiet: a hundredth of the handshake; a signal: ten times the
	   line with no one on it */
	double quiet = std::max(0.01 * spoke_, 1e-9);
	double signal = std::max(10 * floor_, 1e-8);
	switch (step_) {
	case QUIET: {
		still_ = loud_ < quiet ? still_ + 1 : 0;
		waited_++;
		double enough = (caller_ ? QUIET_CALLER_S : QUIET_ANSWERER_S) *
			fs_;
		bool least = !caller_ || waited_ > QUIET_LEAST_S * fs_;
		if ((least && still_ > enough) || waited_ > QUIET_MOST_S * fs_) {
			floor_ = std::min(loud_, quiet);
			if (caller_) {
				to(MINE);
			} else {
				to(THEIRS);
				armed_ = true;
			}
		}
		break;
	}
	case MINE:
		if (--left_ > 0)
			break;
		if (caller_)
			to(THEIRS);
		else
			to(BOTH);
		break;
	case THEIRS:
		if (!armed_) {
			/* the end of this end's own turn on the line: 10 ms
			   of quiet, or 0.5 s */
			still_ = loud_ < signal ? still_ + 1 : 0;
			if (still_ > 0.01 * fs_ || ++waited_ > 0.5 * fs_) {
				armed_ = true;
				waited_ = still_ = 0;
			}
		} else if (!heard_) {
			if (loud_ > signal) {
				heard_ = true;
				level_ = loud_;
				waited_ = 0;
				left_ = ALONE_S * fs_;
			} else if (++waited_ > THEIRS_MOST_S * fs_) {
				/* no turn heard: the answerer takes its own */
				to(caller_ ? BOTH : MINE);
			}
		} else if (caller_) {
			/* the caller counts the answerer's turn from its
			   start: the answerer goes on after it */
			if (--left_ <= 0)
				to(BOTH);
		} else {
			/* the answerer waits for the caller to stop: a
			   hundredth of its loudest, for 0.1 s */
			level_ = std::max(level_, loud_);
			still_ = loud_ < std::max(0.01 * level_, signal) ?
				still_ + 1 : 0;
			if (still_ > 0.1 * fs_ ||
			    ++waited_ > (ALONE_S + 2) * fs_)
				to(MINE);
		}
		break;
	case BOTH:
		break;
	}
	return step_;
}

} // namespace varc
} // namespace dsp
