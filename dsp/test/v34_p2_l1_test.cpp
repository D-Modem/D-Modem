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
   connect (V.34 after V.90 fails once, as after any test retrain) */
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
