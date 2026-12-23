/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    modem.cpp - the modem core's call (dcore.h): its states from the
 *                dial or the answer to the hang-up, the DTE's characters,
 *                the line's samples through the data pump that runs, the
 *                data link layer it owns, the result codes, rings and
 *                caller ID, voice and class 1 fax (T.38 too), the timers
 *                and the call's statistics (ATI11)
 *
 *    The AT interpreter (at.cpp) is the other half of the class: it gets
 *    the DTE's characters while the modem is in command state and calls
 *    back here for what a command does to the call.  The data pumps see
 *    the modem through interface.cpp.
 *
 *    Time comes from the Host in two forms: its clock (now_ms()), for the
 *    escape's guard time and the rings' cadence, and the count of the
 *    line's samples, for everything that happens inside a call (the hang-
 *    up's stop, the answer delay, the end of caller ID).
 *
 */

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>

#include <dsplibs.h>
#include <link.h>
#include <modem_dp.h>

#include "dm_types.h"
#include "dcore.h"
#include "config.h"
#include "dsp.h"
#include "tones.h"
#include "log.h"
#include "str.h"
#include "reinit.h"

/* (weak: Smart Link's library, half_smartlink's, has none of these;
   MSVC has no weak symbols, and links the open DSP, which has them) */
#ifdef __GNUC__
#define DCORE_WEAK __attribute__((weak))
#define DCORE_HAS(f) (f != nullptr)
#else
#define DCORE_WEAK
#define DCORE_HAS(f) true
#endif
/* V.91's exact PCM codes, which must keep their DC (dsplibs.h): weak, as
   Smart Link's library (half_smartlink) has no such function, and then
   the samples are never PCM codes */
extern "C" int dp_runtime_pcm(void *runtime) DCORE_WEAK;
/* the pump's samples are exact PCM codes, which no gain may change
   (dsplibs.h): weak as well */
extern "C" int dp_runtime_pcm_tx(void *runtime) DCORE_WEAK;
/* an analogue line for the pumps (dsplibs.h): weak as well */
extern "C" void dp_runtime_set_analog(void *runtime, int analog)
	DCORE_WEAK;
/* the link's bits framed, for the pumps (dsplibs.h): weak as well */
extern "C" void dp_runtime_set_framed(void *runtime, int framed)
	DCORE_WEAK;
/* a clear channel's V.110 rate for the pump, and the one it runs at
   (dsplibs.h): weak as well */
extern "C" void dp_runtime_set_v110(void *runtime, long rate) DCORE_WEAK;
extern "C" long dp_runtime_v110(void *runtime) DCORE_WEAK;
/* V.22's and V.22 bis's loop 2, signalled by the pump */
extern "C" long dp_runtime_loop2(void *runtime, int cmd, int grant)
	DCORE_WEAK;
/* an MNP 10 start-up's answerer: its answer tone already sent
   (dsplibs.h): weak as well */
extern "C" void dp_runtime_set_restart(void *runtime, int ans_sent)
	DCORE_WEAK;
/* the fax engine's CED cut short after an answer tone (dsplibs.h):
   Smart Link's library's fax engine has none */
extern "C" void FAX_answer_tone(void *obj, unsigned ms) DCORE_WEAK;
/* class 1.0's V.34 half-duplex (dsplibs.h): Smart Link's library has
   none */
extern "C" int FAX_v34(void *obj, unsigned maxp, unsigned minp,
		       unsigned prefc) DCORE_WEAK;
/* class 2 and 2.0 fax (dsplibs.h): in the T.30 library, which a program
   may leave out (Smart Link's library has none either): then +FCLASS has
   no 2 */
extern "C" void *FAX2_create(struct modem *m, unsigned caller,
			     unsigned srate, const struct fax2_settings *s)
	DCORE_WEAK;
extern "C" void FAX2_delete(void *obj) DCORE_WEAK;
extern "C" int FAX2_process(void *obj, void *in, void *out, int count)
	DCORE_WEAK;
extern "C" int FAX2_command(void *obj, unsigned cmd, unsigned param,
			    const struct fax2_settings *s) DCORE_WEAK;
extern "C" void FAX2_info(void *obj, struct fax2_info *i) DCORE_WEAK;
extern "C" int FAX2_t38_start(void *obj,
			      void (*tx)(void *ctx, const void *ifp),
			      void *ctx, int max_data, int local_tcf)
	DCORE_WEAK;
extern "C" void FAX2_t38_stop(void *obj) DCORE_WEAK;
extern "C" void FAX2_t38_rx(void *obj, const void *ifp) DCORE_WEAK;
extern "C" void FAX2_t38_lost(void *obj) DCORE_WEAK;

namespace dcore {

const char *const Modem::author = "D-Modem project";
const char *const Modem::product = "D-Modem";
#ifdef DMODEM_DIAG
const char *const Modem::version = DMODEM_VERSION "+diag";
#else
const char *const Modem::version = DMODEM_VERSION;
#endif

/* the DTE's characters waiting for the line or the interpreter */
static const s16 XMIT_SIZE = 4096;
/* a hang-up's stop: the samples after it */
static const u32 STOP_SAMPLES = 48;
/* the stop due after STOP_SAMPLES done anyway once the line has given no
   samples for this long: a line with no audio yet (a SIP call that
   rings without early media) would otherwise hold it until the call
   ended some other way.  Well past a frame's gap (20 ms) with jitter */
static const u32 STOP_IDLE_MS = 100;
/* a leased line's call again so long after its NO CARRIER (AT&L1) */
static const u32 LEASED_AGAIN_MS = 2000;
/* ZyXEL's call back (*G4, *G5): the call after the hang-up */
static const u32 CALLBACK_MS = 2000;
/* the escape's guard time (before, between and after the S2s) */
static const u32 ESCAPE_MS = 500;
/* after a data call that the DTE did not end: the DTE's characters
   are discarded until it sends none for this long (dte_hold()) */
static const u32 DTE_QUIET_MS = 100;
/* caller ID after the first ring listens until this long after that
   ring's end (its last pulse), or until the next ring: the FSK starts
   up to 2 s after the ring (EN 300 659-1 6.1.1, T5; GR-30: 0.5 s or
   more after it, ending 0.2 s or more before the next), then a
   message of up to 255 octets takes 2.6 s */
static const u32 CID_MS = 5000;
/* caller ID before the ring, after a line reversal (ETSI EN 300 659-1:
   the message within 3.5 s of it; BT SIN 227: within about 1 s) */
static const u32 CID_PRE_MS = 5000;
/* a ring burst: the least gap before its first pulse, when it is
   checked, its least length (first to last pulse) and pulses (four
   cycles: a 16 Hz signal's in 0.3 s); how long a ring counts in S1
   without another one (8 s: a cadence of up to 10 s, Serbia's 1 s on and
   9 off, rings in time); and, for ringing with no such gap (Egypt's 2 s
   on and 1 off, Syria's 1 and 0.5), how long after a burst's first pulse
   the next pulse starts another */
static const u32 RING_GAP_MS = 1500, RING_CHECK_MS = 2510;
/* #B3: no pulse for this long, the burst is over (a ring signal's
   cycle is 67 ms at most, 15 Hz) */
static const u32 CADENCE_GAP_MS = 100;
static const u32 RING_MIN_MS = 150;
static const u16 RING_PULSES = 4;

static const u32 RING_GONE_MS = 8010, RING_AGAIN_MS = 6000;

/* why a call ended (ATI11), by Modem::Cause */
static const char *const cause_text[] = {
#define DCORE_CAUSE_TEXT(id, words) words,
	DCORE_CAUSES(DCORE_CAUSE_TEXT)
#undef DCORE_CAUSE_TEXT
};

/* the result codes in words, by Result's number ("" for a number
   without one) */
struct ResultText {
	const char *t[static_cast<s16>(Result::Blacklisted) + 1];

	/* fills t from the list DCORE_RESULTS (dcore.h) */
	constexpr ResultText() : t{}
	{
		for (const char *&w : t)
			w = "";
#define DCORE_RESULT_TEXT(id, n, words) t[n] = words;
		DCORE_RESULTS(DCORE_RESULT_TEXT)
#undef DCORE_RESULT_TEXT
	}
	/* the words of r */
	constexpr const char *operator[](s16 r) const { return t[r]; }
};
static constexpr ResultText result_text;

/* CONNECT's number with ATV0 for a rate (Smart Link's ST56 numbers,
   D-Modem's own from 80) */
static const struct {
	u32 rate;
	u16 code;
} connect_codes[] = {
	{ 300, 9 }, { 600, 10 }, { 1200, 5 }, { 2400, 11 }, { 4800, 12 },
	{ 7200, 13 }, { 9600, 27 }, { 12000, 14 }, { 14400, 15 },
	{ 16800, 16 }, { 19200, 17 }, { 21600, 18 }, { 24000, 19 },
	{ 26400, 20 }, { 28800, 21 }, { 31200, 22 }, { 33600, 23 },
	{ 34800, 24 }, { 40000, 25 }, { 42000, 26 }, { 44000, 28 },
	{ 46000, 29 }, { 48000, 30 }, { 50000, 31 }, { 52000, 32 },
	{ 54000, 33 }, { 56000, 34 }, { 57600, 35 }, { 115200, 36 },
	{ 230400, 37 }, { 460800, 38 }, { 921600, 39 }, { 32000, 40 },
	{ 34000, 41 }, { 36000, 42 }, { 38000, 43 }, { 58000, 44 },
	{ 60000, 45 }, { 28000, 46 }, { 29333, 47 }, { 30666, 48 },
	{ 33333, 49 }, { 34666, 50 }, { 37333, 51 }, { 38666, 52 },
	{ 41333, 53 }, { 42666, 54 }, { 45333, 55 }, { 46666, 56 },
	{ 49333, 57 }, { 50666, 58 }, { 53333, 59 }, { 54666, 60 },
	{ 75, 80 }, { 25333, 81 }, { 26666, 82 }, { 57333, 83 },
	{ 58666, 84 }, { 61333, 85 }, { 62666, 86 }, { 64000, 87 },
};

/* the number CONNECT has for rate with ATV0; 1 for a rate without one */
static u16 connect_code(u32 rate)
{
	for (const auto &c : connect_codes)
		if (c.rate == rate)
			return c.code;
	return 1;
}

/* the modulation a call has: the one the pumps reported in its
   statistics, else the pump's own id, else 0 */
static s16 modulation(const struct dp_stats &st, const struct dp *dp)
{
	return st.dp ? st.dp : dp ? static_cast<s16>(dp->id) : 0;
}

/* src into dst (size octets), cut after its first ';' (which stays) */
static void copy_dial(char *dst, size_t size, const char *src)
{
	size_t i;
	for (i = 0; i + 1 < size && src[i]; i++) {
		dst[i] = src[i];
		if (src[i] == ';') {
			i++;
			break;
		}
	}
	dst[i] = '\0';
}

/*
 *    the data link layer's owner
 */

/* what the link (link.h) asks of the modem that owns it */
struct LinkOwner final : public dlink::Owner {
	/* the link's owner for m */
	explicit LinkOwner(Modem &m) : m_(m) {}

	/* the DTE's characters for the line */
	s16 read_chars(u8 *buf, s16 n) override {
		if (m_.zsec_.holds())
			return m_.zsec_out(buf, n);
		return static_cast<s16>(m_.link_chars(
			reinterpret_cast<char *>(buf), n));
	}
	/* the remote's characters for the DTE: what it took (while
	   ZyXEL's security holds the data, they are its) */
	s16 write_chars(const u8 *buf, s16 n) override {
		if (m_.zsec_.holds()) {
			for (s16 i = 0; i < n; i++)
				m_.zsec_.feed(buf[i],
					      m_.sregs_[SREG_CR_CHAR],
					      m_.sregs_[SREG_BS_CHAR]);
			return n;
		}
		if (!m_.ebcdic_data())
			return m_.put_chars(
				reinterpret_cast<const char *>(buf), n);
		/* (+DEBC's <data>: the remote's ISO 8859-1 as EBCDIC) */
		char t[256];
		s16 k = 0;
		while (k < n) {
			s16 run = std::min<s16>(n - k, sizeof(t));
			memcpy(t, buf + k, run);
			m_.ebcdic_page().out(t, run);
			s16 w = static_cast<s16>(m_.put_chars(t, run));
			k += w;
			if (w < run)
				break;
		}
		return k;
	}
	/* the link's progress as the modem's */
	void status(dlink::Status s) override {
		switch (s) {
		case dlink::Status::Detected:
			m_.update_status(Modem::ST_PACK_LINK);
			break;
		case dlink::Status::Up:
			m_.update_status(Modem::ST_EC_LINK);
			break;
		case dlink::Status::Released:
			m_.update_status(Modem::ST_EC_RELEASE);
			break;
		case dlink::Status::Error:
			m_.update_status(Modem::ST_EC_ERROR);
			break;
		}
	}
	/* the pump's transmit rate, for the link's bit timers */
	s32 tx_rate() override {
		return static_cast<s32>(m_.tx_rate());
	}
	/* what XID or MNP's LRs agreed */
	void negotiated(const dlink::Config &c) override {
		m_.negotiated(c.comp, c.v44, c.zstd, c.dict_size,
			      c.max_string, c.mnp5, c.adc, c.mnp7);
	}
	/* MNP 10's rate shifts (mnp.h) */
	u32 mnp10_mods() override { return m_.mnp10_mods(); }
	/* (see mnp10_mods()) */
	dlink::Mod mnp10_mod() override { return m_.mnp10_mod(); }
	/* (see mnp10_mods()) */
	void mnp10_line(s16 &dbm, s16 &eqm) override {
		m_.mnp10_line(dbm, eqm);
	}
	/* (see mnp10_mods()) */
	bool mnp10_shift(const dlink::Shift &s) override {
		return m_.mnp10_shift(s);
	}
	/* (see mnp10_mods()) */
	void mnp10_tx_level(s16 db) override { m_.mnp10_tx_level(db); }
	/* HST agreed in XID: the call changes to it */
	void hst(s32 bps) override { m_.hst_switch(bps); }
	/* HST's link turns the channels around: the pump follows */
	void hst_turn() override { m_.hst_turn(); }
	/* the DTE's in-band command (V.80) */
	void sync_command(dlink::SyncCommand c, u8 tx, u8 rx) override {
		m_.sync_command(c, tx, rx);
	}
	/* the DTE's characters waiting (V.80's <EM><bnum>) */
	s32 tx_buffered() override {
		return m_.xmit_count_ + static_cast<s32>(m_.esc_held_.size());
	}
	/* a line of the link's in the modem's log */
	void log(const char *line) override { m_.logf("%s\n", line); }
	/* DSVD's voice: the Host's (dsvd_voice()), else the program's
	   (Options::dsvd) */
	bool voice() override {
		return m_.host_.dsvd_voice(m_) || m_.dsvd_path_;
	}
	/* (see voice()): the program's path always opens one */
	bool voice_opens() override {
		return !m_.host_.dsvd_voice(m_) ||
			m_.host_.dsvd_voice_opens(m_);
	}
	/* (see voice()) */
	void voice_state(bool on) override {
		m_.logf("DSVD: voice channel %s\n", on ? "open" : "closed");
		if (m_.host_.dsvd_voice(m_))
			m_.host_.dsvd_voice_state(m_, on);
		else if (m_.dsvd_path_)
			m_.dsvd_path_->state(on);
	}
	/* (see voice()) */
	s16 voice_in(s16 *pcm, s16 n) override {
		if (m_.host_.dsvd_voice(m_))
			return m_.host_.dsvd_mic(m_, pcm, n);
		return m_.dsvd_path_ ? m_.dsvd_path_->mic(pcm, n) : 0;
	}
	/* (see voice()) */
	void voice_out(const s16 *pcm, s16 n) override {
		if (m_.host_.dsvd_voice(m_))
			m_.host_.dsvd_ear(m_, pcm, n);
		else if (m_.dsvd_path_)
			m_.dsvd_path_->ear(pcm, n);
	}

	/* the remote feature upgrade's end (+X2UP): one line to the DTE,
	   +X2UP: <result>,"<serial>",<features before>,<after> (the
	   records' second, as ATC8 and ATY14 show it, in decimal) */
	void usr_feature(const dlink::UsrReport &r) override {
		char line[96];
		if (r.has_records)
			snprintf(line, sizeof(line),
				 "+X2UP: %s,\"%s\",%03u,%03u",
				 dlink::usr_result_name(r.result), r.serial,
				 r.before[dlink::USR_REC_FEATURES - 1],
				 r.after[dlink::USR_REC_FEATURES - 1]);
		else
			snprintf(line, sizeof(line), "+X2UP: %s,\"%s\"",
				 dlink::usr_result_name(r.result), r.serial);
		m_.logf("%s\n", line);
		m_.crlf();
		m_.puts(line);
		m_.crlf();
	}

