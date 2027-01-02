/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    rtcp_test.cpp - RTP's control protocol: the reports (rtcp.h)
 *
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

#include "rtcp.h"

namespace rtcp = dmd::rtcp;

namespace {

/* the 32 bits at p, big-endian */
uint32_t get32(const uint8_t *p)
{
	return static_cast<uint32_t>(p[0]) << 24 |
	       static_cast<uint32_t>(p[1]) << 16 |
	       static_cast<uint32_t>(p[2]) << 8 | p[3];
}

/* n packets of source ssrc from sequence number seq into rx, 160
   samples apart, each on time */
void feed(rtcp::Receiver *rx, uint32_t ssrc, uint16_t seq, int n)
{
	for (int i = 0; i < n; i++)
		rx->packet(ssrc, static_cast<uint16_t>(seq + i),
			   1000u + 160u * static_cast<uint32_t>(i),
			   5000u + 160u * static_cast<uint32_t>(i));
}

} // namespace

/* a new source is valid after two packets in sequence (RFC 3550 A.1) */
TEST(Rtcp, Probation)
{
	rtcp::Receiver rx;

	EXPECT_FALSE(rx.packet(7, 100, 0, 0));
	EXPECT_FALSE(rx.any());
	EXPECT_TRUE(rx.packet(7, 101, 160, 160));
	EXPECT_TRUE(rx.any());
	EXPECT_EQ(rx.ssrc(), 7u);
	EXPECT_EQ(rx.received(), 1u);
	EXPECT_EQ(rx.lost(), 0);
}

/* packets lost: the number, and the fraction of the interval (A.3) */
TEST(Rtcp, Loss)
{
	rtcp::Receiver rx;
	uint8_t b[24];

	feed(&rx, 9, 10, 2);
	/* 12 to 21 with 15 and 16 lost */
	for (uint16_t s = 12; s < 22; s++)
		if (s != 15 && s != 16)
			rx.packet(9, s, 160u * s, 160u * s);
	EXPECT_EQ(rx.lost(), 2);
	rx.block(b, 0);
	EXPECT_EQ(get32(b), 9u);
	/* 2 of 11 expected: 2 * 256 / 11 = 46 */
	EXPECT_EQ(b[4], 46);
	EXPECT_EQ(get32(b + 4) & 0xffffff, 2u);
	EXPECT_EQ(get32(b + 8), 21u);
	/* the next interval, none lost */
	feed(&rx, 9, 22, 5);
	rx.block(b, 0);
	EXPECT_EQ(b[4], 0);
}

/* the sequence numbers wrap: a cycle is counted */
TEST(Rtcp, Wrap)
{
	rtcp::Receiver rx;

	feed(&rx, 1, 65530, 10);
	EXPECT_EQ(rx.extended_max(), 65536u + 3u);
	EXPECT_EQ(rx.lost(), 0);
}

/* a new SSRC starts the statistics over */
TEST(Rtcp, NewSource)
{
	rtcp::Receiver rx;

	feed(&rx, 1, 100, 10);
	feed(&rx, 2, 5000, 3);
	EXPECT_EQ(rx.ssrc(), 2u);
	EXPECT_EQ(rx.received(), 2u);
}

/* the jitter: packets on time have none; a packet 80 units late
   adds 80/16 (A.8) */
TEST(Rtcp, Jitter)
{
	rtcp::Receiver rx;

	feed(&rx, 3, 0, 20);
	EXPECT_EQ(rx.jitter(), 0u);
	rx.packet(3, 20, 1000u + 160u * 20, 5000u + 160u * 20 + 80);
	EXPECT_EQ(rx.jitter(), 5u);
}

/* the transit time changed by 2^31, the most there is: counted as that,
   with no signed overflow (the far end chooses its timestamps) */
TEST(Rtcp, JitterLargestChange)
{
	rtcp::Receiver rx;

	feed(&rx, 3, 0, 2);
	rx.packet(3, 2, 1000u + 160u * 2 + 0x80000000u, 5000u + 160u * 2);
	EXPECT_EQ(rx.jitter(), 0x80000000u / 16);
}

/* an SR with a report block, then SDES with the CNAME: a valid
   compound packet */
