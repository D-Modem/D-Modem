/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    t44.cpp - ITU-T T.44 mixed raster content, modes 1 to 4 (T.4
 *              Annex H, T.44 Annexes A and B)
 *
 * A page is ff d8 and the start of page (SOP: ff ed, its length,
 * "MRC" 0, the version, the mode, the mask's and the image layers'
 * coders, the mask's resolution, the width), ff d9, optional segments
 * (ff ed "MRC" n), then its stripes from the top; ff d9 ff d9 ends it.
 *
 * Mode 1: each stripe is a start of stripe (SOSt: ff ed, "MRC" 1, the
 * layers there, the background's and the foreground's colours, their
 * offsets, the height, the mask's length) and its layers: the mask
 * (that many octets), the background, the foreground (each a JPEG or a
 * T.43 BCIE, which ends itself).  Where the mask is 1 the foreground
 * shows, else the background; a layer missing is its colour, a mask
 * missing all 0 (or 1 with only a foreground).
 *
 * Modes 2 and 3 (Annex A): the SOSt has only the layers there.  Each
 * layer is a start of layer (SLC: ff ed, "MRC" 2, the layer number,
 * the coder, the resolution, the width and height, the base colour,
 * the offset), encoder segments, the end of header (EOH: ff ed,
 * "MRC" 255, the length of the coded data) and the coded data.  The
 * first SLC is the main mask's (layer 2, coded or not); its height is
 * the stripe's.  Then come the background (1), the foreground (3) and,
 * in mode 3, more pairs of a mask (4, 6, ...) and an image (5, 7, ...).
 * The image layers are drawn from 1 up: each through the mask below it
 * (where the mask is 1), or over its area when it has no mask.
 *
 * Mode 4 (Annex B) is mode 2 with more segments.  An SDMc (ff ed,
 * "MRC" 3, an ID, the scope, the data) creates shared data, and an
 * SDMd ("MRC" 4: use, forget) tells which a layer uses.  Between a
 * layer's SLC and EOH, a JB2e ("MRC" 12) gives the JBIG2 options and a
 * CLIe ("MRC" 13) the colour interpreter of a T.45 image (with a
 * G3FAX6 palette for interpreters 32 and 33).  A JBIG2 mask is a T.88
 * page (embedded organisation, the shared data first).  A T.45 image
 * over a JBIG2 mask of text only, with as many values as the mask has
 * symbol instances, is colour tags (B.5.2): each symbol in its colour.
 *
 * Colours are T.42's CIELAB octets, or ITU-YCC octets (sYCC: Y 0 to
 * 255, Cb and Cr with 128 as 0) for an image layer whose coder is from
 * Table 2 bits 3 to 5.  Its base colour is in the same space.  In mode
 * 1, the colours of the SOSt are in YCC when the SOP gives YCC image
 * coders only.  A JPEG layer can give its own CIELAB gamut and
 * illuminant (G3FAX1, G3FAX2); the base colours use those of the
 * optional segments after the TN (9.2.2: OMSgl, OMSi; OMSgy for YCC).
 * The decoder takes each to T.42's default CIELAB octets.  Shared data
 * (mode 4) is forgotten at the end of its scope (B.4: the document,
 * the page, the stripe or the layer), or by an SDMd.
 *
 * Our stripes: the mask has the dark pels at an edge (text and lines),
 * the foreground their colour (one colour, or a JPEG at image_dpi),
 * the background the rest (one colour, or a JPEG at image_dpi; a
 * stripe without text has the background alone, at the mask's
 * resolution).  In mode 3, text of a few flat colours has a mask and
 * a colour for each colour, and no foreground JPEG.  In mode 4 the
 * masks are JBIG2 (T.89 profiles 1 and 2), the symbols of two or more
 * stripes in a dictionary that the page shares, and text of flat
 * colours has colour tags (one T.45 CIELAB value for each symbol)
 * and no foreground JPEG; as options, the JBIG2 masks with symbol
 * matching (lossy), refinement or halftone regions.
 *
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <map>

#include "jbig.h"
#include "jbig2.h"
#include "jpeg.h"
#include "t4.h"
#include "t43.h"
#include "t44.h"
#include "t45.h"

namespace dsp {

namespace {

#define APP13           0xed
#define APP3            0xe3    /* T.43's G3FAX3 (a 4-octet length) */
#define M_SOI           0xd8
#define M_EOI           0xd9
#define T43_MAGIC       0xa8
#define MRC_VERSION     2       /* mode 1's (T.44 9.2.1) */
#define MRC_VERSION_A   0       /* modes 2 and 3's (A.9.2.1) */
#define ID_SOP          0
#define ID_SOST         1
#define ID_SLC          2
#define ID_SDMC         3       /* mode 4: create shared data (B.6.4.1) */
#define ID_SDMD         4       /* ... its disposition (B.6.4.2) */
#define ID_JB2E         12      /* ... the JBIG2 options (B.6.3) */
#define ID_CLIE         13      /* ... the colour interpreter (B.6.5.1) */
#define ID_OMSGY        9       /* the YCC gamut of the base colours
				   (9.2.2.3) */
#define ID_OMSGL        10      /* ... the CIELAB gamut (9.2.2.1) */
#define ID_OMSI         11      /* ... the illuminant (9.2.2.2) */
#define ID_EOH          255
#define MAX_WIDTH       4864    /* A3 at 400 pels an inch */
/* the work that the layers of a page can take, in pels of a bi-level
   layer or of a component of an image layer: as 7 image layers of 4864 by
   4800.  Each layer of each stripe can tell of a full page
   in a few octets */
#define PAGE_WORK       ((s64)512 << 20)
#define MAX_LAYER       28      /* the layers a type of stripe of 4
				   octets can tell */
#define SOP_MASK_CODER  12      /* the octet of the SOP's mask coder
				   (after ff d8, APP13, the length, "MRC" 0,
				   the version and the mode); the image
				   layers' coder after it */
#define SCOPE_GLOBAL    0       /* SDMc scopes (Table B.2) */
#define SCOPE_PAGE      1
#define SCOPE_STRIPE    2
#define SCOPE_LAYER     3
#define SLC_LEN         30      /* an SLC's length (with a coder of 2
				   octets) */
#define EOH_LEN         10

/* Table 1's bit numbers (the SLC's coder) */
#define BIT_MH          0
#define BIT_MR          1
#define BIT_MMR         2
#define BIT_JBIG        3
#define BIT_JBIG2       4
#define BIT_JPEG_LAB    0       /* Table 2: T.42 with T.42/LAB */
#define BIT_T43_LAB     1       /* ... T.43 */
#define BIT_T45_LAB     2       /* ... T.45 */
#define BIT_JPEG_YCC    3       /* ... T.42 with T.42/YCC */
#define BIT_T43_YCC     4       /* ... T.43 */
#define BIT_T45_YCC     5       /* ... T.45 */
#define IMAGE_LAB       (T44_IMAGE_JPEG | T44_IMAGE_T43 | T44_IMAGE_T45)
#define IMAGE_YCC       (T44_IMAGE_JPEG_YCC | T44_IMAGE_T43_YCC | T44_IMAGE_T45_YCC)
#define T88_TAGS        0x40    /* JB2e: colour tags follow (Table B.1) */
#define CLI_LAB8        0       /* CLIe interpreters (Table B.4) */
#define CLI_LAB12       1
#define CLI_YCC8        2
#define CLI_YCC12       3
#define CLI_RGB1        16
#define CLI_CMY1        17
#define CLI_CMYK1       18
#define CLI_PAL_LAB     32
#define CLI_PAL_YCC     33

#define MASK_DARK       128     /* a mask pel: its lightness below */
#define MASK_EDGE       80      /* ... and lighter by this near it */
#define MASK_REACH      3       /* ... "near": pels each way */
#define BG_FLAT         12      /* a background in one colour: no
				   sample further from the mean */
#define FG_FLAT         10      /* a foreground: on average, in each
				   component */
#define TEXT_COLOURS    6       /* mode 3: the most text colours in a
				   stripe, a mask each */
#define COLOUR_NEAR     48      /* ... a pel of a colour: its samples
				   this near the colour's (the sum of
				   the differences) */
#define COLOUR_SAME     6       /* mode 4: a tag as the one before it:
				   each sample within this of it */

/* the CIELAB octets of white and black (T.44 9.3) */
const unsigned char lab_white[3] = {0xff, 0x80, 0x60};
const unsigned char lab_black[3] = {0x00, 0x80, 0x60};
/* ... and of YCC */
const unsigned char ycc_white[3] = {0xff, 0x80, 0x80};
const unsigned char ycc_black[3] = {0x00, 0x80, 0x80};

/* the Table 2 coder bit is one in YCC (bits 3 to 5) */
bool bit_ycc(u32 bit)
{
	return bit >= BIT_JPEG_YCC && bit <= BIT_T45_YCC;
}

/* T.42's ITU-YCC in 8 bits (6.2.2) */
T42Colour ycc_colour()
{
	T42Colour c;
	c.space = T42_YCC;
	c.bits = 8;
	c.illuminant = T42_D65;
	return c;
}

/* a big-endian 16 bit number appended */
void put16(std::vector<unsigned char> *out, u32 v)
{
	out->push_back((unsigned char)(v >> 8));
	out->push_back((unsigned char)v);
}

/* ... 32 */
void put32(std::vector<unsigned char> *out, u32 v)
{
	put16(out, v >> 16);
	put16(out, v);
}

/* a big-endian 16 bit number */
u32 get16(const unsigned char *p)
{
	return (u32)p[0] << 8 | p[1];
}

/* ... 32 */
u32 get32(const unsigned char *p)
{
	return get16(p) << 16 | get16(p + 2);
}

/* a segment's start: APP13, its length (with itself) and "MRC" n */
void segment(std::vector<unsigned char> *out, u32 len, unsigned char n)
{
	out->push_back(0xff);
	out->push_back(APP13);
	put16(out, len);
	out->push_back('M');
	out->push_back('R');
	out->push_back('C');
	out->push_back(n);
}

/* the header of the APP13 segment at data[pos] (its ff ed): *seg_len
   its length after the APP13, *params where its parameters start.  A
   length of 0 tells that the 4-octet optional length follows the
   identifier (T.44 9.2); 1 to 5 are reserved.  false when the segment
   is not whole or its length is not valid */
bool seg_head(const unsigned char *data, size_t len, size_t pos, size_t *seg_len, size_t *params)
{
	if (pos + 4 > len || data[pos] != 0xff || data[pos + 1] != APP13)
		return false;
	size_t sl = get16(data + pos + 2), hl = 2 + 4;
	if (sl == 0) {
		if (pos + 12 > len)
			return false;
		sl = get32(data + pos + 8);
		hl = 2 + 4 + 4;
	}
	if (sl < hl || sl > len - pos - 2)
		return false;
	*seg_len = sl;
	*params = pos + 2 + hl;
	return true;
}

/* each pel's lightness */
void lightness(const T44Image &img, std::vector<unsigned char> *y)
{
	size_t n = (size_t)img.width * img.height;
	y->resize(n);
	for (size_t i = 0; i < n; i++) {
		const unsigned char *s = img.pix.data() + i * img.comps;
		(*y)[i] = img.comps == 3 ?
			(unsigned char)((299 * s[0] + 587 * s[1] + 114 * s[2]) / 1000) : s[0];
	}
}

/* the mask: dark pels with a light one within MASK_REACH (the lightest
   around by a max filter, a row's then a column's) */
void find_mask(const T44Image &img, std::vector<unsigned char> *mask)
{
	const u32 w = img.width, h = img.height;
	std::vector<unsigned char> y, hm;
	lightness(img, &y);
	hm.resize(y.size());
	for (u32 r = 0; r < h; r++) {
		const unsigned char *s = y.data() + (size_t)r * w;
		unsigned char *o = hm.data() + (size_t)r * w;
		for (u32 x = 0; x < w; x++) {
			u32 a = x >= MASK_REACH ? x - MASK_REACH : 0, b = std::min(w - 1, x + MASK_REACH);
			o[x] = *std::max_element(s + a, s + b + 1);
		}
	}
	mask->assign(y.size(), 0);
	for (u32 r = 0; r < h; r++) {
		u32 a = r >= MASK_REACH ? r - MASK_REACH : 0, b = std::min(h - 1, r + MASK_REACH);
		for (u32 x = 0; x < w; x++) {
			size_t i = (size_t)r * w + x;
			if (y[i] >= MASK_DARK)
				continue;
			unsigned char mx = 0;
			for (u32 k = a; k <= b; k++)
				mx = std::max(mx, hm[(size_t)k * w + x]);
			if (mx - y[i] >= MASK_EDGE)
				(*mask)[i] = 1;
		}
	}
}

/* the MRCbw mask: each pel darker than the middle grey */
void bw_mask(const T44Image &img, std::vector<unsigned char> *mask)
{
	std::vector<unsigned char> y;
	lightness(img, &y);
	mask->resize(y.size());
	for (size_t i = 0; i < y.size(); i++)
		(*mask)[i] = y[i] < 128;
}

/* sRGB or grey samples to CIELAB octets (grey: L*, a* b* 0) */
void to_lab(const unsigned char *s, s16 comps, unsigned char *lab, size_t n)
{
	if (comps == 3) {
		t42_rgb_to_lab(s, lab, n);
		return;
	}
	std::vector<unsigned char> l(n);
	t42_grey_to_l(s, l.data(), n);
	for (size_t i = 0; i < n; i++) {
		lab[i * 3] = l[i];
		lab[i * 3 + 1] = 0x80;
		lab[i * 3 + 2] = 0x60;
	}
}

/* n pels of T.42/YCC octets to CIELAB octets: through sRGB with
   T.42's matrix (jpeg.cpp) */
void ycc_to_lab(const unsigned char *ycc, unsigned char *lab, size_t n)
{
	std::vector<u16> s(ycc, ycc + n * 3);
	std::vector<unsigned char> rgb(n * 3);
	t42_to_rgb(ycc_colour(), s.data(), rgb.data(), n);
	t42_rgb_to_lab(rgb.data(), lab, n);
}

/* sRGB or grey samples to YCC octets (grey: Y, Cb and Cr 128) */
void to_ycc(const unsigned char *s, s16 comps, unsigned char *ycc, size_t n)
{
	if (comps == 3) {
		std::vector<u16> v(n * 3);
		t42_from_rgb(ycc_colour(), s, v.data(), n);
		for (size_t i = 0; i < n * 3; i++)
			ycc[i] = (unsigned char)v[i];
		return;
	}
	for (size_t i = 0; i < n; i++) {
		ycc[i * 3] = s[i];
		ycc[i * 3 + 1] = 0x80;
		ycc[i * 3 + 2] = 0x80;
	}
}

/* the pels of a stripe (rows y0 to y0 + h) where the mask is sel: their
   mean, and whether all are within flat of it (max: the furthest, else
   on average).  false when there are none */
bool layer_colour(const T44Image &img, const std::vector<unsigned char> &mask, u32 y0, u32 h,
		  unsigned char sel, s16 flat, bool max, unsigned char *mean, bool *is_flat)
{
	const s16 nc = img.comps;
	u64 sum[3] = {0, 0, 0}, n = 0;
	size_t a = (size_t)y0 * img.width, b = a + (size_t)h * img.width;
	for (size_t i = a; i < b; i++)
		if (mask[i] == sel) {
			for (s16 c = 0; c < nc; c++)
				sum[c] += img.pix[i * nc + c];
			n++;
		}
	if (!n)
		return false;
	for (s16 c = 0; c < nc; c++)
		mean[c] = (unsigned char)((sum[c] + n / 2) / n);
	u64 dev[3] = {0, 0, 0};
	s16 worst = 0;
	for (size_t i = a; i < b; i++)
		if (mask[i] == sel)
			for (s16 c = 0; c < nc; c++) {
				s16 d = (s16)abs((int)img.pix[i * nc + c] - mean[c]);
				dev[c] += d;
				worst = std::max(worst, d);
			}
	*is_flat = max ? worst <= flat :
		dev[0] <= (u64)flat * n && dev[1] <= (u64)flat * n && dev[2] <= (u64)flat * n;
	return true;
}

/* the CIELAB colour of opt's image layers and base colours: its gamut
   and illuminant, 8 bits a sample */
T42Colour lab_colour(const T44Options &opt)
{
	T42Colour c;
	c.gamut = opt.gamut;
	c.illuminant = opt.illuminant;
	return c;
}

/* true when opt's CIELAB is not T.42's default (D50, the default gamut)
   and is one that we convert */
bool custom_lab(const T44Options &opt)
{
	if (opt.ycc || (opt.gamut == T42Gamut() && opt.illuminant == T42_D50))
		return false;
	unsigned char lab[3] = {0xff, 0x80, 0x60};
	u16 v[3];
	return t42_from_default_lab(lab_colour(opt), lab, 3, v, 1);
}

/* n pels of T.42's default CIELAB octets (3 a pel) to octets of opt's
   gamut and illuminant (comps a pel) */
void lab_to_custom(const T44Options &opt, const unsigned char *lab, s16 comps, unsigned char *out,
		   size_t n)
{
	std::vector<u16> v(n * (comps == 3 ? 3 : 1));
	t42_from_default_lab(lab_colour(opt), lab, comps, v.data(), n);
	for (size_t i = 0; i < v.size(); i++)
		out[i] = (unsigned char)v[i];
}

/* an image layer of the stripe: its pels where the mask is sel (all,
   sel 2), f by f of them averaged, the others filled from the left
   (or above, or the mean); in JPEG at dpi */
void image_layer(const T44Image &img, const std::vector<unsigned char> &mask, u32 y0, u32 h,
		 unsigned char sel, u32 f, const unsigned char *mean, const T44Options &opt,
		 s16 dpi, std::vector<unsigned char> *out)
{
	const s16 nc = img.comps;
	const u32 lw = (img.width + f - 1) / f, lh = (h + f - 1) / f;
	std::vector<unsigned char> s((size_t)lw * lh * nc);
	std::vector<unsigned char> have((size_t)lw * lh, 0);
	for (u32 ly = 0; ly < lh; ly++)
		for (u32 lx = 0; lx < lw; lx++) {
			u32 sum[3] = {0, 0, 0}, n = 0;
			for (u32 y = ly * f; y < std::min(h, ly * f + f); y++)
				for (u32 x = lx * f; x < std::min(img.width, lx * f + f); x++) {
					size_t i = (size_t)(y0 + y) * img.width + x;
					if (sel != 2 && mask[i] != sel)
						continue;
					for (s16 c = 0; c < nc; c++)
						sum[c] += img.pix[i * nc + c];
					n++;
				}
			size_t o = (size_t)ly * lw + lx;
			if (n) {
				have[o] = 1;
				for (s16 c = 0; c < nc; c++)
					s[o * nc + c] = (unsigned char)((sum[c] + n / 2) / n);
			}
		}
	for (u32 ly = 0; ly < lh; ly++)
		for (u32 lx = 0; lx < lw; lx++) {
			size_t o = (size_t)ly * lw + lx;
			if (have[o])
				continue;
			const unsigned char *from = mean;
			if (lx && have[o - 1])
				from = &s[(o - 1) * nc];
			else if (ly && have[o - lw])
				from = &s[(o - lw) * nc];
			memcpy(&s[o * nc], from, nc);
			have[o] = 1;
		}
	JpegImage j;
	j.width = lw;
	j.height = lh;
	j.comps = nc;
	if (opt.ycc) {
		/* Table 2 bit 3: the samples in ITU-YCC */
		j.colour = ycc_colour();
		t42_image_from_rgb(&j, s.data());
	} else if (custom_lab(opt)) {
		/* G3FAX1 and G3FAX2: the samples in the gamut and the
		   illuminant of opt */
		const size_t n = (size_t)lw * lh;
		std::vector<unsigned char> lab(n * 3);
		to_lab(s.data(), nc, lab.data(), n);
		j.colour = lab_colour(opt);
		j.pix.resize(s.size());
		lab_to_custom(opt, lab.data(), nc, j.pix.data(), n);
	} else {
		j.pix.resize(s.size());
		if (nc == 3)
			t42_rgb_to_lab(s.data(), j.pix.data(), (size_t)lw * lh);
		else
			t42_grey_to_l(s.data(), j.pix.data(), (size_t)lw * lh);
	}
	JpegOptions jo;
	jo.quality = opt.quality;
	jo.dpi = dpi;
	std::vector<unsigned char> d;
	jpeg_encode(j, jo, &d);
	out->insert(out->end(), d.begin(), d.end());
}

/* coder (or layer) bits as T.44's octets: 7 bits in each, the lowest
   first, bit 7 set where another octet follows */
void put_coders(std::vector<unsigned char> *out, u32 bits)
{
	do {
		unsigned char c = (unsigned char)(bits & 0x7f);
		bits >>= 7;
		if (bits)
			c |= 0x80;
		out->push_back(c);
	} while (bits);
}

/* a bitmap (a pel an octet, 0 or 1; stride octets a row) of w by h
   pels from (x0, y0), coded as Table 1 bit coder (BIT_MH, else
   BIT_JBIG) */
void code_bitmap(const unsigned char *m, u32 stride, u32 x0, u32 y0, u32 w, u32 h, s16 coder,
		 std::vector<unsigned char> *out)
{
	T4Page p;
	p.init((s16)w, 1);
	s16 rs = T4_STRIDE(p.width);
	std::vector<unsigned char> row(rs);
	for (u32 y = 0; y < h; y++) {
		std::fill(row.begin(), row.end(), 0);
		const unsigned char *r = m + (size_t)(y0 + y) * stride + x0;
		for (u32 x = 0; x < w; x++)
			if (r[x])
				row[x / 8] |= (unsigned char)(0x80 >> (x % 8));
		p.add_row(row.data());
	}
	if (coder == BIT_MH) {
		/* EOLs, RTC; its bits from the top of the first octet */
		T4Bits b;
		p.encode_mh(&b, 0, 0, 1);
		out->insert(out->end(), b.buf.begin(), b.buf.begin() + (long)((b.n + 7) / 8));
		b.release();
	} else {
		std::vector<unsigned char> bie;
		jbig_encode(&p, JbigOptions(), &bie);
		out->insert(out->end(), bie.begin(), bie.end());
	}
	p.release();
}

/* a layer of a stripe as the encoder makes it */
struct EncLayer {
	u32 number = 0;
	bool coded = false;
	bool image = false;             /* Table 2's coder (else Table 1's) */
	s16 bit = 0;                    /* the coder's bit number */
	s16 res = 0;
	u32 off[2] = {0, 0};
	u32 w = 0, h = 0;               /* in mask pels */
	unsigned char base[3] = {0, 0, 0};
	std::vector<unsigned char> extra; /* mode 4: segments after the SLC */
	std::vector<unsigned char> data;
};

/* mode 3: the colours of the stripe's mask pels (rows y0 to y0 + h), a
   pel near a colour's mean (COLOUR_NEAR) in it, else a new colour.  The
   number of colours (the most pels first), *id each mask pel's colour
   (in the stripe), means[] their sRGB or grey means; 0 when there are
   more than TEXT_COLOURS, or a colour is not flat (FG_FLAT) */
s16 text_colours(const T44Image &img, const std::vector<unsigned char> &mask, u32 y0, u32 h,
		 std::vector<unsigned char> *id, unsigned char means[][3])
{
	const s16 nc = img.comps;
	const size_t a = (size_t)y0 * img.width, n = (size_t)h * img.width;
	u64 sum[TEXT_COLOURS][3] = {}, cnt[TEXT_COLOURS] = {};
	s16 k = 0;
	id->assign(n, 0xff);
	for (size_t i = 0; i < n; i++) {
		if (!mask[a + i])
			continue;
		const unsigned char *s = &img.pix[(a + i) * nc];
		s16 best = -1;
		s32 bd = 0;
		for (s16 c = 0; c < k; c++) {
			s32 d = 0;
			for (s16 j = 0; j < nc; j++)
				d += abs((s32)s[j] - (s32)((sum[c][j] + cnt[c] / 2) / cnt[c]));
			if (best < 0 || d < bd)
				best = c, bd = d;
		}
		if (best < 0 || bd > COLOUR_NEAR) {
			if (k == TEXT_COLOURS)
				return 0;
			best = k++;
		}
		for (s16 j = 0; j < nc; j++)
			sum[best][j] += s[j];
		cnt[best]++;
		(*id)[i] = (unsigned char)best;
	}
	/* the most pels first */
	s16 order[TEXT_COLOURS], rank[TEXT_COLOURS];
	for (s16 c = 0; c < k; c++)
		order[c] = c;
	std::stable_sort(order, order + k, [&](s16 x, s16 y) { return cnt[x] > cnt[y]; });
	for (s16 c = 0; c < k; c++) {
		rank[order[c]] = c;
		for (s16 j = 0; j < 3; j++)
			means[c][j] = j < nc ? (unsigned char)((sum[order[c]][j] + cnt[order[c]] / 2) /
							      cnt[order[c]]) : 0;
	}
	u64 dev[TEXT_COLOURS][3] = {};
	for (size_t i = 0; i < n; i++) {
		if ((*id)[i] == 0xff)
			continue;
		s16 c = rank[(*id)[i]];
		(*id)[i] = (unsigned char)c;
		for (s16 j = 0; j < nc; j++)
			dev[c][j] += (u64)abs((s32)img.pix[(a + i) * nc + j] - means[c][j]);
	}
	for (s16 c = 0; c < k; c++)
		for (s16 j = 0; j < nc; j++)
			if (dev[c][j] > (u64)FG_FLAT * cnt[order[c]])
				return 0;
	return k;
}

/* the SOP, mode 1's or modes 2 and up's */
void put_sop(std::vector<unsigned char> *out, s16 mode, s16 coder, s16 res, u32 w)
{
	out->push_back(0xff);
	out->push_back(M_SOI);
	segment(out, 2 + 4 + 6 + 4, ID_SOP);
	out->push_back(mode == 1 ? MRC_VERSION : MRC_VERSION_A);
	out->push_back((unsigned char)mode);
	out->push_back((unsigned char)coder);
	out->push_back(T44_IMAGE_JPEG);
	put16(out, (u32)res);
	put32(out, w);
	out->push_back(0xff);
	out->push_back(M_EOI);              /* the termination number */
}

/* a stripe in mode 1: the SOSt (the layers with coded data, the
   background's and the foreground's colours, no offsets), the mask,
   the background, the foreground; the colours in YCC (ycc) or CIELAB */
void put_stripe_mode1(std::vector<unsigned char> *out, const std::vector<EncLayer> &ls, u32 rows,
		      bool ycc)
{
	const unsigned char *white = ycc ? ycc_white : lab_white;
	const unsigned char *black = ycc ? ycc_black : lab_black;
	const EncLayer *l1 = nullptr, *l2 = nullptr, *l3 = nullptr;
	for (const EncLayer &l : ls)
		(l.number == 1 ? l1 : l.number == 2 ? l2 : l3) = &l;
	unsigned char type = 0;
	if (l1 && l1->coded)
		type |= 0x01;
	if (l2 && l2->coded)
		type |= 0x02;
	if (l3 && l3->coded)
		type |= 0x04;
	segment(out, 2 + 4 + 1 + 3 + 3 + 8 + 8 + 4 + 4, ID_SOST);
	out->push_back(type);
	out->insert(out->end(), l1 ? l1->base : white, (l1 ? l1->base : white) + 3);
	out->insert(out->end(), l3 ? l3->base : black, (l3 ? l3->base : black) + 3);
	for (s16 k = 0; k < 4; k++)
		put32(out, 0);                  /* the offsets */
	put32(out, rows);
	put32(out, l2 && l2->coded ? (u32)l2->data.size() : 0);
	for (const EncLayer *l : {l2, l1, l3})
		if (l && l->coded)
			out->insert(out->end(), l->data.begin(), l->data.end());
}

/* a stripe in modes 2 and 3: the SOSt (the layers there), then each
   layer's SLC, EOH and coded data: the main mask, the background, the
   foreground, the others in their order */
void put_stripe_slc(std::vector<unsigned char> *out, std::vector<EncLayer> ls)
{
	std::stable_sort(ls.begin(), ls.end(), [](const EncLayer &a, const EncLayer &b) {
		auto key = [](u32 n) { return n == 2 ? 0u : n == 1 ? 1u : n; };
		return key(a.number) < key(b.number);
	});
	u32 type = 0;
	for (const EncLayer &l : ls)
		type |= 1u << (l.number - 1);
	std::vector<unsigned char> t;
	put_coders(&t, type);
	segment(out, (u32)(2 + 4 + t.size()), ID_SOST);
	out->insert(out->end(), t.begin(), t.end());
	for (const EncLayer &l : ls) {
		segment(out, SLC_LEN, ID_SLC);
		out->push_back((unsigned char)l.number);
		out->push_back((unsigned char)((l.coded ? 0x01 : 0) | (l.image ? 0x02 : 0)));
		out->push_back((unsigned char)l.bit);
		put16(out, (u32)l.res);
		put32(out, l.w);
		put32(out, l.h);
		out->insert(out->end(), l.base, l.base + 3);
		put32(out, l.off[0]);
		put32(out, l.off[1]);
		out->insert(out->end(), l.extra.begin(), l.extra.end());
		segment(out, EOH_LEN, ID_EOH);
		put32(out, (u32)l.data.size());
		out->insert(out->end(), l.data.begin(), l.data.end());
	}
}

/* the CIELAB (or, ycc, YCC) octets of an sRGB or grey mean; with opt (a
   CIELAB that is not the default), in its gamut and illuminant */
void lab_of(const unsigned char *mean, s16 nc, unsigned char *lab, bool ycc = false,
	    const T44Options *opt = nullptr)
{
	if (ycc) {
		to_ycc(mean, nc, lab, 1);
		return;
	}
	to_lab(mean, nc, lab, 1);
	if (opt && custom_lab(*opt)) {
		unsigned char d[3];
		memcpy(d, lab, 3);
		lab_to_custom(*opt, d, 3, lab, 1);
	}
}

/* the OMSgl (9.2.2.1) and OMSi (9.2.2.2) segments of a CIELAB that is
   not the default: each one only when it is not the default */
void put_oms(std::vector<unsigned char> *out, const T44Options &opt)
{
	if (opt.gamut != T42Gamut()) {
		segment(out, 2 + 4 + 12, ID_OMSGL);
		for (int i = 0; i < 3; i++) {
			put16(out, (u16)opt.gamut.offset[i]);
			put16(out, (u16)opt.gamut.range[i]);
		}
	}
	if (opt.illuminant != T42_D50) {
		segment(out, 2 + 4 + 4, ID_OMSI);
		put32(out, opt.illuminant);
	}
}

/* mode 4: an SDMc segment (B.6.4.1) that creates the shared data d
   with the identifier sid, for the page (scope 1).  The optional
   4-octet length is used when 2 octets are not sufficient */
void put_sdmc(std::vector<unsigned char> *out, u32 sid, const std::vector<unsigned char> &d)
{
	const u64 len = 2 + 4 + 4 + 1 + (u64)d.size();
	if (len <= 0xffff) {
		segment(out, (u32)len, ID_SDMC);
	} else {
		segment(out, 0, ID_SDMC);
		put32(out, (u32)(len + 4));
	}
	put32(out, sid);
	out->push_back(1);                  /* the scope: the page */
	out->insert(out->end(), d.begin(), d.end());
}

/* mode 4: an SDMd segment (B.6.4.2) with the disposition disp (bit 0
   use, bit 1 forget) of the shared data sid */
void put_sdmd(std::vector<unsigned char> *out, unsigned char disp, u32 sid)
{
	segment(out, 2 + 4 + 1 + 2 + 4, ID_SDMD);
	out->push_back(disp);
	put16(out, 1);
	put32(out, sid);
}

/* mode 4: a JB2e segment (B.6.3) with the T88Options bits opts */
void put_jb2e(std::vector<unsigned char> *out, u32 opts)
{
	std::vector<unsigned char> t;
	put_coders(&t, opts);
	segment(out, (u32)(2 + 4 + t.size()), ID_JB2E);
	out->insert(out->end(), t.begin(), t.end());
}

/* mode 4: a CLIe segment (B.6.5.1) with the colour interpreter cli */
void put_clie(std::vector<unsigned char> *out, unsigned char cli)
{
	segment(out, 2 + 4 + 1, ID_CLIE);
	out->push_back(cli);
}

/* mode 4: the rows y0 to y0 + rows of the mask as a JBIG2 bitmap */
void mask_bitmap(const std::vector<unsigned char> &mask, u32 w, u32 y0, u32 rows, Jbig2Bitmap *bm)
{
	bm->init((s32)w, (s32)rows, 0);
	memcpy(bm->px.data(), &mask[(size_t)y0 * w], (size_t)w * rows);
}

/* mode 4: the colour tags (B.5.2) of the symbol instances ins of the
   stripe from row y0 (rows lines): for each one the mean colour of the
   image under its black pels that are also in the page's mask (with
   lossy symbol matching, a symbol can have pels outside the text), as
   T.45 CIELAB values (one component, L, for grey), or with ycc as YCC
   values (grey: Y).  A value is the one before it when its mean is within
   COLOUR_SAME of that one's, which makes the runs longer.  false when
   an instance is not of one colour (FG_FLAT) */
bool tag_colours(const T44Image &img, const std::vector<unsigned char> &mask, u32 y0, u32 rows,
		 const std::vector<Jbig2Instance> &ins, bool ycc, T45Values *v)
{
	const s16 nc = img.comps == 3 ? 3 : 1;
	unsigned char last[3] = {0, 0, 0}, lab[3];
	bool have = false;
	v->ncomp = nc;
	v->complen = 1;
	v->vals.clear();
	for (const Jbig2Instance &s : ins) {
		u64 sum[3] = {0, 0, 0}, cnt = 0;
		auto each = [&](auto f) {
			for (s32 y = 0; y < s.bm->h; y++)
				for (s32 x = 0; x < s.bm->w; x++) {
					const s64 px = (s64)s.x + x, py = (s64)s.y + y;
					if (!s.bm->at(x, y) || px < 0 || py < 0 || px >= img.width ||
					    py >= rows)
						continue;
					const size_t i = ((size_t)y0 + py) * img.width + px;
					if (mask[i])
						f(&img.pix[i * nc]);
				}
		};
		each([&](const unsigned char *p) {
			for (s16 k = 0; k < nc; k++)
				sum[k] += p[k];
			cnt++;
		});
		unsigned char mean[3] = {0, 0, 0};
		if (cnt) {
			for (s16 k = 0; k < nc; k++)
				mean[k] = (unsigned char)((sum[k] + cnt / 2) / cnt);
			u64 dev[3] = {0, 0, 0};
			each([&](const unsigned char *p) {
				for (s16 k = 0; k < nc; k++)
					dev[k] += (u64)abs((s32)p[k] - (s32)mean[k]);
			});
			for (s16 k = 0; k < nc; k++)
				if (dev[k] > (u64)FG_FLAT * cnt)
					return false;
		} else if (have) {
			memcpy(mean, last, 3);
		}
		bool same = have;
		for (s16 k = 0; k < nc && same; k++)
			same = abs((s32)mean[k] - (s32)last[k]) <= COLOUR_SAME;
		if (!same) {
			memcpy(last, mean, 3);
			have = true;
		}
		lab_of(last, nc, lab, ycc);
		for (s16 k = 0; k < nc; k++)
			v->vals.push_back(lab[k]);
	}
	return true;
}

/* an image layer decoded into CIELAB octets: its size, resolution;
   *used its octets.  false when it is none */
struct Layer {
	u32 w = 0, h = 0;
	s16 dpi = 0;
	std::vector<unsigned char> lab;
	bool ok = false;
	bool early = false;
};

/* a T.43 image whose components are YCC (Table 2 bit 4: the colour
   type's L*, a*, b* are Y, Cb, Cr; a palette's entries too) to CIELAB
   octets */
void t43_ycc_to_lab(const T43Image &t, unsigned char *lab)
{
	const size_t n = (size_t)t.width * t.height;
	auto to8 = [](u32 v, s16 bits) {
		return (unsigned char)(bits >= 8 ? std::min<u32>(255, v >> (bits - 8)) :
				       bits > 0 ? v * 255 / ((1u << bits) - 1) : 0);
	};
	std::vector<unsigned char> ycc(n * 3);
	if (t.type == T43_GREY) {
		for (size_t i = 0; i < n; i++) {
			ycc[i * 3] = to8(t.pix[i], t.bits[0]);
			ycc[i * 3 + 1] = ycc[i * 3 + 2] = 0x80;
		}
	} else if (t.type == T43_PALETTE || t.type == T43_PALETTE12) {
		const size_t entries = t.palette.size() / 3;
		for (size_t i = 0; i < n; i++) {
			const size_t e = t.pix[i] < entries ? t.pix[i] : 0;
			for (s16 c = 0; c < 3; c++)
				ycc[i * 3 + c] = entries ? to8(t.palette[e * 3 + c],
							       t.type == T43_PALETTE12 ? 12 : 8) : 0;
		}
	} else {
		for (size_t i = 0; i < n * 3; i++)
			ycc[i] = to8(t.pix[i], t.bits[i % 3]);
	}
	ycc_to_lab(ycc.data(), lab, n);
}

/* the work of an image of w by h pels taken from *work; false when that
   is used up */
bool work_take(s64 *work, u32 w, u32 h, s16 planes)
{
	*work -= (s64)w * h * planes;
	return *work >= 0;
}

/* a JPEG (ff d8) or T.43 BCIE (ff a8) layer at d into l, its samples
   in YCC (ycc) or CIELAB; only its first show rows (the stripe's) go to
   l; *used its octets, *work the page's work left.  false when it is
   neither, or is too much work */
bool image_in(const unsigned char *d, size_t len, u32 max_rows, u32 show, bool ycc, Layer *l,
	      size_t *used, s64 *work)
{
	if (len >= 2 && d[0] == 0xff && d[1] == M_SOI) {
		JpegImage j;
		s16 r = jpeg_decode(d, len, max_rows, &j, used);
		if (r < 0 || !j.width || !work_take(work, j.width, j.height, 3))
			return false;
		j.height = std::min(j.height, show);
		l->w = j.width;
		l->h = j.height;
		l->dpi = j.dpi;
		l->early = r > 0;
		size_t n = (size_t)j.width * j.height;
		l->lab.resize(n * 3);
		if (ycc) {
			/* YCC (the T.42 conversions; grey: Y) */
			std::vector<unsigned char> s;
			const s16 bits = j.colour.bits;
			j.colour = ycc_colour();
			j.colour.bits = bits;
			if (!t42_image_to_rgb(j, &s))
				return false;
			to_lab(s.data(), j.comps == 3 ? 3 : 1, l->lab.data(), n);
		} else if (j.colour.bits != 8 || j.colour.gamut != T42Gamut() ||
			   j.colour.illuminant != T42_D50) {
			/* CIELAB of 12 bits, or of a gamut (G3FAX1) or an
			   illuminant (G3FAX2) that is not the default: to
			   the default CIELAB, not through sRGB */
			const s16 nc = j.comps == 3 ? 3 : 1;
			std::vector<u16> v;
			if (j.colour.bits == 8)
				v.assign(j.pix.begin(), j.pix.begin() + (long)(n * nc));
			else
				v.assign(j.pix16.begin(), j.pix16.begin() + (long)(n * nc));
			if (!t42_to_default_lab(j.colour, v.data(), nc, l->lab.data(), n))
				return false;
		} else if (j.comps == 3) {
			l->lab = std::move(j.pix);
		} else {
			for (size_t i = 0; i < n; i++) {
				l->lab[i * 3] = j.pix[i];
				l->lab[i * 3 + 1] = 0x80;
				l->lab[i * 3 + 2] = 0x60;
			}
		}
		l->ok = true;
		return true;
	}
	if (len >= 2 && d[0] == 0xff && d[1] == T43_MAGIC) {
		T43Image t;
		s16 r = t43_decode(d, len, max_rows, &t, used);
		if (r < 0 || !t.width ||
		    !work_take(work, t.width, t.height, std::max<s16>(3, t.planes())))
			return false;
		t.height = std::min(t.height, show);
		l->w = t.width;
		l->h = t.height;
		l->dpi = t.dpi;
		l->early = r > 0;
		l->lab.resize((size_t)t.width * t.height * 3);
		if (ycc && (t.type == T43_GREY || t.type == T43_COLOUR || t.type == T43_PALETTE ||
			    t.type == T43_PALETTE12)) {
			t43_ycc_to_lab(t, l->lab.data());
		} else {
			std::vector<unsigned char> s;
			s16 comps;
			t43_to_srgb(t, &s, &comps);
			to_lab(s.data(), comps, l->lab.data(), (size_t)t.width * t.height);
		}
		l->ok = true;
		return true;
	}
	return false;
}

/* a layer's pel at the stripe's (x, y) (mask pels), its offset off and
   resolution against the mask's; NULL outside it */
const unsigned char *layer_at(const Layer &l, u32 x, u32 y, const u32 *off, s16 res)
{
	if (!l.ok || x < off[0] || y < off[1])
		return nullptr;
	s16 dpi = l.dpi > 0 && l.dpi <= res ? l.dpi : res;
	u32 lx = (u32)((u64)(x - off[0]) * dpi / res), ly = (u32)((u64)(y - off[1]) * dpi / res);
	if (lx >= l.w || ly >= l.h)
		return nullptr;
	return &l.lab[((size_t)ly * l.w + lx) * 3];
}

/* a bi-level layer coded with the coder of Table 1 bit `bit` (MH, MR,
   MMR or JBIG), w by at most h pels (JBIG: the BIE's own width), to
   bits (a pel an octet, 0 or 1); *bw its width, *bh the rows decoded.
   *work the page's work left.  -1 when the coder is not known or the
   data is none (or too much work), 1 when it ended early, else 0 */
s16 mask_in(const unsigned char *d, size_t len, s16 bit, u32 w, u32 h, std::vector<unsigned char> *bits,
	    u32 *bw, u32 *bh, s64 *work)
{
	if (bit != BIT_JBIG && (w == 0 || w > MAX_WIDTH))
		return -1;
	if (h == 0) {
		/* (T4Page::decode() takes 0 as no limit) */
		*bw = w;
		*bh = 0;
		bits->clear();
		return 0;
	}
	T4Page mp;
	mp.init((s16)(w ? w : 1), 1);
	s16 r = 0;
	if (bit == BIT_JBIG) {
		r = jbig_decode(d, len, (s32)h, &mp);
		if (r < 0) {
			mp.release();
			return -1;
		}
	} else if (bit == BIT_MMR) {
		mp.decode(d, len, 4, 0, 1, (s32)h);
	} else if (bit == BIT_MH || bit == BIT_MR) {
		mp.decode(d, len, 3, bit == BIT_MR ? 1 : 0, 1, (s32)h);
	} else {
		mp.release();
		return -1;              /* (JBIG2, or a coder not defined) */
	}
	*bw = (u32)mp.width;
	*bh = std::min((u32)mp.rows, h);
	if (!work_take(work, *bw, *bh, 1)) {
		mp.release();
		return -1;
	}
	bits->assign((size_t)*bw * *bh, 0);
	s16 stride = T4_STRIDE(mp.width);
	for (u32 y = 0; y < *bh; y++)
		for (u32 x = 0; x < *bw; x++)
			(*bits)[(size_t)y * *bw + x] = (mp.bits[(size_t)y * stride + x / 8] >> (7 - x % 8)) & 1;
	mp.release();
	return r > 0 || *bh < h ? 1 : 0;
}

/* coder octets (bit 7: another follows): their bits */
bool coders(const unsigned char *d, size_t len, size_t *pos, u32 *bits)
{
	*bits = 0;
	for (s16 k = 0;; k++) {
		if (*pos >= len)
			return false;
		unsigned char c = d[(*pos)++];
		if (k < 4)
			*bits |= (u32)(c & 0x7f) << (7 * k);
		if (!(c & 0x80))
			return true;
	}
}

/* the marker segment at data[pos] (an ff and a marker) skipped: an
   APP13 segment by its length (and optional length), T.43's G3FAX3
   (APP3) by its 4-octet length, another by its 2-octet length.  *next
   the octet after it; false when it is not whole */
bool skip_segment(const unsigned char *data, size_t len, size_t pos, size_t *next)
{
	if (pos + 4 > len || data[pos] != 0xff)
		return false;
	size_t sl, p;
	if (data[pos + 1] == APP13) {
		if (!seg_head(data, len, pos, &sl, &p))
			return false;
	} else if (data[pos + 1] == APP3 && pos + 11 <= len && !memcmp(data + pos + 6, "G3FAX", 5)) {
		sl = get32(data + pos + 2);
		if (sl < 4 || sl > len - pos - 2)
			return false;
	} else {
		sl = get16(data + pos + 2);
		if (sl < 2 || sl > len - pos - 2)
			return false;
	}
	*next = pos + 2 + sl;
	return true;
}

/* the colour of a page's base colours (9.2.2): the CIELAB gamut
   (OMSgl) and illuminant (OMSi), and the YCC gamut (OMSgy) */
struct PageColour {
	T42Colour lab;                  /* 8 bits */
	bool lab_custom = false;        /* not the default */
	s16 ycc_off[3] = {0, 128, 128};
	s16 ycc_range[3] = {1000, 1000, 1000};  /* in thousandths */
	bool ycc_custom = false;
};

/* the base colour c (3 octets) of an image layer in YCC (ycc) or
   CIELAB, in the gamut and illuminant of pc, to T.42's default CIELAB
   octets */
void base_in(const PageColour &pc, bool ycc, unsigned char *c)
{
	if (ycc) {
		unsigned char y[3];
		memcpy(y, c, 3);
		if (pc.ycc_custom) {
			/* 9.2.2.3: NY = (255 / (Q / 1000)) Y + P; to the
			   full range of T.42 6.2.2 */
			for (int i = 0; i < 3; i++) {
				const f64 v = (c[i] - pc.ycc_off[i]) * (pc.ycc_range[i] / 1000.0) / 255;
				const long n = lrint(v * 255 + (i ? 128 : 0));
				y[i] = (unsigned char)(n < 0 ? 0 : n > 255 ? 255 : n);
			}
		}
		ycc_to_lab(y, c, 1);
		return;
	}
	if (!pc.lab_custom)
		return;
	const u16 v[3] = {c[0], c[1], c[2]};
	t42_to_default_lab(pc.lab, v, 3, c, 1);
}

/* the optional segments of the page from pos (after the SOP) up to its
   first SOSt: the OMSgl, OMSi and OMSgy (9.2.2) into pc (oms_in).  A value that
   we do not convert (a range not above 0, an illuminant that
   t42_white() does not know) is ignored */
void oms_scan(const unsigned char *data, size_t len, size_t pos, PageColour *pc)
{
	while (pos + 4 <= len) {
		if (data[pos] != 0xff) {
			pos++;              /* (fill) */
			continue;
		}
		if (data[pos + 1] == M_EOI) {
			if (pos + 4 <= len && data[pos + 2] == 0xff && data[pos + 3] == M_EOI)
				return;     /* EOP */
			pos += 2;           /* the TN */
			continue;
		}
		size_t sl, q;
		if (data[pos + 1] == APP13 && pos + 8 <= len && !memcmp(data + pos + 4, "MRC", 3)) {
			const unsigned char id = data[pos + 7];
			if (id == ID_SOST || !seg_head(data, len, pos, &sl, &q))
				return;
			const size_t gend = pos + 2 + sl;
			if ((id == ID_OMSGL || id == ID_OMSGY) && q + 12 <= gend) {
				s16 off[3], range[3];
				bool ok = true;
				for (int i = 0; i < 3; i++) {
					off[i] = (s16)get16(data + q + 4 * i);
					range[i] = (s16)get16(data + q + 4 * i + 2);
					ok &= range[i] > 0;
				}
				if (ok && id == ID_OMSGL) {
					T42Colour c = pc->lab;
					for (int i = 0; i < 3; i++) {
						c.gamut.offset[i] = off[i];
						c.gamut.range[i] = range[i];
					}
					unsigned char t[3];
					const u16 v[3] = {0, 0, 0};
					if (t42_to_default_lab(c, v, 3, t, 1))
						pc->lab = c;
				} else if (ok) {
					memcpy(pc->ycc_off, off, sizeof(off));
					memcpy(pc->ycc_range, range, sizeof(range));
				}
			} else if (id == ID_OMSI && q + 4 <= gend) {
				f64 w[3];
				const u32 code = get32(data + q);
				if (t42_white(code, w))
					pc->lab.illuminant = code;
			}
			pos = gend;
			continue;
		}
		if (!skip_segment(data, len, pos, &pos))
			return;
	}
}

/* (oms_scan) and whether each gamut is not the default */
void oms_in(const unsigned char *data, size_t len, size_t pos, PageColour *pc)
{
	oms_scan(data, len, pos, pc);
	pc->lab_custom = pc->lab.gamut != T42Gamut() || pc->lab.illuminant != T42_D50;
	const PageColour d;
	pc->ycc_custom = memcmp(pc->ycc_off, d.ycc_off, sizeof(d.ycc_off)) != 0 ||
		memcmp(pc->ycc_range, d.ycc_range, sizeof(d.ycc_range)) != 0;
}

/* a layer of a stripe in modes 2 and up: its SLC's parameters, and its
   coded data decoded */
struct SlcLayer {
	bool there = false;
	bool coded = false;
	bool image = false;             /* Table 2's coder (else Table 1's) */
	u32 bit = 0;
	s16 res = 0;
	u32 w = 0, h = 0;               /* in main mask pels */
	unsigned char base[3] = {0, 0, 0};
	u32 off[2] = {0, 0};
	Layer img;                      /* an image layer's pels */
	std::vector<unsigned char> bits; /* a mask's */
	u32 bw = 0, bh = 0;
	/* mode 4 (Annex B) */
	u32 t88 = 0;                    /* the JB2e's T88Options */
	s16 cli = -1;                   /* the CLIe's interpreter, -1: none */
	std::vector<unsigned char> palette; /* G3FAX6: 3 octets an entry */
	std::vector<Jbig2Instance> instances; /* a JBIG2 mask's symbols */
	bool text_only = false;         /* ... and it has text regions only */
};

/* a scope as Shared::drop() takes it; a scope that Table B.2 does not
   give is that of the page */
u32 scope_bit(unsigned char scope)
{
	return 1u << (scope <= SCOPE_LAYER ? scope : SCOPE_PAGE);
}

/* mode 4's shared data (B.4, B.6.4): the data of each ID with its scope
   (in the document's store, or the page's own), the IDs that the next
   layer uses, and those to forget after it */
struct Shared {
	T44Shared own;
	T44Shared *store = &own;
	std::vector<u32> use, forget_after;
	std::vector<u32> fresh;         /* created since the last layer
					   ended: for the next stripe too */

	/* the data of each scope in scopes (a bit for each) forgotten;
	   keep_fresh: not the data in fresh */
	void drop(u32 scopes, bool keep_fresh = false)
	{
		for (auto it = store->items.begin(); it != store->items.end();)
			if ((scopes & scope_bit(it->second.scope)) &&
			    !(keep_fresh && std::find(fresh.begin(), fresh.end(), it->first) != fresh.end()))
				it = store->items.erase(it);
			else
				++it;
	}
};

/* the most octets of shared data that the decoder keeps */
#define SHARED_MAX      (16u << 20)

/* an SDMc or SDMd segment (its identifier id, its parameters from q to
   gend) into sh */
void shared_segment(const unsigned char *data, size_t q, size_t gend, unsigned char id, Shared *sh)
{
	if (id == ID_SDMC) {
		/* ID, scope, the shared data stream */
		if (q + 5 > gend)
			return;
		const u32 sid = get32(data + q);
		size_t total = gend - q - 5;
		for (auto &d : sh->store->items)
			if (d.first != sid)
				total += d.second.data.size();
		if (total > SHARED_MAX)
			return;
		sh->fresh.push_back(sid);
		T44Shared::Item &it = sh->store->items[sid];
		it.data.assign(data + q + 5, data + gend);
		it.scope = data[q + 4] <= SCOPE_LAYER ? data[q + 4] : SCOPE_PAGE;
		return;
	}
	/* SDMd: the disposition (bit 0 use, bit 1 forget), the count, the
	   IDs */
	if (q + 3 > gend)
		return;
	const unsigned char disp = data[q];
	const u32 n = get16(data + q + 1);
	for (u32 k = 0; k < n && q + 3 + 4 * (size_t)k + 4 <= gend; k++) {
		const u32 sid = get32(data + q + 3 + 4 * k);
		if (disp & 1)
			sh->use.push_back(sid);
		if ((disp & 2) && (disp & 1))
			sh->forget_after.push_back(sid);
		else if (disp & 2)
			sh->store->items.erase(sid);
	}
}

/* the end of a layer's data: the IDs that it used are done, and those
   to forget after it forgotten, with the data of the scope "layer" */
void shared_done(Shared *sh)
{
	for (u32 sid : sh->forget_after)
		sh->store->items.erase(sid);
	sh->drop(scope_bit(SCOPE_LAYER));
	sh->fresh.clear();
	sh->use.clear();
	sh->forget_after.clear();
}

/* a G3FAX6 colour palette (B.6.5.4.1) at data[pos] (its ff e3) into
   pal: 3 octets an entry (the 8 most significant bits of 12 bit ones);
   false when it is not one */
bool palette_in(const unsigned char *data, size_t len, size_t pos, std::vector<unsigned char> *pal)
{
	if (pos + 22 > len || data[pos] != 0xff || data[pos + 1] != APP3 || data[pos + 6] != 'G' ||
	    (data[pos + 7] != '3' && data[pos + 7] != '4') || memcmp(data + pos + 8, "FAX", 3) != 0 ||
	    data[pos + 11] != 6)
		return false;
	const u32 sl = get32(data + pos + 2), table = get16(data + pos + 12);
	const u32 n = get32(data + pos + 14), mb = table == 4 ? 2 : 1;
	if (sl > len - pos - 2 || n > 65536 || 16 + (u64)3 * n * mb > sl)
		return false;
	pal->resize((size_t)n * 3);
	for (size_t i = 0; i < (size_t)n * 3; i++)
		(*pal)[i] = mb == 2 ? (unsigned char)(get16(data + pos + 18 + 2 * i) >> 4)
			: data[pos + 18 + i];
	return true;
}

/* colour value i of v as CIELAB octets, by the colour interpreter cli
   (Table B.4; -1 as 0) and the palette pal */
void cval_lab(const T45Values &v, size_t i, s16 cli, const std::vector<unsigned char> &pal,
	      unsigned char *lab)
{
	const s16 nc = v.ncomp;
	const u32 *c = &v.vals[i * nc];
	unsigned char t[3];
	auto comp = [&](s16 k, s16 shift) {
		return (unsigned char)std::min<u32>(255, (k < nc ? c[k] : 0) >> shift);
	};
	switch (cli) {
	case CLI_YCC8:
	case CLI_YCC12:
		if (nc < 3) {
			t[0] = comp(0, cli == CLI_YCC12 ? 4 : 0);
			t42_grey_to_l(t, lab, 1);
			lab[1] = 0x80;
			lab[2] = 0x60;
			return;
		}
		for (s16 k = 0; k < 3; k++)
			t[k] = comp(k, cli == CLI_YCC12 ? 4 : 0);
		ycc_to_lab(t, lab, 1);
		return;
	case CLI_RGB1:
	case CLI_CMY1:
	case CLI_CMYK1: {
		/* one bit a primary: the components, or (NCOMP 1) the bits
		   of one value, the first primary in the highest */
		const s16 np = cli == CLI_CMYK1 ? 4 : 3;
		bool on[4];
		for (s16 k = 0; k < np; k++)
			on[k] = nc >= np ? c[k] != 0 : ((c[0] >> (np - 1 - k)) & 1) != 0;
		for (s16 k = 0; k < 3; k++) {
			const bool lit = cli == CLI_RGB1 ? on[k] : !on[k] && !(np == 4 && on[3]);
			t[k] = lit ? 255 : 0;
		}
		t42_rgb_to_lab(t, lab, 1);
		return;
	}
	case CLI_PAL_LAB:
	case CLI_PAL_YCC: {
		const size_t e = c[0];
		if ((e + 1) * 3 > pal.size()) {
			memcpy(lab, lab_black, 3);
			return;
		}
		if (cli == CLI_PAL_YCC)
			ycc_to_lab(&pal[e * 3], lab, 1);
		else
			memcpy(lab, &pal[e * 3], 3);
		return;
	}
	default:
		/* CIELAB, 8 or 12 bits a component; one component: L */
		lab[0] = comp(0, cli == CLI_LAB12 ? 4 : 0);
		lab[1] = nc >= 3 ? comp(1, cli == CLI_LAB12 ? 4 : 0) : 0x80;
		lab[2] = nc >= 3 ? comp(2, cli == CLI_LAB12 ? 4 : 0) : 0x60;
		return;
	}
}

/* a JBIG2 (T.88) mask: the shared data streams first, then len octets
   at d, to l's pels (w by at most h) and its symbol instances; *work
   the page's work left.  -1 when it is none (or too much work), 1 when
   it ended early, else 0 */
s16 jbig2_mask_in(const unsigned char *d, size_t len, const Shared &sh, u32 w, u32 h, SlcLayer *l,
		  s64 *work)
{
	Jbig2Decoder jd;
	const s64 budget = std::min<s64>(*work, 4 * (s64)JBIG2_MAX_PELS);
	jd.budget = budget;
	for (u32 sid : sh.use) {
		auto it = sh.store->items.find(sid);
		if (it != sh.store->items.end())
			jd.decode(it->second.data.data(), it->second.data.size());
	}
	const s16 r = jd.decode(d, len);
	*work -= budget - std::max<s64>(0, jd.budget);
	if (jd.pages.empty() || w == 0 || w > MAX_WIDTH)
		return -1;
	const Jbig2Page &pg = jd.pages[0];
	l->bw = w;
	l->bh = std::min<u32>(h, (u32)pg.bitmap.h);
	l->bits.assign((size_t)l->bw * l->bh, 0);
	for (u32 y = 0; y < l->bh; y++)
		for (u32 x = 0; x < l->bw; x++)
			l->bits[(size_t)y * l->bw + x] = pg.bitmap.at((s32)x, (s32)y);
	l->instances = pg.instances;
	l->text_only = pg.text_only != 0;
	return r < 0 || !pg.done || l->bh < h ? 1 : 0;
}

/* a T.45 image layer (B.6.5) at d into l: with mask (the layer below,
   a JBIG2 mask of text only, its symbols as many as the colour values)
   the colour tags of B.5.2, each symbol drawn in its colour in the
   mask's area; else the values in raster order, w by h pels at res.
   *work the page's work left.  false when it is none (or too much
   work) */
bool t45_layer_in(const unsigned char *d, size_t len, const SlcLayer *mask, u32 w, u32 h, s16 res,
		  SlcLayer *l, s64 *work)
{
	T45Values v;
	const size_t most = std::max<size_t>((size_t)w * h, mask ? mask->instances.size() : 0);
	if (!work_take(work, w, h, 3) || t45_decode(d, len, &v, nullptr, most) < 0 || v.ncomp < 1)
		return false;
	const s16 cli = l->cli >= 0 ? l->cli : l->bit == BIT_T45_YCC ? CLI_YCC8 : CLI_LAB8;
	const size_t n = v.count();
	const bool tags = mask && mask->coded && mask->bit == BIT_JBIG2 && mask->text_only &&
		mask->instances.size() == n && mask->bw;
	Layer &img = l->img;
	img.w = tags ? mask->bw : w;
	img.h = tags ? mask->bh : h;
	img.dpi = tags && mask->res > 0 && mask->res <= res ? mask->res : res;
	img.lab.resize((size_t)img.w * img.h * 3);
	for (size_t i = 0; i < (size_t)img.w * img.h; i++)
		memcpy(&img.lab[i * 3], l->base, 3);
	unsigned char lab[3];
	if (tags) {
		for (size_t i = 0; i < n; i++) {
			const Jbig2Instance &s = mask->instances[i];
			cval_lab(v, i, cli, l->palette, lab);
			/* (only the part of the symbol on the page) */
			const s64 x0 = std::max<s64>(0, s.x), x1 = std::min<s64>(img.w, (s64)s.x + s.bm->w);
			const s64 y0 = std::max<s64>(0, s.y), y1 = std::min<s64>(img.h, (s64)s.y + s.bm->h);
			for (s64 y = y0; y < y1; y++)
				for (s64 x = x0; x < x1; x++)
					if (s.bm->at((s32)(x - s.x), (s32)(y - s.y)))
						memcpy(&img.lab[((size_t)y * img.w + x) * 3], lab, 3);
		}
		l->off[0] = mask->off[0];
		l->off[1] = mask->off[1];
		l->w = l->h = 0;
	} else {
		for (size_t i = 0; i < n && i < (size_t)img.w * img.h; i++) {
			cval_lab(v, i, cli, l->palette, lab);
			memcpy(&img.lab[i * 3], lab, 3);
		}
	}
	img.ok = true;
	return true;
}

/* the parameters of the SLC at data[p] (after its identifier) up to
   end; false when they are not whole */
bool slc_params(const unsigned char *data, size_t end, size_t p, const PageColour &pc, u32 *number,
		SlcLayer *l)
{
	if (p + 2 > end)
		return false;
	*number = data[p++];
	unsigned char c1 = data[p++];
	l->coded = (c1 & 0x01) != 0;
	l->image = (c1 & 0x02) != 0;
	if (!coders(data, end, &p, &l->bit) || p + 2 + 4 + 4 + 3 + 8 > end)
		return false;
	l->res = (s16)get16(data + p);
	l->w = get32(data + p + 2);
	l->h = get32(data + p + 6);
	memcpy(l->base, data + p + 10, 3);
	l->off[0] = get32(data + p + 13);
	l->off[1] = get32(data + p + 17);
	if (l->image) {
		/* the base colour in the space of the coder, and in the
		   gamut of the page's OMSgl or OMSgy */
		base_in(pc, bit_ycc(l->bit), l->base);
	}
	l->there = true;
	return true;
}

/* a mask layer's pel at the stripe's (x, y) (main mask pels): -1
   outside its area (or no coded data), else 0 or 1 */
s16 slc_mask_at(const SlcLayer &l, u32 x, u32 y, s16 res)
{
	if (!l.there || !l.coded || l.bits.empty() || x < l.off[0] || y < l.off[1])
		return -1;
	s16 r = l.res > 0 && l.res <= res ? l.res : res;
	u32 lx = (u32)((u64)(x - l.off[0]) * r / res), ly = (u32)((u64)(y - l.off[1]) * r / res);
	if (lx >= l.bw || ly >= l.bh)
		return -1;
	return l.bits[(size_t)ly * l.bw + lx];
}

/* an image layer's pel at (x, y): NULL outside its area (or no coded
   data) */
const unsigned char *slc_image_at(const SlcLayer &l, u32 x, u32 y, s16 res)
{
	if (!l.there || !l.coded)
		return nullptr;
	if ((l.w && x >= (u64)l.off[0] + l.w) || (l.h && y >= (u64)l.off[1] + l.h))
		return nullptr;
	return layer_at(l.img, x, y, l.off, res);
}

/* the layers of a stripe drawn into lab (its rows, width pels each),
   from layer 1 up (A.7.4); bw (MRCbw, T.4 H.5.5): the odd layers
   ignored, the background white and each mask's pels black */
void draw_slc(const std::vector<SlcLayer> &ls, u32 width, u32 sh, s16 res, bool bw, unsigned char *lab)
{
	static const SlcLayer none;
	const SlcLayer &l1 = bw ? none : ls[1];
	const unsigned char *bg = l1.there ? l1.base : lab_white;
	for (u32 y = 0; y < sh; y++)
		for (u32 x = 0; x < width; x++) {
			const unsigned char *c = slc_image_at(l1, x, y, res);
			memcpy(&lab[((size_t)y * width + x) * 3], c ? c : bg, 3);
		}
	for (size_t k = 3; k < ls.size(); k += 2) {
		const SlcLayer &m = ls[k - 1], &im = bw ? none : ls[k];
		if (!m.there && !im.there)
			continue;
		const unsigned char *base = im.there ? im.base : lab_black;
		const bool mask = m.there && m.coded;
		if (bw && !mask)
			continue;
		for (u32 y = 0; y < sh; y++)
			for (u32 x = 0; x < width; x++) {
				const unsigned char *c = slc_image_at(im, x, y, res);
				s16 v = mask ? slc_mask_at(m, x, y, res) : -1;
				/* outside the mask (or no mask): the image over
				   its area */
				if (v == 0 || (v < 0 && !c))
					continue;
				memcpy(&lab[((size_t)y * width + x) * 3], c ? c : base, 3);
			}
	}
}

/* modes 2 and up: the stripes from pos (after the SOP) into lab, at
   most max_rows lines; *rows the lines drawn, *early whether the page
   ended before EOP; bw: MRCbw (draw_slc) */
void decode_slc(const unsigned char *data, size_t len, size_t pos, u32 width, s16 res, u32 max_rows,
		bool bw, const PageColour &pc, T44Shared *doc, std::vector<unsigned char> *lab, u32 *rows,
		bool *early)
{
	std::vector<SlcLayer> ls;       /* the stripe's, by number */
	Shared shared;                  /* mode 4's shared data */
	if (doc)
		shared.store = doc;
	bool in_stripe = false, first = true, part = false;
	u32 sh = 0;
	s64 work = PAGE_WORK;
	*early = true;
	/* the stripe so far drawn */
	auto finish = [&]() {
		if (in_stripe && sh) {
			lab->resize((size_t)width * (*rows + sh) * 3);
			draw_slc(ls, width, sh, res, bw, lab->data() + (size_t)width * *rows * 3);
			*rows += sh;
		}
		in_stripe = false;
	};
	while (*rows < max_rows && !part) {
		while (pos < len && data[pos] != 0xff)
			pos++;              /* (fill) */
		if (pos + 2 > len)
			break;
		if (data[pos + 1] == M_EOI) {
			/* the TN, or EOP */
			if (pos + 4 <= len && data[pos + 2] == 0xff && data[pos + 3] == M_EOI) {
				*early = false;
				break;
			}
			pos += 2;
			continue;
		}
		if (data[pos + 1] != APP13 || pos + 8 > len || memcmp(data + pos + 4, "MRC", 3) != 0) {
			size_t next;
			if (!skip_segment(data, len, pos, &next))
				pos++;
			else
				pos = next;
			continue;
		}
		size_t gl, q;
		if (!seg_head(data, len, pos, &gl, &q))
			break;
		const unsigned char id = data[pos + 7];
		size_t gend = pos + 2 + gl;
		if (id == ID_SDMC || id == ID_SDMD) {
			shared_segment(data, q, gend, id, &shared);
			pos = gend;
			continue;
		}
		if (id == ID_SOST) {
			finish();
			/* the data of the scopes "stripe" and "layer" is
			   done (B.4), but not the data created after the
			   last layer: that is for this stripe */
			shared.drop(scope_bit(SCOPE_STRIPE) | scope_bit(SCOPE_LAYER), true);
			ls.assign(MAX_LAYER + 2, SlcLayer());
			in_stripe = true;
			first = true;
			sh = 0;
			pos = gend;
			continue;
		}
		if (id != ID_SLC || !in_stripe) {
			pos = gend;         /* (an optional or encoder segment) */
			continue;
		}
		/* a layer: its SLC, the segments up to its EOH, its data */
		SlcLayer l;
		u32 number;
		if (!slc_params(data, gend, q, pc, &number, &l) || number < 1 || number > MAX_LAYER)
			break;
		if (first) {
			/* the main mask's height is the stripe's */
			first = false;
			sh = std::min(l.h, max_rows - *rows);
		}
		pos = gend;
		size_t dl = 0;
		bool eoh = false;
		while (!eoh) {
			while (pos < len && data[pos] != 0xff)
				pos++;
			size_t el, eq;
			const bool mrc = pos + 8 <= len && data[pos + 1] == APP13 &&
				!memcmp(data + pos + 4, "MRC", 3);
			if (mrc && data[pos + 7] == ID_EOH) {
				if (!seg_head(data, len, pos, &el, &eq) || eq + 4 > pos + 2 + el)
					break;
				dl = get32(data + eq);
				pos += 2 + el;
				eoh = true;
			} else if (mrc && (data[pos + 7] == ID_SDMC || data[pos + 7] == ID_SDMD ||
					   data[pos + 7] == ID_JB2E || data[pos + 7] == ID_CLIE)) {
				/* mode 4's segments of the layer */
				if (!seg_head(data, len, pos, &el, &eq))
					break;
				const size_t ee = pos + 2 + el;
				if (data[pos + 7] == ID_JB2E) {
					size_t t = eq;
					coders(data, ee, &t, &l.t88);
				} else if (data[pos + 7] == ID_CLIE) {
					if (eq < ee)
						l.cli = data[eq];
				} else {
					shared_segment(data, eq, ee, data[pos + 7], &shared);
				}
				pos = ee;
			} else {
				palette_in(data, len, pos, &l.palette);
				if (!skip_segment(data, len, pos, &pos))
					break;
			}
		}
		if (!eoh)
			break;
		if (dl > len - pos) {
			dl = len - pos;
			part = true;
		}
		if (l.coded && sh) {
			if (l.image && (l.bit == BIT_T45_LAB || l.bit == BIT_T45_YCC)) {
				/* T.45: colour tags, or a raster of values */
				const SlcLayer *m = number >= 3 && ls[number - 1].there ? &ls[number - 1] : nullptr;
				if (!t45_layer_in(data + pos, dl, m, width, sh, res, &l, &work))
					break;
			} else if (l.image) {
				size_t used = 0;
				const bool ycc = l.bit == BIT_JPEG_YCC || l.bit == BIT_T43_YCC;
				if (!image_in(data + pos, dl, max_rows, sh, ycc, &l.img, &used, &work))
					break;
				if (l.res > 0)
					l.img.dpi = l.res;      /* (the SLC's) */
				part |= l.img.early;
			} else if (l.bit == BIT_JBIG2) {
				s16 r = l.res > 0 && l.res <= res ? l.res : res;
				u32 mw = number == 2 ? width : l.w;
				/* (no more than the stripe shows) */
				u32 h = number == 2 ? sh : std::min(l.h, sh);
				u32 pw = (u32)((u64)mw * r / res), ph = (u32)(((u64)h * r + res - 1) / res);
				s16 m = jbig2_mask_in(data + pos, dl, shared, pw, ph, &l, &work);
				if (m < 0)
					break;
				part |= m > 0 && number == 2;
			} else {
				/* the mask's pels: its width and height at its
				   resolution */
				s16 r = l.res > 0 && l.res <= res ? l.res : res;
				u32 mw = number == 2 ? width : l.w;
				/* (no more than the stripe shows) */
				u32 h = number == 2 ? sh : std::min(l.h, sh);
				u32 pw = (u32)((u64)mw * r / res), ph = (u32)(((u64)h * r + res - 1) / res);
				s16 m = mask_in(data + pos, dl, (s16)l.bit, pw, ph, &l.bits, &l.bw,
					&l.bh, &work);
				if (m < 0)
					break;
				part |= m > 0 && number == 2;
			}
		}
		pos += dl;
		shared_done(&shared);
		ls[number] = std::move(l);
	}
	if (in_stripe && sh)
		finish();
	/* the end of the page: only the data of the scope "global" stays
	   (B.4) */
	shared.drop(~scope_bit(SCOPE_GLOBAL));
}

/* mode 1: the stripes from pos (after the SOP) into lab, at most
   max_rows lines, the mask in the first of mask_coders that we have
   (JBIG, MMR, MR, MH), the image layers in YCC if image_coders tells
   it; *rows the lines drawn, *early whether the page ended before
   EOP; bw: MRCbw (the mask's pels black, the rest white) */
void decode_mode1(const unsigned char *data, size_t len, size_t pos, u32 width, s16 res,
		  u32 mask_coders, u32 image_coders, u32 max_rows, bool bw, const PageColour &pc,
		  std::vector<unsigned char> *lab, u32 *rows, bool *early)
{
	/* the image layers (and the SOSt's colours) in YCC when the SOP
	   gives YCC coders only */
	const bool ycc = (image_coders & IMAGE_YCC) && !(image_coders & IMAGE_LAB);
	const s16 bit = mask_coders & T44_MASK_JBIG ? BIT_JBIG : mask_coders & T44_MASK_MMR ? BIT_MMR :
		mask_coders & T44_MASK_MR ? BIT_MR : mask_coders & T44_MASK_MH ? BIT_MH : -1;
	s64 work = PAGE_WORK;
	*early = true;
	while (*rows < max_rows) {
		while (pos < len && data[pos] != 0xff)
			pos++;              /* (fill) */
		if (pos + 2 > len)
			break;
		if (data[pos + 1] == M_EOI) {
			/* the TN, or EOP */
			if (pos + 4 <= len && data[pos + 2] == 0xff && data[pos + 3] == M_EOI) {
				*early = false;
				break;
			}
			pos += 2;
			continue;
		}
		if (data[pos + 1] != APP13) {
			pos++;
			continue;
		}
		size_t gl, q;
		if (!seg_head(data, len, pos, &gl, &q))
			break;
		const unsigned char *g = data + pos + 4;
		size_t gend = pos + 2 + gl;
		if (memcmp(g, "MRC", 3) != 0 || g[3] != ID_SOST) {
			pos = gend;     /* (an optional segment, skipped) */
			continue;
		}
		/* a stripe: its SOSt */
		u32 type;
		if (!coders(data, gend, &q, &type) || q + 6 + 16 + 8 > gend)
			break;
		unsigned char bgc[3], fgc[3];
		memcpy(bgc, data + q, 3);
		memcpy(fgc, data + q + 3, 3);
		base_in(pc, ycc, bgc);
		base_in(pc, ycc, fgc);
		u32 bgo[2] = {get32(data + q + 6), get32(data + q + 10)};
		u32 fgo[2] = {get32(data + q + 14), get32(data + q + 18)};
		u32 sh = get32(data + q + 22), ml = get32(data + q + 26);
		pos = gend;
		sh = std::min(sh, max_rows - *rows);
		if (!sh)
			continue;

		/* the mask */
		std::vector<unsigned char> mask;
		bool part = false;
		if (type & 0x02) {
			if (ml > len - pos) {
				ml = (u32)(len - pos);
				part = true;
			}
			u32 bw, bh;
			s16 m = mask_in(data + pos, ml, bit, width, sh, &mask, &bw, &bh, &work);
			if (m < 0 || bw != width)
				break;
			mask.resize((size_t)width * sh, 0);
			part |= m > 0;
			pos += ml;
		}
		/* the background, the foreground */
		Layer bg, fg;
		size_t used = 0;
		if (type & 0x01) {
			if (!image_in(data + pos, len - pos, max_rows, sh, ycc, &bg, &used, &work))
				break;
			pos += used;
			part |= bg.early;
		}
		if (type & 0x04) {
			if (!image_in(data + pos, len - pos, max_rows, sh, ycc, &fg, &used, &work))
				break;
			pos += used;
			part |= fg.early;
		}
		/* drawn */
		const unsigned char fixed = !(type & 0x02) && (type & 0x04) ? 1 : 0;
		lab->resize((size_t)width * (*rows + sh) * 3);
		for (u32 y = 0; y < sh; y++)
			for (u32 x = 0; x < width; x++) {
				unsigned char m = mask.empty() ? fixed : mask[(size_t)y * width + x];
				const unsigned char *c = m ? layer_at(fg, x, y, fgo, res) :
					layer_at(bg, x, y, bgo, res);
				if (!c || bw)
					c = bw ? (m ? lab_black : lab_white) : m ? fgc : bgc;
				memcpy(&(*lab)[((size_t)(*rows + y) * width + x) * 3], c, 3);
			}
		*rows += sh;
		if (part)
			break;
	}
}

} // namespace