	Modem &m_;
};

/*
 *    the modem
 */

/* a modem on host with opt: the S-registers and the kept parameters at
   their defaults, the country (USA, or opt.country), the link layer and
   the DTE's buffer; ok() if the country could be set */
Modem::Modem(Host &host, const Options &opt)
	: host_(host), handle_(new struct modem()),
	  name_(opt.name ? opt.name : "modem"), dev_name_(opt.dev_name),
	  serial_(opt.serial),
	  srate_(opt.rate), frag_(opt.rate / 200 > 0 ? opt.rate / 200 : 1),
	  min_rate_(MODEM_MIN_RATE), max_rate_(MODEM_MAX_RATE)
{
	handle_->self = this;
	fax_detect_ = opt.fax_detect;
	dsvd_path_ = opt.dsvd;
	speaker_path_ = opt.speaker;
	cng_ = new dsp::CngDetect();
	cng_->init(srate_);
	link_owner_ = new LinkOwner(*this);
	link_ = new dlink::Link;
	xmit_ = new char[XMIT_SIZE];
	xmit_size_ = XMIT_SIZE;
	sregs_init();
	kept_init();
	fax2_reset();
	text_reset();
	if (homolog_init(MODEM_DEFAULT_COUNTRY_CODE, nullptr)) {
		log_printf(1, "err: %s: no default country\n", name_);
		return;
	}
	if (opt.country && homolog_init(-1, opt.country))
		log_printf(0, "%s: bad country name %s, using default by "
			   "code!\n", name_, opt.country);
	ring_last_ = ring_first_ = static_cast<u32>(host_.now_ms());
	setup_config();
	logf("created: %" PRId32 " Hz, %s\n", srate_, country_name().c_str());
	voice_init();
	ok_ = true;
}

/* a call that is on ends (NO CARRIER to the DTE: the Host still
   serves), then everything goes */
Modem::~Modem()
{
	conf_close();
	if (started_) {
		if (state_ != IDLE) {
			result_ = Result::NoCarrier;
			have_result_ = true;
		}
		stop_call();
	}
	if (idle_cid_)
		CID_delete(idle_cid_);
	delete[] xmit_;
	delete link_;
	delete link_owner_;
	delete[] scratch_;
	delete cng_;
	delete handle_;
}

/* the Modem behind a pump's struct modem */
Modem *Modem::of(struct modem *m)
{
	return m->self;
}

/* a debug line, after the modem's name (the caller ends it) */
void Modem::logf(const char *fmt, ...)
{
	char line[400];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	log_printf(1, "%s: %s", name_, line);
}

/* the device reports an error: only a line in the log */
void Modem::error()
{
	logf("device error\n");
}

/* the S-registers that have defaults (ATZ sets them too; the others
   keep what they have); on a wideband line the modulation is V.wb's,
   the only one that runs there */
void Modem::sregs_init()
{
	static const struct {
		unsigned char reg, val;
	} defaults[] = {
		{ SREG_ESCAPE_CHAR, '+' }, { SREG_CR_CHAR, 13 },
		{ SREG_LF_CHAR, 10 }, { SREG_BS_CHAR, 8 },
		{ SREG_DIAL_TONE_WAIT_TIME, 2 },
		{ SREG_WAIT_CARRIER_AFTER_DIAL, 60 },
		{ SREG_DIAL_PAUSE_TIME, 2 },
		{ SREG_CARRIER_DETECT_RESPONSE_TIME, 6 },
		{ SREG_CARRIER_LOSS_DISCONNECT_TIME, 7 },
		{ SREG_DTMF_DURATION, 100 }, { SREG_ESCAPE_PROMPT_DELAY, 50 },
		{ SREG_ECHO, 1 }, { SREG_QUIET, 0 }, { SREG_VERBOSE, 1 },
		{ SREG_TONE_OR_PULSE, 1 }, { SREG_FLASH_TIMER, 20 },
		{ SREG_SPEAKER_CONTROL, 1 }, { SREG_SPEAKER_VOLUME, 3 },
		{ SREG_AUTOMODE, 1 }, { SREG_DP, DP_V92 },
		{ SREG_LINE_QUALITY_CONTROL, 0 }, { SREG_X_CODE, 4 },
		{ SREG_CD, 0 }, { SREG_FLOW_CONTROL, 0 },
		{ SREG_CONNNECT_MSG_FORMAT, 0 },
		{ SREG_CONNNECT_MSG_SPEED_SRC, 0 }, { SREG_ANS_DELAY, 2 },
		{ SREG_EC, 3 }, { SREG_COMP, 3 }, { SREG_MNP_BLOCK, 3 },
		{ SREG_CONNECT_PROTOCOL, 0 },
		{ SREG_MNP10_UPGRADE, 0 }, { SREG_MNP10_LOWEST, 2 },
		{ SREG_MNP10_CELLULAR, 0 }, { SREG_MNP10_LEVEL, 0 },
		{ SREG_MNP10_START, 0 }, { SREG_MNP10_T19, 1 },
		{ SREG_MNP10, 3 }, { SREG_MNP_V42BIS, 0 },
		{ SREG_ZYX_PEER, 0 }, { SREG_ETC, 0 }, { SREG_PCM_END, 0 }, { SREG_ZYX_DES, 0 },
		{ SREG_HAYES_PROTOCOL, 0 },
		/* (0: the country's data transmit level, sreg()) */
		{ SREG_TX_LEVEL, 0 },
		/* (0: no auto-answer; 0: no fast connect; 0: its answer
		   tone 400 ms) */
		{ SREG_RINGS_TO_AUTO_ANSWER, 0 }, { SREG_FAST_CONNECT, 0 },
		{ SREG_FAST_ANS_TONE, 0 },
	};
	for (const auto &d : defaults)
		sregs_[d.reg] = d.val;
	if (wideband())
		sregs_[SREG_DP] = DP_VWB;
}

/* see dcore.h */
const national::Rules &Modem::rules() const
{
	return national::rules(homolog_ ? homolog_->name : nullptr);
}

/* see dcore.h */
u32 Modem::answer_min_ms() const
{
	return rules().answer_min_ms;
}

/* see dcore.h */
s16 Modem::sreg(u32 num) const
{
	if (num >= sizeof(sregs_))
		return -1;
	const national::Rules &r = rules();
	if (num == SREG_WAIT_CARRIER_AFTER_DIAL && r.wait_max_s &&
	    sregs_[num] > r.wait_max_s)
		return static_cast<s16>(r.wait_max_s);
	if (num == SREG_DTMF_DURATION && sregs_[num] < r.dtmf_min_ms)
		return static_cast<s16>(r.dtmf_min_ms);
	if (num == SREG_TX_LEVEL) {
		/* (the pumps send at -9 dBm0: no level above it) */
		u8 dflt = r.tx_level ? r.tx_level : 9;
		u8 v = sregs_[num] && !r.tx_level_fixed ? sregs_[num] : dflt;
		u8 lo = r.tx_level_min > 9 ? r.tx_level_min : 9;
		return static_cast<s16>(v < lo ? lo : v > 30 ? 30 : v);
	}
	return sregs_[num];
}

/* the country: the first of the table whose T.35 code is id, or whose
   name is name (when there is one), or is the same country of the ITU's
   list of tones as name (dsp/tones.h: UNITED_KINGDOM is UK), with its S8
   and S24 and its tones; else a country of that list alone, with the
   default's line settings; the Host told (Host::country()); -1 if there
   is none */
s16 Modem::homolog_init(s32 id, const char *name)
{
	const tones::Country *t = name && *name ? tones::find(name) : nullptr;
	const struct homolog_set *dflt = nullptr;
	for (const struct homolog_set *h = homolog_set; h->name; h++) {
		if (h->id == MODEM_DEFAULT_COUNTRY_CODE)
			dflt = h;
		if (h->id != id && !(name && *name &&
				     std::string_view(h->name) == name) &&
		    !(t && tones::find(h->name) == t))
			continue;
		homolog_ = h;
		tones_ = tones::find(h->name);
		tones_only_ = false;
		sregs_[SREG_DIAL_PAUSE_TIME] = h->params->DialPauseTime;
		sregs_[SREG_FLASH_TIMER] = h->params->HookFlashTime;
		host_.country(*this, h->name);
		return 0;
	}
	if (!t || !dflt)
		return -1;
	homolog_ = dflt;
	tones_ = t;
	tones_only_ = true;
	sregs_[SREG_DIAL_PAUSE_TIME] = dflt->params->DialPauseTime;
	sregs_[SREG_FLASH_TIMER] = dflt->params->HookFlashTime;
	host_.country(*this, t->name);
	return 0;
}

/* the country's name: the table's, or the ITU list's with the line
   settings' ("FIJI (USA line)") */
std::string Modem::country_name() const
{
	if (!tones_only_)
		return homolog_->name;
	return std::string(tones_->name) + " (" + homolog_->name +
		" line)";
}

/* the voice parameters' defaults (+VIP) */
void Modem::voice_init()
{
	voice_info_.comp_method = 1;
	voice_info_.sample_rate = 8000;
	voice_info_.rx_gain = 128;
	voice_info_.tx_gain = 128;
	voice_info_.dtmf_symbol = 0;
	voice_info_.tone1_freq = 933;
	voice_info_.tone2_freq = 0;
	voice_info_.tone_duration = 150;
	voice_info_.inactivity_timer = 0;
	voice_info_.silence_detect_sensitivity = 128;
	voice_info_.silence_detect_period = 50;
	voice_info_.tone_default = 100;
	voice_info_.ring_after = 50;
	voice_info_.ring_never = 10;
	voice_events_ = 0;
	vsm_scs_ = vsm_sel_ = 0;
	hash_vls_ = 0;
	usr_adpcm_ = false;
	hash_init();
}

/*
 *    the call's states
 */

/* the call's state, to the Host */
LinkState Modem::link_state() const
{
	switch (state_) {
	case DP_ESTAB:
	case EC_ESTAB:
		return LinkState::Connecting;
	case ONLINE:
	case COMMAND_ONLINE:
		return LinkState::Online;
	case EC_DISC:
	case DP_DISC:
		return LinkState::HangingUp;
	default:
		return LinkState::Idle;
	}
}

/* the call goes to state s: whether the DTE's characters are commands,
   whether they (and the remote's) flow through the link, whether the
   link still runs, and the carrier once online; nothing if it is there
   already; 0 */
s16 Modem::set_state(State s)
{
	if (state_ == static_cast<u16>(s))
		return 0;
	logf("state %u -> %u\n", state_, static_cast<u16>(s));
	state_ = s;
	switch (s) {
	case IDLE:
		command_ = true;
		data_on_ = false;
		link_->set_online(false);
		link_->stop();
		/* (+FIT's <action> 0: +FCLASS=0 once the line is free) */
		if (fit_reset_) {
			fit_reset_ = false;
			hash_voice_ = false;
			set_mode(MODEM_MODE_DATA);
		}
		break;
	case DP_ESTAB:
		command_ = false;
		data_on_ = false;
		link_->set_online(false);
		link_->stop();
		break;
	case EC_ESTAB:
		command_ = false;
		data_on_ = false;
		link_->set_online(false);
		break;
	case ONLINE:
		command_ = false;
		data_on_ = true;
		link_->set_online(true);
		carrier_ = true;
		break;
	case COMMAND_ONLINE:
		command_ = true;
		data_on_ = false;
		link_->set_online(false);
		break;
	case EC_DISC:
		link_->set_online(false);
		break;
	case DP_DISC:
		link_->set_online(false);
		link_->stop();
		break;
	}
	return 0;
}

/* the Host's hook to state, unless it is there already: the Host's
   result, the state kept only when it is 0 */
s16 Modem::set_hook(s16 state)
{
	s16 ret;
	if (hook_ == state)
		return 0;
	ret = host_.set_hook(*this, state);
	if (!ret)
		hook_ = state;
	return ret;
}

/* why the call ends, unless that is known already (only while a call
   is on) */
void Modem::set_cause(Cause c)
{
	if (stats_.call && !stats_.ended && stats_.cause == Cause::None)
		stats_.cause = c;
}

/* the call hangs up, by us (local: the pump and the link say goodbye)
   or not; the stop follows STOP_SAMPLES later, with NO CARRIER unless
   another result is due */
void Modem::hup(bool local)
{
	u32 wait = 0;

	switch (state_) {
	case DP_ESTAB:
		dialed_ = false;
		if (local)
			wait = dp_hangup();
		set_state(DP_DISC);
		break;
	case EC_ESTAB:
	case ONLINE:
	case COMMAND_ONLINE:
		if (local && (cfg_.ec || cfg_.mnp_on ||
			      link_->protocol() == dlink::Protocol::X75 ||
			      link_->protocol() == dlink::Protocol::V120)) {
			link_->disconnect();
			set_state(EC_DISC);
			/* the link's DISC on the line before the stop (V.34's
			   cleardown waits for it on its own) */
			if (link_->protocol() == dlink::Protocol::Lapm ||
			    link_->protocol() == dlink::Protocol::Mnp ||
			    link_->protocol() == dlink::Protocol::X75 ||
			    link_->protocol() == dlink::Protocol::V120)
				wait = disc_samples();
		} else
			set_state(DP_DISC);
		if (local)
			wait = std::max(wait, dp_hangup());
		carrier_ = false;
		break;
	case EC_DISC:
		if (local)
			dp_hangup();
		set_state(DP_DISC);
		return;
	default:
		return;
	}
	if (!have_result_) {
		result_ = Result::NoCarrier;
		have_result_ = true;
	}
	later(Later::Stop, std::max(STOP_SAMPLES, wait));
}

/* The samples for the link's last frame (V.42's DISC, MNP's LD, X.75's
   DISC) to go out on the line after our hangup: 128 bits at the
   transmit rate (the frame, its flags and the bit stuffing), and 50 ms
   for the pump's own delay.  Without it, the stop came 6 ms after the
   hangup, and the remote modem saw only the carrier go (issue #294). */
u32 Modem::disc_samples() const
{
	u64 bps = tx_rate_ ? tx_rate_ : 300;
	return static_cast<u32>(128 * static_cast<u64>(srate_) / bps +
				srate_ / 20);
}

/* the pump told the local side hangs up: the samples it may still need
   (V.34's cleardown), 0 when none; it ends sooner with DPSTAT_ERROR */
u32 Modem::dp_hangup()
{
	struct dp *dp = dp_;
	if (!dp || !dp->op->hangup || run_ != Run::Dp)
		return 0;
	int ms = dp->op->hangup(dp);
	if (ms <= 0)
		return 0;
	logf("the pump ends the call (up to %d ms)\n", ms);
	return static_cast<u32>(static_cast<s64>(ms) * srate_ / 1000);
}

/* the line starts: its samples counted from 0, the Host's start();
   0, or the Host's error */
s16 Modem::do_start()
{
	s16 ret;
	count_ = 0;
	ret = host_.start(*this);
	if (!ret)
		started_ = true;
	return ret;
}

/* a call starts (dialled or answered, its first pump there or due): its
   statistics anew, the link set up, off hook, the line started (with
   keep_line, the voice call's line held off hook goes on as it is); -1
   if any of it fails, the call then stopped with NO CARRIER */
s16 Modem::start_call(bool keep_line)
{
	auto fail = [this](const char *what) {
		log_printf(1, "err: %s: %s\n", name_, what);
		result_ = Result::NoCarrier;
		have_result_ = true;
		stop_call();
		return -1;
	};

	if (started_ && !keep_line && stop_call())
		return -1;
	have_result_ = false;
	svd_ = false;
	line_cause_ = 0;
	stats_ = CallStats();
	stats_.call = true;
	/* V.cvm: +CVM's settings kept, this call's figures cleared */
	{
		struct dp_vcvm v = {};
		v.modes = vcvm_.modes;
		v.rate = vcvm_.rate;
		v.report = vcvm_.report;
		vcvm_ = v;
		vcvm_refresh();
	}
	stats_.fax = mode_ == MODEM_MODE_FAX;
	stats_.caller = caller_;
	stats_.start = static_cast<u32>(host_.now_ms());
#ifdef DMODEM_DIAG
	stats_.train_peak = -99;
#endif
	dsp::zero(dp_stats_);
	setup_config();
	set_state(DP_ESTAB);
	/* ATM1 on now; ATM3 on now for an answer, for a call we dial
	   when its number is dialled (MDMPRM_DIAL_DONE) */
	if (sregs_[SREG_SPEAKER_CONTROL] == 1 ||
	    (sregs_[SREG_SPEAKER_CONTROL] == 3 && !caller_))
		set_speaker(sregs_[SREG_SPEAKER_VOLUME]);
	/* (loop 3 keeps the line as it is: the pump hears itself) */
	if (!loop3_ && set_hook(MODEM_HOOK_OFF))
		return fail("cannot go off hook");
	test_.reset();
	test_end_ms_ = 0;
	test_reply_ = false;
	loop3_buf_.clear();
	sim_.reset();
	sim_on_ = false;
	xmit_head_ = xmit_tail_ = xmit_count_ = 0;
	esc_held_.clear();
	command_ = false;
	dcr_ = dcr_create();
	dp_runtime_ = dp_runtime_create(handle());
	if (!dcr_ || !dp_runtime_)
		return fail("no memory for the call");
	if (line_law_)
		dp_runtime_set_law(dp_runtime_, line_law_);
	if (DCORE_HAS(dp_runtime_set_analog))
		dp_runtime_set_analog(dp_runtime_, host_.analog_line(*this));
	if (link_init())
		return fail("cannot set up the link");
	sregs_[SREG_RING_COUNTER] = 0;
	ring_count_ = 0;
	event_ = new_event_ = 0;
	timer_on_ = false;
	escape_count_ = 0;
	link_req_ = 0;
	shift_ = ShiftPhase::None;
	shift_cap_ = 0;
	tx_gain_ = 1;
	level_gain_ = powf(10, -static_cast<f32>(
				   sreg(SREG_TX_LEVEL) - 9) / 20);
	rx_pow_ = 0;
	/* ETC's transmit filter (S116 bit 5): +EF's set at our rate */
	etc_tx_ = (sregs_[SREG_ETC] & 0x20) && !wideband();
	if (etc_tx_)
		etc_filter_.start(static_cast<int>(kept("+EF")[0]), srate_);
	/* the landline side (S116 bit 4, ETC not on yet): its listening
	   for an ETC caller's 1500 Hz in the call's first 10 s, and its
	   transmit level 6.6 dB under ours (the firmware's gains for
	   ETC_LAND's attenuation of 20, 0x0CCD, and its default 13,
	   0x1B35) */
	etc_peer_ = false;
	etc_listen_ = !caller_ && (sregs_[SREG_ETC] & 0x10) &&
		!(sregs_[SREG_ETC] & 7) && !wideband() ? 10 * srate_ : 0;
	if (etc_listen_)
		etc_det_.start(srate_);
	if ((sregs_[SREG_ETC] & 0x10) && !wideband())
		tx_gain_ = 3277.0f / 6965;
	if (!(keep_line && started_) && do_start())
		return fail("the line does not start");
	return 0;
}

/* the call (or caller ID, or voice) ends: whatever runs goes, on hook,
   the statistics closed, command state, idle, and the result due
   reported; whether the line still runs (the Host could not stop it).
   After the carrier of V.80's Synchronous Access Mode (sync_hold_),
   the line stays off hook, held as voice_held_ holds it, unless the
   DTE or the line ended the call */
s16 Modem::stop_call()
{
	const bool was_caller = caller_;
	/* the DTE in data mode, and the call not ended by it (ATH, DTR,
	   ATZ, a character while the call came up, V.80's <EM><eot>) */
	const bool line_ended = data_on_ && !command_ &&
		(mode_ == MODEM_MODE_DATA || mode_ == MODEM_MODE_FAX) &&
		stats_.cause != Cause::LocalHangup &&
		stats_.cause != Cause::DtrOff &&
		stats_.cause != Cause::DteReset &&
		stats_.cause != Cause::AnyKey;
	const bool data_mode = mode_ == MODEM_MODE_DATA;
	bool hold = sync_hold_ && started_ &&
		stats_.cause != Cause::LineDropped &&
		stats_.cause != Cause::DtrOff &&
		stats_.cause != Cause::DteReset;
	sync_hold_ = false;
	run_ = Run::None;
	later_ = Later::None;
	test_.reset();
	test_end_ms_ = 0;
	test_reply_ = false;
	test_cmd_ = false;
	loop3_ = false;
	loop3_buf_.clear();
	sim_on_ = false;
	zsec_.stop();
	if (!callback_.empty())
		callback_at_ms_ = host_.now_ms() + CALLBACK_MS;
	if (started_ && !hold) {
		if (host_.stop(*this))
			log_printf(1, "err: %s: the line does not stop\n",
				   name_);
		else
			started_ = false;
	}
	if (hold)
		logf("v80: the carrier is gone, the line held off hook\n");
	else
		set_hook(MODEM_HOOK_ON);
	if (sregs_[SREG_SPEAKER_CONTROL] & 1)
		set_speaker(0);
	caller_ = false;
	dialed_ = false;
	voice_held_ = false;
	dial_rest_[0] = '\0';
	/* an adaptive answer from fax mode that found out nothing: back in
	   fax mode */
	if (adapt_ == Adapt::Fax || z6_data_)
		set_mode(MODEM_MODE_FAX);
	adapt_ = Adapt::Off;
	z6_data_ = false;
	/* a leased line's call that the line ended (not ATH, DTR, ATZ):
	   started again by itself in 2 s (poll()) */
	if (leased_role_ != Leased::None && sregs_[SREG_LEASED] &&
	    stats_.cause != Cause::LocalHangup &&
	    stats_.cause != Cause::AnyKey && stats_.cause != Cause::DteReset &&
	    stats_.cause != Cause::DtrOff)
		leased_at_ms_ = host_.now_ms() + LEASED_AGAIN_MS;
	if (stats_.call && !stats_.ended) {
		const char *dp = stats_.connected ? dp_name(stats_.dp) :
			nullptr;
		if (stats_.cause == Cause::None)
			stats_.cause = Cause::NoCarrier;
		/* the national rules: the time on hook from now; the call
		   to the number successful, or not (a call that the DTE
		   stopped is not counted) */
		onhook_ms_ = host_.now_ms();
		onhook_after_in_ = !was_caller;
		last_cause_ = line_cause_ ? line_cause_ :
			stats_.connected && stats_.cause == Cause::NoCarrier ?
			static_cast<u8>(q850::NORMAL_UNSPECIFIED) :
			q850_of(stats_.cause);
		if (was_caller && !attempt_number_.empty()) {
			if (stats_.connected)
				attempts_.succeeded(attempt_number_);
			else if (stats_.cause != Cause::LocalHangup &&
				 stats_.cause != Cause::AnyKey &&
				 stats_.cause != Cause::DteReset &&
				 stats_.cause != Cause::DtrOff)
				attempts_.failed(attempt_number_, onhook_ms_,
						 rules());
		}
		attempt_number_.clear();
		stats_.ended = true;
		stats_.end = static_cast<u32>(host_.now_ms());
		stats_.tx1 = tx_rate_;
		stats_.rx1 = rx_rate_;
		logf("call over: %s, %" PRIu32 "/%" PRIu32 " bit/s, %" PRIu32
		     " ms, %s\n",
		     stats_.fax ? "fax" : dp ? dp : "no connection",
		     stats_.tx1, stats_.rx1, stats_.end - stats_.start,
		     cause_text[static_cast<s16>(stats_.cause)]);
	}
	/* data that did not go out is no command; nor is what the DTE
	   still sends (dte_hold()) */
	if (line_ended)
		dte_hold(data_mode);
	if (!command_)
		xmit_head_ = xmit_tail_ = xmit_count_ = 0;
	esc_held_.clear();
	command_ = true;
	commands_due_ = false;
	link_->exit();
	if (dp_) {
		struct dp *dp = dp_;
		dp_ = nullptr;
		dp->op->destroy(dp);
	}
	/* (the fax engine first: its V.34 pump clears the runtime's PCM
	   flag when it is freed) */
	fax_engine_delete();
	if (dp_runtime_) {
		dp_runtime_delete(dp_runtime_);
		dp_runtime_ = nullptr;
	}
	if (dcr_) {
		dcr_delete(dcr_);
		dcr_ = nullptr;
	}
	if (cid_) {
		cid_keep(cid_);
		CID_delete(cid_);
		cid_ = nullptr;
	}
	cid_ring_ = false;
	if (voice_) {
		VOICE_delete(voice_);
		voice_ = nullptr;
	}
	voice_unroute();
	t38_ = false;
	set_state(IDLE);
	voice_held_ = hold;
	if (have_result_) {
		have_result_ = false;
		report(result_);
	}
	count_ = 0;
	return started_;
}

/* A data call or a fax data phase ends, and the DTE did not end it.
   The DTE can still send data that it wrote before it saw the result
   (for example, a server that echoes the remote's last characters).
   If the DTE was busy (data waits in the buffer, or the DTE sent data
   within DTE_QUIET_MS; with output, also data to the DTE), this
   discards the buffer and the DTE's characters from now until the DTE
   sends none for DTE_QUIET_MS.  Thus they are not commands.  A DTE
   that was quiet is not affected.  Returns true if it discards */
bool Modem::dte_hold(bool output)
{
	u64 now = host_.now_ms();
	u64 last = dte_in_ms_;
	if (output && dte_out_ms_ > last)
		last = dte_out_ms_;
	bool busy = xmit_count_ > 0 || !esc_held_.empty() ||
		(last && now - last < DTE_QUIET_MS);
	if (!busy)
		return false;
	if (!dte_discard_)
		logf("the call ended in data mode: the DTE's characters "
		     "are discarded until it is quiet for %" PRIu32 " ms\n",
		     DTE_QUIET_MS);
	dte_discard_ = true;
	dte_dropped_ += static_cast<u32>(xmit_count_ + esc_held_.size());
	dte_in_ms_ = now;
	xmit_head_ = xmit_tail_ = xmit_count_ = 0;
	esc_held_.clear();
	return true;
}

/* what to do once samples more of the line's samples have gone through,
   in place of what was due; due after 0 samples, it is done at once */
void Modem::later(Later what, u32 samples)
{
	later_ = what;
	later_at_ = count_ + samples;
	if (samples || what == Later::None)
		return;
	later_ = Later::None;
	switch (what) {
	case Later::Stop:
		stop_call();
		break;
	case Later::ChangeDp:
		change_dp();
		break;
	case Later::CallerIdStop:
		cid_stop();
		break;
	case Later::None:
		break;
	}
}

/*
 *    the link layer
 */

/* the link's configuration for this call (our side's: caller_) from
   +ES, S104 and S105, nothing in use yet (+ES=6, or 8 answering: V.80
   Synchronous Access Mode instead of error correction); and whether the
   pumps may skip V.42's detection phase (qc_lapm) */
void Modem::setup_config()
{
	/* (the O dial modifier: Microcom's \N2, MNP reliable, on this
	   call: our \N5, +ES=4,4,6) */
	static const u32 es_mnp[3] = { 4, 4, 6 };
	const u32 *es = caller_ && dial_mods_.reliable ? es_mnp : kept("+ES");
	u16 comp = sregs_[SREG_COMP];
	Cfg c = {};

	if (caller_) {
		u32 rqst = es[0], fbk = es[1];
		c.ec_detector = true;
		switch (rqst) {
		case 2:
			c.ec = true;
			c.ec_detector = false;
			c.mnp = fbk != 3;
			break;
		case 3:
			c.ec = true;
			c.mnp = fbk != 3;
			break;
		case 4:
			c.mnp = true;
			c.mnp_first = true;
			break;
		default:
			break;
		}
		if (c.ec && fbk == 4) {
			c.ec = false;
			c.mnp = true;
			c.mnp_first = true;
		}
		c.required = (c.ec || c.mnp) && fbk >= 2;
	} else {
		u32 fbk = es[2];
		c.ec = fbk >= 2 && fbk != 6;
		c.mnp = fbk >= 2 && fbk != 5;
		c.required = fbk >= 4 && fbk <= 6;
		c.ec_detector = true;
	}
	c.sync = caller_ ? es[0] == 6 : es[2] == 8;
	if (c.sync) {
		c.ec = c.mnp = c.mnp_first = c.required = false;
		c.ec_detector = false;
	}
	c.mnp_info = 64 * (1 + (sregs_[SREG_MNP_BLOCK] & 3));
	c.tx_win = c.rx_win = dlink::LAPM_MAX_WIN;
	c.tx_info = c.rx_info = dlink::LAPM_MAX_INFO;
	/* ETC (S116): V.42's N401 64 octets, as the firmware presets it
	   in its XID (512 bits, not 1024) */
	if (sregs_[SREG_ETC])
		c.tx_info = c.rx_info = 64;
	/* V.42bis with LAPM (XID) or with MNP (its LR: docs/proprietary/mnp/mnp5.md) */
	c.comp = (c.ec || c.mnp) && (comp & 2) ? 3 : 0;
	c.mnp5 = c.mnp && (comp & 1);
	/* MNP 7 offered with MNP 5 (parameter 9 0x03, as the QX/12K's
	   default "ALL": docs/proprietary/mnp/mnp7.md) */
	c.mnp7 = c.mnp5;
	c.dict_size = dlink::V42BIS_MAX_CODEWORDS;
	c.max_string = dlink::V42BIS_MAX_STRING;
	c.v44 = false;
	c.zstd = false;
	c.mnp_on = false;
	cfg_ = c;
	hst_bps_ = 0;
	hst_turns_ = 0;
	dsp_info_.qc_lapm = c.ec && c.ec_detector;
}

/* +DS's and +DS44's <direction> (0 to 3, the DTE's: bit 0 what it
   sends) as the link's directions (Config::comp: bit 0 what we
   receive) */
s16 Modem::dte_dirs(u32 direction)
{
	return static_cast<s16>((direction & 1) << 1 | (direction >> 1 & 1));
}

/* what <compression_negotiation> 1 asked for (+DS: compression in its
   directions; +DS44: V.44, or zstd in its place, in its) is what the
   link agreed; logged if not */
bool Modem::link_compression_ok()
{
	s16 agreed = cfg_.comp;
	bool v44 = cfg_.v44 || cfg_.zstd;
	if ((comp_need42_ & ~agreed) == 0 &&
	    (!comp_need44_ || (v44 && (comp_need44_ & ~agreed) == 0)))
		return true;
	logf("compression not agreed as +DS/+DS44 ask: compression %d%s, "
	     "wanted %d (+DS), %d (+DS44): hanging up\n", agreed,
	     cfg_.zstd ? " (zstd)" : cfg_.v44 ? " (V.44)" : "", comp_need42_,
	     comp_need44_);
	return false;
}

/* the link set up for the call as configured; -1 if it cannot be */
s16 Modem::link_init()
{
	dlink::Config c;
	/* the pumps' bits framed (V.42, MNP, characters) unless the call
	   is synchronous */
	if (DCORE_HAS(dp_runtime_set_framed) && dp_runtime_)
		dp_runtime_set_framed(dp_runtime_, !cfg_.sync);
	c.ec = cfg_.ec;
	c.detect = cfg_.ec_detector;
	c.mnp = cfg_.mnp;
	c.mnp_first = cfg_.mnp_first;
	c.required = cfg_.required;
	c.mnp_info = cfg_.mnp_info;
	c.mnp5 = cfg_.mnp5;
	c.mnp7 = cfg_.mnp7;
	c.mnp_v42_offer = sregs_[SREG_MNP_V42BIS] != 0;
	c.tx_win = cfg_.tx_win;
	c.rx_win = cfg_.rx_win;
	c.tx_info = cfg_.tx_info;
	/* ETC (S116): T401 3 s, as 3Com's firmware sets it (data 0xBCE3:
	   30 ticks of 100 ms, in place of 1.5 to 5 s by the rate) */
	if (sregs_[SREG_ETC])
		c.t401_s = 3;
	c.rx_info = cfg_.rx_info;
	/* +DS (V.42bis) and +DS44 (V.44): their <direction> from the
	   DTE's side (bit 0 what it sends: our encoder, Config::comp's bit
	   1), within %C's; their largest parameters, within ours (V.44's
	   the smaller of each pair: both directions alike); zstd in the
	   directions either has.  <compression_negotiation> 1: the call
	   ends when the link comes up without them (link_compression_ok()) */
	const u32 *ds = kept("+DS"), *ds44 = kept("+DS44");
	c.comp42 = static_cast<s16>(cfg_.comp & dte_dirs(ds[0]));
	c.comp44 = static_cast<s16>(cfg_.comp & dte_dirs(ds44[0]));
	c.comp = static_cast<s16>(c.comp42 | c.comp44);
	c.v44 = c.comp44 != 0;
	c.dict_size = std::min<s32>(cfg_.dict_size, static_cast<s32>(ds[2]));
	c.max_string = std::min<s32>(cfg_.max_string, static_cast<s32>(ds[3]));
	c.v44_codewords = std::min<s32>({ dlink::V44_MAX_CODEWORDS,
		static_cast<s32>(ds44[3]), static_cast<s32>(ds44[4]) });
	c.v44_max_string = std::min<s32>({ dlink::V44_MAX_STRING,
		static_cast<s32>(ds44[5]), static_cast<s32>(ds44[6]) });
	c.v44_history = std::min<s32>({ dlink::V44_MAX_HISTORY,
		static_cast<s32>(ds44[7]), static_cast<s32>(ds44[8]) });
	comp_need42_ = ds[1] ? c.comp42 : 0;
	comp_need44_ = ds44[1] ? c.comp44 : 0;
	/* +DSZ: zstd offered, with its dictionary */
	const u32 *dsz = kept("+DSZ");
	c.zstd = c.ec && c.comp && dsz[0];
	c.zstd_dict = dsz[1] ? dlink::ZSTD_DICT_ID : 0;
	c.sync = cfg_.sync;
	c.hst = hst_offer();
	/* S46: the Hayes private sets in XID, and ADC with them */
	c.hayes = c.ec ? static_cast<u8>(sregs_[SREG_HAYES_PROTOCOL]) : 0;
	/* +X2UP: the remote feature upgrade, with LAPM */
	c.usr_feature = static_cast<dlink::UsrMode>(kept("+X2UP")[0]);
	c.usr_enable = static_cast<u8>(kept("+X2UP")[1]);
	c.usr_disable = static_cast<u8>(kept("+X2UP")[2]);
	/* MNP 10 (S113: bit 0 the offer, bit 1 parameter 0xC0, bit 2 the
	   long LR; -K, -Q, )M, @M, :T19): with MNP, not synchronous;
	   the D-Modem extension's top rate +MS's */
	c.mnp10 = cfg_.mnp && !cfg_.sync && (sregs_[SREG_MNP10] & 1) &&
		!clear_channel() && !relay_channel();
	c.mnp10_ext = (sregs_[SREG_MNP10] & 2) != 0;
	c.mnp10_long = (sregs_[SREG_MNP10] & 4) != 0;
	c.mnp10_upgrade = sregs_[SREG_MNP10_UPGRADE] != 0;
	c.mnp10_lowest = static_cast<s16>(sregs_[SREG_MNP10_LOWEST]);
	c.mnp10_cellular = sregs_[SREG_MNP10_CELLULAR] != 0 ||
		(caller_ && dial_mods_.cell);
	c.mnp10_level = caller_ && dial_mods_.level >= 0 ?
		dial_mods_.level :
		static_cast<s16>(sregs_[SREG_MNP10_LEVEL]);
	c.mnp10_t19 = sregs_[SREG_MNP10_T19] != 0;
	c.mnp10_top = max_rate_ ? static_cast<s32>(max_rate_) : 33600;
	v110_ = false;
	/* +B2: on a clear channel (an ISDN B-channel) X.75 or PPP in place
	   of the modem's link layer */
	if (clear_channel()) {
		const u32 b2 = kept("+B2")[0];
		c.b2 = b2 == 0 ? dlink::B2::X75 : b2 == 5 ? dlink::B2::Ppp :
			b2 == 9 ? dlink::B2::V120 : dlink::B2::Modem;
		/* S102 and ATCK: ZyXEL's encryption on X.75 and V.120 */
		c.zdes = static_cast<u8>(sregs_[SREG_ZYX_DES]);
		memcpy(c.zkey, zkey_, sizeof(c.zkey));
	}
	if (c.sync) {
		/* +ESA: <trans_idle>, <framed_idle>, <framed_un_ov>,
		   <hd_auto>, <crc_type>, <nrzi_en>, <syn1>, <syn2>; +ITF's
		   <report_period>; +IFC's DC1/DC3 flow control */
		const u32 *esa = kept("+ESA"), *itf = kept("+ITF");
		const u32 *ifc = kept("+IFC");
		c.sync_cfg.framed_idle = static_cast<s16>(esa[1]);
		c.sync_cfg.framed_un_ov = static_cast<s16>(esa[2]);
		c.sync_cfg.crc = static_cast<s16>(esa[4]);
		c.sync_cfg.trans_idle = static_cast<s16>(esa[0]);
		c.sync_cfg.syn1 = static_cast<u8>(esa[6]);
		c.sync_cfg.syn2 = static_cast<u8>(esa[7]);
		c.sync_cfg.report_period = static_cast<s16>(itf[2]);
		c.sync_cfg.dc_flow = ifc[0] == 1;
		c.sync_cfg.shield_dc = ifc[1] == 1;
	}
	return link_->init(link_owner_, caller_, c);
}

/* HST's offer in XID (dlink::Config::hst) for +MS=HST with V.42: the
   forward rates +MS allows (bit 2 4800 bit/s up to bit 7 16800), else
   0 (the HST pump at once, with its own start-up) */
u8 Modem::hst_offer() const
{
	static const s32 rates[] = { 4800, 7200, 9600, 12000, 14400, 16800 };
	u8 m = 0;

	if (sregs_[SREG_DP] != DP_HST || !cfg_.ec || cfg_.sync ||
	    clear_channel() || relay_channel())
		return 0;
	for (s16 i = 0; i < 6; i++)
		if (rates[i] >= static_cast<s32>(min_rate_) &&
		    (!max_rate_ || rates[i] <= static_cast<s32>(max_rate_)))
			m = static_cast<u8>(m | 4 << i);
	return m;
}

/* (see dcore.h): the HST pump in V.22bis's place after 50 ms of the
   link's flags (the Courier's own pause after its DM, and room for
   the line's delay); its connect starts the link again */
void Modem::hst_switch(s32 bps)
{
	logf("HST: offered both ways in XID, %" PRId32 " bit/s to start\n",
	     bps);
	hst_bps_ = bps;
	dp_requested_ = DP_HST;
	later(Later::ChangeDp, static_cast<u32>(srate_) * 50 / 1000);
}

/*
 *    MNP 10's rate shifts: the pumps' side (dlink's mnp.h)
 */

/* the 25 s an MNP 10 start-up has (its retrain the same); the caller's
   start after the answerer's */
static const u32 SHIFT_TRAIN_MS = 25000;
static const u32 SHIFT_CALLER_MS = 600;

/* MNP 10's modulations and the pumps that run them */
static const struct {
	dlink::Mod mod;
	u32 dp;
	bool leased;    /* a 4-wire leased line's alone */
} k_m10_pumps[] = {
	{ dlink::Mod::V92, DP_V92, false }, { dlink::Mod::V90, DP_V90, false },
	{ dlink::Mod::K56, DP_K56, false }, { dlink::Mod::X2, DP_X2, false },
	{ dlink::Mod::V34, DP_V34, false }, { dlink::Mod::VFC, DP_VFC, false },
	{ dlink::Mod::V32T, DP_V32TERBO, false },
	{ dlink::Mod::V32B, DP_V32BIS, false },
	{ dlink::Mod::V26T, DP_V26TER, false },
	{ dlink::Mod::V22B, DP_V22BIS, false },
	{ dlink::Mod::V22, DP_V22, false }, { dlink::Mod::B212, DP_B212, false },
	{ dlink::Mod::V23, DP_V23, false }, { dlink::Mod::V21, DP_V21, false },
	{ dlink::Mod::B103, DP_B103, false },
	{ dlink::Mod::V33, DP_V33, true }, { dlink::Mod::V29, DP_V29, true },
	{ dlink::Mod::V27T, DP_V27TER, true }, { dlink::Mod::V26, DP_V26, true },
	{ dlink::Mod::B208, DP_B208, true }, { dlink::Mod::B201, DP_B201, true },
	{ dlink::Mod::B202, DP_B202, true },
};

/* pumps the V.8 pump starts (driver DP_V8) */
static bool v8_started(u32 id)
{
	return id == DP_V34 || id == DP_V90 || id == DP_V92;
}

/* the PCM pumps (their rates their own) */
static bool pcm_dp(u32 id)
{
	return id == DP_V90 || id == DP_V92 || id == DP_K56 || id == DP_X2;
}

/* the pumps registered for each of MNP 10's modulations on this line:
   the PCM ones only while a PCM pump runs (a PCM call's server side is
   on a digital line, which the others cannot change to); a 4-wire
   leased line's own only on one.  HST is not one: its start-up is
   V.22bis's and its link HST's (hst_switch()) */
u32 Modem::mnp10_mods() const
{
	const u32 cur = static_cast<u32>(modulation(dp_stats_, dp_));
	u32 m = 0;
	for (const auto &p : k_m10_pumps) {
		if (p.leased && !four_wire())
			continue;
		if (pcm_dp(p.dp) && p.dp != cur)
			continue;
		u32 drv = v8_started(p.dp) ? static_cast<u32>(DP_V8) : p.dp;
		if (!dp_registered(drv) ||
		    (drv == DP_V8 && !dp_registered(p.dp)))
			continue;
		m |= 1u << static_cast<u32>(p.mod);
	}
	return m;
}

/* the modulation running, as MNP 10's (V.32 is V.32bis's rung) */
dlink::Mod Modem::mnp10_mod() const
{
	u32 cur = static_cast<u32>(modulation(dp_stats_, dp_));
	if (cur == DP_V32)
		cur = DP_V32BIS;
	for (const auto &p : k_m10_pumps)
		if (p.dp == cur)
			return p.mod;
	return dlink::Mod::Count;
}

/* the receiver's level (dBm0 from the line's power: 0 dBm0 is a sine of
   16024 RMS) and its eye quality, from the pump's SNR: the mean
   squared error as 1024ths of the signal (-1 with no SNR) */
void Modem::mnp10_line(s16 &dbm, s16 &eqm) const
{
	dbm = rx_pow_ > 0 ? static_cast<s16>(lroundf(10 * log10f(
		rx_pow_ / (16024.0f * 16024.0f)))) : -99;
	eqm = -1;
	if (dp_ && (dp_stats_.have & DP_STATS_SNR))
		eqm = static_cast<s16>(std::min(255.0f, roundf(1024 *
			powf(10, -dp_stats_.snr / 10))));
}

/* the cellular transmit level: db below the nominal */
void Modem::mnp10_tx_level(s16 db)
{
	tx_gain_ = powf(10, -static_cast<f32>(db) / 20);
	logf("MNP 10: transmit level %d dB down\n", db);
}

/* a rate shift's change of the pumps: the rate as the pumps' cap; in
   the pump (V.32bis, V.32terbo, V.34) a retrain or V.34's rate
   renegotiation, which only the side that asked starts (the other's
   pump follows the remote's); else the pump goes, and after the
   silence the new one starts in the call's roles (shift_tick()).
   False if the modulation has no pump here */
bool Modem::mnp10_shift(const dlink::Shift &s)
{
	u32 id = 0;
	for (const auto &p : k_m10_pumps)
		if (p.mod == s.mod)
			id = p.dp;
	if (!id || !(mnp10_mods() & (1u << static_cast<u32>(s.mod))) ||
	    run_ != Run::Dp ||
	    (!dp_ && s.kind != dlink::ShiftKind::Restart)) {
		logf("MNP 10: no pump for the shift\n");
		return false;
	}
	/* (V.34 and PCM pick their own rate going up: no cap, as their
	   renegotiations cannot rise past their start-up's) */
	const bool autor = s.mod == dlink::Mod::V34 ||
		pcm_dp(id);
	shift_cap_ = static_cast<u32>(s.rate) >= 56000 || (autor && s.up) ?
		0 : static_cast<u32>(s.rate);
	if (s.kind != dlink::ShiftKind::Restart) {
		shift_ = ShiftPhase::InPump;
		shift_mark_ = rate_sets_;
		shift_end_ = count_ + static_cast<u32>(
			static_cast<u64>(SHIFT_TRAIN_MS) * srate_ / 1000);
		if (s.lead)
			link_req_ = s.kind == dlink::ShiftKind::Reneg ? 2 : 1;
		logf("MNP 10: %s to %" PRId32 " bit/s%s\n",
		     s.kind == dlink::ShiftKind::Reneg ? "rate renegotiation" :
		     "retrain", s.rate, s.lead ? "" : " (the remote's)");
		return true;
	}
	/* the silence: S10/8 + 3 s, then 250 ms with the transmitter on
	   (the caller 600 ms more, the answerer's pump listening first) */
	u32 ms = (sregs_[SREG_CARRIER_LOSS_DISCONNECT_TIME] / 8 + 3) * 1000 +
		250 + (caller_ ? SHIFT_CALLER_MS : 0);
	/* the pump's last bits on the line first (the receiver's delay,
	   a character or two more): 100 ms and 20 bits' time */
	const u32 drain = 100 + 20000 / std::max<u32>(tx_rate_, 300);
	shift_dp_ = id;
	shift_ = ShiftPhase::Quiet;
	shift_drop_ = count_ + static_cast<u32>(static_cast<u64>(drain) *
						srate_ / 1000);
	shift_end_ = shift_drop_ + static_cast<u32>(static_cast<u64>(ms) *
						    srate_ / 1000);
	/* (the pump goes in shift_tick(): this is called from within its
	   process()) */
	logf("MNP 10: the pump goes, pump %u in %u ms\n", id, ms);
	return true;
}

/* the new pump of a shift's start-up: the answerer's with the answer
   tone sent (its handshake's next step; V.8's pumps send ANSam
   again), the caller's as at a call's start */
void Modem::shift_pump()
{
	const u32 id = shift_dp_;
	const u32 drv = v8_started(id) ? static_cast<u32>(DP_V8) : id;
	if (DCORE_HAS(dp_runtime_set_restart) && dp_runtime_)
		dp_runtime_set_restart(dp_runtime_, !caller_ && drv != DP_V8);
	const DpDriver *d = dp_driver(drv);
	struct dp *dp = nullptr;
	if (d && d->op)
		dp = d->op->create(handle(), static_cast<enum DP_ID>(id),
				   caller_, srate_, frag_, d->op);
	dsp::zero(dp_stats_);
	if (!dp) {
		log_printf(1, "err: %s: cannot create pump %u\n", name_, id);
		shift_end(false);
		return;
	}
	logf("MNP 10: pump %u (driver %u) starts, %s\n", id, drv,
	     caller_ ? "caller" : "answerer");
	dp_ = dp;
	shift_ = ShiftPhase::Training;
	shift_end_ = count_ + static_cast<u32>(
		static_cast<u64>(SHIFT_TRAIN_MS) * srate_ / 1000);
}

/* the shift's timers, with the line's samples: the silence's end, the
   pump's limit (25 s); a retrain is over once the pump set both its
   rates again */
void Modem::shift_tick()
{
	if (shift_ == ShiftPhase::None)
		return;
	const bool due = static_cast<s32>(count_ - shift_end_) >= 0;
	switch (shift_) {
	case ShiftPhase::InPump:
		if (rate_sets_ - shift_mark_ >= 2)
			shift_end(true);
		else if (due)
			shift_end(rate_sets_ != shift_mark_);
		break;
	case ShiftPhase::Quiet:
		if (dp_ && static_cast<s32>(count_ - shift_drop_) >= 0) {
			struct dp *old = dp_;
			dp_ = nullptr;
			old->op->destroy(old);
		}
		if (due)
			shift_pump();
		break;
	case ShiftPhase::Training:
		if (due) {
			logf("MNP 10: no connection in %u s\n",
			     SHIFT_TRAIN_MS / 1000);
			shift_end(false);
		}
		break;
	case ShiftPhase::None:
		break;
	}
}

/* the shift over (ok, the pump connected): the link told.  A failed
   start-up's pump goes (the link may shift again, to another); with
   no pump left and no shift, the call ends */
void Modem::shift_end(bool ok)
{
	const ShiftPhase was = shift_;
	shift_ = ShiftPhase::None;
	if (was == ShiftPhase::None)
		return;
	logf("MNP 10: shift %s, %u/%u bit/s\n", ok ? "done" : "failed",
	     tx_rate_, rx_rate_);
	if (!ok && was != ShiftPhase::InPump && dp_) {
		struct dp *old = dp_;
		dp_ = nullptr;
		old->op->destroy(old);
	}
	if (ok && was != ShiftPhase::InPump)
		stats_.dp = static_cast<s16>(modulation(dp_stats_, dp_));
	link_->shift_done(ok);
	if (!dp_ && shift_ == ShiftPhase::None) {
		logf("MNP 10: no pump after the shift\n");
		update_status(ST_DP_ERROR);
	}
}

/* what XID or MNP's LRs agreed: the call's compression */
void Modem::negotiated(s16 comp, bool v44, bool zstd, s32 dict_size,
		       s32 max_string, bool mnp5, bool adc, bool mnp7)
{
	cfg_.comp = comp;
	cfg_.adc = adc;
	cfg_.v44 = v44;
	cfg_.zstd = zstd;
	cfg_.dict_size = dict_size;
	cfg_.max_string = max_string;
	cfg_.mnp5 = mnp5;
	cfg_.mnp7 = mnp7;
	logf("negotiated: compression %d%s, %" PRId32 " codewords, strings of %"
	     PRId32 "%s\n",
	     comp, adc ? " (ADC)" : zstd ? " (zstd)" : v44 ? " (V.44)" : "",
	     dict_size,
	     max_string,
	     mnp7 ? ", MNP 7" : mnp5 ? ", MNP 5" : "");
}

/* the call's modulation (dcore.h): the pump table's name of the
   pump the statistics report, else of the pump that runs */
const char *Modem::modulation_name() const
{
	return dp_name(modulation(dp_stats_, dp_));
}

#ifdef DMODEM_DIAG
/* Fills s with the statistics of the call now, or of the last call
   (dcore.h).  It reads only: the program can call it at any time. */
void Modem::snapshot(Snapshot &s) const
{
	const u32 now = static_cast<u32>(host_.now_ms());
	s = Snapshot();
	s.call = stats_.call;
	if (!s.call)
		return;
	s.connected = stats_.connected;
	s.ended = stats_.ended;
	s.fax = stats_.fax;
	s.caller = stats_.caller;
	memcpy(s.tried, stats_.tried, sizeof(s.tried));
	s.cause = stats_.ended ?
		cause_text[static_cast<s16>(stats_.cause)] : nullptr;
	s.elapsed_ms = (stats_.ended ? stats_.end : now) - stats_.start;
	s.train_peak = stats_.train_peak;
	if (stats_.train_peak > -99)
		s.have |= SNAP_TRAIN;
	/* (also before CONNECT: V.8's CM and JM tell how far it came) */
	s.dp = dp_stats_;
	if (!stats_.connected || stats_.fax)
		return;
	s.dp_have = dp_stats_.have;
	s.modulation = dp_name(stats_.dp);
	s.protocol = protocol_name();
	s.compression = compression_name();
	s.online_ms = (stats_.ended ? stats_.end : now) - stats_.up;
	s.tx_rate0 = stats_.tx0;
	s.rx_rate0 = stats_.rx0;
	s.tx_rate = stats_.ended ? stats_.tx1 : tx_rate_;
	s.rx_rate = stats_.ended ? stats_.rx1 : rx_rate_;
	if (stats_.samples) {
		s.rx_level = static_cast<f32>(10 * log10(
			stats_.rx_pow / stats_.samples / DP_DBM0_POWER +
			1e-9));
		s.tx_level = static_cast<f32>(10 * log10(
			stats_.tx_pow / stats_.samples / DP_DBM0_POWER +
			1e-9));
		s.have |= SNAP_LEVELS;
	}
	const dlink::Stats &l = link_->stats();
	s.tx_chars = l.tx_chars;
	s.rx_chars = l.rx_chars;
	s.tx_lost = stats_.tx_lost;
	if (cfg_.ec || cfg_.mnp_on) {
		s.have |= SNAP_LINK;
		s.tx_frames = l.tx_frames;
		s.tx_resent = l.tx_again;
		s.rx_frames = l.rx_frames;
		s.rx_errors = l.rx_errors;
		s.timeouts = l.timeouts;
		s.naks = l.naks;
		s.rx_lost = l.rx_lost;
	}
}
#endif

/* the call's error correction, as CONNECT and ATI11 name it */
const char *Modem::protocol_name() const
{
	if (link_->protocol() == dlink::Protocol::X75)
		return "X.75";
	if (link_->protocol() == dlink::Protocol::Ppp)
		return "PPP";
	if (link_->protocol() == dlink::Protocol::V120)
		return "V.120";
	if (link_->protocol() == dlink::Protocol::V76)
		return "V.76";
	if (link_->protocol() == dlink::Protocol::Hst)
		return "HST";
	if (v110_ && !cfg_.ec && !cfg_.mnp_on)
		return "V.110";
	return cfg_.ec ? "LAPM" : cfg_.mnp_on ? "MNP" : "NONE";
}

/* V.251's indications of a V.8 session that the DCE controls (+A8E
   <v8o> 6 calling, <v8a> 5 answering), before CONNECT: the caller
   +A8A:1 (ANSam), +A8M:<JM> and +A8J:1 (CJ sent); the answerer
   +A8M:<CM> and +A8J:1 (CJ received).  The octets in hexadecimal, the
   call function's first (4.1/V.251).  Nothing when V.8 did not
   complete */
void Modem::v8_reports()
{
	const u32 *a = kept("+A8E");
	const struct dp_stats &d = dp_stats_;
	if (!a || (caller_ ? a[0] != 6 : a[1] != 5) || d.v8_cm_n <= 0 ||
	    d.v8_jm_n <= 0)
		return;
	/* each an intermediate result code (5.7.2/V.250) */
	auto line = [this](const std::string &t) {
		puts(t);
		if (sregs_[SREG_VERBOSE]) {
			crlf();
			crlf();
		} else
			put_text(reinterpret_cast<const char *>(
					 &sregs_[SREG_CR_CHAR]), 1);
	};
	auto octets = [](const unsigned char *b, int n) {
		std::string v;
		for (int i = 0; i < n; i++)
			v += hex(b[i], 2, true);
		return v;
	};
	if (caller_) {
		line("+A8A:1");
		line("+A8M:" + octets(d.v8_jm, d.v8_jm_n));
	} else
		line("+A8M:" + octets(d.v8_cm, d.v8_cm_n));
	line("+A8J:1");
}

/* V.250's intermediate result codes before a data call's CONNECT, in
   its order (Table II.1): +MCR and +MRR (+MR=1, 6.4.3), +ER (+ER=1,
   6.5.5), +DR (+DR=1, 6.6.3) and +ILRR (+ILRR=1, 6.2.13: +IPR's rate,
   when it has one; a pty has no rate of its own) */
void Modem::connect_reports(s16 m)
{
	/* each a result code of its own (5.7.2): with ATV1 its trailer
	   S3 S4 and the next one's header S3 S4 (the first header is
	   report()'s); with ATV0 S3 only */
	auto line = [this](const std::string &s) {
		puts(s);
		if (sregs_[SREG_VERBOSE]) {
			crlf();
			crlf();
		} else
			put_text(reinterpret_cast<const char *>(
					 &sregs_[SREG_CR_CHAR]), 1);
	};
	if (kept("+MR")[0]) {
		const char *c = ms_carrier(static_cast<u16>(m));
		if (c)
			line(std::string("+MCR: ") + c);
		std::string rr = "+MRR: " + dec(tx_rate_);
		if (rx_rate_ && rx_rate_ != tx_rate_)
			rr += "," + dec(rx_rate_);
		line(rr);
	}
	if (kept("+ER")[0]) {
		const std::string_view p = protocol_name();
		line(std::string("+ER: ") +
		     (p == "LAPM" || p == "V.76" ? "LAPM" :
		      p == "MNP" ? "ALT" : "NONE"));
	}
	if (kept("+DR")[0]) {
		const std::string_view c = compression_name();
		std::string d = "NONE";
		if (c == "V42bis" || c == "V44") {
			d = c == "V44" ? "V44" : "V42B";
			/* comp: bit 0 our decoder, bit 1 our encoder */
			if (cfg_.comp == 1)
				d += " RD";
			else if (cfg_.comp == 2)
				d += " TD";
		}
		line("+DR: " + d);
	}
	if (kept("+ILRR")[0] && kept("+IPR")[0])
		line("+ILRR: " + dec(kept("+IPR")[0]));
}

/* the call's compression, as CONNECT and ATI11 name it (HST's link
   has none, whatever the XID before it agreed) */
const char *Modem::compression_name() const
{
	if (link_->protocol() == dlink::Protocol::Hst)
		return "NONE";
	if (cfg_.mnp_on)
		return cfg_.comp ? "V42bis" : cfg_.mnp7 ? "MNP7" :
			cfg_.mnp5 ? "MNP5" : "NONE";
	if (cfg_.ec && cfg_.comp)
		return cfg_.adc ? "ADC" : cfg_.zstd ? "ZSTD" :
			cfg_.v44 ? "V44" : "V42bis";
	return "NONE";
}

/* the pump's or the link's progress s: the link started when the pump
   connects, CONNECT when the link is up, the hang-up when either
   fails or the remote leaves */
void Modem::update_status(Status s)
{
	switch (s) {
	case ST_OK:
		break;
	case ST_DP_LINK:
		/* adaptive answer: a data call (DATA, then its CONNECT;
		   from class 6 only CONNECT, and class 6 again after it) */
		if (adapt_ == Adapt::Fax && fax_class_ == 6)
			z6_data_ = true;
		else if (adaptive_answering())
			report(Result::Data);
		adapt_ = Adapt::Off;
		if (loop3_ || (dp_ && (dp_->id == DP_V23 ||
					dp_->id == DP_V26BIS ||
					dp_->id == DP_V29FP ||
					dp_->id == DP_B103 ||
					dp_->id == DP_V21 ||
					dp_->id == DP_V18 ||
					dp_->id == DP_BAUDOT ||
					dp_->id == DP_EDT ||
					dp_->id == DP_DTMFTXT ||
					dp_->id == DP_V21TXT ||
					dp_->id == DP_V23TXT ||
					dp_->id == DP_B103TXT ||
					dp_->id == DP_CONTACTID ||
					dp_->id == DP_SMS ||
					dp_->id == DP_RELAY ||
					DP_IS_VARC(dp_->id)))) {
			cfg_.ec = false;
			cfg_.mnp = false;
		}
		/* V.cvm: LAPM, and no detection phase (11.1/V.cvm: both
		   indicated it in V.8) */
		if (dp_ && dp_->id == DP_VCVM) {
			cfg_.ec = true;
			cfg_.mnp = false;
			/* both DCEs have V.44's preset dictionary (Annex E) */
			link_->set_v44_preset(vcvm_.v44_preset != 0);
			/* zstd only if both indicated it, its dictionary
			   only if both have the preset (Annex F) */
			link_->set_zstd(vcvm_.zstd != 0, vcvm_.v44_preset != 0);
		}
		/* V.110 on a clear channel: asynchronous (+CBST's
		   <name> 0), the DTE's characters (or V.42) through the
		   modem's link whatever +B2 says */
		v110_ = clear_channel() && DCORE_HAS(dp_runtime_v110) &&
			dp_runtime_ && dp_runtime_v110(dp_runtime_);
		if (v110_ && !kept("+CBST")[1]) {
			link_->set_b2(dlink::B2::Modem);
			/* RA0: the user rate's characters on the frames
			   of a faster one, and the user rate in CONNECT */
			const s32 user = cbst_rate(),
				frames = cbst_frame_rate();
			if (user && frames != user) {
				link_->set_async_pace(user, frames);
				tx_rate_ = rx_rate_ = static_cast<u32>(user);
			}
		}
		set_state(EC_ESTAB);
		/* V.70: V.8 bis chose DSVD; V.76's initiator is V.8 bis's,
		   the answerer here (6.1.4/V.70) */
		if (svd_) {
			link_->start_v76(!caller_);
			break;
		}
		/* calling, the detection phase, after V.8 as well: the
		   answerer may wait for the ODPs (the USRobotics Courier on
		   V.32bis, the 3Com TC110 after V.8 on V.34; an answerer
		   without the phase sends flags, which end it); after V.8
		   with three times T400, as the two directions of V.34 and
		   on may start some hundreds of ms apart; not on a leased
		   line, a clear channel or PEP (whose turns put the ends'
		   round trip past T400), whose two ends connect too far
		   apart for T400 */
		{
			const unsigned id = dp_ ? dp_->id : 0;
			const bool v8 = id == DP_V34 || id == DP_K56 ||
				id == DP_X2 ||
				id == DP_V90 || id == DP_V91 ||
				id == DP_V92;
			link_->start(cfg_.ec || cfg_.mnp, cfg_.ec_detector &&
				     !(caller_ && dsp_info_.qc_lapm &&
				       (leased() || clear_channel() ||
					id == DP_PEP)) &&
				     id != DP_VCVM, v8);
		}
		break;
	case ST_PACK_LINK:
		cfg_.ec = link_->ec();
		cfg_.mnp_on = link_->protocol() == dlink::Protocol::Mnp;
		break;
	case ST_EC_LINK:
		if (state_ == ONLINE || state_ == COMMAND_ONLINE)
			break;
		if (!link_compression_ok()) {
			set_cause(Cause::ProtocolFailure);
			result_ = Result::NoCarrier;
			have_result_ = true;
			hup(true);
			break;
		}
		test_.set_plain(link_->plain());
		test_.set_rate(static_cast<u32>(tx_rate_));
		/* V.13 (S48=1) on a call with no error correction.  Only 1:
		   Rockwell's and Conexant's init strings set S48=7 or 128
		   (their V.42 negotiation), which must not turn it on */
		sim_on_ = sregs_[SREG_SIM_CARRIER] == 1 && link_->plain();
		if (sim_on_)
			logf("V.13: simulated carrier control\n");
		set_state(ONLINE);
		if (!stats_.connected) {
			stats_.connected = true;
			stats_.up = static_cast<u32>(host_.now_ms());
			stats_.dp = modulation(dp_stats_, dp_);
			stats_.tx0 = tx_rate_;
			stats_.rx0 = rx_rate_;
			rate_history(tx_rate_, rx_rate_);
		}
		/* loop 3 (AT&T1, AT&T8, +TAL): its test from now */
		if (loop3_) {
			test_started();
			if (test_.self_test() || test_cmd_) {
				set_state(COMMAND_ONLINE);
				report(Result::Ok);
				break;
			}
		}
		report(Result::Connect);
		/* ZyXEL's security: the remote's password first */
		if (!caller_ && zsec_.on() && !loop3_) {
			logf("security (*G%d): the password\n", zsec_.type);
			zsec_.start();
		}
		sync_tx_ = tx_rate_;
		sync_rx_ = rx_rate_;
		dte_rt_ = dte_rn_ = 0;
		sync_rt_ = dp_stats_.retrains_local + dp_stats_.retrains_remote;
		sync_rn_ = dp_stats_.renegs_local + dp_stats_.renegs_remote;
		sync_events_ = dp_stats_.retrains_local +
			dp_stats_.retrains_remote + dp_stats_.renegs_local +
			dp_stats_.renegs_remote;
		sync_rate_due_ = false;
		if (sregs_[SREG_SPEAKER_CONTROL] & 1)
			set_speaker(0);
		break;
	case ST_EC_RELEASE:
	case ST_EC_ERROR:
		/* a release after the remote did not answer our polls is
		   our protocol failure, not the remote's cleardown (issue
		   #299) */
		set_cause(s == ST_EC_RELEASE && !link_->stats().failed ?
			  Cause::RemoteCleardown : Cause::ProtocolFailure);
		result_ = Result::NoCarrier;
		have_result_ = true;
		/* the remote's link let go (V.42's DISC): the pump ends the
		   call as it would on our hangup (V.34's cleardown) */
		if (s == ST_EC_RELEASE && state_ != EC_DISC &&
		    (state_ == ONLINE || state_ == COMMAND_ONLINE)) {
			u32 w = dp_hangup();
			/* X.75's and V.120's last response (the UA or DM to
			   the remote's DISC) goes on the line first: the link
			   runs on for 40 ms */
			if (link_->protocol() == dlink::Protocol::X75 ||
			    link_->protocol() == dlink::Protocol::V120) {
				set_state(EC_DISC);
				carrier_ = false;
				later(Later::Stop, std::max<u32>(w, srate_ / 25));
				break;
			}
			hup(false);
			if (w > STOP_SAMPLES)
				later(Later::Stop, w);
			break;
		}
		hup(state_ == EC_DISC);
		break;
	case ST_ERROR:
	case ST_DP_ERROR:
	case ST_NOCARRIER:
	case ST_NODIALTONE:
	case ST_BUSY:
	case ST_NOANSWER:
	case ST_SIT:
		switch (s) {
		case ST_NODIALTONE:
			set_cause(Cause::NoDialtone);
			result_ = Result::NoDialtone;
			break;
		case ST_BUSY:
			set_cause(Cause::Busy);
			result_ = Result::Busy;
			break;
		case ST_NOANSWER:
			set_cause(Cause::NoAnswer);
			result_ = Result::NoAnswer;
			break;
		case ST_SIT:
			set_cause(Cause::Sit);
			result_ = Result::NoCarrier;
			break;
		default:
			set_cause(dp_stats_.cleardown ?
				  Cause::RemoteCleardown :
				  stats_.connected ? Cause::CarrierLost :
				  Cause::TrainingFailed);
			result_ = Result::NoCarrier;
			break;
		}
		/* V.80: the carrier's loss in band, before NO CARRIER; the
		   line stays off hook (8.8.4.3/V.80) */
		if (state_ == ONLINE)
			link_->sync_indicate(dlink::v80::EOT);
		if (cfg_.sync && (state_ == ONLINE ||
				  state_ == COMMAND_ONLINE))
			sync_hold_ = true;
		have_result_ = true;
		hup(state_ == EC_DISC || state_ == DP_DISC);
		break;
	}
}

/* the pumps' bits for the line, from the link */
s32 Modem::get_bits(s16 nbits, u8 *buf, s32 n)
{
	s32 ret;
	if (nbits != 1 || (!test_.active() && !sim_on_)) {
		ret = link_->get_bits(nbits, buf, n);
	} else if (!test_.active() || test_.link_tx()) {
		/* the link's through V.13, then the test */
		ret = link_->get_bits(nbits, buf, n);
		for (s32 i = 0; i < ret; i++) {
			u8 b = buf[i] & 1;
			if (sim_on_)
				b = sim_.tx(b);
			buf[i] = test_.active() ? test_.tx(b) : b;
		}
	} else {
		/* V.54: the test's bits, the link's wait */
		for (s32 i = 0; i < n; i++)
			buf[i] = test_.tx(1);
		ret = n;
	}
	log_data(this, LOG_TX_BITS, buf, n);
	test_events();
	return ret;
}

/* the pumps' bits from the line, to the link */
s32 Modem::put_bits(s16 nbits, const u8 *buf, s32 n)
{
	s32 ret = n;
	bool watch = nbits == 1 && (test_.active() || test_.grant());
	/* V.54: the link has them unless a test takes them (the test
	   sees them all: a request for loop 2 is in the data) */
	if (!watch || test_.link_rx()) {
		if (sim_on_ && nbits == 1) {
			/* through V.13: 1s while 109 is OFF */
			sim_bits_.resize(static_cast<size_t>(n));
			for (s32 i = 0; i < n; i++)
				sim_bits_[i] = sim_.rx(buf[i]);
			ret = link_->put_bits(nbits, sim_bits_.data(), n);
			if (sim_.c109_changed())
				logf("V.13: circuit 109 %s\n",
				     sim_.c109() ? "ON" : "OFF");
		} else {
			ret = link_->put_bits(nbits, buf, n);
		}
	}
	if (watch)
		for (s32 i = 0; i < n; i++)
			test_.rx(buf[i]);
	log_data(this, LOG_RX_BITS, buf, n);
	test_events();
	return ret;
}

/*
 *    V.54's loop tests (v54.h)
 */

/* the call's link has no error correction (the tests run only then) */
bool Modem::link_plain() const
{
	return link_->plain();
}

/* what the test did: its results to the DTE (first the pump's loop 2,
   when the pump signals it: V.22, V.22 bis) */
void Modem::test_events()
{
	if (DCORE_HAS(dp_runtime_loop2) && dp_runtime_) {
		bool grant = test_.grant() && link_plain();
		long ev = dp_runtime_loop2(dp_runtime_, test_.pump_cmd(),
					   grant);
		test_.set_pump(ev >= 0);
		if (ev > 0)
			test_.pump_event(static_cast<int>(ev));
	}
	switch (test_.event()) {
	case v54::LoopTest::Event::None:
		break;
	case v54::LoopTest::Event::Started:
		logf("loop 2: the far end loops\n");
		test_started();
		if (test_.self_test() || test_cmd_) {
			report(Result::Ok);
		} else {
			set_state(ONLINE);
			report(Result::Connect);
		}
		break;
	case v54::LoopTest::Event::NoAck:
		logf("loop 2: no acknowledgment\n");
		report(Result::Error);
		break;
	case v54::LoopTest::Event::Ended:
		logf("loop 2: terminated\n");
		test_end_ms_ = 0;
		if (test_reply_) {
			test_reply_ = false;
			if (test_.self_test())
				print_test_errors();
			report(Result::Ok);
		}
		break;
	case v54::LoopTest::Event::Looping:
		logf("loop 2: the far end asks for it, looping\n");
		break;
	case v54::LoopTest::Event::Unlooped:
		logf("loop 2: over\n");
		break;
	}
}

/* a test's phase begins: its end by S18 (s) */
void Modem::test_started()
{
	u8 s = sregs_[SREG_TEST_TIMER];
	test_end_ms_ = s ? host_.now_ms() + 1000u * s : 0;
}

/* the self-test's bit errors, as three digits (255 at most) */
void Modem::print_test_errors()
{
	char buf[8];
	u32 e = std::min<u32>(test_.errors(), 255);
	logf("self-test: %" PRIu32 " errors in %" PRIu32 " bits%s\n",
	     test_.errors(), test_.checker().bits(),
	     test_.checker().locked() ? "" : " (not synchronised)");
	snprintf(buf, sizeof(buf), "%03" PRIu32, e);
	puts(buf);
	crlf();
}

/* AT&T1 and AT&T8: loop 3 on a 4-wire leased line's pump (its own
   signal into its receiver), the line silent; 1 (CONNECT, or OK, to
   come), or -1 */
s16 Modem::loop3_start(bool self_test)
{
	if (state_ != IDLE || started_ || dp_ || mode_ != MODEM_MODE_DATA ||
	    !sregs_[SREG_LEASED] || wideband())
		return -1;
	const DpDriver *d = dp_driver(sregs_[SREG_DP]);
	if (!d || !(d->flags & DPF_LOOP3))
		return -1;
	leased_stop();
	caller_ = true;
	dial_mods_ = DialMods();
	dp_requested_ = 0;
	loop3_ = true;
	if (start_call()) {
		loop3_ = false;
		return -1;
	}
	loop3_ = true;
	test_.local3(self_test);
	logf("loop 3%s\n", self_test ? " with the self-test" : "");
	later(Later::ChangeDp, 0);
	return 1;
}

/* AT&T0 (or S18's end, timer): the test over; 1 when its result is to
   come, 0 for OK now */
s16 Modem::test_end(bool timer)
{
	if (loop3_) {
		if (test_.self_test() && command_)
			print_test_errors();
		set_cause(Cause::LocalHangup);
		result_ = Result::Ok;
		have_result_ = true;
		hup(true);
		return 1;
	}
	switch (test_.phase()) {
	case v54::LoopTest::Phase::Prep:
	case v54::LoopTest::Phase::WaitAck:
	case v54::LoopTest::Phase::Settle:
	case v54::LoopTest::Phase::Test:
		test_.end();
		test_reply_ = !timer || command_;
		return test_reply_ ? 1 : 0;
	case v54::LoopTest::Phase::Term:
	case v54::LoopTest::Phase::TermOnes:
		test_reply_ = !timer;
		return 1;
	default:
		test_.end();
		return 0;
	}
}

/* DTE data the remote does not have yet */
bool Modem::tx_pending() const
{
	return xmit_count_ > 0 || !esc_held_.empty() || link_->tx_pending();
}

/* LAPM's or MNP's frames not sent or not acknowledged */
bool Modem::link_tx_pending() const
{
	return link_->tx_pending();
}

/*
 *    the DTE
 */

/* characters from the DTE: one aborts a call being set up; online they
   are checked for the escape; they wait in the buffer (as many as fit),
   and in command state the interpreter takes them; how many were
   taken */
s32 Modem::dte_input(const char *buf, s32 n)
{
	s32 k = 0;

	if (n <= 0)
		return 0;
	/* (after a call the line ended: dte_hold()) */
	u64 now = host_.now_ms();
	if (dte_discard_ && now - dte_in_ms_ < DTE_QUIET_MS) {
		dte_in_ms_ = now;
		dte_dropped_ += static_cast<u32>(n);
		return n;
	}
	if (dte_discard_) {
		logf("the DTE is quiet: %" PRIu32 " characters discarded\n",
		     dte_dropped_);
		dte_discard_ = false;
		dte_dropped_ = 0;
	}
	dte_in_ms_ = now;
	/* (the packet protocol's <ACK>, <NAK> and <ENQ> taken out while a
	   packet waits for them) */
	std::string rest;
	s32 pp_taken = 0;
	if (pp_state_) {
		pp_taken = pp_filter(buf, n, &rest);
		buf = rest.data();
		n = static_cast<s32>(rest.size());
		if (n <= 0) {
			pp_pump();
			return pp_taken;
		}
	}
	fit_idle_ = 0;
	/* (a character stops a dial that waits on hook, as it stops a
	   call that comes up) */
	if (dial_wait_at_ms_ && !command_) {
		logf("a character from the DTE: the dial stopped\n");
		dial_wait_at_ms_ = 0;
		command_ = true;
		report(Result::NoCarrier);
		return n + pp_taken;
	}
	if ((state_ == DP_ESTAB || state_ == EC_ESTAB) && !command_) {
		logf("a character from the DTE: hanging up\n");
		set_cause(Cause::AnyKey);
		hup(true);
		return n + pp_taken;
	}
	/* (V.80's Synchronous Access Mode has <EM><ecs> instead) */
	if (state_ == ONLINE && !link_->sync())
		check_escape(buf, n);
	while (k < n && xmit_count_ < xmit_size_) {
		s32 run = xmit_size_ - xmit_head_;
		if (run > xmit_size_ - xmit_count_)
			run = xmit_size_ - xmit_count_;
		if (run > n - k)
			run = n - k;
		memcpy(xmit_ + xmit_head_, buf + k, run);
		xmit_head_ = (xmit_head_ + run) % xmit_size_;
		xmit_count_ += run;
		k += run;
	}
	if (k < n) {
		logf("DTE buffer full: %d of %d characters taken\n", k, n);
		if (state_ == ONLINE) {
			link_->sync_indicate(dlink::v80::TOVER);
			stats_.tx_lost += static_cast<u32>(n - k);
		}
	}
	if (voice_drain_)
		voice_drain();
	if (command_ && !conf_)
		at_process();
	if (command_ && conf_)
		conf_feed();
	pp_pump();
	return k + pp_taken;
}

/*
 *    T.32 clause 9: the DCE-DTE packet protocol
 */

/* the packet protocol's octets (9.2): a body's most (9.7), the time
   to wait for the DTE's answer before the DCE sends again (Table 29's
   TIMER), the octets in packets that make the fax engine wait */
static const size_t PP_MAX = 254;
static const u64 PP_TIMEOUT_MS = 3000;
static const size_t PP_QUEUE_MAX = 4096;
static const char PP_SOH = 0x01, PP_ENQ = 0x05, PP_ACK = 0x06,
	PP_DC1 = 0x11, PP_DC3 = 0x13, PP_NAK = 0x15, PP_ETB = 0x17,
	PP_CAN = 0x18;

/* true when the DCE sends in packets: class 2 or 2.0 with +FPP=1 */
bool Modem::pp_on() const
{
	return mode_ == MODEM_MODE_FAX &&
		(fax_class_ == 2 || fax_class_ == 20) && fax2_other("FPP") == 1;
}

/* +FPP=0, as a change of +FCLASS makes it (8.5.1.1) before its final
   result code; the text so far still goes in packets */
void Modem::pp_off()
{
	if (pp_on())
		pp_pack(pp_text_.data(), pp_text_.size());
	pp_text_.clear();
	for (auto it = f2_other_.begin(); it != f2_other_.end(); ++it)
		if (it->first == "FPP") {
			f2_other_.erase(it);
			break;
		}
}

/* the fax engine's n characters to the DTE: all of them, or none while
   the packets waiting are many.  A single <DC1>, <DC3> or <CAN> goes as
   it is (9.1.3), in its turn; the rest in packets of their own (9.1),
   after the DCE's text before them */
s32 Modem::pp_send(const char *buf, s32 n)
{
	if (!pp_on())
		return put_chars(buf, n);
	if (n <= 0)
		return 0;
	if (pp_q_octets_ >= PP_QUEUE_MAX) {
		pp_pump();
		return 0;
	}
	pp_pack(pp_text_.data(), pp_text_.size());
	pp_text_.clear();
	if (n == 1 && (buf[0] == PP_DC1 || buf[0] == PP_DC3 ||
		       buf[0] == PP_CAN)) {
		pp_q_.emplace_back(true, std::string(1, buf[0]));
		pp_q_octets_++;
	} else {
		pp_pack(buf, static_cast<size_t>(n));
	}
	pp_pump();
	return n;
}

/* n octets into packets of at most PP_MAX octets.  No packet has a
   length of 11h or 13h (9.5: a length octet that is not <DC1> or
   <DC3>) or 18h (<CAN>) */
void Modem::pp_pack(const char *buf, size_t n)
{
	while (n > 0) {
		size_t len = n < PP_MAX ? n : PP_MAX;
		if (len == static_cast<size_t>(PP_DC1) ||
		    len == static_cast<size_t>(PP_DC3) ||
		    len == static_cast<size_t>(PP_CAN))
			len--;
		pp_q_.emplace_back(false, std::string(buf, len));
		pp_q_octets_ += len;
		buf += len;
		n -= len;
	}
}

/* the packets on (Table 29): the text so far in packets (outside a
   command line), the next packet's length octet when none waits for an
   answer, a length octet or <ETB> again after PP_TIMEOUT_MS, then the
   octets to the Host as far as it takes them */
void Modem::pp_pump()
{
	u64 now = host_.now_ms();
	if (!pp_text_.empty() && pp_on()) {
		pp_pack(pp_text_.data(), pp_text_.size());
		pp_text_.clear();
	}
	while (!pp_state_ && !pp_q_.empty()) {
		std::pair<bool, std::string> p = pp_q_.front();
		pp_q_.pop_front();
		pp_q_octets_ -= p.second.size();
		if (p.first) {
			pp_wire_ += p.second;
			continue;
		}
		pp_cur_ = p.second;
		pp_wire_ += static_cast<char>(pp_cur_.size());
		pp_state_ = 1;
		pp_since_ = now;
	}
	if (pp_state_ && now - pp_since_ >= PP_TIMEOUT_MS && pp_wire_.empty()) {
		logf("packet protocol: no answer from the DTE, sent again\n");
		pp_wire_ += pp_state_ == 1 ? static_cast<char>(pp_cur_.size()) :
			pp_state_ == 3 ? PP_SOH : PP_ETB;
		pp_since_ = now;
	}
	while (!pp_wire_.empty()) {
		s32 k = host_.dte_write(*this, pp_wire_.data(),
					static_cast<s32>(pp_wire_.size()));
		if (k <= 0)
			break;
		pp_wire_.erase(0, static_cast<size_t>(k));
	}
}

/* the current packet's body to the DTE, then its end (9.2): <SOH>
   (pp_state_ 3) when it has PP_MAX octets and the next packet waits
   with the same length (that packet then goes without its length
   octet), else <ETB> (pp_state_ 2) */
void Modem::pp_body()
{
	const bool same = pp_cur_.size() == PP_MAX && !pp_q_.empty() &&
		!pp_q_.front().first && pp_q_.front().second.size() == PP_MAX;
	pp_wire_ += pp_cur_;
	pp_wire_ += same ? PP_SOH : PP_ETB;
	pp_state_ = same ? 3 : 2;
}

/* the DTE's n characters while a packet waits for its answer (Table
   29): <ACK> (after the length octet: the body; after <ETB>: the next
   packet; after <SOH>: the next packet's body at once), <NAK> (after
   the end: the body again) and <ENQ> (9.8: the body not yet sent cut
   short with its end; the DTE then sends <NAK>) taken; the other
   characters in *rest.  How many were taken */
s32 Modem::pp_filter(const char *buf, s32 n, std::string *rest)
{
	s32 taken = 0;
	for (s32 i = 0; i < n; i++) {
		char c = buf[i];
		if (!pp_state_ || (c != PP_ACK && c != PP_NAK && c != PP_ENQ)) {
			*rest += c;
			continue;
		}
		taken++;
		if (c == PP_ACK && pp_state_ == 1) {
			pp_body();
		} else if (c == PP_ACK && pp_state_ == 2) {
			pp_cur_.clear();
			pp_state_ = 0;
			pp_pump();
		} else if (c == PP_ACK && pp_state_ == 3) {
			pp_cur_ = pp_q_.front().second;
			pp_q_octets_ -= pp_cur_.size();
			pp_q_.pop_front();
			pp_body();
		} else if (c == PP_NAK && pp_state_ >= 2) {
			logf("packet protocol: <NAK>, the packet again\n");
			pp_body_again();
		} else if (c == PP_ENQ && pp_state_ >= 2) {
			/* the octets of the body still here: not sent */
			const size_t mine = pp_cur_.size() + 1;
			const size_t left = pp_wire_.size() < mine ? pp_wire_.size() : mine;
			if (left > 1) {
				logf("packet protocol: <ENQ>, the packet cut short\n");
				const char end = pp_wire_.back();
				pp_wire_.resize(pp_wire_.size() - left);
				pp_wire_ += end;
			}
		}
		pp_since_ = host_.now_ms();
	}
	pp_pump();
	return taken;
}

/* the current packet's body and its end again (after <NAK>) */
void Modem::pp_body_again()
{
	pp_wire_ += pp_cur_;
	pp_wire_ += pp_state_ == 3 ? PP_SOH : PP_ETB;
}

/* the room in the DTE's buffer; in V.80's Synchronous Access Mode
   online, only up to +ITF's <off> octets (8.4/V.80: the DTE is flowed
   off above it) */
s16 Modem::dte_space() const
{
	s32 room = xmit_size_ - xmit_count_;
	if (state_ == ONLINE && link_->sync()) {
		s32 off = static_cast<s32>(kept("+ITF")[0]);
		if (off - xmit_count_ < room)
			room = off - xmit_count_;
	}
	return static_cast<s16>(room > 0 ? room : 0);
}

/* the DTE's in-band command in V.80's Synchronous Access Mode
   (8.8.3, 8.8.4/V.80): <EM><ecs> online command state (confirmed with
   <EM><ecs>, then OK; what the DTE sent after it waits for the command
   interpreter), <EM><eot> the carrier's end (confirmed with <EM><eot>,
   then NO CARRIER; the line stays off hook until ATH), <EM><rate>
   +MS's highest rates from <tx> and <rx>, <EM><rtn> and <EM><rrn> a
   retrain and a renegotiation */
void Modem::sync_command(dlink::SyncCommand c, u8 tx, u8 rx)
{
	switch (c) {
	case dlink::SyncCommand::Ecs:
		if (state_ != ONLINE)
			break;
		link_->sync_indicate(dlink::v80::ECS);
		set_state(COMMAND_ONLINE);
		report(Result::Ok);
		command_ = true;
		commands_due_ = xmit_count_ > 0;
		break;
	case dlink::SyncCommand::Eot:
		if (state_ != ONLINE)
			break;
		link_->sync_indicate(dlink::v80::EOT);
		set_cause(Cause::LocalHangup);
		sync_hold_ = true;
		hup(true);
		break;
	case dlink::SyncCommand::Rate: {
		u32 t = static_cast<u32>(dlink::v80::code_rate(tx));
		u32 r = static_cast<u32>(dlink::v80::code_rate(rx));
		logf("v80: highest rates %u/%u (0x%02x 0x%02x)\n", t, r, tx,
		     rx);
		if (t && t >= min_rate_)
			max_rate_ = t;
		if (r && r >= min_rate_)
			max_rx_rate_ = r;
		break;
	}
	case dlink::SyncCommand::Retrain:
		link_req(1);
		break;
	case dlink::SyncCommand::Reneg:
		link_req(2);
		break;
	}
}

#ifdef DMODEM_DIAG
/* Sets the highest rates (as V.80's <EM><rate> does), then asks the pump
   for a rate renegotiation (link_req()).  The debug line uses it to make
   the call go slower. */
bool Modem::rate_limit(u32 tx, u32 rx)
{
	if (tx && tx >= min_rate_)
		max_rate_ = tx;
	if (rx && rx >= min_rate_)
		max_rx_rate_ = rx;
	logf("highest rates %u/%u asked\n", static_cast<unsigned>(tx),
	     static_cast<unsigned>(rx));
	return link_req(2);
}
#endif

/* the DTE's retrain (what 1) or rate renegotiation (2) for the pump to
   start (MDMPRM_LINK_REQ), online and with V.34, V.90, V.92, V.61,
   the V.32 family or V.ARC (their data modes take it; V.32's
   renegotiation is a retrain, V.ARC has none); false (logged) where it
   cannot be */
bool Modem::link_req(s32 what)
{
	const char *n = what == 1 ? "retrain" : "rate renegotiation";
	s16 id = dp_ ? static_cast<s16>(dp_->id) : 0;
	if ((state_ != ONLINE && state_ != COMMAND_ONLINE) || !dp_ ||
	    stats_.dp == DP_V91 ||
	    (id != DP_V8 && id != DP_V34 && id != DP_V90 && id != DP_V92 &&
	     id != DP_K56 && id != DP_X2 && id != DP_V32 &&
	     id != DP_V32BIS && id != DP_V32TERBO && id != DP_ZYX &&
	     id != DP_V61 && !DP_IS_VARC(id))) {
		logf("%s asked: not with this modulation\n", n);
		return false;
	}
	logf("%s asked by the DTE\n", n);
	link_req_ = what;
	return true;
}

/* up to n of the DTE's characters, oldest first: how many */
s32 Modem::get_chars(char *buf, s32 n)
{
	s32 k = 0;
	while (k < n && xmit_count_ > 0) {
		s32 run = xmit_size_ - xmit_tail_;
		if (run > xmit_count_)
			run = xmit_count_;
		if (run > n - k)
			run = n - k;
		memcpy(buf + k, xmit_ + xmit_tail_, run);
		xmit_tail_ = (xmit_tail_ + run) % xmit_size_;
		xmit_count_ -= run;
		k += run;
	}
	return k;
}

/* up to n of the DTE's characters for the line, oldest first: those
   held at the escape, then the buffer's; how many */
s32 Modem::link_chars(char *buf, s32 n)
{
	s32 k = 0;
	if (!esc_held_.empty()) {
		k = std::min(n, static_cast<s32>(esc_held_.size()));
		memcpy(buf, esc_held_.data(), static_cast<size_t>(k));
		esc_held_.erase(0, static_cast<size_t>(k));
	}
	k += get_chars(buf + k, n - k);
	/* (+DEBC's <data>: the DTE's EBCDIC as ISO 8859-1) */
	if (ebcdic_data())
		ebcdic_page().in(buf, k);
	return k;
}

/* n characters to the DTE: how many the Host took (with the packet
   protocol, all of them: they wait for a packet) */
s32 Modem::put_chars(const char *buf, s32 n)
{
	int ret;
	if (n <= 0)
		return 0;
	if (pp_on()) {
		pp_text_.append(buf, static_cast<size_t>(n));
		return n;
	}
	ret = host_.dte_write(*this, buf, n);
	if (ret > 0 && state_ == ONLINE && !command_)
		dte_out_ms_ = host_.now_ms();
	return ret < 0 ? 0 : ret;
}

/* the modem's own text to the DTE, in EBCDIC while the DTE's command
   text is */
void Modem::put_text(const char *buf, s32 n)
{
	if (line_ebc_ >= 0 ? !line_ebc_ : !ebcdic()) {
		put_chars(buf, n);
		return;
	}
	char t[64];
	while (n > 0) {
		s32 run = std::min<s32>(n, sizeof(t));
		memcpy(t, buf, static_cast<size_t>(run));
		ebcdic_page().out(t, run);
		put_chars(t, run);
		buf += run;
		n -= run;
	}
}

/* +DEBC=2, or +DEBC=1 and the last command line's "AT" in EBCDIC */
bool Modem::ebcdic() const
{
	u32 mode = kept("+DEBC")[0];
	return mode == 2 || (mode == 1 && ebc_);
}

/* (see ebcdic()) and +DEBC's <data> 1 */
bool Modem::ebcdic_data() const
{
	return kept("+DEBC")[1] && ebcdic();
}

/* +DEBC's <cp>, the table changed when <cp> has */
const ebcdic::CodePage &Modem::ebcdic_page()
{
	u16 id = static_cast<u16>(kept("+DEBC")[2]);
	if (ebc_page_.id() != id)
		ebc_page_.select(id);
	return ebc_page_;
}

/* a string to the DTE, after the information text's header if it is
   due */
void Modem::puts(const char *s)
{
	text_head();
	put_text(s, static_cast<s32>(strlen(s)));
}

/* the end of a line to the DTE: S3, S4 (after the information text's
   header if it is due) */
void Modem::crlf()
{
	text_head();
	put_text(reinterpret_cast<const char *>(&sregs_[SREG_CR_CHAR]), 2);
}

/* V.250 6.2.6: with ATV1, information text starts with S3 S4; with
   ATV0 it does not.  Once for each command line */
void Modem::text_head()
{
	if (!text_head_)
		return;
	text_head_ = false;
	if (sregs_[SREG_VERBOSE])
		put_text(reinterpret_cast<const char *>(&sregs_[SREG_CR_CHAR]),
			 2);
}

/* the escape (+++): this input (online) after the last one's, as the
   rules of the guard time have it: all of it S2 and the S2s at most
   three, the first a guard time after the input before, the others
   within one; the third arms the escape a guard time later.  The S2s
   so far.  S2 above 127 turns the escape off, as on Hayes modems (the
   test is on S2 itself, thus the same with an EBCDIC DTE) */
s16 Modem::check_escape(const char *buf, s32 n)
{
	u32 now = static_cast<u32>(host_.now_ms());
	s32 since = static_cast<s32>(now - last_esc_check_);
	bool escape = escape_count_ + n <= 3;
	if (sregs_[SREG_ESCAPE_CHAR] > 127) {
		last_esc_check_ = now;
		escape_count_ = 0;
		return 0;
	}
	/* (an EBCDIC DTE sends S2 in EBCDIC: '+' is 0x4E) */
	char esc = static_cast<char>(sregs_[SREG_ESCAPE_CHAR]);
	if (ebcdic())
		esc = ebcdic_page().out(esc);

	for (s32 i = 0; escape && i < n; i++)
		escape = buf[i] == esc;
	if (escape)
		escape = escape_count_ ?
			since < static_cast<s32>(ESCAPE_MS) :
			since >= static_cast<s32>(ESCAPE_MS);
	last_esc_check_ = now;
	if (!escape) {
		escape_count_ = 0;
		return 0;
	}
	escape_count_ += n;
	if (escape_count_ == 3)
		schedule_event(EV_ESCAPE, ESCAPE_MS);
	return escape_count_;
}

/*
 *    the line's samples
 */

/* n samples of the line in, n out: the input's DC taken out, whatever
   runs on them, the line's power while the data call is up, then what
   falls due after them and the commands waiting after a fax or voice
   command */
void Modem::process(const s16 *in, s16 *out, s32 n)
{
	if (n <= 0)
		return;
	if (n > scratch_len_) {
		delete[] scratch_;
		scratch_ = new s16[n];
		scratch_len_ = n;
	}
	std::copy_n(in, n, scratch_);
	if (dcr_ && !(DCORE_HAS(dp_runtime_pcm) && dp_runtime_ &&
		      dp_runtime_pcm(dp_runtime_)))
		dcr_process(dcr_, scratch_, n);
	/* adaptive answer: a calling fax machine's CNG */
	if (adapt_ != Adapt::Off && state_ == DP_ESTAB) {
		for (s32 i = 0; i < n; i++)
			cng_->sample(scratch_[i]);
		if (cng_->bursts)
			fax_found("CNG");
		/* a burst cut short as our answer tone starts: a fax
		   machine that stops its CNG on hearing it, silent until
		   the DIS (the tone reaches it, its burst ends and its end
		   reaches us within a round trip) */
		if (cng_->cut != cng_cut_) {
			cng_cut_ = cng_->cut;
			if (answer_tone_at_ && count_ >= answer_tone_at_ &&
			    count_ - answer_tone_at_ <=
			    static_cast<u32>(srate_) * 3 / 2)
				fax_found("CNG cut short by the answer tone");
		}
	}
	log_data(this, LOG_RX_SAMPLES, scratch_, 2 * n);
	run(scratch_, out, n);
	log_data(this, LOG_TX_SAMPLES, out, 2 * n);
	if (speaker_on_ > 0 && speaker_path_)
		speaker_path_->audio(in, out, n);
#ifdef DMODEM_DIAG
	/* before CONNECT: the highest level of a block, to tell a line
	   with no signal from a training that failed */
	if (stats_.call && !stats_.connected && !stats_.ended && n > 0) {
		f64 sq = 0;
		for (s32 i = 0; i < n; i++)
			sq += static_cast<f64>(scratch_[i]) * scratch_[i];
		const f32 db = static_cast<f32>(10 * log10(
			sq / n / DP_DBM0_POWER + 1e-9));
		if (db > stats_.train_peak)
			stats_.train_peak = db;
	}
#endif
	if (stats_.connected && !stats_.ended && !stats_.fax &&
	    (state_ == ONLINE || state_ == COMMAND_ONLINE)) {
		for (s32 i = 0; i < n; i++) {
			stats_.rx_pow +=
				static_cast<f64>(scratch_[i]) * scratch_[i];
			stats_.tx_pow += static_cast<f64>(out[i]) * out[i];
			/* (V.59's initialTxPower: the first second) */
			if (stats_.samples0 < static_cast<u64>(srate_)) {
				stats_.tx_pow0 += static_cast<f64>(out[i]) *
					out[i];
				stats_.samples0++;
			}
		}
		stats_.samples += n;
	}
	/* V.80: the retrains and renegotiations in band (8.8.4/V.80:
	   the remote's; here all that the DTE did not ask for, the
	   remote's or the pump's own: a pump that loses the remote's
	   signal as it retrains counts the retrain as its own), and the
	   rates after each (or when they change) */
	if (state_ == ONLINE && link_->sync()) {
		u32 rt = dp_stats_.retrains_local + dp_stats_.retrains_remote;
		u32 rn = dp_stats_.renegs_local + dp_stats_.renegs_remote;
		u32 all = rt + rn;
		if (rt - dte_rt_ != sync_rt_) {
			sync_rt_ = rt - dte_rt_;
			link_->sync_indicate(dlink::v80::RTN);
		}
		if (rn - dte_rn_ != sync_rn_) {
			sync_rn_ = rn - dte_rn_;
			link_->sync_indicate(dlink::v80::RRN);
		}
		if (all != sync_events_) {
			sync_events_ = all;
			sync_rate_due_ = true;
			sync_rate_mark_ = rate_sets_;
		}
	}
	if (state_ == ONLINE && link_->sync() &&
	    ((sync_rate_due_ && rate_sets_ != sync_rate_mark_) ||
	     tx_rate_ != sync_tx_ || rx_rate_ != sync_rx_)) {
		sync_rate_due_ = false;
		u8 r[2] = { dlink::v80::rate_code(static_cast<s32>(tx_rate_)),
			    dlink::v80::rate_code(static_cast<s32>(rx_rate_)) };
		sync_tx_ = tx_rate_;
		sync_rx_ = rx_rate_;
		link_->sync_indicate(dlink::v80::RATE, r, 2);
	}
	count_ += n;
	samples_at_ms_ = host_.now_ms();
	shift_tick();
	fit_tick(n);
	if (later_ != Later::None &&
	    static_cast<s64>(count_ - later_at_) >= 0)
		later(later_, 0);
	if (commands_due_) {
		commands_due_ = false;
		if (command_ && xmit_count_ > 0 && !conf_)
			at_process();
	}
}

/* the samples through what runs: a pump, caller ID, voice, fax, or
   nothing (silence) */
void Modem::run(s16 *in, s16 *out, s32 n)
{
	switch (run_) {
	case Run::Dp:
		if (loop3_) {
			/* loop 3: the pump hears what it sent, the line
			   nothing */
			for (s32 i = 0; i < n; i++) {
				in[i] = loop3_buf_.empty() ? 0 :
					loop3_buf_.front();
				if (!loop3_buf_.empty())
					loop3_buf_.pop_front();
			}
			dp_process(in, out, n);
			loop3_buf_.insert(loop3_buf_.end(), out, out + n);
			std::fill_n(out, n, 0);
			break;
		}
		if (link_->mnp10()) {
			/* MNP 10: the received level, smoothed over about
			   0.1 s; the cellular transmit level */
			f64 sq = 0;
			for (s32 i = 0; i < n; i++)
				sq += static_cast<f64>(in[i]) * in[i];
			const f32 a = std::min(1.0f, static_cast<f32>(n) /
						 (0.1f * srate_));
			if (n > 0)
				rx_pow_ += a * (static_cast<f32>(sq / n) -
						rx_pow_);
		}
		if (etc_listen_ > 0) {
			etc_listen_ -= n;
			if (etc_det_.process(in, n)) {
				etc_listen_ = 0;
				etc_peer_ = true;
				logf("ETC: the caller's 1500 Hz tone, ETC on\n");
			}
		}
		dp_process(in, out, n);
		/* (not on the call progress's tones: the firmware's bit 9) */
		if (etc_tx_ && !(dp_ && dp_->id == DP_CALLPROG))
			etc_filter_.process(out, n);
		{
			/* (S91: the data pumps', not the dialling's; none on
			   exact PCM codes, the digital modem's V.90 and V.92
			   downstream, V.91, a clear channel: a gain moves
			   every code, and the analogue modem trains on the
			   ones INFO1a asked for) */
			f32 g = tx_gain_;
			if (!(dp_ && dp_->id == DP_CALLPROG))
				g *= level_gain_;
			if (DCORE_HAS(dp_runtime_pcm_tx) && dp_runtime_ &&
			    dp_runtime_pcm_tx(dp_runtime_))
				g = 1;
			if (g != 1)
				for (s32 i = 0; i < n; i++)
					out[i] = static_cast<s16>(
						lroundf(out[i] * g));
		}
		break;
	case Run::CallerId:
		cid_process(in, out, n);
		break;
	case Run::Voice:
		voice_process(in, out, n);
		break;
	case Run::Fax:
		fax_process(in, out, n);
		break;
	case Run::None:
		std::fill_n(out, n, 0);
		break;
	}
}

/* n of the line's samples through a pump at 8000 Hz on a wideband line
   (narrow_): the mean of each narrow_ samples in, each of its samples
   out narrow_ times (V.8's tones and its 300 bit/s are far below
   4000 Hz); the pump's status */
int Modem::narrow_process(s16 *in, s16 *out, s32 n)
{
	narrow_in_.clear();
	for (s32 i = 0; i < n; i++) {
		narrow_sum_ += in[i];
		if (++narrow_count_ == narrow_) {
			narrow_in_.push_back(static_cast<s16>(narrow_sum_ /
							      narrow_));
			narrow_sum_ = narrow_count_ = 0;
		}
	}
	int st = DPSTAT_OK;
	if (!narrow_in_.empty()) {
		narrow_out_.assign(narrow_in_.size(), 0);
		st = dp_->op->process(dp_, narrow_in_.data(),
				      narrow_out_.data(),
				      static_cast<int>(narrow_in_.size()));
		for (s16 y : narrow_out_)
			narrow_held_.insert(narrow_held_.end(),
					    static_cast<size_t>(narrow_), y);
	}
	for (s32 i = 0; i < n; i++) {
		if (narrow_held_.empty()) {
			out[i] = 0;
			continue;
		}
		out[i] = narrow_held_.front();
		narrow_held_.pop_front();
	}
	return st;
}

/* the samples through the current pump, frag_ at most at a time, each
   piece's status acted on; silence once there is no pump; after a
   failure the rest goes to the pump, and from the next samples on
   nothing runs */
void Modem::dp_process(s16 *in, s16 *out, s32 n)
{
	bool failed = false;

	for (s32 done = 0; done < n;) {
		s32 len = n - done < frag_ ? n - done : frag_;
		int st;
		if (!dp_ || run_ != Run::Dp) {
			std::fill_n(out + done, n - done, 0);
			break;
		}
		st = narrow_ > 1 ? narrow_process(in + done, out + done, len) :
			dp_->op->process(dp_, in + done, out + done, len);
		done += len;
		switch (st) {
		case DPSTAT_OK:
			break;
		case DPSTAT_CONNECT:
			/* MNP 10's start-up again: the link's again */
			if (shift_ == ShiftPhase::Training) {
				shift_end(true);
				break;
			}
			/* (HST after V.22bis: the link waits in EC_ESTAB) */
			if (state_ == IDLE || state_ == DP_ESTAB ||
			    (hst_bps_ && dp_->id == DP_HST &&
			     state_ == EC_ESTAB))
				update_status(ST_DP_LINK);
			break;
		case DPSTAT_CHANGEDP:
			change_dp();
			break;
		case DPSTAT_DIALED:
			if (state_ == DP_ESTAB)
				dialed();
			break;
		case DPSTAT_FAX:
			fax_found(dp_->id == DP_B103 ?
				  "silent through the automode chain" :
				  "V.8");
			break;
		case DPSTAT_ERROR:
			/* an MNP 10 shift's pump that lost the line: the
			   link may shift again */
			if (shift_ != ShiftPhase::None &&
			    state_ != DP_DISC && state_ != EC_DISC) {
				struct dp *old = dp_;
				dp_ = nullptr;
				old->op->destroy(old);
				shift_end(false);
				if (!dp_)
					return;
				break;
			}
			failed = true;
			/* hanging up: the pump's end (its cleardown) is
			   over, the stop due now */
			if ((state_ == DP_DISC || state_ == EC_DISC) &&
			    later_ == Later::Stop) {
				later_at_ = count_;
				break;
			}
			update_status(ST_DP_ERROR);
			break;
		case DPSTAT_NODIALTONE:
			failed = true;
			update_status(ST_NODIALTONE);
			break;
		case DPSTAT_BUSY:
			failed = true;
			update_status(ST_BUSY);
			break;
		case DPSTAT_NOANSWER:
			failed = true;
			update_status(ST_NOANSWER);
			break;
		case DPSTAT_SIT:
			failed = true;
			update_status(ST_SIT);
			break;
		default:
			failed = true;
			update_status(ST_ERROR);
			break;
		}
	}
	if (failed && run_ == Run::Dp)
		run_ = Run::None;
}

/* the pump's name in the driver table, NULL for an id it does not
   have */
const char *Modem::dp_name(s16 id) const
{
	const DpDriver *d =
		id > 0 ? dp_driver(static_cast<u32>(id)) : nullptr;
	return d ? d->name : nullptr;
}

/* the next pump: in fax mode the fax engine; else the one a pump asked
   for, or +MS's (V.8 starting V.34 and up; V.34 at most on an analogue
   line), created before the old one goes; if it cannot be, the call
   hangs up on the old one */
void Modem::change_dp()
{
	const DpDriver *d;
	struct dp *dp = nullptr, *old;
	u32 id, drv;

	if (mode_ == MODEM_MODE_FAX) {
		fax_start();
		return;
	}
	if (dp_requested_) {
		id = drv = dp_requested_;
		dp_requested_ = 0;
	} else {
		id = sregs_[SREG_DP];
		/* K56flex: its own pump where one is registered (the V.34
		   pump, the digital modem's side), else V.90 */
		if (id == DP_K56 && !dp_registered(DP_K56))
			id = DP_V90;
		/* an analogue line has no V.91 (that is between two
		   digital modems); V.90 and V.92 run as the analogue modem
		   (dp_runtime_set_analog()) */
		if (host_.analog_line(*this) && id == DP_V91)
			id = DP_V34;
		/* a relayed call and a clear channel have their own
		   pumps, and an analogue line none */
		if (relay_channel()) {
			id = DP_RELAY;
		} else if (clear_channel()) {
			id = DP_CLEAR;
			if (DCORE_HAS(dp_runtime_set_v110) && dp_runtime_)
				dp_runtime_set_v110(dp_runtime_,
						     cbst_frame_rate());
		} else if (host_.analog_line(*this) && id == DP_CLEAR)
			id = DP_V34;
		drv = id == DP_V34 || id == DP_V90 || id == DP_V91 ||
				      id == DP_V92 || id == DP_VCVM ||
				      DP_IS_VARC(id) ?
			      static_cast<u32>(DP_V8) :
			      id;
		/* the answerer's V.8 bis first (+A8E), then this again */
		if (!caller_ && !dp_ && v8bis_call())
			id = drv = DP_V8BIS;
		/* HST as a Courier starts it: V.22bis, then HST if both
		   offer it in XID (hst_switch()) */
		if (id == DP_HST && hst_offer())
			id = drv = DP_V22BIS;
		/* *H1, *H2: MNP 10's caller starts low, V.22 or V.32bis at
		   4800 bit/s, and climbs from there */
		const u32 h = static_cast<u32>(mnp10_start_mode());
		if (caller_ && h && cfg_.mnp && !cfg_.sync &&
		    (sregs_[SREG_MNP10] & 1) &&
		    (!dp_ || dp_->id == DP_CALLPROG) &&
		    dp_registered(h == 1 ? DP_V22 : DP_V32BIS)) {
			id = drv = h == 1 ? DP_V22 : DP_V32BIS;
			shift_cap_ = h == 1 ? 0 : 4800;
			logf("MNP 10: the call starts at %s (*H%u)\n",
			     h == 1 ? "V.22" : "V.32bis 4800", h);
		}
	}
	logf("pump %u (driver %u), %s\n", id, drv,
	     caller_ ? "caller" : "answerer");
	/* the voice band's pumps at 8000 or 9600 Hz alone, the wideband
	   one at 48000 Hz and up (it refuses less itself), and V.ARC at
	   any rate.  V.ARC's V.8 on a wideband line runs at 8000 Hz on
	   the line's samples narrow_ at a time, as BinModem does it on a
	   sound card; then V.ARC at the line's rate */
	s32 narrow = drv == DP_V8 && DP_IS_VARC(id) ? varc_narrow() : 1;
	if (wideband() && drv != DP_VWB && !DP_IS_VARC(drv) && narrow == 1) {
		log_printf(1, "err: %s: pump %u needs 8000 or 9600 Hz, not "
			   "%" PRId32 " (AT+MS=VWB)\n", name_, id, srate_);
		hup(true);
		return;
	}
	/* the answering pump's answer tone after its 0.2 s of silence */
	if (!caller_ && !dp_)
		answer_tone_at_ =
			count_ + static_cast<u32>(srate_) / 5;
	d = dp_driver(drv);
	if (d && d->op)
		dp = d->op->create(handle(), static_cast<enum DP_ID>(id),
				   caller_, srate_ / narrow, frag_ / narrow,
				   d->op);
	if (!dp) {
		log_printf(1, "err: %s: cannot create pump %u\n", name_, id);
		hup(true);
		return;
	}
	if (narrow > 1)
		logf("V.8 at 8000 Hz on the line's %" PRId32 " Hz\n", srate_);
	old = dp_;
	dp_ = dp;
	narrow_ = narrow;
	narrow_sum_ = narrow_count_ = 0;
	narrow_held_.clear();
	run_ = Run::Dp;
	if (old)
		old->op->destroy(old);
#ifdef DMODEM_DIAG
	note_pump(id);
#endif
}

#ifdef DMODEM_DIAG
/* Adds the name of pump id to the pumps that the call tried
   (CallStats::tried).  It does not add a name two times in a row, and
   it does not add a name that does not fit. */
void Modem::note_pump(u32 id)
{
	const char *name = dp_name(static_cast<s16>(id));
	if (!name || !stats_.call)
		return;
	char *t = stats_.tried;
	size_t len = strlen(t);
	const char *last = strrchr(t, ' ');
	last = last ? last + 1 : t;
	if (len && !strcmp(last, name))
		return;
	if (len + strlen(name) + 2 > sizeof(stats_.tried))
		return;
	if (len)
		t[len++] = ' ';
	strcpy(t + len, name);
}
#endif

/*
 *    dialling and answering
 */

/* call progress for a dial: the line stopped if caller ID or voice has
   it, the caller, the pump created with the dial string hidden when the
   network dials it (unless the pump has to wait for a dial tone; on an
   analogue line, Host::analog_line(), the modem dials it); none on a
   leased or wideband line (dial() starts the data pump); -1 if there is
   a pump already or none can be made */
s16 Modem::dial_start()
{
	const DpDriver *d;
	char first;

	if (dp_)
		return -1;
	if (started_ && !voice_held_ && stop_call())
		return -1;
	caller_ = true;
	/* a wideband line, or a 4-wire pump on a leased one: the pump at
	   once (dial()) */
	if (leased_direct())
		return 0;
	d = dp_driver(DP_CALLPROG);
	first = dialing_[0];
	/* (a leased line has nothing to dial: call progress only listens
	   for the answer tone) */
	if (!host_.analog_line(*this) || leased())
		dialing_[0] = '\0';
	/* (V.ARC on a wideband line: at 8000 Hz, varc_narrow()) */
	const s32 narrow = varc_narrow();
	if (d && d->op)
		dp_ = d->op->create(handle(), DP_CALLPROG, 1, srate_ / narrow,
				    frag_ / narrow, d->op);
	narrow_ = narrow;
	narrow_sum_ = narrow_count_ = 0;
	narrow_held_.clear();
	dialing_[0] = first;
	if (!dp_) {
		log_printf(1, "err: %s: cannot create CALLPROG.\n", name_);
		return -1;
	}
	run_ = Run::Dp;
	return 0;
}

/* see dcore.h */
u8 Modem::q850_of(Cause cause)
{
	switch (cause) {
	case Cause::Busy:
		return q850::USER_BUSY;
	case Cause::NoAnswer:
		return q850::NO_ANSWER;
	case Cause::NoDialtone:
		return q850::NETWORK_OUT_OF_ORDER;
	case Cause::TrainingFailed:
	case Cause::ProtocolFailure:
		return q850::INCOMPATIBLE_DESTINATION;
	case Cause::CarrierLost:
	case Cause::NoCarrier:
	/* (a special information tone has no cause of its own: the
	   announcement after it tells why) */
	case Cause::Sit:
		return q850::NORMAL_UNSPECIFIED;
	case Cause::None:
		return q850::NONE;
	default:
		return q850::NORMAL_CLEARING;
	}
}

/* see dcore.h */
s16 Modem::dial_rules(const char *number)
{
	attempt_number_.clear();
	/* (a dial on a call kept after ';' or on a held voice call, and a
	   leased line or a digital circuit: not a new call on the
	   telephone network) */
	if (dialed_ || voice_held_ || sregs_[SREG_LEASED] ||
	    leased_direct())
		return 0;
	const national::Rules &r = rules();
	const u64 now = host_.now_ms();
	std::string n = national::CallAttempts::number_of(
		number ? number : dial_string_);
	national::CallAttempts::Verdict v = attempts_.check(n, now, r);
	if (v != national::CallAttempts::Verdict::Ok) {
		bool black = v == national::CallAttempts::Verdict::Blacklisted;
		logf("dial: %s is %s (the country's repeated call "
		     "attempts)\n", n.c_str(),
		     black ? "blacklisted" : "delayed");
		report(sregs_[SREG_X_CODE] < 4 ? Result::Error :
		       black ? Result::Blacklisted : Result::Delayed);
		return -1;
	}
	attempt_number_ = n;
	const u32 least = onhook_after_in_ ? r.onhook_after_in_ms :
					     r.onhook_min_ms;
	if (onhook_ms_ && least && now - onhook_ms_ < least) {
		const u64 left = least - (now - onhook_ms_);
		if (number)
			copy_dial(dial_string_, sizeof(dial_string_), number);
		dial_wait_at_ms_ = now + left;
		command_ = false;
		logf("dial: %" PRIu64 " ms more on hook first\n", left);
		return 1;
	}
	return 0;
}

/* see dcore.h */
void Modem::list_attempts(national::CallAttempts::Verdict v)
{
	for (const std::string &n :
	     attempts_.listed(v, host_.now_ms(), rules())) {
		puts(n);
		crlf();
	}
}

/* the MNP 10 dial modifiers in number, up to a ';' (as the DeskPorte:
   K sets )M1, J sets *H1, O sets Microcom's \N2)M1@M18*H1, each for
   this call alone; Microcom's \N2 is MNP reliable, our \N5).  Call progress skips these letters. */
Modem::DialMods Modem::read_dial_mods(const char *number)
{
	DialMods m;
	for (const char *p = number; *p && *p != ';'; p++) {
		switch (std::toupper(static_cast<unsigned char>(*p))) {
		case 'K':
			m.cell = true;
			break;
		case 'J':
			m.start = 1;
			break;
		case 'O':
			m.cell = m.reliable = true;
			m.level = 18;
			m.start = 1;
			break;
		default:
			break;
		}
	}
	return m;
}

/* *H for this call: 0 none, 1 the start at V.22 (1200 bit/s), 2 at
   V.32bis 4800 bit/s; a dial modifier (J, O) wins over S-register
   SREG_MNP10_START on the call we dial */
s16 Modem::mnp10_start_mode() const
{
	if (caller_ && dial_mods_.start >= 0)
		return dial_mods_.start;
	return static_cast<s16>(sregs_[SREG_MNP10_START]);
}

/* ATD<number>, ATDL (number NULL: the last one again): call progress and
   the call; on a call held after a ';', number is dialled on it (a
   blank for none: the pump goes on to the handshake); 0, or -1 */
s16 Modem::dial(const char *number)
{
	if (dialed_) {
		size_t len = strlen(dialing_);
		if (!number || len >= sizeof(dialing_) - 1)
			return -1;
		copy_dial(dialing_ + len, sizeof(dialing_) - len,
			  *number ? number : " ");
		logf("dial more: %s\n", dialing_);
		dialed_ = false;
		command_ = false;
		return 0;
	}
	if (number)
		copy_dial(dial_string_, sizeof(dial_string_), number);
	strcpy(dialing_, dial_string_);
	dial_mods_ = read_dial_mods(dialing_);
	logf("dial: %s\n", dialing_);
	dp_requested_ = 0;
	/* (on a voice call's held line: call progress there, as after the
	   number is dialled, its answer tone to come) */
	bool held = voice_held_;
	if (dial_start())
		return -1;
	voice_held_ = false;
	if (start_call(held))
		return -1;
	if (sregs_[SREG_LEASED])
		leased_role_ = Leased::Dial;
	if (leased_direct())
		later(Later::ChangeDp, 0);
	return 0;
}

/* see dcore.h */
s32 Modem::varc_narrow() const
{
	if (!wideband() || !DP_IS_VARC(sregs_[SREG_DP]) || srate_ % 8000 ||
	    frag_ % (srate_ / 8000))
		return 1;
	return srate_ / 8000;
}

/* see dcore.h */
bool Modem::leased_direct() const
{
	/* (V.ARC on a wideband line: call progress and V.8 at 8000 Hz
	   first, varc_narrow()) */
	if ((wideband() && varc_narrow() == 1) || clear_channel())
		return true;
	if (!sregs_[SREG_LEASED])
		return false;
	/* (V.wb's is refused below 48000 Hz at once) */
	const DpDriver *d = dp_driver(sregs_[SREG_DP]);
	if (d && (d->flags & DPF_LEASED))
		return true;
	/* V.91 on a 4-wire digital circuit: from INFO on, with no V.8
	   (8.8/V.91); a G.711 line at 8000 Hz alone */
	return sregs_[SREG_DP] == DP_V91 && four_wire() && srate_ == 8000 &&
		!host_.analog_line(const_cast<Modem &>(*this));
}

/* +CBST's <speed> as a V.110 user rate (27.007 6.7), 0 for none */
s32 Modem::cbst_rate() const
{
	switch (kept("+CBST")[0]) {
	case 65: return 300;
	case 66: return 1200;
	case 68: return 2400;
	case 70: return 4800;
	case 71: return 9600;
	case 75: return 14400;
	case 79: return 19200;
	case 80: return 28800;
	case 81: return 38400;
	case 83: return 56000;
	default: return 0;
	}
}

/* see dcore.h */
s32 Modem::cbst_frame_rate() const
{
	const s32 user = cbst_rate();
	if (kept("+CBST")[1])
		return user;
	switch (user) {
	case 14400: return 19200;
	case 28800: return 38400;
	default: return user;
	}
}

/* see dcore.h */
bool Modem::clear_channel() const
{
	Modem &self = const_cast<Modem &>(*this);
	if (srate_ != 8000 || host_.analog_line(self))
		return false;
	return sregs_[SREG_DP] == DP_CLEAR || host_.clear_line(self);
}

/* see dcore.h */
bool Modem::relay_channel() const
{
	Modem &self = const_cast<Modem &>(*this);
	return srate_ == 8000 && mode_ == MODEM_MODE_DATA &&
	       host_.relay_line(self);
}

/* see dcore.h */
s32 Modem::varc_offer() const
{
	static const s32 mode_dp[] = { 0, DP_VARC, DP_VARCQ, DP_VARCP };
	const u32 id = sregs_[SREG_DP];
	if (mode_ != MODEM_MODE_DATA || leased() || relay_channel() ||
	    clear_channel())
		return 0;
	if (DP_IS_VARC(id))
		return static_cast<s32>(id);
	const u32 *b = kept("+VARCBIS");
	return b && b[0] < std::size(mode_dp) ? mode_dp[b[0]] : 0;
}

/* see dcore.h */
bool Modem::varc_wires() const
{
	if (DP_IS_VARC(sregs_[SREG_DP]))
		return ms_two_wire_;
	const u32 *b = kept("+VARCBIS");
	return b && b[1] == 1;
}

/* see dcore.h */
bool Modem::v8bis_call() const
{
	Modem &self = const_cast<Modem &>(*this);
	const u32 *a = kept("+A8E");
	u32 id = sregs_[SREG_DP];
	if (!a || a[3] != 1 || mode_ != MODEM_MODE_DATA || leased() ||
	    relay_channel() || clear_channel())
		return false;
	if (host_.analog_line(self) && id == DP_CLEAR)
		id = DP_V34;
	return id == DP_V8 || id == DP_V34 || id == DP_V90 ||
	       id == DP_V91 || id == DP_V92 || id == DP_VCVM ||
	       DP_IS_VARC(id) || id == DP_K56 ||
	       id == DP_X2;
}

/* see dcore.h */
bool Modem::dsvd_offered() const
{
	const u32 *d = kept("+DSVD");
	return d && d[0] == 1 && v8bis_call();
}

/* see dcore.h */
bool Modem::asvd_offered() const
{
	const u32 *a = kept("+ASVD");
	return a && a[0] == 1 && v8bis_call();
}

/* see dcore.h */
void Modem::dsvd_close_voice()
{
	if (link_)
		link_->close_voice();
}

/* see dcore.h */
bool Modem::usr_feature_now(int mode, int enable, int disable)
{
	const int sw = dlink::USR_SWITCHED;
	if (!link_ || mode < 1 || mode > 2 || enable < 0 || disable < 0 ||
	    (enable & ~sw) || (disable & ~sw) || (enable & disable))
		return false;
	return link_->usr_start(static_cast<dlink::UsrMode>(mode),
				static_cast<u8>(enable),
				static_cast<u8>(disable));
}

/* see dcore.h */
bool Modem::has_voice()
{
	return host_.dsvd_voice(*this) || dsvd_path_;
}

/* struct dp_voice's state(): the voice path opened or closed */
void Modem::voice_state_cb(void *ctx, int on)
{
	Modem *m = static_cast<Modem *>(ctx);
	m->logf("V.61: voice channel %s\n", on ? "open" : "closed");
	if (m->host_.dsvd_voice(*m))
		m->host_.dsvd_voice_state(*m, on != 0);
	else if (m->dsvd_path_)
		m->dsvd_path_->state(on != 0);
}

/* struct dp_voice's mic(): up to n samples of the near speech */
int Modem::voice_mic_cb(void *ctx, s16 *pcm, int n)
{
	Modem *m = static_cast<Modem *>(ctx);
	s16 k = static_cast<s16>(n > 32767 ? 32767 : n);
	if (m->host_.dsvd_voice(*m))
		return m->host_.dsvd_mic(*m, pcm, k);
	return m->dsvd_path_ ? m->dsvd_path_->mic(pcm, k) : 0;
}

/* struct dp_voice's ear(): n samples of the far speech */
void Modem::voice_ear_cb(void *ctx, const s16 *pcm, int n)
{
	Modem *m = static_cast<Modem *>(ctx);
	s16 k = static_cast<s16>(n > 32767 ? 32767 : n);
	if (m->host_.dsvd_voice(*m))
		m->host_.dsvd_ear(*m, pcm, k);
	else if (m->dsvd_path_)
		m->dsvd_path_->ear(pcm, k);
}

/* struct dp_relay's state(): the Host's */
int Modem::relay_state_cb(void *ctx, s32 *tx, s32 *rx)
{
	Modem *m = static_cast<Modem *>(ctx);
	return m->host_.relay_state(*m, tx, rx);
}

/* struct dp_relay's read(): the Host's */
int Modem::relay_read_cb(void *ctx, unsigned char *buf, int max)
{
	Modem *m = static_cast<Modem *>(ctx);
	return static_cast<int>(m->host_.relay_read(*m, buf, max));
}

/* struct dp_relay's write(): the Host's */
int Modem::relay_write_cb(void *ctx, const unsigned char *buf, int n)
{
	Modem *m = static_cast<Modem *>(ctx);
	return static_cast<int>(m->host_.relay_write(*m, buf, n));
}

/* call progress has dialled up to the ';': the call is held in command
   state, and the rest of the ATD line runs (OK when there is none) */
void Modem::dialed()
{
	char cmd[sizeof(dial_rest_)];
	s16 ret;

	dialed_ = true;
	command_ = true;
	if (!dial_rest_[0]) {
		report(Result::Ok);
		return;
	}
	dsp::copy_array(cmd, dial_rest_);
	dial_rest_[0] = '\0';
	logf("run cmd: %s\n", cmd);
	ret = at_command(cmd);
	if (ret < 0)
		report(Result::Error);
	else if (!ret)
		report(Result::Ok);
}

/* ATO: on a held call the handshake (as ATD); in online command state
   back online with CONNECT; -1 otherwise */
s16 Modem::online()
{
	if (dialed_)
		return dial("");
	if (state_ != COMMAND_ONLINE)
		return -1;
	command_ = false;
	set_state(ONLINE);
	report(Result::Connect);
	return 0;
}

/* ATA: the answering pump after the answer delay (S92 s, or 10 ms), on
   the held call (call-back: we answer the call we dialled) or a new
   one; -1 if a pump runs already or the call cannot start */
s16 Modem::answer(bool adaptive)
{
	u32 delay =
		sregs_[SREG_ANS_DELAY] ?
			static_cast<u32>(sregs_[SREG_ANS_DELAY]) *
				srate_ :
			srate_ / 100;
	/* a voice call's held line: off hook a while already */
	bool held = voice_held_;

	/* (and a clear channel or a relayed call has no answer tone to
	   hold back) */
	if (held || clear_channel() || relay_channel())
		delay = srate_ / 100;
	voice_held_ = false;

	if (dialed_) {
		dialed_ = false;
		command_ = false;
		caller_ = false;
		setup_config();
		link_->exit();
		if (link_init()) {
			log_printf(1, "err: %s: cannot set up the link\n",
				   name_);
			hup(true);
			return -1;
		}
		dp_requested_ = 0;
		later(Later::ChangeDp, delay);
		return 0;
	}
	if (dp_) {
		log_printf(1, "err: %s: answer: a pump runs\n", name_);
		return -1;
	}
	if (started_ && !held && stop_call())
		return -1;
	caller_ = false;
	dp_requested_ = 0;
	if (sregs_[SREG_LEASED])
		leased_role_ = Leased::Answer;
	/* adaptive answer: +FAA=1 in data or fax mode (from fax mode the
	   data answer runs, in data mode, until a fax is found), or the
	   program's own fax receiver in data mode */
	fax_caller_ = false;
	cng_->init(srate_);
	cng_cut_ = 0;
	answer_tone_at_ = 0;
	/* (class 6 answers so whatever +FAA says, as ZyXEL's do) */
	bool z6 = mode_ == MODEM_MODE_FAX && fax_class_ == 6;
	if (adaptive && (z6 || (kept("+FAA")[0] &&
				(mode_ == MODEM_MODE_DATA ||
				 (mode_ == MODEM_MODE_FAX && !fax2_class()))))) {
		adapt_ = mode_ == MODEM_MODE_FAX ? Adapt::Fax : Adapt::Data;
		set_mode(MODEM_MODE_DATA);
		logf("adaptive answer (+FAA=1, from %s mode)\n",
		     adapt_ == Adapt::Fax ? "fax" : "data");
	} else if (fax_detect_ && mode_ == MODEM_MODE_DATA) {
		adapt_ = Adapt::Detect;
	}
	later(Later::ChangeDp, delay);
	return start_call(held);
}

/* adaptive answer: the call we answer is a fax machine's (why: its
   CNG, its V.8 CM, T.38).  With +FAA=1: FAX to the DTE, class 1
   (+FCLASS=1), the fax engine as the answerer after the answer tone
   sent already (its CED cut short), its CONNECT for +FTH=3 to follow.
   From class 6 (ZyXEL's): class 6's engine, no FAX.  For the program's fax receiver (Options::fax_detect): fax_caller(),
   and after a V.8 CM no more data answer (the line silent) */
void Modem::fax_found(const char *why)
{
	if (fax_caller_ || adapt_ == Adapt::Off)
		return;
	/* (from class 6: class 6's engine, its CONNECT FAX later) */
	bool z6 = adapt_ == Adapt::Fax && fax_class_ == 6;
	fax_caller_ = true;
	if (!z6)
		fax_class_ = 1;
	logf("adaptive answer: a fax call (%s)\n", why);
	if (adapt_ == Adapt::Detect) {
		adapt_ = Adapt::Off;
		if (!starts_with(why, "CNG"))
			run_ = Run::None;
		return;
	}
	u64 sent = count_ > answer_tone_at_ && answer_tone_at_ ?
		(count_ - answer_tone_at_) * 1000 / srate_ : 0;
	adapt_ = Adapt::Off;
	set_mode(MODEM_MODE_FAX);
	stats_.fax = true;
	if (z6) {
		fax_start();
		return;
	}
	report(Result::Fax);
	if (fax_start() == 0 && DCORE_HAS(FAX_answer_tone))
		FAX_answer_tone(fax_, static_cast<unsigned>(sent));
}

/* MDMPRM_ADAPTIVE: 1 while answering adaptively (a V.8 fax call, or
   a caller silent through the whole automode chain, told with
   DPSTAT_FAX), else 0 */
s16 Modem::adaptive_param() const
{
	if (caller_)
		return 0;
	switch (adapt_) {
	case Adapt::Detect:
	case Adapt::Data:
	case Adapt::Fax:
		return 1;
	default:
		return 0;
	}
}

/* the Host hangs up (DTR, HUPCL) */
void Modem::hangup()
{
	conf_close();
	if (dial_wait_at_ms_) {
		logf("dial: stopped while it waited on hook\n");
		dial_wait_at_ms_ = 0;
		command_ = true;
	}
	cadence_ = false;
	leased_stop();
	if (state_ != IDLE)
		set_cause(Cause::DtrOff);
	else if (voice_held_)
		stop_call();
	hup(true);
}

/* the Host hangs up, and whatever is due happens now */
void Modem::hangup_now()
{
	hangup();
	if (later_ != Later::None)
		later(later_, 0);
}

/* the line ended the call (the SIP call is over): at once; a voice
   dial's NO CARRIER, a voice call's end */
void Modem::line_dropped()
{
	if (voice_dialing_) {
		voice_dial_end(Result::NoCarrier);
		return;
	}
	if (voice_) {
		voice_line_gone();
		return;
	}
	if (voice_held_) {
		logf("voice: the line ended the held call\n");
		stop_call();
		return;
	}
	if (state_ != IDLE)
		set_cause(Cause::LineDropped);
	hangup_now();
}

/* see dcore.h */
void Modem::line_answered()
{
	if (!voice_dialing_)
		return;
	logf("voice dial: answered\n");
	voice_dialing_ = false;
	report(Result::Ok);
	command_ = true;
	commands_due_ = true;
}

/* see dcore.h: a data call not yet up keeps r for its end (a voice call
   taken as answered on its early media's tones ends with the line's
   line_dropped()) */
void Modem::line_failed(Result r)
{
	if (voice_dialing_) {
		voice_dial_end(r);
		return;
	}
	if (voice_ || state_ == IDLE || stats_.connected || have_result_)
		return;
	set_cause(r == Result::Busy ? Cause::Busy :
		  r == Result::NoAnswer ? Cause::NoAnswer : Cause::NoCarrier);
	result_ = r;
	have_result_ = true;
}

/* ATH (MODEM_HOOK_ON), ATH1: a call hangs up when the hook goes on;
   nothing if the hook is there already; the Host's result */
s16 Modem::hook(s16 state)
{
	if (state == MODEM_HOOK_ON) {
		leased_stop();
		callback_.clear();
		callback_at_ms_ = 0;
	}
	if (state == MODEM_HOOK_ON && voice_held_) {
		stop_call();
		return 0;
	}
	if (hook_ == state)
		return 0;
	if (state_ != IDLE) {
		set_cause(Cause::LocalHangup);
		hup(true);
	}
	return set_hook(state);
}

/* ATZ: the call hung up (its stop still to come), the line stopped or on
   hook; the S-registers, +MS, modem-on-hold, the kept parameters and
   data mode as at the start, the country's S8 and S24 again; 0 */
s16 Modem::reset()
{
	leased_stop();
	callback_.clear();
	callback_at_ms_ = 0;
	/* (V.54: the far end's loop 2 refused again, AT&T5) */
	test_.set_grant(false);
	const bool in_call = state_ != IDLE;
	if (in_call) {
		set_cause(Cause::DteReset);
		hup(true);
	} else if (started_) {
		stop_call();
	} else {
		set_hook(MODEM_HOOK_ON);
	}
	/* the call's log cleared (as Unimodem's diagnostics have it), but
	   for a call ATZ ended: that it did (AT#UD's 60=52) */
	stats_ = CallStats();
	if (in_call)
		stats_.cause = Cause::DteReset;
	set_state(IDLE);
	command_ = true;
	min_rate_ = MODEM_MIN_RATE;
	max_rate_ = MODEM_MAX_RATE;
	moh_off_ = 0;
	moh_timer_ = 5;
	moh_req_ = 0;
	link_req_ = 0;
	max_rx_rate_ = 0;
	tres_ = 0;
	sregs_init();
	kept_init();
	fax2_reset();
	text_reset();
	sregs_[SREG_DIAL_PAUSE_TIME] = homolog_->params->DialPauseTime;
	sregs_[SREG_FLASH_TIMER] = homolog_->params->HookFlashTime;
	set_mode(MODEM_MODE_DATA);
	return 0;
}

/* +FCLASS: data, fax or voice; the voice engine stops when voice is
   left, its line held off hook (V.253 5.3.2: ATA or ATD then starts
   the fax or data handshake on the call) unless it was dialling; 0 */
s16 Modem::set_mode(enum MODEM_MODE mode)
{
	if (mode == mode_)
		return 0;
	if (mode_ == MODEM_MODE_VOICE && voice_) {
		/* (the handset's alone: no call to hold) */
		if (voice_dialing_ || mode == MODEM_MODE_VOICE ||
		    voice_device_ == VOICE_DEVICE_HANDSET)
			voice_stop();
		else
			voice_hold();
	}
	mode_ = mode;
	return 0;
}

/* ATL, ATM: the speaker on at S30 with ATM2, else off */
void Modem::update_speaker()
{
	set_speaker(sregs_[SREG_SPEAKER_CONTROL] == 2 ?
		    sregs_[SREG_SPEAKER_VOLUME] : 0);
}

/* the speaker at volume (0 off): the Host told, and the program's
   speaker (Options::speaker) when the volume changes, which then has
   the line's samples in process() */
void Modem::set_speaker(s16 volume)
{
	const s16 was = speaker_on_;

	speaker_on_ = volume;
	host_.speaker(*this, volume);
	if (speaker_path_ && volume != was)
		speaker_path_->volume(volume, srate_);
}

/* the network's G.711 law, for this call's pumps and the next ones' */
void Modem::set_line_law(s16 law)
{
	if (law == line_law_)
		return;
	line_law_ = law;
	if (dp_runtime_ && law)
		dp_runtime_set_law(dp_runtime_, law);
}

/*
 *    result codes and the call's statistics
 */

/* V.cvm's block from +CVM's settings; S44 and S45 from the pump's
   figures of the call (the last one's, once it has ended) */
void Modem::vcvm_refresh()
{
	const u32 *c = kept("+CVM");
	if (c) {
		vcvm_.modes = static_cast<int>(c[0]);
		vcvm_.rate = static_cast<int>(c[1]);
		vcvm_.report = static_cast<int>(c[2]);
	}
	if (vcvm_.on) {
		sregs_[SREG_VCVM_TONES] = static_cast<unsigned char>(
			std::min(vcvm_.tones_rx, 255));
		sregs_[SREG_VCVM_RENEGS] =
			static_cast<unsigned char>(std::min(vcvm_.renegs, 255));
	}
}

/* result r to the DTE (unless ATQ1), in words (ATV1) or as a number; a
   CONNECT after the lines AT&A asks for, with the receive rate in data
   mode (unless ATX0) and AT\V's protocol.  V.250 6.2.6: in words,
   <CR><LF> before the result and after it (S3 S4); as a number, the
   number and S3 only */
void Modem::report(Result r)
{
	bool verbose = sregs_[SREG_VERBOSE] != 0;
	std::string line;

	/* (the result has its own header: the information text's is not
	   due now) */
	text_head_ = false;

	/* (a configurator on the DTE's screen ends first: a RING) */
	conf_close();
	/* #CLS=8's line taken (ATA, ATD, #VLS=1): VCON for its OK */
	if (vcon_next_ && r != Result::Ring) {
		if (r == Result::Ok)
			r = Result::Vcon;
		vcon_next_ = false;
	}
	logf("result: %s\n", result_text[static_cast<s16>(r)]);
	if (sregs_[SREG_QUIET])
		return;
	if (verbose)
		crlf();
	if (r == Result::Connect) {
		u16 a = sregs_[SREG_CONNNECT_MSG_FORMAT];
		s16 m = modulation(dp_stats_, dp_);
		v8_reports();
		if (mode_ == MODEM_MODE_DATA)
			connect_reports(m);
		/* V.18's automoding: the mode found, as +MV18S numbers it
		   (1 V.18's own, with another V.18 modem) */
		if (mv18r_ && sregs_[SREG_DP] == DP_V18) {
			s16 n = m == DP_V18 ? 1 : m == DP_BAUDOT ? 2 :
				m == DP_DTMFTXT ? 3 : m == DP_EDT ? 4 :
				m == DP_V21 ? 5 : m == DP_V23 ? 6 :
				m == DP_B103 ? 7 : 0;
			if (n) {
				puts("+MV18R: " + dec(n));
				crlf();
			}
		}
		const char *comp = compression_name();
		if ((a & 1) && (m || verbose)) {
			const char *name = dp_name(m);
			if (verbose)
				line = std::string("Modulation: ") +
					(name ? name : "NONE");
			else
				line = dec(1000 + m);
			puts(line);
			crlf();
		}
		if (a & 2) {
			if (verbose)
				line = std::string("Protocol: ") +
					protocol_name();
			else
				line = dec(cfg_.ec ? 77 : cfg_.mnp_on ? 78 : 76);
			puts(line);
			crlf();
		}
		if ((a & 3) == 3) {
			const std::string_view c = comp;
			if (verbose)
				line = "Compression: " + std::string(c);
			else
				line = dec(c == "MNP5" || c == "MNP7" ? 66 :
					   c == "V42bis" ? 67 :
					   c == "V44" || c == "ADC" ? 68 :
					   c == "ZSTD" ? 70 : 69);
			puts(line);
			crlf();
		}
		if ((a & 4) && verbose && tx_rate_) {
			line = "TxRate: " + dec(tx_rate_);
			puts(line);
			crlf();
		}
	}
	/* V.cvm's CONNECT: the coded rate and /CVM (12.2 c)/V.cvm); PEP's
	   Telebit's CONNECT FAST in words, its rate in the number */
	bool cvm = modulation(dp_stats_, dp_) == DP_VCVM;
	const std::string rate = modulation(dp_stats_, dp_) == DP_PEP ?
		std::string("FAST") : dec(rx_rate_) + (cvm ? "/CVM" : "");
	if (r == Result::Connect && mode_ == MODEM_MODE_DATA && rx_rate_ &&
	    sregs_[SREG_X_CODE]) {
		if (!verbose) {
			line = dec(connect_code(rx_rate_));
		} else if (sregs_[SREG_CONNECT_PROTOCOL]) {
			const std::string_view comp = compression_name();
			line = "CONNECT " + rate + "/" + protocol_name();
			/* ETC, as 3Com's cards show it after the error
			   correction */
			if (etc_on())
				line += "/ETC";
			if (comp != "NONE")
				line += "/" + std::string(comp);
		} else {
			line = "CONNECT " + rate;
		}
	} else if (r == Result::Ring && kept("+CRC")[0]) {
		/* +CRC=1: the call's type, in words whatever V says */
		line = std::string("+CRING: ") +
			(clear_channel() ? "SYNC" : "VOICE");
	} else if (verbose) {
		line = result_text[static_cast<s16>(r)];
	} else if (r == Result::FcError) {
		line = "+F4";           /* (T.31 8.4.1) */
	} else {
		line = dec(r == Result::Fax ? 88 : r == Result::Data ? 89 :
			   r == Result::Vcon ? 90 : r == Result::Delayed ? 24 :
			   r == Result::Blacklisted ? 32 :
			   static_cast<s16>(r));
	}
	puts(line);
	if (verbose)
		crlf();
	else
		put_text(reinterpret_cast<const char *>(
				 &sregs_[SREG_CR_CHAR]), 1);
}

/* ATI11: the last call's statistics (or this one's), a row each: its
   label padded to 36 columns, then the value; "No Previous Call" before
   the first */
void Modem::call_stats()
{
	auto row = [this](const std::string &label, const std::string &value) {
		std::string line = label;
		if (line.size() < 36)
			line.append(36 - line.size(), ' ');
		puts(line + value);
		crlf();
	};
	auto number = [&row](const char *label, u64 n) {
		row(label, dec(n));
	};
	auto decibels = [&row](const char *label, f64 db) {
		row(label, fixed(db, 1));
	};

	if (!stats_.call) {
		puts("No Previous Call");
		crlf();
		return;
	}
	row("Description", "Status");
	row("-----------", "------");
	if (stats_.fax) {
		row("Last Connection", stats_.connected ? "Fax" : "None");
	} else if (!stats_.connected) {
		row("Last Connection", "None");
	} else {
		const struct dp_stats &d = dp_stats_;
		const dlink::Stats &l = link_->stats();
		const char *name = dp_name(stats_.dp);
		row("Last Connection", name ? name : "Unknown");
		number("Initial Transmit Carrier Rate", stats_.tx0);
		number("Initial Receive Carrier Rate", stats_.rx0);
		number("Final Transmit Carrier Rate",
		       stats_.ended ? stats_.tx1 : tx_rate_);
		number("Final Receive Carrier Rate",
		       stats_.ended ? stats_.rx1 : rx_rate_);
		if (d.have & DP_STATS_LINE) {
			row("Symbol Rate (Tx/Rx)",
			    dec(lrint(d.sym_tx)) + "/" + dec(lrint(d.sym_rx)));
			auto carrier = [](f32 hz) {
				return hz > 0 ? dec(lrint(hz)) :
						std::string("PCM");
			};
			row("Carrier Frequency (Hz, Tx/Rx)",
			    carrier(d.carrier_tx) + "/" +
			    carrier(d.carrier_rx));
		}
		row("Protocol Negotiation Result", protocol_name());
		row("Data Compression Result", compression_name());
		if (d.have & (DP_STATS_CODING_TX | DP_STATS_CODING_RX)) {
			/* each direction's V.34 coding, "-" for one without
			   (PCM) */
			auto both = [&d](auto what) {
				return (d.have & DP_STATS_CODING_TX ?
					what(d.coding_tx) : std::string("-")) +
					"/" +
					(d.have & DP_STATS_CODING_RX ?
					 what(d.coding_rx) : std::string("-"));
			};
			auto on = [](int v) {
				return std::string(v ? "ON" : "OFF");
			};
			row("Trellis Code (Tx/Rx)",
			    both([](const dp_coding &c) {
				    return dec(c.states) + "S-4D";
			    }));
			row("Nonlinear Encoding (Tx/Rx)",
			    both([&on](const dp_coding &c) {
				    return on(c.nonlinear);
			    }));
			row("Precoding (Tx/Rx)",
			    both([&on](const dp_coding &c) {
				    return on(c.precoding);
			    }));
			row("Shaping (Tx/Rx)",
			    both([&on](const dp_coding &c) {
				    return on(c.shaping);
			    }));
		}
		if (d.have & DP_STATS_SNR)
			decibels("Estimated SNR (dB)", d.snr);
		if (stats_.samples) {
			f64 rx = 10 * log10(stats_.rx_pow / stats_.samples /
					       DP_DBM0_POWER + 1e-9);
			/* the noise the SNR implies, as Lucent's modems
			   give it: the received power less the SNR */
			if (d.have & DP_STATS_SNR)
				decibels("Estimated Noise Level (dBm0)",
					 rx - d.snr);
			decibels("Receive Signal Power Level (dBm0)", rx);
			decibels("Transmit Signal Power Level (dBm0)",
				 10 * log10(stats_.tx_pow / stats_.samples /
					    DP_DBM0_POWER + 1e-9));
		}
		if (d.have & DP_STATS_RTD) {
			row("Round Trip Delay (ms)", dec(d.rtd));
		}
		if (d.have & DP_STATS_NEAR_ECHO)
			decibels("Near Echo Level (dBm0)", d.near_echo);
		if (d.have & DP_STATS_FAR_ECHO)
			decibels("Far Echo Level (dBm0)", d.far_echo);
		if (d.have & DP_STATS_FREQ_OFFSET)
			/* (no "-0.0") */
			row("Carrier Frequency Offset (Hz)",
			    fixed(fabs(d.freq_offset) < 0.05 ? 0 :
				  d.freq_offset, 1));
		if (d.have & DP_STATS_TIMING_OFFSET)
			row("Timing Offset (ppm)",
			    dec(lrint(d.timing_offset)));
		if (d.have & DP_STATS_PCM)
			row("PCM Encoding", d.pcm_alaw ? "A-law" : "u-law");
		if (d.have & DP_STATS_DIL) {
			std::string rb;
			for (s16 j = 0; j < 6; j++)
				if (d.robbed_bits & (1 << j))
					rb += (rb.empty() ? "" : ",") +
						dec(j + 1);
			decibels("Digital Loss (dB)", d.digital_loss);
			row("Robbed Bit Frames", rb.empty() ? "None" : rb);
		}
		number("Characters Sent", l.tx_chars);
		number("Characters Received", l.rx_chars);
		if (cfg_.ec || cfg_.mnp_on) {
			number("Transmit Frame Count", l.tx_frames);
			number("Transmit Frame Error Count", l.tx_again);
			number("Receive Frame Count", l.rx_frames);
			number("Receive Frame Error Count", l.rx_errors);
		}
		if (d.have & DP_STATS_PEP) {
			/* Telebit's S70 and S72, S74 and S75 */
			row("PEP Line Rate (Tx/Rx)", dec(d.pep_tx_rate) +
			    "/" + dec(d.pep_rx_rate));
			number("PEP Packets Accepted", d.pep_good);
			number("PEP Packets Received Bad", d.pep_bad);
			row("PEP Micro Turns (Tx/Rx)", dec(d.pep_micro_tx) +
			    "/" + dec(d.pep_micro_rx));
		}
		number("Retrains by Local Modem", d.retrains_local);
		number("Retrains Requested by Remote Modem",
		       d.retrains_remote);
		number("Rate Renegotiation by Local Modem", d.renegs_local);
		number("Rate Renegotiation by Remote Modem", d.renegs_remote);
	}
	if (stats_.connected) {
		u32 s = ((stats_.ended ? stats_.end :
			       static_cast<u32>(host_.now_ms())) -
			      stats_.up) / 1000;
		row("Call Duration", dec(s / 3600) + ":" + dec(s / 60 % 60, 2) +
		    ":" + dec(s % 60, 2));
	}
	if (stats_.ended)
		row("Call Termination Cause",
		    cause_text[static_cast<s16>(stats_.cause)]);
}

/* ATI12: the last PEP call's carriers (Telebit's S71, S73 and S76), a
   row each that is used either way or measured: its bin, its frequency,
   its bits each way and the line's noise there; "No PEP Call" without
   one */
void Modem::pep_stats()
{
	const struct dp_stats &d = dp_stats_;
	if (!stats_.call || !(d.have & DP_STATS_PEP)) {
		puts("No PEP Call");
		crlf();
		return;
	}
	puts("Bin   Hz      Tx  Rx  Noise (dBm0)");
	crlf();
	for (s16 k = 1; k < DP_STATS_PEP_BINS; k++) {
		if (!d.pep_tx_bits[k] && !d.pep_rx_bits[k] &&
		    d.pep_noise[k] == 0)
			continue;
		std::string line = dec(k);
		line.append(6 - line.size(), ' ');
		std::string hz = fixed(k * 7.8125, 1);
		line += hz;
		line.append(14 - line.size(), ' ');
		line += dec(d.pep_tx_bits[k]);
		line.append(18 - line.size(), ' ');
		line += dec(d.pep_rx_bits[k]);
		line.append(22 - line.size(), ' ');
		line += fixed(d.pep_noise[k], 1);
		puts(line);
		crlf();
	}
}

/* AT&V1: the last call's statistics (or this one's) as Rockwell's
   controllers print them (the RC56 family's V.90 build, in its own
   order): each label padded with dots to 28 columns, a space, the
   value; "No Previous Call" before the first.  A call that never came
   up (and a fax call) has the termination reason only.  The values
   are ours where we have them: the rates as Rockwell's tables have
   them (thirds of 8000 rounded, 50667), the protocol and compression
   in its words, Line QUALITY from the receiver's normalised MSE (128
   at an MSE of the points' minimum distance squared, 0 to 255), Rx
   LEVEL the receive power in -dBm0, RBS Pattern the robbed bit frames
   (bit 0 the first of 6, hex) and Digital Pad the digital loss the
   DIL found; N/A for what we do not measure (the DSP's state numbers,
   its EQM sum, the rate drop) */
void Modem::rockwell_stats()
{
	auto row = [this](const char *label, const std::string &value) {
		std::string line = label;
		if (line.size() < 28)
			line.append(28 - line.size(), '.');
		puts(line + " " + value);
		crlf();
	};
	/* a rate as Rockwell's: thirds of 8000 bit/s rounded */
	auto rate = [](u32 r) {
		long thirds = lrint(r * 3.0 / 8000);
		if (r >= 25000 && r % 1000 &&
		    fabs(thirds * 8000.0 / 3 - r) < 2)
			r = static_cast<u32>(lrint(thirds * 8000.0 / 3));
		return dec(r) + " BPS";
	};
	auto highest = [](u32 a, u32 b, const u32 *h, u8 n) {
		u32 m = a > b ? a : b;
		for (u8 i = 0; i < n; i++)
			if (h[i] > m)
				m = h[i];
		return m;
	};
	static const std::string na = "N/A";

	if (!stats_.call) {
		puts("No Previous Call");
		crlf();
		return;
	}
	const char *reason = "NONE";
	if (stats_.ended) {
		switch (stats_.cause) {
		case Cause::None:
			break;
		case Cause::LocalHangup:
		case Cause::DteReset:
		case Cause::DtrOff:
		case Cause::Security:
			reason = "LOCAL REQUEST";
			break;
		case Cause::AnyKey:
			reason = "KEY ABORT";
			break;
		case Cause::RemoteCleardown:
			reason = "GSTN CLEARDOWN";
			break;
		case Cause::LineDropped:
			reason = "LINK DISCONNECT";
			break;
		case Cause::CarrierLost:
			reason = "CARRIER LOSS";
			break;
		case Cause::TrainingFailed:
			reason = stats_.connected ? "RETRAIN FAILURE" :
						    "NO CONNECT";
			break;
		case Cause::ProtocolFailure:
			reason = "INCOMPATIBLE PROTOCOL";
			break;
		case Cause::NoDialtone:
		case Cause::Busy:
		case Cause::NoAnswer:
		case Cause::NoCarrier:
		case Cause::Sit:
			reason = "NO CONNECT";
			break;
		}
	}
	row("TERMINATION REASON", reason);
	if (stats_.fax || !stats_.connected)
		return;

	const struct dp_stats &d = dp_stats_;
	u32 tx = stats_.ended ? stats_.tx1 : tx_rate_;
	u32 rx = stats_.ended ? stats_.rx1 : rx_rate_;
	row("LAST TX rate", rate(tx));
	row("HIGHEST TX rate", rate(highest(stats_.tx0, tx, stats_.tx_hist,
					      stats_.tx_hist_n)));
	row("LAST RX rate", rate(rx));
	row("HIGHEST RX rate", rate(highest(stats_.rx0, rx, stats_.rx_hist,
					      stats_.rx_hist_n)));
	/* Rockwell's words: NONE, MNP, LAPM (CELLULAR for MNP 10, which we
	   have not); MNP5, V42Bis (V44 as Conexant's later builds; MNP7
	   ours) */
	row("PROTOCOL", protocol_name());
	std::string comp = compression_name();
	row("COMPRESSION", comp == "V42bis" ? "V42Bis" : comp);
	if (d.have & DP_STATS_NMSE) {
		long q = lrint(d.nmse * 128);
		row("Line QUALITY", dec(q < 0 ? 0 : q > 255 ? 255 : q, 3));
	} else {
		row("Line QUALITY", na);
	}
	if (stats_.samples) {
		long lvl = lrint(-10 * log10(stats_.rx_pow / stats_.samples /
					     DP_DBM0_POWER + 1e-9));
		row("Rx LEVEL", dec(lvl < 0 ? 0 : lvl > 99 ? 99 : lvl, 3));
	} else {
		row("Rx LEVEL", na);
	}
	row("Highest Rx State", na);
	row("Highest TX State", na);
	row("EQM Sum", na);
	if (d.have & DP_STATS_DIL) {
		row("RBS Pattern", hex(static_cast<u32>(d.robbed_bits & 0x3f),
				       2, true));
		row("Rate Drop", na);
		long pad = lrint(d.digital_loss);
		row("Digital Pad", pad <= 0 ? std::string("None") :
					      dec(pad) + "dB");
	} else {
		row("RBS Pattern", na);
		row("Rate Drop", na);
		row("Digital Pad", na);
	}
	row("Local Rtrn Count", dec(d.retrains_local, 2));
	row("Remote Rtrn Count", dec(d.retrains_remote, 2));
}

/* a call's rates now (V.59's txDataHistory and rxDataHistory): kept
   from CONNECT until it ends, each direction's when it changes (the
   oldest gone when there are RATE_HISTORY) */
void Modem::rate_history(u32 tx, u32 rx)
{
	if (!stats_.connected || stats_.ended)
		return;
	auto add = [](u32 *h, u8 &n, u32 v) {
		if (!v || (n && h[n - 1] == v))
			return;
		if (n == RATE_HISTORY) {
			std::copy(h + 1, h + n, h);
			n--;
		}
		h[n++] = v;
	};
	add(stats_.tx_hist, stats_.tx_hist_n, tx);
	add(stats_.rx_hist, stats_.rx_hist_n, rx);
}

/* AT#UD: the last call's statistics (or this one's) as Microsoft's
   Unimodem Diagnostics Command Reference Specification, version 1.0 (2
   July 1998; docs/specs/umud10.rtf): a line "DIAG <2A4D3263 key=value>"
   for each key we have (the log cleared by ATZ and the start of a
   call), keys and values in hexadecimal; its Tables 2-4
   for the call's setup and modes, V.58's codes (its Tables 6-9) for the
   modulation, error control, compression and why the call ended, the
   manufacturers' range (80 on) for V.44 and zstd.  The measures only
   some modulations have (V.8's CM and JM, NMSE, the far echo, V.34's
   INFO bits) are left out for the others */
void Modem::unimodem_diag()
{
	auto put = [this](u32 key, const std::string &value) {
		puts("DIAG <2A4D3263 " + hex(key, 0, true) + "=" + value + ">");
		crlf();
	};
	auto num = [&put](u32 key, u64 v, s16 width = 0) {
		put(key, hex(static_cast<u32>(v > 0xFFFFFFFFu ? 0xFFFFFFFFu : v),
			     width, true));
	};
	/* a level as -dBm, 0 to most */
	auto neg_db = [&num](u32 key, f64 db, s32 most) {
		long v = lrint(-db);
		num(key, static_cast<u64>(v < 0 ? 0 : v > most ? most : v), 2);
	};
	/* V.58's gstnModulationSchemeActive (Table 6) for a direction of
	   the call, pcm: that direction is PCM; -1 for one it has none
	   for */
	auto v58_modulation = [](s16 dp, bool pcm) -> s32 {
		const DpDriver *d = dp_driver(static_cast<u16>(dp));
		return !d ? -1 : pcm ? d->v58_pcm : d->v58;
	};

	put(0, "10");
	/* no call since the log was cleared: none at all, or ATZ ended
	   the one before (DteResetCommand) */
	if (!stats_.call) {
		put(1, "0");
		put(0x60, stats_.cause == Cause::DteReset ? "52" : "1");
		return;
	}
	/* the call's setup (Table 2): the remote's answer (or calling)
	   signal heard when it came up, else why it did not */
	u32 setup = 4;
	if (stats_.connected)
		setup = stats_.fax ? (stats_.caller ? 0x9 : 0xA) :
			(stats_.caller ? 0x7 : 0x8);
	else if (stats_.cause == Cause::NoDialtone)
		setup = 0x1;
	else if (stats_.cause == Cause::Busy)
		setup = 0x3;
	else if (stats_.cause == Cause::TrainingFailed ||
		 stats_.cause == Cause::ProtocolFailure)
		setup = stats_.caller ? 0x7 : 0x8;
	num(1, setup);
	if (stats_.connected) {
		/* Table 3: data or fax; Table 4: async, or V.80's
		   transparent or framed synchronous mode */
		num(2, stats_.fax ? 1 : 0);
		if (!stats_.fax)
			num(3, link_->sync() ? (link_->sync_framed() ? 2 : 1) :
			    0);
	}
	/* V.8's CM and JM: their octets in hexadecimal, quoted (as
	   V.250's Annex A has them) */
	auto octets = [&put](u32 key, const unsigned char *b, int n) {
		if (n <= 0)
			return;
		std::string v = "\"";
		for (int i = 0; i < n; i++)
			v += hex(b[i], 2, true);
		put(key, v + "\"");
	};
	octets(4, dp_stats_.v8_cm, dp_stats_.v8_cm_n);
	octets(5, dp_stats_.v8_jm, dp_stats_.v8_jm_n);
	if (stats_.connected && !stats_.fax) {
		const struct dp_stats &d = dp_stats_;
		const dlink::Stats &l = link_->stats();
		const dlink::Config &lc = link_->config();
		f64 rx = 0, tx = 0;
		if (stats_.samples) {
			rx = 10 * log10(stats_.rx_pow / stats_.samples /
					DP_DBM0_POWER + 1e-9);
			tx = 10 * log10(stats_.tx_pow / stats_.samples /
					DP_DBM0_POWER + 1e-9);
			neg_db(0x10, rx, 0x2B);
			neg_db(0x11, tx, 0x11);
			if (d.have & DP_STATS_SNR)
				neg_db(0x12, rx - d.snr, 0x5A);
		}
		/* the mean squared error, 100 (64) as large as the points'
		   minimum distance */
		if (d.have & DP_STATS_NMSE)
			num(0x13, static_cast<u32>(std::min(
				    lrint(d.nmse * 100 < 0 ? 0 : d.nmse * 100),
				    0xFFL)), 2);
		/* the echoes' loss: what we send over what comes back,
		   0-3F dB */
		if (stats_.samples && (d.have & DP_STATS_NEAR_ECHO))
			neg_db(0x14, d.near_echo - tx, 0x3F);
		if (stats_.samples && (d.have & DP_STATS_FAR_ECHO))
			neg_db(0x15, d.far_echo - tx, 0x3F);
		if (d.have & DP_STATS_FAR_DELAY)
			num(0x16, static_cast<u64>(d.far_echo_delay < 0 ? 0 :
						   d.far_echo_delay > 0x3F ?
						   0x3F : d.far_echo_delay), 2);
		if (d.have & DP_STATS_RTD)
			num(0x17, static_cast<u64>(d.rtd < 0 ? 0 :
						   d.rtd > 0xFFF ? 0xFFF :
						   d.rtd), 2);
		if (d.have & DP_STATS_INFO)
			num(0x18, d.info_bits, 8);
		bool line = d.have & DP_STATS_LINE;
		s32 m = v58_modulation(stats_.dp, line && d.sym_tx == 8000);
		if (m >= 0)
			num(0x20, static_cast<u32>(m));
		m = v58_modulation(stats_.dp,
				   !line || d.sym_rx == 8000);
		if (m >= 0)
			num(0x21, static_cast<u32>(m));
		if (line) {
			num(0x22, static_cast<u32>(lrint(d.sym_tx)), 4);
			num(0x23, static_cast<u32>(lrint(d.sym_rx)), 4);
			num(0x24, static_cast<u32>(lrint(d.carrier_tx)), 4);
			num(0x25, static_cast<u32>(lrint(d.carrier_rx)), 4);
		}
		num(0x26, stats_.tx0, 4);
		num(0x27, stats_.rx0, 4);
		num(0x30, d.carrier_losses > 0xFF ? 0xFF : d.carrier_losses, 2);
		num(0x31, d.renegs_local + d.renegs_remote, 2);
		/* retrains asked for (by either modem), and granted: the
		   pumps carry out every one */
		num(0x32, d.retrains_local + d.retrains_remote, 2);
		num(0x33, d.retrains_local + d.retrains_remote, 2);
		num(0x34, stats_.ended ? stats_.tx1 : tx_rate_, 4);
		num(0x35, stats_.ended ? stats_.rx1 : rx_rate_, 4);
		/* (0x82: ETC with either, Table 7) */
		num(0x40, etc_on() && (cfg_.ec || cfg_.mnp_on) ? 0x82 :
		    cfg_.ec ? 1 : cfg_.mnp_on ? 2 : 0);
		/* the error correction's frame size: the information
		   field we send */
		if (cfg_.ec)
			num(0x41, static_cast<u32>(lc.tx_info));
		else if (cfg_.mnp_on)
			num(0x41, static_cast<u32>(lc.mnp_info));
		/* the retransmission timer run out, the remote's asks to send
		   again */
		if (cfg_.ec || cfg_.mnp_on) {
			num(0x42, l.timeouts > 0xFF ? 0xFF : l.timeouts, 2);
			num(0x43, l.naks > 0xFF ? 0xFF : l.naks, 2);
		}
		const std::string_view c = compression_name();
		num(0x44, c == "V42bis" ? 0x1 :
		    c == "MNP5" || c == "MNP7" ? 0x80 :
		    c == "V44" ? 0x81 : c == "ZSTD" ? 0x82 : 0x0);
		/* V.42bis's dictionary (P1) */
		if (c == "V42bis")
			num(0x45, static_cast<u32>(lc.dict_size));
		/* &H: 0 none, 1 RTS/CTS (2: circuits 106/133), 2 XON/XOFF
		   (1: DC1/DC3), 3 both */
		static const unsigned char flow[] = { 0, 2, 1, 2 };
		u16 h = sregs_[SREG_FLOW_CONTROL];
		num(0x50, flow[h < 4 ? h : 0]);
		num(0x51, flow[h < 4 ? h : 0]);
		num(0x52, l.tx_chars, 8);
		num(0x53, l.rx_chars, 8);
		/* the characters lost each way (16-bit counters, held at
		   their most) */
		num(0x54, stats_.tx_lost > 0xFFFF ? 0xFFFF : stats_.tx_lost, 4);
		num(0x55, l.rx_lost > 0xFFFF ? 0xFFFF : l.rx_lost, 4);
		if (cfg_.ec || cfg_.mnp_on) {
			num(0x56, l.tx_frames, 8);
			num(0x57, l.rx_frames, 8);
			/* (16-bit counters, held at their most) */
			num(0x58, l.tx_again > 0xFFFF ? 0xFFFF : l.tx_again, 4);
			num(0x59, l.rx_errors > 0xFFFF ? 0xFFFF : l.rx_errors,
			    4);
		}
	}
	/* V.58's callCleared (Table 9), 2 while the call goes on */
	u32 cleared = 2;
	if (stats_.ended) {
		switch (stats_.cause) {
		case Cause::None: cleared = 0x0; break;
		case Cause::LocalHangup:
		case Cause::Security: cleared = 0x51; break;
		case Cause::AnyKey: cleared = 0x50; break;
		case Cause::DteReset: cleared = 0x52; break;
		case Cause::DtrOff: cleared = 0x20; break;
		case Cause::RemoteCleardown: cleared = 0x41; break;
		case Cause::LineDropped: cleared = 0x2E; break;
		case Cause::CarrierLost: cleared = 0x3C; break;
		case Cause::NoDialtone: cleared = 0x2F; break;
		case Cause::Busy: cleared = 0x33; break;
		case Cause::NoAnswer: cleared = 0x2C; break;
		case Cause::TrainingFailed: cleared = 0x3D; break;
		case Cause::ProtocolFailure: cleared = 0x5B; break;
		case Cause::NoCarrier:
		case Cause::Sit: cleared = 0x2C; break;
		}
	}
	num(0x60, cleared);
}

/*
 *    timers and events
 */

/* events (mask) due ms from now: the timer's deadline is that */
void Modem::schedule_event(u16 mask, u32 ms)
{
	new_event_ |= mask;
	timer_at_ = static_cast<u32>(host_.now_ms()) + ms;
	timer_on_ = true;
}

/* the timer's events, if its deadline has passed; a voice dial's
   timers */
void Modem::poll()
{
	u16 ev;

	/* (a call stopped while its line had no audio: at once) */
	if (later_ == Later::Stop &&
	    host_.now_ms() - samples_at_ms_ >= STOP_IDLE_MS)
		later(Later::Stop, 0);

	if (voice_dialing_ && !voice_dial_digits_)
		voice_dial_check();
	if (timer_on_ &&
	    static_cast<s32>(host_.now_ms() - timer_at_) >= 0) {
		timer_on_ = false;
		event_ |= new_event_;
		new_event_ = 0;
	}
	leased_poll();
	zsec_poll();
	dial_wait_poll();
	if (pp_state_ || !pp_q_.empty() || !pp_wire_.empty() ||
	    !pp_text_.empty())
		pp_pump();
	if (test_end_ms_ &&
	    static_cast<s64>(host_.now_ms() - test_end_ms_) >= 0) {
		test_end_ms_ = 0;
		logf("the test's time (S18) is over\n");
		test_end(true);
	}
	conf_poll();
	cadence_poll();
	if (!event_)
		return;
	ev = event_;
	event_ = 0;
	events(ev);
}

/* a dial that waited for the country's time on hook (dial_rules()):
   the call when it is due */
void Modem::dial_wait_poll()
{
	if (!dial_wait_at_ms_ ||
	    static_cast<s64>(host_.now_ms() - dial_wait_at_ms_) < 0)
		return;
	dial_wait_at_ms_ = 0;
	logf("dial: the time on hook is over\n");
	if (dial(nullptr)) {
		command_ = true;
		report(Result::Error);
	}
}

/* a leased line's call again (AT&L1), when the modem is idle: the one
   that ended, LEASED_AGAIN_MS after its NO CARRIER; else with S0 set an
   answer, with no ring (once a command line has come since the last
   local hang up) */
void Modem::leased_poll()
{
	if (!sregs_[SREG_LEASED]) {
		leased_role_ = Leased::None;
		leased_at_ms_ = 0;
		return;
	}
	if (state_ != IDLE || started_ || dp_ || mode_ != MODEM_MODE_DATA ||
	    conf_)
		return;
	if (leased_at_ms_) {
		if (static_cast<s64>(host_.now_ms() - leased_at_ms_) < 0)
			return;
		leased_at_ms_ = 0;
		logf("leased line: the call again (%s)\n",
		     leased_role_ == Leased::Dial ? "dialling" : "answering");
		if (leased_role_ == Leased::Dial)
			dial(nullptr);
		else
			answer(false);
		return;
	}
	if (leased_role_ == Leased::None &&
	    sregs_[SREG_RINGS_TO_AUTO_ANSWER] && leased_auto_) {
		logf("leased line: answering (S0)\n");
		answer(false);
	}
}

/* ZyXEL's security (zyxel_sec.h): what it sends to the remote, up to n
   characters; how many */
s16 Modem::zsec_out(u8 *buf, s16 n)
{
	s16 k = static_cast<s16>(std::min(static_cast<size_t>(n),
					  zsec_.out.size()));
	memcpy(buf, zsec_.out.data(), static_cast<size_t>(k));
	zsec_.out.erase(0, static_cast<size_t>(k));
	return k;
}

/* ZyXEL's security: its end once the remote has its last characters
   (the data passes, a hang-up, a hang-up and a call back); the call
   back when it falls due */
void Modem::zsec_poll()
{
	if (callback_at_ms_ && state_ == IDLE && !started_ && !dp_ &&
	    static_cast<s64>(host_.now_ms() - callback_at_ms_) >= 0) {
		std::string number = callback_;
		callback_at_ms_ = 0;
		callback_.clear();
		logf("security: the call back to %s\n", number.c_str());
		if (dial(number.c_str()))
			report(Result::NoCarrier);
		return;
	}
	if (zsec_.step != ZyxelSecurity::Step::Done || !zsec_.out.empty() ||
	    link_->tx_pending() || state_ != ONLINE)
		return;
	ZyxelSecurity::End end = zsec_.end;
	s16 slot = zsec_.slot;
	zsec_.stop();
	switch (end) {
	case ZyxelSecurity::End::Pass:
		logf("security: password %d correct\n", slot);
		break;
	case ZyxelSecurity::End::Fail:
		logf("security: three wrong passwords, hanging up\n");
		set_cause(Cause::Security);
		hup(true);
		break;
	case ZyxelSecurity::End::CallStored:
	case ZyxelSecurity::End::CallNumber:
		callback_ = end == ZyxelSecurity::End::CallNumber ?
			zsec_.number : stored_[slot];
		logf("security: password %d correct, call back to '%s'\n",
		     slot, callback_.c_str());
		if (callback_.empty())
			logf("security: no stored number (AT&Z%d=)\n", slot);
		set_cause(Cause::LocalHangup);
		hup(true);
		break;
	case ZyxelSecurity::End::None:
		break;
	}
}

/* no call again by itself on the leased line until a command line (the
   DTE hung up) */
void Modem::leased_stop()
{
	leased_role_ = Leased::None;
	leased_at_ms_ = 0;
	leased_auto_ = false;
}

/* the ms until the timer's events or a voice dial's timer (0: due), -1
   without any */
s32 Modem::next_timer_ms()
{
	s32 left = -1;
	if (event_)
		return 0;
	if (timer_on_) {
		left = static_cast<s32>(timer_at_ - host_.now_ms());
		if (left < 0)
			left = 0;
	}
	if (voice_dialing_ && !voice_dial_digits_) {
		s32 vd = voice_dial_left_ms();
		if (left < 0 || vd < left)
			left = vd;
	}
	if (sregs_[SREG_LEASED] && state_ == IDLE && !started_) {
		s32 l = -1;
		if (leased_at_ms_)
			l = std::max<s32>(0, static_cast<s32>(leased_at_ms_ -
							      host_.now_ms()));
		else if (leased_role_ == Leased::None &&
			 sregs_[SREG_RINGS_TO_AUTO_ANSWER] && leased_auto_)
			l = 0;
		if (l >= 0 && (left < 0 || l < left))
			left = l;
	}
	if (conf_) {
		s32 c = conf_next_ms();
		if (c >= 0 && (left < 0 || c < left))
			left = c;
	}
	{
		s32 c = cadence_next_ms();
		if (c >= 0 && (left < 0 || c < left))
			left = c;
	}
	if (test_end_ms_) {
		s32 t = std::max<s32>(0, static_cast<s32>(test_end_ms_ -
							  host_.now_ms()));
		if (left < 0 || t < left)
			left = t;
	}
	if (later_ == Later::Stop) {
		u64 idle = host_.now_ms() - samples_at_ms_;
		s32 st = idle >= STOP_IDLE_MS ? 0 :
			static_cast<s32>(STOP_IDLE_MS - idle);
		if (left < 0 || st < left)
			left = st;
	}
	return left;
}

/* the events due: the ring check (a burst ends: RING, the auto answer,
   or the ring gone), then the escape (online command state, OK) */
void Modem::events(u16 ev)
{
	if (ev & EV_RING_CHECK) {
		s32 len = static_cast<s32>(ring_last_ - ring_first_);
		if (!ring_count_) {
			sregs_[SREG_RING_COUNTER] = 0;
		} else if (len < static_cast<s32>(RING_MIN_MS) ||
			   ring_count_ < RING_PULSES) {
			logf("bad ring: %u pulses in %" PRId32 " ms\n",
			     ring_count_, len);
			sregs_[SREG_RING_COUNTER] = 0;
			ring_count_ = 0;
		} else {
			ring_count_ = 0;
			sregs_[SREG_RING_COUNTER]++;
			report(Result::Ring);
			/* (not before the country's least time from the
			   first ring: a later RING answers) */
			if (sregs_[SREG_RINGS_TO_AUTO_ANSWER] && !started_ &&
			    sregs_[SREG_RING_COUNTER] >=
			    sregs_[SREG_RINGS_TO_AUTO_ANSWER] &&
			    static_cast<u32>(host_.now_ms()) - call_ring_ms_ >=
				    answer_min_ms()) {
				sregs_[SREG_RING_COUNTER] = 0;
				answer();
			} else {
				schedule_event(EV_RING_CHECK, RING_GONE_MS);
			}
		}
	}
	if (ev & EV_ESCAPE) {
		if (state_ == ONLINE && escape_count_ == 3 &&
		    sregs_[SREG_ESCAPE_CHAR] <= 127) {
			set_state(COMMAND_ONLINE);
			/* the data not sent yet (the +++ too, which the
			   line gets as data) waits for the return online;
			   the interpreter starts with nothing */
			char c;
			while (get_chars(&c, 1) == 1)
				esc_held_ += c;
			report(Result::Ok);
			command_ = true;
		}
		escape_count_ = 0;
	}
}

/*
 *    rings and caller ID
 */

/* a pulse of a ring signal (idle only): a burst's first one, if it comes
   late enough after the last pulse (or, the signal on all along, late
   enough after the last burst's first, or the start), has the burst
   checked later; the first ring's first pulse starts caller ID, which
   listens until CID_MS after that ring's last pulse, and the next
   ring's first pulse ends it (the FSK over 200 ms before it:
   EN 300 659-1 6.1.1, T6) */
void Modem::ring()
{
	u32 now = static_cast<u32>(host_.now_ms());
	auto cid_window = [this](bool next) {
		if (!cid_ring_)
			return;
		if (next)
			cid_ring_ = false;
		/* (at the next ring it ends with the line's next samples,
		   where a timed end comes too) */
		later(Later::CallerIdStop, next ? 1 :
		      static_cast<u32>(srate_) * CID_MS / 1000);
	};

	if (cadence_) {
		/* a burst starts: the time with no ring */
		u64 t = host_.now_ms();
		if (!cadence_on_) {
			cadence_line("OFF ", t - cadence_edge_ms_);
			cadence_edge_ms_ = t;
			cadence_on_ = true;
		}
		cadence_pulse_ms_ = t;
		return;
	}
	if (state_ != IDLE)
		return;
	if (!ring_count_) {
		if (static_cast<s32>(now - ring_last_) <
			    static_cast<s32>(RING_GAP_MS) &&
		    static_cast<s32>(now - ring_first_) <
			    static_cast<s32>(RING_AGAIN_MS)) {
			ring_last_ = now;
			cid_window(false);
			return;
		}
		ring_first_ = now;
		if (!sregs_[SREG_RING_COUNTER])
			call_ring_ms_ = now;
		schedule_event(EV_RING_CHECK, RING_CHECK_MS);
		if (sregs_[SREG_RING_COUNTER])
			cid_window(true);
		else if (cid_requested_ && !cid_start(CID_MS))
			cid_ring_ = true;
	}
	ring_last_ = now;
	ring_count_++;
	cid_window(false);
}

/* #B3, ZyXEL's ring cadence meter (U-1496S 0x89622): its two lines,
   then a line at each change of the ring signal (cadence_line()) until
   a key (at_process()); no RING meanwhile */
void Modem::cadence_start()
{
	puts("\r\nStart to measure ring cadence...\r\n"
	     "Hit any key to stop!\r\n");
	cadence_ = true;
	cadence_on_ = false;
	cadence_edge_ms_ = host_.now_ms();
	logf("ring cadence: started\n");
}

/* a change: the label ("ON  ": a burst ended, "OFF ": one started) and
   the time of what ended, as ZyXEL's: 8 characters of 10 ms steps,
   then "0 ms" */
void Modem::cadence_line(const char *label, u64 ms)
{
	char b[32];
	snprintf(b, sizeof(b), "%s%8u0 ms\r\n", label,
		 static_cast<unsigned>(std::min<u64>((ms + 5) / 10, 65535)));
	puts(b);
}

/* #B3: a burst ends CADENCE_GAP_MS after its last pulse */
void Modem::cadence_poll()
{
	if (!cadence_ || !cadence_on_ ||
	    host_.now_ms() - cadence_pulse_ms_ < CADENCE_GAP_MS)
		return;
	cadence_line("ON  ", cadence_pulse_ms_ - cadence_edge_ms_);
	cadence_edge_ms_ = cadence_pulse_ms_;
	cadence_on_ = false;
}

/* the ms until cadence_poll() has a burst's end, -1 none */
s32 Modem::cadence_next_ms() const
{
	if (!cadence_ || !cadence_on_)
		return -1;
	u64 at = cadence_pulse_ms_ + CADENCE_GAP_MS, now = host_.now_ms();
	return at > now ? static_cast<s32>(at - now) : 0;
}

/* see dcore.h: a change only (the line may say it twice) */
void Modem::local_phone(bool off_hook)
{
	static const char ev[2][2] = { { 0x10, 'h' }, { 0x10, 'H' } };

	if (off_hook == local_phone_off_)
		return;
	local_phone_off_ = off_hook;
	logf("the local phone %s hook\n", off_hook ? "off" : "on");
	if (mode_ == MODEM_MODE_VOICE)
		host_.dte_write(*this, ev[off_hook], 2);
}

/* see dcore.h: one receiver while the line is idle and #CID on, a new
   one after each message */
void Modem::idle_audio(const s16 *in, s32 n)
{
	if (!cid_requested_ || state_ != IDLE || started_) {
		if (idle_cid_) {
			CID_delete(idle_cid_);
			idle_cid_ = nullptr;
		}
		return;
	}
	if (!idle_cid_)
		idle_cid_ = CID_create(handle(), srate_, cid_requested_,
				       mode_ == MODEM_MODE_VOICE);
	if (idle_cid_ &&
	    CID_process(idle_cid_, const_cast<s16 *>(in), n) != 0) {
		cid_keep(idle_cid_);
		CID_delete(idle_cid_);
		idle_cid_ = nullptr;
	}
}

/* see dcore.h */
void Modem::line_reversal()
{
	if (state_ != IDLE || started_ || !cid_requested_)
		return;
	logf("line reversal: caller ID may follow\n");
	cid_start(CID_PRE_MS);
}

/* a call that rings by itself (SIP): RING each time, the auto answer
   (idle, line stopped); on false the rings are over */
void Modem::ring_signal(bool on)
{
	/* (#B3 measures a line's own ring signal alone) */
	if (on && cadence_)
		return;
	if (!on) {
		sregs_[SREG_RING_COUNTER] = 0;
		ring_count_ = 0;
		cid_msg_.clear();
		return;
	}
	if (state_ != IDLE || started_)
		return;
	sregs_[SREG_RING_COUNTER]++;
	report(Result::Ring);
	if (!cid_msg_.empty()) {
		/* voice mode's report is a packet, as on the line */
		cid_last_ = cid_msg_;
		if (cid_requested_)
			CID_report(handle(), cid_requested_,
				   mode_ == MODEM_MODE_VOICE, cid_msg_.data(),
				   static_cast<int>(cid_msg_.size()));
		cid_msg_.clear();
	}
	if (sregs_[SREG_RINGS_TO_AUTO_ANSWER] && sregs_[SREG_RING_COUNTER] >=
	    sregs_[SREG_RINGS_TO_AUTO_ANSWER]) {
		sregs_[SREG_RING_COUNTER] = 0;
		answer();
	}
}

/* see dcore.h: an MDMF message (GR-30): 0x01 the date and time, 0x02
   the number or 0x04 the reason there is none ('P' private, 'O' out of
   area: not known), 0x07 the name or 0x08 its reason; fields cut to 64
   octets */
void Modem::caller_id(const char *date, const char *number,
		      const char *name)
{
	static const size_t MAX = 64;
	auto param = [this](u8 type, const char *v, size_t n) {
		cid_msg_.push_back(type);
		cid_msg_.push_back(static_cast<u8>(n));
		cid_msg_.insert(cid_msg_.end(), v, v + n);
	};
	auto field = [&param](u8 type, u8 absent, const char *v) {
		if (v && *v)
			param(type, v, std::min(strlen(v), MAX));
		else
			param(absent, v ? "O" : "P", 1);
	};
	u8 sum = 0;

	cid_msg_.assign({ 0x80, 0 });
	if (date && strlen(date) == 8)
		param(0x01, date, 8);
	field(0x02, 0x04, number);
	field(0x07, 0x08, name);
	cid_msg_[1] = static_cast<u8>(cid_msg_.size() - 2);
	for (u8 b : cid_msg_)
		sum = static_cast<u8>(sum + b);
	cid_msg_.push_back(static_cast<u8>(-sum));
	logf("caller ID: %s, %s\n", number ? number : "(withheld)",
	     name ? name : "(withheld)");
}

/* caller ID for ms: its receiver on the line, the hook snooping; -1 if
   the line runs already or the receiver cannot be had */
s16 Modem::cid_start(u32 ms)
{
	if (started_)
		return -1;
	/* voice mode's report is a packet (V.253 9.2.3.1.3, example 3) */
	cid_ = CID_create(handle(), srate_, cid_requested_,
			  mode_ == MODEM_MODE_VOICE);
	if (!cid_)
		return -1;
	count_ = 0;
	later(Later::CallerIdStop,
	      static_cast<u32>(srate_) * ms / 1000);
	run_ = Run::CallerId;
	set_hook(MODEM_HOOK_SNOOPING);
	if (do_start()) {
		log_printf(1, "err: %s: the line does not start\n", name_);
		stop_call();
		return -1;
	}
	return 0;
}

/* the caller ID receiver on the samples (silence out) until it has
   reported (or failed) */
void Modem::cid_process(s16 *in, s16 *out, s32 n)
{
	int ret;
	std::fill_n(out, n, 0);
	ret = CID_process(cid_, in, n);
	if (ret < 0)
		logf("caller ID failed\n");
	if (ret)
		cid_stop();
}

/* the message that the caller ID receiver cid reported, kept for
   +VRID; nothing if it reported none */
void Modem::cid_keep(void *cid)
{
	u8 b[256];
	int n = CID_message(cid, b, static_cast<int>(sizeof(b)));
	if (n > 0)
		cid_last_.assign(b, b + n);
}

/* the end of caller ID: the line stops, and the auto answer if the
   rings have come */
void Modem::cid_stop()
{
	later_ = Later::None;
	run_ = Run::None;
	stop_call();
	if (sregs_[SREG_RINGS_TO_AUTO_ANSWER] && sregs_[SREG_RING_COUNTER] >=
	    sregs_[SREG_RINGS_TO_AUTO_ANSWER]) {
		sregs_[SREG_RING_COUNTER] = 0;
		answer();
	}
}

/*
 *    voice
 */

/* +VLS: the voice engine on the line (1), on the handset alone (14,
   the line on hook) or on the call with the handset too (15), the last
   two where the Host has a handset (has_handset()): 1 started, its OK
   to come; 0 it was there (moved from one to another: the line taken or
   left, the engine going on), or off (0); -1 for another device or if
   it cannot.  The line is taken to answer (a ringing call's, on SIP) */
s16 Modem::voice_set_device(u16 device)
{
	bool handset = device == VOICE_DEVICE_HANDSET ||
		device == VOICE_DEVICE_HANDSET_LINE;

	if (handset && !host_.has_handset(*this))
		return -1;
	if (device == VOICE_DEVICE_NONE) {
		if (voice_)
			voice_stop();
		return 0;
	}
	if (device != VOICE_DEVICE_LINE && !handset)
		return -1;
	bool off = device != VOICE_DEVICE_HANDSET;
	if (voice_) {
		if (device == voice_device_)
			return 0;
		if (host_.voice_route(*this, device) ||
		    set_hook(off ? MODEM_HOOK_OFF : MODEM_HOOK_ON))
			return -1;
		logf("voice: +VLS=%u\n", device);
		voice_device_ = device;
		return 0;
	}
	caller_ = false;
	if (host_.voice_route(*this, device))
		return -1;
	voice_device_ = device;
	if (voice_start(off)) {
		voice_unroute();
		return -1;
	}
	return 1;
}

/* the voice engine's audio back on the line (the Host's voice_route()),
   if +VLS had it on the handset */
void Modem::voice_unroute()
{
	if (voice_device_ == VOICE_DEVICE_HANDSET ||
	    voice_device_ == VOICE_DEVICE_HANDSET_LINE)
		host_.voice_route(*this, VOICE_DEVICE_LINE);
	voice_device_ = VOICE_DEVICE_NONE;
}

/* the voice engine started, off hook on the line (else on hook: +VLS=14,
   the handset's alone): 0, or -1 */
s16 Modem::voice_start(bool off_hook)
{
	if (voice_)
		return 0;
	/* (caller ID on the line gives way, as to ATA) */
	if (started_ && (run_ != Run::CallerId || stop_call()))
		return -1;
	voice_ = VOICE_create(handle(), srate_);
	if (!voice_)
		return -1;
	if (voice_device_ == VOICE_DEVICE_NONE)
		voice_device_ = VOICE_DEVICE_LINE;
	later_ = Later::None;
	run_ = Run::Voice;
	voice_cng_seen_ = voice_ct_seen_ = 0;
	if (off_hook)
		set_hook(MODEM_HOOK_OFF);
	if (do_start()) {
		log_printf(1, "err: %s: the line does not start\n", name_);
		voice_stop();
		return -1;
	}
	return 0;
}

/* the voice engine goes, the line stops, on hook */
void Modem::voice_stop()
{
	run_ = Run::None;
	later_ = Later::None;
	VOICE_delete(voice_);
	voice_ = nullptr;
	vts_.clear();
	vts_next_ = 0;
	voice_dialing_ = false;
	voice_dial_digits_ = false;
	voice_cmd_ = -1;
	stop_call();
	set_hook(MODEM_HOOK_ON);
}

static voice_tones heard(void *voice);

/* the voice engine goes, the line held off hook as it runs (silence
   on it) for a fax or data handshake on the call */
void Modem::voice_hold()
{
	logf("voice: the call held for a handshake\n");
	run_ = Run::None;
	later_ = Later::None;
	VOICE_delete(voice_);
	voice_ = nullptr;
	voice_unroute();
	vts_.clear();
	vts_next_ = 0;
	voice_dial_digits_ = false;
	voice_cmd_ = -1;
	voice_held_ = started_;
}

/* +FAA=1 in voice mode, in the voice command state (a +VTX, +VRX,
   +VTR or +VTS under way first ends): a fax machine's CNG on the call
   makes it a fax call (FAX, class 1, the fax answerer's CED and DIS on
   the held line), a data modem's V.25 calling tone a data call (data
   mode, its adaptive answer: DATA, then the CONNECT) */
void Modem::voice_calling_tones()
{
	voice_tones t = heard(voice_);
	bool fax = t.cng != voice_cng_seen_, data = t.ct != voice_ct_seen_;

	if ((!fax && !data) || !kept("+FAA")[0] || voice_dialing_ ||
	    voice_cmd_ != -1 || voice_drain_ || !command_)
		return;
	voice_cng_seen_ = t.cng;
	voice_ct_seen_ = t.ct;
	logf("voice: %s calling tone, +FAA=1: a %s call\n",
	     fax ? "a fax machine's" : "a data modem's", fax ? "fax" : "data");
	set_mode(fax ? MODEM_MODE_FAX : MODEM_MODE_DATA);
	if (fax) {
		fax_class_ = 1;
		report(Result::Fax);
	}
	if (answer(!fax))
		report(Result::Error);
}

/* +VTS, +VTX, +VRX, +VTR: the voice engine's command, the DTE's
   characters its own until it reports; 1, or -1 without an engine or
   for another command */
s16 Modem::voice_command(enum VOICE_CMD cmd)
{
	switch (cmd) {
	case VOICE_CMD_BEEP:
	case VOICE_CMD_DTMF:
	case VOICE_CMD_STATE_RX:
	case VOICE_CMD_STATE_TX:
	case VOICE_CMD_STATE_DUPLEX:
		if (!voice_)
			return -1;
		command_ = false;
		voice_cmd_ = cmd;
		VOICE_command(voice_, cmd);
		return 1;
	default:
		return -1;
	}
}

/* the next element of the +VTS string to the voice engine: 1, or -1
   without an engine */
s16 Modem::voice_tone_next()
{
	const VoiceTone &t = vts_[vts_next_++];

	voice_info_.tone_duration = t.d;
	if (t.flash) {
		/* the line signals it; the modem's audio is silence */
		host_.hook_flash(*this, t.d * 10);
		voice_info_.tone1_freq = 0;
		voice_info_.tone2_freq = 0;
		return voice_command(VOICE_CMD_BEEP);
	}
	if (t.dtmf) {
		voice_info_.dtmf_symbol = static_cast<unsigned char>(t.dtmf);
		return voice_command(VOICE_CMD_DTMF);
	}
	voice_info_.tone1_freq = t.f1;
	voice_info_.tone2_freq = t.f2;
	return voice_command(VOICE_CMD_BEEP);
}

/* number as the dial string (ATDL's), as dial() keeps it */
void Modem::keep_dial_string(const char *number)
{
	copy_dial(dial_string_, sizeof(dial_string_), number);
}

/* the call progress tones the voice engine heard (none without one) */
static voice_tones heard(void *voice)
{
	voice_tones t = {};
	if (voice)
		VOICE_tones(voice, &t);
	return t;
}

/* the ms until a voice dial's next timer: on a line that does not tell
   of the answer, +VRN's while no ring was heard (when not beyond S7),
   +VRA's once one ended; S7's */
s32 Modem::voice_dial_left_ms()
{
	u32 s7 = sreg(SREG_WAIT_CARRIER_AFTER_DIAL) * UINT32_C(1000);
	s32 left =
		static_cast<s32>(voice_dial_since_ + s7 - host_.now_ms());
	voice_tones t = heard(voice_);

	if (!host_.signals_answer(*this)) {
		s32 due = -1;
		if (!t.rings && voice_info_.ring_never * UINT32_C(1000) <= s7)
			due = static_cast<s32>(voice_dial_since_ +
				     voice_info_.ring_never * UINT32_C(1000) -
				     host_.now_ms());
		else if (t.rings && !t.ringing)
			due = static_cast<s32>(
				voice_info_.ring_after * 100L - t.quiet_ms);
		if (due >= 0 && due < left)
			left = due;
	}
	return left > 0 ? left : 0;
}

/* a voice dial's timers and tones (the core's poll(), and each block of
   the line's samples; on SIP its early media).  On any line (V.253
   9.1.1): BUSY on a busy tone's cadence, answered on an answer tone (the
   far end a modem or fax: "high confidence").  On a line that does not
   tell of the answer, also answered when +VRN has gone without a ring
   of a ringing tone (10.2.6), or when +VRA has gone since the last ring
   ended without another (10.2.5).  NO ANSWER after S7. */
void Modem::voice_dial_check()
{
	u32 gone = static_cast<u32>(host_.now_ms()) -
		voice_dial_since_;
	voice_tones t = heard(voice_);

	if (t.busy) {
		logf("voice dial: busy tone\n");
		voice_dial_end(Result::Busy);
		return;
	}
	if (t.ans2100 || t.ans2225) {
		logf("voice dial: answer tone (%s Hz)\n",
		     t.ans2100 ? "2100" : "2225");
		line_answered();
		return;
	}
	if (!host_.signals_answer(*this)) {
		if (!t.rings &&
		    gone >= voice_info_.ring_never * UINT32_C(1000) &&
		    voice_info_.ring_never <=
		    static_cast<u32>(sreg(SREG_WAIT_CARRIER_AFTER_DIAL))) {
			logf("voice dial: no ringing tone in +VRN\n");
			line_answered();
			return;
		}
		if (t.rings && !t.ringing &&
		    t.quiet_ms >=
			    static_cast<long>(voice_info_.ring_after) * 100) {
			logf("voice dial: ringing tone gone (%u rings)\n",
			     t.rings);
			line_answered();
			return;
		}
	}
	if (gone >= sreg(SREG_WAIT_CARRIER_AFTER_DIAL) * UINT32_C(1000)) {
		logf("voice dial: no answer in S7\n");
		voice_dial_end(Result::NoAnswer);
	}
}

/* a voice dial over: on hook, result r; NO CARRIER, which V.253 does
   not allow in voice mode (Table 3), is ERROR ("the operation completed
   abnormally") */
void Modem::voice_dial_end(Result r)
{
	if (r == Result::NoCarrier)
		r = Result::Error;
	logf("voice dial: %s\n", r == Result::Busy ? "busy" :
	     r == Result::NoAnswer ? "no answer" : "failed");
	voice_dialing_ = false;
	voice_stop();
	report(r);
	command_ = true;
	commands_due_ = true;
}

/* the voice call's line ended it (the far end hung up): <DLE><l>, V.253's
   loop current interruption, which "usually indicates a remote hangup",
   on hook, and the end of the engine's command (V.253 has no NO CARRIER
   in voice mode): +VRX's samples end (<DLE><ETX>) and OK; +VTX's and
   +VTR's when the DTE ends them (voice_drain()); +VTS's tones ERROR;
   none in the command state */
void Modem::voice_line_gone()
{
	static const char lci[2] = { 0x10, 'l' };
	static const char etx[2] = { 0x10, 0x03 };
	s16 cmd = voice_cmd_;

	logf("voice: the line ended the call\n");
	host_.dte_write(*this, lci, 2);
	voice_stop();
	switch (cmd) {
	case VOICE_CMD_STATE_RX:
		host_.dte_write(*this, etx, 2);
		report(Result::Ok);
		break;
	case VOICE_CMD_STATE_TX:
	case VOICE_CMD_STATE_DUPLEX:
		voice_drain_ = true;
		voice_drain_dle_ = false;
		voice_drain_duplex_ = cmd == VOICE_CMD_STATE_DUPLEX;
		command_ = false;
		voice_drain();
		return;
	case VOICE_CMD_BEEP:
	case VOICE_CMD_DTMF:
		report(Result::Error);
		break;
	default:
		break;
	}
	command_ = true;
	commands_due_ = true;
}

/* the DTE's samples of a +VTX or +VTR whose line has gone, discarded up
   to their end (+VTX's <DLE><ETX>, <DLE>! or <DLE><CAN>, +VTR's <DLE><^>
   only, as the engine has them): then +VTR's <DLE><ETX>, OK, and the
   command state */
void Modem::voice_drain()
{
	static const char etx[2] = { 0x10, 0x03 };
	char c;

	while (voice_drain_ && get_chars(&c, 1) == 1) {
		if (!voice_drain_dle_) {
			voice_drain_dle_ = c == 0x10;
			continue;
		}
		voice_drain_dle_ = false;
		if (voice_drain_duplex_ ? c != '^' :
		    c != 0x03 && c != '!' && c != 0x18)
			continue;
		voice_drain_ = false;
		if (voice_drain_duplex_)
			host_.dte_write(*this, etx, 2);
		report(Result::Ok);
		command_ = true;
		commands_due_ = true;
	}
}

/* the voice engine on the samples, its results to the DTE: after OK or
   ERROR the DTE's characters are commands again (those already there
   run); a +VTS string's OK comes after its last element */
void Modem::voice_process(s16 *in, s16 *out, s32 n)
{
	int st = VOICE_process(voice_, in, out, n);

	if (st < 0) {
		logf("voice engine: %d, stopped\n", st);
		voice_stop();
		return;
	}
	if (voice_dialing_) {
		/* the engine's OKs (the line taken, a digit played) are not
		   the dial's, which comes with the answer; while it dials
		   the number, each plays the next digit, and its timers
		   start from the last */
		if (st == VOICE_STATUS_OK && voice_dial_digits_) {
			if (vts_next_ < vts_.size()) {
				voice_tone_next();
				return;
			}
			voice_dial_digits_ = false;
			voice_cmd_ = -1;
			vts_.clear();
			vts_next_ = 0;
			voice_dial_since_ =
				static_cast<u32>(host_.now_ms());
			logf("voice dial: dialled\n");
		}
		if (st == VOICE_STATUS_OK)
			st = 0;
		if (!voice_dial_digits_)
			voice_dial_check();
		if (!voice_)
			return;
	}
	if (st == VOICE_STATUS_OK && vts_next_ < vts_.size()) {
		voice_tone_next();
		return;
	}
	if (st == VOICE_STATUS_OK || st == VOICE_STATUS_ERROR) {
		voice_cmd_ = -1;
		vts_.clear();
		vts_next_ = 0;
	}
	switch (st) {
	case VOICE_STATUS_OK:
		report(Result::Ok);
		command_ = true;
		commands_due_ = true;
		break;
	case VOICE_STATUS_CONNECT:
		report(Result::Connect);
		command_ = false;
		break;
	case VOICE_STATUS_ERROR:
		report(Result::Error);
		command_ = true;
		commands_due_ = true;
		break;
	default:
		break;
	}
	if (voice_)
		voice_calling_tones();
}

/*
 *    class 1 fax
 */

/* the fax engine in the pump's place (on T.38 if that was asked for);
   the line silent if it cannot be had; 0, or -1 */
s16 Modem::fax_start()
{
	struct dp *old = dp_;

	fax2_ = fax2_class();
	if (fax2_) {
		struct fax2_settings s = {};
		s.cls = fax_class_;
		f2_ident_.copy(s.ident, sizeof(s.ident) - 1);
		s.vr = f2_is_[0];
		s.br = f2_is_[1];
		s.ec = f2_is_[5];
		s.wd = f2_is_[2];
	s.ln = f2_is_[3];
		fax2_ffc(s.ffc);
		s.ie = fax2_other("FIE");
		s.pp = pp_on() ? 1 : 0;
		s.ps = f2_ps_;
		s.sp = f2_sp_;
		s.bo = f2_bo_;
		s.lp = f2_lp_;
		s.nr = fax2_nr();
		f2_pi_.copy(s.pi, sizeof(s.pi) - 1);
		f2_sa_.copy(s.sa, sizeof(s.sa) - 1);
		f2_pa_.copy(s.pa, sizeof(s.pa) - 1);
		f2_pw_.copy(s.pw, sizeof(s.pw) - 1);
		std::copy(std::begin(f2_ap_), std::end(f2_ap_), s.ap);
		s.ns_len = static_cast<unsigned>(
			f2_ns_.copy(reinterpret_cast<char *>(s.ns),
				    sizeof(s.ns)));
		if (fax_class_ == 6) {
			/* ZyXEL's: V.17 at most, no ECM, the data's first
			   bit lowest, the identity #P's */
			std::memset(s.ident, 0, sizeof(s.ident));
			zfax_.p.copy(s.ident, sizeof(s.ident) - 1);
			s.vr = zfax_.v;
			s.br = 5;
			s.ec = 0;
			s.sp = 0;
			s.bo = 0;
			s.lp = 0;
			s.zb = zfax_.b;
			/* #B2: this call polls, with #P as the CIG */
			s.zpoll = caller_ && zfax_.poll;
			zfax_.poll = false;
			std::memset(s.pi, 0, sizeof(s.pi));
			zfax_.p.copy(s.pi, sizeof(s.pi) - 1);
		}
		fax_ = DCORE_HAS(FAX2_create) ?
			FAX2_create(handle(), caller_, srate_, &s) : nullptr;
	} else {
		fax_ = FAX_create(handle(), caller_, srate_);
		/* class 1.0: V.8 and V.34 half-duplex first (not on T.38,
		   nor after adaptive answer's own answer tone) */
		if (fax_ && fax_class_ == 10 && f34_[0] && !t38_ &&
		    !fax_caller_ && DCORE_HAS(FAX_v34))
			FAX_v34(fax_, f34_[0], f34_[1], f34_[2]);
	}
	if (fax_ && t38_ &&
	    (fax2_ ? FAX2_t38_start(fax_, fax_t38_send, this, t38_max_,
				    t38_local_tcf_) :
	     FAX_t38_start(fax_, fax_t38_send, this, t38_max_,
			   t38_local_tcf_)) < 0)
		t38_ = false;
	later_ = Later::None;
	run_ = fax_ ? Run::Fax : Run::None;
	dp_ = nullptr;
	if (old)
		old->op->destroy(old);
	if (!fax_) {
		log_printf(1, "err: %s: cannot create the fax engine\n", name_);
		return -1;
	}
	logf("fax engine%s, %s%s\n", fax2_ ? fax_class_ == 2 ? ", class 2" :
	     fax_class_ == 6 ? ", class 6" : ", class 2.0" : "",
	     caller_ ? "caller" : "answerer",
	     t38_ ? ", T.38" : "");
	return 0;
}

/* the fax engine on the samples, its results to the DTE: after OK, NO
   CARRIER or ERROR the DTE's characters are commands again (those
   already there run, unless the call ended the data phase:
   dte_hold()) */
void Modem::fax_process(s16 *in, s16 *out, s32 n)
{
	int st = fax2_ ? FAX2_process(fax_, in, out, n) :
		FAX_process(fax_, in, out, n);
	bool hung_up = false;

	if (fax2_) {
		/* (+FCS? and +FHS? while it runs) */
		struct fax2_info i;
		FAX2_info(fax_, &i);
		hung_up = i.hangup >= 0;
		if (i.session_set) {
			std::copy(std::begin(i.session), std::end(i.session),
				  f2_cs_);
			f2_cs_set_ = true;
		}
		if (i.hangup >= 0)
			f2_hangup_ = static_cast<s16>(i.hangup);
		if (i.ps >= 1)
			f2_ps_ = static_cast<u32>(i.ps);
	}

	if (st < 0) {
		logf("fax engine: %d, the call stops\n", st);
		stop_call();
		return;
	}
	/* a data phase (+FTM, +FRM, +FDT, +FDR) that ends with no OK, or
	   (class 2) with the call's hangup status: the page data that the
	   DTE still sends is no command (dte_hold()) */
	if (state_ == ONLINE &&
	    (st == FAX_STATUS_NOCARRIER || st == FAX_STATUS_FRAME_ERROR ||
	     st == FAX_STATUS_FCERROR || (st == FAX_STATUS_OK && hung_up)))
		dte_hold(false);
	switch (st) {
	case FAX_STATUS_OK:
		set_state(COMMAND_ONLINE);
		fit_idle_ = 0;
		report(Result::Ok);
		command_ = true;
		commands_due_ = true;
		break;
	case FAX_STATUS_CONNECT:
		if (!stats_.connected) {
			stats_.connected = true;
			stats_.up = static_cast<u32>(host_.now_ms());
		}
		set_state(ONLINE);
		/* (class 6: the engine's CONNECT FAX/... went already) */
		if (fax_class_ != 6)
			report(Result::Connect);
		command_ = false;
		break;
	case FAX_STATUS_NOCARRIER:
		set_state(COMMAND_ONLINE);
		fit_idle_ = 0;
		report(Result::NoCarrier);
		command_ = true;
		commands_due_ = true;
		break;
	case FAX_STATUS_FRAME_ERROR:
	case FAX_STATUS_FCERROR:
		set_state(COMMAND_ONLINE);
		fit_idle_ = 0;
		report(st == FAX_STATUS_FCERROR ? Result::FcError :
		       Result::Error);
		command_ = true;
		commands_due_ = true;
		break;
	case FAX_STATUS_ERROR:
		update_status(ST_ERROR);
		break;
	default:
		break;
	}
}

/* +FIT=<time>,<action> (T.31 8.5.4, Tables 8 and 9): in command state,
   off hook in a fax mode, <time> seconds without a character from the
   DTE hang up; with <action> 0, +FCLASS=0 follows once the line is
   free (set_state()).  The time starts again at each final result
   code */
void Modem::fit_tick(s32 n)
{
	const u32 *fit = kept("+FIT");
	if (mode_ != MODEM_MODE_FAX || !fax_ || !command_ || !fit[0] ||
	    (state_ != ONLINE && state_ != COMMAND_ONLINE)) {
		fit_idle_ = 0;
		return;
	}
	fit_idle_ += static_cast<u32>(n);
	if (fit_idle_ < fit[0] * static_cast<u32>(srate_))
		return;
	logf("+FIT: %u s without the DTE: hanging up\n", fit[0]);
	fit_idle_ = 0;
	fit_reset_ = fit[1] == 0;
	hangup();
}

/* the fax engine freed (class 2's session and hangup status kept for
   +FCS? and +FHS?) */
void Modem::fax_engine_delete()
{
	if (!fax_)
		return;
	if (fax2_) {
		struct fax2_info i;
		FAX2_info(fax_, &i);
		if (i.session_set) {
			std::copy(std::begin(i.session), std::end(i.session),
				  f2_cs_);
			f2_cs_set_ = true;
		}
		if (i.hangup >= 0)
			f2_hangup_ = static_cast<s16>(i.hangup);
		FAX2_delete(fax_);
	} else {
		FAX_delete(fax_);
	}
	fax_ = nullptr;
	fax2_ = false;
}

/* class 2 and 2.0's settings as at the start (ATZ): the identity none,
   fine resolution, 14400 bit/s, A4, any length, MH, no ECM, 0 ms; the
   data's first bit lowest; receiving on */
void Modem::fax2_reset()
{
	static const u32 is[8] = { 1, 5, 0, 2, 0, 0, 0, 0 };
	f2_ident_.clear();
	std::copy(std::begin(is), std::end(is), f2_cc_);
	std::copy(std::begin(is), std::end(is), f2_is_);
	f2_bo_ = 0;
	f2_cr_ = 1;
	f2_lp_ = 0;
	f2_sp_ = 0;
	f2_pi_.clear();
	f2_sa_.clear();
	f2_pa_.clear();
	f2_pw_.clear();
	std::fill(std::begin(f2_ap_), std::end(f2_ap_), 0u);
	f2_ns_.clear();
	/* (and class 1.0's +F34) */
	static const u32 f34[5] = { 14, 1, 0, 14, 1 };
	std::copy(std::begin(f34), std::end(f34), f34_);
	f2_ps_ = 1;
	f2_other_.clear();
	fax_class_ = 1;
}

/* the text telephones' settings as at the start (ATZ): the US TTY's
   45.45 bit/s at 1400 and 1800 Hz, probing, no answer message, +MV18S
   off, no +MV18R report */
void Modem::text_reset()
{
	text_ = {};
	text_.baud100 = 4545;
	text_.mark = 1400;
	text_.space = 1800;
	text_.probe = 1;
	for (u32 &v : mv18s_)
		v = 0;
	mv18s_[4] = 1;
	mv18r_ = 0;
	mv18p_ = 2;
}

/* see dcore.h */
bool Modem::text_pump() const
{
	u32 id = sregs_[SREG_DP];
	return id == DP_V18 || id == DP_BAUDOT || id == DP_EDT ||
		id == DP_DTMFTXT || id == DP_V21TXT || id == DP_V23TXT ||
		id == DP_B103TXT;
}

/* class 2 and 2.0 fax there is (the T.30 library linked in) */
bool Modem::has_fax2() const
{
	return DCORE_HAS(FAX2_create);
}

/* the first value of the class 2 setting name that the modem keeps
   (+FIE and the like): 0 if never set */
unsigned Modem::fax2_other(const char *name) const
{
	for (const auto &o : f2_other_)
		if (o.first == name)
			return static_cast<unsigned>(
				strtoul(o.second.c_str(), nullptr, 16));
	return 0;
}

/* +FFC=<vrc>,<dfc>,<lnc>,<wdc> (T.32 8.5.3.6) into ffc (all 0 if
   never set) */
void Modem::fax2_ffc(unsigned *ffc) const
{
	std::fill(ffc, ffc + 4, 0u);
	for (const auto &o : f2_other_) {
		if (o.first != "FFC")
			continue;
		const char *q = o.second.c_str();
		for (int i = 0; *q && i < 4; i++) {
			if (*q >= '0' && *q <= '9')
				ffc[i] = static_cast<unsigned>(*q - '0');
			while (*q && *q != ',')
				q++;
			if (*q == ',')
				q++;
		}
	}
}

/* +FNR=<rpr>,<tpr>,<idr>,<nsr> (T.32 8.5.1.11) as fax2_settings' nr:
   bit n set for the switch n that is 1 (all 0 if never set) */
unsigned Modem::fax2_nr() const
{
	unsigned nr = 0;
	for (const auto &o : f2_other_) {
		if (o.first != "FNR")
			continue;
		const char *q = o.second.c_str();
		for (unsigned bit = 1; *q && bit < 16; bit <<= 1) {
			if (*q == '1')
				nr |= bit;
			while (*q && *q != ',')
				q++;
			if (*q == ',')
				q++;
		}
	}
	return nr;
}

/* a class 2 command for its engine (enum FAX2_CMD, +FET's value): once
   it has started the DTE's characters are the engine's until it
   reports (1); ERROR without one, or when it refuses */
s16 Modem::fax2_command(unsigned cmd, unsigned param)
{
	struct fax2_settings s = {};
	if (!fax_ || !fax2_)
		return -1;
	s.cls = fax_class_;
	s.vr = f2_is_[0];
	s.br = f2_is_[1];
	s.ec = f2_is_[5];
	s.wd = f2_is_[2];
	s.ln = f2_is_[3];
	fax2_ffc(s.ffc);
	s.ie = fax2_other("FIE");
	s.pp = pp_on() ? 1 : 0;
	s.ps = f2_ps_;
	s.bo = f2_bo_;
	s.nr = fax2_nr();
	s.ns_len = static_cast<unsigned>(
		f2_ns_.copy(reinterpret_cast<char *>(s.ns), sizeof(s.ns)));
	if (FAX2_command(fax_, cmd, param, &s) < 0)
		return -1;
	command_ = false;
	return 1;
}

/* the fax engine's T.38 packet (ctx: the modem) to the Host */
void Modem::fax_t38_send(void *ctx, const void *ifp)
{
	Modem *m = static_cast<Modem *>(ctx);
	m->host_.t38_send(*m, ifp);
}

/* the call's fax goes over T.38, now or as its engine starts; 0, or -1
   outside fax mode or if the engine cannot */
s16 Modem::t38_start(s32 max_data, bool local_tcf)
{
	/* adaptive answer: a far end that goes over to T.38 is a fax */
	if (mode_ != MODEM_MODE_FAX && adaptive_answering())
		fax_found("T.38");
	if (mode_ != MODEM_MODE_FAX)
		return -1;
	t38_max_ = max_data;
	t38_local_tcf_ = local_tcf;
	if (fax_ && (fax2_ ? FAX2_t38_start(fax_, fax_t38_send, this,
					    max_data, local_tcf) :
		     FAX_t38_start(fax_, fax_t38_send, this, max_data,
				   local_tcf)) < 0)
		return -1;
	logf("T.38 on, %d octets of data a packet%s\n", max_data,
	     local_tcf ? ", local TCF" : "");
	t38_ = true;
	/* a call we dialled, its call progress still waiting for the
	   answer tone: the far end, going over to T.38, has answered (it
	   may well do so before its CED, which T.30 has wait 1.8 s and
	   which T.38 then carries as an indicator, not as audio): the fax
	   engine now, on T.38, as the answer tone would have started it */
	if (!fax_ && caller_ && run_ == Run::Dp && started_) {
		logf("T.38 before the answer tone: the call answered\n");
		change_dp();
	}
	return 0;
}

/* back to the audio */
void Modem::t38_stop()
{
	if (!t38_)
		return;
	logf("T.38 off\n");
	t38_ = false;
	if (fax_ && fax2_)
		FAX2_t38_stop(fax_);
	else if (fax_)
		FAX_t38_stop(fax_);
}

/* a T.38 packet from the remote, for the fax engine */
void Modem::t38_rx(const void *ifp)
{
	if (t38_ && fax_ && fax2_)
		FAX2_t38_rx(fax_, ifp);
	else if (t38_ && fax_)
		FAX_t38_rx(fax_, ifp);
}

/* a T.38 packet from the remote that did not come (UDPTL found a gap
   that its redundancy did not fill): the HDLC frames that it was in are
   not taken as good.  Class 2's T.30 takes them as not had
   (t30_t38_lost()); class 1 gives them to the DTE with a bad FCS */
void Modem::t38_lost()
{
	if (!t38_ || !fax_)
		return;
	if (fax2_)
		FAX2_t38_lost(fax_);
	else
		FAX_t38_lost(fax_);
}

} // namespace dcore
