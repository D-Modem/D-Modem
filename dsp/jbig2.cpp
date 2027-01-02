/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    jbig2.cpp - ITU-T T.88 (JBIG2) bi-level image coding
 *
 *    The decoder follows the decoding procedures of T.88 clauses 6 to 8
 *    and Annexes A to E: generic (MMR and arithmetic, with TPGD and the
 *    skip mask), generic refinement (with TPGR), text and symbol
 *    dictionary (Huffman and arithmetic, with refinement and
 *    aggregation), pattern dictionary and halftone (gray-scale bitplanes)
 *    regions, custom Huffman tables, page composition, striped pages of
 *    unknown height, and the three organisations of Annex D.
 *
 *    The encoder makes the segments of the T.89 fax profiles: one symbol
 *    dictionary of the connected parts of the page and a text region a
 *    stripe (or a generic region a stripe), Huffman (profiles 1, 2) or
 *    arithmetic (profile 3) coded, with two stripes or more a page.
 *    As options: lossy symbol coding (symbols that are almost the same
 *    are one symbol), refinement (in the text regions, or a generic
 *    refinement region a stripe) and halftone regions (with a pattern
 *    dictionary) for the dithered areas of the page.
 *
 *    Both also have the amendments of the 2018 edition: the extended
 *    generic template (Amendment 2) and the colour extension (Amendment
 *    3: colour palette segments, and coloured text and generic
 *    regions).
 *
 *    The conformance streams of Annex K come from a sample encoder that
 *    does not follow the Recommendation. A segment that does not decode
 *    as the Recommendation tells is decoded again as the sample decoder
 *    decodes it (refer to dict_decode(), text_decode() and
 *    docs/standards/t88-details.md).
 *
 *    jbig2_recode() decodes each segment, keeps its coding decisions
 *    on a tape (struct Tape), and codes them again with the coders of
 *    the encoder. All 10 conformance streams recode to the same octets.
 *
 */

#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>

#include "jbig2.h"
#include "reinit.h"
#include "t4.h"
#include "t45.h"

namespace dsp {

/* segment types (T.88 7.3) */
enum {
	SEG_SYMBOL_DICT = 0,
	SEG_TEXT_INTERMEDIATE = 4, SEG_TEXT = 6, SEG_TEXT_LOSSLESS = 7,
	SEG_PATTERN_DICT = 16,
	SEG_HALFTONE_INTERMEDIATE = 20, SEG_HALFTONE = 22,
	SEG_HALFTONE_LOSSLESS = 23,
	SEG_GENERIC_INTERMEDIATE = 36, SEG_GENERIC = 38,
	SEG_GENERIC_LOSSLESS = 39,
	SEG_REFINE_INTERMEDIATE = 40, SEG_REFINE = 42,
	SEG_REFINE_LOSSLESS = 43,
	SEG_PAGE_INFO = 48, SEG_END_OF_PAGE = 49, SEG_END_OF_STRIPE = 50,
	SEG_END_OF_FILE = 51, SEG_PROFILES = 52, SEG_TABLES = 53,
	SEG_COLOUR_PALETTE = 54, SEG_EXTENSION = 62,
};

/* combination operators (7.4.1.5) */
enum { OP_OR, OP_AND, OP_XOR, OP_XNOR, OP_REPLACE };

/* the file header ID string (D.4.1) */
static const unsigned char file_id[8] = {
	0x97, 0x4a, 0x42, 0x32, 0x0d, 0x0a, 0x1a, 0x0a
};

/* the largest counts that the decoder accepts (against data that is not
   valid) */
#define MAX_SYMBOLS     (1L << 20)
#define MAX_INSTANCES   (1L << 22)
#define MAX_SYMCODELEN  24


/*
 *    bitmaps
 */

/* make the bitmap w_ by h_ pels of value v; see jbig2.h */
s16 Jbig2Bitmap::init(s32 w_, s32 h_, unsigned char v)
{
	if (w_ < 0 || h_ < 0 || (s64)w_ * h_ > JBIG2_MAX_PELS) {
		w = h = 0;
		px.clear();
		return -1;
	}
	if (!alloc_zeroed(px, (size_t)w_ * h_)) {
		w = h = 0;
		return -1;
	}
	if (v && !px.empty())
		memset(px.data(), 1, px.size());
	w = w_;
	h = h_;
	return 0;
}

/* a pel combined with another by operator op */
static unsigned char combine(unsigned char dst, unsigned char src, s16 op)
{
	switch (op) {
	case OP_OR:
		return dst | src;
	case OP_AND:
		return dst & src;
	case OP_XOR:
		return dst ^ src;
	case OP_XNOR:
		return !(dst ^ src);
	default:
		return src;
	}
}

/* draw src into dst with its top left pel at (x, y), each pel combined
   by operator op; the parts outside dst are not drawn. Returns the number
   of pels drawn. */
static s64 compose(Jbig2Bitmap *dst, const Jbig2Bitmap &src, s32 x, s32 y,
		   s16 op)
{
	s64 x0 = std::max<s64>(0, x), y0 = std::max<s64>(0, y);
	s64 x1 = std::min<s64>(dst->w, (s64)x + src.w);
	s64 y1 = std::min<s64>(dst->h, (s64)y + src.h);
	s64 i, j;
	if (x0 >= x1 || y0 >= y1)
		return 0;
	for (j = y0; j < y1; j++) {
		unsigned char *d = dst->px.data() + (size_t)j * dst->w + x0;
		const unsigned char *s = src.px.data() + (size_t)(j - y) * src.w +
					 (size_t)(x0 - x);
		if (op == OP_OR)
			for (i = 0; i < x1 - x0; i++)
				d[i] |= s[i];
		else
			for (i = 0; i < x1 - x0; i++)
				d[i] = combine(d[i], s[i], op);
	}
	return (x1 - x0) * (y1 - y0);
}

/* the part of src that is w by h pels from (x, y); pels outside src are
   0 */
static void crop(const Jbig2Bitmap &src, s32 x, s32 y, s32 w, s32 h,
		 Jbig2Bitmap *out)
{
	s32 i, j;
	if (out->init(w, h, 0) < 0)
		return;
	for (j = 0; j < h; j++)
		for (i = 0; i < w; i++)
			out->px[(size_t)j * w + i] = src.at(x + i, y + j);
}

/* packed rows (MSB first, T4_STRIDE(w) octets a row) to one octet a
   pel */
static void unpack(const unsigned char *bits, s32 w, s32 h, Jbig2Bitmap *bm)
{
	size_t stride = T4_STRIDE(w);
	s32 x, y;
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++)
			bm->px[(size_t)y * w + x] =
				(bits[stride * y + (x >> 3)] >> (7 - (x & 7))) & 1;
}

/* one octet a pel to packed rows (MSB first) */
static void pack(const Jbig2Bitmap &bm, std::vector<unsigned char> *bits)
{
	size_t stride = T4_STRIDE(bm.w);
	s32 x, y;
	bits->assign(stride * bm.h, 0);
	for (y = 0; y < bm.h; y++)
		for (x = 0; x < bm.w; x++)
			if (bm.px[(size_t)y * bm.w + x])
				(*bits)[stride * y + (x >> 3)] |= 0x80 >> (x & 7);
}

