/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    v34_p2_l1_test.cpp - phase 2 of V.34 and V.90 when the remote's L1
 *                         does not come after our B-bar: a retrain, not
 *                         a wait until the start-up's timeout
 *
 */

#include <stdlib.h>

#include <string>

#include <gtest/gtest.h>

#include "dsp.h"
#include "dsplibs.h"
#include "loopback.h"

/* the log of a loopback call of dp at srate, with DSP_V34_NO_L1=1: the
   phase 2 answerer (V.90's analogue modem, the caller) sends no L1 or
   L2 the first time, as a USR 5637 after phase 2's INFO0 recovery.
   Before, phase 2's caller (the digital modem) waited for L1 until the
   start-up timed out (S7: 60 s by default), and the remote modem hung
   up first */
static std::string no_l1_call(int dp, int srate, LoopbackResult *r)
{
	LoopbackConfig c;
	c.dp = dp;
	c.snr = 40;
	c.secs = 30;
	c.srate = srate;
	setenv("DSP_V34_NO_L1", "1", 1);
	setenv("DSP_DEBUG", "2", 1);
	testing::internal::CaptureStderr();
	*r = loopback_run(c);
	std::string log = testing::internal::GetCapturedStderr();
	unsetenv("DSP_V34_NO_L1");
	unsetenv("DSP_DEBUG");
	dsplibs_debug_level = 0;
	return log;
}

/* V.90 at 8000 Hz: both modems retrain from phase 2 (no L1), then
   connect (at V.34: this loopback has no PCM network, so V.90 fails
   here with or without a retrain; interop_test's open_v90a_* calls
   have one) */
TEST(V34Phase2, NoL1RetrainsV90)
{
	LoopbackResult r;
	std::string log = no_l1_call(90, 8000, &r);
	EXPECT_NE(log.find("V.90 with us as the digital modem"),
		  std::string::npos) << "no V.90 in V.8";
	EXPECT_NE(log.find("test: no L1 and L2"), std::string::npos);
	EXPECT_NE(log.find("retrain 1 (phase 2: no L1)"), std::string::npos)
		<< "no retrain";
	EXPECT_EQ(log.find("start-up timeout"), std::string::npos);
	EXPECT_TRUE(r.side[0].connected && r.side[1].connected);
}

/* V.34 at 9600 Hz: both modems retrain from phase 2, then connect */
TEST(V34Phase2, NoL1RetrainsV34)
{
	LoopbackResult r;
	std::string log = no_l1_call(34, 9600, &r);
	EXPECT_NE(log.find("test: no L1 and L2"), std::string::npos);
	EXPECT_NE(log.find("retrain 1 (phase 2: no L1)"), std::string::npos)
		<< "no retrain";
	EXPECT_EQ(log.find("start-up timeout"), std::string::npos);
	EXPECT_TRUE(r.side[0].connected && r.side[1].connected);
}

/* the log of a V.34 loopback call at 9600 Hz with DSP_V34_EARLY_L1=290
   and line_delay samples more each way: phase 2's answerer sends L1
   290 ms into its tone A, with no A-bar and no wait for the caller's
   B-bar, and its L2 ends when it hears the caller's tone B, as a USR
   5637 after phase 2's INFO0 recovery.  Before, the caller took L1's
   start for the A-bar, sent B-bar, and waited in silence for an L1
   that had come and gone; the answerer waited for the caller's: no L1
   both ways, a retrain after 3 s */
static std::string early_l1_call(int line_delay, LoopbackResult *r)
{
	LoopbackConfig c;
	c.dp = 34;
	c.snr = 40;
	c.secs = 30;
	c.srate = 9600;
	c.line_delay = line_delay;
	setenv("DSP_V34_EARLY_L1", "290", 1);
	setenv("DSP_DEBUG", "2", 1);
	testing::internal::CaptureStderr();
	*r = loopback_run(c);
	std::string log = testing::internal::GetCapturedStderr();
	unsetenv("DSP_V34_EARLY_L1");
	unsetenv("DSP_DEBUG");
	dsplibs_debug_level = 0;
	return log;
}

/* the round trip (ms) that the caller logged from the remote's tone A
   after its own L1, or -1 */
static long early_rtd(const std::string &log)
{
	size_t e = log.find(" ms (from the remote's tone A after our L1)");
	size_t b = e == std::string::npos ? e :
		log.rfind("round trip ", e);
	return b == std::string::npos ? -1 :
		strtol(log.c_str() + b + 11, nullptr, 10);
}

/* the caller takes the early L1 as the remote's probing (from L1
   alone), goes on with its own, and both connect with no retrain; the
   round trip from the remote's tone A after our L1 is within 20 ms of
   the line's (268 ms with 125 ms more each way) */
TEST(V34Phase2, EarlyL1NoRetrain)
{
	LoopbackResult r;
	std::string log = early_l1_call(1200, &r);
	EXPECT_NE(log.find("test: L1 with no A-bar"), std::string::npos);
	EXPECT_NE(log.find("before the answer to our B-bar"),
		  std::string::npos) << "the early L1 not taken";
	EXPECT_EQ(log.find("retrain"), std::string::npos);
	long rtd = early_rtd(log);
	EXPECT_GE(rtd, 248);
	EXPECT_LE(rtd, 288);
	EXPECT_TRUE(r.side[0].connected && r.side[1].connected);
	EXPECT_GE(r.side[0].rx_rate, 28800);
}

/* (as EarlyL1NoRetrain) with no delay on the line: its 20 ms or so */
TEST(V34Phase2, EarlyL1NoDelay)
{
	LoopbackResult r;
	std::string log = early_l1_call(0, &r);
	EXPECT_NE(log.find("before the answer to our B-bar"),
		  std::string::npos);
	EXPECT_EQ(log.find("retrain"), std::string::npos);
	long rtd = early_rtd(log);
	EXPECT_GE(rtd, 1);
	EXPECT_LE(rtd, 40);
	EXPECT_TRUE(r.side[0].connected && r.side[1].connected);
}
