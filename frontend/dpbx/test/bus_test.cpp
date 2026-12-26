/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 * bus_test.cpp - the D-PBX media bus messages (bus.cpp): the example of
 *                the specification, and each type through encode and
 *                decode
 */
#include <gtest/gtest.h>

#include "bus.h"

namespace {

/* encode, then decode the header and the body */
bus::Message round_trip(const bus::Message &m)
{
	std::vector<uint8_t> b;
	EXPECT_TRUE(bus::encode(m, b));
	bus::Message got;
	uint32_t len = 0;
	EXPECT_TRUE(bus::decode_header(b.data(), &got, &len));
	EXPECT_EQ(len, b.size() - bus::HEADER);
	EXPECT_TRUE(bus::decode_body(b.data() + bus::HEADER, len, &got));
	return got;
}

} // namespace

/* The Close example of docs/media-bus.md in D-PBX: call 0x01020304,
   cause 16, reason "ok". */
TEST(DpbxBus, SpecificationExample)
{
	bus::Message m;
	m.type = bus::CLOSE;
	m.call = 0x01020304;
	m.cause = 16;
	m.text = "ok";
	std::vector<uint8_t> b;
	ASSERT_TRUE(bus::encode(m, b));
	const std::vector<uint8_t> want = {
		0x01, 0x05, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04,
		0x00, 0x00, 0x00, 0x06, 0x00, 0x10, 0x00, 0x02, 'o', 'k',
	};
	EXPECT_EQ(b, want);
}

/* An Open message encodes and decodes with all its fields. */
TEST(DpbxBus, Open)
{
	bus::Message m;
	m.type = bus::OPEN;
	m.call = 7;
	m.codec = bus::PCMA;
	m.ptime_us = 20000;
	m.app = "modem";
	m.args = "bbs";
	bus::Message got = round_trip(m);
	EXPECT_EQ(got.type, bus::OPEN);
	EXPECT_EQ(got.call, 7u);
	EXPECT_EQ(got.codec, bus::PCMA);
	EXPECT_EQ(got.rate, 8000u);
	EXPECT_EQ(got.ptime_us, 20000u);
	EXPECT_EQ(got.mode, 1);
	EXPECT_EQ(got.app, "modem");
	EXPECT_EQ(got.args, "bbs");
}

/* An Audio message keeps its sequence, timestamp and payload. */
TEST(DpbxBus, Audio)
{
	bus::Message m;
	m.type = bus::AUDIO;
	m.seq = 0xfffe;
	m.timestamp = 0x80000000u;
	for (int i = 0; i < 160; i++)
		m.payload.push_back(static_cast<uint8_t>(i));
	bus::Message got = round_trip(m);
	EXPECT_EQ(got.seq, 0xfffe);
	EXPECT_EQ(got.timestamp, 0x80000000u);
	EXPECT_EQ(got.payload, m.payload);
}

/* Hello, Event and Ping messages encode and decode. */
TEST(DpbxBus, HelloEventPing)
{
	bus::Message h;
	h.type = bus::HELLO;
	h.role = bus::WORKER;
	h.name = "dmodem-dpbx";
	EXPECT_EQ(round_trip(h).name, "dmodem-dpbx");

	bus::Message e;
	e.type = bus::EVENT;
	e.kind = bus::CONNECT;
	e.text = "CONNECT 33600";
	bus::Message got = round_trip(e);
	EXPECT_EQ(got.kind, bus::CONNECT);
	EXPECT_EQ(got.text, "CONNECT 33600");

	bus::Message p;
	p.type = bus::PING;
	p.nonce = 0x0102030405060708ull;
	EXPECT_EQ(round_trip(p).nonce, 0x0102030405060708ull);
}

/* A bad version, a long body or a short body is refused. */
TEST(DpbxBus, Bad)
{
	uint8_t hdr[bus::HEADER] = { 2, bus::HELLO };
	bus::Message m;
	uint32_t len;
	EXPECT_FALSE(bus::decode_header(hdr, &m, &len)) << "version 2";

	uint8_t big[bus::HEADER] = { 1, bus::AUDIO, 0, 0, 0, 0, 0, 1, 0, 1, 0, 1 };
	EXPECT_FALSE(bus::decode_header(big, &m, &len)) << "body over 64 KiB";

	m.type = bus::CLOSE;
	const uint8_t shortbody[] = { 0x00 };
	EXPECT_FALSE(bus::decode_body(shortbody, 1, &m)) << "a short body";
}

/* The fields after the last of version 1: a Hello with the worker's
   applications, an Open with the caller.  A body of version 1, with no
   such field, decodes with the fields empty. */
TEST(DpbxBus, LaterFields)
{
	bus::Message h;
	h.type = bus::HELLO;
	h.name = "dmodem-dpbx-diag";
	h.apps = "diag fax";
	EXPECT_EQ(round_trip(h).apps, "diag fax");

	bus::Message o;
	o.type = bus::OPEN;
	o.app = "diag";
	o.args = "diag-full";
	o.caller = "5551000";
	o.caller_name = "Sydney";
	o.dialed = "9920";
	bus::Message got = round_trip(o);
	EXPECT_EQ(got.args, "diag-full");
	EXPECT_EQ(got.caller, "5551000");
	EXPECT_EQ(got.caller_name, "Sydney");
	EXPECT_EQ(got.dialed, "9920");
	EXPECT_EQ(got.bearer, "");

	/* an ISDN data call: its protocol after the dialled number */
	o.bearer = "v110 9600 async";
	got = round_trip(o);
	EXPECT_EQ(got.bearer, "v110 9600 async");
	EXPECT_EQ(got.dialed, "9920");
	o.bearer = "";

	/* version 1: the Open of the test above with no caller */
	o.caller = o.caller_name = o.dialed = "";
	std::vector<uint8_t> b;
	ASSERT_TRUE(bus::encode(o, b));
	EXPECT_EQ(b.size(), bus::HEADER + 10 + 2 + 4 + 2 + 9) << "no later field";
	got = round_trip(o);
	EXPECT_EQ(got.caller, "");
	EXPECT_EQ(got.dialed, "");
}