/* the 32 bit number (MSB first) at p */
static u32 be32(const unsigned char *p)
{
	return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

/* the 16 bit number (MSB first) at p */
static u16 be16(const unsigned char *p)
{
	return (u16)(p[0] << 8 | p[1]);
}

/* append a 32 bit number, MSB first */
static void put32(std::vector<unsigned char> *o, u32 v)
{
	o->push_back(v >> 24);
	o->push_back(v >> 16);
	o->push_back(v >> 8);
	o->push_back(v);
}

/* append a 16 bit number, MSB first */
static void put16(std::vector<unsigned char> *o, u16 v)
{
	o->push_back(v >> 8);
	o->push_back(v);
}

/* the smallest n with (1 << n) >= v (T.88 "ceiling of log2") */
static u32 log2up(u64 v)
{
	u32 n = 0;
	while (((u64)1 << n) < v)
		n++;
	return n;
}


/*
 *    the MQ arithmetic coder (Annex E)
 */

/* one row of Table E.1 */
struct QeRow {
	u16 qe;
	unsigned char nmps, nlps, sw;
};

static const QeRow qe_table[47] = {
	{0x5601, 1, 1, 1}, {0x3401, 2, 6, 0}, {0x1801, 3, 9, 0},
	{0x0ac1, 4, 12, 0}, {0x0521, 5, 29, 0}, {0x0221, 38, 33, 0},
	{0x5601, 7, 6, 1}, {0x5401, 8, 14, 0}, {0x4801, 9, 14, 0},
	{0x3801, 10, 14, 0}, {0x3001, 11, 17, 0}, {0x2401, 12, 18, 0},
	{0x1c01, 13, 20, 0}, {0x1601, 29, 21, 0}, {0x5601, 15, 14, 1},
	{0x5401, 16, 14, 0}, {0x5101, 17, 15, 0}, {0x4801, 18, 16, 0},
	{0x3801, 19, 17, 0}, {0x3401, 20, 18, 0}, {0x3001, 21, 19, 0},
	{0x2801, 22, 19, 0}, {0x2401, 23, 20, 0}, {0x2201, 24, 21, 0},
	{0x1c01, 25, 22, 0}, {0x1801, 26, 23, 0}, {0x1601, 27, 24, 0},
	{0x1401, 28, 25, 0}, {0x1201, 29, 26, 0}, {0x1101, 30, 27, 0},
	{0x0ac1, 31, 28, 0}, {0x09c1, 32, 29, 0}, {0x08a1, 33, 30, 0},
	{0x0521, 34, 31, 0}, {0x0441, 35, 32, 0}, {0x02a1, 36, 33, 0},
	{0x0221, 37, 34, 0}, {0x0141, 38, 35, 0}, {0x0111, 39, 36, 0},
	{0x0085, 40, 37, 0}, {0x0049, 41, 38, 0}, {0x0025, 42, 39, 0},
	{0x0015, 43, 40, 0}, {0x0009, 44, 41, 0}, {0x0005, 45, 42, 0},
	{0x0001, 45, 43, 0}, {0x5601, 46, 46, 0},
};

/* a context's state: the index I(CX) in bits 0-6, MPS(CX) in bit 7 */
typedef unsigned char MqCx;

/* the most octets that the decoder can read at a marker or past the
   end of its data.  A valid coded segment needs only a few of them
   (the decoder reads at most some octets more than the encoder wrote
   before its FLUSH).  Data that needs many more is not valid, and its
   decoding stops: data of a few octets can otherwise make the decoder
   decode the largest region from octets that are not there. */
#define MQ_PAST_MAX 64

/* the decoder (E.3, software conventions) */
struct MqDec {
	const unsigned char *d = nullptr;
	size_t len = 0, pos = 0;
	u32 c = 0, a = 0;
	s32 ct = 0;
	u32 past = 0;                   /* octets read at a marker */

	/* octet i of the data; 0xFF past its end (as a marker) */
	unsigned char byte(size_t i) const
	{
		return i < len ? d[i] : 0xff;
	}

	/* INITDEC (E.3.5) */
	void init(const unsigned char *d_, size_t len_)
	{
		d = d_;
		len = len_;
		pos = 0;
		past = 0;
		c = (u32)(byte(0) ^ 0xff) << 16;
		bytein();
		c <<= 7;
		ct -= 7;
		a = 0x8000;
	}

	/* BYTEIN (E.3.4): the next octet into C, with the 0xFF bit
	   stuffing and markers */
	void bytein()
	{
		if (byte(pos) == 0xff) {
			if (byte(pos + 1) > 0x8f) {
				/* a marker: 1 bits, which add 0 to the
				   inverted C of this decoder (Figure E.19).
				   (Not 0xFF00, as the decoder of T.800 adds:
				   then the last decisions can be wrong.) */
				if (past < 0xffffffffu)
					past++;
				ct = 8;
			} else {
				pos++;
				c += 0xfe00 - ((u32)byte(pos) << 9);
				ct = 7;
			}
		} else {
			pos++;
			c += 0xff00 - ((u32)byte(pos) << 8);
			ct = 8;
		}
	}

	/* 1 if the decoder read more than MQ_PAST_MAX octets at a marker
	   or past the end of its data: the data is not valid */
	s16 overrun() const
	{
		return past > MQ_PAST_MAX;
	}

	/* RENORMD (E.3.3) */
	void renorm()
	{
		do {
			if (ct == 0)
				bytein();
			a <<= 1;
			c <<= 1;
			ct--;
		} while (!(a & 0x8000));
	}

	/* DECODE (E.3.2): one decision in context cx */
	s16 decode(MqCx *cx)
	{
		const QeRow &q = qe_table[*cx & 0x7f];
		s16 mps = *cx >> 7, dv;
		a -= q.qe;
		if ((c >> 16) < a) {
			if (a & 0x8000)
				return mps;
			/* MPS_EXCHANGE */
			if (a < q.qe) {
				dv = !mps;
				if (q.sw)
					mps = !mps;
				*cx = (MqCx)(mps << 7 | q.nlps);
			} else {
				dv = mps;
				*cx = (MqCx)(mps << 7 | q.nmps);
			}
		} else {
			c -= a << 16;
			/* LPS_EXCHANGE */
			if (a < q.qe) {
				a = q.qe;
				dv = mps;
				*cx = (MqCx)(mps << 7 | q.nmps);
			} else {
				a = q.qe;
				dv = !mps;
				if (q.sw)
					mps = !mps;
				*cx = (MqCx)(mps << 7 | q.nlps);
			}
		}
		renorm();
		return dv;
	}
};

/* the encoder (E.2) */
struct MqEnc {
	/* out[0] is the octet before the first one (BPST - 1); B is the
	   last octet of out */
	std::vector<unsigned char> out;
	u32 c = 0, a = 0;
	s32 ct = 0;

	/* INITENC (E.2.8) */
	void init()
	{
		out.assign(1, 0);
		a = 0x8000;
		c = 0;
		ct = 12;
	}

	/* BYTEOUT (E.2.7) */
	void byteout()
	{
		unsigned char &b = out.back();
		if (b == 0xff) {
			out.push_back((unsigned char)(c >> 20));
			c &= 0xfffff;
			ct = 7;
		} else if (c < 0x8000000) {
			out.push_back((unsigned char)(c >> 19));
			c &= 0x7ffff;
			ct = 8;
		} else {
			b++;
			if (b == 0xff) {
				c &= 0x7ffffff;
				out.push_back((unsigned char)(c >> 20));
				c &= 0xfffff;
				ct = 7;
			} else {
				out.push_back((unsigned char)(c >> 19));
				c &= 0x7ffff;
				ct = 8;
			}
		}
	}

	/* RENORME (E.2.6) */
	void renorm()
	{
		do {
			a <<= 1;
			c <<= 1;
			ct--;
			if (ct == 0)
				byteout();
		} while (!(a & 0x8000));
	}

	/* ENCODE (E.2.2): decision dv in context cx */
	void encode(s16 dv, MqCx *cx)
	{
		const QeRow &q = qe_table[*cx & 0x7f];
		s16 mps = *cx >> 7;
		a -= q.qe;
		if (dv == mps) {
			/* CODEMPS */
			if (!(a & 0x8000)) {
				if (a < q.qe)
					a = q.qe;
				else
					c += q.qe;
				*cx = (MqCx)(mps << 7 | q.nmps);
				renorm();
			} else {
				c += q.qe;
			}
		} else {
			/* CODELPS */
			if (a < q.qe)
				c += q.qe;
			else
				a = q.qe;
			if (q.sw)
				mps = !mps;
			*cx = (MqCx)(mps << 7 | q.nlps);
			renorm();
		}
	}

	/* FLUSH (E.2.9): append the coded data to o. The data ends with
	   0xFF. If marker is 1, the marker octet 0xAC follows it (as in
	   the test sequence of H.2). The T.88 sample software (Annex K)
	   writes no marker octet, and a segment does not need one,
	   because its data length is known. */
	void flush(std::vector<unsigned char> *o, s16 marker = 0)
	{
		u32 tempc = c + a;
		c |= 0xffff;
		if (c >= tempc)
			c -= 0x8000;
		c <<= ct;
		byteout();
		c <<= ct;
		byteout();
		if (out.back() != 0xff)
			out.push_back(0xff);
		if (marker)
			out.push_back(0xac);
		o->insert(o->end(), out.begin() + 1, out.end());
	}
};

/* encode decisions for the tests; see jbig2.h */
void jbig2_mq_encode(const unsigned char *d, const u32 *cx, size_t n,
		     u32 ncx, std::vector<unsigned char> *out)
{
	std::vector<MqCx> st(ncx, 0);
	MqEnc e;
	size_t i;
	out->clear();
	e.init();
	for (i = 0; i < n; i++)
		e.encode(d[i], &st[cx[i] % ncx]);
	e.flush(out, 1);
}

/* decode decisions for the tests; see jbig2.h */
void jbig2_mq_decode(const unsigned char *data, size_t len, const u32 *cx,
		     size_t n, u32 ncx, std::vector<unsigned char> *d)
{
	std::vector<MqCx> st(ncx, 0);
	MqDec m;
	size_t i;
	d->resize(n);
	m.init(data, len);
	for (i = 0; i < n; i++)
		(*d)[i] = (unsigned char)m.decode(&st[cx[i] % ncx]);
}


/*
 *    the tape of jbig2_recode(): the coding decisions of a segment, as
 *    the decoder reads them (defined with the encoder)
 */

struct Tape;
struct HuffTable;
/* the kinds of tape events */
enum {
	TAPE_INT,       /* an IAx value (or OOB) */
	TAPE_IAID,      /* an IAID value */
	TAPE_GEN,       /* a generic region, arithmetic coding */
	TAPE_REF,       /* a refinement region */
	TAPE_HUFF,      /* a value (or OOB) of a Huffman table */
	TAPE_BITS,      /* bits that are not in a Huffman code */
	TAPE_ALIGN,     /* to the next octet boundary */
	TAPE_MMR,       /* an MMR coded bitmap */
	TAPE_RAW,       /* a bitmap that is not coded (BMSIZE 0) */
	TAPE_SUB,       /* the start of arithmetic data in Huffman data */
	TAPE_SUBEND     /* its end */
};
struct GenParams;
struct RefParams;
/* the tape of the segment that this thread decodes, or NULL */
static thread_local Tape *g_tape = nullptr;
static void tape_int(const void *ia, s32 v, s16 r);
static void tape_iaid(const void *cx, u32 len, u32 v);
static void tape_bits(u32 n, u32 v);
static void tape_align();
static void tape_huff(const HuffTable *t, s32 v, s16 r);
static void tape_gen(const std::vector<MqCx> *cx, const std::vector<MqCx> &cx0,
		     const GenParams &p, const Jbig2Bitmap &bm);
static void tape_ref(const std::vector<MqCx> *cx, const std::vector<MqCx> &cx0,
		     const RefParams &p, const Jbig2Bitmap &bm);
static void tape_mmr(const Jbig2Bitmap &bm, size_t used);
static void tape_raw(const Jbig2Bitmap &bm);
static void tape_mark(unsigned char kind);
static void tape_size();
static s16 tape_first(const void *cx);
static s16 tape_on();

/*
 *    integer arithmetic coding (Annex A)
 */

/* the contexts of one IAx procedure */
struct IaCx {
	MqCx cx[512];
	/* all the contexts at their start state (index 0, MPS 0) */
	IaCx() { memset(cx, 0, sizeof(cx)); }
};

/* one bit of an IAx value in the context that PREV gives, and PREV
   updated (A.2) */
static s16 ia_bit(MqDec *m, IaCx *ia, u32 *prev)
{
	s16 b = m->decode(&ia->cx[*prev]);
	*prev = *prev < 256 ? (*prev << 1 | b)
			    : (((*prev << 1 | b) & 511) | 256);
	return b;
}

/* decode an IAx value (A.2) into *v, without the tape. Returns 0, 1
   for OOB, or -1 for a value that does not fit in 32 bits. */
static s16 ia_decode_raw(MqDec *m, IaCx *ia, s32 *v)
{
	u32 prev = 1;
	s16 s, n, k;
	u64 off, val = 0;
	s = ia_bit(m, ia, &prev);
	if (!ia_bit(m, ia, &prev)) {
		n = 2;
		off = 0;
	} else if (!ia_bit(m, ia, &prev)) {
		n = 4;
		off = 4;
	} else if (!ia_bit(m, ia, &prev)) {
		n = 6;
		off = 20;
	} else if (!ia_bit(m, ia, &prev)) {
		n = 8;
		off = 84;
	} else if (!ia_bit(m, ia, &prev)) {
		n = 12;
		off = 340;
	} else {
		n = 32;
		off = 4436;
	}
	for (k = 0; k < n; k++)
		val = val << 1 | ia_bit(m, ia, &prev);
	val += off;
	if (s && val == 0)
		return 1;
	if (val > 0x7fffffff)
		return -1;
	*v = s ? -(s32)val : (s32)val;
	return 0;
}

/* decode an IAx value (A.2) into *v, and put it on the tape. Returns
   0, 1 for OOB, or -1 for a value that does not fit in 32 bits. */
static s16 ia_decode(MqDec *m, IaCx *ia, s32 *v)
{
	s16 r = ia_decode_raw(m, ia, v);
	if (tape_on())
		tape_int(ia, r == 0 ? *v : 0, r);
	return r;
}

/* encode one bit of an IAx value */
static void ia_put_bit(MqEnc *e, IaCx *ia, u32 *prev, s16 b)
{
	e->encode(b, &ia->cx[*prev]);
	*prev = *prev < 256 ? (*prev << 1 | b)
			    : (((*prev << 1 | b) & 511) | 256);
}

/* encode an IAx value v, or OOB if oob is 1 (A.2) */
static void ia_encode(MqEnc *e, IaCx *ia, s32 v, s16 oob)
{
	u32 prev = 1;
	s16 s = oob || v < 0, n, k, pre;
	u64 m = oob ? 0 : (v < 0 ? (u64)(-(s64)v) : (u64)v), off;
	if (m < 4) {
		pre = 0, n = 2, off = 0;
	} else if (m < 20) {
		pre = 1, n = 4, off = 4;
	} else if (m < 84) {
		pre = 2, n = 6, off = 20;
	} else if (m < 340) {
		pre = 3, n = 8, off = 84;
	} else if (m < 4436) {
		pre = 4, n = 12, off = 340;
	} else {
		pre = 5, n = 32, off = 4436;
	}
	ia_put_bit(e, ia, &prev, s);
	for (k = 0; k < pre; k++)
		ia_put_bit(e, ia, &prev, 1);
	if (pre < 5)
		ia_put_bit(e, ia, &prev, 0);
	m -= off;
	for (k = n - 1; k >= 0; k--)
		ia_put_bit(e, ia, &prev, (m >> k) & 1);
}

/* decode an IAID value of len bits (A.3) */
static u32 iaid_decode(MqDec *m, std::vector<MqCx> *cx, u32 len)
{
	u32 prev = 1, k;
	for (k = 0; k < len; k++)
		prev = prev << 1 | m->decode(&(*cx)[prev]);
	if (tape_on())
		tape_iaid(cx, len, prev - (1u << len));
	return prev - (1u << len);
}

/* encode an IAID value of len bits */
static void iaid_encode(MqEnc *e, std::vector<MqCx> *cx, u32 len, u32 v)
{
	u32 prev = 1;
	s32 k;
	for (k = (s32)len - 1; k >= 0; k--) {
		s16 b = (v >> k) & 1;
		e->encode(b, &(*cx)[prev]);
		prev = prev << 1 | b;
	}
}


/*
 *    bits read and written MSB first (the Huffman variants)
 */

struct BitIn {
	const unsigned char *d = nullptr;
	size_t len = 0;                 /* octets */
	size_t pos = 0;                 /* bits */

	/* the next bit, not put on the tape; -1 past the end */
	s16 raw_bit()
	{
		if (pos >= len * 8)
			return -1;
		s16 b = (d[pos >> 3] >> (7 - (pos & 7))) & 1;
		pos++;
		return b;
	}
	/* the next bit; -1 past the end */
	s16 bit()
	{
		s16 b = raw_bit();
		if (b >= 0 && tape_on())
			tape_bits(1, (u32)b);
		return b;
	}
	/* the next n bits (n up to 32) as a number; -1 in *ok past the
	   end */
	u32 bits(s16 n, s16 *ok)
	{
		u32 v = 0;
		s16 k = n;
		while (k-- > 0) {
			s16 b = raw_bit();
			if (b < 0) {
				*ok = -1;
				return 0;
			}
			v = v << 1 | b;
		}
		if (n > 0 && tape_on())
			tape_bits((u32)n, v);
		return v;
	}
	/* skip to the next octet boundary */
	void align()
	{
		pos = (pos + 7) & ~(size_t)7;
		if (tape_on())
			tape_align();
	}
	/* the octet that the next bit is in */
	size_t octet() const { return pos >> 3; }
};

struct BitOut {
	std::vector<unsigned char> buf;
	size_t n = 0;                   /* bits */

	/* the low len bits of v, the highest first */
	void put(u32 v, s16 len)
	{
		while (len-- > 0) {
			if ((n & 7) == 0)
				buf.push_back(0);
			if ((v >> len) & 1)
				buf.back() |= 0x80 >> (n & 7);
			n++;
		}
	}
	/* 0 bits to the next octet boundary */
	void align() { n = (n + 7) & ~(size_t)7; }
};


/*
 *    Huffman tables (Annex B)
 */

enum { LINE_NORMAL, LINE_LOWER, LINE_UPPER, LINE_OOB };

/* a table line: RANGELOW (for a lower range line, the value that
   HTOFFSET is taken away from), PREFLEN, RANGELEN and its kind */
struct HuffLine {
	s32 low;
	unsigned char plen, rlen, kind;
};

/* a table with its prefix codes (B.3) */
struct HuffTable {
	std::vector<HuffLine> lines;
	std::vector<u32> codes;
	/* for decoding: for each prefix length, the first code, the number
	   of codes and the index (in order) of the first of its lines */
	u32 first[33] = {0}, count[33] = {0}, start[33] = {0};
	std::vector<u32> order;         /* line indexes by length, then code */
	s16 oob = 0;

	s16 build();
	s16 decode(BitIn *in, s32 *v) const;
	s16 decode_raw(BitIn *in, s32 *v) const;
	void encode(BitOut *o, s32 v, s16 is_oob) const;
};

/* assign the prefix codes (B.3) and make the decoding tables. Returns 0,
   or -1 if the lengths are not valid. */
s16 HuffTable::build()
{
	u32 lencount[33] = {0}, firstcode[33] = {0};
	u32 lenmax = 0, curlen, i;
	codes.assign(lines.size(), 0);
	oob = 0;
	for (i = 0; i < lines.size(); i++) {
		if (lines[i].plen > 32)
			return -1;
		lencount[lines[i].plen]++;
		lenmax = std::max<u32>(lenmax, lines[i].plen);
		if (lines[i].kind == LINE_OOB)
			oob = 1;
	}
	lencount[0] = 0;
	order.clear();
	for (curlen = 1; curlen <= lenmax; curlen++) {
		u64 fc = ((u64)firstcode[curlen - 1] + lencount[curlen - 1]) * 2;
		u32 cur;
		if (fc + lencount[curlen] > ((u64)1 << curlen))
			return -1;      /* more codes than the length holds */
		firstcode[curlen] = (u32)fc;
		cur = firstcode[curlen];
		first[curlen] = cur;
		count[curlen] = lencount[curlen];
		start[curlen] = (u32)order.size();
		for (i = 0; i < lines.size(); i++)
			if (lines[i].plen == curlen) {
				codes[i] = cur++;
				order.push_back(i);
			}
	}
	return 0;
}

/* decode a value (B.4) into *v, and put it on the tape. Returns 0, 1
   for OOB, -1 for no code or the end of the data. */
s16 HuffTable::decode(BitIn *in, s32 *v) const
{
	s16 r = decode_raw(in, v);
	if (tape_on())
		tape_huff(this, r == 0 ? *v : 0, r);
	return r;
}

/* decode a value (B.4) into *v, without the tape. Returns 0, 1 for
   OOB, -1 for no code or the end of the data. */
s16 HuffTable::decode_raw(BitIn *in, s32 *v) const
{
	u32 code = 0, len;
	for (len = 1; len <= 32; len++) {
		s16 b = in->raw_bit();
		if (b < 0)
			return -1;
		code = code << 1 | b;
		if (count[len] && code >= first[len] &&
		    code - first[len] < count[len]) {
			const HuffLine &l = lines[order[start[len] + code - first[len]]];
			s64 off = 0;
			if (l.kind == LINE_OOB)
				return 1;
			for (u32 k = 0; k < l.rlen; k++) {
				s16 rb = in->raw_bit();
				if (rb < 0)
					return -1;
				off = off << 1 | rb;
			}
			off = l.kind == LINE_LOWER ? (s64)l.low - off
						   : (s64)l.low + off;
			if (off < INT32_MIN || off > INT32_MAX)
				return -1;
			*v = (s32)off;
			return 0;
		}
	}
	return -1;
}

/* encode value v (or OOB if is_oob is 1) with this table. The value
   must be one that the table codes. */
void HuffTable::encode(BitOut *o, s32 v, s16 is_oob) const
{
	size_t i;
	for (i = 0; i < lines.size(); i++) {
		const HuffLine &l = lines[i];
		if (!l.plen)
			continue;
		if (is_oob) {
			if (l.kind == LINE_OOB) {
				o->put(codes[i], l.plen);
				return;
			}
			continue;
		}
		if (l.kind == LINE_NORMAL && v >= l.low &&
		    (s64)v < (s64)l.low + ((s64)1 << l.rlen)) {
			o->put(codes[i], l.plen);
			o->put((u32)(v - l.low), l.rlen);
			return;
		}
		if (l.kind == LINE_UPPER && v >= l.low) {
			o->put(codes[i], l.plen);
			o->put((u32)((s64)v - l.low), 32);
			return;
		}
		if (l.kind == LINE_LOWER && v <= l.low) {
			o->put(codes[i], l.plen);
			o->put((u32)((s64)l.low - v), 32);
			return;
		}
	}
}

#define N(low, p, r)    {low, p, r, LINE_NORMAL}
#define L(low, p)       {low, p, 32, LINE_LOWER}
#define U(low, p)       {low, p, 32, LINE_UPPER}
#define O(p)            {0, p, 0, LINE_OOB}

/* the standard tables B.1 to B.15, their lines in the order that
   Annex B lists them */
static const HuffLine tab_b1[] = {
	N(0, 1, 4), N(16, 2, 8), N(272, 3, 16), U(65808, 3)
};
static const HuffLine tab_b2[] = {
	N(0, 1, 0), N(1, 2, 0), N(2, 3, 0), N(3, 4, 3), N(11, 5, 6),
	U(75, 6), O(6)
};
static const HuffLine tab_b3[] = {
	N(-256, 8, 8), N(0, 1, 0), N(1, 2, 0), N(2, 3, 0), N(3, 4, 3),
	N(11, 5, 6), L(-257, 8), U(75, 7), O(6)
};
static const HuffLine tab_b4[] = {
	N(1, 1, 0), N(2, 2, 0), N(3, 3, 0), N(4, 4, 3), N(12, 5, 6), U(76, 5)
};
static const HuffLine tab_b5[] = {
	N(-255, 7, 8), N(1, 1, 0), N(2, 2, 0), N(3, 3, 0), N(4, 4, 3),
	N(12, 5, 6), L(-256, 7), U(76, 6)
};
static const HuffLine tab_b6[] = {
	N(-2048, 5, 10), N(-1024, 4, 9), N(-512, 4, 8), N(-256, 4, 7),
	N(-128, 5, 6), N(-64, 5, 5), N(-32, 4, 5), N(0, 2, 7), N(128, 3, 7),
	N(256, 3, 8), N(512, 4, 9), N(1024, 4, 10), L(-2049, 6), U(2048, 6)
};
static const HuffLine tab_b7[] = {
	N(-1024, 4, 9), N(-512, 3, 8), N(-256, 4, 7), N(-128, 5, 6),
	N(-64, 5, 5), N(-32, 4, 5), N(0, 4, 5), N(32, 5, 5), N(64, 5, 6),
	N(128, 4, 7), N(256, 3, 8), N(512, 3, 9), N(1024, 3, 10),
	L(-1025, 5), U(2048, 5)
};
static const HuffLine tab_b8[] = {
	N(-15, 8, 3), N(-7, 9, 1), N(-5, 8, 1), N(-3, 9, 0), N(-2, 7, 0),
	N(-1, 4, 0), N(0, 2, 1), N(2, 5, 0), N(3, 6, 0), N(4, 3, 4),
	N(20, 6, 1), N(22, 4, 4), N(38, 4, 5), N(70, 5, 6), N(134, 5, 7),
	N(262, 6, 7), N(390, 7, 8), N(646, 6, 10), L(-16, 9), U(1670, 9),
	O(2)
};
static const HuffLine tab_b9[] = {
	N(-31, 8, 4), N(-15, 9, 2), N(-11, 8, 2), N(-7, 9, 1), N(-5, 7, 1),
	N(-3, 4, 1), N(-1, 3, 1), N(1, 3, 1), N(3, 5, 1), N(5, 6, 1),
	N(7, 3, 5), N(39, 6, 2), N(43, 4, 5), N(75, 4, 6), N(139, 5, 7),
	N(267, 5, 8), N(523, 6, 8), N(779, 7, 9), N(1291, 6, 11),
	L(-32, 9), U(3339, 9), O(2)
};
static const HuffLine tab_b10[] = {
	N(-21, 7, 4), N(-5, 8, 0), N(-4, 7, 0), N(-3, 5, 0), N(-2, 2, 2),
	N(2, 5, 0), N(3, 6, 0), N(4, 7, 0), N(5, 8, 0), N(6, 2, 6),
	N(70, 5, 5), N(102, 6, 5), N(134, 6, 6), N(198, 6, 7), N(326, 6, 8),
	N(582, 6, 9), N(1094, 6, 10), N(2118, 7, 11), L(-22, 8),
	U(4166, 8), O(2)
};
static const HuffLine tab_b11[] = {
	N(1, 1, 0), N(2, 2, 1), N(4, 4, 0), N(5, 4, 1), N(7, 5, 1),
	N(9, 5, 2), N(13, 6, 2), N(17, 7, 2), N(21, 7, 3), N(29, 7, 4),
	N(45, 7, 5), N(77, 7, 6), U(141, 7)
};
static const HuffLine tab_b12[] = {
	N(1, 1, 0), N(2, 2, 0), N(3, 3, 1), N(5, 5, 0), N(6, 5, 1),
	N(8, 6, 1), N(10, 7, 0), N(11, 7, 1), N(13, 7, 2), N(17, 7, 3),
	N(25, 7, 4), N(41, 8, 5), U(73, 8)
};
static const HuffLine tab_b13[] = {
	N(1, 1, 0), N(2, 3, 0), N(3, 4, 0), N(4, 5, 0), N(5, 4, 1),
	N(7, 3, 3), N(15, 6, 1), N(17, 6, 2), N(21, 6, 3), N(29, 6, 4),
	N(45, 6, 5), N(77, 7, 6), U(141, 7)
};
static const HuffLine tab_b14[] = {
	N(-2, 3, 0), N(-1, 3, 0), N(0, 1, 0), N(1, 3, 0), N(2, 3, 0)
};
static const HuffLine tab_b15[] = {
	N(-24, 7, 4), N(-8, 6, 2), N(-4, 5, 1), N(-2, 4, 0), N(-1, 3, 0),
	N(0, 1, 0), N(1, 3, 0), N(2, 4, 0), N(3, 5, 1), N(5, 6, 2),
	N(9, 7, 4), L(-25, 7), U(25, 7)
};

#undef N
#undef L
#undef U
#undef O

/* the standard tables, built once */
struct StdTables {
	HuffTable t[16];                /* t[1] is Table B.1 ... */

	/* build the 15 standard tables */
	StdTables()
	{
		static const struct {
			const HuffLine *l;
			size_t n;
		} src[16] = {
			{nullptr, 0},
#define T(x) {x, sizeof(x) / sizeof(x[0])}
			T(tab_b1), T(tab_b2), T(tab_b3), T(tab_b4), T(tab_b5),
			T(tab_b6), T(tab_b7), T(tab_b8), T(tab_b9), T(tab_b10),
			T(tab_b11), T(tab_b12), T(tab_b13), T(tab_b14), T(tab_b15),
#undef T
		};
		for (s16 i = 1; i < 16; i++) {
			t[i].lines.assign(src[i].l, src[i].l + src[i].n);
			t[i].build();
		}
	}
};

/* standard table B.n */
static const HuffTable *std_table(s16 n)
{
	static const StdTables tabs;
	return &tabs.t[n];
}

/* a code table segment (B.2) into t. Returns 0 or -1. */
static s16 table_parse(const unsigned char *d, size_t len, HuffTable *t)
{
	BitIn in;
	s16 ok = 0, htps, htrs;
	s32 low, high;
	s64 cur;
	if (len < 9)
		return -1;
	if (d[0] & 0x80)
		return -1;
	htps = ((d[0] >> 1) & 7) + 1;
	htrs = ((d[0] >> 4) & 7) + 1;
	low = (s32)be32(d + 1);
	high = (s32)be32(d + 5);
	if (low >= high)
		return -1;
	in.d = d + 9;
	in.len = len - 9;
	t->lines.clear();
	cur = low;
	while (cur < high) {
		HuffLine l;
		l.plen = (unsigned char)in.bits(htps, &ok);
		l.rlen = (unsigned char)in.bits(htrs, &ok);
		l.low = (s32)cur;
		l.kind = LINE_NORMAL;
		if (ok < 0 || l.rlen > 32 || t->lines.size() > 65536)
			return -1;
		t->lines.push_back(l);
		cur += (s64)1 << l.rlen;
	}
	HuffLine lo = {low == INT32_MIN ? low : low - 1, 0, 32, LINE_LOWER};
	lo.plen = (unsigned char)in.bits(htps, &ok);
	t->lines.push_back(lo);
	HuffLine hi = {high, 0, 32, LINE_UPPER};
	hi.plen = (unsigned char)in.bits(htps, &ok);
	t->lines.push_back(hi);
	if (d[0] & 1) {
		HuffLine o = {0, 0, 0, LINE_OOB};
		o.plen = (unsigned char)in.bits(htps, &ok);
		t->lines.push_back(o);
	}
	if (ok < 0)
		return -1;
	return t->build();
}

/* a table of equal-length codes of len bits for n symbols (6.5.8.2.3) */
static void fixed_codes(u32 n, u32 len, HuffTable *t)
{
	u32 i;
	t->lines.resize(n);
	for (i = 0; i < n; i++)
		t->lines[i] = {(s32)i, (unsigned char)len, 0, LINE_NORMAL};
	t->build();
}


/*
 *    generic region coding (6.2)
 */

/* the template pels in the order of the context bits (the first one is
   the most significant), with the AT pels (marked 127) taken from atx and
   aty in the order A1 to A4 (A1 to A12 for the extended template) */
struct Template {
	s16 dx[16], dy[16];
	s16 n;
};

/* the generic region template gbtemplate with its AT pels; with ext 1
   and template 0, the extended template of the 2018 edition (Figure
   3(b): 4 fixed pels and 12 AT pels) */
static void gen_template(s16 tmpl, s16 ext, const s16 *atx, const s16 *aty,
			 Template *t)
{
	static const s8 t0[16][2] = {
		{127, 3}, {-1, -2}, {0, -2}, {1, -2}, {127, 2}, {127, 1},
		{-2, -1}, {-1, -1}, {0, -1}, {1, -1}, {2, -1}, {127, 0},
		{-4, 0}, {-3, 0}, {-2, 0}, {-1, 0}
	};
	/* the extended template: each AT pel at the place of the pel of
	   t0 that is at its nominal location, so that the SLTP context of
	   TPGD is the same */
	static const s8 t0x[16][2] = {
		{127, 10}, {127, 3}, {127, 1}, {127, 4}, {127, 8}, {127, 11},
		{127, 2}, {-1, -1}, {0, -1}, {1, -1}, {127, 5}, {127, 9},
		{127, 7}, {127, 6}, {127, 0}, {-1, 0}
	};
	static const s8 t1[13][2] = {
		{-1, -2}, {0, -2}, {1, -2}, {2, -2}, {-2, -1}, {-1, -1},
		{0, -1}, {1, -1}, {2, -1}, {127, 0}, {-3, 0}, {-2, 0}, {-1, 0}
	};
	static const s8 t2[10][2] = {
		{-1, -2}, {0, -2}, {1, -2}, {-2, -1}, {-1, -1}, {0, -1},
		{1, -1}, {127, 0}, {-2, 0}, {-1, 0}
	};
	static const s8 t3[10][2] = {
		{-3, -1}, {-2, -1}, {-1, -1}, {0, -1}, {1, -1}, {127, 0},
		{-4, 0}, {-3, 0}, {-2, 0}, {-1, 0}
	};
	const s8 (*src)[2] = tmpl == 0 ? (ext ? t0x : t0) : tmpl == 1 ? t1
			     : tmpl == 2 ? t2 : t3;
	s16 i;
	t->n = tmpl == 0 ? 16 : tmpl == 1 ? 13 : 10;
	for (i = 0; i < t->n; i++) {
		if (src[i][0] == 127) {
			t->dx[i] = atx[src[i][1]];
			t->dy[i] = aty[src[i][1]];
		} else {
			t->dx[i] = src[i][0];
			t->dy[i] = src[i][1];
		}
	}
}

/* the context of pel (x, y) of b with template t */
static u32 context(const Jbig2Bitmap &b, s32 x, s32 y, const Template &t)
{
	u32 cx = 0;
	s16 i;
	for (i = 0; i < t.n; i++)
		cx = cx << 1 | b.at(x + t.dx[i], y + t.dy[i]);
	return cx;
}

/* the SLTP contexts of TPGD (6.2.5.7) */
static const u32 sltp_cx[4] = { 0x9b25, 0x0795, 0x00e5, 0x0195 };

/* the parameters of a generic region (Table 2) */
struct GenParams {
	s16 mmr = 0, tmpl = 0, tpgd = 0, ext = 0;
	s32 w = 0, h = 0;
	s16 atx[12] = {0}, aty[12] = {0};
	const Jbig2Bitmap *skip = nullptr;
};

/* the number of contexts of a generic template */
static size_t gen_ncx(s16 tmpl)
{
	return (size_t)1 << (tmpl == 0 ? 16 : tmpl == 1 ? 13 : 10);
}

/* decode an arithmetically coded generic region (6.2.5) into out, with
   the contexts cx (gen_ncx() of them) */
static s16 generic_decode(MqDec *m, std::vector<MqCx> *cx, const GenParams &p,
			  Jbig2Bitmap *out)
{
	Template t;
	s32 x, y;
	s16 ltp = 0;
	std::vector<MqCx> cx0;
	if (out->init(p.w, p.h, 0) < 0)
		return -1;
	if (cx->size() < gen_ncx(p.tmpl))
		cx->assign(gen_ncx(p.tmpl), 0);
	if (tape_on() && tape_first(cx))
		cx0 = *cx;
	gen_template(p.tmpl, p.ext, p.atx, p.aty, &t);
	for (y = 0; y < p.h; y++) {
		unsigned char *row = out->px.data() + (size_t)y * p.w;
		if (m->overrun())
			return -1;
		if (p.tpgd) {
			ltp ^= m->decode(&(*cx)[sltp_cx[p.tmpl]]);
			if (ltp) {
				if (y > 0)
					memcpy(row, row - p.w, p.w);
				continue;
			}
		}
		for (x = 0; x < p.w; x++) {
			if (p.skip && p.skip->at(x, y))
				continue;
			row[x] = (unsigned char)m->decode(&(*cx)[context(*out, x, y, t)]);
		}
	}
	if (tape_on())
		tape_gen(cx, cx0, p, *out);
	return 0;
}

/* encode a generic region with arithmetic coding (6.2.5), with the
   contexts cx: with the TPGD decisions if p.tpgd is 1, and without the
   pels of the skip mask p.skip (if not NULL) */
static void generic_encode(MqEnc *e, std::vector<MqCx> *cx, const GenParams &p,
			   const Jbig2Bitmap &b)
{
	Template t;
	s32 x, y;
	s16 ltp = 0;
	if (cx->size() < gen_ncx(p.tmpl))
		cx->assign(gen_ncx(p.tmpl), 0);
	gen_template(p.tmpl, p.ext, p.atx, p.aty, &t);
	for (y = 0; y < b.h; y++) {
		const unsigned char *row = b.px.data() + (size_t)y * b.w;
		if (p.tpgd) {
			/* a row is typical if it is the same as the row
			   above it (all 0 above the first row) */
			s16 typ = 1;
			for (x = 0; x < b.w && typ; x++)
				if (row[x] != (y > 0 ? row[x - b.w] : 0))
					typ = 0;
			e->encode(typ ^ ltp, &(*cx)[sltp_cx[p.tmpl]]);
			ltp = typ;
			if (ltp)
				continue;
		}
		for (x = 0; x < b.w; x++) {
			if (p.skip && p.skip->at(x, y))
				continue;
			e->encode(row[x], &(*cx)[context(b, x, y, t)]);
		}
	}
}

/* decode an MMR coded generic region (6.2.6) of w by h pels from len
   octets; *used gets the octets that it took */
static s16 generic_mmr(const unsigned char *d, size_t len, s32 w, s32 h,
		       Jbig2Bitmap *out, size_t *used)
{
	std::vector<unsigned char> bits;
	size_t n = 0;
	if (out->init(w, h, 0) < 0)
		return -1;
	if (used)
		*used = 0;
	if (w == 0 || h == 0) {
		if (tape_on())
			tape_mmr(*out, 0);
		return 0;
	}
	if (t4_mmr_decode(d, len, w, h, &bits, &n) < 0)
		return -1;
	unpack(bits.data(), w, h, out);
	if (used)
		*used = n;
	if (tape_on())
		tape_mmr(*out, n);
	return 0;
}


/*
 *    generic refinement region coding (6.3)
 */

/* the parameters of a refinement region (Table 6) */
struct RefParams {
	s16 tmpl = 0, tpgr = 0;
	s32 w = 0, h = 0;
	const Jbig2Bitmap *ref = nullptr;
	s32 dx = 0, dy = 0;
	s16 atx[2] = {0}, aty[2] = {0};
	/* 1: the template 0 of the T.88 sample software (Annex K), which
	   has the reference row above the pel in the place of the
	   reference row below it */
	s16 sample = 0;
};

/* one event of a tape */
struct TapeEv {
	unsigned char kind = 0;         /* TAPE_* */
	/* 1 (on a TAPE_HUFF value): the value is the size in octets of
	   the data of the next events (TAPE_ALIGN, then TAPE_MMR or
	   TAPE_SUB to TAPE_SUBEND) */
	s16 size = 0;
	s16 oob = 0;
	s32 v = 0;
	u32 n = 0;                      /* bits; IAID length; MMR octets */
	const void *cx = nullptr;       /* the decoder's contexts */
	std::vector<MqCx> cx0;          /* their state at the first use */
	std::shared_ptr<const HuffTable> table;
	std::shared_ptr<const Jbig2Bitmap> bm, ref, skip;
	std::shared_ptr<const GenParams> gp;
	std::shared_ptr<const RefParams> rp;
};

/* the coding decisions of one segment, as the decoder reads them */
struct Tape {
	std::vector<TapeEv> ev;
	/* a copy of each Huffman table, and the contexts used so far */
	std::map<const void *, std::shared_ptr<const HuffTable>> tables;
	std::map<const void *, s16> seen;
	/* the coded data: octets at to end of the segment data; the octets
	   before at are parameters, and the octets from end are a colour
	   section (t45 if has_t45 is 1, or a copy) */
	size_t at = 0, end = 0;
	s16 coded = 0, has_t45 = 0;
	T45Values t45;

	/* start the events again (for one more decoding pass) */
	void clear()
	{
		ev.clear();
		tables.clear();
		seen.clear();
	}
};

/* 1 if the decoder puts the coding decisions on a tape */
static s16 tape_on()
{
	return g_tape != nullptr;
}

/* a new event of kind on the tape */
static TapeEv *tape_add(unsigned char kind)
{
	g_tape->ev.emplace_back();
	g_tape->ev.back().kind = kind;
	return &g_tape->ev.back();
}

/* an event with no data: TAPE_SUB or TAPE_SUBEND */
static void tape_mark(unsigned char kind)
{
	tape_add(kind);
}

/* the last value (a TAPE_HUFF) is the size of the data that follows */
static void tape_size()
{
	if (!g_tape->ev.empty() && g_tape->ev.back().kind == TAPE_HUFF)
		g_tape->ev.back().size = 1;
}

/* 1 if the contexts cx are not on the tape yet */
static s16 tape_first(const void *cx)
{
	return !g_tape->seen.count(cx);
}

/* an IAx value v, or OOB (r 1); r -1 (an error) is not put */
static void tape_int(const void *ia, s32 v, s16 r)
{
	if (r < 0)
		return;
	TapeEv *e = tape_add(TAPE_INT);
	e->cx = ia;
	e->v = v;
	e->oob = r == 1;
}

/* an IAID value v of len bits */
static void tape_iaid(const void *cx, u32 len, u32 v)
{
	TapeEv *e = tape_add(TAPE_IAID);
	e->cx = cx;
	e->n = len;
	e->v = (s32)v;
}

/* n bits (the value v) that are not in a Huffman code */
static void tape_bits(u32 n, u32 v)
{
	TapeEv *e = tape_add(TAPE_BITS);
	e->n = n;
	e->v = (s32)v;
}

/* a skip to the next octet boundary */
static void tape_align()
{
	tape_add(TAPE_ALIGN);
}

/* a value v (or OOB, r 1) of table t; r -1 (an error) is not put */
static void tape_huff(const HuffTable *t, s32 v, s16 r)
{
	if (r < 0)
		return;
	auto &tab = g_tape->tables[t];
	if (!tab)
		tab = std::make_shared<HuffTable>(*t);
	TapeEv *e = tape_add(TAPE_HUFF);
	e->table = tab;
	e->v = v;
	e->oob = r == 1;
}

/* the generic region bm, decoded with the contexts cx (cx0 before the
   first use of cx) and the parameters p */
static void tape_gen(const std::vector<MqCx> *cx, const std::vector<MqCx> &cx0,
		     const GenParams &p, const Jbig2Bitmap &bm)
{
	TapeEv *e = tape_add(TAPE_GEN);
	auto gp = std::make_shared<GenParams>(p);
	if (p.skip) {
		e->skip = std::make_shared<Jbig2Bitmap>(*p.skip);
		gp->skip = e->skip.get();
	}
	e->cx = cx;
	if (tape_first(cx))
		e->cx0 = cx0;
	g_tape->seen[cx] = 1;
	e->gp = gp;
	e->bm = std::make_shared<Jbig2Bitmap>(bm);
}

/* the refinement region bm, decoded with the contexts cx (cx0 before
   the first use of cx) and the parameters p */
static void tape_ref(const std::vector<MqCx> *cx, const std::vector<MqCx> &cx0,
		     const RefParams &p, const Jbig2Bitmap &bm)
{
	TapeEv *e = tape_add(TAPE_REF);
	auto rp = std::make_shared<RefParams>(p);
	e->ref = std::make_shared<Jbig2Bitmap>(*p.ref);
	rp->ref = e->ref.get();
	e->cx = cx;
	if (tape_first(cx))
		e->cx0 = cx0;
	g_tape->seen[cx] = 1;
	e->rp = rp;
	e->bm = std::make_shared<Jbig2Bitmap>(bm);
}

/* the MMR coded bitmap bm, of used octets */
static void tape_mmr(const Jbig2Bitmap &bm, size_t used)
{
	TapeEv *e = tape_add(TAPE_MMR);
	e->bm = std::make_shared<Jbig2Bitmap>(bm);
	e->n = (u32)used;
}

/* the bitmap bm, not coded */
static void tape_raw(const Jbig2Bitmap &bm)
{
	tape_add(TAPE_RAW)->bm = std::make_shared<Jbig2Bitmap>(bm);
}

/* the coded data of the segment is the octets at to end of its data */
static void tape_range(size_t at, size_t end)
{
	if (!g_tape)
		return;
	g_tape->coded = 1;
	g_tape->at = at;
	g_tape->end = end;
}

/* the number of contexts of a refinement template */
static size_t ref_ncx(s16 tmpl)
{
	return (size_t)1 << (tmpl ? 10 : 13);
}

/* the context of pel (x, y) of the refinement region b (6.3.5.3): the
   reference pels first, then the pels of b, each in reading order */
static u32 ref_context(const Jbig2Bitmap &b, const RefParams &p, s32 x, s32 y)
{
	const Jbig2Bitmap &r = *p.ref;
	s32 rx = x - p.dx, ry = y - p.dy;
	u32 cx;
	if (p.tmpl == 0) {
		cx = r.at(rx + p.atx[1], ry + p.aty[1]);
		cx = cx << 1 | r.at(rx, ry - 1);
		cx = cx << 1 | r.at(rx + 1, ry - 1);
		cx = cx << 1 | r.at(rx - 1, ry);
		cx = cx << 1 | r.at(rx, ry);
		cx = cx << 1 | r.at(rx + 1, ry);
		{
			const s32 below = p.sample ? ry - 1 : ry + 1;
			cx = cx << 1 | r.at(rx - 1, below);
			cx = cx << 1 | r.at(rx, below);
			cx = cx << 1 | r.at(rx + 1, below);
		}
		cx = cx << 1 | b.at(x + p.atx[0], y + p.aty[0]);
		cx = cx << 1 | b.at(x, y - 1);
		cx = cx << 1 | b.at(x + 1, y - 1);
		cx = cx << 1 | b.at(x - 1, y);
	} else {
		cx = r.at(rx, ry - 1);
		cx = cx << 1 | r.at(rx - 1, ry);
		cx = cx << 1 | r.at(rx, ry);
		cx = cx << 1 | r.at(rx + 1, ry);
		cx = cx << 1 | r.at(rx, ry + 1);
		cx = cx << 1 | r.at(rx + 1, ry + 1);
		cx = cx << 1 | b.at(x - 1, y - 1);
		cx = cx << 1 | b.at(x, y - 1);
		cx = cx << 1 | b.at(x + 1, y - 1);
		cx = cx << 1 | b.at(x - 1, y);
	}
	return cx;
}

/* the SLTP contexts of TPGR (6.3.5.6, Figures 14 and 15): only the
   reference pel at the place of the current pel is 1. In the bit order
   of ref_context(), that pel is bit 8 (template 0) or bit 7 (template
   1). */
static const u32 sltp_gr[2] = { 0x0100, 0x0080 };

/* decode a refinement region (6.3.5) into out, with the contexts cx */
static s16 refine_decode(MqDec *m, std::vector<MqCx> *cx, const RefParams &p,
			 Jbig2Bitmap *out)
{
	s32 x, y;
	s16 ltp = 0;
	std::vector<MqCx> cx0;
	if (out->init(p.w, p.h, 0) < 0)
		return -1;
	if (cx->size() < ref_ncx(p.tmpl))
		cx->assign(ref_ncx(p.tmpl), 0);
	if (tape_on() && tape_first(cx))
		cx0 = *cx;
	for (y = 0; y < p.h; y++) {
		if (m->overrun())
			return -1;
		if (p.tpgr)
			ltp ^= m->decode(&(*cx)[sltp_gr[p.tmpl]]);
		for (x = 0; x < p.w; x++) {
			if (ltp) {
				/* TPGR: the 3 by 3 reference pels all equal */
				s32 rx = x - p.dx, ry = y - p.dy, i, j;
				unsigned char v = p.ref->at(rx, ry), same = 1;
				for (j = -1; j <= 1 && same; j++)
					for (i = -1; i <= 1; i++)
						if (p.ref->at(rx + i, ry + j) != v) {
							same = 0;
							break;
						}
				if (same) {
					out->px[(size_t)y * p.w + x] = v;
					continue;
				}
			}
			out->px[(size_t)y * p.w + x] = (unsigned char)
				m->decode(&(*cx)[ref_context(*out, p, x, y)]);
		}
	}
	if (tape_on())
		tape_ref(cx, cx0, p, *out);
	return 0;
}


/* the 3 by 3 reference pels around the pel (x, y) of a refinement
   region (TPGRPIX, 6.3.5.6): 1 if they are all the same, with *v their
   value */
static s16 ref_uniform(const RefParams &p, s32 x, s32 y, unsigned char *v)
{
	s32 rx = x - p.dx, ry = y - p.dy, i, j;
	*v = p.ref->at(rx, ry);
	for (j = -1; j <= 1; j++)
		for (i = -1; i <= 1; i++)
			if (p.ref->at(rx + i, ry + j) != *v)
				return 0;
	return 1;
}

/* encode the refinement region b (6.3.5) with the contexts cx, and with
   the TPGR decisions if p.tpgr is 1 */
static void refine_encode(MqEnc *e, std::vector<MqCx> *cx, const RefParams &p,
			  const Jbig2Bitmap &b)
{
	s32 x, y;
	s16 ltp = 0;
	unsigned char v;
	if (cx->size() < ref_ncx(p.tmpl))
		cx->assign(ref_ncx(p.tmpl), 0);
	for (y = 0; y < b.h; y++) {
		const unsigned char *row = b.px.data() + (size_t)y * b.w;
		if (p.tpgr) {
			/* the row is typical if each pel with uniform
			   reference pels has their value */
			s16 typ = 1;
			for (x = 0; x < b.w && typ; x++)
				if (ref_uniform(p, x, y, &v) && row[x] != v)
					typ = 0;
			e->encode(typ ^ ltp, &(*cx)[sltp_gr[p.tmpl]]);
			ltp = typ;
		}
		for (x = 0; x < b.w; x++) {
			if (ltp && ref_uniform(p, x, y, &v))
				continue;
			e->encode(row[x], &(*cx)[ref_context(b, p, x, y)]);
		}
	}
}

/*
 *    text regions (6.4)
 */

typedef std::shared_ptr<const Jbig2Bitmap> Sym;

/* REFCORNER values (7.4.3.1.1) */
enum { CORNER_BL, CORNER_TL, CORNER_BR, CORNER_TR };

/* the prefix codes of the T.88 sample software (Annex K), which are
   not the codes of B.3: a code is found in the order of order (by
   length, then by index), each code read bit by bit */
struct SampleCodes {
	std::vector<u32> v, l, order;

	/* decode one code from in: its index to *i. Returns 0, or -1. */
	s16 decode(BitIn *in, u32 *i) const
	{
		u32 data = 0, have = 0;
		s16 ok = 0;
		for (u32 k : order) {
			if (l[k] > have) {
				data = data << (l[k] - have) | in->bits((s16)(l[k] - have), &ok);
				have = l[k];
			}
			if (ok < 0)
				return -1;
			if (data == v[k]) {
				*i = k;
				return 0;
			}
		}
		return -1;
	}
	/* make order from l: the indexes of lengths 1 to maxlen, by
	   length, then by index */
	void sort(u32 maxlen)
	{
		order.clear();
		for (u32 len = 1; len <= maxlen; len++)
			for (u32 k = 0; k < l.size(); k++)
				if (l[k] == len)
					order.push_back(k);
	}
};

/* the contexts of the text region procedure */
struct TextCx {
	IaCx dt, fs, ds, it, ri, rdw, rdh, rdx, rdy;
	std::vector<MqCx> id;           /* IAID: 1 << codelen of them */
	std::vector<MqCx> *gr = nullptr; /* the refinement contexts */
};

/* the parameters of a text region (Table 9) */
struct TextParams {
	s16 huff = 0, refine = 0, refcorner = CORNER_TL, transposed = 0;
	s16 combop = OP_OR, defpixel = 0, rtemplate = 0;
	s32 strips = 1, dsoffset = 0, w = 0, h = 0;
	u32 ninst = 0;
	const std::vector<Sym> *syms = nullptr;
	u32 codelen = 0;                /* IAID bits (arithmetic) */
	const HuffTable *symcodes = nullptr;
	const HuffTable *fs = nullptr, *ds = nullptr, *dt = nullptr;
	const HuffTable *rdw = nullptr, *rdh = nullptr, *rdx = nullptr;
	const HuffTable *rdy = nullptr, *rsize = nullptr;
	s16 ratx[2] = {0}, raty[2] = {0};
	/* 1: decode as the T.88 sample software does (Annex K; refer to
	   text_decode()), with the symbol ID codes sids (Huffman) */
	s16 sample = 0;
	const SampleCodes *sids = nullptr;
};

/* one value of the text region procedure: with table t (Huffman) or the
   IAx procedure ia. Returns 0, 1 for OOB, or -1. */
static s16 text_value(const TextParams &p, MqDec *m, BitIn *in,
		      const HuffTable *t, IaCx *ia, s32 *v)
{
	if (p.huff)
		return t ? t->decode(in, v) : -1;
	return ia_decode(m, ia, v);
}

/* floor(v / 2) */
static s32 half_down(s32 v)
{
	return v >= 0 ? v / 2 : -((-v + 1) / 2);
}

/* decode a refinement of ibo that is coded in a text region or a symbol
   dictionary (6.4.11, 6.5.8.2.2): w by h pels, the reference at (dx,
   dy). With Huffman coding, the refinement data is rsize octets that
   start at the next octet of in. */
static s16 text_refine(const TextParams &p, MqDec *m, BitIn *in, TextCx *cx,
		       const Sym &ibo, s32 w, s32 h, s32 dx, s32 dy,
		       s32 rsize, Sym *ib)
{
	auto bm = std::make_shared<Jbig2Bitmap>();
	RefParams rp;
	rp.tmpl = p.rtemplate;
	rp.sample = p.sample;
	rp.w = w;
	rp.h = h;
	rp.ref = ibo.get();
	rp.dx = dx;
	rp.dy = dy;
	rp.atx[0] = p.ratx[0];
	rp.aty[0] = p.raty[0];
	rp.atx[1] = p.ratx[1];
	rp.aty[1] = p.raty[1];
	if (w < 0 || h < 0)
		return -1;
	if (p.huff) {
		MqDec sub;
		size_t at;
		in->align();
		at = in->octet();
		if (rsize < 0 || at + (size_t)rsize > in->len)
			return -1;
		sub.init(in->d + at, rsize);
		if (tape_on())
			tape_mark(TAPE_SUB);
		if (refine_decode(&sub, cx->gr, rp, bm.get()) < 0)
			return -1;
		if (tape_on())
			tape_mark(TAPE_SUBEND);
		in->pos = (at + rsize) * 8;
	} else if (refine_decode(m, cx->gr, rp, bm.get()) < 0) {
		return -1;
	}
	*ib = bm;
	return 0;
}

/* decode a text region (6.4.5) into out. Each symbol instance goes to
   inst (if not NULL), its position relative to out. *budget is the
   number of pels that the drawing may still take.

   With p.sample 1, decode as the T.88 sample software (Annex K) codes:
   no IAIT with refinement; T is CURT + SBSTRIPS (Huffman, or arithmetic
   with IAIT) or 0, not STRIPT + CURT; only the first instance of the
   region has IAFS; the Huffman symbol IDs use p.sids. */
static s16 text_decode(MqDec *m, BitIn *in, TextCx *cx, const TextParams &p,
		       Jbig2Bitmap *out, std::vector<Jbig2Instance> *inst,
		       s64 *budget)
{
	s32 v;
	s64 stript, firsts = 0, curs = 0;
	u32 n = 0, logstrips = log2up(p.strips);
	s16 ok = 0, region_first = 1;

	if (out->init(p.w, p.h, p.defpixel) < 0)
		return -1;
	if (p.ninst > MAX_INSTANCES)
		return -1;
	if (!p.huff && cx->id.size() < ((size_t)1 << p.codelen))
		cx->id.assign((size_t)1 << p.codelen, 0);
	if (text_value(p, m, in, p.dt, &cx->dt, &v))
		return -1;
	stript = -(s64)v * p.strips;
	while (n < p.ninst) {
		s16 first = 1;
		if (text_value(p, m, in, p.dt, &cx->dt, &v))
			return -1;
		stript += (s64)v * p.strips;
		for (;;) {
			s64 ti, x, y;
			s32 curt = 0, ri = 0;
			u32 id;
			Sym ib;
			/* the sample software decodes FS for the first
			   instance of the region only, and DS for the first
			   instance of each strip after it */
			if (p.sample ? region_first : first) {
				if (text_value(p, m, in, p.fs, &cx->fs, &v))
					return -1;
				firsts += v;
				curs = firsts;
				first = region_first = 0;
			} else {
				s16 r = text_value(p, m, in, p.ds, &cx->ds, &v);
				if (r == 1)
					break;
				if (r < 0)
					return -1;
				curs += (s64)v + p.dsoffset;
			}
			first = 0;
			/* the sample software does not code IAIT with
			   refinement */
			if (p.strips > 1 && !(p.sample && p.refine && !p.huff)) {
				if (p.huff)
					curt = (s32)in->bits(logstrips, &ok);
				else if (ia_decode(m, &cx->it, &curt))
					return -1;
			}
			if (ok < 0)
				return -1;
			ti = stript + curt;
			/* the sample software does not add STRIPT: T is
			   CURT + SBSTRIPS (Huffman, or arithmetic with IAIT),
			   or 0 */
			if (p.sample)
				ti = p.huff || (!p.refine && p.strips > 1)
					? (s64)curt + p.strips : 0;
			if (p.huff && p.sids) {
				if (p.sids->decode(in, &id) < 0)
					return -1;
			} else if (p.huff) {
				if (p.symcodes->decode(in, &v))
					return -1;
				id = (u32)v;
			} else {
				id = iaid_decode(m, &cx->id, p.codelen);
			}
			if (id >= p.syms->size() || !(*p.syms)[id])
				return -1;
			if (p.refine) {
				if (p.huff) {
					ri = in->bit();
					if (ri < 0)
						return -1;
				} else if (ia_decode(m, &cx->ri, &ri)) {
					return -1;
				}
			}
			ib = (*p.syms)[id];
			if (ri) {
				s32 rdw, rdh, rdx, rdy, rsize = 0;
				if (text_value(p, m, in, p.rdw, &cx->rdw, &rdw) ||
				    text_value(p, m, in, p.rdh, &cx->rdh, &rdh) ||
				    text_value(p, m, in, p.rdx, &cx->rdx, &rdx) ||
				    text_value(p, m, in, p.rdy, &cx->rdy, &rdy))
					return -1;
				if (p.huff && p.rsize->decode(in, &rsize))
					return -1;
				if (p.huff && tape_on())
					tape_size();
				if (text_refine(p, m, in, cx, ib,
						(s32)((s64)ib->w + rdw),
						(s32)((s64)ib->h + rdh),
						half_down(rdw) + rdx,
						half_down(rdh) + rdy, rsize, &ib) < 0)
					return -1;
			}
			if (!p.transposed && (p.refcorner == CORNER_TR ||
					      p.refcorner == CORNER_BR))
				curs += ib->w - 1;
			else if (p.transposed && (p.refcorner == CORNER_BL ||
						  p.refcorner == CORNER_BR))
				curs += ib->h - 1;
			x = p.transposed ? ti : curs;
			y = p.transposed ? curs : ti;
			if (p.refcorner == CORNER_TR || p.refcorner == CORNER_BR)
				x -= ib->w - 1;
			if (p.refcorner == CORNER_BL || p.refcorner == CORNER_BR)
				y -= ib->h - 1;
			if (x < INT32_MIN / 2 || x > INT32_MAX / 2 ||
			    y < INT32_MIN / 2 || y > INT32_MAX / 2)
				return -1;
			*budget -= compose(out, *ib, (s32)x, (s32)y, p.combop) + 1;
			if (*budget < 0)
				return -1;
			if (inst) {
				Jbig2Instance i;
				i.x = (s32)x;
				i.y = (s32)y;
				i.bm = ib;
				inst->push_back(i);
			}
			if (!p.transposed && (p.refcorner == CORNER_TL ||
					      p.refcorner == CORNER_BL))
				curs += ib->w - 1;
			else if (p.transposed && (p.refcorner == CORNER_TL ||
						  p.refcorner == CORNER_TR))
				curs += ib->h - 1;
			if (++n > p.ninst)
				return -1;
			if (curs < INT32_MIN / 2 || curs > INT32_MAX / 2 ||
			    stript < INT32_MIN / 2 || stript > INT32_MAX / 2)
				return -1;
		}
	}
	return 0;
}

/* the symbol ID Huffman table of a text region (7.4.3.1.7), for nsyms
   symbols, from in; in is left at the next octet boundary */
static s16 symcodes_parse(BitIn *in, u32 nsyms, HuffTable *t)
{
	HuffTable rc;
	std::vector<unsigned char> lens(nsyms, 0);
	u32 i = 0, k;
	s16 ok = 0;
	s32 r;
	for (k = 0; k < 35; k++)
		rc.lines.push_back({(s32)k, (unsigned char)in->bits(4, &ok), 0,
				    LINE_NORMAL});
	if (ok < 0 || rc.build() < 0)
		return -1;
	while (i < nsyms) {
		u32 rep = 0;
		unsigned char len = 0;
		if (rc.decode(in, &r))
			return -1;
		if (r < 32) {
			lens[i++] = (unsigned char)r;
			continue;
		}
		if (r == 32) {
			if (i == 0)
				return -1;
			rep = in->bits(2, &ok) + 3;
			len = lens[i - 1];
		} else if (r == 33) {
			rep = in->bits(3, &ok) + 3;
		} else {
			rep = in->bits(7, &ok) + 11;
		}
		if (ok < 0 || i + rep > nsyms)
			return -1;
		while (rep--)
			lens[i++] = len;
	}
	in->align();
	t->lines.resize(nsyms);
	for (i = 0; i < nsyms; i++)
		t->lines[i] = {(s32)i, lens[i], 0, LINE_NORMAL};
	return t->build();
}


/* the symbol ID codes of a Huffman text region as the T.88 sample
   software codes them (Annex K): the 35 run code lengths of 7.4.3.1.7,
   but with codes that go up by one in each length and double one time
   only from one length to the next length that is used; the run code
   of each symbol is its code length (no repeats); and the code of a
   symbol is the run code of its length, then a count of the earlier
   symbols of that length in that many bits. in is left at the next
   octet boundary. */
static s16 sample_symcodes(BitIn *in, u32 nsyms, SampleCodes *t)
{
	SampleCodes rc;
	std::vector<u32> cnt(35, 0);
	u32 code = 0, i, k;
	s16 ok = 0;
	for (k = 0; k < 35; k++)
		rc.l.push_back(in->bits(4, &ok));
	if (ok < 0)
		return -1;
	rc.v.assign(35, 0);
	rc.sort(15);
	for (k = 0; k < rc.order.size();) {
		u32 len = rc.l[rc.order[k]];
		while (k < rc.order.size() && rc.l[rc.order[k]] == len)
			rc.v[rc.order[k++]] = code++;
		code *= 2;
	}
	t->v.assign(nsyms, 0);
	t->l.assign(nsyms, 0);
	for (i = 0; i < nsyms; i++) {
		u32 r;
		if (rc.decode(in, &r) < 0)
			return -1;
		if (rc.l[r] + r > 32 || (r < 32 && cnt[r] >> r))
			return -1;
		t->v[i] = (u32)(((u64)rc.v[r] << r) + cnt[r]++);
		t->l[i] = rc.l[r] + r;
	}
	t->sort(32);
	in->align();
	return 0;
}


/*
 *    symbol dictionaries (6.5)
 */

/* the parameters of a symbol dictionary (Table 13) */
struct DictParams {
	s16 huff = 0, refagg = 0, tmpl = 0, rtemplate = 0;
	s16 atx[4] = {0}, aty[4] = {0}, ratx[2] = {0}, raty[2] = {0};
	u32 nex = 0, nnew = 0;
	const std::vector<Sym> *in = nullptr;
	const HuffTable *dh = nullptr, *dw = nullptr, *bmsize = nullptr;
	const HuffTable *agginst = nullptr;
	/* 1: decode as the T.88 sample software does (Annex K; refer to
	   dict_decode()) */
	s16 sample = 0;
};

/* one symbol of a symbol dictionary with refinement and aggregation
   (6.5.8.2): ninst instances (ninst > 1, aggregation) or the refinement
   of one symbol (ninst 1), symwidth by hcheight pels, to bs */
static s16 dict_refagg(MqDec *m, BitIn *in, TextCx *tcx, TextParams &tp,
		       const std::vector<Sym> &all, u32 codelen, s32 ninst,
		       s64 symwidth, s64 hcheight, Jbig2Bitmap *bs, s64 *budget)
{
	if (ninst > 1) {
		tp.w = (s32)symwidth;
		tp.h = (s32)hcheight;
		tp.ninst = (u32)ninst;
		tp.refcorner = CORNER_TL;
		return text_decode(m, in, tcx, tp, bs, nullptr, budget);
	}
	if (ninst == 1) {
		u32 id;
		s32 rdx, rdy, rsize = 0;
		s16 ok = 0;
		Sym ib;
		if (tp.huff) {
			id = in->bits(std::max<u32>(codelen, 1), &ok);
		} else {
			if (tcx->id.size() < ((size_t)1 << codelen))
				tcx->id.assign((size_t)1 << codelen, 0);
			id = iaid_decode(m, &tcx->id, codelen);
		}
		if (ok < 0 || id >= all.size() || !all[id])
			return -1;
		if (text_value(tp, m, in, tp.rdx, &tcx->rdx, &rdx) ||
		    text_value(tp, m, in, tp.rdy, &tcx->rdy, &rdy))
			return -1;
		if (tp.huff && tp.rsize->decode(in, &rsize))
			return -1;
		if (tp.huff && tape_on())
			tape_size();
		if (text_refine(tp, m, in, tcx, all[id], (s32)symwidth,
				(s32)hcheight, rdx, rdy, rsize, &ib) < 0)
			return -1;
		*bs = *ib;
		return 0;
	}
	return -1;
}

/* decode a symbol dictionary (6.5.5) from len octets at d into ex (and
   its new symbols into news), with the generic and refinement contexts
   gb and gr. *rest gets a count of the octets that are not read
   (Huffman only), or 1 if a collective MMR bitmap is not BMSIZE octets
   long: the dictionary can then be from the sample software.

   With p.sample 1, decode as the T.88 sample software (Annex K) codes:
   - A Huffman dictionary codes each symbol of a height class with its
     own MMR data (with or without an EOFB, to an octet boundary), in
     the place of one collective bitmap.
   - With refinement and aggregation (arithmetic only), the IAID codes
     have log2(SDNUMEXSYMS) bits. Each height class has a width (IADW)
     and a count (IAAI) of symbols that are each a refinement, then (if
     symbols are left) one more width and an aggregation of that number
     of instances. There is no OOB at the end of a height class. */
static s16 dict_decode(const unsigned char *d, size_t len, const DictParams &p,
		       std::vector<MqCx> *gb, std::vector<MqCx> *gr,
		       std::vector<Sym> *ex, std::vector<Sym> *news,
		       size_t *rest, s64 *budget)
{
	MqDec m;
	BitIn in;
	IaCx iadh, iadw, iaex, iaai;
	TextCx tcx;
	TextParams tp;                  /* for refinement and aggregation */
	HuffTable fixed;
	std::vector<Sym> all(*p.in);    /* SBSYMS: input and new symbols */
	std::vector<u32> widths;
	u32 nin = (u32)p.in->size(), ndec = 0, total, codelen;
	s64 hcheight = 0;
	s16 mmr_short = 0;              /* MMR data that is not BMSIZE long */
	s32 v;

	if (p.nnew > MAX_SYMBOLS || p.nex > MAX_SYMBOLS + nin)
		return -1;
	total = nin + p.nnew;
	codelen = log2up(p.sample && p.refagg ? p.nex : total);
	if (codelen > MAX_SYMCODELEN)
		return -1;
	in.d = d;
	in.len = len;
	if (!p.huff)
		m.init(d, len);
	tcx.gr = gr;
	tp.huff = p.huff;
	tp.refine = 1;
	tp.strips = 1;
	tp.syms = &all;
	tp.codelen = codelen;
	tp.rtemplate = p.rtemplate;
	tp.ratx[0] = p.ratx[0];
	tp.raty[0] = p.raty[0];
	tp.ratx[1] = p.ratx[1];
	tp.raty[1] = p.raty[1];
	tp.sample = p.sample;
	if (p.sample && p.refagg && p.huff)
		return -1;              /* (the sample software has no such mode) */
	if (p.huff) {
		fixed_codes(total, std::max<u32>(codelen, 1), &fixed);
		tp.symcodes = &fixed;
		tp.fs = std_table(6);
		tp.ds = std_table(8);
		tp.dt = std_table(11);
		tp.rdw = tp.rdh = tp.rdx = tp.rdy = std_table(15);
		tp.rsize = std_table(1);
	}

	while (ndec < p.nnew) {
		s64 symwidth = 0, totwidth = 0;
		u32 hcfirst = ndec;
		if (p.huff ? p.dh->decode(&in, &v) : ia_decode(&m, &iadh, &v))
			return -1;
		hcheight += v;
		if (hcheight < 0 || hcheight > 0xffff)
			return -1;
		if (p.sample && p.refagg) {
			/* the height class of the sample software */
			s32 n, k;
			if (ia_decode(&m, &iadw, &v) || ia_decode(&m, &iaai, &n) ||
			    n < 0 || (u32)n > p.nnew - ndec)
				return -1;
			symwidth = v;
			for (k = 0; k <= n; k++) {
				auto bs = std::make_shared<Jbig2Bitmap>();
				s32 ninst = 1;
				if (k == n) {
					/* the aggregation after the refinements */
					if (ndec >= p.nnew)
						break;
					if (ia_decode(&m, &iadw, &v) ||
					    ia_decode(&m, &iaai, &ninst))
						return -1;
					symwidth += v;
					if (ninst < 1)
						return -1;
				}
				if (symwidth < 0 || symwidth > 0xffff ||
				    symwidth * hcheight > JBIG2_MAX_PELS)
					return -1;
				if (k == n && ninst == 1) {
					/* (one instance: an aggregation, not a
					   refinement) */
					tp.w = (s32)symwidth;
					tp.h = (s32)hcheight;
					tp.ninst = 1;
					tp.refcorner = CORNER_TL;
					if (text_decode(&m, &in, &tcx, tp, bs.get(),
							nullptr, budget) < 0)
						return -1;
				} else if (dict_refagg(&m, &in, &tcx, tp, all, codelen,
						       ninst, symwidth, hcheight,
						       bs.get(), budget) < 0) {
					return -1;
				}
				*budget -= (s64)bs->w * bs->h + 1;
				if (*budget < 0)
					return -1;
				all.push_back(bs);
				ndec++;
			}
			continue;
		}
		for (;;) {
			s16 r = p.huff ? p.dw->decode(&in, &v)
				       : ia_decode(&m, &iadw, &v);
			if (r == 1)
				break;
			if (r < 0 || ndec >= p.nnew)
				return -1;
			symwidth += v;
			totwidth += symwidth;
			if (symwidth < 0 || symwidth > 0xffff ||
			    totwidth * hcheight > JBIG2_MAX_PELS)
				return -1;
			if (!p.huff || p.refagg) {
				auto bs = std::make_shared<Jbig2Bitmap>();
				if (!p.refagg) {
					GenParams gp;
					gp.tmpl = p.tmpl;
					gp.w = (s32)symwidth;
					gp.h = (s32)hcheight;
					memcpy(gp.atx, p.atx, sizeof(p.atx));
					memcpy(gp.aty, p.aty, sizeof(p.aty));
					if (generic_decode(&m, gb, gp, bs.get()) < 0)
						return -1;
				} else {
					s32 ninst;
					if (p.huff ? p.agginst->decode(&in, &ninst)
						   : ia_decode(&m, &iaai, &ninst))
						return -1;
					if (dict_refagg(&m, &in, &tcx, tp, all, codelen,
							ninst, symwidth, hcheight,
							bs.get(), budget) < 0)
						return -1;
				}
				*budget -= (s64)bs->w * bs->h + 1;
				if (*budget < 0)
					return -1;
				all.push_back(bs);
			} else {
				widths.push_back((u32)symwidth);
				all.push_back(nullptr);
			}
			ndec++;
		}
		if (p.huff && !p.refagg) {
			/* the height class collective bitmap (6.5.9) */
			Jbig2Bitmap bhc;
			s32 bmsize;
			size_t at;
			u32 k, col = 0;
			if (p.bmsize->decode(&in, &bmsize) || bmsize < 0)
				return -1;
			if (bmsize > 0 && !p.sample && tape_on())
				tape_size();
			in.align();
			at = in.octet();
			if (bmsize == 0) {
				size_t stride = (size_t)(totwidth + 7) / 8;
				size_t n = stride * (size_t)hcheight;
				if (at + n > len || bhc.init((s32)totwidth,
							      (s32)hcheight, 0) < 0)
					return -1;
				unpack(d + at, (s32)totwidth, (s32)hcheight, &bhc);
				if (tape_on())
					tape_raw(bhc);
				in.pos = (at + n) * 8;
			} else if (p.sample) {
				/* one MMR bitmap for each symbol */
				for (k = hcfirst; k < ndec; k++) {
					auto bs = std::make_shared<Jbig2Bitmap>();
					size_t used;
					if (generic_mmr(d + at, len - at,
							(s32)widths[k - hcfirst],
							(s32)hcheight, bs.get(), &used) < 0)
						return -1;
					at += used;
					all[nin + k] = bs;
				}
				in.pos = at * 8;
				*budget -= totwidth * hcheight + 1;
				if (*budget < 0)
					return -1;
				widths.clear();
				continue;
			} else {
				size_t used;
				if (at + (size_t)bmsize > len)
					return -1;
				if (generic_mmr(d + at, bmsize, (s32)totwidth,
						(s32)hcheight, &bhc, &used) < 0)
					return -1;
				if (used != (size_t)bmsize)
					mmr_short = 1;
				in.pos = (at + bmsize) * 8;
			}
			for (k = hcfirst; k < ndec; k++) {
				auto bs = std::make_shared<Jbig2Bitmap>();
				u32 wk = widths[k - hcfirst];
				crop(bhc, col, 0, wk, (s32)hcheight, bs.get());
				col += wk;
				all[nin + k] = bs;
			}
			*budget -= totwidth * hcheight + 1;
			if (*budget < 0)
				return -1;
			widths.clear();
		}
	}

	/* the exported symbols (6.5.10). The runs must add up to all the
	   symbols. Some encoders (the T.88 sample software of Annex K)
	   write two runs of 0 only: then, and if the runs are not valid,
	   all the symbols are exported, as those decoders do. */
	{
		u32 idx = 0, steps = 0;
		s16 cur = 0;
		size_t ev_at = tape_on() ? g_tape->ev.size() : 0;
		std::vector<unsigned char> flags(total, 0);
		while (idx < total) {
			s16 bad = p.huff ? std_table(1)->decode(&in, &v)
					 : ia_decode(&m, &iaex, &v);
			/* the second run, and both runs 0 */
			s16 sample_runs = !bad && steps == 1 && idx == 0 &&
					  v == 0;
			if (bad || sample_runs ||
			    v < 0 || (u64)idx + (u32)v > total ||
			    ++steps > 2 * (u64)total + 2) {
				std::fill(flags.begin(), flags.end(), 1);
				/* the coded data has the two runs only: the
				   values after them are not in it */
				if (tape_on() && g_tape->ev.size() > ev_at + 2)
					g_tape->ev.resize(ev_at + 2);
				break;
			}
			if (cur && v > 0)
				memset(flags.data() + idx, 1, v);
			idx += v;
			cur = !cur;
		}
		ex->clear();
		for (idx = 0; idx < total; idx++)
			if (flags[idx]) {
				if (!all[idx])
					return -1;
				ex->push_back(all[idx]);
			}
	}
	news->assign(all.begin() + nin, all.end());
	in.align();
	*rest = p.huff && in.octet() < len ? len - in.octet() : 0;
	if (mmr_short && !*rest)
		*rest = 1;
	return 0;
}


/*
 *    pattern dictionaries (6.7) and halftone regions (6.6)
 */

/* decode a pattern dictionary from len octets at d into pats */
static s16 pattern_decode(const unsigned char *d, size_t len, s16 mmr,
			  s16 tmpl, s32 pw, s32 ph, u32 graymax,
			  std::vector<Sym> *pats)
{
	Jbig2Bitmap bhdc;
	u32 g;
	if (pw <= 0 || ph <= 0 || graymax >= MAX_SYMBOLS ||
	    (s64)(graymax + 1) * pw * ph > JBIG2_MAX_PELS)
		return -1;
	if (mmr) {
		if (generic_mmr(d, len, (graymax + 1) * pw, ph, &bhdc, nullptr) < 0)
			return -1;
	} else {
		MqDec m;
		std::vector<MqCx> cx;
		GenParams gp;
		gp.tmpl = tmpl;
		gp.w = (graymax + 1) * pw;
		gp.h = ph;
		gp.atx[0] = (s16)-pw;
		gp.aty[0] = 0;
		gp.atx[1] = -3;
		gp.aty[1] = -1;
		gp.atx[2] = 2;
		gp.aty[2] = -2;
		gp.atx[3] = -2;
		gp.aty[3] = -2;
		m.init(d, len);
		if (generic_decode(&m, &cx, gp, &bhdc) < 0)
			return -1;
	}
	pats->clear();
	for (g = 0; g <= graymax; g++) {
		auto bp = std::make_shared<Jbig2Bitmap>();
		crop(bhdc, (s32)(g * pw), 0, pw, ph, bp.get());
		pats->push_back(bp);
	}
	return 0;
}

/* the parameters of a halftone region (Table 20) */
struct HalfParams {
	s32 w = 0, h = 0;
	s16 mmr = 0, tmpl = 0, skip = 0, combop = OP_OR, defpixel = 0;
	u32 gw = 0, gh = 0;
	s32 gx = 0, gy = 0;
	s32 rx = 0, ry = 0;
	const std::vector<Sym> *pats = nullptr;
};

/* the position of the pattern of grid cell (ng, mg) (6.6.5.1) */
static void grid_pos(const HalfParams &p, s64 mg, s64 ng, s64 *x, s64 *y)
{
	*x = ((s64)p.gx + mg * p.ry + ng * p.rx) >> 8;
	*y = ((s64)p.gy + mg * p.rx - ng * p.ry) >> 8;
}

/* decode a halftone region (6.6.5) from len octets at d into out */
static s16 halftone_decode(const unsigned char *d, size_t len,
			   const HalfParams &p, Jbig2Bitmap *out, s64 *budget)
{
	u32 npats = (u32)p.pats->size(), bpp = log2up(npats), mg, ng;
	s32 pw, ph, j;
	std::vector<Jbig2Bitmap> planes(bpp);
	Jbig2Bitmap skip;
	GenParams gp;
	MqDec m;
	std::vector<MqCx> cx;
	size_t at = 0;

	if (out->init(p.w, p.h, p.defpixel) < 0 || npats == 0)
		return -1;
	if ((u64)p.gw * p.gh > JBIG2_MAX_PELS)
		return -1;
	pw = (*p.pats)[0]->w;
	ph = (*p.pats)[0]->h;
	*budget -= (s64)p.gw * p.gh * (bpp + 1);
	if (*budget < 0)
		return -1;
	if (p.skip) {
		if (skip.init(p.gw, p.gh, 0) < 0)
			return -1;
		for (mg = 0; mg < p.gh; mg++)
			for (ng = 0; ng < p.gw; ng++) {
				s64 x, y;
				grid_pos(p, mg, ng, &x, &y);
				if (x + pw <= 0 || x >= p.w || y + ph <= 0 || y >= p.h)
					skip.px[(size_t)mg * p.gw + ng] = 1;
			}
		gp.skip = &skip;
	}
	/* the gray-scale image (C.5) */
	gp.mmr = p.mmr;
	gp.tmpl = p.tmpl;
	gp.w = p.gw;
	gp.h = p.gh;
	gp.atx[0] = p.tmpl <= 1 ? 3 : 2;
	gp.aty[0] = -1;
	gp.atx[1] = -3;
	gp.aty[1] = -1;
	gp.atx[2] = 2;
	gp.aty[2] = -2;
	gp.atx[3] = -2;
	gp.aty[3] = -2;
	if (!p.mmr)
		m.init(d, len);
	for (j = (s32)bpp - 1; j >= 0; j--) {
		if (p.mmr) {
			size_t used = 0;
			if (at > len || generic_mmr(d + at, len - at, gp.w, gp.h,
						    &planes[j], &used) < 0)
				return -1;
			at += used;
		} else if (generic_decode(&m, &cx, gp, &planes[j]) < 0) {
			return -1;
		}
		if (j + 1 < (s32)bpp)
			for (size_t i = 0; i < planes[j].px.size(); i++)
				planes[j].px[i] ^= planes[j + 1].px[i];
	}
	/* the patterns (6.6.5.2) */
	for (mg = 0; mg < p.gh; mg++)
		for (ng = 0; ng < p.gw; ng++) {
			size_t i = (size_t)mg * p.gw + ng;
			u32 g = 0;
			s64 x, y;
			for (j = 0; j < (s32)bpp; j++)
				g |= (u32)planes[j].px[i] << j;
			if (g >= npats)
				g = npats - 1;
			grid_pos(p, mg, ng, &x, &y);
			if (x <= -pw || y <= -ph || x >= p.w || y >= p.h)
				continue;
			*budget -= compose(out, *(*p.pats)[g], (s32)x, (s32)y,
					   p.combop) + 1;
			if (*budget < 0)
				return -1;
		}
	return 0;
}


/*
 *    segments and pages (clauses 7 and 8)
 */

/* a segment that the decoder knows, and what decoding it gave */
struct Segment {
	u32 number = 0;
	unsigned char type = 0;
	u32 page = 0;
	std::vector<u32> refs;
	/* symbol dictionary exports, or the patterns of a pattern
	   dictionary */
	std::vector<Sym> syms;
	/* the coding contexts that a symbol dictionary retained */
	s16 retained = 0;
	std::vector<MqCx> gb, gr;
	/* a code table segment */
	s16 has_table = 0;
	HuffTable table;
	/* the colours (0xRRGGBB) of a colour palette segment (CPEXCOLS) */
	std::vector<u32> colours;
	/* the auxiliary buffer of an intermediate region, and where it
	   goes */
	std::shared_ptr<Jbig2Bitmap> aux;
};

/* what the decoder keeps of a page beyond Jbig2Page */
struct PageState {
	s16 default_pixel = 0;
	s16 unknown_height = 0;
	s32 end_row = -1;               /* of the last end of stripe */
};

struct Jbig2State {
	std::map<u32, Segment> segs;
	std::map<u32, PageState> page_state;
	s16 eof = 0;
	/* for the streams of the T.88 sample software (Annex K): 1 when a
	   segment decoded only as that software decodes it; and the new
	   symbols of all the symbol dictionaries, in their order (from the
	   last dictionary of no page, if it was not the first), which are
	   the symbols that the sample software uses */
	s16 sample = 0;
	std::vector<Sym> sample_syms;
};

/* the region segment information field (7.4.1) */
struct RegionInfo {
	s32 w = 0, h = 0, x = 0, y = 0;
	s16 op = OP_OR;
	s16 colext = 0;                 /* COLEXTFLAG (Amendment 3) */
};

/* parse a region segment information field from len octets at d */
static s16 region_parse(const unsigned char *d, size_t len, RegionInfo *ri)
{
	u32 w, h;
	if (len < 17)
		return -1;
	w = be32(d);
	h = be32(d + 4);
	if (w > 0x7fffffff || h > 0x7fffffff)
		return -1;
	ri->w = (s32)w;
	ri->h = (s32)h;
	ri->x = (s32)be32(d + 8);
	ri->y = (s32)be32(d + 12);
	ri->op = d[16] & 7;
	ri->colext = (d[16] >> 3) & 1;
	if (ri->op > OP_REPLACE)
		return -1;
	return 0;
}

/* the page that a segment belongs to, NULL if it has none */
static Jbig2Page *page_of(std::vector<Jbig2Page> &pages, u32 number)
{
	for (auto &p : pages)
		if (p.number == number && !p.done)
			return &p;
	return nullptr;
}

/* make a page of unknown height at least rows pels high.  The new pels
   count against *budget. */
static s16 page_grow(Jbig2Page *pg, PageState *ps, s64 rows, s64 *budget)
{
	Jbig2Bitmap &b = pg->bitmap;
	if (!ps->unknown_height || rows <= b.h)
		return 0;
	if (rows * b.w > JBIG2_MAX_PELS)
		return -1;
	*budget -= (rows - b.h) * b.w;
	if (*budget < 0)
		return -1;
	if (!resize_zeroed(b.px, (size_t)rows * b.w))
		return -1;
	if (ps->default_pixel)
		memset(b.px.data() + (size_t)b.h * b.w, 1, (size_t)(rows - b.h) * b.w);
	if (!pg->colour.empty())
		pg->colour.resize((size_t)rows * b.w, JBIG2_NO_COLOUR);
	b.h = (s32)rows;
	return 0;
}

/* the colour of a coloured region (Amendment 3): one colour for all
   its pels (a generic region), or the colour of each symbol instance
   (a text region; the instance positions are in the region) */
struct RegionColour {
	u32 fg = JBIG2_NO_COLOUR;
	const std::vector<Jbig2Instance> *inst = nullptr;
};

/* draw the coloured region bm (ri.colext 1) on page pg: each pel of
   value 1 sets the page pel to 1 and gives it its colour. The pels of
   value 0 are transparent (6.2.7 and 6.4.12), so the external
   combination operator has no effect. */
static void colour_draw(Jbig2Page *pg, const Jbig2Bitmap &bm,
			const RegionInfo &ri, const RegionColour &rc)
{
	Jbig2Bitmap &pb = pg->bitmap;
	s64 x, y;
	if (pg->colour.empty())
		pg->colour.assign(pb.px.size(), JBIG2_NO_COLOUR);
	auto paint = [&](s64 px, s64 py, u32 c) {
		s64 qx = px + ri.x, qy = py + ri.y;
		if (px < 0 || py < 0 || px >= bm.w || py >= bm.h ||
		    qx < 0 || qy < 0 || qx >= pb.w || qy >= pb.h ||
		    !bm.px[(size_t)py * bm.w + px])
			return;
		pb.px[(size_t)qy * pb.w + qx] = 1;
		pg->colour[(size_t)qy * pb.w + qx] = c;
	};
	if (!rc.inst) {
		for (y = 0; y < bm.h; y++)
			for (x = 0; x < bm.w; x++)
				paint(x, y, rc.fg);
		return;
	}
	/* the instances in their order: a later one is on top */
	for (const Jbig2Instance &i : *rc.inst) {
		s64 x0 = std::max<s64>(0, i.x), y0 = std::max<s64>(0, i.y);
		s64 x1 = std::min<s64>(bm.w, (s64)i.x + i.bm->w);
		s64 y1 = std::min<s64>(bm.h, (s64)i.y + i.bm->h);
		for (y = y0; y < y1; y++)
			for (x = x0; x < x1; x++)
				if (i.bm->px[(size_t)(y - i.y) * i.bm->w + (x - i.x)])
					paint(x, y, i.colour);
	}
}

/* the end of decoding a region segment: keep its bitmap as an auxiliary
   buffer (intermediate), or draw it on its page (with its colour rc if
   it is coloured).  What the page grows by counts against *budget. */
static s16 region_done(Jbig2State *st, std::vector<Jbig2Page> &pages,
		       Segment &s, const RegionInfo &ri, Jbig2Bitmap *bm,
		       s16 intermediate, s64 *budget,
		       const RegionColour *rc = nullptr)
{
	Jbig2Page *pg;
	if (intermediate) {
		s.aux = std::make_shared<Jbig2Bitmap>(std::move(*bm));
		return 0;
	}
	pg = page_of(pages, s.page);
	if (!pg)
		return -1;
	if (page_grow(pg, &st->page_state[s.page], (s64)ri.y + bm->h,
		      budget) < 0)
		return -1;
	/* (the page's first colours: 4 octets a pel) */
	if (rc && pg->colour.empty())
		*budget -= 4 * (s64)pg->bitmap.px.size();
	if (*budget < 0)
		return -1;
	if (rc)
		colour_draw(pg, *bm, ri, *rc);
	else
		compose(&pg->bitmap, *bm, ri.x, ri.y, ri.op);
	return 0;
}

/* the default colour set CPDEFCOLS (Amendment 3, Table 30) */
static const u32 default_colours[32] = {
	0x000000, 0x808080, 0xc0c0c0, 0xffffff, 0xff0000, 0x00ff00, 0x0000ff,
	0xffff00, 0x00ffff, 0xff00ff, 0x800000, 0x008000, 0x000080, 0x808000,
	0x008080, 0x800080, 0xffa500, 0xcccc00, 0x990000, 0x00cc00, 0x009900,
	0xcccc00, 0x999900, 0x660000, 0x0000cc, 0x000099, 0xcc00cc, 0x990099,
	0x00cccc, 0x009999, 0x666666, 0x999999
};

/* the RGB value (0xRRGGBB) of a colour of ncomp components of complen
   octets each (the most significant octet of each is used): one
   component is a gray level, three or more are R, G and B (the colour
   space is not used) */
static u32 to_rgb(const u32 *c, s16 ncomp, s16 complen)
{
	u32 sh = 8 * (u32)(complen - 1), r, g, b;
	r = (c[0] >> sh) & 0xff;
	g = ncomp >= 3 ? (c[1] >> sh) & 0xff : r;
	b = ncomp >= 3 ? (c[2] >> sh) & 0xff : r;
	return r << 16 | g << 8 | b;
}

/* the colours of a coloured region (GBCOLS, SBCOLS): the default
   colour set, then the colours of the colour palette segments that s
   refers to, in the order that it refers to them */
static void region_colours(Jbig2State *st, const Segment &s,
			   std::vector<u32> *cols);

/* the segments that s refers to, of type type (in the order referred
   to) */
static std::vector<Segment *> referred(Jbig2State *st, const Segment &s,
				       s16 type)
{
	std::vector<Segment *> v;
	for (u32 r : s.refs) {
		auto it = st->segs.find(r);
		if (it != st->segs.end() && it->second.type == type)
			v.push_back(&it->second);
	}
	return v;
}

/* the colours of a coloured region; see above */
static void region_colours(Jbig2State *st, const Segment &s,
			   std::vector<u32> *cols)
{
	cols->assign(default_colours, default_colours + 32);
	for (Segment *c : referred(st, s, SEG_COLOUR_PALETTE))
		cols->insert(cols->end(), c->colours.begin(), c->colours.end());
}

/* decode a colour palette segment (7.4.16): its colours to s.colours */
static s16 seg_palette(Segment &s, const unsigned char *d, size_t len)
{
	size_t pos = 0;
	s16 ncomp, complen, i;
	u32 nvals, k;
	/* the flags: bit 0 tells that one more octet of flags follows */
	do {
		if (pos >= len)
			return -1;
	} while (d[pos++] & 1);
	if (len < pos + 6)
		return -1;
	ncomp = d[pos];
	complen = d[pos + 1];
	nvals = be32(d + pos + 2);
	pos += 6;
	if (ncomp < 1 || (complen != 1 && complen != 2 && complen != 4) ||
	    (u64)nvals * ncomp * complen > len - pos)
		return -1;
	s.colours.clear();
	for (k = 0; k < nvals; k++) {
		u32 c[255];
		for (i = 0; i < ncomp; i++) {
			u32 v = 0;
			for (s16 j = 0; j < complen; j++)
				v = v << 8 | d[pos++];
			c[i] = v;
		}
		s.colours.push_back(to_rgb(c, ncomp, complen));
	}
	return 0;
}

/* the next custom table of s (from the tables segments it refers to) */
static const HuffTable *next_table(const std::vector<Segment *> &tabs,
				   size_t *k)
{
	if (*k >= tabs.size() || !tabs[*k]->has_table)
		return nullptr;
	return &tabs[(*k)++]->table;
}

/* decode a symbol dictionary segment (7.4.2) */
static s16 seg_dict(Jbig2State *st, Segment &s, const unsigned char *d,
		    size_t len, s64 *budget)
{
	DictParams p;
	std::vector<Sym> in;
	std::vector<Segment *> dicts = referred(st, s, SEG_SYMBOL_DICT);
	std::vector<Segment *> tabs = referred(st, s, SEG_TABLES);
	size_t pos = 2, k = 0;
	u16 f;
	s16 i, sel;
	if (len < 2)
		return -1;
	f = be16(d);
	p.huff = f & 1;
	p.refagg = (f >> 1) & 1;
	p.tmpl = (f >> 10) & 3;
	p.rtemplate = (f >> 12) & 1;
	if (!p.huff) {
		s16 n = p.tmpl ? 1 : 4;
		if (len < pos + 2 * n)
			return -1;
		for (i = 0; i < n; i++) {
			p.atx[i] = (s8)d[pos++];
			p.aty[i] = (s8)d[pos++];
		}
	}
	if (p.refagg && !p.rtemplate) {
		if (len < pos + 4)
			return -1;
		for (i = 0; i < 2; i++) {
			p.ratx[i] = (s8)d[pos++];
			p.raty[i] = (s8)d[pos++];
		}
	}
	if (len < pos + 8)
		return -1;
	p.nex = be32(d + pos);
	p.nnew = be32(d + pos + 4);
	pos += 8;
	for (Segment *ds : dicts)
		in.insert(in.end(), ds->syms.begin(), ds->syms.end());
	if (in.size() > MAX_SYMBOLS)
		return -1;
	p.in = &in;
	if (p.huff) {
		sel = (f >> 2) & 3;
		p.dh = sel == 0 ? std_table(4) : sel == 1 ? std_table(5)
			: sel == 3 ? next_table(tabs, &k) : nullptr;
		sel = (f >> 4) & 3;
		p.dw = sel == 0 ? std_table(2) : sel == 1 ? std_table(3)
			: sel == 3 ? next_table(tabs, &k) : nullptr;
		p.bmsize = (f >> 6) & 1 ? next_table(tabs, &k) : std_table(1);
		p.agginst = (f >> 7) & 1 ? next_table(tabs, &k) : std_table(1);
		if (!p.dh || !p.dw || !p.bmsize || !p.agginst)
			return -1;
	}
	/* the bitmap coding contexts (7.4.2.2 steps 3 and 4) */
	std::vector<MqCx> gb, gr;
	if ((f >> 8) & 1) {
		if (dicts.empty() || !dicts.back()->retained)
			return -1;
		gb = dicts.back()->gb;
		gr = dicts.back()->gr;
	}
	std::vector<MqCx> gb0 = gb, gr0 = gr;
	std::vector<Sym> news;
	size_t rest = 0;
	s16 r;
	if (s.page == 0)
		st->sample_syms.clear();        /* (as the sample software) */
	tape_range(pos, len);
	r = dict_decode(d + pos, len - pos, p, &gb, &gr, &s.syms, &news, &rest,
			budget);
	if (r < 0 || rest > 0) {
		/* the dictionaries of the T.88 sample software (Annex K): if
		   the dictionary does not decode (or its Huffman data does
		   not end at the end of the segment data), decode it again as
		   that software does, with its symbols if the dictionary
		   refers to no dictionary */
		DictParams q = p;
		std::vector<MqCx> gb1 = gb0, gr1 = gr0;
		std::vector<Sym> ex1, news1;
		std::vector<TapeEv> first;
		q.sample = 1;
		if (dicts.empty())
			q.in = &st->sample_syms;
		if (tape_on()) {
			first = g_tape->ev;
			g_tape->clear();
		}
		if (dict_decode(d + pos, len - pos, q, &gb1, &gr1, &ex1, &news1,
				&rest, budget) == 0) {
			st->sample = 1;
			gb = std::move(gb1);
			gr = std::move(gr1);
			s.syms = std::move(ex1);
			news = std::move(news1);
		} else if (r < 0) {
			return -1;
		} else if (tape_on()) {
			g_tape->ev = std::move(first);
		}
	}
	st->sample_syms.insert(st->sample_syms.end(), news.begin(), news.end());
	if (st->sample_syms.size() > MAX_SYMBOLS)
		return -1;
	if ((f >> 9) & 1) {
		s.retained = 1;
		s.gb = std::move(gb);
		s.gr = std::move(gr);
	}
	return 0;
}

/* the symbols of the symbol dictionaries that came before segment s,
   of its page or of no page, in the order of their segment numbers.
   Returns 0 if there are none. */
static s16 earlier_dicts(Jbig2State *st, const Segment &s,
			 std::vector<Sym> *syms)
{
	syms->clear();
	for (auto &kv : st->segs)
		if (kv.first < s.number && kv.second.type == SEG_SYMBOL_DICT &&
		    (kv.second.page == 0 || kv.second.page == s.page))
			syms->insert(syms->end(), kv.second.syms.begin(),
				     kv.second.syms.end());
	return !syms->empty() && syms->size() <= MAX_SYMBOLS;
}

/* the colour palette IDs of the colour section of a text region
   (6.4.12.2): T.45 data of len octets at d with ninst values, to the
   colour of each instance (cols). The IDs index SBCOLS. */
static s16 text_colours(Jbig2State *st, const Segment &s,
			const unsigned char *d, size_t len, u32 ninst,
			std::vector<u32> *cols)
{
	T45Values v;
	std::vector<u32> sbcols;
	size_t i;
	if (t45_decode(d, len, &v, nullptr, ninst) < 0 || v.count() != ninst)
		return -1;
	if (tape_on()) {
		g_tape->has_t45 = 1;
		g_tape->t45 = v;
	}
	cols->clear();
	if (v.ncomp == 1) {
		region_colours(st, s, &sbcols);
		for (i = 0; i < ninst; i++) {
			if (v.vals[i] >= sbcols.size())
				return -1;
			cols->push_back(sbcols[v.vals[i]]);
		}
		return 0;
	}
	/* NCOMP must be 1. The T.88 sample software (Annex K, conformance
	   stream TT8) codes the RGB values of the instances (NCOMP 3) in
	   the place of palette IDs: use them as colours */
	if (v.ncomp < 3)
		return -1;
	for (i = 0; i < ninst; i++)
		cols->push_back(to_rgb(&v.vals[i * v.ncomp], v.ncomp, v.complen));
	return 0;
}

/* decode a text region segment (7.4.3) */
static s16 seg_text(Jbig2State *st, std::vector<Jbig2Page> &pages,
		    Segment &s, const unsigned char *d, size_t len, s64 *budget)
{
	RegionInfo ri;
	TextParams p;
	TextCx cx;
	std::vector<MqCx> gr;
	std::vector<Sym> syms;
	std::vector<Segment *> tabs = referred(st, s, SEG_TABLES);
	std::vector<Jbig2Instance> inst;
	std::vector<u32> sbfgcol;
	HuffTable symcodes;
	SampleCodes sids;
	Jbig2Bitmap bm, loose_bm;
	std::vector<Jbig2Instance> loose_inst;
	std::vector<TapeEv> loose_tape;
	s16 have_loose = 0;
	MqDec m;
	BitIn in;
	size_t pos = 19, k = 0;
	u16 f, hf = 0;
	s16 ds;

	if (region_parse(d, len, &ri) < 0 || len < 19)
		return -1;
	f = be16(d + 17);
	p.huff = f & 1;
	p.refine = (f >> 1) & 1;
	p.strips = 1 << ((f >> 2) & 3);
	p.refcorner = (f >> 4) & 3;
	p.transposed = (f >> 6) & 1;
	p.combop = (f >> 7) & 3;
	p.defpixel = (f >> 9) & 1;
	ds = (f >> 10) & 31;
	p.dsoffset = ds >= 16 ? ds - 32 : ds;
	p.rtemplate = (f >> 15) & 1;
	if (p.huff) {
		if (len < pos + 2)
			return -1;
		hf = be16(d + pos);
		pos += 2;
	}
	if (p.refine && !p.rtemplate) {
		if (len < pos + 4)
			return -1;
		p.ratx[0] = (s8)d[pos];
		p.raty[0] = (s8)d[pos + 1];
		p.ratx[1] = (s8)d[pos + 2];
		p.raty[1] = (s8)d[pos + 3];
		pos += 4;
	}
	if (len < pos + 4)
		return -1;
	p.ninst = be32(d + pos);
	pos += 4;
	if (ri.colext) {
		/* the colour section (6.4.12) is at the end of the data:
		   SBCOLSECTSIZE (its size with this field) is the last 4
		   octets */
		u32 csz;
		if (len < pos + 4)
			return -1;
		csz = be32(d + len - 4);
		if (csz < 4 || csz > len - pos)
			return -1;
		if (text_colours(st, s, d + len - csz, csz - 4, p.ninst,
				 &sbfgcol) < 0)
			return -1;
		len -= csz;
	}
	for (Segment *dd : referred(st, s, SEG_SYMBOL_DICT))
		syms.insert(syms.end(), dd->syms.begin(), dd->syms.end());
	if (syms.size() > MAX_SYMBOLS)
		return -1;
	p.syms = &syms;
	p.w = ri.w;
	p.h = ri.h;
	tape_range(pos, len);
	for (s16 pass = 0;; pass++) {
		s16 bad = 0;
		k = 0;
		if (tape_on())
			g_tape->clear();
		cx = TextCx();
		gr.clear();
		inst.clear();
		cx.gr = &gr;
		if (p.huff) {
			static const s16 fs_t[4] = {6, 7, 0, -1}, ds_t[4] = {8, 9, 10, -1};
			static const s16 dt_t[4] = {11, 12, 13, -1}, r_t[4] = {14, 15, 0, -1};
			const HuffTable **rt[4] = {&p.rdw, &p.rdh, &p.rdx, &p.rdy};
			s16 sel, j;
			sel = fs_t[hf & 3];
			p.fs = sel > 0 ? std_table(sel) : sel < 0 ? next_table(tabs, &k) : nullptr;
			sel = ds_t[(hf >> 2) & 3];
			p.ds = sel > 0 ? std_table(sel) : next_table(tabs, &k);
			sel = dt_t[(hf >> 4) & 3];
			p.dt = sel > 0 ? std_table(sel) : next_table(tabs, &k);
			for (j = 0; j < 4; j++) {
				sel = r_t[(hf >> (6 + 2 * j)) & 3];
				*rt[j] = sel > 0 ? std_table(sel)
					: sel < 0 ? next_table(tabs, &k) : nullptr;
			}
			p.rsize = (hf >> 14) & 1 ? next_table(tabs, &k) : std_table(1);
			if (!p.fs || !p.ds || !p.dt || !p.rsize ||
			    (p.refine && (!p.rdw || !p.rdh || !p.rdx || !p.rdy)))
				return -1;
			in = BitIn();
			in.d = d + pos;
			in.len = len - pos;
			if (p.sample) {
				if (sample_symcodes(&in, (u32)syms.size(), &sids) < 0)
					bad = 1;
				p.sids = &sids;
			} else if (symcodes_parse(&in, (u32)syms.size(), &symcodes) < 0) {
				bad = 1;
			}
			p.symcodes = &symcodes;
		} else {
			p.codelen = log2up(syms.size());
			if (p.codelen > MAX_SYMCODELEN)
				return -1;
			m.init(d + pos, len - pos);
		}
		if (!bad && text_decode(&m, &in, &cx, p, &bm, &inst, budget) == 0) {
			/* Huffman data must end at the end of the segment data.
			   If it does not, the region can be from the sample
			   software: keep this result for the case that the
			   other passes do not decode */
			if (!p.huff || p.sample || (in.pos + 7) / 8 == in.len)
				break;
			if (!have_loose) {
				have_loose = 1;
				loose_bm = bm;
				loose_inst = inst;
				if (tape_on())
					loose_tape = g_tape->ev;
			}
		}
		/* a text region must refer to its symbol dictionaries. Some
		   encoders (the T.88 sample software of Annex K) do not. If such a
		   region does not decode, decode it again with the dictionaries
		   that came before it, of its page or of no page, in the order of
		   their segment numbers (pass 1). If it still does not decode
		   (or an earlier segment decoded only as the sample software
		   decodes it), decode it as the sample software does, with the
		   symbols of that software (pass 2; refer to text_decode()). */
		if (pass == 0 && s.refs.empty() && !st->sample &&
		    earlier_dicts(st, s, &syms))
			continue;
		if (pass < 2 && !st->sample_syms.empty()) {
			pass = 1;
			p.sample = 1;
			syms = st->sample_syms;
			continue;
		}
		if (!have_loose)
			return -1;
		bm = std::move(loose_bm);
		inst = std::move(loose_inst);
		if (tape_on())
			g_tape->ev = std::move(loose_tape);
		p.sample = 0;
		break;
	}
	if (p.sample)
		st->sample = 1;
	if (ri.colext) {
		if (inst.size() != sbfgcol.size())
			return -1;
		for (size_t i = 0; i < inst.size(); i++)
			inst[i].colour = sbfgcol[i];
	}
	if (s.type != SEG_TEXT_INTERMEDIATE) {
		Jbig2Page *pg = page_of(pages, s.page);
		RegionColour rc;
		s16 r;
		if (!pg)
			return -1;
		rc.inst = &inst;
		r = region_done(st, pages, s, ri, &bm, 0, budget,
				ri.colext ? &rc : nullptr);
		for (auto &i : inst) {
			i.x += ri.x;
			i.y += ri.y;
			pg->instances.push_back(i);
		}
		return r;
	}
	/* (an intermediate region keeps no colour) */
	return region_done(st, pages, s, ri, &bm, 1, budget);
}

/* decode a pattern dictionary segment (7.4.4).  Its pels count against
   *budget. */
static s16 seg_pattern(Segment &s, const unsigned char *d, size_t len,
		       s64 *budget)
{
	if (len < 7)
		return -1;
	*budget -= ((s64)std::min<u32>(be32(d + 3), MAX_SYMBOLS) + 1) *
		(d[1] * d[2] + 1);
	if (*budget < 0)
		return -1;
	tape_range(7, len);
	return pattern_decode(d + 7, len - 7, d[0] & 1, (d[0] >> 1) & 3,
			      d[1], d[2], be32(d + 3), &s.syms);
}

/* decode a halftone region segment (7.4.5) */
static s16 seg_halftone(Jbig2State *st, std::vector<Jbig2Page> &pages,
			Segment &s, const unsigned char *d, size_t len,
			s64 *budget)
{
	RegionInfo ri;
	HalfParams p;
	Jbig2Bitmap bm;
	std::vector<Segment *> pd = referred(st, s, SEG_PATTERN_DICT);
	Jbig2Page *pg;
	if (region_parse(d, len, &ri) < 0 || len < 38 || pd.empty() ||
	    pd[0]->syms.empty())
		return -1;
	p.w = ri.w;
	p.h = ri.h;
	p.mmr = d[17] & 1;
	p.tmpl = (d[17] >> 1) & 3;
	p.skip = (d[17] >> 3) & 1;
	p.combop = (d[17] >> 4) & 7;
	p.defpixel = (d[17] >> 7) & 1;
	if (p.combop > OP_REPLACE)
		return -1;
	p.gw = be32(d + 18);
	p.gh = be32(d + 22);
	p.gx = (s32)be32(d + 26);
	p.gy = (s32)be32(d + 30);
	p.rx = (s16)be16(d + 34);
	p.ry = (s16)be16(d + 36);
	p.pats = &pd[0]->syms;
	tape_range(38, len);
	if (halftone_decode(d + 38, len - 38, p, &bm, budget) < 0)
		return -1;
	if (s.type != SEG_HALFTONE_INTERMEDIATE && (pg = page_of(pages, s.page)))
		pg->text_only = 0;
	return region_done(st, pages, s, ri, &bm,
			   s.type == SEG_HALFTONE_INTERMEDIATE, budget);
}

/* decode a generic region segment (7.4.6); rows is the row count of a
   segment of unknown length (-1 if not).  Its pels count against
   *budget. */
static s16 seg_generic(Jbig2State *st, std::vector<Jbig2Page> &pages,
		       Segment &s, const unsigned char *d, size_t len, s32 rows,
		       s64 *budget)
{
	RegionInfo ri;
	RegionColour rc;
	GenParams p;
	Jbig2Bitmap bm;
	Jbig2Page *pg;
	size_t pos = 18;
	s16 i;
	if (region_parse(d, len, &ri) < 0 || len < 18)
		return -1;
	if (ri.colext) {
		/* GBFGCOLID (6.2.7): the last 4 octets */
		std::vector<u32> gbcols;
		u32 id;
		if (len < pos + 4)
			return -1;
		id = be32(d + len - 4);
		len -= 4;
		region_colours(st, s, &gbcols);
		if (id >= gbcols.size())
			return -1;
		rc.fg = gbcols[id];
	}
	if (rows >= 0 && rows < ri.h)
		ri.h = rows;
	p.mmr = d[17] & 1;
	p.tmpl = (d[17] >> 1) & 3;
	p.tpgd = (d[17] >> 3) & 1;
	/* EXTTEMPLATE (2018 edition): template 0 only */
	p.ext = p.tmpl == 0 && ((d[17] >> 4) & 1);
	p.w = ri.w;
	p.h = ri.h;
	/* (the pels of the region count against the work limit) */
	*budget -= (s64)p.w * p.h + 1;
	if (*budget < 0)
		return -1;
	if (p.mmr) {
		tape_range(pos, len);
		if (generic_mmr(d + pos, len - pos, p.w, p.h, &bm, nullptr) < 0)
			return -1;
	} else {
		s16 n = p.tmpl ? 1 : p.ext ? 12 : 4;
		MqDec m;
		std::vector<MqCx> cx;
		if (len < pos + 2 * n)
			return -1;
		for (i = 0; i < n; i++) {
			p.atx[i] = (s8)d[pos++];
			p.aty[i] = (s8)d[pos++];
		}
		tape_range(pos, len);
		m.init(d + pos, len - pos);
		if (generic_decode(&m, &cx, p, &bm) < 0)
			return -1;
	}
	pg = page_of(pages, s.page);
	/* the T.88 sample software (Annex K) does not draw a generic
	   region that is not coloured on a coloured page */
	if (st->sample && pg && pg->coloured && !ri.colext &&
	    s.type != SEG_GENERIC_INTERMEDIATE)
		return 0;
	if (s.type != SEG_GENERIC_INTERMEDIATE && pg)
		pg->text_only = 0;
	return region_done(st, pages, s, ri, &bm,
			   s.type == SEG_GENERIC_INTERMEDIATE, budget,
			   ri.colext ? &rc : nullptr);
}

/* decode a generic refinement region segment (7.4.7).  Its pels count
   against *budget. */
static s16 seg_refine(Jbig2State *st, std::vector<Jbig2Page> &pages,
		      Segment &s, const unsigned char *d, size_t len,
		      s64 *budget)
{
	RegionInfo ri;
	RefParams p;
	Jbig2Bitmap bm, ref;
	std::shared_ptr<Jbig2Bitmap> keep;
	Segment *from = nullptr;
	MqDec m;
	std::vector<MqCx> cx;
	Jbig2Page *pg = page_of(pages, s.page);
	size_t pos = 18;
	if (region_parse(d, len, &ri) < 0 || len < 18 || !pg)
		return -1;
	p.tmpl = d[17] & 1;
	p.tpgr = (d[17] >> 1) & 1;
	if (!p.tmpl) {
		if (len < pos + 4)
			return -1;
		p.atx[0] = (s8)d[pos];
		p.aty[0] = (s8)d[pos + 1];
		p.atx[1] = (s8)d[pos + 2];
		p.aty[1] = (s8)d[pos + 3];
		pos += 4;
	}
	p.w = ri.w;
	p.h = ri.h;
	*budget -= (s64)p.w * p.h + 1;
	if (*budget < 0)
		return -1;
	for (u32 r : s.refs) {
		auto it = st->segs.find(r);
		if (it != st->segs.end() && it->second.aux) {
			from = &it->second;
			break;
		}
	}
	if (from) {
		keep = from->aux;
		from->aux.reset();
		p.ref = keep.get();
	} else {
		crop(pg->bitmap, ri.x, ri.y, ri.w, ri.h, &ref);
		p.ref = &ref;
	}
	tape_range(pos, len);
	m.init(d + pos, len - pos);
	if (refine_decode(&m, &cx, p, &bm) < 0)
		return -1;
	if (s.type != SEG_REFINE_INTERMEDIATE)
		pg->text_only = 0;
	return region_done(st, pages, s, ri, &bm,
			   s.type == SEG_REFINE_INTERMEDIATE, budget);
}

/* decode a page information segment (7.4.8).  The page's pels count
   against *budget. */
static s16 seg_page(Jbig2State *st, std::vector<Jbig2Page> &pages,
		    Segment &s, const unsigned char *d, size_t len, s64 *budget)
{
	Jbig2Page pg;
	PageState ps;
	u32 w, h;
	u16 striping;
	if (len < 19 || page_of(pages, s.page))
		return -1;
	w = be32(d);
	h = be32(d + 4);
	pg.number = s.page;
	pg.xres = be32(d + 8);
	pg.yres = be32(d + 12);
	ps.default_pixel = (d[16] >> 2) & 1;
	pg.coloured = (d[16] >> 7) & 1;
	striping = be16(d + 17);
	if (h == 0xffffffff) {
		ps.unknown_height = 1;
		h = 0;
		if (!(striping & 0x8000))
			return -1;
	}
	if (pages.size() >= 1024 || w > 0x7fffffff || h > 0x7fffffff ||
	    (s64)w * h > *budget ||
	    pg.bitmap.init((s32)w, (s32)h, (unsigned char)ps.default_pixel) < 0)
		return -1;
	*budget -= (s64)w * h;
	pages.push_back(std::move(pg));
	st->page_state[s.page] = ps;
	return 0;
}

/* decode a segment of len octets at d */
static s16 seg_decode(Jbig2State *st, std::vector<Jbig2Page> &pages,
		      Segment &s, const unsigned char *d, size_t len, s32 rows,
		      s64 *budget)
{
	Jbig2Page *pg;
	PageState *ps;
	switch (s.type) {
	case SEG_SYMBOL_DICT:
		return seg_dict(st, s, d, len, budget);
	case SEG_TEXT_INTERMEDIATE:
	case SEG_TEXT:
	case SEG_TEXT_LOSSLESS:
		return seg_text(st, pages, s, d, len, budget);
	case SEG_PATTERN_DICT:
		return seg_pattern(s, d, len, budget);
	case SEG_HALFTONE_INTERMEDIATE:
	case SEG_HALFTONE:
	case SEG_HALFTONE_LOSSLESS:
		return seg_halftone(st, pages, s, d, len, budget);
	case SEG_GENERIC_INTERMEDIATE:
	case SEG_GENERIC:
	case SEG_GENERIC_LOSSLESS:
		return seg_generic(st, pages, s, d, len, rows, budget);
	case SEG_REFINE_INTERMEDIATE:
	case SEG_REFINE:
	case SEG_REFINE_LOSSLESS:
		return seg_refine(st, pages, s, d, len, budget);
	case SEG_PAGE_INFO:
		return seg_page(st, pages, s, d, len, budget);
	case SEG_END_OF_PAGE:
		pg = page_of(pages, s.page);
		if (!pg)
			return -1;
		ps = &st->page_state[s.page];
		if (ps->unknown_height && ps->end_row >= 0 &&
		    ps->end_row + 1 < pg->bitmap.h) {
			pg->bitmap.h = ps->end_row + 1;
			pg->bitmap.px.resize((size_t)pg->bitmap.h * pg->bitmap.w);
			if (!pg->colour.empty())
				pg->colour.resize(pg->bitmap.px.size());
		}
		pg->done = 1;
		return 0;
	case SEG_END_OF_STRIPE:
		pg = page_of(pages, s.page);
		if (!pg || len < 4)
			return -1;
		ps = &st->page_state[s.page];
		ps->end_row = (s32)std::min<u32>(be32(d), 0x7ffffffe);
		return page_grow(pg, ps, (s64)ps->end_row + 1, budget);
	case SEG_END_OF_FILE:
		st->eof = 1;
		return 0;
	case SEG_TABLES:
		if (table_parse(d, len, &s.table) < 0)
			return -1;
		s.has_table = 1;
		return 0;
	case SEG_COLOUR_PALETTE:
		return seg_palette(s, d, len);
	default:
		return 0;               /* profiles, extensions, ... */
	}
}

/* parse a segment header (7.2) from len octets at d into s; *dlen gets
   its data length and *hlen the header length */
static s16 header_parse(const unsigned char *d, size_t len, Segment *s,
			u32 *dlen, size_t *hlen)
{
	size_t p = 5;
	u32 nref, k, rsize;
	s16 pa4;
	if (len < 11)
		return -1;
	s->number = be32(d);
	s->type = d[4] & 63;
	pa4 = (d[4] >> 6) & 1;
	nref = d[5] >> 5;
	if (nref == 7) {
		if (len < p + 4)
			return -1;
		nref = be32(d + p) & 0x1fffffff;
		if (nref > len)
			return -1;
		p += 4 + (nref + 8) / 8;
	} else {
		p++;
	}
	rsize = s->number <= 256 ? 1 : s->number <= 65536 ? 2 : 4;
	if ((u64)p + (u64)nref * rsize + (pa4 ? 4 : 1) + 4 > len)
		return -1;
	s->refs.clear();
	for (k = 0; k < nref; k++) {
		u32 r = rsize == 1 ? d[p] : rsize == 2 ? be16(d + p) : be32(d + p);
		s->refs.push_back(r);
		p += rsize;
	}
	s->page = pa4 ? be32(d + p) : d[p];
	p += pa4 ? 4 : 1;
	*dlen = be32(d + p);
	*hlen = p + 4;
	return 0;
}

/* the data length of an immediate generic region segment of unknown
   length (7.2.7), at d with len octets left; *rows gets its row count */
static s16 unknown_length(const unsigned char *d, size_t len, u32 *dlen,
			  s32 *rows)
{
	size_t i, start;
	s16 mmr;
	if (len < 18)
		return -1;
	mmr = d[17] & 1;
	start = 18 + (mmr ? 0 : ((d[17] >> 1) & 3) ? 2 : ((d[17] >> 4) & 1) ? 24 : 8);
	for (i = start; i + 6 <= len; i++)
		if ((mmr && d[i] == 0 && d[i + 1] == 0) ||
		    (!mmr && d[i] == 0xff && d[i + 1] == 0xac)) {
			u32 r = be32(d + i + 2);
			if (r > 0x7fffffff)
				return -1;
			*rows = (s32)r;
			/* a coloured region: GBFGCOLID follows */
			*dlen = (u32)(i + 6 + ((d[16] & 8) ? 4 : 0));
			return *dlen <= len ? 0 : -1;
		}
	return -1;
}

/* the page as RGB; see jbig2.h */
void jbig2_page_rgb(const Jbig2Page &pg, std::vector<unsigned char> *rgb)
{
	const Jbig2Bitmap &b = pg.bitmap;
	const s16 col = pg.colour.size() == b.px.size();
	rgb->resize(b.px.size() * 3);
	for (size_t i = 0; i < b.px.size(); i++) {
		u32 c = b.px[i] ? 0x000000 : 0xffffff;
		if (col && pg.colour[i] != JBIG2_NO_COLOUR)
			c = pg.colour[i];
		(*rgb)[3 * i] = (unsigned char)(c >> 16);
		(*rgb)[3 * i + 1] = (unsigned char)(c >> 8);
		(*rgb)[3 * i + 2] = (unsigned char)c;
	}
}

/* a colour of the default colour set; see jbig2.h */
u32 jbig2_default_colour(u32 i)
{
	return i < 32 ? default_colours[i] : JBIG2_NO_COLOUR;
}

/* a decoder with no segments and no pages; see jbig2.h */
Jbig2Decoder::Jbig2Decoder() : st(new Jbig2State)
{
}

Jbig2Decoder::~Jbig2Decoder() = default;

/* decode more data; see jbig2.h */
s16 Jbig2Decoder::decode(const unsigned char *data, size_t len)
{
	size_t p = 0;
	s16 random = 0;
	std::vector<std::pair<Segment, u32>> heads;

	if (len >= 9 && !memcmp(data, file_id, 8)) {
		u8 flags = data[8];
		p = 9;
		if (!(flags & 2))
			p += 4;
		random = !(flags & 1);
		if (p > len)
			return -1;
	}
	if (random) {
		/* D.2: all the headers, then all the data */
		size_t q;
		for (;;) {
			Segment s;
			u32 dlen;
			size_t hlen;
			if (p >= len)
				break;
			if (header_parse(data + p, len - p, &s, &dlen, &hlen) < 0 ||
			    dlen == 0xffffffff)
				return -1;
			p += hlen;
			heads.push_back({s, dlen});
			if (s.type == SEG_END_OF_FILE || heads.size() > 65536)
				break;
		}
		if (heads.empty() || heads.back().first.type != SEG_END_OF_FILE)
			return -1;      /* (D.2: it must end with one) */
		q = p;
		for (auto &h : heads) {
			Segment &s = st->segs[h.first.number];
			s = h.first;
			if (h.second > len - q)
				return -1;
			if (seg_decode(st.get(), pages, s, data + q, h.second, -1,
				       &budget) < 0)
				return -1;
			q += h.second;
		}
		return 0;
	}
	/* D.1 and D.3: each header with its data */
	while (p < len && !st->eof) {
		Segment hs;
		u32 dlen;
		size_t hlen;
		s32 rows = -1;
		if (header_parse(data + p, len - p, &hs, &dlen, &hlen) < 0)
			return -1;
		p += hlen;
		if (dlen == 0xffffffff) {
			if (hs.type != SEG_GENERIC ||
			    unknown_length(data + p, len - p, &dlen, &rows) < 0)
				return -1;
		}
		if (dlen > len - p)
			return -1;
		Segment &s = st->segs[hs.number];
		s = hs;
		if (seg_decode(st.get(), pages, s, data + p, dlen, rows, &budget) < 0)
			return -1;
		p += dlen;
	}
	return 0;
}


/*
 *    the encoder
 */

/* append a segment (7.2): its header, then data; *number is its segment
   number, and goes up by one */
static void put_segment(std::vector<unsigned char> *o, u32 *number,
			unsigned char type, u32 page,
			const std::vector<u32> &refs,
			const std::vector<unsigned char> &data)
{
	u32 n = (*number)++;
	put32(o, n);
	o->push_back(type | (page > 255 ? 0x40 : 0));
	o->push_back((unsigned char)(refs.size() << 5));
	for (u32 r : refs) {
		if (n <= 256)
			o->push_back((unsigned char)r);
		else if (n <= 65536)
			put16(o, (u16)r);
		else
			put32(o, r);
	}
	if (page > 255)
		put32(o, page);
	else
		o->push_back((unsigned char)page);
	put32(o, (u32)data.size());
	o->insert(o->end(), data.begin(), data.end());
}

/* the region segment flags of a coloured region (7.4.1.5): COLEXTFLAG,
   and the operator REPLACE that Amendment 3 requires */
#define REGION_COLOURED  (8 | OP_REPLACE)

/* append a region segment information field (7.4.1), with the region
   segment flags flags */
static void put_region(std::vector<unsigned char> *o, s32 w, s32 h, s32 x,
		       s32 y, unsigned char flags = OP_OR)
{
	put32(o, (u32)w);
	put32(o, (u32)h);
	put32(o, (u32)x);
	put32(o, (u32)y);
	o->push_back(flags);
}

/* Huffman code lengths (up to maxlen bits) for the symbols that have a
   count in freq; 0 for the others */
static void huff_lengths(const std::vector<u64> &freq, u32 maxlen,
			 std::vector<unsigned char> *len)
{
	std::vector<u64> f(freq);
	std::vector<u32> used;
	size_t i;
	len->assign(freq.size(), 0);
	for (i = 0; i < f.size(); i++)
		if (f[i])
			used.push_back((u32)i);
	if (used.size() == 1)
		(*len)[used[0]] = 1;
	if (used.size() < 2)
		return;
	for (;;) {
		/* the Huffman tree: nodes 0 .. n-1 are the leaves */
		size_t n = used.size(), k;
		std::vector<u64> w(2 * n);
		std::vector<s32> parent(2 * n, -1);
		std::vector<u32> heap;
		u32 next = (u32)n, maxd = 0;
		for (k = 0; k < n; k++) {
			w[k] = f[used[k]];
			heap.push_back((u32)k);
		}
		/* (ties by node number: the heap functions of each C++
		   library then give the same tree) */
		auto cmp = [&w](u32 a, u32 b) {
			return w[a] != w[b] ? w[a] > w[b] : a > b;
		};
		std::make_heap(heap.begin(), heap.end(), cmp);
		while (heap.size() > 1) {
			u32 a, b;
			std::pop_heap(heap.begin(), heap.end(), cmp);
			a = heap.back();
			heap.pop_back();
			std::pop_heap(heap.begin(), heap.end(), cmp);
			b = heap.back();
			heap.pop_back();
			w[next] = w[a] + w[b];
			parent[a] = parent[b] = (s32)next;
			heap.push_back(next++);
			std::push_heap(heap.begin(), heap.end(), cmp);
		}
		for (k = 0; k < n; k++) {
			u32 d = 0;
			for (s32 q = parent[k]; q >= 0; q = parent[q])
				d++;
			(*len)[used[k]] = (unsigned char)std::min<u32>(d, 255);
			maxd = std::max(maxd, d);
		}
		if (maxd <= maxlen)
			return;
		for (u32 u : used)
			f[u] = std::max<u64>(1, f[u] / 2);
	}
}

/* a table of the prefix codes of lens (B.3), for encoding */
static void table_of(const std::vector<unsigned char> &lens, HuffTable *t)
{
	t->lines.resize(lens.size());
	for (size_t i = 0; i < lens.size(); i++)
		t->lines[i] = {(s32)i, lens[i], 0, LINE_NORMAL};
	t->build();
}

/* append a symbol ID Huffman table (7.4.3.1.7) for symbol code lengths
   lens; the bits end on an octet boundary */
static void put_symcodes(BitOut *b, const std::vector<unsigned char> &lens)
{
	struct Run {
		u32 code, extra, bits;
	};
	std::vector<Run> runs;
	std::vector<u64> freq(35, 0);
	std::vector<unsigned char> rlen;
	HuffTable rc;
	size_t i = 0, n = lens.size();
	while (i < n) {
		u32 l = lens[i], run = 1;
		while (i + run < n && lens[i + run] == l)
			run++;
		if (l == 0) {
			while (run >= 11) {
				u32 r = std::min<u32>(run, 138);
				runs.push_back({34, r - 11, 7});
				run -= r;
				i += r;
			}
			if (run >= 3) {
				runs.push_back({33, run - 3, 3});
				i += run;
				run = 0;
			}
			for (; run; run--, i++)
				runs.push_back({0, 0, 0});
		} else {
			runs.push_back({l, 0, 0});
			i++;
			run--;
			while (run >= 3) {
				u32 r = std::min<u32>(run, 6);
				runs.push_back({32, r - 3, 2});
				run -= r;
				i += r;
			}
			for (; run; run--, i++)
				runs.push_back({l, 0, 0});
		}
	}
	for (auto &r : runs)
		freq[r.code]++;
	huff_lengths(freq, 15, &rlen);
	for (i = 0; i < 35; i++)
		b->put(rlen[i], 4);
	table_of(rlen, &rc);
	for (auto &r : runs) {
		b->put(rc.codes[r.code], rc.lines[r.code].plen);
		b->put(r.extra, (s16)r.bits);
	}
	b->align();
}

/* a connected part of the image (8 connected black pels) */
struct Part {
	s32 x, y;                       /* the top left of its bitmap */
	u32 sym;                        /* its symbol (dictionary order) */
};

/* a string that is the same for two bitmaps only if they are the same */
static std::string sym_key(const Jbig2Bitmap &b)
{
	std::string key((const char *)&b.w, sizeof(b.w));
	key.append((const char *)&b.h, sizeof(b.h));
	key.append((const char *)b.px.data(), b.px.size());
	return key;
}

/* the connected parts of bm, each with its own bitmap (the pels of the
   part only); syms gets the different bitmaps */
static s16 find_parts(const Jbig2Bitmap &bm, std::vector<Part> *parts,
		      std::vector<std::shared_ptr<Jbig2Bitmap>> *syms)
{
	std::vector<unsigned char> seen(bm.px.size(), 0);
	std::vector<size_t> stack, pels;
	std::unordered_map<std::string, u32> index;
	s32 x, y;
	for (y = 0; y < bm.h; y++)
		for (x = 0; x < bm.w; x++) {
			size_t i0 = (size_t)y * bm.w + x;
			s32 x0 = x, x1 = x, y0 = y, y1 = y;
			if (!bm.px[i0] || seen[i0])
				continue;
			stack.assign(1, i0);
			pels.clear();
			seen[i0] = 1;
			while (!stack.empty()) {
				size_t i = stack.back();
				s32 px = (s32)(i % bm.w), py = (s32)(i / bm.w), dx, dy;
				stack.pop_back();
				pels.push_back(i);
				x0 = std::min(x0, px);
				x1 = std::max(x1, px);
				y0 = std::min(y0, py);
				y1 = std::max(y1, py);
				for (dy = -1; dy <= 1; dy++)
					for (dx = -1; dx <= 1; dx++) {
						s32 nx = px + dx, ny = py + dy;
						size_t j;
						if (nx < 0 || ny < 0 || nx >= bm.w || ny >= bm.h)
							continue;
						j = (size_t)ny * bm.w + nx;
						if (bm.px[j] && !seen[j]) {
							seen[j] = 1;
							stack.push_back(j);
						}
					}
			}
			auto s = std::make_shared<Jbig2Bitmap>();
			if (s->init(x1 - x0 + 1, y1 - y0 + 1, 0) < 0)
				return -1;
			for (size_t i : pels)
				s->px[(size_t)((s32)(i / bm.w) - y0) * s->w +
				      ((s32)(i % bm.w) - x0)] = 1;
			std::string key = sym_key(*s);
			auto it = index.find(key);
			u32 id;
			if (it == index.end()) {
				id = (u32)syms->size();
				if (id >= MAX_SYMBOLS)
					return -1;
				index.emplace(std::move(key), id);
				syms->push_back(s);
			} else {
				id = it->second;
			}
			parts->push_back({x0, y0, id});
		}
	return 0;
}

/* the data part of a symbol dictionary segment of syms (in dictionary
   order: by height, then by width) */
static void put_dict(const std::vector<std::shared_ptr<Jbig2Bitmap>> &syms,
		     s16 huff, std::vector<unsigned char> *o)
{
	u32 n = (u32)syms.size(), i = 0, k;
	s32 prevh = 0;
	put16(o, huff ? 1 : 2 << 10);   /* SDHUFF, or SDTEMPLATE 2 */
	if (!huff) {
		o->push_back(2);        /* SDATX1, SDATY1: the nominal A1 */
		o->push_back(0xff);
	}
	put32(o, n);
	put32(o, n);
	if (huff) {
		BitOut b;
		while (i < n) {
			s32 h = syms[i]->h, prevw = 0;
			u32 first = i;
			s64 totw = 0;
			std::vector<unsigned char> mmr, bits;
			Jbig2Bitmap bhc;
			std_table(4)->encode(&b, h - prevh, 0);
			prevh = h;
			for (; i < n && syms[i]->h == h; i++) {
				std_table(2)->encode(&b, syms[i]->w - prevw, 0);
				prevw = syms[i]->w;
				totw += syms[i]->w;
			}
			std_table(2)->encode(&b, 0, 1);
			bhc.init((s32)totw, h, 0);
			for (k = first, totw = 0; k < i; k++) {
				compose(&bhc, *syms[k], (s32)totw, 0, OP_OR);
				totw += syms[k]->w;
			}
			pack(bhc, &bits);
			if (bhc.w <= 32000)
				t4_mmr_encode(bits.data(), bhc.w, bhc.h, 0, &mmr);
			if (!mmr.empty() && mmr.size() < bits.size()) {
				std_table(1)->encode(&b, (s32)mmr.size(), 0);
			} else {
				mmr.swap(bits);
				std_table(1)->encode(&b, 0, 0);
			}
			b.align();
			b.buf.insert(b.buf.end(), mmr.begin(), mmr.end());
			b.n += 8 * mmr.size();
		}
		std_table(1)->encode(&b, 0, 0);       /* none of SDINSYMS */
		std_table(1)->encode(&b, (s32)n, 0);  /* all the new ones */
		o->insert(o->end(), b.buf.begin(), b.buf.end());
	} else {
		MqEnc e;
		IaCx iadh, iadw, iaex;
		std::vector<MqCx> gb;
		GenParams gp;
		gp.tmpl = 2;
		gp.atx[0] = 2;
		gp.aty[0] = -1;
		e.init();
		while (i < n) {
			s32 h = syms[i]->h, prevw = 0;
			ia_encode(&e, &iadh, h - prevh, 0);
			prevh = h;
			for (; i < n && syms[i]->h == h; i++) {
				ia_encode(&e, &iadw, syms[i]->w - prevw, 0);
				prevw = syms[i]->w;
				generic_encode(&e, &gb, gp, *syms[i]);
			}
			ia_encode(&e, &iadw, 0, 1);
		}
		ia_encode(&e, &iaex, 0, 0);
		ia_encode(&e, &iaex, (s32)n, 0);
		e.flush(o);
	}
}

/* an instance in a text region: its S and T (REFCORNER BOTTOMLEFT),
   symbol, and the bitmap that it draws (the symbol, or the refinement
   of the symbol if ri is 1) */
struct TextInst {
	s32 s, t, strip;
	u32 sym;
	u32 col;                        /* its colour palette ID */
	size_t order;
	s16 ri;
	const Jbig2Bitmap *bm;
};

/* the parameters of the refinement of instance t of symbol ref
   (6.4.11): RDW, RDH (RDX and RDY are 0) */
static void inst_refine(const TextInst &t, const Jbig2Bitmap &ref,
			RefParams *rp, s32 *rdw, s32 *rdh)
{
	*rdw = t.bm->w - ref.w;
	*rdh = t.bm->h - ref.h;
	rp->tmpl = 0;
	rp->w = t.bm->w;
	rp->h = t.bm->h;
	rp->ref = &ref;
	rp->dx = half_down(*rdw);
	rp->dy = half_down(*rdh);
	rp->atx[0] = rp->atx[1] = -1;
	rp->aty[0] = rp->aty[1] = -1;
}

/* the data part of a text region segment for instances ins of region
   (0, top) w by rows, with the dictionary symbols syms; with refinement
   (SBREFINE) if refine is 1; coloured (COLEXTFLAG 1, with the colour
   section of 6.4.12) if colour is 1 */
static void put_text(std::vector<TextInst> &ins, s32 w, s32 rows, s32 top,
		     const std::vector<std::shared_ptr<Jbig2Bitmap>> &syms,
		     s16 huff, s16 refine, s16 colour,
		     std::vector<unsigned char> *o)
{
	const s32 strips = 4;
	u32 nsyms = (u32)syms.size(), codelen = log2up(nsyms);
	s32 k0 = INT32_MAX, v0, prevk;
	size_t i;
	std::sort(ins.begin(), ins.end(), [](const TextInst &a, const TextInst &b) {
		if (a.strip != b.strip)
			return a.strip < b.strip;
		if (a.s != b.s)
			return a.s < b.s;
		return a.order < b.order;
	});
	for (auto &t : ins)
		k0 = std::min(k0, t.strip);
	v0 = std::max(1, 1 - k0);       /* initial STRIPT: -v0 strips */
	put_region(o, w, rows, 0, top, colour ? REGION_COLOURED : OP_OR);
	/* LOGSBSTRIPS 2, BOTTOMLEFT, OR, SBRTEMPLATE 0 */
	put16(o, (u16)(huff | refine << 1 | 2 << 2));
	if (huff)               /* B.6, B.8, B.11; B.15 for refinement */
		put16(o, refine ? 0x1540 : 0);
	if (refine) {           /* SBRAT: the nominal pels */
		o->push_back(0xff);
		o->push_back(0xff);
		o->push_back(0xff);
		o->push_back(0xff);
	}
	put32(o, (u32)ins.size());
	if (huff) {
		BitOut b;
		HuffTable ids;
		std::vector<MqCx> gr;
		std::vector<u64> freq(nsyms, 0);
		std::vector<unsigned char> lens;
		for (auto &t : ins)
			freq[t.sym]++;
		huff_lengths(freq, 31, &lens);
		put_symcodes(&b, lens);
		table_of(lens, &ids);
		s32 firsts = 0;
		std_table(11)->encode(&b, v0, 0);
		prevk = -v0;
		for (i = 0; i < ins.size();) {
			s32 k = ins[i].strip, curs = 0;
			s16 first = 1;
			std_table(11)->encode(&b, k - prevk, 0);
			prevk = k;
			for (; i < ins.size() && ins[i].strip == k; i++) {
				if (first) {
					std_table(6)->encode(&b, ins[i].s - firsts, 0);
					firsts = ins[i].s;
					first = 0;
				} else {
					std_table(8)->encode(&b, ins[i].s - curs, 0);
				}
				b.put((u32)(ins[i].t - k * strips), 2);
				b.put(ids.codes[ins[i].sym], ids.lines[ins[i].sym].plen);
				if (refine)
					b.put((u32)ins[i].ri, 1);
				if (ins[i].ri) {
					/* the refinement data: its own MQ coded
					   octets, after RSIZE (B.1) */
					RefParams rp;
					MqEnc sub;
					std::vector<unsigned char> rd;
					s32 rdw, rdh;
					inst_refine(ins[i], *syms[ins[i].sym], &rp, &rdw, &rdh);
					std_table(15)->encode(&b, rdw, 0);
					std_table(15)->encode(&b, rdh, 0);
					std_table(15)->encode(&b, 0, 0);
					std_table(15)->encode(&b, 0, 0);
					sub.init();
					refine_encode(&sub, &gr, rp, *ins[i].bm);
					sub.flush(&rd);
					std_table(1)->encode(&b, (s32)rd.size(), 0);
					b.align();
					b.buf.insert(b.buf.end(), rd.begin(), rd.end());
					b.n += 8 * rd.size();
				}
				curs = ins[i].s + ins[i].bm->w - 1;
			}
			std_table(8)->encode(&b, 0, 1);
		}
		o->insert(o->end(), b.buf.begin(), b.buf.end());
	} else {
		MqEnc e;
		IaCx dt, fs, ds, it, ri, rdw_cx, rdh_cx, rdx_cx, rdy_cx;
		std::vector<MqCx> id((size_t)1 << codelen, 0), gr;
		s32 firsts = 0;
		e.init();
		ia_encode(&e, &dt, v0, 0);
		prevk = -v0;
		for (i = 0; i < ins.size();) {
			s32 k = ins[i].strip, curs = 0;
			s16 first = 1;
			ia_encode(&e, &dt, k - prevk, 0);
			prevk = k;
			for (; i < ins.size() && ins[i].strip == k; i++) {
				if (first) {
					ia_encode(&e, &fs, ins[i].s - firsts, 0);
					firsts = ins[i].s;
					first = 0;
				} else {
					ia_encode(&e, &ds, ins[i].s - curs, 0);
				}
				ia_encode(&e, &it, ins[i].t - k * strips, 0);
				iaid_encode(&e, &id, codelen, ins[i].sym);
				if (refine)
					ia_encode(&e, &ri, ins[i].ri, 0);
				if (ins[i].ri) {
					RefParams rp;
					s32 rdw, rdh;
					inst_refine(ins[i], *syms[ins[i].sym], &rp, &rdw, &rdh);
					ia_encode(&e, &rdw_cx, rdw, 0);
					ia_encode(&e, &rdh_cx, rdh, 0);
					ia_encode(&e, &rdx_cx, 0, 0);
					ia_encode(&e, &rdy_cx, 0, 0);
					refine_encode(&e, &gr, rp, *ins[i].bm);
				}
				curs = ins[i].s + ins[i].bm->w - 1;
			}
			ia_encode(&e, &ds, 0, 1);
		}
		e.flush(o);
	}
	if (colour) {
		/* the colour section: the palette ID of each instance (T.45,
		   NCOMP 1, COMPLEN 1), then SBCOLSECTSIZE */
		T45Values v;
		std::vector<unsigned char> cs;
		v.ncomp = 1;
		v.complen = 1;
		for (auto &t : ins)
			v.vals.push_back(t.col);
		t45_encode(v, &cs);
		o->insert(o->end(), cs.begin(), cs.end());
		put32(o, (u32)cs.size() + 4);
	}
}

/* the nominal AT pels of the extended template (Table 5) */
static const s8 ext_at[12][2] = {
	{-2, 0}, {0, -2}, {-2, -1}, {-1, -2}, {1, -2}, {2, -1},
	{-3, 0}, {-4, 0}, {2, -2}, {3, -1}, {-2, -2}, {-3, -1}
};

/* the data part of a generic region segment for the stripe rows of bm
   from top: MMR, or arithmetic coding with GBTEMPLATE 2 or (ext 1) the
   extended template. If col is not JBIG2_NO_COLOUR, the region is
   coloured, with GBFGCOLID col. */
static s16 put_generic(const Jbig2Bitmap &bm, s32 top, s32 rows, s16 mmr,
		       s16 ext, u32 col, std::vector<unsigned char> *o)
{
	Jbig2Bitmap part;
	crop(bm, 0, top, bm.w, rows, &part);
	put_region(o, bm.w, rows, 0, top,
		   col != JBIG2_NO_COLOUR ? REGION_COLOURED : OP_OR);
	if (mmr) {
		std::vector<unsigned char> bits, data;
		if (bm.w > 32000)
			return -1;
		o->push_back(1);
		pack(part, &bits);
		t4_mmr_encode(bits.data(), part.w, part.h, 0, &data);
		o->insert(o->end(), data.begin(), data.end());
	} else if (ext) {
		MqEnc e;
		std::vector<MqCx> cx;
		GenParams gp;
		gp.tmpl = 0;
		gp.ext = 1;
		o->push_back(0x10);     /* GBTEMPLATE 0, EXTTEMPLATE, no TPGD */
		for (s16 i = 0; i < 12; i++) {
			gp.atx[i] = ext_at[i][0];
			gp.aty[i] = ext_at[i][1];
			o->push_back((unsigned char)ext_at[i][0]);
			o->push_back((unsigned char)ext_at[i][1]);
		}
		e.init();
		generic_encode(&e, &cx, gp, part);
		e.flush(o);
	} else {
		MqEnc e;
		std::vector<MqCx> cx;
		GenParams gp;
		gp.tmpl = 2;
		gp.atx[0] = 2;
		gp.aty[0] = -1;
		o->push_back(2 << 1);   /* GBTEMPLATE 2, no TPGD */
		o->push_back(2);
		o->push_back(0xff);
		e.init();
		generic_encode(&e, &cx, gp, part);
		e.flush(o);
	}
	if (col != JBIG2_NO_COLOUR)
		put32(o, col);  /* GBFGCOLID */
	return 0;
}

/* the weighted difference of a and b, with the pel (i, j) of b on the
   pel (i + ox, j + oy) of a. Each pel that is different counts 1, and 1
   more for each of its 8 neighbours that is different too. Returns -1
   as soon as the count is more than limit. */
static s64 sym_diff(const Jbig2Bitmap &a, const Jbig2Bitmap &b, s32 ox,
		    s32 oy, s64 limit)
{
	s32 x0 = std::min(0, ox), y0 = std::min(0, oy);
	s32 x1 = std::max(a.w, ox + b.w), y1 = std::max(a.h, oy + b.h);
	s32 w = x1 - x0, h = y1 - y0, x, y;
	std::vector<unsigned char> d((size_t)w * h);
	s64 n = 0;
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			unsigned char v = a.at(x + x0, y + y0) ^
					  b.at(x + x0 - ox, y + y0 - oy);
			d[(size_t)y * w + x] = v;
			n += v;
		}
	if (n > limit)
		return -1;
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			s32 i, j;
			if (!d[(size_t)y * w + x])
				continue;
			for (j = std::max(0, y - 1); j <= std::min(h - 1, y + 1); j++)
				for (i = std::max(0, x - 1); i <= std::min(w - 1, x + 1); i++)
					if ((i != x || j != y) && d[(size_t)j * w + i])
						n++;
			if (n > limit)
				return -1;
		}
	return n;
}

