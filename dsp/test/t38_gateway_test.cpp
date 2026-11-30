/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    t38_gateway_test.cpp - the T.38 gateway between our T.30 machine on
 *    audio (G.711 with noise) and our T.30 machine on T.38 (UDPTL, a
 *    20 ms tick late): the document goes through each way, with ECM and
 *    without, at several rates; the gateway's changes to the DIS
 *
 *    DSP_DEBUG=<level>   the log
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <deque>
#include <string>
#include <vector>

#include "dsp.h"
#include "fax_util.h"
#include "t30.h"
#include "t38.h"
#include "t38_gateway.h"

using namespace dsp;

typedef std::vector<unsigned char> Bytes;

struct GwCase {
	bool audio_sends;       /* the machine on the audio sends */
	bool ecm;
	int bps;
	int version;            /* T38FaxVersion */
	int lose;               /* every lose'th UDPTL packet lost (0:
				   none), both ways; redundancy 3 */
	double snr;             /* dB on the audio, 0: no noise */
};

/* c, for the test's name */
static void PrintTo(const GwCase &c, std::ostream *os)
{
	*os << (c.audio_sends ? "audio sends " : "T.38 sends ")
	    << (c.ecm ? "ecm " : "") << c.bps << " v" << c.version
	    << " lose " << c.lose << " snr " << c.snr;
}

struct Doc {
	TiffIn in;
	TiffOut out;
};

/* the sender's next page: read_page's result */
static s16 doc_next(void *ctx, T4Page *p)
{
	return static_cast<Doc *>(ctx)->in.read_page(p);
}

/* a page received, into the receiver's TIFF */
static void doc_received(void *ctx, T4Page *p)
{
	static_cast<Doc *>(ctx)->out.write_page(p);
}

/* one end of the T.38 leg: its UDPTL each way, the packets to the
   other end */
struct Leg {
	int version, lose, sent;
	UdptlTx tx;
	UdptlRx rx;
	std::deque<Bytes> *line;
	T30 *t30 = nullptr;     /* the T.38 machine, or */
	T38Gw *gw = nullptr;    /* the gateway */
	std::vector<struct t38_ifp> *log = nullptr;     /* what it sent */
};

/* an IFP packet of the leg's end: in UDPTL onto the line (unless it is
   one of those lost) */
static void leg_tx(void *ctx, const struct t38_ifp *p)
{
	Leg *l = static_cast<Leg *>(ctx);
	unsigned char ifp[UDPTL_IFP_MAX], pkt[1500];
	int n = t38_ifp_encode(p, l->version, ifp, sizeof(ifp)), m;
	ASSERT_GT(n, 0);
	if (l->log) {
		struct t38_ifp q = *p;
		for (int k = 0; k < q.nfields; k++)
			q.field[k].data = nullptr;
		l->log->push_back(q);
	}
	m = l->tx.packet(ifp, n, pkt, sizeof(pkt));
	ASSERT_GT(m, 0);
	if (l->lose && ++l->sent % l->lose == 0)
		return;
	l->line->push_back(Bytes(pkt, pkt + m));
}

/* an IFP packet off the line, to the leg's end */
static void leg_rx(void *ctx, const unsigned char *ifp, s16 len, u16)
{
	Leg *l = static_cast<Leg *>(ctx);
	struct t38_ifp p;
	if (!len) {
		if (l->t30)
			t30_t38_lost(l->t30);
		else
			t38gw_lost(l->gw);
		return;
	}
	ASSERT_EQ(t38_ifp_decode(&p, l->version, ifp, len), 0);
	if (l->t30)
		t30_t38_rx(l->t30, &p);
	else
		t38gw_rx(l->gw, &p);
}

/* the T.38 machine's ctx: its document and its leg */
struct T38End {
	Doc *doc;
	Leg *leg;
};

/* the T.38 machine's next page */
static s16 end_next(void *ctx, T4Page *p)
{
	return doc_next(static_cast<T38End *>(ctx)->doc, p);
}

/* a page the T.38 machine received */
static void end_received(void *ctx, T4Page *p)
{
	doc_received(static_cast<T38End *>(ctx)->doc, p);
}

