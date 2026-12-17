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
 *    - A new SSRC, a large jump, a run of late packets or an idle line
 *      starts the timeline again from the next packet.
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
	   now.  Return the number of samples.  Return 0 if the next block
	   is not ready.  Then *wait is the time to wait for more packets
	   (microseconds), or -1 if no packet is waiting here. */
	s16 take(u8 *out, s16 max, s64 now, s64 *wait);

	/* Tell the playout that the line was idle and the modem got
	   silence.  The next packet starts the timeline again. */
	void idle() { restart_ = true; }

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
	bool restart_ = false;  /* start again with the next packet */
	u32 ssrc_ = 0;
	u32 next_ = 0;          /* the timestamp of the next sample to
				   play */
	s16 frame_ = 160;       /* the size of the last packet */
	s16 late_run_ = 0;
	bool holding_ = false;  /* a gap waits until hold_end_ */
	s64 hold_end_ = 0;
	bool gap_seen_ = false; /* the current gap had its hold */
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
};

} /* namespace ari */

#endif