/* give each symbol of found a dictionary symbol: cls[i] is the index in
   reps of the symbol for found[i]. reps starts with the nshared symbols
   of a shared dictionary; the encoder adds the others. With permille 0
   only the same symbols match; else two symbols match if their sizes
   differ by 2 pels or fewer and their weighted difference (sym_diff,
   centres on the same pel) is permille a 1000 pels of the symbol or
   less. */
static void match_syms(const std::vector<std::shared_ptr<Jbig2Bitmap>> &found,
		       s32 permille, std::vector<u32> *cls,
		       std::vector<std::shared_ptr<Jbig2Bitmap>> *reps)
{
	std::unordered_map<std::string, u32> exact;
	std::map<std::pair<s32, s32>, std::vector<u32>> by_size;
	for (u32 i = 0; i < reps->size(); i++) {
		exact.emplace(sym_key(*(*reps)[i]), i);
		by_size[{(*reps)[i]->w, (*reps)[i]->h}].push_back(i);
	}
	cls->assign(found.size(), 0);
	for (u32 i = 0; i < found.size(); i++) {
		const Jbig2Bitmap &f = *found[i];
		auto it = exact.find(sym_key(f));
		s64 best = -1, limit = (s64)f.w * f.h * permille / 1000;
		u32 c = 0;
		s32 dw, dh;
		if (it != exact.end()) {
			(*cls)[i] = it->second;
			continue;
		}
		for (dw = -2; permille > 0 && dw <= 2; dw++)
			for (dh = -2; dh <= 2; dh++) {
				auto b = by_size.find({f.w + dw, f.h + dh});
				if (b == by_size.end())
					continue;
				for (u32 r : b->second) {
					const Jbig2Bitmap &rb = *(*reps)[r];
					s64 d = sym_diff(f, rb, half_down(f.w - rb.w),
							 half_down(f.h - rb.h),
							 best >= 0 ? best - 1 : limit);
					if (d >= 0 && (best < 0 || d < best)) {
						best = d;
						c = r;
					}
				}
			}
		if (best < 0) {
			c = (u32)reps->size();
			reps->push_back(found[i]);
			by_size[{f.w, f.h}].push_back(c);
		}
		(*cls)[i] = c;
	}
}

