/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dmodem_fax_test.cpp - libdmodem's fax: a fax machine calls a data
 *    modem answering (as DModem() does), which sees the CNG and hands the
 *    call to a fax receiver; the pages must come through, mu-law and A-law
 *
 *    DMODEM_DEBUG=<level>   libdmodem's log
 */

#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>

#include "dmodem.h"
#include "portable.h"
#include "fax_util.h"
#include "g711.h"
#include "t38.h"

class DmodemFax : public testing::TestWithParam<enum dmodem_law> {};

/* the fax sender calls a data modem answering, 20 ms frames of G.711
   each way (15 minutes of line at most); once the modem says a fax
   machine calls (fax_caller) a fax receiver takes its place on the
   line; both must end well, the two pages sent the same as received.
   Each side is complete (the receiver first, at its MCF) before it is
   done, the sender's DCN still to go, and the received file has the
   pages already then */
TEST_P(DmodemFax, DataModemHandsCallToFax)
{
	enum dmodem_law law = GetParam();
	std::string in = fax_file("in.tif"), out = fax_file("out.tif");
	struct dmodem_config mc = {};
	struct dmodem_fax_config fc = {};
	struct dmodem *modem;
	struct dmodem_fax *sender, *receiver = NULL;
	struct dmodem_status ms;
	struct dmodem_fax_status ss = {}, rs = {};
	unsigned char ab[160], ba[160], oa[160], ob[160];
	int dte[2], n;
	int s_complete = -1, s_done = -1, r_complete = -1;
	bool pages_at_complete = false;
	unsigned char idle = law == DMODEM_LAW_ALAW ? 0xd5 : 0xff;

	ASSERT_TRUE(write_test_doc(in, true));
	memset(ab, idle, sizeof(ab));
	memcpy(ba, ab, sizeof(ba));
	dmodem_init();
	if (getenv("DMODEM_DEBUG"))
		dmodem_set_debug(atoi(getenv("DMODEM_DEBUG")));

	/* the answering side: a data modem first */
	ASSERT_EQ(dmd::stream_pair(dte), 0);
	dmd::set_nonblocking(dte[0]);
	dmd::set_nonblocking(dte[1]);
	mc.name = "answer";
	mc.dte_fd = dte[0];
	mc.law = law;
	mc.init = "ATE0Q1S0=0\r";
	modem = dmodem_create(&mc);
	ASSERT_NE(modem, nullptr);
	dmodem_answer(modem);

	fc.law = law;
	fc.dir = DMODEM_FAX_SEND;
	fc.file = in.c_str();
	fc.ident = "+1 555 0100";
	sender = dmodem_fax_create(&fc);
	ASSERT_NE(sender, nullptr) << "cannot read " << in;

	for (n = 0; n < 50 * 900; n++) {
		dmodem_fax_process_g711(sender, ba, oa, 160);
		if (!receiver) {
			dmodem_process_g711(modem, ab, ob, 160);
			dmodem_status(modem, &ms);
			if (ms.fax_caller) {
				printf("fax caller seen after %.1f s\n", n / 50.0);
				dmodem_destroy(modem);
				modem = NULL;
				fc.dir = DMODEM_FAX_RECEIVE;
				fc.file = out.c_str();
				fc.ident = "+1 555 0199";
				receiver = dmodem_fax_create(&fc);
				ASSERT_NE(receiver, nullptr);
				memset(ob, idle, 160);
			}
		} else {
			dmodem_fax_process_g711(receiver, ab, ob, 160);
		}
		memcpy(ab, oa, sizeof(ab));
		memcpy(ba, ob, sizeof(ba));
		dmodem_fax_status(sender, &ss);
		if (ss.complete && s_complete < 0)
			s_complete = n;
		if (ss.done && s_done < 0)
			s_done = n;
		if (receiver) {
			dmodem_fax_status(receiver, &rs);
			if (rs.complete && r_complete < 0) {
				r_complete = n;
				EXPECT_TRUE(rs.ok) << "receiver: " << rs.result;
				pages_at_complete = same_pages(in, out);
			}
			if (ss.done && rs.done)
				break;
		} else if (ss.done) {
			break;
		}
	}
	EXPECT_NE(receiver, nullptr) << "the modem never saw the fax caller";
	EXPECT_TRUE(ss.ok) << "sender: " << ss.result;
	EXPECT_TRUE(rs.ok) << "receiver: " << (receiver ? rs.result : "none");
	EXPECT_EQ(ss.pages, 2);
	EXPECT_TRUE(rs.done) << "receiver: no DCN";
	EXPECT_GE(r_complete, 0) << "receiver never complete";
	EXPECT_GT(s_complete, r_complete) << "sender complete before its MCF";
	EXPECT_GT(s_done, s_complete) << "sender done before its DCN";
	EXPECT_TRUE(pages_at_complete) << "the received file at complete";
	dmodem_fax_destroy(sender);
	dmodem_fax_destroy(receiver);
	if (modem)
		dmodem_destroy(modem);
	dmd::fd_close(dte[0]);
	dmd::fd_close(dte[1]);
	EXPECT_TRUE(same_pages(in, out));
}

