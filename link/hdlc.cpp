/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    hdlc.cpp - the bit framers: the loops between the data pump's bits
 *               and a framer, HDLC frames (V.42 8.1: flags, zero
 *               insertion, FCS-16 or FCS-32), start-stop characters,
 *               and the V.42 detection phase (7.2: ODP, ADP)
 *
 *    The BitQueue of a framer holds its bits in line order: the oldest
 *    at position bit - 1 of data, the newest at position 0.
 *
 */

#include <algorithm>
#include <cinttypes>

#include "aft.h"
#include "dm_types.h"
#include "link.h"

namespace dlink {

/* the HDLC flag, 01111110 */
static const u8 FLAG = 0x7e;

enum {
	RX_LOOKAHEAD = 18,      /* bits the HDLC receiver needs for a step:
				   an octet, two inserted zeros, a flag */
	MIN_FRAME = 4,          /* address, control, FCS-16 */
	MIN_FRAME32 = 6,        /* address, control, FCS-32 */
};

/* the detection phase's characters: ODP (DC1 with even, then odd
   parity), ADP ('E', then 'C' for V.42 or NUL for no error correction),
   and the start of an MNP frame (SYN DLE STX, A.3/V.42 (10/96)) */
static const u8 DC1_EVEN = 0x11, DC1_ODD = 0x91;
static const u8 ADP_E = 'E', ADP_C = 'C', ADP_NUL = 0x00;
static const u32 MNP_START = UINT32_C(0x16) << 16 | 0x10 << 8 | 0x02;

enum {
	DETECT_MARKS = 512,     /* the originator's marks before its ODPs */
	PATTERN_BITS = 36,      /* one ODP or ADP: two characters, each
				   with 8 marks after its stop bit */
	ADP_BITS = 16 * PATTERN_BITS,   /* the ADPs answering an ODP */
	NOMINAL_RATE = 28800,   /* bit/s when the pump's rate is not known */
};

/* the detection phase's receiver: no pattern character yet, the first
   of a pattern, a pattern decided */
enum { RX_NONE, RX_FIRST, RX_DECIDED };


/* a start-stop character into q: start bit, the 8 data bits least
   significant first, stop bit */
static void queue_char(BitQueue &q, u8 ch)
{
	queue_bits(q, static_cast<u32>(reverse_bits(ch)) << 1 | 1, 10);
}

/* a start-stop character from q into ch: the marks before its start
   bit dropped, then its 10 bits taken; with deleted_stop, a space where
   the stop bit should be is the next character's start bit, its stop
   bit deleted by an overspeed sender (V.14), so it stays in q (the
   detection phase keeps 10: it reads HDLC flags as characters); false
   while q holds no whole character */
static bool take_char(BitQueue &q, u8 &ch, bool deleted_stop)
{
	while (q.bit && q.data >> (q.bit - 1) & 1)
		q.bit--;
	if (q.bit < 10)
		return false;
	ch = reverse_bits(static_cast<u8>(q.data >> (q.bit - 9)));
	q.bit -= deleted_stop && !(q.data >> (q.bit - 10) & 1) ? 9 : 10;
	return true;
}


/*
 *    the loops of the framers
 *
 */

/* n items of nbits bits for the data pump: the queued bits, F's
   tx_fill() queueing one more unit each time fewer than nbits are left,
   F's tx_idle() for the rest once it has none; how many items */
template <class F>
s32 BitFramer<F>::get_bits(s16 nbits, u8 *buf, s32 n)
{
	F &f = static_cast<F &>(*this);
	const u8 mask = static_cast<u8>((1 << nbits) - 1);
	s32 done = 0;

	while (n > 0) {
		if (tx_.bit < nbits) {
			if (f.tx_fill())
				continue;
			done += f.tx_idle(nbits, mask, buf, n);
			break;
		}
		tx_.bit -= nbits;
		*buf++ = static_cast<u8>(tx_.data >> tx_.bit & mask);
		n--;
		done++;
	}
	return done;
}

/* n items of nbits bits from the data pump, each queued and then
   scanned by F's rx_scan(), then F's rx_done(); returns n */
template <class F>
s32 BitFramer<F>::put_bits(s16 nbits, const u8 *buf, s32 n)
{
	F &f = static_cast<F &>(*this);
	const u8 mask = static_cast<u8>((1 << nbits) - 1);

	for (s32 i = 0; i < n; i++) {
		queue_bits(rx_, buf[i] & mask, nbits);
		f.rx_scan();
	}
	f.rx_done();
	return n;
}


/*
 *    start-stop characters
 *
 */

/* a call without error correction: empty queues, no bit timer */
void Async::start(Link *link)
{
	framer_start(link);
	held_n_ = 0;
	link->set_timer(0, Link::Timer::None);
}

/* the DTE's next character, queued (with RA0's added stop elements,
   set_pace()); false if it has none */
bool Async::tx_fill()
{
	u8 ch;

	if (link_->read_chars(&ch, 1) != 1)
		return false;
	queue_char(tx_, ch);
	/* RA0: the character's time at the user rate in line bits, the
	   ones past its 10 as added stop elements */
	if (pace_user_ > 0 && pace_line_ > pace_user_) {
		pace_acc_ += 10 * pace_line_;
		const s32 bits = pace_acc_ / pace_user_;
		pace_acc_ -= bits * pace_user_;
		const s16 extra = static_cast<s16>(bits - 10);
		queue_bits(tx_, (1u << extra) - 1, extra);
	}
	return true;
}

/* the rest of the n items while the DTE has nothing: what is left of
   its last character, completed with marks, then marks; how many */
s32 Async::tx_idle(s16 nbits, u8 mask, u8 *&buf, s32 &n)
{
	s32 done = 0;

	if (tx_.bit && n > 0) {
		s16 marks = nbits - tx_.bit;
		*buf++ = static_cast<u8>(
			(tx_.data << marks | ((1u << marks) - 1)) & mask);
		tx_.bit = 0;
		n--;
		done++;
	}
	for (; n > 0; n--, done++)
		*buf++ = mask;
	return done;
}

/* received characters, each as its stop bit comes: they wait for
   rx_done(), or go to the DTE when RX_HELD wait */
void Async::rx_scan()
{
	u8 ch;

	while (take_char(rx_, ch, true)) {
		held_[held_n_++] = ch;
		if (held_n_ == RX_HELD)
			rx_done();
	}
}

/* the received characters that wait, to the DTE in one write (lost,
   and counted, if the DTE does not take them): a write for each
   character fills a socket's buffer long before its octets do */
void Async::rx_done()
{
	if (!held_n_)
		return;
	s16 w = link_->write_chars(held_, held_n_);
	if (w < held_n_)
		link_->stats().rx_lost += static_cast<u32>(held_n_ - std::max<s16>(w, 0));
	held_n_ = 0;
}


/*
 *    the detection phase (7.2/V.42)
 *
 */

/* T400 (750 ms, 9.1.1/V.42) in bits at the pump's rate */
static s32 t400(const Link *link)
{
	s32 rate = link->tx_rate();
	if (!rate)
		rate = NOMINAL_RATE;
	return rate * 3 / 4;
}

/* the phase begins: marks out, nothing seen; the originator sends its
   ODPs after 64 octets of marks and waits for an ADP, the answerer
   waits for ODPs (and answers them with "EC") until T400, three times
   T400 when an MNP LR may come */
void Detector::start(Link *link)
{
	framer_start(link);
	tx_count_ = 0;
	rx_count_ = RX_NONE;
	ec_enable_ = false;
	refused_ = false;
	rx_chars_ = 0;
	if (link->caller()) {
		tx_pattern_[0] = DC1_EVEN;
		tx_pattern_[1] = DC1_ODD;
		rx_pattern_[0] = ADP_E;
		link->set_timer(DETECT_MARKS, Link::Timer::DetectBegin);
	} else {
		tx_pattern_[0] = ADP_E;
		tx_pattern_[1] = ADP_C;
		rx_pattern_[0] = DC1_EVEN;
		s32 t = t400(link);
		link->set_timer(link->asked().mnp ? 3 * t : t,
				Link::Timer::DetectEnd);
	}
}

/* the originator's marks are out: its ODPs from now on, until an ADP
   or T400 (three times when the pump's two directions may start far
   apart: after V.8, V.34's answerer may only hear the first ODPs some
   hundreds of ms after ours started, and its ADPs take the round trip
   back) */
void Detector::begin()
{
	s32 t = t400(link_);

	if (link_->detect_far())
		t *= 3;
	link_->logf("detect: ODPs, T400 %" PRId32 " bits.", t);
	tx_count_ = 1;
	link_->set_timer(t, Link::Timer::DetectEnd);
}

/* the phase is over: LAPM if it saw V.42 at the other end, else MNP
   unless the answerer refused error correction */
void Detector::finish()
{
	link_->logf("detect: done, %s.", ec_enable_ ? "V.42" :
		    refused_ ? "no error correction" : "no V.42");
	link_->detected(ec_enable_, !refused_);
}

/* a unit of 9 marks; with the patterns on, one character of the pair
   after them (the second first, then each in turn), whose stop bit is
   the first mark of the next unit */
bool Detector::tx_fill()
{
	if (!tx_count_) {
		queue_bits(tx_, 0x1ff, 9);
		return true;
	}
	u8 ch = tx_pattern_[tx_count_++ & 1];
	queue_bits(tx_, UINT32_C(0x1ff) << 9 | reverse_bits(ch), 18);
	return true;
}

/* the characters received: SYN DLE STX at an answerer that may take
   MNP hands the rest over at once; two HDLC flags in a row mean V.42
   and end the phase 36 bits on (armed once); else the patterns, each
   only when the same pattern came just before it (two adjacent,
   7.2/V.42: one "EC" in a host's banner such as "CONNECTED" is no
   ADP): an ADP decides at the originator ('E' then 'C': V.42, 'E' then
   NUL: refused), an ODP at the answerer (answered with ADPs for 16
   patterns when it has V.42, passed over without), anything else
   starts the search again */
void Detector::rx_scan()
{
	u8 ch;

	while (take_char(rx_, ch, false)) {
		link_->logf("detect: rx 0x%02x.", ch);
		rx_chars_ = rx_chars_ << 8 | ch;
		if ((rx_chars_ & 0xffffff) == MNP_START && !link_->caller() &&
		    link_->asked().mnp) {
			link_->mnp_lr_seen(rx_);
			return;
		}
		/* (two in a row: one alone may be noise as the receiver
		   settles) */
		if (ch == FLAG) {
			if ((rx_chars_ >> 8 & 0xff) != FLAG)
				continue;
			link_->logf("detect: HDLC flags.");
			ec_enable_ = true;
			if (link_->timer_what() != Link::Timer::DetectEnd ||
			    link_->timer() > PATTERN_BITS)
				link_->set_timer(PATTERN_BITS,
						 Link::Timer::DetectEnd);
			continue;
		}
		switch (rx_count_) {
		case RX_NONE:
			if (ch == rx_pattern_[0])
				rx_count_ = RX_FIRST;
			break;
		case RX_FIRST:
			rx_count_ = RX_NONE;
			if (ch != DC1_ODD && ch != ADP_NUL && ch != ADP_C) {
				if (ch == rx_pattern_[0])
					rx_count_ = RX_FIRST;
				break;
			}
			/* (the first of two: the next decides) */
			if ((rx_chars_ >> 16 & 0xffff) !=
			    static_cast<u32>(rx_pattern_[0] << 8 | ch))
				break;
			if (ch == DC1_ODD) {
				if (link_->caller() || !link_->asked().ec)
					break;
				tx_count_ = 1;
				rx_count_ = RX_DECIDED;
				ec_enable_ = true;
				link_->set_timer(ADP_BITS,
						 Link::Timer::DetectEnd);
			} else if (ch == ADP_NUL) {
				rx_count_ = RX_DECIDED;
				ec_enable_ = false;
				refused_ = true;
				link_->set_timer(PATTERN_BITS,
						 Link::Timer::DetectEnd);
			} else if (ch == ADP_C) {
				rx_count_ = RX_DECIDED;
				ec_enable_ = true;
				link_->set_timer(PATTERN_BITS,
						 Link::Timer::DetectEnd);
			}
			break;
		default:
			break;
		}
	}
}


/*
 *    HDLC frames (8.1/V.42)
 *
 */

/* f empty, for the next frame (fcs32: its FCS-32 register) */
static void frame_reset(Frame &f, u32 &fcs32)
{
	f.count = 0;
	f.fcs = FCS16_INIT;
	fcs32 = FCS32_INIT;
}

/* a flag has ended frame f (bits: the data bits after its last whole
   octet; fcs32: its FCS-32 register; accept: the FCSs it may have): a
   good one to framer (its octets without the FCS, counted, and which
   FCS it had; an FCS-32 first when both would do), one with a bad FCS
   reported to it (counted), the rest dropped */
static void frame_end(Link *link, Framer *framer, Frame &f, s16 bits,
		      u32 fcs32, u8 accept)
{
	if (!f.count)
		return;
	if (bits) {
		link->logf("hdlc: rx frame of %d octets and %d bits.",
			   f.count, bits);
		return;
	}
	const bool ok32 = accept & RX_FCS32 && f.count >= MIN_FRAME32 &&
		fcs32 == FCS32_GOOD;
	const bool ok16 = accept & RX_FCS16 && f.count >= MIN_FRAME &&
		f.fcs == FCS16_GOOD;
	if (f.count < ((accept & RX_FCS16) ? MIN_FRAME : MIN_FRAME32)) {
		link->logf("hdlc: rx frame too short (%d octets).", f.count);
		return;
	}
	if (!ok32 && !ok16) {
		link->logf("hdlc: rx frame fcs error (%d octets).", f.count);
		if (framer) {
			link->stats().rx_errors++;
			framer->rx_error();
		}
		return;
	}
	if (framer) {
		link->stats().rx_frames++;
		f.fcs32 = ok32;
		f.count = static_cast<s16>(f.count - (ok32 ? 4 : 2));
		framer->rx_complete(&f);
	}
}

/* For an octet on the line (its first bit the most significant) after
   a run of ones: the run of ones at its end, or NO_FAST when a run in
   it reaches five ones before its last bit (a zero is then inserted or
   removed in it, or it holds a flag or an abort).  Made at compile
   time. */
struct OnesTable {
	enum { NO_FAST = 0xff };
	u8 run[5][256] = {};

