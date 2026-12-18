/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    playout.h - dmodem-ari's playout of the line's RTP packets by their
 *                RTP timestamps (issue #309)
 *
 *    The modem must get the line's samples in their correct time
 *    positions.  The network can lose packets, and it can change their
 *    order.  This class puts each packet in its position by its RTP
 *    timestamp:
 *
 *    - A packet for the next expected time goes to the modem.
 *    - A packet from after a gap stays here for a short time (HOLD_US,
 *      one time for each gap).  The missing packets often arrive in this
 *      time.
 *    - After the hold, each missing position goes to the modem as
 *      silence.  Thus the modem's timeline does not slip.
 *    - A packet for a time that was already played (late, or a repeat) is
 *      dropped.
 *    - If no packet comes for IDLE_US, the line has a gap.  The modem
 *      gets silence by the clock, one frame each frame time, and the
 *      timeline moves forward through the gap.  The silence stays
 *      GAP_LAG_US behind the clock.  Thus the first packet after the gap
 *      is still in time, and the timeline does not slip.
 *    - A new SSRC, a large jump or a run of late packets starts the
 *      timeline again from the next packet.  A late packet after a gap
 *      starts it again at once (the far end's clock stopped in the gap).
 *
 *    The class has no socket and no clock.  The caller gives the time to
 *    each call.  Thus a test can run it against a virtual line.
 *
 */
#ifndef DMODEM_ARI_PLAYOUT_H
#define DMODEM_ARI_PLAYOUT_H

#include <cstddef>

#include "dm_types.h"

namespace ari {

class Playout {
public:
	/* The largest packet, in samples (200 ms). */
	static constexpr s16 MAX_SAMPLES = 1600;
	/* The number of packets that can wait after a gap. */
	static constexpr s16 SLOTS = 8;
	/* The time that a gap can wait for its missing packets, in
	   microseconds. */
	static constexpr s64 HOLD_US = 15000;
	/* The largest gap that gets a hold, in packets.  A longer gap gets
	   silence at once. */
	static constexpr s16 HOLD_PACKETS = 4;
	/* A larger jump in time (in samples, 1 s) starts the timeline
	   again. */
	static constexpr s32 JUMP = 8000;
	/* This number of late packets in a sequence starts the timeline
	   again (the far end has a constant new delay). */
	static constexpr s16 LATE_RUN = 3;
	/* No block for this time (microseconds) is a gap on the line. */
	static constexpr s64 IDLE_US = 200000;
	/* In a gap, the silence stays this time (microseconds) behind the
	   clock.  A packet after the gap with less jitter than this is
	   still in time. */
	static constexpr s64 GAP_LAG_US = 60000;

	/* The counts of one call, for its log. */
	struct Stats {
		u32 packets = 0;        /* packets that came */
		u32 lost = 0;           /* packet positions played as
					   silence */
		u32 late = 0;           /* packets dropped: late or a
					   repeat */
		u32 reordered = 0;      /* packets that came after a later
					   packet, in time to play */
		u32 restarts = 0;       /* timeline restarts */
		u32 gaps = 0;           /* gaps of IDLE_US or more without a
					   packet */
	};

	/* Set the octet that is silence in the call's law (0xff for u-law,
	   0xd5 for A-law). */
	explicit Playout(u8 silence = 0xff) : silence_(silence) {}

	/* Change the octet that is silence (see the constructor). */
	void silence(u8 s) { silence_ = s; }

	/* Put a packet of n octets (samples) with timestamp ts from source
	   ssrc into the playout. */
	void put(u32 ssrc, u32 ts, const u8 *p, s16 n);

	/* Get the next block of samples into out (max octets) at the time
	   now.  Return the number of samples.  In a gap, the block is
	   silence by the clock.  Return 0 if the next block is not ready.
	   Then *wait is the time to wait for more packets (microseconds,
	   more than 0). */
	s16 take(u8 *out, s16 max, s64 now, s64 *wait);

	/* The counts of the call. */
	const Stats &stats() const { return stats_; }

private:
	struct Slot {
		bool used = false;
		u32 ts = 0;
		s16 n = 0;
		u8 data[MAX_SAMPLES];
	};

	u8 silence_;
	bool started_ = false;  /* the timeline has a start */
	u32 ssrc_ = 0;
	u32 next_ = 0;          /* the timestamp of the next sample to
				   play */
	s16 frame_ = 160;       /* the size of the last packet */
	s16 late_run_ = 0;
	bool holding_ = false;  /* a gap waits until hold_end_ */
	s64 hold_end_ = 0;
	bool gap_seen_ = false; /* the current gap had its hold */
	bool idle_ = false;     /* the line has a gap: silence by the
				   clock */
	s64 due_ = -1;          /* the time of the next gap silence block
				   (-1: not set yet) */
	Stats stats_;
	Slot slots_[SLOTS];

	/* Start the timeline again at timestamp ts from source ssrc.  Drop
	   all waiting packets. */
	void restart(u32 ssrc, u32 ts);
	/* Return the waiting slot with the earliest timestamp, or nullptr
	   if no packet waits. */
	Slot *earliest();
	/* Return the number of slots in use. */
	s16 used() const;
	/* Record that a block of the timeline was played at the time now:
	   a gap starts IDLE_US after it. */
	void played(s64 now);
	/* Get a silence block into out if a gap block is due at the time
	   now.  Move the timeline forward with it.  Return the number of
	   samples, or 0 and the time to wait in *wait. */
	s16 gap(u8 *out, s16 max, s64 now, s64 *wait);
};

} /* namespace ari */

#endif
