/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    jbig2_corpus.cpp - makes the JBIG2 test corpus (dsp/test/jbig2_corpus):
 *                       streams that use the same coding items as the
 *                       conformance streams of T.88 Annex K, from images
 *                       that this program draws. Each stream has the
 *                       pages that it must decode to (PBM, or PPM for a
 *                       coloured page).
 *
 *    jbig2_corpus DIR           write the corpus to DIR
 *    jbig2_corpus --check DIR   compare the corpus in DIR with a new one
 *
 *    The program includes jbig2.cpp, to code each segment with the coders
 *    of the encoder (from a tape of coding decisions, as jbig2_recode()
 *    does). Thus it can make segments with parameters that jbig2_encode()
 *    does not use, and the segments of the T.88 sample software.
 *
 */

#include "../jbig2.cpp"

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace dsp;

typedef std::vector<unsigned char> Bytes;
typedef std::shared_ptr<Jbig2Bitmap> Bm;

/*
 *    images
 */

/* the glyphs of the corpus: 7 rows of 5 pels each, '#' black (a design
   of this program) */
static const char *const glyphs[][7] = {
	{"####.", "#...#", "#...#", "#...#", "#...#", "#...#", "####."},
	{".....", ".....", ".....", "#####", ".....", ".....", "....."},
	{"#...#", "##.##", "#.#.#", "#.#.#", "#...#", "#...#", "#...#"},
	{".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."},
	{"#####", "#....", "#....", "####.", "#....", "#....", "#####"},
	{"..#..", ".#.#.", "#...#", "#####", "#...#", "#...#", "#...#"},
	{"####.", "#...#", "#...#", "####.", "#.#..", "#..#.", "#...#"},
	{".####", "#....", "#....", ".###.", "....#", "....#", "####."},
};
static const u32 nglyphs = sizeof(glyphs) / sizeof(glyphs[0]);

/* glyph g, each pel scale by scale pels */
static Bm glyph(u32 g, s32 scale)
{
	auto b = std::make_shared<Jbig2Bitmap>();
	b->init(5 * scale, 7 * scale, 0);
	for (s32 y = 0; y < b->h; y++)
		for (s32 x = 0; x < b->w; x++)
			b->px[(size_t)y * b->w + x] =
				glyphs[g % nglyphs][y / scale][x / scale] == '#';
	return b;
}

/* a small pseudo-random generator (the same numbers on each system) */
struct Rng {
	u32 s;
	/* the next number, 0 to 2^31 - 1 */
	u32 next()
	{
		s = s * 1103515245u + 12345u;
		return (s >> 1) & 0x7fffffff;
	}
};

/* a page of w by h pels with rows of glyphs (scale pels a glyph pel),
   a frame and a gray ramp (ordered dither) at the bottom right */
static Jbig2Bitmap text_page(s32 w, s32 h, s32 scale, u32 seed)
{
	Jbig2Bitmap p;
	Rng r = {seed};
	p.init(w, h, 0);
	for (s32 x = 0; x < w; x++)
		p.px[x] = p.px[(size_t)(h - 1) * w + x] = 1;
	for (s32 y = 0; y < h; y++)
		p.px[(size_t)y * w] = p.px[(size_t)y * w + w - 1] = 1;
	for (s32 y = 3 * scale; y + 9 * scale < h - h / 4; y += 10 * scale)
		for (s32 x = 3 * scale; x + 6 * scale < w - 2; ) {
			Bm g = glyph(r.next() % nglyphs, scale);
			compose(&p, *g, x, y, OP_OR);
			x += 6 * scale + (s32)(r.next() % 3 == 0 ? 6 * scale : 0);
		}
	for (s32 y = h - h / 4 + 2; y < h - 2; y++)
		for (s32 x = w / 2; x < w - 2; x++)
			p.px[(size_t)y * w + x] =
				(s32)bayer((u32)x % 4, (u32)y % 4) * w / 2 <
				16 * (x - w / 2);
	return p;
}


/*
 *    the tape of a segment: its coding decisions, coded with replay()
 */

/* the decoder contexts that the tapes use (any distinct keys) */
enum {
	K_DH = 1, K_DW, K_EX, K_AI, K_DT, K_FS, K_DS, K_IT, K_RI, K_RDW,
	K_RDH, K_RDX, K_RDY, K_ID, K_GB, K_GR
};

/* the key of context k */
static const void *key(int k)
{
	return (const void *)(uintptr_t)(16 * k);
}

/* an IAx value (or OOB) */
static void e_int(Tape *t, int k, s32 v, s16 oob = 0)
{
	t->ev.emplace_back();
	TapeEv &e = t->ev.back();
	e.kind = TAPE_INT;
	e.cx = key(k);
	e.v = v;
	e.oob = oob;
}

/* an IAID value of len bits */
static void e_iaid(Tape *t, u32 len, u32 v)
{
	t->ev.emplace_back();
	TapeEv &e = t->ev.back();
	e.kind = TAPE_IAID;
	e.cx = key(K_ID);
	e.n = len;
	e.v = (s32)v;
}

/* a generic region bm, arithmetic coding */
static void e_gen(Tape *t, int k, const GenParams &gp, const Jbig2Bitmap &bm)
{
	t->ev.emplace_back();
	TapeEv &e = t->ev.back();
	e.kind = TAPE_GEN;
	e.cx = key(k);
	auto p = std::make_shared<GenParams>(gp);
	if (gp.skip) {
		e.skip = std::make_shared<Jbig2Bitmap>(*gp.skip);
		p->skip = e.skip.get();
	}
	e.gp = p;
	e.bm = std::make_shared<Jbig2Bitmap>(bm);
}

/* a refinement region bm of the reference ref */
static void e_ref(Tape *t, const RefParams &rp, const Jbig2Bitmap &ref,
		  const Jbig2Bitmap &bm)
{
	t->ev.emplace_back();
	TapeEv &e = t->ev.back();
	e.kind = TAPE_REF;
	e.cx = key(K_GR);
	e.ref = std::make_shared<Jbig2Bitmap>(ref);
	auto p = std::make_shared<RefParams>(rp);
	p->ref = e.ref.get();
	e.rp = p;
	e.bm = std::make_shared<Jbig2Bitmap>(bm);
}

/* a value (or OOB) of the Huffman table tab; size 1: the size of the
   data of the next events */
static void e_tab(Tape *t, std::shared_ptr<const HuffTable> tab, s32 v,
		  s16 oob = 0, s16 size = 0)
{
	t->ev.emplace_back();
	TapeEv &e = t->ev.back();
	e.kind = TAPE_HUFF;
	e.table = tab;
	e.v = v;
	e.oob = oob;
	e.size = size;
}

/* a value (or OOB) of the standard table B.n */
static void e_std(Tape *t, s16 n, s32 v, s16 oob = 0, s16 size = 0)
{
	e_tab(t, std::shared_ptr<const HuffTable>(std_table(n),
						  [](const HuffTable *) {}),
	      v, oob, size);
}

/* n bits of the value v */
static void e_bits(Tape *t, u32 n, u32 v)
{
	t->ev.emplace_back();
	t->ev.back().kind = TAPE_BITS;
	t->ev.back().n = n;
	t->ev.back().v = (s32)v;
}

/* an event with no data: TAPE_ALIGN, TAPE_SUB or TAPE_SUBEND */
static void e_mark(Tape *t, unsigned char kind)
{
	t->ev.emplace_back();
	t->ev.back().kind = kind;
}

/* the MMR coding of bm, with an EOFB if eofb is 1 */
static void e_mmr(Tape *t, const Jbig2Bitmap &bm, s16 eofb)
{
	Bytes bits, d;
	pack(bm, &bits);
	t4_mmr_encode(bits.data(), bm.w, bm.h, eofb, &d);
	t->ev.emplace_back();
	t->ev.back().kind = TAPE_MMR;
	t->ev.back().bm = std::make_shared<Jbig2Bitmap>(bm);
	t->ev.back().n = (u32)d.size();
}

/* the bits of b as TAPE_BITS events */
static void e_bitout(Tape *t, const BitOut &b)
{
	for (size_t i = 0; i < b.n; i += 32) {
		u32 n = (u32)std::min<size_t>(32, b.n - i), v = 0;
		for (u32 k = 0; k < n; k++)
			v = v << 1 | ((b.buf[(i + k) >> 3] >> (7 - ((i + k) & 7))) & 1);
		e_bits(t, n, v);
	}
}

