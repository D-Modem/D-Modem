/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dmodem_faxgw.cpp - the fax gateway of the library (dmodem.h): the
 *                     T.38 gateway (dsp/t38_gateway.cpp) with its packets
 *                     in UDPTL (dsp/t38.cpp), or as IFP packets for a
 *                     program with UDPTL of its own
 *
 */

#include <cstring>
#include <new>

#include "dm_types.h"
#include "dmodem.h"
#include "dmodem_g711.h"
#include "t38.h"
#include "t38_gateway.h"

using namespace dsp;

/* a gateway and its T.38 transport */
struct dmodem_faxgw {
	T38Gw *gw;
	enum dmodem_law law;
	s32 t38_version, t38_ifp;
	s32 t38_max_datagram;
	UdptlTx tx;
	UdptlRx rx;
	void (*t38_send)(void *ctx, const unsigned char *pkt, s32 len);
	void *t38_ctx;
};

/* an IFP packet of the gateway's: in UDPTL (or as it is, with t38_ifp)
   to t38_send */
static void gw_t38_tx(void *ctx, const struct t38_ifp *p)
{
	struct dmodem_faxgw *g = static_cast<dmodem_faxgw *>(ctx);
	unsigned char ifp[UDPTL_IFP_MAX], pkt[UDPTL_IFP_MAX * 2];
	s16 n = static_cast<s16>(t38_ifp_encode(p, g->t38_version, ifp,
						sizeof(ifp)));
	s16 max = g->t38_max_datagram < static_cast<s32>(sizeof(pkt)) ?
		static_cast<s16>(g->t38_max_datagram) :
		static_cast<s16>(sizeof(pkt));
	if (n < 0)
		return;
	if (g->t38_ifp) {
		if (g->t38_send)
			g->t38_send(g->t38_ctx, ifp, n);
		return;
	}
	s32 m = g->tx.packet(ifp, n, pkt, max);
	if (m > 0 && g->t38_send)
		g->t38_send(g->t38_ctx, pkt, m);
}

/* an IFP packet out of UDPTL, to the gateway (len 0: one lost) */
static void gw_ifp_in(void *ctx, const unsigned char *ifp, s16 len, u16 seq)
{
	struct dmodem_faxgw *g = static_cast<dmodem_faxgw *>(ctx);
	struct t38_ifp p;
	(void)seq;
	if (!len)
		t38gw_lost(g->gw);
	else if (!t38_ifp_decode(&p, g->t38_version, ifp, len))
		t38gw_rx(g->gw, &p);
}

/* a gateway as cfg says; NULL if there is no memory */
struct dmodem_faxgw *dmodem_faxgw_create(const struct dmodem_faxgw_config *cfg)
{
	struct dmodem_faxgw *g = new (std::nothrow) dmodem_faxgw();
	struct t38gw_config c;

	if (!g)
		return nullptr;
	memset(&c, 0, sizeof(c));
	g->law = cfg->law;
	g->t38_version = cfg->t38_version;
	g->t38_ifp = cfg->t38_ifp;
	g->t38_max_datagram = cfg->t38_max_datagram > 0 ?
		cfg->t38_max_datagram : 400;
	if (g->t38_max_datagram < 32)
		g->t38_max_datagram = 32;
	g->tx.init(cfg->t38_ec == DMODEM_T38_EC_REDUNDANCY ?
		   T38_EC_REDUNDANCY : T38_EC_NONE,
		   cfg->t38_redundancy > 0 ? cfg->t38_redundancy : 3);
	g->rx.init();
	g->t38_send = cfg->t38_send;
	g->t38_ctx = cfg->t38_ctx;
	c.srate = 8000;
	c.t38_tx = gw_t38_tx;
	c.ctx = g;
	/* (room for the IFP and UDPTL headers) */
	c.t38_max_data = g->t38_max_datagram - (g->t38_ifp ? 12 : 16);
	/* with redundancy, a datagram also holds the earlier packets: an
	   IFP packet of the datagram's share only.  A relay (Asterisk)
	   that sends our packets on with redundancy drops a bigger one */
	if (!g->t38_ifp && cfg->t38_ec == DMODEM_T38_EC_REDUNDANCY) {
		s32 n = cfg->t38_redundancy > 0 ? cfg->t38_redundancy : 3;
		s32 share = (g->t38_max_datagram - 16) / (n + 1) - 12;
		if (share < c.t38_max_data)
			c.t38_max_data = share > 16 ? share : 16;
	}
	c.no_ecm = cfg->no_ecm ? 1 : 0;
	c.max_bps = cfg->max_bps;
	g->gw = t38gw_create(&c);
	if (!g->gw) {
		delete g;
		return nullptr;
	}
	return g;
}

/* n samples of the audio leg through the gateway */
void dmodem_faxgw_process(struct dmodem_faxgw *g, const s16 *in, s16 *out,
			  s32 n)
{
	t38gw_audio(g->gw, in, out, n);
}

/* G.711 octets of the audio leg through the gateway, 160 at a time */
void dmodem_faxgw_process_g711(struct dmodem_faxgw *g,
			       const unsigned char *in, unsigned char *out,
			       s32 n)
{
	auto process = [g](const s16 *li, s16 *lo, s16 k) {
		t38gw_audio(g->gw, li, lo, k);
	};
	dmodem_g711_blocks(g->law == DMODEM_LAW_ALAW, in, out, n, process);
}

/* a packet from the T.38 leg: UDPTL, or (t38_ifp) an IFP packet */
void dmodem_faxgw_t38_rx(struct dmodem_faxgw *g, const unsigned char *pkt,
			 s32 len)
{
	if (g->t38_ifp)
		gw_ifp_in(g, pkt, static_cast<s16>(len), 0);
	else
		g->rx.packet(pkt, len, gw_ifp_in, g);
}

/* the gateway's status, as the library has it */
void dmodem_faxgw_status(struct dmodem_faxgw *g, struct dmodem_faxgw_status *s)
{
	struct t38gw_status t;
	t38gw_get_status(g->gw, &t);
	memset(s, 0, sizeof(*s));
	s->fax = t.fax;
	s->done = t.done;
	s->pages = t.pages;
	s->bps = t.bps;
	s->ecm = t.ecm;
	s->audio_sends = t.audio_sends;
	memcpy(s->audio_ident, t.audio_ident, sizeof(s->audio_ident));
	memcpy(s->t38_ident, t.t38_ident, sizeof(s->t38_ident));
	s->underruns = t.underruns;
}

/* free the gateway */
void dmodem_faxgw_destroy(struct dmodem_faxgw *g)
{
	if (!g)
		return;
	t38gw_free(g->gw);
	delete g;
}
