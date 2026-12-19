/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    q931_test.cpp - the user side of ISDN's call control (q931.h)
 *                    against the network's messages, written out here
 *                    octet by octet
 *
 */

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "q931.h"

using dmd::Q931;

namespace {

using Msg = std::vector<u8>;

/* what the call control did */
struct User : Q931::User {
	std::vector<Msg> sent;
	std::vector<s16> channels;
	std::vector<Q931::Call> offered;
	int connected = 0;
	std::vector<s16> ended;

	/* (Q931::User's: each recorded) */
	void q931_send(const u8 *m, s16 n) override {
		sent.emplace_back(m, m + n);
	}
	/* (see q931_send()) */
	void q931_channel(s16 b) override { channels.push_back(b); }
	/* (see q931_send()) */
	void q931_offered(const Q931::Call &c) override {
		offered.push_back(c);
	}
	/* (see q931_send()) */
	void q931_connected() override { connected++; }
	/* (see q931_send()) */
	void q931_ended(s16 cause) override { ended.push_back(cause); }
};

/* a message: call reference cr with flag (0x80: from the side that
   did not make the call), type t, elements */
Msg msg(u8 cr, u8 t, Msg ies = {})
{
	Msg m = { 0x08, 1, cr, t };
	m.insert(m.end(), ies.begin(), ies.end());
	return m;
}

/* m to q from the network at now */
void rx(Q931 &q, const Msg &m, u64 now = 0)
{
	q.receive(m.data(), static_cast<s16>(m.size()), now);
}

/* a cause element */
Msg cause(u8 c)
{
	return { 0x08, 2, 0x80, static_cast<u8>(0x80 | c) };
}

/* the network's SETUP for MSN called on B-channel b, bearer bc */
Msg setup(u8 cr, const std::string &called, u8 b, Msg bc)
{
	Msg ies = bc;
	ies.insert(ies.end(), { 0x18, 1, static_cast<u8>(0x88 | b) });
	ies.insert(ies.end(), { 0x6C, 5, 0x21, 0x80, '1', '2', '3' });
	ies.push_back(0x70);
	ies.push_back(static_cast<u8>(called.size() + 1));
	ies.push_back(0x81);
	ies.insert(ies.end(), called.begin(), called.end());
	return msg(cr, Q931::SETUP, ies);
}

const Msg AUDIO = { 0x04, 3, 0x90, 0x90, 0xA3 };
const Msg UDI = { 0x04, 2, 0x88, 0x90 };

/* the law of the call a SETUP with bearer bc offers on a line of law
   (0: the default), -1 for none */
s16 offered_law(const Msg &bc, s16 law = 0)
{
	User u;
	Q931 q(u);
	if (law)
		q.set_law(law);
	rx(q, setup(0x01, "4711", 1, bc));
	return u.offered.empty() ? -1 : u.offered[0].law;
}

} // namespace

/* our call, answered: SETUP with the bearer, any channel, the numbers
   and sending complete; the network's channel; CONNECT ACKNOWLEDGE */
