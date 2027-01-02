/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    t4.cpp - ITU-T T.4 (modified Huffman, modified READ) and T.6 (MMR)
 *           coding of fax pages
 *
 *    Pages are kept as bitmaps; the decoders work on the changing
 *    elements of the rows (where the colour changes), as T.4 4.2 does.
 *
 */

#include <cstdlib>
#include <cstring>
#include <mutex>

#include "dm_types.h"
#include "reinit.h"
#include "t4.h"

namespace dsp {


/*
 *    the code tables (T.4 Tables 1-4), as the bits go out
 */

struct code {
	s16 run;
	const char *bits;
};

static constexpr struct code white_codes[] = {
	{0, "00110101"}, {1, "000111"}, {2, "0111"}, {3, "1000"},
	{4, "1011"}, {5, "1100"}, {6, "1110"}, {7, "1111"},
	{8, "10011"}, {9, "10100"}, {10, "00111"}, {11, "01000"},
	{12, "001000"}, {13, "000011"}, {14, "110100"}, {15, "110101"},
	{16, "101010"}, {17, "101011"}, {18, "0100111"}, {19, "0001100"},
	{20, "0001000"}, {21, "0010111"}, {22, "0000011"}, {23, "0000100"},
	{24, "0101000"}, {25, "0101011"}, {26, "0010011"}, {27, "0100100"},
	{28, "0011000"}, {29, "00000010"}, {30, "00000011"}, {31, "00011010"},
	{32, "00011011"}, {33, "00010010"}, {34, "00010011"}, {35, "00010100"},
	{36, "00010101"}, {37, "00010110"}, {38, "00010111"}, {39, "00101000"},
	{40, "00101001"}, {41, "00101010"}, {42, "00101011"}, {43, "00101100"},
	{44, "00101101"}, {45, "00000100"}, {46, "00000101"}, {47, "00001010"},
	{48, "00001011"}, {49, "01010010"}, {50, "01010011"}, {51, "01010100"},
	{52, "01010101"}, {53, "00100100"}, {54, "00100101"}, {55, "01011000"},
	{56, "01011001"}, {57, "01011010"}, {58, "01011011"}, {59, "01001010"},
	{60, "01001011"}, {61, "00110010"}, {62, "00110011"}, {63, "00110100"},
	{64, "11011"}, {128, "10010"}, {192, "010111"}, {256, "0110111"},
	{320, "00110110"}, {384, "00110111"}, {448, "01100100"},
	{512, "01100101"}, {576, "01101000"}, {640, "01100111"},
	{704, "011001100"}, {768, "011001101"}, {832, "011010010"},
	{896, "011010011"}, {960, "011010100"}, {1024, "011010101"},
	{1088, "011010110"}, {1152, "011010111"}, {1216, "011011000"},
	{1280, "011011001"}, {1344, "011011010"}, {1408, "011011011"},
	{1472, "010011000"}, {1536, "010011001"}, {1600, "010011010"},
	{1664, "011000"}, {1728, "010011011"},
	{-1, nullptr}
};

static constexpr struct code black_codes[] = {
	{0, "0000110111"}, {1, "010"}, {2, "11"}, {3, "10"}, {4, "011"},
	{5, "0011"}, {6, "0010"}, {7, "00011"}, {8, "000101"}, {9, "000100"},
	{10, "0000100"}, {11, "0000101"}, {12, "0000111"}, {13, "00000100"},
	{14, "00000111"}, {15, "000011000"}, {16, "0000010111"},
	{17, "0000011000"}, {18, "0000001000"}, {19, "00001100111"},
	{20, "00001101000"}, {21, "00001101100"}, {22, "00000110111"},
	{23, "00000101000"}, {24, "00000010111"}, {25, "00000011000"},
	{26, "000011001010"}, {27, "000011001011"}, {28, "000011001100"},
	{29, "000011001101"}, {30, "000001101000"}, {31, "000001101001"},
	{32, "000001101010"}, {33, "000001101011"}, {34, "000011010010"},
	{35, "000011010011"}, {36, "000011010100"}, {37, "000011010101"},
	{38, "000011010110"}, {39, "000011010111"}, {40, "000001101100"},
	{41, "000001101101"}, {42, "000011011010"}, {43, "000011011011"},
	{44, "000001010100"}, {45, "000001010101"}, {46, "000001010110"},
	{47, "000001010111"}, {48, "000001100100"}, {49, "000001100101"},
	{50, "000001010010"}, {51, "000001010011"}, {52, "000000100100"},
	{53, "000000110111"}, {54, "000000111000"}, {55, "000000100111"},
	{56, "000000101000"}, {57, "000001011000"}, {58, "000001011001"},
	{59, "000000101011"}, {60, "000000101100"}, {61, "000001011010"},
	{62, "000001100110"}, {63, "000001100111"},
	{64, "0000001111"}, {128, "000011001000"}, {192, "000011001001"},
	{256, "000001011011"}, {320, "000000110011"}, {384, "000000110100"},
	{448, "000000110101"}, {512, "0000001101100"}, {576, "0000001101101"},
	{640, "0000001001010"}, {704, "0000001001011"}, {768, "0000001001100"},
	{832, "0000001001101"}, {896, "0000001110010"}, {960, "0000001110011"},
	{1024, "0000001110100"}, {1088, "0000001110101"},
	{1152, "0000001110110"}, {1216, "0000001110111"},
	{1280, "0000001010010"}, {1344, "0000001010011"},
	{1408, "0000001010100"}, {1472, "0000001010101"},
	{1536, "0000001011010"}, {1600, "0000001011011"},
	{1664, "0000001100100"}, {1728, "0000001100101"},
	{-1, nullptr}
};

/* make-up codes for both colours (Table 3) */
static constexpr struct code ext_codes[] = {
	{1792, "00000001000"}, {1856, "00000001100"}, {1920, "00000001101"},
	{1984, "000000010010"}, {2048, "000000010011"}, {2112, "000000010100"},
	{2176, "000000010101"}, {2240, "000000010110"}, {2304, "000000010111"},
	{2368, "000000011100"}, {2432, "000000011101"}, {2496, "000000011110"},
	{2560, "000000011111"},
	{-1, nullptr}
};

/* two dimensional modes (Table 4); the vertical ones by their offset */
enum { M_PASS = 100, M_HORIZ, M_V0 = 110,     /* M_V0 + d, d -3..3 */
       M_UNC = 120 };                           /* uncompressed mode */

static const struct code mode_codes[] = {
	{M_PASS, "0001"}, {M_HORIZ, "001"},
	{M_V0, "1"}, {M_V0 + 1, "011"}, {M_V0 + 2, "000011"},
	{M_V0 + 3, "0000011"}, {M_V0 - 1, "010"}, {M_V0 - 2, "000010"},
	{M_V0 - 3, "0000010"},
	{M_UNC, "0000001111"},          /* the 2-D extension 111 (Table 5) */
	{-1, nullptr}
};

/* the entrance to the uncompressed mode on a one dimensional row
   (Table 5): in the trees of both colours, as a run of this length */
#define RUN_UNC 30000
static const struct code unc_1d_code[] = {
	{RUN_UNC, "000000001111"},
	{-1, nullptr}
};

#define EOL_BITS        12      /* 000000000001 */

/* a code as a number: its len lowest bits, the first one the highest */
struct RunCode {
	u16 code;
	s16 len;
};

/* the code of run in table t as a number (len 0 if it has none) */
static constexpr RunCode run_code_of(const struct code *t, s16 run)
{
	RunCode r = { 0, 0 };
	for (; t->bits; t++)
		if (t->run == run)
			for (const char *b = t->bits; *b; b++) {
				r.code = static_cast<u16>(r.code << 1 |
							  (*b - '0'));
				r.len++;
			}
	return r;
}

/* the MH codes by run, made at compile time: term[black][run], the
   terminating codes (runs 0 to 63); makeup[black][m], the make-up code
   of the run m * 64 (m 1 to 40; Table 3's from 1792, for the two
   colours) */
struct RunCodes {
	RunCode term[2][64] = {};
	RunCode makeup[2][41] = {};
	bool ok = true;         /* each code is there, 16 bits at most */