INSTANTIATE_TEST_SUITE_P(Law, DmodemFax,
	testing::Values(DMODEM_LAW_ULAW, DMODEM_LAW_ALAW),
	/* the cases' names: ulaw, alaw */
	[](const testing::TestParamInfo<enum dmodem_law> &i) {
		return std::string(i.param == DMODEM_LAW_ALAW ? "alaw" : "ulaw");
	});

/* a side's UDPTL packets on their way to the other; every lose'th lost;
   the first one kept */
struct T38Line {
	std::vector<std::vector<unsigned char>> pkts;
	int lose, sent;
	std::vector<unsigned char> first;
};

/* a side's packet onto its line, unless it is the lose'th */
static void t38_send(void *ctx, const unsigned char *pkt, int len)
{
	T38Line *l = static_cast<T38Line *>(ctx);
	if (l->first.empty())
		l->first.assign(pkt, pkt + len);
	if (l->lose && ++l->sent % l->lose == 0)
		return;
	l->pkts.push_back(std::vector<unsigned char>(pkt, pkt + len));
}

/* the same document over T.38 through the API, in version, with ec on
   transport and every lose'th packet lost each way (20 ms ticks, the
   packets one tick late): both end OK by the DCN, complete before, the
   pages the same; the first packet the sender sent into *first; v34:
   both offer V.34 over T.38 (then the pages at 33600 bit/s) */
