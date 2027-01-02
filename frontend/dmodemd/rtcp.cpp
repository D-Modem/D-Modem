/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    rtcp.cpp - RTP's control protocol: the reports (rtcp.h)
 *
 */

#include "rtcp.h"

#include <cstring>
#include <ctime>

namespace dmd {
namespace rtcp {

namespace {

const u32 SEQ_MOD = 1u << 16;
const u16 MAX_DROPOUT = 3000;
const u16 MAX_MISORDER = 100;
const u32 MIN_SEQUENTIAL = 2;

/* the SDES item CNAME (RFC 3550 6.5) */
const u8 SDES_CNAME = 1;

/* x into p, big-endian, 32 bits */
void put32(u8 *p, u32 x)
{
	p[0] = static_cast<u8>(x >> 24);
	p[1] = static_cast<u8>(x >> 16);
	p[2] = static_cast<u8>(x >> 8);
	p[3] = static_cast<u8>(x);
}

/* the 32 bits at p, big-endian */
u32 get32(const u8 *p)
{
	return static_cast<u32>(p[0]) << 24 | static_cast<u32>(p[1]) << 16 |
	       static_cast<u32>(p[2]) << 8 | p[3];
}

/* an RTCP header into p: count (5 bits), packet type pt, the packet's
   length n in octets (a multiple of 4) */
void header(u8 *p, u8 count, u8 pt, size_t n)
{
	u16 words = static_cast<u16>(n / 4 - 1);

	p[0] = static_cast<u8>(0x80 | (count & 0x1f));
	p[1] = pt;
	p[2] = static_cast<u8>(words >> 8);
	p[3] = static_cast<u8>(words);
}

/* the SDES packet of ssrc with its CNAME into p (room octets): its
   length, 0 if it does not fit */
size_t sdes(u8 *p, size_t room, u32 ssrc, const std::string &cname)
{
	size_t len = cname.size() > 255 ? 255 : cname.size();
	/* the chunk: SSRC, CNAME's type, length and text, then 1 to 4
	   null octets (the end of the list, and the padding to 32 bits) */
	size_t n = 4 + 4 + 2 + len;
	n += 4 - n % 4;

	if (n > room)
		return 0;
	memset(p, 0, n);
	header(p, 1, SDES, n);
	put32(p + 4, ssrc);
	p[8] = SDES_CNAME;
	p[9] = static_cast<u8>(len);
	memcpy(p + 10, cname.data(), len);
	return n;
}

} // namespace

/* the source starts over at seq (RFC 3550 A.1) */
void Receiver::init_seq(u16 seq)
{
	base_seq_ = seq;
	max_seq_ = seq;
	bad_seq_ = SEQ_MOD + 1;
	cycles_ = 0;
	received_ = 0;
	received_prior_ = 0;
	expected_prior_ = 0;
}

/* seq into the statistics (RFC 3550 A.1): false if it is not valid */
bool Receiver::update_seq(u16 seq)
{
	u16 udelta = static_cast<u16>(seq - max_seq_);

	if (probation_) {
		if (seq == static_cast<u16>(max_seq_ + 1)) {
			probation_--;
			max_seq_ = seq;
			if (probation_ == 0) {
				init_seq(seq);
				received_++;
				have_ = true;
				return true;
			}
		} else {
			probation_ = MIN_SEQUENTIAL - 1;
			max_seq_ = seq;
		}
		return false;
	} else if (udelta < MAX_DROPOUT) {
		if (seq < max_seq_)
			cycles_ += SEQ_MOD;
		max_seq_ = seq;
	} else if (udelta <= SEQ_MOD - MAX_MISORDER) {
		if (seq == bad_seq_) {
			init_seq(seq);
		} else {
			bad_seq_ = (seq + 1u) & (SEQ_MOD - 1);
			return false;
		}
	}
	received_++;
	return true;
}

/* an RTP packet into the statistics: a new SSRC starts them over on
   probation (RFC 3550 A.1); the jitter from its transit time (A.8) */
bool Receiver::packet(u32 ssrc, u16 seq, u32 ts, u32 arrival)
{
	if (!started_ || ssrc != ssrc_) {
		*this = Receiver();
		started_ = true;
		ssrc_ = ssrc;
		max_seq_ = static_cast<u16>(seq - 1);
		probation_ = MIN_SEQUENTIAL;
	}
	if (!update_seq(seq))
		return false;
	u32 transit = arrival - ts;
	if (have_transit_) {
		/* (unsigned: the far end's timestamps can make it 2^31) */
		u32 d = transit - transit_;
		if (d >> 31)
			d = 0u - d;
		jitter_ += d - ((jitter_ + 8) >> 4);
	}
	transit_ = transit;
	have_transit_ = true;
	return true;
}

/* the far end's SR into LSR: its NTP time's middle 32 bits, and when
   it came (RFC 3550 6.4.1) */
void Receiver::sender_report(u32 ssrc, u64 ntp, u64 now_us)
{
	if (!have_ || ssrc != ssrc_)
		return;
	lsr_ = static_cast<u32>(ntp >> 16);
	lsr_at_us_ = now_us;
}

/* the packets lost since the first (RFC 3550 A.3): those expected
   less those had */
s32 Receiver::lost() const
{
	u32 expected = extended_max() - base_seq_ + 1;
	return static_cast<s32>(expected - received_);
}

/* the report block of the source (RFC 3550 6.4.1) into p: SSRC, the
   fraction lost this interval, the number lost (24 bits, held at its
   limits), the highest sequence number, the jitter, LSR and DLSR */
void Receiver::block(u8 *p, u64 now_us)
{
	u32 expected = extended_max() - base_seq_ + 1;
	u32 expected_interval = expected - expected_prior_;
	u32 received_interval = received_ - received_prior_;
	s32 lost_interval = static_cast<s32>(expected_interval -
					     received_interval);
	u32 fraction = 0;
	s32 lost_all = lost();
	u32 dlsr = 0;

	expected_prior_ = expected;
	received_prior_ = received_;
	if (expected_interval && lost_interval > 0)
		fraction = (static_cast<u32>(lost_interval) << 8) /
			   expected_interval;
	if (fraction > 255)
		fraction = 255;
	if (lost_all > 0x7fffff)
		lost_all = 0x7fffff;
	if (lost_all < -0x800000)
		lost_all = -0x800000;
	if (lsr_)
		dlsr = static_cast<u32>((now_us - lsr_at_us_) * 65536 /
					1000000);

	put32(p, ssrc_);
	put32(p + 4, (fraction << 24) |
		     (static_cast<u32>(lost_all) & 0xffffff));
	put32(p + 8, extended_max());
	put32(p + 12, jitter());
	put32(p + 16, lsr_);
	put32(p + 20, dlsr);
}

/* SR or RR (with a block of rx's source, if it has one), then SDES */
size_t report(u8 *p, size_t room, u32 ssrc, const Sender *tx, u64 ntp,
	      u32 rtp_ts, Receiver *rx, u64 now_us, const std::string &cname)
{
	bool block = rx && rx->any();
	size_t n = (tx ? 28 : 8) + (block ? 24 : 0);

	if (n > room)
		return 0;
	header(p, block ? 1 : 0, tx ? SR : RR, n);
	put32(p + 4, ssrc);
	size_t at = 8;
	if (tx) {
		put32(p + 8, static_cast<u32>(ntp >> 32));
		put32(p + 12, static_cast<u32>(ntp));
		put32(p + 16, rtp_ts);
		put32(p + 20, tx->packets);
		put32(p + 24, tx->octets);
		at = 28;
	}
	if (block)
		rx->block(p + at, now_us);
	size_t s = sdes(p + n, room - n, ssrc, cname);
	return s ? n + s : 0;
}

/* an empty RR, SDES, then BYE of ssrc (RFC 3550 6.6) */
size_t bye(u8 *p, size_t room, u32 ssrc, const std::string &cname)
{
	size_t n = report(p, room, ssrc, nullptr, 0, 0, nullptr, 0, cname);

	if (!n || n + 8 > room)
		return 0;
	header(p + n, 1, BYE, 8);
	put32(p + n + 4, ssrc);
	return n + 8;
}

/* each packet of the compound one checked (RFC 3550 A.2), the SRs to
   rx */
bool parse(const u8 *p, size_t n, Receiver *rx, u64 now_us)
{
	size_t at = 0;

	if (n < 8 || (p[0] & 0xc0) != 0x80 || (p[1] != SR && p[1] != RR))
		return false;
	while (at < n) {
		if (n - at < 4 || (p[at] & 0xc0) != 0x80)
			return false;
		size_t len = (static_cast<size_t>(p[at + 2]) << 8 |
			      p[at + 3]) * 4 + 4;
		if (len > n - at)
			return false;
		/* (padding: only on the last) */
		if ((p[at] & 0x20) && at + len != n)
			return false;
		if (p[at + 1] == SR && len >= 28 && rx)
			rx->sender_report(get32(p + at + 4),
					  static_cast<u64>(get32(p + at + 8))
							  << 32 |
						  get32(p + at + 12),
					  now_us);
		at += len;
	}
	return at == n;
}

/* the wall clock as NTP time: 70 years (2208988800 s) from 1900 to
   1970, and the fraction of a second in 2^-32 units */
u64 ntp_now()
{
	struct timespec t;

	clock_gettime(CLOCK_REALTIME, &t);
	u64 sec = static_cast<u64>(t.tv_sec) + 2208988800ull;
	u64 frac = (static_cast<u64>(t.tv_nsec) << 32) / 1000000000ull;
	return sec << 32 | frac;
}

/* MIN_INTERVAL_MS times 0.5 to 1.5 (r over 1000 steps), over e - 3/2
   (1.21828) */
u32 interval_ms(u32 r)
{
	u64 f = 500 + r % 1001;         /* the factor, times 1000 */

	return static_cast<u32>(u64{MIN_INTERVAL_MS} * f * 100000 /
				(1000 * 121828));
}

/* 12 random octets in base64 (16 characters, no padding) */
std::string cname(const u8 rnd[12])
{
	static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
				  "abcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string s;

	for (int i = 0; i < 12; i += 3) {
		u32 x = static_cast<u32>(rnd[i]) << 16 |
			static_cast<u32>(rnd[i + 1]) << 8 | rnd[i + 2];
		s += b64[(x >> 18) & 63];
		s += b64[(x >> 12) & 63];
		s += b64[(x >> 6) & 63];
		s += b64[x & 63];
	}
	return s;
}

} // namespace rtcp
} // namespace dmd