	/* fills the tables from white_codes, black_codes and ext_codes */
	constexpr RunCodes()
	{
		for (s16 b = 0; b < 2; b++) {
			const struct code *t = b ? black_codes : white_codes;
			for (s16 r = 0; r < 64; r++)
				term[b][r] = run_code_of(t, r);
			for (s16 m = 1; m <= 40; m++)
				makeup[b][m] = run_code_of(
					m * 64 > 1728 ? ext_codes : t,
					static_cast<s16>(m * 64));
			for (s16 r = 0; r < 64; r++)
				if (term[b][r].len < 1 || term[b][r].len > 16)
					ok = false;
			for (s16 m = 1; m <= 40; m++)
				if (makeup[b][m].len < 1 ||
				    makeup[b][m].len > 16)
					ok = false;
		}
	}
};
static constexpr RunCodes run_codes;
static_assert(run_codes.ok, "an MH code is not in the tables");


/*
 *    decoding trees, built from the tables once
 */

#define TREE_MAX 512

struct tree {
	s16 next[TREE_MAX][2];          /* 0: none */
	s16 value[TREE_MAX];            /* -1: inner node */
	s16 n;
};

static struct tree white_tree, black_tree, mode_tree;
static std::once_flag trees_once;

/* the codes of a table into a decoding tree */
static void tree_add(struct tree *t, const struct code *c)
{
	for (; c->bits; c++) {
		s16 node = 0;
		const char *b;
		for (b = c->bits; *b; b++) {
			s16 k = *b - '0';
			if (!t->next[node][k]) {
				t->next[node][k] = static_cast<s16>(t->n);
				t->value[t->n] = -1;
				t->n++;
			}
			node = t->next[node][k];
		}
		t->value[node] = static_cast<s16>(c->run);
	}
}

/* the decoding trees from the tables (once, by std::call_once) */
static void trees_build(void)
{
	struct tree *t[] = { &white_tree, &black_tree, &mode_tree };
	s16 k;
	for (k = 0; k < 3; k++) {
		zero(*t[k]);
		t[k]->n = 1;
		t[k]->value[0] = -1;
	}
	tree_add(&white_tree, white_codes);
	tree_add(&white_tree, ext_codes);
	tree_add(&white_tree, unc_1d_code);
	tree_add(&black_tree, black_codes);
	tree_add(&black_tree, ext_codes);
	tree_add(&black_tree, unc_1d_code);
	tree_add(&mode_tree, mode_codes);
}


/*
 *    pages and bit strings
 */

/* an empty page width_ pels wide; fine_: 196 lines per inch.  0 */
s16 T4Page::init(s16 width_, s16 fine_)
{
	reinit(*this);
	width = width_;
	fine = fine_;
	return 0;
}

/* free the rows */
void T4Page::release()
{
	free_buffer(bits);
	free_buffer(pix);
	free_buffer(file);
	rows = cap = 0;
	comps = 0;
}

/* (t4.h) scaled or centred to width, as fit() does, then dithered */
void T4Page::set_pix(const unsigned char *pix_, s16 comps_, u32 w, u32 h)
{
	bits.clear();
	rows = cap = 0;
	comps = comps_;
	pix.assign(static_cast<size_t>(width) * h * comps, 255);
	for (u32 y = 0; y < h; y++) {
		unsigned char *o = pix.data() + static_cast<size_t>(y) * width * comps;
		const unsigned char *s = pix_ + static_cast<size_t>(y) * w * comps;
		for (s16 x = 0; x < width; x++) {
			s32 sx = static_cast<s32>(w) > width ?
				static_cast<s32>(static_cast<u64>(x) * w / width) :
				x - (width - static_cast<s32>(w)) / 2;
			if (sx >= 0 && sx < static_cast<s32>(w))
				memcpy(o + x * comps, s + static_cast<size_t>(sx) * comps, comps);
		}
	}
	for (u32 y = 0; y < h; y++)
		if (!add_row(nullptr))
			break;
	dither();
}

/* (t4.h) Bayer's 8x8 threshold matrix against each pel's lightness */
void T4Page::dither()
{
	static const unsigned char bayer[8][8] = {
		{0, 32, 8, 40, 2, 34, 10, 42}, {48, 16, 56, 24, 50, 18, 58, 26},
		{12, 44, 4, 36, 14, 46, 6, 38}, {60, 28, 52, 20, 62, 30, 54, 22},
		{3, 35, 11, 43, 1, 33, 9, 41}, {51, 19, 59, 27, 49, 17, 57, 25},
		{15, 47, 7, 39, 13, 45, 5, 37}, {63, 31, 55, 23, 61, 29, 53, 21},
	};
	s16 stride = T4_STRIDE(width);
	if (!comps || pix.size() < static_cast<size_t>(width) * rows * comps)
		return;
	for (s32 y = 0; y < rows; y++) {
		unsigned char *r = bits.data() + static_cast<size_t>(y) * stride;
		const unsigned char *s = pix.data() + static_cast<size_t>(y) * width * comps;
		memset(r, 0, stride);
		for (s16 x = 0; x < width; x++, s += comps) {
			s32 l = comps == 3 ? (299 * s[0] + 587 * s[1] + 114 * s[2]) / 1000 : s[0];
			if (l * 64 < (bayer[y & 7][x & 7] * 2 + 1) * 128)
				r[x >> 3] |= static_cast<unsigned char>(0x80 >> (x & 7));
		}
	}
}

/* a row added at the bottom; NULL: a copy of the last one (white for
   the first).  The new row in the page, NULL when out of memory */
unsigned char *T4Page::add_row(const unsigned char *row)
{
	s16 stride = T4_STRIDE(width);
	unsigned char *r;
	if (rows == cap) {
		s32 cap_ = cap ? cap * 2 : 1200;
		if (!resize_zeroed(bits, static_cast<size_t>(cap_) * stride))
			return nullptr;
		cap = cap_;
	}
	r = bits.data() + static_cast<size_t>(rows) * stride;
	if (row)
		memcpy(r, row, stride);
	else if (rows)
		memcpy(r, r - stride, stride);
	else
		memset(r, 0, stride);
	rows++;
	return r;
}

/* the len lowest bits of code, the highest first (dropped when out of
   memory) */
void T4Bits::put(u16 code, s16 len)
{
	if (len <= 0)
		return;
	if (len > 16)
		len = 16;
	/* room for the bits (the buffer is zeros past the end) */
	while (n + static_cast<size_t>(len) > cap * 8) {
		size_t cap_ = cap ? cap * 2 : 4096;
		if (!resize_zeroed(buf, cap_))
			return;
		cap = cap_;
	}
	/* the bits at the top of 24, moved down past the bits that the
	   first octet holds: then an octet at a time */
	u32 v = (static_cast<u32>(code) & ((1u << len) - 1)) << (24 - len);
	v >>= n & 7;
	unsigned char *b = buf.data() + (n >> 3);
	const s16 used = static_cast<s16>((n & 7) + len);
	b[0] |= static_cast<unsigned char>(v >> 16);
	if (used > 8)
		b[1] |= static_cast<unsigned char>(v >> 8);
	if (used > 16)
		b[2] |= static_cast<unsigned char>(v);
	n += static_cast<size_t>(len);
}

/* count bits of 0 (dropped when out of memory) */
void T4Bits::put_zeros(size_t count)
{
	while (n + count > cap * 8) {
		size_t cap_ = cap ? cap * 2 : 4096;
		if (!resize_zeroed(buf, cap_))
			return;
		cap = cap_;
	}
	n += count;
}

/* free the bits, empty again */
void T4Bits::release()
{
	reinit(*this);
}

/* a code written as a string of '0' and '1' */
void T4Bits::put_code(const char *bits)
{
	for (; *bits; bits++)
		put(*bits - '0', 1);
}

/* the code of a run in a table, NULL if it has none */
static const char *code_of(const struct code *t, s16 run)
{
	for (; t->bits; t++)
		if (t->run == run)
			return t->bits;
	return nullptr;
}


/*
 *    rows and their changing elements
 */

/* pel x of a row: 1 for black */
static s16 pel(const unsigned char *row, s16 x)
{
	return (row[x >> 3] >> (7 - (x & 7))) & 1;
}

/* where the colour changes (the first to black), then width twice */
static s16 row_changes(const unsigned char *row, s16 width, s16 *ch)
{
	s16 n = 0, x = 0, c = 0;
	while (x < width) {
		/* an octet all of the colour: no change in it */
		if (!(x & 7) && x + 8 <= width &&
		    row[x >> 3] == (c ? 0xFF : 0)) {
			x += 8;
			continue;
		}
		if (pel(row, x) != c) {
			ch[n++] = x;
			c ^= 1;
		}
		x++;
	}
	ch[n] = ch[n + 1] = width;
	return n;
}

/* a row from its n changes: black from ch[0] to ch[1], from ch[2] to
   ch[3] ..., to the right edge if n is odd */
static void row_from_changes(unsigned char *row, s16 width, const s16 *ch,
			     s16 n)
{
	s16 k, x;
	memset(row, 0, T4_STRIDE(width));
	for (k = 0; k + 1 <= n; k += 2) {
		s16 end = k + 1 < n ? ch[k + 1] : width;
		for (x = ch[k]; x < end && x < width; x++)
			row[x >> 3] |= 0x80 >> (x & 7);
	}
}


/*
 *    the MH encoder
 */

/* a run of one colour in MH: make-up codes (Table 3 for 1792 and up),
   then the terminating code */
void T4Bits::put_run(s16 run, s16 black)
{
	const RunCodes &rc = run_codes;
	black = black ? 1 : 0;
	if (run < 0)
		run = 0;
	while (run >= 2560) {
		put(rc.makeup[black][40].code, rc.makeup[black][40].len);
		run -= 2560;
	}
	if (run >= 64) {
		const RunCode &c = rc.makeup[black][run / 64];
		put(c.code, c.len);
		run %= 64;
	}
	put(rc.term[black][run].code, rc.term[black][run].len);
}

/* an EOL; align: fill zeros before it so that it ends on an octet
   boundary */
void T4Bits::put_eol(s16 align)
{
	if (align)
		put_zeros((8 - (n + EOL_BITS) % 8) % 8);
	put(1, EOL_BITS);
}

/* the page in MH (one dimensional) coding: an EOL before each row, rows
   padded with fill to at least min_bits, RTC at the end (rtc), EOLs
   ending on a byte boundary (align, as TIFF's T4Options bit 2) */
void T4Page::encode_mh(T4Bits *out, s16 min_bits, s16 align, s16 rtc) const
{
	s16 stride = T4_STRIDE(width), k;
	s32 y;
	std::vector<s16> ch_;
	s16 *ch;

	if (!alloc_zeroed(ch_, width + 2))
		return;
	ch = ch_.data();
	for (y = 0; y < rows; y++) {
		size_t start = out->n;
		s16 n, a0 = 0;
		out->put_eol(align);
		n = row_changes(bits.data() + static_cast<size_t>(y) * stride,
				width, ch);
		for (k = 0; k <= n; k++) {
			s16 end = k < n ? ch[k] : width;
			out->put_run(end - a0, k & 1);
			a0 = end;
		}
		/* fill up to the minimum line time (counted from the EOL) */
		if (min_bits > 0 &&
		    out->n - start < static_cast<size_t>(min_bits))
			out->put_zeros(static_cast<size_t>(min_bits) -
				       (out->n - start));
	}
	if (rtc)
		for (k = 0; k < 6; k++)
			out->put_eol(align);
}


/*
 *    the MR and MMR encoders
 */

/* b1 (T.4 4.2.1.1): the index into ref (its nref changes, the row
   above) of the first change right of a0 to the colour opposite colour
   (even ones are changes to black); nref or more if none.  from: the
   index that the code before in this row gave, 0 for the first.  a0
   never goes back, so the search goes on from there: from the left edge
   for each code, a row would take the square of its changes. */
static s16 b1_index(const s16 *ref, s16 nref, s16 from, s16 a0, s16 colour)
{
	/* (the colour can have changed: one before can be the one) */
	s16 i = from > 0 ? from - 1 : 0;
	while (i < nref && (ref[i] <= a0 || (i & 1) != colour))
		i++;
	return i;
}

/* a mode code (Table 4): M_PASS, M_HORIZ or M_V0 + d */
void T4Bits::put_mode(s16 mode)
{
	put_code(code_of(mode_codes, mode));
}

/* one row two dimensionally (T.4 4.2.1.3): its n changes ch against
   the nref changes ref of the row above; both end with the width
   twice, as row_changes() gives them */
void T4Bits::put_2d(s16 width, const s16 *ref, s16 nref, const s16 *ch, s16 n)
{
	s16 a0 = -1, colour = 0, i = 0, j = 0, a1, a2, b1, b2;

	while (a0 < width) {
		/* a1: the next change on this row right of a0; a2 the one
		   after it */
		while (j < n && ch[j] <= a0)
			j++;
		a1 = j < n ? ch[j] : width;
		a2 = j + 1 < n ? ch[j + 1] : width;
		/* b1: the first change on the row above right of a0 to the
		   colour opposite a0's; b2 the one after it */
		i = b1_index(ref, nref, i, a0, colour);
		b1 = i < nref ? ref[i] : width;
		b2 = i + 1 < nref ? ref[i + 1] : width;
		if (b2 < a1) {
			put_mode(M_PASS);
			a0 = b2;
		} else if (a1 - b1 >= -3 && a1 - b1 <= 3) {
			put_mode(M_V0 + (a1 - b1));
			a0 = a1;
			colour ^= 1;
		} else {
			s16 x = a0 < 0 ? 0 : a0;
			put_mode(M_HORIZ);
			put_run(a1 - x, colour);
			put_run(a2 - a1, !colour);
			a0 = a2;
		}
	}
}

/* the bits of another string added at the end */
void T4Bits::append(const T4Bits *b)
{
	for (size_t i = 0; i < b->n; i++)
		put(static_cast<u16>(t4_bits_get(b, i)), 1);
}

/* a whole row in the uncompressed mode (T.4 Table 5): the entrance
   (two_d: the code of a row coded against the row above, else that of
   a one dimensional row), the pels, the exit with the last white ones
   (tag bit 0) */
void T4Bits::put_unc(const unsigned char *row, s16 width, s16 two_d)
{
	s16 x, z = 0;
	put_code(two_d ? "0000001111" : "000000001111");
	for (x = 0; x < width; x++) {
		if (!pel(row, x)) {
			if (++z == 5) {
				put_code("000001");
				z = 0;
			}
			continue;
		}
		put(1, static_cast<s16>(z + 1));        /* z zeros, then 1 */
		z = 0;
	}
	put(1, static_cast<s16>(z + 7));                /* (6 + z) zeros, 1 */
	put(0, 1);                                      /* the tag */
}

/* a row in two dimensions, or (unc, if shorter) uncompressed, at the
   end of out; ch and ref as put_2d() */
static void put_row_2d(T4Bits *out, const unsigned char *row, s16 width, const s16 *ref, s16 nref,
		       const s16 *ch, s16 n, s16 unc)
{
	T4Bits a, b;
	if (!unc) {
		out->put_2d(width, ref, nref, ch, n);
		return;
	}
	a.put_2d(width, ref, nref, ch, n);
	b.put_unc(row, width, 1);
	out->append(b.n < a.n ? &b : &a);
	a.release();
	b.release();
}

/* the page in MR (T.4 4.2): after each EOL a tag bit, 1 for a row in
   MH, 0 for one coded against the row above; one row in MH, then at
   most k - 1 in two dimensions (k: 2 at standard resolution, 4 at
   fine).  min_bits, align and rtc as encode_mh() (RTC: six EOL + 1).
   unc: a row in the uncompressed mode where that is shorter (only if
   the receiver takes it, DIS bit 26) */
void T4Page::encode_mr(T4Bits *out, s16 k, s16 min_bits, s16 align, s16 rtc, s16 unc) const
{
	s16 stride = T4_STRIDE(width), i;
	s32 y;
	std::vector<s16> ch_, ref_;

	if (k < 1 || !alloc_zeroed(ch_, width + 2) || !alloc_zeroed(ref_, width + 2))
		return;
	s16 *ch = ch_.data(), *ref = ref_.data(), nref = 0;
	for (y = 0; y < rows; y++) {
		size_t start = out->n;
		const unsigned char *row = bits.data() + static_cast<size_t>(y) * stride;
		s16 n = row_changes(row, width, ch);
		s16 one_d = y % k == 0;
		out->put_eol(align);
		out->put(one_d, 1);
		if (one_d) {
			T4Bits a, b;
			s16 a0 = 0;
			for (i = 0; i <= n; i++) {
				s16 end = i < n ? ch[i] : width;
				a.put_run(end - a0, i & 1);
				a0 = end;
			}
			if (unc)
				b.put_unc(row, width, 0);
			out->append(unc && b.n < a.n ? &b : &a);
			a.release();
			b.release();
		} else {
			put_row_2d(out, row, width, ref, nref, ch, n, unc);
		}
		while (out->n - start < static_cast<size_t>(min_bits))
			out->put(0, 1);
		nref = row_changes(row, width, ref);
	}
	if (rtc)
		for (i = 0; i < 6; i++) {
			out->put_eol(align);
			out->put(1, 1);
		}
}

/* the page in MMR (T.6): each row coded against the row above (a white
   row above the first), no EOLs, no fill, EOFB (two EOLs) at the end,
   then zeros to the end of the octet; unc as encode_mr() */
void T4Page::encode_mmr(T4Bits *out, s16 unc) const
{
	s16 stride = T4_STRIDE(width);
	std::vector<s16> ch_, ref_;

	if (!alloc_zeroed(ch_, width + 2) || !alloc_zeroed(ref_, width + 2))
		return;
	s16 *ch = ch_.data(), *ref = ref_.data(), nref = 0;
	ref[0] = ref[1] = width;
	for (s32 y = 0; y < rows; y++) {
		const unsigned char *row = bits.data() + static_cast<size_t>(y) * stride;
		s16 n = row_changes(row, width, ch);
		put_row_2d(out, row, width, ref, nref, ch, n, unc);
		nref = row_changes(row, width, ref);
	}
	out->put(1, EOL_BITS);
	out->put(1, EOL_BITS);
	while (out->n % 8)
		out->put(0, 1);
}


/*
 *    decoders
 */

struct T4Reader {
	const unsigned char *data;
	size_t pos, end;                /* bits */
	s16 msb_first;

