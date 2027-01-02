/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    t44_test.cpp - dsp/t44.h: the page header's octets (T.44 9.2.1),
 *                   text over a picture there and back in colour and
 *                   grey with either mask coder (the text sharp, the
 *                   page far smaller than in JPEG), stripes of each
 *                   kind, a page written by hand (layer offsets, lower
 *                   resolutions, T.43 and MMR layers, optional
 *                   segments), and damaged pages; modes 2 and 3
 *                   (Annex A): the SLC form of each layer, text of a
 *                   few colours as a mask and a colour each, and an
 *                   N-layer page written by hand; mode 4 (Annex B):
 *                   JBIG2 masks with a shared dictionary, colour tags
 *                   (T.45), each colour interpreter, the shared data's
 *                   use, forget and scope, lossy JBIG2 masks, and
 *                   damaged pages; other gamuts and illuminants (OMSgl,
 *                   OMSi, OMSgy, G3FAX1 and G3FAX2)
 *
 */

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <random>
#include <vector>

#include <gtest/gtest.h>

#include "jbig.h"
#include "jbig2.h"
#include "jpeg.h"
#include "t4.h"
#include "t43.h"
#include "t44.h"
#include "t45.h"

using namespace dsp;

typedef std::vector<unsigned char> Bytes;

namespace {

/* a light picture (pic: else white) with lines of letters (2 pels
   thick strokes) in black, every third line dark red in colour; *text:
   where the letters are */
T44Image page(s16 comps, u32 w, u32 h, bool pic, std::vector<unsigned char> *text)
{
	T44Image img;
	img.width = w;
	img.height = h;
	img.comps = comps;
	img.pix.assign((size_t)w * h * comps, 255);
	text->assign((size_t)w * h, 0);
	std::mt19937 rng(3);
	for (u32 y = 0; pic && y < h; y++)
		for (u32 x = 0; x < w; x++)
			for (s16 c = 0; c < comps; c++)
				img.pix[((size_t)y * w + x) * comps + c] =
					(unsigned char)(205 + 35 * sin((x + 50.0 * c) / 90) * cos((y + 30.0 * c) / 60));
	for (u32 line = 0; (line + 1) * 40 < h; line++) {
		bool red = comps == 3 && line % 3 == 2;
		for (u32 ch = 0; 30 + (ch + 1) * 14 < w; ch++) {
			unsigned shape = rng();
			u32 x0 = 30 + ch * 14, y0 = 12 + line * 40;
			for (int k = 0; k < 6; k++) {
				if (!(shape >> k & 1))
					continue;
				u32 xa = k < 3 ? x0 : x0 + (k - 3) * 4, ya = k < 3 ? y0 + k * 7 : y0;
				u32 xb = k < 3 ? x0 + 10 : xa + 2, yb = k < 3 ? ya + 2 : y0 + 16;
				for (u32 y = ya; y < yb; y++)
					for (u32 x = xa; x < xb; x++) {
						(*text)[(size_t)y * w + x] = 1;
						for (s16 c = 0; c < comps; c++)
							img.pix[((size_t)y * w + x) * comps + c] =
								red && c == 0 ? 150 : 0;
					}
			}
		}
	}
	return img;
}

/* the PSNR of two runs of samples, dB */
f64 psnr(const Bytes &a, const Bytes &b)
{
	f64 e = 0;
	for (size_t i = 0; i < a.size(); i++)
		e += ((f64)a[i] - b[i]) * ((f64)a[i] - b[i]);
	return e ? 10 * log10(255.0 * 255 * a.size() / e) : 99;
}

/* the page in JPEG as T.42 has it */
size_t jpeg_size(const T44Image &img)
{
	JpegImage j;
	j.width = img.width;
	j.height = img.height;
	j.comps = img.comps;
	j.pix.resize(img.pix.size());
	if (img.comps == 3)
		t42_rgb_to_lab(img.pix.data(), j.pix.data(), (size_t)img.width * img.height);
	else
		t42_grey_to_l(img.pix.data(), j.pix.data(), (size_t)img.width * img.height);
	Bytes out;
	jpeg_encode(j, JpegOptions(), &out);
	return out.size();
}

/* a big-endian 16 bit number appended */
void put16(Bytes *o, u32 v)
{
	o->push_back((unsigned char)(v >> 8));
	o->push_back((unsigned char)v);
}

/* ... 32 */
void put32(Bytes *o, u32 v)
{
	put16(o, v >> 16);
	put16(o, v);
}

/* a SOP by hand: mode, the coders, resolution and width */
Bytes sop(unsigned char mode, unsigned char mask, unsigned char image, u32 res, u32 w)
{
	Bytes o = {0xff, 0xd8, 0xff, 0xed, 0x00, 0x10, 'M', 'R', 'C', 0, 2, mode, mask, image};
	put16(&o, res);
	put32(&o, w);
	o.push_back(0xff);
	o.push_back(0xd9);
	return o;
}

/* ... and a SOSt */
void sost(Bytes *o, unsigned char type, const unsigned char *bg, const unsigned char *fg,
	  u32 bgx, u32 bgy, u32 fgx, u32 fgy, u32 h, u32 mask_len)
{
	const unsigned char sost_hdr[] = {0xff, 0xed, 0x00, 37, 'M', 'R', 'C', 1};
	o->insert(o->end(), sost_hdr, sost_hdr + sizeof sost_hdr);
	o->push_back(type);
	o->insert(o->end(), bg, bg + 3);
	o->insert(o->end(), fg, fg + 3);
	put32(o, bgx);
	put32(o, bgy);
	put32(o, fgx);
	put32(o, fgy);
	put32(o, h);
	put32(o, mask_len);
}

const unsigned char white[3] = {0xff, 0x80, 0x60}, black[3] = {0x00, 0x80, 0x60};

/* a SOSt of modes 2 and up: the layers there (one octet) */
void sost_a(Bytes *o, unsigned char type)
{
	o->insert(o->end(), {0xff, 0xed, 0x00, 0x07, 'M', 'R', 'C', 1, type});
}

/* an SLC (coder: Table 1 or 2's bit, image: Table 2, coded), extra
   segments, the EOH and the coded data */
void slc(Bytes *o, unsigned char number, bool coded, bool image, unsigned char bit, u32 res,
	 u32 w, u32 h, const unsigned char *base, u32 x, u32 y, const Bytes &data,
	 const Bytes &extra = Bytes())
{
	o->insert(o->end(), {0xff, 0xed, 0x00, 30, 'M', 'R', 'C', 2, number,
			     (unsigned char)((coded ? 1 : 0) | (image ? 2 : 0)), bit});
	put16(o, res);
	put32(o, w);
	put32(o, h);
	o->insert(o->end(), base, base + 3);
	put32(o, x);
	put32(o, y);
	o->insert(o->end(), extra.begin(), extra.end());
	o->insert(o->end(), {0xff, 0xed, 0x00, 10, 'M', 'R', 'C', 0xff});
	put32(o, (u32)data.size());
	o->insert(o->end(), data.begin(), data.end());
}

/* an MRC segment by hand: "MRC" id and its parameters */
Bytes mrc(unsigned char id, const Bytes &params)
{
	Bytes o = {0xff, 0xed};
	put16(&o, (u32)(2 + 4 + params.size()));
	o.insert(o.end(), {'M', 'R', 'C', id});
	o.insert(o.end(), params.begin(), params.end());
	return o;
}

/* the number of MRC id segments in a page */
size_t mrc_count(const Bytes &b, unsigned char id)
{
	size_t n = 0;
	for (size_t i = 0; i + 8 < b.size(); i++)
		n += b[i] == 0xff && b[i + 1] == 0xed && !memcmp(&b[i + 4], "MRC", 3) && b[i + 7] == id;
	return n;
}

/* the coder octet of the first SLC of layer number in a page, -1 if
   there is none */
int slc_coder(const Bytes &b, int number)
{
	for (size_t i = 0; i + 11 < b.size(); i++)
		if (b[i] == 0xff && b[i + 1] == 0xed && b[i + 2] == 0 && b[i + 3] == 30 &&
		    !memcmp(&b[i + 4], "MRC\x02", 4) && b[i + 8] == number)
			return b[i + 10];
	return -1;
}

/* each SLC of a page: its layer number, in their order */
std::vector<int> slc_numbers(const Bytes &b)
{
	std::vector<int> n;
	for (size_t i = 0; i + 8 < b.size(); i++)
		if (b[i] == 0xff && b[i + 1] == 0xed && b[i + 2] == 0 && b[i + 3] == 30 &&
		    !memcmp(&b[i + 4], "MRC\x02", 4))
			n.push_back(b[i + 8]);
	return n;
}

} // namespace

/* the SOP of a page 1728 wide at 200 pels an inch, the mask in T.85,
   the images in JPEG; TN after it; EOP at the end */
TEST(T44, Header)
{
	std::vector<unsigned char> text;
	T44Image img = page(3, 1728, 100, true, &text);
	Bytes out;
	t44_encode(img, T44Options(), &out);
	ASSERT_GT(out.size(), 24u);
	EXPECT_EQ(Bytes(out.begin(), out.begin() + 24),
		  Bytes({0xff, 0xd8, 0xff, 0xed, 0x00, 0x10, 'M', 'R', 'C', 0x00, 0x02, 0x01,
			 0x08, 0x01, 0x00, 0xc8, 0x00, 0x00, 0x06, 0xc0, 0xff, 0xd9,
			 0xff, 0xed}));
	EXPECT_EQ(Bytes(out.end() - 4, out.end()), Bytes({0xff, 0xd9, 0xff, 0xd9}));
	T44Options mh;
	mh.mask_coder = T44_MASK_MH;
	t44_encode(img, mh, &out);
	EXPECT_EQ(out[12], 0x01);
}

/* text over a picture, colour and grey, either mask: the text comes
   back close (grey: exact), the picture too; the page a fraction of its
   JPEG; both masks the same page */
TEST(T44, RoundTrip)
{
	for (s16 comps : {3, 1}) {
		std::vector<unsigned char> text;
		T44Image img = page(comps, 1728, 700, true, &text);
		Bytes first;
		for (s16 coder : {T44_MASK_JBIG, T44_MASK_MH}) {
			T44Options o;
			o.mask_coder = coder;
			Bytes out;
			t44_encode(img, o, &out);
			T44Image d;
			ASSERT_EQ(t44_decode(out.data(), out.size(), 10000, &d), 0);
			ASSERT_EQ(d.width, img.width);
			ASSERT_EQ(d.height, img.height);
			ASSERT_EQ(d.comps, comps);
			EXPECT_EQ(d.dpi, 200);
			Bytes t, ot, p, op;
			for (size_t i = 0; i < text.size(); i++)
				for (s16 c = 0; c < comps; c++)
					(text[i] ? t : p).push_back(d.pix[i * comps + c]),
					(text[i] ? ot : op).push_back(img.pix[i * comps + c]);
			f64 qt = psnr(ot, t), qp = psnr(op, p);
			size_t js = jpeg_size(img);
			printf("%s, %s mask: %zu octets (JPEG %zu), text %.1f dB, the rest %.1f dB\n",
			       comps == 3 ? "colour" : "grey", coder == T44_MASK_JBIG ? "T.85" : "MH",
			       out.size(), js, qt, qp);
			EXPECT_GT(qt, comps == 1 ? 45 : 30);
			EXPECT_GT(qp, 40);
			EXPECT_LT(out.size() * (coder == T44_MASK_JBIG ? 4 : 2), js);
			if (first.empty())
				first = d.pix;
			else
				EXPECT_TRUE(first == d.pix);
		}
	}
}

/* black text on white: its stripes the mask alone (the colours fixed),
   exact, and tiny; a picture without text: the background alone at
   full resolution; a white page: masks of nothing */
