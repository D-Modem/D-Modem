/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    hw/i80186eb.hpp - the 80C186EB's integrated peripherals around an
 *                      I80186 core (i80186.hpp): the peripheral control
 *                      block, the interrupt control unit, the three
 *                      timers, serial channel 0, ports 1 and 2
 *
 *    From Intel's 80C186EB/80C188EB User's Manual (270830).  The board
 *    gives the wiring by callbacks: what a timer's output drives
 *    (on_tout), a timer's input pin (t_in: a gate while EXT and RTG are
 *    clear), what serial channel 0 sends (tx0), the ports' input pins
 *    (p_in) and their latches' changes (on_port), the external
 *    interrupt pins (pin()) and serial channel 0's RXD (rxd0()).  The board routes the CPU's memory and I/O
 *    accesses to the PCB through pcb_rd() and pcb_wr() when at() says
 *    the address is the PCB's.
 *
 *    The PCB's registers by offset: the ICU 0x02 (EOI) to 0x1e, timer t
 *    at 0x30 + 8 t (count, max A, max B, control), serial channel 0 at
 *    0x60 (B0CMP, S0CNT, S0CON, S0STS, S0RBUF, S0TBUF), port 1 at 0x50
 *    (P1DIR, P1PIN, P1CON, P1LTCH), port 2 at 0x58, RELREG at 0xa8.
 *    The chip selects' registers are kept, not acted on.
 *
 *    Serial channel 0's receiver (mode 1: a start bit, 8 data bits, a
 *    stop bit) samples RXD itself at B0CMP's rate: from RXD's falling
 *    edge, half a bit for the start bit, then a bit each, so a
 *    character at another rate arrives as the bytes the chip would
 *    make of it.  A rate is 2 (B0CMP + 1) counts of CLKOUT / 4 a bit.
 *
 *    Time: run() runs instructions (the ICU between them), clocks()
 *    advances the timers and the serial channel by CLKOUT / 4 counts;
 *    rx_due() is how far the receiver's next sample of RXD is, so the
 *    board can step RXD's changes and the samples in order (rx_clocks()).
 *
 */

#ifndef HW_I80186EB_HPP
#define HW_I80186EB_HPP

#include <stdio.h>
#include <string.h>

#include <functional>

#include "dm_types.h"
#include "i80186.hpp"

namespace half {

class I80186EB {
public:
	typedef uint8_t u8;
	typedef uint16_t u16;
	typedef uint32_t u32;

	I80186 &cpu;
	f64 clkout;                     /* CLKOUT, Hz (the timers: / 4) */

	/* timer t reached its maximum count (its TxOUT's pulse) */
	std::function<void(int t)> on_tout;
	/* timer t's input pin (none: high) */
	std::function<bool(int t)> t_in;
	/* serial channel 0's octet sent */
	std::function<void(u8 b)> tx0;
	/* port n's (1, 2) input pins (none: all high) */
	std::function<u8(int n)> p_in;
	/* port n's pins the board drives, read from p_in whatever PxDIR
	   says (by default only the inputs) */
	u8 p_ext[3] = {};
	/* port n's latch written */
	std::function<void(int n, u8 latch)> on_port;
	/* a line for the log (none: nothing) */
	std::function<void(const char *)> log;
	int dbg = 0;                    /* 1: the interrupts taken */

	/* the core's peripherals, as after a reset */
	I80186EB(I80186 &c, f64 clk) : cpu(c), clkout(clk) { reset(); }

	/* a reset: the PCB at I/O 0xff00, every interrupt masked, the
	   timers stopped, serial channel 0's transmitter empty */
	void reset()
	{
		memset(pcb_, 0, sizeof(pcb_));
		pcb_[0xa8 / 2] = 0x00ff;
		pcb_[0x0a / 2] = 7;
		for (int i = 0x12; i <= 0x1e; i += 2)
			pcb_[i / 2] = 0x000f;
		pcb_[0x66 / 2] = S_TXE;
		pcb_[0x50 / 2] = pcb_[0x58 / 2] = 0xff;
		pcb_[0x56 / 2] = pcb_[0x5e / 2] = 0xff;
		req_ = insrv_ = 0;
		tmr_pending_ = ser_pending_ = 0;
		memset(pins_, 0, sizeof(pins_));
		tx_busy_ = 0;
		rx_bit_ = -2;
		rxd_ = true;
	}

