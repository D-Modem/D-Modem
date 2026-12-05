/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    x2s.h - symmetric x2 (USRobotics' x2 between two digital modems,
 *            the I-modem's "symetric mode"), on the line's G.711 octets:
 *            the start-up after INFO0 (the source, the capability frame,
 *            the end sequence), the rate (64000 or 56000 bit/s both
 *            ways) and the data mode.  The V.34 pump (dp_v34.cpp) runs
 *            it in the state X2S_RUN.  See docs/dsp/x2-symmetric-details.md.
 *
 */
#ifndef X2S_H
#define X2S_H

#include "dm_types.h"
#include "dsp.h"

namespace dsp {

/* events of X2Sym::rx() and X2Sym::tx() */
enum {
	X2S_NONE,
	X2S_CONNECT,            /* data mode both ways */
	X2S_FAIL,               /* no data mode in time, no rate, or the
				   peer has gone */
};

/* the source's run, in octets (section 4.1) */
#define X2S_RUN_N       1747
/* and its whole length */
#define X2S_SOURCE_N    (X2S_RUN_N + 7 + 256)
/* the frame's octets (section 6.1) */
#define X2S_FRAME_N     12
/* the start-up's limit, in octets sent (4 s; section 10.3): some
   four times what a start-up takes on a line with 0.5 s of delay */
#define X2S_LIMIT       32000
/* the answering end: no source from the caller in this many octets
   sent (3 s): V.34 (section 10.3) */
#define X2S_NO_PEER     24000
/* the same octet received this long at 64000 bit/s: the peer has gone
   (1 s) */
#define X2S_SAME_MAX    8000
/* the mask at the start: 64000 (bit 6) and 56000 (bit 0) */
#define X2S_MASK0       0x41

/* the receiver's states (section 5.1, 6.3, 6.6) */
enum x2s_rx {
	X2SR_RUN,               /* 7 of 7e / 7f */
	X2SR_ZERO,              /* 7 of 00 to 03 */
	X2SR_PAIR1,             /* k */
	X2SR_PAIR2,             /* ff - k */
	X2SR_FSTART,            /* 2 of 80 / 81 */
	X2SR_FWORD,             /* w0 to w4 */
	X2SR_FCRC,              /* 4 nibbles of the check value */
	X2SR_END,               /* 4 of 80 / 81 */
	X2SR_DATA,
};

/* the transmitter's states (section 4.2, 6.1, 6.6) */
enum x2s_tx {
	X2ST_IDLE,              /* ff (the originating end, at first) */
	X2ST_SOURCE,
	X2ST_FRAME,
	X2ST_END,               /* ff 81 81 81 81 */
	X2ST_DATA,
};

/* the rate (section 7.3) for these values after the merge; returns
   64000, 56000, or 0 for none.  orig: we are the originating end;
   dm_peer: the peer's w1 has D-Modem's mark; own: our receiver's map;
   merged: the map after the merge; mask: the mask after it */
s32 x2s_rate(s16 orig, s16 dm_peer, u16 own, u16 merged, u16 mask);

/* the CRC of X.25 (8408 reversed, no final complement) of one octet */
u16 x2s_crc(u16 crc, u16 octet);

/* reverses the 8 bits of an octet */
unsigned char x2s_reverse(unsigned char c);

struct X2Sym {
	s16 orig;               /* we are the originating end */
	CoreBits link;          /* the data */
	s16 dm_mark;            /* our w1: 03 (D-Modem), test: 01 */
	s16 imodem;             /* test: the I-modem's rate rule (7.2) and
				   its w1, a model of the I-modem */

	/* the transmitter */
	enum x2s_tx tx_state;
	s32 tn;                 /* octets of the source or the frame */
	unsigned char frame[X2S_FRAME_N];
	s32 sent;               /* octets since the start */

	/* the receiver */
	enum x2s_rx rx_state;
	s16 phase;              /* 0 to 5 (section 5.3) */
	s16 count;
	s16 k;                  /* the pair */
	u16 map;                /* our map, then the merged map */
	u16 own_map;            /* ours at the merge */
	u16 mask;
	u16 crc;                /* the frame's check value as it comes */
	unsigned char w[5];     /* w0 to w4 */
	u16 fcs;                /* the 4 nibbles */
	s16 merged;             /* a good frame came */
	s16 dm_peer;            /* with D-Modem's mark */

	/* the rate and the data mode */
	s32 rate;               /* 64000 or 56000 (0: not yet) */
	s16 width;              /* 8 or 7 */
	unsigned char wmask;    /* ff or 7f */
	s16 scr;                /* the scrambler enabled */
	u32 thist, rhist;       /* the GPC histories, s[n-1] in bit 0 */
	s16 connected;
	unsigned char last_rx;
	s32 same;               /* how many in a row (in data mode) */

	/* to the start: orig_ for the originating end (it sends the idle
	   octet), else the answering end (it sends the source at once) */
	void init(s16 orig_);
	/* the next octet to send, *ev an event (X2S_*) */
	unsigned char tx(s16 *ev);
	/* an octet received; returns an event (X2S_*) */
	s16 rx(unsigned char c);
	/* the receiver has the run and the zeros (the originating end then
	   stops tone B: 7 of 7e alone can be a quiet line) */
	bool synced() const { return rx_state >= X2SR_PAIR1; }
	/* the data mode both ways */
	bool data() const
	{
		return tx_state == X2ST_DATA && rx_state == X2SR_DATA;
	}

	/* the octets of our frame, with the map and the mask now */
	void make_frame();
	/* the frame received (section 6.4): returns 0, or -1 for no rate */
	s16 merge();
	/* the start of the run state again (section 5.2) */
	void rx_restart();
	/* the next phase: and the map's bit for it, if err */
	void rx_phase(s16 err);
	/* the data mode's transmitter: one octet */
	unsigned char tx_data();
	/* and its receiver */
	void rx_data(unsigned char c);
	/* CONNECT when both directions are in data mode */
	s16 check_connect();
};

} // namespace dsp

#endif
