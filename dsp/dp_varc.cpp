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
 *    The pump runs on a G.711 or L16 line at 8000 Hz, and on a wideband
 *    line (a sound card, 48000 Hz and more), where V.8 ran at 8000 Hz
 *    before it and the waveform modes run at the line's rate (the line
 *    is then 0, a waveform, in the handshake).  There, two sound cards
 *    first probe the whole band, and V.ARC/QAM sends with the wide fit
 *    that the far end asks for; then, on one pair of wires, the two ends
 *    take turns alone on the line before the mode (4.8), as BinModem
 *    does to learn its echo.  Its id tells the
 *    modulation that the modem is set to: DP_VARC multicarrier, DP_VARCQ
 *    QAM, DP_VARCP PCM.  When the handshake selects V.ARC/DMT, or the
 *    path changes the codewords of V.ARC/G.711 (no sync word in 4 s, or
 *    the channel not loaded in 10 s), the call goes on as V.ARC/DMT at
 *    8000 Hz (7.5, 9).  When it selects PCM locked to the codec, the
 *    call is V.ARC/PCM locked (10); if the path does not carry the
 *    codewords, the call goes on as V.ARC/PCM, the waveform.  When it
 *    selects QAM, or PCM not locked, the call is V.ARC/QAM or V.ARC/PCM
 *    as a waveform (11), QAM with the fit that the far end measured.
 *    On a line of 16-bit linear samples (rt->law 4, an L16 call) the
 *    two ends say so, and the call is V.ARC/L16 (7.6): the samples are
 *    the data.
 *
 */

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstddef>
#include <deque>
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
#include "varc_echo.h"
#include "varc_survey.h"

namespace dsp {

enum class VarcSt { QUIET, HELLO, SURVEY, TURNS, RUN };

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
	void to_l16();
	void to_wave(bool pcm);
	std::unique_ptr<varc::Sender> make_tx(u8 speed) const;
	std::unique_ptr<varc::Receiver> make_rx(u8 speed) const;
	std::unique_ptr<varc::Receiver> bare_rx(u8 speed) const;
	double speed_baud(u8 speed, double hz = 0) const;
	std::unique_ptr<varc::Sender> make_tx_at(u8 speed) const;
	std::unique_ptr<varc::Receiver> rx_at(u8 speed) const;
	void watch(double x);
	void start_again(const char *why);
	void offer_squeeze();
	s32 dte_char();
	void dte_chars(size_t most, std::vector<u8> *w);
	void to_link(const std::vector<u8> &b);
	double alone_sample();
	void fit_echo();
	void mind_unloaded(s32 cnt);
	std::unique_ptr<varc::ScRx> sc_rx(const varc::ScShape &sh) const;
	s32 speed_for(double baud, double hz) const;
	void asked_bauds();
	void log_probe();
	void survey_over();
	u8 best_fit();
	void to_turns_or_run();

	/* the DTE's bits taken from the core and not yet a whole
	   character */
	std::vector<u8> held_bits_;
	bool alaw_ = false;
	std::deque<u8> inbox_;          /* the stream that arrived, for
					   the DTE */
	bool wide_ = false;             /* a waveform line, not 8000 Hz */
	bool l16_ = false;              /* the line carries 16-bit linear
					   samples exactly (rt->law 4) */
	varc::Caps own_;
	varc::Hello hello_;
	varc::G711Station st_;
	bool direct_ = true;            /* the codewords are the samples:
					   V.ARC/G.711 or V.ARC/PCM locked */
	bool locked_ = false;           /* V.ARC/PCM locked */
	u8 own_fit_ = 0;                /* the fit that it hears with */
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
	/* the modulated modes (4.7): the mode, the speed of each
	   direction, the handshake's carrier, and SLOWED and AGAIN */
	enum Wave { W_NONE, W_DMT, W_QAM, W_PCM } wave_ = W_NONE;
	u8 sends_speed_ = 0, hears_speed_ = 0;
	/* the rate of each direction (4.5, rules 1 and 2), and how many
	   samples of the line each of its samples is */
	u32 send_hz_ = 8000, hear_hz_ = 8000, send_times_ = 1,
	    hear_times_ = 1;
	/* +VARC: the code (percent) and the bits a symbol that this end
	   asks for, 0 for the line's choice */
	u8 ask_code_ = 0, ask_bits_ = 0;
	varc::Watch watch_;
	bool heard_once_ = false;
	u64 unheard_ = 0, read_before_ = 0;
	const char *again_wanted_ = nullptr, *again_saying_ = nullptr;
	bool again_heard_ = false;
	u32 again_ = 0;
	u64 again_at_ = 0;
	/* the turns were taken (4.8); samples with no table either way,
	   and the wait before AGAIN for it, s */
	bool turned_ = false;
	u64 unloaded_ = 0;
	double unloaded_most_ = 25;
	/* the turns on one pair of wires (4.8): the far end's power in
	   the handshake, the turns, and what this end sends in its own
	   turn (the mode's transmitter on blocks of noise) */
	double spoke_ = 0;
	varc::Turns turns_;
	std::unique_ptr<varc::Sender> alone_;
	u32 noise_ = 1;
	u64 turns_at_ = 0;
	/* the probe of the whole band (4.8), and the choice of a fit after
	   it: when it started, when the far choice was first heard */
	varc::Survey survey_;
	/* the echo canceller on one pair of wires (4.8) */
	varc::Echo echo_;
	bool choosing_ = false;
	u64 survey_at_ = 0, choose_at_ = 0, far_chose_at_ = 0;
	bool two_wire_ = false;
};