static void sends_over_t38(int version, enum dmodem_t38_ec ec,
			   enum dmodem_t38_transport transport, int lose,
			   std::vector<unsigned char> *first, int v34 = 0)
{
	std::string in = fax_file("in.tif"), out = fax_file("out.tif");
	struct dmodem_fax_config fc = {};
	struct dmodem_fax *sender, *receiver;
	struct dmodem_fax_status ss = {}, rs = {};
	T38Line ab = { {}, lose, 0, {} }, ba = { {}, lose, 0, {} };
	int n, s_complete = -1;

	ASSERT_TRUE(write_test_doc(in, true));
	dmodem_init();
	fc.law = DMODEM_LAW_ULAW;
	fc.t38 = 1;
	fc.t38_version = version;
	fc.t38_ec = ec;
	fc.t38_transport = transport;
	fc.t38_rtp_pt = 98;
	fc.t38_rtp_ssrc = 0xcafe;
	fc.t38_v34 = v34;
	fc.t38_max_datagram = 400;
	fc.t38_send = t38_send;
	fc.dir = DMODEM_FAX_SEND;
	fc.file = in.c_str();
	fc.ident = "+1 555 0100";
	fc.t38_ctx = &ab;
	sender = dmodem_fax_create(&fc);
	ASSERT_NE(sender, nullptr);
	fc.dir = DMODEM_FAX_RECEIVE;
	fc.file = out.c_str();
	fc.ident = "+1 555 0199";
	fc.t38_ctx = &ba;
	receiver = dmodem_fax_create(&fc);
	ASSERT_NE(receiver, nullptr);

	for (n = 0; n < 50 * 600; n++) {
		std::vector<std::vector<unsigned char>> to_r, to_s;
		to_r.swap(ab.pkts);
		to_s.swap(ba.pkts);
		for (auto &p : to_r)
			dmodem_fax_t38_rx(receiver, p.data(), (int)p.size());
		for (auto &p : to_s)
			dmodem_fax_t38_rx(sender, p.data(), (int)p.size());
		dmodem_fax_t38_time(sender, 160);
		dmodem_fax_t38_time(receiver, 160);
		dmodem_fax_status(sender, &ss);
		dmodem_fax_status(receiver, &rs);
		if (ss.complete && s_complete < 0)
			s_complete = n;
		if (ss.done && rs.done)
			break;
	}
	printf("%d pages at %d bit/s%s in %.1f s\n", ss.pages, ss.bps,
	       ss.ecm ? " (ECM)" : "", n / 50.0);
	EXPECT_TRUE(ss.ok) << "sender: " << ss.result;
	EXPECT_TRUE(rs.ok) << "receiver: " << rs.result;
	EXPECT_TRUE(ss.done && rs.done);
	EXPECT_GE(s_complete, 0);
	EXPECT_EQ(ss.pages, 2);
	EXPECT_TRUE(ss.ecm);
	EXPECT_EQ(ss.bps, v34 ? 33600 : 14400);
	EXPECT_STREQ(ss.remote_ident, "+1 555 0199");
	dmodem_fax_destroy(sender);
	dmodem_fax_destroy(receiver);
	EXPECT_TRUE(same_pages(in, out));
	*first = ab.first;
}

/* UDPTL with redundancy, every sixth packet lost */
TEST(DmodemFaxT38, SendsTheDocument)
{
	std::vector<unsigned char> first;
	sends_over_t38(0, DMODEM_T38_EC_REDUNDANCY, DMODEM_T38_UDPTL, 6,
		       &first);
}

/* UDPTL with FEC (T38FaxUdpEC t38UDPFEC), every sixth packet lost: the
   first packet's FEC has no packets before it */
TEST(DmodemFaxT38, Fec)
{
	std::vector<unsigned char> first;
	sends_over_t38(2, DMODEM_T38_EC_FEC, DMODEM_T38_UDPTL, 6, &first);
	ASSERT_GE(first.size(), 4u);
	EXPECT_EQ(std::vector<unsigned char>(first.end() - 4, first.end()),
		  std::vector<unsigned char>({ 0x80, 0x01, 0x00, 0x00 }));
}

/* RTP (9.2), none lost: the packets of RTP, payload type 98 */
TEST(DmodemFaxT38, Rtp)
{
	std::vector<unsigned char> first;
	sends_over_t38(2, DMODEM_T38_EC_NONE, DMODEM_T38_RTP, 0, &first);
	ASSERT_GE(first.size(), 13u);
	EXPECT_EQ(first[0], 0x80);
	EXPECT_EQ(first[1], 98);
	EXPECT_EQ(first[11], 0xfe);
}

/* TPKT on TCP (7.1.3), none lost: each packet after its TPKT header */
TEST(DmodemFaxT38, Tpkt)
{
	std::vector<unsigned char> first;
	sends_over_t38(3, DMODEM_T38_EC_NONE, DMODEM_T38_TPKT, 0, &first);
	ASSERT_GE(first.size(), 5u);
	EXPECT_EQ(first[0], 3);
	EXPECT_EQ(first[1], 0);
	EXPECT_EQ((size_t)(first[2] << 8 | first[3]), first.size());
}

/* V.34 half-duplex over T.38 (T38FaxVersion 3), every sixth packet
   lost (the redundancy has them) */