TEST(Q931, Dial)
{
	User u;
	Q931 q(u);
	q.set_msn("4711");
	ASSERT_EQ(q.dial("T0,30-1234", Q931::Bearer::Udi, 0), 0);
	ASSERT_EQ(u.sent.size(), 1u);
	EXPECT_EQ(u.sent[0], (Msg{ 0x08, 1, 0x01, 0x05,
				   0x04, 2, 0x88, 0x90,
				   0x18, 1, 0x83,
				   0x6C, 5, 0x81, '4', '7', '1', '1',
				   0x70, 8, 0x81, '0', '3', '0', '1', '2',
				   '3', '4',
				   0xA1 }));
	EXPECT_EQ(q.state(), Q931::U1);
	EXPECT_EQ(q.dial("123", Q931::Bearer::Audio, 0), -1);

	rx(q, msg(0x81, Q931::CALL_PROCEEDING, { 0x18, 1, 0x89 }));
	EXPECT_EQ(q.state(), Q931::U3);
	EXPECT_EQ(u.channels, std::vector<s16>{ 1 });
	rx(q, msg(0x81, Q931::ALERTING));
	EXPECT_EQ(q.state(), Q931::U4);
	rx(q, msg(0x81, Q931::CONNECT));
	EXPECT_EQ(q.state(), Q931::U10);
	EXPECT_EQ(u.connected, 1);
	EXPECT_EQ(u.sent.back(), msg(0x01, Q931::CONNECT_ACK));
	EXPECT_EQ(u.channels.size(), 1u);
	EXPECT_TRUE(u.ended.empty());

	/* we hang up: DISCONNECT, the network's RELEASE, our RELEASE
	   COMPLETE; nothing said back */
	q.hangup(100);
	EXPECT_EQ(u.sent.back(), msg(0x01, Q931::DISCONNECT, cause(16)));
	EXPECT_EQ(q.state(), Q931::U11);
	rx(q, msg(0x81, Q931::RELEASE));
	EXPECT_EQ(u.sent.back(), msg(0x01, Q931::RELEASE_COMPLETE));
	EXPECT_EQ(q.state(), Q931::U0);
	EXPECT_TRUE(u.ended.empty());

	/* the next call's reference is another */
	ASSERT_EQ(q.dial("5", Q931::Bearer::Audio, 0), 0);
	EXPECT_EQ(u.sent.back()[2], 0x02);
	EXPECT_EQ(u.sent.back()[4], 0x04);
	EXPECT_EQ(u.sent.back()[5], 3);
}

/* busy: the network's DISCONNECT with cause 17, our RELEASE, its
   RELEASE COMPLETE */
TEST(Q931, Busy)
{
	User u;
	Q931 q(u);
	ASSERT_EQ(q.dial("5551000", Q931::Bearer::Audio, 0), 0);
	rx(q, msg(0x81, Q931::DISCONNECT, cause(17)));
	EXPECT_EQ(u.ended, std::vector<s16>{ 17 });
	EXPECT_EQ(u.sent.back(), msg(0x01, Q931::RELEASE, cause(16)));
	EXPECT_EQ(q.state(), Q931::U19);
	EXPECT_TRUE(q.idle());
	rx(q, msg(0x81, Q931::RELEASE_COMPLETE));
	EXPECT_EQ(q.state(), Q931::U0);
	EXPECT_EQ(u.ended.size(), 1u);
}

/* no answer to SETUP: sent again after T303, then given up */
TEST(Q931, T303)
{
	User u;
	Q931 q(u);
	ASSERT_EQ(q.dial("5551000", Q931::Bearer::Audio, 1000), 0);
	EXPECT_EQ(q.next_timer_ms(1000), Q931::T303);
	q.poll(1000 + Q931::T303 - 1);
	EXPECT_EQ(u.sent.size(), 1u);
	q.poll(1000 + Q931::T303);
	ASSERT_EQ(u.sent.size(), 2u);
	EXPECT_EQ(u.sent[0], u.sent[1]);
	q.poll(1000 + 2 * Q931::T303);
	EXPECT_EQ(u.ended, std::vector<s16>{ Q931::TIMER_EXPIRY });
	EXPECT_EQ(q.state(), Q931::U0);
	EXPECT_EQ(q.next_timer_ms(9000), -1);
}

/* our DISCONNECT unanswered: RELEASE after T305, twice after T308,
   then the null state */
TEST(Q931, ClearingTimers)
{
	User u;
	Q931 q(u);
	ASSERT_EQ(q.dial("1", Q931::Bearer::Audio, 0), 0);
	rx(q, msg(0x81, Q931::CONNECT, { 0x18, 1, 0x8A }));
	EXPECT_EQ(u.channels, std::vector<s16>{ 2 });
	q.hangup(0);
	q.poll(Q931::T305);
	EXPECT_EQ(u.sent.back(), msg(0x01, Q931::RELEASE, cause(16)));
	EXPECT_EQ(q.state(), Q931::U19);
	q.poll(Q931::T305 + Q931::T308);
	EXPECT_EQ(u.sent.back(), msg(0x01, Q931::RELEASE, cause(16)));
	q.poll(Q931::T305 + 2 * Q931::T308);
	EXPECT_EQ(q.state(), Q931::U0);
	EXPECT_TRUE(u.ended.empty());
}