TEST(Rtcp, SenderReport)
{
	rtcp::Receiver rx;
	rtcp::Sender tx;
	uint8_t p[rtcp::MAX_PACKET];

	feed(&rx, 0x11223344, 1, 5);
	tx.packets = 50;
	tx.octets = 8000;
	size_t n = rtcp::report(p, sizeof(p), 0xaabbccdd, &tx,
				0x0102030405060708ull, 12345, &rx, 0,
				"ABCDEFGHIJKLMNOP");
	ASSERT_GT(n, 0u);
	EXPECT_EQ(n % 4, 0u);
	EXPECT_EQ(p[0], 0x81);
	EXPECT_EQ(p[1], rtcp::SR);
	EXPECT_EQ((p[2] << 8 | p[3]) * 4 + 4, 52);
	EXPECT_EQ(get32(p + 4), 0xaabbccddu);
	EXPECT_EQ(get32(p + 8), 0x01020304u);
	EXPECT_EQ(get32(p + 12), 0x05060708u);
	EXPECT_EQ(get32(p + 16), 12345u);
	EXPECT_EQ(get32(p + 20), 50u);
	EXPECT_EQ(get32(p + 24), 8000u);
	EXPECT_EQ(get32(p + 28), 0x11223344u);
	EXPECT_EQ(p[52 + 1], rtcp::SDES);
	EXPECT_EQ(p[52 + 8], 1);
	EXPECT_EQ(p[52 + 9], 16);
	EXPECT_EQ(std::string(reinterpret_cast<char *>(p + 62), 16),
		  "ABCDEFGHIJKLMNOP");
	EXPECT_TRUE(rtcp::parse(p, n, nullptr, 0));
}

/* an RR with no source yet has no block; BYE ends with the SSRC */
TEST(Rtcp, ReceiverReportAndBye)
{
	uint8_t p[rtcp::MAX_PACKET];

	size_t n = rtcp::report(p, sizeof(p), 5, nullptr, 0, 0, nullptr, 0,
				"x");
	ASSERT_EQ(n, 8u + 12u);
	EXPECT_EQ(p[0], 0x80);
	EXPECT_EQ(p[1], rtcp::RR);
	EXPECT_TRUE(rtcp::parse(p, n, nullptr, 0));
	n = rtcp::bye(p, sizeof(p), 5, "x");
	ASSERT_EQ(n, 8u + 12u + 8u);
	EXPECT_EQ(p[20], 0x81);
	EXPECT_EQ(p[21], rtcp::BYE);
	EXPECT_EQ(get32(p + 24), 5u);
	EXPECT_TRUE(rtcp::parse(p, n, nullptr, 0));
	/* too little room */
	EXPECT_EQ(rtcp::bye(p, 20, 5, "x"), 0u);
}

/* the far end's SR gives LSR, and DLSR the time since (1/65536 s) */
TEST(Rtcp, LastSenderReport)
{
	rtcp::Receiver rx, peer_rx;
	rtcp::Sender tx;
	uint8_t p[rtcp::MAX_PACKET], b[24];

	feed(&rx, 77, 1, 3);
	size_t n = rtcp::report(p, sizeof(p), 77, &tx, 0x0000123456780000ull,
				0, &peer_rx, 0, "peer");
	ASSERT_TRUE(rtcp::parse(p, n, &rx, 1000000));
	rx.block(b, 1500000);
	EXPECT_EQ(get32(b + 16), 0x12345678u);
	EXPECT_EQ(get32(b + 20), 32768u);
}

/* not valid: version 1, a first packet that is not SR or RR, a length
   past the end, padding not on the last */
TEST(Rtcp, ParseRejects)
{
	uint8_t p[rtcp::MAX_PACKET];
	size_t n = rtcp::report(p, sizeof(p), 5, nullptr, 0, 0, nullptr, 0,
				"x");

	ASSERT_GT(n, 0u);
	EXPECT_FALSE(rtcp::parse(p, n - 4, nullptr, 0));
	p[0] = 0x40;
	EXPECT_FALSE(rtcp::parse(p, n, nullptr, 0));
	p[0] = 0x80;
	p[1] = rtcp::SDES;
	EXPECT_FALSE(rtcp::parse(p, n, nullptr, 0));
	p[1] = rtcp::RR;
	p[0] = 0xa0;
	EXPECT_FALSE(rtcp::parse(p, n, nullptr, 0));
}

/* the interval: 5 s times 0.5 to 1.5, over 1.21828 */
TEST(Rtcp, Interval)
{
	EXPECT_EQ(rtcp::interval_ms(0), 2052u);
	EXPECT_EQ(rtcp::interval_ms(500), 4104u);
	EXPECT_EQ(rtcp::interval_ms(1000), 6156u);
}

/* the CNAME: 16 base64 characters */
TEST(Rtcp, Cname)
{
	const uint8_t z[12] = { 0, 0, 0, 0xff, 0xff, 0xff, 0, 0, 0, 0, 0, 1 };

	EXPECT_EQ(rtcp::cname(z), "AAAA////AAAAAAAB");
}
