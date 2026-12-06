/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dp_varc.cpp - the V.ARC pump (DP_VARC): what V.8's pump hands the
 *                  call to when CM and JM both carry the V.ARC block
 *                  (docs/varc-spec-details.md).  It keeps the line quiet
 *                  to 0.4 s after V.8, does the handshake, then
 *                  V.ARC/G.711: the codewords of the call are the data.
 *                  The stream goes to and from the core as start-stop
 *                  characters (8N1), as the relay pump's does: V.ARC's
 *                  link layer corrects the errors itself.
 *
 *    The pump runs only on a G.711 line at 8000 Hz.  Its id tells the
 *    modulation that the modem is set to: DP_VARC multicarrier, DP_VARCQ
 *    QAM, DP_VARCP PCM.  When the handshake selects V.ARC/DMT, or the
 *    path changes the codewords of V.ARC/G.711 (no sync word in 4 s, or
 *    the channel not loaded in 10 s), the call goes on as V.ARC/DMT at
 *    8000 Hz (7.5, 9).  When it selects PCM locked to the codec, the
 *    call is V.ARC/PCM locked (10); if the path does not carry the
 *    codewords, the call goes on as V.ARC/PCM, the waveform.  When it
 *    selects QAM, or PCM not locked, the call is V.ARC/QAM or V.ARC/PCM
 *    as a waveform (11), QAM with the fit that the far end measured.
 *
 */

#include <algorithm>
#include <cinttypes>
#include <memory>
#include <vector>

#include "dm_types.h"
#include "dsp.h"
#include "g711.h"
#include "pump.h"
#include "varc.h"
#include "varc_dmt.h"
#include "varc_hello.h"
#include "varc_locked.h"
#include "varc_pace.h"
#include "varc_sc.h"

namespace dsp {

enum class VarcSt { QUIET, HELLO, RUN };

class VarcPump : public PumpBase<VarcPump, VarcSt> {
public:
	static constexpr const char *name = "VARC";
	/* its name in the log */
	const char *tag() const { return "varc"; }

	/* a character's bits: start, 8 data, stop */
	static constexpr s32 CHAR_BITS = 10;

	/* the codewords no longer go to the pump as they come */
	~VarcPump() override
	{
		if (rt)
			rt->pcm = 0;
	}
	s16 start(struct modem *m, enum DP_ID id, s16 caller_, s32 srate_,
		  s32 max_frag);
	s16 process(void *in, void *out, s32 cnt) override;

private:
	s16 run_block(const s16 *in, s16 *out, s32 cnt);
	void to_dmt();
	void to_locked();
	void to_wave(bool pcm);
	void offer_squeeze();
	s32 dte_char();
	void to_link(const std::vector<u8> &b);