/* a call for us: ALERTING with its channel, ringing; we answer:
   CONNECT, the B-channel, CONNECT ACKNOWLEDGE; the far end hangs up */
TEST(Q931, Incoming)
{
	User u;
	Q931 q(u);
	q.set_msn("4711");
	rx(q, setup(0x05, "4711", 2, UDI));
	ASSERT_EQ(u.offered.size(), 1u);
	EXPECT_EQ(u.offered[0].bearer, Q931::Bearer::Udi);
	EXPECT_EQ(u.offered[0].calling, "123");
	EXPECT_FALSE(u.offered[0].withheld);
	EXPECT_EQ(u.offered[0].called, "4711");
	EXPECT_EQ(u.offered[0].channel, 2);
	EXPECT_EQ(u.sent.back(),
		  msg(0x85, Q931::ALERTING, { 0x18, 1, 0x8A }));
	EXPECT_EQ(q.state(), Q931::U7);
	EXPECT_TRUE(u.channels.empty());

	q.answer(0);
	EXPECT_EQ(u.sent.back(), msg(0x85, Q931::CONNECT));
	EXPECT_EQ(u.channels, std::vector<s16>{ 2 });
	EXPECT_EQ(q.state(), Q931::U8);
	rx(q, msg(0x05, Q931::CONNECT_ACK));
	EXPECT_EQ(q.state(), Q931::U10);
	EXPECT_EQ(u.connected, 1);

	rx(q, msg(0x05, Q931::DISCONNECT, cause(16)));
	EXPECT_EQ(u.ended, std::vector<s16>{ 16 });
	EXPECT_EQ(u.sent.back(), msg(0x85, Q931::RELEASE, cause(16)));
	rx(q, msg(0x05, Q931::RELEASE_COMPLETE));
	EXPECT_EQ(q.state(), Q931::U0);
}

/* the law of a call: its bearer's octet 5 (4.5.5/Q.931), mu-law's
   0xA2 or A-law's 0xA3, after octet 4.1 with the multirate; with none,
   the line's: A-law unless set_law() gives mu-law */
TEST(Q931, IncomingLaw)
{
	EXPECT_EQ(offered_law({ 0x04, 3, 0x90, 0x90, 0xA2 }), 1);
	EXPECT_EQ(offered_law({ 0x04, 3, 0x80, 0x90, 0xA2 }), 1);
	EXPECT_EQ(offered_law({ 0x04, 4, 0x90, 0x98, 0x81, 0xA2 }), 1);
	EXPECT_EQ(offered_law(AUDIO), 2);
	EXPECT_EQ(offered_law(AUDIO, 1), 2);
	EXPECT_EQ(offered_law({ 0x04, 2, 0x90, 0x90 }), 2);
	EXPECT_EQ(offered_law({ 0x04, 2, 0x90, 0x90 }, 1), 1);
	EXPECT_EQ(offered_law(UDI, 1), 1);
}

/* our audio call's bearer in the line's law: A-law's 0xA3 unless
   set_law() gives mu-law's 0xA2; unrestricted digital names none */
TEST(Q931, DialLaw)
{
	User u;
	Q931 q(u);
	ASSERT_EQ(q.dial("1", Q931::Bearer::Audio, 0), 0);
	EXPECT_EQ(Msg(u.sent.back().begin() + 4, u.sent.back().begin() + 9),
		  AUDIO);
	q.hangup(0);
	rx(q, msg(0x81, Q931::RELEASE));
	q.set_law(1);
	ASSERT_EQ(q.dial("1", Q931::Bearer::Audio, 0), 0);
	EXPECT_EQ(Msg(u.sent.back().begin() + 4, u.sent.back().begin() + 9),
		  (Msg{ 0x04, 3, 0x90, 0x90, 0xA2 }));
	q.hangup(0);
	rx(q, msg(0x82, Q931::RELEASE));
	ASSERT_EQ(q.dial("1", Q931::Bearer::Udi, 0), 0);
	EXPECT_EQ(Msg(u.sent.back().begin() + 4, u.sent.back().begin() + 8),
		  UDI);
}

/* calls not for us are left alone: another MSN, no B-channel, a bearer
   we don't take; with a call up, a busy RELEASE COMPLETE */