TEST(DmodemFaxT38, V34)
{
	std::vector<unsigned char> first;
	sends_over_t38(3, DMODEM_T38_EC_REDUNDANCY, DMODEM_T38_UDPTL, 6,
		       &first, 1);
}

/* the IFP packets among pkts that are the indicator ind (version 0) */
static int ifp_inds(const std::vector<std::vector<unsigned char>> &pkts,
		    int ind)
{
	int n = 0;
	for (const auto &e : pkts) {
		struct dsp::t38_ifp p;
		if (!dsp::t38_ifp_decode(&p, 0, e.data(), (int)e.size()) &&
		    !p.data && p.type == ind)
			n++;
	}
	return n;
}

/* the document with IFP packets (t38_ifp: the UDPTL a program's own),
   the longest IFP packet 72 octets (Asterisk's far_max_ifp for a
   T38FaxMaxDatagram of 400 with three packets of redundancy), none lost
   (they come in order, as the program's UDPTL gives them); both ends
   with t38_local_tcf local_tcf; the sender's TCFs (V.17's long training
   at 14400) into *tcfs */
static void ifp_call(int local_tcf, int *tcfs)
{
	std::string in = fax_file("in.tif"), out = fax_file("out.tif");
	struct dmodem_fax_config fc = {};
	struct dmodem_fax *sender, *receiver;
	struct dmodem_fax_status ss = {}, rs = {};
	T38Line ab = { {}, 0, 0, {} }, ba = { {}, 0, 0, {} };
	std::vector<std::vector<unsigned char>> from_s;
	size_t longest = 0;
	int n;

	ASSERT_TRUE(write_test_doc(in, true));
	dmodem_init();
	fc.law = DMODEM_LAW_ULAW;
	fc.t38 = 1;
	fc.t38_ifp = 1;
	fc.t38_version = 0;
	fc.t38_max_datagram = 72;
	fc.t38_local_tcf = local_tcf;
	fc.t38_send = t38_send;
	fc.dir = DMODEM_FAX_SEND;
	fc.file = in.c_str();
	fc.ident = "+1 555 0100";
	fc.t38_ctx = &ab;
	sender = dmodem_fax_create(&fc);
	ASSERT_NE(sender, nullptr);
	fc.dir = DMODEM_FAX_RECEIVE;
	fc.file = out.c_str();
	fc.ident = "+1 555 0199";
	fc.t38_ctx = &ba;
	receiver = dmodem_fax_create(&fc);
	ASSERT_NE(receiver, nullptr);

	for (n = 0; n < 50 * 600; n++) {
		std::vector<std::vector<unsigned char>> to_r, to_s;
		to_r.swap(ab.pkts);
		to_s.swap(ba.pkts);
		for (auto &p : to_r) {
			longest = std::max(longest, p.size());
			from_s.push_back(p);
			dmodem_fax_t38_rx(receiver, p.data(), (int)p.size());
		}
		for (auto &p : to_s) {
			longest = std::max(longest, p.size());
			dmodem_fax_t38_rx(sender, p.data(), (int)p.size());
		}
		dmodem_fax_t38_time(sender, 160);
		dmodem_fax_t38_time(receiver, 160);
		dmodem_fax_status(sender, &ss);
		dmodem_fax_status(receiver, &rs);
		if (ss.done && rs.done)
			break;
	}
	printf("%d pages at %d bit/s%s in %.1f s, IFP packets up to %zu "
	       "octets\n", ss.pages, ss.bps, ss.ecm ? " (ECM)" : "", n / 50.0,
	       longest);
	EXPECT_TRUE(ss.ok) << "sender: " << ss.result;
	EXPECT_TRUE(rs.ok) << "receiver: " << rs.result;
	EXPECT_EQ(ss.pages, 2);
	EXPECT_EQ(ss.bps, 14400);
	EXPECT_LE(longest, 72u);
	dmodem_fax_destroy(sender);
	dmodem_fax_destroy(receiver);
	EXPECT_TRUE(same_pages(in, out));
	*tcfs = ifp_inds(from_s, dsp::T38_IND_V17_14400_LONG);
}