	/* ---- the external interrupt pins ---- */
	enum { INT4 = 3, INT0 = 4, INT1 = 5, INT2 = 6, INT3 = 7 };
	/* an external interrupt pin's level (INT0 to INT4): an edge
	   requests, a level while high if level triggered */
	void pin(int src, bool v)
	{
		if (v && !pins_[src])
			req_ |= (u16)(1 << src);
		pins_[src] = v;
		if (level(src)) {
			if (v)
				req_ |= (u16)(1 << src);
			else
				req_ &= (u16)~(1 << src);
		}
	}
	/* a pin's rising and falling edge */
	void pulse(int src)
	{
		pin(src, true);
		pin(src, false);
	}

	/* ---- the PCB on the bus ---- */
	/* whether the PCB is in memory space (else I/O space) */
	bool pcb_mem() const { return pcb_[0xa8 / 2] & 0x1000; }
	/* the PCB's base address */
	u32 pcb_base() const { return (u32)(pcb_[0xa8 / 2] & 0xff) << 8; }
	/* whether a (memory if mem, else I/O) is the PCB's */
	bool at(u32 a, bool mem) const
	{
		return mem == pcb_mem() && a >= pcb_base() && a < pcb_base() + 0x100;
	}
	/* a byte of the PCB read (its word read on the even byte) */
	u8 pcb_rd(u32 a)
	{
		unsigned o = (a - pcb_base()) & 0xff;
		if (!(o & 1)) {
			rd_ = read(o);
			return (u8)rd_;
		}
		return (u8)(rd_ >> 8);
	}
	/* a byte of the PCB written (its word written with the odd byte) */
	void pcb_wr(u32 a, u8 v)
	{
		unsigned o = (a - pcb_base()) & 0xff;
		if (!(o & 1))
			lo_ = v;
		else
			write(o & ~1u, (u16)(lo_ | v << 8));
	}
	/* a whole word of the PCB written (a word OUT to an even port) */
	void pcb_wr16(u32 a, u16 v) { write((a - pcb_base()) & 0xfe, v); }
	/* a register as it is now (a debugger's) */
	u16 reg(unsigned off) const { return pcb_[(off & 0xfe) / 2]; }

	/* ---- time ---- */
	/* n instructions, the ICU between them (fewer if halted) */
	void run(long n)
	{
		for (long i = 0; i < n; i++) {
			icu();
			if (cpu.halted || cpu.stopped)
				return;
			cpu.step();
		}
	}
	/* n counts of CLKOUT / 4: the timers, serial channel 0 */
	void clocks(long n)
	{
		/* timer 2 first: it may prescale the others */
		long t2_ends = tick_timer(2, n, 0);
		tick_timer(0, n, t2_ends);
		tick_timer(1, n, t2_ends);
		if (tx_busy_ > 0 && (tx_busy_ -= n) <= 0) {
			pcb_[0x66 / 2] |= S_TI | S_TXE;
			ser_pending_ |= 2;
			req_ |= 4;
		}
	}