/* the coded data of tape t */
static Bytes coded(const Tape &t)
{
	Bytes o;
	if (replay(t, 0, &o) < 0) {
		fprintf(stderr, "jbig2_corpus: a tape does not code\n");
		exit(2);
	}
	return o;
}


/*
 *    segments
 */

/* a stream, and the pages that it must decode to */
struct Stream {
	std::string name, about;
	Bytes data;
	std::vector<Jbig2Bitmap> pages;
	std::vector<std::vector<u32>> colours;  /* RGB of each pel, or empty */
	u32 number = 0;                         /* the next segment number */
};

/* the file header (D.4.1): sequential, npages pages; coloured regions
   if col is 1 */
static void file_header(Stream *s, u32 npages, s16 col = 0)
{
	s->data.insert(s->data.end(), file_id, file_id + 8);
	s->data.push_back(col ? 0x09 : 0x01);
	put32(&s->data, npages);
}

/* a segment of the stream */
static void segment(Stream *s, unsigned char type, u32 page,
		    const std::vector<u32> &refs, const Bytes &d)
{
	put_segment(&s->data, &s->number, type, page, refs, d);
}

/* a page information segment (7.4.8): w by h, flags, striping (0: not
   striped) */
static void page_info(Stream *s, u32 page, s32 w, s32 h, unsigned char flags,
		      u16 striping = 0)
{
	Bytes d;
	put32(&d, (u32)w);
	put32(&d, (u32)h);
	put32(&d, 0);
	put32(&d, 0);
	d.push_back(flags);
	put16(&d, striping);
	segment(s, SEG_PAGE_INFO, page, {}, d);
}

/* an end of page segment */
static void end_page(Stream *s, u32 page)
{
	segment(s, SEG_END_OF_PAGE, page, {}, {});
}

/* an end of file segment */
static void end_file(Stream *s)
{
	segment(s, SEG_END_OF_FILE, 0, {}, {});
}

/* the parameters of a generic region coded with template tmpl, the AT
   pels at (n of them) */
static GenParams gen_params(s16 tmpl, s16 ext, const s8 *at, s16 n, s32 w,
			    s32 h, s16 tpgd = 0)
{
	GenParams gp;
	gp.tmpl = tmpl;
	gp.ext = ext;
	gp.tpgd = tpgd;
	gp.w = w;
	gp.h = h;
	for (s16 i = 0; i < n; i++) {
		gp.atx[i] = at[2 * i];
		gp.aty[i] = at[2 * i + 1];
	}
	return gp;
}

/* a generic region segment for the part (x, y, w, h) of page bm:
   arithmetic coding with template tmpl and the AT pels at (or MMR if
   mmr is 1), on page page with the operator op */
static void generic(Stream *s, u32 page, const Jbig2Bitmap &bm, s32 x, s32 y,
		    s32 w, s32 h, s16 mmr, s16 tmpl, s16 ext, const s8 *at,
		    s16 tpgd, unsigned char op = OP_OR)
{
	Jbig2Bitmap part;
	Tape t;
	Bytes d;
	s16 n = mmr ? 0 : tmpl ? 1 : ext ? 12 : 4;
	crop(bm, x, y, w, h, &part);
	put_region(&d, w, h, x, y, op);
	d.push_back((unsigned char)(mmr | tmpl << 1 | tpgd << 3 | ext << 4));
	for (s16 i = 0; i < 2 * n; i++)
		d.push_back((unsigned char)at[i]);
	if (mmr)
		e_mmr(&t, part, 0);
	else
		e_gen(&t, K_GB, gen_params(tmpl, ext, at, n, w, h, tpgd), part);
	Bytes c = coded(t);
	d.insert(d.end(), c.begin(), c.end());
	segment(s, SEG_GENERIC_LOSSLESS, page, {}, d);
}

/* a symbol instance of a text region: its symbol, its top left pel in
   the region, and (if ri is 1) the bitmap that refines the symbol, with
   RDX and RDY */
struct Inst {
	u32 id;
	s32 x, y;
	s16 ri = 0;
	Bm rbm;
	s32 rdx = 0, rdy = 0;
};

/* the parameters of a text region */
struct Text {
	s16 huff = 0, refine = 0, refcorner = CORNER_TL, transposed = 0;
	s16 combop = OP_OR, rtemplate = 0;
	s32 strips = 1, dsoffset = 0;
	s8 rat[4] = {-1, -1, -1, -1};
	/* 1: code as the T.88 sample software does (no IAIT with
	   refinement, IAFS for the first instance of the region only, the
	   sample refinement template 0) */
	s16 sample = 0;
	const HuffTable *ids = nullptr;         /* Huffman symbol IDs */
	u32 idlen = 0;                          /* the sample ID codes: bits */
};

/* the bitmap that instance i draws */
static const Jbig2Bitmap &inst_bm(const Inst &i, const std::vector<Bm> &syms)
{
	return i.ri ? *i.rbm : *syms[i.id];
}

/* the S and T coordinates of instance i (refer to text_decode()) */
static void inst_st(const Text &p, const Inst &i, const Jbig2Bitmap &b,
		    s32 *s, s32 *t)
{
	s16 right = p.refcorner == CORNER_TR || p.refcorner == CORNER_BR;
	s16 bottom = p.refcorner == CORNER_BL || p.refcorner == CORNER_BR;
	*s = p.transposed ? i.y : i.x;
	*t = p.transposed ? i.x + (right ? b.w - 1 : 0)
			  : i.y + (bottom ? b.h - 1 : 0);
}

/* the refinement parameters of instance i */
static RefParams inst_ref(const Text &p, const Inst &i, const Jbig2Bitmap &sym)
{
	RefParams rp;
	s32 rdw = i.rbm->w - sym.w, rdh = i.rbm->h - sym.h;
	rp.tmpl = p.rtemplate;
	rp.sample = p.sample;
	rp.w = i.rbm->w;
	rp.h = i.rbm->h;
	rp.dx = half_down(rdw) + i.rdx;
	rp.dy = half_down(rdh) + i.rdy;
	for (s16 k = 0; k < 2; k++) {
		rp.atx[k] = p.rat[2 * k];
		rp.aty[k] = p.rat[2 * k + 1];
	}
	return rp;
}

/* the coding decisions of the instances ins (in their order) of a text
   region with the symbols syms, to t; the instances drawn on region
   (if not NULL) */
static void text_tape(Tape *t, const Text &p, const std::vector<Inst> &ins,
		      const std::vector<Bm> &syms, Jbig2Bitmap *region)
{
	u32 codelen = log2up(syms.size()), logstrips = log2up(p.strips);
	s32 firsts = 0, curs = 0, prevk = -1;
	s16 region_first = 1;
	size_t i = 0;
	/* a value: Huffman (table n) or arithmetic (context k) */
	auto val = [&](s16 n, int k, s32 v, s16 oob) {
		if (p.huff)
			e_std(t, n, v, oob);
		else
			e_int(t, k, v, oob);
	};
	val(11, K_DT, 1, 0);            /* STRIPT: -SBSTRIPS */
	while (i < ins.size()) {
		s32 s, tt, k;
		inst_st(p, ins[i], inst_bm(ins[i], syms), &s, &tt);
		k = tt / p.strips;
		if (p.sample)
			k = prevk + 1;
		val(11, K_DT, k - prevk, 0);
		prevk = k;
		for (s16 first = 1; i < ins.size(); i++) {
			const Inst &n = ins[i];
			const Jbig2Bitmap &b = inst_bm(n, syms);
			s32 ks;
			inst_st(p, n, b, &s, &tt);
			ks = tt / p.strips;
			if (!p.sample && ks != k)
				break;
			if (p.sample ? region_first : first) {
				val(6, K_FS, s - firsts, 0);
				firsts = s;
			} else {
				val(8, K_DS, s - curs - p.dsoffset, 0);
			}
			first = region_first = 0;
			{
				/* CURT; the sample software draws at T = CURT +
				   SBSTRIPS (Huffman, or arithmetic with IAIT), or
				   at T = 0 */
				s16 it = p.strips > 1 &&
					 !(p.sample && p.refine && !p.huff);
				s32 curt = tt - k * p.strips;
				if (p.sample)
					curt = p.huff || it ? tt - p.strips : tt;
				if (curt < 0 || curt >= (it ? p.strips : 1)) {
					fprintf(stderr, "jbig2_corpus: T %d is "
						"not in the strip\n", tt);
					exit(2);
				}
				if (it && p.huff)
					e_bits(t, logstrips, (u32)curt);
				else if (it)
					e_int(t, K_IT, curt);
			}
			if (p.huff && p.idlen)
				e_bits(t, p.idlen, n.id);
			else if (p.huff)
				e_tab(t, std::shared_ptr<const HuffTable>(
					      p.ids, [](const HuffTable *) {}), (s32)n.id);
			else
				e_iaid(t, codelen, n.id);
			if (p.refine) {
				if (p.huff)
					e_bits(t, 1, (u32)n.ri);
				else
					e_int(t, K_RI, n.ri);
			}
			if (n.ri) {
				const Jbig2Bitmap &sym = *syms[n.id];
				RefParams rp = inst_ref(p, n, sym);
				val(15, K_RDW, n.rbm->w - sym.w, 0);
				val(15, K_RDH, n.rbm->h - sym.h, 0);
				val(15, K_RDX, n.rdx, 0);
				val(15, K_RDY, n.rdy, 0);
				if (p.huff) {
					e_std(t, 1, 0, 0, 1);   /* RSIZE */
					e_mark(t, TAPE_ALIGN);
					e_mark(t, TAPE_SUB);
					e_ref(t, rp, sym, *n.rbm);
					e_mark(t, TAPE_SUBEND);
				} else {
					e_ref(t, rp, sym, *n.rbm);
				}
			}
			if (region)
				compose(region, b, n.x, n.y, p.combop);
			curs = s + (p.transposed ? b.h : b.w) - 1;
		}
		val(8, K_DS, 0, 1);
	}
}

