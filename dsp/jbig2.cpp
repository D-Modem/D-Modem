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
	SEG_EXTENSION = 62,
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
	if (v)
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

/* the decoder (E.3, software conventions) */
struct MqDec {
	const unsigned char *d = nullptr;
	size_t len = 0, pos = 0;
	u32 c = 0, a = 0;
	s32 ct = 0;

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
				c += 0xff00;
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

	/* FLUSH (E.2.9), with the 0xFF 0xAC marker; append the coded
	   data to o */
	void flush(std::vector<unsigned char> *o)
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
	e.flush(out);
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

/* decode an IAx value (A.2) into *v. Returns 0, 1 for OOB, or -1 for a
   value that does not fit in 32 bits. */
static s16 ia_decode(MqDec *m, IaCx *ia, s32 *v)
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

	/* the next bit; -1 past the end */
	s16 bit()
	{
		if (pos >= len * 8)
			return -1;
		s16 b = (d[pos >> 3] >> (7 - (pos & 7))) & 1;
		pos++;
		return b;
	}
	/* the next n bits (n up to 32) as a number; -1 in *ok past the
	   end */
	u32 bits(s16 n, s16 *ok)
	{
		u32 v = 0;
		while (n-- > 0) {
			s16 b = bit();
			if (b < 0) {
				*ok = -1;
				return 0;
			}
			v = v << 1 | b;
		}
		return v;
	}
	/* skip to the next octet boundary */
	void align() { pos = (pos + 7) & ~(size_t)7; }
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

/* decode a value (B.4) into *v. Returns 0, 1 for OOB, -1 for no code or
   the end of the data. */
s16 HuffTable::decode(BitIn *in, s32 *v) const
{
	u32 code = 0, len;
	s16 ok = 0;
	for (len = 1; len <= 32; len++) {
		s16 b = in->bit();
		if (b < 0)
			return -1;
		code = code << 1 | b;
		if (count[len] && code >= first[len] &&
		    code - first[len] < count[len]) {
			const HuffLine &l = lines[order[start[len] + code - first[len]]];
			s64 off;
			if (l.kind == LINE_OOB)
				return 1;
			off = in->bits(l.rlen, &ok);
			if (ok < 0)
				return -1;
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
   aty in the order A1 to A4 */
struct Template {
	s16 dx[16], dy[16];
	s16 n;
};

/* the generic region template gbtemplate with its AT pels */
static void gen_template(s16 tmpl, const s16 *atx, const s16 *aty, Template *t)
{
	static const s8 t0[16][2] = {
		{127, 3}, {-1, -2}, {0, -2}, {1, -2}, {127, 2}, {127, 1},
		{-2, -1}, {-1, -1}, {0, -1}, {1, -1}, {2, -1}, {127, 0},
		{-4, 0}, {-3, 0}, {-2, 0}, {-1, 0}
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
	const s8 (*src)[2] = tmpl == 0 ? t0 : tmpl == 1 ? t1 : tmpl == 2 ? t2 : t3;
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
	s16 mmr = 0, tmpl = 0, tpgd = 0;
	s32 w = 0, h = 0;
	s16 atx[4] = {0}, aty[4] = {0};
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
	if (out->init(p.w, p.h, 0) < 0)
		return -1;
	if (cx->size() < gen_ncx(p.tmpl))
		cx->assign(gen_ncx(p.tmpl), 0);
	gen_template(p.tmpl, p.atx, p.aty, &t);
	for (y = 0; y < p.h; y++) {
		unsigned char *row = out->px.data() + (size_t)y * p.w;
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
	return 0;
}

/* encode a generic region with arithmetic coding (without TPGD or the
   skip mask), with the contexts cx */
static void generic_encode(MqEnc *e, std::vector<MqCx> *cx, const GenParams &p,
			   const Jbig2Bitmap &b)
{
	Template t;
	s32 x, y;
	if (cx->size() < gen_ncx(p.tmpl))
		cx->assign(gen_ncx(p.tmpl), 0);
	gen_template(p.tmpl, p.atx, p.aty, &t);
	for (y = 0; y < b.h; y++)
		for (x = 0; x < b.w; x++)
			e->encode(b.px[(size_t)y * b.w + x],
				  &(*cx)[context(b, x, y, t)]);
}

/* decode an MMR coded generic region (6.2.6) of w by h pels from len
   octets; *used gets the octets that it took */
static s16 generic_mmr(const unsigned char *d, size_t len, s32 w, s32 h,
		       Jbig2Bitmap *out, size_t *used)
{
	std::vector<unsigned char> bits;
	if (out->init(w, h, 0) < 0)
		return -1;
	if (used)
		*used = 0;
	if (w == 0 || h == 0)
		return 0;
	if (t4_mmr_decode(d, len, w, h, &bits, used) < 0)
		return -1;
	unpack(bits.data(), w, h, out);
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
};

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
		cx = cx << 1 | r.at(rx - 1, ry + 1);
		cx = cx << 1 | r.at(rx, ry + 1);
		cx = cx << 1 | r.at(rx + 1, ry + 1);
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

/* decode a refinement region (6.3.5) into out, with the contexts cx */
static s16 refine_decode(MqDec *m, std::vector<MqCx> *cx, const RefParams &p,
			 Jbig2Bitmap *out)
{
	s32 x, y;
	s16 ltp = 0;
	if (out->init(p.w, p.h, 0) < 0)
		return -1;
	if (cx->size() < ref_ncx(p.tmpl))
		cx->assign(ref_ncx(p.tmpl), 0);
	for (y = 0; y < p.h; y++) {
		if (p.tpgr)
			ltp ^= m->decode(&(*cx)[p.tmpl ? 0x0008 : 0x0010]);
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
	return 0;
}


/*
 *    text regions (6.4)
 */

typedef std::shared_ptr<const Jbig2Bitmap> Sym;

/* REFCORNER values (7.4.3.1.1) */
enum { CORNER_BL, CORNER_TL, CORNER_BR, CORNER_TR };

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
		if (refine_decode(&sub, cx->gr, rp, bm.get()) < 0)
			return -1;
		in->pos = (at + rsize) * 8;
	} else if (refine_decode(m, cx->gr, rp, bm.get()) < 0) {
		return -1;
	}
	*ib = bm;
	return 0;
}

/* decode a text region (6.4.5) into out. Each symbol instance goes to
   inst (if not NULL), its position relative to out. *budget is the
   number of pels that the drawing may still take. */
static s16 text_decode(MqDec *m, BitIn *in, TextCx *cx, const TextParams &p,
		       Jbig2Bitmap *out, std::vector<Jbig2Instance> *inst,
		       s64 *budget)
{
	s32 v;
	s64 stript, firsts = 0, curs;
	u32 n = 0, logstrips = log2up(p.strips);
	s16 ok = 0;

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
			if (first) {
				if (text_value(p, m, in, p.fs, &cx->fs, &v))
					return -1;
				firsts += v;
				curs = firsts;
				first = 0;
			} else {
				s16 r = text_value(p, m, in, p.ds, &cx->ds, &v);
				if (r == 1)
					break;
				if (r < 0)
					return -1;
				curs += (s64)v + p.dsoffset;
			}
			if (p.strips > 1) {
				if (p.huff)
					curt = (s32)in->bits(logstrips, &ok);
				else if (ia_decode(m, &cx->it, &curt))
					return -1;
			}
			if (ok < 0)
				return -1;
			ti = stript + curt;
			if (p.huff) {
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
};

/* decode a symbol dictionary (6.5.5) from len octets at d into ex, with
   the generic and refinement contexts gb and gr */
static s16 dict_decode(const unsigned char *d, size_t len, const DictParams &p,
		       std::vector<MqCx> *gb, std::vector<MqCx> *gr,
		       std::vector<Sym> *ex, s64 *budget)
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
	s32 v;

	if (p.nnew > MAX_SYMBOLS || p.nex > MAX_SYMBOLS + nin)
		return -1;
	total = nin + p.nnew;
	codelen = log2up(total);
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
					memcpy(gp.atx, p.atx, sizeof(gp.atx));
					memcpy(gp.aty, p.aty, sizeof(gp.aty));
					if (generic_decode(&m, gb, gp, bs.get()) < 0)
						return -1;
				} else {
					s32 ninst;
					if (p.huff ? p.agginst->decode(&in, &ninst)
						   : ia_decode(&m, &iaai, &ninst))
						return -1;
					if (ninst > 1) {
						tp.w = (s32)symwidth;
						tp.h = (s32)hcheight;
						tp.ninst = (u32)ninst;
						tp.refcorner = CORNER_TL;
						if (text_decode(&m, &in, &tcx, tp,
								bs.get(), nullptr,
								budget) < 0)
							return -1;
					} else if (ninst == 1) {
						u32 id;
						s32 rdx, rdy, rsize = 0;
						s16 ok = 0;
						Sym ib;
						if (p.huff) {
							id = in.bits(std::max<u32>(codelen, 1), &ok);
						} else {
							if (tcx.id.size() < ((size_t)1 << codelen))
								tcx.id.assign((size_t)1 << codelen, 0);
							id = iaid_decode(&m, &tcx.id, codelen);
						}
						if (ok < 0 || id >= all.size() || !all[id])
							return -1;
						if (text_value(tp, &m, &in, tp.rdx, &tcx.rdx, &rdx) ||
						    text_value(tp, &m, &in, tp.rdy, &tcx.rdy, &rdy))
							return -1;
						if (p.huff && tp.rsize->decode(&in, &rsize))
							return -1;
						if (text_refine(tp, &m, &in, &tcx, all[id],
								(s32)symwidth, (s32)hcheight,
								rdx, rdy, rsize, &ib) < 0)
							return -1;
						*bs = *ib;
					} else {
						return -1;
					}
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
			in.align();
			at = in.octet();
			if (bmsize == 0) {
				size_t stride = (size_t)(totwidth + 7) / 8;
				size_t n = stride * (size_t)hcheight;
				if (at + n > len || bhc.init((s32)totwidth,
							      (s32)hcheight, 0) < 0)
					return -1;
				unpack(d + at, (s32)totwidth, (s32)hcheight, &bhc);
				in.pos = (at + n) * 8;
			} else {
				if (at + (size_t)bmsize > len)
					return -1;
				if (generic_mmr(d + at, bmsize, (s32)totwidth,
						(s32)hcheight, &bhc, nullptr) < 0)
					return -1;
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

	/* the exported symbols (6.5.10) */
	{
		u32 idx = 0, steps = 0;
		s16 cur = 0;
		std::vector<unsigned char> flags(total, 0);
		while (idx < total) {
			if (p.huff ? std_table(1)->decode(&in, &v)
				   : ia_decode(&m, &iaex, &v))
				return -1;
			if (v < 0 || (u64)idx + (u32)v > total ||
			    ++steps > 2 * (u64)total + 2)
				return -1;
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
};

/* the region segment information field (7.4.1) */
struct RegionInfo {
	s32 w = 0, h = 0, x = 0, y = 0;
	s16 op = OP_OR;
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

/* make a page of unknown height at least rows pels high */
static s16 page_grow(Jbig2Page *pg, PageState *ps, s64 rows)
{
	Jbig2Bitmap &b = pg->bitmap;
	if (!ps->unknown_height || rows <= b.h)
		return 0;
	if (rows * b.w > JBIG2_MAX_PELS)
		return -1;
	if (!resize_zeroed(b.px, (size_t)rows * b.w))
		return -1;
	if (ps->default_pixel)
		memset(b.px.data() + (size_t)b.h * b.w, 1, (size_t)(rows - b.h) * b.w);
	b.h = (s32)rows;
	return 0;
}

/* the end of decoding a region segment: keep its bitmap as an auxiliary
   buffer (intermediate), or draw it on its page */
static s16 region_done(Jbig2State *st, std::vector<Jbig2Page> &pages,
		       Segment &s, const RegionInfo &ri, Jbig2Bitmap *bm,
		       s16 intermediate)
{
	Jbig2Page *pg;
	if (intermediate) {
		s.aux = std::make_shared<Jbig2Bitmap>(std::move(*bm));
		return 0;
	}
	pg = page_of(pages, s.page);
	if (!pg)
		return -1;
	if (page_grow(pg, &st->page_state[s.page], (s64)ri.y + bm->h) < 0)
		return -1;
	compose(&pg->bitmap, *bm, ri.x, ri.y, ri.op);
	return 0;
}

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
	if (dict_decode(d + pos, len - pos, p, &gb, &gr, &s.syms, budget) < 0)
		return -1;
	if ((f >> 9) & 1) {
		s.retained = 1;
		s.gb = std::move(gb);
		s.gr = std::move(gr);
	}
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
	HuffTable symcodes;
	Jbig2Bitmap bm;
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
	for (Segment *dd : referred(st, s, SEG_SYMBOL_DICT))
		syms.insert(syms.end(), dd->syms.begin(), dd->syms.end());
	if (syms.size() > MAX_SYMBOLS)
		return -1;
	p.syms = &syms;
	p.w = ri.w;
	p.h = ri.h;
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
		in.d = d + pos;
		in.len = len - pos;
		if (symcodes_parse(&in, (u32)syms.size(), &symcodes) < 0)
			return -1;
		p.symcodes = &symcodes;
	} else {
		p.codelen = log2up(syms.size());
		if (p.codelen > MAX_SYMCODELEN)
			return -1;
		m.init(d + pos, len - pos);
	}
	if (text_decode(&m, &in, &cx, p, &bm, &inst, budget) < 0)
		return -1;
	if (s.type != SEG_TEXT_INTERMEDIATE) {
		Jbig2Page *pg = page_of(pages, s.page);
		if (!pg)
			return -1;
		for (auto &i : inst) {
			i.x += ri.x;
			i.y += ri.y;
			pg->instances.push_back(i);
		}
	}
	return region_done(st, pages, s, ri, &bm, s.type == SEG_TEXT_INTERMEDIATE);
}

/* decode a pattern dictionary segment (7.4.4) */
static s16 seg_pattern(Segment &s, const unsigned char *d, size_t len)
{
	if (len < 7)
		return -1;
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
	if (halftone_decode(d + 38, len - 38, p, &bm, budget) < 0)
		return -1;
	if (s.type != SEG_HALFTONE_INTERMEDIATE && (pg = page_of(pages, s.page)))
		pg->text_only = 0;
	return region_done(st, pages, s, ri, &bm,
			   s.type == SEG_HALFTONE_INTERMEDIATE);
}

/* decode a generic region segment (7.4.6); rows is the row count of a
   segment of unknown length (-1 if not) */
static s16 seg_generic(Jbig2State *st, std::vector<Jbig2Page> &pages,
		       Segment &s, const unsigned char *d, size_t len, s32 rows)
{
	RegionInfo ri;
	GenParams p;
	Jbig2Bitmap bm;
	Jbig2Page *pg;
	size_t pos = 18;
	s16 i;
	if (region_parse(d, len, &ri) < 0 || len < 18)
		return -1;
	if (rows >= 0 && rows < ri.h)
		ri.h = rows;
	p.mmr = d[17] & 1;
	p.tmpl = (d[17] >> 1) & 3;
	p.tpgd = (d[17] >> 3) & 1;
	p.w = ri.w;
	p.h = ri.h;
	if (p.mmr) {
		if (generic_mmr(d + pos, len - pos, p.w, p.h, &bm, nullptr) < 0)
			return -1;
	} else {
		s16 n = p.tmpl ? 1 : 4;
		MqDec m;
		std::vector<MqCx> cx;
		if (len < pos + 2 * n)
			return -1;
		for (i = 0; i < n; i++) {
			p.atx[i] = (s8)d[pos++];
			p.aty[i] = (s8)d[pos++];
		}
		m.init(d + pos, len - pos);
		if (generic_decode(&m, &cx, p, &bm) < 0)
			return -1;
	}
	if (s.type != SEG_GENERIC_INTERMEDIATE && (pg = page_of(pages, s.page)))
		pg->text_only = 0;
	return region_done(st, pages, s, ri, &bm,
			   s.type == SEG_GENERIC_INTERMEDIATE);
}

/* decode a generic refinement region segment (7.4.7) */
static s16 seg_refine(Jbig2State *st, std::vector<Jbig2Page> &pages,
		      Segment &s, const unsigned char *d, size_t len)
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
	m.init(d + pos, len - pos);
	if (refine_decode(&m, &cx, p, &bm) < 0)
		return -1;
	if (s.type != SEG_REFINE_INTERMEDIATE)
		pg->text_only = 0;
	return region_done(st, pages, s, ri, &bm, s.type == SEG_REFINE_INTERMEDIATE);
}

/* decode a page information segment (7.4.8) */
static s16 seg_page(Jbig2State *st, std::vector<Jbig2Page> &pages,
		    Segment &s, const unsigned char *d, size_t len)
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
	striping = be16(d + 17);
	if (h == 0xffffffff) {
		ps.unknown_height = 1;
		h = 0;
		if (!(striping & 0x8000))
			return -1;
	}
	if (w > 0x7fffffff || h > 0x7fffffff ||
	    pg.bitmap.init((s32)w, (s32)h, (unsigned char)ps.default_pixel) < 0)
		return -1;
	if (pages.size() >= 1024)
		return -1;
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
		return seg_pattern(s, d, len);
	case SEG_HALFTONE_INTERMEDIATE:
	case SEG_HALFTONE:
	case SEG_HALFTONE_LOSSLESS:
		return seg_halftone(st, pages, s, d, len, budget);
	case SEG_GENERIC_INTERMEDIATE:
	case SEG_GENERIC:
	case SEG_GENERIC_LOSSLESS:
		return seg_generic(st, pages, s, d, len, rows);
	case SEG_REFINE_INTERMEDIATE:
	case SEG_REFINE:
	case SEG_REFINE_LOSSLESS:
		return seg_refine(st, pages, s, d, len);
	case SEG_PAGE_INFO:
		return seg_page(st, pages, s, d, len);
	case SEG_END_OF_PAGE:
		pg = page_of(pages, s.page);
		if (!pg)
			return -1;
		ps = &st->page_state[s.page];
		if (ps->unknown_height && ps->end_row >= 0 &&
		    ps->end_row + 1 < pg->bitmap.h) {
			pg->bitmap.h = ps->end_row + 1;
			pg->bitmap.px.resize((size_t)pg->bitmap.h * pg->bitmap.w);
		}
		pg->done = 1;
		return 0;
	case SEG_END_OF_STRIPE:
		pg = page_of(pages, s.page);
		if (!pg || len < 4)
			return -1;
		ps = &st->page_state[s.page];
		ps->end_row = (s32)std::min<u32>(be32(d), 0x7ffffffe);
		return page_grow(pg, ps, (s64)ps->end_row + 1);
	case SEG_END_OF_FILE:
		st->eof = 1;
		return 0;
	case SEG_TABLES:
		if (table_parse(d, len, &s.table) < 0)
			return -1;
		s.has_table = 1;
		return 0;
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
	start = 18 + (mmr ? 0 : ((d[17] >> 1) & 3) ? 2 : 8);
	for (i = start; i + 6 <= len; i++)
		if ((mmr && d[i] == 0 && d[i + 1] == 0) ||
		    (!mmr && d[i] == 0xff && d[i + 1] == 0xac)) {
			u32 r = be32(d + i + 2);
			if (r > 0x7fffffff)
				return -1;
			*rows = (s32)r;
			*dlen = (u32)(i + 6);
			return 0;
		}
	return -1;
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
	s64 budget = 16 * (s64)JBIG2_MAX_PELS;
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

/* append a region segment information field (7.4.1) */
static void put_region(std::vector<unsigned char> *o, s32 w, s32 h, s32 x,
		       s32 y)
{
	put32(o, (u32)w);
	put32(o, (u32)h);
	put32(o, (u32)x);
	put32(o, (u32)y);
	o->push_back(OP_OR);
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
		auto cmp = [&w](u32 a, u32 b) { return w[a] > w[b]; };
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

/* an instance in a text region: its S and T (REFCORNER BOTTOMLEFT) and
   symbol */
struct TextInst {
	s32 s, t, strip;
	u32 sym;
	size_t order;
};

/* the data part of a text region segment for instances ins of region
   (0, top) w by rows, with nsyms symbols in the dictionary */
static void put_text(std::vector<TextInst> &ins, s32 w, s32 rows, s32 top,
		     const std::vector<std::shared_ptr<Jbig2Bitmap>> &syms,
		     s16 huff, std::vector<unsigned char> *o)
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
	put_region(o, w, rows, 0, top);
	put16(o, (u16)(huff | 2 << 2)); /* LOGSBSTRIPS 2, BOTTOMLEFT, OR */
	if (huff)
		put16(o, 0);            /* Tables B.6, B.8 and B.11 */
	put32(o, (u32)ins.size());
	if (huff) {
		BitOut b;
		HuffTable ids;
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
				curs = ins[i].s + syms[ins[i].sym]->w - 1;
			}
			std_table(8)->encode(&b, 0, 1);
		}
		o->insert(o->end(), b.buf.begin(), b.buf.end());
	} else {
		MqEnc e;
		IaCx dt, fs, ds, it;
		std::vector<MqCx> id((size_t)1 << codelen, 0);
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
				curs = ins[i].s + syms[ins[i].sym]->w - 1;
			}
			ia_encode(&e, &ds, 0, 1);
		}
		e.flush(o);
	}
}

/* the data part of a generic region segment for the stripe rows of bm
   from top */
static s16 put_generic(const Jbig2Bitmap &bm, s32 top, s32 rows, s16 mmr,
		       std::vector<unsigned char> *o)
{
	Jbig2Bitmap part;
	crop(bm, 0, top, bm.w, rows, &part);
	put_region(o, bm.w, rows, 0, top);
	if (mmr) {
		std::vector<unsigned char> bits, data;
		if (bm.w > 32000)
			return -1;
		o->push_back(1);
		pack(part, &bits);
		t4_mmr_encode(bits.data(), part.w, part.h, 0, &data);
		o->insert(o->end(), data.begin(), data.end());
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
	return 0;
}

/* encode a page; see jbig2.h */
s16 jbig2_encode(const Jbig2Bitmap &bm, const Jbig2EncOptions &opt,
		 std::vector<unsigned char> *out,
		 std::vector<Jbig2Instance> *instances)
{
	std::vector<unsigned char> d;
	std::vector<Part> parts;
	/* syms: the shared dictionary's symbols, then this page's own */
	std::vector<std::shared_ptr<Jbig2Bitmap>> found, syms, local;
	std::vector<u32> rank, refs;
	const s16 shared = opt.text && opt.dict && !opt.dict->syms.empty();
	u32 number = shared ? opt.dict->segment + 1 : 0, nshared = 0;
	s32 stripe, top;

	out->clear();
	if (instances)
		instances->clear();
	if (bm.w < 1 || bm.h < 1 || bm.px.size() != (size_t)bm.w * bm.h)
		return -1;
	stripe = opt.stripe > 0 ? opt.stripe : (bm.h + 1) / 2;
	stripe = std::max<s32>(1, std::min<s32>(stripe, 0x7fff));
	if (opt.file) {
		out->insert(out->end(), file_id, file_id + 8);
		out->push_back(0x01);   /* sequential, the pages known */
		put32(out, 1);
	}
	/* the page information segment (7.4.8) */
	put32(&d, (u32)bm.w);
	put32(&d, (u32)bm.h);
	put32(&d, opt.xres);
	put32(&d, opt.yres);
	d.push_back(0x01);              /* lossless, default pel 0, OR */
	put16(&d, (u16)(0x8000 | stripe));
	put_segment(out, &number, SEG_PAGE_INFO, 1, {}, d);

	if (opt.text) {
		std::unordered_map<std::string, u32> in_dict;
		std::vector<u32> order;
		if (find_parts(bm, &parts, &found) < 0)
			return -1;
		if (shared) {
			syms = opt.dict->syms;
			nshared = (u32)syms.size();
			for (u32 i = 0; i < nshared; i++)
				in_dict.emplace(sym_key(*syms[i]), i);
			refs.push_back(opt.dict->segment);
		}
		/* the page's own symbols in dictionary order: by height,
		   then by width */
		rank.resize(found.size());
		for (u32 i = 0; i < found.size(); i++) {
			auto it = shared ? in_dict.find(sym_key(*found[i])) : in_dict.end();
			if (it != in_dict.end())
				rank[i] = it->second;
			else
				order.push_back(i);
		}
		std::stable_sort(order.begin(), order.end(), [&found](u32 a, u32 b) {
			if (found[a]->h != found[b]->h)
				return found[a]->h < found[b]->h;
			return found[a]->w < found[b]->w;
		});
		for (u32 i = 0; i < order.size(); i++) {
			rank[order[i]] = nshared + i;
			local.push_back(found[order[i]]);
			syms.push_back(found[order[i]]);
		}
		if (!local.empty()) {
			d.clear();
			put_dict(local, opt.huffman, &d);
			refs.push_back(number);
			put_segment(out, &number, SEG_SYMBOL_DICT, 1, {}, d);
		}
	}
	for (top = 0; top < bm.h; top += stripe) {
		s32 rows = std::min(stripe, bm.h - top);
		d.clear();
		if (opt.text) {
			std::vector<TextInst> ins;
			for (size_t i = 0; i < parts.size(); i++) {
				const Part &p = parts[i];
				u32 sym = rank[p.sym];
				s32 h = syms[sym]->h, t;
				if (p.y >= top + rows || p.y + h <= top)
					continue;
				t = p.y + h - 1 - top;
				ins.push_back({p.x, t, t >= 0 ? t / 4 : -((-t + 3) / 4),
					       sym, i});
			}
			if (!ins.empty()) {
				put_text(ins, bm.w, rows, top, syms, opt.huffman, &d);
				put_segment(out, &number, SEG_TEXT, 1, refs, d);
				if (instances)
					for (auto &t : ins) {
						Jbig2Instance j;
						j.bm = syms[t.sym];
						j.x = t.s;
						j.y = top + t.t - syms[t.sym]->h + 1;
						instances->push_back(j);
					}
			}
		} else {
			if (put_generic(bm, top, rows, opt.huffman, &d) < 0)
				return -1;
			put_segment(out, &number, SEG_GENERIC, 1, {}, d);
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
	std::unordered_map<std::string, std::shared_ptr<Jbig2Bitmap>> bitmap;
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
