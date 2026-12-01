/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    peer_filter_test.cpp - the hosts that can send to dmodemd
 *                           (dmd::AddrList, SIP_ACCEPT_FROM) and the
 *                           latch of a media socket (dmd::Latch)
 *
 */

#include <cstring>
#include <string>

#include <gtest/gtest.h>

#include "peer_filter.h"

namespace libre {
#include <re.h>
}

namespace {

/* the socket address of the numeric address s and port (IPv4, or IPv6
   if s has a colon) */
struct Addr {
	struct sockaddr_storage ss = {};

	/* the address s (numeric) at port */
	Addr(const char *s, u16 port)
	{
		struct libre::sa a;
		EXPECT_EQ(libre::sa_set_str(&a, s, port), 0) << s;
		memcpy(&ss, &a.u.sa, a.u.sa.sa_family == AF_INET ?
		       sizeof(struct sockaddr_in) :
		       sizeof(struct sockaddr_in6));
	}
	/* the address as a struct sockaddr */
	const struct sockaddr *sa() const
	{
		return reinterpret_cast<const struct sockaddr *>(&ss);
	}
};

} // namespace

/* an empty list has no host */
TEST(AddrList, Empty)
{
	dmd::AddrList l;

	EXPECT_TRUE(l.parse(""));
	EXPECT_TRUE(l.parse(" , "));
	EXPECT_TRUE(l.empty());
	EXPECT_FALSE(l.match(Addr("192.0.2.1", 5060).sa()));
}

/* "any" has all the hosts */
TEST(AddrList, Any)
{
	dmd::AddrList l;

	EXPECT_TRUE(l.parse("any"));
	EXPECT_TRUE(l.any());
	EXPECT_TRUE(l.match(Addr("198.51.100.7", 1).sa()));
	EXPECT_TRUE(l.match(Addr("2001:db8::1", 1).sa()));
}

/* addresses and networks, IPv4 and IPv6; an IPv4 address and its
   IPv4-mapped IPv6 address are the same host */
TEST(AddrList, AddressesAndNetworks)
{
	dmd::AddrList l;

	EXPECT_TRUE(l.parse("192.0.2.10, 198.51.100.0/24 2001:db8:1::/48"));
	EXPECT_FALSE(l.any());
	EXPECT_TRUE(l.match(Addr("192.0.2.10", 5060).sa()));
	EXPECT_FALSE(l.match(Addr("192.0.2.11", 5060).sa()));
	EXPECT_TRUE(l.match(Addr("198.51.100.200", 5060).sa()));
	EXPECT_FALSE(l.match(Addr("198.51.101.1", 5060).sa()));
	EXPECT_TRUE(l.match(Addr("::ffff:192.0.2.10", 5060).sa()));
	EXPECT_TRUE(l.match(Addr("2001:db8:1:2::5", 5060).sa()));
	EXPECT_FALSE(l.match(Addr("2001:db8:2::5", 5060).sa()));
}

/* an entry that is not valid is reported and left out; the others
   stay */
TEST(AddrList, BadEntry)
{
	dmd::AddrList l;
	std::string bad;

	EXPECT_FALSE(l.parse("192.0.2.1, 10.0.0.0/33, 10.1.0.0/x", &bad));
	EXPECT_EQ(bad, "10.0.0.0/33");
	EXPECT_TRUE(l.match(Addr("192.0.2.1", 1).sa()));
	EXPECT_FALSE(l.match(Addr("10.0.0.1", 1).sa()));
	EXPECT_FALSE(l.match(Addr("10.1.0.1", 1).sa()));
}

/* add() keeps a host once, and at most max of them */
TEST(AddrList, Add)
{
	dmd::AddrList l;

	l.add(Addr("192.0.2.1", 5060).sa(), 2);
	l.add(Addr("192.0.2.1", 5061).sa(), 2);
	l.add(Addr("192.0.2.2", 5060).sa(), 2);
	l.add(Addr("192.0.2.3", 5060).sa(), 2);
	EXPECT_TRUE(l.match(Addr("192.0.2.1", 9).sa()));
	EXPECT_TRUE(l.match(Addr("192.0.2.2", 9).sa()));
	EXPECT_FALSE(l.match(Addr("192.0.2.3", 9).sa()));
	l.clear();
	EXPECT_TRUE(l.empty());
}

/* the first valid packet sets the latch; then the packets from other
   addresses are dropped */
TEST(Latch, FirstPacket)
{
	dmd::Latch l;
	Addr a("192.0.2.5", 4000), b("192.0.2.6", 4000), a2("192.0.2.5", 4002);

	l.expect(nullptr);
	EXPECT_TRUE(l.allow(a.sa()));
	EXPECT_TRUE(l.allow(b.sa()));
	l.take(a.sa());
	EXPECT_TRUE(l.latched());
	EXPECT_TRUE(l.allow(a.sa()));
	EXPECT_FALSE(l.allow(b.sa()));
	EXPECT_FALSE(l.allow(a2.sa()));
	/* (a valid packet from another address does not move it) */
	l.take(b.sa());
	EXPECT_TRUE(l.allow(a.sa()));
	EXPECT_FALSE(l.allow(b.sa()));
	EXPECT_EQ(l.dropped(), 3u);
}

/* the packets from the expected address (the SDP's) always pass, and
   move the latch to it */
TEST(Latch, Expected)
{
	dmd::Latch l;
	Addr sdp("198.51.100.9", 30000), other("203.0.113.4", 30000);

	l.expect(sdp.sa());
	l.take(other.sa());
	EXPECT_FALSE(l.allow(Addr("203.0.113.5", 1).sa()));
	EXPECT_TRUE(l.allow(sdp.sa()));
	l.take(sdp.sa());
	EXPECT_FALSE(l.allow(other.sa()));
	EXPECT_TRUE(l.allow(Addr("::ffff:198.51.100.9", 30000).sa()));
}

/* an SDP address of 0.0.0.0 (a call on hold) is no expected address;
   a new expected address clears the latch */
TEST(Latch, ExpectClears)
{
	dmd::Latch l;
	Addr a("192.0.2.5", 4000), b("192.0.2.6", 4000);

	l.expect(Addr("0.0.0.0", 0).sa());
	l.take(a.sa());
	EXPECT_FALSE(l.allow(b.sa()));
	l.expect(b.sa());
	EXPECT_FALSE(l.latched());
	EXPECT_TRUE(l.allow(b.sa()));
	EXPECT_TRUE(l.allow(a.sa()));
}