	s16 bit();
	s16 code(const struct tree *t);
	s32 run_length(s16 black);
	s16 uncompressed(s16 width, s16 *x, s16 *ch, s16 *n);
	s16 decode_1d(s16 width, s16 *ch);
	s16 decode_2d(s16 width, const s16 *ref, s16 nref, s16 *ch);
};

/* the next bit, -1 at the end of the data */
s16 T4Reader::bit()
{
	s16 b;
	if (pos >= end)
		return -1;
	b = data[pos >> 3];
	b = msb_first ? b >> (7 - (pos & 7)) : b >> (pos & 7);
	pos++;
	return b & 1;
}

/* a code of tree t: its value; -1 at the end of the data, -2 for bits
   that are no code */
s16 T4Reader::code(const struct tree *t)
{
	s16 node = 0, b;
	do {
		if ((b = bit()) < 0)
			return -1;
		node = t->next[node][b];
		if (!node)
			return -2;              /* no such code */
	} while (t->value[node] < 0);
	return t->value[node];
}

/* a run of one colour: make-up codes, then a terminating one */
s32 T4Reader::run_length(s16 black)
{
	const struct tree *t = black ? &black_tree : &white_tree;
	s32 run = 0;
	s16 v;
	do {
		v = code(t);
		if (v < 0)
			return v;
		if (v == RUN_UNC)
			return run ? -2 : -3;   /* (not after a make-up code) */
		run += v;
	} while (v >= 64);
	return run;
}

/* the uncompressed mode (T.4 Table 5) from pel *x: its pels as changes
   into ch (*n of them, the colour at *x that of their parity), to the
   exit code.  *x is then after the last pel, and the colour of the next
   run (the tag bit) is that of the parity of *n.  0, or -1 on an
   error */
s16 T4Reader::uncompressed(s16 width, s16 *x, s16 *ch, s16 *n)
{
	for (;;) {
		s16 z = 0, b;
		while ((b = bit()) == 0)
			z++;
		if (b < 0 || z > 10)
			return -1;
		/* z white pels, then (z < 5) a black one; 5 zeros and a 1
		   are 5 white pels; 6 to 10 zeros, a 1 and the tag: the exit
		   after z - 6 white pels */
		s16 whites = z <= 5 ? z : z - 6;
		if (*x + whites > width)
			return -1;
		if (whites && (*n & 1)) {
			if (*n > width)
				return -1;
			ch[(*n)++] = *x;
		}
		*x += whites;
		if (z < 5) {
			if (*x >= width)
				return -1;
			if (!(*n & 1)) {
				if (*n > width)
					return -1;
				ch[(*n)++] = *x;
			}
			(*x)++;
		} else if (z > 5) {
			s16 tag = bit();
			if (tag < 0)
				return -1;
			if (tag != (*n & 1)) {
				if (*n > width)
					return -1;
				ch[(*n)++] = *x;
			}
			return 0;
		}
	}
}

/* one MH row into ch; the number of changes, -1 on an error */
s16 T4Reader::decode_1d(s16 width, s16 *ch)
{
	s32 x = 0, run;
	s16 n = 0, black = 0;
	while (x < width) {
		run = run_length(black);
		if (run == -3) {
			s16 xx = static_cast<s16>(x);
			if (uncompressed(width, &xx, ch, &n) < 0)
				return -1;
			x = xx;
			black = n & 1;
			continue;
		}
		if (run < 0)
			return -1;
		x += run;
		if (x > width)
			return -1;
		if (x < width) {
			/* (runs of 0 one after another: ch has width + 4) */
			if (n > width)
				return -1;
			ch[n++] = x;
		}
		black ^= 1;
	}
	ch[n] = ch[n + 1] = width;
	return n;
}

/* one row two dimensionally, against the nref changes of the row above
   (ref[nref], ref[nref + 1] are the width) */
s16 T4Reader::decode_2d(s16 width, const s16 *ref, s16 nref, s16 *ch)
{
	s16 a0 = -1, colour = 0, n = 0, b1, b2, i = 0, mode;

	while (a0 < width) {
		/* b1: the first change on the row above right of a0 to the
		   colour opposite a0's (even ones are changes to black) */
		i = b1_index(ref, nref, i, a0, colour);
		b1 = i < nref ? ref[i] : width;
		b2 = i + 1 < nref ? ref[i + 1] : width;
		mode = code(&mode_tree);
		if (mode < 0)
			return -1;
		if (mode == M_UNC) {
			s16 x = a0 < 0 ? 0 : a0;
			if (uncompressed(width, &x, ch, &n) < 0)
				return -1;
			a0 = x;
			colour = n & 1;
			/* (at the right edge: the row ends) */
			if (a0 >= width)
				break;
			continue;
		}
		if (mode == M_PASS) {
			if (b2 >= width)
				return -1;
			a0 = b2;
		} else if (mode == M_HORIZ) {
			s32 x = a0 < 0 ? 0 : a0, r1, r2;
			r1 = run_length(colour);
			r2 = r1 < 0 ? -1 : run_length(!colour);
			if (r1 < 0 || r2 < 0 || x + r1 + r2 > width)
				return -1;
			ch[n++] = x + r1;
			ch[n++] = x + r1 + r2;
			a0 = x + r1 + r2;
		} else {
			s16 a1 = b1 + (mode - M_V0);
			if (a1 < 0 || a1 > width || a1 < a0)
				return -1;
			ch[n++] = a1;
			a0 = a1;
			colour ^= 1;
		}
		if (n > width + 1)
			return -1;
	}
	/* changes at the right edge mean nothing */
	while (n && ch[n - 1] >= width)
		n--;
	ch[n] = ch[n + 1] = width;
	return n;
}


/*
 *    MMR rows without a page (T.88 6.2.6)
 */

/* the largest width that the changing element arrays (s16) can hold */
#define MMR_MAX_WIDTH   32000

/* decode MMR rows into packed bits; see t4.h */
s32 t4_mmr_decode(const unsigned char *data, size_t len, s32 width, s32 rows,
		  std::vector<unsigned char> *bits, size_t *used)
{
	std::vector<s16> ch_, ref_;
	s16 n, nref, w = (s16)width;
	s32 y;
	size_t stride = T4_STRIDE(width);
	T4Reader rd = { data, 0, len * 8, 1 };

	if (used)
		*used = 0;
	if (width < 1 || width > MMR_MAX_WIDTH || rows < 0)
		return -1;
	std::call_once(trees_once, trees_build);
	if (!alloc_zeroed(*bits, stride * (size_t)rows) ||
	    !alloc_zeroed(ch_, w + 4) || !alloc_zeroed(ref_, w + 4))
		return -1;
	ref_[0] = ref_[1] = w;          /* white above the first row */
	nref = 0;
	for (y = 0; y < rows; y++) {
		unsigned char *row = bits->data() + stride * y;
		n = rd.decode_2d(w, ref_.data(), nref, ch_.data());
		if (n < 0)
			break;
		row_from_changes(row, w, ch_.data(), n);
		memcpy(ref_.data(), ch_.data(), sizeof(s16) * (n + 2));
		nref = n;
	}
	/* an EOFB (two EOLs) after the rows */
	if (y == rows && rd.pos + 24 <= rd.end) {
		size_t at = rd.pos;
		s16 k, eofb = 1;
		for (k = 0; k < 24; k++)
			if (rd.bit() != (k == 11 || k == 23))
				eofb = 0;
		if (!eofb)
			rd.pos = at;
	}
	if (used)
		*used = (rd.pos + 7) / 8;
	return y;
}

/* encode MMR rows from packed bits; see t4.h */
void t4_mmr_encode(const unsigned char *bits, s32 width, s32 rows, s16 eofb,
		   std::vector<unsigned char> *out)
{
	std::vector<s16> cur_, ref_;
	s16 w = (s16)width, ncur, nref, i;
	s32 y;
	size_t stride = T4_STRIDE(width);
	T4Bits b;

	out->clear();
	if (width < 1 || width > MMR_MAX_WIDTH || rows < 0)
		return;
	std::call_once(trees_once, trees_build);
	if (!alloc_zeroed(cur_, w + 4) || !alloc_zeroed(ref_, w + 4))
		return;
	s16 *cur = cur_.data(), *ref = ref_.data();
	ref[0] = ref[1] = w;
	nref = 0;
	for (y = 0; y < rows; y++) {
		s16 a0 = -1, colour = 0, j = 0;
		ncur = row_changes(bits + stride * y, w, cur);
		while (a0 < w) {
			s16 a1, a2, b1, b2;
			/* a1: the next change on this row right of a0 */
			while (j < ncur && cur[j] <= a0)
				j++;
			a1 = j < ncur ? cur[j] : w;
			a2 = j + 1 < ncur ? cur[j + 1] : w;
			/* b1, b2: as the decoder finds them */
			for (i = 0; i < nref; i++)
				if (ref[i] > a0 && (i & 1) == colour)
					break;
			b1 = i < nref ? ref[i] : w;
			b2 = i + 1 < nref ? ref[i + 1] : w;
			if (b2 < a1) {
				b.put_code(code_of(mode_codes, M_PASS));
				a0 = b2;
			} else if (a1 - b1 >= -3 && a1 - b1 <= 3) {
				b.put_code(code_of(mode_codes, M_V0 + (a1 - b1)));
				a0 = a1;
				colour ^= 1;
			} else {
				s16 x = a0 < 0 ? 0 : a0;
				b.put_code(code_of(mode_codes, M_HORIZ));
				b.put_run(a1 - x, colour);
				b.put_run(a2 - a1, !colour);
				a0 = a2;
			}
		}
		memcpy(ref, cur, sizeof(s16) * (ncur + 2));
		nref = ncur;
	}
	if (eofb) {
		b.put(1, 12);
		b.put(1, 12);
	}
	out->assign(b.buf.begin(), b.buf.begin() + (b.n + 7) / 8);
	b.release();
}


/*
 *    receiving, bit by bit, with EOLs
 */

/* rows to add to page_ as they come; mr_: MR coding (a tag bit after
   each EOL) */
void T4Rx::init(T4Page *page_, s16 mr_)
{
	std::call_once(trees_once, trees_build);
	reinit(*this);
	page = page_;
	width = page_->width;
	mr = mr_;
	alloc_zeroed(ref, T4_STRIDE(width));
}

/* free the buffers (the page stays) */
void T4Rx::release()
{
	line.release();
	free_buffer(ref);
}

/* no 1 among the bits: nothing but fill */
s16 T4Bits::line_empty() const
{
	size_t k;
	for (k = 0; k < (n + 7) / 8; k++)
		if (buf[k])
			return 0;
	return 1;
}

/* the bits of a row, between two EOLs */
void T4Rx::row(s16 two_d)
{
	s16 w = width, n, nref;
	std::vector<s16> ch_, ref_;
	s16 *ch;
	T4Reader rd = { line.buf.data(), 0, line.n, 1 };
	unsigned char *row;

	if (ref.empty() || !alloc_zeroed(ch_, w + 4))
		return;
	ch = ch_.data();
	if (two_d) {
		if (alloc_zeroed(ref_, w + 4)) {
			nref = row_changes(ref.data(), w, ref_.data());
			n = rd.decode_2d(w, ref_.data(), nref, ch);
		} else
			n = -1;
	} else {
		n = rd.decode_1d(w, ch);
	}
	if (n < 0) {
		/* a bad row: the one above again */
		page->bad_rows++;
		page->add_row(page->rows ? nullptr : ref.data());
	} else {
		row = page->add_row(nullptr);
		if (row) {
			row_from_changes(row, w, ch, n);
			memcpy(ref.data(), row, T4_STRIDE(w));
		}
	}
}

/* one bit; 1 once the page has ended (RTC).  An EOL completes the row
   before it */
s16 T4Rx::bit(s16 bit)
{
	if (done)
		return 1;
	since_eol++;
	if (tag_pending) {
		/* MR: after the EOL, 1 for a one dimensional row */
		tag_pending = 0;
		next_2d = !bit;
		return 0;
	}
	if (!bit) {
		zeros++;
		line.put(0, 1);
		return 0;
	}
	if (zeros >= EOL_BITS - 1) {
		/* an EOL: the row before it is complete (the zeros before
		   it stay: the last code of the row may end in some, and the
		   decoder stops at the width) */
		if (started && line.n && !line.line_empty()) {
			row(mr && next_2d);
			eols = 1;
		} else {
			eols++;
		}
		std::fill(line.buf.begin(), line.buf.end(), 0);
		line.n = 0;
		started = 1;
		zeros = 0;
		since_eol = 0;
		if (mr)
			tag_pending = 1;
		if (eols >= 6) {             /* RTC */
			done = 1;
			return 1;
		}
		return 0;
	}
	zeros = 0;
	if (started)
		line.put(1, 1);
	return 0;
}

/* the end of the data without RTC (the carrier went): the last row */
void T4Rx::end()
{
	if (!done && started && line.n && !line.line_empty())
		row(mr && next_2d);
	done = 1;
}


/*
 *    whole pages from a buffer (TIFF)
 */

/* a whole page from a buffer: compression as TIFF's (2 MH without EOLs,
   3 T.4 with EOLs, 1D or, t4opts & 1, 2D; 4 T.6), msb_first as TIFF's
   FillOrder 1; rows: how many to expect (0: until the end of data).
   The rows are added to the page; 0, or -1 when out of memory */
s16 T4Page::decode(const unsigned char *data, size_t len, s16 compression, u32 t4opts, s16 msb_first, s32 rows_)
{
	s16 w = width, n, nref;
	s32 y = 0;
	std::vector<s16> ch_, ref_;
	s16 *ch, *ref;
	unsigned char *row;
	T4Reader rd = { data, 0, len * 8, msb_first };

	std::call_once(trees_once, trees_build);
	if (compression == 3) {
		/* with EOLs: as on the line */
		T4Rx rx;
		size_t i;
		s32 start = rows;       /* (the page's rows so far: strips) */
		rx.init(this, t4opts & 1);
		for (i = 0; i < rd.end && (!rows_ || rows - start < rows_); i++)
			if (rx.bit(rd.bit()))
				break;
		rx.end();
		rx.release();
		return 0;
	}
	if (!alloc_zeroed(ch_, w + 4) || !alloc_zeroed(ref_, w + 4))
		return -1;
	ch = ch_.data();
	ref = ref_.data();
	ref[0] = ref[1] = w;            /* white above the first row */
	nref = 0;
	while (!rows_ || y < rows_) {
		if (compression == 2) {
			n = rd.decode_1d(w, ch);
			rd.pos = (rd.pos + 7) / 8 * 8;  /* rows byte aligned */
		} else {
			n = rd.decode_2d(w, ref, nref, ch);
		}
		if (n < 0)
			break;                  /* the end (EOFB) or an error */
		row = add_row(nullptr);
		if (!row)
			break;
		row_from_changes(row, w, ch, n);
		nref = row_changes(row, w, ref);
		y++;
		if (rd.pos >= rd.end)
			break;
	}
	return 0;
}

} // namespace dsp
