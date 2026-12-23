/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    hw_test.cpp - the hardware the harnesses emulate (hw/), on a host of
 *                  the test's own: the ICH's bus masters as the soft
 *                  modems' drivers run them; the HD Audio controller's
 *                  immediate commands and streams, with the Si3054 modem
 *                  codec on it; the TMS320C5x's parts and the Si3034's
 *                  master clock that the Courier 3453B uses (the 8K mask
 *                  ROM, the program RAM of its own, XF, BIO, the timer,
 *                  the serial port's frames, the interrupts); the
 *                  80C186EB's serial receiver at its own rate, its timer
 *                  gate and its interrupt pins
 *
 *    The bus addresses are offsets into an arena (the mixin's bus
 *    offset), so the test runs as a 64 bit program too.
 *
 */

#include <gtest/gtest.h>

#include <string.h>

#include "hw/c5x_periph.hpp"
#include "hw/codec_line.hpp"
#include "hw/hda.hpp"
#include "hw/i80186eb.hpp"
#include "hw/ich.hpp"
#include "hw/si3034.hpp"
#include "hw/si3054_hda.hpp"
#include "hw/tms320c5x.hpp"

using namespace half;

namespace {

enum { NAMBAR = 0x1000, NABMBAR = 0x1100, BDL = 0x100 };
/* PCM in's registers */
enum { PI_BDBAR = 0x00, PI_CIV = 0x04, PI_LVI = 0x05, PI_SR = 0x06,
       PI_PICB = 0x08, PI_CR = 0x0b };

/* the host: its bus addresses offsets into its arena; no codec, no
   log */
struct ArenaHost : Ich<ArenaHost> {
	int dbg = 0;
	u32 *arena;

	/* the host on arena a, its descriptor list at BDL: buffers 0..3 of 4
	   samples each, with IOC */
	explicit ArenaHost(u32 *a) :
		Ich(NAMBAR, NABMBAR, false, (uintptr_t)a), arena(a)
	{
		/* the descriptor list at BDL (0: none), buffers 0..3 of 4
		   samples each, IOC */
		for (int i = 0; i < 4; i++) {
			arena[BDL / 4 + 2 * i] = 0x1000 + 0x100 * i;
			arena[BDL / 4 + 2 * i + 1] = 4 | 0x80000000u;
		}
	}
	/* (no log) */
	void log(const char *, ...) {}
	/* the time, always 0 ms */
	unsigned long long ms() const { return 0; }
	/* (no codec: its registers read 0) */
	word codec_read(int) { return 0; }
	/* (no codec: writes to it go nowhere) */
	void codec_write(int, word) {}

	/* v written to the bus master's register r (size bytes) */
	void out(unsigned r, u32 v, int size) { ich_io_out(NABMBAR + r, v, size); }
	/* the bus master's register r (size bytes) */
	u32 in(unsigned r, int size)
	{
		u32 v = 0;
		ich_io_in(NABMBAR + r, size, &v);
		return v;
	}
	/* sample i of buffer b, as PCM in wrote it */
	short at(int b, int i) const
	{
		return ((const short *)((const char *)arena + 0x1000 + 0x100 * b))[i];
	}
	/* PCM in run from a reset, lvi its last valid buffer */
	void run(int lvi, byte cr = CR_RPBM | CR_IOCE | CR_LVBIE)
	{
		out(PI_CR, CR_RR, 1);
		out(PI_BDBAR, BDL, 4);
		out(PI_LVI, lvi, 1);
		out(PI_CR, cr, 1);
	}
	/* n samples into PCM in, numbered from first */
	void feed(int n, short first)
	{
		for (int i = 0; i < n; i++)
			ich_sample(pcm_in, first + i);
	}
};

class Ich_ : public ::testing::Test {
protected:
	alignas(8) u32 arena[4096] = {};
	ArenaHost h{arena};
};

}

/* the buffers in turn, each done with IOC: BCIS and the interrupt; the
   status cleared by writing its bits */
TEST_F(Ich_, BuffersInTurn)
{
	h.run(3);
	h.feed(4, 1);
	EXPECT_EQ(h.at(0, 0), 1);
	EXPECT_EQ(h.at(0, 3), 4);
	EXPECT_TRUE(h.in(PI_SR, 2) & ArenaHost::SR_BCIS);
	EXPECT_TRUE(h.ich_irq());
	EXPECT_EQ(h.in(PI_CIV, 1), 1u);
	h.out(PI_SR, ArenaHost::SR_BCIS, 2);
	EXPECT_FALSE(h.ich_irq());
	h.feed(2, 5);
	EXPECT_EQ(h.at(1, 0), 5);
	EXPECT_EQ(h.in(PI_PICB, 2), 2u);
}

/* done with the last valid buffer it halts (LVBCI, CELV, DCH), and goes
   on with the next once LVI moves past it, as the driver does in the
   interrupt */
TEST_F(Ich_, HaltsAtLviResumesWhenItMoves)
{
	h.run(0);
	h.feed(4, 1);
	u32 sr = h.in(PI_SR, 2);
	EXPECT_TRUE(sr & ArenaHost::SR_LVBCI);
	EXPECT_TRUE(sr & ArenaHost::SR_CELV);
	EXPECT_TRUE(sr & ArenaHost::SR_DCH);
	h.feed(2, 100);                 /* halted: nothing written */
	EXPECT_EQ(h.at(1, 0), 0);
	h.out(PI_SR, ArenaHost::SR_LVBCI | ArenaHost::SR_BCIS, 2);
	h.out(PI_LVI, 2, 1);
	h.feed(4, 5);
	EXPECT_EQ(h.at(1, 0), 5);
	EXPECT_EQ(h.at(1, 3), 8);
	EXPECT_FALSE(h.in(PI_SR, 2) & ArenaHost::SR_DCH);
	EXPECT_EQ(h.in(PI_CIV, 1), 2u);
}

/* paused and run again, it goes on where it was (RPBM keeps the state),
   not from the buffer's start */
TEST_F(Ich_, PauseKeepsItsPlace)
{
	h.run(3);
	h.feed(2, 1);
	h.out(PI_CR, ArenaHost::CR_IOCE, 1);     /* pause */
	EXPECT_TRUE(h.in(PI_SR, 2) & ArenaHost::SR_DCH);
	h.feed(2, 100);                     /* paused: nothing written */
	h.out(PI_CR, ArenaHost::CR_RPBM | ArenaHost::CR_IOCE, 1);
	h.feed(2, 3);
	EXPECT_EQ(h.at(0, 0), 1);
	EXPECT_EQ(h.at(0, 1), 2);
	EXPECT_EQ(h.at(0, 2), 3);
	EXPECT_EQ(h.at(0, 3), 4);
	EXPECT_EQ(h.in(PI_CIV, 1), 1u);
}

/* a reset (RR): back to descriptor 0, halted, the status clear */
TEST_F(Ich_, Reset)
{
	h.run(3);
	h.feed(5, 1);
	h.out(PI_CR, ArenaHost::CR_RR, 1);
	EXPECT_EQ(h.in(PI_CIV, 1), 0u);
	EXPECT_EQ(h.in(PI_SR, 2), (u32)ArenaHost::SR_DCH);
	EXPECT_FALSE(h.ich_irq());
	h.out(PI_CR, ArenaHost::CR_RPBM, 1);
	h.feed(1, 50);
	EXPECT_EQ(h.at(0, 0), 50);
}

/*
 *    the HD Audio controller and the Si3054
 */

namespace {

struct HdaHost : HdaController<HdaHost>, Si3054Hda<HdaHost> {
	int dbg = 0;
	/* (no log) */
	void log(const char *, ...) {}
	/* the controller's codec command, answered by the Si3054 */
	u32 hda_codec_command(u32 cmd) { return si3054_command(cmd); }

	/* a command through the immediate command interface */
	u32 cmd(unsigned nid, unsigned verb, unsigned payload, bool four = false)
	{
		hda_write(ICOI, nid << 20 | (four ? (verb & 0xf) << 16 | (payload & 0xffff) :
					     (verb & 0xfff) << 8 | (payload & 0xff)), 4);
		hda_write(ICIS, ICIS_IRV, 2);
		hda_write(ICIS, ICIS_ICB, 2);
		EXPECT_TRUE(hda_read(ICIS, 2) & ICIS_IRV);
		return hda_read(IRII, 4);
	}
	/* the Si3054's register r (read with verb 0x9) */
	u32 reg(unsigned r) { return cmd(r, 0x9, 0, true); }
	/* the Si3054's register r set to v (written with verb 0x1) */
	void set(unsigned r, unsigned v) { cmd(r, 0x1, v, true); }
};

class Hda_ : public ::testing::Test {
protected:
	HdaHost h;
	alignas(128) byte bdl[128] = {};
	short buf[8] = {};

	/* the controller out of reset, bdl two entries of four samples of buf
	   each, IOC on the second */
	void SetUp() override
	{
		h.hda_write(HdaHost::GCTL, HdaHost::GCTL_CRST, 4);
		/* two entries of four samples each, IOC on the second */
		for (int i = 0; i < 2; i++) {
			uint64_t a = (uintptr_t)(buf + 4 * i);
			for (int k = 0; k < 8; k++)
				bdl[16 * i + k] = (byte)(a >> 8 * k);
			bdl[16 * i + 8] = 8;
			bdl[16 * i + 12] = i == 1;
		}
	}
	/* stream d set up on bdl with stream number tag, and run */
	void run(int d, int tag)
	{
		unsigned b = HdaHost::SD0 + d * HdaHost::SD_SIZE;
		uint64_t a = (uintptr_t)bdl;
		h.hda_write(b + HdaHost::SD_CTL, HdaHost::CTL_SRST, 1);
		EXPECT_TRUE(h.hda_read(b + HdaHost::SD_CTL, 1) & HdaHost::CTL_SRST);
		h.hda_write(b + HdaHost::SD_CTL, 0, 1);
		h.hda_write(b + HdaHost::SD_BDPL, (u32)a, 4);
		h.hda_write(b + HdaHost::SD_BDPU, (u32)(a >> 32), 4);
		h.hda_write(b + HdaHost::SD_CBL, 16, 4);
		h.hda_write(b + HdaHost::SD_LVI, 1, 2);
		h.hda_write(b + HdaHost::SD_FMT, HdaHost::hda_fmt(9600), 2);
		h.hda_write(b + HdaHost::SD_CTL + 2, (u32)tag << 4, 1);
		h.hda_write(b + HdaHost::SD_CTL, HdaHost::CTL_IOCE | HdaHost::CTL_RUN, 1);
	}
};

}

/* out of reset the codec is on SDIN 0, and answers: its IDs, its modem
   function group, its registers (EXTENDED_MID ready once written, the
   link's frame detect, CHIPID read only) */
TEST_F(Hda_, CommandsReachTheCodec)
{
	EXPECT_EQ(h.hda_read(HdaHost::STATESTS, 2), 1u);
	EXPECT_EQ(h.cmd(0, 0xf00, 0x00), 0x163c3055u);
	EXPECT_EQ(h.cmd(0, 0xf00, 0x04), 0x00010001u);
	EXPECT_EQ(h.cmd(1, 0xf00, 0x05) & 0xff, 0x02u);
	EXPECT_EQ(h.reg(HdaHost::EXTENDED_MID) & 0xf, 0u);
	h.set(HdaHost::EXTENDED_MID, 0);
	EXPECT_EQ(h.reg(HdaHost::EXTENDED_MID) & 0xf, 0xfu);
	EXPECT_TRUE(h.reg(HdaHost::LINE_STATUS) & 0x40);
	u32 id = h.reg(HdaHost::CHIPID);
	h.set(HdaHost::CHIPID, 0);
	EXPECT_EQ(h.reg(HdaHost::CHIPID), id);
	h.set(HdaHost::LINE_RATE, 8000);
	EXPECT_EQ(h.si3054_rate(), 8000u);
	h.cmd(0, 0x7ff, 0);             /* the codec's reset */
	EXPECT_EQ(h.si3054_rate(), 9600u);
	EXPECT_EQ(h.si3054_bad, 0ul);
	h.cmd(1, 0x123, 0);             /* no such verb */
	EXPECT_EQ(h.si3054_bad, 1ul);
	/* the controller's reset: STATESTS cleared by a write of 1 */
	h.hda_write(HdaHost::STATESTS, 1, 2);
	EXPECT_EQ(h.hda_read(HdaHost::STATESTS, 2), 0u);
}

/* the stream formats of the Si3054's rates: 48 kHz over 6, 5, 3 */
TEST_F(Hda_, Formats)
{
	EXPECT_EQ(HdaHost::hda_fmt(8000), 0x0510);
	EXPECT_EQ(HdaHost::hda_fmt(9600), 0x0410);
	EXPECT_EQ(HdaHost::hda_fmt(16000), 0x0210);
	for (unsigned r : { 8000u, 9600u, 16000u, 48000u, 96000u })
		EXPECT_EQ(HdaHost::hda_fmt_rate(HdaHost::hda_fmt(r)), r);
}

/* an input stream: its samples in its entries in turn, LPIB round the
   cyclic buffer, BCIS (an interrupt with IOCE and GIE) at the IOC
   entry's end; only its own stream number's samples */
TEST_F(Hda_, InputStreamWalksItsList)
{
	run(HdaHost::IN, 1);
	short s = 7;
	EXPECT_FALSE(h.hda_dma(HdaHost::IN, 2, &s));
	for (short i = 1; i <= 7; i++)
		EXPECT_TRUE(h.hda_dma(HdaHost::IN, 1, &i));
	EXPECT_EQ(h.hda_read(HdaHost::SD0 + HdaHost::SD_LPIB, 4), 14u);
	EXPECT_FALSE(h.hda_read(HdaHost::SD0 + HdaHost::SD_STS, 1) & HdaHost::STS_BCIS);
	s = 8;
	h.hda_dma(HdaHost::IN, 1, &s);
	for (int i = 0; i < 8; i++)
		EXPECT_EQ(buf[i], i + 1);
	EXPECT_EQ(h.hda_read(HdaHost::SD0 + HdaHost::SD_LPIB, 4), 0u);
	EXPECT_TRUE(h.hda_read(HdaHost::SD0 + HdaHost::SD_STS, 1) & HdaHost::STS_BCIS);
	EXPECT_FALSE(h.hda_irq());
	h.hda_write(HdaHost::INTCTL, HdaHost::INTCTL_GIE, 4);
	EXPECT_TRUE(h.hda_irq());
	h.hda_write(HdaHost::SD0 + HdaHost::SD_STS, HdaHost::STS_BCIS, 1);
	EXPECT_FALSE(h.hda_irq());
	s = 9;                          /* round again, from entry 0 */
	h.hda_dma(HdaHost::IN, 1, &s);
	EXPECT_EQ(buf[0], 9);
}

/* an output stream reads its buffer; stopped, nothing */
TEST_F(Hda_, OutputStream)
{
	for (int i = 0; i < 8; i++)
		buf[i] = (short)(100 + i);
	run(HdaHost::OUT, 3);
	short s = 0;
	EXPECT_TRUE(h.hda_dma(HdaHost::OUT, 3, &s));
	EXPECT_EQ(s, 100);
	EXPECT_TRUE(h.hda_dma(HdaHost::OUT, 3, &s));
	EXPECT_EQ(s, 101);
	h.hda_write(HdaHost::SD0 + HdaHost::SD_SIZE + HdaHost::SD_CTL, 0, 1);
	s = 0;
	EXPECT_FALSE(h.hda_dma(HdaHost::OUT, 3, &s));
	EXPECT_EQ(s, 0);
}

/* the codec's line: off hook both ways; on hook the ADC hears the line
   only with the monitor on, and the DAC is not on the line */
TEST_F(Hda_, HookAndMonitor)
{
	short adc;
	EXPECT_EQ(h.si3054_sample(500, &adc, 300), 0);
	EXPECT_EQ(adc, 0);
	h.set(HdaHost::GPIO_CONTROL, HdaHost::GPIO_CID);
	EXPECT_EQ(h.si3054_sample(500, &adc, 300), 0);
	EXPECT_EQ(adc, 500);
	h.set(HdaHost::GPIO_CONTROL, HdaHost::GPIO_OH);
	EXPECT_EQ(h.si3054_sample(500, &adc, 300), 300);
	EXPECT_EQ(adc, 500);
	/* the stream numbers of LINE_LEVEL */
	h.set(HdaHost::LINE_LEVEL, 0x2010);
	EXPECT_EQ(h.si3054_in_tag(), 1);
	EXPECT_EQ(h.si3054_out_tag(), 2);
}

namespace {

/* a harness for the Si3034 mixin: no log */
struct SiHost : Si3034<SiHost> {
	int dbg = 0;
	/* (the mixin's log: nothing) */
	void log(const char *, ...) const {}
};

}

/*
 *    the TMS320C5x core: block repeats that end with a call
 */

namespace {

/* a C5x that runs the words of code from program 0x8000 */
void c5x_load(C5x &d, std::initializer_list<C5x::w16> code)
{
	unsigned a = 0x8000;
	for (C5x::w16 w : code)
		d.pw(a++, w);
	d.pc = 0x8000;
	d.dp = 0;
}

/* steps until pc is at, at most n of them */
void c5x_run_to(C5x &d, C5x::w16 at, int n)
{
	for (int i = 0; i < n && d.pc != at; i++)
		d.step();
}

}

/* a CALL as a block's last instruction returns to the block's start
   while BRCR counts */
TEST(C5x, RptbCallLast)
{
	C5x d;
	c5x_load(d, { 0xb902,         /* LACL #2 */
		      0x8809,         /* SAMM BRCR */
		      0xbec6, 0x8005, /* RPTB 8005h */
		      0x7a80, 0x9000, /* CALL 9000h: the block */
		      0x8b00 });      /* NOP */
	d.pw(0x9000, 0xb801);         /* ADD #1 */
	d.pw(0x9001, 0xef00);         /* RET */
	c5x_run_to(d, 0x8006, 40);
	EXPECT_EQ(d.pc, 0x8006);
	EXPECT_EQ(d.acc, 5u);
}

/* a block whose last word is a CALLD's delay slot: the call returns to
   the block's start while BRCR counts */
TEST(C5x, RptbCalldSlotLast)
{
	C5x d;
	c5x_load(d, { 0xb902,         /* LACL #2 */
		      0x8809,         /* SAMM BRCR */
		      0xbec6, 0x8008, /* RPTB 8008h */
		      0x8b00,         /* NOP: the block's start */
		      0x7e80, 0x9000, /* CALLD 9000h */
		      0x8b00,         /* NOP: a delay slot */
		      0x8b00,         /* NOP: a delay slot, the block's end */
		      0x8b00 });      /* NOP */
	d.pw(0x9000, 0xb801);         /* ADD #1 */
	d.pw(0x9001, 0xef00);         /* RET */
	c5x_run_to(d, 0x8009, 60);
	EXPECT_EQ(d.pc, 0x8009);
	EXPECT_EQ(d.acc, 5u);
}

/* a block whose last word is the delay slot of a CCD not taken repeats */
TEST(C5x, RptbCcdNotTakenSlotLast)
{
	C5x d;
	c5x_load(d, { 0xb902,         /* LACL #2 */
		      0x8809,         /* SAMM BRCR */
		      0xbec6, 0x8008, /* RPTB 8008h */
		      0xb801,         /* ADD #1: the block's start */
		      0xfb88, 0x9000, /* CCD 9000h, EQ: not taken */
		      0x8b00,         /* NOP: a delay slot */
		      0x8b00,         /* NOP: a delay slot, the block's end */
		      0x8b00 });      /* NOP */
	c5x_run_to(d, 0x8009, 60);
	EXPECT_EQ(d.pc, 0x8009);
	EXPECT_EQ(d.acc, 5u);
}

/* the mask ROM is 0x800 words unless rom_words says 0x2000 (the 3453B) */
TEST(C5x, RomWords)
{
	C5x d;
	d.P[0x1000] = 0xabcd;
	d.D[0x1000] = 0x1111;
	EXPECT_EQ(d.pr(0x1000), 0x1111);
	d.rom_words = 0x2000;
	EXPECT_EQ(d.pr(0x1000), 0xabcd);
	d.pw(0x1000, 5);
	EXPECT_EQ(d.pr(0x1000), 0xabcd);
	EXPECT_EQ(d.D[0x1000], 0x1111);
}

/* program 0x2400 to 0x7fff: the Courier's alias to data, or PX */
TEST(C5x, ProgramRamOfItsOwn)
{
	C5x d;
	d.pw(0x3000, 7);
	EXPECT_EQ(d.D[0xb000], 7);
	d.PX.assign(0x8000, 0);
	d.pw(0x3000, 9);
	d.pw(0x2400, 3);
	EXPECT_EQ(d.pr(0x3000), 9);
	EXPECT_EQ(d.pr(0x2400), 3);
	EXPECT_EQ(d.D[0xb000], 7);
	EXPECT_EQ(d.D[0x2400], 0);
	/* the single-access RAM and the shared RAM as before */
	d.pw(0x2000, 4);
	EXPECT_EQ(d.D[0x800], 4);
	d.pw(0x8100, 6);
	EXPECT_EQ(d.D[0x8100], 6);
}

/* data 0xff50 to 0xff6f: the host interface's ports (io_high, the 20
   MHz Courier's), or RAM (the 3453B's) */
TEST(C5x, HighPortWindow)
{
	C5x d;
	unsigned writes = 0;
	d.io_wr = [&](unsigned, C5x::w16) { writes++; };
	d.io_rd = [](unsigned) { return (C5x::w16)0x1234; };
	d.wr(0xff61, 7);
	EXPECT_EQ(writes, 1u);
	EXPECT_EQ(d.rdm(0xff61), 0x1234);
	d.io_high = false;
	d.wr(0xff61, 7);
	EXPECT_EQ(writes, 1u);
	EXPECT_EQ(d.rdm(0xff61), 7);
	d.wr(0x57, 1);                  /* the low window stays */
	EXPECT_EQ(writes, 2u);
}

/* SETC and CLRC XF, LST #1 and SST #1 see XF; a RETE does not restore it */
TEST(C5x, Xf)
{
	C5x d;
	std::vector<int> seen;
	d.on_xf = [&](C5x &, int v) { seen.push_back(v); };
	d.D[0x60] = 0;
	c5x_load(d, { 0xbe4c,        /* CLRC XF */
		  0x8f61,        /* SST #1, 61h */
		  0xbe4d,        /* SETC XF */
		  0x0f60,        /* LST #1, 60h: XF 0 */
		  0xbe4d });     /* SETC XF */
	for (int i = 0; i < 5; i++)
		d.step();
	EXPECT_EQ(seen, (std::vector<int>{ 0, 1, 0, 1 }));
	EXPECT_EQ(d.D[0x61] & 0x10, 0);
	EXPECT_EQ(d.xf, 1);

	/* an interrupt routine clears it: it stays clear after RETE */
	d.pw(0x9000, 0xbe4c);   /* CLRC XF */
	d.pw(0x9001, 0xbe3a);   /* RETE */
	d.pc = 0x8005;
	d.intr(0x9000, d.pc);
	d.step();
	d.step();
	EXPECT_EQ(d.pc, 0x8005);
	EXPECT_EQ(d.xf, 0);
}

/* BCND on BIO: taken only while the harness says the pin is low */
TEST(C5x, Bio)
{
	C5x d;
	c5x_load(d, { 0xe000, 0x9000 });   /* BCND 9000h, BIO */
	d.step();
	EXPECT_EQ(d.pc, 0x8002);
	bool low = true;
	d.bio_low = [&] { return low; };
	d.pc = 0x8000;
	d.step();
	EXPECT_EQ(d.pc, 0x9000);
	low = false;
	d.pc = 0x8000;
	d.step();
	EXPECT_EQ(d.pc, 0x8002);
}

/* a step reports an RPT's executions */
TEST(C5x, Reps)
{
	C5x d;
	c5x_load(d, { 0xbb04,         /* RPT #4 */
		  0x8b00 });      /* NOP */
	d.step();
	EXPECT_EQ(d.reps, 1u);
	d.step();
	EXPECT_EQ(d.reps, 5u);
}

/* the timer: TINT each (TDDR + 1) (PRD + 1) cycles; TRB loads it */
TEST(C5xPeriph, Timer)
{
	C5x d;
	C5xPeriph per(d);
	d.wr(0x25, 4);          /* PRD */
	d.wr(0x26, 0x21);       /* TRB, TDDR 1 */
	EXPECT_EQ(d.D[0x24], 4);
	EXPECT_EQ(d.D[0x26] & 0x20, 0);
	per.cycles(9);
	EXPECT_EQ(d.D[6] & 8, 0);
	per.cycles(1);
	EXPECT_EQ(d.D[6] & 8, 8);
	per.cycles(10);
	EXPECT_EQ(per.tints, 2u);
	d.wr(0x26, 0x10);       /* TSS: stopped */
	per.cycles(100);
	EXPECT_EQ(per.tints, 2u);
}

/* a frame: DXR out and XINT at the sync, DRR and RINT rx_delay later;
   the interrupts taken lowest first, at vectors 0Ah and 0Ch */
TEST(C5xPeriph, SerialFrame)
{
	C5x d;
	C5xPeriph per(d);
	d.wr(0x22, C5xPeriph::SPC_XRST | C5xPeriph::SPC_RRST);
	d.wr(0x21, 0x1234);
	EXPECT_EQ(d.D[0x22] & C5xPeriph::SPC_XRDY, 0);
	EXPECT_EQ(per.fsync(0x5678), 0x1234);
	EXPECT_EQ(d.D[6], 0x20);
	EXPECT_NE(d.D[0x22] & C5xPeriph::SPC_XRDY, 0);
	per.cycles(per.rx_delay - 1);
	EXPECT_NE(d.D[0x20], 0x5678);
	per.cycles(1);
	EXPECT_EQ(d.D[0x20], 0x5678);
	EXPECT_EQ(d.D[6], 0x30);

	d.D[4] = 0x30;          /* IMR: RINT, XINT */
	d.pc = 0x8000;
	EXPECT_FALSE(per.interrupt());  /* INTM */
	d.intm = 0;
	EXPECT_TRUE(per.interrupt());
	EXPECT_EQ(d.pc, 0x0a);
	EXPECT_FALSE(per.interrupt());  /* INTM again */
	d.intm = 0;
	EXPECT_TRUE(per.interrupt());
	EXPECT_EQ(d.pc, 0x0c);
	EXPECT_EQ(d.D[6], 0);
}

/* the Si3034's rate from its PLL on its master clock: the Courier
   3453B's call progress (registers 7 to 9 = 04 3f 11) at 2.88 MHz is
   7200 Hz, on the 4 MHz default 10000 Hz */
TEST(Si3034, MasterClock)
{
	SiHost h;
	h.si3034_cmd(0x0704);
	h.si3034_cmd(0x083f);
	h.si3034_cmd(0x0911);
	EXPECT_EQ(h.si3034_rate, 10000u);
	SiHost k;
	k.si3034_mclk = 2880000;
	k.si3034_cmd(0x0704);
	k.si3034_cmd(0x083f);
	k.si3034_cmd(0x0911);
	EXPECT_EQ(k.si3034_rate, 7200u);
}

namespace {

/* an 80C186EB's peripherals on a CPU of their own; serial channel 0's
   receiver on (mode 1, REN) at 2 (cmp + 1) counts a bit */
struct Eb {
	I80186 cpu;
	I80186EB eb{ cpu, 25.8048e6 };
	/* the receiver set to cmp */
	explicit Eb(unsigned cmp)
	{
		eb.pcb_wr16(0xff60, (u16)(0x8000 | cmp));       /* B0CMP */
		eb.pcb_wr16(0xff64, 0x21);                      /* S0CON */
	}
	/* an octet on RXD at bit counts a bit (start, 8 bits, stop), the
	   receiver sampling between the edges; then two bits idle */
	void send(u8 b, f64 bit)
	{
		auto run = [&](f64 n) {
			while (n > 0) {
				f64 s = eb.rx_due() < n ? eb.rx_due() : n;
				eb.rx_clocks(s);
				n -= s;
			}
		};
		eb.rxd0(false);
		run(bit);
		for (int i = 0; i < 8; i++) {
			eb.rxd0((b >> i) & 1);
			run(bit);
		}
		eb.rxd0(true);
		run(3 * bit);
	}
};

}

/* serial channel 0's receiver at the DTE's rate: the octet, RI, no
   framing error */
TEST(I80186EB, ReceiverAtItsRate)
{
	Eb e(0x14f);                    /* 672 counts: 9600 bit/s */
	e.send(0x41, 672);
	EXPECT_EQ(e.eb.reg(0x68), 0x41);
	EXPECT_EQ(e.eb.reg(0x66) & (I80186EB::S_RI | I80186EB::S_FE),
		  I80186EB::S_RI);
}

/* the receiver at 115200 bit/s, an "A" at 9600: the start bit alone
   fills its character, a 0 with a framing error (what the supervisor's
   autobaud reads) */
TEST(I80186EB, ReceiverAtAnotherRate)
{
	Eb e(0x1b);                     /* 56 counts: 115200 bit/s */
	e.send(0x41, 672);
	EXPECT_EQ(e.eb.reg(0x68), 0x00);
	EXPECT_NE(e.eb.reg(0x66) & I80186EB::S_FE, 0);
}

/* timer 1 counts only while its input pin is high (EXT and RTG clear) */
TEST(I80186EB, TimerGate)
{
	I80186 cpu;
	I80186EB eb(cpu, 25.8048e6);
	bool high = false;
	eb.t_in = [&](int t) { return t != 1 || high; };
	eb.pcb_wr16(0xff3a, 0xffff);    /* T1CMPA */
	eb.pcb_wr16(0xff3e, 0xc001);    /* T1CON: EN (INH), CONT */
	eb.clocks(100);
	EXPECT_EQ(eb.reg(0x38), 0);
	high = true;
	eb.clocks(100);
	EXPECT_EQ(eb.reg(0x38), 100);
}

/* an edge-triggered pin (INT1) requests on its rising edge, and the
   request stays after the pin falls */
TEST(I80186EB, PinRisingEdge)
{
	I80186 cpu;
	I80186EB eb(cpu, 25.8048e6);
	eb.pin(I80186EB::INT1, false);
	EXPECT_EQ(eb.pcb_rd(0xff0e) & 0x20, 0);         /* REQST */
	eb.pin(I80186EB::INT1, true);
	EXPECT_EQ(eb.pcb_rd(0xff0e) & 0x20, 0x20);
	eb.pin(I80186EB::INT1, false);
	EXPECT_EQ(eb.pcb_rd(0xff0e) & 0x20, 0x20);
}

namespace {

/* a harness of CodecLine: its settings from a list, no noise */
struct LineHost : CodecLine<LineHost> {
	const char *ppm = nullptr, *phase = nullptr;
	/* <PREFIX>_<what>: the test's values */
	const char *env(const char *what) const
	{
		if (!strcmp(what, "NOISE"))
			return "0";
		if (!strcmp(what, "CODEC_PPM"))
			return ppm;
		if (!strcmp(what, "CODEC_PHASE"))
			return phase;
		return nullptr;
	}
};

}

/* CODEC_PPM: a codec that much fast takes that many more samples than
   the line gives; CODEC_PHASE: its samples between the line's */
TEST(CodecLine, ClockOffsetAndPhase)
{
	LineHost a, b;
	b.ppm = "1000";
	long na = 0, nb = 0;
	for (int i = 0; i < 100000; i++) {
		a.codec_line_sample(0, 1.0, [&](short) { na++; return (short)0; });
		b.codec_line_sample(0, 1.0, [&](short) { nb++; return (short)0; });
	}
	EXPECT_NEAR(na, 100000, 1);
	EXPECT_NEAR(nb, 100100, 1);

	/* a ramp of 100 a line sample: at phase 0 the codec's samples are
	   multiples of 100, at phase 0.5 (half a line sample later) 50
	   higher */
	LineHost c, d;
	d.phase = "0.5";
	short lc = 0, ld = 0;
	for (int i = 0; i < 200; i++) {
		c.codec_line_sample((short)(i * 100), 1.0, [&](short v) { lc = v; return (short)0; });
		d.codec_line_sample((short)(i * 100), 1.0, [&](short v) { ld = v; return (short)0; });
	}
	EXPECT_NEAR(lc % 100, 0, 2);
	EXPECT_NEAR(ld - lc, 50, 3);
}
