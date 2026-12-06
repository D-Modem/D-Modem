/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    interface.cpp - the modem core as the data pumps see it: the C
 *                    functions of modem_dp.h, modem_param.h, modem_defs.h
 *                    and dsplibs.h that the core provides, the table of
 *                    data pumps, and the meaning of each parameter number
 *
 *    The pumps (the open ones in dsp/, Smart Link's i386 library in
 *    half_smartlink) hold a struct modem pointer and call the functions
 *    below on it; each finds the Modem behind it (Modem::of()) and asks
 *    that Modem.  They are called from inside the Modem's own work (a
 *    pump's create() or process()), so none of them blocks or locks, and
 *    none writes to the log: the bits are logged by the Modem, and the
 *    callers would flood the text log.
 *
 *    The binary library also links against the sysdep_ C library shims
 *    here and passes the parameter numbers as plain integers, so those
 *    numbers (modem_param.h) cannot move.
 *
 */

#include <climits>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <dsplibs.h>
#include <modem_dp.h>
#include <modem_param.h>

#include "dcore.h"
#include "varcz.h"

namespace dcore {

/*
 *    the data pumps
 */

/* Every pump the core can name, in the order AT+MS=? lists those with a
   code, and what the core knows of it (dcore.h); a library fills in op
   as it registers.  Plain data with constant initializers, so it is
   ready before any static constructor runs (a test registers the pumps
   from one).  A row: the id, the name, AT+MS's code, op, then V.59's
   name and high-level object, V.58's codes and the DPF_* flags. */
static DpDriver pump_table[] = {
	{ DP_CALLPROG, "CallProg", nullptr, nullptr },
	{ DP_DUMMY, "Dummy", nullptr, nullptr },
	{ DP_AUTOMODE, "Automode", nullptr, nullptr },
	{ DP_V8, "V8", nullptr, nullptr },
	{ DP_V17, "V17", nullptr, nullptr, "V.17", 0, 0x0, 0x0, 0 },
	{ DP_V21, "V21", "21", nullptr,
	  "V.21", 0x10, 0x1, 0x1, DPF_V59_OBJECT },
	{ DP_V22, "V22", "22", nullptr, "V.22", 0x0E, 0x2, 0x2, 0 },
	{ DP_V23, "V23", "23", nullptr,
	  "V.23", 0x0F, 0x4, 0x4, DPF_V59_OBJECT },
	{ DP_V26, "V26", "26", nullptr,
	  "V.26", 0, -1, -1, DPF_LEASED | DPF_LOOP3 },
	{ DP_V26TER, "V26ter", "126", nullptr, "V.26ter", 0, -1, -1, 0 },
	{ DP_V26BIS, "V26bis", "226", nullptr, "V.26bis", 0, -1, -1, 0 },
	{ DP_V27TER, "V27ter", "27", nullptr,
	  "V.27ter", 0, 0x8, 0x8, DPF_LEASED | DPF_LOOP3 },
	{ DP_V29, "V29", "29", nullptr,
	  "V.29", 0, 0x9, 0x9, DPF_LEASED | DPF_LOOP3 },
	{ DP_V29FP, "V29FastPOS", "229", nullptr, "V.29FastPOS", 0, -1, -1, 0 },
	{ DP_V22BIS, "V22bis", "122", nullptr,
	  "V.22bis", 0x0E, 0x3, 0x3, DPF_V59_OBJECT },
	{ DP_V32, "V32", "32", nullptr, "V.32", 0x0D, 0xA, 0xA, 0 },
	{ DP_V32BIS, "V32bis", "132", nullptr,
	  "V.32bis", 0x0D, 0xB, 0xB, DPF_V59_OBJECT },
	/* (V.58 has no V.32terbo: its V.32bis) */
	{ DP_V32TERBO, "V32terbo", "232", nullptr, nullptr, 0, 0xB, 0xB, 0 },
	/* (nor ZyXEL's ZyX) */
	{ DP_ZYX, "ZyX", "234", nullptr, nullptr, 0, 0xB, 0xB, 0 },
	{ DP_HST, "HST", "168", nullptr, "HST", 0, -1, -1, 0 },
	{ DP_VFC, "VFC", "128", nullptr, "V.FC", 0, -1, -1, 0 },
	{ DP_V61, "V61", "61", nullptr },
	{ DP_V33, "V33", "33", nullptr,
	  "V.33", 0, -1, -1, DPF_LEASED | DPF_LOOP3 },
	{ DP_V34, "V34", "34", nullptr,
	  "V.34", 0x0C, 0xC, 0xC, DPF_V59_OBJECT },
	{ DP_B103, "Bell103", "103", nullptr },
	{ DP_V18, "V18", "18", nullptr, "V.18", 0x23, -1, -1, DPF_V59_OBJECT },
	{ DP_BAUDOT, "Baudot", "45", nullptr },
	{ DP_EDT, "EDT", "110", nullptr },
	{ DP_DTMFTXT, "DTMF", "118", nullptr },
	{ DP_V21TXT, "V21text", "121", nullptr },
	{ DP_V23TXT, "V23text", "123", nullptr },
	{ DP_B103TXT, "Bell103text", "203", nullptr },
	{ DP_CONTACTID, "ContactID", "5", nullptr },
	{ DP_SMS, "SMS", "12", nullptr },
	{ DP_RELAY, "Relay", nullptr, nullptr },
	{ DP_B212, "Bell212", "212", nullptr },
	{ DP_B201, "Bell201", "201", nullptr,
	  nullptr, 0, -1, -1, DPF_LEASED | DPF_LOOP3 },
	{ DP_B202, "Bell202", "202", nullptr, nullptr, 0, -1, -1, DPF_LEASED },
	{ DP_B208, "Bell208", "208", nullptr,
	  nullptr, 0, -1, -1, DPF_LEASED | DPF_LOOP3 },
	{ DP_FAX, "VFax", nullptr, nullptr },
	{ DP_K56, "K56Flex", "56", nullptr, nullptr, 0, 0x81, 0x81, 0 },
	{ DP_X2, "x2", "57", nullptr, nullptr, 0, -1, -1, 0 },
	{ DP_V8BIS, "V8bis", nullptr, nullptr },
	/* (V.58: V.90 Issue 1, PCM one way and V.34 the other) */
	{ DP_V90, "V90", "90", nullptr,
	  "V.90", 0x09, 0xC, 0xE, DPF_V59_OBJECT },
	{ DP_V91, "V91", "91", nullptr,
	  "V.91", 0x0A, 0xF, 0xF, DPF_V59_OBJECT },
	{ DP_V92, "V92", "92", nullptr,
	  "V.92", 0x0B, 0xC, 0xE, DPF_V59_OBJECT },
	{ DP_VCVM, "VCVM", "150", nullptr },
	{ DP_VARC, "VARC", "152", nullptr },
	{ DP_VARCQ, "VARCQ", "153", nullptr },
	{ DP_VARCP, "VARCP", "154", nullptr },
	{ DP_VWB, "VWB", "200", nullptr, nullptr, 0, -1, -1, DPF_LEASED },
	{ DP_PEP, "PEP", "255", nullptr, "PEP", 0, -1, -1, 0 },
	{ DP_CLEAR, "CLEAR", "64", nullptr },
	{ DP_SINUS, "Sinus", nullptr, nullptr },
	{},	/* the end: id 0 */
};

/* the table of the pumps (dcore.h), up to the entry whose id is 0 */
DpDriver *dp_drivers()
{
	return pump_table;
}

/* see dcore.h */
const DpDriver *dp_driver(u32 id)
{
	for (const DpDriver *d = pump_table; d->id; d++)
		if (static_cast<u32>(d->id) == id)
			return d;
	return nullptr;
}

/* see dcore.h */
bool dp_registered(u32 id)
{
	const DpDriver *d = dp_driver(id);
	return d && d->op;
}

/*
 *    the parameters
 */

/* a pointer as modem_get_param() hands it out */
static intptr_t param_address(const void *p)
{
	return reinterpret_cast<intptr_t>(p);
}

/* parameter name (enum MODEM_PARAMETER_NAMES) as it is now: a rate, the
   host's answer, the address of one of the Modem's objects, an
   S-register, a field of the current country, or a constant; -1 for a
   number that can only be set and for an unknown one */
intptr_t Modem::get_param(u32 name)
{
	const struct homolog_params &c = *homolog_->params;

	switch (name) {
	/* AT+MS's limits */
	case MDMPRM_MIN_RATE:
		return min_rate_;
	case MDMPRM_MAX_RATE:
		/* (an MNP 10 rate shift's cap below it) */
		return rate_cap(max_rate_);

	/* what the host knows of its line */
	case MDMPRM_IODELAY:
		return host_.io_delay(*this);
	case MDMPRM_CODECTYPE: {
		s16 codec = host_.codec_type(*this);
		return codec < 0 ? static_cast<s16>(CODEC_UNKNOWN) : codec;
	}

	/* the Modem's own objects, which the pumps read (and write) in
	   place; the dial buffer is the live one, which the core changes
	   under the call progress pump */
	case MDMPRM_DIALSTR:
		return param_address(dialing_);
	case MDMPRM_DPRUNTIME:
		return param_address(dp_runtime_);
	case MDMPRM_ANALOG:
		return host_.analog_line(*this) ? 1 : 0;
	case MDMPRM_DSPINFO:
		return param_address(&dsp_info_);
	case MDMPRM_VOICEINFO:
		return param_address(&voice_info_);
	case MDMPRM_DP_ADDR:
		return param_address(dp_);
	case MDMPRM_STATS:
		return param_address(&dp_stats_);
	case MDMPRM_VCVM:
		vcvm_refresh();
		return param_address(&vcvm_);
	case MDMPRM_TONES:
		return tones_ ? param_address(tones_) : 0;

	/* the service class, V.92 modem-on-hold */
	case MDMPRM_MODE:
		return mode_;
	case MDMPRM_ADAPTIVE:
		return adaptive_param();
	case MDMPRM_MOH_T1:
		return moh_off_ ? 0 : moh_timer_;
	case MDMPRM_MOH_REQ:
		return moh_req_;
	/* the DTE's retrain or renegotiation, the highest rate to receive
	   at */
	case MDMPRM_LINK_REQ:
		return link_req_;
	case MDMPRM_TEXT:
		return text_pump() ? param_address(&text_) : 0;
	case MDMPRM_VARCZ: {
		/* +VARCZ: 0 none, 1 V.42bis and V.44 as %C, +DS and +DS44
		   allow them, 2 V.ARC's LZ as well */
		u32 level = kept("+VARCZ")[0];
		varcz_.methods = 0;
		if (level >= 1 && cfg_.comp && kept("+DS")[0])
			varcz_.methods |= 1;
		if (level >= 1 && cfg_.comp && kept("+DS44")[0])
			varcz_.methods |= 2;
		if (level >= 2)
			varcz_.methods |= 4;
		varcz_coders(&varcz_);
		return param_address(&varcz_);
	}
	case MDMPRM_VARC_OFFER:
		return varc_offer();
	case MDMPRM_VARC_WIRES:
		return varc_wires() ? 1 : 0;
	case MDMPRM_VARC_ASK: {
		const u32 *v = kept("+VARC");
		return v ? static_cast<intptr_t>(v[0] | v[1] << 17 |
						 v[2] << 24) : 0;
	}
	case MDMPRM_DTE_WAITING:
		return dte_waiting();
	case MDMPRM_V8BIS:
		return v8bis_call() ? 1 | (dsvd_offered() ? 2 : 0) |
			(asvd_offered() ? 4 : 0) : 0;
	case MDMPRM_RELAY:
		if (!relay_channel())
			return 0;
		relay_ = { this, relay_state_cb, relay_read_cb,
			   relay_write_cb };
		return param_address(&relay_);
	case MDMPRM_VOICE:
		if (!has_voice())
			return 0;
		asvd_voice_ = { this, voice_state_cb, voice_mic_cb,
				voice_ear_cb };
		return param_address(&asvd_voice_);
	case MDMPRM_MAX_RX_RATE:
		return rate_cap(max_rx_rate_ ? max_rx_rate_ : max_rate_);
	case MDMPRM_HST_START:
		return hst_bps_;
	case MDMPRM_HST_TURN:
		return hst_turns_;
	case MDMPRM_V34_AUX:
		return sec_channel_;

	/* the settings the S-registers hold */
	case GetDTMFDialSpeed:
		return sreg(SREG_DTMF_DURATION);
	case GetBlindDialPause:
	case GetDialToneWaitTime:
		return sregs_[SREG_DIAL_TONE_WAIT_TIME];
	case GetNoAnswerTimeOut:
		return sreg(SREG_WAIT_CARRIER_AFTER_DIAL);
	case GetDialPauseTime:
		return sregs_[SREG_DIAL_PAUSE_TIME];
	case GetPulseDialingFlag:
		return sregs_[SREG_TONE_OR_PULSE] == 0;

	/* the current country's, as the table has them */
	case GetPulseDialMakeTime:
		return c.PulseDialMakeTime;
	case GetPulseDialBreakTime:
		return c.PulseDialBreakTime;
	case GetPulseDialDigitPattern:
		return c.PulseDialDigitPattern;
	case GetPulseBetweenDigitsInterval:
		return c.PulseBetweenDigitsInterval;
	case GetDTMFHighToneLevel:
		return c.DTMFHighToneLevel;
	case GetDTMFHighAndLowToneLevelDifference:
		return c.DTMFHighAndLowToneLevelDifference;
	case GetDialModifierValidation:
		return c.DialModifierValidation;
	case GetABCDDialingPermittedFlag:
		return c.ABCDDialingPermittedFlag;
	case GetComaPauseDurationLimit:
		return c.ComaPauseDurationLimit;
	case GetCallingToneFlag:
		return c.CallingToneFlag;
	case GetHookFlashTime:
		return c.HookFlashTime;
	case GetTransmitLevel:
		return c.TransmitLevel;
	case GetDialToneValidationTime:
		return c.DialToneValidationTime;
	case GetDialToneCallProgressFilterIndex:
		return c.DialToneCallProgressFilterIndex;
	case GetDialToneDetectionThreshold:
		return c.DialToneDetectionThreshold;
	case GetMinBusyCadenceOnTime:
		return c.MinBusyCadenceOnTime;
	case GetMaxBusyCadenceOnTime:
		return c.MaxBusyCadenceOnTime;
	case GetMinBusyCadenceOffTime:
		return c.MinBusyCadenceOffTime;
	case GetMaxBusyCadenceOffTime:
		return c.MaxBusyCadenceOffTime;
	case GetBusyDetectionCyclesNumber:
		return c.BusyDetectionCyclesNumber;
	case GetBusyToneCallProgressFilterIndex:
		return c.BusyToneCallProgressFilterIndex;
	case GetMinRingbackCadenceOnTime:
		return c.MinRingbackCadenceOnTime;
	case GetMaxRingbackCadenceOnTime:
		return c.MaxRingbackCadenceOnTime;
	case GetRingbackDetectionCyclesNumber:
		return c.RingbackDetectionCyclesNumber;
	case GetCallProgressSamplesBufferLength:
		return c.CallProgressSamplesBufferLength;
	case MustNoiseFilterBeApplied:
		return c.MustNoiseFilterBeApplied;

	/* no automode of the pumps' own; and what the country table has
	   no data for (Smart Link's call progress asks, and wants 0) */
	case MDMPRM_AUTOMODE:
	case GetBusyToneDiffTime:
	case GetPulseAndToneDialInSameDialStringPermittedFlag:
	case GetMinRingbackCadenceOffTime:
	case GetMaxRingbackCadenceOffTime:
	case GetRingbackToneCallProgressFilterIndex:
	case GetMinCongestionCadenceOnTime:
	case GetMaxCongestionCadenceOnTime:
	case GetCongestionDetectionCyclesNumber:
	case GetMinCongestionCadenceOffTime:
	case GetMaxCongestionCadenceOffTime:
	case GetCongestionToneCallProgressFilterIndex:
	case GetAdditAttenToBeepgenVoice:
	case GetDialToneFilterSubindex:
	case GetBusyToneLooseDetectionEnabled:
		return 0;

	default:
		return -1;
	}
}

/* parameter name set to val by a pump: the rates it runs at, the pump
   to change to, a modem-on-hold request taken, or something for the
   host (the line's delay, the hook, a pulse); 0 (the host's result for
   the hook and the pulse), -1 for a number that cannot be set */
s32 Modem::set_param(u32 name, s32 val)
{
	switch (name) {
	case MDMPRM_NONE:
		return 0;
	case MDMPRM_RX_RATE:
		rx_rate_ = static_cast<u32>(val);
		rate_sets_++;
		rate_history(tx_rate_, rx_rate_);
		return 0;
	case MDMPRM_TX_RATE:
		tx_rate_ = static_cast<u32>(val);
		rate_sets_++;
		rate_history(tx_rate_, rx_rate_);
		return 0;
	case MDMPRM_DP_REQUESTED:
		/* change_dp() takes it when the pump says DPSTAT_CHANGEDP */
		dp_requested_ = static_cast<u32>(val);
		return 0;
	case MDMPRM_UPDATE_DELAY:
		host_.update_delay(*this, val);
		return 0;
	case MDMPRM_MOH_REQ:
		moh_req_ = val;
		return 0;
	case MDMPRM_V8BIS:
		/* V.8 bis chose DSVD (2), ASVD (3) or data (1) */
		svd_ = val == 2;
		if (svd_)
			logf("V.8 bis: DSVD (V.70)\n");
		else if (val == 3)
			logf("V.8 bis: ASVD (V.61)\n");
		return 0;
	case MDMPRM_LINK_REQ:
		/* taken: counted, not to be told the DTE (V.80) */
		if (!val && link_req_ == 1)
			dte_rt_++;
		else if (!val && link_req_ == 2)
			dte_rn_++;
		link_req_ = val;
		return 0;
	case MDMPRM_HOOK_ON:
		/* straight to the host: the Modem's hook state stays */
		return host_.set_hook(*this,
				      val ? MODEM_HOOK_ON : MODEM_HOOK_OFF);
	case MDMPRM_PULSE_DIAL:
		return host_.pulse_dial(*this, val);
	case MDMPRM_PULSE_HOOK:
		return host_.pulse_hook(*this, val != 0);
	case MDMPRM_PULSE_DIALLING:
		host_.pulse_dialling(*this, val != 0);
		return 0;
	case MDMPRM_DIAL_DONE:
		/* ATM3: the speaker on after the dialling */
		if (sregs_[SREG_SPEAKER_CONTROL] == 3 && caller_)
			set_speaker(sregs_[SREG_SPEAKER_VOLUME]);
		return 0;
	default:
		return -1;
	}
}

} // namespace dcore