TEST(T44, Stripes)
{
	std::vector<unsigned char> text;
	T44Image img = page(3, 1728, 512, false, &text);
	for (size_t i = 0; i < text.size(); i++)
		if (text[i])
			memset(&img.pix[i * 3], 0, 3);
	Bytes out;
	t44_encode(img, T44Options(), &out);
	T44Image d;
	ASSERT_EQ(t44_decode(out.data(), out.size(), 10000, &d), 0);
	ASSERT_EQ(d.comps, 1);          /* (black and white: all grey) */
	for (size_t i = 0; i < text.size(); i++)
		ASSERT_EQ(d.pix[i], text[i] ? 0 : 255) << i;
	printf("black text on white: %zu octets\n", out.size());
	EXPECT_LT(out.size(), 20000u);
	/* the SOSts: mask only (type 2) */
	for (size_t i = 0; i + 9 < out.size(); i++)
		if (!memcmp(&out[i], "MRC\x01", 4)) {
			EXPECT_EQ(out[i + 4], 0x02);
		}

	T44Image pic = page(3, 1728, 300, true, &text);
	for (size_t i = 0; i < text.size(); i++)
		if (text[i])
			memcpy(&pic.pix[i * 3], &pic.pix[(i - 1) * 3], 3);
	EXPECT_FALSE(t44_worth(pic));
	t44_encode(pic, T44Options(), &out);
	ASSERT_EQ(t44_decode(out.data(), out.size(), 10000, &d), 0);
	EXPECT_GT(psnr(pic.pix, d.pix), 38);
	for (size_t i = 0; i + 9 < out.size(); i++)
		if (!memcmp(&out[i], "MRC\x01", 4)) {
			EXPECT_EQ(out[i + 4], 0x01);
		}

	T44Image blank;
	blank.width = 64;
	blank.height = 10;
	blank.comps = 1;
	blank.pix.assign(640, 255);
	EXPECT_FALSE(t44_worth(blank));
	t44_encode(blank, T44Options(), &out);
	ASSERT_EQ(t44_decode(out.data(), out.size(), 10000, &d), 0);
	EXPECT_EQ(d.pix, blank.pix);
}

/* the SOP gives 0 for the coder of a layer that no stripe codes (T.44
   9.2.1): black text on white has no image layers, a picture without
   text no mask */
TEST(T44, SopCodersOfLayersNotCoded)
{
	std::vector<unsigned char> text;
	T44Image img = page(3, 1728, 512, false, &text);
	for (size_t i = 0; i < text.size(); i++)
		if (text[i])
			memset(&img.pix[i * 3], 0, 3);
	Bytes out;
	t44_encode(img, T44Options(), &out);
	EXPECT_EQ(out[12], T44_MASK_JBIG);
	EXPECT_EQ(out[13], 0x00);

	T44Image pic = page(3, 1728, 300, true, &text);
	for (size_t i = 0; i < text.size(); i++)
		if (text[i])
			memcpy(&pic.pix[i * 3], &pic.pix[(i - 1) * 3], 3);
	t44_encode(pic, T44Options(), &out);
	EXPECT_EQ(out[12], 0x00);
	EXPECT_EQ(out[13], T44_IMAGE_JPEG);
	T44Image d;
	ASSERT_EQ(t44_decode(out.data(), out.size(), 10000, &d), 0);
	EXPECT_EQ(d.height, 300u);
}

/* a segment with a 2-octet length of 0: the 4-octet optional length
   comes after the identifier (T.44 9.2) */
TEST(T44, OptionalLength)
{
	std::vector<unsigned char> text;
	T44Image img = page(3, 400, 200, true, &text);
	Bytes out;
	t44_encode(img, T44Options(), &out);
	T44Image want;
	ASSERT_EQ(t44_decode(out.data(), out.size(), 10000, &want), 0);

	/* each APP13 segment (the SOP, the SOSts) with the long form */
	Bytes b(out.begin(), out.begin() + 2);
	size_t pos = 2;
	while (pos + 4 <= out.size() && out[pos] == 0xff && out[pos + 1] == 0xed) {
		size_t sl = (size_t)out[pos + 2] << 8 | out[pos + 3];
		size_t rest = sl - 2 - 4;   /* the parameters */
		Bytes seg = {0xff, 0xed, 0x00, 0x00};
		seg.insert(seg.end(), out.begin() + pos + 4, out.begin() + pos + 8);
		put32(&seg, (u32)(2 + 4 + 4 + rest));
		seg.insert(seg.end(), out.begin() + pos + 8, out.begin() + pos + 8 + rest);
		b.insert(b.end(), seg.begin(), seg.end());
		pos += 2 + sl;
		/* the TN, or the stripe's layers, up to the next segment */
		size_t next = pos;
		while (next + 1 < out.size() && !(out[next] == 0xff && out[next + 1] == 0xed &&
						   next + 8 <= out.size() &&
						   !memcmp(&out[next + 4], "MRC", 3)))
			next++;
		if (next + 1 >= out.size())
			next = out.size();
		b.insert(b.end(), out.begin() + pos, out.begin() + next);
		pos = next;
	}
	ASSERT_EQ(pos, out.size());
	ASSERT_GT(b.size(), out.size());
	T44Image d;
	ASSERT_EQ(t44_decode(b.data(), b.size(), 10000, &d), 0);
	EXPECT_EQ(d.height, want.height);
	EXPECT_TRUE(d.pix == want.pix);
	/* a length of 1 to 5 is reserved */
	Bytes r = out;
	r[5] = 5;
	EXPECT_EQ(t44_decode(r.data(), r.size(), 10000, &d), -1);
}

/* a page as another coder may write it: an optional segment (MRC10),
   a stripe of a background JPEG of 8 by 4 at 100 pels an inch, offset
   (6, 2), over its colour; a stripe of a T.43 foreground (red) through
   an MMR mask of a square; a stripe of only a foreground (the mask 1
   everywhere) beside its colour */
TEST(T44, HandWritten)
{
	const u32 w = 32;
	Bytes o = sop(1, T44_MASK_MMR, T44_IMAGE_JPEG | T44_IMAGE_T43, 200, w);
	const unsigned char gamut[] = {0xff, 0xed, 0x00, 0x12, 'M', 'R', 'C', 0x0a,
				       0, 0, 0, 100, 0, 128, 0, 170, 0, 96, 0, 200};
	o.insert(o.end(), gamut, gamut + sizeof gamut);

	/* 1: the background, mid grey, 8 by 4 at 100 */
	const unsigned char beige[3] = {0xe0, 0x88, 0x70};
	JpegImage j;
	j.width = 8;
	j.height = 4;
	j.comps = 1;
	j.pix.assign(32, 0x80);
	JpegOptions jo;
	jo.dpi = 100;
	Bytes jb;
	jpeg_encode(j, jo, &jb);
	sost(&o, 0x01, beige, black, 6, 2, 0, 0, 12, 0);
	o.insert(o.end(), jb.begin(), jb.end());

	/* 2: an MMR mask, a square of 8 at (4, 2), the foreground red in
	   T.43 (a palette of one colour) under it */
	T4Page m;
	m.init((s16)w, 1);
	for (u32 y = 0; y < 12; y++) {
		unsigned char row[4] = {0, 0, 0, 0};
		if (y >= 2 && y < 10)
			row[0] = 0x0f, row[1] = 0xf0;
		m.add_row(row);
	}
	/* (MMR by hand: its rows by T.6's vertical modes) */
	Bytes mmr;
	{
		/* each row against the one above: V0 for every change
		   (1), but where the square starts and ends: pass and
		   horizontal codes, simpler as the MH-coded rows of T.4
		   2D, which MMR is without EOLs; here the T.4 decoder's
		   own MMR is checked against rows we know, so code them
		   with horizontal mode: 001 + white run + black run */
		std::vector<int> bits;
		auto put = [&](const char *s) { for (; *s; s++) bits.push_back(*s - '0'); };
		for (u32 y = 0; y < 12; y++) {
			if (y >= 2 && y < 10) {
				/* H: white 4 (1011), black 8 (000101); then H:
				   white 20 (0001000), black 0 (0000110111) */
				put("001"); put("1011"); put("000101");
				put("001"); put("0001000"); put("0000110111");
			} else {
				/* H: white 32 (00011011), black 0 */
				put("001"); put("00011011"); put("0000110111");
			}
		}
		put("000000000001000000000001");      /* EOFB */
		mmr.assign((bits.size() + 7) / 8, 0);
		for (size_t i = 0; i < bits.size(); i++)
			if (bits[i])
				mmr[i / 8] |= (unsigned char)(0x80 >> (i % 8));
	}
	T43Image t;
	t.type = T43_PALETTE;
	t.bits[0] = 1;
	t.width = 16;
	t.height = 12;
	t.dpi = 200;
	t.palette = {0x80, 0xe0, 0xc0, 0x80, 0xe0, 0xc0};   /* (two entries the same) */
	t.pix.assign(16 * 12, 0);
	Bytes tb;
	t43_encode(t, T43Options(), &tb);
	sost(&o, 0x06, white, black, 0, 0, 0, 0, 12, (u32)mmr.size());
	o.insert(o.end(), mmr.begin(), mmr.end());
	o.insert(o.end(), tb.begin(), tb.end());

	/* 3: only a foreground, the JPEG at (16, 0); the mask 1: its
	   colour (blue) beside it */
	const unsigned char blue[3] = {0x50, 0x90, 0x20};
	sost(&o, 0x04, white, blue, 0, 0, 16, 0, 4, 0);
	o.insert(o.end(), jb.begin(), jb.end());
	o.insert(o.end(), {0xff, 0xd9, 0xff, 0xd9});

	T44Image d;
	ASSERT_EQ(t44_decode(o.data(), o.size(), 10000, &d), 0);
	ASSERT_EQ(d.width, w);
	ASSERT_EQ(d.height, 28u);
	ASSERT_EQ(d.comps, 3);
	unsigned char rgb_beige[3], rgb_red[3], rgb_blue[3], rgb_grey[3];
	const unsigned char lab_grey[3] = {0x80, 0x80, 0x60}, lab_red[3] = {0x80, 0xe0, 0xc0};
	t42_lab_to_rgb(beige, rgb_beige, 1);
	t42_lab_to_rgb(lab_red, rgb_red, 1);
	t42_lab_to_rgb(blue, rgb_blue, 1);
	t42_lab_to_rgb(lab_grey, rgb_grey, 1);
	auto at = [&](u32 x, u32 y) { return &d.pix[((size_t)y * w + x) * 3]; };
	/* 1: the JPEG's 8 by 4 at 100 is 16 by 8 at 200, from (6, 2) */
	for (u32 y = 0; y < 12; y++)
		for (u32 x = 0; x < w; x++) {
			bool in = x >= 6 && x < 22 && y >= 2 && y < 10;
			const unsigned char *e = in ? rgb_grey : rgb_beige;
			for (int c = 0; c < 3; c++)
				ASSERT_NEAR(at(x, y)[c], e[c], in ? 3 : 0) << x << "," << y;
		}
	/* 2: red in the square (the T.43 covers it), white around */
	for (u32 y = 0; y < 12; y++)
		for (u32 x = 0; x < w; x++) {
			bool in = x >= 4 && x < 12 && y >= 2 && y < 10;
			for (int c = 0; c < 3; c++)     /* (T.43 through sRGB) */
				ASSERT_NEAR(at(x, 12 + y)[c], in ? rgb_red[c] : 255, in ? 2 : 0) << x << "," << y;
		}
	/* 3: blue, the grey JPEG from x 16 */
	for (u32 y = 0; y < 4; y++)
		for (u32 x = 0; x < w; x++)
			for (int c = 0; c < 3; c++)
				ASSERT_NEAR(at(x, 24 + y)[c], x >= 16 ? rgb_grey[c] : rgb_blue[c], x >= 16 ? 3 : 0)
					<< x << "," << y;

	/* a mode after 4 is not taken */
	Bytes m5 = o;
	m5[11] = 5;
	EXPECT_EQ(t44_decode(m5.data(), m5.size(), 10000, &d), -1);
	m.release();
}

/* damaged pages: cut short (the stripes so far), changed at random;
   never more than max_rows */