/* IFP packets, transferredTCF: the sender's TCFs go over T.38, one for
   each DCS (two: the second page is fine, the first standard) */
TEST(DmodemFaxT38, IfpPackets)
{
	int tcfs = -1;
	ifp_call(0, &tcfs);
	EXPECT_EQ(tcfs, 2);
}

/* IFP packets, t38_local_tcf (localTCF, as chan_pjsip may agree): no
   TCF goes over T.38 for either DCS, the receiver answers each with
   CFR, and the pages go at 14400 */
TEST(DmodemFaxT38, LocalTcf)
{
	int tcfs = -1;
	ifp_call(1, &tcfs);
	EXPECT_EQ(tcfs, 0);
}

/* a gateway call: who sends, and IFP packets or UDPTL */
struct GwCall {
	bool audio_sends;
	bool ifp;
};

class DmodemFaxGateway : public testing::TestWithParam<GwCall> {};

/* a fax machine on audio (G.711) through the API's gateway to a fax
   machine over T.38, each way; UDPTL with redundancy and every sixth
   packet lost each way, then IFP packets of 72 octets at most: both
   end OK, the gateway saw the two pages, the pages the same */
TEST_P(DmodemFaxGateway, SendsTheDocument)
{
	const GwCall &gc = GetParam();
	std::string in = fax_file("in.tif"), out = fax_file("out.tif");
	struct dmodem_fax_config fc = {};
	struct dmodem_faxgw_config gcfg = {};
	struct dmodem_fax *audio, *t38;
	struct dmodem_faxgw *gw;
	struct dmodem_fax_status as = {}, ts = {};
	struct dmodem_faxgw_status gs = {};
	int lose = gc.ifp ? 0 : 6;
	T38Line to_gw = { {}, lose, 0 }, to_t38 = { {}, lose, 0 };
	unsigned char a_in[160], a_out[160], g_in[160], g_out[160];
	size_t longest = 0;
	int n;

	ASSERT_TRUE(write_test_doc(in, true));
	dmodem_init();
	if (getenv("DMODEM_DEBUG"))
		dmodem_set_debug(atoi(getenv("DMODEM_DEBUG")));
	memset(a_in, 0xff, sizeof(a_in));
	memset(g_in, 0xff, sizeof(g_in));
	fc.law = DMODEM_LAW_ULAW;
	fc.dir = gc.audio_sends ? DMODEM_FAX_SEND : DMODEM_FAX_RECEIVE;
	fc.file = gc.audio_sends ? in.c_str() : out.c_str();
	fc.ident = "+1 555 0100";
	audio = dmodem_fax_create(&fc);
	ASSERT_NE(audio, nullptr);
	fc.t38 = 1;
	fc.t38_ifp = gc.ifp;
	fc.t38_version = gc.ifp ? 0 : 2;
	fc.t38_ec = DMODEM_T38_EC_REDUNDANCY;
	fc.t38_max_datagram = gc.ifp ? 72 : 400;
	fc.t38_send = t38_send;
	fc.t38_ctx = &to_gw;
	fc.dir = gc.audio_sends ? DMODEM_FAX_RECEIVE : DMODEM_FAX_SEND;
	fc.file = gc.audio_sends ? out.c_str() : in.c_str();
	fc.ident = "+1 555 0199";
	t38 = dmodem_fax_create(&fc);
	ASSERT_NE(t38, nullptr);
	gcfg.law = DMODEM_LAW_ULAW;
	gcfg.t38_version = fc.t38_version;
	gcfg.t38_ec = DMODEM_T38_EC_REDUNDANCY;
	gcfg.t38_max_datagram = fc.t38_max_datagram;
	gcfg.t38_ifp = gc.ifp;
	gcfg.t38_send = t38_send;
	gcfg.t38_ctx = &to_t38;
	gw = dmodem_faxgw_create(&gcfg);
	ASSERT_NE(gw, nullptr);

	for (n = 0; n < 50 * 600; n++) {
		std::vector<std::vector<unsigned char>> pg, pt;
		pg.swap(to_gw.pkts);
		pt.swap(to_t38.pkts);
		for (auto &p : pg) {
			longest = std::max(longest, p.size());
			dmodem_faxgw_t38_rx(gw, p.data(), (int)p.size());
		}
		for (auto &p : pt) {
			longest = std::max(longest, p.size());
			dmodem_fax_t38_rx(t38, p.data(), (int)p.size());
		}
		dmodem_fax_t38_time(t38, 160);
		dmodem_fax_process_g711(audio, a_in, a_out, 160);
		dmodem_faxgw_process_g711(gw, g_in, g_out, 160);
		memcpy(g_in, a_out, 160);
		memcpy(a_in, g_out, 160);
		dmodem_fax_status(audio, &as);
		dmodem_fax_status(t38, &ts);
		if (as.done && ts.done)
			break;
	}
	dmodem_faxgw_status(gw, &gs);
	printf("%d pages at %d bit/s%s in %.1f s, packets up to %zu octets\n",
	       as.pages, as.bps, as.ecm ? " (ECM)" : "", n / 50.0, longest);
	EXPECT_TRUE(as.ok) << "audio: " << as.result;
	EXPECT_TRUE(ts.ok) << "T.38: " << ts.result;
	EXPECT_EQ(as.pages, 2);
	EXPECT_TRUE(as.ecm);
	EXPECT_EQ(gs.pages, 2);
	EXPECT_TRUE(gs.done);
	EXPECT_EQ(!!gs.audio_sends, gc.audio_sends);
	EXPECT_STREQ(gs.audio_ident, "+1 555 0100");
	EXPECT_STREQ(gs.t38_ident, "+1 555 0199");
	if (gc.ifp) {
		EXPECT_LE(longest, 72u);
	}
	dmodem_fax_destroy(audio);
	dmodem_fax_destroy(t38);
	dmodem_faxgw_destroy(gw);
	EXPECT_TRUE(same_pages(in, out));
}

