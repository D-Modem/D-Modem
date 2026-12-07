/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    vwb_line.cpp - the simulated bare pair of vwb_line.h
 *
 */

#include <algorithm>
#include <cmath>
#include <complex>

#include "vwb_line.h"

namespace {

const s32 TAPS = 256;
const f64 TX_LEVEL = 5000;  /* the modem's full-band RMS (vwb.cpp) */

/* a ring of samples by their index, as dsp::VwbHistory */
dsp::VwbHistory ring()
{
	dsp::VwbHistory h;
	h.init(1 << 15);
	return h;
}

} // namespace

/* the cable's (and transformers') impulse response from its frequency
   response, the noise's level, the interferers' phases */
VwbLine::VwbLine(const VwbLineConfig &c)
	: cfg_(c), lat_(512 * c.fs / 96000 + 64), ratio_(1 + c.ppm * 1e-6),
	  rng_(c.seed), gauss_(0, 1)
{
	const s32 m = 8192;
	dsp::VwbFft fft;
	fft.init(m);
	std::vector<std::complex<f32>> hf(m);
	f64 cc = c.k_db * c.km * std::log(10.0) / 20;
	f64 delay = c.km * 5e-6;
	for (s32 i = 0; i <= m / 2; i++) {
		f64 f = static_cast<f64>(i) * c.fs / m;
		std::complex<f64> j(0, 1);
		std::complex<f64> h = std::exp(-cc * std::sqrt(f) *
						  std::complex<f64>(1, 1));
		std::complex<f64> hp = f > 0 ? j * f / (j * f + c.hpf_hz) :
			std::complex<f64>(0, 0);
		h *= hp * hp * std::exp(-j * (2 * M_PI * f * delay));
		hf[static_cast<size_t>(i)] = std::complex<f32>(h);
		if (i && i < m / 2)
			hf[static_cast<size_t>(m - i)] = std::conj(
				std::complex<f32>(h));
	}
	fft.inverse(hf.data());
	h_.resize(TAPS);
	for (s32 i = 0; i < TAPS; i++) {
		f64 w = i < TAPS - 64 ? 1 :
			0.5 + 0.5 * std::cos(M_PI * (i - (TAPS - 64)) / 64.0);
		h_[static_cast<size_t>(i)] =
			static_cast<f32>(hf[static_cast<size_t>(i)].real() / m * w);
	}
	s32 n = 512 * c.fs / 96000;
	s32 tones = std::min<s32>(193, n * 2 / 5 + 1) - 21;
	f64 scale2 = TX_LEVEL * TX_LEVEL / (2.0 * tones);
	sigma_ = static_cast<f32>(std::sqrt(scale2 * n *
					      std::pow(10, -c.snr_db / 10)));
	std::uniform_real_distribution<f64> ph(0, 2 * M_PI);
	for (const auto &t : c.tones) {
		tone_amp_.push_back(std::sqrt(2 * TX_LEVEL * TX_LEVEL *
					      std::pow(10, t.db / 10)));
		tone_ph_.push_back(ph(rng_));
	}
	c_hist_ = ring();
	a_hist_ = ring();
	a_line_ = ring();
	ca_ = ring();
	ac_ = ring();
}

/* see vwb_line.h */
f64 VwbLine::loss_db(f64 f) const
{
	return cfg_.k_db * cfg_.km * std::sqrt(f);
}

/* a sample of the white noise */
f32 VwbLine::noise()
{
	return sigma_ * gauss_(rng_);
}

/* the interferers at line time t (s) */
f32 VwbLine::tones(f64 t) const
{
	f64 y = 0;
	for (size_t i = 0; i < tone_amp_.size(); i++)
		y += tone_amp_[i] * std::cos(2 * M_PI * cfg_.tones[i].hz * t +
					     tone_ph_[i]);
	return static_cast<f32>(y);
}

/* whether the pair is cut at line time t (samples) */
bool VwbLine::cut(f64 t) const
{
	f64 s = t / cfg_.fs;
	return cfg_.drop_s > 0 && s >= cfg_.drop_at &&
		s < cfg_.drop_at + cfg_.drop_s;
}

/* the cable's FIR on x at sample at */
f32 VwbLine::fir(const dsp::VwbHistory &x, s64 at) const
{
	f32 y = 0;
	for (s32 i = 0; i < TAPS; i++)
		y += h_[static_cast<size_t>(i)] * x(at - i);
	return y;
}

/* see vwb_line.h */
void VwbLine::inputs(s32 n, std::vector<s16> &c_in, std::vector<s16> &a_in)
{
	const f32 e = static_cast<f32>(std::pow(10, cfg_.echo_db / 20));
	auto clip = [](f32 v) {
		return static_cast<s16>(std::lround(std::min(std::max(v,
			-32767.0f), 32767.0f)));
	};
	c_in.resize(static_cast<size_t>(n));
	for (s32 i = 0; i < n; i++) {
		s64 t = t_ + i;
		f32 far = cut(static_cast<f64>(t)) ? 0 : ac_(t - lat_);
		f32 v = far + e * c_hist_(t - lat_) + noise() +
			tones(static_cast<f64>(t) / cfg_.fs);
		c_in[static_cast<size_t>(i)] = clip(v);
	}
	s64 a_end = static_cast<s64>(std::floor((t_ + n) * ratio_));
	a_in.resize(static_cast<size_t>(a_end - a_t_));
	auto cah = [this](s64 i) { return ca_(i); };
	for (s64 j = a_t_; j < a_end; j++) {
		f64 tl = static_cast<f64>(j) / ratio_;
		f32 far = cut(tl) ? 0 : interp_.at(cah, tl - lat_);
		f32 v = far + e * a_hist_(j - lat_) + noise() +
			tones(tl / cfg_.fs);
		a_in[static_cast<size_t>(j - a_t_)] = clip(v);
	}
	t_ += n;
	a_t_ = a_end;
}

/* see vwb_line.h */
void VwbLine::outputs(const std::vector<s16> &c_out,
		      const std::vector<s16> &a_out)
{
	for (s16 v : c_out) {
		c_hist_.push(v);
		ca_.push(fir(c_hist_, c_hist_.end() - 1));
	}
	for (s16 v : a_out)
		a_hist_.push(v);
	/* the answerer's samples on the line's clock, as far as they go */
	auto ah = [this](s64 i) { return a_hist_(i); };
	for (;;) {
		s64 t = a_line_.end();
		f64 j = static_cast<f64>(t) * ratio_;
		if (std::floor(j) + dsp::VwbInterp::HALF >=
		    static_cast<f64>(a_hist_.end()))
			break;
		a_line_.push(interp_.at(ah, j));
		ac_.push(fir(a_line_, a_line_.end() - 1));
	}
}