/* an IFP packet of the T.38 machine, onto its leg */
static void end_tx(void *ctx, const struct t38_ifp *p)
{
	leg_tx(static_cast<T38End *>(ctx)->leg, p);
}

/* the document of call gc from one machine to the other through the
   gateway (no_ecm and max_bps its configuration; 10 minutes at most):
   both OK with its 2 pages, the same, at rate bps, with ECM or not;
   the gateway saw the DCS's rate, the pages, the idents and the DCN */
static void call(const GwCase &gc, s16 no_ecm, s32 max_bps, int bps,
		 bool ecm)
{
	std::string in = fax_file("in.tif"), out = fax_file("out.tif");
	std::deque<Bytes> to_t38, to_gw;
	Leg lt, lg;
	Doc tx, rx;
	struct t30_config c = {};
	struct t30_status sa = {}, st = {};
	struct t38gw_status gs = {};
	struct t38gw_config gc_ = {};
	short line_in[160] = { 0 }, line_out[160] = { 0 }, oa[160], og[160];
	double sigma = gc.snr ? 3000 / pow(10, gc.snr / 20) : 0;
	long n;

	if (getenv("DSP_DEBUG"))
		dsplibs_debug_level = atoi(getenv("DSP_DEBUG"));
	ASSERT_TRUE(write_test_doc(in, true));
	ASSERT_EQ(tx.in.open(in.c_str()), 0);
	ASSERT_EQ(rx.out.open(out.c_str()), 0);
	for (Leg *l : { &lt, &lg }) {
		l->version = gc.version;
		l->lose = gc.lose;
		l->sent = 0;
		l->tx.init(T38_EC_REDUNDANCY, 3);
		l->rx.init();
	}
	lt.line = &to_gw;
	lg.line = &to_t38;
	std::vector<struct t38_ifp> sent;
	lg.log = &sent;

	gc_.srate = 8000;
	gc_.t38_tx = leg_tx;
	gc_.ctx = &lg;
	gc_.no_ecm = no_ecm;
	gc_.max_bps = max_bps;
	lg.gw = t38gw_create(&gc_);
	ASSERT_TRUE(lg.gw);

	c.srate = 8000;
	c.max_bps = gc.bps;
	c.ecm = gc.ecm;
	/* the machine on the audio */
	c.sending = gc.audio_sends;
	c.ident = "+1 555 0100";
	c.next_page = gc.audio_sends ? doc_next : NULL;
	c.page_received = gc.audio_sends ? NULL : doc_received;
	c.ctx = gc.audio_sends ? &tx : &rx;
	T30 *a = t30_create(&c);
	/* the machine on T.38 */
	c.sending = !gc.audio_sends;
	c.ident = "+1 555 0199";
	T38End te = { gc.audio_sends ? &rx : &tx, &lt };
	c.next_page = gc.audio_sends ? NULL : end_next;
	c.page_received = gc.audio_sends ? end_received : NULL;
	c.ctx = &te;
	c.t38 = 1;
	c.t38_tx = end_tx;
	T30 *t = t30_create(&c);
	ASSERT_TRUE(a && t);
	lt.t30 = t;

	for (n = 0; n < 8000L * 600; n += 160) {
		std::deque<Bytes> pg, pt;
		pg.swap(to_gw);
		pt.swap(to_t38);
		for (const Bytes &p : pg)
			lg.rx.packet(p.data(), (int)p.size(), leg_rx, &lg);
		for (const Bytes &p : pt)
			lt.rx.packet(p.data(), (int)p.size(), leg_rx, &lt);
		t30_process(a, line_in, oa, 160);
		t38gw_audio(lg.gw, line_out, og, 160);
		for (int i = 0; i < 160; i++) {
			line_out[i] = g711_ulaw((short)(oa[i] + sigma * gauss()));
			line_in[i] = g711_ulaw((short)(og[i] + sigma * gauss()));
		}
		t30_t38_time(t, 160);
		t30_get_status(a, &sa);
		t30_get_status(t, &st);
		if (sa.done && st.done)
			break;
	}
	t38gw_get_status(lg.gw, &gs);
	rx.out.close();
	tx.in.close();
	printf("%d pages at %d bit/s%s in %.1f s, %d underruns\n", sa.pages,
	       sa.bps, sa.ecm ? " (ECM)" : "", n / 8000.0, (int)gs.underruns);
	EXPECT_EQ(sa.result, T30_OK) << "audio: " << t30_result_text(sa.result);
	EXPECT_EQ(st.result, T30_OK) << "T.38: " << t30_result_text(st.result);
	EXPECT_EQ(sa.pages, 2);
	EXPECT_EQ(st.pages, 2);
	EXPECT_EQ(sa.bps, bps);
	EXPECT_EQ(!!sa.ecm, ecm);
	EXPECT_STREQ(sa.remote_ident, "+1 555 0199");
	EXPECT_STREQ(st.remote_ident, "+1 555 0100");
	/* the answering tone or the calling tone of the machine on the
	   audio, as its indicator */
	bool tone = false;
	for (const struct t38_ifp &p : sent)
		if (!p.data && p.type == (gc.audio_sends ? T38_IND_CNG :
					  T38_IND_CED))
			tone = true;
	EXPECT_TRUE(tone);
	EXPECT_TRUE(gs.fax);
	EXPECT_TRUE(gs.done);
	EXPECT_EQ(gs.pages, 2);
	EXPECT_EQ(gs.bps, bps);
	EXPECT_EQ(!!gs.ecm, ecm);
	EXPECT_EQ(!!gs.audio_sends, gc.audio_sends);
	EXPECT_STREQ(gs.audio_ident, "+1 555 0100");
	EXPECT_STREQ(gs.t38_ident, "+1 555 0199");
	t30_free(a);
	t30_free(t);
	t38gw_free(lg.gw);
	EXPECT_TRUE(same_pages(in, out));
}