/* the halftone coding of an area: its grid of cells, the patterns and
   the gray level of each cell */
struct HalfArea {
	Jbig2Area a;
	s32 cell = 4;
	u32 gw = 0, gh = 0;
	std::vector<std::shared_ptr<Jbig2Bitmap>> pats;
	std::vector<u32> gray;          /* gw * gh, a row after another */
	s16 lossless = 1;
	s16 sent = 0;                   /* its pattern dictionary is sent */
	u32 segment = 0;                /* the number of that segment */
};

/* the largest number of patterns for a lossless halftone area */
#define HALF_MAX_PATS   256

/* the position of pel (i, j) in the ordered dither of a cell: its
   value in a 16 by 16 Bayer matrix */
static u32 bayer(u32 i, u32 j)
{
	u32 v = 0, k;
	for (k = 0; k < 4; k++) {
		u32 a = (i >> k) & 1, b = (j >> k) & 1;
		v |= ((a ^ b) << 1 | a) << (2 * (3 - k));
	}
	return v;
}

/* make the halftone coding of area a of bm with cells of cell pels */
static s16 half_build(const Jbig2Bitmap &bm, const Jbig2Area &a, s32 cell,
		      HalfArea *h)
{
	std::unordered_map<std::string, u32> index;
	std::vector<std::shared_ptr<Jbig2Bitmap>> cells;
	std::vector<u32> count;
	u32 mg, ng;
	h->a = a;
	h->cell = cell;
	h->gw = (u32)((a.w + cell - 1) / cell);
	h->gh = (u32)((a.h + cell - 1) / cell);
	h->gray.assign((size_t)h->gw * h->gh, 0);
	h->lossless = 1;
	for (mg = 0; mg < h->gh; mg++)
		for (ng = 0; ng < h->gw; ng++) {
			auto c = std::make_shared<Jbig2Bitmap>();
			s32 x = a.x + (s32)ng * cell, y = a.y + (s32)mg * cell, i, j;
			u32 n = 0;
			if (c->init(cell, cell, 0) < 0)
				return -1;
			/* the pels of the cell that are in the area */
			for (j = 0; j < cell && y + j < a.y + a.h; j++)
				for (i = 0; i < cell && x + i < a.x + a.w; i++) {
					c->px[(size_t)j * cell + i] = bm.at(x + i, y + j);
					n += c->px[(size_t)j * cell + i];
				}
			count.push_back(n);
			std::string key = sym_key(*c);
			auto it = index.find(key);
			if (it == index.end()) {
				it = index.emplace(std::move(key), (u32)cells.size()).first;
				cells.push_back(c);
			}
			h->gray[(size_t)mg * h->gw + ng] = it->second;
		}
	if (cells.size() <= HALF_MAX_PATS) {
		/* lossless: the different cells, by their black pels */
		std::vector<u32> order(cells.size()), rank(cells.size());
		std::vector<u32> black(cells.size(), 0);
		for (u32 k = 0; k < cells.size(); k++) {
			order[k] = k;
			for (unsigned char v : cells[k]->px)
				black[k] += v;
		}
		std::stable_sort(order.begin(), order.end(),
				 [&black](u32 p, u32 q) { return black[p] < black[q]; });
		h->pats.clear();
		for (u32 k = 0; k < order.size(); k++) {
			rank[order[k]] = k;
			h->pats.push_back(cells[order[k]]);
		}
		for (u32 &g : h->gray)
			g = rank[g];
		return 0;
	}
	/* lossy: a gray level a cell (its black pels), and an ordered
	   dither pattern for each level */
	std::vector<u32> pos((size_t)cell * cell);
	for (u32 k = 0; k < pos.size(); k++)
		pos[k] = k;
	std::stable_sort(pos.begin(), pos.end(), [cell](u32 p, u32 q) {
		return bayer(p % cell, p / cell) < bayer(q % cell, q / cell);
	});
	h->lossless = 0;
	h->pats.clear();
	for (u32 g = 0; g <= pos.size(); g++) {
		auto pt = std::make_shared<Jbig2Bitmap>();
		if (pt->init(cell, cell, 0) < 0)
			return -1;
		for (u32 k = 0; k < g; k++)
			pt->px[pos[k]] = 1;
		h->pats.push_back(pt);
	}
	for (size_t k = 0; k < h->gray.size(); k++)
		h->gray[k] = count[k];
	return 0;
}

