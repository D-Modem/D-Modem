/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    playout.cpp - dmodem-ari's playout of the line's RTP packets by
 *                  their RTP timestamps (see playout.h)
 *
 */
#include "playout.h"

#include <algorithm>
#include <cstring>

namespace ari {

/* Start the timeline again at timestamp ts from source ssrc.  Drop all
   waiting packets. */
void Playout::restart(u32 ssrc, u32 ts)
{
	if (started_)
		stats_.restarts++;
	for (Slot &s : slots_)
		s.used = false;
	started_ = true;
	ssrc_ = ssrc;
	next_ = ts;
	late_run_ = 0;
	holding_ = false;
	gap_seen_ = false;
}

/* Return the waiting slot with the earliest timestamp, or nullptr if no
   packet waits. */
Playout::Slot *Playout::earliest()
{
	Slot *e = nullptr;

	for (Slot &s : slots_)
		if (s.used && (!e || static_cast<s32>(s.ts - e->ts) < 0))
			e = &s;
	return e;
}

/* Return the number of slots in use. */
s16 Playout::used() const
{
	s16 k = 0;

	for (const Slot &s : slots_)
		k += s.used;
	return k;
}

/* Put a packet of n octets with timestamp ts from source ssrc into the
   playout. */
void Playout::put(u32 ssrc, u32 ts, const u8 *p, s16 n)
{
	Slot *free_slot = nullptr;
	bool after_later = false;
	s32 d;

	if (n <= 0 || n > MAX_SAMPLES)
		return;
	stats_.packets++;
	if (!started_ || ssrc != ssrc_)
		restart(ssrc, ts);
	d = static_cast<s32>(ts - next_);
	if (d > JUMP || d < -JUMP) {
		restart(ssrc, ts);
		d = 0;
	}
	if (d + n <= 0) {
		/* Its time was played.  After a gap, the far end's clock
		   stopped in the gap: start again from this packet at once.
		   Else a run of these is a new delay at the far end: then
		   start again from this packet. */
		if (!idle_ && ++late_run_ < LATE_RUN) {
			stats_.late++;
			return;
		}
		restart(ssrc, ts);
	} else {
		late_run_ = 0;
	}
	for (Slot &s : slots_) {
		if (!s.used) {
			if (!free_slot)
				free_slot = &s;
			continue;
		}
		if (s.ts == ts) {
			stats_.late++;  /* a repeat */
			return;
		}
		if (static_cast<s32>(s.ts - ts) > 0)
			after_later = true;
	}
	if (!free_slot)
		return;         /* (take() stops a hold before this) */
	if (after_later)
		stats_.reordered++;
	free_slot->used = true;
	free_slot->ts = ts;
	free_slot->n = n;
	memcpy(free_slot->data, p, static_cast<size_t>(n));
	frame_ = n;
}

/* Get the next block of samples into out at the time now.  Return the
   number of samples, or 0 and the time to wait in *wait. */
s16 Playout::take(u8 *out, s16 max, s64 now, s64 *wait)
{
	*wait = 0;
	if (due_ < 0)
		due_ = now + IDLE_US;
	for (;;) {
		Slot *s = started_ ? earliest() : nullptr;
		if (!s)
			return gap(out, max, now, wait);
		s32 d = static_cast<s32>(s->ts - next_);
		if (d <= 0) {
			/* The packet for the next time (or the part of it
			   that was not played yet) */
			s16 off = static_cast<s16>(-d);
			if (off >= s->n) {
				s->used = false;
				continue;
			}
			s16 n = std::min<s16>(s->n - off, max);
			memcpy(out, s->data + off, static_cast<size_t>(n));
			next_ += static_cast<u32>(n);
			if (off + n >= s->n)
				s->used = false;
			/* The gap, if any, is closed: the next gap gets
			   its own hold. */
			Slot *e = earliest();
			if (!e || static_cast<s32>(e->ts - next_) <= 0) {
				holding_ = false;
				gap_seen_ = false;
			}
			played(now);
			return n;
		}
		/* A gap of d samples before this packet */
		if (!gap_seen_) {
			gap_seen_ = true;
			if (d <= HOLD_PACKETS * static_cast<s32>(frame_)) {
				holding_ = true;
				hold_end_ = now + HOLD_US;
			}
		}
		if (holding_ && now < hold_end_ && used() < SLOTS) {
			*wait = hold_end_ - now;
			return 0;
		}
		holding_ = false;
		/* The hold is over: a missing position as silence */
		s16 n = static_cast<s16>(std::min<s32>(
			d, std::min<s32>(frame_, max)));
		memset(out, silence_, static_cast<size_t>(n));
		next_ += static_cast<u32>(n);
		stats_.lost++;
		played(now);
		return n;
	}
}

/* Record that a block of the timeline was played at the time now. */
void Playout::played(s64 now)
{
	idle_ = false;
	due_ = now + IDLE_US;
}

/* Get a silence block into out if a gap block is due at the time now.
   Return the number of samples, or 0 and the time to wait in *wait. */
s16 Playout::gap(u8 *out, s16 max, s64 now, s64 *wait)
{
	s64 period = static_cast<s64>(frame_) * 125;    /* 8000 Hz */

	if (!idle_ && now >= due_) {
		/* The gap starts.  Its silence starts GAP_LAG_US behind
		   the clock: the first frame was due one period after the
		   last block. */
		idle_ = true;
		due_ += period + GAP_LAG_US - IDLE_US;
		stats_.gaps++;
	}
	if (now < due_) {
		*wait = due_ - now;
		return 0;
	}
	s16 n = std::min(frame_, max);
	memset(out, silence_, static_cast<size_t>(n));
	if (started_) {
		next_ += static_cast<u32>(n);
		stats_.lost++;
	}
	due_ += period;
	return n;
}

} /* namespace ari */
