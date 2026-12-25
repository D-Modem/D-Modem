/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    modem_param.h - the parameters a data pump reads from or gives to
 *                    the modem core, by number: rates, the line, the dial
 *                    string, the call's shared objects, the country's
 *                    dialling and call progress settings, modem-on-hold
 *
 *    Smart Link's library passes the numbers 1 to 62 as they are, so the
 *    whole list keeps its order and each value is written out.  The names
 *    from 17 to 62 are the library's own, mixed case and all.  From 63
 *    on the numbers are D-Modem's.
 *
 *    A pointer comes back from modem_get_param() as an intptr_t: the
 *    library's long on i386 and x86_64 Linux, where the two are the same
 *    size, and wide enough on 64 bit Windows, where a long is 32 bits.
 *
 */

#ifndef DSP_MODEM_PARAM_H
#define DSP_MODEM_PARAM_H

#include <stdint.h>

#include "dm_types.h"

#ifdef __cplusplus
extern "C" {
#endif

struct modem;

enum MODEM_PARAMETER_NAMES {
	MDMPRM_NONE         = 0,   /* set: nothing */
	MDMPRM_RX_RATE      = 1,   /* set: the receive rate, bit/s */
	MDMPRM_TX_RATE      = 2,   /* set: the transmit rate, bit/s */
	MDMPRM_MIN_RATE     = 3,   /* AT+MS's lowest rate, bit/s */
	MDMPRM_MAX_RATE     = 4,   /* AT+MS's highest rate, bit/s */
	MDMPRM_IODELAY      = 5,   /* the host's delay from its output back
				      to its input, samples */
	MDMPRM_CODECTYPE    = 6,   /* enum codec_types */
	MDMPRM_DIALSTR      = 7,   /* the string to dial (const char *) */
	MDMPRM_AUTOMODE     = 8,   /* 0 */
	MDMPRM_DP_REQUESTED = 9,   /* set: the DP_ID that DPSTAT_CHANGEDP
				      asks for, 0 for the core's choice */
	MDMPRM_DPRUNTIME    = 10,  /* the call's dp_runtime_create() */
	MDMPRM_DSPINFO      = 11,  /* struct dsp_info *, never NULL */
	MDMPRM_VOICEINFO    = 12,  /* struct voice_info * */
	MDMPRM_UPDATE_DELAY = 13,  /* set: a change of the line's delay,
				      samples */
	MDMPRM_DP_ADDR      = 14,  /* the current struct dp * */
	MDMPRM_HOOK_ON      = 15,  /* set: on hook (not 0) or off (0) */
	MDMPRM_PULSE_DIAL   = 16,  /* set: a digit to pulse dial */

	/* the country's dialling and call progress settings, or the
	   S-register that holds one */
	GetPulseDialMakeTime                            = 17,
	GetPulseDialBreakTime                           = 18,
	GetPulseDialDigitPattern                        = 19,
	GetDTMFHighToneLevel                            = 20,
	GetDTMFDialSpeed                                = 21,
	GetMinBusyCadenceOnTime                         = 22,
	GetMaxBusyCadenceOnTime                         = 23,
	GetBusyDetectionCyclesNumber                    = 24,
	GetMinBusyCadenceOffTime                        = 25,
	GetMaxBusyCadenceOffTime                        = 26,
	GetCallingToneFlag                              = 27,
	GetHookFlashTime                                = 28,
	GetBlindDialPause                               = 29,
	GetNoAnswerTimeOut                              = 30,
	GetDialPauseTime                                = 31,
	GetTransmitLevel                                = 32,
	GetDialModifierValidation                       = 33,
	GetDialToneValidationTime                       = 34,
	GetBusyToneDiffTime                             = 35,
	GetDTMFHighAndLowToneLevelDifference            = 36,
	GetPulseDialingFlag                             = 37,
	GetDialToneCallProgressFilterIndex              = 38,
	GetDialToneDetectionThreshold                   = 39,
	GetABCDDialingPermittedFlag                     = 40,
	GetComaPauseDurationLimit                       = 41,
	GetPulseAndToneDialInSameDialStringPermittedFlag = 42,
	GetBusyToneCallProgressFilterIndex              = 43,
	GetPulseBetweenDigitsInterval                   = 44,
	GetDialToneWaitTime                             = 45,
	GetMinRingbackCadenceOnTime                     = 46,
	GetMaxRingbackCadenceOnTime                     = 47,
	GetRingbackDetectionCyclesNumber                = 48,
	GetMinRingbackCadenceOffTime                    = 49,
	GetMaxRingbackCadenceOffTime                    = 50,
	GetRingbackToneCallProgressFilterIndex          = 51,
	GetMinCongestionCadenceOnTime                   = 52,
	GetMaxCongestionCadenceOnTime                   = 53,
	GetCongestionDetectionCyclesNumber              = 54,
	GetMinCongestionCadenceOffTime                  = 55,
	GetMaxCongestionCadenceOffTime                  = 56,
	GetCongestionToneCallProgressFilterIndex        = 57,
	GetCallProgressSamplesBufferLength              = 58,
	MustNoiseFilterBeApplied                        = 59,
	GetAdditAttenToBeepgenVoice                     = 60,
	GetDialToneFilterSubindex                       = 61,
	GetBusyToneLooseDetectionEnabled                = 62,

	/* D-Modem's own */
	MDMPRM_MODE         = 63,  /* the enum MODEM_MODE */
	MDMPRM_MOH_T1       = 64,  /* the modem-on-hold time the DTE allows,
				      as V.92's Table 33 codes it; 0: none */
	MDMPRM_MOH_REQ      = 65,  /* the DTE asks for modem-on-hold (> 0);
				      the pump sets it back to 0 as it
				      takes the request (V.92 9.10) */
	MDMPRM_STATS        = 66,  /* the call's struct dp_stats *; -1 or 0
				      from a core that has none */
	MDMPRM_VCVM         = 67,  /* the struct dp_vcvm *; -1 or 0 from a
				      core that has none */
	MDMPRM_PULSE_HOOK   = 68,  /* set: pulse dialling's break (1: the line
				      open, on hook) or make (0) */
	MDMPRM_TONES        = 69,  /* the country's const tones::Country *
				      (tones.h: its busy and congestion
				      tones); -1 or 0 if none */
	MDMPRM_ADAPTIVE     = 70,  /* answering, the call's data or fax
				      found out (+FAA): 0 not; 1 a fax
				      caller to be told (DPSTAT_FAX: its V.8
				      CM, or silence through the whole
				      automode chain) */
	MDMPRM_PULSE_DIALLING = 71, /* set: pulse dialling begins (1, at
				      its first digit) or is over (0: the
				      dial string's end, a ';' or a 'T') */
	MDMPRM_LINK_REQ     = 72,  /* the DTE asks for a retrain (1) or a
				      rate renegotiation (2) in data mode
				      (V.80's <EM><rtn>, <EM><rrn>; ATO1,
				      ATO3); the pump sets it back to 0 as
				      it takes the request */
	MDMPRM_MAX_RX_RATE  = 73,  /* the highest rate to receive at, bit/s
				      (MDMPRM_MAX_RATE: to send at); -1
				      from a core that has none */
	MDMPRM_TEXT         = 74,  /* the struct dp_text * while a text
				      telephone pump (DP_V18, DP_BAUDOT,
				      DP_EDT, DP_*TXT) is +MS's, else 0; -1 from a
				      core that has none */
	MDMPRM_RELAY        = 75,  /* the struct dp_relay * while the call
				      is relayed (DP_RELAY), else 0; -1
				      from a core that has none */
	MDMPRM_V8BIS        = 76,  /* bit 0: the call starts with V.8 bis
				      (+A8E's <v8b>, DP_V8BIS), bit 1:
				      offering V.70's DSVD (+DSVD), bit 2:
				      offering V.61's ASVD (+ASVD), else
				      0; -1 from a core that has none.
				      Set: what V.8 bis chose, 1 data, 2
				      DSVD (V.76's link), 3 ASVD (DP_V61) */
	MDMPRM_VOICE        = 77,  /* the struct dp_voice * of the call's
				      voice path (V.61's speech), 0 when
				      it has none; -1 from a core that has
				      none */
	MDMPRM_HST_START    = 78,  /* HST's forward rate (bit/s) that the
				      link agreed in XID at 2400 bit/s
				      before the call changed to DP_HST,
				      else 0; -1 from a core that has
				      none */
	MDMPRM_HST_TURN     = 79,  /* how many times HST's link has turned
				      the channels around in the call:
				      the pump turns at each new one (0
				      or -1: never) */
	MDMPRM_DIAL_DONE    = 80,  /* set: call progress has dialled the
				      whole number (the dial string's end;
				      not a ';'): ATM3's speaker on */
	MDMPRM_V34_AUX      = 81,  /* 1: ask for V.34's auxiliary
				      channel in MP (ZyXEL's AT*S1, the
				      secondary channel); 0: do not */
	MDMPRM_VARCZ        = 82,  /* the struct dp_varcz * of a V.ARC
				      call's compression; -1 or 0 from a
				      core that has none */
	MDMPRM_VARC_OFFER   = 83,  /* the V.ARC mode that V.8 bis and V.8
				      offer (DP_VARC, DP_VARCQ, DP_VARCP):
				      the one +MS names, else +VARCBIS's;
				      0 for none, -1 from a core that has
				      none */
	MDMPRM_DTE_WAITING  = 84,  /* get: the DTE's characters that wait
				      for the line (a pump can take that
				      many start-stop characters of bits
				      in one modem_get_bits()); -1 from a
				      core that does not know */
	MDMPRM_VARC_WIRES   = 85,  /* 1: V.ARC's block in V.8 bis and V.8
				      tells one pair of wires (+MS=VARC2W,
				      VARCQ2W, VARCP2W, or +VARCBIS's
				      <wires>); 0 not; -1 from a core that
				      has none */
	MDMPRM_VARC_ASK     = 86,  /* what a V.ARC call asks the far end
				      to send with (+VARC): the baud, the
				      code (percent) << 17 and the bits a
				      symbol << 24; 0 for none, -1 from a
				      core that has none */
	MDMPRM_ANALOG       = 87,  /* 1: the line is an analogue one
				      (Host::analog_line()), 0: a digital
				      one (SIP, ISDN) */
	MDMPRM_QUIRKS       = 88,  /* the quirks of the line's equipment
				      that the pumps work around
				      (+QRK, DMODEM_QUIRKS): a set of
				      MODEM_QUIRK_* bits; -1 from a core
				      that has none */
};

/*
 *    From the core
 */

/* parameter param (a pointer cast to intptr_t for those that are one);
   -1 for one the core does not give */
intptr_t modem_get_param(struct modem *m, unsigned param);
/* sets parameter name to val: 0, or -1 for one that cannot be set
   (MDMPRM_HOOK_ON, MDMPRM_PULSE_DIAL, MDMPRM_PULSE_HOOK and
   MDMPRM_PULSE_DIALLING: the host's result) */
long modem_set_param(struct modem *m, unsigned name, s32 val);

#ifdef __cplusplus
}
#endif

#endif /* DSP_MODEM_PARAM_H */