class T38Gateway : public testing::TestWithParam<GwCase> {};

/* the call through the gateway as it is */
TEST_P(T38Gateway, SendsTheDocument)
{
	const GwCase &gc = GetParam();
	call(gc, 0, 0, gc.bps, gc.ecm);
}

/* the gateway's limits in the DIS: no ECM, and V.29 at most, though
   both machines have more */
TEST(T38GatewayDis, NoEcm)
{
	call(GwCase{ true, true, 14400, 2, 0, 0 }, 1, 0, 14400, false);
	call(GwCase{ false, true, 14400, 2, 0, 0 }, 1, 0, 14400, false);
}

/* (see NoEcm) V.29 at most, then V.27ter */
TEST(T38GatewayDis, MaxBps)
{
	call(GwCase{ true, false, 14400, 0, 0, 0 }, 0, 9600, 9600, false);
	call(GwCase{ false, true, 14400, 2, 0, 0 }, 0, 4800, 4800, true);
}

INSTANTIATE_TEST_SUITE_P(Calls, T38Gateway, testing::Values(
	GwCase{ true, false, 14400, 0, 0, 0 },
	GwCase{ false, false, 14400, 0, 0, 0 },
	GwCase{ true, true, 14400, 2, 0, 0 },
	GwCase{ false, true, 14400, 2, 0, 0 },
	GwCase{ true, false, 9600, 0, 0, 30 },
	GwCase{ false, true, 9600, 3, 0, 30 },
	GwCase{ true, true, 4800, 0, 0, 0 },
	GwCase{ false, false, 4800, 2, 0, 0 },
	GwCase{ true, true, 14400, 2, 7, 0 },
	GwCase{ true, true, 14400, 2, 6, 0 },
	GwCase{ false, false, 14400, 0, 7, 0 }),
	/* audio|t38_[ecm_]<bps>_v<version>[_lose<n>][_snr<dB>] */
	[](const testing::TestParamInfo<GwCase> &i) {
		return std::string(i.param.audio_sends ? "audio_" : "t38_") +
			(i.param.ecm ? "ecm_" : "") +
			std::to_string(i.param.bps) + "_v" +
			std::to_string(i.param.version) +
			(i.param.lose ? "_lose" + std::to_string(i.param.lose) :
			 std::string()) +
			(i.param.snr ? "_snr" + std::to_string((int)i.param.snr) :
			 std::string());
	});