/* the data of a text region segment: region (x, y, w, h) with the
   operator op, parameters p, instances ins of symbols syms; the
   instances drawn on region (if not NULL) */
static Bytes text_data(const Text &p, s32 x, s32 y, s32 w, s32 h,
		       unsigned char op, const std::vector<Inst> &ins,
		       const std::vector<Bm> &syms, Jbig2Bitmap *region,
		       const BitOut *symcodes = nullptr)
{
	Bytes d;
	Tape t;
	put_region(&d, w, h, x, y, op);
	put16(&d, (u16)(p.huff | p.refine << 1 | log2up(p.strips) << 2 |
			p.refcorner << 4 | p.transposed << 6 | p.combop << 7 |
			(p.dsoffset & 31) << 10 | p.rtemplate << 15));
	if (p.huff)                     /* B.6, B.8, B.11; B.15 */
		put16(&d, p.refine ? 0x1540 : 0);
	if (p.refine && !p.rtemplate)
		for (s16 k = 0; k < 4; k++)
			d.push_back((unsigned char)p.rat[k]);
	put32(&d, (u32)ins.size());
	if (symcodes) {
		e_bitout(&t, *symcodes);
		e_mark(&t, TAPE_ALIGN);
	}
	if (region)
		region->init(w, h, 0);
	text_tape(&t, p, ins, syms, region);
	Bytes c = coded(t);
	d.insert(d.end(), c.begin(), c.end());
	return d;
}

/* the data of a symbol dictionary segment with the new symbols syms (by
   height class; nin input symbols) that exports all its symbols if ex
   is 1. Arithmetic coding with template tmpl and the AT pels at, or
   Huffman coding (collective bitmaps: MMR, or not coded if raw is 1) */
static Bytes dict_data(const std::vector<Bm> &syms, u32 nin, s16 huff,
		       s16 tmpl, const s8 *at, s16 raw = 0, s16 ex = 1)
{
	Bytes d;
	Tape t;
	u32 n = (u32)syms.size(), i = 0;
	s32 prevh = 0;
	put16(&d, (u16)(huff ? 1 : tmpl << 10));
	if (!huff)
		for (s16 k = 0; k < (tmpl ? 2 : 8); k++)
			d.push_back((unsigned char)at[k]);
	put32(&d, ex ? nin + n : n);
	put32(&d, n);
	while (i < n) {
		s32 h = syms[i]->h, prevw = 0, totw = 0;
		u32 first = i;
		if (huff)
			e_std(&t, 4, h - prevh);
		else
			e_int(&t, K_DH, h - prevh);
		prevh = h;
		for (; i < n && syms[i]->h == h; i++) {
			if (huff) {
				e_std(&t, 2, syms[i]->w - prevw);
			} else {
				e_int(&t, K_DW, syms[i]->w - prevw);
				e_gen(&t, K_GB, gen_params(tmpl, 0, at, tmpl ? 1 : 4,
							   syms[i]->w, h), *syms[i]);
			}
			prevw = syms[i]->w;
			totw += syms[i]->w;
		}
		if (huff) {
			Jbig2Bitmap bhc;
			e_std(&t, 2, 0, 1);
			bhc.init(totw, h, 0);
			for (u32 k = first, x = 0; k < i; x += syms[k]->w, k++)
				compose(&bhc, *syms[k], (s32)x, 0, OP_OR);
			if (raw) {
				e_std(&t, 1, 0);
				e_mark(&t, TAPE_ALIGN);
				t.ev.emplace_back();
				t.ev.back().kind = TAPE_RAW;
				t.ev.back().bm = std::make_shared<Jbig2Bitmap>(bhc);
			} else {
				e_std(&t, 1, 0, 0, 1);
				e_mark(&t, TAPE_ALIGN);
				e_mmr(&t, bhc, 0);
			}
		} else {
			e_int(&t, K_DW, 0, 1);
		}
	}
	/* the export runs: the input symbols too if ex is 1 */
	if (huff) {
		e_std(&t, 1, ex ? 0 : (s32)nin);
		e_std(&t, 1, ex ? (s32)(nin + n) : (s32)n);
	} else {
		e_int(&t, K_EX, ex ? 0 : (s32)nin);
		e_int(&t, K_EX, ex ? (s32)(nin + n) : (s32)n);
	}
	Bytes c = coded(t);
	d.insert(d.end(), c.begin(), c.end());
	return d;
}

/* a copy of b, with the pels of the list flip (x, y pairs) changed */
static Bm changed(const Jbig2Bitmap &b, std::vector<s32> flip)
{
	auto r = std::make_shared<Jbig2Bitmap>(b);
	for (size_t i = 0; i + 1 < flip.size(); i += 2)
		r->px[(size_t)flip[i + 1] * r->w + flip[i]] ^= 1;
	return r;
}

/* the glyph symbols of the corpus at scale, in height class order (all
   the same height) */
static std::vector<Bm> glyph_syms(s32 scale)
{
	std::vector<Bm> v;
	for (u32 g = 0; g < nglyphs; g++)
		v.push_back(glyph(g, scale));
	return v;
}

/* instances of the symbols syms in rows (top left at x0, y0, row
   pitch dy) across w pels */
static std::vector<Inst> rows_of(const std::vector<Bm> &syms, s32 x0, s32 y0,
				 s32 w, s32 dy, s32 nrows, u32 seed)
{
	std::vector<Inst> v;
	Rng r = {seed};
	for (s32 row = 0; row < nrows; row++)
		for (s32 x = x0; ; ) {
			Inst i;
			i.id = r.next() % syms.size();
			if (x + syms[i.id]->w > w)
				break;
			i.x = x;
			i.y = y0 + row * dy;
			v.push_back(i);
			x += syms[i.id]->w + 1 + (s32)(r.next() % 3);
		}
	return v;
}

/* the page bm and the pels of value 1 in the colours col */
static std::vector<u32> rgb_of(const Jbig2Page &pg)
{
	std::vector<unsigned char> rgb;
	std::vector<u32> v;
	jbig2_page_rgb(pg, &rgb);
	for (size_t i = 0; i + 2 < rgb.size(); i += 3)
		v.push_back((u32)rgb[i] << 16 | rgb[i + 1] << 8 | rgb[i + 2]);
	return v;
}


/*
 *    the streams
 */

/* the nominal AT pels of template 0 (Table 5) */
static const s8 at0[8] = {3, -1, -3, -1, 2, -2, -2, -2};
/* the nominal AT pel of template 2 and 3 */
static const s8 at2[2] = {2, -1};

