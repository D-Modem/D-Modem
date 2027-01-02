/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    jbig2_test.cpp - dsp/jbig2.h: the test sequences of T.88 Annex H
 *                     (the MQ coder of H.2, the data stream of H.1),
 *                     the Huffman tables of Annex B, the symbol ID
 *                     table example of 7.4.3.1.7, encoder round trips
 *                     (lossless, lossy, refinement and halftone),
 *                     the recoder (jbig2_recode()) and data that is
 *                     not valid
 *
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include <gtest/gtest.h>

#include "jbig2.h"
#include "t4.h"

using namespace dsp;

typedef std::vector<unsigned char> Bytes;

/* the data stream of T.88 Annex H.1: a symbol dictionary for no page
   and three pages (the first coded with Huffman and MMR, the second with
   arithmetic coding, the third with refinement and aggregation) */
static const unsigned char annex_h[] = {
	0x97, 0x4a, 0x42, 0x32, 0x0d, 0x0a, 0x1a, 0x0a, 0x01, 0x00, 0x00, 0x00,
	0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x18,
	0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0xe9, 0xcb,
	0xf4, 0x00, 0x26, 0xaf, 0x04, 0xbf, 0xf0, 0x78, 0x2f, 0xe0, 0x00, 0x40,
	0x00, 0x00, 0x00, 0x01, 0x30, 0x00, 0x01, 0x00, 0x00, 0x00, 0x13, 0x00,
	0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x38, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x01,
	0x01, 0x00, 0x00, 0x00, 0x1c, 0x00, 0x01, 0x00, 0x00, 0x00, 0x02, 0x00,
	0x00, 0x00, 0x02, 0xe5, 0xcd, 0xf8, 0x00, 0x79, 0xe0, 0x84, 0x10, 0x81,
	0xf0, 0x82, 0x10, 0x86, 0x10, 0x79, 0xf0, 0x00, 0x80, 0x00, 0x00, 0x00,
	0x03, 0x07, 0x42, 0x00, 0x02, 0x01, 0x00, 0x00, 0x00, 0x31, 0x00, 0x00,
	0x00, 0x25, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00,
	0x00, 0x01, 0x00, 0x0c, 0x09, 0x00, 0x10, 0x00, 0x00, 0x00, 0x05, 0x01,
	0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x0c, 0x40, 0x07, 0x08, 0x70, 0x41, 0xd0, 0x00,
	0x00, 0x00, 0x04, 0x27, 0x00, 0x01, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00,
	0x00, 0x36, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00,
	0x00, 0x0b, 0x00, 0x01, 0x26, 0xa0, 0x71, 0xce, 0xa7, 0xff, 0xff, 0xff,
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0xff, 0xff, 0xff, 0xff, 0xf8, 0xf0, 0x00, 0x00, 0x00, 0x05, 0x10, 0x01,
	0x01, 0x00, 0x00, 0x00, 0x2d, 0x01, 0x04, 0x04, 0x00, 0x00, 0x00, 0x0f,
	0x20, 0xd1, 0x84, 0x61, 0x18, 0x45, 0xf2, 0xf9, 0x7c, 0x8f, 0x11, 0xc3,
	0x9e, 0x45, 0xf2, 0xf9, 0x7d, 0x42, 0x85, 0x0a, 0xaa, 0x84, 0x62, 0x2f,
	0xee, 0xec, 0x44, 0x62, 0x22, 0x35, 0x2a, 0x0a, 0x83, 0xb9, 0xdc, 0xee,
	0x77, 0x80, 0x00, 0x00, 0x00, 0x06, 0x17, 0x20, 0x05, 0x01, 0x00, 0x00,
	0x00, 0x57, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x24, 0x00, 0x00,
	0x00, 0x10, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x01, 0x00, 0x00, 0x00, 0x08,
	0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x04, 0x00, 0x00, 0x00, 0xaa, 0xaa, 0xaa, 0xaa, 0x80, 0x08, 0x00, 0x80,
	0x36, 0xd5, 0x55, 0x6b, 0x5a, 0xd4, 0x00, 0x40, 0x04, 0x2e, 0xe9, 0x52,
	0xd2, 0xd2, 0xd2, 0x8a, 0xa5, 0x4a, 0x00, 0x20, 0x02, 0x23, 0xe0, 0x95,
	0x24, 0xb4, 0x92, 0x8a, 0x4a, 0x92, 0x54, 0x92, 0xd2, 0x4a, 0x29, 0x2a,
	0x49, 0x40, 0x04, 0x00, 0x40, 0x00, 0x00, 0x00, 0x07, 0x31, 0x00, 0x01,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x30, 0x00, 0x02, 0x00,
	0x00, 0x00, 0x13, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x38, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x09, 0x00, 0x01, 0x02, 0x00, 0x00, 0x00, 0x1b, 0x08, 0x00, 0x02,
	0xff, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x4f, 0xe7, 0x8c,
	0x20, 0x0e, 0x1d, 0xc7, 0xcf, 0x01, 0x11, 0xc4, 0xb2, 0x6f, 0xff, 0xac,
	0x00, 0x00, 0x00, 0x0a, 0x07, 0x40, 0x00, 0x09, 0x02, 0x00, 0x00, 0x00,
	0x1f, 0x00, 0x00, 0x00, 0x25, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00,
	0x04, 0x00, 0x00, 0x00, 0x01, 0x00, 0x0c, 0x08, 0x00, 0x00, 0x00, 0x05,
	0x8d, 0x6e, 0x5a, 0x12, 0x40, 0x85, 0xff, 0xac, 0x00, 0x00, 0x00, 0x0b,
	0x27, 0x00, 0x02, 0x00, 0x00, 0x00, 0x23, 0x00, 0x00, 0x00, 0x36, 0x00,
	0x00, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x0b, 0x00,
	0x08, 0x03, 0xff, 0xfd, 0xff, 0x02, 0xfe, 0xfe, 0xfe, 0x04, 0xee, 0xed,
	0x87, 0xfb, 0xcb, 0x2b, 0xff, 0xac, 0x00, 0x00, 0x00, 0x0c, 0x10, 0x01,
	0x02, 0x00, 0x00, 0x00, 0x1c, 0x06, 0x04, 0x04, 0x00, 0x00, 0x00, 0x0f,
	0x90, 0x71, 0x6b, 0x6d, 0x99, 0xa7, 0xaa, 0x49, 0x7d, 0xf2, 0xe5, 0x48,
	0x1f, 0xdc, 0x68, 0xbc, 0x6e, 0x40, 0xbb, 0xff, 0xac, 0x00, 0x00, 0x00,
	0x0d, 0x17, 0x20, 0x0c, 0x02, 0x00, 0x00, 0x00, 0x3e, 0x00, 0x00, 0x00,
	0x20, 0x00, 0x00, 0x00, 0x24, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00,
	0x0f, 0x00, 0x02, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x09, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x87,
	0xcb, 0x82, 0x1e, 0x66, 0xa4, 0x14, 0xeb, 0x3c, 0x4a, 0x15, 0xfa, 0xcc,
	0xd6, 0xf3, 0xb1, 0x6f, 0x4c, 0xed, 0xbf, 0xa7, 0xbf, 0xff, 0xac, 0x00,
	0x00, 0x00, 0x0e, 0x31, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x0f, 0x30, 0x00, 0x03, 0x00, 0x00, 0x00, 0x13, 0x00, 0x00, 0x00,
	0x25, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x01, 0x00, 0x00,
	0x00, 0x00, 0x16, 0x08, 0x00, 0x02, 0xff, 0x00, 0x00, 0x00, 0x01, 0x00,
	0x00, 0x00, 0x01, 0x4f, 0xe7, 0x8d, 0x68, 0x1b, 0x14, 0x2f, 0x3f, 0xff,
	0xac, 0x00, 0x00, 0x00, 0x11, 0x00, 0x21, 0x10, 0x03, 0x00, 0x00, 0x00,
	0x20, 0x08, 0x02, 0x02, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00,
	0x03, 0x00, 0x00, 0x00, 0x02, 0x4f, 0xe9, 0xd7, 0xd5, 0x90, 0xc3, 0xb5,
	0x26, 0xa7, 0xfb, 0x6d, 0x14, 0x98, 0x3f, 0xff, 0xac, 0x00, 0x00, 0x00,
	0x12, 0x07, 0x20, 0x11, 0x03, 0x00, 0x00, 0x00, 0x25, 0x00, 0x00, 0x00,
	0x25, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x8c, 0x12, 0x00, 0x00, 0x00, 0x04, 0xa9, 0x5c, 0x8b, 0xf4,
	0xc3, 0x7d, 0x96, 0x6a, 0x28, 0xe5, 0x76, 0x8f, 0xff, 0xac, 0x00, 0x00,
	0x00, 0x13, 0x31, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x14, 0x33, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

/* pages 1 and 2 of Annex H (Figure H.1), as jbig2dec 0.20 decodes them */
static const char *const page12[] = {
	"................................................................",
	".....####....####...####....####....####........................",
	"....#....#.......#..#...#.......#..#....#.......................",
	"....#........#####..#...#...#####..#............................",
	"....#.......#....#..#...#..#....#..#............................",
	"....#....#..#....#..####...#....#..#....#.......................",
	".....####....#####..#.......#####...####........................",
	"....................#...........................................",
	"....................#...........................................",
	"................................................................",
	"................................................................",
	"....######################################################......",
	"....######################################################......",
	"....##..................................................##......",
	"....##..................................................##......",
	"....##................................#...#...#.........##......",
	"....##................#..##..##..##..##.###.###.........##......",
	"....##........................#..##..##..##..##.........##......",
	"....##.......................................#..........##......",
	"....##............................#...#...#...#.........##......",
	"....##............#..##..##..##..##.###.###.###.........##......",
	"....##....................#..##..##..##..##..###........##......",
	"....##...................................#...#..........##......",
	"....##........................#...#...#...#..##.........##......",
	"....##...........##..##..##..##.###.###.###.###.........##......",
	"....##................#..##..##..##..##..#######........##......",
	"....##...............................#...#...#..........##......",
	"....##....................#...#...#...#..##..##.........##......",
	"....##...........##..##..##.###.###.###.###.###.........##......",
	"....##............#..##..##..##..##..###########........##......",
	"....##...........................#...#...#...##.........##......",
	"....##................#...#...#...#..##..##..##.........##......",
	"....##...........##..##.###.###.###.###.###.####........##......",
	"....##...........##..##..##..##..###############........##......",
	"....##.......................#...#...#...##..##.........##......",
	"....##............#...#...#...#..##..##..##.###.........##......",
	"....##...........##.###.###.###.###.###.########........##......",
	"....##...........##..##..##..###################........##......",
	"....##...................#...#...#...##..##..##.........##......",
	"....##............#...#...#..##..##..##.###.####........##......",
	"....##..........###.###.###.###.###.############........##......",
	"....##...........##..##..#######################........##......",
	"....##...............#...#...#...##..##..##..##.........##......",
	"....##............#...#..##..##..##.###.########........##......",
	"....##..........###.###.###.###.################........##......",
	"....##...........##..###########################........##......",
	"....##...........#...#...#...##..##..##..##..###........##......",
	"....##............#..##..##..##.###.############........##......",
	"....##..........###.###.###.####################........##......",
	"....##...........###############################........##......",
	"....##...........#...#...##..##..##..##..#######........##......",
	"....##..................................................##......",
	"....##..................................................##......",
	"....######################################################......",
	"....######################################################......",
	"................................................................",
};

/* page 3 of Annex H */
static const char *const page3[] = {
	".####....####...####....####....####.",
	"#....#.......#..#...#.......#..#....#",
	"#........#####..#...#...#####..#.....",
	"#.......#....#..#...#..#....#..#.....",
	"#....#..#....#..####...#....#..#....#",
	".####....#####..#.......#####...####.",
	"................#....................",
	"................#....................",
};

/* bm as rows of '.' and '#' */
static std::vector<std::string> rows_of(const Jbig2Bitmap &bm)
{
	std::vector<std::string> v;
	for (s32 y = 0; y < bm.h; y++) {
		std::string r;
		for (s32 x = 0; x < bm.w; x++)
			r += bm.at(x, y) ? '#' : '.';
		v.push_back(r);
	}
	return v;
}

/* the rows of an expected page */
static std::vector<std::string> rows_of(const char *const *rows, size_t n)
{
	return std::vector<std::string>(rows, rows + n);
}

/* the three pages of the Annex H.1 data stream */
TEST(Jbig2, AnnexH)
{
	Jbig2Decoder d;
	ASSERT_EQ(d.decode(annex_h, sizeof(annex_h)), 0);
	ASSERT_EQ(d.pages.size(), 3u);
	for (size_t i = 0; i < 3; i++) {
		EXPECT_EQ(d.pages[i].number, i + 1);
		EXPECT_TRUE(d.pages[i].done);
	}
	EXPECT_EQ(rows_of(d.pages[0].bitmap), rows_of(page12, 56));
	EXPECT_EQ(rows_of(d.pages[1].bitmap), rows_of(page12, 56));
	EXPECT_EQ(rows_of(d.pages[2].bitmap), rows_of(page3, 8));
	/* pages 1 and 2 have generic and halftone regions; page 3 has
	   text only */
	EXPECT_FALSE(d.pages[0].text_only);
	EXPECT_TRUE(d.pages[2].text_only);
	EXPECT_FALSE(d.pages[2].instances.empty());
}

/* the MQ coder test sequence of T.88 H.2: 256 decisions in one context */
TEST(Jbig2, MqAnnexH2)
{
	const Bytes in = {
		0x00, 0x02, 0x00, 0x51, 0x00, 0x00, 0x00, 0xc0, 0x03, 0x52, 0x87,
		0x2a, 0xaa, 0xaa, 0xaa, 0xaa, 0x82, 0xc0, 0x20, 0x00, 0xfc, 0xd7,
		0x9e, 0xf6, 0xbf, 0x7f, 0xed, 0x90, 0x4f, 0x46, 0xa3, 0xbf
	};
	const Bytes coded = {
		0x84, 0xc7, 0x3b, 0xfc, 0xe1, 0xa1, 0x43, 0x04, 0x02, 0x20, 0x00,
		0x00, 0x41, 0x0d, 0xbb, 0x86, 0xf4, 0x31, 0x7f, 0xff, 0x88, 0xff,
		0x37, 0x47, 0x1a, 0xdb, 0x6a, 0xdf, 0xff, 0xac
	};
	Bytes bits, out, back;
	std::vector<u32> cx(256, 0);
	for (unsigned char c : in)
		for (int k = 7; k >= 0; k--)
			bits.push_back((c >> k) & 1);
	jbig2_mq_encode(bits.data(), cx.data(), bits.size(), 1, &out);
	EXPECT_EQ(out, coded);
	jbig2_mq_decode(coded.data(), coded.size(), cx.data(), cx.size(), 1, &back);
	EXPECT_EQ(back, bits);
}

/* the MQ coder on random decisions in a few contexts, of each length
   to 120: the decoder gives each decision back, the last ones too (the
   decoder adds no 1 bits to C at the marker at the end) */
TEST(Jbig2, MqRoundTrip)
{
	std::mt19937 rng(1);
	for (int it = 0; it < 20000; it++) {
		size_t n = 1 + rng() % 120;
		u32 ncx = 1 + rng() % 8, p = rng() % 100;
		Bytes d(n), out, back;
		std::vector<u32> cx(n);
		for (size_t i = 0; i < n; i++) {
			d[i] = rng() % 100 < p;
			cx[i] = rng() % ncx;
		}
		jbig2_mq_encode(d.data(), cx.data(), n, ncx, &out);
		jbig2_mq_decode(out.data(), out.size(), cx.data(), n, ncx, &back);
		ASSERT_EQ(back, d) << it;
	}
}

/* codes of the standard tables, as Annex B lists them */
TEST(Jbig2, HuffmanTables)
{
	struct {
		s16 table;
		s32 value;
		s16 oob;
		const char *code;
	} t[] = {
		{1, 15, 0, "01111"},
		{1, 65808, 0, "11100000000000000000000000000000000"},
		{2, 2, 0, "110"},
		{2, 0, 1, "111111"},
		{3, -256, 0, "1111111000000000"},
		{3, -257, 0, "1111111100000000000000000000000000000000"},
		{3, 0, 1, "111110"},
		{6, -1024, 0, "1000000000000"},
		{6, 0, 0, "000000000"},
		{6, -2049, 0, "11111000000000000000000000000000000000"},
		{8, 2, 0, "11010"},
		{8, 0, 1, "01"},
		{8, -3, 0, "111111101"},
		{9, 0, 1, "00"},
		{10, 5, 0, "11111101"},
		{10, 0, 1, "10"},
		{11, 4, 0, "1100"},
		{12, 10, 0, "1111010"},
		{13, 7, 0, "101000"},
		{14, 2, 0, "111"},
		{15, -2, 0, "1100"},
		{15, 25, 0, "1111111" "00000000000000000000000000000000"},
	};
	for (auto &c : t) {
		s32 v = 0;
		EXPECT_EQ(jbig2_std_code(c.table, c.value, c.oob), c.code)
			<< "B." << c.table << " " << c.value;
		EXPECT_EQ(jbig2_std_decode(c.table, c.code, &v), c.oob ? 1 : 0);
		if (!c.oob) {
			EXPECT_EQ(v, c.value);
		}
	}
	/* every value from -3000 to 3000 that a table codes comes back */
	for (s16 table = 1; table <= 15; table++)
		for (s32 v = -3000; v <= 3000; v++) {
			std::string code = jbig2_std_code(table, v, 0);
			s32 back = 0;
			if (code.empty())
				continue;
			ASSERT_EQ(jbig2_std_decode(table, code, &back), 0);
			ASSERT_EQ(back, v) << "B." << table;
		}
	/* B.14 codes only -2 to 2; B.4 does not code 0 */
	EXPECT_TRUE(jbig2_std_code(14, 3, 0).empty());
	EXPECT_TRUE(jbig2_std_code(4, 0, 0).empty());
}

/* the symbol ID Huffman table of the examples in 7.4.3.1.7 */
TEST(Jbig2, SymbolIdTable)
{
	const Bytes coded = {
		0x50, 0x03, 0x35, 0x32, 0x53, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x35, 0x0f,
		0x8b, 0x30, 0x9e, 0xb8, 0x5f, 0x1d, 0xd2, 0x83, 0x00
	};
	const Bytes lens = {
		0, 0, 0, 9, 6, 6, 6, 6, 3, 4, 4, 4, 4, 4, 4, 0,
		7, 9, 8, 7, 5, 5, 5, 5, 5, 5, 3, 6, 7, 4, 7, 7
	};
	Bytes back, enc;
	EXPECT_EQ(jbig2_symcodes_decode(coded.data(), coded.size(), 32, &back),
		  (long)coded.size());
	EXPECT_EQ(back, lens);
	/* the encoder makes the runs of Example 2 (Table 30); its Huffman
	   code for the run codes can be another one of the same size */
	jbig2_symcodes_encode(lens, &enc);
	EXPECT_EQ(enc.size(), coded.size());
	EXPECT_EQ(jbig2_symcodes_decode(enc.data(), enc.size(), 32, &back),
		  (long)enc.size());
	EXPECT_EQ(back, lens);
	/* long runs of 0 and of one length */
	Bytes l2(300, 0);
	for (size_t i = 150; i < 300; i++)
		l2[i] = 9 + (i > 290);
	l2[10] = 2;
	l2[11] = 3;
	l2[12] = 3;
	jbig2_symcodes_encode(l2, &enc);
	EXPECT_GT(jbig2_symcodes_decode(enc.data(), enc.size(), 300, &back), 0);
	EXPECT_EQ(back, l2);
}

/* MMR rows of t4.h, as JBIG2 uses them: a round trip, with and without
   an EOFB, and the octets that the decoder reads */
TEST(Jbig2, MmrRows)
{
	std::mt19937 rng(7);
	const s32 w = 203, h = 61;
	size_t stride = T4_STRIDE(w), used = 0;
	Bytes bits(stride * h, 0), coded, back;
	for (s32 y = 0; y < h; y++)
		for (s32 x = 0; x < w; x++) {
			/* runs that change from row to row a little */
			s32 band = (x + y / 3 + (s32)(rng() % 3)) / 9;
			if ((band & 1) && rng() % 8)
				bits[stride * y + x / 8] |= 0x80 >> (x % 8);
		}
	for (s16 eofb = 0; eofb <= 1; eofb++) {
		t4_mmr_encode(bits.data(), w, h, eofb, &coded);
		ASSERT_FALSE(coded.empty());
		EXPECT_EQ(t4_mmr_decode(coded.data(), coded.size(), w, h, &back,
					&used), h);
		EXPECT_EQ(back, bits);
		EXPECT_EQ(used, coded.size());
		/* more data after it: the decoder stops at the EOFB */
		Bytes more = coded;
		more.push_back(0xff);
		more.push_back(0x12);
		EXPECT_EQ(t4_mmr_decode(more.data(), more.size(), w, h, &back,
					&used), h);
		if (eofb) {
			EXPECT_EQ(used, coded.size());
		}
	}
	/* fewer rows in the data than asked for: the rest is white */
	t4_mmr_encode(bits.data(), w, 10, 1, &coded);
	EXPECT_EQ(t4_mmr_decode(coded.data(), coded.size(), w, h, &back, &used), 10);
	EXPECT_EQ(Bytes(back.begin(), back.begin() + stride * 10),
		  Bytes(bits.begin(), bits.begin() + stride * 10));
	EXPECT_EQ(Bytes(back.begin() + stride * 10, back.end()),
		  Bytes(stride * (h - 10), 0));
	EXPECT_EQ(t4_mmr_decode(coded.data(), coded.size(), 0, h, &back, &used), -1);
}

/* a page of text-like marks: a few glyph shapes, used again and again,
   and a frame */
static Jbig2Bitmap text_page(s32 w, s32 h, unsigned seed)
{
	std::mt19937 rng(seed);
	Jbig2Bitmap bm;
	std::vector<Jbig2Bitmap> glyphs;
	bm.init(w, h, 0);
	for (int g = 0; g < 12; g++) {
		Jbig2Bitmap gl;
		s32 gw = 3 + rng() % 9, gh = 5 + rng() % 9;
		gl.init(gw, gh, 0);
		for (auto &p : gl.px)
			p = rng() % 3 == 0;
		gl.px[0] = 1;
		glyphs.push_back(gl);
	}
	for (s32 y = 4; y + 16 < h; y += 17)
		for (s32 x = 3; x + 14 < w;) {
			const Jbig2Bitmap &g = glyphs[rng() % glyphs.size()];
			s32 base = y + 13 + (s32)(rng() % 3) - 1;
			for (s32 j = 0; j < g.h; j++)
				for (s32 i = 0; i < g.w; i++)
					if (g.px[(size_t)j * g.w + i])
						bm.px[(size_t)(base - g.h + 1 + j) * w + x + i] = 1;
			x += g.w + 1 + (s32)(rng() % 3);
		}
	for (s32 x = 0; x < w; x++)
		bm.px[(size_t)(h - 1) * w + x] = 1;
	for (s32 y = 0; y < h; y++)
		bm.px[(size_t)y * w] = 1;
	return bm;
}

/* the pages that the encoder makes decode to the same bitmap, with the
   same symbol instances, in all its variants */
TEST(Jbig2, EncoderRoundTrip)
{
	Jbig2Bitmap bm = text_page(300, 170, 3);
	for (s16 huff = 0; huff <= 1; huff++)
		for (s16 text = 0; text <= 1; text++)
			for (s16 file = 0; file <= 1; file++) {
				Jbig2EncOptions o;
				std::vector<Jbig2Instance> inst;
				Bytes out;
				Jbig2Decoder d;
				o.huffman = huff;
				o.text = text;
				o.file = file;
				o.xres = o.yres = 7874;
				ASSERT_EQ(jbig2_encode(bm, o, &out, &inst), 0);
				ASSERT_EQ(d.decode(out.data(), out.size()), 0)
					<< huff << text << file;
				ASSERT_EQ(d.pages.size(), 1u);
				const Jbig2Page &p = d.pages[0];
				EXPECT_TRUE(p.done);
				EXPECT_EQ(p.xres, 7874u);
				EXPECT_EQ(p.bitmap.w, bm.w);
				EXPECT_EQ(p.bitmap.h, bm.h);
				EXPECT_TRUE(p.bitmap.px == bm.px) << huff << text << file;
				EXPECT_EQ((bool)p.text_only, (bool)text);
				ASSERT_EQ(p.instances.size(), inst.size());
				for (size_t i = 0; i < inst.size(); i++) {
					EXPECT_EQ(p.instances[i].x, inst[i].x);
					EXPECT_EQ(p.instances[i].y, inst[i].y);
					EXPECT_TRUE(p.instances[i].bm->px == inst[i].bm->px);
				}
				if (text) {
					EXPECT_GT(inst.size(), 100u);
				}
				/* symbol coding is the smaller */
				if (text) {
					Jbig2EncOptions g = o;
					Bytes gen;
					g.text = 0;
					jbig2_encode(bm, g, &gen);
					EXPECT_LT(out.size(), gen.size()) << huff;
				}
			}
}

/* pages of one pel, of white only, of black only, and stripes of 1 row */
TEST(Jbig2, EncoderEdges)
{
	const s32 sizes[][2] = {{1, 1}, {1, 9}, {37, 1}, {64, 64}};
	for (auto &sz : sizes)
		for (unsigned char v = 0; v <= 1; v++)
			for (s16 huff = 0; huff <= 1; huff++) {
				Jbig2Bitmap bm;
				Jbig2EncOptions o;
				Bytes out;
				Jbig2Decoder d;
				bm.init(sz[0], sz[1], v);
				o.huffman = huff;
				o.stripe = sz[1] > 4 ? 3 : 0;
				ASSERT_EQ(jbig2_encode(bm, o, &out), 0);
				ASSERT_EQ(d.decode(out.data(), out.size()), 0);
				ASSERT_EQ(d.pages.size(), 1u);
				EXPECT_TRUE(d.pages[0].bitmap.px == bm.px);
			}
	Jbig2Bitmap none;
	Bytes out;
	EXPECT_EQ(jbig2_encode(none, Jbig2EncOptions(), &out), -1);
}

/* the segments of a sequential stream (no file header), as (header,
   data) pairs */
static std::vector<std::pair<Bytes, Bytes>> segments_of(const Bytes &s)
{
	std::vector<std::pair<Bytes, Bytes>> v;
	size_t p = 0;
	while (p < s.size()) {
		size_t h = p + 5;
		u32 number = (u32)s[p] << 24 | s[p + 1] << 16 | s[p + 2] << 8 | s[p + 3];
		u32 nref = s[h] >> 5, len;
		h += 1 + nref * (number <= 256 ? 1 : number <= 65536 ? 2 : 4);
		h += (s[p + 4] & 0x40) ? 4 : 1;
		len = (u32)s[h] << 24 | s[h + 1] << 16 | s[h + 2] << 8 | s[h + 3];
		h += 4;
		v.push_back({Bytes(s.begin() + p, s.begin() + h),
			     Bytes(s.begin() + h, s.begin() + h + len)});
		p = h + len;
	}
	return v;
}

/* the random-access organisation (D.2), and a page whose height is only
   known from its end of stripe segments */
TEST(Jbig2, Organisations)
{
	Jbig2Bitmap bm = text_page(120, 90, 5);
	Jbig2EncOptions o;
	Bytes seq, ra;
	o.stripe = 20;
	ASSERT_EQ(jbig2_encode(bm, o, &seq), 0);
	/* the segments without the file header (13 octets) */
	seq.erase(seq.begin(), seq.begin() + 13);
	auto segs = segments_of(seq);
	ASSERT_GT(segs.size(), 4u);
	/* D.2: the file header with bit 0 clear, all headers, all data */
	static const unsigned char id[] = {0x97, 0x4a, 0x42, 0x32, 0x0d, 0x0a, 0x1a, 0x0a};
	ra.assign(id, id + 8);
	ra.push_back(0x00);
	ra.insert(ra.end(), {0, 0, 0, 1});
	for (auto &s : segs)
		ra.insert(ra.end(), s.first.begin(), s.first.end());
	for (auto &s : segs)
		ra.insert(ra.end(), s.second.begin(), s.second.end());
	{
		Jbig2Decoder d;
		ASSERT_EQ(d.decode(ra.data(), ra.size()), 0);
		ASSERT_EQ(d.pages.size(), 1u);
		EXPECT_TRUE(d.pages[0].bitmap.px == bm.px);
	}
	/* the page height not known (0xFFFFFFFF) */
	Bytes unk = seq;
	size_t at = segs[0].first.size() + 4;
	unk[at] = unk[at + 1] = unk[at + 2] = unk[at + 3] = 0xff;
	{
		Jbig2Decoder d;
		ASSERT_EQ(d.decode(unk.data(), unk.size()), 0);
		ASSERT_EQ(d.pages.size(), 1u);
		EXPECT_EQ(d.pages[0].bitmap.h, bm.h);
		EXPECT_TRUE(d.pages[0].bitmap.px == bm.px);
	}
	/* the segments given one call each */
	{
		Jbig2Decoder d;
		for (auto &s : segs) {
			Bytes one = s.first;
			one.insert(one.end(), s.second.begin(), s.second.end());
			ASSERT_EQ(d.decode(one.data(), one.size()), 0);
		}
		ASSERT_EQ(d.pages.size(), 1u);
		EXPECT_TRUE(d.pages[0].bitmap.px == bm.px);
	}
}

/* data that is not valid: cut short, or with octets changed. The decoder
   must not fail in a bad way (the address sanitizer checks this). */
TEST(Jbig2, NotValid)
{
	std::mt19937 rng(11);
	std::vector<Bytes> streams;
	streams.push_back(Bytes(annex_h, annex_h + sizeof(annex_h)));
	Jbig2Bitmap bm = text_page(80, 60, 9);
	for (s16 huff = 0; huff <= 1; huff++)
		for (s16 text = 0; text <= 1; text++) {
			Jbig2EncOptions o;
			Bytes out;
			o.huffman = huff;
			o.text = text;
			jbig2_encode(bm, o, &out);
			streams.push_back(out);
		}
	for (const Bytes &s : streams) {
		for (size_t n = 0; n < s.size(); n += 1 + s.size() / 97) {
			Jbig2Decoder d;
			d.decode(s.data(), n);
		}
		for (int k = 0; k < 150; k++) {
			Bytes b = s;
			int changes = 1 + rng() % 4;
			for (int c = 0; c < changes; c++)
				b[rng() % b.size()] = (unsigned char)rng();
			Jbig2Decoder d;
			d.decode(b.data(), b.size());
		}
	}
	Jbig2Decoder d;
	EXPECT_EQ(d.decode(nullptr, 0), 0);
	const Bytes junk = {0x97, 0x4a, 0x42, 0x32, 0x0d, 0x0a, 0x1a, 0x0a, 0x01};
	EXPECT_EQ(d.decode(junk.data(), junk.size()), -1);
}

/* a dictionary that two pages share: given to the decoder first, it
   makes the pages smaller, and they decode the same */
TEST(Jbig2, SharedDictionary)
{
	Jbig2Bitmap a = text_page(200, 80, 21), b = text_page(200, 80, 21);
	/* b: the same glyphs, other lines */
	for (s32 y = 0; y < 40; y++)
		for (s32 x = 0; x < 200; x++)
			std::swap(b.px[(size_t)y * 200 + x], b.px[(size_t)(y + 40) * 200 + x]);
	for (s16 huff = 0; huff <= 1; huff++) {
		Jbig2Dict dict;
		Bytes shared, pa, pb, alone;
		ASSERT_EQ(jbig2_encode_dict({&a, &b}, huff, &dict, &shared), 0);
		ASSERT_FALSE(dict.syms.empty());
		Jbig2EncOptions o;
		o.huffman = huff;
		o.file = 0;
		jbig2_encode(a, o, &alone);
		o.dict = &dict;
		std::vector<Jbig2Instance> ia;
		ASSERT_EQ(jbig2_encode(a, o, &pa, &ia), 0);
		ASSERT_EQ(jbig2_encode(b, o, &pb), 0);
		EXPECT_LT(pa.size(), alone.size());
		for (const Bytes *pg : {&pa, &pb}) {
			Jbig2Decoder d;
			ASSERT_EQ(d.decode(shared.data(), shared.size()), 0);
			ASSERT_EQ(d.decode(pg->data(), pg->size()), 0);
			ASSERT_EQ(d.pages.size(), 1u);
			EXPECT_TRUE(d.pages[0].bitmap.px == (pg == &pa ? a.px : b.px));
			if (pg == &pa) {
				EXPECT_EQ(d.pages[0].instances.size(), ia.size());
			}
		}
		/* without the dictionary the page does not decode */
		Jbig2Decoder d;
		EXPECT_EQ(d.decode(pa.data(), pa.size()), -1);
	}
}

/* a page of glyphs made of strokes (2 or 3 pels wide), as text is.
   With noise 1, each instance has some of its edge pels changed, so
   the instances of a glyph are almost the same but not the same. */
static Jbig2Bitmap stroke_page(s32 w, s32 h, unsigned seed, s16 noise)
{
	std::mt19937 rng(seed);
	Jbig2Bitmap bm;
	std::vector<Jbig2Bitmap> glyphs;
	bm.init(w, h, 0);
	for (int g = 0; g < 10; g++) {
		Jbig2Bitmap gl;
		s32 gw = 8 + rng() % 5, gh = 11 + rng() % 4;
		gl.init(gw, gh, 0);
		/* a vertical stroke, and two horizontal strokes */
		s32 sw = 2 + rng() % 2, vx = rng() % (gw - sw);
		for (s32 j = 0; j < gh; j++)
			for (s32 i = vx; i < vx + sw; i++)
				gl.px[(size_t)j * gw + i] = 1;
		for (int k = 0; k < 2; k++) {
			s32 hy = rng() % (gh - sw);
			for (s32 j = hy; j < hy + sw; j++)
				for (s32 i = 0; i < gw; i++)
					gl.px[(size_t)j * gw + i] = 1;
		}
		glyphs.push_back(gl);
	}
	for (s32 y = 4; y + 18 < h; y += 19)
		for (s32 x = 3; x + 16 < w;) {
			Jbig2Bitmap g = glyphs[rng() % glyphs.size()];
			if (noise) {
				/* change edge pels (pels with a 4-neighbour
				   of the other colour) */
				Jbig2Bitmap e = g;
				for (s32 j = 0; j < g.h; j++)
					for (s32 i = 0; i < g.w; i++) {
						unsigned char v = g.at(i, j);
						if ((g.at(i - 1, j) != v || g.at(i + 1, j) != v ||
						     g.at(i, j - 1) != v || g.at(i, j + 1) != v) &&
						    rng() % 100 < 4)
							e.px[(size_t)j * g.w + i] = !v;
					}
				g = e;
			}
			for (s32 j = 0; j < g.h; j++)
				for (s32 i = 0; i < g.w; i++)
					if (g.px[(size_t)j * g.w + i])
						bm.px[(size_t)(y + j) * w + x + i] = 1;
			x += g.w + 3;
		}
	return bm;
}

/* the count of pels that are different in a and b */
static size_t pels_changed(const Jbig2Bitmap &a, const Jbig2Bitmap &b)
{
	size_t n = 0;
	for (size_t i = 0; i < a.px.size() && i < b.px.size(); i++)
		n += a.px[i] != b.px[i];
	return n;
}

/* lossy symbol coding: fewer symbols, a smaller page, and a decoded
   page that is the same as the symbols the encoder put on it and almost
   the same as the original. With refinement the page is exact. */
TEST(Jbig2, LossySymbols)
{
	Jbig2Bitmap bm = stroke_page(400, 200, 5, 1);
	size_t black = 0;
	for (unsigned char v : bm.px)
		black += v;
	for (s16 huff = 0; huff <= 1; huff++) {
		Jbig2EncOptions o;
		Bytes lossless, lossy;
		std::vector<Jbig2Instance> inst;
		o.huffman = huff;
		ASSERT_EQ(jbig2_encode(bm, o, &lossless), 0);
		o.lossy = 1;
		ASSERT_EQ(jbig2_encode(bm, o, &lossy, &inst), 0);
		EXPECT_LT(lossy.size() * 2, lossless.size()) << huff;
		Jbig2Decoder d;
		ASSERT_EQ(d.decode(lossy.data(), lossy.size()), 0);
		ASSERT_EQ(d.pages.size(), 1u);
		const Jbig2Bitmap &out = d.pages[0].bitmap;
		size_t changed = pels_changed(out, bm);
		EXPECT_GT(changed, 0u);
		EXPECT_LT(changed * 10, black) << huff;
		/* the decoded page is the instances that the encoder gave */
		Jbig2Bitmap drawn;
		drawn.init(bm.w, bm.h, 0);
		for (auto &i : inst)
			for (s32 j = 0; j < i.bm->h; j++)
				for (s32 k = 0; k < i.bm->w; k++)
					if (i.bm->at(k, j) && i.x + k >= 0 && i.x + k < bm.w &&
					    i.y + j >= 0 && i.y + j < bm.h)
						drawn.px[(size_t)(i.y + j) * bm.w + i.x + k] = 1;
		EXPECT_TRUE(drawn.px == out.px) << huff;
		ASSERT_EQ(d.pages[0].instances.size(), inst.size());
		/* a page without noise: lossy coding changes nothing */
		Jbig2Bitmap clean = stroke_page(400, 200, 5, 0);
		Jbig2Decoder dc;
		ASSERT_EQ(jbig2_encode(clean, o, &lossy), 0);
		ASSERT_EQ(dc.decode(lossy.data(), lossy.size()), 0);
		EXPECT_TRUE(dc.pages[0].bitmap.px == clean.px);
		/* a very small match gives a larger page than the default
		   (match 0) */
		Bytes strict;
		o.match = 1;
		ASSERT_EQ(jbig2_encode(bm, o, &strict), 0);
		o.match = 0;
		ASSERT_EQ(jbig2_encode(bm, o, &lossy), 0);
		EXPECT_GT(strict.size(), lossy.size());
		/* refinement: in the text regions, or a refinement region a
		   stripe; both exact */
		for (s16 refine = 1; refine <= 2; refine++) {
			Jbig2EncOptions r = o;
			Bytes ref;
			std::vector<Jbig2Instance> ri;
			Jbig2Decoder dr;
			r.lossy = 0;
			r.refine = refine;
			ASSERT_EQ(jbig2_encode(bm, r, &ref, &ri), 0);
			ASSERT_EQ(dr.decode(ref.data(), ref.size()), 0)
				<< huff << refine;
			ASSERT_EQ(dr.pages.size(), 1u);
			EXPECT_TRUE(dr.pages[0].bitmap.px == bm.px) << huff << refine;
			EXPECT_LT(ref.size(), lossless.size() * 3 / 2) << huff << refine;
			if (refine == 1) {
				ASSERT_EQ(dr.pages[0].instances.size(), ri.size());
				for (size_t i = 0; i < ri.size(); i++) {
					EXPECT_EQ(dr.pages[0].instances[i].x, ri[i].x);
					EXPECT_EQ(dr.pages[0].instances[i].y, ri[i].y);
					EXPECT_TRUE(dr.pages[0].instances[i].bm->px ==
						    ri[i].bm->px);
				}
			} else {
				EXPECT_TRUE(ri.empty());
			}
		}
	}
	/* options that are not valid */
	Jbig2EncOptions bad;
	Bytes out;
	bad.refine = 3;
	EXPECT_EQ(jbig2_encode(bm, bad, &out), -1);
	bad.refine = 0;
	bad.cell = 1;
	EXPECT_EQ(jbig2_encode(bm, bad, &out), -1);
	bad.cell = 17;
	EXPECT_EQ(jbig2_encode(bm, bad, &out), -1);
}

/* a stroke page with a dithered gray ramp in the area a: ordered
   (Bayer 4 by 4, from the page origin) if ordered is 1, else random */
static Jbig2Bitmap halftone_page(const Jbig2Area &a, s16 ordered)
{
	static const int bayer4[4][4] = {
		{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}
	};
	std::mt19937 rng(9);
	Jbig2Bitmap bm = stroke_page(400, 240, 7, 0);
	for (s32 y = a.y; y < a.y + a.h; y++)
		for (s32 x = a.x; x < a.x + a.w; x++) {
			/* the gray level: 0 to 16 from left to right */
			int g = (x - a.x) * 17 / a.w;
			unsigned char v = ordered ? bayer4[y & 3][x & 3] < g
					  : (int)(rng() % 16) < g;
			bm.px[(size_t)y * bm.w + x] = v;
		}
	return bm;
}

/* halftone regions: an ordered dither is lossless, a random dither
   keeps the black pels of each cell. The encoder finds the area. */
TEST(Jbig2, Halftone)
{
	const Jbig2Area a = {64, 96, 192, 96};
	Jbig2Bitmap ordered = halftone_page(a, 1), random = halftone_page(a, 0);
	/* the area that the encoder finds: the ramp, with its white and
	   black ends not in it, and none of the text */
	std::vector<Jbig2Area> found;
	jbig2_find_halftone(ordered, 4, &found);
	ASSERT_EQ(found.size(), 1u);
	EXPECT_GE(found[0].x, a.x);
	EXPECT_GE(found[0].y, a.y);
	EXPECT_LE(found[0].x + found[0].w, a.x + a.w);
	EXPECT_LE(found[0].y + found[0].h, a.y + a.h);
	EXPECT_GE(found[0].w, a.w / 2);
	EXPECT_EQ(found[0].h, a.h);
	jbig2_find_halftone(stroke_page(400, 240, 7, 0), 4, &found);
	EXPECT_TRUE(found.empty());
	jbig2_find_halftone(stroke_page(400, 240, 7, 1), 4, &found);
	EXPECT_TRUE(found.empty());
	for (s16 huff = 0; huff <= 1; huff++) {
		Jbig2EncOptions o;
		Bytes plain, half;
		o.huffman = huff;
		ASSERT_EQ(jbig2_encode(ordered, o, &plain), 0);
		/* the area given, and the area found */
		for (s16 find = 0; find <= 1; find++) {
			Jbig2EncOptions h = o;
			Jbig2Decoder d;
			if (find)
				h.halftone = 1;
			else
				h.halftone_areas = {a};
			ASSERT_EQ(jbig2_encode(ordered, h, &half), 0);
			ASSERT_EQ(d.decode(half.data(), half.size()), 0) << huff << find;
			ASSERT_EQ(d.pages.size(), 1u);
			EXPECT_TRUE(d.pages[0].bitmap.px == ordered.px) << huff << find;
			EXPECT_FALSE(d.pages[0].text_only);
			EXPECT_LT(half.size(), plain.size()) << huff << find;
		}
		/* the text regions also as generic regions */
		Jbig2EncOptions g = o;
		Jbig2Decoder dg;
		g.text = 0;
		g.halftone_areas = {a};
		ASSERT_EQ(jbig2_encode(ordered, g, &half), 0);
		ASSERT_EQ(dg.decode(half.data(), half.size()), 0);
		EXPECT_TRUE(dg.pages[0].bitmap.px == ordered.px) << huff;
		/* a random dither: the same black pels in each cell, the
		   same page outside the area */
		Jbig2EncOptions r = o;
		Jbig2Decoder dr;
		r.halftone_areas = {a};
		ASSERT_EQ(jbig2_encode(random, r, &half), 0);
		ASSERT_EQ(dr.decode(half.data(), half.size()), 0);
		const Jbig2Bitmap &out = dr.pages[0].bitmap;
		EXPECT_GT(pels_changed(out, random), 0u);
		for (s32 y = 0; y < random.h; y++)
			for (s32 x = 0; x < random.w; x++)
				if (x < a.x || y < a.y || x >= a.x + a.w || y >= a.y + a.h) {
					ASSERT_EQ(out.at(x, y), random.at(x, y)) << x << " " << y;
				}
		for (s32 y = a.y; y < a.y + a.h; y += 4)
			for (s32 x = a.x; x < a.x + a.w; x += 4) {
				int n0 = 0, n1 = 0;
				for (s32 j = 0; j < 4; j++)
					for (s32 i = 0; i < 4; i++) {
						n0 += random.at(x + i, y + j);
						n1 += out.at(x + i, y + j);
					}
				ASSERT_EQ(n0, n1) << x << " " << y;
			}
		/* an area that goes past the page, and an area of 3 pels */
		Jbig2EncOptions e = o;
		Jbig2Decoder de;
		e.halftone_areas = {{300, 200, 500, 500}, {0, 0, 3, 1}};
		e.cell = 6;
		ASSERT_EQ(jbig2_encode(ordered, e, &half), 0);
		ASSERT_EQ(de.decode(half.data(), half.size()), 0);
		EXPECT_TRUE(de.pages[0].bitmap.px == ordered.px) << huff;
	}
}

/* append a segment header (7.2) of page 1 with no referred-to
   segments, then data */
static void add_segment(Bytes *o, u32 number, unsigned char type,
			const Bytes &data)
{
	const unsigned char h[] = {
		(unsigned char)(number >> 24), (unsigned char)(number >> 16),
		(unsigned char)(number >> 8), (unsigned char)number, type, 0, 1,
		(unsigned char)(data.size() >> 24), (unsigned char)(data.size() >> 16),
		(unsigned char)(data.size() >> 8), (unsigned char)data.size()
	};
	o->insert(o->end(), h, h + sizeof(h));
	o->insert(o->end(), data.begin(), data.end());
}

/* TPGR (6.3.5.6): the SLTP decisions use the context of Figures 14 and
   15, in which only the reference pel at the current pel is 1 (bit 8 of
   the template 0 context, bit 7 of the template 1 context). A 4 by 3
   refinement region of a white page: row 0 is typical (its pels are
   implicit), rows 1 and 2 are not. The pel (1, 2) has only its top
   left neighbour black: context 8. A decoder that uses context 8 for
   SLTP (bit 3) gives a different page. */
TEST(Jbig2, RefinementTpgrContext)
{
	for (u32 tmpl = 0; tmpl <= 1; tmpl++) {
		/* SLTP 1, SLTP 1, row 1, SLTP 0, row 2 */
		const unsigned char d[] = {1, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0};
		const u32 sltp = tmpl ? 0x0080 : 0x0100;
		const u32 cx[] = {sltp, sltp, 0, 1, 0, 0, sltp, 4, 8, 1, 0};
		Bytes mq, page = {0, 0, 0, 4, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0,
				  0x01, 0, 0};
		Bytes ref = {0, 0, 0, 4, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0};
		Bytes s, none;
		ref.push_back((unsigned char)(tmpl | 2));      /* TPGRON */
		if (!tmpl)
			ref.insert(ref.end(), 4, 0xff);        /* nominal AT */
		jbig2_mq_encode(d, cx, sizeof(d), 8192, &mq);
		ref.insert(ref.end(), mq.begin(), mq.end());
		add_segment(&s, 0, 48, page);
		add_segment(&s, 1, 42, ref);
		add_segment(&s, 2, 49, none);
		Jbig2Decoder dec;
		ASSERT_EQ(dec.decode(s.data(), s.size()), 0) << tmpl;
		ASSERT_EQ(dec.pages.size(), 1u);
		EXPECT_EQ(dec.pages[0].bitmap.px,
			  Bytes({0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0})) << tmpl;
	}
}

/* a generic region segment of page 1 (number 1) for a w by h bitmap,
   arithmetic, template 0, coded with the template 0 pels at their
   nominal places. ext 1: with the flag EXTTEMPLATE and the 12 AT pels
   of the 2018 edition at their nominal places (Figure 3(b)), which are
   the same pels. */
static Bytes generic_t0(const Jbig2Bitmap &bm, s16 ext)
{
	/* the template 0 pels, the most significant context bit first */
	static const int t0[16][2] = {
		{-2, -2}, {-1, -2}, {0, -2}, {1, -2}, {2, -2}, {-3, -1}, {-2, -1},
		{-1, -1}, {0, -1}, {1, -1}, {2, -1}, {3, -1}, {-4, 0}, {-3, 0},
		{-2, 0}, {-1, 0}
	};
	/* Table 5 and Figure 3(b): A1 to A12 */
	static const signed char at12[24] = {
		-2, 0, 0, -2, -2, -1, -1, -2, 1, -2, 2, -1, -3, 0, -4, 0, 2, -2,
		3, -1, -2, -2, -3, -1
	};
	static const signed char at4[8] = {3, -1, -3, -1, 2, -2, -2, -2};
	std::vector<u32> cx;
	Bytes mq, d = {0, 0, 0, (unsigned char)bm.w, 0, 0, 0, (unsigned char)bm.h,
		       0, 0, 0, 0, 0, 0, 0, 0, 0};
	for (s32 y = 0; y < bm.h; y++)
		for (s32 x = 0; x < bm.w; x++) {
			u32 c = 0;
			for (auto &p : t0)
				c = c << 1 | bm.at(x + p[0], y + p[1]);
			cx.push_back(c);
		}
	jbig2_mq_encode(bm.px.data(), cx.data(), cx.size(), 65536, &mq);
	d.push_back(ext ? 0x10 : 0x00);
	if (ext)
		d.insert(d.end(), at12, at12 + 24);
	else
		d.insert(d.end(), at4, at4 + 8);
	d.insert(d.end(), mq.begin(), mq.end());
	return d;
}

/* the extended generic template (EXTTEMPLATE, 2018 edition): with its
   AT pels at their nominal places it is the same as template 0, and
   its AT flags field has 24 octets */
TEST(Jbig2, ExtendedTemplate)
{
	Jbig2Bitmap bm = stroke_page(60, 40, 3, 1);
	for (s16 ext = 0; ext <= 1; ext++) {
		Bytes s, none, page = {0, 0, 0, 60, 0, 0, 0, 40, 0, 0, 0, 0, 0, 0,
				       0, 0, 0x01, 0, 0};
		add_segment(&s, 0, 48, page);
		add_segment(&s, 1, 38, generic_t0(bm, ext));
		add_segment(&s, 2, 49, none);
		Jbig2Decoder d;
		ASSERT_EQ(d.decode(s.data(), s.size()), 0) << ext;
		ASSERT_EQ(d.pages.size(), 1u);
		EXPECT_TRUE(d.pages[0].bitmap.px == bm.px) << ext;
	}
}

/* a generic region that is larger than its coded data: the decoder
   stops when it reads far past the end of the data (MQ_PAST_MAX), and
   does not decode the remaining rows from octets that are not there */
TEST(Jbig2, GenericPastEnd)
{
	Jbig2Bitmap bm = stroke_page(60, 40, 3, 1);
	Bytes s, none, page = {0, 0, 0, 200, 0, 0, 0xea, 0x60, 0, 0, 0, 0, 0,
			       0, 0, 0, 0x01, 0, 0};
	Bytes region = generic_t0(bm, 0);
	/* (the region 200 by 60000 pels) */
	region[3] = 200;
	region[6] = 0xea;
	region[7] = 0x60;
	add_segment(&s, 0, 48, page);
	add_segment(&s, 1, 38, region);
	add_segment(&s, 2, 49, none);
	Jbig2Decoder d;
	EXPECT_EQ(d.decode(s.data(), s.size()), -1);
}

/* streams of encoders that do not follow T.88 (the sample software of
   Annex K): export flags that do not add up to the symbols, and a text
   region that does not refer to its symbol dictionary. The decoder
   exports all the symbols and uses the dictionaries before the
   region. */
TEST(Jbig2, SampleSoftwareFaults)
{
	Jbig2Bitmap bm = text_page(120, 60, 8);
	for (s16 huff = 0; huff <= 1; huff++) {
		Jbig2EncOptions o;
		Bytes seq, bad;
		o.huffman = huff;
		o.file = 0;
		o.stripe = 60;
		ASSERT_EQ(jbig2_encode(bm, o, &seq), 0);
		auto segs = segments_of(seq);
		ASSERT_EQ(segs[1].first[4], 0);         /* the dictionary */
		ASSERT_EQ(segs[2].first[4], 6);         /* the text region */
		for (auto &sg : segs) {
			Bytes h = sg.first, data = sg.second;
			if (h[4] == 0 && huff) {
				/* the export runs (B.1) at the end: 0, 0 */
				u32 n = (u32)data[6] << 24 | data[7] << 16 |
					data[8] << 8 | data[9];
				std::string bits = jbig2_std_code(1, 0, 0) +
						   jbig2_std_code(1, (s32)n, 0);
				std::string zero = jbig2_std_code(1, 0, 0) +
						   jbig2_std_code(1, 0, 0);
				data.resize(data.size() - (bits.size() + 7) / 8);
				zero.resize((zero.size() + 7) / 8 * 8, '0');
				for (size_t i = 0; i < zero.size(); i += 8)
					data.push_back((unsigned char)std::stoi(
						zero.substr(i, 8), nullptr, 2));
			}
			if (h[4] == 6) {
				/* no referred-to segments: the number, the
				   type, a count of 0, the page */
				unsigned char page = h[h.size() - 5];
				h.resize(5);
				h.push_back(0);
				h.push_back(page);
			} else {
				h.resize(h.size() - 4);
			}
			for (int k = 3; k >= 0; k--)
				h.push_back((unsigned char)(data.size() >> (8 * k)));
			bad.insert(bad.end(), h.begin(), h.end());
			bad.insert(bad.end(), data.begin(), data.end());
		}
		Jbig2Decoder d;
		ASSERT_EQ(d.decode(bad.data(), bad.size()), 0) << huff;
		ASSERT_EQ(d.pages.size(), 1u);
		EXPECT_TRUE(d.pages[0].bitmap.px == bm.px) << huff;
		/* the encoder codes these segments again to the same
		   octets */
		Bytes again;
		ASSERT_EQ(jbig2_recode(bad.data(), bad.size(), &again), 0) << huff;
		EXPECT_EQ(again, bad) << huff;
	}
}

/* the extended template in the encoder: each generic region has
   EXTTEMPLATE and the 12 nominal AT pels, and the page decodes */
TEST(Jbig2, EncoderExtendedTemplate)
{
	Jbig2Bitmap bm = stroke_page(90, 50, 4, 1);
	Jbig2EncOptions o;
	Bytes out;
	o.text = 0;
	o.file = 0;
	o.ext_template = 1;
	ASSERT_EQ(jbig2_encode(bm, o, &out), 0);
	size_t n = 0;
	for (auto &sg : segments_of(out))
		if (sg.first[4] == 38) {
			ASSERT_GE(sg.second.size(), 42u);
			EXPECT_EQ(sg.second[17], 0x10);
			EXPECT_EQ((signed char)sg.second[18], -2);
			EXPECT_EQ((signed char)sg.second[41], -1);
			n++;
		}
	EXPECT_EQ(n, 2u);
	Jbig2Decoder d;
	ASSERT_EQ(d.decode(out.data(), out.size()), 0);
	ASSERT_EQ(d.pages.size(), 1u);
	EXPECT_TRUE(d.pages[0].bitmap.px == bm.px);
}

/* a page of text_page() with a colour for each pel: a colour for each
   band of 30 columns (default colours and colours that are not), and
   for each mark of the frame (column 0) a colour of its own row, so
   that the frame is one part of more than one colour */
static std::vector<u32> colour_page(const Jbig2Bitmap &bm)
{
	static const u32 band[5] = {0x000000, 0xff0000, 0x123456, 0x00cc00,
				    0xabcdef};
	std::vector<u32> c(bm.px.size());
	for (s32 y = 0; y < bm.h; y++)
		for (s32 x = 0; x < bm.w; x++)
			c[(size_t)y * bm.w + x] = x == 0 ? (y & 1 ? 0x0000ff : 0x777777)
					       : band[(x / 30) % 5];
	return c;
}

/* the colour extension (Amendment 3) in the encoder and the decoder:
   each pel of value 1 has its colour on the decoded page, the symbol
   instances have the colour of their part, and the pels of value 0
   have no colour */
TEST(Jbig2, ColourRoundTrip)
{
	Jbig2Bitmap bm = text_page(200, 90, 5);
	std::vector<u32> col = colour_page(bm);
	for (s16 text = 0; text <= 1; text++)
		for (s16 huff = 0; huff <= 1; huff++)
			for (s16 refine = 0; refine <= 1; refine++) {
				Jbig2EncOptions o;
				Bytes out;
				std::vector<Jbig2Instance> ins;
				o.text = text;
				o.huffman = huff;
				o.refine = refine;
				o.ext_template = !huff;
				o.colour = &col;
				ASSERT_EQ(jbig2_encode(bm, o, &out, &ins), 0);
				EXPECT_EQ(out[8], 0x09);        /* D.4.2 bit 3 */
				Jbig2Decoder d;
				ASSERT_EQ(d.decode(out.data(), out.size()), 0)
					<< text << huff << refine;
				ASSERT_EQ(d.pages.size(), 1u);
				const Jbig2Page &pg = d.pages[0];
				EXPECT_EQ(pg.coloured, 1);
				EXPECT_TRUE(pg.bitmap.px == bm.px) << text << huff << refine;
				ASSERT_EQ(pg.colour.size(), bm.px.size());
				size_t bad = 0;
				for (size_t i = 0; i < bm.px.size(); i++)
					bad += bm.px[i] ? pg.colour[i] != col[i]
							: pg.colour[i] != JBIG2_NO_COLOUR;
				EXPECT_EQ(bad, 0u) << text << huff << refine;
				ASSERT_EQ(pg.instances.size(), ins.size());
				for (size_t i = 0; i < ins.size(); i++) {
					EXPECT_EQ(pg.instances[i].colour, ins[i].colour);
					EXPECT_EQ(pg.instances[i].colour,
						  col[(size_t)ins[i].y * bm.w + ins[i].x +
						      (ins[i].bm->px[0] ? 0 : 1)]);
				}
				std::vector<unsigned char> rgb;
				jbig2_page_rgb(pg, &rgb);
				ASSERT_EQ(rgb.size(), 3 * bm.px.size());
				EXPECT_EQ(rgb[0], 0x77);        /* the frame */
				EXPECT_EQ(rgb[3 * 1], 0xff);    /* white */
			}
	/* not with refine 2 or halftone regions */
	Jbig2EncOptions o;
	Bytes out;
	o.colour = &col;
	o.refine = 2;
	EXPECT_EQ(jbig2_encode(bm, o, &out), -1);
	o.refine = 0;
	o.halftone = 1;
	EXPECT_EQ(jbig2_encode(bm, o, &out), -1);
}

/* a coloured generic region of the T.88 text: GBFGCOLID at the end,
   an index of the default colours or of the colour palette segments
   that the region refers to (in their order). The background is
   transparent, and a region that is not coloured draws as before. */
TEST(Jbig2, ColourPalette)
{
	Jbig2Bitmap bm = stroke_page(40, 20, 6, 0);
	Bytes none, page = {0, 0, 0, 40, 0, 0, 0, 20, 0, 0, 0, 0, 0, 0, 0, 0,
			    0x80, 0, 0};
	/* two palette segments: 2 colours of 16 bits, 1 gray of 8 bits */
	Bytes pal1 = {0x02, 3, 2, 0, 0, 0, 2, 0x11, 0x99, 0x22, 0x99,
		      0x33, 0x99, 0x44, 0, 0x55, 0, 0x66, 0};
	Bytes pal2 = {0x00, 1, 1, 0, 0, 0, 1, 0x80};
	for (u32 id : {4u, 32u, 33u, 34u, 35u}) {
		Bytes s, g = generic_t0(bm, 0);
		g[16] = 8 | 4;          /* COLEXTFLAG, REPLACE */
		for (int k = 3; k >= 0; k--)
			g.push_back((unsigned char)(id >> (8 * k)));
		add_segment(&s, 0, 48, page);
		add_segment(&s, 1, 54, pal1);
		add_segment(&s, 2, 54, pal2);
		/* the region refers to segments 2 and 1 (in that order) */
		const Bytes h = {0, 0, 0, 3, 38, 2 << 5, 2, 1, 1,
				 (unsigned char)(g.size() >> 24), (unsigned char)(g.size() >> 16),
				 (unsigned char)(g.size() >> 8), (unsigned char)g.size()};
		s.insert(s.end(), h.begin(), h.end());
		s.insert(s.end(), g.begin(), g.end());
		add_segment(&s, 4, 49, none);
		Jbig2Decoder d;
		if (id == 35) {         /* not in GBCOLS */
			EXPECT_EQ(d.decode(s.data(), s.size()), -1);
			continue;
		}
		ASSERT_EQ(d.decode(s.data(), s.size()), 0) << id;
		ASSERT_EQ(d.pages.size(), 1u);
		const Jbig2Page &pg = d.pages[0];
		const u32 want = id == 4 ? 0xff0000 : id == 32 ? 0x808080
				 : id == 33 ? 0x112233 : 0x445566;
		EXPECT_EQ(pg.coloured, 1);
		EXPECT_TRUE(pg.bitmap.px == bm.px) << id;
		ASSERT_EQ(pg.colour.size(), bm.px.size());
		for (size_t i = 0; i < bm.px.size(); i++)
			ASSERT_EQ(pg.colour[i], bm.px[i] ? want : JBIG2_NO_COLOUR) << id;
	}
	EXPECT_EQ(jbig2_default_colour(16), 0xffa500u);
	EXPECT_EQ(jbig2_default_colour(32), JBIG2_NO_COLOUR);
}

/* the colour section of the T.88 sample software (conformance stream
   TT8): T.45 data with the RGB value of each instance (NCOMP 3) in the
   place of palette IDs (NCOMP 1). The decoder uses the RGB values. */
TEST(Jbig2, SampleSoftwareColour)
{
	Jbig2Bitmap bm = text_page(120, 40, 9);
	std::vector<u32> col(bm.px.size(), 0x0000ff);
	std::vector<Jbig2Instance> ins;
	Jbig2EncOptions o;
	Bytes seq, bad;
	o.file = 0;
	o.stripe = 40;
	o.colour = &col;
	ASSERT_EQ(jbig2_encode(bm, o, &seq, &ins), 0);
	ASSERT_FALSE(ins.empty());
	for (auto &sg : segments_of(seq)) {
		Bytes h = sg.first, data = sg.second;
		if (h[4] == 6) {
			/* a new colour section: instance i is 0xRRGGBB = i */
			u32 csz = (u32)data[data.size() - 4] << 24 |
				  data[data.size() - 3] << 16 |
				  data[data.size() - 2] << 8 | data[data.size() - 1];
			data.resize(data.size() - csz);
			Bytes cs = {3, 1};
			for (int k = 3; k >= 0; k--)
				cs.push_back((unsigned char)(ins.size() >> (8 * k)));
			for (size_t i = 0; i < ins.size(); i++) {
				cs.push_back(1);
				cs.push_back(0);
				cs.push_back((unsigned char)(i >> 8));
				cs.push_back((unsigned char)i);
			}
			data.insert(data.end(), cs.begin(), cs.end());
			for (int k = 3; k >= 0; k--)
				data.push_back((unsigned char)((cs.size() + 4) >> (8 * k)));
		}
		h.resize(h.size() - 4);
		for (int k = 3; k >= 0; k--)
			h.push_back((unsigned char)(data.size() >> (8 * k)));
		bad.insert(bad.end(), h.begin(), h.end());
		bad.insert(bad.end(), data.begin(), data.end());
	}
	Jbig2Decoder d;
	ASSERT_EQ(d.decode(bad.data(), bad.size()), 0);
	ASSERT_EQ(d.pages.size(), 1u);
	ASSERT_EQ(d.pages[0].instances.size(), ins.size());
	for (size_t i = 0; i < ins.size(); i++)
		EXPECT_EQ(d.pages[0].instances[i].colour, (u32)i);
	EXPECT_TRUE(d.pages[0].bitmap.px == bm.px);
	Bytes again;
	ASSERT_EQ(jbig2_recode(bad.data(), bad.size(), &again), 0);
	EXPECT_EQ(again, bad);
}

/* octets of a string of '0' and '1', padded with 0 bits */
static Bytes octets_of(std::string bits)
{
	Bytes o;
	bits.resize((bits.size() + 7) / 8 * 8, '0');
	for (size_t i = 0; i < bits.size(); i += 8)
		o.push_back((unsigned char)std::stoi(bits.substr(i, 8), nullptr, 2));
	return o;
}

/* the Huffman coding of the T.88 sample software (Annex K, conformance
   streams TT1 and TT2), which is not the coding of the Recommendation:
   a symbol dictionary with MMR data for each symbol (not one collective
   bitmap), and a text region with the symbol ID codes of that software
   (the run code of the code length, then a count) and T = CURT +
   SBSTRIPS. The decoder decodes such segments as that software does
   when they do not decode as the Recommendation tells. */
TEST(Jbig2, SampleSoftwareHuffman)
{
	static const char *const sym[2][2] = {{"11", "10"}, {"101", "111"}};
	Bytes mmr, none, page = {0, 0, 0, 12, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0,
				 0x01, 0, 0};
	for (int k = 0; k < 2; k++) {
		s32 w = (s32)strlen(sym[k][0]);
		Bytes bits(T4_STRIDE(w) * 2, 0), m;
		for (s32 y = 0; y < 2; y++)
			for (s32 x = 0; x < w; x++)
				if (sym[k][y][x] == '1')
					bits[y * T4_STRIDE(w) + x / 8] |= 0x80 >> (x % 8);
		t4_mmr_encode(bits.data(), w, 2, 1, &m);
		mmr.insert(mmr.end(), m.begin(), m.end());
	}
	/* the dictionary: SDHUFF, B.4, B.2, B.1; 2 symbols of height 2 */
	Bytes dict = {0x00, 0x01, 0, 0, 0, 2, 0, 0, 0, 2};
	std::string b = jbig2_std_code(4, 2, 0) + jbig2_std_code(2, 2, 0) +
			jbig2_std_code(2, 1, 0) + jbig2_std_code(2, 0, 1) +
			jbig2_std_code(1, (s32)mmr.size(), 0);
	Bytes o = octets_of(b);
	dict.insert(dict.end(), o.begin(), o.end());
	dict.insert(dict.end(), mmr.begin(), mmr.end());
	o = octets_of(jbig2_std_code(1, 0, 0) + jbig2_std_code(1, 2, 0));
	dict.insert(dict.end(), o.begin(), o.end());
	/* the text region: 12 by 3 at (0, 0), SBHUFF, 1 strip, BOTTOMLEFT,
	   B.6, B.8, B.11; 2 instances */
	Bytes text = {0, 0, 0, 12, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0,
		      0x00, 0x01, 0x00, 0x00, 0, 0, 0, 2};
	/* run code 1 has length 1 (code 0), the other run codes length 0;
	   each symbol has code length 1: codes 00 and 01 */
	b = "0000" "0001" + std::string(33 * 4, '0') + "0" "0";
	o = octets_of(b);
	text.insert(text.end(), o.begin(), o.end());
	/* STRIPT -1, DT 1; S 1 (symbol 0), DS 2 (symbol 1), OOB */
	b = jbig2_std_code(11, 1, 0) + jbig2_std_code(11, 1, 0) +
	    jbig2_std_code(6, 1, 0) + "00" + jbig2_std_code(8, 2, 0) + "01" +
	    jbig2_std_code(8, 0, 1);
	o = octets_of(b);
	text.insert(text.end(), o.begin(), o.end());
	Bytes s;
	add_segment(&s, 0, 48, page);
	add_segment(&s, 1, 0, dict);
	add_segment(&s, 2, 6, text);
	add_segment(&s, 3, 49, none);
	Jbig2Decoder d;
	ASSERT_EQ(d.decode(s.data(), s.size()), 0);
	ASSERT_EQ(d.pages.size(), 1u);
	/* T = CURT + SBSTRIPS = 1: the bottom rows of the symbols are row
	   1. Symbol 0 at S 1, symbol 1 at S 1 + 1 + 2 = 4. */
	EXPECT_EQ(rows_of(d.pages[0].bitmap),
		  std::vector<std::string>({".##.#.#.....", ".#..###.....",
					    "............"}));
	/* the encoder codes the segments again to the same octets: the
	   MMR data of each symbol, with its EOFB */
	Bytes again;
	ASSERT_EQ(jbig2_recode(s.data(), s.size(), &again), 0);
	EXPECT_EQ(again, s);
}

/* the data stream of H.1, decoded and coded again: the encoder makes the
   same octets for each of its 14 segments with coded data (Huffman, MMR,
   arithmetic coding, TPGD, halftone, refinement and aggregation) */
TEST(Jbig2, RecodeAnnexH)
{
	Bytes again;
	u32 n = 0;
	ASSERT_EQ(jbig2_recode(annex_h, sizeof(annex_h), &again, &n), 0);
	EXPECT_EQ(n, 14u);
	EXPECT_EQ(again, Bytes(annex_h, annex_h + sizeof(annex_h)));
	/* data that is cut short (in the text region of page 3) does not
	   recode */
	Bytes bad(annex_h, annex_h + sizeof(annex_h));
	bad.resize(bad.size() - 30);
	EXPECT_EQ(jbig2_recode(bad.data(), bad.size(), &again), -1);
}

/* the output of the encoder, with each of its options, decoded and
   coded again: the same octets */
TEST(Jbig2, RecodeEncoderOutput)
{
	Jbig2Bitmap bm = text_page(200, 120, 11);
	std::vector<u32> col = colour_page(bm);
	Jbig2Area a;
	a.x = 16;
	a.y = 48;
	a.w = 64;
	a.h = 48;
	Jbig2Bitmap ht = halftone_page(a, 1);
	for (int c = 0; c < 2 * 2 * 9; c++) {
		Jbig2EncOptions o;
		Bytes out, again;
		const Jbig2Bitmap *page = &bm;
		s16 kind = c / 4;
		o.huffman = c & 1;
		o.file = (c >> 1) & 1;
		switch (kind) {
		case 0: break;
		case 1: o.text = 0; break;
		case 2: o.lossy = 1; break;
		case 3: o.refine = 1; break;
		case 4: o.refine = 2; break;
		case 5: o.ext_template = 1; o.text = 0; break;
		case 6: o.colour = &col; break;
		case 7: o.halftone_areas.push_back(a); page = &ht; break;
		default: o.colour = &col; o.refine = 1; break;
		}
		ASSERT_EQ(jbig2_encode(*page, o, &out), 0) << c;
		ASSERT_EQ(jbig2_recode(out.data(), out.size(), &again), 0) << c;
		EXPECT_EQ(again, out) << c;
	}
}

/* the conformance streams of T.88 Annex K (ITU does not permit them in
   the source tree): if DMODEM_T88_CONFORMANCE is the directory of the
   streams, each one decodes, and the encoder codes it again to the same
   octets */
TEST(Jbig2, ConformanceStreams)
{
	static const char *const names[] = {
		"codeStreamTest1_TT1", "codeStreamTest1_TT2",
		"codeStreamTest1_TT3", "codeStreamTest1_TT4",
		"codeStreamTest1_TT5", "codeStreamTest2_TT6",
		"codeStreamTest1_TT7", "codeStreamTest3_TT8",
		"F01_200_TT9", "F01_200_TT10"
	};
	const char *dir = getenv("DMODEM_T88_CONFORMANCE");
	if (!dir || !*dir)
		GTEST_SKIP() << "DMODEM_T88_CONFORMANCE is not set";
	for (const char *n : names) {
		std::string path = std::string(dir) + "/" + n + ".jb2";
		FILE *f = fopen(path.c_str(), "rb");
		Bytes in, again;
		int ch;
		ASSERT_NE(f, nullptr) << path;
		while ((ch = fgetc(f)) != EOF)
			in.push_back((unsigned char)ch);
		fclose(f);
		Jbig2Decoder d;
		EXPECT_EQ(d.decode(in.data(), in.size()), 0) << n;
		ASSERT_EQ(jbig2_recode(in.data(), in.size(), &again), 0) << n;
		EXPECT_EQ(again, in) << n;
	}
}

/* the pages count against the decoder's budget, in one call and in the
   next ones */
TEST(Jbig2, PagesBudget)
{
	/* page information: 1000 by 500 pels */
	auto page = [](unsigned char n) {
		return Bytes{0, 0, 0, n, 0x30, 0, n, 0, 0, 0, 19,
			     0, 0, 0x03, 0xe8, 0, 0, 0x01, 0xf4,
			     0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
	};
	Jbig2Decoder d;
	d.budget = 1200000;
	Bytes two = page(1);
	const Bytes b = page(2), c = page(3);
	two.insert(two.end(), b.begin(), b.end());
	EXPECT_EQ(d.decode(two.data(), two.size()), 0);
	EXPECT_EQ(d.decode(c.data(), c.size()), -1);
	EXPECT_EQ(d.pages.size(), 2u);
	EXPECT_EQ(d.budget, 200000);
}
