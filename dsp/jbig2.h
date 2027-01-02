/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    jbig2.h - ITU-T T.88 (JBIG2) bi-level image coding: a decoder for
 *           all segment types, and an encoder for the T.89 fax
 *           profiles (symbol coding, Huffman or arithmetic; lossy
 *           symbol matching, refinement and halftone regions)
 *
 */

#ifndef __JBIG2_H__
#define __JBIG2_H__

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "dm_types.h"

namespace dsp {

/* the largest bitmap (in pels) that the decoder makes */
#define JBIG2_MAX_PELS  (64L * 1024 * 1024)

/* a bi-level image: one octet a pel, 0 (white) or 1 (black), a row after
   another */
struct Jbig2Bitmap {
	s32 w = 0, h = 0;
	std::vector<unsigned char> px;

	/* make the bitmap w by h pels, all of value v; -1 if it is too
	   large or the size is not valid */
	s16 init(s32 w_, s32 h_, unsigned char v);
	/* the pel at (x, y); 0 outside the bitmap */
	unsigned char at(s32 x, s32 y) const
	{
		if (x < 0 || y < 0 || x >= w || y >= h)
			return 0;
		return px[(size_t)y * w + x];
	}
};

/* the colour value of a pel that no coloured region drew (T.88
   Amendment 3: the background of a coloured region is transparent) */
#define JBIG2_NO_COLOUR 0xffffffffu

/* a symbol that a text region drew: the page position of the top left
   pel of its bitmap, the bitmap, and its colour (0xRRGGBB) if its text
   region is coloured (COLEXTFLAG 1), or JBIG2_NO_COLOUR */
struct Jbig2Instance {
	s32 x = 0, y = 0;
	std::shared_ptr<const Jbig2Bitmap> bm;
	u32 colour = JBIG2_NO_COLOUR;
};

/* a decoded page */
struct Jbig2Page {
	u32 number = 0;
	u32 xres = 0, yres = 0;         /* pels a metre, 0 if not known */
	s16 done = 0;                   /* its end of page segment came */
	s16 text_only = 1;              /* only text regions drew on it */
	Jbig2Bitmap bitmap;
	/* the symbol instances of its immediate text regions, in the order
	   that they were decoded (T.44 B.5.2 colour tags) */
	std::vector<Jbig2Instance> instances;
	/* the page flag "page might contain coloured segment" (7.4.8.5,
	   bit 7) */
	s16 coloured = 0;
	/* the colour (0xRRGGBB) of each pel that a coloured region (text or
	   generic, COLEXTFLAG 1) drew, a row after another; JBIG2_NO_COLOUR
	   for the other pels. Empty if no coloured region drew on the
	   page. */
	std::vector<u32> colour;
};

/* the page pg as RGB, 3 octets a pel, a row after another: the colour
   of each coloured pel, black for the other pels of value 1, white for
   the other pels of value 0 */
void jbig2_page_rgb(const Jbig2Page &pg, std::vector<unsigned char> *rgb);

/* the default colour set of T.88 Amendment 3 (CPDEFCOLS, Table 30):
   colour i (0 to 31) as 0xRRGGBB */
u32 jbig2_default_colour(u32 i);

struct Jbig2State;

/* a T.88 decoder. Each call to decode() gives it more data: a file (D.1
   or D.2 organisation, found by its ID string) or a string of segments
   (D.3, embedded). Segments that a call decodes stay known to the next
   calls, so shared data (T.44 SDMc) can come first. */
class Jbig2Decoder {
public:
	Jbig2Decoder();
	~Jbig2Decoder();
	/* decode len octets of data. Returns 0 if all the segments in it
	   decoded, -1 for data that is not valid or not complete. Pages
	   decoded so far stay in pages. */
	s16 decode(const unsigned char *data, size_t len);
	std::vector<Jbig2Page> pages;
	/* the pels that the next segments can still make (their bitmaps,
	   the pages and what the symbols draw): a limit to the memory and
	   the time that a few octets can take.  decode() returns -1 when it
	   is used up */
	s64 budget = 16 * (s64)JBIG2_MAX_PELS;

private:
	std::unique_ptr<Jbig2State> st;
};

/* a symbol dictionary that pages share (T.44 SDMc): its symbols in
   dictionary order (by height, then by width), and its segment number */
struct Jbig2Dict {
	std::vector<std::shared_ptr<Jbig2Bitmap>> syms;
	u32 segment = 0;
};

/* a rectangle of the page, in pels */
struct Jbig2Area {
	s32 x = 0, y = 0, w = 0, h = 0;
};

/* encoder options */
struct Jbig2EncOptions {
	/* 1: Huffman coding and MMR (T.89 profiles 1 and 2); 0: arithmetic
	   coding (T.89 profile 3) */
	s16 huffman = 0;
	/* 1: symbol coding (a symbol dictionary and text regions); 0: one
	   generic region a stripe */
	s16 text = 1;
	/* 1: the file header of D.4 (sequential organisation) before the
	   segments, and an end of file segment after them; 0: the segments
	   only (D.3, embedded) */
	s16 file = 1;
	u32 xres = 0, yres = 0;         /* pels a metre, 0 if not known */
	/* the rows of a stripe (T.89 requires 2 or more stripes a page);
	   0: half of the page height */
	s32 stripe = 0;
	/* if not NULL: a dictionary that the decoder has (from
	   jbig2_encode_dict()). The text regions use its symbols, the
	   page's own dictionary has the others, and the segment numbers
	   start after its segment. */
	const Jbig2Dict *dict = nullptr;
	/* 1: lossy symbol coding (pattern matching and substitution).
	   Symbols that are almost the same (refer to match) are one
	   dictionary symbol, and each text region draws that symbol in the
	   place of the symbols that it replaces. Only with text 1. */
	s16 lossy = 0;
	/* the largest difference between two symbols that match, in pels a
	   1000 pels of the symbol. Each pel that is different counts 1,
	   and 1 more for each of its 8 neighbours that is different too.
	   0: the default (60). */
	s32 match = 0;
	/* refinement (T.89 profiles 4 and 5), with symbol matching as for
	   lossy. The page is then lossless.
	   0: no refinement.
	   1: the text regions refine each symbol instance that is not the
	      same as its dictionary symbol.
	   2: each stripe is an intermediate text region (lossy), then a
	      generic refinement region changes it to the exact stripe. The
	      instances of these intermediate regions are not in
	      instances. */
	s16 refine = 0;
	/* 1: find the halftone (dithered) areas of the page and code each
	   one as a halftone region; 0: only the areas in halftone_areas */
	s16 halftone = 0;
	/* the halftone areas to use. If not empty, the encoder does not
	   find areas. Each area is coded with cells of cell by cell pels
	   from its top left pel. The area is lossless if it has 256
	   different cells or fewer. If not, each cell becomes a gray level
	   (its count of black pels) and an ordered dither pattern of that
	   level. */
	std::vector<Jbig2Area> halftone_areas;
	/* the halftone cell size in pels, 2 to 16; 0: 4 */
	s32 cell = 0;
	/* 1: the generic regions that have arithmetic coding use the
	   extended template (GBTEMPLATE 0, EXTTEMPLATE 1, T.88 Amendment 2)
	   with the nominal AT pels of Table 5; 0: GBTEMPLATE 2 */
	s16 ext_template = 0;
	/* if not NULL: the colour (0xRRGGBB) of each pel of the page, a row
	   after another (only the colour of the pels of value 1 has an
	   effect). The page is then coloured (T.88 Amendment 3): each text
	   region and each generic region has COLEXTFLAG 1. A part of one
	   colour is a symbol instance of that colour. The pels of parts of
	   more than one colour go in generic regions, one for each colour
	   in each stripe. Colours that are not in the default colour set go
	   in a colour palette segment. At most 224 such colours, refine 0
	   or 1, and no halftone regions. */
	const std::vector<u32> *colour = nullptr;
};

/* find the halftone (dithered) areas of bm, on a grid of cell pels
   (2 to 16): areas gets them. Text and line art are not halftone. */
void jbig2_find_halftone(const Jbig2Bitmap &bm, s32 cell,
			 std::vector<Jbig2Area> *areas);

/* encode bm as one page. Returns 0, or -1 if bm cannot be encoded. If
   instances is not NULL, it gets the symbol instances that the text
   regions draw, in the order that a decoder finds them. */
s16 jbig2_encode(const Jbig2Bitmap &bm, const Jbig2EncOptions &opt,
		 std::vector<unsigned char> *out,
		 std::vector<Jbig2Instance> *instances = nullptr);

/* make a dictionary of the symbols (connected parts, as jbig2_encode()
   finds them) that are in two or more of pages: dict gets them, out its
   symbol dictionary segment (number 0, of no page; empty if there are
   no such symbols). Returns 0, or -1. */
s16 jbig2_encode_dict(const std::vector<const Jbig2Bitmap *> &pages,
		      s16 huffman, Jbig2Dict *dict, std::vector<unsigned char> *out);

/* decode the JBIG2 data in (a file of D.4, or the segments of D.3) and
   code it again: the same segments, with the same parameters and the
   same coding decisions (values, symbol bitmaps, region bitmaps), coded
   by the coders of the encoder. out gets the new data. If the coders
   make the same octets as the coders that made in, out is the same as
   in. *recoded (if not NULL) gets the number of segments with coded
   data. Returns 0, or -1 if in does not decode (or has a segment of
   unknown length). */
s16 jbig2_recode(const unsigned char *in, size_t len,
		 std::vector<unsigned char> *out, u32 *recoded = nullptr);

/*
 *    parts of the coder, for the tests
 */

/* the MQ coder (T.88 Annex E): decisions with one context each, from the
   context index cx (0 to ncx - 1). Encode: d[i] in context cx[i], and
   the marker octet 0xAC after the data (as in the test sequence of
   H.2); decode: n decisions in context cx[i]. */
void jbig2_mq_encode(const unsigned char *d, const u32 *cx, size_t n,
		     u32 ncx, std::vector<unsigned char> *out);
void jbig2_mq_decode(const unsigned char *data, size_t len, const u32 *cx,
		     size_t n, u32 ncx, std::vector<unsigned char> *d);

/* standard Huffman table B.table (1 to 15): the code of value (or of
   OOB if oob is 1) as a string of '0' and '1', with its range bits;
   empty if the table does not code it */
std::string jbig2_std_code(s16 table, s32 value, s16 oob);
/* decode one value of standard table B.table from bits (a string of '0'
   and '1'). Returns 0, 1 for OOB, or -1. */
s16 jbig2_std_decode(s16 table, const std::string &bits, s32 *value);
/* a symbol ID Huffman table (T.88 7.4.3.1.7): decode the code lengths
   of nsyms symbols from len octets; encode lens. decode returns the
   octets read, or -1. */
long jbig2_symcodes_decode(const unsigned char *d, size_t len, u32 nsyms,
			   std::vector<unsigned char> *lens);
void jbig2_symcodes_encode(const std::vector<unsigned char> &lens,
			   std::vector<unsigned char> *out);

} // namespace dsp

#endif /* __JBIG2_H__ */