/* G01: a fax page, one generic region, MMR (as F01_200_TT9) */
static Stream g01()
{
	Stream s;
	Jbig2Bitmap p = text_page(1728, 2339, 3, 1);
	s.name = "g01_generic_mmr";
	s.about = "A 1728 by 2339 page, one generic region with MMR";
	file_header(&s, 1);
	page_info(&s, 1, p.w, p.h, 1);
	generic(&s, 1, p, 0, 0, p.w, p.h, 1, 0, 0, nullptr, 0);
	end_page(&s, 1);
	end_file(&s);
	s.pages.push_back(p);
	return s;
}

/* G02: a fax page of half height, arithmetic coding with template 0
   (as F01_200_TT10) */
static Stream g02()
{
	Stream s;
	Jbig2Bitmap p = text_page(1728, 1169, 3, 2);
	s.name = "g02_generic_template0";
	s.about = "A 1728 by 1169 page, one generic region with arithmetic "
		  "coding, GBTEMPLATE 0 and the nominal AT pels";
	file_header(&s, 1);
	page_info(&s, 1, p.w, p.h, 1);
	generic(&s, 1, p, 0, 0, p.w, p.h, 0, 0, 0, at0, 0);
	end_page(&s, 1);
	end_file(&s);
	s.pages.push_back(p);
	return s;
}

/* G03: a striped page, a generic region a stripe: templates 0 to 3,
   AT pels that are not the nominal ones, TPGD (as codeStreamTest1_TT4
   and the page 2 of TT1) */
static Stream g03()
{
	Stream s;
	Jbig2Bitmap p = text_page(240, 160, 2, 3);
	static const s8 at_a[8] = {4, -1, -3, -1, 2, -2, -1, -2};
	static const s8 at_b[2] = {-1, -1}, at_c[2] = {-3, -1};
	s.name = "g03_generic_templates";
	s.about = "A striped page (4 stripes of 40 rows, end of stripe "
		  "segments): GBTEMPLATE 0 with TPGD and other AT pels, "
		  "GBTEMPLATE 1, 2 and 3 (3 with TPGD)";
	file_header(&s, 1);
	page_info(&s, 1, p.w, p.h, 1, 0x8000 | 40);
	for (s32 k = 0; k < 4; k++) {
		Bytes d;
		const s8 *at = k == 0 ? at_a : k == 1 ? at_b : k == 2 ? at2 : at_c;
		generic(&s, 1, p, 0, 40 * k, p.w, 40, 0, (s16)k, 0, at,
			k == 0 || k == 3);
		put32(&d, (u32)(40 * k + 39));
		segment(&s, SEG_END_OF_STRIPE, 1, {}, d);
	}
	end_page(&s, 1);
	end_file(&s);
	s.pages.push_back(p);
	return s;
}

/* G04: the extended template (as codeStreamTest1_TT7) */
static Stream g04()
{
	Stream s;
	Jbig2Bitmap p = text_page(200, 120, 2, 4);
	s.name = "g04_generic_extended";
	s.about = "One generic region with EXTTEMPLATE 1 and the 12 nominal "
		  "AT pels (Amendment 2)";
	file_header(&s, 1);
	page_info(&s, 1, p.w, p.h, 1);
	s8 at[24];
	for (s16 i = 0; i < 12; i++) {
		at[2 * i] = ext_at[i][0];
		at[2 * i + 1] = ext_at[i][1];
	}
	generic(&s, 1, p, 0, 0, p.w, p.h, 0, 0, 1, at, 0);
	end_page(&s, 1);
	end_file(&s);
	s.pages.push_back(p);
	return s;
}

/* a page of w by h with a text region of rows of glyphs, and a generic
   region that has the other pels: the page, the instances and the
   region bitmap */
struct TextPage {
	Jbig2Bitmap page, region;
	std::vector<Inst> ins;
	std::vector<Bm> syms;
};

/* T01: Huffman coding: a dictionary (MMR and not coded collective
   bitmaps), a text region (symbol ID table), a generic region (MMR) (as
   codeStreamTest1_TT2, by the Recommendation) */
static Stream t01()
{
	Stream s;
	std::vector<Bm> syms = glyph_syms(2);
	std::vector<Bm> big = glyph_syms(3);
	std::vector<Bm> all;
	Jbig2Bitmap page, region;
	BitOut sc;
	HuffTable ids;
	s.name = "t01_huffman_text";
	s.about = "Huffman coding: two symbol dictionaries (collective "
		  "bitmaps with MMR, and not coded), a text region with a "
		  "symbol ID table, 4 strips and BOTTOMLEFT, a generic region "
		  "with MMR";
	file_header(&s, 1);
	page.init(200, 100, 0);
	page_info(&s, 1, page.w, page.h, 1);
	segment(&s, SEG_SYMBOL_DICT, 1, {}, dict_data(syms, 0, 1, 0, nullptr));
	segment(&s, SEG_SYMBOL_DICT, 1, {},
		dict_data(big, 0, 1, 0, nullptr, 1));
	all = syms;
	all.insert(all.end(), big.begin(), big.end());
	std::vector<unsigned char> lens(all.size(), 4);
	lens[0] = lens[1] = 3;
	lens[12] = lens[13] = lens[14] = lens[15] = 5;
	put_symcodes(&sc, lens);
	table_of(lens, &ids);
	Text p;
	p.huff = 1;
	p.strips = 4;
	p.refcorner = CORNER_BL;
	p.ids = &ids;
	std::vector<Inst> ins = rows_of(all, 2, 2, 196, 26, 3, 5);
	/* (BOTTOMLEFT: the bottom rows of a row are the same, so that the
	   strips go down) */
	for (auto &i : ins)
		i.y += 21 - all[i.id]->h;
	segment(&s, SEG_TEXT_LOSSLESS, 1, {1, 2},
		text_data(p, 0, 0, 200, 80, OP_OR, ins, all, &region, &sc));
	compose(&page, region, 0, 0, OP_OR);
	/* the generic region: a frame at the bottom */
	Jbig2Bitmap g;
	g.init(200, 20, 0);
	for (s32 x = 0; x < 200; x++)
		g.px[(size_t)19 * 200 + x] = g.px[x] = 1;
	compose(&page, g, 0, 80, OP_OR);
	generic(&s, 1, page, 0, 80, 200, 20, 1, 0, 0, nullptr, 0);
	end_page(&s, 1);
	end_file(&s);
	s.pages.push_back(page);
	return s;
}

/* T02: arithmetic coding: a dictionary with GBTEMPLATE 0 and its AT
   pels, a text region with 4 strips (REFCORNER TOPLEFT, SBDSOFFSET), a
   transposed text region with XOR, and a generic region with the other
   pels (as codeStreamTest1_TT3, by the Recommendation) */
static Stream t02()
{
	Stream s;
	std::vector<Bm> syms = glyph_syms(2);
	Jbig2Bitmap page = text_page(240, 120, 2, 7), r1, r2, rest;
	static const s8 at[8] = {2, -1, -3, -1, 2, -2, -2, -2};
	s.name = "t02_arith_text";
	s.about = "Arithmetic coding: a symbol dictionary (SDTEMPLATE 0, AT "
		  "pels that are not the nominal ones), a text region with 4 "
		  "strips, TOPLEFT and SBDSOFFSET 2, a transposed text region "
		  "(BOTTOMRIGHT, XOR), a generic region for the other pels";
	file_header(&s, 1);
	page_info(&s, 1, page.w, page.h, 1);
	segment(&s, SEG_SYMBOL_DICT, 1, {}, dict_data(syms, 0, 0, 0, at));
	Text p;
	p.strips = 4;
	p.dsoffset = 2;
	std::vector<Inst> ins = rows_of(syms, 1, 1, 118, 18, 3, 9);
	for (auto &i : ins)
		i.x += 2 * (s32)(&i - &ins[0]) % 3;
	/* (S goes up in each strip, with SBDSOFFSET 2 between them) */
	std::vector<Inst> a;
	for (size_t k = 0; k < ins.size(); k++) {
		Inst i = ins[k];
		if (!a.empty() && a.back().y == i.y)
			i.x = a.back().x + syms[a.back().id]->w + 2 + (s32)(k % 3);
		else
			i.x = 1 + (s32)(k % 4);
		if (i.x + syms[i.id]->w > 118)
			continue;
		a.push_back(i);
	}
	segment(&s, SEG_TEXT_LOSSLESS, 1, {1},
		text_data(p, 0, 0, 120, 60, OP_OR, a, syms, &r1));
	Text q;
	q.strips = 2;
	q.transposed = 1;
	q.refcorner = CORNER_BR;
	q.combop = OP_XOR;
	std::vector<Inst> b;
	for (s32 col = 0; col < 4; col++)
		for (s32 y = 1, k = 0; y + 14 <= 60; k++) {
			Inst i;
			i.id = (u32)(col * 3 + k) % syms.size();
			i.x = 2 + 14 * col;
			i.y = y;
			b.push_back(i);
			y += syms[i.id]->h + 1;
		}
	segment(&s, SEG_TEXT_LOSSLESS, 1, {1},
		text_data(q, 130, 2, 100, 60, OP_OR, b, syms, &r2));
	/* the page: the text regions, and a generic region of the rest */
	Jbig2Bitmap tx;
	tx.init(page.w, page.h, 0);
	compose(&tx, r1, 0, 0, OP_OR);
	compose(&tx, r2, 130, 2, OP_OR);
	rest = page;
	for (size_t i = 0; i < rest.px.size(); i++)
		rest.px[i] &= !tx.px[i];
	generic(&s, 1, rest, 0, 0, page.w, page.h, 0, 0, 0, at0, 0);
	for (size_t i = 0; i < page.px.size(); i++)
		page.px[i] = rest.px[i] | tx.px[i];
	end_page(&s, 1);
	end_file(&s);
	s.pages.push_back(page);
	return s;
}