INSTANTIATE_TEST_SUITE_P(Calls, DmodemFaxGateway, testing::Values(
	GwCall{ true, false }, GwCall{ false, false }, GwCall{ true, true },
	GwCall{ false, true }),
	/* audio or t38 (who sends), _ifp */
	[](const testing::TestParamInfo<GwCall> &i) {
		return std::string(i.param.audio_sends ? "audio" : "t38") +
			(i.param.ifp ? "_ifp" : "_udptl");
	});

/* two files in one call (their names with & between them): the four
   pages over T.38 (IFP packets), the two of each file in turn, and the
   error code NO_ERROR at the end */
TEST(DmodemFaxFiles, SendsEachFileInTurn)
{
	std::string a = fax_file("a.tif"), b = fax_file("b.tif");
	std::string out = fax_file("out.tif"), list = a + "&" + b;
	struct dmodem_fax_config fc = {};
	struct dmodem_fax *sender, *receiver;
	struct dmodem_fax_status ss = {}, rs = {};
	T38Line ab = { {}, 0, 0 }, ba = { {}, 0, 0 };
	int n;

	ASSERT_TRUE(write_test_doc(a, true));
	ASSERT_TRUE(write_test_doc(b, false));
	dmodem_init();
	fc.law = DMODEM_LAW_ULAW;
	fc.t38 = 1;
	fc.t38_ifp = 1;
	fc.t38_max_datagram = 400;
	fc.t38_send = t38_send;
	fc.dir = DMODEM_FAX_SEND;
	fc.file = list.c_str();
	fc.t38_ctx = &ab;
	sender = dmodem_fax_create(&fc);
	ASSERT_NE(sender, nullptr);
	fc.dir = DMODEM_FAX_RECEIVE;
	fc.file = out.c_str();
	fc.t38_ctx = &ba;
	receiver = dmodem_fax_create(&fc);
	ASSERT_NE(receiver, nullptr);
	for (n = 0; n < 50 * 900; n++) {
		std::vector<std::vector<unsigned char>> to_r, to_s;
		to_r.swap(ab.pkts);
		to_s.swap(ba.pkts);
		for (auto &p : to_r)
			dmodem_fax_t38_rx(receiver, p.data(), (int)p.size());
		for (auto &p : to_s)
			dmodem_fax_t38_rx(sender, p.data(), (int)p.size());
		dmodem_fax_t38_time(sender, 160);
		dmodem_fax_t38_time(receiver, 160);
		dmodem_fax_status(sender, &ss);
		dmodem_fax_status(receiver, &rs);
		if (ss.done && rs.done)
			break;
	}
	EXPECT_TRUE(ss.ok) << "sender: " << ss.result;
	EXPECT_TRUE(rs.ok) << "receiver: " << rs.result;
	EXPECT_EQ(ss.pages, 4);
	EXPECT_EQ(rs.pages, 4);
	EXPECT_STREQ(ss.error, "NO_ERROR");
	EXPECT_STREQ(rs.error, "NO_ERROR");
	dmodem_fax_destroy(sender);
	dmodem_fax_destroy(receiver);
}