	/* ---- serial channel 0 ---- */
	enum { S_CTS = 0x02, S_OE = 0x04, S_TXE = 0x08, S_FE = 0x10,
	       S_TI = 0x20, S_RI = 0x40 };
	/* RXD's level now: a falling edge starts a character if the
	   receiver is idle and enabled (REN, mode 1) */
	void rxd0(bool level)
	{
		if (rx_bit_ == -2 && rxd_ && !level && (pcb_[0x64 / 2] & 0x27) == 0x21) {
			rx_bit_ = -1;
			rx_t_ = rx_bit_time() / 2;
			rx_sr_ = 0;
		}
		rxd_ = level;
	}
	/* the counts to the receiver's next sample of RXD (a large number:
	   none due) */
	f64 rx_due() const { return rx_bit_ == -2 ? 1e30 : rx_t_; }
	/* the receiver n counts on (no further than rx_due()): RXD
	   sampled when due */
	void rx_clocks(f64 n)
	{
		if (rx_bit_ == -2)
			return;
		rx_t_ -= n;
		if (rx_t_ > 1e-9)
			return;
		rx_t_ += rx_bit_time();
		if (rx_bit_ == -1) {            /* the start bit's middle */
			if (rxd_)
				rx_bit_ = -2;   /* a glitch, not a start bit */
			else
				rx_bit_ = 0;
			return;
		}
		if (rx_bit_ < 8) {
			rx_sr_ = (u8)(rx_sr_ >> 1 | (rxd_ ? 0x80 : 0));
			rx_bit_++;
			return;
		}
		rx_bit_ = -2;                   /* the stop bit */
		received(rx_sr_, !rxd_);
	}

	/* an octet into the receiver (a board's own, not from RXD), if
	   enabled (REN), its interrupt requested */
	void rx0(u8 b) { received(b, false); }

private:
	u16 pcb_[128];
	u8 lo_ = 0;
	u16 rd_ = 0;
	u16 req_ = 0, insrv_ = 0;
	u8 tmr_pending_ = 0;            /* bit t: timer t */
	u8 ser_pending_ = 0;            /* bit 0 RX, bit 1 TX */
	bool pins_[8] = {};
	long tx_busy_ = 0;              /* counts until S0TBUF's octet has
					   gone */
	/* the receiver: -2 idle, -1 the start bit, 0-7 the data bits, 8
	   the stop bit */
	int rx_bit_ = -2;
	f64 rx_t_ = 0;                  /* counts to its next sample */
	u8 rx_sr_ = 0;
	bool rxd_ = true;

	/* a bit at B0CMP's rate, in counts of CLKOUT / 4 */
	f64 rx_bit_time() const { return 2.0 * ((pcb_[0x60 / 2] & 0x7fff) + 1); }
	/* a character into S0RBUF, RI (OE if one waits), FE if its stop
	   bit was low; the serial interrupt requested */
	void received(u8 b, bool fe)
	{
		if (!(pcb_[0x64 / 2] & 0x20))
			return;
		u16 &sts = pcb_[0x66 / 2];
		if (sts & S_RI)
			sts |= S_OE;
		if (fe)
			sts |= S_FE;
		pcb_[0x68 / 2] = b;
		sts |= S_RI;
		ser_pending_ |= 1;
		req_ |= 4;
	}

	/* a line to the log, if dbg */
	void say(const char *s) const
	{
		if (log)
			log(s);
	}

