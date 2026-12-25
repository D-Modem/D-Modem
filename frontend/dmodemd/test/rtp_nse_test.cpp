/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    rtp_nse_test.cpp - Cisco's NSE (rtp_nse.h): the a=fmtp events, the
 *                       answer tone and its phase reversals found in our
 *                       audio, and the events of one call
 *
 */

#include <gtest/gtest.h>

#include <cmath>
#include <cstdlib>
#include <vector>

#include "rtp_nse.h"

namespace nse = dmd::nse;

namespace {

/* ms of a tone of hz at 8000 Hz, amplitude amp (16050: 0 dBm0), its
   phase reversed each rev_ms (0: never), amplitude-modulated at 15 Hz
   by +-am (0: none), as ANS, ANSam, /ANS and /ANSam are */
std::vector<s16> tone(f64 hz, int ms, f64 amp, int rev_ms = 0,
		      f64 am = 0)
{
	std::vector<s16> x(static_cast<size_t>(ms) * 8);
	f64 sign = 1;
	for (size_t i = 0; i < x.size(); i++) {
		if (rev_ms && i && i % (static_cast<size_t>(rev_ms) * 8) == 0)
			sign = -sign;
		f64 t = i / 8000.0;
		f64 a = amp * (1 + am * std::sin(2 * M_PI * 15 * t));
		x[i] = static_cast<s16>(sign * a * std::sqrt(2.0) *
					std::cos(2 * M_PI * hz * t));
	}
	return x;
}

/* the events that w finds in x, a frame of 160 samples at a time, in
   order: each event and the frame it was found in */
std::vector<std::pair<u8, size_t>> watch(nse::ToneWatch &w,
					 const std::vector<s16> &x)
{
	std::vector<std::pair<u8, size_t>> out;
	for (size_t at = 0; at + 160 <= x.size(); at += 160) {
		u8 f = w.feed(x.data() + at, 160);
		for (u8 e : { nse::UPSPEED, nse::EC_OFF })
			if (f & nse::bit(e))
				out.push_back({ e, at / 160 });
	}
	return out;
}

} // namespace

/* the a=fmtp values of an IOS gateway, and others */
TEST(Nse, FmtpEvents)
{
	EXPECT_EQ(nse::fmtp_events("192-194"), nse::ALL);
	EXPECT_EQ(nse::fmtp_events(""), nse::ALL);
	EXPECT_EQ(nse::fmtp_events("192,193"),
		  nse::bit(192) | nse::bit(193));
	EXPECT_EQ(nse::fmtp_events("192-195,200-202"), nse::ALL);
	EXPECT_EQ(nse::fmtp_events("194"), nse::bit(194));
	EXPECT_EQ(nse::fmtp_events("200-202"), 0);
	EXPECT_EQ(nse::fmtp_events("x,192"), nse::bit(192));
	EXPECT_EQ(nse::fmtp(nse::ALL), "192-194");
	EXPECT_EQ(nse::fmtp(nse::bit(192) | nse::bit(194)), "192,194");
	EXPECT_EQ(nse::fmtp(0), "");
}

/* the payload: the event, then zeros (as the packets of a 3825) */
TEST(Nse, Encode)
{
	u8 p[4] = { 1, 2, 3, 4 };
	nse::encode(193, p);
	EXPECT_EQ(p[0], 193);
	EXPECT_EQ(p[1] | p[2] | p[3], 0);
}

/* ANS (2100 Hz, no reversals, as a fax CED): 192 only, after 50 ms */
TEST(Nse, AnsIsUpspeedOnly)
{
	nse::ToneWatch w;
	auto ev = watch(w, tone(2100, 3300, 16050 * 0.25));
	ASSERT_EQ(ev.size(), 1u);
	EXPECT_EQ(ev[0].first, nse::UPSPEED);
	EXPECT_LE(ev[0].second, 3u);
	EXPECT_TRUE(w.on());
}

/* ANSam with reversals each 450 ms (V.8's): 192, then 193 at the first
   reversal, and each one once */
TEST(Nse, AnsamReversalsAreEcOff)
{
	nse::ToneWatch w;
	auto ev = watch(w, tone(2100, 3300, 16050 * 0.25, 450, 0.2));
	ASSERT_EQ(ev.size(), 2u);
	EXPECT_EQ(ev[0].first, nse::UPSPEED);
	EXPECT_EQ(ev[1].first, nse::EC_OFF);
	/* (frame 22 holds sample 3600, the first reversal) */
	EXPECT_GE(ev[1].second, 22u);
	EXPECT_LE(ev[1].second, 23u);
}

/* ANSam away from 2100 Hz (DSP_V8_ANSAM_HZ, the FRITZ!Box quirk at
   2090 Hz): over V.25's 2085 Hz to 2115 Hz, 192 and then 193 as at
   2100 Hz, with a reversal at a block's edge and inside one */
