/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dcore.h - the modem core: the AT command interpreter, the
 *              S-registers, the result codes, the call's state machine
 *              and its timers, between a DTE, the data pumps (dsp/) and
 *              the data link layer (link/)
 *
 *    A program that runs a modem (dmodemd, libdmodem, a test) is its
 *    Host: it has the line (the call's audio) and the DTE, and it tells
 *    the time.  It hands the modem the DTE's characters (dte_input()), the
 *    line's samples while the modem is started (process()), and calls
 *    poll() for the timers.
 *
 *    The behaviour began as Smart Link's slmodemd core's (modem.c,
 *    modem_at.c, modem_param.c): the same commands, responses and
 *    states; none of its code is left.
 *
 */
#ifndef DMODEM_CORE_DCORE_H
#define DMODEM_CORE_DCORE_H

#include <ctime>
#include <deque>
#include <string>
#include <vector>

#include <modem_defs.h>
#include <modem_dp.h>

#include "ebcdic.h"
#include "etc.h"
#include "modem_homolog.h"
#include "national.h"
#include "q850.h"
#include "v13.h"
#include "v54.h"
#include "zyxel_sec.h"

/* printf's format checked by GCC and Clang (not MSVC, nor clang-cl) */
#ifndef DMODEM_PRINTF
#ifdef __GNUC__
#define DMODEM_PRINTF(f, a) __attribute__((format(printf, f, a)))
#else
#define DMODEM_PRINTF(f, a)
#endif
#endif

namespace dlink {
class Link;
enum class SyncCommand;
enum class Mod : u8;
struct Shift;
}

namespace tones {
struct Country;
}

namespace dsp {
struct CngDetect;
}

namespace dcore { class Modem; class Config; }

/* what the data pumps get as their struct modem (modem_dp.h): the way
   back to the Modem */
struct modem {
	dcore::Modem *self;
};

#define MODEM_MIN_RATE 300
#define MODEM_MAX_RATE 56000
#define MODEM_DEFAULT_COUNTRY_CODE 0xb5 /* USA */

namespace dcore {

class Modem;
struct LinkOwner;

/* CLOCK_MONOTONIC in ms (a Host's now_ms() on a real line) */
inline u64 monotonic_ms()
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return static_cast<u64>(ts.tv_sec) * 1000 +
		static_cast<u64>(ts.tv_nsec) / 1000000;
}

/* the program around the modem */
class Host {
public:
	/* the line: the start and the end of a call's audio (the modem
	   tells which call: caller(), dial_string()); 0 on success */
	virtual s16 start(Modem &m) = 0;
	virtual s16 stop(Modem &m) = 0;
	/* MODEM_HOOK_ON, _OFF, _SNOOPING; 0 on success */
	virtual s16 set_hook(Modem &m, s16 state) { (void)m; (void)state; return 0; }
	/* a hook flash of ms on the call's line (+VTS's !): whether the
	   line can have one (no: the command is an ERROR), and the flash
	   itself, which the line signals its own way (the modem's audio is
	   silent for as long) */
	virtual bool can_flash(Modem &m) { (void)m; return false; }
	/* (see can_flash()) */
	virtual void hook_flash(Modem &m, u16 ms) { (void)m; (void)ms; }
	/* the line tells when a call it dials is answered and why one
	   fails (Modem::line_answered(), line_failed()), as SIP does; else
	   a voice dial takes the call for answered after +VRN */
	virtual bool signals_answer(Modem &m) { (void)m; return false; }
	/* the line is an analogue telephone line (a softmodem's codec):
	   the modem dials the number itself (its call progress pump in
	   DTMF, after a dial tone with X2 or X4), and offers no mode of a
	   digital modem (V.90's and V.92's, V.91: +MS's V.90 and up are
	   V.34).  Else the line is a digital network's (SIP, a PBX's
	   channel), which dials the number */
	virtual bool analog_line(Modem &m) { (void)m; return false; }
	/* the call is a clear 64 kbit/s digital channel (an ISDN data
	   call: a SIP call in CLEARMODE, a PBX's call with a digital
	   bearer): the modem runs its clear channel pump (DP_CLEAR) on
	   it, whatever +MS says, with no call progress */
	virtual bool clear_line(Modem &m) { (void)m; return false; }
	/* the call's data is relayed, not modulated (V.150.1's modem relay
	   over SIP: the far end's gateway terminates the modulation): the
	   modem runs DP_RELAY on it whatever +MS says, answering at once,
	   dialling after call progress (the answer tone).  The relay's
	   state: 0 not up yet, 1 up (its rates each way into *tx, *rx), -1
	   over; the far end's octets read (up to max), ours written (how
	   many it took) */
	virtual bool relay_line(Modem &m) { (void)m; return false; }
	/* (the relay's state, see above) */
	virtual s16 relay_state(Modem &m, s32 *tx, s32 *rx) {
		(void)m; (void)tx; (void)rx; return -1;
	}
	/* (the far end's octets, see above) */
	virtual s32 relay_read(Modem &m, u8 *buf, s32 max) {
		(void)m; (void)buf; (void)max; return 0;
	}
	/* (ours to it, see above) */
	virtual s32 relay_write(Modem &m, const u8 *buf, s32 n) {
		(void)m; (void)buf; (void)n; return 0;
	}
	/* the line tells when a phone on the modem's own jack (the local
	   phone, V.253's) goes off or on hook (Modem::local_phone()) */
	virtual bool senses_local_phone(Modem &m) { (void)m; return false; }
	/* a handset or headset on the modem itself, on a codec of its own
	   (V.253's H0): +VLS=14, the handset alone with the line on hook,
	   and 15, the handset on the call with the line off hook */
	virtual bool has_handset(Modem &m) { (void)m; return false; }
	/* where the voice engine's audio is (+VLS, has_handset()):
	   VOICE_DEVICE_LINE the line's, as always (and in every other
	   mode); _HANDSET the handset's instead (process() gets its
	   microphone, its output goes to the handset's earpiece);
	   _HANDSET_LINE the line's, with the handset on the call too (the
	   Host mixes it into the line both ways).  0, or -1 if it cannot */
	virtual s16 voice_route(Modem &m, u16 device) {
		(void)m;
		return device == VOICE_DEVICE_LINE ? 0 : -1;
	}
	/* DSVD's voice (V.70, +DSVD) and ASVD's (V.61, +ASVD): a voice
	   path for its voice channel, the handset's (has_handset()) or the
	   host's own audio; without one a DSVD call has its data channel
	   alone, an ASVD call data alone */
	virtual bool dsvd_voice(Modem &m) { (void)m; return false; }
	/* with dsvd_voice(): a DSVD call's voice channel opened by us
	   when V.76 has us open the channels (the initiator); false: only
	   the other modem's is taken (a PBX that calls an extension when
	   the caller asks for voice) */
	virtual bool dsvd_voice_opens(Modem &m) { (void)m; return true; }
	/* the voice channel is open (on): the voice path's audio from now
	   on through dsvd_mic() and dsvd_ear(); or closed */
	virtual void dsvd_voice_state(Modem &m, bool on) { (void)m; (void)on; }
	/* up to n samples (16 bit, 8000 a second) of the near end's speech
	   (the microphone's), how many there were */
	virtual s16 dsvd_mic(Modem &m, s16 *pcm, s16 n) {
		(void)m; (void)pcm; (void)n; return 0;
	}
	/* the far end's speech (to the earpiece) */
	virtual void dsvd_ear(Modem &m, const s16 *pcm, s16 n) {
		(void)m; (void)pcm; (void)n;
	}
	/* the speaker's volume (ATL, S30 with ATM2), 0: off */
	virtual void speaker(Modem &m, s16 volume) { (void)m; (void)volume; }
	/* the line's delay, which Smart Link's original library asks for
	   (the open data pumps do not): the samples between the modem's
	   output and its input, and a change of it (> 0: silence out, < 0:
	   input dropped) */
	virtual s32 io_delay(Modem &m) { (void)m; return 0; }
	/* (see io_delay()) */
	virtual void update_delay(Modem &m, s32 samples) { (void)m; (void)samples; }
	/* codec type, pulse dial */
	virtual s16 codec_type(Modem &m) { (void)m; return CODEC_UNKNOWN; }
	/* a digit dialled in pulses (the pump's MDMPRM_PULSE_DIAL); 0, or -1
	   for a line that cannot */
	virtual s16 pulse_dial(Modem &m, s16 val) { (void)m; (void)val; return -1; }
	/* pulse dialling (ATP): the line broken (true: on hook) or made
	   again, at once; the pump times the pulses (the country's make,
	   break and gap).  0, or -1 for a line that cannot (a digital
	   network's: the pump dials in DTMF instead) */
	virtual s16 pulse_hook(Modem &m, bool broken) { (void)m; (void)broken; return -1; }
	/* pulse dialling begins (on: before its first break) or is over
	   (the dial string's end, a ';' or a 'T'), for a line that does
	   something of its own meanwhile */
	virtual void pulse_dialling(Modem &m, bool on) { (void)m; (void)on; }
	/* for ATI3 */
	virtual const char *driver_name() { return nullptr; }
	/* for +GSN: the serial number of the modem (a USB device's, say);
	   NULL: the core gives its device name */
	virtual const char *serial_number() { return nullptr; }
	/* for +GOI: the global object identifier (ITU-T X.208), in dotted
	   form ("1.3.6.1.4.1.<n>"); NULL: none, +GOI gives no text */
	virtual const char *object_id() { return nullptr; }
	/* the country (-c, +GCI) by its name, at the start and on each
	   change: a line that sets its own termination and ring detection
	   (a DAA's registers) sets the country's */
	virtual void country(Modem &m, const char *name) { (void)m; (void)name; }

	/* the DTE: responses and received data; returns how many it took */
	virtual s32 dte_write(Modem &m, const char *buf, s32 n) = 0;

	/* fax over T.38 (Modem::t38_start()): an IFP packet of the fax
	   engine's to send (a struct t38_ifp, dsp/t38.h) */
	virtual void t38_send(Modem &m, const void *ifp) { (void)m; (void)ifp; }

	/* the time in ms, from any origin */
	virtual u64 now_ms() = 0;
protected:
	~Host() = default;
};

/* DSVD's (and ASVD's) voice path outside the Host (Options::dsvd): a
   program's own audio for the voice channel, where the Host has none of
   its own
   (Host::dsvd_voice()); as the Host's dsvd_* */
class VoicePath {
public:
	/* the voice channel open (on) or closed */
	virtual void state(bool on) = 0;
	/* up to n samples of the near end's speech, how many there were */
	virtual s16 mic(s16 *pcm, s16 n) = 0;
	/* the far end's speech */
	virtual void ear(const s16 *pcm, s16 n) = 0;
protected:
	~VoicePath() = default;
};

/* the modem's speaker outside the Host (Options::speaker): a program's
   own audio device that lets the user hear the call, as ATM and ATL
   set it (on while it dials and trains with ATM1; ATM3 not while it
   dials; always with ATM2).  The core calls it on the line's thread */
class SpeakerPath {
public:
	/* the speaker's volume as it changes: 0 off, 1 to 3 ATL's; rate,
	   the line's samples a second */
	virtual void volume(s16 level, s32 rate) = 0;
	/* while it is on: n samples of the line, what came (rx) and the
	   modem's answer (tx); it must not block */
	virtual void audio(const s16 *rx, const s16 *tx, s32 n) = 0;
protected:
	~SpeakerPath() = default;
};

/* the non-volatile memory of the modem, outside the Host
   (Modem::set_nvram()): the stored profile, as text (lines of AT
   commands, nvram.cpp).  The program keeps the text where it can (a
   file), or gives no Nvram (the modem then has none: AT&W gives
   ERROR) */
class Nvram {
public:
	/* Puts the stored profile into *text. Returns false if there is
	   none to read. */
	virtual bool read(std::string *text) = 0;
	/* Writes text as the stored profile. Returns false if it cannot
	   (for example, the file is read-only); the modem continues. */
	virtual bool write(const std::string &text) = 0;
protected:
	~Nvram() = default;
};

struct Options {
	const char *name = "modem";     /* for the log */
	const char *dev_name = nullptr; /* for ATI3 */
	/* for +GSN where the Host gives none (Host::serial_number());
	   NULL: the device name */
	const char *serial = nullptr;
	s32 rate = 8000;                /* the line's sample rate */
	const char *country = nullptr;  /* by name; NULL: USA */
	/* the program takes a fax machine that calls itself (libdmodem's
	   fax receiver): answering in data mode, the modem finds one out
	   (fax_caller()) and, for a V.8 fax call, stops its data answer;
	   with +FAA=1 it takes the call on in class 1 instead */
	bool fax_detect = false;
	/* DSVD's voice path where the Host has none (VoicePath); NULL:
	   none */
	VoicePath *dsvd = nullptr;
	/* the speaker where the Host has none of its own (SpeakerPath);
	   NULL: none.  Host::speaker() is told all the same */
	SpeakerPath *speaker = nullptr;
};

/* The result codes: X(id, number, words).  The number is the index of
   the words (modem.cpp result_text); 5 has none.
   Fax, Data: adaptive answer (+FAA=1): the call is a fax call, or a
   data call (with ATV0 88 and 89, D-Modem's own numbers).
   Vcon: Rockwell's and US Robotics' voice mode (#CLS=8): the line taken
   for voice, where V.253's is OK (with ATV0 90, D-Modem's own).
   FcError: T.31's +FCERROR (8.4.1): +FRM or +FRH found a different
   signal (with ATV0 +F4).
   Delayed, Blacklisted: the country's rules for repeated call attempts
   (national.h): the number must wait, or has had too many unsuccessful
   calls (with ATV0 24 and 32, as Conexant's modems have them; ERROR
   below ATX4). */
#define DCORE_RESULTS(X) \
	X(Ok, 0, "OK") X(Connect, 1, "CONNECT") X(Ring, 2, "RING") \
	X(NoCarrier, 3, "NO CARRIER") X(Error, 4, "ERROR") \
	X(NoDialtone, 6, "NO DIALTONE") X(Busy, 7, "BUSY") \
	X(NoAnswer, 8, "NO ANSWER") \
	X(Fax, 9, "FAX") X(Data, 10, "DATA") \
	X(Vcon, 11, "VCON") \
	X(FcError, 12, "+FCERROR") \
	X(Delayed, 13, "DELAYED") X(Blacklisted, 14, "BLACKLISTED")

enum class Result {
#define DCORE_RESULT_ID(id, n, words) id = n,
	DCORE_RESULTS(DCORE_RESULT_ID)
#undef DCORE_RESULT_ID
};

/* the call (for programs that embed the modem) */
enum class LinkState { Idle, Connecting, Online, HangingUp };

class Modem {
public:
	/* a modem on host; ok() if it could be set up */
	Modem(Host &host, const Options &opt);
	~Modem();
	Modem(const Modem &) = delete;
	Modem &operator=(const Modem &) = delete;
	/* the constructor succeeded */
	bool ok() const { return ok_; }
	/* Sets the NVRAM (NULL: none) and runs its stored profile, as at
	   the power-on (nvram.cpp). Call it before the first command. */
	void set_nvram(Nvram *nv);

	/*
	 *    the program -> the modem
	 */

	/* characters from the DTE: commands, or data when online; returns
	   how many it took (see dte_space()) */
	s32 dte_input(const char *buf, s32 n);
	/* the characters dte_input() takes now (in V.80's Synchronous
	   Access Mode, up to +ITF's <off> in the buffer) */
	s16 dte_space() const;
	/* the DTE's characters that wait for the line: those held at the
	   escape, then the buffer's (MDMPRM_DTE_WAITING) */
	s32 dte_waiting() const
	{
		return xmit_count_ + static_cast<s32>(esc_held_.size());
	}
	/* the line's samples, while started(): n in, n out */
	void process(const s16 *in, s16 *out, s32 n);
	/* the timers: what is due now; the ms until the next one, or -1 */
	void poll();
	s32 next_timer_ms();

	/* a ring signal on the line (its cadence is checked) */
	void ring();
	/* the line's samples while it is on hook and not started (a host
	   that has them, such as a pipe or ALSA): caller ID sent before the
	   first ring (ETSI's after its alerting tone, the UK's, DTMF) is
	   listened for in them, with #CID on */
	void idle_audio(const s16 *in, s32 n);
	/* the line's polarity reversed while idle (a host that senses it):
	   caller ID may follow before the first ring (ETSI EN 300 659-1, BT
	   SIN 227), the line snooped for it for 5 s, with #CID on */
	void line_reversal();
	/* the local phone (a phone on the modem's own jack: Host's
	   senses_local_phone()) off or on hook: in voice mode V.253's
	   event 8, <DLE>H or <DLE>h, to the DTE; logged */
	void local_phone(bool off_hook);
	/* (see local_phone()) */
	bool local_phone_off_hook() const { return local_phone_off_; }
	/* a call that rings by itself (SIP): on = false, the caller gave up */
	void ring_signal(bool on);
	/* the caller of such a call, ahead of its first ring_signal(): date
	   the local "MMDDHHMM" (or ""), number and name ("" when not known,
	   nullptr when withheld); reported after the first RING as caller
	   ID on the line is, when +VCID asks for it */
	void caller_id(const char *date, const char *number,
		       const char *name);
	/* hang up (ATH, DTR off); hangup_now() also stops at once;
	   line_dropped(): the line ended the call (a SIP call that is over),
	   at once */
	void hangup();
	void hangup_now();
	void line_dropped();
	/* the line's word on the call it dials: answered (a voice dial's
	   OK), or failed with r (BUSY, NO ANSWER, NO CARRIER: the dial's
	   result, the line's line_dropped() to follow) */
	void line_answered();
	void line_failed(Result r);
	/* the line's Q.850 cause of the call's end (q850.h: Q.931's
	   cause, a SIP Reason header or the value of a SIP status), before
	   line_failed() or line_dropped(); AT+CEER gives it.  0: none, the
	   modem's own reason then */
	void set_line_cause(u8 cause) { line_cause_ = cause; }
	/* (see set_line_cause()) this call's, 0 for none yet */
	u8 line_cause() const { return line_cause_; }
	/* ATA, ATD<number> (adaptive false: no +FAA adaptive answer) */
	s16 answer(bool adaptive = true);
	s16 dial(const char *number);
	/* the call's fax over T.38 instead of the audio, for the rest of
	   the call (the line went over to it): the fax engine's packets to
	   Host::t38_send, max_data data octets in one at most (0: 300),
	   process() still its time (its audio silence); t38_rx(): a packet
	   that came; t38_lost(): a packet that did not come.  local_tcf:
	   T.38's data rate management method 1 (localTCF), no TCF over
	   T.38 (class 1: the DTE's not sent, one made for it).  0, or -1 when the modem is not in fax mode (or its
	   fax has no T.38).  t38_stop(): back to the audio */
	s16 t38_start(s32 max_data, bool local_tcf = false);
	void t38_stop();
	void t38_rx(const void *ifp);
	void t38_lost();
	/* the fax is over T.38 (t38_start() until t38_stop()) */
	bool t38() const { return t38_; }
	/* answering with +FAA=1, the call not yet found to be data or fax
	   (a T.38 offer now makes it a fax call: t38_start()) */
	bool adaptive_answering() const {
		return adapt_ == Adapt::Data || adapt_ == Adapt::Fax;
	}
	/* the call we answered is a fax machine's (its CNG, a V.8 CM of a
	   fax call, T.38): with +FAA=1 the modem has gone over to class 1,
	   with Options::fax_detect it waits for the program to take it */
	bool fax_caller() const { return fax_caller_; }
	/* a DSVD call's voice channel closed from our end (the program's
	   voice path has gone), the data going on; nothing on another
	   call */
	void dsvd_close_voice();
	/* the USRobotics remote feature upgrade now, in a call with LAPM
	   (link/usr_feature.h): mode 1 reads the Courier's records, 2 also
	   enables and disables features (sums of Terbo 4, V.FC 8, x2 16);
	   its +X2UP: line goes to the DTE at the end.  false when it
	   cannot start (no LAPM up, one going on, a value out of range) */
	bool usr_feature_now(int mode, int enable, int disable);
	/* the device reports an error */
	void error();

	/*
	 *    the modem -> the program
	 */

	/* its name in the log */
	const char *name() const { return name_; }
	/* the device's name (ATI3) */
	const char *dev_name() const { return dev_name_; }
	/* the line's sample rate (Hz) */
	s32 rate() const { return srate_; }
	/* the line runs above the voice band's rates (48000 Hz and up):
	   only the wideband pump (DP_VWB) runs there, and with no call
	   progress (a bare pair's, no exchange) */
	bool wideband() const { return srate_ > 9600; }
	/* a line without an exchange: AT&L1 or AT&L2, or wideband (no
	   dial tone, dialling or ringing) */
	bool leased() const { return wideband() || sregs_[SREG_LEASED]; }
	/* a 4-wire leased line (AT&L2): each way on a pair of its own */
	bool four_wire() const { return sregs_[SREG_LEASED] == 2; }
	/* the calling pump starts at once, with no call progress: the
	   wideband one, and on a leased line V.wb's and the 4-wire pumps
	   (V.29, V.33, V.27ter) and V.91 on a 4-wire digital circuit,
	   which have no answer tone to wait for;
	   the voice band's others listen for the answerer's tone first */
	bool leased_direct() const;
	/* V.ARC on a wideband line whose rate is a whole number of times
	   8000 Hz: that number (call progress and V.8 run at 8000 Hz on
	   the line's samples, as BinModem runs V.8 on a sound card); else
	   1 */
	s32 varc_narrow() const;
	/* the call is on a clear 64 kbit/s channel: +MS=CLEAR, or the
	   line says so (Host::clear_line()), on a digital line at 8000 Hz:
	   the clear channel pump at once, as on a leased line */
	bool clear_channel() const;
	/* +CBST's V.110 user rate, 0 for none */
	s32 cbst_rate() const;
	/* the rate of V.110's frames for it: asynchronous 14400 and
	   28800 bit/s on 19200's and 38400's (RA0, Table 8/V.110), else
	   cbst_rate() */
	s32 cbst_frame_rate() const;
	/* the line's audio runs (process()) */
	bool started() const { return started_; }
	/* we dialled */
	bool caller() const { return caller_; }
	/* the number dialled */
	const char *dial_string() const { return dial_string_; }
	/* data, fax or voice */
	enum MODEM_MODE mode() const { return mode_; }
	/* in fax mode, the class: 1, 10 for 1.0, 2, 20 for 2.0, or 6 for
	   ZyXEL's own */
	u8 fax_class() const { return fax_class_; }
	/* the call's state */
	LinkState link_state() const;
	/* a data connection is (or was, in this call) up */
	bool carrier() const { return carrier_; }
	/* the pump's rates (bit/s) */
	u32 tx_rate() const { return tx_rate_; }
	/* (see tx_rate()) */
	u32 rx_rate() const { return rx_rate_; }
	/* the call's modulation, as the pump table names it ("V34",
	   "V90", "K56Flex"): the name of CONNECT's Modulation: line;
	   NULL when it is not known */
	const char *modulation_name() const;
	/* the call's error correction ("LAPM", "MNP", "NONE"...), as
	   CONNECT's Protocol: line names it */
	const char *link_protocol() const { return protocol_name(); }
	/* the call's compression ("V42bis", "V44", "MNP5", "NONE"...), as
	   CONNECT's Compression: line names it */
	const char *link_compression() const { return compression_name(); }
#ifdef DMODEM_DIAG
	/* The statistics of the call that goes on now, or of the last
	   call.  A program reads them while the call goes on
	   (dmodem_stats()).  "have" tells which measures are valid
	   (DP_STATS_* of the pump, and SNAP_* below). */
	enum {
		SNAP_LEVELS = 1u << 0,   /* rx_level, tx_level */
		SNAP_TRAIN = 1u << 1,    /* train_peak */
		SNAP_LINK = 1u << 2,     /* the frame counts (V.42 or MNP) */
	};
	struct Snapshot {
		bool call, connected, ended, fax, caller;
		const char *modulation;  /* nullptr: never connected */
		const char *protocol, *compression;
		const char *cause;       /* nullptr while the call goes on */
		char tried[96];          /* the pumps in the order they ran */
		u32 tx_rate0, rx_rate0, tx_rate, rx_rate;
		u32 elapsed_ms, online_ms;
		u32 dp_have;             /* DP_STATS_* */
		u32 have;                /* SNAP_* */
		struct dp_stats dp;
		f32 rx_level, tx_level;        /* dBm0, while online */
		f32 train_peak;                /* dBm0, before CONNECT */
		u32 tx_chars, rx_chars, tx_frames, tx_resent;
		u32 rx_frames, rx_errors, timeouts, naks, rx_lost, tx_lost;
	};
	void snapshot(Snapshot &s) const;
#endif
	/* the DTE's retrain (what 1) or rate renegotiation (2) for the
	   pump to start (MDMPRM_LINK_REQ): false where it cannot be */
	bool link_req(s32 what);
#ifdef DMODEM_DIAG
	/* the highest rates to send (tx) and to receive (rx) at, bit/s (0:
	   no change; not below +MS's minimum), then a rate renegotiation
	   for them (as V.80's <EM><rate>, then <EM><rrn>): false where the
	   modulation cannot renegotiate */
	bool rate_limit(u32 tx, u32 rx);
#endif
	/* DTE data the remote does not have yet (with V.42: not
	   acknowledged) */
	bool tx_pending() const;
	/* DTE characters in the buffer */
	s16 xmit_count() const { return xmit_count_; }
	/* LAPM frames not sent or not acknowledged */
	bool link_tx_pending() const;
	/* the pumps' state shared over a call (dsplibs.h), and what they
	   learn of the line over calls (the program keeps it) */
	void *dp_runtime() const { return dp_runtime_; }
	/* (see dp_runtime()) */
	struct dsp_info &dsp_info() { return dsp_info_; }
	/* the network's G.711 law for the pumps of this call and the next
	   ones (dp_runtime_set_law: 1 mu-law, 2 A-law, 0 not known) */
	void set_line_law(s16 law);

	/* S-register num as the pumps use it, -1 if there is none: S7
	   and S11 kept in the country's limits (national.h) */
	s16 sreg(u32 num) const;
	/* sets S-register num (8 bits); -1 if there is none */
	s16 set_sreg(u32 num, s32 val) {
		if (num >= sizeof(sregs_))
			return -1;
		sregs_[num] = static_cast<unsigned char>(val);
		return 0;
	}

	/* the C interface of the data pumps (dsp/), see interface.cpp */
	struct modem *handle() { return handle_; }
	/* and the Modem behind it */
	static Modem *of(struct modem *m);
	/* modem_get_param(), modem_set_param(): MDMPRM_ and the country's
	   parameters; -1 if unknown */
	intptr_t get_param(u32 name);
	s32 set_param(u32 name, s32 val);
	/* the pumps' bits to and from the link */
	s32 get_bits(s16 nbits, u8 *buf, s32 n);
	s32 put_bits(s16 nbits, const u8 *buf, s32 n);
	/* characters to and from the DTE, for the pumps (fax, voice) */
	s32 send_to_dte(const char *buf, s32 n) { return pp_send(buf, n); }
	/* (see send_to_dte()) */
	s32 recv_from_dte(char *buf, s32 n) { return get_chars(buf, n); }

	/* the link layer's side (LinkOwner) */
	s32 get_chars(char *buf, s32 n);
	s32 link_chars(char *buf, s32 n);
	s32 put_chars(const char *buf, s32 n);
	/* the progress of the pump and of the link */
	enum Status {
		ST_OK, ST_DP_LINK, ST_PACK_LINK, ST_EC_LINK, ST_EC_RELEASE,
		ST_EC_ERROR, ST_ERROR, ST_DP_ERROR, ST_NOCARRIER,
		ST_NODIALTONE, ST_BUSY, ST_NOANSWER,
		/* a special information tone (call progress) */
		ST_SIT,
	};
	/* what the core does with it */
	void update_status(Status s);
	/* what XID (or MNP's LRs) agreed */
	void negotiated(s16 comp, bool v44, bool zstd, s32 dict_size,
			s32 max_string, bool mnp5, bool adc = false,
			bool mnp7 = false);
	/* HST (+MS=HST): the link agreed it in XID at 2400 bit/s, the
	   forward channel at bps; the call changes to DP_HST */
	void hst_switch(s32 bps);
	/* HST's link turns the channels around: the pump follows
	   (MDMPRM_HST_TURN) */
	void hst_turn() { hst_turns_++; }
	/* HST's rates for XID, 0 none */
	u8 hst_offer() const;
	/* MNP 10's rate shifts (dlink's mnp.h, LinkOwner): the
	   modulations the pumps can change to on this line, the one
	   running, the receiver's level and eye quality, a shift's
	   change of the pumps begun, the cellular transmit level */
	u32 mnp10_mods() const;
	dlink::Mod mnp10_mod() const;
	void mnp10_line(s16 &dbm, s16 &eqm) const;
	bool mnp10_shift(const dlink::Shift &s);
	void mnp10_tx_level(s16 db);
	/* ETC (S116, core/etc.h): AT&F5's cellular settings or AT&F6's
	   landline ones */
	void etc_profile(int n);
	/* ETC is on (/ETC in CONNECT, 0x82 in #UD's error control):
	   S116's bits 0 to 2, or the landline side found an ETC caller */
	bool etc_on() const
	{
		return (sregs_[SREG_ETC] & 7) != 0 || etc_peer_;
	}
	/* the DTE's in-band command in V.80's Synchronous Access Mode */
	void sync_command(dlink::SyncCommand c, u8 tx, u8 rx);
	/* a debug line with the modem's name */
	void logf(const char *fmt, ...) DMODEM_PRINTF(2, 3);

	/* the version and the name ATI shows */
	static const char *const author, *const product, *const version;
	/* the extended parameters of other modems' setup strings it keeps
	   (at most), their values (at most) */
	enum { KEPT_PARAMS = 40, KEPT_VALUES = 9 };

private:
	enum State {
		IDLE = 0x1, DP_ESTAB = 0x2, EC_ESTAB = 0x4, ONLINE = 0x5,
		COMMAND_ONLINE = 0x6, EC_DISC = 0x7, DP_DISC = 0x9,
	};
	/* what process() runs */
	enum class Run { None, Dp, CallerId, Voice, Fax };
	/* what runs after a number of samples */
	enum class Later { None, Stop, ChangeDp, CallerIdStop };
	/* why a call ended (ATI11) */
	/* why a call ended: X(id, ATI11's words).  AnyKey, DteReset and
	   DtrOff are the local hangups that AT#UD tells apart (a
	   character from the DTE while the call came up, ATZ, DTR off):
	   ATI11 calls them local hangups too.  Security: ZyXEL's security
	   (*G3 to *G5), the third wrong password.  Sit: a special
	   information tone (E.180 6), the network cannot complete the
	   call. */
#define DCORE_CAUSES(X) \
	X(None, "None") X(LocalHangup, "Local hangup") \
	X(RemoteCleardown, "Remote cleardown") \
	X(LineDropped, "Line dropped") X(CarrierLost, "Carrier lost") \
	X(NoDialtone, "No dial tone") X(Busy, "Busy") \
	X(NoAnswer, "No answer") X(TrainingFailed, "Training failed") \
	X(ProtocolFailure, "Protocol failure") \
	X(NoCarrier, "No carrier") \
	X(AnyKey, "Local hangup") X(DteReset, "Local hangup") \
	X(DtrOff, "Local hangup") \
	X(Security, "Security check") \
	X(Sit, "Special information tone")
	enum class Cause {
#define DCORE_CAUSE_ID(id, words) id,
		DCORE_CAUSES(DCORE_CAUSE_ID)
#undef DCORE_CAUSE_ID
	};
	enum { EV_RING_CHECK = 0x01, EV_ESCAPE = 0x02 };

	/* the state machine (modem.c) */
	s16 set_state(State s);
	void hup(bool local);
	u32 dp_hangup();
	/* the samples for the link's last frame to go out (see modem.cpp) */
	u32 disc_samples() const;
	s16 start_call(bool keep_line = false);
	s16 do_start();
	s16 stop_call();
	bool dte_hold(bool output);
	s16 set_hook(s16 state);
	void setup_config();
	void change_dp();
#ifdef DMODEM_DIAG
	void note_pump(u32 id);
#endif
	s16 dial_start();
	void dialed();
	s16 link_init();
	static s16 dte_dirs(u32 direction);
	bool link_compression_ok();
	void report(Result r);
	void events(u16 ev);
	void leased_poll();
	void leased_stop();
	s16 at_ampT(char *p, s16 *len);
	bool link_plain() const;
	s16 loop3_start(bool self_test);
	s16 test_end(bool timer);
	void test_events();
	void test_started();
	void print_test_errors();
	void schedule_event(u16 mask, u32 ms);
	void sregs_init();
	s16 homolog_init(s32 id, const char *name);
	std::string country_name() const;
	s16 set_mode(enum MODEM_MODE mode);
	s16 reset();
	s16 online();
	s16 hook(s16 state);
	void update_speaker();
	/* the speaker at volume (0 off): the Host's and Options::speaker */
	void set_speaker(s16 volume);
	s16 check_escape(const char *buf, s32 n);
	void run(s16 *in, s16 *out, s32 n);
	void dp_process(s16 *in, s16 *out, s32 n);
	int narrow_process(s16 *in, s16 *out, s32 n);
	void cid_process(s16 *in, s16 *out, s32 n);
	void cid_stop();
	s16 cid_start(u32 ms);
	void voice_process(s16 *in, s16 *out, s32 n);
	s16 voice_start(bool off_hook = true);
	void voice_stop();
	void voice_hold();
	void voice_calling_tones();
	s16 voice_command(enum VOICE_CMD cmd);
	s16 voice_tone_next();
	s16 voice_dial(const char *number);
	void keep_dial_string(const char *number);
	void voice_dial_check();
	s32 voice_dial_left_ms();
	void voice_dial_end(Result r);
	void voice_line_gone();
	void voice_drain();
	s16 voice_set_device(u16 device);
	void voice_unroute();
	void voice_init();
	/* the # voice settings' defaults (#VTD, #VSD, ...) */
	void hash_init();
	void fax_process(s16 *in, s16 *out, s32 n);
	void fit_tick(s32 n);
	s16 fax_start();
	void fax_engine_delete();
	void fax2_reset();
	/* the text telephones' settings as at the start (ATZ) */
	void text_reset();
	/* the pump +MS has is a text telephone's (V.18, 5-bit, EDT) */
	bool text_pump() const;
	/* the call is relayed (Host::relay_line(), in data mode) */
	bool relay_channel() const;
	/* the call starts with V.8 bis (+A8E's <v8b> 1): a data call that
	   starts with V.8, not on a leased line */
	bool v8bis_call() const;
	/* the V.ARC mode that V.8 bis and V.8 offer (MDMPRM_VARC_OFFER):
	   the one +MS names, else +VARCBIS's, 0 on a call that is not
	   data */
	s32 varc_offer() const;
	/* V.ARC's block tells one pair of wires (MDMPRM_VARC_WIRES): the
	   2W name in +MS, else +VARCBIS's <wires> */
	bool varc_wires() const;
	/* and offers V.70's DSVD in it (+DSVD=1) */
	bool dsvd_offered() const;
	/* and offers V.61's ASVD in it (+ASVD=1) */
	bool asvd_offered() const;
	/* the call has a voice path: the Host's (dsvd_voice()) or the
	   program's (Options::dsvd) */
	bool has_voice();
	/* struct dp_voice's calls (V.61's speech), to that path */
	static void voice_state_cb(void *ctx, int on);
	static int voice_mic_cb(void *ctx, s16 *pcm, int n);
	static void voice_ear_cb(void *ctx, const s16 *pcm, int n);
	/* struct dp_relay's calls, to the Host's */
	static int relay_state_cb(void *ctx, s32 *tx, s32 *rx);
	static int relay_read_cb(void *ctx, unsigned char *buf, int max);
	static int relay_write_cb(void *ctx, const unsigned char *buf, int n);
	bool has_fax2() const;
	s16 fax2_command(unsigned cmd, unsigned param);
	void fax_found(const char *why);
	s16 adaptive_param() const;
	static void fax_t38_send(void *ctx, const void *ifp);
	void later(Later what, u32 samples);
	const char *dp_name(s16 id) const;
	const char *protocol_name() const;
	const char *compression_name() const;
	void v8_reports();
	void connect_reports(s16 m);
	void set_cause(Cause c);
	void call_stats();
	void pep_stats();
	void rockwell_stats();
	void unimodem_diag();
	/* V.59's managed objects (v59.cpp): +TMO; the high-level object
	   of the last call's modulation, a mode object's code, an object's
	   value by its tag */
	s16 at_TMO(char *p, s16 *len);
	s16 v59_high_now() const;
	u32 v59_mode(u16 tag) const;
	std::string v59_value(u16 tag) const;
	/* V.250's +T commands on V.58's test objects (v58.cpp) */
	s16 at_T(char *p, s16 *len);
	void rate_history(u32 tx, u32 rx);

	/* the configurators (config.cpp): AT!R, AT!M, AT!C, AT!CF, AT!CT; the
	   modem idle and on hook (they run only then); the DTE's
	   characters to the one that runs, its end, its early end (a RING,
	   DTR off), its timers */
	s16 at_bang(char *p, s16 *len);
	void model_listing();
	bool conf_idle() const;
	void conf_feed();
	void conf_check();
	void conf_close();
	void conf_poll();
	s32 conf_next_ms() const;

	/* the AT interpreter (at.cpp) */
	void at_process();
	s16 at_command(char *cmd);
	s16 at_set_sreg(s16 num, char c, s16 lo, s16 hi, s16 *len);
	/* a command that sets one S-register to its digit (E, L, M, &C,
	   \N and the others, at.cpp): true if p is one, *len its
	   characters, *ret 0 or -1 (the digit out of range) */
	bool sreg_command(const char *p, s16 *len, s16 *ret);
	/* after &K: its digit in SREG_COMP to %C's */
	void comp_from_ampK();
	/* after \N: the error control mode of SREG_EC */
	void ec_mode_from_sreg();
	bool mnp10_command(const char *p, s16 *len, s16 *ret);
	s16 at_A(char *p, s16 *len);
	s16 at_B(char *p, s16 *len);
	s16 at_D(char *p, s16 *len);
	s16 at_H(char *p, s16 *len);
	s16 at_I(char *p, s16 *len);
	s16 at_O(char *p, s16 *len);
	s16 at_ampV(char *p, s16 *len);
	s16 at_S(char *p, s16 *len);
	s16 at_Z(char *p, s16 *len);
	/* ZyXEL's security commands (*G, *Hn=, *HS=, *V) and stored
	   numbers (&Zn=) */
	static bool zyxel_star(const char *p);
	s16 at_star(char *p, s16 *len);
	s16 at_ampZ(char *p, s16 *len);
	/* the stored profile (nvram.cpp): AT&W, AT&Y, AT&F's factory
	   settings, a line of the profile run, the profile run (ATZ), its
	   text, and its text written */
	s16 at_ampW(char *p, s16 *len);
	s16 at_ampY(char *p, s16 *len);
	void factory();
	s16 nv_run(const std::string &line);
	void nv_restore();
	std::string nv_text() const;
	s16 nv_write();
	bool sec_unlocked(std::string &arg) const;
	s16 at_GCI(char *p, s16 *len);
	/* +GMI, +GMM, +GMR, +GSN, +GOI, +GCAP (see at.cpp) */
	s16 at_identity(char *p, s16 *len);
	s16 at_CEER(char *p, s16 *len);
	s16 at_MS(char *p, s16 *len);
	s16 at_text(char *p, s16 *len);
	s16 at_PMH(char *p, s16 *len);
	s16 at_FCLASS(char *p, s16 *len);
	s16 at_FLO(char *p, s16 *len);
	unsigned fax2_nr() const;
	void fax2_ffc(unsigned *ffc) const;
	unsigned fax2_other(const char *name) const;
	/* T.32 clause 9: the DCE-DTE packet protocol (+FPP=1) */
	bool pp_on() const;
	void pp_off();
	s32 pp_send(const char *buf, s32 n);
	void pp_pack(const char *buf, size_t n);
	void pp_pump();
	void pp_body();
	void pp_body_again();
	s32 pp_filter(const char *buf, s32 n, std::string *rest);
	s16 fax2_param_cmd(const struct Fax2Param &t, const std::string &name,
			      bool query, bool range, bool set, const char *v,
			      const char *end);
	s16 at_zfax(char *p, s16 *len);
	s16 at_CK(char *p, s16 *len);
	s16 at_CID(char *p, s16 *len);
	s16 at_VRID(char *p, s16 *len);
	void cid_keep(void *cid);
	s16 at_voice(char *p, s16 *len, bool hash = false);
	s16 at_hash(char *p, s16 *len);
	s16 at_CLS(char *p, s16 *len);
	s16 at_hash_vls(char *p, s16 *len);
	s16 at_hash_format(char *p, s16 *len);
	s16 at_VSM(char *p, s16 *len);
	s16 at_fax(char *p, s16 *len);
	s16 at_F34(char *p, s16 *len);
	s16 fax_command(enum FAX_CMD cmd, u32 val);
	s16 at_fax2(char *p, s16 *len);
	std::string fclass() const;
	s16 at_kept(const char *p, s16 *len);
	void kept_init();
	/* a kept parameter's values (its name as kept_params has it) */
	const u32 *kept(const char *name) const;
	/* \N<n>: S103 and +ES; and +ES's values as a \N in S103 */
	void set_ec_mode(s16 n);
	void ec_mode_from_es();
	struct VoiceParam;
	s16 voice_params(char *p, const char *cmd, VoiceParam *param,
			 s16 *len, const char *prefix, const char *suffix);
	void puts(const char *s);
	/* (see puts(const char *)) */
	void puts(const std::string &s) { puts(s.c_str()); }
	void crlf();
	/* the <CR><LF> before a command line's first information text
	   (V.250 6.2.6, with ATV1), if it is due */
	void text_head();
	/* the modem's own text to the DTE (echo, results, information):
	   in EBCDIC while the DTE's command text is EBCDIC */
	void put_text(const char *buf, s32 n);
	/* EBCDIC at the DTE (+DEBC, ebcdic.h, docs/ebcdic.md): true while
	   the DTE's command text is EBCDIC */
	bool ebcdic() const;
	/* true while the data of a call is changed too (+DEBC's <data>) */
	bool ebcdic_data() const;
	/* +DEBC's code page */
	const ebcdic::CodePage &ebcdic_page();

	Host &host_;
	struct modem *handle_;
	bool ok_ = false;
	const char *name_, *dev_name_, *serial_;
	s32 srate_;
	s32 frag_;
	/* V.8 before V.ARC on a wideband line: the pump runs at 8000 Hz
	   and has 1 of each narrow_ of the line's samples (their mean),
	   and each of its samples goes out narrow_ times; 1 when the pump
	   runs at the line's rate */
	s32 narrow_ = 1;
	s32 narrow_sum_ = 0, narrow_count_ = 0;
	std::vector<s16> narrow_in_, narrow_out_;
	std::deque<s16> narrow_held_;

	/* the call */
	u16 state_ = IDLE;
	bool started_ = false;
	bool command_ = true;
	/* a fax or voice command ended: the DTE's characters after its
	   data are its next commands (process() runs them) */
	bool commands_due_ = false;
	/* the DTE is in data mode on this call (online, not online command
	   state); set_state() keeps it */
	bool data_on_ = false;
	/* a data call or a fax data phase ended that the DTE did not end:
	   its characters are discarded until it is quiet for
	   DTE_QUIET_MS (dte_hold()).  The time of the DTE's last
	   character, and of the last data to it in data mode */
	bool dte_discard_ = false;
	u32 dte_dropped_ = 0;
	u64 dte_in_ms_ = 0, dte_out_ms_ = 0;
	Result result_ = Result::Ok;
	bool have_result_ = false;
	s16 hook_ = MODEM_HOOK_ON;
	bool caller_ = false;
	bool carrier_ = false;
	u32 rx_rate_ = 0, tx_rate_ = 0;
	enum MODEM_MODE mode_ = MODEM_MODE_DATA;
	u32 min_rate_, max_rate_;
	/* V.92 modem-on-hold: +PMH (0 on), +PMHT (the T1 code we grant),
	   +PMHR (ours, until the pump takes it) */
	s16 moh_off_ = 0, moh_timer_ = 5;
	s32 moh_req_ = 0;
	unsigned char sregs_[256] = {};
	/* the extended parameters of other modems' setup strings, kept
	   with no effect (at.cpp): their values, how many */
	u32 kept_[KEPT_PARAMS][KEPT_VALUES] = {};
	u16 kept_n_[KEPT_PARAMS] = {};
	const struct homolog_set *homolog_ = nullptr;
	/* the country's tones (dsp/tones.h: busy and congestion for the
	   call progress pump), and whether homolog_ is only the default's
	   line settings for a country the table has not (tones_only_) */
	const tones::Country *tones_ = nullptr;
	bool tones_only_ = false;

	/* events and timers */
	u16 event_ = 0, new_event_ = 0;
	bool timer_on_ = false;
	u32 timer_at_ = 0;
	u64 count_ = 0;
	u64 later_at_ = 0;
	Later later_ = Later::None;
	/* AT&L1: the call to start again by itself (ATD's or ATA's, or
	   S0's answer) after a NO CARRIER, at leased_at_ms_ (0: none due);
	   S0's answer only once a command line has come since a local
	   hang up (so that one can be typed to stop it) */
	enum class Leased { None, Dial, Answer };
	Leased leased_role_ = Leased::None;
	u64 leased_at_ms_ = 0;
	bool leased_auto_ = true;
	/* ZyXEL's security on an answered call (zyxel_sec.h), the stored
	   numbers (AT&Z0= to AT&Z9=), and a call back due: its number,
	   when (now_ms(), 0: none) */
	ZyxelSecurity zsec_;
	/* ZyXEL's secondary channel (AT*S1): V.34's auxiliary channel
	   asked for in MP (MDMPRM_V34_AUX) */
	s16 sec_channel_ = 0;
	std::string stored_[ZyxelSecurity::SLOTS];
	/* the NVRAM (NULL: none), the setting lines of its stored profile,
	   and a line of the profile that runs now */
	Nvram *nvram_ = nullptr;
	std::vector<std::string> nv_settings_;
	bool nv_busy_ = false;
	std::string callback_;
	u64 callback_at_ms_ = 0;
	void zsec_poll();
	s16 zsec_out(u8 *buf, s16 n);
	/* when the line's samples last went through (now_ms()): a stop due
	   after samples is done on time once they have stopped coming (a
	   SIP call ringing without early media has none) */
	u64 samples_at_ms_ = 0;

	/* AT */
	u16 at_count_ = 0;
	char at_line_[64] = {};
	char at_cmd_[64] = {};
	/* EBCDIC (+DEBC=1): the last command line's "AT" was EBCDIC; the
	   first octet of the command line, as the DTE sent it; the code
	   page */
	bool ebc_ = false;
	char at_raw0_ = 0;
	/* while a command line runs: 1 if its text is EBCDIC, 0 if not;
	   -1 at other times */
	s8 line_ebc_ = -1;
	/* a command line runs and has sent no text: the next information
	   text starts with <CR><LF> (ATV1); a result code clears it */
	bool text_head_ = false;
	ebcdic::CodePage ebc_page_;

	/* rings */
	u16 ring_count_ = 0;
	u32 ring_first_ = 0, ring_last_ = 0;
	/* the start of the call's first ring burst (S1 0 then) */
	u32 call_ring_ms_ = 0;
	/* the country's least time from the first ring to the auto
	   answer, ms (0: none) */
	u32 answer_min_ms() const;
	/* the country's rules (national.h) */
	const national::Rules &rules() const;
	/* the unsuccessful calls of each number (AT*B, AT*D), the number
	   of this call */
	national::CallAttempts attempts_;
	std::string attempt_number_;
	/* when the last call went on hook (now_ms(), 0: none yet), and
	   if we answered it; a dial that waits for the country's time on
	   hook: when it is due (0: none) */
	u64 onhook_ms_ = 0;
	/* the Q.850 cause: the line's for this call (set_line_cause()),
	   the last call's for AT+CEER */
	u8 line_cause_ = 0, last_cause_ = 0;
	/* the Q.850 cause of a call that ended for cause (no cause from
	   the line): the modem's own reasons as a network would give
	   them */
	static u8 q850_of(Cause cause);
	bool onhook_after_in_ = false;
	u64 dial_wait_at_ms_ = 0;
	/* ATD's checks of the national rules on number (null: the last
	   number): 0 to dial now, 1 when the dial waits for the time on
	   hook, -1 when a result was reported (DELAYED, BLACKLISTED or
	   ERROR) */
	s16 dial_rules(const char *number);
	void dial_wait_poll();
	/* AT*B and AT*D: the blacklisted or delayed numbers */
	void list_attempts(national::CallAttempts::Verdict v);
	u16 cid_requested_ = 0;
	void *cid_ = nullptr;
	/* cid_ listens after the first ring, its window kept by that ring's
	   pulses (ring()) */
	bool cid_ring_ = false;
	/* idle_audio()'s receiver */
	void *idle_cid_ = nullptr;
	/* caller_id()'s MDMF message, until the first RING */
	std::vector<u8> cid_msg_;
	/* the last caller ID message that the modem reported, for +VRID
	   (V.253 9.1.3) */
	std::vector<u8> cid_last_;

	char dial_string_[128] = {};
	/* what call progress dials: the dial string, and after a ';'
	   (dialed_: in command state, the call kept) what ATD adds; the
	   rest of the ATD line, to run then */
	char dialing_[128] = {};
	bool dialed_ = false;
	/* MNP 10's dial modifiers (Microcom's) in the number we dial, for
	   that call alone: K the cellular mode ()M1), J the start at 1200
	   bit/s (*H1), O the cell side's call (MNP reliable, )M1, @M18,
	   *H1); -1 where a modifier sets nothing (the S-register then) */
	struct DialMods {
		bool cell = false;
		bool reliable = false;
		s16 level = -1;
		s16 start = -1;
	};
	DialMods dial_mods_;
	static DialMods read_dial_mods(const char *number);
	s16 mnp10_start_mode() const;
	char dial_rest_[64] = {};
	u16 escape_count_ = 0;
	u32 last_esc_check_ = 0;

	/* the DTE's characters on their way to the line or the AT
	   interpreter */
	char *xmit_ = nullptr;
	s16 xmit_size_ = 0, xmit_head_ = 0, xmit_tail_ = 0, xmit_count_ = 0;
	/* the DTE's data still in the buffer when the escape took effect
	   (+++ itself among it): for the line when the call is online
	   again, ahead of what comes then */
	std::string esc_held_;

	/* the link layer: what is asked (ec LAPM, mnp, mnp_first,
	   required: see dlink::Config), then what the call has */
	struct Cfg {
		bool ec, ec_detector;
		bool mnp, mnp_first, required;
		s16 mnp_info;           /* N401 */
		s16 tx_win, rx_win, tx_info, rx_info;
		s16 comp;
		s32 dict_size, max_string;
		bool v44;               /* V.44 rather than V.42bis */
		bool zstd;              /* zstd (V.cvm) rather than either */
		bool adc;               /* Hayes ADC (S46) rather than all */
		bool mnp5;
		bool mnp7;              /* MNP 7 rather than MNP 5 */
		bool mnp_on;            /* the call has MNP */
		bool sync;              /* V.80 Synchronous Access Mode */
	} cfg_ = {};
	/* the directions (Config::comp's bits) +DS's and +DS44's
	   <compression_negotiation> 1 require (link_init()) */
	s16 comp_need42_ = 0, comp_need44_ = 0;
	/* Synchronous Access Mode: the rates the DTE last heard of (an
	   <EM><rate> when they change) */
	u32 sync_tx_ = 0, sync_rx_ = 0;
	/* the retrains and renegotiations the DTE has heard of
	   (<EM><rtn>, <EM><rrn>: all but those it asked for, dte_rt_ and
	   dte_rn_ of them), and all of them: after one, an <EM><rate>
	   once the pump has set its rates again (rate_sets_ past
	   sync_rate_mark_) */
	u32 sync_rt_ = 0, sync_rn_ = 0, sync_events_ = 0;
	u32 dte_rt_ = 0, dte_rn_ = 0;
	u32 rate_sets_ = 0, sync_rate_mark_ = 0;
	bool sync_rate_due_ = false;
	/* the DTE's retrain (1) or renegotiation (2) for the pump
	   (MDMPRM_LINK_REQ: V.80's <EM><rtn>, <EM><rrn>; ATO1, ATO3) */
	s32 link_req_ = 0;
	/* the highest rate to receive at (V.80's <EM><rate>), 0: as
	   max_rate_ */
	u32 max_rx_rate_ = 0;
	/* +MS named a V.ARC mode on one pair of wires (VARC2W, ...) */
	bool ms_two_wire_ = false;
	dlink::Link *link_ = nullptr;
	LinkOwner *link_owner_ = nullptr;
	/* V.54's loop tests (AT&T): the test, loop 3's samples back into
	   the pump, the test's end by S18 (ms, 0 none), AT&T0's result
	   due when the TERM has gone */
	v54::LoopTest test_;
	bool loop3_ = false;
	std::deque<s16> loop3_buf_;
	u64 test_end_ms_ = 0;
	bool test_reply_ = false;
	/* the test was started by V.250's +TRDL or +TAL: OK when it runs,
	   in online command state (AT&T6 and AT&T1: CONNECT, online);
	   +TRES's result of the last +TSELF (0 none, 1 pass, 2 fail) */
	bool test_cmd_ = false;
	u8 tres_ = 0;
	/* V.13's simulated carrier (S48=1, a call with no error
	   correction), the bits to the link through it */
	v13::SimCarrier sim_;
	bool sim_on_ = false;
	std::vector<u8> sim_bits_;

	/* MNP 10's change of the pumps (mnp10_shift()): none; the pump's
	   own retrain or renegotiation (InPump, done when it sets both
	   rates again); the start-up again in another modulation: the
	   silence with no pump (Quiet), then the pump's training
	   (Training); the sample count it times out at, the rates' count
	   before, the rate cap the shift leaves (MDMPRM_MAX_RATE, 0 none),
	   the pump to start (its DP_ID) */
	enum class ShiftPhase { None, InPump, Quiet, Training };
	ShiftPhase shift_ = ShiftPhase::None;
	u32 shift_end_ = 0, shift_drop_ = 0;
	u32 shift_mark_ = 0;
	u32 shift_cap_ = 0;
	u32 shift_dp_ = 0;
	/* the cellular transmit level (a gain on the pump's samples), the
	   received signal's power (mean square, smoothed) */
	f32 tx_gain_ = 1;
	/* the data transmit level's gain (S91) on this call */
	f32 level_gain_ = 1;
	/* ETC's transmit filter (S116 bit 5, +EF) on this call */
	EtcFilter etc_filter_;
	bool etc_tx_ = false;
	/* the landline side's detector of an ETC caller: samples it still
	   listens, the caller found */
	EtcToneDetector etc_det_;
	s32 etc_listen_ = 0;
	bool etc_peer_ = false;
	f32 rx_pow_ = 0;
	void shift_tick();
	void shift_end(bool ok);
	void shift_pump();
	/* rate under the shift's cap (0: no limit) */
	u32 rate_cap(u32 rate) const {
		return shift_cap_ && (!rate || shift_cap_ < rate) ?
			shift_cap_ : rate;
	}

	/* the data pumps */
	u32 dp_requested_ = 0;
	/* HST's forward rate (bit/s) from XID once the call has left
	   V.22bis for DP_HST, else 0 (MDMPRM_HST_START) */
	s32 hst_bps_ = 0;
	/* the times HST's link turned the channels around in the call
	   (MDMPRM_HST_TURN) */
	s32 hst_turns_ = 0;
	s16 line_law_ = 0;
	Run run_ = Run::None;
	struct dp *dp_ = nullptr;
	void *dp_runtime_ = nullptr;
	void *dcr_ = nullptr;
	struct dsp_info dsp_info_ = {};
	/* the last call's statistics, or this one's (ATI11): the pumps'
	   (MDMPRM_STATS), and the core's own: whether there was one, fax
	   or not, when it started, came up (CONNECT) and ended (host ms),
	   whether we called, its modulation (the pump's id), its rates at
	   CONNECT and at its
	   end, why it ended, the line's power each way while it was up
	   (sums of squares over samples) */
	struct dp_stats dp_stats_ = {};
	struct dp_vcvm vcvm_ = {};      /* V.cvm's: +CVM's settings, the
					   pump's figures (MDMPRM_VCVM) */
	void vcvm_refresh();
	enum { RATE_HISTORY = 16 };
	struct CallStats {
		bool call, fax, connected, ended;
		bool caller;
		u32 start, up, end;
		s16 dp;
		u32 tx0, rx0, tx1, rx1;
		/* the DTE's characters online that did not fit in its
		   buffer (lost) */
		u32 tx_lost;
		Cause cause;
		f64 rx_pow, tx_pow;
		u64 samples;
		/* the transmit power in the first second of data, and its
		   samples (V.59's initialTxPower) */
		f64 tx_pow0;
		u64 samples0;
		/* the rates each way from CONNECT on, as they changed (the
		   last RATE_HISTORY) */
		u32 tx_hist[RATE_HISTORY], rx_hist[RATE_HISTORY];
		u8 tx_hist_n, rx_hist_n;
#ifdef DMODEM_DIAG
		/* the pumps in the order they ran (dp_name()s, one space
		   between them), and the highest received level of a block
		   before CONNECT (dBm0; -99 if none): they tell how far a
		   call that failed came */
		char tried[96];
		f32 train_peak;
#endif
	} stats_ = {};
	/* the last +TMO's arguments (+TMO alone repeats it) */
	std::string last_tmo_;
	s16 *scratch_ = nullptr;
	s32 scratch_len_ = 0;
	void *voice_ = nullptr;
	/* +VLS's device while voice_ runs (VOICE_DEVICE_*) */
	u16 voice_device_ = VOICE_DEVICE_NONE;
	struct voice_info voice_info_ = {};
	u16 voice_events_ = 0;          /* +VEM */
	/* +VSM's silence compression sensitivity and expansion, taken
	   and kept (the modem compresses no silence) */
	u8 vsm_scs_ = 0, vsm_sel_ = 0;
	/* Rockwell's and US Robotics' voice dialect: voice mode entered
	   with #CLS=8 (its results VCON, its #VTS in 100 ms); #VLS's
	   device; #VSM=129, US Robotics' ADPCM (G.726) for #VBS=4; the
	   kept # settings (hash_settings in at.cpp); the next OK a VCON
	   (the line taken: ATA, ATD, #VLS) */
	bool hash_voice_ = false;
	u16 hash_vls_ = 0;
	bool usr_adpcm_ = false;
	u32 hash_kept_[8][3] = {};
	bool vcon_next_ = false;
	bool local_phone_off_ = false;  /* local_phone() */
	/* the elements of a +VTS string, played in turn: a DTMF digit
	   (its character), a hook flash, or a tone of f1 and f2 Hz (0:
	   none); d in 10 ms */
	struct VoiceTone {
		char dtmf;
		u16 f1, f2, d;
		bool flash;
	};
	std::vector<VoiceTone> vts_;
	size_t vts_next_ = 0;
	std::vector<VoiceTone> dtmf_tones(const char *number);
	/* a voice dial under way (ATD in voice mode): since when (ms) */
	bool voice_dialing_ = false;
	u32 voice_dial_since_ = 0;
	/* it dials the number (in vts_) first; its timers from then */
	bool voice_dial_digits_ = false;
	/* the voice engine's command (a VOICE_CMD: +VTS's tones, +VTX,
	   +VRX, +VTR) until its OK or ERROR, -1 for none */
	s16 voice_cmd_ = -1;
	/* the line gone during +VTX or +VTR (duplex): the DTE's samples
	   discarded up to their end (a <DLE> code) */
	bool voice_drain_ = false, voice_drain_dle_ = false;
	bool voice_drain_duplex_ = false;
	/* the voice call's line kept off hook after +FCLASS left voice
	   mode (V.253 5.3.2), for ATA or ATD on it; the calling tones the
	   voice engine heard so far (CNG, V.25's CT) that +FAA=1 acted on */
	bool voice_held_ = false;
	/* V.80 (8.8.4.3): the carrier of a Synchronous Access Mode call
	   ends (<EM><eot>, or the remote's), and the line stays off hook
	   (voice_held_) for ATH */
	bool sync_hold_ = false;
	bool v110_ = false;             /* the call runs V.110 (clear
					   channel) */
	bool svd_ = false;              /* V.8 bis chose DSVD (V.70): the
					   link is V.76's multiplexer */
	u32 voice_cng_seen_ = 0, voice_ct_seen_ = 0;
	void *fax_ = nullptr;
	/* adaptive answer, while the call we answer is not yet known to
	   be data or fax: Off, or the program's (Options::fax_detect),
	   or +FAA=1's from data mode (Data) or class 1 (Fax: the data
	   answer runs, +FCLASS=0 until a fax is found out or the call
	   ends); the caller found to be a fax machine; its CNG detector
	   and the bursts it found cut short so far; where the answer
	   tone starts (count_) */
	enum class Adapt { Off, Detect, Data, Fax };
	Adapt adapt_ = Adapt::Off;
	VoicePath *dsvd_path_ = nullptr;     /* Options::dsvd */
	SpeakerPath *speaker_path_ = nullptr; /* Options::speaker */
	s16 speaker_on_ = 0;                 /* set_speaker()'s volume */
	bool fax_detect_ = false;
	bool fax_caller_ = false;
	dsp::CngDetect *cng_ = nullptr;
	u16 cng_cut_ = 0;
	u64 answer_tone_at_ = 0;
	/* +FCLASS's fax class: 1, 10 for 1.0, 2, 20 for 2.0, or 6 for
	   ZyXEL's own (mode_ is MODEM_MODE_FAX for each); the engine in
	   fax_ class 2's (FAX2_*) */
	u8 fax_class_ = 1;
	bool fax2_ = false;
	/* +FIT (T.31 8.5.4): the samples in command state, off hook in a
	   fax mode, with no character from the DTE; +FCLASS=0 due when the
	   line is free after a timeout with <action> 0 */
	u32 fit_idle_ = 0;
	bool fit_reset_ = false;
	/* class 2, 2.0 or 6, the engine class 2's (else class 1 or 1.0) */
	bool fax2_class() const {
		return fax_class_ == 2 || fax_class_ == 20 || fax_class_ == 6;
	}
	/* ZyXEL's fax mode (class 6, docs/proprietary/zyxel-fax.md): #B (0, 1: the
	   DTE's DC2 for each page), #V, #T, #R, #L, #C and #P (the local
	   identity) */
	struct ZFax {
		u8 b = 0, v = 1, t = 0, r = 0, l = 2, c = 0;
		std::string p;
		bool poll = false;      /* #B2: the next call polls */
	} zfax_;
	/* #B3, ZyXEL's ring cadence meter: on until a key; a ring burst
	   on now, the time of the last change and of the last pulse */
	bool cadence_ = false, cadence_on_ = false;
	u64 cadence_edge_ms_ = 0, cadence_pulse_ms_ = 0;
	void cadence_start();
	void cadence_line(const char *label, u64 ms);
	void cadence_poll();
	s32 cadence_next_ms() const;
	/* ATCK's key (ZyXEL's encryption, S102): registers A and B, from
	   the power-on value (zdes_default_key) */
	u8 zkey_[16] = { 0xab, 0xcd, 0x01, 0x23, 0xef, 0x45, 0x67, 0x89,
			 0xab, 0xcd, 0x01, 0x23, 0xef, 0x45, 0x67, 0x89 };
	/* class 6 answered a data call: class 6 again after it */
	bool z6_data_ = false;
	/* +F34 (T.31 class 1.0): the primary channel's highest and lowest
	   rate (in 2400 bit/s, 0: no V.34), the control channel's (0 any,
	   1 1200, 2 2400 bit/s), and two more kept */
	u32 f34_[5] = { 14, 1, 0, 14, 1 };
	/* class 2 and 2.0 (at_fax2()): +FLI, +FPI, +FCC, +FIS, +FBO, +FCR,
	   +FPS, +FLP, +FSP, +FSA, +FPA, +FPW, +FAP;
	   the last call's +FCS (f2_cs_set_: there was one) and hangup
	   status (-1: none); the settings it takes and gives back only
	   (+FNR, +FIE and the like), by name */
	std::string f2_ident_, f2_pi_, f2_sa_, f2_pa_, f2_pw_;
	u32 f2_ap_[3] = {};
	std::string f2_ns_;             /* +FNS: the octets */
	u32 f2_cc_[8] = {}, f2_is_[8] = {}, f2_cs_[8] = {};
	u32 f2_bo_ = 0, f2_cr_ = 1, f2_ps_ = 1, f2_lp_ = 0, f2_sp_ = 0;
	/* text telephones: the pumps' settings (MDMPRM_TEXT), +MV18S's
	   five values, +MV18R, +MV18P */
	struct dp_text text_ = {};
	/* DP_RELAY's way to the Host (MDMPRM_RELAY) */
	struct dp_relay relay_ = {};
	/* a V.ARC call's compression (MDMPRM_VARCZ): +VARCZ, +DS, +DS44 */
	struct dp_varcz varcz_ = {};
	/* DP_V61's way to the voice path (MDMPRM_VOICE) */
	struct dp_voice asvd_voice_ = {};
	u32 mv18s_[5] = {};
	u32 mv18r_ = 0, mv18p_ = 2;
	bool f2_cs_set_ = false;
	s16 f2_hangup_ = -1;
	std::vector<std::pair<std::string, std::string>> f2_other_;
	/* the packet protocol (T.32 clause 9): the DCE's text not yet in
	   packets; the packets to send (first: a single control
	   character, sent as it is); the one sent (pp_state_ 1: its
	   length octet sent, 2: its body and <ETB>, 3: its body and
	   <SOH>) at pp_since_; the
	   octets that the Host did not take yet */
	std::string pp_text_;
	std::deque<std::pair<bool, std::string>> pp_q_;
	size_t pp_q_octets_ = 0;
	std::string pp_cur_;
	int pp_state_ = 0;
	u64 pp_since_ = 0;
	std::string pp_wire_;
	/* the call's fax over T.38 (its data octets in a packet, local
	   TCF) */
	bool t38_ = false;
	s32 t38_max_ = 0;
	bool t38_local_tcf_ = false;

	/* the configurator that has the DTE (AT!C), null none */
	Config *conf_ = nullptr;

	friend struct LinkOwner;
	friend class Config;
};

/* what a pump's DpDriver says of it (flags) */
enum {
	DPF_LEASED = 1,         /* on a leased line (S-register LEASED), it
				   runs at once, with no call progress */
	DPF_LOOP3 = 2,          /* a 4-wire leased line's pump, which AT&T1
				   and AT&T8 loop (loop 3) */
	DPF_V59_OBJECT = 4,     /* V.59's high-level object v59_high is
				   this pump's (V.32bis's for V.32 too) */
};

/* every pump the core can name, and what it knows of it: the data
   pumps register themselves (modem_dp_register()) */
struct DpDriver {
	enum DP_ID id;
	const char *name;
	const char *code;       /* AT+MS shows it */
	struct dp_operations *op;
	/* V.59's name in modulationHistory, NULL for none */
	const char *v59_name = nullptr;
	/* V.59's high-level object of a call with it, 0 for none (the
	   NSMDiag one) */
	u8 v59_high = 0;
	/* V.58's gstnModulationSchemeActive (Table 6) for a direction of
	   a call with it, and for a PCM direction; -1 for none */
	s16 v58 = -1, v58_pcm = -1;
	u8 flags = 0;           /* DPF_* */
};
/* the table, ended by an id of 0 */
DpDriver *dp_drivers();
/* pump id's entry in it, NULL for none */
const DpDriver *dp_driver(u32 id);
/* pump id is registered */
bool dp_registered(u32 id);

} // namespace dcore

#endif