/* T03: a dictionary with refinement and aggregation (by the
   Recommendation): a refined symbol and a symbol of 3 instances, and a
   text region that uses them (as codeStreamTest1_TT5) */
static Stream t03()
{
	Stream s;
	std::vector<Bm> syms = glyph_syms(2);
	std::vector<Bm> all = syms;
	Jbig2Bitmap page, region;
	Tape t;
	Bytes d;
	u32 nin = (u32)syms.size(), codelen = log2up(nin + 2);
	s.name = "t03_refagg_dict";
	s.about = "A symbol dictionary with refinement and aggregation "
		  "(SDREFAGG 1, SDRTEMPLATE 0 with AT pels): a refinement of "
		  "one symbol, and a symbol of 3 instances (one refined); a "
		  "text region with these symbols";
	file_header(&s, 1);
	page.init(160, 40, 0);
	page_info(&s, 1, page.w, page.h, 1);
	segment(&s, SEG_SYMBOL_DICT, 1, {}, dict_data(syms, 0, 0, 2, at2));
	/* the refinement dictionary */
	static const s8 rat[4] = {-1, -1, -1, -1};
	put16(&d, (u16)(2 | 2 << 10));
	d.push_back((unsigned char)at2[0]);
	d.push_back((unsigned char)at2[1]);
	for (s16 k = 0; k < 4; k++)
		d.push_back((unsigned char)rat[k]);
	put32(&d, 2);
	put32(&d, 2);
	Bm ref1 = changed(*syms[3], {0, 0, 9, 13, 4, 6});
	Text agg;
	agg.refine = 1;
	agg.rtemplate = 0;
	Inst i1, i2, i3;
	i1.id = 0;
	i1.x = 0;
	i1.y = 0;
	i2.id = 5;
	i2.x = 11;
	i2.y = 0;
	i2.ri = 1;
	i2.rbm = changed(*syms[5], {5, 7});
	i3.id = 2;
	i3.x = 22;
	i3.y = 0;
	Jbig2Bitmap aggbm;
	/* height class 14: the refinement (width 10), then the
	   aggregation (width 32) */
	e_int(&t, K_DH, 14);
	e_int(&t, K_DW, 10);
	e_int(&t, K_AI, 1);
	e_iaid(&t, codelen, 3);
	e_int(&t, K_RDX, 0);
	e_int(&t, K_RDY, 0);
	RefParams rp;
	rp.w = 10;
	rp.h = 14;
	rp.atx[0] = rp.atx[1] = rp.aty[0] = rp.aty[1] = -1;
	e_ref(&t, rp, *syms[3], *ref1);
	all.push_back(ref1);
	e_int(&t, K_DW, 22);
	e_int(&t, K_AI, 3);
	{
		Tape sub;
		std::vector<Inst> v = {i1, i2, i3};
		text_tape(&sub, agg, v, all, nullptr);
		t.ev.insert(t.ev.end(), sub.ev.begin(), sub.ev.end());
		aggbm.init(32, 14, 0);
		for (auto &i : v)
			compose(&aggbm, inst_bm(i, all), i.x, i.y, OP_OR);
	}
	all.push_back(std::make_shared<Jbig2Bitmap>(aggbm));
	e_int(&t, K_DW, 0, 1);
	e_int(&t, K_EX, nin);
	e_int(&t, K_EX, 2);
	Bytes c = coded(t);
	d.insert(d.end(), c.begin(), c.end());
	segment(&s, SEG_SYMBOL_DICT, 1, {1}, d);
	/* the text region: the two new symbols, and two of the first */
	std::vector<Bm> two = {all[nin], all[nin + 1]};
	std::vector<Bm> tsyms = syms;
	tsyms.insert(tsyms.end(), two.begin(), two.end());
	Text p;
	std::vector<Inst> ins;
	s32 x = 2;
	for (u32 id : {8u, 9u, 1u, 9u, 8u, 6u}) {
		Inst i;
		i.id = id;
		i.x = x;
		i.y = 4;
		ins.push_back(i);
		x += tsyms[id]->w + 2;
	}
	/* the text region refers to both dictionaries: SBSYMS is the
	   first dictionary, then the second (its 2 exports) */
	segment(&s, SEG_TEXT_LOSSLESS, 1, {1, 2},
		text_data(p, 0, 10, 160, 24, OP_OR, ins, tsyms, &region));
	compose(&page, region, 0, 10, OP_OR);
	end_page(&s, 1);
	end_file(&s);
	s.pages.push_back(page);
	return s;
}

/* T04: text regions with refinement (SBRTEMPLATE 0 with AT pels, and
   1), arithmetic and Huffman coding, and a generic refinement region
   with TPGR (as codeStreamTest2_TT6, by the Recommendation) */
static Stream t04()
{
	Stream s;
	std::vector<Bm> syms = glyph_syms(2);
	Jbig2Bitmap page, r1, r2, r3;
	s.name = "t04_refinement";
	s.about = "Text regions with refinement: arithmetic with "
		  "SBRTEMPLATE 0 and AT pels (TOPRIGHT), Huffman with "
		  "SBRTEMPLATE 1 (refinement data in RSIZE octets); a generic "
		  "refinement region with TPGR and REPLACE";
	file_header(&s, 1);
	page.init(200, 80, 0);
	page_info(&s, 1, page.w, page.h, 1 | 2);
	segment(&s, SEG_SYMBOL_DICT, 1, {}, dict_data(syms, 0, 0, 2, at2));
	std::vector<Inst> ins = rows_of(syms, 2, 2, 196, 18, 1, 21);
	for (size_t k = 0; k < ins.size(); k += 2) {
		ins[k].ri = 1;
		ins[k].rbm = changed(*syms[ins[k].id],
				     {(s32)k % 10, 3, 9 - (s32)k % 10, 10});
		if (k % 4 == 2) {
			/* a refinement that is larger than its symbol */
			auto b = std::make_shared<Jbig2Bitmap>();
			b->init(12, 15, 0);
			compose(b.get(), *ins[k].rbm, 1, 0, OP_OR);
			b->px[(size_t)14 * 12 + 11] = 1;
			ins[k].rbm = b;
			ins[k].rdx = 0;
		}
	}
	/* (the next instance after a larger refinement moves on) */
	for (size_t k = 1; k < ins.size(); k++) {
		const Jbig2Bitmap &pb = inst_bm(ins[k - 1], syms);
		ins[k].x = ins[k - 1].x + pb.w + 1;
	}
	while (!ins.empty() && ins.back().x + inst_bm(ins.back(), syms).w > 196)
		ins.pop_back();
	Text p;
	p.refine = 1;
	p.refcorner = CORNER_TR;
	p.rat[0] = -2;
	p.rat[1] = -1;
	p.rat[2] = 1;
	p.rat[3] = -1;
	segment(&s, SEG_TEXT_LOSSLESS, 1, {1},
		text_data(p, 0, 0, 200, 20, OP_OR, ins, syms, &r1));
	compose(&page, r1, 0, 0, OP_OR);
	Text q = p;
	q.huff = 1;
	q.rtemplate = 1;
	q.refcorner = CORNER_BL;
	q.strips = 2;
	HuffTable ids;
	BitOut sc;
	std::vector<unsigned char> lens(syms.size(), 3);
	put_symcodes(&sc, lens);
	table_of(lens, &ids);
	q.ids = &ids;
	/* (BOTTOMLEFT: all the instances on one bottom row) */
	std::vector<Inst> qins = ins;
	for (auto &i : qins)
		i.y = 17 - inst_bm(i, syms).h;
	segment(&s, SEG_TEXT_LOSSLESS, 1, {1},
		text_data(q, 0, 24, 200, 20, OP_OR, qins, syms, &r2, &sc));
	compose(&page, r2, 0, 24, OP_OR);
	/* the generic refinement region: rows 48 to 79 of a text page,
	   refined from a copy of r1 that is on the page */
	segment(&s, SEG_TEXT_LOSSLESS, 1, {1},
		text_data(p, 0, 50, 200, 20, OP_OR, ins, syms, &r3));
	compose(&page, r3, 0, 50, OP_OR);
	Jbig2Bitmap before, after = text_page(200, 32, 2, 13);
	crop(page, 0, 48, 200, 32, &before);
	for (size_t i = 0; i < after.px.size(); i++)
		if ((i / 200) % 9 == 0)
			after.px[i] = before.px[i];
	Bytes d;
	Tape t;
	put_region(&d, 200, 32, 0, 48, OP_REPLACE);
	d.push_back(0 | 1 << 1);        /* GRTEMPLATE 0, TPGRON */
	static const s8 grat[4] = {-1, -1, -1, -1};
	for (s16 k = 0; k < 4; k++)
		d.push_back((unsigned char)grat[k]);
	RefParams rp;
	rp.tpgr = 1;
	rp.w = 200;
	rp.h = 32;
	rp.atx[0] = rp.atx[1] = rp.aty[0] = rp.aty[1] = -1;
	e_ref(&t, rp, before, after);
	Bytes c = coded(t);
	d.insert(d.end(), c.begin(), c.end());
	segment(&s, SEG_REFINE_LOSSLESS, 1, {}, d);
	compose(&page, after, 0, 48, OP_REPLACE);
	end_page(&s, 1);
	end_file(&s);
	s.pages.push_back(page);
	return s;
}