namespace {

/* the first speed of a fit (4.7): FITS[speed - FIT_SPEED]; below it,
   slowed by 2^speed; the most a direction is slowed (PCM one more) */
const u8 FIT_SPEED = 16;
/* the first speed of a wide fit: WIDE_FITS[speed - WIDE_SPEED] */
const u8 WIDE_SPEED = 32;
const u8 SLOWEST = 3;
/* the level of a sound card on one pair of wires: 6 dB down (4.8) */
const double TWO_WIRE_TRIM = 0.5011872336272722;
const double TWO_WIRE_DB = 6.0;
/* how long a receiver that has read nothing waits before it asks for a
   slower speed, s: by how slowed it already is.  BinModem waits 6 s
   more than the 3 s a speed; D-Modem's DMT receiver can take 10 s to
   read its first codewords on the starting table, so it waits 15 s */
double patience(u8 speed)
{
	return 15 + 3.0 * (speed >= FIT_SPEED ? 1 : 1 << speed);
}
/* the least time between two trainings, s */
const double BETWEEN_TRAININGS = 3;
/* after the turns: no table either way for 25 s trains again, and each
   time that does not help the wait doubles, to 100 s at most; a slow
   mode has as long as 400000 symbols take (4.8) */
const double UNLOADED_S = 25, UNLOADED_MOST_S = 100;
const double UNLOADED_SYMBOLS = 400000;

/* the fit of a speed, null if it is not one */
const varc::Fit *fit_of(u8 speed)
{
	if (speed >= WIDE_SPEED && speed - WIDE_SPEED < 2)
		return &varc::WIDE_FITS[speed - WIDE_SPEED];
	if (speed < FIT_SPEED || speed - FIT_SPEED >= 3)
		return nullptr;
	return &varc::FITS[speed - FIT_SPEED];
}

} // namespace

/* the pump after V.8 agreed on V.ARC: at 8000 Hz on a G.711 or L16
   line, or at a wideband line's rate: 0, or -1 */
