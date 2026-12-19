/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    zstd_bomb_test.cpp - the zstd decoder's limits (zstd_codec.h)
 *                         against frames that a far end makes by hand:
 *                         a block that gives more than
 *                         Block_Maximum_Size (RFC 8878 3.1.1.2), a
 *                         frame that gives more than its content size
 *                         and a frame with a window larger than the
 *                         agreed one.  No libzstd is necessary.
 *
 */

#include <vector>

#include <gtest/gtest.h>

#include "zstd_codec.h"

using namespace dlink;

namespace {

using B = std::vector<u8>;

constexpr size_t MAX_BLOCK = 128 * 1024;

/* the frame's magic number and a frame header without a content size,
   the window 1 << wlog */
B frame_start(int wlog)
{
	return B{ 0x28, 0xB5, 0x2F, 0xFD, 0x00,
		  static_cast<u8>((wlog - 10) << 3) };
}

/* a block header into f: its type, its size and the last flag */
void block_header(B *f, int type, u32 size, bool last)
{
	u32 h = size << 3 | static_cast<u32>(type) << 1 | (last ? 1 : 0);
	f->push_back(static_cast<u8>(h));
	f->push_back(static_cast<u8>(h >> 8));
	f->push_back(static_cast<u8>(h >> 16));
}

/* a raw block of 8 octets into f: a match history for the next block */
void history_block(B *f)
{
	block_header(f, 0, 8, false);
	for (u8 c = 'a'; c <= 'h'; c++)
		f->push_back(c);
}

/* the last block into f: a compressed block of ns sequences, each a
   match of the match length code mlc at a repeat offset (RLE tables,
   no literals, no bits to read) */
void bomb_block(B *f, u32 ns, u8 mlc)
{
	B b;
	b.push_back(0x00);                      /* literals: raw, none */
	if (ns < 128) {
		b.push_back(static_cast<u8>(ns));
	} else if (ns < 0x7F00) {
		b.push_back(static_cast<u8>((ns >> 8) + 128));
		b.push_back(static_cast<u8>(ns));
	} else {
		b.push_back(0xFF);
		b.push_back(static_cast<u8>(ns - 0x7F00));
		b.push_back(static_cast<u8>((ns - 0x7F00) >> 8));
	}
	b.push_back(0x54);                      /* LL, OF, ML: RLE */
	b.push_back(0x00);                      /* LL code 0: no literals */
	b.push_back(0x00);                      /* OF code 0: a repeat */
	b.push_back(mlc);
	b.push_back(0x01);                      /* the bit stream's marker */
	block_header(f, 2, static_cast<u32>(b.size()), true);
	f->insert(f->end(), b.begin(), b.end());
}

/* the result of a frame through a decoder */
struct Result {
	bool error = false;
	size_t out = 0;
};

/* frame f through a decoder (window 1 << wlog) one octet at a time, the
   output drained after each octet, as the link layer does */
Result decode(const B &f, int wlog = ZSTD_WINDOW_LOG)
{
	Zstd d;
	Result r;
	EXPECT_EQ(d.init(static_cast<s16>(wlog)), 0);
	u8 buf[4096];
	for (u8 c : f) {
		if (d.decode(c) < 0) {
			r.error = true;
			break;
		}
		s16 n;
		while ((n = d.out(buf, sizeof(buf))) > 0)
			r.out += static_cast<size_t>(n);
	}
	return r;
}

} // namespace

/* the 29-octet frame of the report: 98,000 sequences in one 9-octet
   block.  Without a limit it gives 3,332,008 octets; now the decoder
   stops it at Block_Maximum_Size */
TEST(ZstdBomb, BlockOutputLimited)
{
	B f = frame_start(ZSTD_WINDOW_LOG);
	history_block(&f);
	bomb_block(&f, 98000, 31);
	ASSERT_EQ(f.size(), 29u);
	Result r = decode(f);
	EXPECT_TRUE(r.error);
	EXPECT_LE(r.out, MAX_BLOCK + 8);
}

/* the same with the longest match code (65,539 octets or more each):
   about 12.8 GB without a limit; now an error at once */
TEST(ZstdBomb, LongestMatchLimited)
{
	B f = frame_start(ZSTD_WINDOW_LOG);
	history_block(&f);
	bomb_block(&f, 98000, 52);
	Result r = decode(f);
	EXPECT_TRUE(r.error);
	EXPECT_LE(r.out, MAX_BLOCK + 8);
}

/* a block that gives Block_Maximum_Size or a little less is correct:
   3,855 matches of 34 octets (131,070); one match more (131,104) is
   too much */
TEST(ZstdBomb, BlockAtTheLimit)
{
	B f = frame_start(ZSTD_WINDOW_LOG);
	history_block(&f);
	bomb_block(&f, 3855, 31);
	Result r = decode(f);
	EXPECT_FALSE(r.error);
	EXPECT_EQ(r.out, 8u + 3855u * 34u);

	B g = frame_start(ZSTD_WINDOW_LOG);
	history_block(&g);
	bomb_block(&g, 3856, 31);
	r = decode(g);
	EXPECT_TRUE(r.error);
}

/* a frame cannot give more than its content size: a single-segment
   frame that says 16 octets, then an RLE block of 100 */
TEST(ZstdBomb, ContentSizeLimited)
{
	B f{ 0x28, 0xB5, 0x2F, 0xFD, 0x20, 16 };
	block_header(&f, 1, 100, true);
	f.push_back('x');
	Result r = decode(f);
	EXPECT_TRUE(r.error);
	EXPECT_EQ(r.out, 0u);

	B g{ 0x28, 0xB5, 0x2F, 0xFD, 0x20, 16 };
	block_header(&g, 1, 16, true);
	g.push_back('x');
	r = decode(g);
	EXPECT_FALSE(r.error);
	EXPECT_EQ(r.out, 16u);
}

/* a frame cannot set a window larger than the agreed one (init()'s):
   64 kB and 8 MB against 32 kB are errors, 32 kB and 16 kB are not */
TEST(ZstdBomb, WindowLimited)
{
	for (int wlog : { 16, 23 }) {
		B f = frame_start(wlog);
		block_header(&f, 0, 0, true);
		EXPECT_TRUE(decode(f, ZSTD_WINDOW_LOG).error) << wlog;
	}
	for (int wlog : { 14, 15 }) {
		B f = frame_start(wlog);
		history_block(&f);
		block_header(&f, 0, 0, true);
		Result r = decode(f, ZSTD_WINDOW_LOG);
		EXPECT_FALSE(r.error) << wlog;
		EXPECT_EQ(r.out, 8u) << wlog;
	}
}
