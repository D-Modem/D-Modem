/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    t38gw_spandsp.cpp - our T.38 gateway between two of spandsp's fax
 *    machines: its audio one (fax_state_t) on the audio, its T.38
 *    terminal (t38_terminal_state_t) on T.38.  Only the gateway is ours.
 *    Both ways, with and without error correction mode.
 *
 *    The IFP packets go as they are, one 20 ms tick late, each once.
 *    Both machines must say the document went through, and the pages
 *    must be the same.
 *
 *    SPANDSP_DEBUG=1, DSP_DEBUG=<level>   their logs
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <deque>
#include <vector>

#include <spandsp.h>

#include "spandsp_log.h"

#include "dsp.h"
#include "fax_util.h"
#include "t38.h"
#include "t38_gateway.h"

using namespace dsp;

typedef std::vector<unsigned char> Bytes;

struct GwIfp {
	int version;
	std::deque<Bytes> to_sp;        /* the gateway's packets */
};

/* a packet of the gateway's, encoded, on its way to spandsp */
static void gw_tx(void *ctx, const struct t38_ifp *p)
{
	GwIfp *g = static_cast<GwIfp *>(ctx);
	unsigned char buf[UDPTL_IFP_MAX];
	int n = t38_ifp_encode(p, g->version, buf, sizeof(buf));
	ASSERT_GT(n, 0);
	g->to_sp.push_back(Bytes(buf, buf + n));
}

/* spandsp's T.38 packets, on their way to the gateway (each once) */
static int term_tx(t38_core_state_t *s, void *user, const uint8_t *buf,
		   int len, int count)
{
	(void)s;
	(void)count;
	static_cast<std::deque<Bytes> *>(user)->push_back(Bytes(buf, buf + len));
	return 0;
}

/* a spandsp machine's phase E: its completion code into *user */
static void gw_phase_e(t30_state_t *s, void *user, int result)
{
	(void)s;
	*static_cast<int *>(user) = result;
}

/* a spandsp T.30 as both machines have it: ident, ECM, the modems, MH
   and MR, phase E into *done, the file to send or to write */
static void sp_setup(t30_state_t *t, const char *ident, bool ecm, int *done,
		     bool sends, const std::string &in, const std::string &out)
{
	t30_set_tx_ident(t, ident);
	t30_set_ecm_capability(t, ecm);
	t30_set_supported_modems(t, T30_SUPPORT_V27TER | T30_SUPPORT_V29 |
				 T30_SUPPORT_V17);
	t30_set_supported_compressions(t, T30_SUPPORT_T4_1D_COMPRESSION |
				       T30_SUPPORT_T4_2D_COMPRESSION);
	t30_set_phase_e_handler(t, gw_phase_e, done);
	if (sends)
		t30_set_tx_file(t, in.c_str(), -1, -1);
	else
		t30_set_rx_file(t, out.c_str(), -1);
	if (getenv("SPANDSP_DEBUG"))
		span_log_set_level(t30_get_logging_state(t),
				   SPANDSP_LOG_FLOW_TAGGED);
}

struct GwSp {
	bool audio_sends;       /* the audio machine sends */
	bool ecm;
	int version;
};

/* c, for the test's name */
static void PrintTo(const GwSp &c, std::ostream *os)
{
	*os << (c.audio_sends ? "audio sends" : "T.38 sends")
	    << (c.ecm ? " ecm" : "") << " v" << c.version;
}

class T38GwSpandsp : public testing::TestWithParam<GwSp> {};

/* one call (10 minutes at most) through the gateway: both spandsp
   machines OK, the pages the same as sent */