/* the data part of the pattern dictionary segment (7.4.4) of h */
static void put_patterns(const HalfArea &h, s16 mmr,
			 std::vector<unsigned char> *o)
{
	u32 n = (u32)h.pats.size(), g;
	Jbig2Bitmap all;
	all.init((s32)n * h.cell, h.cell, 0);
	for (g = 0; g < n; g++)
		compose(&all, *h.pats[g], (s32)g * h.cell, 0, OP_OR);
	o->push_back(mmr ? 1 : 0);      /* HDMMR, HDTEMPLATE 0 */
	o->push_back((unsigned char)h.cell);
	o->push_back((unsigned char)h.cell);
	put32(o, n - 1);
	if (mmr) {
		std::vector<unsigned char> bits, mmr;
		pack(all, &bits);
		t4_mmr_encode(bits.data(), all.w, all.h, 1, &mmr);
		o->insert(o->end(), mmr.begin(), mmr.end());
	} else {
		MqEnc e;
		std::vector<MqCx> cx;
		GenParams gp;
		gp.tmpl = 0;
		gp.atx[0] = (s16)-h.cell;
		gp.aty[0] = 0;
		gp.atx[1] = -3;
		gp.aty[1] = -1;
		gp.atx[2] = 2;
		gp.aty[2] = -2;
		gp.atx[3] = -2;
		gp.aty[3] = -2;
		e.init();
		generic_encode(&e, &cx, gp, all);
		e.flush(o);
	}
}