TEST(Q931, IncomingNotOurs)
{
	User u;
	Q931 q(u);
	q.set_msn("4711");
	rx(q, setup(0x05, "4712", 1, AUDIO));
	rx(q, setup(0x06, "4711", 0, AUDIO));
	rx(q, setup(0x07, "4711", 1, { 0x04, 2, 0x98, 0x90 }));
	EXPECT_TRUE(u.offered.empty());
	EXPECT_TRUE(u.sent.empty());

	/* a speech call to a longer number ending with the MSN */
	rx(q, setup(0x08, "0301234711", 1, { 0x04, 3, 0x80, 0x90, 0xA3 }));
	ASSERT_EQ(u.offered.size(), 1u);
	EXPECT_EQ(u.offered[0].bearer, Q931::Bearer::Speech);
	rx(q, setup(0x09, "4711", 2, AUDIO));
	EXPECT_EQ(u.offered.size(), 1u);
	EXPECT_EQ(u.sent.back(),
		  msg(0x89, Q931::RELEASE_COMPLETE, cause(17)));
}

/* the caller gives up while it rings; another terminal takes a call
   (RELEASE, non-selected user clearing) */
TEST(Q931, IncomingCleared)
{
	User u;
	Q931 q(u);
	rx(q, setup(0x05, "1", 1, AUDIO));
	rx(q, msg(0x05, Q931::DISCONNECT, cause(16)));
	EXPECT_EQ(u.ended, std::vector<s16>{ 16 });
	rx(q, msg(0x05, Q931::RELEASE));
	EXPECT_EQ(u.sent.back(), msg(0x85, Q931::RELEASE_COMPLETE));
	EXPECT_EQ(q.state(), Q931::U0);

	rx(q, setup(0x06, "1", 1, AUDIO));
	q.answer(0);
	rx(q, msg(0x06, Q931::RELEASE, cause(26)));
	EXPECT_EQ(u.ended, (std::vector<s16>{ 16, 26 }));
	EXPECT_EQ(u.sent.back(), msg(0x86, Q931::RELEASE_COMPLETE));
	EXPECT_EQ(q.state(), Q931::U0);
	EXPECT_EQ(u.connected, 0);
}

/* CONNECT unacknowledged: DISCONNECT after T313 */
TEST(Q931, T313)
{
	User u;
	Q931 q(u);
	rx(q, setup(0x05, "1", 1, AUDIO));
	q.answer(0);
	q.poll(Q931::T313);
	EXPECT_EQ(u.ended, std::vector<s16>{ Q931::TIMER_EXPIRY });
	EXPECT_EQ(u.sent.back(),
		  msg(0x85, Q931::DISCONNECT, cause(Q931::TIMER_EXPIRY)));
	EXPECT_EQ(q.state(), Q931::U11);
}

/* the others: STATUS ENQUIRY, RESTART, a message for no call */
TEST(Q931, Housekeeping)
{
	User u;
	Q931 q(u);
	ASSERT_EQ(q.dial("1", Q931::Bearer::Audio, 0), 0);
	rx(q, msg(0x81, Q931::STATUS_ENQUIRY));
	EXPECT_EQ(u.sent.back(), msg(0x01, Q931::STATUS,
				     { 0x08, 2, 0x80, 0x9E, 0x14, 1, 1 }));
	rx(q, msg(0x82, Q931::CONNECT));
	EXPECT_EQ(u.sent.back(), msg(0x02, Q931::RELEASE_COMPLETE,
				     cause(Q931::INVALID_CALL_REF)));
	rx(q, msg(0x83, Q931::RELEASE));
	EXPECT_EQ(u.sent.back(), msg(0x03, Q931::RELEASE_COMPLETE));
	size_t before = u.sent.size();
	rx(q, msg(0x84, Q931::RELEASE_COMPLETE));
	EXPECT_EQ(u.sent.size(), before);
	EXPECT_EQ(q.state(), Q931::U1);

	/* RESTART on the global call reference */
	const Msg restart = { 0x08, 1, 0x00, Q931::RESTART,
			      0x79, 1, 0x87 };
	rx(q, restart);
	EXPECT_EQ(u.sent.back(), (Msg{ 0x08, 1, 0x80, Q931::RESTART_ACK,
				       0x79, 1, 0x87 }));
	EXPECT_EQ(q.state(), Q931::U0);
	EXPECT_EQ(u.ended, std::vector<s16>{ Q931::TEMPORARY_FAILURE });

	/* a STATUS saying the network has no call */
	ASSERT_EQ(q.dial("1", Q931::Bearer::Audio, 0), 0);
	rx(q, msg(0x82, Q931::STATUS, { 0x08, 2, 0x80, 0xE5, 0x14, 1, 0 }));
	EXPECT_EQ(q.state(), Q931::U0);
	EXPECT_EQ(u.ended.back(), 101);
}

