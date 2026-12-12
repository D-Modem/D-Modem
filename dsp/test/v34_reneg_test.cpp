/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    v34_reneg_test.cpp - the digital modem's rate renegotiation once
 *                         V.8 agreed V.90 and the analogue modem asked
 *                         for V.34 in INFO1a: V.34's (11.6/V.34), not
 *                         V.90's Rd, which a modem in V.34 never answers
 *
 */

#include <stdlib.h>

#include <string>

#include <gtest/gtest.h>

#include "dsp.h"
#include "dsplibs.h"
#include "loopback.h"

/* V.90 agreed in V.8, then V.34 (DSP_V90A_V34: the analogue modem's
   INFO1a asks for it, as a USR 5637's does after V.90 failed), on an
   8000 Hz line; the digital modem (the answerer) renegotiates 6 s into
   the data mode (DSP_V34_RENEG).  Before, it sent V.90's Rd, timed out
   and retrained, every time */
TEST(V34Renegotiation, AfterV90FellBackToV34)
{
	LoopbackConfig c;
	c.dp = 90;
	c.snr = 40;
	c.secs = 30;
	c.srate = 8000;
	setenv("DSP_V90A_V34", "1", 1);
	setenv("DSP_V34_RENEG", "6000:8a", 1);
	setenv("DSP_DEBUG", "2", 1);
	testing::internal::CaptureStderr();
	LoopbackResult r = loopback_run(c);
	std::string log = testing::internal::GetCapturedStderr();
	unsetenv("DSP_V90A_V34");
	unsetenv("DSP_V34_RENEG");
	unsetenv("DSP_DEBUG");
	dsplibs_debug_level = 0;

	EXPECT_NE(log.find("V.90 with us as the digital modem"),
		  std::string::npos) << "no V.90 in V.8";
	EXPECT_NE(log.find("V.34 this time"), std::string::npos)
		<< "no V.34 after it";
	EXPECT_NE(log.find("renegotiation 1 (test): receive at most 19200"),
		  std::string::npos) << "not V.34's renegotiation";
	EXPECT_NE(log.find("renegotiated, 19200/"), std::string::npos)
		<< "the renegotiation did not get through";
	EXPECT_EQ(log.find("V.90 renegotiation"), std::string::npos);
	EXPECT_EQ(log.find("renegotiation timed out"), std::string::npos);
	EXPECT_TRUE(r.side[0].connected && r.side[1].connected);
}
