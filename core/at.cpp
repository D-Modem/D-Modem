/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    at.cpp - the modem core's AT command interpreter (dcore.h): the
 *             DTE's characters in command state made into command lines
 *             (echo, backspace, A/, the line's end), and each line run
 *             command by command, V.250's and D-Modem's own, and those
 *             of other modems' setup strings, taken with no effect
 *
 *    What a command does to the call (ATD, ATA, ATH, ATO, ATZ, +FCLASS,
 *    the voice engine) and the result codes are modem.cpp's; the
 *    interpreter decides whether a line ends with OK, ERROR or no result
 *    yet, and prints the information commands' text.  The AT manual
 *    (docs/at/at_commands.tex) describes every command.
 *
 */

#include <algorithm>
#include <cstdint>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>

#include <strings.h>
#include <dsplibs.h>

#include "dm_types.h"
#include "dcore.h"
#include "config.h"
#include "quirks.h"
#include "str.h"
#include "reinit.h"
#include "voice_codec.h"
#include <zcrypt.h>

namespace dcore {

namespace {

/* the longest command line: at_line_ holds it and its end */
const u16 LINE_CHARS = 63;
/* &V's lines at most */
const s16 PROFILE_COLUMNS = 72;

/* c is a decimal digit */
bool is_digit(char c)
{
	return isdigit(static_cast<unsigned char>(c)) != 0;
}

/* c in upper case */
s16 upper(char c)
{
	return toupper(static_cast<unsigned char>(c));
}

/* c a DTMF digit of V.253: 0-9, *, #, A-D (a-d) */
bool dtmf_digit(char c)
{
	return c && strchr("0123456789*#ABCDabcd", c) != nullptr;
}

/* the number at p as C's strtoul() with base 0 reads it (0x hex, 0
   octal, else decimal), *end after it (p if there are no digits: 0) */
u32 number(const char *p, const char **end)
{
	const char *q = p;
	bool neg = false;
	s16 base = 10;
	u32 v;

	while (isspace(static_cast<unsigned char>(*q)))
		q++;
	if (*q == '+' || *q == '-')
		neg = *q++ == '-';
	if (q[0] == '0' && (q[1] == 'x' || q[1] == 'X') &&
	    isxdigit(static_cast<unsigned char>(q[2]))) {
		base = 16;
		q += 2;
	} else if (q[0] == '0') {
		base = 8;
	}
	v = to_ulong(q, q + strlen(q), end, base);
	if (*end == q) {
		*end = p;
		return 0;
	}
	return neg ? 0 - v : v;
}

/* the decimal digits at p, *end after them (p and 0 if there are
   none) */
u32 decimal(const char *p, const char **end)
{
	if (!is_digit(*p)) {
		*end = p;
		return 0;
	}
	return to_ulong(p, p + strlen(p), end);
}

/* v is an item of list: single values and ranges a-b, separated by
   commas, up to the list's end or a ')' */
bool in_list(const char *list, u32 v)
{
	while (is_digit(*list)) {
		const char *e;
		u32 lo = decimal(list, &e), hi = lo;
		if (*e == '-')
			hi = decimal(e + 1, &e);
		if (v >= lo && v <= hi)
			return true;
		if (*e != ',')
			break;
		list = e + 1;
	}
	return false;
}

/* the list of range group pos (from 0) of ranges "(...),(...)", after
   its '('; NULL if there is no such group */
const char *range_group(const char *ranges, u16 pos)
{
	const char *p = ranges;
	for (u16 i = 0;; i++) {
		p = strchr(p, '(');
		if (!p)
			return nullptr;
		if (i == pos)
			return p + 1;
		p++;
	}
}

/*
 *    other modems' setup strings
 */

/* basic commands taken with no effect: the name, the values taken (with
   no number 0, but B needs one) */
const struct {
	const char *name, *values;
} taken_cmds[] = {
	{ "B", "0-3,15,16" }, { "C", "1" }, { "F", "1" }, { "W", "0-2" },
	{ "&B", "0-2" }, { "&G", "0-2" }, { "&I", "0-5" }, { "&J", "0-1" },
	{ "&K", "4-6" }, { "&M", "0,4,5" }, { "&N", "0-14,32" },
	{ "\\G", "0-1" }, { "\\J", "0-1" }, { "\\K", "0-5" },
	{ "\\Q", "0-3" }, { "\\R", "0-1" }, { "\\T", "0-255" },
	{ "-C", "0-1" },
};

/* MNP 10's commands (Microcom's): the name, the S-register, the values
   taken */
const struct {
	const char *name;
	s16 reg, lo, hi;
} mnp10_cmds[] = {
	{ "-K", SREG_MNP10_UPGRADE, 0, 2 }, { "-Q", SREG_MNP10_LOWEST, 0, 2 },
	{ ")M", SREG_MNP10_CELLULAR, 0, 3 }, { "@M", SREG_MNP10_LEVEL, 0, 36 },
	{ "*H", SREG_MNP10_START, 0, 2 }, { ":T19", SREG_MNP10_T19, 0, 1 },
};

/* the command at p is a taken one: *len its characters */
bool taken(const char *p, s16 *len)
{
	for (const auto &t : taken_cmds) {
		std::string_view name = t.name;
		size_t n = name.size();
		const char *e;
		u32 v;
		if (!starts_nocase(p, name))
			continue;
		if (!is_digit(p[n]) && name == "B")
			continue;
		v = decimal(p + n, &e);
		if (!in_list(t.values, v))
			continue;
		*len = static_cast<s16>(e - p);
		return true;
	}
	return false;
}

/* extended parameters kept with no effect but for +ES, +ESA, +ITF,
   +IFC (in V.80's Synchronous Access Mode) and +FAA (which modem.cpp
   reads): the name, the values at the start, the range groups
   (one a value) */
const struct Kept {
	const char *name;
	u16 n;
	u32 values[Modem::KEPT_VALUES];
	const char *ranges;
} kept_params[] = {
	{ "+IFC", 2, { 2, 2 }, "(0-3),(0-2)" },
	{ "+ICF", 2, { 3, 3 }, "(1-6),(0-3)" },
	{ "+IPR", 1, { 0 }, "(0,300,1200,2400,4800,9600,19200,38400,57600,"
	  "115200,230400,460800,921600)" },
	{ "+ILRR", 1, { 0 }, "(0,1)" },
	{ "+IDSR", 1, { 0 }, "(0,1)" },
	{ "+ILSD", 1, { 0 }, "(0,1)" },
	{ "+MR", 1, { 0 }, "(0,1)" },
	{ "+ER", 1, { 0 }, "(0,1)" },
	{ "+DR", 1, { 0 }, "(0,1)" },
	/* +ES=6 (8 answering): V.80 Synchronous Access Mode, modem.cpp */
	{ "+ES", 3, { 3, 0, 2 }, "(0-4,6),(0-4),(0-6,8)" },
	/* V.80's Synchronous Access Mode (Table 8/V.80): <trans_idle>,
	   <framed_idle>, <framed_un_ov>, <hd_auto>, <crc_type>, <nrzi_en>,
	   <syn1>, <syn2>; and its transmit buffer (8.4): <off>, <on>
	   (<off> above <on>), <report_period> */
	{ "+ESA", 8, { 0, 0, 0, 0, 0, 0, 255, 255 },
	  "(0-2),(0,1),(0,1),(0),(0-2),(0),(0-255),(0-255)" },
	{ "+ITF", 3, { 383, 128, 0 }, "(1-4095),(0-4094),(0-500)" },
	/* V.251's V.8 and V.8 bis controls: <v8o>, <v8a> (the modem's own
	   V.8 both ways), <v8cf> (none of the DTE's), <v8b> (0 none, 1
	   V.8 bis at the start of a data call: modem.cpp's v8bis_call()) */
	{ "+A8E", 4, { 1, 1, 0, 0 }, "(1,6),(1,5),(0),(0,1)" },
	/* D-Modem's own: V.70's DSVD offered and chosen in V.8 bis
	   (<v8b> 1), its data channel the DTE's; modem.cpp's
	   dsvd_offered() */
	{ "+DSVD", 1, { 0 }, "(0,1)" },
	/* D-Modem's own: V.61's ASVD offered and chosen in V.8 bis
	   (<v8b> 1), speech and data on one analogue carrier; modem.cpp's
	   asvd_offered() */
	{ "+ASVD", 1, { 0 }, "(0,1)" },
	/* V.42bis and V.44 (6.6.1, 6.6.2/V.250): the directions and largest
	   parameters offered, by default ours (V42BIS_MAX_*, V44_MAX_*);
	   modem.cpp's link_init() reads them */
	{ "+DS", 4, { 3, 0, 2048, 34 }, "(0-3),(0,1),(512-65535),(6-250)" },
	{ "+DS44", 9, { 3, 0, 0, 4096, 4096, 255, 255, 12288, 12288 },
	  "(0-3),(0,1),(0,1),(256-65535),(256-65535),(32-255),(32-255),"
	  "(512-65535),(512-65535)" },
	/* D-Modem's own: zstd offered in XID (<on>), with V.cvm's
	   dictionary (<dict>); modem.cpp reads it (Annex F/V.cvm) */
	{ "+DSZ", 2, { 1, 1 }, "(0,1),(0,1)" },
	/* D-Modem's own: the link layer on a clear channel (an ISDN
	   B-channel), as CAPI numbers its B2 protocols: 0 X.75 SLP, 5 PPP
	   in synchronous HDLC, 7 the modem's (\N, +ES), 9 V.120
	   (asynchronous); modem.cpp reads it */
	{ "+B2", 1, { 0 }, "(0,5,7,9)" },
	/* D-Modem's own: the USRobotics remote feature upgrade, the host's
	   side (link/usr_feature.h, docs/proprietary/x2-upgrade.md): once LAPM is up,
	   1 reads a Courier's serial number and feature records, 2 also
	   enables the features <enable> and disables <disable> (sums of
	   Terbo 4, V.FC 8, x2 16; not one in both); the result goes to the
	   DTE as +X2UP:.  modem.cpp's link_init() reads it */
	{ "+X2UP", 3, { 0, 16, 0 },
	  "(0-2),(0,4,8,12,16,20,24,28),(0,4,8,12,16,20,24,28)" },
	/* the bearer service (27.007 6.7): <speed> a V.110 rate on a clear
	   channel (0: none, the answerer takes the caller's), <name> 0
	   asynchronous (the DTE's characters), 1 synchronous (+B2's link);
	   <ce> has no use here.  modem.cpp reads it */
	{ "+CBST", 3, { 0, 0, 0 },
	  "(0,65,66,68,70,71,75,79,80,81,83),(0,1),(0,1)" },
	/* the incoming call's type with its rings (27.007 6.11): 1 has
	   +CRING: SYNC (an ISDN data call: a clear channel) or +CRING:
	   VOICE (an audio call) instead of RING; modem.cpp reads it */
	{ "+CRC", 1, { 0 }, "(0,1)" },
	{ "+PCW", 1, { 2 }, "(0-2)" },
	{ "+PIG", 1, { 1 }, "(0,1)" },
	/* +FAA=1, adaptive answer: modem.cpp reads it */
	{ "+FAA", 1, { 0 }, "(0,1)" },
	{ "+FPR", 1, { 0 }, "(0,1,2,4,8,10,18)" },
	/* T.31 8.5: +FAR (adaptive reception: fax_command() gives it to
	   the engine with each +FRM and +FRH), +FCL (the
	   carrier loss time, kept with no effect: the receivers' own),
	   +FDD (<DLE><SUB>: 0 only), +FIT (modem.cpp's fit_tick()) */
	{ "+FAR", 1, { 0 }, "(0,1)" },
	{ "+FCL", 1, { 0 }, "(0-255)" },
	{ "+FDD", 1, { 0 }, "(0)" },
	{ "+FIT", 2, { 0, 0 }, "(0-255),(0,1)" },
	{ "-SEC", 1, { 0 }, "(0,1),(0-30)" },
	/* ETC's transmit filter (3Com's AT+EF, core/etc.h): its set of
	   taps; modem.cpp reads it */
	{ "+EF", 1, { 5 }, "(0-10)" },
	/* V.cvm (Table 12-1/V.cvm): the modes, the signal interface's rate,
	   +CVMR */
	{ "+CVM", 3, { 63, 8000, 0 }, "(0-63),(8000,16000),(0,1)" },
	/* D-Modem's own: EBCDIC at the DTE (ebcdic.h, docs/ebcdic.md):
	   <mode> 0 ASCII only, 1 each command line's "AT" tells EBCDIC
	   from ASCII, 2 EBCDIC only; <data> 1 changes a call's data too
	   (0: as the DTE and the remote send it); <cp> IBM's code page.
	   modem.cpp's ebcdic() reads it */
	{ "+DEBC", 3, { 1, 0, ebcdic::DEFAULT_PAGE },
	  "(0-2),(0,1),(37,273,275,277,278,280,284,285,297,500,871,1047)" },
	/* D-Modem's own, as BinModem's: what a V.ARC call compresses its
	   stream with, 0 nothing, 1 V.42bis and V.44 as %C, +DS and +DS44
	   allow them, 2 V.ARC's LZ as well; interface.cpp reads it
	   (MDMPRM_VARCZ) */
	{ "+VARCZ", 1, { 2 }, "(0-2)" },
	/* D-Modem's own, as BinModem's: V.ARC offered in V.8 bis and V.8
	   when +MS names another modulation, <mode> 0 not, 1 multicarrier,
	   2 QAM, 3 PCM; <wires> 1 one pair of wires (the bit of the
	   V.8 block; the agreement does not use it);
	   interface.cpp reads it (MDMPRM_VARC_OFFER) */
	{ "+VARCBIS", 2, { 0, 0 }, "(0-3),(0,1)" },
	/* D-Modem's own, as BinModem's: what a V.ARC/QAM or V.ARC/PCM call
	   asks the far end to send with, <baud> (the nearest speed that
	   the mode has), <code> the percentage of each codeword that is
	   data, <bits> a symbol; 0 leaves each to the modem; interface.cpp
	   reads it (MDMPRM_VARC_ASK) */
	{ "+VARC", 3, { 0, 0, 0 }, "(0,250-128000),(0-99),(0-24)" },
	/* D-Modem's own: the quirks of the line's equipment that the pumps
	   work around, a set of MODEM_QUIRK_* bits (1 an AVM FRITZ!Box:
	   ANSam at 2090 Hz), or their names (at_kept()).  DMODEM_QUIRKS gives the value at the start
	   (kept_init()); interface.cpp reads it (MDMPRM_QUIRKS) */
	{ "+QRK", 1, { 0 }, "(0,1)" },
};
const s16 KEPT_COUNT = static_cast<s16>(std::size(kept_params));
static_assert(KEPT_COUNT <= Modem::KEPT_PARAMS,
	      "the kept parameters do not fit the modem's storage");

/* the kept parameter whose name (any case) is at p followed by '=' or
   '?'; -1 if none is */
s16 kept_command(const char *p)
{
	for (s16 i = 0; i < KEPT_COUNT; i++) {
		std::string_view name = kept_params[i].name;
		size_t n = name.size();
		if (starts_nocase(p, name) &&
		    (p[n] == '=' || p[n] == '?'))
			return i;
	}
	return -1;
}

/* the kept parameter called name; -1 if there is none */
s16 kept_index(const char *name)
{
	for (s16 i = 0; i < KEPT_COUNT; i++)
		if (std::string_view(kept_params[i].name) == name)
			return i;
	return -1;
}

/* \N0 to \N5 as +ES's orig_rqst, orig_fbk, ans_fbk */
const u32 ec_modes[6][3] = {
	{ 1, 0, 1 }, { 0, 0, 0 }, { 3, 2, 4 }, { 3, 0, 2 }, { 3, 3, 5 },
	{ 4, 4, 6 },
};

/*
 *    +MS
 */

/* +MS's carrier names (V.250 Table 13, USRobotics' Bell ones, K56flex) */
const struct {
	const char *name;
	u16 id;
} ms_names[] = {
	{ "V21", DP_V21 }, { "V22", DP_V22 }, { "V22B", DP_V22BIS },
	{ "V23C", DP_V23 }, { "V32", DP_V32 }, { "V32B", DP_V32BIS },
	{ "V32T", DP_V32TERBO }, { "V32TERBO", DP_V32TERBO },
	{ "ZYX", DP_ZYX },
	{ "V61", DP_V61 },
	{ "V34", DP_V34 }, { "V90", DP_V90 }, { "V91", DP_V91 },
	{ "V92", DP_V92 }, { "B103", DP_B103 }, { "BELL103", DP_B103 },
	{ "B212", DP_B212 }, { "BELL212A", DP_B212 }, { "K56", DP_K56 },
	{ "X2", DP_X2 },
	{ "VCVM", DP_VCVM }, { "V_CVM", DP_VCVM }, { "VARC", DP_VARC },
	{ "VARCQ", DP_VARCQ }, { "VARCP", DP_VARCP }, { "VWB", DP_VWB },
	/* BinModem's names of V.ARC on one pair of wires: the same modes,
	   with the bit of the V.8 block (3.3) */
	{ "VARC2W", DP_VARC }, { "VARCQ2W", DP_VARCQ },
	{ "VARCP2W", DP_VARCP },
	{ "PEP", DP_PEP },
	{ "V26", DP_V26 }, { "V26T", DP_V26TER }, { "V26TER", DP_V26TER },
	{ "V26B", DP_V26BIS }, { "V26BIS", DP_V26BIS },
	{ "HST", DP_HST }, { "VFC", DP_VFC },
	{ "B201", DP_B201 }, { "BELL201", DP_B201 },
	{ "B202", DP_B202 }, { "BELL202", DP_B202 }, { "B208", DP_B208 },
	{ "BELL208", DP_B208 },
	{ "V27TC", DP_V27TER },
	{ "V29", DP_V29 }, { "V33", DP_V33 }, { "CLEAR", DP_CLEAR },
	{ "V29FP", DP_V29FP }, { "V29FASTPOS", DP_V29FP },
	{ "V18", DP_V18 }, { "BAUDOT", DP_BAUDOT }, { "EDT", DP_EDT },
	{ "DTMF", DP_DTMFTXT }, { "V21TXT", DP_V21TXT },
	{ "V23TXT", DP_V23TXT }, { "B103TXT", DP_B103TXT },
	{ "CONTACTID", DP_CONTACTID }, { "SMS", DP_SMS },
};

/* +MS may choose pump id: it has a code and is registered (K56flex
   while V.90 is, which runs for it) */
bool ms_choosable(u32 id)
{
	const DpDriver *d = dp_driver(id);
	return d && d->code &&
		(d->op || (id == DP_K56 && dp_registered(DP_V90)));
}

/* +GMI, +GMM, +GMR (and +FMx) by their last letter: the author, the
   product, the version; NULL for another letter */
const char *identity(char c)
{
	switch (upper(c)) {
	case 'I':
		return Modem::author;
	case 'M':
		return Modem::product;
	case 'R':
		return Modem::version;
	default:
		return nullptr;
	}
}

/*
 *    voice
 */

/* a +V parameter command: the two letters after +V, its values (the
   fields of struct voice_info, none for +VNH, +VLS and +VEM), their
   ranges (a bound 0: none) */
const struct VoiceSetting {
	const char *name;
	s16 n;
	unsigned voice_info::*field[2];
	u16 lo[2], hi[2];
} voice_settings[] = {
	{ "NH", 1, { nullptr, nullptr }, { 0, 0 }, { 1, 0 } },
	{ "GT", 1, { &voice_info::tx_gain, nullptr }, { 0, 0 }, { 128, 0 } },
	{ "GR", 1, { &voice_info::rx_gain, nullptr }, { 0, 0 }, { 128, 0 } },
	{ "IT", 1, { &voice_info::inactivity_timer, nullptr }, { 0, 0 },
	  { 255, 0 } },
	{ "SD", 2, { &voice_info::silence_detect_sensitivity,
		     &voice_info::silence_detect_period }, { 0, 0 },
	  { 255, 255 } },
	{ "LS", 1, { nullptr, nullptr }, { 0, 0 }, { 15, 0 } },
	{ "EM", 1, { nullptr, nullptr }, { 0, 0 }, { 1, 0 } },
	{ "TD", 1, { &voice_info::tone_default, nullptr }, { 0, 0 },
	  { 6000, 0 } },
	{ "RA", 1, { &voice_info::ring_after, nullptr }, { 0, 0 },
	  { 255, 0 } },
	{ "RN", 1, { &voice_info::ring_never, nullptr }, { 0, 0 },
	  { 255, 0 } },
};

/* +VLS=?: the devices of +VLS (V.253 10.2.4.2): label, primitives, and
   the events reported in the transmit, receive and command states, a
   bit each (event n of V.253's Table 1 the nth from the left of 32).
   On hook (0): caller ID (0, the <DLE>X packet) and RING (3).  On the
   line (1), in every state: DTMF (4), the calling tones of a fax
   machine (6, <DLE>c) and of a data modem (7, <DLE>e), loop current
   interruption (13, <DLE>l), ringing tone (18, <DLE>r), busy (19,
   <DLE>b), and the answer tones of 2100 Hz (25, <DLE>a) and of 2225 Hz
   (26, <DLE>f).  A line that senses the local phone (Host's
   senses_local_phone()) adds its going off or on hook (8, <DLE>H and
   <DLE>h) to both in every state (LOCAL_PHONE_EVENT).  A Host with a
   handset (has_handset()) adds it alone (14, "H", on hook: its DTMF
   digits, 4) and on the call (15, "HT": the line's events). */
static const struct {
	const char *label;
	u32 events[3];
	bool handset;
} voice_devices[] = {
	{ "0,\"\"", { 0x00000000, 0x00000000, 0x90000000 }, false },
	{ "1,\"T\"", { 0x0B043060, 0x0B043060, 0x0B043060 }, false },
	{ "14,\"H\"", { 0x08000000, 0x08000000, 0x08000000 }, true },
	{ "15,\"HT\"", { 0x0B043060, 0x0B043060, 0x0B043060 }, true },
};
const u32 LOCAL_PHONE_EVENT = 0x00800000;

/* v within the bounds lo and hi (0: none) */
bool in_bounds(u32 v, u16 lo, u16 hi)
{
	return !(lo && v < lo) && !(hi && v > hi);
}

} // namespace

/*
 *    command lines
 */

/* the DTE's characters waiting in the buffer as command text, one at a
   time: echoed, edited, made into lines, and each line run when it
   ends; a line that hands the DTE's characters to something else stops
   it there: ATO (the rest is data), the voice engine (+VTS, +VTX, +VRX:
   the rest waits for the OK, or is its data) or the fax engine */
void Modem::at_process()
{
	/* the line ends: blanks out, a command line runs (its result), any
	   other is blanked out on the DTE's screen; true if the line ATO,
	   the voice engine or the fax engine now has the DTE's characters
	   (not ATD or ATA: what follows them, such as the LF of a CR LF,
	   stays command text, as before) */
	auto line_end = [this]() {
		bool echo = sregs_[SREG_ECHO] != 0 && !pp_on();
		char cmd[LINE_CHARS + 1];
		u16 typed = at_count_, k = 0;
		s16 ret;
		bool quoted = false;

		/* (blanks inside a quoted string are its own: +FLI="A B") */
		for (u16 i = 0; i < typed && at_line_[i]; i++) {
			if (at_line_[i] == '"')
				quoted = !quoted;
			if (quoted || (at_line_[i] != ' ' &&
				       at_line_[i] != '\t'))
				cmd[k++] = at_line_[i];
		}
		cmd[k] = '\0';
		at_count_ = 0;
		if (k < 2 || upper(cmd[0]) != 'A' || upper(cmd[1]) != 'T') {
			if (echo) {
				const char *cr = reinterpret_cast<const char *>(
					&sregs_[SREG_CR_CHAR]);
				put_text(cr, 1);
				for (u16 i = 0; i < typed; i++)
					put_text(" ", 1);
				put_text(cr, 1);
			}
			if (typed) {
				memset(at_cmd_, ' ', typed);
				at_cmd_[typed] = '\0';
			}
			return false;
		}
		/* (the echo ended with S3; the information text and the
		   result code send their own headers) */
		text_head_ = true;
		memcpy(at_cmd_, at_line_, typed);
		at_cmd_[typed] = '\0';
		logf("run cmd: %s\n", cmd);
		/* (the line's results in its own character set, though it
		   changes +DEBC) */
		line_ebc_ = ebcdic() ? 1 : 0;
		ret = at_command(cmd);
		if (!ret)
			report(Result::Ok);
		else if (ret < 0)
			report(Result::Error);
		line_ebc_ = -1;
		return ret > 0 && ((!command_ &&
				    (fax_ || voice_ || state_ == ONLINE)) ||
				   conf_);
	};
	char c;

	/* (#B3's meter: a key ends it, OK) */
	if (cadence_) {
		if (get_chars(&c, 1) != 1)
			return;
		cadence_ = false;
		cadence_on_ = false;
		logf("ring cadence: stopped\n");
		report(Result::Ok);
	}
	while (!conf_ && get_chars(&c, 1) == 1) {
		bool echo = sregs_[SREG_ECHO] != 0 && !pp_on();
		char bs = static_cast<char>(sregs_[SREG_BS_CHAR]);
		char raw = c;

		/* EBCDIC: the character as ISO 8859-1; with +DEBC=1 the
		   command line's first two characters tell the character set
		   (its first one again in the set they tell) */
		if (ebcdic())
			c = ebcdic_page().in(c);
		if (!at_count_) {
			at_raw0_ = raw;
		} else if (at_count_ == 1 && kept("+DEBC")[0] == 1) {
			int e = ebcdic::detect(at_raw0_, raw);
			if (e >= 0 && (e == 1) != ebc_) {
				ebc_ = e == 1;
				logf("DTE: %s\n", ebc_ ? "EBCDIC" : "ASCII");
				at_line_[0] = ebc_ ?
					ebcdic_page().in(at_raw0_) : at_raw0_;
				c = ebc_ ? ebcdic_page().in(raw) : raw;
			}
		}

		/* A/: the last line again, with no line end */
		if (c == '/' && at_count_ == 1 && upper(at_line_[0]) == 'A') {
			size_t n = strlen(at_cmd_);
			if (n > 1) {
				memcpy(at_line_ + 1, at_cmd_ + 1, n - 1);
				at_count_ = n;
				if (echo)
					put_text(at_cmd_ + 1,
						 static_cast<s32>(n) - 1);
			}
			if (echo)
				put_text(reinterpret_cast<const char *>(
						 &sregs_[SREG_CR_CHAR]), 1);
			if (line_end())
				return;
			continue;
		}
		if (echo)
			put_text(&c, 1);
		if (c == static_cast<char>(sregs_[SREG_CR_CHAR]) ||
		    c == static_cast<char>(sregs_[SREG_LF_CHAR])) {
			if (line_end())
				return;
			continue;
		}
		if (c == bs && at_count_) {
			at_count_--;
			if (echo) {
				put_text(" ", 1);
				put_text(&bs, 1);
			}
			continue;
		}
		if (at_count_ >= LINE_CHARS) {
			/* too long: ERROR now, the rest a new line */
			if (echo)
				crlf();
			at_count_ = 0;
			at_cmd_[0] = '\0';
			report(Result::Error);
			continue;
		}
		at_line_[at_count_++] = c;
	}
}

/* a command line (AT and the commands, without blanks), each command in
   turn until one fails: 0 for OK, < 0 for ERROR, > 0 when the result
   comes later (the line ends there) */
s16 Modem::at_command(char *cmd)
{
	char *p;

	if (upper(cmd[0]) != 'A' || upper(cmd[1]) != 'T')
		return -1;
	/* (a leased line may answer by itself again: S0, AT&L1) */
	leased_auto_ = true;
	for (p = cmd + 2; *p;) {
		s16 len = 1, ret = 0;

		if (kept_command(p) >= 0) {
			ret = at_kept(p, &len);
		} else if (zyxel_star(p)) {
			ret = at_star(p, &len);
		} else if (starts_nocase(p, "CK")) {
			ret = at_CK(p, &len);
		} else if (mnp10_command(p, &len, &ret)) {
		} else if (taken(p, &len)) {
			ret = 0;
		} else if (sreg_command(p, &len, &ret)) {
		} else {
			switch (upper(*p)) {
			case ';':
				break;
			case '!':
				ret = at_bang(p, &len);
				break;
			case 'A':
				ret = at_A(p, &len);
				break;
			case 'B':
				ret = at_B(p, &len);
				break;
			case 'D':
				ret = at_D(p, &len);
				break;
			case 'H':
				ret = at_H(p, &len);
				break;
			case 'I':
				ret = at_I(p, &len);
				break;
			case 'O':
				ret = at_O(p, &len);
				break;
			case 'P':
				sregs_[SREG_TONE_OR_PULSE] = 0;
				break;
			case 'S':
				ret = at_S(p, &len);
				break;
			case 'T':
				sregs_[SREG_TONE_OR_PULSE] = 1;
				break;
			case 'Z':
				ret = at_Z(p, &len);
				break;
			case '#':
				if (starts_nocase(p, "#UD")) {
					/* Unimodem's diagnostics */
					unimodem_diag();
					len = 3;
					break;
				}
				ret = starts_nocase(p, "#CID") ?
					at_CID(p, &len) : at_hash(p, &len);
				break;
			case '%':
				switch (upper(p[1])) {
				case 'B':
					list_attempts(national::CallAttempts::
						      Verdict::Blacklisted);
					len = 2;
					break;
				default:
					ret = -1;
					break;
				}
				break;
			case '&':
				switch (upper(p[1])) {
				case 'F':
					/* &F, &F0: the factory settings
					   (nvram.cpp); &F5, &F6: ETC's
					   settings (3Com's ETC_CELL,
					   ETC_LAND); the others change
					   nothing */
					len = 2 + is_digit(p[2]);
					if (!is_digit(p[2]) || p[2] == '0')
						factory();
					else if (p[2] == '5' || p[2] == '6')
						etc_profile(p[2] - '0');
					break;
				case 'D':
				case 'R':
				case 'S':
					len = 2 + is_digit(p[2]);
					break;
				case 'Q': {
					/* other modems' error control, as
					   \N0 or \N3 */
					s16 d = is_digit(p[2]) ? p[2] - '0' : 0;
					len = 2 + is_digit(p[2]);
					if (d == 0 || d == 6)
						set_ec_mode(0);
					else if (d == 5 || d == 8 || d == 9)
						set_ec_mode(3);
					else
						ret = -1;
					break;
				}
				case 'V':
					ret = at_ampV(p, &len);
					break;
				case 'W':
					ret = at_ampW(p, &len);
					break;
				case 'Y':
					ret = at_ampY(p, &len);
					break;
				case 'T':
					ret = at_ampT(p, &len);
					break;
				case 'Z':
					ret = at_ampZ(p, &len);
					break;
				default:
					ret = -1;
					break;
				}
				break;
			case '*':
				if (upper(p[1]) == 'B') {
					list_attempts(national::CallAttempts::
						      Verdict::Blacklisted);
					len = 2;
				} else if (upper(p[1]) == 'D') {
					list_attempts(national::CallAttempts::
						      Verdict::Delayed);
					len = 2;
				} else {
					ret = -1;
				}
				break;
			case '+':
				switch (upper(p[1])) {
				case 'F':
					if (starts_nocase(p, "+FCLASS"))
						ret = at_FCLASS(p, &len);
					else if (mode_ == MODEM_MODE_FAX &&
						 fax2_class())
						ret = at_fax2(p, &len);
					else if ((ret = at_fax(p, &len)) < 0 &&
						 has_fax2())
						ret = at_fax2(p, &len);
					break;
				case 'C':
					ret = starts_nocase(p, "+CEER") ?
						at_CEER(p, &len) : -1;
					break;
				case 'G':
					if (starts_nocase(p, "+GCI")) {
						ret = at_GCI(p, &len);
					} else {
						ret = at_identity(p, &len);
					}
					break;
				case 'M':
					ret = starts_nocase(p, "+MV18") ||
						starts_nocase(p, "+MBAUDOT") ?
						at_text(p, &len) :
						at_MS(p, &len);
					break;
				case 'P':
					ret = at_PMH(p, &len);
					break;
				case 'T':
					ret = starts_nocase(p, "+TMO") &&
						!starts_nocase(p, "+TMODE") ?
						at_TMO(p, &len) : at_T(p, &len);
					break;
				case 'V':
					ret = at_voice(p, &len);
					break;
				default:
					ret = -1;
					break;
				}
				break;
			default:
				ret = -1;
				break;
			}
		}
		if (ret)
			return ret;
		p += len;
	}
	return 0;
}

/* See dcore.h. */
bool Modem::sreg_command(const char *p, s16 *len, s16 *ret)
{
	/* the commands that set one S-register to their digit (none: 0):
	   the letters, the register, the lowest and highest digit, and
	   what follows a change (none: nullptr) */
	static const struct {
		const char *name;
		s16 sreg, lo, hi;
		void (Modem::*after)();
	} cmds[] = {
		{ "E", SREG_ECHO, 0, 1, nullptr },
		{ "L", SREG_SPEAKER_VOLUME, 0, 3, &Modem::update_speaker },
		{ "M", SREG_SPEAKER_CONTROL, 0, 3, &Modem::update_speaker },
		{ "N", SREG_AUTOMODE, 0, 1, nullptr },
		{ "Q", SREG_QUIET, 0, 1, nullptr },
		{ "V", SREG_VERBOSE, 0, 1, nullptr },
		{ "X", SREG_X_CODE, 0, 4, nullptr },
		{ "Y", SREG_DEFAULT_SETTING, 0, 3, nullptr },
		{ "%C", SREG_COMP, 0, 3, nullptr },
		{ "%E", SREG_LINE_QUALITY_CONTROL, 0, 2, nullptr },
		{ "&A", SREG_CONNNECT_MSG_FORMAT, 0, 7, nullptr },
		{ "&C", SREG_CD, 0, 1, nullptr },
		{ "&E", SREG_CONNNECT_MSG_SPEED_SRC, 0, 1, nullptr },
		{ "&H", SREG_FLOW_CONTROL, 0, 3, nullptr },
		/* USRobotics': as %C */
		{ "&K", SREG_COMP, 0, 3, &Modem::comp_from_ampK },
		/* a dialled line (0), a 2-wire leased one (1) or a 4-wire
		   one (2) */
		{ "&L", SREG_LEASED, 0, 2, nullptr },
		{ "&P", SREG_PULSE_RATIO, 0, 3, nullptr },
		{ "\\A", SREG_MNP_BLOCK, 0, 3, nullptr },
		{ "\\N", SREG_EC, 0, 5, &Modem::ec_mode_from_sreg },
		{ "\\V", SREG_CONNECT_PROTOCOL, 0, 2, nullptr },
	};
	for (const auto &c : cmds) {
		s16 skip = static_cast<s16>(strlen(c.name));
		if (upper(p[0]) != c.name[0] ||
		    (skip == 2 && upper(p[1]) != c.name[1]))
			continue;
		s16 k;
		*ret = at_set_sreg(c.sreg, p[skip], c.lo, c.hi, &k);
		*len = static_cast<s16>(skip + k);
		if (!*ret && c.after)
			(this->*c.after)();
		return true;
	}
	return false;
}

/* See dcore.h: &K's digit, in SREG_COMP, to the %C digit of the same
   compression */
void Modem::comp_from_ampK()
{
	static const unsigned char comp[] = { 0, 3, 3, 2 };
	sregs_[SREG_COMP] = comp[sregs_[SREG_COMP]];
}

/* See dcore.h: \N's digit (S-register SREG_EC) to the error control
   mode */
void Modem::ec_mode_from_sreg()
{
	set_ec_mode(sregs_[SREG_EC]);
}

/* a one-digit setting: S-register num to the digit c (none: 0) if it is
   within lo and hi, *len the digits read (0 or 1); 0, or -1 (the
   register unchanged) */
s16 Modem::at_set_sreg(s16 num, char c, s16 lo, s16 hi, s16 *len)
{
	s16 v = 0;
	*len = 0;
	if (is_digit(c)) {
		v = c - '0';
		*len = 1;
	}
	if (v < lo || v > hi)
		return -1;
	sregs_[num] = static_cast<unsigned char>(v);
	return 0;
}

/* MNP 10's commands (mnp10_cmds): -K, -Q, )M, @M, *H, :T19 with their
   number (none: 0); true if p is one (*ret 0, or -1 for a value out of
   its range) */
bool Modem::mnp10_command(const char *p, s16 *len, s16 *ret)
{
	for (const auto &c : mnp10_cmds) {
		std::string_view name = c.name;
		size_t n = name.size();
		const char *e;
		if (!starts_nocase(p, name))
			continue;
		u32 v = decimal(p + n, &e);
		*len = static_cast<s16>(e - p);
		if (v < static_cast<u32>(c.lo) || v > static_cast<u32>(c.hi)) {
			*ret = -1;
			return true;
		}
		sregs_[c.reg] = static_cast<unsigned char>(v);
		*ret = 0;
		return true;
	}
	return false;
}

/*
 *    ZyXEL's security (zyxel_sec.h) and stored numbers
 */

/* p is one of ZyXEL's star commands: the security commands *G, *V,
   *HS, *Hn= (*H0 to *H2 without '=' are MNP 10's), and the secondary
   channel *S0, *S1 */
bool Modem::zyxel_star(const char *p)
{
	if (p[0] != '*')
		return false;
	char c = upper(p[1]);
	return c == 'G' || c == 'V' || c == 'S' ||
		(c == 'H' && (upper(p[2]) == 'S' ||
			      (is_digit(p[2]) && p[3] == '=')));
}

namespace {

/* a command's text after its '=': in quotes (to the next quote) or the
   rest of the line; *len the command's characters, from p */
std::string text_arg(const char *p, const char *eq, s16 *len)
{
	const char *v = eq + 1, *e;
	std::string t;
	if (*v == '"') {
		e = strchr(v + 1, '"');
		if (!e)
			e = v + strlen(v);
		t.assign(v + 1, e);
		if (*e)
			e++;
	} else {
		e = v + strlen(v);
		t.assign(v, e);
	}
	*len = static_cast<s16>(e - p);
	return t;
}

} // namespace

/* the supervisory password before a comma in arg (taken out of arg),
   when one is set: true if it is right, or none is set */
bool Modem::sec_unlocked(std::string &arg) const
{
	if (zsec_.super.empty())
		return true;
	size_t c = arg.find(',');
	if (c == std::string::npos || arg.compare(0, c, zsec_.super))
		return false;
	arg.erase(0, c + 1);
	return true;
}

/* *G0 to *G5 (type 1, *G1 and *G2, ERROR: ZyXEL to ZyXEL only);
   *Hn=[<super>,]<password> the user password n (none: the slot
   empty); *HS=[<old>,]<password> the supervisory one; *V[=<super>]
   the table: *G, then each slot set, its password and its stored
   number; *S0, *S1 the secondary channel off or on (on: V.34's
   auxiliary channel asked for, MDMPRM_V34_AUX) */
s16 Modem::at_star(char *p, s16 *len)
{
	char c = upper(p[1]);
	if (c == 'S') {
		s16 v = is_digit(p[2]) ? p[2] - '0' : 0;
		*len = static_cast<s16>(2 + is_digit(p[2]));
		if (v > 1)
			return -1;
		sec_channel_ = v;
		return 0;
	}
	if (c == 'G') {
		s16 v = is_digit(p[2]) ? p[2] - '0' : 0;
		*len = static_cast<s16>(2 + is_digit(p[2]));
		if (v > 5 || v == 1 || v == 2)
			return -1;
		zsec_.type = v;
		return 0;
	}
	if (c == 'V') {
		std::string arg;
		*len = 2;
		if (p[2] == '=')
			arg = text_arg(p, p + 2, len) + ",";
		if (!sec_unlocked(arg))
			return -1;
		puts(("*G" + std::to_string(zsec_.type)).c_str());
		crlf();
		for (s16 i = 0; i < ZyxelSecurity::SLOTS; i++) {
			if (zsec_.user[i].empty() && stored_[i].empty())
				continue;
			puts((std::to_string(i) + ": " + zsec_.user[i] + " " +
			      stored_[i]).c_str());
			crlf();
		}
		return 0;
	}
	std::string arg = text_arg(p, p + 3, len);
	if (!sec_unlocked(arg) || arg.size() > ZyxelSecurity::PW_MAX ||
	    arg.find(',') != std::string::npos)
		return -1;
	if (upper(p[2]) == 'S') {
		if (p[3] != '=')
			return -1;
		zsec_.super = arg;
	} else {
		zsec_.user[p[2] - '0'] = arg;
	}
	return 0;
}

/* &Zn=<number> the stored number n (0 to 9; none: empty), &Zn? it */
s16 Modem::at_ampZ(char *p, s16 *len)
{
	if (!is_digit(p[2]))
		return -1;
	s16 i = static_cast<s16>(p[2] - '0');
	if (p[3] == '?') {
		*len = 4;
		puts(stored_[i].c_str());
		crlf();
		return 0;
	}
	if (p[3] != '=')
		return -1;
	std::string n = text_arg(p, p + 3, len);
	if (n.size() >= sizeof(dial_string_))
		return -1;
	stored_[i] = n;
	/* (a stored number is in the NVRAM at once, as on other modems;
	   a write that fails leaves it in this session alone) */
	if (nvram_ && !nv_busy_)
		nv_write();
	return 0;
}

/*
 *    basic commands
 */

/* ATA: answers (the held call too); its result later, or ERROR */
s16 Modem::at_A(char *p, s16 *len)
{
	*len = static_cast<s16>(strlen(p));
	/* class 2.0 after +FVO: phase B again, our DIS (T.32 8.3.2.4) */
	if (fax_ && fax2_ && fax2_command(FAX2_CMD_RESUME, 1) == 1)
		return 1;
	/* #CLS=8's: the line taken for voice (a ringing call answered),
	   VCON; the handset too if #VLS=1 has it */
	if (mode_ == MODEM_MODE_VOICE && hash_voice_) {
		bool handset = voice_ ?
			voice_device_ == VOICE_DEVICE_HANDSET :
			hash_vls_ == 1;
		s16 r = voice_set_device(handset ? VOICE_DEVICE_HANDSET_LINE :
					 VOICE_DEVICE_LINE);
		if (r == 1)
			vcon_next_ = true;
		return r;
	}
	return answer() ? -1 : 1;
}

/* ATB alone: V.22 at 1200 bit/s, no automode (+MS=22,0,1200,1200) */
s16 Modem::at_B(char *, s16 *len)
{
	*len = 1;
	sregs_[SREG_DP] = DP_V22;
	sregs_[SREG_AUTOMODE] = 0;
	min_rate_ = max_rate_ = 1200;
	return 0;
}

/* ATD<dial string>: the rest of the line; after its first ';' the rest
   of the line runs once the number is dialled; ATDL the last number
   again; ATDS=n or ATDSn (after T or P too) the stored number n
   (AT&Zn=, ERROR if none); S=<n> later in the string ERROR; its result
   later, or ERROR */
s16 Modem::at_D(char *p, s16 *len)
{
	char *s = p + 1, *semi = strchr(s, ';');
	char number[LINE_CHARS + 1];
	size_t n;
	/* a data or fax call to num (null: the last number), after the
	   country's rules (dial_rules()) */
	auto go = [this](const char *num) -> s16 {
		if (dial_rules(num))
			return 1;
		return dial(num) ? -1 : 1;
	};

	*len = static_cast<s16>(strlen(p));
	/* class 2.0 after +FVO: phase B again, the remote's DIS (T.32
	   8.3.1.2) */
	if (fax_ && fax2_ && fax2_command(FAX2_CMD_RESUME, 0) == 1)
		return 1;
	dial_rest_[0] = '\0';
	/* DS=n, DSn: the stored number n (AT&Zn=) */
	{
		char *q = s;
		if (upper(*q) == 'T' || upper(*q) == 'P')
			sregs_[SREG_TONE_OR_PULSE] = upper(*q++) == 'T';
		if (upper(*q) == 'S' && (is_digit(q[1]) ||
					 (q[1] == '=' && is_digit(q[2])))) {
			s16 i = static_cast<s16>(q[q[1] == '=' ? 2 : 1] - '0');
			if (stored_[i].empty())
				return -1;
			if (mode_ == MODEM_MODE_VOICE)
				return voice_dial(stored_[i].c_str());
			return go(stored_[i].c_str());
		}
	}
	for (char *q = s; *q && q != semi; q++)
		if (upper(q[0]) == 'S' && q[1] == '=' && is_digit(q[2]))
			return -1;
	if (upper(*s) == 'L') {
		if (dial_string_[0]) {
			puts("Dialing ");
			puts(dial_string_);
			puts("...");
			crlf();
		}
		if (mode_ == MODEM_MODE_VOICE)
			return voice_dial(nullptr);
		return go(nullptr);
	}
	if (upper(*s) == 'T')
		sregs_[SREG_TONE_OR_PULSE] = 1;
	else if (upper(*s) == 'P')
		sregs_[SREG_TONE_OR_PULSE] = 0;
	n = semi ? static_cast<size_t>(semi + 1 - s) : strlen(s);
	if (n > LINE_CHARS)
		n = LINE_CHARS;
	memcpy(number, s, n);
	number[n] = '\0';
	if (semi) {
		size_t rest = strlen(semi + 1);
		if (rest > sizeof(dial_rest_) - 3)
			rest = sizeof(dial_rest_) - 3;
		memcpy(dial_rest_, "AT", 2);
		memcpy(dial_rest_ + 2, semi + 1, rest);
		dial_rest_[rest + 2] = '\0';
	}
	if (mode_ == MODEM_MODE_VOICE)
		return voice_dial(number);
	return go(number);
}

/* ATD in voice mode (V.253 9.1.1): the line taken as the caller (an
   implied +VLS=1), the number dialled in DTMF where the modem dials it
   (Host::analog_line(), after 2 s for the dial tone), OK when the call
   is answered, BUSY, NO ANSWER (S7) or ERROR when it fails.  With the line already taken, the
   number's digits are dialled on it as DTMF (S11 ms each, S11 ms
   apart), as on a line off hook, and OK follows them (after #CLS=8 the
   answer's OK is VCON, as Rockwell's and US Robotics' modems have it).
   number NULL: the last one (ATDL).  1 (the result to come), 0 (OK now), or -1 */
s16 Modem::voice_dial(const char *number)
{
	if (voice_) {
		std::vector<VoiceTone> tones =
			dtmf_tones(number ? number : dial_string_);
		if (tones.empty())
			return 0;
		vts_ = std::move(tones);
		vts_next_ = 0;
		return voice_tone_next();
	}
	if (number)
		keep_dial_string(number);
	else if (!dial_string_[0])
		return -1;
	caller_ = true;
	logf("voice dial: %s\n", dial_string_);
	if (voice_start()) {
		caller_ = false;
		return -1;
	}
	voice_dialing_ = true;
	voice_dial_since_ = host_.now_ms();
	vcon_next_ = hash_voice_;
	if (host_.analog_line(*this)) {
		/* a telephone line's: 2 s for the dial tone, then the
		   number in DTMF (the engine's first OK, the line taken,
		   starts them; voice_process()) */
		vts_ = dtmf_tones(dial_string_);
		vts_.insert(vts_.begin(), { 0, 0, 0, 200, false });
		vts_next_ = 0;
		voice_dial_digits_ = true;
	}
	command_ = false;
	return 1;
}

/* the DTMF digits of number as +VTS elements: S11 ms each, S11 ms
   apart */
std::vector<Modem::VoiceTone> Modem::dtmf_tones(const char *number)
{
	std::vector<VoiceTone> tones;
	u16 d = static_cast<u16>(sreg(SREG_DTMF_DURATION) / 10);

	for (const char *p = number; *p; p++) {
		if (!dtmf_digit(*p))
			continue;
		if (!tones.empty())
			tones.push_back({ 0, 0, 0, d, false });
		tones.push_back(
			{ static_cast<char>(upper(*p)), 0, 0, d, false });
	}
	return tones;
}

/* ATH, ATH0 on hook (a call hangs up), ATH1 off hook; ERROR when the
   hook does not change, or for another digit */
s16 Modem::at_H(char *p, s16 *len)
{
	s16 state = MODEM_HOOK_ON;
	*len = 1;
	if (is_digit(p[1])) {
		if (p[1] == '1')
			state = MODEM_HOOK_OFF;
		else if (p[1] != '0' || is_digit(p[2]))
			return -1;
		*len = 2;
	}
	/* in voice mode, ATH is +VLS=0 and back to data mode (V.253
	   9.1.2) */
	if (mode_ == MODEM_MODE_VOICE && state == MODEM_HOOK_ON) {
		if (voice_)
			voice_stop();
		set_mode(MODEM_MODE_DATA);
		return 0;
	}
	return hook(state) ? -1 : 0;
}

/* ATI<n>: what the modem is, its S-registers, its country, the last
   call's statistics (ATI6 and ATI11), its PEP carriers (ATI12) */
s16 Modem::at_I(char *p, s16 *len)
{
	const char *e;
	u32 n = number(p + 1, &e);

	*len = static_cast<s16>(e - p);
	switch (n) {
	case 0:
		puts(product);
		crlf();
		break;
	case 1:
	case 2:
		puts(std::string(product) + ", " + version);
		crlf();
		puts(author);
		crlf();
		break;
	case 3: {
		const char *driver = host_.driver_name();
		puts(dev_name_ ? dev_name_ : "unknown");
		crlf();
		puts(driver ? driver : "unknown");
		crlf();
		break;
	}
	case 4:
		for (s16 i = 0; i < 24; i++) {
			puts("s" + dec(i, 2) + "=" + dec(sregs_[i], 3) + " ");
			if (i % 8 == 7)
				crlf();
		}
		break;
	case 5:
		/* the setting lines of the stored profile (AT&W) */
		puts("Stored Profile 0:");
		crlf();
		for (const auto &l : nv_settings_) {
			puts(l.c_str());
			crlf();
		}
		break;
	case 6:
	case 11:
		/* (ATI6: USRobotics' link diagnostics) */
		call_stats();
		break;
	case 12:
		pep_stats();
		break;
	case 7:
		puts("Country: ");
		puts(country_name().c_str());
		crlf();
		break;
	default:
		return -1;
	}
	return 0;
}

/* ATO: back online (or the held call's handshake); its result later, or
   ERROR */
s16 Modem::at_O(char *p, s16 *len)
{
	/* O, O0; O1 with a retrain (V.250), O3 with a rate renegotiation
	   (Rockwell's) */
	const char *e;
	u32 n = number(p + 1, &e);
	*len = static_cast<s16>(strlen(p));
	if (e != p + 1 && n != 0 && n != 1 && n != 3)
		return -1;
	if (online())
		return -1;
	if (e != p + 1 && n)
		link_req(n == 1 ? 1 : 2);
	return 1;
}

/* AT&T<n>: V.54's loop tests (Hayes' numbers): 0 (or none) the test
   ends (AT&T7's and AT&T8's bit errors, then OK); 1 loop 3, 8 with the
   self-test (offline, AT&L with +MS=V29, V33 or V27TC); 3 loop 2 here;
   4 the far end may ask for loop 2, 5 it may not; 6 loop 2 at the far
   end, 7 with the self-test (online command state, no error
   correction) */
s16 Modem::at_ampT(char *p, s16 *len)
{
	const char *e;
	u32 n = number(p + 2, &e);
	bool online = state_ == COMMAND_ONLINE;

	*len = static_cast<s16>(e - p);
	switch (e == p + 2 ? 0 : n) {
	case 0:
		return test_end(false);
	case 1:
	case 8:
		test_cmd_ = false;
		return loop3_start(n == 8);
	case 3:
		if (!online || !link_plain() || test_.active())
			return -1;
		logf("loop 2 here\n");
		test_.local2();
		return 0;
	case 4:
	case 5:
		test_.set_grant(n == 4);
		return 0;
	case 6:
	case 7:
		if (!online || !link_plain() || test_.active())
			return -1;
		logf("loop 2 at the far end%s\n",
		     n == 7 ? " with the self-test" : "");
		test_cmd_ = false;
		test_.remote(n == 7);
		return 1;
	default:
		return -1;
	}
}

/* ATS<n>? reads S-register n, as three decimal digits with leading
   zeros (V.250 5.3.2); ATS<n>=<v> sets it (S103 as \N); n and v in
   decimal, a leading 0 no octal (ATS08=1, ATS0=010).  ATS<n>=? and a
   value out of range are an ERROR, and the register does not change */
s16 Modem::at_S(char *p, s16 *len)
{
	const char *e;
	u32 n = decimal(p + 1, &e), v;

	if (n >= sizeof(sregs_))
		return -1;
	if (*e == '?') {
		if (n == SREG_VCVM_TONES || n == SREG_VCVM_RENEGS)
			vcvm_refresh();
		char d[4];
		snprintf(d, sizeof(d), "%03u",
			 static_cast<unsigned>(sregs_[n]));
		puts(d);
		crlf();
		*len = static_cast<s16>(e + 1 - p);
		return 0;
	}
	if (*e != '=' || e[1] == '?')
		return -1;
	v = decimal(e + 1, &e);
	/* S44 and S45 (V.cvm's) are read only.  A value that a register
	   cannot hold is an ERROR (V.250 5.6.2), and S3, S4 and S5 take
	   0 to 127 only (6.2.1 to 6.2.3) */
	if (n == SREG_VCVM_TONES || n == SREG_VCVM_RENEGS || v > 255)
		return -1;
	if ((n == SREG_CR_CHAR || n == SREG_LF_CHAR || n == SREG_BS_CHAR) &&
	    v > 127)
		return -1;
	set_sreg(static_cast<u32>(n), static_cast<s32>(v));
	if (n == SREG_EC && v <= 5)
		set_ec_mode(static_cast<s16>(v));
	*len = static_cast<s16>(e - p);
	return 0;
}

/* ATZ: the modem as at the start (but the country), then the stored
   profile (nvram.cpp), the rest of the line not read.  (In a stored
   profile that runs, the profile does not run again.) */
s16 Modem::at_Z(char *p, s16 *len)
{
	*len = static_cast<s16>(strlen(p));
	s16 r = reset();
	if (!r && nvram_ && !nv_busy_)
		nv_restore();
	return r;
}

/* AT&V, AT&V0: the active settings, in lines of PROFILE_COLUMNS at
   most; AT&V1: the last call's statistics, as Rockwell's modems give
   them */
s16 Modem::at_ampV(char *p, s16 *len)
{
	static const unsigned char regs[] = {
		0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 24,
		28, 29, 30, 31, 32, 39, 56, 60, 62, 70, 71, 92, 103, 104, 105,
		106, 161,
	};
	s16 col = 0;
	/* an item of the current group, on a new line if it does not fit
	   on this one */
	auto put = [this, &col](const std::string &s) {
		s16 n = static_cast<s16>(s.size());
		if (col && col + 1 + n > PROFILE_COLUMNS) {
			crlf();
			col = 0;
		}
		if (col) {
			puts(" ");
			col++;
		}
		puts(s);
		col += n;
	};
	/* the group ends with its line */
	auto end = [this, &col]() {
		if (col)
			crlf();
		col = 0;
	};

	if (p[2] == '1') {
		/* AT&V1: the last call's statistics (Rockwell's) */
		*len = 3;
		rockwell_stats();
		return 0;
	}
	if (is_digit(p[2]) && p[2] != '0')
		return -1;
	*len = 2 + is_digit(p[2]);
	puts("ACTIVE PROFILE:");
	crlf();
	put("E" + dec(sregs_[SREG_ECHO]));
	put("L" + dec(sregs_[SREG_SPEAKER_VOLUME]));
	put("M" + dec(sregs_[SREG_SPEAKER_CONTROL]));
	put("N" + dec(sregs_[SREG_AUTOMODE]));
	put("Q" + dec(sregs_[SREG_QUIET]));
	put(sregs_[SREG_TONE_OR_PULSE] ? "T" : "P");
	put("V" + dec(sregs_[SREG_VERBOSE]));
	put("X" + dec(sregs_[SREG_X_CODE]));
	put("Y" + dec(sregs_[SREG_DEFAULT_SETTING]));
	put("&A" + dec(sregs_[SREG_CONNNECT_MSG_FORMAT]));
	put("&C" + dec(sregs_[SREG_CD]));
	put("&E" + dec(sregs_[SREG_CONNNECT_MSG_SPEED_SRC]));
	put("&H" + dec(sregs_[SREG_FLOW_CONTROL]));
	put("&P" + dec(sregs_[SREG_PULSE_RATIO]));
	put("\\A" + dec(sregs_[SREG_MNP_BLOCK]));
	put("\\N" + dec(sregs_[SREG_EC]));
	put("\\V" + dec(sregs_[SREG_CONNECT_PROTOCOL]));
	put("%C" + dec(sregs_[SREG_COMP]));
	put("%E" + dec(sregs_[SREG_LINE_QUALITY_CONTROL]));
	for (const auto &c : mnp10_cmds)
		put(c.name + dec(sregs_[c.reg]));
	end();
	for (unsigned char r : regs) {
		put("S" + dec(r, 2) + ":" + dec(sregs_[r], 3));
	}
	end();
	put("+MS=" + dec(sregs_[SREG_DP]) + "," +
	    dec(sregs_[SREG_AUTOMODE]) + "," + dec(min_rate_) + "," +
	    dec(max_rate_));
	put("+FCLASS=" + fclass());
	put("+GCI=" + hex(homolog_->id));
	put("+PMH=" + dec(moh_off_));
	put("+PMHT=" + dec(moh_timer_));
	put("#CID=" + dec(cid_requested_));
	for (s16 i = 0; i < KEPT_COUNT; i++) {
		std::string item = std::string(kept_params[i].name) + "=";
		for (u16 j = 0; j < kept_n_[i]; j++)
			item += (j ? "," : "") + dec(kept_[i][j]);
		put(item);
	}
	end();
	puts("STORED PROFILES: none");
	crlf();
	return 0;
}

/*
 *    extended commands
 */

/* +MS?, +MS=?, +MS=[<mod>][,[<automode>][,[<min>][,[<max>][,[<min_rx>]
   [,[<max_rx>]]]]]]: the modulation (a pump's number or a carrier's
   name), automode and the rates; an item left out stays as it is.
   V.250 6.4's <min_rx> and <max_rx> (0 or left out: <min> and <max>
   hold for receiving too): <max_rx> limits the receive rate (not below
   <min>), <min_rx> is checked and not kept (<min> holds both ways). */
s16 Modem::at_MS(char *p, s16 *len)
{
	const char *q = p + 3, *e;
	u32 mod = sregs_[SREG_DP], automode = sregs_[SREG_AUTOMODE];
	/* a 2W name; a number or another name: not */
	bool two_wire = ms_two_wire_;
	u32 min = min_rate_, max = max_rate_, min_rx = 0, max_rx = 0, v;

	if (upper(p[2]) != 'S')
		return -1;
	if (*q == '?') {
		/* V.250 6.4: all six; <min_rx> is <min> (not kept) */
		puts(dec(sregs_[SREG_DP]) + "," + dec(sregs_[SREG_AUTOMODE]) +
		     "," + dec(min_rate_) + "," + dec(max_rate_) + "," +
		     dec(min_rate_) + "," +
		     dec(max_rx_rate_ ? max_rx_rate_ : max_rate_));
		crlf();
		*len = static_cast<s16>(q + 1 - p);
		return 0;
	}
	if (*q++ != '=')
		return -1;
	if (*q == '?') {
		std::string line = "(";
		for (const DpDriver *d = dp_drivers(); d->id; d++)
			if (d->code && ms_choosable(d->id))
				line += (line.size() > 1 ? "," : "") +
					dec(static_cast<s16>(d->id));
		const std::string rates = "(" + dec(MODEM_MIN_RATE) + "-" +
			dec(MODEM_MAX_RATE) + ")";
		puts(line + "),(0,1)," + rates + "," + rates + "," + rates +
		     "," + rates);
		crlf();
		*len = static_cast<s16>(q + 1 - p);
		return 0;
	}
	if (isalpha(static_cast<unsigned char>(*q))) {
		size_t n = 0;
		bool found = false;
		while (isalnum(static_cast<unsigned char>(q[n])) || q[n] == '_')
			n++;
		for (const auto &m : ms_names)
			if (same_nocase(std::string_view(q, n), m.name)) {
				mod = m.id;
				found = true;
				two_wire = n > 2 && DP_IS_VARC(m.id) &&
					upper(q[n - 1]) == 'W';
				break;
			}
		if (!found)
			return -1;
		q += n;
	} else {
		v = number(q, &e);
		if (e != q) {
			mod = v;
			two_wire = false;
		}
		q = e;
	}
	if (*q == ',') {
		v = number(++q, &e);
		if (e != q)
			automode = v;
		q = e;
		if (*q == ',') {
			v = number(++q, &e);
			if (e != q)
				min = v;
			q = e;
			if (*q == ',') {
				v = number(++q, &e);
				if (e != q)
					max = v;
				q = e;
				if (*q == ',') {
					v = number(++q, &e);
					if (e != q)
						min_rx = v;
					q = e;
					if (*q == ',') {
						v = number(++q, &e);
						if (e != q)
							max_rx = v;
						q = e;
					}
				}
			}
		}
	}
	if ((mod != sregs_[SREG_DP] && !ms_choosable(mod)) || automode > 1 ||
	    min > max || min < MODEM_MIN_RATE || max > MODEM_MAX_RATE)
		return -1;
	if ((min_rx && (min_rx < MODEM_MIN_RATE || min_rx > MODEM_MAX_RATE)) ||
	    (max_rx && (max_rx < MODEM_MIN_RATE || max_rx > MODEM_MAX_RATE)) ||
	    (min_rx && max_rx && min_rx > max_rx) || (max_rx && max_rx < min))
		return -1;
	sregs_[SREG_DP] = static_cast<unsigned char>(mod);
	sregs_[SREG_AUTOMODE] = static_cast<unsigned char>(automode);
	ms_two_wire_ = two_wire;
	min_rate_ = min;
	max_rate_ = max;
	max_rx_rate_ = max_rx;
	*len = static_cast<s16>(q - p);
	return 0;
}

/* +MV18S's <mode>s and the pumps they choose: 1 automoding, 2 5-bit,
   3 DTMF, 4 EDT, 5 V.21, 6 V.23, 7 Bell 103 (the text telephones of
   Annexes A to F/V.18) */
static const u32 mv18_pumps[8] = {
	0, DP_V18, DP_BAUDOT, DP_DTMFTXT, DP_EDT, DP_V21TXT, DP_V23TXT,
	DP_B103TXT,
};

/* V.18's commands (V.250 6.8) and D-Modem's 5-bit settings:
   +MV18S=<mode>,<dflt_ans_mode>,<fbk_time_enable>,<ans_msg_enable>,
   <probing_en> (the mode chooses the pump, as +MS would; 0 back to
   V.92 if +MS had a text one), +MV18R=<0|1> (the mode found reported
   before CONNECT), +MV18AM="<message>" (the answer message, sent in
   probes and, with <ans_msg_enable>, on answering), +MV18P=<2-7> (kept),
   +MBAUDOT=<rate>,<mark>,<space>,<code> (45 for 45.45, 50, 75 or 100
   bit/s; the tones in Hz; 0 the US TTY's figures, 1 ITA2's) */
s16 Modem::at_text(char *p, s16 *len)
{
	const char *q = p + 1, *e;
	std::string name;
	const char *end;

	while (isalnum(static_cast<unsigned char>(*q)))
		name += static_cast<char>(upper(*q++));
	bool quoted = false;
	for (end = q; *end && (quoted || *end != ';'); end++)
		if (*end == '"')
			quoted = !quoted;
	*len = static_cast<s16>(end - p);
	bool query = q[0] == '?' && q + 1 == end;
	bool range = q[0] == '=' && q[1] == '?' && q + 2 == end;
	bool set = q[0] == '=' && !range;
	const char *v = q + 1;
	auto show = [this, &name](const std::string &x) {
		puts("+" + name + ": " + x);
		crlf();
		return 0;
	};
	/* up to n numbers at v, to the end, each in its range; one left
	   out stays as it is */
	auto numbers = [&](u32 *out, const u32 *lo, const u32 *hi, s16 n) {
		u32 w[5];
		std::copy(out, out + n, w);
		for (s16 i = 0; i < n && v < end; i++) {
			if (is_digit(*v)) {
				u32 x = decimal(v, &e);
				if (x < lo[i] || x > hi[i])
					return false;
				w[i] = x;
				v = e;
			}
			if (v < end && *v++ != ',')
				return false;
		}
		if (v != end)
			return false;
		std::copy(w, w + n, out);
		return true;
	};

	if (name == "MV18S") {
		static const u32 lo[5] = { 0, 0, 0, 0, 0 };
		static const u32 hi[5] = { 7, 7, 1, 1, 2 };
		if (query) {
			std::string x;
			for (int i = 0; i < 5; i++)
				x += (i ? "," : "") + dec(mv18s_[i]);
			return show(x);
		}
		if (range)
			return show("(0-7),(0-7),(0,1),(0,1),(0-2)");
		if (!set)
			return -1;
		u32 w[5];
		std::copy(std::begin(mv18s_), std::end(mv18s_), w);
		if (!numbers(w, lo, hi, 5) ||
		    (w[0] && !ms_choosable(mv18_pumps[w[0]])))
			return -1;
		std::copy(w, w + 5, mv18s_);
		if (w[0])
			sregs_[SREG_DP] =
				static_cast<unsigned char>(mv18_pumps[w[0]]);
		else if (text_pump())
			sregs_[SREG_DP] = DP_V92;
		text_.answer_msg = static_cast<int>(w[3]);
		text_.probe = w[4] != 0;
		return 0;
	}
	if (name == "MV18R" || name == "MV18P") {
		bool r = name == "MV18R";
		u32 &x = r ? mv18r_ : mv18p_;
		const u32 lo = r ? 0 : 2, hi = r ? 1 : 7;
		if (query)
			return show(dec(x));
		if (range)
			return show(r ? "(0,1)" : "(2-7)");
		if (!set)
			return -1;
		u32 w = x;
		if (!numbers(&w, &lo, &hi, 1))
			return -1;
		x = w;
		return 0;
	}
	if (name == "MV18AM") {
		const size_t most = sizeof(text_.msg) - 1;
		if (query)
			return show("\"" + std::string(text_.msg) + "\"");
		if (range)
			return show("(" + dec(static_cast<u32>(most)) +
				    ")(32-126)");
		if (!set)
			return -1;
		std::string m(v, end);
		if (!m.empty() && m[0] == '"') {
			size_t k = m.find('"', 1);
			m = m.substr(1, k == std::string::npos ? k : k - 1);
		}
		if (m.size() > most)
			return -1;
		for (char ch : m)
			if (ch < 32 || ch > 126)
				return -1;
		memcpy(text_.msg, m.c_str(), m.size() + 1);
		return 0;
	}
	if (name == "MBAUDOT") {
		static const u32 lo[4] = { 45, 300, 300, 0 };
		static const u32 hi[4] = { 100, 3400, 3400, 1 };
		u32 w[4] = {
			static_cast<u32>(text_.baud100 / 100),
			static_cast<u32>(text_.mark),
			static_cast<u32>(text_.space),
			static_cast<u32>(text_.ita2),
		};
		if (query)
			return show(dec(w[0]) + "," + dec(w[1]) + "," +
				    dec(w[2]) + "," + dec(w[3]));
		if (range)
			return show("(45,50,75,100),(300-3400),(300-3400),"
				    "(0,1)");
		if (!set || !numbers(w, lo, hi, 4) || w[1] == w[2] ||
		    (w[0] != 45 && w[0] != 50 && w[0] != 75 && w[0] != 100))
			return -1;
		text_.baud100 = w[0] == 45 ? 4545 : static_cast<int>(w[0]) * 100;
		text_.mark = static_cast<int>(w[1]);
		text_.space = static_cast<int>(w[2]);
		text_.ita2 = static_cast<int>(w[3]);
		return 0;
	}
	return -1;
}

/* +GMI, +GMM, +GMR, +GSN, +GOI and +GCAP (V.250 6.1): the action
   gives the information text, and so does "?" after it (as other
   modems do); "=?" (the test) gives no text, only OK.  +GSN: the
   host's serial number, else Options' serial, else the device name; +GOI: the host's object
   identifier, else no text.  -1 for another +G command */
s16 Modem::at_identity(char *p, s16 *len)
{
	std::string text;
	s16 n = 4;

	if (starts_nocase(p, "+GCAP")) {
		/* each command group that we have (V.250 Table 2) */
		text = "+GCAP: +FCLASS,+MS,+MV18S,+ES,+DS";
		n = 5;
	} else if (starts_nocase(p, "+GSN")) {
		const char *sn = host_.serial_number();
		text = sn ? sn : serial_ ? serial_ : dev_name_ ? dev_name_ :
			name_;
	} else if (starts_nocase(p, "+GOI")) {
		const char *oid = host_.object_id();
		text = oid ? oid : "";
	} else if (upper(p[2]) == 'M' && identity(p[3])) {
		text = identity(p[3]);
	} else {
		return -1;
	}
	if (p[n] == '=' && p[n + 1] == '?') {
		*len = static_cast<s16>(n + 2);
		return 0;
	}
	if (p[n] == '?')
		n++;
	*len = n;
	if (!text.empty()) {
		puts(text);
		crlf();
	}
	return 0;
}

/* +CEER (3GPP TS 27.007 8.10): the reason of the last call's end, as
   "+CEER: <Q.850 cause> <text>"; "=?" gives only OK */
s16 Modem::at_CEER(char *p, s16 *len)
{
	*len = 5;
	if (p[5] == '=' && p[6] == '?') {
		*len = 7;
		return 0;
	}
	puts("+CEER: " + dec(last_cause_) + " " + q850::text(last_cause_));
	crlf();
	return 0;
}

/* +GCI?, +GCI=?, +GCI=<hex>: the country by its T.35 code */
s16 Modem::at_GCI(char *p, s16 *len)
{
	const char *q = p + 4;

	if (*q == '?') {
		puts("+GCI:" + hex(homolog_->id));
		crlf();
		*len = 5;
		return 0;
	}
	if (*q++ != '=')
		return -1;
	if (*q == '?') {
		puts("+GCI:(");
		for (const struct homolog_set *h = homolog_set; h->name; h++) {
			puts(hex(h->id) + ",");
		}
		puts(")");
		crlf();
		*len = 6;
		return 0;
	}
	{
		const char *e;
		u32 code = to_ulong(q, q + strlen(q), &e, 16);
		if (e == q || code > 0xffff ||
		    homolog_init(static_cast<s32>(code), nullptr))
			return -1;
		*len = static_cast<s16>(e - p);
	}
	return 0;
}

/* +FCLASS? as it says the mode: 0, 1, 1.0, 2, 2.0 or 8 */
std::string Modem::fclass() const
{
	if (mode_ == MODEM_MODE_FAX && fax_class_ == 10)
		return "1.0";
	if (mode_ == MODEM_MODE_FAX && fax_class_ == 6)
		return "6";
	if (mode_ == MODEM_MODE_FAX && fax2_class())
		return fax_class_ == 2 ? "2" : "2.0";
	return dec(static_cast<s16>(mode_));
}

/* +FCLASS=?, +FCLASS?, +FCLASS=<d>: data (0), class 1 fax (1), class
   1.0 (1.0: T.31's with V.34 half-duplex, +F34), class 2 and 2.0 fax (2,
   2.0: T.32, with the T.30 library), ZyXEL's own fax mode (6, with the
   T.30 library), voice (8) */
s16 Modem::at_FCLASS(char *p, s16 *len)
{
	const char *q = p + 7;

	if (q[0] == '=' && q[1] == '?') {
		puts(has_fax2() ? "0,1,1.0,2,2.0,6,8" : "0,1,1.0,8");
		crlf();
		*len = 9;
		return 0;
	}
	if (q[0] == '?') {
		puts(fclass());
		crlf();
		*len = 8;
		return 0;
	}
	/* (a new class ends the packet protocol, T.32 8.5.1.1) */
	if (q[0] == '=')
		pp_off();
	if (q[0] == '=' && q[1] == '2' && has_fax2()) {
		bool c20 = q[2] == '.' && q[3] == '0';
		*len = c20 ? 11 : 9;
		if (set_mode(MODEM_MODE_FAX))
			return -1;
		fax_class_ = c20 ? 20 : 2;
		return 0;
	}
	if (q[0] == '=' && q[1] == '6' && !is_digit(q[2]) && has_fax2()) {
		*len = 9;
		if (set_mode(MODEM_MODE_FAX))
			return -1;
		fax_class_ = 6;
		hash_voice_ = false;
		return 0;
	}
	if (q[0] == '=' && q[1] == '1' && q[2] == '.' && q[3] == '0') {
		*len = 11;
		if (set_mode(MODEM_MODE_FAX))
			return -1;
		fax_class_ = 10;
		return 0;
	}
	if (q[0] == '=' && (q[1] == '0' || q[1] == '1' || q[1] == '8')) {
		*len = 9;
		if (q[1] == '1')
			fax_class_ = 1;
		hash_voice_ = false;
		return set_mode(static_cast<enum MODEM_MODE>(q[1] - '0'));
	}
	return -1;
}

/* #CLS (Rockwell's and US Robotics' +FCLASS): =? the modes, ? the mode
   (as +FCLASS? gives it), =0, =1, =2 (where class 2 is) or =8; voice
   mode entered with #CLS=8 speaks their dialect (at_hash()) */
s16 Modem::at_CLS(char *p, s16 *len)
{
	const char *q = p + 4;

	if (q[0] == '=' && q[1] == '?') {
		puts(has_fax2() ? "0,1,2,8" : "0,1,8");
		crlf();
		*len = 6;
		return 0;
	}
	if (q[0] == '?') {
		puts(fclass());
		crlf();
		*len = 5;
		return 0;
	}
	if (q[0] != '=' || is_digit(q[2]) ||
	    !(q[1] == '0' || q[1] == '1' || q[1] == '8' ||
	      (q[1] == '2' && has_fax2())))
		return -1;
	*len = 6;
	pp_off();
	if (q[1] == '2') {
		if (set_mode(MODEM_MODE_FAX))
			return -1;
		fax_class_ = 2;
		return 0;
	}
	if (q[1] == '1')
		fax_class_ = 1;
	s16 ret = set_mode(static_cast<enum MODEM_MODE>(q[1] - '0'));
	if (!ret && q[1] == '8')
		hash_voice_ = true;
	return ret;
}

namespace {

/* class 2's names of the commands that 2.0 (T.32) renamed, and 2.0's */
const struct {
	const char *c2, *c20;
} fax2_names[] = {
	{ "FLID", "FLI" }, { "FDCC", "FCC" }, { "FDIS", "FIS" },
	{ "FDCS", "FCS" }, { "FBOR", "FBO" }, { "FK", "FKS" },
	{ "FPTS", "FPS" }, { "FHNG", "FHS" }, { "FMFR", "FMI" },
	{ "FMDL", "FMM" }, { "FREV", "FMR" }, { "FCIG", "FPI" },
	{ "FSPL", "FLP" },
};

/* the ranges of +FCC and +FIS (and +FCS): vr, br, wd, ln, df, ec, bf,
   st (MH only: the DTE's pages are MH whatever the line's; A4, B4 and
   A3) */
const char *const FAX2_RANGES =
	"(0,1),(0-13),(0-2),(0-2),(0),(0-2),(0),(0-7)";
const u32 FAX2_MAX[8] = { 1, 13, 2, 2, 0, 2, 0, 7 };

/* u's 8 values as a list */
std::string fax2_list(const u32 *u)
{
	std::string s;
	for (int i = 0; i < 8; i++)
		s += (i ? "," : "") + dec(u[i]);
	return s;
}

} // namespace

/* the T.32 parameters that the engine does not use, with their values
   at the start and their highest values (Appendix I, Table I.1): the
   lowest is 0.  (+FAP is at_fax2()'s own.)  +FFC: vrc 0 to 3 (the
   conversion is the same for 1-D and 2-D), dfc 0 to 2, lnc 0 to 3 (the
   same: partial pages), wdc 0 to 2 */
struct Fax2Param {
	const char *name;
	u16 n;
	u32 start[4], hi[4];
};
static const Fax2Param fax2_params[] = {
	{ "FNR", 4, { 0, 0, 0, 0 }, { 1, 1, 1, 1 } },
	{ "FIE", 1, { 0 }, { 1 } },
	{ "FCQ", 2, { 1, 0 }, { 2, 2 } },
	{ "FRQ", 2, { 0, 0 }, { 0x64, 0xff } },
	{ "FCT", 1, { 0x1e }, { 0xff } },
	{ "FRY", 1, { 0 }, { 0xff } },
	{ "FMS", 1, { 0 }, { 5 } },
	{ "FND", 1, { 0 }, { 1 } },
	{ "FBU", 1, { 0 }, { 1 } },
	{ "FPP", 1, { 0 }, { 1 } },
	{ "FEA", 1, { 0 }, { 1 } },
	{ "FFC", 4, { 0, 0, 0, 0 }, { 3, 2, 3, 2 } },
};

/* the T.32 parameter called name (fax2_params); NULL if none */
static const Fax2Param *fax2_param(const std::string &name)
{
	for (const auto &t : fax2_params)
		if (name == t.name)
			return &t;
	return nullptr;
}

/* class 2 and 2.0 (T.32): either's names (+FLID or +FLI and the
   like).  +FLI (the identity), +FPI (the polling one, CIG), +FSA, +FPA
   and +FPW (the subaddress, the selective polling address and the
   password to send), +FAP (the ones we take), +FNS (our non-standard
   frame), +FLP (a
   document to be polled), +FSP (we poll: +FDR after the DIS), +FCC and
   +FIS (the DCE's capabilities and
   the session's: +FCC sets both), +FCS? (the last session), +FCR, +FBO
   (bit 0: the page data's first bit the top of an octet), +FPS, +FHS?
   (the last hangup status), +FMI, +FMM, +FMR; the commands to the
   engine +FDT, +FDR, +FET=<0-2>, +FKS.  In class 2 or 2.0 any other +F
   setting is taken and given back (+FNR, +FIE, +FCT and the like, which
   fax programs set: the engine has no use for them); otherwise only
   these */
s16 Modem::at_fax2(char *p, s16 *len)
{
	const char *q = p + 1, *e;
	bool c2 = mode_ == MODEM_MODE_FAX && fax2_class();
	std::string name;
	const char *end;

	while (isalnum(static_cast<unsigned char>(*q)))
		name += static_cast<char>(upper(*q++));
	for (const auto &n : fax2_names)
		if (name == n.c2)
			name = n.c20;
	/* (to the ; after it, a quoted string's own ; in it) */
	bool quoted = false;
	for (end = q; *end && (quoted || *end != ';'); end++)
		if (*end == '"')
			quoted = !quoted;
	*len = static_cast<s16>(end - p);
	bool query = q[0] == '?' && q + 1 == end;
	bool range = q[0] == '=' && q[1] == '?' && q + 2 == end;
	bool set = q[0] == '=' && !range;
	bool action = q == end;
	const char *v = q + 1;
	auto show = [this](const std::string &x) {
		puts(x);
		crlf();
		return 0;
	};
	/* a number in [lo, hi] at v, to the end */
	auto one = [&](u32 lo, u32 hi, u32 *out) {
		u32 x = decimal(v, &e);
		if (e == v || e != end || x < lo || x > hi)
			return false;
		if (out)
			*out = x;
		return true;
	};

	if (name == "FLI" || name == "FPI") {
		std::string &idv = name == "FLI" ? f2_ident_ : f2_pi_;
		if (query)
			return show("\"" + idv + "\"");
		if (range)
			return show("(20)(32-127)");
		if (!set)
			return -1;
		std::string id(v, end);
		if (!id.empty() && id[0] == '"') {
			size_t k = id.find('"', 1);
			id = id.substr(1, k == std::string::npos ? k : k - 1);
		}
		if (id.size() > 20)
			return -1;
		for (char ch : id)
			if (ch < 32 || ch > 126)
				return -1;
		idv = id;
		return 0;
	}
	if (name == "FSA" || name == "FPA" || name == "FPW") {
		/* T.32 8.5.1.13: 20 characters at most, printable T.50 */
		std::string &sv = name == "FSA" ? f2_sa_ :
			name == "FPA" ? f2_pa_ : f2_pw_;
		if (query)
			return show("\"" + sv + "\"");
		if (range)
			return show("(20)(32-127)");
		if (!set)
			return -1;
		std::string id(v, end);
		if (!id.empty() && id[0] == '"') {
			size_t k = id.find('"', 1);
			id = id.substr(1, k == std::string::npos ? k : k - 1);
		}
		if (id.size() > 20)
			return -1;
		for (char ch : id)
			if (ch < 32 || ch > 126)
				return -1;
		sv = id;
		return 0;
	}
	if (name == "FNS") {
		/* T.32 8.5.1.6: hex octets, the spaces left out; each one
		   appends, "" empties it; 90 octets at most */
		static const char hex[] = "0123456789ABCDEF";
		if (query) {
			std::string t;
			for (unsigned char ch : f2_ns_) {
				if (!t.empty())
					t += ' ';
				t += hex[ch >> 4];
				t += hex[ch & 15];
			}
			return show("\"" + t + "\"");
		}
		if (range)
			return show("(90)");
		if (!set)
			return -1;
		std::string x(v, end), add;
		if (!x.empty() && x[0] == '"') {
			size_t k = x.find('"', 1);
			x = x.substr(1, k == std::string::npos ? k : k - 1);
		}
		int hi = -1;
		for (char ch : x) {
			if (ch == ' ')
				continue;
			int d = is_digit(ch) ? ch - '0' :
				upper(ch) >= 'A' && upper(ch) <= 'F' ?
				upper(ch) - 'A' + 10 : -1;
			if (d < 0)
				return -1;
			if (hi < 0) {
				hi = d;
			} else {
				add += static_cast<char>(hi << 4 | d);
				hi = -1;
			}
		}
		if (hi >= 0)
			return -1;
		if (add.empty())
			f2_ns_.clear();
		else if (f2_ns_.size() + add.size() > 90)
			return -1;
		else
			f2_ns_ += add;
		return 0;
	}
	if (name == "FAP") {
		/* T.32 8.5.1.12: <sub>,<sep>,<pwd>, each 0 or 1 */
		u32 w[3];
		if (query)
			return show(dec(f2_ap_[0]) + "," + dec(f2_ap_[1]) + "," +
				    dec(f2_ap_[2]));
		if (range)
			return show("(0-1),(0-1),(0-1)");
		if (!set)
			return -1;
		std::copy(std::begin(f2_ap_), std::end(f2_ap_), w);
		for (int i = 0; i < 3 && v < end; i++) {
			if (is_digit(*v)) {
				w[i] = decimal(v, &e);
				if (w[i] > 1)
					return -1;
				v = e;
			}
			if (v < end && *v++ != ',')
				return -1;
		}
		if (v != end)
			return -1;
		std::copy(w, w + 3, f2_ap_);
		return 0;
	}
	if (name == "FCC" || name == "FIS") {
		u32 *u = name == "FCC" ? f2_cc_ : f2_is_, w[8];
		if (query)
			return show(fax2_list(u));
		if (range)
			return show(FAX2_RANGES);
		if (!set)
			return -1;
		std::copy(u, u + 8, w);
		for (int i = 0; i < 8 && v < end; i++) {
			if (is_digit(*v)) {
				w[i] = decimal(v, &e);
				if (w[i] > FAX2_MAX[i])
					return -1;
				v = e;
			}
			if (v < end && *v++ != ',')
				return -1;
		}
		if (v != end)
			return -1;
		std::copy(w, w + 8, u);
		if (u == f2_cc_)
			std::copy(w, w + 8, f2_is_);
		return 0;
	}
	if (name == "FCS") {
		if (query)
			return show(fax2_list(f2_cs_));
		return range ? show(FAX2_RANGES) : -1;
	}
	if (name == "FCR" || name == "FBO" || name == "FPS" || name == "FLP" ||
	    name == "FSP") {
		u32 *u = name == "FCR" ? &f2_cr_ : name == "FBO" ? &f2_bo_ :
			name == "FLP" ? &f2_lp_ : name == "FSP" ? &f2_sp_ :
			&f2_ps_;
		u32 lo = name == "FPS" ? 1 : 0,
		    hi = name == "FBO" ? 3 : name == "FPS" ? 5 : 1;
		if (query)
			return show(dec(*u));
		if (range)
			return show("(" + dec(lo) + "-" + dec(hi) + ")");
		return set && one(lo, hi, u) ? 0 : -1;
	}
	if (name == "FHS") {
		s16 h = f2_hangup_ < 0 ? 0 : f2_hangup_;
		if (!query)
			return -1;
		return show(fax_class_ == 2 ? dec(h) :
			    hex(static_cast<u32>((h / 10) << 4 | h % 10), 2,
				true));
	}
	if ((name == "FMI" || name == "FMM" || name == "FMR") &&
	    (action || query) && identity(name[2]))
		return show(identity(name[2]));
	if (name == "FET") {
		u32 x;
		if (range)
			return show("(0-2)");
		return set && one(0, 2, &x) ? fax2_command(FAX2_CMD_FET, x) :
			-1;
	}
	/* (class 2's +FDT may say the page's format: the session's is it) */
	if (name == "FDT" && (action || set))
		return fax2_command(FAX2_CMD_FDT, 0);
	/* (calling, +FDR polls: +FSP=1 first) */
	if (name == "FDR" && action)
		return caller_ && !f2_sp_ ? -1 :
			fax2_command(FAX2_CMD_FDR, 0);
	if (name == "FKS" && action)
		return fax_ && fax2_ ? fax2_command(FAX2_CMD_FKS, 0) : 0;
	/* +FIP[=0] (8.3.6): the class 2 settings as at the start, the
	   class kept */
	if (name == "FIP" && (action || (set && one(0, 0, nullptr)))) {
		u8 cls = fax_class_;
		u32 f34[5];
		std::copy(f34_, f34_ + 5, f34);
		fax2_reset();
		fax_class_ = cls;
		std::copy(f34, f34 + 5, f34_);
		return 0;
	}
	if (const Fax2Param *t = fax2_param(name)) {
		if (!c2)
			return -1;
		return fax2_param_cmd(*t, name, query, range, set, v, end);
	}
	/* (not class 1's commands, nor names that are no +F setting) */
	if (!c2 || name.size() < 2 || name[0] != 'F' ||
	    (name.size() == 3 && strchr("TR", name[1]) &&
	     strchr("SMH", name[2])))
		return -1;
	/* any other setting, taken and given back */
	for (auto &o : f2_other_) {
		if (o.first != name)
			continue;
		if (query)
			return show(o.second);
		if (set)
			o.second.assign(v, end);
		return range ? show("") : 0;
	}
	if (set)
		f2_other_.emplace_back(name, std::string(v, end));
	if (query)
		return show("0");
	return range ? show("") : 0;
}

/* a T.32 parameter of fax2_params (name as the class 2.0 spells it):
   ? its values (as at the start if never set), =? its ranges, =<values>
   checked against them and kept in f2_other_ (in decimal).  Class
   2.0's numbers are hexadecimal (T.32 6.1), class 2's decimal */
s16 Modem::fax2_param_cmd(const Fax2Param &t, const std::string &name,
			  bool query, bool range, bool set, const char *v,
			  const char *end)
{
	const bool hexa = fax_class_ == 20;
	auto num = [hexa](u32 x) {
		return hexa ? hex(x, 1, true) : dec(x);
	};
	/* a number at q in base 16 or 10, to end at most: past it */
	auto parse = [](const char *q, const char *end, bool h, u32 *x) {
		*x = 0;
		while (q < end && isxdigit(static_cast<unsigned char>(*q)) &&
		       (h || is_digit(*q)) && *x <= 0xffff) {
			*x = *x * (h ? 16 : 10) +
				static_cast<u32>(is_digit(*q) ? *q - '0' :
						 upper(*q) - 'A' + 10);
			q++;
		}
		return q;
	};
	/* the values now: as at the start, or as kept (in decimal) */
	u32 cur[4];
	std::copy(t.start, t.start + 4, cur);
	std::string *kept_v = nullptr;
	for (auto &o : f2_other_)
		if (o.first == name)
			kept_v = &o.second;
	if (kept_v) {
		const char *q = kept_v->c_str(), *ke = q + kept_v->size();
		for (u16 i = 0; i < t.n && q < ke; i++) {
			q = parse(q, ke, false, &cur[i]);
			if (q < ke && *q == ',')
				q++;
		}
	}
	if (query) {
		std::string l;
		for (u16 i = 0; i < t.n; i++)
			l += (i ? "," : "") + num(cur[i]);
		puts(l);
		crlf();
		return 0;
	}
	if (range) {
		std::string l;
		for (u16 i = 0; i < t.n; i++)
			l += std::string(i ? "," : "") + "(0" +
				(t.hi[i] == 0 ? "" : t.hi[i] == 1 ? ",1" :
				 "-" + num(t.hi[i])) + ")";
		puts(l);
		crlf();
		return 0;
	}
	if (!set)
		return -1;
	/* each value in its range; one left out keeps its value */
	const char *q = v;
	for (u16 i = 0; q < end; i++) {
		if (i >= t.n)
			return -1;
		if (*q != ',') {
			u32 x;
			const char *e = parse(q, end, hexa, &x);
			if (e == q || x > t.hi[i])
				return -1;
			cur[i] = x;
			q = e;
		}
		if (q < end && *q++ != ',')
			return -1;
	}
	std::string l;
	for (u16 i = 0; i < t.n; i++)
		l += (i ? "," : "") + dec(cur[i]);
	if (kept_v)
		*kept_v = l;
	else
		f2_other_.emplace_back(name, l);
	return 0;
}

/* +FMI, +FMM, +FMR (T.31 Annex A); the class 1 commands +FTS, +FRS
   (silence), +FTM, +FRM (data), +FTH, +FRH (HDLC frames), for the fax
   engine (T.31 8.3) */
s16 Modem::at_fax(char *p, s16 *len)
{
	const char *q = p + 2, *e;
	char what = static_cast<char>(upper(q[0])),
	     kind = static_cast<char>(upper(q[1]));
	enum FAX_CMD cmd;
	u32 v;

	if (what == '3' && kind == '4')
		return at_F34(p, len);
	if (what == 'L' && kind == 'O')
		return at_FLO(p, len);
	if (what == 'M' && identity(kind)) {
		puts(identity(kind));
		crlf();
		*len = q[2] == '?' ? 5 : 4;
		return 0;
	}
	if ((what != 'T' && what != 'R') ||
	    (kind != 'S' && kind != 'M' && kind != 'H') || q[2] != '=')
		return -1;
	q += 3;
	switch (kind) {
	case 'S':
		if (*q == '?') {
			puts("(0-255)");
			crlf();
			*len = static_cast<s16>(q + 1 - p);
			return 0;
		}
		cmd = what == 'T' ? FAX_CMD_FTS : FAX_CMD_FRS;
		v = number(q, &e);
		if (e == q)
			return -1;
		break;
	case 'M':
		if (*q == '?') {
			puts("24,48,72,73,74,96,97,98,121,122,145,146");
			crlf();
			*len = static_cast<s16>(q + 1 - p);
			return 0;
		}
		cmd = what == 'T' ? FAX_CMD_FTM : FAX_CMD_FRM;
		v = number(q, &e);
		if (e == q)
			return -1;
		break;
	default:
		if (*q == '?') {
			puts("3");
			crlf();
			*len = static_cast<s16>(q + 1 - p);
			return 0;
		}
		if (!is_digit(*q))
			return -1;
		cmd = what == 'T' ? FAX_CMD_FTH : FAX_CMD_FRH;
		v = *q - '0';
		e = q + 1;
		break;
	}
	*len = static_cast<s16>(e - p);
	return fax_command(cmd, static_cast<u32>(v));
}

/* +FLO (T.31 Annex A, Table A.2): +FLO=<n> is +IFC=<n>,<n> (0 none, 1
   DC1/DC3, 2 circuits 106 and 133); +FLO? gives n, or 255 when +IFC's
   two values are not the same one of these; +FLO=? the range */
s16 Modem::at_FLO(char *p, s16 *len)
{
	const char *q = p + 4, *e, *end;
	s16 i = kept_index("+IFC");

	for (end = q; *end && *end != ';'; end++)
		;
	*len = static_cast<s16>(end - p);
	if (q[0] == '?' && q + 1 == end) {
		u32 a = kept_[i][0], b = kept_[i][1];
		puts(dec(a == b && a <= 2 ? a : 255));
		crlf();
		return 0;
	}
	if (q[0] == '=' && q[1] == '?' && q + 2 == end) {
		puts("(0-2)");
		crlf();
		return 0;
	}
	if (q[0] != '=')
		return -1;
	q++;
	u32 v = decimal(q, &e);
	if (e == q || e != end || v > 2)
		return -1;
	kept_[i][0] = kept_[i][1] = v;
	kept_n_[i] = 2;
	return 0;
}

/* +F34 (T.31 class 1.0): +F34=<maxp>,<minp>,<prefc>[,<maxp2>,<minp2>]
   (the primary channel's rates in 2400 bit/s, 1 to 14, maxp 0: no V.34;
   the control channel's, 0 any, 1 1200, 2 2400), +F34? and +F34=? */
s16 Modem::at_F34(char *p, s16 *len)
{
	static const u32 max[5] = { 14, 14, 2, 14, 14 };
	const char *q = p + 4, *e, *end;
	u32 w[5];

	for (end = q; *end && *end != ';'; end++)
		;
	*len = static_cast<s16>(end - p);
	if (q[0] == '?' && q + 1 == end) {
		std::string s;
		for (int i = 0; i < 5; i++)
			s += (i ? "," : "") + dec(f34_[i]);
		puts(s);
		crlf();
		return 0;
	}
	if (q[0] == '=' && q[1] == '?' && q + 2 == end) {
		puts("(0-14),(0-14),(0-2),(0-14),(0-14)");
		crlf();
		return 0;
	}
	if (q[0] != '=')
		return -1;
	std::copy(f34_, f34_ + 5, w);
	q++;
	for (int i = 0; i < 5 && q < end; i++) {
		if (is_digit(*q)) {
			w[i] = decimal(q, &e);
			if (w[i] > max[i])
				return -1;
			q = e;
		}
		if (q < end && *q++ != ',')
			return -1;
	}
	if (q != end)
		return -1;
	std::copy(w, w + 5, f34_);
	return 0;
}

/* a class 1 command for the fax engine: once it has started, the DTE's
   characters are the engine's until it reports (1); ERROR without an
   engine or when it refuses */
s16 Modem::fax_command(enum FAX_CMD cmd, u32 val)
{
	int ret;
	if (!fax_ || fax2_)
		return -1;
	/* +FAR (T.31 8.5.1): V.21's flags in +FRM give +FRH:3 */
	if (cmd == FAX_CMD_FRM || cmd == FAX_CMD_FRH)
		FAX_class1_command(fax_, FAX_CMD_FAR, kept("+FAR")[0]);
	ret = FAX_class1_command(fax_, cmd, val);
	if (ret > 0) {
		command_ = false;
		return 1;
	}
	return ret < 0 ? -1 : 0;
}

/* V.92 modem-on-hold: +PMH (0 granted, 1 not), +PMHT (the time we
   grant, as V.250's code), +PMHR[=<s>] (we ask for s seconds, 10 if
   not said: online command state of a V.92 call only) */
s16 Modem::at_PMH(char *p, s16 *len)
{
	const char *q = p + 4, *e;
	bool timer;
	u32 v;

	if (!starts_nocase(p, "+PMH"))
		return -1;
	if (upper(*q) == 'R') {
		u32 secs = 10;
		q++;
		if (state_ != COMMAND_ONLINE || !dp_ || dp_->id != DP_V92)
			return -1;
		if (q[0] == '=' && is_digit(q[1])) {
			secs = decimal(q + 1, &e);
			if (secs < 1 || secs > 960)
				return -1;
			q = e;
		}
		moh_req_ = static_cast<s32>(secs);
		*len = static_cast<s16>(q - p);
		return 0;
	}
	timer = upper(*q) == 'T';
	if (timer)
		q++;
	if (q[0] == '=' && q[1] == '?') {
		puts(timer ? "+PMHT: (0-13)" : "+PMH: (0-1)");
		crlf();
		q += 2;
	} else if (q[0] == '?') {
		puts(std::string(timer ? "+PMHT: " : "+PMH: ") +
		     dec(timer ? moh_timer_ : moh_off_));
		crlf();
		q++;
	} else if (q[0] == '=' && is_digit(q[1])) {
		v = decimal(q + 1, &e);
		if (v > (timer ? 13u : 1u))
			return -1;
		if (timer)
			moh_timer_ = static_cast<s16>(v);
		else
			moh_off_ = static_cast<s16>(v);
		q = e;
	} else {
		return -1;
	}
	*len = static_cast<s16>(q - p);
	return 0;
}

/* #CID, +VCID (V.253 9.2.3): caller ID, 0 off, 1 formatted, 2 the
   message as it is */
s16 Modem::at_CID(char *p, s16 *len)
{
	const char *q = p + (*p == '#' ? 4 : 5);

	if (q[0] == '=' && q[1] == '?') {
		/* +VCID: a range in parentheses (6.3.3.4.2/V.253);
		   Rockwell's #CID: the list */
		puts(*p == '#' ? "0,1,2" : "(0-2)");
		crlf();
		q += 2;
	} else if (q[0] == '?') {
		puts(dec(cid_requested_));
		crlf();
		q++;
	} else if (q[0] == '=' && q[1] >= '0' && q[1] <= '2') {
		cid_requested_ = q[1] - '0';
		voice_info_.cid_format = cid_requested_;
		q += 2;
	} else {
		return -1;
	}
	*len = static_cast<s16>(q - p);
	return 0;
}

/* +VRID[=<rmode>] (V.253 9.1.3), in any mode: the last caller ID
   message again, 0 its fields (DATE, TIME, NMBR, NAME), 1 the message
   in hexadecimal (MESG); in voice mode as a packet, as it came.
   Nothing if no caller ID came.  +VRID=? gives (0,1) */
s16 Modem::at_VRID(char *p, s16 *len)
{
	const char *q = p + 5;

	if (q[0] == '=' && q[1] == '?') {
		puts("(0,1)");
		crlf();
		*len = static_cast<s16>(q + 2 - p);
		return 0;
	}
	s16 mode = 0;
	if (q[0] == '=') {
		if (q[1] != '0' && q[1] != '1')
			return -1;
		mode = q[1] - '0';
		q += 2;
	}
	*len = static_cast<s16>(q - p);
	if (!cid_last_.empty())
		CID_report(handle(), mode ? 2 : 1, mode_ == MODEM_MODE_VOICE,
			   cid_last_.data(), static_cast<int>(cid_last_.size()));
	return 0;
}

/* +VSM (V.253 10.2.8): the format of the voice samples to and from the
   DTE (voice_codec.h).  =? lists each format, ? gives the setting,
   =<cml>[,<vsr>[,<scs>[,<sel>]]] sets it: a rate left out is 8000 (or
   the one the format runs at); <scs> and <sel>, silence compression's,
   are taken (0 to 255) and kept for ? (which gives the four values),
   though the modem compresses no silence, as its =? says.  ERROR for a
   format it has not or a rate the format does not run at, the setting
   kept. */
s16 Modem::at_VSM(char *p, s16 *len)
{
	const char *q = p + 4, *e;

	if (q[0] == '=' && q[1] == '?') {
		int n;
		const dsp::voice::Format *f = dsp::voice::formats(&n);
		for (int i = 0; i < n; i++) {
			std::string rates;
			for (u16 r : f[i].rates)
				if (r)
					rates += (rates.empty() ? "" : ",") +
						dec(r);
			puts(dec(f[i].cml) + ",\"" + f[i].label + "\"," +
			     dec(f[i].bps) + ",0,(" + rates + "),(0),(0)");
			crlf();
		}
		q += 2;
	} else if (q[0] == '?') {
		/* the values only (6.3.3.2.2/V.253) */
		puts(dec(voice_info_.comp_method) + "," +
		     dec(voice_info_.sample_rate) + "," + dec(vsm_scs_) +
		     "," + dec(vsm_sel_));
		crlf();
		q++;
	} else if (q[0] == '=') {
		u32 v[4] = { 0, 0, 0, 0 };
		bool given[4] = { false, false, false, false };
		q++;
		for (s16 i = 0; i < 4; i++) {
			if (i) {
				if (*q != ',')
					break;
				q++;
			}
			if (*q < '0' || *q > '9')
				return -1;
			v[i] = number(q, &e);
			q = e;
			given[i] = true;
		}
		const dsp::voice::Format *f = dsp::voice::format(v[0]);
		if (!f)
			return -1;
		if (!given[1])
			v[1] = dsp::voice::runs_at(v[0], 8000) ? 8000 :
				f->rates[0];
		if (!dsp::voice::runs_at(v[0], v[1]) || v[2] > 255 ||
		    v[3] > 255)
			return -1;
		voice_info_.comp_method = v[0];
		voice_info_.sample_rate = v[1];
		vsm_scs_ = static_cast<u8>(v[2]);
		vsm_sel_ = static_cast<u8>(v[3]);
	} else {
		return -1;
	}
	*len = static_cast<s16>(q - p);
	return 0;
}

/* +V...: caller ID in any mode, the rest in voice mode only: the
   parameters (? =? =<values>), +VIP, +VLS, and what the voice engine
   does: +VTX, +VRX, +VTR, +VTS.  hash: #V... of Rockwell's and US
   Robotics' dialect (at_hash()) with the same meaning, its parameters
   taken in any mode and its #VTS durations in 100 ms */
s16 Modem::at_voice(char *p, s16 *len, bool hash)
{
	const char *q = p + 4, *e;
	char cmd[3];

	if (!hash && starts_nocase(p + 2, "CID"))
		return at_CID(p, len);
	if (!hash && starts_nocase(p + 2, "RID"))
		return at_VRID(p, len);
	if ((mode_ != MODEM_MODE_VOICE && !hash) || !p[2] || !p[3])
		return -1;
	cmd[0] = static_cast<char>(upper(p[2]));
	cmd[1] = static_cast<char>(upper(p[3]));
	cmd[2] = '\0';
	if (!strcmp(cmd, "SM"))
		return hash ? -1 : at_VSM(p, len);
	for (const auto &s : voice_settings) {
		std::string_view name = s.name;
		bool device = name == "LS";
		bool events = name == "EM";
		u32 v[2] = { 0, 0 };
		s16 ret = 0;

		if (name != cmd)
			continue;
		if (hash && (device || events || name == "NH" ||
			     name == "SD" || name == "TD"))
			return -1;
		for (s16 i = 0; i < s.n; i++)
			v[i] = s.field[i] ? voice_info_.*s.field[i] :
				events ? voice_events_ :
				device && voice_ ? voice_device_ : 0;
		if (device && q[0] == '=' && q[1] == '?') {
			u32 more = host_.senses_local_phone(*this) ?
				LOCAL_PHONE_EVENT : 0;
			bool handset = host_.has_handset(*this);
			for (const auto &d : voice_devices) {
				if (d.handset && !handset)
					continue;
				puts(std::string(d.label) + "," +
				     hex(d.events[0] | more, 8, true) + "," +
				     hex(d.events[1] | more, 8, true) + "," +
				     hex(d.events[2] | more, 8, true));
				crlf();
			}
			q += 2;
		} else if (q[0] == '=' && q[1] == '?') {
			/* V.253 6.3.3.4.3: each range in parentheses (#V:
			   the old "#Vxx=lo-hi") */
			std::string line = hash ?
				"+V" + std::string(name) + "=" : "";
			for (s16 i = 0; i < s.n; i++)
				line += std::string(i ? "," : "") +
					(hash ? "" : "(") + dec(s.lo[i]) + "-" +
					dec(s.hi[i]) + (hash ? "" : ")");
			puts(line);
			crlf();
			q += 2;
		} else if (q[0] == '?') {
			/* V.253 6.3.3.2.2: the values only (#V: "+Vxx=") */
			std::string line = hash ?
				"+V" + std::string(name) + "=" : "";
			for (s16 i = 0; i < s.n; i++)
				line += (i ? "," : "") + dec(v[i]);
			puts(line);
			crlf();
			q++;
		} else if (q[0] == '=') {
			q++;
			for (s16 i = 0; i < s.n; i++) {
				if (i && *q++ != ',')
					return -1;
				v[i] = number(q, &e);
				q = e;
				if (!in_bounds(v[i], s.lo[i], s.hi[i]))
					return -1;
			}
			for (s16 i = 0; i < s.n; i++)
				if (s.field[i])
					voice_info_.*s.field[i] =
						static_cast<unsigned>(v[i]);
			if (events)
				voice_events_ = static_cast<u16>(v[0]);
		} else {
			return -1;
		}
		*len = static_cast<s16>(q - p);
		if (device)
			ret = voice_set_device(static_cast<u16>(v[0]));
		return ret;
	}
	const std::string_view c = cmd;
	if (mode_ != MODEM_MODE_VOICE)
		return -1;
	/* an action's test (6.3.3.1.2/V.253): OK, as it has no values */
	if ((c == "IP" || c == "TX" || c == "RX" || c == "TR") &&
	    q[0] == '=' && q[1] == '?') {
		*len = 6;
		return 0;
	}
	if (c == "IP") {
		voice_init();
		*len = 4;
		return 0;
	}
	*len = static_cast<s16>(strlen(p));
	if (c == "TX")
		return voice_command(VOICE_CMD_STATE_TX);
	if (c == "RX")
		return voice_command(VOICE_CMD_STATE_RX);
	if (c == "TR")
		return voice_command(VOICE_CMD_STATE_DUPLEX);
	if (c != "TS")
		return -1;
	/* +VTS: the tone settings, or a tone or a DTMF digit played */
	if (q[0] == '?' || (q[0] == '=' && q[1] == '?')) {
		/* the values, and the ranges in parentheses (10.1.5.2/
		   V.253); #VTS: the old "+VTS=" forms */
		const std::string head = hash ? "+VTS=" : "";
		if (q[0] == '?')
			puts(head + dec(voice_info_.tone1_freq) + "," +
			     dec(voice_info_.tone2_freq) + "," +
			     dec(voice_info_.tone_duration));
		else
			puts(hash ? "+VTS=0-4000,0-4000,0-6000" :
			     "(0-4000),(0-4000),(0-6000)");
		crlf();
		*len = q[0] == '?' ? 5 : 6;
		return 0;
	}
	if (*q++ != '=')
		return -1;
	/* V.253's string: elements separated by commas, each a DTMF digit
	   (0-9, *, #, A-D) or ! (a hook flash), {s,d} the digit or flash s
	   for d * 10 ms, or [f1,f2,d] a tone of f1 and f2 Hz (0 to 4000, 0:
	   none) for d * 10 ms (0 to 6000).  A field left empty is 0 for a
	   frequency, no digit (silence) for s, and +VTD for d, so that a
	   bare digit, !, {s}, [f1] and [] last +VTD; all of the string
	   checked before any of it plays, a flash on a line that can have
	   none an ERROR */
	std::vector<VoiceTone> tones;
	const u16 dflt = voice_info_.tone_default ?
		voice_info_.tone_default : 100;
	/* a duration given: 10 ms, or #VTS's 100 ms (Rockwell's and US
	   Robotics', as vgetty's drivers for them count) */
	const u32 unit = hash ? 10 : 1;
	for (;;) {
		VoiceTone t = { 0, 0, 0, dflt, false };
		if (*q == '[') {
			u32 v[3] = { 0, 0, dflt };
			q++;
			for (s16 i = 0; i < 3 && *q != ']'; i++) {
				if (i && *q++ != ',')
					return -1;
				if (is_digit(*q)) {
					v[i] = number(q, &e);
					q = e;
					if (i == 2)
						v[i] *= unit;
				}
			}
			if (*q++ != ']' || v[0] > 4000 || v[1] > 4000 ||
			    v[2] > 6000)
				return -1;
			t.f1 = static_cast<u16>(v[0]);
			t.f2 = static_cast<u16>(v[1]);
			t.d = static_cast<u16>(v[2]);
		} else if (*q == '{') {
			q++;
			if (dtmf_digit(*q)) {
				t.dtmf = static_cast<char>(upper(*q++));
			} else if (*q == '!') {
				q++;
				t.flash = true;
			}
			if (*q == ',') {
				q++;
				if (is_digit(*q)) {
					u32 d = number(q, &e) * unit;
					q = e;
					if (d > 6000)
						return -1;
					t.d = static_cast<u16>(d);
				}
			}
			if (*q++ != '}')
				return -1;
		} else if (dtmf_digit(*q)) {
			t.dtmf = static_cast<char>(upper(*q++));
		} else if (*q == '!') {
			q++;
			t.flash = true;
		} else {
			return -1;
		}
		if (t.flash && !host_.can_flash(*this))
			return -1;
		/* a pause of 50 ms between two digits, so that the same
		   digit twice is two digits to the far end's receiver */
		if (t.dtmf && !tones.empty() && tones.back().dtmf)
			tones.push_back({ 0, 0, 0, 5, false });
		tones.push_back(t);
		if (!*q)
			break;
		if (*q++ != ',')
			return -1;
	}
	if (!voice_)
		return -1;
	vts_ = std::move(tones);
	vts_next_ = 0;
	return voice_tone_next();
}

/*
 *    Rockwell's and US Robotics' voice commands
 *
 *    The "#" voice dialect that came before V.253, and that Unimodem/V,
 *    vgetty's Rockwell and US_Robotics drivers and the voice programs of
 *    their time speak: #CLS=8 for voice mode, then #VLS, #VBS, #VSR,
 *    #VSM, #VTX, #VRX, #VTS and their settings.  The voice engine is
 *    +FCLASS=8's; the line taken (ATA, ATD's answer, #VLS=1) is VCON.
 */

namespace {

/* a # setting kept for ? (the modem has no use for it): the name after
   '#', its values, their range, their value at the start; hex: given
   and shown in hex (#VTD's report masks, #TL's and #RG's gains) */
const struct HashSetting {
	const char *name;
	s16 n;
	u32 lo, hi, dflt;
	bool hex;
} hash_settings[] = {
	{ "VTD", 3, 0, 0xFF, 0x3F, true },   /* <DLE> report masks */
	{ "VSD", 1, 0, 1, 0, false },        /* silence deletion */
	{ "VSS", 1, 0, 3, 2, false },        /* silence sensitivity */
	{ "VSP", 1, 0, 255, 50, false },     /* silence period, 100 ms */
	{ "BDR", 1, 0, 48, 0, false },       /* the DTE's rate / 2400 */
	{ "VSK", 1, 0, 255, 0, false },      /* the buffer's skid */
	{ "TL", 1, 0, 0x1FFFF, 0x8000, true },  /* transmit level */
	{ "RG", 1, 0, 0x1FFFF, 0x8000, true },  /* receive gain */
};
static_assert(sizeof(hash_settings) / sizeof(hash_settings[0]) <= 8,
	      "hash_kept_ holds 8");

/* c as a hex digit, -1 for another character */
int hex_value(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	c = static_cast<char>(upper(c));
	return c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

} // namespace

/* the kept # settings at their start values (+VIP, the start) */
void Modem::hash_init()
{
	for (size_t i = 0; i < sizeof(hash_settings) / sizeof(hash_settings[0]);
	     i++)
		for (s16 k = 0; k < 3; k++)
			hash_kept_[i][k] = hash_settings[i].dflt;
	voice_info_.silence_detect_period = 50;
}

/* the # commands but #UD and #CID: #CLS, #VLS, the sample format's
   (#VBS, #VSR, #VSM), the kept settings, and the rest of #V... as the
   +V commands of the same names (#VTX, #VRX, #VTS, #VGT, #VGR, #VRA,
   #VRN, #VIT, #VIP) */
s16 Modem::at_hash(char *p, s16 *len)
{
	char c = static_cast<char>(upper(p[1]));
	if ((c == 'F' && !isalpha(static_cast<unsigned char>(p[2]))) ||
	    c == 'P' || (c && strchr("BVTRLC", c) && is_digit(p[2])))
		return at_zfax(p, len);
	if (starts_nocase(p, "#CLS"))
		return at_CLS(p, len);
	if (starts_nocase(p, "#VLS"))
		return at_hash_vls(p, len);
	if (starts_nocase(p, "#VBS") || starts_nocase(p, "#VSR") ||
	    starts_nocase(p, "#VSM"))
		return at_hash_format(p, len);
	for (size_t i = 0; i < sizeof(hash_settings) / sizeof(hash_settings[0]);
	     i++) {
		const HashSetting &h = hash_settings[i];
		const std::string_view name = h.name;
		if (!starts_nocase(p + 1, h.name))
			continue;
		const char *q = p + 1 + name.size(), *e;
		u32 v[3];
		auto show = [&h](u32 x) {
			return h.hex ? hex(x, 0, true) : dec(x);
		};
		std::copy(hash_kept_[i], hash_kept_[i] + 3, v);
		if (q[0] == '=' && q[1] == '?') {
			std::string line;
			for (s16 k = 0; k < h.n; k++)
				line += std::string(k ? "," : "") + "(" +
					show(h.lo) + "-" + show(h.hi) + ")";
			puts(line);
			crlf();
			q += 2;
		} else if (q[0] == '?') {
			std::string line;
			for (s16 k = 0; k < h.n; k++)
				line += (k ? "," : "") + show(v[k]);
			puts(line);
			crlf();
			q++;
		} else if (q[0] == '=') {
			q++;
			for (s16 k = 0; k < h.n; k++) {
				if (k && *q++ != ',')
					return -1;
				if (h.hex) {
					/* (up to 5 hex digits) */
					s16 d = 0;
					v[k] = 0;
					for (; d < 6 && hex_value(*q) >= 0;
					     d++, q++)
						v[k] = v[k] * 16 +
							static_cast<u32>(
								hex_value(*q));
					if (!d || d > 5)
						return -1;
				} else {
					if (!is_digit(*q))
						return -1;
					v[k] = number(q, &e);
					q = e;
				}
				if (v[k] < h.lo || v[k] > h.hi)
					return -1;
			}
			std::copy(v, v + 3, hash_kept_[i]);
			if (name == "VSP")
				voice_info_.silence_detect_period = v[0];
		} else {
			return -1;
		}
		*len = static_cast<s16>(q - p);
		return 0;
	}
	if (upper(p[1]) == 'V')
		return at_voice(p, len, true);
	return -1;
}

/* ATCK<key>: ZyXEL's encryption key (S102) from the characters up to
   '>' or the end of the line; without '<', ERROR */
s16 Modem::at_CK(char *p, s16 *len)
{
	if (p[2] != '<')
		return -1;
	const char *k = p + 3, *e = k;
	while (*e && *e != '>')
		e++;
	dlink::zdes_atck(k, static_cast<size_t>(e - k), zkey_);
	*len = static_cast<s16>(e - p + (*e == '>' ? 1 : 0));
	return 0;
}

/* ZyXEL's fax commands (class 6, docs/proprietary/zyxel-fax.md): #F (as &N32: a fax
   call, which class 6's calls are), #B0 and #B1 (receiving: the pages
   at once, or for the DTE's DC2), #V0 and #V1 (the resolution), #T,
   #R, #L, #C (kept: the DTE's data is MH, 1728 pels, any length, no
   fill), #P<number> (the local identity, up to 25 characters, 20 of
   them in the TSI or CSI).  #B2: the next call polls (calling).  #B3,
   idle: the ring cadence meter (cadence_start()), its OK at a key */
s16 Modem::at_zfax(char *p, s16 *len)
{
	static const struct {
		char name;
		u8 hi;
		u8 ZFax::*v;
	} cmds[] = {
		{ 'B', 1, &ZFax::b }, { 'V', 1, &ZFax::v }, { 'T', 1, &ZFax::t },
		{ 'R', 2, &ZFax::r }, { 'L', 2, &ZFax::l }, { 'C', 7, &ZFax::c },
	};
	char c = static_cast<char>(upper(p[1]));

	if (c == 'F') {
		*len = 2;
		return 0;
	}
	if (c == 'P') {
		std::string id = text_arg(p, p + 1, len);
		if (id.size() > 25)
			return -1;
		zfax_.p = id;
		return 0;
	}
	if (c == 'B' && (p[2] == '2' || p[2] == '3') && !is_digit(p[3])) {
		*len = 3;
		if (p[2] == '2') {
			zfax_.poll = true;
			return 0;
		}
		if (state_ != IDLE || started_)
			return -1;
		cadence_start();
		return 1;
	}
	for (const auto &k : cmds) {
		if (k.name != c)
			continue;
		if (!is_digit(p[2]) || is_digit(p[3]) || p[2] - '0' > k.hi)
			return -1;
		zfax_.*k.v = static_cast<u8>(p[2] - '0');
		*len = 3;
		return 0;
	}
	return -1;
}

/* #VLS: the device, Rockwell's numbers (US Robotics' for the line and
   the handset): 0 the line (taken by ATA, ATD), 4 the line with the
   speaker, which is the line's alone; 1 the handset (a Host's own,
   has_handset()), taken at once (VCON) and on the call if the line is.
   =? the devices, ? the device; ERROR for a speaker or a microphone */
s16 Modem::at_hash_vls(char *p, s16 *len)
{
	const char *q = p + 4, *e;
	bool handset = host_.has_handset(*this);

	if (q[0] == '=' && q[1] == '?') {
		puts(handset ? "0,1,4" : "0,4");
		crlf();
		*len = 6;
		return 0;
	}
	if (q[0] == '?') {
		puts(dec(hash_vls_));
		crlf();
		*len = 5;
		return 0;
	}
	if (q[0] != '=' || !is_digit(q[1]))
		return -1;
	u32 n = number(q + 1, &e);
	*len = static_cast<s16>(e - p);
	if (n == 0 || n == 4) {
		/* the handset's alone stops; the line's call goes on */
		if (voice_ && voice_device_ == VOICE_DEVICE_HANDSET)
			voice_stop();
		else if (voice_ && voice_device_ == VOICE_DEVICE_HANDSET_LINE &&
			 voice_set_device(VOICE_DEVICE_LINE) < 0)
			return -1;
		hash_vls_ = static_cast<u16>(n);
		return 0;
	}
	if (n != 1 || !handset || mode_ != MODEM_MODE_VOICE)
		return -1;
	s16 r = voice_set_device(voice_ ? VOICE_DEVICE_HANDSET_LINE :
				 VOICE_DEVICE_HANDSET);
	if (r < 0)
		return -1;
	hash_vls_ = 1;
	if (r == 1)
		vcon_next_ = true;
	return r;
}

/* #VBS (bits a sample), #VSR (samples/s) and #VSM (US Robotics' coder),
   on +VSM's format: #VBS=8 8-bit unsigned linear (+VSM's 1), =16 16-bit
   linear (129), =4 US Robotics' ADPCM (G.726, 133) after #VSM=129;
   #VSR=7200, 8000 or 11025 where the format runs at it; #VSM=129[,8000]
   US Robotics' ADPCM, #VSM=128 (its GSM) ERROR.  Rockwell's own ADPCM
   (#VBS=2, 3, 4 without #VSM=129) is ERROR too. */
s16 Modem::at_hash_format(char *p, s16 *len)
{
	/* B, R or M */
	const char c = static_cast<char>(upper(p[2]) == 'B' ? 'B' :
					 upper(p[3]));
	const char *q = p + 4, *e;
	const dsp::voice::Format *f =
		dsp::voice::format(voice_info_.comp_method);

	if (q[0] == '=' && q[1] == '?') {
		puts(c == 'B' ? (usr_adpcm_ ? "4,8,16" : "8,16") :
		     c == 'R' ? "7200,8000,11025" : "129,8000");
		crlf();
		*len = 6;
		return 0;
	}
	if (q[0] == '?') {
		puts(c == 'B' ? dec(f ? f->bps : 8) :
		     c == 'R' ? dec(voice_info_.sample_rate) :
		     usr_adpcm_ ? "129," + dec(voice_info_.sample_rate) :
		     std::string("0"));
		crlf();
		*len = 5;
		return 0;
	}
	if (q[0] != '=' || !is_digit(q[1]))
		return -1;
	u32 v = number(q + 1, &e), rate = voice_info_.sample_rate;
	*len = static_cast<s16>(e - p);
	if (c == 'R') {
		if (!dsp::voice::runs_at(voice_info_.comp_method, v))
			return -1;
		voice_info_.sample_rate = v;
		return 0;
	}
	if (c == 'M') {
		if (v != 129)
			return -1;
		if (*e == ',') {
			rate = number(e + 1, &e);
			*len = static_cast<s16>(e - p);
			if (rate != 8000)
				return -1;
		}
		usr_adpcm_ = true;
		voice_info_.comp_method = 133;
		voice_info_.sample_rate = 8000;
		return 0;
	}
	unsigned cml = v == 8 ? 1 : v == 16 ? 129 :
		v == 4 && usr_adpcm_ ? 133 : 0;
	if (!cml)
		return -1;
	voice_info_.comp_method = cml;
	if (!dsp::voice::runs_at(cml, rate))
		voice_info_.sample_rate = 8000;
	return 0;
}

/*
 *    the kept parameters
 */

/* a kept parameter: <name>? its values, <name>=? its ranges,
   <name>=<values> new ones (each in its range group, those left out as
   they are; nothing changes on an error) */
s16 Modem::at_kept(const char *p, s16 *len)
{
	s16 i = kept_command(p);
	const Kept &k = kept_params[i];
	const std::string_view name = k.name;
	const char *q = p + name.size(), *e;
	u32 v[KEPT_VALUES];
	u16 n = kept_n_[i];

	if (*q == '?') {
		/* (-SEC, Rockwell's, without its name) */
		std::string line;
		if (name != "-SEC")
			line = std::string(name) + ": ";
		for (u16 j = 0; j < n; j++)
			line += (j ? "," : "") + dec(kept_[i][j]);
		puts(line);
		crlf();
		/* +CVM? while connected: the connection's figures */
		if (name == "+CVM" && vcvm_.on) {
			static const char *rates[3] = { "1/2", "3/4", "7/8" };
			puts("+CVM: " + dec(vcvm_.raw_tx) + "," +
			     dec(vcvm_.raw_rx) + "," + dec(vcvm_.coded_tx) +
			     "," + dec(vcvm_.coded_rx) + "," +
			     dec(vcvm_.sym_tenths / 10) + "." +
			     dec(vcvm_.sym_tenths % 10) + "," +
			     dec(vcvm_.tones_tx) + "," + dec(vcvm_.tones_rx) +
			     "," + rates[vcvm_.code_rate % 3] + "," +
			     dec(vcvm_.renegs) + "," + dec(vcvm_.erasures));
			crlf();
		}
		*len = static_cast<s16>(q + 1 - p);
		return 0;
	}
	q++;
	if (*q == '?') {
		puts(std::string(name) + ": " + k.ranges);
		crlf();
		*len = static_cast<s16>(q + 1 - p);
		return 0;
	}
	/* +QRK=<names>: the quirks by name (quirks.cpp), with ',' between
	   them, up to the ';' or the line's end */
	if (name == "+QRK" && std::isalpha(static_cast<unsigned char>(*q))) {
		size_t end = std::strcspn(q, ";");
		std::string words(q, end), bad;
		u32 set = quirks::parse(words.c_str(), &bad);
		if (!bad.empty())
			return -1;
		kept_[i][0] = set;
		*len = static_cast<s16>(q + end - p);
		return 0;
	}
	if (*q && *q != ',' && *q != ';' && !is_digit(*q))
		return -1;
	dsp::copy_array(v, kept_[i]);
	for (u16 pos = 0;; pos++) {
		if (is_digit(*q)) {
			const char *g = pos < KEPT_VALUES ?
				range_group(k.ranges, pos) : nullptr;
			u32 x = decimal(q, &e);
			if (!g || !in_list(g, x))
				return -1;
			v[pos] = x;
			if (n < pos + 1)
				n = pos + 1;
			q = e;
		}
		if (*q != ',')
			break;
		q++;
	}
	/* +ITF: <off> above <on> (8.4/V.80), else ERROR */
	if (name == "+ITF" && v[0] <= v[1])
		return -1;
	/* +X2UP: a feature both to enable and to disable, ERROR */
	if (name == "+X2UP" && (v[1] & v[2]))
		return -1;
	dsp::copy_array(kept_[i], v);
	kept_n_[i] = n;
	if (name == "+ES")
		ec_mode_from_es();
	*len = static_cast<s16>(q - p);
	return 0;
}

/* every kept parameter's values as at the start */
void Modem::kept_init()
{
	for (s16 i = 0; i < KEPT_COUNT; i++) {
		dsp::copy_array(kept_[i], kept_params[i].values);
		kept_n_[i] = kept_params[i].n;
	}
	/* (+QRK starts at the quirks of DMODEM_QUIRKS) */
	static const s16 quirk = kept_index("+QRK");
	kept_[quirk][0] = quirks::from_env();
}

/* the values of the kept parameter called name (as kept_params spells
   it); NULL for one there is not */
const u32 *Modem::kept(const char *name) const
{
	/* called per sample and per character with the same literals: their
	   indices (the same for every modem) remembered by address */
	static thread_local const char *k_name[64];
	static thread_local s16 k_index[64];
	unsigned h = static_cast<unsigned>(
		(reinterpret_cast<uintptr_t>(name) >> 3) & 63);
	s16 i;
	if (k_name[h] == name) {
		i = k_index[h];
	} else {
		i = kept_index(name);
		k_name[h] = name;
		k_index[h] = i;
	}
	return i < 0 ? nullptr : kept_[i];
}

/* &F5 (n 5): 3Com's ETC_CELL, the cellular side: its flags, V.32bis
   and below (its S32 60: no V.FC, V.34 or x2), error control a must
   (its &M5: \N2), and as its cable's attachment sets them a 4 s wait
   for a lost carrier and 90 s for the carrier.  &F6: ETC_LAND, the
   landline side: its flags and error control if the remote has it
   (&M4: \N3), the modulations as they are; its 1500 Hz detector and
   lower level are modem.cpp's (docs/link-details.md) */
void Modem::etc_profile(int n)
{
	if (n == 5) {
		sregs_[SREG_ETC] = 0xEE;
		if (ms_choosable(DP_V32BIS)) {
			sregs_[SREG_DP] = DP_V32BIS;
			sregs_[SREG_AUTOMODE] = 1;
		}
		set_ec_mode(2);
		sregs_[SREG_CARRIER_LOSS_DISCONNECT_TIME] = 40;
		sregs_[SREG_WAIT_CARRIER_AFTER_DIAL] = 90;
	} else {
		sregs_[SREG_ETC] = 0xB0;
		set_ec_mode(3);
	}
}

/* \N<n>: S103, and +ES as V.250 has the same error control */
void Modem::set_ec_mode(s16 n)
{
	s16 i = kept_index("+ES");
	sregs_[SREG_EC] = static_cast<unsigned char>(n);
	std::copy(std::begin(ec_modes[n]), std::end(ec_modes[n]), kept_[i]);
	kept_n_[i] = 3;
}

/* +ES's values as S103's \N, if one has them (else S103 stays) */
void Modem::ec_mode_from_es()
{
	const u32 *es = kept_[kept_index("+ES")];
	for (s16 n = 0; n < 6; n++)
		if (!memcmp(es, ec_modes[n], sizeof(ec_modes[n]))) {
			sregs_[SREG_EC] = static_cast<unsigned char>(n);
			return;
		}
}

/*
 *    the configurators' view of the kept parameters (config.h)
 */

/* how many there are */
s16 kept_param_count()
{
	return KEPT_COUNT;
}

/* parameter i's name */
const char *kept_param_name(s16 i)
{
	return kept_params[i].name;
}

/* its ranges, as =? gives them */
const char *kept_param_ranges(s16 i)
{
	return kept_params[i].ranges;
}

/* +MS may choose pump id */
bool ms_may_choose(u32 id)
{
	return ms_choosable(id);
}

/* (see config.h): the first +MS name of the modulation id */
const char *ms_carrier(u16 id)
{
	for (const auto &m : ms_names)
		if (m.id == id)
			return m.name;
	return nullptr;
}

} // namespace dcore