/* E01..E05: streams of the encoder (jbig2_encode() and
   jbig2_encode_dict()) */
static Stream encoded(const char *name, const char *about,
		      const Jbig2Bitmap &p, Jbig2EncOptions o)
{
	Stream s;
	s.name = name;
	s.about = about;
	if (jbig2_encode(p, o, &s.data) < 0) {
		fprintf(stderr, "jbig2_corpus: %s does not encode\n", name);
		exit(2);
	}
	s.pages.push_back(p);
	if (o.colour) {
		/* each pel of value 1 has its colour, the others are white */
		std::vector<u32> c(p.px.size());
		for (size_t i = 0; i < c.size(); i++)
			c[i] = p.px[i] ? (*o.colour)[i] : 0xffffff;
		s.colours.push_back(c);
	}
	return s;
}

/* E06: two pages that share a symbol dictionary of no page (as the
   dictionary of no page of codeStreamTest1_TT1) */
static Stream e06()
{
	Stream s;
	Jbig2Bitmap a = text_page(240, 120, 2, 31), b = text_page(240, 120, 2, 32);
	Jbig2Dict dict;
	Bytes d, pa, pb;
	s.name = "e06_shared_dict";
	s.about = "Two pages with a symbol dictionary of no page (page "
		  "association 0) that both pages use";
	if (jbig2_encode_dict({&a, &b}, 0, &dict, &d) < 0)
		exit(2);
	Jbig2EncOptions o;
	o.file = 0;
	o.dict = &dict;
	if (jbig2_encode(a, o, &pa) < 0)
		exit(2);
	file_header(&s, 2);
	s.data.insert(s.data.end(), d.begin(), d.end());
	s.data.insert(s.data.end(), pa.begin(), pa.end());
	/* page 2: the same segments with the page number 2 and segment
	   numbers after those of page 1 */
	if (jbig2_encode(b, o, &pb) < 0)
		exit(2);
	u32 base = 0;
	for (size_t p = 0; p < pa.size(); ) {
		Segment h;
		u32 dlen;
		size_t hlen;
		header_parse(pa.data() + p, pa.size() - p, &h, &dlen, &hlen);
		base = std::max(base, h.number + 1);
		p += hlen + dlen;
	}
	for (size_t p = 0; p < pb.size(); ) {
		Segment h;
		u32 dlen;
		size_t hlen;
		std::vector<u32> refs;
		header_parse(pb.data() + p, pb.size() - p, &h, &dlen, &hlen);
		for (u32 r : h.refs)
			refs.push_back(r == 0 ? 0 : r - dict.segment - 1 + base);
		u32 n = h.number - dict.segment - 1 + base;
		Bytes data(pb.begin() + p + hlen, pb.begin() + p + hlen + dlen);
		if (h.type == SEG_END_OF_FILE)
			break;
		put_segment(&s.data, &n, h.type, 2, refs, data);
		p += hlen + dlen;
	}
	s.number = 0;
	end_file(&s);
	s.pages.push_back(a);
	s.pages.push_back(b);
	return s;
}


/*
 *    the streams of the T.88 sample software (Annex K)
 */

/* S01: a Huffman dictionary with MMR data for each symbol (with an
   EOFB), and a Huffman text region with the symbol ID codes and the T
   values of the sample software (as codeStreamTest1_TT2) */
static Stream s01()
{
	Stream s;
	std::vector<Bm> syms = glyph_syms(2);
	Jbig2Bitmap page, region;
	Tape t;
	Bytes d;
	u32 n = (u32)syms.size(), L = log2up(n);
	s.name = "s01_sample_huffman";
	s.about = "Sample software: a Huffman symbol dictionary with MMR "
		  "data (and an EOFB) for each symbol; a Huffman text region "
		  "with the symbol ID codes of the sample software (each "
		  "code: the run code of its length, then a count) and "
		  "T = CURT + SBSTRIPS";
	file_header(&s, 1);
	page.init(120, 12, 0);
	page_info(&s, 1, page.w, page.h, 1);
	put16(&d, 1);
	put32(&d, n);
	put32(&d, n);
	e_std(&t, 4, 14);
	for (u32 i = 0; i < n; i++)
		e_std(&t, 2, i ? 0 : 10);
	e_std(&t, 2, 0, 1);
	e_std(&t, 1, 999);              /* BMSIZE: not the MMR length */
	e_mark(&t, TAPE_ALIGN);
	for (u32 i = 0; i < n; i++)
		e_mmr(&t, *syms[i], 1);
	e_std(&t, 1, 0);
	e_std(&t, 1, (s32)n);
	Bytes c = coded(t);
	d.insert(d.end(), c.begin(), c.end());
	segment(&s, SEG_SYMBOL_DICT, 1, {}, d);
	/* the text region: 1 strip, BOTTOMLEFT; run code L has length 1,
	   so each symbol code is 0 then L + 1 bits */
	Text p;
	p.huff = 1;
	p.refcorner = CORNER_BL;
	p.sample = 1;
	p.idlen = L + 1;
	BitOut sc;
	for (u32 k = 0; k < 35; k++)
		sc.put(k == L ? 1 : 0, 4);
	for (u32 i = 0; i < n; i++)
		sc.put(0, 1);
	std::vector<Inst> ins;
	for (u32 i = 0, x = 1; i < 2 * n && x + 11 <= 120; i++) {
		Inst k;
		k.id = (i * 3) % n;
		k.x = (s32)x;
		k.y = 1 - 13;           /* T = CURT + 1 = 1: the bottom row */
		ins.push_back(k);
		x += 12;
	}
	Bytes td = text_data(p, 0, 0, 120, 12, OP_OR, ins, syms, &region, &sc);
	segment(&s, SEG_TEXT_LOSSLESS, 1, {}, td);
	compose(&page, region, 0, 0, OP_OR);
	end_page(&s, 1);
	end_file(&s);
	s.pages.push_back(page);
	return s;
}

/* S02: export runs of 0 and 0, a text region that does not refer to
   its dictionary (as codeStreamTest1_TT3), and a dictionary with
   refinement and aggregation in the syntax of the sample software, with
   its refinement template 0 (as codeStreamTest1_TT5) */
