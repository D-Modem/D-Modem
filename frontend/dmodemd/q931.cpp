/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    q931.cpp - the user side of ISDN's call control on a basic rate
 *               interface (q931.h)
 *
 *    A message: the protocol discriminator 0x08, the call reference
 *    (its length, 1 on a basic rate interface; its flag 0x80 set on
 *    messages from the side that did not make the call), the message
 *    type, then its information elements: one octet for those 0x80 and
 *    up, else the element's identifier, its length and its octets.
 *
 */

#include <cstring>

#include "q931.h"

namespace dmd {

namespace {

/* the protocol discriminator */
const u8 PD = 0x08;

/* information elements */
enum : u8 {
	IE_BEARER = 0x04, IE_CAUSE = 0x08, IE_CALL_STATE = 0x14,
	IE_CHANNEL = 0x18, IE_CALLING = 0x6C, IE_CALLED = 0x70,
	IE_RESTART = 0x79,
	IE_SENDING_COMPLETE = 0xA1,
};

/* the digits of a number to dial: 0-9, * and # */
std::string digits(const char *number)
{
	std::string d;
	for (const char *p = number; p && *p; p++)
		if ((*p >= '0' && *p <= '9') || *p == '*' || *p == '#')
			d += *p;
	return d;
}

/* a number element (calling or called party): id, its octet 3 (type
   and plan, extension bit set), the digits; how many octets */
s16 number_ie(u8 *p, u8 id, const std::string &d)
{
	const size_t n = d.size() < 32 ? d.size() : 32;
	p[0] = id;
	p[1] = static_cast<u8>(n + 1);
	p[2] = 0x81;    /* unknown type, ISDN/telephony numbering plan */
	memcpy(p + 3, d.data(), n);
	return static_cast<s16>(n + 3);
}

/* a number element's digits from octet 3 on (n octets); presentation
   restricted if octet 3a says so */
void number_of(const u8 *p, s16 n, std::string &digits_out,
	       bool *restricted)
{
	s16 i = 0;
	if (n < 1)
		return;
	if (!(p[i] & 0x80)) {
		/* octet 3a: presentation and screening */
		i++;
		if (i < n && restricted)
			*restricted = ((p[i] >> 5) & 3) == 1;
	}
	i++;
	digits_out.clear();
	for (; i < n; i++)
		digits_out += static_cast<char>(p[i] & 0x7F);
}

/* the bearer capability's information transfer capability */
Q931::Bearer bearer_of(const u8 *p, s16 n)
{
	if (n < 1)
		return Q931::Bearer::Other;
	switch (p[0] & 0x1F) {
	case 0x00: return Q931::Bearer::Speech;
	case 0x10: return Q931::Bearer::Audio;
	case 0x08: return Q931::Bearer::Udi;
	default: return Q931::Bearer::Other;
	}
}

/* the bearer capability's user information layer 1 protocol, octet 5
   after octets 3 and 4 (each to the last of its extensions) and 4.1
   with the multirate (4.5.5/Q.931): 1 G.711 mu-law, 2 A-law, 0 none or
   another */
s16 law_of(const u8 *p, s16 n)
{
	s16 i = 0;
	while (i < n && !(p[i] & 0x80))
		i++;
	const s16 o4 = ++i;
	while (i < n && !(p[i] & 0x80))
		i++;
	i++;
	if (o4 < n && (p[o4] & 0x1F) == 0x18)
		i++;
	if (i >= n || (p[i] & 0x60) != 0x20)
		return 0;
	switch (p[i] & 0x1F) {
	case 0x02: return 1;
	case 0x03: return 2;
	default: return 0;
	}
}

} // namespace

/* see q931.h: codeset 0's elements (a locking shift's others skipped,
   a non-locking shift's one) */
bool Q931::parse(const u8 *msg, s16 n, s16 off, Info &info)
{
	u8 codeset = 0, once = 0xFF;
	while (off < n) {
		const u8 id = msg[off];
		u8 cs = once != 0xFF ? once : codeset;
		once = 0xFF;
		if (id & 0x80) {
			/* one octet: a shift, sending complete, ... */
			if ((id & 0xF0) == 0x90) {
				if (id & 0x08)
					once = id & 0x07;
				else
					codeset = id & 0x07;
			}
			off++;
			continue;
		}
		if (off + 2 > n || off + 2 + msg[off + 1] > n)
			return false;
		const u8 *p = msg + off + 2;
		const s16 len = msg[off + 1];
		off = static_cast<s16>(off + 2 + len);
		if (cs != 0)
			continue;
		switch (id) {
		case IE_BEARER:
			info.bearer = true;
			info.bc = bearer_of(p, len);
			info.law = law_of(p, len);
			break;
		case IE_CAUSE: {
			s16 i = 0;
			if (len >= 1 && !(p[0] & 0x80))
				i++;    /* octet 3a: the recommendation */
			if (len >= i + 2)
				info.cause = p[i + 1] & 0x7F;
			break;
		}
		case IE_CALL_STATE:
			if (len >= 1)
				info.call_state = p[0] & 0x3F;
			break;
		case IE_CHANNEL:
			/* a basic rate interface's: its info channel
			   selection (no interface identifier) */
			if (len >= 1 && !(p[0] & 0x60))
				info.channel = p[0] & 0x03;
			break;
		case IE_CALLING:
			info.calling = true;
			number_of(p, len, info.calling_number, &info.withheld);
			break;
		case IE_CALLED:
			number_of(p, len, info.called_number, nullptr);
			break;
		case IE_RESTART:
			if (len >= 1)
				info.restart = p[0] & 0x07;
			break;
		default:
			if (!known_ie(id) && info.unknown_ie < 0) {
				info.unknown_ie = id;
				info.unknown_required = !(id & 0xF0);
			}
			break;
		}
	}
	return true;
}

/* see q931.h */
s16 Q931::dial(const char *number, Bearer b, u64 now)
{
	const std::string d = digits(number);
	if (!idle() || d.empty())
		return -1;
	u8 *p = setup_;
	s16 n = 0;
	*p++ = PD;
	*p++ = 1;
	next_cr_ = static_cast<u8>(next_cr_ % 127 + 1);
	*p++ = next_cr_;
	*p++ = SETUP;
	/* the bearer: unrestricted digital information, 64 kbit/s; or
	   3.1 kHz audio, 64 kbit/s, G.711 in the line's law (octet 5:
	   0xA2 mu-law, 0xA3 A-law) */
	if (b == Bearer::Udi) {
		static const u8 udi[] = { IE_BEARER, 2, 0x88, 0x90 };
		memcpy(p, udi, sizeof(udi));
		p += sizeof(udi);
	} else {
		const u8 audio[] = { IE_BEARER, 3, 0x90, 0x90,
				     static_cast<u8>(law_ == 1 ? 0xA2 : 0xA3) };
		memcpy(p, audio, sizeof(audio));
		p += sizeof(audio);
	}
	/* any B-channel */
	*p++ = IE_CHANNEL;
	*p++ = 1;
	*p++ = 0x83;
	if (!msn_.empty())
		p += number_ie(p, IE_CALLING, digits(msn_.c_str()));
	p += number_ie(p, IE_CALLED, d);
	*p++ = IE_SENDING_COMPLETE;
	n = static_cast<s16>(p - setup_);
	setup_n_ = n;

	cr_ = next_cr_;
	ours_ = true;
	channel_ = 0;
	told_ = false;
	state_ = U1;
	user_.q931_send(setup_, setup_n_);
	tries_ = 1;
	timer(Timer::T303, T303, now);
	return 0;
}

/* see q931.h */
void Q931::answer(u64 now)
{
	if (state_ != U7)
		return;
	user_.q931_channel(channel_);
	send(CONNECT);
	state_ = U8;
	timer(Timer::T313, T313, now);
}

/* see q931.h */
void Q931::hangup(u64 now)
{
	told_ = true;
	if (idle())
		return;
	u8 ies[4];
	s16 n = cause_ie(ies, NORMAL_CLEARING);
	send(DISCONNECT, ies, n);
	state_ = U11;
	timer(Timer::T305, T305, now);
}

/* see q931.h */
void Q931::receive(const u8 *msg, s16 n, u64 now)
{
	if (n < 3 || msg[0] != PD)
		return;
	/* (a basic rate interface's call references: one octet) */
	const s16 crlen = msg[1] & 0x0F;
	if (crlen > 1 || n < 3 + crlen)
		return;
	const s16 off = static_cast<s16>(2 + crlen + 1);
	const u8 t = msg[2 + crlen];
	const u8 cr = crlen ? msg[2] & 0x7F : 0;
	const bool flag = crlen && (msg[2] & 0x80);

	if (cr == 0) {
		/* the global call reference: a RESTART ends our call
		   (unless it names only channels that are not the
		   call's) */
		if (t == RESTART) {
			Info ri;
			parse(msg, n, off, ri);
			const bool ours = ri.restart != 0 || channel_ == 0 ||
				ri.channel == channel_;
			if (state_ != U0 && ours) {
				ended(TEMPORARY_FAILURE);
				null();
			}
			/* its acknowledgement on the global call reference
			   too, the flag of the side that answers */
			u8 out[64];
			const s16 h = static_cast<s16>(2 + crlen + 1);
			s16 k = static_cast<s16>(n - off);
			if (k > static_cast<s16>(sizeof(out)) - h)
				k = static_cast<s16>(sizeof(out)) - h;
			out[0] = PD;
			out[1] = static_cast<u8>(crlen);
			if (crlen)
				out[2] = static_cast<u8>(flag ? 0 : 0x80);
			out[2 + crlen] = RESTART_ACK;
			memcpy(out + h, msg + off, static_cast<size_t>(k));
			user_.q931_send(out, static_cast<s16>(k + h));
		}
		return;
	}

	Info info;
	if (!parse(msg, n, off, info))
		return;
	if (t == SETUP && !flag) {
		/* (the same call's SETUP again: answered already) */
		if (state_ != U0 && !ours_ && cr == cr_)
			return;
		setup(cr, info);
		return;
	}
	if (state_ == U0 || cr != cr_ || flag != ours_) {
		stray(cr, flag, t);
		return;
	}

	if (!known(t)) {
		status(MESSAGE_TYPE_UNKNOWN);
		return;
	}
	const bool clearing = t == DISCONNECT || t == RELEASE ||
		t == RELEASE_COMPLETE;
	/* 5.8.7.1: an element that must be understood and is not: no
	   action on the message, STATUS with cause 99 (Q.931 Table I-2).
	   The clearing messages go on */
	if (info.unknown_required && !clearing) {
		status(IE_NONEXISTENT, info.unknown_ie);
		return;
	}
	/* 5.8.6.2: a DISCONNECT, or a RELEASE that is the first clearing
	   message, with no cause clears as with cause 31, and our answer
	   has cause 96 */
	if (info.cause < 0 && (t == DISCONNECT ||
			       (t == RELEASE && state_ != U11 &&
				state_ != U19))) {
		ended(NORMAL_UNSPECIFIED);
		if (t == DISCONNECT && state_ != U19) {
			release(MANDATORY_IE_MISSING, now, IE_CAUSE);
		} else if (t == RELEASE) {
			u8 ies[5];
			send(RELEASE_COMPLETE, ies,
			     cause_ie(ies, MANDATORY_IE_MISSING, IE_CAUSE));
			null();
		}
		return;
	}
	const s16 cause = info.cause >= 0 ? info.cause : s16(NORMAL_CLEARING);
	/* a message that our state does not expect: STATUS (101), but
	   not while we clear the call */
	bool expected = true;
	const State before = state_;
	switch (t) {
	case SETUP_ACK:
		if (state_ == U1) {
			state_ = U2;
			timer(Timer::None, 0, now);
			channel(info);
		} else {
			expected = false;
		}
		break;
	case CALL_PROCEEDING:
		if (state_ == U1 || state_ == U2) {
			state_ = U3;
			timer(Timer::None, 0, now);
			channel(info);
		} else {
			expected = false;
		}
		break;
	case ALERTING:
		if (state_ >= U1 && state_ <= U3) {
			state_ = U4;
			timer(Timer::None, 0, now);
			channel(info);
		} else {
			expected = false;
		}
		break;
	case PROGRESS:
		if (ours_)
			channel(info);
		break;
	case CONNECT:
		if (state_ >= U1 && state_ <= U4) {
			channel(info);
			timer(Timer::None, 0, now);
			send(CONNECT_ACK);
			state_ = U10;
			user_.q931_connected();
		} else {
			expected = false;
		}
		break;
	case CONNECT_ACK:
		if (state_ == U8) {
			timer(Timer::None, 0, now);
			state_ = U10;
			user_.q931_connected();
		} else {
			expected = false;
		}
		break;
	case DISCONNECT:
		if (state_ != U19) {
			ended(cause);
			release(NORMAL_CLEARING, now);
		}
		break;
	case RELEASE:
		ended(cause);
		send(RELEASE_COMPLETE);
		null();
		break;
	case RELEASE_COMPLETE:
		ended(cause);
		null();
		break;
	case STATUS_ENQUIRY:
		status(STATUS_ENQUIRY_RESPONSE);
		break;
	case STATUS:
		/* the network has no call: neither have we */
		if (info.call_state == 0) {
			ended(cause);
			null();
		}
		break;
	case SETUP:
	case RESTART:
	case RESTART_ACK:
		/* (not on a call's own reference) */
		expected = false;
		break;
	default:
		/* INFORMATION, NOTIFY, FACILITY, USER INFORMATION:
		   nothing for us in them */
		break;
	}
	if (!expected && before != U11 && before != U19)
		status(WRONG_STATE);
	/* 5.8.7.1: an element that need not be understood is ignored;
	   STATUS with cause 99 tells of it (not for a STATUS, nor while
	   the call clears) */
	else if (info.unknown_ie >= 0 && !clearing && t != STATUS &&
		 state_ != U0)
		status(IE_NONEXISTENT, info.unknown_ie);
}

/* see q931.h */
bool Q931::link_down(u64 now)
{
	if (state_ == U0)
		return false;
	if (state_ != U10) {
		/* (5.8.9 a: cleared internally) */
		ended(TEMPORARY_FAILURE);
		null();
		return false;
	}
	if (timer_ != Timer::T309)
		timer(Timer::T309, T309, now);
	return true;
}

/* see q931.h */
void Q931::link_up(u64 now)
{
	if (timer_ != Timer::T309)
		return;
	timer(Timer::None, 0, now);
	status(NORMAL_UNSPECIFIED);
}

/* see q931.h */
void Q931::status(u8 c, s16 ie)
{
	u8 ies[8];
	s16 k = cause_ie(ies, c, ie);
	ies[k++] = IE_CALL_STATE;
	ies[k++] = 1;
	ies[k++] = state_;
	send(STATUS, ies, k);
}

/* see q931.h */
bool Q931::known(u8 t)
{
	switch (t) {
	case ALERTING: case CALL_PROCEEDING: case PROGRESS: case SETUP:
	case CONNECT: case SETUP_ACK: case CONNECT_ACK:
	case USER_INFORMATION: case DISCONNECT: case RESTART:
	case RESTART_ACK: case RELEASE: case RELEASE_COMPLETE:
	case FACILITY: case NOTIFY: case STATUS_ENQUIRY: case INFORMATION:
	case STATUS:
		return true;
	default:
		return false;
	}
}

/* see q931.h */
void Q931::poll(u64 now)
{
	if (timer_ == Timer::None || now < due_)
		return;
	const Timer t = timer_;
	timer_ = Timer::None;
	switch (t) {
	case Timer::T303:
		if (tries_ < 2) {
			tries_++;
			user_.q931_send(setup_, setup_n_);
			timer(Timer::T303, T303, now);
		} else {
			ended(TIMER_EXPIRY);
			null();
		}
		break;
	case Timer::T305:
		release(NORMAL_CLEARING, now);
		break;
	case Timer::T308:
		if (tries_ < 2) {
			tries_++;
			u8 ies[4];
			send(RELEASE, ies, cause_ie(ies, NORMAL_CLEARING));
			timer(Timer::T308, T308, now);
		} else {
			null();
		}
		break;
	case Timer::T309:
		/* layer 2 did not come back: the call is lost */
		ended(DESTINATION_OUT_OF_ORDER);
		null();
		break;
	case Timer::T313: {
		ended(TIMER_EXPIRY);
		u8 ies[4];
		send(DISCONNECT, ies, cause_ie(ies, TIMER_EXPIRY));
		state_ = U11;
		timer(Timer::T305, T305, now);
		break;
	}
	case Timer::None:
		break;
	}
}

/* see q931.h */
s32 Q931::next_timer_ms(u64 now) const
{
	if (timer_ == Timer::None)
		return -1;
	return due_ > now ? static_cast<s32>(due_ - now) : 0;
}

/* see q931.h: ours, with the flag of the side we are */
void Q931::send(u8 t, const u8 *ies, s16 n)
{
	send_cr(cr_, !ours_, t, ies, n);
}

/* (see send()) */
void Q931::send_cr(u8 cr, bool flag, u8 t, const u8 *ies, s16 n)
{
	u8 out[64];
	if (n > static_cast<s16>(sizeof(out)) - 4)
		n = static_cast<s16>(sizeof(out)) - 4;
	out[0] = PD;
	out[1] = 1;
	out[2] = static_cast<u8>(cr | (flag ? 0x80 : 0));
	out[3] = t;
	if (n > 0)
		memcpy(out + 4, ies, static_cast<size_t>(n));
	user_.q931_send(out, static_cast<s16>(n + 4));
}

/* see q931.h: CCITT's coding, the user's location; for causes 96 and
   99 the element's identifier as the diagnostic (Q.850 Table 1) */
s16 Q931::cause_ie(u8 *p, u8 c, s16 ie)
{
	p[0] = IE_CAUSE;
	p[1] = 2;
	p[2] = 0x80;
	p[3] = static_cast<u8>(0x80 | c);
	if (ie < 0)
		return 4;
	p[1] = 3;
	p[4] = static_cast<u8>(ie);
	return 5;
}

/* see q931.h */
bool Q931::known_ie(u8 id)
{
	switch (id) {
	case 0x00:      /* segmented message */
	case 0x04:      /* bearer capability */
	case 0x08:      /* cause */
	case 0x10:      /* call identity */
	case 0x14:      /* call state */
	case 0x18:      /* channel identification */
	case 0x1C:      /* facility */
	case 0x1E:      /* progress indicator */
	case 0x20:      /* network-specific facilities */
	case 0x27:      /* notification indicator */
	case 0x28:      /* display */
	case 0x29:      /* date/time */
	case 0x2C:      /* keypad facility */
	case 0x34:      /* signal */
	case 0x40:      /* information rate */
	case 0x42:      /* end-to-end transit delay */
	case 0x43:      /* transit delay selection and indication */
	case 0x44:      /* packet layer binary parameters */
	case 0x45:      /* packet layer window size */
	case 0x46:      /* packet size */
	case 0x47:      /* closed user group */
	case 0x4A:      /* reverse charging indication */
	case 0x4C:      /* connected number */
	case 0x4D:      /* connected subaddress */
	case 0x6C:      /* calling party number */
	case 0x6D:      /* calling party subaddress */
	case 0x70:      /* called party number */
	case 0x71:      /* called party subaddress */
	case 0x74:      /* redirecting number */
	case 0x76:      /* redirection number */
	case 0x78:      /* transit network selection */
	case 0x79:      /* restart indicator */
	case 0x7C:      /* low layer compatibility */
	case 0x7D:      /* high layer compatibility */
	case 0x7E:      /* user-user */
	case 0x7F:      /* escape for extension */
		return true;
	default:
		return false;
	}
}

/* see q931.h */
void Q931::timer(Timer t, s32 ms, u64 now)
{
	timer_ = t;
	due_ = now + static_cast<u64>(ms);
}

/* see q931.h */
void Q931::channel(const Info &info)
{
	if (channel_ == 0 && (info.channel == 1 || info.channel == 2)) {
		channel_ = info.channel;
		user_.q931_channel(channel_);
	}
}

/* see q931.h */
void Q931::ended(s16 cause)
{
	if (told_)
		return;
	told_ = true;
	user_.q931_ended(cause);
}

/* see q931.h */
void Q931::release(u8 cause, u64 now, s16 ie)
{
	u8 ies[5];
	send(RELEASE, ies, cause_ie(ies, cause, ie));
	state_ = U19;
	tries_ = 1;
	timer(Timer::T308, T308, now);
}

/* see q931.h */
void Q931::null()
{
	state_ = U0;
	timer_ = Timer::None;
	channel_ = 0;
}

/* see q931.h: one we can take (a bearer of ours, a B-channel, our MSN)
   rings, or is busy with a call up; others are left to the other
   terminals on the bus */
void Q931::setup(u8 cr, const Info &info)
{
	if (!info.bearer || info.bc == Bearer::Other)
		return;
	if (info.channel != 1 && info.channel != 2)
		return;
	if (!msn_.empty() && !info.called_number.empty()) {
		const std::string &c = info.called_number;
		if (c.size() < msn_.size() ||
		    c.compare(c.size() - msn_.size(), msn_.size(), msn_))
			return;
	}
	if (!idle()) {
		u8 ies[4];
		send_cr(cr, true, RELEASE_COMPLETE, ies,
			cause_ie(ies, USER_BUSY));
		return;
	}
	cr_ = cr;
	ours_ = false;
	channel_ = info.channel;
	told_ = false;
	timer_ = Timer::None;
	state_ = U7;
	const u8 ch[] = { IE_CHANNEL, 1, static_cast<u8>(0x88 | channel_) };
	send(ALERTING, ch, sizeof(ch));
	Call c;
	c.bearer = info.bc;
	c.calling = info.calling_number;
	c.withheld = info.withheld;
	c.called = info.called_number;
	c.channel = channel_;
	c.law = info.law ? info.law : law_;
	user_.q931_offered(c);
}

/* see q931.h: Q.931's 5.8.3.2 */
void Q931::stray(u8 cr, bool flag, u8 t)
{
	u8 ies[8];
	switch (t) {
	case RELEASE:
		send_cr(cr, !flag, RELEASE_COMPLETE, nullptr, 0);
		break;
	case RELEASE_COMPLETE:
	case STATUS:
		break;
	case STATUS_ENQUIRY: {
		s16 k = cause_ie(ies, STATUS_ENQUIRY_RESPONSE);
		ies[k++] = IE_CALL_STATE;
		ies[k++] = 1;
		ies[k++] = U0;
		send_cr(cr, !flag, STATUS, ies, k);
		break;
	}
	default:
		send_cr(cr, !flag, RELEASE_COMPLETE, ies,
			cause_ie(ies, INVALID_CALL_REF));
		break;
	}
}

} // namespace dmd
