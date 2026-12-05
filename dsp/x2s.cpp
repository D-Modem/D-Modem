/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    x2s.cpp - symmetric x2 on the line's octets (x2s.h).  The rules are
 *              those of the I-modem's DSP (Ie030002), read from its code
 *              and from its calls in courier-emu: section numbers are
 *              those of docs/dsp/x2-symmetric-details.md.
 *
 */
#include "x2s.h"

namespace dsp {

/* the rate (section 7.3): the originating end, and an answering end
   whose peer is D-Modem, go by the merged map; an answering end whose
   peer is an I-modem by its own map, which is what that I-modem goes by
   (it has only our first frame).  64000 needs mask bit 6, 56000 bit 0 */
s32 x2s_rate(s16 orig, s16 dm_peer, u16 own, u16 merged, u16 mask)
{
	u16 m = orig || dm_peer ? merged : own;
	if (!m && (mask & 0x40))
		return 64000;
	if (mask & 0x01)
		return 56000;
	return 0;
}

/* one octet into the CRC of X.25 (bits reversed: 8408), as the
   I-modem's e3db / e52a */
u16 x2s_crc(u16 crc, u16 octet)
{
	crc ^= octet & 0xff;
	for (s16 i = 0; i < 8; i++)
		crc = crc & 1 ? static_cast<u16>((crc >> 1) ^ 0x8408) :
			static_cast<u16>(crc >> 1);
	return crc;
}

/* bit 0 to bit 7, bit 7 to bit 0 (the I-modem's eb55) */
unsigned char x2s_reverse(unsigned char c)
{
	unsigned char r = 0;
	for (s16 i = 0; i < 8; i++)
		if (c & (1 << i))
			r = static_cast<unsigned char>(r | (0x80 >> i));
	return r;
}

/* the answering end sends the source at once; the originating end the
   idle octet until it has the answering end's source.  The receivers of
   both look for the run */
void X2Sym::init(s16 orig_)
{
	orig = orig_;
	dm_mark = 0x03;
	imodem = 0;
	tx_state = orig ? X2ST_IDLE : X2ST_SOURCE;
	tn = 0;
	sent = 0;
	map = own_map = 0;
	mask = X2S_MASK0;
	crc = 0xffff;
	fcs = 0;
	merged = dm_peer = 0;
	rate = 0;
	width = 8;
	wmask = 0xff;
	scr = 1;
	thist = rhist = 0;
	connected = 0;
	last_rx = 0;
	same = 0;
	k = 0;
	rx_restart();
}

/* section 5.2: the map 0, the phase 4, the count 0 */
void X2Sym::rx_restart()
{
	rx_state = X2SR_RUN;
	map = 0;
	phase = 4;
	count = 0;
}

/* the phase on by one (modulo 6), before each octet of the source is
   examined; err sets its bit of the map (an error in bit 0) */
void X2Sym::rx_phase(s16 err)
{
	phase = static_cast<s16>((phase + 1) % 6);
	if (err)
		map = static_cast<u16>(map | (1 << phase));
}

/* section 6.1 and 6.2: ff 81 81 w0..w4 and the complement of the CRC
   in 4 nibbles, the least significant first */
void X2Sym::make_frame()
{
	u16 c = 0xffff;
	unsigned char f[5];
	f[0] = 0x01;
	f[1] = static_cast<unsigned char>(dm_mark);
	f[2] = static_cast<unsigned char>(((map << 1) & 0x7e) | 1);
	f[3] = 1;
	if (!map)
		f[3] |= 0x02 | 0x08;
	if (map & mask & 0x40)
		f[3] |= 0x04;
	f[4] = static_cast<unsigned char>(((mask << 1) & 0x7e) | 1);
	frame[0] = 0xff;
	frame[1] = frame[2] = 0x81;
	for (s16 i = 0; i < 5; i++) {
		frame[3 + i] = f[i];
		c = x2s_crc(c, f[i]);
	}
	c = static_cast<u16>(~c);
	for (s16 i = 0; i < 4; i++)
		frame[8 + i] = static_cast<unsigned char>(
			(((c >> (4 * i)) & 15) << 1) | 1);
}

/* section 6.4 with the received w0 to w4: the maps together, the masks
   together, and the rate (7.3).  Our scrambler follows the rate */
s16 X2Sym::merge()
{
	u16 peer = static_cast<u16>(((w[2] >> 1) & 0x3f) |
				    ((w[3] & 0x04) << 4));
	u16 pmask = static_cast<u16>(((w[4] >> 1) & 0x3f) |
				     ((w[3] & 0x02) << 5));
	u16 own_mask = mask;
	own_map = map;
	map = static_cast<u16>(map | peer);
	mask = static_cast<u16>(mask & (0xff80 | pmask));
	dm_peer = (w[1] & 0x02) != 0;
	merged = 1;
	if (imodem)
		/* (test) section 7.2: mask bit 6, then bit 0; the scrambler
		   as the frame's bit 3 says */
		rate = mask & 0x40 ? 64000 : mask & 0x01 ? 56000 : 0;
	else if (orig || dm_peer)
		rate = x2s_rate(orig, dm_peer, own_map, map, mask);
	else
		/* an I-modem originating end: its bit 6 of the mask is from
		   our first frame, so ours is from before the merge too */
		rate = x2s_rate(orig, dm_peer, own_map, map,
				static_cast<u16>((mask & ~0x40) |
						 (own_mask & 0x40)));
	if (!rate)
		return -1;
	width = rate == 64000 ? 8 : 7;
	wmask = rate == 64000 ? 0xff : 0x7f;
	scr = imodem ? (w[3] & 0x08) != 0 : rate == 64000;
	return 0;
}

/* CONNECT the first time both directions are in data mode */
s16 X2Sym::check_connect()
{
	if (!connected && data()) {
		connected = 1;
		return X2S_CONNECT;
	}
	return X2S_NONE;
}

/* section 8.1: width bits of the link, scrambled (GPC) if enabled,
   then the octet's bits reversed */
unsigned char X2Sym::tx_data()
{
	unsigned char b[8];
	u16 word = 0;
	link.get(b, width);
	for (s16 i = 0; i < width; i++) {
		u32 bit = b[i] & 1;
		if (scr) {
			bit ^= ((thist >> 17) ^ (thist >> 22)) & 1;
			thist = (thist << 1) | bit;
		}
		word = static_cast<u16>(word | bit << i);
	}
	return x2s_reverse(static_cast<unsigned char>(word & wmask));
}

/* section 8.2: the inverse of tx_data(), the bits to the link */
void X2Sym::rx_data(unsigned char c)
{
	unsigned char b[8];
	u16 word = static_cast<u16>(x2s_reverse(c) & wmask);
	for (s16 i = 0; i < width; i++) {
		u32 bit = (word >> i) & 1;
		if (scr) {
			u32 in = bit;
			bit ^= ((rhist >> 17) ^ (rhist >> 22)) & 1;
			rhist = (rhist << 1) | in;
		}
		b[i] = static_cast<unsigned char>(bit);
	}
	link.put(b, width);
}

/* the next octet: the idle octet, the source (section 4.1), the frame,
   the end sequence or data; *ev X2S_CONNECT the first time both ways
   are in data mode, X2S_FAIL past the start-up's limit */
unsigned char X2Sym::tx(s16 *ev)
{
	unsigned char c = 0xff;
	*ev = X2S_NONE;
	if (tx_state != X2ST_DATA && ++sent > X2S_LIMIT) {
		*ev = X2S_FAIL;
		return c;
	}
	switch (tx_state) {
	case X2ST_IDLE:
		break;
	case X2ST_SOURCE:
		if (tn < X2S_RUN_N)
			c = 0x7e;
		else if (tn < X2S_RUN_N + 7)
			c = 0x00;
		else {
			s32 i = tn - X2S_RUN_N - 7;
			c = static_cast<unsigned char>(i & 1 ? 0xff - i / 2 :
						       i / 2);
		}
		if (++tn == X2S_SOURCE_N)
			tn = 0;
		break;
	case X2ST_FRAME:
		/* the map and the mask as they are at each new frame */
		if (!tn)
			make_frame();
		c = frame[tn];
		tn = (tn + 1) % X2S_FRAME_N;
		break;
	case X2ST_END:
		c = tn ? 0x81 : 0xff;
		if (++tn == 5) {
			/* our data from the next octet, the scrambler's
			   history from 0 */
			tx_state = X2ST_DATA;
			thist = 0;
			*ev = check_connect();
		}
		break;
	case X2ST_DATA:
		c = tx_data();
		break;
	}
	return c;
}

/* an octet received: the source's receiver (section 5.1), the frame's
   (6.3), the end sequence's (6.6), or data */
s16 X2Sym::rx(unsigned char c)
{
	switch (rx_state) {
	case X2SR_RUN:
		rx_phase(c == 0x7f);
		if (c != 0x7e && c != 0x7f) {
			rx_restart();
			break;
		}
		if (++count == 7) {
			rx_state = X2SR_ZERO;
			count = 0;
		}
		break;
	case X2SR_ZERO:
		if (c <= 0x03) {
			rx_phase(c & 1);
			if (c & 2)
				map |= 0x40;
		} else if (c == 0x7e || c == 0x7f) {
			/* the run again: the zeros from 0 */
			rx_phase(c == 0x7f);
			map &= static_cast<u16>(~0x40);
			count = 0;
			break;
		} else {
			rx_restart();
			break;
		}
		if (++count == 7) {
			rx_state = X2SR_PAIR1;
			k = 0;
		}
		break;
	case X2SR_PAIR1:
		rx_phase(0);
		if (c == k)
			;
		else if ((c | 1) == (k | 1))
			map = static_cast<u16>(map | (1 << phase));
		else if (k == 0 && c == 0x02)
			map |= 0x40;
		else {
			rx_restart();
			break;
		}
		rx_state = X2SR_PAIR2;
		break;
	case X2SR_PAIR2: {
		unsigned char e = static_cast<unsigned char>(0xff - k);
		rx_phase(0);
		if (c != e && (c | 1) == (e | 1))
			map = static_cast<u16>(map | (1 << phase));
		else if (c != e) {
			rx_restart();
			break;
		}
		if (++k < 128) {
			rx_state = X2SR_PAIR1;
			break;
		}
		/* the peer's source is complete (section 4.2) */
		rx_state = X2SR_FSTART;
		count = 0;
		if (orig) {
			tx_state = X2ST_SOURCE;
			tn = 0;
		} else {
			tx_state = X2ST_FRAME;
			tn = 0;
		}
		break;
	}
	case X2SR_FSTART:
		if ((c | 1) != 0x81) {
			count = 0;
			break;
		}
		if (++count == 2) {
			rx_state = X2SR_FWORD;
			count = 0;
			crc = 0xffff;
		}
		break;
	case X2SR_FWORD:
		w[count] = c;
		crc = x2s_crc(crc, c);
		if (++count == 5) {
			rx_state = X2SR_FCRC;
			count = 0;
			fcs = 0;
		}
		break;
	case X2SR_FCRC:
		fcs = static_cast<u16>((fcs >> 4) | ((c >> 1) & 15) << 12);
		if (++count < 4)
			break;
		crc = x2s_crc(crc, fcs & 0xff);
		crc = x2s_crc(crc, fcs >> 8);
		count = 0;
		if (crc != 0xf0b8) {
			rx_state = X2SR_FSTART;
			break;
		}
		if (merge())
			return X2S_FAIL;
		/* section 6.4, step 5 */
		rx_state = X2SR_END;
		tx_state = orig ? X2ST_FRAME : X2ST_END;
		tn = 0;
		break;
	case X2SR_END:
		if ((c | 1) != 0x81) {
			count = 0;
			break;
		}
		if (++count < 4)
			break;
		rx_state = X2SR_DATA;
		rhist = 0;
		same = 0;
		/* the originating end: the end sequence from the next
		   octet, then data */
		if (orig) {
			tx_state = X2ST_END;
			tn = 0;
		}
		return check_connect();
	case X2SR_DATA:
		rx_data(c);
		/* at 64000 bit/s (scrambled) the same octet for 1 s: the
		   peer has gone */
		same = c == last_rx ? same + 1 : 0;
		last_rx = c;
		if (scr && same >= X2S_SAME_MAX)
			return X2S_FAIL;
		break;
	}
	return X2S_NONE;
}

} // namespace dsp