static Stream s02()
{
	Stream s;
	std::vector<Bm> syms = glyph_syms(2);
	std::vector<Bm> all = syms;
	Jbig2Bitmap page, region;
	u32 nin = (u32)syms.size();
	s.name = "s02_sample_refagg";
	s.about = "Sample software: a symbol dictionary that exports two "
		  "runs of 0; a dictionary with refinement and aggregation in "
		  "the syntax of the sample software (IAAI refinements, then "
		  "an aggregation, no OOB, IAID of log2(SDNUMEXSYMS) bits, "
		  "the sample refinement template 0); text regions that refer "
		  "to no dictionary";
	file_header(&s, 1);
	page.init(160, 36, 0);
	page_info(&s, 1, page.w, page.h, 1);
	{
		/* the first dictionary, with the export runs 0, 0 */
		Bytes d = dict_data(syms, 0, 0, 0, at0);
		Tape t;
		/* code it again with the runs 0, 0 */
		u32 i = 0;
		s32 prevw = 0;
		d.resize(2 + 8 + 8);
		e_int(&t, K_DH, 14);
		for (; i < nin; i++) {
			e_int(&t, K_DW, syms[i]->w - prevw);
			prevw = syms[i]->w;
			e_gen(&t, K_GB, gen_params(0, 0, at0, 4, syms[i]->w, 14),
			      *syms[i]);
		}
		e_int(&t, K_DW, 0, 1);
		e_int(&t, K_EX, 0);
		e_int(&t, K_EX, 0);
		Bytes c = coded(t);
		d.insert(d.end(), c.begin(), c.end());
		segment(&s, SEG_SYMBOL_DICT, 1, {}, d);
	}
	/* the dictionary of the sample software: SDNUMEXSYMS 3, 2 new
	   symbols, IAID of log2(3) = 2 bits */
	Bytes d;
	Tape t;
	put16(&d, 2);
	for (s16 k = 0; k < 8; k++)
		d.push_back((unsigned char)at0[k]);
	for (s16 k = 0; k < 4; k++)
		d.push_back(0xff);      /* the nominal RAT pels (-1, -1) */
	put32(&d, 3);
	put32(&d, 2);
	RefParams rp;
	rp.sample = 1;
	rp.w = 10;
	rp.h = 14;
	rp.atx[0] = rp.atx[1] = rp.aty[0] = rp.aty[1] = -1;
	Bm ref1 = changed(*syms[2], {1, 1, 8, 12});
	e_int(&t, K_DH, 14);
	e_int(&t, K_DW, 10);
	e_int(&t, K_AI, 1);
	e_iaid(&t, 2, 2);
	e_int(&t, K_RDX, 0);
	e_int(&t, K_RDY, 0);
	e_ref(&t, rp, *syms[2], *ref1);
	all.push_back(ref1);
	/* the aggregation: 2 instances, refinement 0, T 0 */
	e_int(&t, K_DW, 12);
	e_int(&t, K_AI, 2);
	Text agg;
	agg.refine = 1;
	agg.sample = 1;
	Inst a, b;
	a.id = 0;
	a.x = 0;
	a.y = 0;
	b.id = 1;
	b.x = 11;
	b.y = 0;
	Jbig2Bitmap aggbm;
	aggbm.init(22, 14, 0);
	{
		Tape sub;
		std::vector<Inst> v = {a, b};
		/* (the aggregation codes IAID with 2 bits too) */
		std::vector<Bm> four(all.begin(), all.begin() + 4);
		text_tape(&sub, agg, v, four, nullptr);
		t.ev.insert(t.ev.end(), sub.ev.begin(), sub.ev.end());
		for (auto &i : v)
			compose(&aggbm, *all[i.id], i.x, i.y, OP_OR);
	}
	all.push_back(std::make_shared<Jbig2Bitmap>(aggbm));
	e_int(&t, K_EX, 0);
	e_int(&t, K_EX, 0);
	Bytes c = coded(t);
	d.insert(d.end(), c.begin(), c.end());
	segment(&s, SEG_SYMBOL_DICT, 1, {}, d);
	/* the text region: the symbols of the sample software are the new
	   symbols of the two dictionaries (10 of them) */
	Text p;
	p.strips = 4;
	std::vector<Inst> ins;
	s32 x = 2;
	for (u32 id : {8u, 9u, 0u, 9u, 3u, 8u}) {
		Inst i;
		i.id = id;
		i.x = x;
		i.y = 6;
		ins.push_back(i);
		x += all[id]->w + 2;
	}
	/* (the decoder decodes it as the sample software codes it: T is
	   CURT + SBSTRIPS) */
	p.sample = 1;
	Bytes td = text_data(p, 0, 10, 160, 24, OP_OR, ins, all, &region);
	segment(&s, SEG_TEXT_LOSSLESS, 1, {}, td);
	compose(&page, region, 0, 10, OP_OR);
	end_page(&s, 1);
	end_file(&s);
	s.pages.push_back(page);
	return s;
}

/* S03: a text region with refinement as the sample software codes it
   (no IAIT, T 0, IAFS for the first instance only), coloured with the
   RGB value of each instance (NCOMP 3) and the operator OR, and a
   generic region that is not coloured on the coloured page (as
   codeStreamTest2_TT6 and codeStreamTest3_TT8) */
static Stream s03()
{
	Stream s;
	std::vector<Bm> syms = glyph_syms(2);
	Jbig2Bitmap page, region;
	std::vector<u32> col;
	s.name = "s03_sample_colour";
	s.about = "Sample software: a coloured text region with refinement "
		  "(SBRTEMPLATE 1, 4 strips, no IAIT, T 0, IAFS for the "
		  "first instance only), the RGB value of each instance "
		  "(NCOMP 3), the operator OR; a generic region that is not "
		  "coloured (the sample decoder does not draw it)";
	file_header(&s, 1, 1);
	page.init(140, 14, 0);
	page_info(&s, 1, page.w, page.h, 1 | 2 | 0x80);
	segment(&s, SEG_SYMBOL_DICT, 1, {}, dict_data(syms, 0, 0, 0, at0));
	Text p;
	p.refine = 1;
	p.rtemplate = 1;
	p.strips = 4;
	p.sample = 1;
	std::vector<Inst> ins;
	for (u32 i = 0, x = 0; i < 12 && x + 10 <= 140; i++) {
		Inst k;
		k.id = (i * 5) % syms.size();
		k.x = (s32)x;
		k.y = 0;
		if (i % 3 == 1) {
			k.ri = 1;
			k.rbm = changed(*syms[k.id], {(s32)i % 10, 5});
		}
		ins.push_back(k);
		x += 11 + i % 2;
	}
	Bytes d = text_data(p, 0, 0, 140, 14, OP_OR, ins, syms, &region);
	/* the colour section: NCOMP 3, COMPLEN 1, an RGB value an
	   instance */
	T45Values v;
	v.ncomp = 3;
	v.complen = 1;
	static const u32 rgb[4] = {0xc00000, 0x00a000, 0x0000e0, 0x806000};
	for (size_t i = 0; i < ins.size(); i++)
		for (s16 k = 2; k >= 0; k--)
			v.vals.push_back((rgb[i % 4] >> (8 * k)) & 0xff);
	Bytes cs;
	t45_encode(v, &cs);
	d[16] |= 8;                     /* COLEXTFLAG */
	d.insert(d.end(), cs.begin(), cs.end());
	put32(&d, (u32)cs.size() + 4);
	segment(&s, SEG_TEXT_LOSSLESS, 1, {}, d);
	/* the page: each instance in its colour, a later one on top */
	page = region;
	col.assign(page.px.size(), 0xffffff);
	for (size_t i = 0; i < ins.size(); i++) {
		const Jbig2Bitmap &b = inst_bm(ins[i], syms);
		for (s32 y = 0; y < b.h; y++)
			for (s32 x = 0; x < b.w; x++)
				if (b.at(x, y))
					col[(size_t)(ins[i].y + y) * page.w +
					    ins[i].x + x] = rgb[i % 4];
	}
	/* a generic region that the sample decoder does not draw */
	Jbig2Bitmap g = text_page(140, 14, 1, 41);
	generic(&s, 1, g, 0, 0, 140, 14, 0, 0, 0, at0, 0);
	end_page(&s, 1);
	end_file(&s);
	s.pages.push_back(page);
	s.colours.push_back(col);
	return s;
}