/* (t44.h) a mask of at least 0.1 % of the page */
bool t44_worth(const T44Image &img)
{
	if (!img.width || !img.height || (img.comps != 1 && img.comps != 3))
		return false;
	std::vector<unsigned char> mask;
	find_mask(img, &mask);
	size_t n = 0;
	for (unsigned char m : mask)
		n += m;
	return n * 1000 >= mask.size();         /* 0.1 % */
}

/* (t44.h) SOP, TN, a stripe each opt.stripe lines, EOP */
void t44_encode(const T44Image &img, const T44Options &opt, std::vector<unsigned char> *out)
{
	const u32 w = img.width, h = img.height;
	const s16 nc = img.comps == 3 ? 3 : 1;
	const bool bw = opt.bw != 0;
	const s16 mode = opt.mode >= 1 && opt.mode <= 4 ? opt.mode : 1;
	const s16 coder = mode == 4 ? T44_MASK_JBIG2 :
		opt.mask_coder == T44_MASK_MH ? T44_MASK_MH : T44_MASK_JBIG;
	const s16 bit = mode == 4 ? BIT_JBIG2 : coder == T44_MASK_MH ? BIT_MH : BIT_JBIG;
	const s16 res = img.dpi > 0 ? img.dpi : 200;
	const bool ycc = opt.ycc;
	const s16 ibit = ycc ? BIT_JPEG_YCC : BIT_JPEG_LAB;        /* the images' */
	/* white and black in the colour of the base colours */
	unsigned char white[3], black[3];
	const unsigned char rgb_white[3] = {255, 255, 255}, rgb_black[3] = {0, 0, 0};
	if (custom_lab(opt)) {
		lab_of(rgb_white, 3, white, false, &opt);
		lab_of(rgb_black, 3, black, false, &opt);
	} else {
		memcpy(white, ycc ? ycc_white : lab_white, 3);
		memcpy(black, ycc ? ycc_black : lab_black, 3);
	}
	s16 idpi = opt.image_dpi > 0 && opt.image_dpi <= res && res % opt.image_dpi == 0 ?
		opt.image_dpi : res;
	const u32 f = (u32)(res / idpi);
	std::vector<unsigned char> mask;
	if (bw)
		bw_mask(img, &mask);
	else
		find_mask(img, &mask);

	out->clear();
	put_sop(out, mode, coder, res, w);
	if (custom_lab(opt) && !bw)
		put_oms(out, opt);

	const u32 sh = opt.stripe ? opt.stripe : 256;
	bool any_mask = false;
	u32 image_coders = 0;
	/* mode 4: the symbols of two or more stripes in a dictionary that
	   the stripes share (B.6.4) */
	Jbig2Dict dict;
	Jbig2EncOptions jo;
	if (mode == 4) {
		jo.huffman = 1;                 /* T.89 profiles 1 and 2 */
		jo.file = 0;
		jo.xres = jo.yres = (u32)(((u32)res * 10000 + 127) / 254);
		/* the lossy and other coding of the masks, as asked */
		jo.lossy = (opt.jbig2 & T44_JBIG2_MATCH) ? 1 : 0;
		jo.refine = (opt.jbig2 & T44_JBIG2_REFINE) ? 1 : 0;
		jo.match = opt.jbig2_match;
		std::vector<Jbig2Bitmap> sb((h + sh - 1) / sh);
		std::vector<const Jbig2Bitmap *> pages;
		for (size_t k = 0; k < sb.size(); k++) {
			const u32 y0 = (u32)k * sh;
			mask_bitmap(mask, w, y0, std::min(sh, h - y0), &sb[k]);
			pages.push_back(&sb[k]);
		}
		std::vector<unsigned char> sd;
		if (pages.size() >= 2 && jbig2_encode_dict(pages, 1, &dict, &sd) == 0 &&
		    !dict.syms.empty()) {
			put_sdmc(out, opt.shared_id, sd);
			jo.dict = &dict;
		} else {
			dict.syms.clear();
		}
	}
	/* mode 4: a stripe's mask in JBIG2 (with halftone regions for its
	   dithered areas, if asked), and its JB2e (B.6.3).  true when it
	   has text regions only (colour tags can follow) */
	auto jbig2_mask = [&](u32 y0, u32 rows, EncLayer *l, std::vector<Jbig2Instance> *ins) {
		Jbig2Bitmap bm;
		mask_bitmap(mask, w, y0, rows, &bm);
		Jbig2EncOptions o = jo;
		if (opt.jbig2 & T44_JBIG2_HALFTONE)
			jbig2_find_halftone(bm, 4, &o.halftone_areas);
		jbig2_encode(bm, o, &l->data, ins);
		if (jo.dict)
			put_sdmd(&l->extra, 1, opt.shared_id);
		return o.halftone_areas.empty();
	};
	/* the JB2e's T88Options: T.89 profiles 1 and 2, or only 2 with
	   halftone regions (or refinement, which no profile of 1 to 3 has);
	   bit 6: colour tags follow */
	auto t88_opts = [&](bool text_only, bool tags) -> u32 {
		const bool p2 = !text_only || jo.refine;
		return (p2 ? 0x02u : 0x03u) | (tags ? T88_TAGS : 0u);
	};
	for (u32 y0 = 0; y0 < h; y0 += sh) {
		const u32 rows = std::min(sh, h - y0);
		if (bw) {
			/* MRCbw: the mask (layer 2) alone, its pels black on
			   white (T.4 H.5.5) */
			EncLayer l2;
			l2.number = 2;
			l2.coded = true;
			l2.bit = bit;
			l2.res = res;
			l2.w = w;
			l2.h = rows;
			if (mode == 4) {
				std::vector<Jbig2Instance> ins;
				const bool text_only = jbig2_mask(y0, rows, &l2, &ins);
				put_jb2e(&l2.extra, t88_opts(text_only, false));
			} else {
				code_bitmap(mask.data(), w, 0, y0, w, rows, bit, &l2.data);
			}
			if (mode == 1)
				put_stripe_mode1(out, {l2}, rows, false);
			else
				put_stripe_slc(out, {l2});
			any_mask = true;
			continue;
		}
		unsigned char fgm[3] = {0, 0, 0}, bgm[3] = {255, 255, 255};
		bool fg_flat = true, bg_flat = true;
		bool any_fg = layer_colour(img, mask, y0, rows, 1, FG_FLAT, false, fgm, &fg_flat);
		bool any_bg = layer_colour(img, mask, y0, rows, 0, BG_FLAT, true, bgm, &bg_flat);
		/* the layers: 1 the background, 2 the main mask, 3 the
		   foreground, and in mode 3 more pairs for text colours */
		std::vector<EncLayer> ls(3), more;
		EncLayer &l1 = ls[0], &l2 = ls[1], &l3 = ls[2];
		l1.number = 1;
		l2.number = 2;
		l3.number = 3;
		l1.image = l3.image = true;
		l1.bit = l3.bit = ibit;
		for (EncLayer &l : ls) {
			l.res = res;
			l.w = w;
			l.h = rows;
		}
		if (any_bg)
			lab_of(bgm, nc, l1.base, ycc, &opt);
		else
			memcpy(l1.base, white, 3);
		if (any_fg)
			lab_of(fgm, nc, l3.base, ycc, &opt);
		else
			memcpy(l3.base, black, 3);
		if (!any_fg && !bg_flat) {
			/* no text: the background alone, at full resolution */
			l1.coded = true;
			image_layer(img, mask, y0, rows, 2, 1, bgm, opt, res, &l1.data);
			l3.number = 0;          /* (no foreground) */
		} else {
			std::vector<unsigned char> id;
			unsigned char means[TEXT_COLOURS][3];
			s16 k = mode == 3 && any_fg && !fg_flat ?
				text_colours(img, mask, y0, rows, &id, means) : 0;
			l2.coded = true;
			l2.bit = bit;
			if (k >= 2) {
				/* a mask and a colour for each text colour: the
				   first in the main mask and the foreground */
				std::vector<unsigned char> m(id.size());
				for (size_t i = 0; i < id.size(); i++)
					m[i] = id[i] == 0;
				code_bitmap(m.data(), w, 0, 0, w, rows, bit, &l2.data);
				lab_of(means[0], nc, l3.base, ycc, &opt);
				for (s16 c = 1; c < k; c++) {
					u32 x0 = w, y1 = rows, x1 = 0, y2 = 0;
					for (u32 y = 0; y < rows; y++)
						for (u32 x = 0; x < w; x++)
							if (id[(size_t)y * w + x] == c) {
								x0 = std::min(x0, x);
								x1 = std::max(x1, x);
								y1 = std::min(y1, y);
								y2 = std::max(y2, y);
							}
					for (size_t i = 0; i < id.size(); i++)
						m[i] = id[i] == c;
					EncLayer lm, li;
					lm.number = 2 * (u32)c + 2;
					lm.coded = true;
					lm.bit = bit;
					lm.res = res;
					lm.off[0] = x0;
					lm.off[1] = y1;
					lm.w = x1 - x0 + 1;
					lm.h = y2 - y1 + 1;
					code_bitmap(m.data(), w, x0, y1, lm.w, lm.h, bit, &lm.data);
					li.number = lm.number + 1;
					li.image = true;
					li.bit = ibit;
					li.res = res;
					li.w = w;
					li.h = rows;
					lab_of(means[c], nc, li.base, ycc, &opt);
					more.push_back(std::move(lm));
					more.push_back(std::move(li));
				}
			} else if (mode == 4) {
				/* a JBIG2 mask, and for text of flat colours
				   a foreground of colour tags (B.5.2) */
				std::vector<Jbig2Instance> ins;
				T45Values tags;
				const bool text_only = jbig2_mask(y0, rows, &l2, &ins);
				const bool tagged = text_only && any_fg && !fg_flat && !ins.empty() &&
					tag_colours(img, mask, y0, rows, ins, ycc, &tags);
				put_jb2e(&l2.extra, t88_opts(text_only, tagged));
				if (tagged) {
					l3.coded = true;
					l3.bit = ycc ? BIT_T45_YCC : BIT_T45_LAB;
					l3.res = 0;
					l3.w = l3.h = 0;
					put_clie(&l3.extra, ycc ? CLI_YCC8 : CLI_LAB8);
					t45_encode(tags, &l3.data);
				} else if (any_fg && !fg_flat) {
					l3.coded = true;
					l3.res = idpi;
					image_layer(img, mask, y0, rows, 1, f, fgm, opt, idpi, &l3.data);
				}
			} else {
				code_bitmap(mask.data(), w, 0, y0, w, rows, bit, &l2.data);
				if (any_fg && !fg_flat) {
					l3.coded = true;
					l3.res = idpi;
					image_layer(img, mask, y0, rows, 1, f, fgm, opt, idpi, &l3.data);
				}
			}
			if (any_bg && !bg_flat) {
				l1.coded = true;
				l1.res = idpi;
				image_layer(img, mask, y0, rows, 0, f, bgm, opt, idpi, &l1.data);
			}
		}
		if (!l3.number)
			ls.pop_back();
		for (EncLayer &l : more)
			ls.push_back(std::move(l));
		if (mode == 1)
			put_stripe_mode1(out, ls, rows, ycc);
		else
			put_stripe_slc(out, ls);
		for (const EncLayer &l : ls) {
			any_mask |= l.coded && !l.image;
			if (l.coded && l.image)
				image_coders |= 1u << l.bit;
		}
	}
	if (mode == 1 && ycc && !image_coders) {
		/* the SOP's image coder is 0, which cannot tell YCC: the
		   SOSt's colours in CIELAB (there is no image to code) */
		T44Options o = opt;
		o.ycc = false;
		t44_encode(img, o, out);
		return;
	}
	/* the SOP's coders: those that the stripes use, 0 for a layer that
	   no stripe codes (T.44 9.2.1) */
	if (!any_mask)
		(*out)[SOP_MASK_CODER] = 0;
	(*out)[SOP_MASK_CODER + 1] = (unsigned char)image_coders;
	if (!dict.syms.empty())
		put_sdmd(out, 2, opt.shared_id);        /* forget it */
	out->push_back(0xff);
	out->push_back(M_EOI);
	out->push_back(0xff);
	out->push_back(M_EOI);
}