TEST(T44, Damaged)
{
	std::vector<unsigned char> text;
	T44Image img = page(3, 400, 600, true, &text);
	T44Options o;
	o.stripe = 100;
	Bytes out;
	t44_encode(img, o, &out);
	T44Image d;
	EXPECT_EQ(t44_decode(out.data(), out.size(), 250, &d), 1);
	EXPECT_EQ(d.height, 250u);
	ASSERT_EQ(t44_decode(out.data(), out.size() / 2, 10000, &d), 1);
	EXPECT_GT(d.height, 0u);
	EXPECT_LT(d.height, 600u);
	EXPECT_EQ(d.height % 100, 0u);
	EXPECT_EQ(t44_decode(out.data(), 10, 10000, &d), -1);
	std::mt19937 rng(5);
	for (int k = 0; k < 300; k++) {
		Bytes b = out;
		for (int e = 0; e < 1 + k % 5; e++)
			b[rng() % b.size()] = (unsigned char)rng();
		s16 r = t44_decode(b.data(), b.size(), 1000, &d);
		if (r >= 0) {
			EXPECT_LE(d.height, 1000u);
			EXPECT_EQ(d.pix.size(), (size_t)d.width * d.height * d.comps);
		}
	}
}

/* mode 2: the SOP tells version 0 and mode 2 (A.9.2.1); each stripe
   is a SOSt and an SLC and EOH for each layer, the main mask first,
   then the background and the foreground; the page decodes to the
   same pels as in mode 1 */
TEST(T44, Mode2)
{
	for (s16 comps : {3, 1}) {
		std::vector<unsigned char> text;
		T44Image img = page(comps, 1728, 600, true, &text);
		T44Options o1, o2;
		o2.mode = 2;
		Bytes b1, b2;
		t44_encode(img, o1, &b1);
		t44_encode(img, o2, &b2);
		EXPECT_EQ(b2[10], 0x00);
		EXPECT_EQ(b2[11], 0x02);
		EXPECT_EQ(b2[12], T44_MASK_JBIG);
		EXPECT_EQ(b2[13], T44_IMAGE_JPEG);
		std::vector<int> n = slc_numbers(b2);
		ASSERT_EQ(n.size() % 3, 0u);
		for (size_t i = 0; i < n.size(); i += 3)
			EXPECT_EQ(std::vector<int>(n.begin() + i, n.begin() + i + 3), std::vector<int>({2, 1, 3}));
		T44Image d1, d2;
		ASSERT_EQ(t44_decode(b1.data(), b1.size(), 10000, &d1), 0);
		ASSERT_EQ(t44_decode(b2.data(), b2.size(), 10000, &d2), 0);
		EXPECT_EQ(d2.width, d1.width);
		EXPECT_EQ(d2.height, d1.height);
		EXPECT_EQ(d2.comps, d1.comps);
		EXPECT_TRUE(d2.pix == d1.pix);
		printf("%s: mode 1 %zu octets, mode 2 %zu\n", comps == 3 ? "colour" : "grey", b1.size(),
		       b2.size());
		EXPECT_LT(b2.size(), b1.size() + 3 * 150);    /* (3 stripes) */
	}
	/* a picture without text: a virtual main mask (no coded data)
	   gives the height, the background has the pels */
	std::vector<unsigned char> text;
	T44Image pic = page(3, 400, 100, true, &text);
	for (size_t i = 0; i < text.size(); i++)
		if (text[i])
			memcpy(&pic.pix[i * 3], &pic.pix[(i - 1) * 3], 3);
	T44Options o2;
	o2.mode = 2;
	Bytes b;
	t44_encode(pic, o2, &b);
	EXPECT_EQ(slc_numbers(b), std::vector<int>({2, 1}));
	T44Image d;
	ASSERT_EQ(t44_decode(b.data(), b.size(), 10000, &d), 0);
	EXPECT_EQ(d.height, 100u);
	EXPECT_GT(psnr(pic.pix, d.pix), 38);
}

/* mode 3: black and dark red text on white has a mask and a colour
   for each colour (layers 2 and 3, 4 and 5), no foreground JPEG; the
   text comes back exact, the page smaller than in mode 1.  Text on a
   picture keeps its background JPEG */
TEST(T44, Mode3TextColours)
{
	std::vector<unsigned char> text;
	T44Image img = page(3, 1728, 512, false, &text);
	T44Options o1, o3;
	o3.mode = 3;
	Bytes b1, b3;
	t44_encode(img, o1, &b1);
	t44_encode(img, o3, &b3);
	EXPECT_EQ(b3[11], 0x03);
	std::vector<int> n = slc_numbers(b3);
	EXPECT_EQ(std::vector<int>(n.begin(), n.begin() + 5), std::vector<int>({2, 1, 3, 4, 5}));
	T44Image d1, d3;
	ASSERT_EQ(t44_decode(b1.data(), b1.size(), 10000, &d1), 0);
	ASSERT_EQ(t44_decode(b3.data(), b3.size(), 10000, &d3), 0);
	ASSERT_EQ(d3.comps, 3);
	ASSERT_EQ(d3.height, 512u);
	/* (the red through CIELAB octets and back) */
	unsigned char red[3] = {150, 0, 0}, lab[3], red2[3];
	t42_rgb_to_lab(red, lab, 1);
	t42_lab_to_rgb(lab, red2, 1);
	size_t bad = 0;
	for (size_t i = 0; i < text.size(); i++)
		for (int c = 0; c < 3; c++) {
			int want = img.pix[i * 3 + c];
			if (want == 150 || (img.pix[i * 3] == 150 && c))
				want = red2[c];
			bad += abs((int)d3.pix[i * 3 + c] - want) > 2;
		}
	EXPECT_EQ(bad, 0u);
	Bytes t1, t3, ot;
	for (size_t i = 0; i < text.size(); i++)
		if (text[i])
			for (int c = 0; c < 3; c++) {
				t1.push_back(d1.pix[i * 3 + c]);
				t3.push_back(d3.pix[i * 3 + c]);
				ot.push_back(img.pix[i * 3 + c]);
			}
	printf("two text colours: mode 1 %zu octets (text %.1f dB), mode 3 %zu (text %.1f dB)\n",
	       b1.size(), psnr(ot, t1), b3.size(), psnr(ot, t3));
	EXPECT_GT(psnr(ot, t3), psnr(ot, t1) + 5);
	EXPECT_LT(b3.size() * 2, b1.size());

	/* on a picture: the background JPEG stays, the text colours
	   have their masks */
	T44Image pic = page(3, 1728, 300, true, &text);
	Bytes bp;
	t44_encode(pic, o3, &bp);
	n = slc_numbers(bp);
	EXPECT_EQ(std::vector<int>(n.begin(), n.begin() + 5), std::vector<int>({2, 1, 3, 4, 5}));
	T44Image dp;
	ASSERT_EQ(t44_decode(bp.data(), bp.size(), 10000, &dp), 0);
	Bytes p, op;
	for (size_t i = 0; i < text.size(); i++)
		if (!text[i])
			for (int c = 0; c < 3; c++)
				p.push_back(dp.pix[i * 3 + c]), op.push_back(pic.pix[i * 3 + c]);
	EXPECT_GT(psnr(op, p), 40);
	/* one colour only (grey text): as mode 2 */
	T44Image g = page(1, 1728, 300, false, &text);
	t44_encode(g, o3, &bp);
	n = slc_numbers(bp);
	EXPECT_EQ(std::vector<int>(n.begin(), n.begin() + 3), std::vector<int>({2, 1, 3}));
	EXPECT_EQ(std::count(n.begin(), n.end(), 4), 0);
}

/* an N-layer page as another coder may write it (A.6.4, A.7.4): a
   stripe of 16 lines, 32 pels wide.  Layer 1: a grey JPEG of 8 by 4
   at 100 pels an inch at (8, 4) over a beige base colour.  Layer 2: an
   MMR main mask, the right half 1.  Layer 3: no coded data, red.
   Layer 4: an MH mask at 100 pels an inch, 8 by 4 (16 by 8 here) at
   (16, 8), all 1, with an encoder segment and foreign segments
   (APP1, T.43's APP3) before its EOH.  Layer 5: no coded data, blue.
   Layer 7: a JPEG at (0, 12), 8 by 4, no mask under it: drawn over its
   area */
TEST(T44, Mode3HandWritten)
{
	const u32 w = 32;
	Bytes o = sop(3, T44_MASK_MMR | T44_MASK_MH, T44_IMAGE_JPEG, 200, w);
	o[10] = 0;
	sost_a(&o, 0x7f);

	/* layer 2: MMR, white 16 black 16 on each of 16 rows (the first
	   in H mode: 001, white 16 = 101010, black 16 = 0000010111; the
	   others V0 V0) */
	Bytes mmr;
	{
		std::vector<int> bits;
		auto put = [&](const char *s) { for (; *s; s++) bits.push_back(*s - '0'); };
		for (int y = 0; y < 16; y++) {
			if (y == 0) {
				put("001"); put("101010"); put("0000010111");
			} else {
				put("1"); put("1");     /* V0, V0 */
			}
		}
		put("000000000001000000000001");
		mmr.assign((bits.size() + 7) / 8, 0);
		for (size_t i = 0; i < bits.size(); i++)
			if (bits[i])
				mmr[i / 8] |= (unsigned char)(0x80 >> (i % 8));
	}
	const unsigned char none[3] = {0, 0, 0};
	slc(&o, 2, true, false, 2, 200, w, 16, none, 0, 0, mmr);

	JpegImage j;
	j.width = 8;
	j.height = 4;
	j.comps = 1;
	j.pix.assign(32, 0x80);
	JpegOptions jo;
	jo.dpi = 100;
	Bytes jb;
	jpeg_encode(j, jo, &jb);
	const unsigned char beige[3] = {0xe0, 0x88, 0x70}, red[3] = {0x80, 0xe0, 0xc0},
			    blue[3] = {0x50, 0x90, 0x20};
	slc(&o, 1, true, true, 0, 100, 16, 8, beige, 8, 4, jb);
	slc(&o, 3, false, true, 0, 200, w, 16, red, 0, 0, Bytes());

	/* layer 4: MH, 8 by 4 all black at 100 pels an inch */
	T4Page m;
	m.init(8, 1);
	for (int y = 0; y < 4; y++) {
		unsigned char row[1] = {0xff};
		m.add_row(row);
	}
	T4Bits mb;
	m.encode_mh(&mb, 0, 0, 1);
	Bytes mh(mb.buf.begin(), mb.buf.begin() + (long)((mb.n + 7) / 8));
	mb.release();
	m.release();
	Bytes extra = {0xff, 0xed, 0x00, 0x08, 'M', 'R', 'C', 0x30, 0x12, 0x34,   /* EMSe */
		       0xff, 0xe1, 0x00, 0x04, 0xaa, 0xbb,                         /* APP1 */
		       0xff, 0xe3, 0x00, 0x00, 0x00, 0x0c, 'G', '3', 'F', 'A', 'X', 3,
		       0xff, 0xed};                                                /* APP3 */
	slc(&o, 4, true, false, 0, 100, 16, 8, none, 16, 8, mh, extra);
	slc(&o, 5, false, true, 0, 200, w, 16, blue, 0, 0, Bytes());
	/* layer 7 (no layer 6): the JPEG at 200, 8 by 4, at (0, 12) */
	jo.dpi = 200;
	Bytes jb2;
	j.pix.assign(32, 0x20);
	jpeg_encode(j, jo, &jb2);
	slc(&o, 7, true, true, 0, 200, 8, 4, white, 0, 12, jb2);
	o.insert(o.end(), {0xff, 0xd9, 0xff, 0xd9});

	T44Image d;
	ASSERT_EQ(t44_decode(o.data(), o.size(), 10000, &d), 0);
	ASSERT_EQ(d.width, w);
	ASSERT_EQ(d.height, 16u);
	ASSERT_EQ(d.comps, 3);
	unsigned char rgb_beige[3], rgb_red[3], rgb_blue[3], rgb_grey[3], rgb_dark[3];
	const unsigned char lab_grey[3] = {0x80, 0x80, 0x60}, lab_dark[3] = {0x20, 0x80, 0x60};
	t42_lab_to_rgb(beige, rgb_beige, 1);
	t42_lab_to_rgb(red, rgb_red, 1);
	t42_lab_to_rgb(blue, rgb_blue, 1);
	t42_lab_to_rgb(lab_grey, rgb_grey, 1);
	t42_lab_to_rgb(lab_dark, rgb_dark, 1);
	for (u32 y = 0; y < 16; y++)
		for (u32 x = 0; x < w; x++) {
			const unsigned char *e;
			int tol = 0;
			if (x < 8 && y >= 12)
				e = rgb_dark, tol = 3;          /* layer 7 */
			else if (x >= 16 && x < 32 && y >= 8)
				e = rgb_blue;                   /* layer 4's mask: 5 */
			else if (x >= 16)
				e = rgb_red;                    /* the main mask: 3 */
			else if (x >= 8 && y >= 4 && y < 12)
				e = rgb_grey, tol = 3;          /* layer 1's JPEG */
			else
				e = rgb_beige;                  /* layer 1's base */
			for (int c = 0; c < 3; c++)
				ASSERT_NEAR(d.pix[((size_t)y * w + x) * 3 + c], e[c], tol) << x << "," << y;
		}

	/* the same with the optional (4-octet) length in each SLC */
	Bytes b;
	for (size_t i = 0; i < o.size();) {
		if (i + 8 <= o.size() && o[i] == 0xff && o[i + 1] == 0xed && o[i + 2] == 0 &&
		    o[i + 3] == 30 && !memcmp(&o[i + 4], "MRC\x02", 4)) {
			b.insert(b.end(), {0xff, 0xed, 0x00, 0x00, 'M', 'R', 'C', 2});
			put32(&b, 30 + 4);
			b.insert(b.end(), o.begin() + (long)i + 8, o.begin() + (long)i + 32);
			i += 32;
		} else {
			b.push_back(o[i++]);
		}
	}
	T44Image d2;
	ASSERT_EQ(t44_decode(b.data(), b.size(), 10000, &d2), 0);
	EXPECT_TRUE(d2.pix == d.pix);
	/* no EOP: the stripe, early */
	EXPECT_EQ(t44_decode(o.data(), o.size() - 4, 10000, &d2), 1);
	EXPECT_EQ(d2.height, 16u);
}

