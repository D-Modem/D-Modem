/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    t38_gateway.h - a T.38 gateway (T.38 clause 6, "emitting and
 *                    receiving gateway"): a fax machine on the audio of
 *                    one call leg, a T.38 end on the other leg
 *
 *    The gateway demodulates what the fax machine sends on the audio
 *    (CNG, CED, the V.21 frames, the TCF, the pages and the ECM frames on
 *    V.27ter, V.29 and V.17) and sends it as IFP packets.  It modulates
 *    the IFP packets that come from the T.38 end and sends them on the
 *    audio.  It does not make a fax machine of its own: the two ends do
 *    T.30 between them.
 *
 *    The gateway reads the T.30 frames that go through it.  In the DIS
 *    and the DTC it removes the V.8 bit (no V.34 across T.38), and with
 *    no_ecm the error correction bit too.  From the DCS it knows which
 *    side sends the pages, at which rate, and with or without ECM.
 *
 */

#ifndef DSP_T38_GATEWAY_H
#define DSP_T38_GATEWAY_H

#include "dm_types.h"
#include "t38.h"

namespace dsp {

struct t38gw_config {
	s32 srate;              /* the audio's samples per second (8000) */
	/* each IFP packet for the T.38 end, when it is due */
	void (*t38_tx)(void *ctx, const struct t38_ifp *p);
	void *ctx;
	s32 t38_max_data;       /* data octets in a packet (0: 300) */
	s16 no_ecm;             /* remove ECM from the DIS and the DTC */
	s32 max_bps;            /* remove the faster modems from the DIS
				   and the DTC: 9600 V.29 and V.27ter,
				   4800 V.27ter (0: no limit) */
};

struct t38gw_status {
	s16 fax;                /* a V.21 frame went through */
	s16 done;               /* a DCN went through */
	s16 pages;              /* pages that the receiver confirmed */
	s32 bps;                /* the rate of the last DCS (0: none) */
	s16 ecm;                /* that DCS has ECM */
	s16 audio_sends;        /* the fax machine on the audio sent it */
	char audio_ident[21];   /* its TSI or CSI */
	char t38_ident[21];     /* the T.38 end's TSI or CSI */
	s32 underruns;          /* T.4 bits that came too late (the audio
				   got zeros for them) */
};

struct T38Gw;

/* a gateway for one call (cfg is copied); NULL if there is no memory */
T38Gw *t38gw_create(const struct t38gw_config *cfg);
/* free it */
void t38gw_free(T38Gw *g);
/* n samples of the audio in and n out (16 bit linear): the time also
   goes by, and the IFP packets that are due go to t38_tx */
void t38gw_audio(T38Gw *g, const s16 *in, s16 *out, s32 n);
/* an IFP packet that came from the T.38 end */
void t38gw_rx(T38Gw *g, const struct t38_ifp *p);
/* an IFP packet that was lost (UDPTL did not get it back) */
void t38gw_lost(T38Gw *g);
/* how the call goes */
void t38gw_get_status(T38Gw *g, struct t38gw_status *s);

} // namespace dsp

#endif
