/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    rtcp.h - RTP's control protocol (RFC 3550 section 6): the reports
 *             that a SIP call's audio sends and gets
 *
 *    Each participant sends a compound RTCP packet about every 5 s
 *    (RFC 3550 6.2 and 6.3): a sender report (SR) if it sent RTP since
 *    its last report, else a receiver report (RR), then an SDES packet
 *    with its CNAME.  The report has one report block for the far
 *    end's source: the fraction and number of its packets lost, the
 *    highest sequence number had, the interarrival jitter, and the
 *    time of the far end's last SR.  At its end, the call sends a BYE.
 *
 *    The receiver's statistics are those of RFC 3550 Appendix A.1
 *    (the sequence numbers), A.3 (the packets lost) and A.8 (the
 *    jitter).  Nothing here sends or reads a socket: the caller does.
 */
#ifndef DMODEMD_RTCP_H
#define DMODEMD_RTCP_H

#include <cstddef>
#include <string>

#include "dm_types.h"

namespace dmd {
namespace rtcp {

/* the packet types (RFC 3550 12.1) */
const u8 SR = 200, RR = 201, SDES = 202, BYE = 203, APP = 204;

/* the RTCP packet types that RTP and RTCP on one port tell apart
   (RFC 5761 4): an RTP packet's second octet is not in this range */
const u8 FIRST_TYPE = 192, LAST_TYPE = 223;

/* the least interval between reports (s), RFC 3550 6.2 */
const u32 MIN_INTERVAL_MS = 5000;

/* the largest compound packet that report() and bye() make */
const size_t MAX_PACKET = 8 + 20 + 24 + 4 + 2 + 255 + 4 + 8;

/* the statistics of the far end's source (RFC 3550 Appendix A) */
class Receiver {
public:
	/* an RTP packet of source ssrc, sequence number seq, timestamp
	   ts, that came at arrival (the time in RTP timestamp units);
	   false if it is not valid yet (a new source on probation, or a
	   jump in its sequence numbers) */
	bool packet(u32 ssrc, u16 seq, u32 ts, u32 arrival);

	/* the far end's SR of source ssrc with NTP time ntp, had at now
	   (microseconds, any clock that does not go back) */
	void sender_report(u32 ssrc, u64 ntp, u64 now_us);

	/* a source has sent a valid packet */
	bool any() const { return have_; }

	/* its SSRC */
	u32 ssrc() const { return ssrc_; }

	/* its report block (24 octets) into p at now (as
	   sender_report()'s); the counts of this interval begin again */
	void block(u8 *p, u64 now_us);

	/* the packets had, and lost (RFC 3550 A.3, can be below 0) */
	u32 received() const { return received_; }
	s32 lost() const;

	/* the interarrival jitter (RTP timestamp units) */
	u32 jitter() const { return jitter_ >> 4; }

	/* the highest sequence number had, with its cycles */
	u32 extended_max() const { return cycles_ + max_seq_; }

private:
	bool started_ = false;          /* a source has been seen */
	bool have_ = false;             /* it is valid */
	u32 ssrc_ = 0;
	u16 max_seq_ = 0;
	u32 cycles_ = 0;
	u32 base_seq_ = 0;
	u32 bad_seq_ = 0;
	u32 probation_ = 0;
	u32 received_ = 0;
	u32 expected_prior_ = 0;
	u32 received_prior_ = 0;
	u32 transit_ = 0;
	bool have_transit_ = false;
	u32 jitter_ = 0;                /* times 16 (RFC 3550 A.8) */
	u32 lsr_ = 0;                   /* the last SR's middle 32 bits */
	u64 lsr_at_us_ = 0;             /* when it came */

	/* the source started over at seq */
	void init_seq(u16 seq);
	/* seq into the statistics: false if it is not valid (A.1) */
	bool update_seq(u16 seq);
};

/* what we sent since the call began */
struct Sender {
	u32 packets = 0;
	u32 octets = 0;                 /* payload octets */
};

/* the compound report of source ssrc into p (room octets): an SR if
   tx is not NULL (with NTP time ntp and RTP timestamp rtp_ts of the
   same moment), else an RR; a report block of rx if it has a source;
   then SDES with cname.  Its length, 0 if it does not fit */
size_t report(u8 *p, size_t room, u32 ssrc, const Sender *tx, u64 ntp,
	      u32 rtp_ts, Receiver *rx, u64 now_us, const std::string &cname);

/* the compound packet of source ssrc's end into p (room octets): an
   empty RR, SDES with cname, and BYE.  Its length, 0 if it does not
   fit */
size_t bye(u8 *p, size_t room, u32 ssrc, const std::string &cname);

/* compound packet p (n octets) is a valid one (RFC 3550 A.2): version
   2, an SR or RR first, the lengths add up to n, padding only on the
   last; each SR of rx's source to rx at now */
bool parse(const u8 *p, size_t n, Receiver *rx, u64 now_us);

/* the wall clock now as an NTP timestamp (seconds since 1900 in the
   high 32 bits, the fraction in the low 32 bits) */
u64 ntp_now();

/* the time to the next report (ms): MIN_INTERVAL_MS times a random
   factor from 0.5 to 1.5, divided by e - 3/2 (RFC 3550 6.3.1); r is a
   random number */
u32 interval_ms(u32 r);

/* a CNAME of 16 characters from 12 random octets (RFC 7022: the base64
   of a random 96-bit number, for each call) */
std::string cname(const u8 rnd[12]);

} // namespace rtcp
} // namespace dmd

#endif