	bool alaw_ = false;
	varc::Caps own_;
	varc::Hello hello_;
	varc::G711Station st_;
	bool direct_ = true;            /* the codewords are the samples:
					   V.ARC/G.711 or V.ARC/PCM locked */
	bool locked_ = false;           /* V.ARC/PCM locked */
	u8 fit_ = 0;                    /* the fit that V.ARC/QAM sends
					   with (4.4) */
	const char *mode_ = "V.ARC/G.711";
	bool up_ = false;               /* CONNECT reported */
	bool moving_ = false;           /* the data moves (a block after
					   CONNECT) */
	s32 tx_bps_ = 0, rx_bps_ = 0;
	u64 logged_resets_ = 0, logged_proposals_ = 0;
	u8 logged_z_ = 0;               /* the compression methods logged,
					   out << 4 | in */
};

/* the pump at 8000 Hz on a G.711 line, after V.8 agreed on V.ARC: 0,
   or -1 */
s16 VarcPump::start(struct modem *m, enum DP_ID id, s16 caller_,
		    s32 srate_, s32)
{
	if (srate_ != 8000) {
		DSP_DBG("varc: sample rate %" PRId32 " not supported\n",
			srate_);
		return -1;
	}
	pump_setup(m, srate_, caller_);
	alaw_ = rt && rt->law ? rt->law == 2 : env_is("DSP_G711", "alaw");
	own_.line = alaw_ ? varc::L_ALAW : varc::L_ULAW;
	/* DSP_VARC_LINE=wave: tell the far end that the line carries a
	   waveform (a test of the waveform modes on a G.711 call) */
	if (env_is("DSP_VARC_LINE", "wave"))
		own_.line = varc::L_WAVE;
	own_.mod = id == DP_VARCQ ? varc::MOD_QAM : id == DP_VARCP ?
		varc::MOD_PCM : varc::MOD_DMT;
	own_.channels = 1;
	own_.rx_rate = own_.tx_rate = 8000;
	set_state(VarcSt::QUIET);
	stat_dp(id);
	DSP_DBG("varc: start, %s, %s, set to %s\n",
		caller_ ? "caller" : "answerer", alaw_ ? "A-law" : "mu-law",
		own_.mod == varc::MOD_QAM ? "QAM" :
		own_.mod == varc::MOD_PCM ? "PCM" : "multicarrier");
	return 0;
}

/* the compression that the core allows (MDMPRM_VARCZ; LZ alone
   without it) offered to the far end */
void VarcPump::offer_squeeze()
{
	intptr_t v = modem_get_param(modem, MDMPRM_VARCZ);
	const struct dp_varcz *z = v == -1 || v == 0 ? nullptr :
		reinterpret_cast<const struct dp_varcz *>(v);
	u8 can = z ? static_cast<u8>(z->methods) : varc::Z_LZ;
	st_.arq.squeeze.offer(can, z);
	DSP_DBG("varc: compression offered:%s%s%s%s\n",
		can & varc::Z_LZ ? " LZ" : "", can & varc::Z_V44 ? " V.44" : "",
		can & varc::Z_V42BIS ? " V.42bis" : "", can ? "" : " none");
}

/* the DTE's next character off the link's 8N1 bit stream (its idle
   marks one at a time), -1 for none */
s32 VarcPump::dte_char()
{
	u8 b = 1, bits[9];
	s32 c = 0;

	modem_get_bits(modem, 1, &b, 1);
	if (b & 1)
		return -1;
	modem_get_bits(modem, 1, bits, 9);
	for (s16 i = 0; i < 8; i++)
		c |= (bits[i] & 1) << i;
	return c;
}

/* octets to the DTE, each in 8N1 */
void VarcPump::to_link(const std::vector<u8> &b)
{
	for (u8 o : b) {
		u8 bits[CHAR_BITS];
		bits[0] = 0;
		for (s16 i = 0; i < 8; i++)
			bits[1 + i] = (o >> i) & 1;
		bits[9] = 1;
		modem_put_bits(modem, 1, bits, CHAR_BITS);
	}
}

/* cnt samples of V.ARC/G.711: CONNECT once the channel is loaded, then
   the stream each way; DPSTAT_ERROR when the mode cannot start */
s16 VarcPump::run_block(const s16 *in, s16 *out, s32 cnt)
{
	s16 ret = DPSTAT_OK;
	if (moving_) {
		/* the DTE's characters while the link has room: two
		   seconds of the stream at most wait */
		size_t cap = static_cast<size_t>(std::max(tx_bps_, 8000) / 4);
		/* all that the DTE has now in one write: a block of the
		   compression (12.1) */
		std::vector<u8> w;
		while (st_.arq.pending() + w.size() < cap) {
			s32 c = dte_char();
			if (c < 0)
				break;
			w.push_back(static_cast<u8>(c));
		}
		if (!w.empty())
			st_.arq.write(w.data(), w.size());
	}
	for (s32 i = 0; i < cnt; i++) {
		if (direct_) {
			u8 cw = g711::encode(alaw_, in[i]);
			out[i] = g711::decode(alaw_, st_.step(cw));
		} else {
			double y = st_.Station::step(in[i] / 32768.0);
			out[i] = dsp_clip16(static_cast<float>(y * 32767));
		}
	}
	if (moving_) {
		std::vector<u8> got;
		st_.arq.read(&got);
		to_link(got);
	}
	const varc::Squeeze &z = st_.arq.squeeze;
	u8 zs = static_cast<u8>(z.method_out() << 4 | z.method_in());
	if (zs != logged_z_) {
		logged_z_ = zs;
		DSP_DBG("varc: compression %s out, %s in\n",
			varc::squeeze_name(z.method_out()),
			varc::squeeze_name(z.method_in()));
	}
	if (z.broken()) {
		/* nothing after the first wrong octet can be read (12.1) */
		DSP_DBG("varc: the far end's compressed stream is not "
			"readable\n");
		return DPSTAT_ERROR;
	}
	if (st_.resets != logged_resets_) {
		logged_resets_ = st_.resets;
		DSP_DBG("varc: the link starts again from mark 0\n");
		stat_retrain(false);
	}
	if (up_) {
		moving_ = true;
		if (st_.tx_bps() != tx_bps_ || st_.rx_bps() != rx_bps_) {
			if (st_.loaded() && st_.rx_bps() > 0) {
				tx_bps_ = st_.tx_bps();
				rx_bps_ = st_.rx_bps();
				DSP_DBG("varc: rates %" PRId32 "/%" PRId32 "\n",
					tx_bps_, rx_bps_);
				stat_reneg(false);
				set_rates(tx_bps_, rx_bps_);
			}
		}
		return ret;
	}
	if (st_.loaded()) {
		up_ = true;
		tx_bps_ = st_.tx_bps();
		rx_bps_ = st_.rx_bps();
		stat_line(8000, 0, 8000, 0);
		DSP_DBG("varc: %s loaded: transmitting %" PRId32
			", receiving %" PRId32 "\n", mode_, tx_bps_, rx_bps_);
		return connect_at(tx_bps_, rx_bps_);
	}
	u64 t = st_.in_mode();
	if (!direct_ && t / 16000 != (t - static_cast<u64>(cnt)) / 16000) {
		varc::Health h = st_.health();
		DSP_DBG("varc: %s: %s, SNR %.1f dB, %" PRIu64 " blocks, %"
			PRIu64 " lost, %" PRIu64 " of %" PRIu64 " codewords "
			"failed, mark %d, sends mark %d, %.1f dB down\n",
			mode_ + 6, h.steady ? "measured" : h.locked ? "in step" : "hunting",
			h.snr_db, st_.blocks, st_.lost, st_.failed, st_.words,
			st_.rx_mark(), st_.tx_mark(), st_.trim_db());
	}
	if (locked_ && st_.proposals != logged_proposals_) {
		logged_proposals_ = st_.proposals;
		const auto *rx = dynamic_cast<const varc::LockedRx *>(
			&st_.receiver());
		if (rx)
			DSP_DBG("varc: PCM: set asked for: %" PRId32 " bits a "
				"sample\n", rx->asked_bits());
	}
	if (!direct_ && st_.proposals != logged_proposals_) {
		logged_proposals_ = st_.proposals;
		const auto *rx = dynamic_cast<const varc::DmtRx *>(
			&st_.receiver());
		if (rx) {
			varc::Table tb = rx->load();
			char snr[200];
			s32 at = 0;
			for (s32 k = 8; k < 220 && at < 180; k += 16)
				at += snprintf(snr + at, sizeof(snr) - at, " %.0f",
					       rx->snr_db(k));
			DSP_DBG("varc: DMT: table asked for: %" PRId32 " bits a "
				"symbol, %u check octets; SNR (dB) every 16th "
				"carrier:%s\n", varc::table_bits(tb), tb.check,
				snr);
		}
	}
	if (locked_) {
		/* 10.6: no sync word in 4 s, or not loaded in 10 s: the
		   PCM waveform */
		if ((!st_.first_sync() && t >= 4 * 8000) || t >= 10 * 8000) {
			DSP_DBG("varc: %s: on as V.ARC/PCM, the waveform\n",
				st_.first_sync() ?
				"the channel is not loaded in 10 s" :
				"no sync word in 4 s");
			to_wave(true);
		}
	} else if (direct_) {
		/* 7.5: no sync word in 4 s, or not loaded in 10 s */
		if ((!st_.first_sync() && t >= 4 * 8000) || t >= 10 * 8000) {
			DSP_DBG("varc: %s: on as V.ARC/DMT\n",
				st_.first_sync() ?
				"the channel is not loaded in 10 s" :
				"no sync word in 4 s");
			to_dmt();
		}
	} else if (t >= 60 * 8000) {
		DSP_DBG("varc: %s: the channel is not loaded in 60 s\n", mode_);
		return DPSTAT_ERROR;
	}
	return ret;
}

/* V.ARC/DMT at 8000 Hz from now, on the same link */
void VarcPump::to_dmt()
{
	/* the caller's known points are colour 0, the answerer's 8 (9.1) */
	varc::DmtPlan plan = varc::DmtPlan::for_rate(8000);
	varc::DmtPlan sends = plan, hears = plan;
	sends.colour = caller ? 0 : 8;
	hears.colour = caller ? 8 : 0;
	st_.change(std::make_unique<varc::DmtTx>(sends),
		   std::make_unique<varc::DmtRx>(hears), varc::LineKind::WAVE);
	direct_ = false;
	locked_ = false;
	mode_ = "V.ARC/DMT";
	DSP_DBG("varc: V.ARC/DMT\n");
}

/* V.ARC/QAM (pcm false) or V.ARC/PCM as a waveform from now, on the
   same link (11): built for 48000 Hz and run at 8000 Hz, PCM twice as
   fast, QAM with the far end's fit (11.8) */
void VarcPump::to_wave(bool pcm)
{
	const double fs = 8000;
	varc::ScShape sends = pcm ? varc::ScShape::pcm() : varc::ScShape::qam();
	varc::ScShape hears = sends;
	sends.colour = caller ? 0 : 8;
	hears.colour = caller ? 8 : 0;
	sends.pace = hears.pace = (pcm ? 2 : 1) * fs / varc::SC_BUILT;
	std::unique_ptr<varc::Sender> tx;
	std::unique_ptr<varc::Receiver> rx;
	if (pcm) {
		tx = std::make_unique<varc::Twice>(
			std::make_unique<varc::ScTx>(sends));
		rx = std::make_unique<varc::Half>(
			std::make_unique<varc::ScRx>(hears));
	} else if (fit_ >= 1 && fit_ <= 3) {
		const varc::Fit &f = varc::FITS[fit_ - 1];
		double own = 3 * f.baud * fs;
		u8 colour = sends.colour;
		sends = varc::ScShape::fitted(varc::SC_BAUD * f.carrier / f.baud,
					      f.rolloff);
		sends.colour = colour;
		sends.pace = own / varc::SC_BUILT;
		tx = std::make_unique<varc::Fitted>(
			std::make_unique<varc::ScTx>(sends), own, fs);
		rx = std::make_unique<varc::ScRx>(hears);
	} else {
		tx = std::make_unique<varc::ScTx>(sends);
		rx = std::make_unique<varc::ScRx>(hears);
	}
	st_.change(std::move(tx), std::move(rx), varc::LineKind::WAVE);
	direct_ = false;
	locked_ = false;
	mode_ = pcm ? "V.ARC/PCM" : "V.ARC/QAM";
	DSP_DBG("varc: %s at %.0f baud%s\n", mode_, sends.baud(),
		!pcm && fit_ ? ", fitted" : "");
}

/* V.ARC/PCM locked to G.711 from now, on the same link (10) */
void VarcPump::to_locked()
{
	st_.change(std::make_unique<varc::LockedTx>(),
		   std::make_unique<varc::LockedRx>(alaw_),
		   alaw_ ? varc::LineKind::ALAW : varc::LineKind::MU);
	direct_ = true;
	locked_ = true;
	mode_ = "V.ARC/PCM locked";
	DSP_DBG("varc: V.ARC/PCM locked to G.711\n");
}

/* cnt of the line's samples in, cnt out: the quiet time, the handshake,
   then V.ARC/G.711 */
s16 VarcPump::process(void *in, void *out, s32 cnt)
{
	const s16 *src = static_cast<s16 *>(in);
	s16 *dst = static_cast<s16 *>(out);
	s16 ret = DPSTAT_OK;
	s32 i = 0;

	std::fill_n(dst, cnt, 0);
	/* the 0.4 s after V.8, of which V.8's pump kept 75 ms (3.3) */
	while (i < cnt && state == VarcSt::QUIET) {
		if (count >= ms2samples(325, srate)) {
			hello_.init(caller, static_cast<float>(srate), own_);
			set_state(VarcSt::HELLO);
			DSP_DBG("varc: handshake\n");
			break;
		}
		dst[i++] = 0;
		count++;
		total++;
	}
	while (i < cnt && state == VarcSt::HELLO) {
		float y = hello_.sample(src[i] / 32768.0f);
		dst[i++] = dsp_clip16(y * 32767);
		count++;
		total++;
		if (hello_.state() == varc::Hello::FAILED) {
			DSP_DBG("varc: handshake failed: %s\n", hello_.why());
			return DPSTAT_ERROR;
		}
		if (hello_.state() == varc::Hello::DONE) {
			u8 sel = hello_.selected();
			DSP_DBG("varc: %s; mode %02x\n", hello_.why(), sel);
			bool locked = (sel & 3) == varc::MOD_PCM &&
				(sel & varc::SEL_LOCKED);
			/* the far end's fit is what this end sends with
			   (4.5, rule 7) */
			fit_ = (sel & 3) == varc::MOD_QAM ? hello_.far().fit : 0;
			st_.init(alaw_);
			offer_squeeze();
			/* the codewords as they come (no DC removal) */
			if (rt)
				rt->pcm = 1;
			set_state(VarcSt::RUN);
			if (locked)
				to_locked();
			else if ((sel & 3) == varc::MOD_QAM)
				to_wave(false);
			else if ((sel & 3) == varc::MOD_PCM)
				to_wave(true);
			else if (sel & varc::SEL_DIRECT)
				DSP_DBG("varc: V.ARC/G.711\n");
			else
				to_dmt();
		}
		if (total >= timeout) {
			DSP_DBG("varc: handshake timeout\n");
			return DPSTAT_ERROR;
		}
	}
	if (i < cnt && state == VarcSt::RUN) {
		s32 n = cnt - i;
		ret = run_block(src + i, dst + i, n);
		count += n;
		total += n;
	}
	return ret;
}

/* registers the pump as DP_VARC, DP_VARCQ and DP_VARCP */
s16 dp_varc_init(void)
{
	s16 r = modem_dp_register(DP_VARC, &PumpOps<VarcPump>::ops);
	if (!r)
		r = modem_dp_register(DP_VARCQ, &PumpOps<VarcPump>::ops);
	if (!r)
		r = modem_dp_register(DP_VARCP, &PumpOps<VarcPump>::ops);
	return r;
}

/* and no more */
void dp_varc_exit(void)
{
	modem_dp_deregister(DP_VARCP, &PumpOps<VarcPump>::ops);
	modem_dp_deregister(DP_VARCQ, &PumpOps<VarcPump>::ops);
	modem_dp_deregister(DP_VARC, &PumpOps<VarcPump>::ops);
}

} // namespace dsp