s16 VarcPump::start(struct modem *m, enum DP_ID id, s16 caller_,
		    s32 srate_, s32)
{
	if (srate_ < 8000) {
		DSP_DBG("varc: sample rate %" PRId32 " not supported\n",
			srate_);
		return -1;
	}
	pump_setup(m, srate_, caller_);
	/* a line at a rate other than 8000 Hz is a waveform (a sound
	   card or a wideband line, 4.3): not G.711 or L16 */
	wide_ = srate_ != 8000;
	alaw_ = rt && rt->law ? rt->law == 2 : env_is("DSP_G711", "alaw");
	l16_ = rt && rt->law ? rt->law == 4 : env_is("DSP_G711", "l16");
	if (wide_)
		l16_ = alaw_ = false;
	own_.line = wide_ ? varc::L_WAVE : l16_ ? varc::L_L16 :
		alaw_ ? varc::L_ALAW : varc::L_ULAW;
	/* DSP_VARC_LINE=wave: tell the far end that the line carries a
	   waveform (a test of the waveform modes on a G.711 call) */
	if (env_is("DSP_VARC_LINE", "wave"))
		own_.line = varc::L_WAVE;
	own_.mod = id == DP_VARCQ ? varc::MOD_QAM : id == DP_VARCP ?
		varc::MOD_PCM : varc::MOD_DMT;
	own_.channels = 1;
	own_.rx_rate = own_.tx_rate = static_cast<u32>(srate_);
	send_hz_ = hear_hz_ = static_cast<u32>(srate_);
	send_times_ = hear_times_ = 1;
	{
		/* +VARC: what this end asks the far end to send with
		   (V.ARC/QAM and V.ARC/PCM) */
		intptr_t v = modem_get_param(m, MDMPRM_VARC_ASK);
		if (v < 0 || own_.mod == varc::MOD_DMT)
			v = 0;
		own_.baud = static_cast<u32>(v & 0x1FFFF);
		ask_code_ = static_cast<u8>((v >> 17) & 0x7F);
		ask_bits_ = static_cast<u8>((v >> 24) & 0x1F);
	}
	set_state(VarcSt::QUIET);
	stat_dp(id);
	DSP_DBG("varc: start, %s, %s at %" PRId32 " Hz, set to %s\n",
		caller_ ? "caller" : "answerer",
		wide_ ? "waveform" : l16_ ? "L16" : alaw_ ? "A-law" :
		"mu-law", srate_,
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

/* up to most of the DTE's characters, at the end of *w: as many
   characters of bits in one call as the core says wait (else one
   character at a time) */
void VarcPump::dte_chars(size_t most, std::vector<u8> *w)
{
	intptr_t waiting = modem_get_param(modem, MDMPRM_DTE_WAITING);
	if (waiting < 0) {
		while (w->size() < most) {
			s32 c = dte_char();
			if (c < 0)
				break;
			w->push_back(static_cast<u8>(c));
		}
		return;
	}
	size_t n = std::min(most, static_cast<size_t>(waiting));
	if (!n)
		return;
	std::vector<u8> bits(n * static_cast<size_t>(CHAR_BITS));
	s32 got = modem_get_bits(modem, 1, bits.data(),
				 static_cast<int>(bits.size()));
	/* the marks before a start bit go; a character whose bits did not
	   all come waits for the next call (none should) */
	held_bits_.insert(held_bits_.end(), bits.begin(),
			  bits.begin() + std::max<s32>(got, 0));
	size_t i = 0;
	while (i < held_bits_.size()) {
		if (held_bits_[i] & 1) {
			i++;
			continue;
		}
		if (i + static_cast<size_t>(CHAR_BITS) > held_bits_.size())
			break;
		u8 c = 0;
		for (s16 b = 0; b < 8; b++)
			c |= static_cast<u8>((held_bits_[i + 1 + b] & 1) << b);
		w->push_back(c);
		i += static_cast<size_t>(CHAR_BITS);
	}
	held_bits_.erase(held_bits_.begin(),
			 held_bits_.begin() + static_cast<std::ptrdiff_t>(i));
}

/* octets to the DTE, each in 8N1, in one call: the link then gives
   the DTE all of them in one write */
void VarcPump::to_link(const std::vector<u8> &b)
{
	std::vector<u8> bits(b.size() * CHAR_BITS);
	u8 *p = bits.data();
	for (u8 o : b) {
		p[0] = 0;
		for (s16 i = 0; i < 8; i++)
			p[1 + i] = (o >> i) & 1;
		p[9] = 1;
		p += CHAR_BITS;
	}
	if (!bits.empty())
		modem_put_bits(modem, 1, bits.data(),
			       static_cast<int>(bits.size()));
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
		if (st_.arq.pending() < cap)
			dte_chars(cap - st_.arq.pending(), &w);
		if (!w.empty())
			st_.arq.write(w.data(), w.size());
	}
	for (s32 i = 0; i < cnt; i++) {
		if (direct_ && l16_) {
			/* V.ARC/L16: the samples are the data (7.6) */
			double y = st_.Station::step(in[i] / 32768.0);
			out[i] = dsp_clip16(static_cast<float>(
				std::round(y * 32768)));
		} else if (direct_) {
			u8 cw = g711::encode(alaw_, in[i]);
			out[i] = g711::decode(alaw_, st_.step(cw));
		} else {
			double x = echo_.clean(in[i] / 32768.0), y;
			watch(x);
			/* the handshake's carrier has the line while it
			   says something; the modulation waits (4.7) */
			if (watch_.saying()) {
				y = watch_.say();
				st_.listen(x);
			} else {
				y = st_.Station::step(x);
			}
			out[i] = dsp_clip16(static_cast<float>(y * 32767));
			if (echo_.on())
				echo_.said(out[i] / 32768.0);
		}
	}
	/* the DTE asks for a retrain (V.80's <EM><rtn>, ATO1): AGAIN in a
	   modulated mode; V.ARC has no renegotiation (the tables follow
	   the line) */
	intptr_t req = moving_ ? modem_get_param(modem, MDMPRM_LINK_REQ) : 0;
	if (req > 0) {
		modem_set_param(modem, MDMPRM_LINK_REQ, 0);
		if (req == 1 && !direct_ && !again_wanted_ && !again_saying_)
			again_wanted_ = "asked for";
	}
	if (turned_ && !direct_)
		mind_unloaded(cnt);
	if (moving_) {
		std::vector<u8> got;
		st_.arq.read(&got);
		inbox_.insert(inbox_.end(), got.begin(), got.end());
		/* to the DTE at twice the receiving rate at most: a block
		   of a fast mode (26 kB of V.ARC/DMT at 48000 Hz) at once
		   is more than a DTE's buffer takes */
		size_t most = static_cast<size_t>(
			std::max<s64>(64, static_cast<s64>(rx_bps_) * cnt /
				      srate / 4));
		size_t n = std::min(most, inbox_.size());
		if (n) {
			std::vector<u8> part(inbox_.begin(),
					     inbox_.begin() +
					     static_cast<std::ptrdiff_t>(n));
			inbox_.erase(inbox_.begin(),
				     inbox_.begin() +
				     static_cast<std::ptrdiff_t>(n));
			to_link(part);
		}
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
		stat_line(static_cast<float>(srate), 0,
			  static_cast<float>(srate), 0);
		DSP_DBG("varc: %s loaded: transmitting %" PRId32
			", receiving %" PRId32 "\n", mode_, tx_bps_, rx_bps_);
		return connect_at(tx_bps_, rx_bps_);
	}
	u64 t = st_.in_mode();
	const u64 rate = static_cast<u64>(srate);
	if (!direct_ && t / (2 * rate) != (t - static_cast<u64>(cnt)) / (2 * rate)) {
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
		/* the receiver itself, in its wrappers (a fit, slowed) */
		const varc::Receiver *in = &st_.receiver();
		while (const auto *w =
		       dynamic_cast<const varc::ReceiverWrap *>(in))
			in = &w->inner();
		const auto *rx = dynamic_cast<const varc::DmtRx *>(in);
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
		const auto *sc = dynamic_cast<const varc::ScRx *>(in);
		if (sc) {
			varc::Table tb = sc->load();
			DSP_DBG("varc: %s: SNR %.1f dB, table asked for: %u "
				"entries, first "
				"%u, %u check octets, %" PRId32 " bit/s; %"
				PRIu64 " of %" PRIu64 " blocks of the "
				"low-density code not read\n", mode_ + 6,
				sc->health().snr_db,
				static_cast<unsigned>(tb.entries.size()),
				tb.entries.empty() ? 0u : tb.entries[0],
				tb.check, sc->bps(), sc->ldpc_unread,
				sc->ldpc_blocks);
		}
	}
	if (locked_) {
		/* 10.6: no sync word in 4 s, or not loaded in 10 s: the
		   PCM waveform */
		if ((!st_.first_sync() && t >= 4 * rate) || t >= 10 * rate) {
			DSP_DBG("varc: %s: on as V.ARC/PCM, the waveform\n",
				st_.first_sync() ?
				"the channel is not loaded in 10 s" :
				"no sync word in 4 s");
			to_wave(true);
		}
	} else if (direct_) {
		/* 7.5: no sync word in 4 s, or not loaded in 10 s */
		if ((!st_.first_sync() && t >= 4 * rate) || t >= 10 * rate) {
			DSP_DBG("varc: %s: on as V.ARC/DMT\n",
				st_.first_sync() ?
				"the channel is not loaded in 10 s" :
				"no sync word in 4 s");
			to_dmt();
		}
	} else if (t >= 120 * rate) {
		DSP_DBG("varc: %s: the channel is not loaded in 120 s\n",
			mode_);
		return DPSTAT_ERROR;
	}
	return ret;
}

/* V.ARC/DMT at 8000 Hz from now, on the same link */
void VarcPump::to_dmt()
{
	wave_ = W_DMT;
	sends_speed_ = hears_speed_ = 0;
	st_.change(make_tx(0), make_rx(0), varc::LineKind::WAVE);
	direct_ = false;
	locked_ = false;
	mode_ = "V.ARC/DMT";
	watch_.init(caller, static_cast<float>(srate));
	DSP_DBG("varc: V.ARC/DMT\n");
}

/* V.ARC/QAM (pcm false) or V.ARC/PCM as a waveform from now, on the
   same link (11): built for 48000 Hz and run at 8000 Hz, PCM twice as
   fast, QAM with the far end's fit (11.8) */
void VarcPump::to_wave(bool pcm)
{
	wave_ = pcm ? W_PCM : W_QAM;
	/* this end hears with the fit that it measured (4.2) */
	hears_speed_ = !pcm && own_fit_ >= 1 && own_fit_ <= 3 ?
		static_cast<u8>(FIT_SPEED + own_fit_ - 1) : 0;
	sends_speed_ = !pcm && fit_ >= 1 && fit_ <= 3 ?
		static_cast<u8>(FIT_SPEED + fit_ - 1) : 0;
	st_.change(make_tx(sends_speed_), make_rx(hears_speed_),
		   varc::LineKind::WAVE);
	direct_ = false;
	locked_ = false;
	mode_ = pcm ? "V.ARC/PCM" : "V.ARC/QAM";
	watch_.init(caller, static_cast<float>(srate));
	DSP_DBG("varc: %s at %.0f baud%s\n", mode_,
		speed_baud(sends_speed_, send_hz_),
		fit_of(sends_speed_) ? ", fitted" : "");
	asked_bauds();
}

/* the baud of a single-carrier direction at speed on a direction of hz
   samples a second (0: the line's); 0 for DMT */
double VarcPump::speed_baud(u8 speed, double hz) const
{
	const double fs = hz > 0 ? hz : srate;
	if (const varc::Fit *f = wave_ == W_QAM ? fit_of(speed) : nullptr)
		return f->baud * fs;
	double slow = fit_of(speed) ? 1 : 1 << speed;
	if (wave_ == W_QAM)
		return fs / 3 / slow;
	if (wave_ == W_PCM)
		return 2 * fs / 3 / slow;
	return 0;
}

/* the transmitter of the mode at speed, at the rate of the direction
   (see make_tx()) */
std::unique_ptr<varc::Sender> VarcPump::make_tx_at(u8 speed) const
{
	const double fs = send_hz_;
	u8 colour = caller ? 0 : 8;
	s32 slow = fit_of(speed) ? 1 : 1 << speed;
	if (wave_ == W_DMT) {
		/* the caller's known points are colour 0, the answerer's
		   8 (9.1) */
		varc::DmtPlan plan = varc::DmtPlan::for_rate(fs);
		plan.colour = colour;
		auto tx = std::make_unique<varc::DmtTx>(plan);
		if (slow > 1)
			return std::make_unique<varc::Faster>(std::move(tx), slow,
							      1.0 / slow);
		return tx;
	}
	if (wave_ == W_QAM) {
		if (const varc::Fit *f = fit_of(speed)) {
			double own = 3 * f->baud * fs;
			varc::ScShape sh = varc::ScShape::fitted(
				varc::SC_BAUD * f->carrier / f->baud, f->rolloff);
			sh.colour = colour;
			sh.pace = own / varc::SC_BUILT;
			return std::make_unique<varc::Fitted>(
				std::make_unique<varc::ScTx>(sh), own, fs);
		}
		varc::ScShape sh = varc::ScShape::qam();
		sh.colour = colour;
		sh.pace = fs / varc::SC_BUILT / slow;
		auto tx = std::make_unique<varc::ScTx>(sh);
		if (slow > 1)
			return std::make_unique<varc::Faster>(std::move(tx), slow);
		return tx;
	}
	varc::ScShape sh = varc::ScShape::pcm();
	sh.colour = colour;
	sh.pace = 2 * fs / varc::SC_BUILT / slow;
	if (slow == 1)
		return std::make_unique<varc::Twice>(
			std::make_unique<varc::ScTx>(sh));
	auto tx = std::make_unique<varc::ScTx>(sh);
	if (slow > 2)
		return std::make_unique<varc::Faster>(std::move(tx), slow / 2);
	return tx;
}

/* the transmitter of the mode at speed (4.7, 11.8) */
std::unique_ptr<varc::Sender> VarcPump::make_tx(u8 speed) const
{
	std::unique_ptr<varc::Sender> tx = make_tx_at(speed);
	/* a direction slower than this end's line: each of its samples
	   becomes send_times_ of the line's */
	if (send_times_ > 1)
		return std::make_unique<varc::Faster>(std::move(tx),
			static_cast<s32>(send_times_));
	return tx;
}

/* the receiver of the mode at speed (see make_tx()); on a wide line
   (a sound card) on the far end's clock */
std::unique_ptr<varc::Receiver> VarcPump::make_rx(u8 speed) const
{
	std::unique_ptr<varc::Receiver> rx = bare_rx(speed);
	if (wide_)
		return std::make_unique<varc::Clocked>(std::move(rx));
	return rx;
}

/* the receiver of the mode at speed, at the rate of the direction */
std::unique_ptr<varc::Receiver> VarcPump::rx_at(u8 speed) const
{
	const double fs = hear_hz_;
	u8 colour = caller ? 8 : 0;
	s32 slow = fit_of(speed) ? 1 : 1 << speed;
	if (wave_ == W_DMT) {
		varc::DmtPlan plan = varc::DmtPlan::for_rate(fs);
		plan.colour = colour;
		auto rx = std::make_unique<varc::DmtRx>(plan);
		if (slow > 1)
			return std::make_unique<varc::Slower>(std::move(rx), slow,
							      1.0 / slow);
		return rx;
	}
	if (wave_ == W_QAM) {
		if (const varc::Fit *f = fit_of(speed)) {
			double own = 3 * f->baud * fs;
			varc::ScShape sh = varc::ScShape::fitted(
				varc::SC_BAUD * f->carrier / f->baud, f->rolloff);
			sh.colour = colour;
			sh.pace = own / varc::SC_BUILT;
			return std::make_unique<varc::Unfitted>(
				sc_rx(sh), own, fs);
		}
		varc::ScShape sh = varc::ScShape::qam();
		sh.colour = colour;
		sh.pace = fs / varc::SC_BUILT / slow;
		auto rx = sc_rx(sh);
		if (slow > 1)
			return std::make_unique<varc::Slower>(std::move(rx), slow);
		return rx;
	}
	varc::ScShape sh = varc::ScShape::pcm();
	sh.colour = colour;
	sh.pace = 2 * fs / varc::SC_BUILT / slow;
	if (slow == 1)
		return std::make_unique<varc::Half>(
			sc_rx(sh));
	auto rx = sc_rx(sh);
	if (slow > 2)
		return std::make_unique<varc::Slower>(std::move(rx), slow / 2);
	return rx;
}

/* the receiver of the mode at speed, on this end's clock: at the rate
   of the direction, times the line's samples a sample */
std::unique_ptr<varc::Receiver> VarcPump::bare_rx(u8 speed) const
{
	std::unique_ptr<varc::Receiver> rx = rx_at(speed);
	if (hear_times_ > 1)
		return std::make_unique<varc::Slower>(std::move(rx),
			static_cast<s32>(hear_times_));
	return rx;
}

/* the far end's probe tones (4.2) and the fit that they gave, for the
   log */
void VarcPump::log_probe()
{
	const varc::ProbeEar &p = hello_.probe();
	if (!hello_.probed()) {
		DSP_DBG("varc: no probe tones of the far end: fit 0\n");
		return;
	}
	DSP_DBG("varc: the far end's probe, its edges against its middle: "
		"%.0f, %.0f, %.0f, %.0f, %.0f dB; fit %u asked for, fit %u "
		"sent\n", p.level_db(2), p.level_db(3),
		p.level_db(4), p.level_db(5), p.level_db(6), own_fit_, fit_);
}

/* a single-carrier receiver of shape sh, with what +VARC asks for */
std::unique_ptr<varc::ScRx> VarcPump::sc_rx(const varc::ScShape &sh) const
{
	auto rx = std::make_unique<varc::ScRx>(sh);
	rx->ask(ask_code_, ask_bits_);
	return rx;
}

/* the speed (0 to the slowest, or a fit of a narrow line) whose baud is
   nearest to baud, by their ratio; -1 for none (baud 0, or DMT) */
s32 VarcPump::speed_for(double baud, double hz) const
{
	if (baud <= 0 || speed_baud(0, hz) <= 0)
		return -1;
	std::vector<u8> all;
	for (u8 s = 0; s <= (wave_ == W_PCM ? SLOWEST + 1 : SLOWEST); s++)
		all.push_back(s);
	if (wave_ == W_QAM && !wide_)
		for (u8 s = FIT_SPEED; fit_of(s); s++)
			all.push_back(s);
	s32 best = -1;
	double miss = 0;
	for (u8 s : all) {
		double m = std::fabs(std::log(speed_baud(s, hz) / baud));
		if (best < 0 || m < miss) {
			best = s;
			miss = m;
		}
	}
	return best;
}

/* the bauds that +VARC asked for at each end (4.4): where each
   direction starts, and stays */
void VarcPump::asked_bauds()
{
	s32 s = speed_for(hello_.far().baud, send_hz_);
	if (s >= 0 && s != sends_speed_) {
		sends_speed_ = static_cast<u8>(s);
		st_.send_with(make_tx(sends_speed_));
	}
	s = speed_for(own_.baud, hear_hz_);
	if (s >= 0 && s != hears_speed_) {
		hears_speed_ = static_cast<u8>(s);
		st_.listen_with(make_rx(hears_speed_));
	}
	if (hello_.far().baud || own_.baud)
		DSP_DBG("varc: bauds asked for: %.0f out, %.0f in\n",
			speed_baud(sends_speed_, send_hz_),
			speed_baud(hears_speed_, hear_hz_));
}

/* one sample of the handshake's carrier in a modulated mode (4.7):
   SLOWED and AGAIN heard and obeyed; a slower speed asked for when
   nothing of the far end was read; a training asked for */
void VarcPump::watch(double x)
{
	u8 asked = 0;
	varc::Watch::Said said = watch_.hear(static_cast<float>(x), &asked);
	if (said == varc::Watch::AGAIN)
		again_heard_ = true;
	if (said == varc::Watch::SLOWED) {
		u8 most = wave_ == W_PCM ? SLOWEST + 1 : SLOWEST;
		if (!(wave_ == W_QAM && fit_of(asked)))
			asked = std::min(asked, most);
		if (asked != sends_speed_) {
			sends_speed_ = asked;
			st_.send_with(make_tx(asked));
			DSP_DBG("varc: the far end cannot hear this end: "
				"SLOWED %u, %.0f baud\n", asked,
				speed_baud(asked, send_hz_));
		}
	}
	/* heard means read: four codewords since the receiver began */
	u64 read = st_.words - st_.failed;
	if (read >= read_before_ + 4) {
		heard_once_ = true;
		unheard_ = 0;
	} else if (!heard_once_) {
		unheard_++;
	}
	if (unheard_ > patience(hears_speed_) * srate && !own_.baud) {
		unheard_ = 0;
		u8 next;
		if (fit_of(hears_speed_))
			next = fit_of(hears_speed_ + 1) ? hears_speed_ + 1 : 0;
		else
			next = std::min<u8>(hears_speed_ + 1, wave_ == W_PCM ?
					    SLOWEST + 1 : SLOWEST);
		if (next != hears_speed_) {
			hears_speed_ = next;
			read_before_ = read;
			st_.listen_with(make_rx(next));
			DSP_DBG("varc: nothing read of the far end: SLOWED "
				"%u asked for, %.0f baud\n", next,
				speed_baud(next, hear_hz_));
		}
		watch_.tell(next);
	}
	/* AGAIN: the far end trains again, and this end does too */
	bool soon = again_ > 0 && st_.now() - again_at_ <
		static_cast<u64>(BETWEEN_TRAININGS * srate);
	if (again_heard_) {
		again_heard_ = false;
		if (!soon) {
			again_wanted_ = again_saying_ = nullptr;
			start_again("the far end asked");
		}
		return;
	}
	if (again_saying_) {
		if (!watch_.saying()) {
			const char *why = again_saying_;
			again_saying_ = nullptr;
			start_again(why);
		}
		return;
	}
	if (again_wanted_ && !soon && !watch_.saying()) {
		watch_.tell_again();
		DSP_DBG("varc: AGAIN said (%s)\n", again_wanted_);
		again_saying_ = again_wanted_;
		again_wanted_ = nullptr;
	}
}

/* after the turns (4.8): AGAIN when no table is agreed either way for
   long; cnt samples more */
void VarcPump::mind_unloaded(s32 cnt)
{
	if (st_.hears_loaded() || st_.sends_loaded()) {
		unloaded_ = 0;
		/* loaded for 30 s since the last training: the wait is
		   short again */
		if (st_.now() - again_at_ > static_cast<u64>(30 * srate))
			unloaded_most_ = UNLOADED_S;
		return;
	}
	unloaded_ += static_cast<u64>(cnt);
	/* a single carrier's symbols (0 for DMT, whose symbols each have
	   many carriers) */
	double baud = std::min(speed_baud(sends_speed_, send_hz_),
			       speed_baud(hears_speed_, hear_hz_));
	double wait = std::max(unloaded_most_,
			       baud > 0 ? UNLOADED_SYMBOLS / baud : 0.0);
	if (static_cast<double>(unloaded_) <= wait * srate || again_wanted_ ||
	    again_saying_)
		return;
	unloaded_ = 0;
	unloaded_most_ = std::min(2 * unloaded_most_, UNLOADED_MOST_S);
	again_wanted_ = "no tables agreed";
}

/* the line trained again on the same link: a new transmitter and
   receiver at the speeds of each direction; the stream stays */
void VarcPump::start_again(const char *why)
{
	st_.change(make_tx(sends_speed_), make_rx(hears_speed_),
		   varc::LineKind::WAVE);
	watch_.init(caller, static_cast<float>(srate));
	again_++;
	again_at_ = st_.now();
	DSP_DBG("varc: %s trains again (%s)\n", mode_, why);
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

/* V.ARC/L16: the line's 16-bit samples are the data (7.6) */
void VarcPump::to_l16()
{
	st_.change(std::make_unique<varc::L16Tx>(),
		   std::make_unique<varc::L16Rx>(), varc::LineKind::WAVE);
	direct_ = true;
	mode_ = "V.ARC/L16";
	DSP_DBG("varc: V.ARC/L16\n");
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
		double x = src[i] / 32768.0;
		/* the far end's power over about 50 ms (4.8) */
		spoke_ += (x * x - spoke_) / (0.05 * srate);
		float y = hello_.sample(static_cast<float>(x));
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
			/* the rate of each direction: the lower of the
			   two ends' (rules 1 and 2) */
			if (!varc::pair_rates(own_.tx_rate, hello_.far().rx_rate,
					      &send_hz_, &send_times_) ||
			    !varc::pair_rates(own_.rx_rate, hello_.far().tx_rate,
					      &hear_hz_, &hear_times_)) {
				send_hz_ = hear_hz_ = static_cast<u32>(srate);
				send_times_ = hear_times_ = 1;
			}
			if (send_times_ > 1 || hear_times_ > 1)
				DSP_DBG("varc: the far end hears at %u Hz and "
					"sends at %u Hz: %u Hz out, %u Hz back\n",
					hello_.far().rx_rate,
					hello_.far().tx_rate, send_hz_,
					hear_hz_);
			/* rule 7: fits only for V.ARC/QAM with both
			   directions at 16000 Hz or less, no conversion */
			const varc::Caps &fc = hello_.far();
			bool fits = (sel & 3) == varc::MOD_QAM &&
				own_.rx_rate == fc.tx_rate &&
				own_.tx_rate == fc.rx_rate &&
				own_.rx_rate == own_.tx_rate &&
				own_.rx_rate <= 16000;
			fit_ = fits && fc.fit <= 3 ? fc.fit : 0;
			own_fit_ = fits ? hello_.own_fit() : 0;
			if ((sel & 3) == varc::MOD_QAM && srate <= 16000)
				log_probe();
			st_.init(alaw_, srate);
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
			else if ((sel & varc::SEL_DIRECT) && l16_)
				to_l16();
			else if (sel & varc::SEL_DIRECT)
				DSP_DBG("varc: V.ARC/G.711\n");
			else
				to_dmt();
			two_wire_ = (sel & varc::SEL_TWO_WIRE) != 0;
			/* two signals in one converter: each end starts 6 dB
			   down, and stays so while it cancels its echo */
			if (wide_ && !direct_ && two_wire_)
				st_.trim_at_least(TWO_WIRE_DB);
			/* two sound cards on a wide line: the probe of the
			   whole band first (4.8), at the level of the mode */
			if (wide_ && !direct_ && srate > 16000 &&
			    send_times_ == 1 && hear_times_ == 1 &&
			    own_.line == varc::L_WAVE &&
			    hello_.far().line == varc::L_WAVE) {
				survey_.init(caller, srate, varc::SC_LEVEL *
					     (two_wire_ ? TWO_WIRE_TRIM : 1.0));
				choosing_ = false;
				survey_at_ = total;
				far_chose_at_ = 0;
				set_state(VarcSt::SURVEY);
				DSP_DBG("varc: probing the whole band\n");
			} else {
				to_turns_or_run();
			}
		}
		if (total >= timeout) {
			DSP_DBG("varc: handshake timeout\n");
			return DPSTAT_ERROR;
		}
	}
	while (i < cnt && state == VarcSt::SURVEY) {
		survey_.hear(src[i] / 32768.0);
		dst[i++] = dsp_clip16(static_cast<float>(survey_.say() * 32767));
		count++;
		total++;
		if (!survey_.done())
			continue;
		if (!choosing_) {
			DSP_DBG("varc: %.2f s: the probe is over: %s\n",
				static_cast<double>(total - survey_at_) / srate,
				survey_.heard_far() ?
				"the far end's comb heard" :
				"no comb of the far end heard");
			/* V.ARC/QAM: this end asks for what carries most
			   to it by the probe, the carrier as built (choice
			   0) or a wide fit */
			if (wave_ == W_QAM && survey_.heard_far()) {
				/* a baud asked for by +VARC holds: the
				   carrier as built is said */
				u8 c = own_.baud ? 0 : best_fit();
				survey_.choose(c);
				if (c) {
					hears_speed_ = static_cast<u8>(
						WIDE_SPEED + c - 1);
					st_.listen_with(make_rx(hears_speed_));
				}
				choosing_ = true;
				choose_at_ = total;
				continue;
			}
			survey_over();
			continue;
		}
		if (!far_chose_at_ && survey_.chosen() >= 0)
			far_chose_at_ = total;
		/* say the choice for a time after the far choice is heard,
		   or until the far end is late */
		bool over = far_chose_at_ &&
			total - far_chose_at_ > static_cast<u64>(0.4 * srate);
		bool late = total - choose_at_ > static_cast<u64>(1.5 * srate);
		if (over || late)
			survey_over();
	}
	while (i < cnt && state == VarcSt::TURNS) {
		varc::Turns::Step was = turns_.step();
		/* this end alone on the line: the canceller keeps what is
		   sent and heard */
		echo_.record(was == varc::Turns::MINE);
		double x = src[i] / 32768.0;
		echo_.clean(x);
		varc::Turns::Step now = turns_.hear(x);
		double y = now == varc::Turns::MINE ? alone_sample() : 0;
		dst[i] = dsp_clip16(static_cast<float>(y * 32767));
		echo_.said(dst[i] / 32768.0);
		i++;
		count++;
		total++;
		if (now == was)
			continue;
		if (was == varc::Turns::MINE)
			fit_echo();
		double t = static_cast<double>(total - turns_at_) / srate;
		if (now == varc::Turns::MINE)
			DSP_DBG("varc: %.2f s: this end's turn, alone on the "
				"line\n", t);
		else if (now == varc::Turns::THEIRS)
			DSP_DBG("varc: %.2f s: silent in the far end's turn\n",
				t);
		if (now == varc::Turns::BOTH) {
			DSP_DBG("varc: %.2f s: the turns are over%s; %s\n", t,
				turns_.heard_far() ? "" :
				" (no turn of the far end heard)", mode_);
			alone_.reset();
			set_state(VarcSt::RUN);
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

/* the probe of the whole band is over (4.8): V.ARC/QAM sends with
   the fit that the far end chose; then the turns or the mode */
void VarcPump::survey_over()
{
	if (choosing_) {
		s32 c = survey_.chosen();
		if (c >= 1 && c <= 2 && !hello_.far().baud) {
			sends_speed_ = static_cast<u8>(WIDE_SPEED + c - 1);
			st_.send_with(make_tx(sends_speed_));
			DSP_DBG("varc: the far end chose wide fit %d: %.0f "
				"baud\n", c, speed_baud(sends_speed_));
		} else {
			DSP_DBG("varc: the far end chose %s: the carrier as "
				"built\n", c == 0 ? "it" : "no fit");
		}
	}
	choosing_ = false;
	to_turns_or_run();
}

/* the fit that carries most to this end by the probe of the whole
   band (4.8): 0 for the carrier as built, or wide fit 1 or 2 */
u8 VarcPump::best_fit()
{
	if (!survey_.measure())
		return 0;
	const double fs = srate;
	/* the gap that the choice compares with, dB */
	const double gap = 6;
	u8 best = 0;
	double most = survey_.carries(fs / 3, fs * 10500 / varc::SC_BUILT, gap);
	double built = most;
	for (u8 k = 0; k < 2; k++) {
		const varc::Fit &f = varc::WIDE_FITS[k];
		double c = survey_.carries(f.baud * fs, f.carrier * fs, gap);
		if (c > most) {
			most = c;
			best = static_cast<u8>(k + 1);
		}
	}
	double lo = 1e9, hi = -1e9;
	for (size_t k = 0; k < survey_.slots(); k++) {
		lo = std::min(lo, survey_.snr_db(k));
		hi = std::max(hi, survey_.snr_db(k));
	}
	DSP_DBG("varc: by the probe: SNR %.0f to %.0f dB; the carrier as "
		"built would carry %.0f bit/s, %s %.0f; asking for %s\n", lo,
		hi, built, best ? "the best fit" : "a fit no more than", most,
		best == 0 ? "the carrier as built" :
		best == 1 ? "wide fit 1" : "wide fit 2");
	return best;
}

/* after the handshake (and the probe): a sound card on one pair of
   wires takes turns first (4.8); else the mode */
void VarcPump::to_turns_or_run()
{
	if (wide_ && !direct_ && two_wire_) {
		turns_.init(caller, srate, spoke_);
		alone_ = make_tx(sends_speed_);
		alone_->trim(TWO_WIRE_DB);
		echo_.init(srate);
		turned_ = true;
		turns_at_ = total;
		set_state(VarcSt::TURNS);
		DSP_DBG("varc: one pair of wires: the turns (waiting for the "
			"line to go quiet)\n");
	} else {
		set_state(VarcSt::RUN);
	}
}

/* the next sample of this end's turn (4.8): the transmitter of the
   mode on blocks of noise, which the far end does not read */
double VarcPump::alone_sample()
{
	varc::Layout l;
	while (alone_->wants(&l)) {
		std::vector<u8> b(static_cast<size_t>(l.room));
		for (u8 &o : b) {
			noise_ = noise_ * 1103515245u + 12345u;
			o = static_cast<u8>(noise_ >> 16);
		}
		alone_->give(b.data());
	}
	return alone_->next();
}

/* the end of this end's turn (4.8): the canceller fits its echo; an
   end with no echo sends at its full level from now */
void VarcPump::fit_echo()
{
	if (echo_.fit()) {
		DSP_DBG("varc: the echo: %.1f ms round, %.0f dB down\n",
			echo_.delay() * 1000.0 / srate, echo_.down_db());
		return;
	}
	DSP_DBG("varc: no echo heard: the full level\n");
	st_.trim_at_least(0);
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