/* the data part of a halftone region segment (7.4.5) for the rows top
   to top + rows - 1 of the area of h (the rows must be in the area) */
static void put_halftone(const HalfArea &h, s32 top, s32 rows, s16 mmr,
			 std::vector<unsigned char> *o)
{
	u32 bpp = log2up(h.pats.size());
	u32 c0 = (u32)((top - h.a.y) / h.cell);
	u32 c1 = (u32)((top + rows - 1 - h.a.y) / h.cell);
	u32 gh = c1 - c0 + 1, mg, ng;
	s32 j;
	put_region(o, h.a.w, rows, h.a.x, top);
	o->push_back(mmr ? 1 : 0);      /* HMMR, HTEMPLATE 0, no skip, OR */
	put32(o, h.gw);
	put32(o, gh);
	put32(o, 0);                                    /* HGX */
	put32(o, (u32)((h.a.y + (s32)c0 * h.cell - top) * 256)); /* HGY */
	put16(o, (u16)(h.cell * 256));                  /* HRX */
	put16(o, 0);                                    /* HRY */
	/* the gray-scale image as Gray-coded bitplanes (C.5), the most
	   significant first */
	std::vector<Jbig2Bitmap> planes(bpp);
	for (j = 0; j < (s32)bpp; j++) {
		planes[j].init((s32)h.gw, (s32)gh, 0);
		for (mg = 0; mg < gh; mg++)
			for (ng = 0; ng < h.gw; ng++) {
				u32 g = h.gray[(size_t)(c0 + mg) * h.gw + ng];
				planes[j].px[(size_t)mg * h.gw + ng] =
					(unsigned char)(((g ^ (g >> 1)) >> j) & 1);
			}
	}
	if (mmr) {
		for (j = (s32)bpp - 1; j >= 0; j--) {
			std::vector<unsigned char> bits, mmr;
			pack(planes[j], &bits);
			t4_mmr_encode(bits.data(), planes[j].w, planes[j].h, 1, &mmr);
			o->insert(o->end(), mmr.begin(), mmr.end());
		}
	} else {
		MqEnc e;
		std::vector<MqCx> cx;
		GenParams gp;
		gp.tmpl = 0;
		gp.atx[0] = 3;
		gp.aty[0] = -1;
		gp.atx[1] = -3;
		gp.aty[1] = -1;
		gp.atx[2] = 2;
		gp.aty[2] = -2;
		gp.atx[3] = -2;
		gp.aty[3] = -2;
		e.init();
		for (j = (s32)bpp - 1; j >= 0; j--)
			generic_encode(&e, &cx, gp, planes[j]);
		e.flush(o);
	}
}