TEST_P(T38GwSpandsp, SendsTheDocument)
{
	const GwSp &call = GetParam();
	std::string in = fax_file("in.tif"), out = fax_file("out.tif");
	std::deque<Bytes> to_gw;
	GwIfp gi;
	struct t38gw_config gc = {};
	struct t38gw_status gs = {};
	int audio_done = -1, term_done = -1, i, k;
	int16_t a_in[160] = { 0 }, a_out[160], g_out[160];
	short line[160] = { 0 };
	t30_stats_t sps;
	unsigned seq = 0;
	long n;

	ASSERT_TRUE(write_test_doc(in, true));
	if (getenv("DSP_DEBUG"))
		dsplibs_debug_level = atoi(getenv("DSP_DEBUG"));

	/* the audio machine: the caller when it sends */
	fax_state_t *fax = fax_init(NULL, call.audio_sends);
	ASSERT_NE(fax, nullptr);
	fax_set_transmit_on_idle(fax, 1);
	sp_setup(fax_get_t30_state(fax), "+1 555 0100", call.ecm, &audio_done,
		 call.audio_sends, in, out);
	/* the T.38 machine */
	t38_terminal_state_t *term = t38_terminal_init(NULL, !call.audio_sends,
						       term_tx, &to_gw);
	ASSERT_NE(term, nullptr);
	t38_core_state_t *core = t38_terminal_get_t38_core_state(term);
	t38_set_t38_version(core, call.version);
	sp_setup(t38_terminal_get_t30_state(term), "+1 555 0199", call.ecm,
		 &term_done, !call.audio_sends, in, out);
	/* the gateway */
	gi.version = call.version;
	gc.srate = 8000;
	gc.t38_tx = gw_tx;
	gc.ctx = &gi;
	T38Gw *gw = t38gw_create(&gc);
	ASSERT_NE(gw, nullptr);

	for (n = 0; n < 8000L * 600; n += 160) {
		std::deque<Bytes> to_sp, mine;
		to_sp.swap(gi.to_sp);
		mine.swap(to_gw);
		for (const Bytes &p : to_sp)
			t38_core_rx_ifp_packet(core, p.data(), (int)p.size(),
					       (uint16_t)seq++);
		for (const Bytes &p : mine) {
			struct t38_ifp ifp;
			ASSERT_EQ(t38_ifp_decode(&ifp, call.version, p.data(),
						 (int)p.size()), 0);
			t38gw_rx(gw, &ifp);
		}
		t38_terminal_send_timeout(term, 160);
		/* the audio, through G.711 */
		fax_rx(fax, a_in, 160);
		k = fax_tx(fax, a_out, 160);
		for (i = k; i < 160; i++)
			a_out[i] = 0;
		t38gw_audio(gw, line, g_out, 160);
		for (i = 0; i < 160; i++) {
			line[i] = g711_ulaw(a_out[i]);
			a_in[i] = g711_ulaw(g_out[i]);
		}
		if (audio_done >= 0 && term_done >= 0)
			break;
		/* one is done: the other hangs up a second later */
		if (n % 8000 == 0 && (audio_done >= 0) != (term_done >= 0)) {
			if (audio_done < 0)
				t30_terminate(fax_get_t30_state(fax));
			else
				t30_terminate(t38_terminal_get_t30_state(term));
		}
	}
	t38gw_get_status(gw, &gs);
	t30_get_transfer_statistics(fax_get_t30_state(fax), &sps);
	printf("audio: %s, %d pages at %d bit/s%s; T.38: %s; %.1f s, "
	       "%d underruns\n",
	       audio_done >= 0 ? t30_completion_code_to_str(audio_done) :
	       "running", call.audio_sends ? sps.pages_tx : sps.pages_rx,
	       sps.bit_rate, sps.error_correcting_mode ? " (ECM)" : "",
	       term_done >= 0 ? t30_completion_code_to_str(term_done) :
	       "running", n / 8000.0, (int)gs.underruns);
	EXPECT_EQ(audio_done, T30_ERR_OK) << "audio: " <<
		(audio_done >= 0 ? t30_completion_code_to_str(audio_done) :
		 "running");
	EXPECT_EQ(term_done, T30_ERR_OK) << "T.38: " <<
		(term_done >= 0 ? t30_completion_code_to_str(term_done) :
		 "running");
	EXPECT_EQ(!!sps.error_correcting_mode, call.ecm);
	EXPECT_EQ(call.audio_sends ? sps.pages_tx : sps.pages_rx, 2);
	EXPECT_EQ(gs.pages, 2);
	EXPECT_TRUE(gs.done);
	EXPECT_STREQ(gs.audio_ident, "+1 555 0100");
	EXPECT_STREQ(gs.t38_ident, "+1 555 0199");
	fax_free(fax);
	t38_terminal_free(term);
	t38gw_free(gw);
	EXPECT_TRUE(same_pages(in, out));
}

INSTANTIATE_TEST_SUITE_P(Calls, T38GwSpandsp, testing::Values(
	GwSp{ true, false, 0 }, GwSp{ true, true, 2 },
	GwSp{ false, false, 0 }, GwSp{ false, true, 2 }),
	/* audio or t38 (who sends), _ecm, _v<version> */
	[](const testing::TestParamInfo<GwSp> &i) {
		return std::string(i.param.audio_sends ? "audio" : "t38") +
			(i.param.ecm ? "_ecm" : "") + "_v" +
			std::to_string(i.param.version);
	});