/* EN 300 403-1 5.8.4: a message type unknown gets STATUS (97), a
   known one in the wrong state STATUS (101); INFORMATION and NOTIFY
   nothing; the same SETUP again nothing */
TEST(Q931, UnexpectedMessages)
{
	User u;
	Q931 q(u);
	rx(q, setup(0x05, "1", 1, AUDIO));
	size_t before = u.sent.size();
	rx(q, setup(0x05, "1", 1, AUDIO));
	EXPECT_EQ(u.sent.size(), before);
	EXPECT_EQ(u.offered.size(), 1u);
	rx(q, msg(0x05, 0x33));
	EXPECT_EQ(u.sent.back(), msg(0x85, Q931::STATUS,
				     { 0x08, 2, 0x80, 0xE1, 0x14, 1, 7 }));
	rx(q, msg(0x05, Q931::ALERTING));
	EXPECT_EQ(u.sent.back(), msg(0x85, Q931::STATUS,
				     { 0x08, 2, 0x80, 0xE5, 0x14, 1, 7 }));
	before = u.sent.size();
	rx(q, msg(0x05, Q931::INFORMATION));
	rx(q, msg(0x05, Q931::NOTIFY, { 0x27, 1, 0x80 }));
	EXPECT_EQ(u.sent.size(), before);
	EXPECT_EQ(q.state(), Q931::U7);

	/* nothing said while we clear the call */
	q.hangup(0);
	before = u.sent.size();
	rx(q, msg(0x05, Q931::ALERTING));
	EXPECT_EQ(u.sent.size(), before);
}

/* EN 300 403-1 5.8.6 and 5.8.7: an unknown element that must be
   understood (0000 in bits 8 to 5) gets STATUS (99), the message not
   acted on; another unknown one STATUS (99) after the message; a
   DISCONNECT with no cause is taken as cause 31, our RELEASE has
   cause 96, the element's identifier the diagnostic of each */
TEST(Q931, ElementErrors)
{
	User u;
	Q931 q(u);
	ASSERT_EQ(q.dial("1", Q931::Bearer::Audio, 0), 0);
	rx(q, msg(0x81, Q931::CALL_PROCEEDING, { 0x18, 1, 0x89,
						 0x0F, 1, 0x00 }));
	EXPECT_EQ(q.state(), Q931::U1);
	EXPECT_EQ(u.sent.back(), msg(0x01, Q931::STATUS,
				     { 0x08, 3, 0x80, 0xE3, 0x0F,
				       0x14, 1, 1 }));
	rx(q, msg(0x81, Q931::CALL_PROCEEDING, { 0x18, 1, 0x89,
						 0x5F, 1, 0x00 }));
	EXPECT_EQ(q.state(), Q931::U3);
	EXPECT_EQ(u.sent.back(), msg(0x01, Q931::STATUS,
				     { 0x08, 3, 0x80, 0xE3, 0x5F,
				       0x14, 1, 3 }));
	/* (the elements that Q.931 has are no error) */
	size_t before = u.sent.size();
	rx(q, msg(0x81, Q931::ALERTING, { 0x1E, 2, 0x81, 0x88,
					  0x28, 1, 'x' }));
	EXPECT_EQ(u.sent.size(), before);
	EXPECT_EQ(q.state(), Q931::U4);
	rx(q, msg(0x81, Q931::DISCONNECT));
	EXPECT_EQ(u.ended, std::vector<s16>{ 31 });
	EXPECT_EQ(u.sent.back(), msg(0x01, Q931::RELEASE,
				     { 0x08, 3, 0x80, 0xE0, 0x08 }));
	EXPECT_EQ(q.state(), Q931::U19);

	/* a RELEASE with no cause: RELEASE COMPLETE with cause 96 */
	User v;
	Q931 r(v);
	ASSERT_EQ(r.dial("1", Q931::Bearer::Audio, 0), 0);
	rx(r, msg(0x81, Q931::RELEASE));
	EXPECT_EQ(v.ended, std::vector<s16>{ 31 });
	EXPECT_EQ(v.sent.back(), msg(0x01, Q931::RELEASE_COMPLETE,
				     { 0x08, 3, 0x80, 0xE0, 0x08 }));
	EXPECT_EQ(r.state(), Q931::U0);
}