	/* ---- the interrupt control unit ---- */
	/* sources, by their bit in REQST, IMASK and INSERV: 0 the timers,
	   2 serial channel 0, 3 INT4, 4 INT0, 5 INT1, 6 INT2, 7 INT3 */
	static int con_off(int src)
	{
		static const int off[8] = { 0x12, -1, 0x14, 0x16, 0x18, 0x1a,
			0x1c, 0x1e };
		return off[src];
	}
	/* a source's control register (0xf, masked, for source 1) */
	int con_of(int src) const
	{
		return con_off(src) < 0 ? 0xf : pcb_[con_off(src) / 2];
	}
	/* whether an external pin's source is level triggered */
	bool level(int src) const { return src >= 3 && (con_of(src) & 0x10); }
	/* IMASK as read: each source's mask bit from its control register */
	u16 imask() const
	{
		u16 m = 0;
		for (int s = 0; s < 8; s++)
			if (s != 1 && (con_of(s) & 8))
				m |= (u16)(1 << s);
		return m;
	}
	/* IMASK written: the mask bits into each source's control register */
	void set_imask(u16 v)
	{
		for (int s = 0; s < 8; s++)
			if (con_off(s) >= 0) {
				u16 &c = pcb_[con_off(s) / 2];
				c = (u16)((c & ~8) | ((v >> s) & 1 ? 8 : 0));
			}
	}
	/* the best unmasked pending request to the CPU, if its priority
	   beats PRIMSK and those in service (its request cleared only once
	   the CPU takes it) */
	void icu()
	{
		if (!(cpu.flags & I80186::IF))
			return;
		u16 pend = req_ & ~imask();
		if (!pend)
			return;
		int best = -1, bp = 8;
		for (int s = 0; s < 8; s++)
			if (pend & (1 << s)) {
				int p = con_of(s) & 7;
				if (p < bp) {
					bp = p;
					best = s;
				}
			}
		if (best < 0 || bp > (pcb_[0x0a / 2] & 7))
			return;
		for (int s = 0; s < 8; s++)
			if ((insrv_ & (1 << s)) && (con_of(s) & 7) <= bp)
				return;
		int type, bit = 0;
		switch (best) {
		case 0:
			bit = tmr_pending_ & 1 ? 1 : tmr_pending_ & 2 ? 2 : 4;
			type = bit == 1 ? 8 : bit == 2 ? 0x12 : 0x13;
			break;
		case 2:
			bit = ser_pending_ & 1 ? 1 : 2;
			type = bit == 1 ? 0x14 : 0x15;
			break;
		case 3: type = 0x11; break;
		default: type = 0x0c + (best - 4); break;
		}
		if (!cpu.irq((u8)type))
			return;
		if (best == 0) {
			tmr_pending_ &= (u8)~bit;
			if (!tmr_pending_)
				req_ &= (u16)~1;
		} else if (best == 2) {
			ser_pending_ &= (u8)~bit;
			if (!ser_pending_)
				req_ &= (u16)~4;
		} else if (!level(best)) {
			req_ &= (u16)~(1 << best);
		}
		if (dbg & 1) {
			char b[64];
			snprintf(b, sizeof(b), "interrupt %02x to %04x:%04x", type,
				 cpu.sr[I80186::CS], cpu.ip);
			say(b);
		}
		insrv_ |= (u16)(1 << best);
	}
	/* an EOI: the highest priority in service ended (non-specific), or
	   the one named */
	void eoi(u16 v)
	{
		if (v & 0x8000) {
			int best = -1, bp = 8;
			for (int s = 0; s < 8; s++)
				if ((insrv_ & (1 << s)) && (con_of(s) & 7) < bp) {
					bp = con_of(s) & 7;
					best = s;
				}
			if (best >= 0)
				insrv_ &= (u16)~(1 << best);
			return;
		}
		int t = v & 0x1f, s = -1;
		if (t == 8 || t == 0x12 || t == 0x13)
			s = 0;
		else if (t == 0x14 || t == 0x15)
			s = 2;
		else if (t == 0x11)
			s = 3;
		else if (t >= 0x0c && t <= 0x0f)
			s = 4 + (t - 0x0c);
		if (s >= 0)
			insrv_ &= (u16)~(1 << s);
	}