/* modes 2 and 3, damaged: cut short, changed at random; never more
   than max_rows */
TEST(T44, Mode3Damaged)
{
	std::vector<unsigned char> text;
	T44Image img = page(3, 400, 400, true, &text);
	T44Options o;
	o.stripe = 100;
	o.mode = 3;
	Bytes out;
	t44_encode(img, o, &out);
	T44Image d;
	ASSERT_EQ(t44_decode(out.data(), out.size(), 10000, &d), 0);
	EXPECT_EQ(t44_decode(out.data(), out.size(), 150, &d), 1);
	EXPECT_EQ(d.height, 150u);
	ASSERT_EQ(t44_decode(out.data(), out.size() / 2, 10000, &d), 1);
	EXPECT_GT(d.height, 0u);
	EXPECT_LT(d.height, 400u);
	std::mt19937 rng(9);
	for (int k = 0; k < 300; k++) {
		Bytes b = out;
		for (int e = 0; e < 1 + k % 5; e++)
			b[rng() % b.size()] = (unsigned char)rng();
		s16 r = t44_decode(b.data(), b.size(), 1000, &d);
		if (r >= 0) {
			EXPECT_LE(d.height, 1000u);
			EXPECT_EQ(d.pix.size(), (size_t)d.width * d.height * d.comps);
		}
	}
}

/* mode 4: text in black and dark red (flat colours) as JBIG2 masks with
   a dictionary that the stripes share, and colour tags for the
   foreground; the text as sharp as in mode 3, in grey too */
TEST(T44, Mode4ColourTags)
{
	std::vector<unsigned char> text;
	T44Image img = page(3, 1728, 512, false, &text);
	T44Options o3, o4;
	o3.mode = 3;
	o4.mode = 4;
	Bytes b3, b4;
	t44_encode(img, o3, &b3);
	t44_encode(img, o4, &b4);
	EXPECT_EQ(b4[11], 4);
	EXPECT_EQ(b4[12], T44_MASK_JBIG2);
	EXPECT_EQ(b4[13], T44_IMAGE_T45);
	EXPECT_EQ(mrc_count(b4, 3), 1u);        /* the SDMc */
	EXPECT_EQ(mrc_count(b4, 4), 3u);        /* use in 2 stripes, forget */
	EXPECT_EQ(mrc_count(b4, 12), 2u);       /* a JB2e a mask */
	EXPECT_EQ(mrc_count(b4, 13), 2u);       /* a CLIe a foreground */
	EXPECT_EQ(slc_coder(b4, 2), 4);         /* JBIG2 */
	EXPECT_EQ(slc_coder(b4, 3), 2);         /* T.45 */
	std::vector<int> n = slc_numbers(b4);
	EXPECT_EQ(n, std::vector<int>({2, 1, 3, 2, 1, 3}));
	T44Image d4;
	ASSERT_EQ(t44_decode(b4.data(), b4.size(), 10000, &d4), 0);
	ASSERT_EQ(d4.comps, 3);
	ASSERT_EQ(d4.height, 512u);
	unsigned char red[3] = {150, 0, 0}, lab[3], red2[3];
	t42_rgb_to_lab(red, lab, 1);
	t42_lab_to_rgb(lab, red2, 1);
	size_t bad = 0;
	for (size_t i = 0; i < text.size(); i++)
		for (int c = 0; c < 3; c++) {
			int want = img.pix[i * 3 + c];
			if (want == 150 || (img.pix[i * 3] == 150 && c))
				want = red2[c];
			bad += abs((int)d4.pix[i * 3 + c] - want) > 2;
		}
	EXPECT_EQ(bad, 0u);
	printf("two text colours: mode 3 %zu octets, mode 4 %zu\n", b3.size(), b4.size());
	EXPECT_LT(b4.size(), b3.size());

	/* grey: one component a tag */
	T44Image g = page(1, 1728, 300, false, &text);
	Bytes bg;
	t44_encode(g, o4, &bg);
	T44Image dg;
	ASSERT_EQ(t44_decode(bg.data(), bg.size(), 10000, &dg), 0);
	ASSERT_EQ(dg.comps, 1);
	bad = 0;
	for (size_t i = 0; i < text.size(); i++)
		bad += abs((int)dg.pix[i] - (int)g.pix[i]) > 2;
	EXPECT_EQ(bad, 0u);

	/* one stripe: no shared dictionary */
	T44Options one = o4;
	one.stripe = 512;
	Bytes b1;
	t44_encode(img, one, &b1);
	EXPECT_EQ(mrc_count(b1, 3), 0u);
	EXPECT_EQ(mrc_count(b1, 4), 0u);
	ASSERT_EQ(t44_decode(b1.data(), b1.size(), 10000, &d4), 0);
}

/* mode 4 over a picture: the background JPEG stays; text of a colour
   that changes along it has a JPEG foreground, not colour tags */
TEST(T44, Mode4Foregrounds)
{
	std::vector<unsigned char> text;
	T44Image pic = page(3, 1728, 300, true, &text);
	T44Options o4;
	o4.mode = 4;
	Bytes b;
	t44_encode(pic, o4, &b);
	EXPECT_EQ(b[13], T44_IMAGE_JPEG | T44_IMAGE_T45);
	EXPECT_EQ(slc_coder(b, 3), 2);
	T44Image d;
	ASSERT_EQ(t44_decode(b.data(), b.size(), 10000, &d), 0);
	Bytes p, op;
	for (size_t i = 0; i < text.size(); i++)
		if (!text[i])
			for (int c = 0; c < 3; c++)
				p.push_back(d.pix[i * 3 + c]), op.push_back(pic.pix[i * 3 + c]);
	EXPECT_GT(psnr(op, p), 40);

	/* the text's red 0, 40, 80 or 120 by the column: not one colour
	   in a symbol */
	T44Image ramp = page(3, 1728, 300, false, &text);
	for (size_t i = 0; i < text.size(); i++)
		if (text[i])
			ramp.pix[i * 3] = (unsigned char)(i % 4 * 40);
	T44Options o2;
	o2.mode = 2;
	Bytes b2;
	t44_encode(ramp, o2, &b2);
	t44_encode(ramp, o4, &b);
	EXPECT_EQ(b[13], T44_IMAGE_JPEG);
	EXPECT_EQ(slc_coder(b, 3), 0);
	EXPECT_EQ(mrc_count(b, 13), 0u);
	ASSERT_EQ(t44_decode(b.data(), b.size(), 10000, &d), 0);
	T44Image d2;
	ASSERT_EQ(t44_decode(b2.data(), b2.size(), 10000, &d2), 0);
	/* the foreground as in mode 2 */
	Bytes t, t2, ot;
	for (size_t i = 0; i < text.size(); i++)
		if (text[i])
			for (int c = 0; c < 3; c++) {
				t.push_back(d.pix[i * 3 + c]);
				t2.push_back(d2.pix[i * 3 + c]);
				ot.push_back(ramp.pix[i * 3 + c]);
			}
	EXPECT_GT(psnr(ot, t), psnr(ot, t2) - 0.5);
}

/* a mode 4 page as another coder may write it: stripes of 16 lines,
   64 pels wide, three squares of 8 pels in a JBIG2 mask, their colour
   tags in each colour interpreter of Table B.4 */