/* a list with a file that is not there: no fax at all */
TEST(DmodemFaxFiles, MissingFileRefused)
{
	std::string a = fax_file("a.tif"), list = a + "&/nonexistent/x.tif";
	struct dmodem_fax_config fc = {};

	ASSERT_TRUE(write_test_doc(a, true));
	dmodem_init();
	fc.law = DMODEM_LAW_ULAW;
	fc.dir = DMODEM_FAX_SEND;
	fc.file = list.c_str();
	EXPECT_EQ(dmodem_fax_create(&fc), nullptr);
	fc.file = "&";
	EXPECT_EQ(dmodem_fax_create(&fc), nullptr);
}

/*
 *    fax detection (dmodem_faxdetect_*)
 *
 */

/* ms of the tone of f Hz (0: silence) at amp, 20 ms at a time, into the
   detector as G.711 (mu-law): 1 when it has heard a fax machine */
static int detect_feed(struct dmodem_faxdetect *d, f64 f, f64 amp,
		       int ms, long *t)
{
	int heard = 0;
	for (int b = 0; b < ms / 20; b++) {
		int16_t lin[160];
		unsigned char g[160];
		for (int i = 0; i < 160; i++, (*t)++)
			lin[i] = static_cast<int16_t>(
				amp * sin(2 * 3.14159265358979 * f * (f64)*t / 8000));
		for (int i = 0; i < 160; i++)
			g[i] = dsp::g711::encode(0, lin[i]);
		heard = dmodem_faxdetect_process_g711(d, g, 160);
	}
	return heard;
}

/* CNG (1100 Hz, 0.5 s on, 3 s off): heard within the first burst */
TEST(DmodemFaxDetect, HearsCng)
{
	struct dmodem_faxdetect *d = dmodem_faxdetect_create(DMODEM_LAW_ULAW);
	long t = 0;
	ASSERT_NE(d, nullptr);
	EXPECT_EQ(detect_feed(d, 0, 0, 1000, &t), 0);
	EXPECT_EQ(detect_feed(d, 1100, 8000, 500, &t), 1);
	dmodem_faxdetect_destroy(d);
}

/* silence, a 1700 Hz tone and V.25's 2100 Hz answer tone: no fax */
TEST(DmodemFaxDetect, NotOtherTones)
{
	struct dmodem_faxdetect *d = dmodem_faxdetect_create(DMODEM_LAW_ULAW);
	long t = 0;
	ASSERT_NE(d, nullptr);
	EXPECT_EQ(detect_feed(d, 0, 0, 2000, &t), 0);
	EXPECT_EQ(detect_feed(d, 2100, 8000, 3000, &t), 0);
	EXPECT_EQ(detect_feed(d, 1700, 8000, 3000, &t), 0);
	dmodem_faxdetect_destroy(d);
	dmodem_faxdetect_destroy(nullptr);
}
