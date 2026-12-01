/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    peer_filter.h - the hosts that can send to dmodemd: a list of hosts
 *                    and networks (SIP_ACCEPT_FROM, SIP_LISTEN_ADDR), and
 *                    the latch of a media socket (symmetric RTP: the
 *                    first valid packet sets the far end, packets from
 *                    other addresses are dropped)
 *
 */

#ifndef DMODEMD_PEER_FILTER_H
#define DMODEMD_PEER_FILTER_H

#include <string>
#include <vector>

#include "dm_types.h"
#include "portable.h"

#ifndef _WIN32
#include <netinet/in.h>
#include <sys/socket.h>
#endif

namespace dmd {

/* Put the address of a (IPv4 or IPv6) into key as 16 octets. An IPv4
   address becomes its IPv4-mapped IPv6 address (::ffff:a.b.c.d), thus
   both forms are the same host. Put the port into *port if port is not
   NULL. Return false if a is not IPv4 or IPv6. */
bool addr_key(const struct sockaddr *a, u8 key[16], u16 *port);

/* Return true if a and b are the same host. If port is true, the ports
   must also be the same. */
bool same_host(const struct sockaddr *a, const struct sockaddr *b,
	       bool port);

/* a list of hosts and networks */
class AddrList {
public:
	/* Add the entries of list. The entries are separated by commas or
	   spaces. An entry is "any" (all the hosts), an IPv4 or IPv6
	   address, an address with a prefix length (192.0.2.0/24,
	   2001:db8::/32), or a host name. A host name is resolved now,
	   and each of its addresses is added. Return false if an entry is
	   not valid or does not resolve: *bad (if not NULL) gets the
	   first such entry. The other entries are added. */
	bool parse(const std::string &list, std::string *bad = nullptr);
	/* Add the host of a (IPv4 or IPv6). Do nothing if the list has it
	   already, or if the list has max hosts that add() added. */
	void add(const struct sockaddr *a, size_t max = 16);
	/* Return true if the list has a (any host, if the list has
	   "any"). */
	bool match(const struct sockaddr *a) const;
	/* Return true if the list has "any". */
	bool any() const { return any_; }
	/* Return true if the list has no entries. */
	bool empty() const { return !any_ && nets_.empty(); }
	/* Remove all the entries. */
	void clear()
	{
		nets_.clear();
		any_ = false;
		added_ = 0;
	}

private:
	struct Net {
		u8 a[16];
		u16 bits;               /* prefix length, of 128 */
	};
	std::vector<Net> nets_;
	bool any_ = false;
	size_t added_ = 0;              /* the hosts that add() added */
};

/* The latch of a media socket. The packets from the expected address
   (the SDP of the far end) always pass, and the latch then holds that
   address. If no packet came from the expected address yet, the first
   valid packet sets the latch. Then the packets from other addresses
   do not pass. */
class Latch {
public:
	/* Set the expected address (NULL: none) and clear the latch. */
	void expect(const struct sockaddr *a);
	/* Return true if a packet from from can pass. This does not change
	   the latch. */
	bool allow(const struct sockaddr *from);
	/* A valid packet came from from: if the latch is clear, or from is
	   the expected address, the latch holds from. */
	void take(const struct sockaddr *from);
	/* Return true if the latch holds an address. */
	bool latched() const { return latched_; }
	/* the packets that allow() refused */
	u32 dropped() const { return dropped_; }

private:
	struct sockaddr_storage expect_ = {}, latch_ = {};
	bool have_expect_ = false, latched_ = false;
	u32 dropped_ = 0;
};

} // namespace dmd

#endif /* DMODEMD_PEER_FILTER_H */