TEST(T44, Mode4HandWritten)
{
	const u32 w = 64, sh = 16;
	Jbig2Bitmap bm;
	bm.init((s32)w, (s32)sh, 0);
	const u32 sx[3] = {4, 24, 44};
	for (u32 k = 0; k < 3; k++)
		for (u32 y = 4; y < 12; y++)
			for (u32 x = sx[k]; x < sx[k] + 8; x++)
				bm.px[(size_t)y * w + x] = 1;
	Jbig2EncOptions jo;
	jo.huffman = 1;
	jo.file = 0;
	jo.stripe = (s32)sh;
	Bytes jb;
	std::vector<Jbig2Instance> ins;
	ASSERT_EQ(jbig2_encode(bm, jo, &jb, &ins), 0);
	ASSERT_EQ(ins.size(), 3u);
	/* the square of each instance */
	auto square = [&](size_t i) { return ins[i].x < 20 ? 0 : ins[i].x < 40 ? 1 : 2; };

	/* a stripe: layer 2 the JBIG2 mask, layer 3 the tags (vals: for
	   each square) in interpreter cli, extra segments after its CLIe */
	auto stripe = [&](Bytes *o, const Bytes &mask, s16 ncomp, const std::vector<u32> &vals,
			  int cli, const Bytes &mask_extra, const Bytes &extra) {
		sost_a(o, 0x07);
		Bytes e2 = mask_extra, e3;
		Bytes j = mrc(12, {0x43});
		e2.insert(e2.end(), j.begin(), j.end());
		if (cli >= 0)
			e3 = mrc(13, {(unsigned char)cli});
		e3.insert(e3.end(), extra.begin(), extra.end());
		T45Values v;
		v.ncomp = ncomp;
		v.complen = 1;
		for (size_t i = 0; i < ins.size(); i++)
			for (s16 c = 0; c < ncomp; c++)
				v.vals.push_back(vals[square(i) * ncomp + c]);
		Bytes t;
		t45_encode(v, &t);
		slc(o, 2, true, false, 4, 200, w, sh, black, 0, 0, mask, e2);
		slc(o, 1, false, true, 0, 200, w, sh, white, 0, 0, Bytes());
		slc(o, 3, true, true, 2, 0, 0, 0, black, 0, 0, t, e3);
	};
	auto rgb = [](const unsigned char *lab) {
		static unsigned char c[3];
		t42_lab_to_rgb(lab, c, 1);
		return c;
	};
	/* expect the squares in these sRGB colours, white around */
	auto check = [&](const T44Image &d, u32 y0, const unsigned char want[3][3], int tol) {
		ASSERT_GE(d.height, y0 + sh);
		for (u32 y = 0; y < sh; y++)
			for (u32 x = 0; x < w; x++) {
				int k = -1;
				for (int q = 0; q < 3; q++)
					if (x >= sx[q] && x < sx[q] + 8 && y >= 4 && y < 12)
						k = q;
				for (int c = 0; c < 3; c++) {
					int v = d.comps == 3 ? d.pix[(((size_t)y0 + y) * w + x) * 3 + c]
						: d.pix[((size_t)y0 + y) * w + x];
					ASSERT_NEAR(v, k < 0 ? 255 : want[k][c], k < 0 ? 0 : tol)
						<< x << "," << y0 + y;
				}
			}
	};

	/* CIELAB 8 bit (no CLIe: the default) */
	{
		const unsigned char l[3][3] = {{0x40, 0xc0, 0x80}, {0x80, 0x50, 0x90}, {0x30, 0x80, 0x20}};
		Bytes o = sop(4, T44_MASK_JBIG2, T44_IMAGE_T45, 200, w);
		stripe(&o, jb, 3, {0x40, 0xc0, 0x80, 0x80, 0x50, 0x90, 0x30, 0x80, 0x20}, -1, Bytes(),
		       Bytes());
		o.insert(o.end(), {0xff, 0xd9, 0xff, 0xd9});
		T44Image d;
		ASSERT_EQ(t44_decode(o.data(), o.size(), 10000, &d), 0);
		unsigned char want[3][3];
		for (int k = 0; k < 3; k++)
			memcpy(want[k], rgb(l[k]), 3);
		check(d, 0, want, 1);
	}
	/* one bit a primary: RGB (NCOMP 1, red the highest bit), CMY,
	   CMYK */
	{
		Bytes o = sop(4, T44_MASK_JBIG2, T44_IMAGE_T45, 200, w);
		stripe(&o, jb, 1, {4, 2, 1}, 16, Bytes(), Bytes());          /* red, green, blue */
		stripe(&o, jb, 3, {0, 1, 1, 1, 0, 1, 1, 1, 0}, 17, Bytes(), Bytes()); /* red, green, blue */
		stripe(&o, jb, 4, {0, 0, 0, 1, 1, 1, 0, 0, 0, 1, 1, 0}, 18, Bytes(), Bytes()); /* black, blue, red */
		o.insert(o.end(), {0xff, 0xd9, 0xff, 0xd9});
		T44Image d;
		ASSERT_EQ(t44_decode(o.data(), o.size(), 10000, &d), 0);
		ASSERT_EQ(d.height, 3 * sh);
		const unsigned char p[5][3] = {{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {0, 0, 0}, {0, 0, 0}};
		unsigned char lab[3], want[3][3];
		for (int k = 0; k < 3; k++) {
			t42_rgb_to_lab(p[k], lab, 1);
			memcpy(want[k], rgb(lab), 3);
		}
		check(d, 0, want, 1);
		check(d, sh, want, 1);
		unsigned char cmyk[3][3];
		for (int k = 0; k < 3; k++) {
			const unsigned char *src = k == 0 ? p[3] : k == 1 ? p[2] : p[0];
			t42_rgb_to_lab(src, lab, 1);
			memcpy(cmyk[k], rgb(lab), 3);
		}
		check(d, 2 * sh, cmyk, 1);
	}
	/* a palette (G3FAX6) of CIELAB entries, and YCC */
	{
		const unsigned char l[3][3] = {{0x40, 0xc0, 0x80}, {0x80, 0x50, 0x90}, {0x30, 0x80, 0x20}};
		Bytes pal = {0xff, 0xe3};
		put32(&pal, 16 + 9);
		pal.insert(pal.end(), {'G', '3', 'F', 'A', 'X', 6});
		put16(&pal, 1);
		put32(&pal, 3);
		for (int k = 2; k >= 0; k--)
			pal.insert(pal.end(), l[k], l[k] + 3);          /* entry 0: l[2] */
		Bytes o = sop(4, T44_MASK_JBIG2, T44_IMAGE_T45, 200, w);
		stripe(&o, jb, 1, {2, 1, 0}, 32, Bytes(), pal);
		stripe(&o, jb, 3, {128, 128, 128, 200, 128, 128, 50, 128, 128}, 2, Bytes(), Bytes());
		o.insert(o.end(), {0xff, 0xd9, 0xff, 0xd9});
		T44Image d;
		ASSERT_EQ(t44_decode(o.data(), o.size(), 10000, &d), 0);
		unsigned char want[3][3];
		for (int k = 0; k < 3; k++)
			memcpy(want[k], rgb(l[k]), 3);
		check(d, 0, want, 1);
		/* YCC of greys: Y the grey */
		const unsigned char greys[3] = {128, 200, 50};
		unsigned char ycc[3][3], lab[3];
		for (int k = 0; k < 3; k++) {
			unsigned char gg[3] = {greys[k], greys[k], greys[k]};
			t42_rgb_to_lab(gg, lab, 1);
			memcpy(ycc[k], rgb(lab), 3);
		}
		check(d, sh, ycc, 2);
	}
	/* shared data: a dictionary of the squares, used by two stripes;
	   forgotten after the first, the second is none */
	{
		Jbig2Dict dict;
		Bytes sd;
		ASSERT_EQ(jbig2_encode_dict({&bm, &bm}, 1, &dict, &sd), 0);
		ASSERT_FALSE(dict.syms.empty());
		Jbig2EncOptions js = jo;
		js.dict = &dict;
		Bytes jm;
		std::vector<Jbig2Instance> ins2;
		ASSERT_EQ(jbig2_encode(bm, js, &jm, &ins2), 0);
		ASSERT_EQ(ins2.size(), 3u);
		EXPECT_LT(jm.size(), jb.size());
		Bytes c = {0, 0, 0, 7, 1};
		c.insert(c.end(), sd.begin(), sd.end());
		const Bytes sdmc = mrc(3, c), use = mrc(4, {1, 0, 1, 0, 0, 0, 7}),
			forget = mrc(4, {2, 0, 1, 0, 0, 0, 7}), both = mrc(4, {3, 0, 1, 0, 0, 0, 7});
		const std::vector<u32> grey3 = {0x40, 0x80, 0x60, 0x40, 0x80, 0x60, 0x40, 0x80, 0x60};
		auto page4 = [&](const Bytes &between, const Bytes &first_use) {
			Bytes o = sop(4, T44_MASK_JBIG2, T44_IMAGE_T45, 200, w);
			o.insert(o.end(), sdmc.begin(), sdmc.end());
			stripe(&o, jm, 3, grey3, 0, first_use, Bytes());
			o.insert(o.end(), between.begin(), between.end());
			stripe(&o, jm, 3, grey3, 0, use, Bytes());
			o.insert(o.end(), {0xff, 0xd9, 0xff, 0xd9});
			return o;
		};
		/* the rows of a stripe all white */
		auto white_rows = [&](const T44Image &d, u32 y0) {
			for (size_t i = (size_t)y0 * w * d.comps; i < (size_t)(y0 + sh) * w * d.comps; i++)
				if (d.pix[i] != 255)
					return false;
			return true;
		};
		T44Image d;
		Bytes o = page4(Bytes(), use);
		ASSERT_EQ(t44_decode(o.data(), o.size(), 10000, &d), 0);
		ASSERT_EQ(d.height, 2 * sh);
		EXPECT_EQ(d.comps, 1);
		EXPECT_FALSE(white_rows(d, 0));
		EXPECT_FALSE(white_rows(d, sh));
		/* forgotten: the second mask cannot be decoded, its stripe
		   is the background and the page ends there */
		o = page4(forget, use);
		ASSERT_EQ(t44_decode(o.data(), o.size(), 10000, &d), 1);
		ASSERT_EQ(d.height, 2 * sh);
		EXPECT_FALSE(white_rows(d, 0));
		EXPECT_TRUE(white_rows(d, sh));
		o = page4(Bytes(), both);
		ASSERT_EQ(t44_decode(o.data(), o.size(), 10000, &d), 1);
		ASSERT_EQ(d.height, 2 * sh);
		EXPECT_FALSE(white_rows(d, 0));
		EXPECT_TRUE(white_rows(d, sh));
		/* not used: the first mask refers to a dictionary that it
		   has not */
		o = page4(Bytes(), Bytes());
		ASSERT_EQ(t44_decode(o.data(), o.size(), 10000, &d), 1);
		ASSERT_EQ(d.height, sh);
		EXPECT_TRUE(white_rows(d, 0));
	}
}

/* MRCbw (T.4 H.5.5), modes 1 to 4: the mask alone (layer 2, no image
   coders in the SOP), each pel darker than the middle grey black and
   the rest white, exact; a page with image layers read as MRCbw: the
   image layers ignored, its text black on white */
TEST(T44, MrcBw)
{
	std::vector<unsigned char> text;
	T44Image img = page(1, 1728, 300, true, &text);
	for (s16 mode = 1; mode <= 4; mode++) {
		T44Options o;
		o.bw = 1;
		o.mode = mode;
		o.stripe = 128;
		Bytes out;
		t44_encode(img, o, &out);
		EXPECT_EQ(out[13], 0) << mode;          /* (no image coders) */
		EXPECT_NE(out[12], 0) << mode;
		if (mode >= 2) {
			for (int n : slc_numbers(out))
				EXPECT_EQ(n, 2) << mode;
			EXPECT_EQ(slc_numbers(out).size(), 3u) << mode;
		}
		for (bool bw : {false, true}) {
			T44Image d;
			ASSERT_EQ(t44_decode(out.data(), out.size(), 10000, &d, bw), 0) << mode;
			ASSERT_EQ(d.comps, 1);
			ASSERT_EQ(d.height, img.height);
			for (size_t i = 0; i < text.size(); i++)
				ASSERT_EQ(d.pix[i], img.pix[i] < 128 ? 0 : 255) << mode << " " << i;
		}
		printf("MRCbw mode %d: %zu octets\n", mode, out.size());
	}
	/* colour MRC read as MRCbw */
	T44Image c = page(3, 1728, 300, true, &text);
	for (s16 mode : {1, 2}) {
		T44Options o;
		o.mode = mode;
		Bytes out;
		t44_encode(c, o, &out);
		T44Image d;
		ASSERT_EQ(t44_decode(out.data(), out.size(), 10000, &d, true), 0);
		ASSERT_EQ(d.comps, 1);
		size_t black = 0, wrong = 0;
		for (size_t i = 0; i < text.size(); i++) {
			ASSERT_TRUE(d.pix[i] == 0 || d.pix[i] == 255);
			black += d.pix[i] == 0;
			wrong += (d.pix[i] == 0) != (text[i] != 0);
		}
		EXPECT_GT(black, 1000u);
		EXPECT_LT(wrong, black / 20) << mode;
	}
}

/* damaged mode 4 pages: cut short (the stripes so far), changed at
   random; never more than max_rows */
TEST(T44, Mode4Damaged)
{
	std::vector<unsigned char> text;
	T44Image img = page(3, 400, 400, true, &text);
	T44Options o;
	o.stripe = 100;
	o.mode = 4;
	Bytes out;
	t44_encode(img, o, &out);
	T44Image d;
	ASSERT_EQ(t44_decode(out.data(), out.size(), 10000, &d), 0);
	EXPECT_EQ(t44_decode(out.data(), out.size(), 150, &d), 1);
	EXPECT_EQ(d.height, 150u);
	ASSERT_EQ(t44_decode(out.data(), out.size() / 2, 10000, &d), 1);
	EXPECT_GT(d.height, 0u);
	EXPECT_LT(d.height, 400u);
	std::mt19937 rng(11);
	for (int k = 0; k < 300; k++) {
		Bytes b = out;
		for (int e = 0; e < 1 + k % 5; e++)
			b[rng() % b.size()] = (unsigned char)rng();
		s16 r = t44_decode(b.data(), b.size(), 1000, &d);
		if (r >= 0) {
			EXPECT_LE(d.height, 1000u);
			EXPECT_EQ(d.pix.size(), (size_t)d.width * d.height * d.comps);
		}
	}
}

namespace {

/* an sRGB colour as T.42/YCC octets (8 bits) */
void rgb_ycc(const unsigned char *rgb, unsigned char *ycc)
{
	T42Colour c;
	c.space = T42_YCC;
	u16 v[3];
	t42_from_rgb(c, rgb, v, 1);
	for (int k = 0; k < 3; k++)
		ycc[k] = (unsigned char)v[k];
}

/* an sRGB colour as the decoder gives it back from YCC octets: through
   sRGB and the CIELAB octets */
void ycc_back(const unsigned char *rgb, unsigned char *out)
{
	T42Colour c;
	c.space = T42_YCC;
	unsigned char ycc[3], r[3], lab[3];
	rgb_ycc(rgb, ycc);
	u16 v[3] = {ycc[0], ycc[1], ycc[2]};
	t42_to_rgb(c, v, r, 1);
	t42_rgb_to_lab(r, lab, 1);
	t42_lab_to_rgb(lab, out, 1);
}

/* the pels of two images that are more than tol apart in a sample */
size_t pels_apart(const T44Image &a, const T44Image &b, int tol)
{
	size_t bad = 0;
	for (size_t i = 0; i < a.pix.size() && i < b.pix.size(); i++)
		bad += abs((int)a.pix[i] - (int)b.pix[i]) > tol;
	return bad;
}

} // namespace

/* the image layers in YCC (T44Options::ycc, Table 2 bits 3 and 5): in
   each mode, the SOP and the SLCs give the YCC coders only, and the page
   comes back as close as in CIELAB, in colour and in grey.  Text of
   flat colours (modes 3 and 4: base colours and colour tags in YCC)
   comes back exact.  Mode 1 with no coded image layer is in CIELAB */
TEST(T44, Ycc)
{
	for (s16 comps : {3, 1}) {
		std::vector<unsigned char> text;
		T44Image img = page(comps, 1728, 512, true, &text);
		for (s16 mode = 1; mode <= 4; mode++) {
			T44Options lab, ycc;
			lab.mode = ycc.mode = mode;
			ycc.ycc = true;
			Bytes bl, by;
			t44_encode(img, lab, &bl);
			t44_encode(img, ycc, &by);
			EXPECT_EQ(by[13] & 0x07, 0) << "mode " << mode;
			EXPECT_NE(by[13] & T44_IMAGE_JPEG_YCC, 0) << "mode " << mode;
			if (mode >= 2) {
				EXPECT_EQ(slc_coder(by, 1), 3) << "mode " << mode;
			}
			T44Image dl, dy;
			ASSERT_EQ(t44_decode(bl.data(), bl.size(), 10000, &dl), 0);
			ASSERT_EQ(t44_decode(by.data(), by.size(), 10000, &dy), 0);
			ASSERT_EQ(dy.comps, comps);
			ASSERT_EQ(dy.height, img.height);
			const f64 ql = psnr(img.pix, dl.pix), qy = psnr(img.pix, dy.pix);
			printf("%d components, mode %d: CIELAB %zu octets %.1f dB, YCC %zu octets %.1f dB\n",
			       comps, mode, bl.size(), ql, by.size(), qy);
			EXPECT_GT(qy, 30) << "mode " << mode;
			EXPECT_GT(qy, ql - 3) << "mode " << mode;
		}
	}

	/* black and dark red text on white: exact in modes 3 and 4 */
	std::vector<unsigned char> text;
	T44Image img = page(3, 1728, 512, false, &text);
	const unsigned char red[3] = {150, 0, 0}, blk[3] = {0, 0, 0};
	unsigned char red2[3], blk2[3];
	ycc_back(red, red2);
	ycc_back(blk, blk2);
	for (s16 mode : {3, 4}) {
		T44Options o;
		o.mode = mode;
		o.ycc = true;
		Bytes b;
		t44_encode(img, o, &b);
		if (mode == 4) {
			EXPECT_EQ(b[13], T44_IMAGE_T45_YCC);
			EXPECT_EQ(slc_coder(b, 3), 5);
		}
		T44Image d;
		ASSERT_EQ(t44_decode(b.data(), b.size(), 10000, &d), 0);
		ASSERT_EQ(d.comps, 3);
		size_t bad = 0;
		for (size_t i = 0; i < text.size(); i++) {
			const unsigned char *p = &img.pix[i * 3];
			const unsigned char *want = p[0] == 150 ? red2 : p[0] == 0 ? blk2 : p;
			for (int c = 0; c < 3; c++)
				bad += abs((int)d.pix[i * 3 + c] - want[c]) > 2;
		}
		EXPECT_EQ(bad, 0u) << "mode " << mode;
	}

	/* mode 1, black text on white: no coded image layer, thus the
	   page as in CIELAB */
	T44Image g = page(1, 1728, 300, false, &text);
	T44Options lab, ycc;
	ycc.ycc = true;
	Bytes bl, by;
	t44_encode(g, lab, &bl);
	t44_encode(g, ycc, &by);
	EXPECT_EQ(by[13], 0);
	EXPECT_EQ(by, bl);
}

/* YCC image layers as another coder may write them.  Mode 2, a stripe
   of 16 lines, 32 pels wide: a T.85 main mask (the right half 1), the
   background a YCC JPEG (Table 2 bit 3) of a flat ochre, the foreground
   no coded data and a red YCC base colour.  A second stripe of 8 lines:
   a main mask with no coded data, the background a T.43 colour image in
   YCC (bit 4) of blue.  Mode 1: the SOP gives JPEG in YCC only, and a
   stripe with no layers has the SOSt's background colour in YCC.  Each
   colour comes back from YCC; the same octets as CIELAB give others */
TEST(T44, YccHandWritten)
{
	const u32 w = 32;
	const unsigned char ochre[3] = {200, 160, 60}, red[3] = {200, 0, 0}, blue[3] = {40, 90, 200};
	unsigned char y_red[3], y_blue[3];
	rgb_ycc(red, y_red);
	rgb_ycc(blue, y_blue);

	Bytes o = sop(2, T44_MASK_JBIG, T44_IMAGE_JPEG_YCC | T44_IMAGE_T43_YCC, 200, w);
	o[10] = 0;
	sost_a(&o, 0x07);
	/* layer 2: T.85, the right half 1 */
	T4Page m;
	m.init((s16)w, 1);
	for (u32 y = 0; y < 16; y++) {
		unsigned char row[4] = {0, 0, 0xff, 0xff};
		m.add_row(row);
	}
	Bytes mb;
	jbig_encode(&m, JbigOptions(), &mb);
	m.release();
	slc(&o, 2, true, false, 3, 200, w, 16, black, 0, 0, mb);
	/* layer 1: a JPEG in YCC */
	JpegImage j;
	j.width = w;
	j.height = 16;
	j.comps = 3;
	j.colour.space = T42_YCC;
	Bytes rgb;
	for (u32 i = 0; i < w * 16; i++)
		rgb.insert(rgb.end(), ochre, ochre + 3);
	ASSERT_TRUE(t42_image_from_rgb(&j, rgb.data()));
	Bytes jb;
	jpeg_encode(j, JpegOptions(), &jb);
	slc(&o, 1, true, true, 3, 200, w, 16, white, 0, 0, jb);
	/* layer 3: no coded data, red in YCC */
	slc(&o, 3, false, true, 3, 200, w, 16, y_red, 0, 0, Bytes());

	/* the second stripe: a T.43 background in YCC */
	sost_a(&o, 0x03);
	slc(&o, 2, false, false, 3, 200, w, 8, black, 0, 0, Bytes());
	T43Image t;
	t.type = T43_COLOUR;
	t.bits[0] = t.bits[1] = t.bits[2] = 8;
	t.width = w;
	t.height = 8;
	for (u32 i = 0; i < w * 8; i++)
		t.pix.insert(t.pix.end(), {y_blue[0], y_blue[1], y_blue[2]});
	Bytes tb;
	t43_encode(t, T43Options(), &tb);
	slc(&o, 1, true, true, 4, 200, w, 8, white, 0, 0, tb);
	o.insert(o.end(), {0xff, 0xd9, 0xff, 0xd9});

	T44Image d;
	ASSERT_EQ(t44_decode(o.data(), o.size(), 100, &d), 0);
	ASSERT_EQ(d.comps, 3);
	ASSERT_EQ(d.height, 24u);
	unsigned char want[3][3];
	ycc_back(ochre, want[0]);
	ycc_back(red, want[1]);
	ycc_back(blue, want[2]);
	size_t bad = 0;
	for (u32 y = 0; y < 24; y++)
		for (u32 x = 0; x < w; x++) {
			const unsigned char *c = want[y >= 16 ? 2 : x >= 16 ? 1 : 0];
			for (int k = 0; k < 3; k++)
				bad += abs((int)d.pix[((size_t)y * w + x) * 3 + k] - c[k]) > 4;
		}
	EXPECT_EQ(bad, 0u);

	/* the same octets with the CIELAB coders: other colours */
	Bytes ol = o;
	ol[13] = T44_IMAGE_JPEG | T44_IMAGE_T43;
	for (size_t i = 0; i + 11 < ol.size(); i++)
		if (ol[i] == 0xff && ol[i + 1] == 0xed && ol[i + 3] == 30 &&
		    !memcmp(&ol[i + 4], "MRC\x02", 4) && (ol[i + 9] & 2))
			ol[i + 10] -= 3;
	T44Image dl;
	ASSERT_EQ(t44_decode(ol.data(), ol.size(), 100, &dl), 0);
	EXPECT_GT(pels_apart(d, dl, 20), (size_t)w * 24);

	/* mode 1: the SOSt's background colour in YCC */
	unsigned char y_green[3];
	const unsigned char green[3] = {30, 160, 30};
	rgb_ycc(green, y_green);
	Bytes o1 = sop(1, T44_MASK_MMR, T44_IMAGE_JPEG_YCC, 200, w);
	sost(&o1, 0x00, y_green, black, 0, 0, 0, 0, 8, 0);
	o1.insert(o1.end(), {0xff, 0xd9, 0xff, 0xd9});
	ASSERT_EQ(t44_decode(o1.data(), o1.size(), 100, &d), 0);
	ASSERT_EQ(d.comps, 3);
	ycc_back(green, want[0]);
	bad = 0;
	for (size_t i = 0; i < (size_t)w * 8; i++)
		for (int k = 0; k < 3; k++)
			bad += abs((int)d.pix[i * 3 + k] - want[0][k]) > 2;
	EXPECT_EQ(bad, 0u);
}

/* a 12-bit CIELAB JPEG image layer (T.42 with 12 bits a component):
   mode 2, a stripe of 8 lines, 16 pels wide, the main mask with no coded
   data, the background a 12-bit JPEG of a flat teal.  The colour comes
   back */
TEST(T44, Jpeg12Layer)
{
	const u32 w = 16;
	const unsigned char teal[3] = {40, 150, 140};
	Bytes o = sop(2, T44_MASK_JBIG, T44_IMAGE_JPEG, 200, w);
	o[10] = 0;
	sost_a(&o, 0x03);
	slc(&o, 2, false, false, 3, 200, w, 8, black, 0, 0, Bytes());
	JpegImage j;
	j.width = w;
	j.height = 8;
	j.comps = 3;
	j.colour.bits = 12;
	Bytes rgb;
	for (u32 i = 0; i < w * 8; i++)
		rgb.insert(rgb.end(), teal, teal + 3);
	ASSERT_TRUE(t42_image_from_rgb(&j, rgb.data()));
	Bytes jb;
	ASSERT_TRUE(jpeg_encode(j, JpegOptions(), &jb));
	slc(&o, 1, true, true, 0, 200, w, 8, white, 0, 0, jb);
	o.insert(o.end(), {0xff, 0xd9, 0xff, 0xd9});
	T44Image d;
	ASSERT_EQ(t44_decode(o.data(), o.size(), 100, &d), 0);
	ASSERT_EQ(d.comps, 3);
	ASSERT_EQ(d.pix.size(), (size_t)w * 8 * 3);
	size_t bad = 0;
	for (size_t i = 0; i < (size_t)w * 8; i++)
		for (int k = 0; k < 3; k++)
			bad += abs((int)d.pix[i * 3 + k] - teal[k]) > 4;
	EXPECT_EQ(bad, 0u);
}

namespace {

/* a CIELAB gamut that is not the default: L* 0 to 100, a* and b* -110
   to 110 */
T42Gamut wide_gamut()
{
	T42Gamut g;
	g.offset[0] = 0;
	g.offset[1] = 128;
	g.offset[2] = 128;
	g.range[0] = 100;
	g.range[1] = 220;
	g.range[2] = 220;
	return g;
}

/* an sRGB colour as 8-bit octets of CIELAB colour c */
void rgb_in(const T42Colour &c, const unsigned char *rgb, unsigned char *out)
{
	u16 v[3];
	ASSERT_TRUE(t42_from_rgb(c, rgb, v, 1));
	for (int k = 0; k < 3; k++)
		out[k] = (unsigned char)v[k];
}

/* an sRGB colour as the decoder gives it back from T.42's default
   CIELAB octets */
void lab_back(const unsigned char *rgb, unsigned char *out)
{
	unsigned char lab[3];
	t42_rgb_to_lab(rgb, lab, 1);
	t42_lab_to_rgb(lab, out, 1);
}

/* the first parameter octet of the first MRC id segment of a page, -1
   if there is none */
int mrc_param(const Bytes &b, unsigned char id)
{
	for (size_t i = 0; i + 8 < b.size(); i++)
		if (b[i] == 0xff && b[i + 1] == 0xed && !memcmp(&b[i + 4], "MRC", 3) && b[i + 7] == id)
			return b[i + 8];
	return -1;
}

/* the number of APP1 G3FAX n segments (T.4 E.6) in a page */
size_t g3fax_count(const Bytes &b, unsigned char n)
{
	size_t k = 0;
	for (size_t i = 0; i + 10 < b.size(); i++)
		k += b[i] == 0xff && b[i + 1] == 0xe1 && !memcmp(&b[i + 4], "G3FAX", 5) && b[i + 9] == n;
	return k;
}

} // namespace

/* other gamuts and illuminants (T44Options::gamut and illuminant): the
   page has an OMSgl and an OMSi after the TN (9.2.2), its JPEG image
   layers have G3FAX1 and G3FAX2, and its base colours are in the same
   gamut.  The page comes back almost as close as in the default CIELAB
   (the wider gamut has larger steps), in each mode, in colour and in
   grey; text of flat colours (mode 3) comes
   back exact.  The default gamut and D50 give no OMS segments */
TEST(T44, OtherGamuts)
{
	for (s16 comps : {3, 1}) {
		std::vector<unsigned char> text;
		T44Image img = page(comps, 1728, 512, true, &text);
		for (s16 mode = 1; mode <= 4; mode++) {
			T44Options def, oth;
			def.mode = oth.mode = mode;
			oth.gamut = wide_gamut();
			oth.illuminant = T42_D65;
			Bytes bd, bo;
			t44_encode(img, def, &bd);
			t44_encode(img, oth, &bo);
			EXPECT_EQ(mrc_count(bd, 10), 0u);
			EXPECT_EQ(mrc_count(bd, 11), 0u);
			EXPECT_EQ(g3fax_count(bd, 1), 0u);
			EXPECT_EQ(mrc_count(bo, 10), 1u) << mode;
			EXPECT_EQ(mrc_count(bo, 11), 1u) << mode;
			EXPECT_GE(g3fax_count(bo, 1), 1u) << mode;
			EXPECT_EQ(g3fax_count(bo, 1), g3fax_count(bo, 2)) << mode;
			T44Image dd, dob;
			ASSERT_EQ(t44_decode(bd.data(), bd.size(), 10000, &dd), 0);
			ASSERT_EQ(t44_decode(bo.data(), bo.size(), 10000, &dob), 0);
			ASSERT_EQ(dob.comps, comps);
			const f64 qd = psnr(img.pix, dd.pix), qo = psnr(img.pix, dob.pix);
			printf("%s mode %d: default %.1f dB, wide gamut and D65 %.1f dB\n",
			       comps == 3 ? "colour" : "grey", mode, qd, qo);
			EXPECT_GT(qo, qd - 2.5) << mode;
		}
	}
	/* mode 3: text in two flat colours, base colours only */
	std::vector<unsigned char> text;
	T44Image img = page(3, 1728, 512, false, &text);
	T44Options o;
	o.mode = 3;
	o.gamut = wide_gamut();
	o.illuminant = T42_D65;
	Bytes b;
	t44_encode(img, o, &b);
	EXPECT_EQ(g3fax_count(b, 1), 0u);       /* (no JPEG) */
	T44Image d;
	ASSERT_EQ(t44_decode(b.data(), b.size(), 10000, &d), 0);
	size_t bad = 0;
	for (size_t i = 0; i < text.size(); i++) {
		unsigned char want[3];
		lab_back(&img.pix[i * 3], want);
		for (int c = 0; c < 3; c++)
			bad += abs((int)d.pix[i * 3 + c] - want[c]) > 3;
	}
	EXPECT_EQ(bad, 0u);
	/* the OMS segments removed: the base colours are other colours */
	Bytes bn;
	for (size_t i = 0; i < b.size();) {
		if (i + 8 < b.size() && b[i] == 0xff && b[i + 1] == 0xed && !memcmp(&b[i + 4], "MRC", 3) &&
		    (b[i + 7] == 10 || b[i + 7] == 11)) {
			i += 2 + ((size_t)b[i + 2] << 8 | b[i + 3]);
			continue;
		}
		bn.push_back(b[i++]);
	}
	ASSERT_EQ(bn.size(), b.size() - 20 - 12);
	T44Image dn;
	ASSERT_EQ(t44_decode(bn.data(), bn.size(), 10000, &dn), 0);
	EXPECT_GT(pels_apart(d, dn, 8), 1000u);
}

/* a page with other gamuts as another coder can write it: mode 2, an
   OMSgl and an OMSi after the TN; a background JPEG with G3FAX1 and
   G3FAX2 (another gamut, illuminant F11); a foreground base colour in
   the OMSgl's gamut and illuminant (D75); then mode 1 with SOSt colours
   in the gamut, and an OMSgy for YCC base colours */
TEST(T44, OtherGamutsHandWritten)
{
	const u32 w = 32;
	const unsigned char teal[3] = {40, 150, 140}, red[3] = {200, 30, 30}, green[3] = {30, 160, 30};
	T42Colour base;
	base.gamut = wide_gamut();
	base.illuminant = T42_D75;
	T42Colour img;
	img.gamut.offset[0] = 10;
	img.gamut.range[0] = 110;
	img.gamut.offset[1] = 100;
	img.gamut.range[1] = 200;
	img.illuminant = T42_F11;
	auto oms = [&](const T42Colour &c) {
		Bytes p;
		for (int i = 0; i < 3; i++) {
			put16(&p, (u16)c.gamut.offset[i]);
			put16(&p, (u16)c.gamut.range[i]);
		}
		Bytes o = mrc(10, p), il;
		put32(&il, c.illuminant);
		Bytes s = mrc(11, il);
		o.insert(o.end(), s.begin(), s.end());
		return o;
	};
	Bytes o = sop(2, T44_MASK_JBIG, T44_IMAGE_JPEG, 200, w);
	o[10] = 0;
	const Bytes om = oms(base);
	o.insert(o.end(), om.begin(), om.end());
	sost_a(&o, 0x07);
	/* layer 2: T.85, the right half 1 */
	T4Page m;
	m.init((s16)w, 1);
	for (u32 y = 0; y < 16; y++) {
		unsigned char row[4] = {0, 0, 0xff, 0xff};
		m.add_row(row);
	}
	Bytes mb;
	jbig_encode(&m, JbigOptions(), &mb);
	m.release();
	slc(&o, 2, true, false, 3, 200, w, 16, black, 0, 0, mb);
	/* layer 1: a JPEG of teal, in its own gamut and illuminant */
	JpegImage j;
	j.width = w;
	j.height = 16;
	j.comps = 3;
	j.colour = img;
	Bytes rgb;
	for (u32 i = 0; i < w * 16; i++)
		rgb.insert(rgb.end(), teal, teal + 3);
	ASSERT_TRUE(t42_image_from_rgb(&j, rgb.data()));
	Bytes jb;
	ASSERT_TRUE(jpeg_encode(j, JpegOptions(), &jb));
	EXPECT_EQ(g3fax_count(jb, 1), 1u);
	EXPECT_EQ(g3fax_count(jb, 2), 1u);
	slc(&o, 1, true, true, 0, 200, w, 16, white, 0, 0, jb);
	/* layer 3: no coded data, red in the OMSgl's gamut */
	unsigned char b_red[3];
	rgb_in(base, red, b_red);
	slc(&o, 3, false, true, 0, 200, w, 16, b_red, 0, 0, Bytes());
	o.insert(o.end(), {0xff, 0xd9, 0xff, 0xd9});

	T44Image d;
	ASSERT_EQ(t44_decode(o.data(), o.size(), 100, &d), 0);
	ASSERT_EQ(d.comps, 3);
	ASSERT_EQ(d.height, 16u);
	unsigned char want[2][3];
	lab_back(teal, want[0]);
	lab_back(red, want[1]);
	size_t bad = 0;
	for (u32 y = 0; y < 16; y++)
		for (u32 x = 0; x < w; x++)
			for (int k = 0; k < 3; k++)
				bad += abs((int)d.pix[((size_t)y * w + x) * 3 + k] - want[x >= 16][k]) > 4;
	EXPECT_EQ(bad, 0u);

	/* mode 1: the SOSt's background colour in the OMSgl's gamut */
	unsigned char b_green[3];
	rgb_in(base, green, b_green);
	Bytes o1 = sop(1, T44_MASK_MMR, 0, 200, w);
	o1.insert(o1.end(), om.begin(), om.end());
	sost(&o1, 0x00, b_green, black, 0, 0, 0, 0, 8, 0);
	o1.insert(o1.end(), {0xff, 0xd9, 0xff, 0xd9});
	ASSERT_EQ(t44_decode(o1.data(), o1.size(), 100, &d), 0);
	ASSERT_EQ(d.comps, 3);
	lab_back(green, want[0]);
	bad = 0;
	for (size_t i = 0; i < (size_t)w * 8; i++)
		for (int k = 0; k < 3; k++)
			bad += abs((int)d.pix[i * 3 + k] - want[0][k]) > 3;
	EXPECT_EQ(bad, 0u);
	/* ... without the OMS segments: another colour */
	Bytes o0 = sop(1, T44_MASK_MMR, 0, 200, w);
	sost(&o0, 0x00, b_green, black, 0, 0, 0, 0, 8, 0);
	o0.insert(o0.end(), {0xff, 0xd9, 0xff, 0xd9});
	T44Image d0;
	ASSERT_EQ(t44_decode(o0.data(), o0.size(), 100, &d0), 0);
	EXPECT_GT(pels_apart(d, d0, 8), 0u);

	/* an OMSgy: YCC base colours of a smaller range (Y 16 to 235, Cb
	   and Cr 16 to 240: steps a little larger) */
	const s16 yp[3] = {16, 128, 128}, yq[3] = {1164, 1138, 1138};
	Bytes gy;
	for (int i = 0; i < 3; i++) {
		put16(&gy, (u16)yp[i]);
		put16(&gy, (u16)yq[i]);
	}
	unsigned char y_green[3], y_full[3];
	rgb_ycc(green, y_full);
	for (int i = 0; i < 3; i++) {
		const f64 v = (y_full[i] - (i ? 128 : 0)) / 255.0;
		y_green[i] = (unsigned char)lrint(255 / (yq[i] / 1000.0) * v + yp[i]);
	}
	Bytes oy = sop(1, T44_MASK_MMR, T44_IMAGE_JPEG_YCC, 200, w);
	Bytes s = mrc(9, gy);
	oy.insert(oy.end(), s.begin(), s.end());
	sost(&oy, 0x00, y_green, black, 0, 0, 0, 0, 8, 0);
	oy.insert(oy.end(), {0xff, 0xd9, 0xff, 0xd9});
	ASSERT_EQ(t44_decode(oy.data(), oy.size(), 100, &d), 0);
	ycc_back(green, want[0]);
	bad = 0;
	for (size_t i = 0; i < (size_t)w * 8; i++)
		for (int k = 0; k < 3; k++)
			bad += abs((int)d.pix[i * 3 + k] - want[0][k]) > 5;
	EXPECT_EQ(bad, 0u);
	/* an OMSgl with a range of 0, and an OMSi of an unknown
	   illuminant: ignored, the default */
	Bytes bad_gl;
	for (int i = 0; i < 6; i++)
		put16(&bad_gl, 0);
	Bytes ob = sop(1, T44_MASK_MMR, 0, 200, w), il;
	s = mrc(10, bad_gl);
	ob.insert(ob.end(), s.begin(), s.end());
	put32(&il, 0x12345678);
	s = mrc(11, il);
	ob.insert(ob.end(), s.begin(), s.end());
	sost(&ob, 0x00, b_green, black, 0, 0, 0, 0, 8, 0);
	ob.insert(ob.end(), {0xff, 0xd9, 0xff, 0xd9});
	ASSERT_EQ(t44_decode(ob.data(), ob.size(), 100, &d), 0);
	EXPECT_EQ(pels_apart(d, d0, 0), 0u);
}

/* the scope of shared data (B.4, Table B.2): a dictionary of three
   squares in an SDMc of each scope, used by the masks of two stripes.
   Global and page: both stripes decode.  Stripe: only the first, as
   the next SOSt ends it.  Layer, in the first mask's header: only the
   first.  Global data stays in a T44Shared for the next page of the
   document; page data does not */
TEST(T44, SharedDataScope)
{
	const u32 w = 64, sh = 16;
	Jbig2Bitmap bm;
	bm.init((s32)w, (s32)sh, 0);
	for (u32 k = 0; k < 3; k++)
		for (u32 y = 4; y < 12; y++)
			for (u32 x = 4 + 20 * k; x < 12 + 20 * k; x++)
				bm.px[(size_t)y * w + x] = 1;
	Jbig2Dict dict;
	Bytes sd;
	ASSERT_EQ(jbig2_encode_dict({&bm, &bm}, 1, &dict, &sd), 0);
	Jbig2EncOptions jo;
	jo.huffman = 1;
	jo.file = 0;
	jo.stripe = (s32)sh;
	jo.dict = &dict;
	Bytes jm;
	ASSERT_EQ(jbig2_encode(bm, jo, &jm), 0);
	auto sdmc = [&](unsigned char scope) {
		Bytes c = {0, 0, 0, 7, scope};
		c.insert(c.end(), sd.begin(), sd.end());
		return mrc(3, c);
	};
	const Bytes use = mrc(4, {1, 0, 1, 0, 0, 0, 7});
	/* a stripe whose mask uses the data (extra: before the use) */
	auto stripe = [&](Bytes *o, const Bytes &extra) {
		sost_a(o, 0x03);
		Bytes e = extra;
		e.insert(e.end(), use.begin(), use.end());
		slc(o, 2, true, false, 4, 200, w, sh, black, 0, 0, jm, e);
		slc(o, 1, false, true, 0, 200, w, sh, white, 0, 0, Bytes());
	};
	/* a page: before (after the TN), the stripes' extra segments */
	auto page4 = [&](const Bytes &before, int stripes, const Bytes &first) {
		Bytes o = sop(4, T44_MASK_JBIG2, 0, 200, w);
		o.insert(o.end(), before.begin(), before.end());
		for (int k = 0; k < stripes; k++)
			stripe(&o, k ? Bytes() : first);
		o.insert(o.end(), {0xff, 0xd9, 0xff, 0xd9});
		return o;
	};
	/* the stripes that have the squares */
	auto squares = [&](const T44Image &d) {
		int n = 0;
		for (u32 k = 0; k * sh < d.height; k++)
			n += d.pix[((size_t)k * sh + 8) * w + 8] == 0;
		return n;
	};
	T44Image d;
	Bytes o = page4(sdmc(0), 2, Bytes());
	ASSERT_EQ(t44_decode(o.data(), o.size(), 1000, &d), 0);
	EXPECT_EQ(squares(d), 2);
	o = page4(sdmc(1), 2, Bytes());
	ASSERT_EQ(t44_decode(o.data(), o.size(), 1000, &d), 0);
	EXPECT_EQ(squares(d), 2);
	o = page4(sdmc(2), 2, Bytes());
	EXPECT_EQ(t44_decode(o.data(), o.size(), 1000, &d), 1);
	EXPECT_EQ(squares(d), 1);
	o = page4(Bytes(), 2, sdmc(3));
	EXPECT_EQ(t44_decode(o.data(), o.size(), 1000, &d), 1);
	EXPECT_EQ(squares(d), 1);
	/* a scope that Table B.2 does not give: the page's */
	o = page4(sdmc(9), 2, Bytes());
	ASSERT_EQ(t44_decode(o.data(), o.size(), 1000, &d), 0);
	EXPECT_EQ(squares(d), 2);

	/* the document: page 1 creates the data, page 2 only uses it */
	const Bytes p2 = page4(Bytes(), 1, Bytes());
	T44Shared doc;
	o = page4(sdmc(0), 1, Bytes());
	ASSERT_EQ(t44_decode(o.data(), o.size(), 1000, &d, false, &doc), 0);
	EXPECT_EQ(doc.items.size(), 1u);
	ASSERT_EQ(t44_decode(p2.data(), p2.size(), 1000, &d, false, &doc), 0);
	EXPECT_EQ(squares(d), 1);
	/* ... without the document's store, or after its end */
	EXPECT_EQ(t44_decode(p2.data(), p2.size(), 1000, &d), 1);
	doc.clear();
	EXPECT_EQ(t44_decode(p2.data(), p2.size(), 1000, &d, false, &doc), 1);
	/* page data does not stay */
	o = page4(sdmc(1), 1, Bytes());
	ASSERT_EQ(t44_decode(o.data(), o.size(), 1000, &d, false, &doc), 0);
	EXPECT_TRUE(doc.items.empty());
	EXPECT_EQ(t44_decode(p2.data(), p2.size(), 1000, &d, false, &doc), 1);
	/* global data, then forgotten on its page */
	Bytes g = sdmc(0), f = mrc(4, {2, 0, 1, 0, 0, 0, 7});
	g.insert(g.end(), f.begin(), f.end());
	o = page4(g, 0, Bytes());
	ASSERT_EQ(t44_decode(o.data(), o.size(), 1000, &d, false, &doc), 0);
	EXPECT_TRUE(doc.items.empty());
}

/* the lossy and other JBIG2 coding of the mode 4 masks
   (T44Options::jbig2).  Symbol matching: glyphs with noise at their
   edges become fewer symbols, the page is smaller, and nearly all the
   mask pels stay.  Refinement: the page is exact, with colour tags, and
   the JB2e gives profile 2 only.  Halftone: an MRCbw page with a
   dithered picture is smaller, and its black pels in each cell stay */
TEST(T44, Mode4LossyJbig2)
{
	std::vector<unsigned char> text;
	T44Image img = page(3, 1728, 512, false, &text);
	/* noise: one pel of each glyph's edge, at random */
	std::mt19937 rng(5);
	T44Image noisy = img;
	for (size_t i = 0; i + 1 < text.size(); i++)
		if (text[i] && !text[i + 1] && rng() % 3 == 0)
			for (int c = 0; c < 3; c++)
				noisy.pix[(i + 1) * 3 + c] = noisy.pix[i * 3 + c];
	std::vector<unsigned char> ntext(text);
	for (size_t i = 0; i < text.size(); i++)
		ntext[i] = noisy.pix[i * 3 + 1] == 0;
	T44Options ll, lossy, refine;
	ll.mode = lossy.mode = refine.mode = 4;
	lossy.jbig2 = T44_JBIG2_MATCH;
	refine.jbig2 = T44_JBIG2_REFINE;
	Bytes bl, bm, br;
	t44_encode(noisy, ll, &bl);
	t44_encode(noisy, lossy, &bm);
	t44_encode(noisy, refine, &br);
	printf("noisy glyphs: lossless %zu octets, symbol matching %zu, refinement %zu\n", bl.size(),
	       bm.size(), br.size());
	EXPECT_LT(bm.size(), bl.size() * 9 / 10);
	EXPECT_EQ(mrc_param(bm, 12), 0x43);    /* profiles 1, 2; tags */
	EXPECT_EQ(mrc_param(br, 12), 0x42);    /* profile 2; tags */
	EXPECT_EQ(mrc_count(br, 13), 2u);       /* colour tags */
	T44Image dl, dm, dr;
	ASSERT_EQ(t44_decode(bl.data(), bl.size(), 10000, &dl), 0);
	ASSERT_EQ(t44_decode(bm.data(), bm.size(), 10000, &dm), 0);
	ASSERT_EQ(t44_decode(br.data(), br.size(), 10000, &dr), 0);
	size_t letters = 0, wrong = 0;
	for (size_t i = 0; i < ntext.size(); i++) {
		letters += ntext[i];
		wrong += (dm.pix[i * 3 + 1] < 128) != (ntext[i] != 0);
	}
	printf("symbol matching: %zu of %zu text pels changed\n", wrong, letters);
	EXPECT_GT(wrong, 0u);
	EXPECT_LT(wrong * 50, letters);
	EXPECT_EQ(pels_apart(dl, dr, 0), 0u);

	/* halftone: MRCbw, a page of a Bayer dither of a gradient */
	T44Image ht;
	ht.width = 512;
	ht.height = 256;
	ht.comps = 1;
	ht.pix.assign((size_t)ht.width * ht.height, 255);
	static const int bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
	for (u32 y = 32; y < 224; y++)
		for (u32 x = 32; x < 480; x++) {
			const int level = (int)((x - 32) * 16 / 448);
			ht.pix[(size_t)y * ht.width + x] = bayer[y % 4][x % 4] < level ? 0 : 255;
		}
	T44Options hb, hh;
	hb.mode = hh.mode = 4;
	hb.bw = hh.bw = 1;
	hh.jbig2 = T44_JBIG2_HALFTONE;
	Bytes b0, b1;
	t44_encode(ht, hb, &b0);
	t44_encode(ht, hh, &b1);
	printf("dithered picture: %zu octets, halftone regions %zu\n", b0.size(), b1.size());
	EXPECT_LT(b1.size(), b0.size());
	EXPECT_EQ(mrc_param(b1, 12), 0x02);    /* profile 2 */
	T44Image d0, d1;
	ASSERT_EQ(t44_decode(b0.data(), b0.size(), 10000, &d0), 0);
	ASSERT_EQ(t44_decode(b1.data(), b1.size(), 10000, &d1), 0);
	ASSERT_EQ(d1.height, ht.height);
	size_t cells_off = 0;
	for (u32 cy = 0; cy < ht.height / 4; cy++)
		for (u32 cx = 0; cx < ht.width / 4; cx++) {
			int n0 = 0, n1 = 0;
			for (u32 y = cy * 4; y < cy * 4 + 4; y++)
				for (u32 x = cx * 4; x < cx * 4 + 4; x++) {
					n0 += d0.pix[(size_t)y * ht.width + x] == 0;
					n1 += d1.pix[(size_t)y * ht.width + x] == 0;
				}
			cells_off += n0 != n1;
		}
	EXPECT_EQ(cells_off, 0u);
}

/* stripes of a line that each have a background of FAX_MAX_PELS in a few
   octets: the page ends where its work is used up */
TEST(T44, MostWork)
{
	T43Image img;
	img.type = T43_GREY;
	img.bits[0] = 1;
	img.width = 8192;
	img.height = FAX_MAX_PELS / 8192;
	img.pix.assign((size_t)img.width * img.height, 1);
	Bytes layer;
	t43_encode(img, T43Options(), &layer);
	const u32 stripes = 12;
	Bytes o = sop(1, T44_MASK_JBIG, T44_IMAGE_T43, 200, 64);
	for (u32 i = 0; i < stripes; i++) {
		sost(&o, 0x01, white, black, 0, 0, 0, 0, 1, 0);
		o.insert(o.end(), layer.begin(), layer.end());
	}
	o.insert(o.end(), {0xff, 0xd9, 0xff, 0xd9});
	T44Image d;
	EXPECT_EQ(t44_decode(o.data(), o.size(), 4800, &d), 1);
	EXPECT_EQ(d.height, 5u);
}