using dcore::DpDriver;
using dcore::Modem;

extern "C" {

/*
 *    modem_dp.h
 */

/* n units of nbits bits for the pump's transmitter, from the link */
int modem_get_bits(struct modem *m, int nbits, u8 *buf, int n)
{
	return Modem::of(m)->get_bits(nbits, buf, n);
}

/* n units of nbits bits from the pump's receiver, to the link */
int modem_put_bits(struct modem *m, int nbits, u8 *buf, int n)
{
	return Modem::of(m)->put_bits(nbits, buf, n);
}

/* op serves pump id from now on, if the table has id and nobody
   serves it yet: 0, else -1 and nothing changes */
int modem_dp_register(enum DP_ID id, struct dp_operations *op)
{
	for (DpDriver *d = dcore::dp_drivers(); d->id; d++)
		if (d->id == id && !d->op) {
			d->op = op;
			return 0;
		}
	return -1;
}

/* nobody serves pump id any more, whoever registered it */
void modem_dp_deregister(enum DP_ID id, struct dp_operations *)
{
	for (DpDriver *d = dcore::dp_drivers(); d->id; d++)
		if (d->id == id)
			d->op = nullptr;
}

/*
 *    modem_param.h, and the S-registers of modem_defs.h
 */

/* a parameter (Modem::get_param()) */
intptr_t modem_get_param(struct modem *m, unsigned param)
{
	return Modem::of(m)->get_param(param);
}

/* sets a parameter (Modem::set_param()) */
long modem_set_param(struct modem *m, unsigned name, int val)
{
	return Modem::of(m)->set_param(name, val);
}

/* S-register sreg_param, 0 to 255; -1 if there is none */
long modem_get_sreg_param(struct modem *m, unsigned sreg_param)
{
	return Modem::of(m)->sreg(sreg_param);
}

/* S-register num, 0 to 255; -1 if there is none */
int modem_get_sreg(struct modem *m, unsigned int num)
{
	return Modem::of(m)->sreg(num);
}

/* the low 8 bits of val into S-register num: 0, or -1 if there is
   none */
int modem_set_sreg(struct modem *m, unsigned int num, int val)
{
	return Modem::of(m)->set_sreg(num, val);
}

/*
 *    dsplibs.h: the DTE's characters
 */

/* up to n characters to the DTE: how many it took */
int modem_send_to_tty(struct modem *m, const char *buf, int n)
{
	return Modem::of(m)->send_to_dte(buf, n);
}

/* up to n of the DTE's waiting characters: how many (0: none) */
int modem_recv_from_tty(struct modem *m, char *buf, int n)
{
	return Modem::of(m)->recv_from_dte(buf, n);
}

/*
 *    dsplibs.h: the C library under the names the binary library knows;
 *    each does what the function without sysdep_ does
 */

/* malloc() */
void *sysdep_malloc(unsigned int size)
{
	return malloc(size);
}

/* free() */
void sysdep_free(void *mem)
{
	free(mem);
}

/* strlen() */
size_t sysdep_strlen(const char *s)
{
	return strlen(s);
}

/* strcpy() */
char *sysdep_strcpy(char *d, const char *s)
{
	return strcpy(d, s);
}

/* strcat() */
char *sysdep_strcat(char *d, const char *s)
{
	return strcat(d, s);
}

/* strcmp() */
int sysdep_strcmp(const char *s1, const char *s2)
{
	return strcmp(s1, s2);
}

/* strstr(), with C's result that is not const */
char *sysdep_strstr(const char *s1, const char *s2)
{
	return const_cast<char *>(strstr(s1, s2));
}

/* memset() */
void *sysdep_memset(void *d, int c, size_t l)
{
	return memset(d, c, l);
}

/* memcpy() */
void *sysdep_memcpy(void *d, const void *s, size_t l)
{
	return memcpy(d, s, l);
}

/* memchr(), with C's result that is not const */
void *sysdep_memchr(const void *s, int c, size_t l)
{
	return const_cast<void *>(memchr(s, c, l));
}

/* vsnprintf() */
int sysdep_vsnprintf(char *str, unsigned size, const char *format,
		     va_list ap)
{
	return vsnprintf(str, size, format, ap);
}

/* sprintf() for Smart Link's original library (its T.30 frame names):
   the caller sized buf, and gives no size (vsnprintf() without a bound,
   as Apple's SDK has vsprintf() deprecated) */
int sysdep_sprintf(char *buf, const char *fmt, ...)
{
	va_list ap;
	int len;
	va_start(ap, fmt);
	len = vsnprintf(buf, INT_MAX, fmt, ap);
	va_end(ap);
	return len;
}

} // extern "C"