/* EN 300 403-1 5.8.9: layer 2 lost: a call not active cleared at
   once; an active one kept for T309, its state told when layer 2 is
   back, or lost (cause 27) when T309 expires */
TEST(Q931, LinkFailure)
{
	User u;
	Q931 q(u);
	EXPECT_FALSE(q.link_down(0));
	ASSERT_EQ(q.dial("1", Q931::Bearer::Audio, 0), 0);
	EXPECT_FALSE(q.link_down(0));
	EXPECT_EQ(q.state(), Q931::U0);
	EXPECT_EQ(u.ended, std::vector<s16>{ Q931::TEMPORARY_FAILURE });

	ASSERT_EQ(q.dial("1", Q931::Bearer::Audio, 0), 0);
	rx(q, msg(0x82, Q931::CONNECT, { 0x18, 1, 0x89 }));
	ASSERT_EQ(q.state(), Q931::U10);
	EXPECT_TRUE(q.link_down(1000));
	EXPECT_EQ(q.next_timer_ms(1000), Q931::T309);
	q.link_up(2000);
	EXPECT_EQ(u.sent.back(), msg(0x02, Q931::STATUS,
				     { 0x08, 2, 0x80, 0x9F, 0x14, 1, 10 }));
	EXPECT_EQ(q.next_timer_ms(2000), -1);
	EXPECT_EQ(q.state(), Q931::U10);

	EXPECT_TRUE(q.link_down(3000));
	q.poll(3000 + Q931::T309);
	EXPECT_EQ(q.state(), Q931::U0);
	EXPECT_EQ(u.ended.back(), Q931::DESTINATION_OUT_OF_ORDER);
}

/* a RESTART of the other B-channel leaves our call alone */
TEST(Q931, RestartOtherChannel)
{
	User u;
	Q931 q(u);
	ASSERT_EQ(q.dial("1", Q931::Bearer::Audio, 0), 0);
	rx(q, msg(0x81, Q931::CONNECT, { 0x18, 1, 0x89 }));
	rx(q, Msg{ 0x08, 1, 0x00, Q931::RESTART, 0x18, 1, 0x8A,
		   0x79, 1, 0x80 });
	EXPECT_EQ(q.state(), Q931::U10);
	rx(q, Msg{ 0x08, 1, 0x00, Q931::RESTART, 0x18, 1, 0x89,
		   0x79, 1, 0x80 });
	EXPECT_EQ(q.state(), Q931::U0);
}

/* the elements: codeset shifts, octet 3a, truncation */
TEST(Q931, Parse)
{
	Q931::Info info;
	const Msg m = { 0x08, 1, 0x01, Q931::SETUP,
			0x96, 0x6C, 2, 0x81, '9',         /* locking shift 6 */
			0x90, 0x08, 3, 0x00, 0x80, 0x91, /* back to 0 */
			0x6C, 4, 0x01, 0xA3, '7', '7' };
	ASSERT_TRUE(Q931::parse(m.data(), static_cast<s16>(m.size()), 4,
				info));
	EXPECT_EQ(info.cause, 17);
	EXPECT_EQ(info.calling_number, "77");
	EXPECT_TRUE(info.withheld);
	const Msg bad = { 0x08, 1, 0x01, Q931::SETUP, 0x70, 5, 0x81, '1' };
	EXPECT_FALSE(Q931::parse(bad.data(), static_cast<s16>(bad.size()), 4,
				 info));
}