/* all the streams of the corpus */
/* all the streams of the corpus, in the order of corpus.tsv */
static std::vector<Stream> corpus()
{
	std::vector<Stream> v;
	v.push_back(g01());
	v.push_back(g02());
	v.push_back(g03());
	v.push_back(g04());
	v.push_back(t01());
	v.push_back(t02());
	v.push_back(t03());
	v.push_back(t04());
	{
		Jbig2EncOptions o;
		o.huffman = 1;
		v.push_back(encoded("e01_encoder_huffman",
				    "The encoder: T.89 profile 1 (Huffman text "
				    "regions and MMR), 2 stripes",
				    text_page(300, 200, 2, 51), o));
	}
	{
		Jbig2EncOptions o;
		o.refine = 2;
		v.push_back(encoded("e02_encoder_refine",
				    "The encoder: lossy text regions "
				    "(intermediate) refined by generic "
				    "refinement regions with TPGR",
				    text_page(300, 200, 2, 52), o));
	}
	{
		Jbig2EncOptions o;
		Jbig2Area a;
		a.x = 0;
		a.y = 160;
		a.w = 300;
		a.h = 40;
		o.halftone_areas.push_back(a);
		v.push_back(encoded("e03_encoder_halftone",
				    "The encoder: a pattern dictionary and a "
				    "halftone region (arithmetic coding)",
				    text_page(300, 200, 2, 53), o));
		o.huffman = 1;
		v.push_back(encoded("e04_encoder_halftone_mmr",
				    "The encoder: a pattern dictionary and a "
				    "halftone region (MMR)",
				    text_page(300, 200, 2, 54), o));
	}
	{
		static std::vector<u32> col;
		Jbig2Bitmap p = text_page(300, 120, 2, 55);
		Jbig2EncOptions o;
		col.assign(p.px.size(), 0);
		for (size_t i = 0; i < col.size(); i++)
			col[i] = (i % p.w) < 150 ? 0x0000ff : (i / p.w) < 60
				? 0xff0000 : 0x123456;
		o.colour = &col;
		o.refine = 1;
		v.push_back(encoded("e05_encoder_colour",
				    "The encoder: a coloured page (Amendment "
				    "3): a colour palette segment, coloured "
				    "text regions with refinement and coloured "
				    "generic regions",
				    p, o));
	}
	v.push_back(e06());
	v.push_back(s01());
	v.push_back(s02());
	v.push_back(s03());
	return v;
}


/*
 *    the files
 */

/* the PBM (P4) of bm */
static Bytes pbm(const Jbig2Bitmap &bm)
{
	std::string h = "P4\n" + std::to_string(bm.w) + " " +
			std::to_string(bm.h) + "\n";
	Bytes o(h.begin(), h.end()), bits;
	pack(bm, &bits);
	o.insert(o.end(), bits.begin(), bits.end());
	return o;
}

/* the PPM (P6) of the colours c of a page w by h */
static Bytes ppm(const std::vector<u32> &c, s32 w, s32 h)
{
	std::string hd = "P6\n" + std::to_string(w) + " " +
			 std::to_string(h) + "\n255\n";
	Bytes o(hd.begin(), hd.end());
	for (u32 v : c) {
		o.push_back((unsigned char)(v >> 16));
		o.push_back((unsigned char)(v >> 8));
		o.push_back((unsigned char)v);
	}
	return o;
}

/* the file path in dir */
static std::string path_of(const std::string &dir, const std::string &f)
{
	return dir + "/" + f;
}

/* the octets of file path; 0 if it cannot be read */
static s16 read_file(const std::string &path, Bytes *b)
{
	FILE *f = fopen(path.c_str(), "rb");
	int ch;
	if (!f)
		return 0;
	b->clear();
	while ((ch = fgetc(f)) != EOF)
		b->push_back((unsigned char)ch);
	fclose(f);
	return 1;
}

/* write b to path, or (check 1) compare it with the file. Returns 0,
   or -1. */
static s16 put_file(const std::string &path, const Bytes &b, s16 check)
{
	if (check) {
		Bytes old;
		if (!read_file(path, &old) || old != b) {
			fprintf(stderr, "jbig2_corpus: %s is not the same\n",
				path.c_str());
			return -1;
		}
		return 0;
	}
	FILE *f = fopen(path.c_str(), "wb");
	if (!f || fwrite(b.data(), 1, b.size(), f) != b.size()) {
		fprintf(stderr, "jbig2_corpus: cannot write %s\n", path.c_str());
		if (f)
			fclose(f);
		return -1;
	}
	fclose(f);
	return 0;
}

/* print the first segment of data (D.1 organisation) that does not
   decode: the decisions that it decoded, then its number and type */
static void diagnose(const Bytes &data)
{
	Jbig2State st;
	std::vector<Jbig2Page> pages;
	s64 budget = 16 * (s64)JBIG2_MAX_PELS;
	size_t p = 13;
	while (p < data.size() && !st.eof) {
		Segment hs;
		u32 dlen;
		size_t hlen;
		if (header_parse(data.data() + p, data.size() - p, &hs, &dlen,
				 &hlen) < 0 || dlen > data.size() - p - hlen) {
			fprintf(stderr, "  header at %zu is not valid\n", p);
			return;
		}
		p += hlen;
		Segment &s = st.segs[hs.number];
		s = hs;
		Tape t;
		s16 r;
		/* (with the decisions that it decoded) */
		g_tape = &t;
		r = seg_decode(&st, pages, s, data.data() + p, dlen, -1, &budget);
		g_tape = nullptr;
		if (r < 0) {
			for (const TapeEv &e : t.ev)
				fprintf(stderr, "    event %u: n %u, v %d, oob %d\n",
					e.kind, e.n, e.v, e.oob);
			fprintf(stderr, "  segment %u (type %u, %u octets) does "
				"not decode\n", hs.number, hs.type, dlen);
			return;
		}
		p += dlen;
	}
}

/* check that stream s decodes to its pages and recodes to the same
   octets. Returns 0, or -1. */
static s16 verify(const Stream &s)
{
	Jbig2Decoder d;
	Bytes again;
	if (d.decode(s.data.data(), s.data.size()) < 0 ||
	    d.pages.size() != s.pages.size()) {
		fprintf(stderr, "jbig2_corpus: %s does not decode\n", s.name.c_str());
		diagnose(s.data);
		return -1;
	}
	for (size_t i = 0; i < s.pages.size(); i++) {
		const Jbig2Page &p = d.pages[i];
		if (p.bitmap.w != s.pages[i].w || p.bitmap.h != s.pages[i].h ||
		    p.bitmap.px != s.pages[i].px ||
		    (i < s.colours.size() && rgb_of(p) != s.colours[i])) {
			fprintf(stderr, "jbig2_corpus: %s page %zu is not the "
				"same\n", s.name.c_str(), i + 1);
			return -1;
		}
	}
	if (jbig2_recode(s.data.data(), s.data.size(), &again) < 0 ||
	    again != s.data) {
		fprintf(stderr, "jbig2_corpus: %s does not recode\n", s.name.c_str());
		return -1;
	}
	return 0;
}

/* write (or check) the corpus in argv[1] (argv[2] with --check) */
int main(int argc, char **argv)
{
	s16 check = argc == 3 && std::string(argv[1]) == "--check";
	std::string dir;
	std::string list;
	s16 bad = 0;
	if (argc != 2 && !check) {
		fprintf(stderr, "usage: jbig2_corpus [--check] DIR\n");
		return 2;
	}
	dir = argv[argc - 1];
	for (const Stream &s : corpus()) {
		if (verify(s) < 0)
			bad = 1;
		bad |= put_file(path_of(dir, s.name + ".jb2"), s.data, check) < 0;
		for (size_t i = 0; i < s.pages.size(); i++) {
			std::string f = s.name + "." + std::to_string(i + 1);
			if (i < s.colours.size())
				bad |= put_file(path_of(dir, f + ".ppm"),
						ppm(s.colours[i], s.pages[i].w,
						    s.pages[i].h), check) < 0;
			else
				bad |= put_file(path_of(dir, f + ".pbm"),
						pbm(s.pages[i]), check) < 0;
		}
		list += s.name + "\t" + std::to_string(s.pages.size()) + "\t" +
			s.about + "\n";
	}
	bad |= put_file(path_of(dir, "corpus.tsv"),
			Bytes(list.begin(), list.end()), check) < 0;
	return bad ? 1 : 0;
}