/* (t44.h) the SOP, then the stripes (mode 1's, or the SLC layers of
   modes 2 and 3) drawn into CIELAB, the rest skipped, until EOP */
s16 t44_decode(const unsigned char *data, size_t len, u32 max_rows, T44Image *img, bool bw,
	       T44Shared *doc)
{
	*img = T44Image();
	if (len < 4 || data[0] != 0xff || data[1] != M_SOI || data[2] != 0xff || data[3] != APP13)
		return -1;
	/* the SOP */
	size_t sl, p;
	if (!seg_head(data, len, 2, &sl, &p) || memcmp(data + 6, "MRC", 3) != 0 ||
	    data[9] != ID_SOP)
		return -1;
	size_t end = 2 + 2 + sl;
	if (p + 2 > end)
		return -1;
	const s16 mode = data[p + 1];
	if (mode < 1 || mode > 4)
		return -1;
	p += 2;
	u32 mask_coders, image_coders;
	if (!coders(data, end, &p, &mask_coders) || !coders(data, end, &p, &image_coders) || p + 6 > end)
		return -1;
	const s16 res = (s16)get16(data + p);
	const u32 width = get32(data + p + 2);
	if (res <= 0 || width == 0 || width > MAX_WIDTH)
		return -1;

	img->width = width;
	img->dpi = res;
	std::vector<unsigned char> lab;     /* the page so far */
	bool early = true;
	u32 rows = 0;
	PageColour pc;
	oms_in(data, len, end, &pc);
	if (mode == 1)
		decode_mode1(data, len, end, width, res, mask_coders, image_coders, max_rows, bw, pc,
			     &lab, &rows, &early);
	else
		decode_slc(data, len, end, width, res, max_rows, bw, pc, doc, &lab, &rows, &early);
	if (!rows)
		return early ? -1 : 0;
	img->height = rows;
	size_t n = (size_t)width * rows;
	bool grey = true;
	for (size_t i = 0; i < n && grey; i++)
		grey = lab[i * 3 + 1] == 0x80 && lab[i * 3 + 2] == 0x60;
	if (grey) {
		std::vector<unsigned char> l(n);
		for (size_t i = 0; i < n; i++)
			l[i] = lab[i * 3];
		img->comps = 1;
		img->pix.resize(n);
		t42_l_to_grey(l.data(), img->pix.data(), n);
	} else {
		img->comps = 3;
		img->pix.resize(n * 3);
		t42_lab_to_rgb(lab.data(), img->pix.data(), n);
	}
	return early ? 1 : 0;
}

} // namespace dsp