	/* fills run[ones before][octet] */
	constexpr OnesTable()
	{
		for (int r = 0; r < 5; r++)
			for (int o = 0; o < 256; o++) {
				int ones = r;
				bool fast = true;
				for (int i = 7; i >= 0; i--) {
					if (ones == 5)
						fast = false;
					ones = (o >> i & 1) ? ones + 1 : 0;
				}
				run[r][o] = static_cast<u8>(fast ? ones : NO_FAST);
			}
	}
};
static constexpr OnesTable ones_table;

/* a call: no framer (flags out, frames in dropped), the receiver
   hunting for a flag, no bit timer */
void Hdlc::start(Link *link)
{
	framer_start(link);
	framer_ = nullptr;
	tx_on_ = false;
	tx_frame_ = nullptr;
	tx_ones_ = 0;
	tx_fcs32_ = tx_frame32_ = false;
	tx_fcs32_left_ = 0;
	rx_fcs_ = RX_FCS16;
	rx_frame_ = {};
	rx_frame_.buf = rx_buf_;
	rx_frame_.size = sizeof(rx_buf_);
	frame_reset(rx_frame_, rx_fcs32_reg_);
	rx_error_ = 1;
	rx_ones_ = 0;
	link->set_timer(0, Link::Timer::None);
}

/* octet in, least significant bit first, with a 0 after each fifth 1
   in a row (the run going on from the octet before) */
void Hdlc::put_byte(u8 in)
{
	/* no run of five ones before the last bit: the 8 bits as they
	   are (a zero after a fifth 1 that is the last bit) */
	const u8 line = reverse_bits(in);
	const u8 run = ones_table.run[tx_ones_][line];
	if (run != OnesTable::NO_FAST) {
		if (run == 5) {
			queue_bits(tx_, static_cast<u32>(line) << 1, 9);
			tx_ones_ = 0;
		} else {
			queue_bits(tx_, line, 8);
			tx_ones_ = run;
		}
		return;
	}
	for (s16 i = 0; i < 8; i++, in >>= 1) {
		s16 b = in & 1;
		queue_bits(tx_, static_cast<u32>(b), 1);
		if (!b) {
			tx_ones_ = 0;
		} else if (++tx_ones_ == 5) {
			queue_bits(tx_, 0, 1);
			tx_ones_ = 0;
		}
	}
}

/* the next unit: between frames a flag, after which the framer's next
   frame starts (when it has one and may send), with the FCS set for it
   then (set_tx_fcs32(); the framer may change it in next_tx_frame());
   in a frame its next octet, then the FCS (the register's complement,
   its least significant octet first), at which the framer
   hears that the frame is out (the flag after it closes it) */
bool Hdlc::tx_fill()
{
	if (!tx_frame_) {
		queue_bits(tx_, FLAG, 8);
		if (framer_ && tx_on_ &&
		    (tx_frame_ = framer_->next_tx_frame())) {
			tx_frame_->count = 0;
			tx_frame_->fcs = FCS16_INIT;
			tx_frame32_ = tx_fcs32_;
			tx_fcs32_reg_ = FCS32_INIT;
			tx_fcs32_left_ = 0;
			link_->stats().tx_frames++;
		}
		return true;
	}
	if (tx_frame_->count < tx_frame_->size) {
		u8 c = tx_frame_->buf[tx_frame_->count++];
		if (tx_frame32_)
			tx_fcs32_reg_ = fcs32_add(tx_fcs32_reg_, c);
		else
			tx_frame_->fcs = fcs16_add(tx_frame_->fcs, c);
		put_byte(c);
		return true;
	}
	if (tx_frame32_) {
		/* an octet at a time (the queue holds 32 bits): the
		   register's complement, shifted, and the octets put out */
		if (!tx_fcs32_left_) {
			tx_fcs32_reg_ = ~tx_fcs32_reg_;
			tx_fcs32_left_ = 4;
		}
		put_byte(static_cast<u8>(tx_fcs32_reg_));
		tx_fcs32_reg_ >>= 8;
		if (--tx_fcs32_left_)
			return true;
	} else {
		const u16 fcs = static_cast<u16>(~tx_frame_->fcs);
		put_byte(static_cast<u8>(fcs));
		put_byte(static_cast<u8>(fcs >> 8));
	}
	tx_ones_ = 0;
	Frame *f = tx_frame_;
	tx_frame_ = nullptr;
	framer_->tx_complete(f);
	return true;
}

/* one step of the receiver once 18 bits are in: 8 bit positions while
   hunting, else the bits of one octet (8 data bits and the zeros
   removed among them); a flag ends the step, and the frame before it;
   six 1s abort the frame (hunting for the rest of the step); an octet
   past the buffer drops the frame */
void Hdlc::rx_scan()
{
	u8 octet = 0;
	s16 n = 0;              /* data bits, or positions while hunting */

	if (rx_.bit < RX_LOOKAHEAD)
		return;
	/* in a frame, the next 8 bits without a run of five ones before
	   the last one: an octet as they are, unless a flag starts in
	   them.  A flag there starts at their last 0 (the bits after it
	   are its ones), and the run rules out one that starts before
	   their third bit */
	if (!rx_error_ && rx_ones_ < 5) {
		const u8 line = peek_octet(rx_);
		const u8 run = ones_table.run[rx_ones_][line];
		/* (the octet has a 0 then: its last one is 7 - run bits
		   after the first bit) */
		if (run != OnesTable::NO_FAST &&
		    static_cast<u8>(rx_.data >> (rx_.bit - 15 + run)) != FLAG) {
			rx_.bit -= 8;
			rx_ones_ = run;
			octet = reverse_bits(line);
			n = 8;
		}
	}
	while (n < 8) {
		if (!rx_error_ && rx_ones_ == 5) {
			/* the bit after five 1s: an inserted 0, else an
			   abort */
			rx_ones_ = 0;
			if (take_bit(rx_))
				rx_error_ = 1;
			continue;
		}
		if (peek_octet(rx_) == FLAG) {
			rx_.bit -= 8;
			if (!rx_error_)
				frame_end(link_, framer_, rx_frame_, n,
					  rx_fcs32_reg_, rx_fcs_);
			frame_reset(rx_frame_, rx_fcs32_reg_);
			rx_error_ = 0;
			rx_ones_ = 0;
			return;
		}
		s16 b = take_bit(rx_);
		if (!rx_error_) {
			rx_ones_ = b ? rx_ones_ + 1 : 0;
			octet |= static_cast<u8>(b << n);
		}
		n++;
	}
	if (rx_error_)
		return;
	if (rx_frame_.count == rx_frame_.size) {
		link_->logf("hdlc: rx frame overflow.");
		rx_error_ = 1;
		return;
	}
	rx_frame_.buf[rx_frame_.count++] = octet;
	rx_frame_.fcs = fcs16_add(rx_frame_.fcs, octet);
	if (rx_fcs_ & RX_FCS32)
		rx_fcs32_reg_ = fcs32_add(rx_fcs32_reg_, octet);
}

/* the loops of the five framers (MnpAsync's hooks are in mnp.cpp) */
template class BitFramer<Aft>;
template class BitFramer<Async>;
template class BitFramer<Detector>;
template class BitFramer<Hdlc>;
template class BitFramer<MnpAsync>;
template class BitFramer<SyncAccess>;

} // namespace dlink
