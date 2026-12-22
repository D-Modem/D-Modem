/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    hw/c5x_periph.hpp - a TMS320C5x's timer, its serial port's frames
 *                        and its interrupts, for a C5x (tms320c5x.hpp)
 *                        whose codec is on its serial port
 *
 *    From TI's C5x User's Guide (SPRU056D):
 *
 *    - The timer: TIM (data 0x24) counts down once each PSC + 1
 *      cycles, PSC from TDDR (TCR, data 0x26, bits 0 to 3); at 0 it
 *      starts again at PRD (0x25) and sets TINT.  TSS (TCR bit 4) stops
 *      it, TRB (bit 5) loads TIM and PSC again (and reads as 0).  PSC
 *      is TCR bits 6 to 9.
 *    - The serial port, as a codec's frame sync drives it: at the sync
 *      the word in DXR (0x21) goes out and XINT is set (if XRST, SPC
 *      bit 6); the word in from the codec gets to DRR (0x20) rx_delay
 *      cycles later (the codec's 16 bit clocks: the harness sets it),
 *      and sets RINT (if RRST, SPC bit 7).  So XINT's routine reads the
 *      word of the frame before.  RRDY and XRDY (SPC bits 10 and 11) follow them.
 *    - The interrupts: each one's flag in IFR (data 6), its mask in IMR
 *      (4); the lowest pending one taken unless INTM is set or an RPT
 *      waits; IDLE ends with a pending one.  Vector k is at 2 (k + 1).
 *
 *    The harness calls cycles() with the DSP's cycles (each step()'s
 *    reps), fsync() at each frame of the codec, interrupt() before each
 *    step.  The codec's own framing (secondary frames, its registers) is
 *    the harness's.
 *
 */

#ifndef HW_C5X_PERIPH_HPP
#define HW_C5X_PERIPH_HPP

#include <bit>

#include "tms320c5x.hpp"

namespace half {

class C5xPeriph {
public:
	typedef C5x::w16 w16;
	typedef C5x::u32 u32;

	enum { INT1 = 0, INT2 = 1, INT3 = 2, TINT = 3, RINT = 4, XINT = 5 };
	enum { SPC_XRST = 1 << 6, SPC_RRST = 1 << 7, SPC_RRDY = 1 << 10,
	       SPC_XRDY = 1 << 11 };

	C5x &dsp;
	/* the cycles from a frame sync to its received word in DRR (the
	   codec's 16 bit clocks) */
	unsigned rx_delay = 16;
	unsigned long long cycle = 0;   /* the cycles counted */
	unsigned long long tints = 0;   /* the timer's interrupts */
	unsigned long long last_fsync = 0;      /* the last frame sync's cycle */
	/* the timer reached 0 (TOUT's pulse), at cycle */
	std::function<void(unsigned long long cycle)> on_tout;

	/* the timer and serial port's registers on dsp (its mmr_wr), as
	   after a reset */
	explicit C5xPeriph(C5x &d) : dsp(d)
	{
		dsp.mmr_wr = [this](u32 a, w16 old) { wrote(a, old); };
		reset();
	}

	/* a reset: TIM and PRD 0xffff, TCR 0 (the timer running), the
	   serial port in reset, no interrupt pending */
	void reset()
	{
		dsp.D[0x24] = dsp.D[0x25] = 0xffff;
		dsp.D[0x26] = 0;
		dsp.D[0x22] = 0;
		dsp.D[6] = 0;
		rx_due_ = false;
	}

	/* interrupt k's flag set (an external one: INT1 to INT3) */
	void raise(int k) { dsp.D[6] |= (w16)(1u << k); }

	/* n cycles of the DSP: the timer, and a received word due */
	void cycles(unsigned n)
	{
		cycle += n;
		if (rx_due_ && cycle >= rx_at_) {
			rx_due_ = false;
			dsp.D[0x20] = rx_;
			if (dsp.D[0x22] & SPC_RRST) {
				dsp.D[0x22] |= SPC_RRDY;
				raise(RINT);
			}
		}
		w16 &tcr = dsp.D[0x26];
		if (tcr & 0x10)
			return;
		unsigned psc = (tcr >> 6) & 15, tddr = tcr & 15;
		for (unsigned i = 0; i < n; i++) {
			if (psc) {
				psc--;
				continue;
			}
			psc = tddr;
			if (dsp.D[0x24] == 0) {
				dsp.D[0x24] = dsp.D[0x25];
				raise(TINT);
				tints++;
				if (on_tout)
					on_tout(cycle - n + i + 1);
			} else {
				dsp.D[0x24]--;
			}
		}
		tcr = (w16)((tcr & ~0x3c0u) | psc << 6);
	}

	/* a frame sync: DXR's word out (the return), XINT; in's word to DRR
	   rx_delay cycles later, RINT */
	w16 fsync(w16 in)
	{
		w16 out = dsp.D[0x21];
		last_fsync = cycle;
		if (dsp.D[0x22] & SPC_XRST) {
			dsp.D[0x22] |= SPC_XRDY;
			raise(XINT);
		}
		rx_ = in;
		rx_due_ = true;
		rx_at_ = cycle + rx_delay;
		return out;
	}

	/* the lowest pending interrupt taken, if the DSP takes one now
	   (true); an IDLE ended by a pending one */
	bool interrupt()
	{
		unsigned pend = dsp.D[6] & dsp.D[4] & 0x1ff;
		if (!pend)
			return false;
		dsp.idle = false;
		if (dsp.intm || dsp.rpt_pending())
			return false;
		int k = std::countr_zero(pend);
		dsp.D[6] &= (w16)~(1u << k);
		dsp.intr(2 * (k + 1), dsp.pc);
		return true;
	}

private:
	w16 rx_ = 0;
	bool rx_due_ = false;
	unsigned long long rx_at_ = 0;

	/* a write to data 0x20 to 0x2f (dsp's mmr_wr): DXR's write ends
	   XRDY, TCR's TRB loads the timer again */
	void wrote(u32 a, w16 old)
	{
		(void)old;
		if (a == 0x21)
			dsp.D[0x22] &= (w16)~SPC_XRDY;
		if (a == 0x26) {
			w16 &tcr = dsp.D[0x26];
			if (tcr & 0x20) {
				dsp.D[0x24] = dsp.D[0x25];
				tcr = (w16)((tcr & ~0x3c0u) | (tcr & 15) << 6);
			}
			tcr &= (w16)~0x20u;
		}
	}
};

}

#endif
