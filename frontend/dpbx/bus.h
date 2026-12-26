/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 * bus.h - the D-PBX media bus, version 1 (docs/dpbx-details.md): the
 *         messages between the D-PBX core and a worker, as bytes
 */
#ifndef DMODEM_DPBX_BUS_H
#define DMODEM_DPBX_BUS_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bus {

constexpr uint8_t VERSION = 1;
constexpr size_t HEADER = 12;
constexpr uint32_t MAX_BODY = 64 * 1024;

enum Type : uint8_t {
	HELLO = 1, OPEN = 2, AUDIO = 3, EVENT = 4, CLOSE = 5, PING = 6,
	PONG = 7
};
enum Role : uint8_t { CORE = 1, WORKER = 2 };
enum Codec : uint8_t { PCMU = 1, PCMA = 2, CLEARMODE = 3 };
enum EventKind : uint16_t {
	PROGRESS = 1, CONNECT = 2, DISCONNECT = 3, STATS = 4
};

/* One message: the header's fields and the fields of all bodies (only
   those of its type are used). */
struct Message {
	Type type = HELLO;
	uint32_t call = 0;
	/* Hello */
	Role role = WORKER;
	uint32_t caps = 0;
	std::string name;
	/* Hello, a field after the last of version 1 (a core that does not
	   know it ignores it): the applications of the worker, with a space
	   between them, for example "modem fax".  Empty: not told. */
	std::string apps;
	/* Open */
	Codec codec = PCMU;
	uint32_t rate = 8000, ptime_us = 20000;
	uint8_t mode = 1;
	std::string app, args;
	/* Open, fields after the last of version 1: the caller's number
	   and name and the number that the caller dialled.  Empty when the
	   core does not send them. */
	std::string caller, caller_name, dialed;
	/* Open, after dialed: the protocol of an ISDN data call on its
	   channel, "v110 <rate> async", "v110 <rate> sync" or "v120".
	   Empty when the call does not tell (usually X.75). */
	std::string bearer;
	/* Audio */
	uint16_t seq = 0;
	uint32_t timestamp = 0;
	std::vector<uint8_t> payload;
	/* Event */
	EventKind kind = PROGRESS;
	std::string text;   /* also the reason of Close */
	/* Close */
	uint16_t cause = 16;
	/* Ping, Pong */
	uint64_t nonce = 0;
};

/* Encodes m, header and body, into out (replacing its contents).
   Returns false if the body is longer than MAX_BODY. */
bool encode(const Message &m, std::vector<uint8_t> &out);

/* Decodes a 12-byte header: the type, the call and the body length into
   *m and *len. Returns false if the version is not 1 or the body is too
   long. */
bool decode_header(const uint8_t *hdr, Message *m, uint32_t *len);

/* Decodes a body of the type in m->type into m. Returns false if the
   body is shorter than its fields or the type is unknown. */
bool decode_body(const uint8_t *body, uint32_t len, Message *m);

} // namespace bus

#endif