TEST(Nse, AnsamOffFrequency)
{
	for (f64 hz : { 2085.0, 2090.0, 2110.0, 2115.0 })
		for (int rev_ms : { 450, 455 }) {
			SCOPED_TRACE(std::to_string(hz) + " Hz, reversals each " +
				     std::to_string(rev_ms) + " ms");
			nse::ToneWatch w;
			auto ev = watch(w, tone(hz, 3300, 16050 * 0.25, rev_ms,
						0.2));
			ASSERT_EQ(ev.size(), 2u);
			EXPECT_EQ(ev[0].first, nse::UPSPEED);
			EXPECT_EQ(ev[1].first, nse::EC_OFF);
		}
}

/* a reversal inside a block (not at its edge) is found too */
TEST(Nse, ReversalInsideABlock)
{
	nse::ToneWatch w;
	auto ev = watch(w, tone(2100, 1000, 16050 * 0.25, 455));
	ASSERT_EQ(ev.size(), 2u);
	EXPECT_EQ(ev[1].first, nse::EC_OFF);
}

/* not a 2100 Hz tone, too quiet, noise, silence: nothing */
TEST(Nse, OtherSignalsAreNothing)
{
	nse::ToneWatch w;
	EXPECT_TRUE(watch(w, tone(1800, 2000, 16050 * 0.25)).empty());
	w.reset();
	EXPECT_TRUE(watch(w, tone(2225, 2000, 16050 * 0.25)).empty());
	w.reset();
	/* (-50 dBm0) */
	EXPECT_TRUE(watch(w, tone(2100, 2000, 16050 * 0.00316)).empty());
	w.reset();
	std::vector<s16> noise(16000);
	srand(1);
	for (s16 &v : noise)
		v = static_cast<s16>(rand() % 8001 - 4000);
	EXPECT_TRUE(watch(w, noise).empty());
	w.reset();
	EXPECT_TRUE(watch(w, std::vector<s16>(16000, 0)).empty());
}

/* a 2100 Hz tone of 30 ms only: not an answer tone */
TEST(Nse, ShortToneIsNothing)
{
	nse::ToneWatch w;
	std::vector<s16> x = tone(2100, 30, 16050 * 0.25);
	x.resize(16000, 0);
	EXPECT_TRUE(watch(w, x).empty());
}

/* the far end's 192 and 193 (three copies each) go back once; our own
   tone's 192 is not sent again after that */
TEST(Nse, SessionSendsBackOnce)
{
	nse::Session s;
	u8 p[4], reply;

	s.agreed(nse::ALL);
	nse::encode(192, p);
	EXPECT_EQ(s.packet(p, 4, 1000, &reply), 192);
	EXPECT_EQ(reply, 192);
	EXPECT_EQ(s.packet(p, 4, 1000, &reply), 0);
	EXPECT_EQ(reply, 0);
	EXPECT_EQ(s.packet(p, 4, 1000, &reply), 0);
	EXPECT_FALSE(s.ours(192));
	nse::encode(193, p);
	EXPECT_EQ(s.packet(p, 4, 1000, &reply), 193);
	EXPECT_EQ(reply, 193);
	/* (too short) */
	EXPECT_EQ(s.packet(p, 3, 2000, &reply), 0);
}

/* we sent 192 first (our tone): the far end's 192 is its answer, and
   does not go back */
TEST(Nse, SessionNoEchoOfAnAnswer)
{
	nse::Session s;
	u8 p[4], reply;

	s.agreed(nse::ALL);
	EXPECT_TRUE(s.ours(192));
	EXPECT_FALSE(s.ours(192));
	nse::encode(192, p);
	EXPECT_EQ(s.packet(p, 4, 500, &reply), 192);
	EXPECT_EQ(reply, 0);
}

/* 194 (back to voice): up-speed can come again */
TEST(Nse, SessionVoiceAgain)
{
	nse::Session s;
	u8 p[4], reply;

	s.agreed(nse::ALL);
	EXPECT_TRUE(s.ours(192));
	nse::encode(194, p);
	EXPECT_EQ(s.packet(p, 4, 9000, &reply), 194);
	EXPECT_EQ(reply, 0);
	EXPECT_TRUE(s.ours(192));
}

/* only the events that the far end agreed go */
TEST(Nse, SessionOnlyAgreedEvents)
{
	nse::Session s;
	u8 p[4], reply;

	s.agreed(nse::bit(192));
	EXPECT_FALSE(s.ours(193));
	nse::encode(193, p);
	EXPECT_EQ(s.packet(p, 4, 100, &reply), 193);
	EXPECT_EQ(reply, 0);
	s.agreed(0);
	EXPECT_FALSE(s.ours(192));
}
