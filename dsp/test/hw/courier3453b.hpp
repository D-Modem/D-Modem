/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    hw/courier3453b.hpp - a USRobotics Courier V.Everything on the 3453B
 *                          board (supervisor and DSP 2.1.1): its
 *                          80C186EB, the ASIC, the TMS320C51 with its own
 *                          8K mask ROM, the Si3034 DAA, the parameter
 *                          flash; for half_courier3453b
 *
 *    The board as the firmware uses it (mostly from the courier-emu
 *    project's notes, checked against the code where noted):
 *
 *    - 80C186EB, CLKOUT 25.8048 MHz (the 5 ms tick, timer 0's T0CMPA
 *      7e00, is 32256 counts of CLKOUT / 4).  RAM at 0 (256 KiB), the
 *      XMF image (the 2.1.1 update file, 0xb8000 bytes) at 0x40000, the
 *      parameter flash (four 4 KiB sectors) at 0xf8000.  The boot block
 *      (0xfc000 up) is not in an XMF: the supervisor is entered at
 *      5b5e:0410, and the boot block's flash services (int 0Ah, BL 'E'
 *      erase the sector at ES, 'W' program AX at ES:DI, then DI + 2;
 *      carry clear) are the board's here.
 *    - The 5 ms tick is INT3, from timer 0's output.  INT0 is the DSP's
 *      XF (its rising edge): the mailbox's interrupt.
 *    - The DTE is the 80C186EB's serial channel 0, both ways (S0TBUF at
 *      0x5ce6b; S0CON 0021, B0CMP 814f: 9600 bit/s).  The supervisor
 *      finds the DTE's rate itself: INT1 is RXD (its rising edge, the
 *      end of the start bit of an "A": the routine at 0x7d490 reads
 *      timer 1 for the bit's length), timer 1 counts while RXD is low
 *      (T1IN is RXD inverted), P2.5 is RXD.
 *      The DTE sends at dte_baud.  The ASIC's
 *      receiver (port 0x00 bit 3, port 0x0a, INT2: the routine at
 *      0x5d5b0) serves only the settings [0x941] 6 and 7 (0x5f3e0
 *      masks INT2 otherwise); it is not modelled and holds no byte.
 *    - The ASIC's ports (the CPU's I/O 0x00-0x7f, bytes): 0x10 bit 0 the
 *      hook relay; 0x12 and 0x14 the DIP switches (closed: low), DTR
 *      (0x12 bit 6 and P2.6, low: on; 0x14 bit 0, high: on), ring (0x14
 *      bit 1, high: the answer machine at 0x70fb4), the board's ID
 *      straps (the scan at 0x5bfc6 drives 0x14 bit 6, 0x12 bit 1, 0x14
 *      bits 4 and 5 low one at a time and reads the common line at 0x14
 *      bit 3: the ID's bits 3 to 0; this board is 7).
 *    - The DSP's host interface is the one hw/courier.hpp models: the
 *      mailbox (tag 0x58/0x5a, word 0x5c/0x5e; the DSP's 0x5e, 0x5f),
 *      the lanes (0x40 + 4 i; the DSP's 0x58 + i), the lanes' flags
 *      (0x18, 0x1a; the DSP's 0x56), the handshake flags (0x1c, 0x1e; the
 *      DSP's 0x57).  The DSP reaches it at data 0x50-0x5f only: its data
 *      0xff50-0xff6f is RAM (the resident's interrupt routine at 0x8251
 *      saves AR1 at 0xff61).  A flag the CPU raises (0x1c bit 0, 0x1e's bits) is
 *      set by its write, read by the DSP in 0x57 (0x1e's bit k in bit
 *      8 + k) and cleared by the DSP's write of that bit; the CPU reads
 *      it inverted (1: taken).  A flag the DSP raises (0x1c bits 1 to 7)
 *      is the other way round.  So the DSP's FFFF to 0x57 (the ROM's
 *      loader at 0e1b) makes 0x1c and 0x1e read FF, which the
 *      supervisor waits for at 0x69c6d, and the loader's 0100 and 0200
 *      (a group taken, the image done) and the resident's 0300 are its
 *      answers to 0x1e bits 0 and 1 (0x69d43, 0x69dab).
 *    - The DSP's reset is port 1 bit 1 (low: held).  Out of reset its
 *      ROM (at 0dd5) takes the host loader (0e1a) only if BIO is low at
 *      0de5 and high again at 0e18: the board pulses BIO at reset (its
 *      source is not known; BIO_LOW cycles here).  The loader takes the
 *      image's destination from 0x58 (the lane the supervisor set first)
 *      and its groups from 0x58-0x5b.
 *    - The codec, an Si3034 on the DSP's serial port (hw/si3034.hpp), at
 *      MCLK 2.88 MHz: 2.1.1's call progress (registers 7-9 = 04 3f 11)
 *      gives 7200 Hz.  A DXR word with bit 0 set asks for a secondary
 *      frame half a sample later, whose DXR word is a register's command
 *      and whose DRR word a read's result.  Its line side is the
 *      international one, revision C (register 13 reads 4c: ATI7's DAA
 *      revision 0013).  2.1.1 sets its register 5 to 02: the hook is
 *      the relay (port 0x10 bit 0), so its line side is off hook (and
 *      reads a loop current) while the relay is.
 *
 *    - The DSP's clock loops (the resident's 0x8251 and 0x8228, chosen by
 *      tags 4d to 4f).  The timer's routine (TINT) reads port 0x51 and
 *      scales it by [0xfff5] (0x1f35 / 256) to the phase that the
 *      receiver's timing recovery writes to [0xfff4], and so picks PRD:
 *      the timer keeps a phase in the codec's frame.  Port 0x51 is
 *      taken to be the DSP's cycles from the last frame sync to the
 *      timer's last expiry (2100 a frame at 9600 Hz: 0x1f35 / 256
 *      makes that 65536).  This is inferred from the code, not
 *      measured.  The INT2 routine (port 0x52, data 0xffff), a loop on
 *      the codec's clock, is not modelled: no INT2.
 *
 *    Time: the codec's frames drive it.  Each frame the CPU runs its
 *    share of CPU_IPS, the timers their share of CLKOUT / 4, the DSP its
 *    share of dsp_ips cycles (hw/c5x_periph.hpp's timer, serial port and
 *    interrupts with it).
 *
 *    Not modelled: the chip selects (the map is fixed), the NVRAM (board
 *    7 has none), the ASIC's receiver, the speaker, the lamps but CS and
 *    CD.
 *
 */

#ifndef HW_COURIER3453B_HPP
#define HW_COURIER3453B_HPP

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "dm_types.h"
#include "c5x_periph.hpp"
#include "i80186.hpp"
#include "i80186eb.hpp"
#include "si3034.hpp"
#include "tms320c5x.hpp"

namespace half {

class Courier3453B : public Si3034<Courier3453B> {
public:
	typedef uint8_t u8;
	typedef uint16_t u16;
	typedef uint32_t u32;

	static constexpr f64 CLKOUT = 25.8048e6;
	/* the CPU's instructions a second: 5.93 clocks each (courier-emu's
	   measure) */
	static constexpr f64 CPU_IPS = CLKOUT / 5.93;
	/* the cycles BIO is low after the DSP's reset */
	static constexpr unsigned BIO_LOW = 64;
	/* the supervisor's entry: 5b5e:0410 */
	static constexpr u16 ENTRY_CS = 0x5b5e, ENTRY_IP = 0x0410;

	I80186 cpu;
	I80186EB eb{ cpu, CLKOUT };
	C5x dsp;
	C5xPeriph per{ dsp };

	/* what to log: 1 the DSP's resets and loads, 2 the DTE's octets, 4
	   the CPU's interrupts, 8 the mailbox's messages, 16 the DSP's
	   ports, 32 the ASIC's ports, 64 the flash services */
	int dbg = 0;
	/* a line to the log (none: stderr) */
	std::function<void(const char *)> on_log;
	/* to the DTE, an octet at a time */
	std::function<void(u8)> to_dte;
	/* the hook relay changed (true: off hook) */
	std::function<void(bool)> on_hook;

	bool dtr = true;                /* the DTE's DTR */
	bool ring = false;              /* ringing on the line */
	bool off_hook = false;
	unsigned board_id = 7;          /* the ID straps */
	/* the DIP switches closed, by their port and bit: (port << 8) |
	   bit; by default result codes (0x14 bit 5) */
	std::vector<unsigned> dips_closed = { 0x1420 };
	f64 dsp_ips = 20.16e6;          /* the DSP's cycles a second */
	f64 dte_baud = 9600;            /* the DTE's rate */

	/* the board unpowered: its CPU's and DSP's hooks */
	Courier3453B()
	{
		si3034_mclk = 2880000;
		si3034_rate = 7200;
		si3034_intl = true;
		si3034_regs[13] = 0x0c;         /* revision C */
	}

	/* the XMF image, the DSP's ROM (8K words) and the parameter flash
	   (one 4 KiB sector or the whole 16 KiB; none: erased) read, the
	   modem powered on; false and err if a file is missing or the wrong
	   size */
	bool load(const char *xmf, const char *rom, const char *params,
		  std::string &err)
	{
		if (!slurp(xmf, xmf_) || xmf_.size() != 0xb8000) {
			err = std::string(xmf) + ": not a 3453 XMF image";
			return false;
		}
		std::vector<u8> r;
		if (!slurp(rom, r) || r.size() != 0x4000) {
			err = std::string(rom) + ": not the 3453B DSP's 8K word ROM";
			return false;
		}
		for (unsigned i = 0; i < 0x2000; i++)
			dsp.P[i] = (u16)(r[2 * i] | r[2 * i + 1] << 8);
		dsp.rom_words = 0x2000;
		dsp.PX.assign(0x8000, 0);
		dsp.io_high = false;
		flash_.assign(0x4000, 0xff);
		if (params) {
			std::vector<u8> p;
			if (!slurp(params, p) || (p.size() != 0x1000 && p.size() != 0x4000)) {
				err = std::string(params) + ": not a parameter sector";
				return false;
			}
			memcpy(flash_.data(), p.data(), p.size());
		}
		top_.assign(0x4000, 0xff);
		ram_.assign(0x40000, 0);
		cpu.map(0, ram_.data(), 0x40000, false);
		cpu.map(0x40000, xmf_.data(), 0xb8000, true);
		cpu.map(0xf8000, flash_.data(), 0x4000, true);
		cpu.map(0xfc000, top_.data(), 0x4000, true);
		/* the PCB's page is the bus's when it is mapped there */
		cpu.unmap(0x0f000, 0x1000);
		cpu.mem_rd = [this](u32 a) { return mem_rd(a); };
		cpu.mem_wr = [this](u32 a, u8 v) { mem_wr(a, v); };
		cpu.io_rd = [this](u16 p, bool w) { return io_rd(p, w); };
		cpu.io_wr = [this](u16 p, u16 v, bool w) { io_wr(p, v, w); };
		cpu.on_int = [this](I80186 &c, u8 t) { return flash_service(c, t); };
		eb.on_tout = [this](int t) {
			if (t == 0)
				eb.pulse(I80186EB::INT3);
		};
		eb.tx0 = [this](u8 b) {
			if (dbg & 2)
				msg("to dte %02x", b);
			if (to_dte)
				to_dte(b);
		};
		eb.on_port = [this](int n, u8 l) { port_changed(n, l); };
		eb.t_in = [this](int t) { return t != 1 || !rxd_; };
		eb.p_ext[2] = 0x60;             /* P2.5 RXD, P2.6 DTR */
		eb.p_in = [this](int n) {
			u8 v = 0xff;
			if (n == 2 && !rxd_)
				v &= (u8)~0x20;         /* P2.5: RXD */
			if (n == 2 && dtr)
				v &= (u8)~0x40;         /* P2.6: DTR, low */
			return v;
		};
		eb.log = [this](const char *s) { msg("%s", s); };
		dsp.io_rd = [this](unsigned k) { return dsp_rd(k); };
		dsp.io_wr = [this](unsigned k, u16 v) { dsp_wr(k, v); };
		dsp.bio_low = [this] { return dsp_cycles_ < BIO_LOW; };
		dsp.on_xf = [this](C5x &, int v) { eb.pin(I80186EB::INT0, v); };
		per.on_tout = [this](unsigned long long c) {
			to_dsp_[0x01] = (u16)(c - per.last_fsync);
		};
		reset();
		return true;
	}

	/* the power-on state: the CPU at the supervisor's entry, the PCB,
	   the ASIC, the DSP held in reset */
	void reset()
	{
		cpu.reset();
		cpu.sr[I80186::CS] = ENTRY_CS;
		cpu.ip = ENTRY_IP;
		cpu.r[I80186::SP] = 0xfffe;
		eb.reset();
		eb.dbg = dbg & 4 ? 1 : 0;
		memset(asic_, 0xff, sizeof(asic_));
		memset(to_dsp_, 0, sizeof(to_dsp_));
		memset(from_dsp_, 0, sizeof(from_dsp_));
		hs_cpu_ = hs_dsp_ = 0;
		lane_in_ = lane_out_ = 0;
		dsp_run_ = false;
		rxq_.clear();
		rx_bit_ = -1;
		rx_gap_ = 0;
		rxd_ = true;
	}

	/* the DTE's octet to the modem */
	void from_dte(u8 b) { rxq_.push_back(b); }
	/* the DTE's octets not yet taken */
	size_t dte_queued() const { return rxq_.size(); }
	/* the modem's CTS (the CS lamp, 0x14 bit 1, low: on) */
	bool cts() const { return !(asic_[0x14] & 0x02); }
	/* its DCD (the CD lamp, 0x14 bit 0, low: on) */
	bool dcd() const { return !(asic_[0x14] & 0x01); }
	/* the codec's rate now, Hz */
	f64 rate() const { return si3034_rate; }

	/* one codec frame each way: the CPU, the timers and the DSP run to
	   it; the DAC's sample back */
	short sample(short adc)
	{
		f64 per_s = 1.0 / rate();
		cpu_due_ += CPU_IPS * per_s;
		tim_due_ += CLKOUT / 4 * per_s;
		const int SL = 64;
		for (int s = 0; s < SL; s++) {
			f64 c = cpu_due_ / (SL - s), t = tim_due_ / (SL - s);
			eb.run((long)c);
			cpu_due_ -= (long)c;
			dte_rx((long)t);
			tim_due_ -= (long)t;
		}
		short dac = 0;
		if (dsp_run_)
			dac = dsp_frame(adc, per_s);
		samples++;
		return dac;
	}

	/* the parameter flash (four 4 KiB sectors), as the run left it */
	const std::vector<u8> &params() const { return flash_; }

	/* the Si3034 mixin's log: a printf-style line */
	void log(const char *fmt, ...) const __attribute__((format(printf, 2, 3)))
	{
		char b[512];
		va_list ap;
		va_start(ap, fmt);
		vsnprintf(b, sizeof(b), fmt, ap);
		va_end(ap);
		size_t n = strlen(b);
		if (n && b[n - 1] == '\n')
			b[n - 1] = 0;
		emit(b);
	}
	/* a printf-style line to the log */
	void msg(const char *fmt, ...) const __attribute__((format(printf, 2, 3)))
	{
		char b[512];
		va_list ap;
		va_start(ap, fmt);
		vsnprintf(b, sizeof(b), fmt, ap);
		va_end(ap);
		emit(b);
	}

	unsigned long long samples = 0; /* the codec's frames */
	unsigned long groups = 0;       /* the ROM loader's groups taken */

private:
	std::vector<u8> xmf_, flash_, top_, ram_;
	f64 cpu_due_ = 0, tim_due_ = 0, dsp_due_ = 0;
	u8 asic_[0x80];
	/* the host interface: latches each way, by the DSP's key */
	u16 to_dsp_[0x30], from_dsp_[0x30];
	/* the handshake flags: bit k the CPU's port 0x1c bit k (k < 8) or
	   0x1e bit k - 8; hs_cpu_ those the CPU raises (set: waiting for
	   the DSP), hs_dsp_ those the DSP raises */
	u16 hs_cpu_ = 0, hs_dsp_ = 0;
	/* 0x1c's bits the DSP raises: 1 (a message for the CPU) to 7 */
	static constexpr u16 DSP_FLAGS = 0x00fe;
	u8 lane_in_ = 0, lane_out_ = 0;
	bool dsp_run_ = false;
	unsigned long long dsp_cycles_ = 0;     /* since its reset */
	std::deque<u8> rxq_;
	/* the DTE's octet on RXD, start bit first */
	int rx_bit_ = -1;               /* -1 idle; 0 start, 1-8 data, 9 stop */
	f64 rx_t_ = 0;                  /* counts into the bit */
	u8 rx_byte_ = 0;
	bool rxd_ = true;
	f64 rx_gap_ = 0;                /* counts of idle line after it */
	f64 tclk_ = 0;                  /* timer counts not yet given */

	/* a line to the log or stderr */
	void emit(const char *s) const
	{
		if (on_log)
			on_log(s);
		else
			fprintf(stderr, "courier3453b: %s\n", s);
	}

	/* ---- the CPU's memory ---- */
	/* a byte no page maps: the PCB if it is there, else open bus */
	u8 mem_rd(u32 a)
	{
		if (eb.at(a, true))
			return eb.pcb_rd(a);
		if (a >= 0xf000 && a < 0x10000)
			return ram_[a];
		return 0xff;
	}
	/* a byte written that no page maps: the PCB if it is there */
	void mem_wr(u32 a, u8 v)
	{
		if (eb.at(a, true)) {
			eb.pcb_wr(a, v);
			return;
		}
		if (a >= 0xf000 && a < 0x10000)
			ram_[a] = v;
	}

	/* the boot block's flash services (int 0Ah): 'E' a sector erased,
	   'W' a word programmed (a program clears bits only) */
	bool flash_service(I80186 &c, u8 t)
	{
		if (t != 0x0a)
			return false;
		u8 svc = (u8)c.r[I80186::BX];
		u32 base = ((u32)c.sr[I80186::ES] << 4) & 0xfffff;
		if (base < 0xf8000 || base >= 0xfc000 || (svc != 'E' && svc != 'W')) {
			msg("int 0Ah %c (bx %04x es %04x): not a service of the board's",
			    svc, c.r[I80186::BX], c.sr[I80186::ES]);
			return false;
		}
		u32 o = base - 0xf8000;
		if (svc == 'E') {
			o &= ~0xfffu;
			memset(&flash_[o], 0xff, 0x1000);
			if (dbg & 64)
				msg("flash: sector %u erased", o >> 12);
		} else {
			u32 at = o + c.r[I80186::DI];
			if (at + 1 < flash_.size()) {
				flash_[at] &= (u8)c.r[I80186::AX];
				flash_[at + 1] &= (u8)(c.r[I80186::AX] >> 8);
			}
			c.r[I80186::DI] = (u16)(c.r[I80186::DI] + 2);
		}
		c.flags &= (u16)~I80186::CF;
		return true;
	}

	/* ---- the ports: 1 the DSP's reset ---- */
	bool p1_run_ = false;
	/* a port's latch written: port 1 bit 1 releases the DSP */
	void port_changed(int n, u8 l)
	{
		if (n != 1)
			return;
		bool run = l & 2;
		if (run == p1_run_)
			return;
		p1_run_ = run;
		if (run)
			dsp_reset();
		else
			dsp_run_ = false;
		if (dbg & 1)
			msg("dsp %s", run ? "out of reset" : "held in reset");
	}

	/* ---- the ASIC: the CPU's side ---- */
	/* the DSP's key for a lane's or the mailbox's port (0x40-0x5e) */
	static int lane_key(unsigned p) { return (int)((0xff58 + ((p - 0x40) >> 2)) & 0x2f); }

	/* an I/O read, a byte or a word */
	u16 io_rd(u16 port, bool word)
	{
		if (word)
			return (u16)(io_rd8(port) | io_rd8((u16)(port + 1)) << 8);
		return io_rd8(port);
	}
	/* an I/O write, a byte or a word (a word to the PCB whole) */
	void io_wr(u16 port, u16 v, bool word)
	{
		if (word && eb.at(port, false) && !(port & 1)) {
			eb.pcb_wr16(port, v);
			return;
		}
		io_wr8(port, (u8)v);
		if (word)
			io_wr8((u16)(port + 1), (u8)(v >> 8));
	}
	/* an I/O byte read, logged if asked */
	u8 io_rd8(u16 p)
	{
		if (eb.at(p, false))
			return eb.pcb_rd(p);
		u8 v = asic_rd(p);
		if ((dbg & 32) && p < 0x80 && p != 0x00 && p != 0x1c && p != 0x1e)
			msg("in %02x = %02x at %04x:%04x", p, v, cpu.sr[1], cpu.ip);
		return v;
	}
	/* a strap's sense: the ID's bit of the first line driven low (none:
	   high) */
	bool strap_sense() const
	{
		static const u8 line[4][3] = { { 0x14, 0x40, 3 }, { 0x12, 0x02, 2 },
			{ 0x14, 0x10, 1 }, { 0x14, 0x20, 0 } };
		for (auto &l : line)
			if (!(asic_[l[0]] & l[1]))
				return (board_id >> l[2]) & 1;
		return true;
	}
	/* the DIP switches closed on port p: their bits (read low) */
	u8 dips_on(unsigned p) const
	{
		u8 m = 0;
		for (unsigned d : dips_closed)
			if ((d >> 8) == p)
				m |= (u8)d;
		return m;
	}
	/* an ASIC port read */
	u8 asic_rd(u16 p)
	{
		if (p >= 0x80)
			return 0xff;
		switch (p) {
		case 0x00:              /* the ASIC's receiver: empty */
			return (u8)(asic_[0] & ~0x08);
		case 0x10:
			return (u8)(0xff & ~dips_on(0x10));
		case 0x12:
			return (u8)(0xff & ~dips_on(0x12) & ~(dtr ? 0x40 : 0));
		case 0x14: {
			u8 v = (u8)(0xff & ~dips_on(0x14) & ~0x02);
			if (ring)
				v |= 0x02;
			if (!dtr)
				v &= (u8)~0x01;
			if (!strap_sense())
				v &= (u8)~0x08;
			return v;
		}
		case 0x18: return (u8)((~lane_in_ & 0x3f) | 0xc0);
		case 0x1a: return lane_out_;
		case 0x1c:
			return (u8)((~hs_cpu_ & ~DSP_FLAGS & 0xff) | (hs_dsp_ & DSP_FLAGS));
		case 0x1e:
			return (u8)(~hs_cpu_ >> 8);
		}
		if (p >= 0x40 && p < 0x60) {
			u16 w = from_dsp_[lane_key(p)];
			return (u8)((p & 2) ? w >> 8 : w);
		}
		return asic_[p];
	}
	/* an I/O byte written: the PCB, or the ASIC */
	void io_wr8(u16 p, u8 v)
	{
		if (eb.at(p, false)) {
			eb.pcb_wr(p, v);
			return;
		}
		if (p >= 0x80)
			return;
		if ((dbg & 32) && p != 0x00 && p != 0x1c && p != 0x1e && (p < 0x40 || p >= 0x60))
			msg("out %02x = %02x at %04x:%04x", p, v, cpu.sr[1], cpu.ip);
		switch (p) {
		case 0x10: {
			bool oh = v & 1;
			if (oh != off_hook) {
				off_hook = oh;
				daa_hook();
				if (on_hook)
					on_hook(oh);
			}
			break;
		}
		case 0x18: lane_in_ |= v & 0x3f; break;
		case 0x1a: lane_out_ &= (u8)~(v & 0x3f); break;
		case 0x1c:
			if ((v & 1) && (dbg & 8))
				msg("to dsp %02x %04x", to_dsp_[0x0e], to_dsp_[0x0f]);
			hs_cpu_ |= (u16)(v & ~DSP_FLAGS & 0xff);
			hs_dsp_ &= (u16)~(v & DSP_FLAGS);
			break;
		case 0x1e:
			hs_cpu_ |= (u16)(v << 8);
			break;
		}
		if (p >= 0x40 && p < 0x60) {
			u16 &w = to_dsp_[lane_key(p)];
			w = (p & 2) ? (u16)((w & 0xff) | v << 8) : (u16)((w & 0xff00) | v);
		}
		asic_[p] = v;
	}
	/* n counts of CLKOUT / 4: the timers, and the DTE's octets on RXD
	   bit by bit at dte_baud, serial channel 0's receiver sampling RXD
	   between its edges (the timers step with them: timer 1's gate is
	   RXD); two bits' idle line between octets */
	void dte_rx(long n)
	{
		f64 bit = CLKOUT / 4 / dte_baud;
		f64 left = (f64)n;
		while (left > 0) {
			if (rx_bit_ < 0 && rx_gap_ <= 0 && !rxq_.empty()) {
				rx_byte_ = rxq_.front();
				rxq_.pop_front();
				rx_bit_ = 0;
				rx_t_ = 0;
				set_rxd(false);
				if (dbg & 2)
					msg("from dte %02x", rx_byte_);
			}
			/* to the next edge, sample or the end of the time */
			f64 edge = rx_bit_ >= 0 ? bit - rx_t_ :
				   rx_gap_ > 0 ? rx_gap_ : 1e30;
			f64 step = left;
			if (edge < step)
				step = edge;
			if (eb.rx_due() < step)
				step = eb.rx_due();
			eb.rx_clocks(step);
			tclk_ += step;
			long k = (long)tclk_;
			if (k) {
				eb.clocks(k);
				tclk_ -= (f64)k;
			}
			left -= step;
			if (rx_bit_ < 0) {
				if (rx_gap_ > 0)
					rx_gap_ -= step;
				if (rxq_.empty() && rx_gap_ <= 0 && eb.rx_due() > 1e29) {
					tclk_ += left;
					long k = (long)tclk_;
					eb.clocks(k);
					tclk_ -= (f64)k;
					return;
				}
				continue;
			}
			rx_t_ += step;
			if (rx_t_ < bit - 1e-9)
				continue;
			rx_t_ = 0;
			rx_bit_++;
			if (rx_bit_ <= 8) {
				set_rxd((rx_byte_ >> (rx_bit_ - 1)) & 1);
			} else if (rx_bit_ == 9) {
				set_rxd(true);
			} else {
				rx_bit_ = -1;
				rx_gap_ = bit * 2;
			}
		}
	}
	/* RXD's level: the receiver, INT1 and the pins see it */
	void set_rxd(bool v)
	{
		rxd_ = v;
		eb.rxd0(v);
		eb.pin(I80186EB::INT1, v);
	}

	/* ---- the ASIC: the DSP's side ---- */
	/* the DSP's read of a port of the ASIC (by its key) */
	u16 dsp_rd(unsigned k)
	{
		if ((dbg & 16) && k != 6 && k != 7)
			msg("dsp rd %02x at %04x", k, dsp.pc);
		switch (k) {
		case 0x07:
			return (u16)((hs_cpu_ & 0xff01) | (~hs_dsp_ & DSP_FLAGS));
		case 0x06:
			return (u16)(lane_in_ | ((~lane_out_ & 0x3f) << 8));
		}
		return to_dsp_[k];
	}
	/* the DSP's write to a port of the ASIC (by its key) */
	void dsp_wr(unsigned k, u16 v)
	{
		if ((dbg & 16) && k != 7)
			msg("dsp wr %02x %04x at %04x", k, v, dsp.pc);
		switch (k) {
		case 0x07:
			if ((v & 0x0100) && (hs_cpu_ & 0x0100))
				groups++;
			hs_cpu_ &= (u16)~(v & 0xff01);
			if ((v & 2) && !(hs_dsp_ & 2) && (dbg & 8))
				msg("from dsp %02x %04x", from_dsp_[0x0e], from_dsp_[0x0f]);
			hs_dsp_ |= (u16)(v & DSP_FLAGS);
			if ((dbg & 1) && (v & 0xff00) && v != 0x0100)
				msg("dsp 57 = %04x at %04x (%lu groups)", v, dsp.pc, groups);
			return;
		case 0x06:
			if (v == 0xffff) {
				lane_in_ = lane_out_ = 0;
				return;
			}
			lane_in_ &= (u8)~(v & 0x3f);
			lane_out_ |= (u8)((v >> 8) & 0x3f);
			return;
		}
		from_dsp_[k] = v;
	}

	/* the DAA's line side off hook: by register 5 bit 0, or by the
	   relay when bit 1 (its OHE pin) is set */
	void daa_hook()
	{
		u8 r5 = si3034_regs[5];
		si3034_off_hook = (r5 & 1) || ((r5 & 2) && off_hook);
	}

	/* ---- the DSP ---- */
	/* out of reset: its registers as the C5x's reset leaves them, its
	   ROM from 0, BIO's pulse, the codec at its power-on rate */
	void dsp_reset()
	{
		C5x &c = dsp;
		c.acc = c.accb = c.p = 0;
		c.c = 1; c.ov = 0; c.tc = 0; c.sxm = 1; c.ovm = 0; c.pm = 0;
		c.cnf = 0; c.dp = 0; c.arp = 0; c.arb = 0; c.intm = 1;
		c.idle = false; c.stopped = false;
		while (c.depth())
			c.pop();
		c.D[0x04] = 0;          /* IMR */
		c.D[0x07] = 0;          /* PMST: MP/MC 0 (the ROM), IPTR 0 */
		c.xf = 1;
		per.reset();
		c.pc = 0;
		dsp_cycles_ = 0;
		dsp_due_ = 0;
		dsp_run_ = true;
		sec_ = false;
	}

	bool sec_ = false;      /* a secondary frame asked for */
	/* one codec frame for the DSP: the primary frame's sync at its
	   start, a secondary's half way if asked for, the DSP's cycles
	   between; the DAC's sample back */
	short dsp_frame(short adc, f64 per_s)
	{
		/* DRR's word 16 of the codec's 256 bit clocks a frame after
		   the sync */
		per.rx_delay = (unsigned)(dsp_ips * per_s / 16);
		u16 out = per.fsync((u16)adc);
		short dac = (short)(out & 0xfffe);
		sec_ = (out & 1) && !(si3034_regs[1] & 1);
		f64 cyc = dsp_ips * per_s;
		if (sec_) {
			dsp_run_for(cyc / 2);
			/* the command in DXR now; a read's result is the
			   frame's word in */
			u16 cmd = dsp.D[0x21];
			si3034_cmd(cmd);
			daa_hook();
			per.fsync((cmd & 0x2000) ? (u16)si3034_data : 0);
			dsp_run_for(cyc - cyc / 2);
		} else {
			dsp_run_for(cyc);
		}
		return dac;
	}
	/* the DSP for c cycles (its timer, serial port and interrupts with
	   it); stopped if it meets an instruction it does not know */
	void dsp_run_for(f64 c)
	{
		dsp_due_ += c;
		while (dsp_due_ > 0 && dsp_run_) {
			per.interrupt();
			unsigned n = 1;
			if (!dsp.idle) {
				dsp.step();
				if (dsp.stopped) {
					msg("the DSP stopped at %04x (op %04x)",
					    dsp.stop_pc, dsp.stop_op);
					dsp_run_ = false;
					return;
				}
				n = dsp.reps ? dsp.reps : 1;
			}
			per.cycles(n);
			dsp_cycles_ += n;
			dsp_due_ -= n;
		}
	}

	/* a file's bytes; false if it cannot be read */
	static bool slurp(const char *path, std::vector<u8> &v)
	{
		FILE *f = fopen(path, "rb");
		if (!f)
			return false;
		v.clear();
		u8 b[65536];
		size_t n;
		while ((n = fread(b, 1, sizeof(b), f)) > 0)
			v.insert(v.end(), b, b + n);
		fclose(f);
		return true;
	}
};

}

#endif
