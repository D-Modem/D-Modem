/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    peer_filter.cpp - the hosts that can send to dmodemd
 *                      (peer_filter.h)
 *
 */

/* the system headers that libre's re.h has, here before its namespace
   (as in sip.cpp): their include guards then keep them out of it.  In
   a namespace, the C++ library's <stdlib.h> (libc++ on Mac OS X 10.4)
   does not compile */
#include <cassert>
#include <cerrno>
#include <cinttypes>
#include <climits>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cwchar>

#include <sys/types.h>
#ifndef _WIN32
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/un.h>
#endif

#include "peer_filter.h"

/* libre's declarations in a namespace of their own, as sip.cpp has
   them: its sa_set_str() reads a numeric address on all the systems
   (Windows before Vista has no inet_pton()) */
namespace libre {
#include <re.h>
}

namespace dmd {

/* see peer_filter.h */
bool addr_key(const struct sockaddr *a, u8 key[16], u16 *port)
{
	if (!a)
		return false;
	if (a->sa_family == AF_INET) {
		const struct sockaddr_in *a4 =
			reinterpret_cast<const struct sockaddr_in *>(a);
		memset(key, 0, 10);
		key[10] = key[11] = 0xff;
		memcpy(key + 12, &a4->sin_addr, 4);
		if (port)
			*port = ntohs(a4->sin_port);
		return true;
	}
	if (a->sa_family == AF_INET6) {
		const struct sockaddr_in6 *a6 =
			reinterpret_cast<const struct sockaddr_in6 *>(a);
		memcpy(key, &a6->sin6_addr, 16);
		if (port)
			*port = ntohs(a6->sin6_port);
		return true;
	}
	return false;
}

/* see peer_filter.h */
bool same_host(const struct sockaddr *a, const struct sockaddr *b,
	       bool port)
{
	u8 ka[16], kb[16];
	u16 pa = 0, pb = 0;

	if (!addr_key(a, ka, &pa) || !addr_key(b, kb, &pb))
		return false;
	return !memcmp(ka, kb, 16) && (!port || pa == pb);
}

namespace {

/* Put the numeric address s (IPv4 or IPv6) into key as addr_key() does.
   Return false if s is not a numeric address. */
bool numeric_key(const std::string &s, u8 key[16])
{
	struct libre::sa a;

	if (s.empty() || libre::sa_set_str(&a, s.c_str(), 0))
		return false;
	return addr_key(&a.u.sa, key, nullptr);
}

/* Return true if s is a decimal number from 0 to max: *v gets it. */
bool small_number(const std::string &s, u32 max, u32 *v)
{
	u32 n = 0;

	if (s.empty() || s.size() > 3)
		return false;
	for (char c : s) {
		if (c < '0' || c > '9')
			return false;
		n = n * 10 + static_cast<u32>(c - '0');
	}
	if (n > max)
		return false;
	*v = n;
	return true;
}

/* Return true if the first bits of a and b are the same. */
bool same_prefix(const u8 a[16], const u8 b[16], u16 bits)
{
	u16 whole = bits / 8, rest = bits % 8;

	if (memcmp(a, b, whole))
		return false;
	if (!rest)
		return true;
	u8 mask = static_cast<u8>(0xff << (8 - rest));
	return (a[whole] & mask) == (b[whole] & mask);
}

} // namespace

/* see peer_filter.h */
bool AddrList::parse(const std::string &list, std::string *bad)
{
	bool ok = true;
	size_t i = 0;

	while (i < list.size()) {
		size_t end = list.find_first_of(", \t", i);
		std::string e = list.substr(i, end == std::string::npos ?
					    std::string::npos : end - i);
		i = end == std::string::npos ? list.size() : end + 1;
		if (e.empty())
			continue;
		bool good = false;
		Net n;
		size_t slash = e.find('/');
		std::string host = e.substr(0, slash);
		bool v4 = host.find(':') == std::string::npos;

		if (e == "any" || e == "ANY" || e == "Any") {
			any_ = true;
			good = true;
		} else if (numeric_key(host, n.a)) {
			u32 len = v4 ? 32 : 128;
			good = slash == std::string::npos ||
			       small_number(e.substr(slash + 1), len, &len);
			/* (an IPv4 prefix is in the mapped address) */
			n.bits = static_cast<u16>(
				slash == std::string::npos ? 128 :
				v4 ? 96 + len : len);
			if (good)
				nets_.push_back(n);
		} else if (slash == std::string::npos) {
			struct addrinfo hints = {}, *res = nullptr;
			hints.ai_family = AF_UNSPEC;
			hints.ai_socktype = SOCK_DGRAM;
#ifdef _WIN32
			/* (Winsock: getaddrinfo() needs WSAStartup(), which
			   counts its calls) */
			WSADATA wsa;
			bool wsa_ok = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
#endif
			if (getaddrinfo(host.c_str(), nullptr, &hints, &res) ==
			    0) {
				for (struct addrinfo *r = res; r;
				     r = r->ai_next) {
					if (!addr_key(r->ai_addr, n.a,
						      nullptr))
						continue;
					n.bits = 128;
					nets_.push_back(n);
					good = true;
				}
				freeaddrinfo(res);
			}
#ifdef _WIN32
			if (wsa_ok)
				WSACleanup();
#endif
		}
		if (!good) {
			if (ok && bad)
				*bad = e;
			ok = false;
		}
	}
	return ok;
}

/* see peer_filter.h */
void AddrList::add(const struct sockaddr *a, size_t max)
{
	Net n;

	if (!addr_key(a, n.a, nullptr))
		return;
	n.bits = 128;
	for (const Net &o : nets_)
		if (o.bits == 128 && !memcmp(o.a, n.a, 16))
			return;
	if (added_ >= max)
		return;
	nets_.push_back(n);
	added_++;
}

/* see peer_filter.h */
bool AddrList::match(const struct sockaddr *a) const
{
	u8 k[16];

	if (any_)
		return true;
	if (!addr_key(a, k, nullptr))
		return false;
	for (const Net &n : nets_)
		if (same_prefix(n.a, k, n.bits))
			return true;
	return false;
}

/* see peer_filter.h */
void Latch::expect(const struct sockaddr *a)
{
	u8 k[16];
	static const u8 none[16] = {};
	static const u8 none4[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
				      0xff, 0xff, 0, 0, 0, 0 };

	latched_ = false;
	have_expect_ = false;
	/* (an address of 0.0.0.0 or :: is no address: a call on hold) */
	if (!addr_key(a, k, nullptr) || !memcmp(k, none, 16) ||
	    !memcmp(k, none4, 16))
		return;
	memset(&expect_, 0, sizeof(expect_));
	memcpy(&expect_, a, a->sa_family == AF_INET ?
	       sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6));
	have_expect_ = true;
}

/* see peer_filter.h */
bool Latch::allow(const struct sockaddr *from)
{
	if (have_expect_ &&
	    same_host(reinterpret_cast<const struct sockaddr *>(&expect_),
		      from, true))
		return true;
	if (!latched_ ||
	    same_host(reinterpret_cast<const struct sockaddr *>(&latch_),
		      from, true))
		return true;
	dropped_++;
	return false;
}

/* see peer_filter.h */
void Latch::take(const struct sockaddr *from)
{
	u8 k[16];

	if (!addr_key(from, k, nullptr))
		return;
	if (latched_ &&
	    !(have_expect_ &&
	      same_host(reinterpret_cast<const struct sockaddr *>(&expect_),
			from, true)))
		return;
	memset(&latch_, 0, sizeof(latch_));
	memcpy(&latch_, from, from->sa_family == AF_INET ?
	       sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6));
	latched_ = true;
}

} // namespace dmd
