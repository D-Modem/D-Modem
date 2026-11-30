/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    t44.h - ITU-T T.44 mixed raster content (MRC), modes 1 to 4, for
 *            T.4 Annex H: a colour or grey page in stripes of layers,
 *            a bi-level mask (the text's shapes, sharp) that picks
 *            between a background and a foreground image (each JPEG
 *            or T.43 at its own resolution, or one colour); in mode 3
 *            more pairs of a mask and an image over them; in mode 4
 *            (Annex B) JBIG2 masks, data that the stripes share, and
 *            T.45 images (a colour for each symbol of the mask)
 *
 */

#ifndef __T44_H__
#define __T44_H__

#include <cstddef>
#include <map>
#include <vector>

#include "dm_types.h"
#include "jpeg.h"

namespace dsp {

/* the mask's coders (T.44 Table 1) */
#define T44_MASK_MH     0x01
#define T44_MASK_MR     0x02
#define T44_MASK_MMR    0x04
#define T44_MASK_JBIG   0x08    /* T.85 */
#define T44_MASK_JBIG2  0x10    /* T.88 (mode 4) */
/* the image layers' (Table 2: bits 0 to 2 CIELAB, 3 to 5 YCC) */
#define T44_IMAGE_JPEG  0x01    /* T.42 */
#define T44_IMAGE_T43   0x02
#define T44_IMAGE_T45   0x04    /* T.45 run-length colour (mode 4) */
#define T44_IMAGE_JPEG_YCC 0x08 /* T.42 in ITU-YCC (sYCC) */
#define T44_IMAGE_T43_YCC  0x10
#define T44_IMAGE_T45_YCC  0x20

/* mode 4: the lossy and other JBIG2 coding of the masks
   (T44Options::jbig2) */
#define T44_JBIG2_MATCH    0x01 /* symbol matching (pattern matching
				   and substitution): lossy */
#define T44_JBIG2_REFINE   0x02 /* symbol matching, and each symbol
				   instance refined to its exact bitmap:
				   lossless (not in T.89 profiles 1 to 3) */
#define T44_JBIG2_HALFTONE 0x04 /* the dithered areas of a stripe as
				   halftone regions */

/* an image: comps (3 sRGB, 1 grey) 8 bit samples a pel, a row after
   another */
struct T44Image {
	u32 width = 0, height = 0;
	s16 comps = 0;
	s16 dpi = 200;                  /* the mask's resolution */
	std::vector<unsigned char> pix;
};

/* how a page is coded */
struct T44Options {
	s16 mask_coder = T44_MASK_JBIG; /* T44_MASK_JBIG or T44_MASK_MH
					   (mode 4: T44_MASK_JBIG2 always) */
	u32 stripe = 256;               /* lines in a stripe (T.4 H.5.3's
					   most without DIS bit 95) */
	s16 image_dpi = 100;            /* the background and foreground
					   images' with text over them (the
					   mask's or a half of it) */
	s16 quality = 75;               /* their JPEG's */
	s16 mode = 1;                   /* 1; 2 (each layer with its SLC,
					   Annex A); 3 (2, and text of a few
					   flat colours as a mask and a
					   colour each); 4 (2, the masks in
					   JBIG2 with a symbol dictionary
					   that the stripes share, and text
					   of flat colours as a T.45 colour
					   for each symbol, Annex B) */
	s16 bw = 0;                     /* 1: MRCbw (T.4 H.5.5): the mask
					   alone (a pel darker than the
					   middle grey), black on white;
					   no image layers */
	u32 shared_id = 1;              /* mode 4: the ID of the shared
					   dictionary (B.6.4.1); a document
					   gives each page its own */
	bool ycc = false;               /* the image layers and their base
					   colours in ITU-YCC (Table 2 bits
					   3 and 5, T.30 DIS bit 119), else
					   in CIELAB (bits 0 and 2) */
	T42Gamut gamut;                 /* CIELAB: the gamut of the JPEG
					   image layers (G3FAX1) and of the
					   base colours (OMSgl, 9.2.2.1) */
	u32 illuminant = T42_D50;       /* ... their illuminant (G3FAX2,
					   OMSi, 9.2.2.2) */
	u32 jbig2 = 0;                  /* mode 4: T44_JBIG2_* (0: lossless
					   symbol coding only) */
	s32 jbig2_match = 0;            /* ... the limit of a symbol match,
					   in pels a 1000 pels (0: 60) */
};

/* mode 4's shared data (T.44 B.4): each set by its ID, with its scope
   (Table B.2: 0 global, 1 page, 2 stripe, 3 layer).  A decoder that is
   given one keeps the global data in it from one page to the next */
struct T44Shared {
	struct Item {
		std::vector<unsigned char> data;
		unsigned char scope = 1;
	};
	std::map<u32, Item> items;

	/* all the shared data forgotten (the end of the document) */
	void clear()
	{
		items.clear();
	}
};

/* the page whose stripes have a mask: text or lines over the rest */
bool t44_worth(const T44Image &img);

/* the page (at img.dpi, its width the mask's) as MRC in opt.mode: SOP,
   its stripes (mode 1: SOSt, the mask, background, foreground; modes
   2 and up: SOSt, then an SLC, EOH and the coded data for each layer;
   mode 4: an SDMc before the stripes, and an SDMd, JB2e or CLIe
   between a layer's SLC and EOH), EOP.  With opt.ycc, the image
   layers are in YCC; mode 1 with no coded image layer is in CIELAB
   (the SOP then has no image coder that tells YCC) */
void t44_encode(const T44Image &img, const T44Options &opt, std::vector<unsigned char> *out);

/* an MRC page (modes 1 to 4; the coders of Tables 1 and 2, the image
   layers in CIELAB or YCC) to an image of at most max_rows lines: grey if all of it is,
   else sRGB.  0 when whole, 1 when it ended early (the stripes so far),
   -1 when it is none; bw (MRCbw, T.4 H.5.5): the odd (image) layers
   ignored, the masks' pels black and the rest white.  doc (if given):
   the shared data of the document's pages before, and after the page
   its global shared data (the page's other shared data forgotten) */
s16 t44_decode(const unsigned char *data, size_t len, u32 max_rows, T44Image *img,
	       bool bw = false, T44Shared *doc = nullptr);

} // namespace dsp

#endif /* __T44_H__ */