/* find the halftone areas of a page; see jbig2.h */
void jbig2_find_halftone(const Jbig2Bitmap &bm, s32 cell,
			 std::vector<Jbig2Area> *areas)
{
	const s32 t = cell * std::max<s32>(1, 32 / cell);       /* a tile */
	s32 tw, th, tx, ty;
	std::vector<unsigned char> mark, seen;
	areas->clear();
	if (cell < 2 || cell > 16 || bm.w < 1 || bm.h < 1)
		return;
	tw = (bm.w + t - 1) / t;
	th = (bm.h + t - 1) / t;
	mark.assign((size_t)tw * th, 0);
	/* a tile is halftone if it is not near white or black and has many
	   isolated pels and 2 by 2 checker patterns, which text does not
	   have */
	for (ty = 0; ty < th; ty++)
		for (tx = 0; tx < tw; tx++) {
			s64 black = 0, texture = 0, n = 0;
			s32 x, y;
			for (y = ty * t; y < std::min(bm.h, (ty + 1) * t); y++)
				for (x = tx * t; x < std::min(bm.w, (tx + 1) * t); x++) {
					unsigned char v = bm.at(x, y);
					black += v;
					n++;
					if (bm.at(x - 1, y) != v && bm.at(x + 1, y) != v &&
					    bm.at(x, y - 1) != v && bm.at(x, y + 1) != v)
						texture++;
					if (bm.at(x + 1, y + 1) == v && bm.at(x + 1, y) != v &&
					    bm.at(x, y + 1) != v)
						texture++;
				}
			if (n >= 64 && black * 100 >= n * 3 && black * 100 <= n * 97 &&
			    texture * 100 >= n * 4)
				mark[(size_t)ty * tw + tx] = 1;
		}
	/* the groups of 4 or more halftone tiles (4-connected), each as
	   its bounding rectangle */
	std::vector<Jbig2Area> found;
	seen.assign(mark.size(), 0);
	for (size_t i0 = 0; i0 < mark.size(); i0++) {
		std::vector<size_t> stack;
		s32 x0 = INT32_MAX, y0 = INT32_MAX, x1 = -1, y1 = -1, n = 0;
		if (!mark[i0] || seen[i0])
			continue;
		stack.push_back(i0);
		seen[i0] = 1;
		while (!stack.empty()) {
			size_t i = stack.back();
			s32 x = (s32)(i % tw), y = (s32)(i / tw), k;
			static const s32 dx[4] = {1, -1, 0, 0}, dy[4] = {0, 0, 1, -1};
			stack.pop_back();
			n++;
			x0 = std::min(x0, x);
			x1 = std::max(x1, x);
			y0 = std::min(y0, y);
			y1 = std::max(y1, y);
			for (k = 0; k < 4; k++) {
				s32 nx = x + dx[k], ny = y + dy[k];
				size_t j;
				if (nx < 0 || ny < 0 || nx >= tw || ny >= th)
					continue;
				j = (size_t)ny * tw + nx;
				if (mark[j] && !seen[j]) {
					seen[j] = 1;
					stack.push_back(j);
				}
			}
		}
		if (n < 4)
			continue;
		Jbig2Area a;
		a.x = x0 * t;
		a.y = y0 * t;
		a.w = std::min(bm.w, (x1 + 1) * t) - a.x;
		a.h = std::min(bm.h, (y1 + 1) * t) - a.y;
		found.push_back(a);
	}
	/* join the rectangles that overlap */
	for (s16 changed = 1; changed;) {
		changed = 0;
		for (size_t i = 0; i < found.size() && !changed; i++)
			for (size_t j = i + 1; j < found.size(); j++) {
				Jbig2Area &a = found[i], &b = found[j];
				if (a.x >= b.x + b.w || b.x >= a.x + a.w ||
				    a.y >= b.y + b.h || b.y >= a.y + a.h)
					continue;
				s32 x0 = std::min(a.x, b.x), y0 = std::min(a.y, b.y);
				s32 x1 = std::max(a.x + a.w, b.x + b.w);
				s32 y1 = std::max(a.y + a.h, b.y + b.h);
				a = {x0, y0, x1 - x0, y1 - y0};
				found.erase(found.begin() + (long)j);
				changed = 1;
				break;
			}
	}
	*areas = found;
}

/* the colour of a part that has pels of more than one colour */
#define MIXED_COLOURS  0xfffffffeu

/* the palette ID (GBCOLS, SBCOLS) of each pel of value 1 of bm, from
   its colour in cols, to ids (0 for the pels of value 0): the default
   colours (0 to 31), then the colours of extra (32 and up, in the order
   of the pels). Returns -1 if there are more than 224 extra colours
   (an ID must fit in one octet of T.45 data). */
static s16 colour_ids(const Jbig2Bitmap &bm, const std::vector<u32> &cols,
		      std::vector<unsigned char> *ids, std::vector<u32> *extra)
{
	std::unordered_map<u32, u32> index;
	ids->assign(bm.px.size(), 0);
	extra->clear();
	for (u32 i = 32; i-- > 0;)
		index[default_colours[i]] = i;  /* the first of two the same */
	for (size_t i = 0; i < bm.px.size(); i++) {
		u32 c = cols[i] & 0xffffff;
		if (!bm.px[i])
			continue;
		auto it = index.find(c);
		if (it == index.end()) {
			if (extra->size() >= 224)
				return -1;
			it = index.emplace(c, 32 + (u32)extra->size()).first;
			extra->push_back(c);
		}
		(*ids)[i] = (unsigned char)it->second;
	}
	return 0;
}

