/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    bits_test.cpp - the frame helpers of bits.h: fields, the V.34 CRC
 *                    and MP style frames' CRC, the HDLC FCS
 *
 */

#include <gtest/gtest.h>

#include <string.h>

#include "bits.h"

using namespace dsp;

/* the check values of the two CRC-16s over "123456789": X.25's FCS
   (0x906E after its inversion), and CCITT-FALSE (V.34's, its bits most
   significant first) 0x29B1 */
TEST(Bits, CrcCheckValues)
{
	static const char s[] = "123456789";
	unsigned char bits[72];
	int n = 0;

	EXPECT_EQ(hdlc_fcs((const unsigned char *)s, 9) ^ 0xFFFF, 0x906Eu);
	for (int i = 0; i < 9; i++)
		put_bits_msb(bits, &n, (unsigned char)s[i], 8);
	EXPECT_EQ(v34_crc_bits(bits, 72, 0xFFFF), 0x29B1u);
}

/* the table forms of dm_fcs.h (one step for each octet) against their
   bit-by-bit definitions, for each register value's low octet and each
   octet; and the check values over "123456789": FCS-32 0xCBF43926
   (after its inversion) and CRC-16/CCITT-FALSE 0x29B1 */
TEST(Bits, FcsTablesMatchBits)
{
	static const u8 s[] = "123456789";

	for (u32 r = 0; r < 0x10000; r += 0x0101)
		for (u32 c = 0; c < 256; c++) {
			u16 r16 = static_cast<u16>(r);
			u8 c8 = static_cast<u8>(c);
			ASSERT_EQ(dm::fcs16_add(r16, c8), dm::fcs16_bits(r16, c8));
			ASSERT_EQ(dm::crc16_msb_add(r16, c8),
				  dm::crc16_msb_bits(r16, c8));
			ASSERT_EQ(dm::fcs32_add(r * 0x10001u, c8),
				  dm::fcs32_bits(r * 0x10001u, c8));
		}
	EXPECT_EQ(~dm::fcs32_block(s, 9), 0xCBF43926u);
	EXPECT_EQ(dm::crc16_msb_block(s, 9), 0x29B1u);
	EXPECT_EQ(static_cast<u16>(~dm::fcs16_block(s, 9)), 0x906Eu);
}

/* a frame and its FCS (low octet first) give HDLC_FCS_GOOD */
TEST(Bits, HdlcFcsOverFrame)
{
	unsigned char f[8] = { 0xFF, 0x13, 0x80, 0x00, 0xEE };
	unsigned fcs = hdlc_fcs(f, 5) ^ 0xFFFF;
	f[5] = fcs & 0xFF;
	f[6] = fcs >> 8;
	EXPECT_EQ(hdlc_fcs(f, 7), (unsigned)HDLC_FCS_GOOD);
	f[2] ^= 4;
	EXPECT_NE(hdlc_fcs(f, 7), (unsigned)HDLC_FCS_GOOD);
}

/* fields back as put, least significant bit first; msb first for the
   CRCs */
TEST(Bits, Fields)
{
	unsigned char b[64];
	int n = 0;
	put_bits(b, &n, 0x2D, 7);
	put_bits_msb(b, &n, 0xB, 4);
	EXPECT_EQ(n, 11);
	EXPECT_EQ(b[0], 1);
	EXPECT_EQ(field(b, 0, 7), 0x2D);
	EXPECT_EQ(b[7], 1);
	EXPECT_EQ(b[8], 0);
	EXPECT_TRUE(bits_msb_are(b, 7, 0xB, 4));
	EXPECT_FALSE(bits_msb_are(b, 7, 0xA, 4));
}

/* an MP style frame: sync, two fields with their start bits, its CRC;
   checked as it is, and not with a bit of a field changed */
TEST(Bits, FrameCrc)
{
	unsigned char b[128];
	int n = 0, at;
	put_bits(b, &n, 0x1FFFF, 17);
	put_bits(b, &n, 0, 1);
	put_bits(b, &n, 0xBEEF, 16);
	put_bits(b, &n, 0, 1);
	put_bits(b, &n, 0x1234, 16);
	put_bits(b, &n, 0, 1);
	at = n;
	put_frame_crc(b, &n);
	EXPECT_EQ(n, at + 16);
	EXPECT_TRUE(frame_crc_ok(b, at));
	b[40] ^= 1;
	EXPECT_FALSE(frame_crc_ok(b, at));
	b[40] ^= 1;
	/* the start bits are not covered */
	b[34] ^= 1;
	EXPECT_TRUE(frame_crc_ok(b, at));
}
