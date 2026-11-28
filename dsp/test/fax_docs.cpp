/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    fax_docs.cpp - the fax tests' documents and their comparison
 *    (fax_util.h)
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "fax_util.h"
#include "g711.h"
#include "t4.h"

using namespace dsp;

/* (fax_util.h) fax/<suite>_<test>_<what>, a parameterized test's "/" as
   "_"; fax/ made if need be */
std::string fax_file(const char *what)
{
	const testing::TestInfo *t =
		testing::UnitTest::GetInstance()->current_test_info();
	std::string n = std::string(t->test_suite_name()) + "_" + t->name();
	for (char &c : n)
		if (c == '/')
			c = '_';
	mkdir("fax", 0777);
	return "fax/" + n + "_" + what;
}

/* pel (x, y) of p black; nothing outside the page */
static void set(T4Page *p, int x, int y)
{
	if (x >= 0 && x < p->width && y >= 0 && y < p->rows)
		p->bits[(size_t)y * T4_STRIDE(p->width) + (x >> 3)] |= 0x80 >> (x & 7);
}

/* (fax_util.h) a page with something of everything: text-like
   strokes, boxes, a checkerboard, single pels, runs reaching the edges */
void test_page(T4Page *p, int fine, int seed, int letters)
{
	int y, x, k, rows = fine ? 2200 : 1100;
	srand(seed);
	p->init(T4_WIDTH, fine);
	for (y = 0; y < rows; y++)
		p->add_row(NULL);
	for (k = 0; k < letters; k++) {         /* "letters" */
		int x0 = rand() % T4_WIDTH, y0 = rand() % rows;
		int w = 2 + rand() % 18, h = 2 + rand() % 30;
		for (y = y0; y < y0 + h; y++)
			for (x = x0; x < x0 + w; x++)
				if ((x - x0 < 3) || (y - y0 < 2) || rand() % 7 == 0)
					set(p, x, y);
	}
	for (y = 100; y < 300; y++)             /* a checkerboard */
		for (x = 200; x < 600; x++)
			if (((x / 3) ^ (y / 3)) & 1)
				set(p, x, y);
	for (y = 400; y < 420; y++)             /* edge to edge */
		for (x = 0; x < T4_WIDTH; x++)
			set(p, x, y);
	for (y = 500; y < 700; y++) {           /* edges, single pels */
		set(p, 0, y);
		set(p, T4_WIDTH - 1, y);
		set(p, (y * 37) % T4_WIDTH, y);
	}
}

/* (fax_util.h) a standard page (seed) and a fine one (seed + 1) into a
   TIFF; light: 300 "letters" a page instead of 4000 */
testing::AssertionResult write_test_doc(const std::string &path, bool light,
					bool rtc, int seed)
{
	TiffOut t;
	T4Page p;
	int letters = light ? 300 : 4000;
	if (t.open(path.c_str()))
		return testing::AssertionFailure() << "cannot write " << path;
	t.rtc = rtc;
	test_page(&p, 0, seed, letters);
	t.write_page(&p);
	p.release();
	test_page(&p, 1, seed + 1, letters);
	t.write_page(&p);
	p.release();
	if (t.close())
		return testing::AssertionFailure() << "cannot write " << path;
	return testing::AssertionSuccess();
}

/* (fax_util.h) a test page centred on a page width pels wide, with a
   black line across the whole width and a black pel at each edge of
   every 10th row */
static void wide_page(T4Page *p, int width, int fine, int seed)
{
	T4Page a;
	test_page(&a, fine, seed, 300);
	p->init(static_cast<s16>(width), static_cast<s16>(fine));
	p->fit(&a, 1);
	a.release();
	size_t st = T4_STRIDE(width);
	for (int y = 0; y < p->rows; y++) {
		unsigned char *r = p->bits.data() + static_cast<size_t>(y) * st;
		if (y >= 20 && y < 23)
			memset(r, 0xff, st);
		if (y % 10 == 0) {
			r[0] |= 0x80;
			r[(width - 1) / 8] |= static_cast<unsigned char>(0x80 >> ((width - 1) % 8));
		}
	}
}

/* (fax_util.h) A3 standard, B4 fine, A4 standard */
testing::AssertionResult write_wide_doc(const std::string &path, int seed)
{
	TiffOut t;
	T4Page p;
	if (t.open(path.c_str()))
		return testing::AssertionFailure() << "cannot write " << path;
	wide_page(&p, T4_WIDTH_A3, 0, seed);
	t.write_page(&p);
	p.release();
	wide_page(&p, T4_WIDTH_B4, 1, seed + 1);
	t.write_page(&p);
	p.release();
	wide_page(&p, T4_WIDTH, 0, seed + 2);
	t.write_page(&p);
	p.release();
	if (t.close())
		return testing::AssertionFailure() << "cannot write " << path;
	return testing::AssertionSuccess();
}

/* (fax_util.h) page by page: width, rows, resolution and the bits; what
   differs in the failure's message, and different page counts */
testing::AssertionResult same_pages(const std::string &a,
				    const std::string &b, bool wide)
{
	TiffIn ta, tb;
	T4Page pa, pb;
	int n = 0, ra, rb;
	std::string why;

	if (ta.open(a.c_str()) || tb.open(b.c_str()))
		return testing::AssertionFailure() << "cannot open " << a <<
			" or " << b;
	ta.wide = tb.wide = wide;
	for (;;) {
		ra = ta.read_page(&pa);
		rb = tb.read_page(&pb);
		if (ra != 1 || rb != 1)
			break;
		n++;
		size_t st = T4_STRIDE(pa.width);
		if (pa.width != pb.width) {
			why += "page " + std::to_string(n) + ": width " +
				std::to_string(pa.width) + "/" +
				std::to_string(pb.width) + "; ";
		} else if (pa.rows != pb.rows || pa.fine != pb.fine ||
		    memcmp(pa.bits.data(), pb.bits.data(), (size_t)pa.rows * st)) {
			int y, diff = 0, first = -1;
			for (y = 0; y < pa.rows && y < pb.rows; y++)
				if (memcmp(pa.bits.data() + (size_t)y * st,
					   pb.bits.data() + (size_t)y * st, st)) {
					if (first < 0)
						first = y;
					diff++;
				}
			why += "page " + std::to_string(n) + ": rows " +
				std::to_string(pa.rows) + "/" +
				std::to_string(pb.rows) + ", fine " +
				std::to_string(pa.fine) + "/" +
				std::to_string(pb.fine) + ", " +
				std::to_string(diff) + " rows differ (first " +
				std::to_string(first) + "); ";
		}
		pa.release();
		pb.release();
	}
	if (ra != rb)
		why += "page counts differ (" + std::to_string(ra) + " " +
			std::to_string(rb) + ")";
	/* (two broken or empty files are not the same document) */
	if (ra < 0 || rb < 0)
		why += "read error; ";
	if (!n)
		why += "no pages; ";
	ta.close();
	tb.close();
	if (!why.empty())
		return testing::AssertionFailure() << a << " vs " << b << ": " << why;
	return testing::AssertionSuccess() << n << " pages the same";
}

/* (fax_util.h) x coded to a mu-law octet (G.711's sign and magnitude,
   clipped at 32635) and decoded again to the middle of its interval */
short g711_ulaw(short x)
{
	return (short)dsp::g711::decode(0, dsp::g711::encode_sm(0, x));
}