/* encode a page; see jbig2.h */
s16 jbig2_encode(const Jbig2Bitmap &bm, const Jbig2EncOptions &opt,
		 std::vector<unsigned char> *out,
		 std::vector<Jbig2Instance> *instances)
{
	std::vector<unsigned char> d;
	std::vector<Part> parts;
	/* reps: the shared dictionary's symbols, then this page's own (as
	   match_syms() finds them); syms: the same in dictionary order */
	std::vector<std::shared_ptr<Jbig2Bitmap>> found, reps, syms, local;
	std::vector<u32> cls, rank, refs;
	std::vector<Jbig2Area> areas;
	std::vector<HalfArea> half;
	/* a coloured page: the palette ID of each pel of value 1, the
	   colours of the colour palette segment, the colour of each part,
	   and the pels that no text region draws (the parts of more than
	   one colour) */
	std::vector<unsigned char> pel_col;
	std::vector<u32> extra, part_col, pal_refs;
	Jbig2Bitmap masked, residue, one;
	const Jbig2Bitmap *src = &bm;
	const s16 shared = opt.text && opt.dict && !opt.dict->syms.empty();
	const s16 refine = opt.text ? opt.refine : 0;
	const s16 lossy = opt.text && (opt.lossy || refine);
	const s32 cell = opt.cell ? opt.cell : 4;
	u32 number = shared ? opt.dict->segment + 1 : 0, nshared = 0;
	s32 stripe, top;
	s16 lossless = !lossy || refine;

	out->clear();
	if (instances)
		instances->clear();
	if (bm.w < 1 || bm.h < 1 || bm.px.size() != (size_t)bm.w * bm.h)
		return -1;
	if (refine < 0 || refine > 2 || cell < 2 || cell > 16 || opt.match < 0)
		return -1;
	stripe = opt.stripe > 0 ? opt.stripe : (bm.h + 1) / 2;
	stripe = std::max<s32>(1, std::min<s32>(stripe, 0x7fff));
	if (opt.colour) {
		if (opt.colour->size() != bm.px.size() || refine == 2 ||
		    opt.halftone || !opt.halftone_areas.empty())
			return -1;
		if (colour_ids(bm, *opt.colour, &pel_col, &extra) < 0)
			return -1;
	}

	/* the halftone areas: coded as halftone regions, and not as
	   symbols or generic regions */
	for (const Jbig2Area &a : opt.halftone_areas) {
		Jbig2Area c;
		c.x = std::max(0, a.x);
		c.y = std::max(0, a.y);
		c.w = (s32)std::min<s64>(bm.w, (s64)a.x + a.w) - c.x;
		c.h = (s32)std::min<s64>(bm.h, (s64)a.y + a.h) - c.y;
		if (c.w > 0 && c.h > 0)
			areas.push_back(c);
	}
	if (opt.halftone_areas.empty() && opt.halftone)
		jbig2_find_halftone(bm, cell, &areas);
	if (!areas.empty()) {
		masked = bm;
		half.resize(areas.size());
		for (size_t i = 0; i < areas.size(); i++) {
			const Jbig2Area &a = areas[i];
			if (half_build(bm, a, cell, &half[i]) < 0)
				return -1;
			if (opt.huffman && half[i].gw > 32000)
				return -1;
			lossless &= half[i].lossless;
			for (s32 y = a.y; y < a.y + a.h; y++)
				memset(masked.px.data() + (size_t)y * bm.w + a.x, 0,
				       (size_t)a.w);
		}
		src = &masked;
	}

	if (opt.file) {
		out->insert(out->end(), file_id, file_id + 8);
		/* sequential, the pages known; coloured regions (D.4.2) */
		out->push_back(opt.colour ? 0x09 : 0x01);
		put32(out, 1);
	}
	/* the page information segment (7.4.8): eventually lossless,
	   refinement regions and auxiliary buffers, default pel 0, OR */
	put32(&d, (u32)bm.w);
	put32(&d, (u32)bm.h);
	put32(&d, opt.xres);
	put32(&d, opt.yres);
	d.push_back((unsigned char)(lossless | (refine == 2 ? 0x22 : 0) |
				    (opt.colour ? 0x80 : 0)));
	put16(&d, (u16)(0x8000 | stripe));
	put_segment(out, &number, SEG_PAGE_INFO, 1, {}, d);
	if (!extra.empty()) {
		/* the colour palette segment (7.4.16): RGB, 3 components of
		   1 octet */
		d.clear();
		d.push_back(0);
		d.push_back(3);
		d.push_back(1);
		put32(&d, (u32)extra.size());
		for (u32 c : extra) {
			d.push_back((unsigned char)(c >> 16));
			d.push_back((unsigned char)(c >> 8));
			d.push_back((unsigned char)c);
		}
		pal_refs.push_back(number);
		put_segment(out, &number, SEG_COLOUR_PALETTE, 1, {}, d);
	}

	if (opt.text) {
		std::vector<u32> order;
		if (find_parts(*src, &parts, &found) < 0)
			return -1;
		if (shared) {
			reps = opt.dict->syms;
			nshared = (u32)reps.size();
			refs.push_back(opt.dict->segment);
		}
		match_syms(found, lossy ? (opt.match ? opt.match : 60) : 0, &cls,
			   &reps);
		if (opt.colour) {
			/* the colour of each part; the parts of more than one
			   colour go to the generic regions */
			if (residue.init(bm.w, bm.h, 0) < 0)
				return -1;
			for (const Part &p : parts) {
				const Jbig2Bitmap &f = *found[p.sym];
				u32 c = JBIG2_NO_COLOUR;
				for (s32 y = 0; y < f.h; y++)
					for (s32 x = 0; x < f.w; x++) {
						size_t i = (size_t)(p.y + y) * bm.w + p.x + x;
						if (!f.px[(size_t)y * f.w + x])
							continue;
						if (c == JBIG2_NO_COLOUR)
							c = pel_col[i];
						else if (c != pel_col[i])
							c = MIXED_COLOURS;
					}
				if (c == MIXED_COLOURS)
					for (s32 y = 0; y < f.h; y++)
						for (s32 x = 0; x < f.w; x++)
							if (f.px[(size_t)y * f.w + x])
								residue.px[(size_t)(p.y + y) * bm.w +
									   p.x + x] = 1;
				part_col.push_back(c);
			}
		}
		if (reps.size() > MAX_SYMBOLS)
			return -1;
		/* the page's own symbols in dictionary order: by height,
		   then by width */
		syms.assign(reps.begin(), reps.begin() + nshared);
		rank.resize(reps.size());
		for (u32 i = 0; i < nshared; i++)
			rank[i] = i;
		for (u32 i = nshared; i < reps.size(); i++)
			order.push_back(i);
		std::stable_sort(order.begin(), order.end(), [&reps](u32 a, u32 b) {
			if (reps[a]->h != reps[b]->h)
				return reps[a]->h < reps[b]->h;
			return reps[a]->w < reps[b]->w;
		});
		for (u32 i = 0; i < order.size(); i++) {
			rank[order[i]] = nshared + i;
			local.push_back(reps[order[i]]);
			syms.push_back(reps[order[i]]);
		}
		if (!local.empty()) {
			d.clear();
			put_dict(local, opt.huffman, &d);
			refs.push_back(number);
			put_segment(out, &number, SEG_SYMBOL_DICT, 1, {}, d);
		}
		refs.insert(refs.end(), pal_refs.begin(), pal_refs.end());
	} else if (opt.colour) {
		residue = bm;
	}
	for (top = 0; top < bm.h; top += stripe) {
		s32 rows = std::min(stripe, bm.h - top);
		for (HalfArea &h : half) {
			s32 y0 = std::max(top, h.a.y);
			s32 y1 = std::min(top + rows, h.a.y + h.a.h);
			if (y0 >= y1)
				continue;
			if (!h.sent) {
				d.clear();
				put_patterns(h, opt.huffman, &d);
				h.segment = number;
				h.sent = 1;
				put_segment(out, &number, SEG_PATTERN_DICT, 1, {}, d);
			}
			d.clear();
			put_halftone(h, y0, y1 - y0, opt.huffman, &d);
			put_segment(out, &number, SEG_HALFTONE, 1, {h.segment}, d);
		}
		d.clear();
		if (opt.text) {
			std::vector<TextInst> ins;
			for (size_t i = 0; i < parts.size(); i++) {
				const Part &p = parts[i];
				const Jbig2Bitmap *f = found[p.sym].get();
				u32 sym = rank[cls[p.sym]];
				const Jbig2Bitmap *r = syms[sym].get();
				TextInst ti;
				s32 x = p.x, y = p.y;
				if (opt.colour && part_col[i] == MIXED_COLOURS)
					continue;       /* in the generic regions */
				ti.col = opt.colour ? part_col[i] : 0;
				ti.ri = 0;
				ti.bm = r;
				if (r != f) {
					if (refine == 1) {
						ti.ri = 1;
						ti.bm = f;
					} else {
						/* the symbol on the centre of the
						   part that it replaces */
						x += half_down(f->w - r->w);
						y += half_down(f->h - r->h);
					}
				}
				if (y >= top + rows || y + ti.bm->h <= top)
					continue;
				ti.s = x;
				ti.t = y + ti.bm->h - 1 - top;
				ti.strip = ti.t >= 0 ? ti.t / 4 : -((-ti.t + 3) / 4);
				ti.sym = sym;
				ti.order = i;
				ins.push_back(ti);
			}
			if (ins.empty()) {
				/* nothing to draw */
			} else if (refine == 2) {
				/* an intermediate text region, and a generic
				   refinement region of it (7.4.7) */
				Jbig2Bitmap lossy_bm, exact;
				RefParams rp;
				MqEnc e;
				std::vector<MqCx> cx;
				u32 tseg = number;
				put_text(ins, bm.w, rows, top, syms, opt.huffman, 0, 0,
					 &d);
				put_segment(out, &number, SEG_TEXT_INTERMEDIATE, 1, refs, d);
				lossy_bm.init(bm.w, rows, 0);
				for (auto &t : ins)
					compose(&lossy_bm, *t.bm, t.s, t.t - t.bm->h + 1, OP_OR);
				crop(*src, 0, top, bm.w, rows, &exact);
				rp.tmpl = 0;
				rp.tpgr = 1;
				rp.w = bm.w;
				rp.h = rows;
				rp.ref = &lossy_bm;
				rp.atx[0] = rp.atx[1] = -1;
				rp.aty[0] = rp.aty[1] = -1;
				d.clear();
				put_region(&d, bm.w, rows, 0, top);
				d.push_back(0x02);      /* GRTEMPLATE 0, TPGRON */
				d.insert(d.end(), 4, 0xff);
				e.init();
				refine_encode(&e, &cx, rp, exact);
				e.flush(&d);
				put_segment(out, &number, SEG_REFINE, 1, {tseg}, d);
			} else {
				put_text(ins, bm.w, rows, top, syms, opt.huffman,
					 refine == 1, opt.colour != nullptr, &d);
				put_segment(out, &number, SEG_TEXT, 1, refs, d);
				if (instances)
					for (auto &t : ins) {
						Jbig2Instance j;
						if (opt.colour)
							j.colour = t.col < 32
								? default_colours[t.col]
								: extra[t.col - 32];
						j.bm = t.ri ? found[parts[t.order].sym]
							    : syms[t.sym];
						j.x = t.s;
						j.y = top + t.t - t.bm->h + 1;
						instances->push_back(j);
					}
			}
		} else if (!opt.colour) {
			if (put_generic(*src, top, rows, opt.huffman,
					opt.ext_template, JBIG2_NO_COLOUR, &d) < 0)
				return -1;
			put_segment(out, &number, SEG_GENERIC, 1, {}, d);
		}
		if (opt.colour) {
			/* the pels of residue in this stripe: a coloured
			   generic region for each colour */
			std::vector<unsigned char> used(256, 0);
			for (s32 y = top; y < top + rows; y++)
				for (s32 x = 0; x < bm.w; x++) {
					size_t i = (size_t)y * bm.w + x;
					if (residue.px[i])
						used[pel_col[i]] = 1;
				}
			for (u32 c = 0; c < 256; c++) {
				if (!used[c])
					continue;
				if (one.px.empty() && one.init(bm.w, bm.h, 0) < 0)
					return -1;
				/* (each colour sets all the pels of the stripe) */
				for (s32 y = top; y < top + rows; y++)
					for (s32 x = 0; x < bm.w; x++) {
						size_t i = (size_t)y * bm.w + x;
						one.px[i] = residue.px[i] && pel_col[i] == c;
					}
				d.clear();
				if (put_generic(one, top, rows, opt.huffman,
						opt.ext_template, c, &d) < 0)
					return -1;
				put_segment(out, &number, SEG_GENERIC, 1, pal_refs, d);
			}
		}
		d.clear();
		put32(&d, (u32)(top + rows - 1));
		put_segment(out, &number, SEG_END_OF_STRIPE, 1, {}, d);
	}
	d.clear();
	put_segment(out, &number, SEG_END_OF_PAGE, 1, {}, d);
	if (opt.file)
		put_segment(out, &number, SEG_END_OF_FILE, 0, {}, d);
	return 0;
}

/* a dictionary that pages share; see jbig2.h */
s16 jbig2_encode_dict(const std::vector<const Jbig2Bitmap *> &pages,
		      s16 huffman, Jbig2Dict *dict, std::vector<unsigned char> *out)
{
	std::unordered_map<std::string, u32> pages_of;
	std::vector<unsigned char> d;
	u32 number = 0;
	out->clear();
	dict->syms.clear();
	dict->segment = 0;
	for (const Jbig2Bitmap *pg : pages) {
		std::vector<Part> parts;
		std::vector<std::shared_ptr<Jbig2Bitmap>> found;
		if (find_parts(*pg, &parts, &found) < 0)
			return -1;
		for (auto &f : found) {
			std::string key = sym_key(*f);
			if (++pages_of[key] == 2)
				dict->syms.push_back(f);
		}
	}
	if (dict->syms.size() > MAX_SYMBOLS)
		return -1;
	std::stable_sort(dict->syms.begin(), dict->syms.end(),
			 [](const std::shared_ptr<Jbig2Bitmap> &a,
			    const std::shared_ptr<Jbig2Bitmap> &b) {
		if (a->h != b->h)
			return a->h < b->h;
		return a->w < b->w;
	});
	if (dict->syms.empty())
		return 0;
	put_dict(dict->syms, huffman, &d);
	put_segment(out, &number, SEG_SYMBOL_DICT, 0, {}, d);
	return 0;
}


/*
 *    parts of the coder, for the tests
 */

/*
 *    the recoder: each segment decoded, then coded again from its tape
 */

/* the encoder side of a tape: the encoder's contexts for each of the
   decoder's contexts */
struct Replay {
	std::map<const void *, IaCx> ia;
	std::map<const void *, std::vector<MqCx>> cx;
};

/* the encoder's contexts for the decoder's contexts of event e */
static std::vector<MqCx> *replay_cx(Replay *r, const TapeEv &e)
{
	auto it = r->cx.find(e.cx);
	if (it == r->cx.end())
		it = r->cx.emplace(e.cx, e.cx0).first;
	return &it->second;
}

/* encode the arithmetic coding event e with enc. Returns 0, or -1 if e
   is not such an event. */
static s16 replay_mq(Replay *r, MqEnc *enc, const TapeEv &e)
{
	std::vector<MqCx> *cx;
	switch (e.kind) {
	case TAPE_INT:
		ia_encode(enc, &r->ia[e.cx], e.v, e.oob);
		return 0;
	case TAPE_IAID:
		cx = replay_cx(r, e);
		if (cx->size() < ((size_t)1 << e.n))
			cx->resize((size_t)1 << e.n, 0);
		iaid_encode(enc, cx, e.n, (u32)e.v);
		return 0;
	case TAPE_GEN:
		generic_encode(enc, replay_cx(r, e), *e.gp, *e.bm);
		return 0;
	case TAPE_REF:
		refine_encode(enc, replay_cx(r, e), *e.rp, *e.bm);
		return 0;
	default:
		return -1;
	}
}

/* append the MMR coding of the bitmap of event e to o: with an EOFB if
   the decoder read one (the octets that it read are the size of the
   data with an EOFB) */
static void replay_mmr(const TapeEv &e, std::vector<unsigned char> *o)
{
	std::vector<unsigned char> bits, data, eofb;
	if (e.bm->w == 0 || e.bm->h == 0)
		return;
	pack(*e.bm, &bits);
	t4_mmr_encode(bits.data(), e.bm->w, e.bm->h, 0, &data);
	if (data.size() != e.n) {
		t4_mmr_encode(bits.data(), e.bm->w, e.bm->h, 1, &eofb);
		if (eofb.size() == e.n)
			data.swap(eofb);
	}
	o->insert(o->end(), data.begin(), data.end());
}

/* append the octets of the events from ev[*i] to o: TAPE_ALIGN, then
   one TAPE_MMR or the events from TAPE_SUB to TAPE_SUBEND. *i goes to
   the last of these events. Returns 0, or -1 if the events are not such
   a block. */
static s16 replay_block(Replay *r, const std::vector<TapeEv> &ev, size_t *i,
			std::vector<unsigned char> *o)
{
	size_t k = *i;
	if (k < ev.size() && ev[k].kind == TAPE_ALIGN)
		k++;
	if (k >= ev.size())
		return -1;
	if (ev[k].kind == TAPE_MMR) {
		replay_mmr(ev[k], o);
		*i = k;
		return 0;
	}
	if (ev[k].kind != TAPE_SUB)
		return -1;
	MqEnc sub;
	sub.init();
	for (k++; k < ev.size() && ev[k].kind != TAPE_SUBEND; k++)
		if (replay_mq(r, &sub, ev[k]) < 0)
			return -1;
	if (k >= ev.size())
		return -1;
	sub.flush(o);
	*i = k;
	return 0;
}

/* append a whole number of octets to b */
static void put_octets(BitOut *b, const std::vector<unsigned char> &d)
{
	b->align();
	b->buf.insert(b->buf.end(), d.begin(), d.end());
	b->n += 8 * d.size();
}

/* code the events of tape t again, to o. The arithmetic data ends with
   the marker octet 0xAC if marker is 1. Returns 0, or -1. */
static s16 replay(const Tape &t, s16 marker, std::vector<unsigned char> *o)
{
	Replay r;
	MqEnc enc;
	BitOut b;
	s16 mq = 0;
	for (size_t i = 0; i < t.ev.size(); i++) {
		const TapeEv &e = t.ev[i];
		std::vector<unsigned char> d;
		switch (e.kind) {
		case TAPE_INT:
		case TAPE_IAID:
		case TAPE_GEN:
		case TAPE_REF:
			if (!mq) {
				enc.init();
				mq = 1;
			}
			replay_mq(&r, &enc, e);
			break;
		case TAPE_HUFF:
			if (e.size) {
				/* code the data first: its size is the value */
				i++;
				if (replay_block(&r, t.ev, &i, &d) < 0)
					return -1;
				e.table->encode(&b, (s32)d.size(), 0);
				put_octets(&b, d);
			} else {
				e.table->encode(&b, e.v, e.oob);
			}
			break;
		case TAPE_BITS:
			b.put((u32)e.v, (s16)e.n);
			break;
		case TAPE_ALIGN:
			b.align();
			break;
		case TAPE_MMR:
			replay_mmr(e, &d);
			put_octets(&b, d);
			break;
		case TAPE_RAW:
			pack(*e.bm, &d);
			put_octets(&b, d);
			break;
		default:
			return -1;
		}
	}
	o->insert(o->end(), b.buf.begin(), b.buf.end());
	if (mq)
		enc.flush(o, marker);
	return 0;
}

/* the data of segment s (len octets at d), coded again from its tape t
   to o */
static s16 recode_data(const Tape &t, const unsigned char *d, size_t len,
		       std::vector<unsigned char> *o)
{
	size_t at = t.at, end = t.end;
	s16 marker;
	if (!t.coded || at > end || end > len) {
		o->insert(o->end(), d, d + len);
		return 0;
	}
	marker = end - at >= 2 && d[end - 2] == 0xff && d[end - 1] == 0xac;
	o->insert(o->end(), d, d + at);
	if (replay(t, marker, o) < 0)
		return -1;
	if (t.has_t45) {
		/* the colour section of a text region, and SBCOLSECTSIZE */
		std::vector<unsigned char> cs;
		t45_encode(t.t45, &cs);
		o->insert(o->end(), cs.begin(), cs.end());
		put32(o, (u32)cs.size() + 4);
	} else {
		o->insert(o->end(), d + end, d + len);
	}
	return 0;
}

/* decode and code again; see jbig2.h */
s16 jbig2_recode(const unsigned char *in, size_t len,
		 std::vector<unsigned char> *out, u32 *recoded)
{
	Jbig2State st;
	std::vector<Jbig2Page> pages;
	s64 budget = 16 * (s64)JBIG2_MAX_PELS;
	size_t p = 0;
	s16 random = 0;
	struct Head {
		Segment s;
		u32 dlen;
		size_t at, hlen;        /* its header in in */
	};
	std::vector<Head> heads;
	std::vector<std::vector<unsigned char>> datas;

	out->clear();
	if (recoded)
		*recoded = 0;
	if (len >= 9 && !memcmp(in, file_id, 8)) {
		p = 9;
		if (!(in[8] & 2))
			p += 4;
		random = !(in[8] & 1);
		if (p > len)
			return -1;
		out->insert(out->end(), in, in + p);
	}
	/* the headers, and where the data of each one is */
	std::vector<size_t> data_at;
	for (;;) {
		Head h;
		if (p >= len)
			break;
		h.at = p;
		if (header_parse(in + p, len - p, &h.s, &h.dlen, &h.hlen) < 0 ||
		    h.dlen == 0xffffffff)
			return -1;      /* (no unknown lengths) */
		p += h.hlen;
		if (!random) {
			if (h.dlen > len - p)
				return -1;
			data_at.push_back(p);
			p += h.dlen;
		}
		heads.push_back(h);
		if (h.s.type == SEG_END_OF_FILE || heads.size() > 65536)
			break;
	}
	if (random) {
		for (auto &h : heads) {
			if (h.dlen > len - p)
				return -1;
			data_at.push_back(p);
			p += h.dlen;
		}
	}
	/* each segment decoded and coded again */
	for (size_t i = 0; i < heads.size(); i++) {
		Tape t;
		std::vector<unsigned char> d;
		Segment &s = st.segs[heads[i].s.number];
		s16 r;
		s = heads[i].s;
		g_tape = &t;
		r = seg_decode(&st, pages, s, in + data_at[i], heads[i].dlen, -1,
			       &budget);
		g_tape = nullptr;
		if (r < 0 || recode_data(t, in + data_at[i], heads[i].dlen, &d) < 0)
			return -1;
		if (t.coded && recoded)
			(*recoded)++;
		datas.push_back(std::move(d));
	}
	/* the headers (each with its new data length) and the data */
	for (size_t i = 0; i < heads.size(); i++) {
		const Head &h = heads[i];
		out->insert(out->end(), in + h.at, in + h.at + h.hlen - 4);
		put32(out, (u32)datas[i].size());
		if (!random)
			out->insert(out->end(), datas[i].begin(), datas[i].end());
	}
	if (random)
		for (auto &d : datas)
			out->insert(out->end(), d.begin(), d.end());
	return 0;
}

/* the code of a value in a standard table; see jbig2.h */
std::string jbig2_std_code(s16 table, s32 value, s16 oob)
{
	BitOut b;
	std::string r;
	if (table < 1 || table > 15)
		return r;
	std_table(table)->encode(&b, value, oob);
	for (size_t i = 0; i < b.n; i++)
		r += (b.buf[i >> 3] >> (7 - (i & 7))) & 1 ? '1' : '0';
	return r;
}

/* decode a value of a standard table; see jbig2.h */
s16 jbig2_std_decode(s16 table, const std::string &bits, s32 *value)
{
	BitOut b;
	BitIn in;
	if (table < 1 || table > 15)
		return -1;
	for (char c : bits)
		b.put(c == '1', 1);
	in.d = b.buf.data();
	in.len = b.buf.size();
	return std_table(table)->decode(&in, value);
}

/* decode a symbol ID Huffman table; see jbig2.h */
long jbig2_symcodes_decode(const unsigned char *d, size_t len, u32 nsyms,
			   std::vector<unsigned char> *lens)
{
	HuffTable t;
	BitIn in;
	in.d = d;
	in.len = len;
	if (symcodes_parse(&in, nsyms, &t) < 0)
		return -1;
	lens->clear();
	for (auto &l : t.lines)
		lens->push_back(l.plen);
	return (long)in.octet();
}

/* encode a symbol ID Huffman table; see jbig2.h */
void jbig2_symcodes_encode(const std::vector<unsigned char> &lens,
			   std::vector<unsigned char> *out)
{
	BitOut b;
	put_symcodes(&b, lens);
	*out = b.buf;
}

} // namespace dsp