	/* ---- the timers ---- */
	/* timer t advanced n counts (timers 0 and 1 by timer 2's ends if
	   prescaled); how many times it reached its maximum */
	long tick_timer(int t, long n, long t2_ends)
	{
		static const int base[3] = { 0x30, 0x38, 0x40 };
		u16 &cnt = pcb_[base[t] / 2], &con = pcb_[(base[t] + 6) / 2];
		if (!(con & 0x8000))
			return 0;
		long steps = n;
		if (t < 2 && (con & 8))
			steps = t2_ends;
		if (t < 2 && (con & 4))
			steps = 0;      /* an external clock: none */
		else if (t < 2 && !(con & 0x14) && t_in && !t_in(t))
			steps = 0;      /* its input gates it, low */
		long ends = 0;
		while (steps > 0) {
			bool useb = t < 2 && (con & 2) && (con & 0x1000);
			u16 max = useb ? pcb_[(base[t] + 4) / 2] :
					 pcb_[(base[t] + 2) / 2];
			long room = (max ? max : 0x10000) - cnt;
			if (room <= 0)
				room = 1;
			if (steps < room) {
				cnt = (u16)(cnt + steps);
				break;
			}
			steps -= room;
			cnt = 0;
			ends++;
			con |= 0x20;    /* MC */
			if (t < 2 && (con & 2))
				con ^= 0x1000;  /* RIU */
			if (con & 0x2000) {
				tmr_pending_ |= (u8)(1 << t);
				req_ |= 1;
			}
			if (on_tout)
				on_tout(t);
			if (!(con & 1)) {
				con &= (u16)~0x8000;
				break;
			}
		}
		return ends;
	}

	/* ---- serial channel 0's transmitter ---- */
	/* S0TBUF's octet sent, TXE again a character's time later */
	void transmit(u8 b)
	{
		u16 con = pcb_[0x64 / 2];
		if ((con & 7) == 1 && (con & 8))
			b &= 0x7f;      /* 7 bits and parity */
		if (tx0)
			tx0(b);
		pcb_[0x66 / 2] &= (u16)~(S_TI | S_TXE);
		u16 br = pcb_[0x60 / 2] & 0x7fff;
		f64 baud = clkout / (8.0 * (br + 1));
		tx_busy_ = (long)(clkout / 4 / baud * 10) + 1;
	}

	/* ---- ports 1 and 2 ---- */
	/* port n's pins: the latch where an output, the board's where an
	   input (PxDIR bit set) or the board drives it (p_ext) */
	u16 port_pins(int n) const
	{
		unsigned b = n == 1 ? 0x50 : 0x58;
		u8 ext = (u8)(pcb_[b / 2] | p_ext[n]);
		u8 latch = (u8)pcb_[(b + 6) / 2];
		u8 in = p_in ? p_in(n) : 0xff;
		return (u16)((latch & ~ext) | (in & ext));
	}

	/* ---- the registers ---- */
	/* a register read */
	u16 read(unsigned off)
	{
		off &= 0xfe;
		u16 v = pcb_[off / 2];
		switch (off) {
		case 0x08: return imask();
		case 0x0c: return insrv_;
		case 0x0e: return req_;
		case 0x52: return port_pins(1);
		case 0x5a: return port_pins(2);
		case 0x66: {
			/* a read clears the error and interrupt bits */
			pcb_[0x66 / 2] &= (u16)(S_TXE | S_CTS);
			return v;
		}
		case 0x68:
			pcb_[0x66 / 2] &= (u16)~S_RI;
			return v;
		}
		return v;
	}
	/* a register written */
	void write(unsigned off, u16 v)
	{
		off &= 0xfe;
		switch (off) {
		case 0x02: eoi(v); return;
		case 0x08: set_imask(v); return;
		case 0x0c: insrv_ = v; return;
		case 0x0e: return;
		case 0x36: case 0x3e: case 0x46: {
			/* EN written only with INH set */
			u16 &c = pcb_[off / 2];
			u16 keep = c & 0x8000;
			c = (u16)(v & ~0x4000);
			if (!(v & 0x4000))
				c = (u16)((c & ~0x8000) | keep);
			return;
		}
		case 0x50: case 0x56:
			pcb_[off / 2] = v;
			if (on_port)
				on_port(1, (u8)pcb_[0x56 / 2]);
			return;
		case 0x58: case 0x5e:
			pcb_[off / 2] = v;
			if (on_port)
				on_port(2, (u8)pcb_[0x5e / 2]);
			return;
		case 0x6a:
			pcb_[off / 2] = v;
			transmit((u8)v);
			return;
		}
		pcb_[off / 2] = v;
	}
};

}

#endif
