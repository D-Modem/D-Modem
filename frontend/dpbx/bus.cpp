/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 * bus.cpp - the D-PBX media bus messages (bus.h): big-endian integers,
 *           strings as a 2-byte length and UTF-8
 */
#include "bus.h"

namespace bus {

namespace {

/* the appends of an encoder */
void put8(std::vector<uint8_t> &b, uint8_t v) { b.push_back(v); }
/* v as 2 bytes, high byte first */
void put16(std::vector<uint8_t> &b, uint16_t v)
{
	b.push_back(v >> 8);
	b.push_back(v & 0xff);
}
/* v as 4 bytes, high byte first */
void put32(std::vector<uint8_t> &b, uint32_t v)
{
	put16(b, v >> 16);
	put16(b, v & 0xffff);
}
/* v as 8 bytes, high byte first */
void put64(std::vector<uint8_t> &b, uint64_t v)
{
	put32(b, v >> 32);
	put32(b, v & 0xffffffff);
}
/* s as a 2-byte length and its bytes (at most 65535) */
void put_str(std::vector<uint8_t> &b, const std::string &s)
{
	size_t n = s.size() > 0xffff ? 0xffff : s.size();
	put16(b, static_cast<uint16_t>(n));
	b.insert(b.end(), s.begin(), s.begin() + n);
}

/* A reader of a body. A read past the end sets bad and gives 0. */
struct Decoder {
	const uint8_t *p;
	uint32_t left;
	bool bad = false;

	/* n bytes, or nullptr past the end */
	const uint8_t *take(uint32_t n)
	{
		if (bad || n > left) {
			bad = true;
			return nullptr;
		}
		const uint8_t *r = p;
		p += n;
		left -= n;
		return r;
	}
	/* the next byte */
	uint8_t u8()
	{
		const uint8_t *b = take(1);
		return b ? b[0] : 0;
	}
	/* the next 2 bytes, high byte first */
	uint16_t u16()
	{
		const uint8_t *b = take(2);
		return b ? static_cast<uint16_t>(b[0] << 8 | b[1]) : 0;
	}
	/* the next 4 bytes, high byte first */
	uint32_t u32()
	{
		uint32_t hi = u16();
		return hi << 16 | u16();
	}
	/* the next 8 bytes, high byte first */
	uint64_t u64()
	{
		uint64_t hi = u32();
		return hi << 32 | u32();
	}
	/* the next string: a 2-byte length and its bytes */
	std::string str()
	{
		uint16_t n = u16();
		const uint8_t *b = take(n);
		return b ? std::string(reinterpret_cast<const char *>(b), n) :
			std::string();
	}
	/* a string after the last field of version 1: "" when the body
	   ends before it */
	std::string opt_str()
	{
		return left ? str() : std::string();
	}
};

} // namespace

/* Encodes m (header and body) into out (bus.h). */
bool encode(const Message &m, std::vector<uint8_t> &out)
{
	out.assign(HEADER, 0);
	switch (m.type) {
	case HELLO:
		put8(out, m.role);
		put32(out, m.caps);
		put_str(out, m.name);
		if (!m.apps.empty())
			put_str(out, m.apps);
		break;
	case OPEN:
		put8(out, m.codec);
		put32(out, m.rate);
		put32(out, m.ptime_us);
		put8(out, m.mode);
		put_str(out, m.app);
		put_str(out, m.args);
		if (!m.caller.empty() || !m.caller_name.empty() ||
		    !m.dialed.empty() || !m.bearer.empty()) {
			put_str(out, m.caller);
			put_str(out, m.caller_name);
			put_str(out, m.dialed);
		}
		if (!m.bearer.empty())
			put_str(out, m.bearer);
		break;
	case AUDIO:
		put16(out, m.seq);
		put32(out, m.timestamp);
		out.insert(out.end(), m.payload.begin(), m.payload.end());
		break;
	case EVENT:
		put16(out, m.kind);
		put_str(out, m.text);
		break;
	case CLOSE:
		put16(out, m.cause);
		put_str(out, m.text);
		break;
	case PING:
	case PONG:
		put64(out, m.nonce);
		break;
	}
	size_t len = out.size() - HEADER;
	if (len > MAX_BODY)
		return false;
	out[0] = VERSION;
	out[1] = m.type;
	out[2] = out[3] = 0;
	for (int i = 0; i < 4; i++) {
		out[4 + i] = static_cast<uint8_t>(m.call >> (24 - 8 * i));
		out[8 + i] = static_cast<uint8_t>(len >> (24 - 8 * i));
	}
	return true;
}

/* Decodes a 12-byte header into m and *len (bus.h). */
bool decode_header(const uint8_t *hdr, Message *m, uint32_t *len)
{
	if (hdr[0] != VERSION)
		return false;
	m->type = static_cast<Type>(hdr[1]);
	m->call = static_cast<uint32_t>(hdr[4]) << 24 | hdr[5] << 16 |
		hdr[6] << 8 | hdr[7];
	*len = static_cast<uint32_t>(hdr[8]) << 24 | hdr[9] << 16 |
		hdr[10] << 8 | hdr[11];
	return *len <= MAX_BODY;
}

/* Decodes the body of m->type into m (bus.h). */
bool decode_body(const uint8_t *body, uint32_t len, Message *m)
{
	Decoder d{body, len};

	switch (m->type) {
	case HELLO:
		m->role = static_cast<Role>(d.u8());
		m->caps = d.u32();
		m->name = d.str();
		m->apps = d.opt_str();
		break;
	case OPEN:
		m->codec = static_cast<Codec>(d.u8());
		m->rate = d.u32();
		m->ptime_us = d.u32();
		m->mode = d.u8();
		m->app = d.str();
		m->args = d.str();
		m->caller = d.opt_str();
		m->caller_name = d.opt_str();
		m->dialed = d.opt_str();
		m->bearer = d.opt_str();
		break;
	case AUDIO:
		m->seq = d.u16();
		m->timestamp = d.u32();
		if (!d.bad)
			m->payload.assign(d.p, d.p + d.left);
		break;
	case EVENT:
		m->kind = static_cast<EventKind>(d.u16());
		m->text = d.str();
		break;
	case CLOSE:
		m->cause = d.u16();
		m->text = d.str();
		break;
	case PING:
	case PONG:
		m->nonce = d.u64();
		break;
	default:
		return false;
	}
	return !d.bad;
}

} // namespace bus
