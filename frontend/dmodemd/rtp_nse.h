/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    rtp_nse.h - Cisco's named signaling events (NSE, X-NSE/8000): the
 *                events that a Cisco IOS gateway uses to change a call
 *                from voice to modem or fax passthrough
 *
 *    An NSE packet has the layout of an RFC 4733 event packet (four
 *    octets: the event, the E bit and the volume, a 16 bit duration).
 *    A gateway sends each NSE three times, 20 ms apart, with the same
 *    timestamp.  The events:
 *
 *      192  up-speed: a 2100 Hz answer tone (ANS, ANSam or a fax CED)
 *           started.  The end that hears the tone sends it, and the
 *           other end sends 192 back.
 *      193  echo canceller off: the 2100 Hz tone has phase reversals
 *           (ANSam, /ANS).  The other end sends 193 back.
 *      194  back to voice.
 *
 *    ToneWatch finds the 2100 Hz tone and its phase reversals in the
 *    audio that our modem sends.  Session keeps the NSE state of one
 *    call: which events the far end agreed in SDP, which events we
 *    sent, and which events to send back.
 */
#ifndef DMODEMD_RTP_NSE_H
#define DMODEMD_RTP_NSE_H

#include <cstddef>
#include <string>

#include "dm_types.h"

namespace dmd {
namespace nse {

/* the events */
const u8 UPSPEED = 192;         /* 2100 Hz tone: to passthrough */
const u8 EC_OFF = 193;          /* phase reversals: echo canceller off */
const u8 VOICE = 194;           /* back to voice */

/* the events as a set: bit 0 for 192, bit 1 for 193, bit 2 for 194 */
const u8 ALL = 7;

/* the bit of event e in a set, 0 if e is not 192, 193 or 194 */
u8 bit(u8 e);

/* the events of an a=fmtp value ("192-194", "192,193", "192-195,200")
   that are 192, 193 or 194, as a set; ALL if v is empty (no a=fmtp) */
u8 fmtp_events(const std::string &v);

/* the a=fmtp value of a set ("192-194", "192,194"), "" if it is empty */
std::string fmtp(u8 set);

/* the payload of NSE e into p (4 octets): the event, then zeros, the
   same as the packets of a Cisco gateway */
void encode(u8 e, u8 *p);

/* a short name of event e, for the log */
const char *name(u8 e);

/* finds our modem's 2100 Hz answer tone, and its phase reversals, in
   the audio at 8000 Hz, in blocks of 10 ms */
class ToneWatch {
public:
	/* n samples of x: the events found in them, as a set (UPSPEED's
	   bit when the tone has been there for 50 ms, EC_OFF's bit at its
	   first phase reversal; each one at most once until reset()), 0
	   if none */
	u8 feed(const s16 *x, size_t n);
	/* the tone is there now */
	bool on() const { return on_; }
	/* a new call, or back to voice: nothing found */
	void reset();

	static const u32 BLOCK = 80;            /* 10 ms */

private:
	/* the block that is full: the events found in it, as a set */
	u8 block();

	f64 re_ = 0, im_ = 0, pow_ = 0;         /* the block so far */
	u32 k_ = 0;                             /* its samples */
	/* the last two blocks: tone or not, and their 2100 Hz terms */
	bool tone_[2] = { false, false };
	f64 pre_[2] = { 0, 0 }, pim_[2] = { 0, 0 };
	u32 run_ = 0;                           /* tone blocks in a row */
	u32 gap_ = 0;                           /* not tone in a row */
	bool on_ = false;
	bool told_on_ = false, told_rev_ = false;
};

/* the NSE state of one call */
class Session {
public:
	/* the events that the far end agreed (a set, 0: no NSE) */
	void agreed(u8 set) { agreed_ = set; }
	/* the events that the far end agreed */
	u8 agreed() const { return agreed_; }

	/* the far end's NSE packet (payload p, n octets, at timestamp
	   ts).  Returns its event when it is a new one (to tell), else
	   0 (a copy, or too short).  *reply is the event to send back,
	   or 0 */
	u8 packet(const u8 *p, size_t n, u32 ts, u8 *reply);

	/* our modem's tone found event e (ToneWatch): true if we send
	   it now (it is agreed and we did not send it yet) */
	bool ours(u8 e);

	/* a new call: nothing sent, nothing seen */
	void reset();

	/* back to voice (194 in or out): up-speed can come again */
	void voice();

private:
	u8 agreed_ = 0;
	u8 sent_ = 0;                   /* the events we sent */
	bool seen_ = false;             /* the last event in: */
	u32 ts_ = 0;
	u8 ev_ = 0;
};

} // namespace nse
} // namespace dmd

#endif
