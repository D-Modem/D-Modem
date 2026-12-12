/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    rtp_nse.cpp - Cisco's named signaling events (rtp_nse.h)
 *
 */

#include "rtp_nse.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace dmd {
namespace nse {

namespace {

/* the tone's frequency, and the sample rate */
const f64 TONE_HZ = 2100, RATE = 8000;

/* the lowest power of a tone block, for each sample: -43 dBm0 (0 dBm0
   is a sine of 16050 rms on the 16 bit scale of G.711) */
const f64 MIN_POW = 113.0 * 113.0;

/* the part of a block's power that must be at 2100 Hz */
const f64 MIN_PART = 0.7;

/* tone blocks in a row for the tone's start (50 ms) */
const u32 START_BLOCKS = 5;

/* blocks without the tone in a row for its end (30 ms) */
const u32 END_BLOCKS = 3;

/* two tone blocks whose 2100 Hz terms are more than 120 degrees
   apart: a phase reversal (the cosine of the angle between them) */
const f64 REVERSAL_COS = -0.5;

/* 2100 Hz has 21 cycles in a block of 80 samples: one table of the
   cosine and the sine serves each block */
struct Table {
	f64 c[ToneWatch::BLOCK], s[ToneWatch::BLOCK];

	/* the table of TONE_HZ at RATE */
	Table()
	{
		const f64 w = 2 * M_PI * TONE_HZ / RATE;
		for (u32 i = 0; i < ToneWatch::BLOCK; i++) {
			c[i] = std::cos(w * i);
			s[i] = std::sin(w * i);
		}
	}
};

/* the table, made on its first use */
const Table &table()
{
	static const Table t;
	return t;
}

/* the cosine of the angle between (ar, ai) and (br, bi) */
f64 cos_between(f64 ar, f64 ai, f64 br, f64 bi)
{
	f64 m = std::sqrt((ar * ar + ai * ai) * (br * br + bi * bi));
	return m > 0 ? (ar * br + ai * bi) / m : 1;
}

} // namespace

/* the bit of event e in a set, 0 if e is not 192, 193 or 194 */
u8 bit(u8 e)
{
	return e >= UPSPEED && e <= VOICE ?
		static_cast<u8>(1u << (e - UPSPEED)) : 0;
}

/* the events 192 to 194 in an a=fmtp value, as a set; ALL if v is
   empty */
u8 fmtp_events(const std::string &v)
{
	u8 set = 0;
	size_t at = 0;

	if (v.find_first_not_of(" \t") == std::string::npos)
		return ALL;
	while (at < v.size()) {
		size_t end = v.find(',', at);
		if (end == std::string::npos)
			end = v.size();
		std::string item = v.substr(at, end - at);
		at = end + 1;
		const char *p = item.c_str();
		char *q;
		long lo = std::strtol(p, &q, 10);
		if (q == p)
			continue;
		long hi = lo;
		if (*q == '-') {
			p = q + 1;
			hi = std::strtol(p, &q, 10);
			if (q == p)
				continue;
		}
		for (long e = std::max(lo, 192L); e <= std::min(hi, 194L);
		     e++)
			set |= bit(static_cast<u8>(e));
	}
	return set;
}

/* the a=fmtp value of a set, "" if it is empty */
std::string fmtp(u8 set)
{
	set &= ALL;
	if (set == ALL)
		return "192-194";
	std::string v;
	for (u8 e = UPSPEED; e <= VOICE; e++) {
		if (!(set & bit(e)))
			continue;
		if (!v.empty())
			v += ",";
		v += std::to_string(e);
	}
	return v;
}

/* the payload of NSE e into p (4 octets) */
void encode(u8 e, u8 *p)
{
	p[0] = e;
	p[1] = p[2] = p[3] = 0;
}

/* a short name of event e, for the log */
const char *name(u8 e)
{
	switch (e) {
	case UPSPEED:
		return "up-speed to modem passthrough";
	case EC_OFF:
		return "echo canceller off";
	case VOICE:
		return "back to voice";
	case 200:
	case 201:
		return "T.38";
	default:
		return "unknown";
	}
}

/* a new call, or back to voice: nothing found */
void ToneWatch::reset()
{
	*this = ToneWatch();
}

/* n samples of x: the events found in them, as a set */
u8 ToneWatch::feed(const s16 *x, size_t n)
{
	const Table &t = table();
	u8 found = 0;

	for (size_t i = 0; i < n; i++) {
		f64 v = x[i];
		re_ += v * t.c[k_];
		im_ -= v * t.s[k_];
		pow_ += v * v;
		if (++k_ == BLOCK)
			found |= block();
	}
	return found;
}

/* the block that is full: the events found in it, as a set */
u8 ToneWatch::block()
{
	u8 found = 0;
	f64 part = pow_ > 0 ?
		2 * (re_ * re_ + im_ * im_) / (BLOCK * pow_) : 0;
	bool tone = pow_ / BLOCK >= MIN_POW && part >= MIN_PART;

	if (tone) {
		run_++;
		gap_ = 0;
		if (!on_ && run_ >= START_BLOCKS)
			on_ = true;
		if (on_ && !told_on_) {
			told_on_ = true;
			found |= bit(UPSPEED);
		}
		/* a reversal at the edge of a block: against the block
		   before; inside a block (that one is not a tone block):
		   against the block before that */
		bool rev = (tone_[0] &&
			    cos_between(re_, im_, pre_[0], pim_[0]) <
			    REVERSAL_COS) ||
			(!tone_[0] && tone_[1] &&
			 cos_between(re_, im_, pre_[1], pim_[1]) <
			 REVERSAL_COS);
		if (rev && on_ && !told_rev_) {
			told_rev_ = true;
			found |= bit(EC_OFF);
		}
	} else {
		run_ = 0;
		if (on_ && ++gap_ >= END_BLOCKS)
			on_ = false;
	}
	tone_[1] = tone_[0];
	pre_[1] = pre_[0];
	pim_[1] = pim_[0];
	tone_[0] = tone;
	pre_[0] = re_;
	pim_[0] = im_;
	re_ = im_ = pow_ = 0;
	k_ = 0;
	return found;
}

/* the far end's NSE packet: its event if it is a new one, else 0;
   *reply the event to send back, or 0 */
u8 Session::packet(const u8 *p, size_t n, u32 ts, u8 *reply)
{
	*reply = 0;
	if (n < 4)
		return 0;
	/* (its copies have the same timestamp) */
	if (seen_ && ts == ts_ && p[0] == ev_)
		return 0;
	seen_ = true;
	ts_ = ts;
	ev_ = p[0];
	if (ev_ == VOICE) {
		voice();
	} else if (bit(ev_) && (agreed_ & bit(ev_)) &&
		   !(sent_ & bit(ev_))) {
		/* the other end sends 192 and 193 back */
		sent_ |= bit(ev_);
		*reply = ev_;
	}
	return ev_;
}

/* our modem's tone found event e: true if we send it now */
bool Session::ours(u8 e)
{
	if (!(agreed_ & bit(e)) || (sent_ & bit(e)))
		return false;
	sent_ |= bit(e);
	return true;
}

/* a new call: nothing sent, nothing seen */
void Session::reset()
{
	sent_ = 0;
	seen_ = false;
	ts_ = 0;
	ev_ = 0;
}

/* back to voice: up-speed can come again */
void Session::voice()
{
	sent_ = 0;
}

} // namespace nse
} // namespace dmd
