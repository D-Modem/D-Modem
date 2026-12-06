/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc.cpp - V.ARC's block in V.8, its capabilities and agreement, the
 *               framing layer, the link layer and V.ARC/G.711 (varc.h,
 *               docs/varc-spec-details.md)
 *
 */

#include "varc.h"

#include "g711.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dsp {
namespace varc {

/* the octets of a payload's header: count and pointer (5.5) */
static const s32 HEADER = 3;
/* the pointer when no frame starts in the block */
static const u16 NO_FRAME = 0xFFFF;
/* a frame's octets besides its body: kind, length, FCS */
static const s32 OVERHEAD = 7;

/* See varc.h. */
u16 crc16(const u8 *p, size_t n)
{
	u16 c = 0xFFFF;
	for (size_t i = 0; i < n; i++) {
		c ^= p[i];
		for (s16 k = 0; k < 8; k++)
			c = (c & 1) ? static_cast<u16>((c >> 1) ^ 0x8408) :
				static_cast<u16>(c >> 1);
	}
	return static_cast<u16>(~c);
}

/* See varc.h. */
u32 crc32(const u8 *p, size_t n)
{
	u32 c = 0xFFFFFFFFu;
	for (size_t i = 0; i < n; i++) {
		c ^= p[i];
		for (s16 k = 0; k < 8; k++)
			c = (c & 1) ? (c >> 1) ^ 0xEDB88320u : c >> 1;
	}
	return ~c;
}

/*
 *    The block in V.8
 */

/* the 10 octets of the block (3.1) */
static void block_octets(u8 flags, u8 *f)
{
	static const u8 head[9] = { 0x09, 0xFF, 0xFF, 0x04, 'B', 'i', 'n',
				    'M', 0x01 };
	std::memcpy(f, head, sizeof(head));
	f[9] = flags;
}

/* See varc.h. */
s16 v8_block(u8 flags, u8 *out)
{
	u8 f[10];
	block_octets(flags, f);
	s16 n = 0;
	out[n++] = 0x0F;
	for (s16 b = 0; b < 80; b += 5) {
		u16 v = 0;
		for (s16 i = 0; i < 5; i++)
			v |= static_cast<u16>(((f[(b + i) / 8] >>
						((b + i) % 8)) & 1) << i);
		out[n++] = static_cast<u8>(0x10 | (v & 7) | ((v >> 3) & 3) << 6);
	}
	return n;
}

/* See varc.h. */
bool v8_find(const u8 *msg, s16 n, u8 *flags)
{
	for (s16 i = 0; i < n; i++) {
		if ((msg[i] & 0x1F) != 0x0F)
			continue;
		/* the five bits of each extension octet, into octets */
		u8 f[64] = {};
		s16 nb = 0;
		for (s16 j = i + 1; j < n && (msg[j] & 0x38) == 0x10 &&
				    nb + 5 <= 8 * static_cast<s16>(sizeof(f));
		     j++) {
			u16 v = (msg[j] & 7) | ((msg[j] >> 6) & 3) << 3;
			for (s16 k = 0; k < 5; k++, nb++)
				f[nb / 8] |= static_cast<u8>(((v >> k) & 1)
							     << (nb % 8));
		}
		/* the blocks: length, country, provider, the rest */
		s16 nf = nb / 8;
		for (s16 p = 0; p < nf && f[p]; p += f[p] + 1) {
			s16 e = p + 1 + f[p];
			if (e > nf)
				break;
			if (f[p] != 9 || f[p + 1] != 0xFF || f[p + 2] != 0xFF ||
			    f[p + 3] != 4 || std::memcmp(&f[p + 4], "BinM", 4))
				continue;
			if (f[p + 8] != 0x01)
				continue;
			if (flags)
				*flags = f[p + 9];
			return true;
		}
	}
	return false;
}

/*
 *    The handshake's messages and the agreement
 */

/* See varc.h. */
void Caps::encode(u8 *out) const
{
	out[0] = static_cast<u8>((two_wire ? 1 : 0) | (line & 3) << 2 |
				 (fit & 15) << 4);
	out[1] = mod;
	out[2] = channels;
	for (s16 i = 0; i < 3; i++) {
		out[3 + i] = static_cast<u8>(rx_rate >> (8 * i));
		out[6 + i] = static_cast<u8>(tx_rate >> (8 * i));
		out[9 + i] = static_cast<u8>(baud >> (8 * i));
	}
}

/* See varc.h. */
bool Caps::decode(const u8 *p, Caps *c)
{
	if (p[0] & 2 || p[1] > MOD_PCM)
		return false;
	auto three = [p](s16 at) {
		return static_cast<u32>(p[at]) | static_cast<u32>(p[at + 1])
			<< 8 | static_cast<u32>(p[at + 2]) << 16;
	};
	c->two_wire = p[0] & 1;
	c->line = (p[0] >> 2) & 3;
	c->fit = p[0] >> 4;
	c->mod = p[1];
	c->channels = p[2];
	c->rx_rate = three(3);
	c->tx_rate = three(6);
	c->baud = three(9);
	return true;
}

/* See varc.h. */
bool pair_rates(u32 a, u32 b, u32 *low, u32 *times)
{
	u32 lo = std::min(a, b), hi = std::max(a, b);
	if (!lo || hi % lo || hi / lo > 16)
		return false;
	*low = lo;
	*times = a / lo;
	return true;
}

/* See varc.h. */
u8 agree(const Caps &own, const Caps &far)
{
	u32 send_hz, send_times, hear_hz, hear_times;
	if (!pair_rates(own.tx_rate, far.rx_rate, &send_hz, &send_times) ||
	    !pair_rates(own.rx_rate, far.tx_rate, &hear_hz, &hear_times))
		return NO_MODE;
	u8 mod = own.mod == far.mod ? own.mod : static_cast<u8>(MOD_DMT);
	bool able = own.rx_rate == own.tx_rate && far.rx_rate == far.tx_rate;
	bool packets = own.line != L_WAVE && far.line != L_WAVE;
	bool two_wire = able && !packets;
	bool direct = own.line != L_WAVE && own.line == far.line &&
		send_times == 1 && hear_times == 1 && send_hz == hear_hz;
	auto is_g711 = [](u8 l) { return l == L_ALAW || l == L_ULAW; };
	bool g711 = is_g711(own.line) && is_g711(far.line);
	bool locked = mod == MOD_PCM && g711 && send_times == 1 &&
		hear_times == 1 && send_hz == 8000 && hear_hz == 8000 &&
		!own.baud && !far.baud;
	return static_cast<u8>(mod | (two_wire ? SEL_TWO_WIRE : 0) |
			       (direct ? SEL_DIRECT : 0) |
			       (locked ? SEL_LOCKED : 0));
}

/* See varc.h. */
std::vector<u8> message(u8 type, const Caps *caps, u8 sel)
{
	std::vector<u8> m(1, static_cast<u8>(type | 0x10));
	if (caps && (type == M_CL || type == M_MS)) {
		u8 c[CAPS_OCTETS];
		caps->encode(c);
		m.insert(m.end(), c, c + CAPS_OCTETS);
		if (type == M_MS)
			m.push_back(sel);
	}
	return m;
}

/*
 *    The framing layer
 */

/* See varc.h. */
bool Layout::init(s32 c, s32 p)
{
	len.clear();
	room = c;
	check = p;
	payload = 0;
	if (c < p + 11 || p < 0 || p > ReedSolomon::MAX_CHECK)
		return false;
	s32 w = (c + 254) / 255;
	for (s32 i = 0; i < w; i++) {
		s32 n = c / w + (i < c % w ? 1 : 0);
		if (n <= p + 1)
			return false;
		len.push_back(n);
		payload += n - p;
	}
	return true;
}

/* See varc.h. */
void scramble(u8 *p, size_t n)
{
	u16 r = 0x4A80;
	for (size_t i = 0; i < n; i++) {
		u8 m = 0;
		for (s16 k = 0; k < 8; k++) {
			u16 b = ((r >> 14) ^ (r >> 13)) & 1;
			r = static_cast<u16>(((r << 1) | b) & 0x7FFF);
			m = static_cast<u8>(m << 1 | b);
		}
		p[i] ^= m;
	}
}

/* the line's place of octet i of codeword w: the codewords go one
   column at a time (5.3) */
static void order(const Layout &l, std::vector<std::vector<s32>> *at)
{
	at->assign(l.len.size(), std::vector<s32>());
	s32 longest = 0, k = 0;
	for (s32 n : l.len)
		longest = std::max(longest, n);
	for (s32 i = 0; i < longest; i++)
		for (size_t w = 0; w < l.len.size(); w++)
			if (i < l.len[w])
				(*at)[w].push_back(k++);
}

/* See varc.h. */
std::vector<u8> Packer::frame(u8 kind, const u8 *body, size_t n)
{
	std::vector<u8> f;
	f.reserve(n + OVERHEAD);
	f.push_back(kind);
	f.push_back(static_cast<u8>(n));
	f.push_back(static_cast<u8>(n >> 8));
	f.insert(f.end(), body, body + n);
	u32 c = crc32(f.data(), f.size());
	for (s16 i = 0; i < 4; i++)
		f.push_back(static_cast<u8>(c >> (8 * i)));
	return f;
}

/* See varc.h. */
void Packer::push(u8 kind, const u8 *body, size_t n)
{
	ordinary_.push_back(frame(kind, body, n));
}

/* See varc.h. */
void Packer::push_urgent(u8 kind, const u8 *body, size_t n)
{
	urgent_.push_back(frame(kind, body, n));
}

/* See varc.h. */
size_t Packer::backlog() const
{
	size_t n = carried_.size();
	for (const auto &f : urgent_)
		n += f.size();
	for (const auto &f : ordinary_)
		n += f.size();
	return n;
}

/* See varc.h. */
const ReedSolomon &Packer::code(s32 n, s32 p)
{
	auto &c = codes_[n * 256 + p];
	if (!c) {
		c.reset(new ReedSolomon());
		c->init(static_cast<s16>(n), static_cast<s16>(n - p));
	}
	return *c;
}

/* See varc.h. */
void Packer::fill(const Layout &l, u8 *line)
{
	const size_t room = static_cast<size_t>(l.payload);
	std::vector<u8> pay;
	pay.reserve(room);
	pay.push_back(count_++);
	pay.push_back(0xFF);
	pay.push_back(0xFF);
	size_t take = std::min(carried_.size(), room - HEADER);
	pay.insert(pay.end(), carried_.begin(), carried_.begin() +
		   static_cast<long>(take));
	carried_.erase(carried_.begin(), carried_.begin() +
		       static_cast<long>(take));
	u16 pointer = NO_FRAME;
	while (carried_.empty() && pay.size() < room) {
		std::vector<u8> f;
		if (!urgent_.empty()) {
			f = std::move(urgent_.front());
			urgent_.pop_front();
		} else if (!ordinary_.empty()) {
			f = std::move(ordinary_.front());
			ordinary_.pop_front();
		} else {
			break;
		}
		if (pointer == NO_FRAME)
			pointer = static_cast<u16>(pay.size() - HEADER);
		size_t k = std::min(f.size(), room - pay.size());
		pay.insert(pay.end(), f.begin(), f.begin() +
			   static_cast<long>(k));
		carried_.assign(f.begin() + static_cast<long>(k), f.end());
	}
	pay[1] = static_cast<u8>(pointer);
	pay[2] = static_cast<u8>(pointer >> 8);
	if (pay.size() < room)
		pay.push_back(0);
	while (pay.size() < room) {
		filler_ = filler_ * 1664525u + 1013904223u;
		pay.push_back(static_cast<u8>(filler_ >> 24));
	}
	std::vector<std::vector<s32>> at;
	order(l, &at);
	size_t from = 0;
	u8 cw[ReedSolomon::MAX_N];
	for (size_t w = 0; w < l.len.size(); w++) {
		s32 n = l.len[w], k = n - l.check;
		std::memcpy(cw, &pay[from], static_cast<size_t>(k));
		if (l.check)
			code(n, l.check).encode(cw, cw);
		for (s32 i = 0; i < n; i++)
			line[at[w][static_cast<size_t>(i)]] = cw[i];
		from += static_cast<size_t>(k);
	}
	scramble(line, static_cast<size_t>(l.room));
}

/* See varc.h. */
const ReedSolomon &Unpacker::code(s32 n, s32 p)
{
	auto &c = codes_[n * 256 + p];
	if (!c) {
		c.reset(new ReedSolomon());
		c->init(static_cast<s16>(n), static_cast<s16>(n - p));
	}
	return *c;
}

/* See varc.h. */
void Unpacker::lost()
{
	partial_.clear();
	have_expect_ = false;
}

/* See varc.h. */
bool Unpacker::pop(u8 *kind, std::vector<u8> *body)
{
	if (frames_.empty())
		return false;
	*kind = frames_.front().first;
	*body = std::move(frames_.front().second);
	frames_.pop_front();
	return true;
}

/* See varc.h. */
size_t Unpacker::gather(const u8 *p, size_t n)
{
	size_t used = 0;
	while (used < n) {
		size_t want = HEADER;
		if (partial_.size() >= 3) {
			size_t len = partial_[1] | partial_[2] << 8;
			if (len > static_cast<size_t>(MAX_BODY)) {
				partial_.clear();
				bad_frames_++;
				return n;
			}
			want = len + OVERHEAD;
		}
		size_t k = std::min(want - partial_.size(), n - used);
		partial_.insert(partial_.end(), p + used, p + used + k);
		used += k;
		if (partial_.size() >= 3) {
			size_t len = partial_[1] | partial_[2] << 8;
			if (len <= static_cast<size_t>(MAX_BODY) &&
			    partial_.size() == len + OVERHEAD) {
				u32 c = crc32(partial_.data(), len + 3);
				u32 got = static_cast<u32>(partial_[len + 3]) |
					static_cast<u32>(partial_[len + 4]) << 8 |
					static_cast<u32>(partial_[len + 5]) << 16 |
					static_cast<u32>(partial_[len + 6]) << 24;
				if (c == got)
					frames_.emplace_back(
						partial_[0],
						std::vector<u8>(partial_.begin() + 3,
							partial_.begin() + 3 +
							static_cast<long>(len)));
				else
					bad_frames_++;
				partial_.clear();
				return used;
			}
		}
	}
	return used;
}

/* See varc.h. */
Decoded Unpacker::take(const u8 *line_in, const Layout &l, const u8 *erased)
{
	Decoded d;
	u32 bad = bad_frames_;
	std::vector<u8> line(line_in, line_in + l.room);
	scramble(line.data(), line.size());
	std::vector<std::vector<s32>> at;
	order(l, &at);
	std::vector<u8> pay;
	pay.reserve(static_cast<size_t>(l.payload));
	size_t good = static_cast<size_t>(-1);
	d.words = static_cast<s32>(l.len.size());
	u8 cw[ReedSolomon::MAX_N], er[ReedSolomon::MAX_N];
	for (size_t w = 0; w < l.len.size(); w++) {
		s32 n = l.len[w];
		bool holes = false;
		for (s32 i = 0; i < n; i++) {
			s32 a = at[w][static_cast<size_t>(i)];
			cw[i] = line[static_cast<size_t>(a)];
			er[i] = erased ? erased[a] : 0;
			holes = holes || er[i];
		}
		bool ok;
		if (l.check) {
			s16 r = code(n, l.check).decode(cw, holes ? er : nullptr);
			ok = r >= 0;
			if (ok)
				d.corrected += r;
		} else {
			ok = !holes;
		}
		if (!ok) {
			d.failed++;
			good = std::min(good, pay.size());
		}
		pay.insert(pay.end(), cw, cw + n - l.check);
	}
	good = std::min(good, pay.size());
	if (good < static_cast<size_t>(HEADER)) {
		lost();
	} else {
		u8 count = pay[0];
		u16 pointer = static_cast<u16>(pay[1] | pay[2] << 8);
		const u8 *body = pay.data() + HEADER;
		size_t blen = good - HEADER;
		size_t fresh = pointer == NO_FRAME ? static_cast<size_t>(-1) :
			pointer;
		size_t a = 0;
		if (have_expect_ && expect_ == count && !partial_.empty()) {
			size_t end = std::min(fresh, blen);
			gather(body, end);
			a = end;
		} else {
			partial_.clear();
		}
		if (fresh <= blen) {
			if (a != fresh)
				partial_.clear();
			a = fresh;
			while (a < blen) {
				if (partial_.empty() && body[a] == 0)
					break;
				a += gather(body + a, blen - a);
			}
		}
		if (good == pay.size()) {
			have_expect_ = true;
			expect_ = static_cast<u8>(count + 1);
		} else {
			lost();
		}
	}
	/* with no code, a frame that fails its FCS is a failed codeword */
	if (!l.check && bad_frames_ > bad)
		d.failed = std::max(d.failed, 1);
	return d;
}

/*
 *    The link layer
 */

/* See varc.h. */
std::vector<u8> Table::encode() const
{
	std::vector<u8> o;
	o.push_back(check);
	o.push_back(static_cast<u8>(entries.size()));
	o.push_back(static_cast<u8>(entries.size() >> 8));
	for (size_t i = 0; i < entries.size();) {
		size_t j = i;
		while (j < entries.size() && j - i < 255 &&
		       entries[j] == entries[i])
			j++;
		o.push_back(static_cast<u8>(j - i));
		o.push_back(entries[i]);
		i = j;
	}
	return o;
}

/* See varc.h. */
bool Table::decode(const u8 *p, size_t n, Table *t)
{
	if (n < 3)
		return false;
	t->check = p[0];
	size_t count = p[1] | p[2] << 8;
	t->entries.clear();
	for (size_t i = 3; i + 1 < n && t->entries.size() < count; i += 2) {
		if (!p[i])
			return false;
		t->entries.insert(t->entries.end(), p[i], p[i + 1]);
	}
	return t->entries.size() == count;
}

/* See varc.h. */
const Code CODES[7] = {
	{ 1.0, 11.5 }, { 0.99, 10.0 }, { 0, 8.0 }, { 0.75, 5.0 },
	{ 0.5, 3.0 }, { 0.33, 2.0 }, { 0.25, 1.5 },
};

/* See varc.h. */
u8 checks_for(double rate, s32 capacity)
{
	if (rate > 0.995)
		return 0;
	if (rate > 0.97)
		return 2;
	s32 words = std::max<s32>(1, (capacity + 254) / 255);
	s32 n = capacity / words;
	s32 c = static_cast<s32>(std::lround((1 - rate) * n));
	c = std::max(16, std::min(c, std::max(n - 8, 16)));
	return static_cast<u8>(std::min(c, 246));
}

/* See varc.h. */
void Arq::write(const u8 *p, size_t n)
{
	std::vector<u8> line;
	squeeze.write(p, n, &line);
	outbox_.insert(outbox_.end(), line.begin(), line.end());
}

/* See varc.h. */
void Arq::read(std::vector<u8> *out)
{
	squeeze.read(inbox_.data(), inbox_.size(), out);
	inbox_.clear();
}

/* See varc.h. */
void Arq::on_squeeze(const std::vector<u8> &body)
{
	std::vector<u8> ready;
	squeeze.hear(body.data(), body.size(), &ready);
	outbox_.insert(outbox_.end(), ready.begin(), ready.end());
}

/* the little-endian u32 at p */
static u32 le32(const u8 *p)
{
	return static_cast<u32>(p[0]) | static_cast<u32>(p[1]) << 8 |
		static_cast<u32>(p[2]) << 16 | static_cast<u32>(p[3]) << 24;
}

/* v to 4 octets at the end of o, low octet first */
static void put32(std::vector<u8> *o, u32 v)
{
	for (s16 i = 0; i < 4; i++)
		o->push_back(static_cast<u8>(v >> (8 * i)));
}

/* See varc.h. */
bool Arq::next_frame(u64 now, size_t chunk, u8 *kind, std::vector<u8> *body)
{
	body->clear();
	if (ack_due_) {
		ack_due_ = false;
		put32(body, expected_);
		if (!held_.empty()) {
			u32 span = held_.rbegin()->first - expected_;
			size_t n = std::min<size_t>((span + 7) / 8, WINDOW / 8);
			std::vector<u8> map(n, 0);
			for (const auto &h : held_) {
				size_t i = h.first - expected_ - 1;
				if (i / 8 < map.size())
					map[i / 8] |= static_cast<u8>(1 << (i % 8));
			}
			body->insert(body->end(), map.begin(), map.end());
		}
		*kind = K_ACK;
		return true;
	}
	if (squeeze.say(now, fs_, body)) {
		*kind = K_SQUEEZE;
		return true;
	}
	u64 patience = static_cast<u64>(2 * srtt_ + 0.05 * fs_);
	u64 quick = static_cast<u64>(srtt_);
	for (auto &s : unacked_) {
		u64 waited = now > s.last ? now - s.last : 0;
		if (!s.acked && (waited > patience ||
				 (s.overtaken && waited > quick))) {
			s.last = now;
			s.sends++;
			s.overtaken = false;
			resent++;
			*body = s.body;
			*kind = K_DATA;
			return true;
		}
	}
	if (outbox_.empty() || unacked_.size() >= WINDOW)
		return false;
	size_t take = std::min({ outbox_.size(), chunk,
				 static_cast<size_t>(CHUNK) });
	put32(body, next_seq_);
	body->insert(body->end(), outbox_.begin(), outbox_.begin() +
		     static_cast<long>(take));
	outbox_.erase(outbox_.begin(), outbox_.begin() + static_cast<long>(take));
	unacked_.push_back(Sent{ next_seq_, *body, now, now, 1, false, false });
	next_seq_++;
	*kind = K_DATA;
	return true;
}

/* See varc.h. */
void Arq::on_data(const std::vector<u8> &body)
{
	if (body.size() < 4)
		return;
	ack_due_ = true;
	u32 seq = le32(body.data());
	if (seq - expected_ >= WINDOW)
		return;
	if (!held_.count(seq))
		held_[seq] = std::vector<u8>(body.begin() + 4, body.end());
	for (auto it = held_.find(expected_); it != held_.end();
	     it = held_.find(expected_)) {
		inbox_.insert(inbox_.end(), it->second.begin(),
			      it->second.end());
		held_.erase(it);
		expected_++;
	}
}

/* See varc.h. */
void Arq::on_ack(u64 now, const std::vector<u8> &body)
{
	if (body.size() < 4)
		return;
	u32 exp = le32(body.data());
	const u8 *map = body.data() + 4;
	size_t mlen = body.size() - 4;
	bool any = false;
	u32 highest = 0;
	for (auto &s : unacked_) {
		u32 behind = exp - s.seq;
		bool has;
		if (behind != 0 && behind < 0x80000000u) {
			has = true;
		} else {
			u32 i = s.seq - exp;
			has = i >= 1 && (i - 1) / 8 < mlen &&
				(map[(i - 1) / 8] >> ((i - 1) % 8)) & 1;
		}
		if (has && !s.acked) {
			s.acked = true;
			if (s.sends == 1) {
				double rtt = static_cast<double>(now - s.first);
				srtt_ += (rtt - srtt_) / 8;
			}
		}
		if (has) {
			any = true;
			highest = s.seq;
		}
	}
	if (any)
		for (auto &s : unacked_)
			if (!s.acked && highest - s.seq < 0x80000000u)
				s.overtaken = true;
	while (!unacked_.empty() && unacked_.front().acked)
		unacked_.pop_front();
}

/*
 *    V.ARC/G.711
 */

/* See varc.h. */
void g711_sync(u8 mark, u8 *out)
{
	u32 x = 0x3C5AA5C3u ^ (mark * 0x9E3779B9u);
	s32 n = 0;
	while (n < G711_SYNC) {
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		u8 o = static_cast<u8>(x >> 8);
		if (o != 0xFF && o != 0x7F && o != 0xD5 && o != 0x55)
			out[n++] = o;
	}
}

/* the layout of V.ARC/G.711 with p check octets */
static Layout g711_layout(u8 p)
{
	Layout l;
	l.init(G711_BLOCK, p);
	return l;
}

/* See varc.h. */
bool G711Tx::wants(Layout *l) const
{
	if (!wanting_)
		return false;
	*l = g711_layout(check_[id_ & 3]);
	return true;
}

/* See varc.h. */
void G711Tx::give(const u8 *line)
{
	std::memcpy(block_, line, G711_BLOCK);
	wanting_ = false;
}

/* See varc.h. */
u8 G711Tx::next_octet()
{
	static u8 sync[4][G711_SYNC];
	static bool made = false;
	if (!made) {
		for (u8 m = 0; m < 4; m++)
			g711_sync(m, sync[m]);
		made = true;
	}
	u8 o;
	if (at_ < G711_SYNC)
		o = sync[id_ & 3][at_];
	else
		o = wanting_ ? G711_FILL : block_[at_ - G711_SYNC];
	if (++at_ == G711_SYNC + G711_BLOCK) {
		at_ = 0;
		if (next_ >= 0) {
			id_ = static_cast<u8>(next_);
			next_ = -1;
		}
		wanting_ = true;
	}
	return o;
}

/* See varc.h. */
void G711Tx::adopt(u8 mark, const Table &t)
{
	mark &= 3;
	if (mark)
		check_[mark] = t.check;
	next_ = mark;
}

/* See varc.h. */
void G711Rx::init(bool alaw)
{
	*this = G711Rx();
	quiet_ = alaw ? 0xD5 : 0xFF;
	blind_ = !alaw;
	light_ = alaw ? 0 : 16;
	for (u8 m = 0; m < 4; m++)
		g711_sync(m, sync_[m]);
	std::fill_n(recent_, G711_SYNC, quiet_);
}

/* See varc.h: the mark of the sync word that the last codewords are,
   -1 for none */
s16 G711Rx::word() const
{
	u8 newest = recent_[(recent_at_ + G711_SYNC - 1) % G711_SYNC];
	for (u8 m = 0; m < 4; m++) {
		if (sync_[m][G711_SYNC - 1] != newest)
			continue;
		s32 i = 0;
		while (i < G711_SYNC &&
		       recent_[(recent_at_ + i) % G711_SYNC] == sync_[m][i])
			i++;
		if (i == G711_SYNC)
			return m;
	}
	return -1;
}

/* ask for the full code, if that is not what was asked for last */
void G711Rx::strong()
{
	clean_ = 0;
	if (asked_ != G711_FULL) {
		asked_ = G711_FULL;
		proposal_ = Table{ G711_FULL, { 8 } };
		have_proposal_ = true;
	}
}

/* a sync word of mark: a block follows */
void G711Rx::found(u8 mark)
{
	id_ = mark;
	missed_ = 0;
	in_block_ = true;
	block_.clear();
	between_ = 0;
	syncs++;
	if (!proposed_) {
		proposed_ = true;
		proposal_ = Table{ G711_FULL, { 8 } };
		have_proposal_ = true;
	}
}

/* a whole block: its erasures, the table it asks for, the block to
   take() */
void G711Rx::finish()
{
	Arrived a;
	a.erased.assign(G711_BLOCK, 0);
	s32 run = 0;
	bool hole = false;
	for (s32 i = 0; i < G711_BLOCK; i++) {
		run = block_[static_cast<size_t>(i)] == quiet_ ? run + 1 : 0;
		hole = hole || run >= G711_HOLE;
		if (blind_ && block_[static_cast<size_t>(i)] == quiet_) {
			a.erased[static_cast<size_t>(i)] = 1;
		} else if (run == G711_HOLE) {
			for (s32 k = i + 1 - G711_HOLE; k <= i; k++)
				a.erased[static_cast<size_t>(k)] = 1;
		} else if (run > G711_HOLE) {
			a.erased[static_cast<size_t>(i)] = 1;
		}
	}
	blocks++;
	for (u8 e : a.erased)
		erased += e;
	if (hole) {
		strong();
	} else if (++clean_ >= G711_CLEAN && asked_ != light_) {
		asked_ = light_;
		proposal_ = Table{ light_, { 8 } };
		have_proposal_ = true;
	}
	a.layout = g711_layout(check_[(id_ < 0 ? 0 : id_) & 3]);
	a.line = std::move(block_);
	block_.clear();
	arrived_.push_back(std::move(a));
}

/* See varc.h. */
void G711Rx::feed_octet(u8 octet)
{
	/* mu-law's other zero is read as silence (7.2) */
	if (blind_ && octet == 0x7F)
		octet = 0xFF;
	recent_[recent_at_] = octet;
	recent_at_ = (recent_at_ + 1) % G711_SYNC;
	if (in_block_) {
		block_.push_back(octet);
		if (static_cast<s32>(block_.size()) == G711_BLOCK) {
			in_block_ = false;
			finish();
			between_ = G711_SYNC;
		}
		return;
	}
	if (between_ > 0) {
		if (--between_ > 0)
			return;
		s16 m = word();
		if (m >= 0) {
			found(static_cast<u8>(m));
			return;
		}
		bool quiet = false;
		for (s32 i = 0; i < G711_SYNC; i++)
			quiet = quiet || recent_[i] == quiet_;
		if (quiet && missed_ < G711_MISSED) {
			missed_++;
			in_block_ = true;
			block_.clear();
		} else {
			losses++;
			id_ = -1;
			Arrived a;
			a.lost = true;
			arrived_.push_back(std::move(a));
		}
		return;
	}
	s16 m = word();
	if (m >= 0)
		found(static_cast<u8>(m));
}

/* See varc.h. */
bool G711Rx::take(Arrived *a)
{
	if (arrived_.empty())
		return false;
	*a = std::move(arrived_.front());
	arrived_.pop_front();
	return true;
}

/* See varc.h. */
bool G711Rx::proposal(Table *t)
{
	if (!have_proposal_)
		return false;
	have_proposal_ = false;
	*t = proposal_;
	return true;
}

/* See varc.h. */
void G711Rx::expect(u8 mark, const Table &t)
{
	if (mark & 3)
		check_[mark & 3] = t.check;
}

/* the payload bit/s of V.ARC/G.711 with p check octets */
static s32 g711_bps(u8 p)
{
	return g711_layout(p).payload * 8 * 8;
}

/* See varc.h. */
s32 G711Tx::bps() const
{
	return g711_bps(check());
}

/* See varc.h. */
Health G711Rx::health() const
{
	Health h;
	h.locked = h.steady = id_ >= 0;
	h.snr_db = h.locked ? 50 : 0;
	return h;
}

/* See varc.h. */
s32 G711Rx::bps() const
{
	return id_ < 0 ? 0 : g711_bps(check_[id_ & 3]);
}

/* See varc.h. */
std::vector<u8> Report::encode() const
{
	return { 1, level, peak, static_cast<u8>(clipped),
		 static_cast<u8>(clipped >> 8), static_cast<u8>(snr),
		 static_cast<u8>(snr >> 8), trim };
}

/* See varc.h. */
bool Report::decode(const u8 *p, size_t n, Report *r)
{
	if (n < 8 || p[0] != 1)
		return false;
	r->level = p[1];
	r->peak = p[2];
	r->clipped = static_cast<u16>(p[3] | p[4] << 8);
	r->snr = static_cast<u16>(p[5] | p[6] << 8);
	r->trim = p[7];
	return true;
}

/*
 *    The station (6)
 */

/* the full scale of a level, as a REPORT counts it */
static const double FULL_SCALE = 0.999;
/* the level control (6.6): the peak to aim at, the most reduction, the
   peak under which some of the reduction comes back off, all dB */
static const double PEAK_AIM_DB = -4.0;
static const double MOST_TRIM_DB = 60.0;
static const double PEAK_LOW_DB = -14.0;
/* a table gets lower when one codeword in this many fails */
static const u64 FAILED_ONE_IN = 25;

/* See varc.h. */
void Station::init(std::unique_ptr<Sender> tx, std::unique_ptr<Receiver> rx,
		   double fs, LineKind line)
{
	fs_ = fs;
	arq.set_rate(fs);
	change(std::move(tx), std::move(rx), line);
}

/* See varc.h. */
void Station::change(std::unique_ptr<Sender> tx, std::unique_ptr<Receiver> rx,
		     LineKind line)
{
	line_ = line;
	tx_ = std::move(tx);
	rx_ = std::move(rx);
	packer_ = Packer();
	unpacker_ = Unpacker();
	mode_at_ = now_;
	first_sync_ = 0;
	next_mark_ = 1;
	offered_ = false;
	lost_run_ = 0;
	wants_reset_ = false;
	silent_for_ = 0;
	starved_since_ = -1;
	trouble_ = 0;
	words_lately_ = failed_lately_ = 0;
	proposed_at_ = weighed_at_ = 0;
	/* a REPORT of the mode before is not acted on */
	trimmed_at_ = std::max<u64>(now_, 1);
	level_owed_ = false;
	sq_ = peak_ = 0;
	clip_ = heard_ = 0;
	report_owed_ = false;
	if (trim_db_ > 0)
		tx_->trim(trim_db_);
}

/* See varc.h. */
void Station::trim_at_least(double db)
{
	double was = floor_db_, trim = trim_db_;
	floor_db_ = db;
	if (trim < db || (db < was && trim <= was))
		trim = db;
	if (std::fabs(trim - trim_db_) < 0.01)
		return;
	trim_db_ = trim;
	tx_->trim(trim);
}

/* in into the measure of the second, and the REPORT at its end (6.6) */
void Station::measure(double in)
{
	double v = in;
	if (line_ == LineKind::MU || line_ == LineKind::ALAW)
		v = g711::decode(line_ == LineKind::ALAW,
				 static_cast<u8>(in)) / 32768.0;
	double mag = std::fabs(v);
	sq_ += v * v;
	peak_ = std::max(peak_, mag);
	clip_ += mag >= (line_ == LineKind::WAVE ? FULL_SCALE :
			 32124.0 / 32768) ? 1 : 0;
	if (++heard_ < static_cast<u32>(fs_))
		return;
	auto db2 = [](double x) {
		double d = 20 * std::log10(std::max(x, 1e-7));
		d = std::min(0.0, std::max(-127.5, d));
		return static_cast<u8>(-2 * d + 0.5);
	};
	Health h = rx_->health();
	here_.level = db2(std::sqrt(sq_ / heard_));
	here_.peak = db2(peak_);
	here_.clipped = static_cast<u16>(std::min<u32>(clip_, 65535));
	here_.snr = h.steady ? static_cast<u16>(std::min(6553.5,
		std::max(0.0, h.snr_db)) * 10 + 0.5) : 0;
	here_.trim = static_cast<u8>(std::min(255.0, 2 * trim_db_ + 0.5));
	report_owed_ = true;
	sq_ = peak_ = 0;
	clip_ = heard_ = 0;
}

/* what the far end hears: a lower level when it hears clipped peaks, a
   higher one (to the level of the mode) when it has much room; each
   change restarts the line from mark 0 (6.6) */
void Station::mind_level(const Report &r)
{
	if (rx_->direct())
		return;
	if (trimmed_at_ && now_ - trimmed_at_ < static_cast<u64>(3 * fs_))
		return;
	double peak = -r.peak / 2.0, level = -r.level / 2.0;
	double change = 0;
	if (r.clipped > 0 || peak > -1.0) {
		double over = r.clipped > 100 ? 9.0 : 3.0;
		change = std::max(0.0, peak - PEAK_AIM_DB) +
			(r.clipped > 0 ? over : 0.0);
	} else if (trim_db_ > 0 && peak < PEAK_LOW_DB && level > -60) {
		change = -std::min(PEAK_AIM_DB - 2.0 - peak, trim_db_);
	}
	double trim = std::min(MOST_TRIM_DB, std::max(floor_db_,
						      trim_db_ + change));
	if (std::fabs(trim - trim_db_) < 0.5)
		return;
	trim_db_ = trim;
	trimmed_at_ = std::max<u64>(now_, 1);
	tx_->trim(trim);
	tx_->reset();
	level_owed_ = true;
	levels++;
}

/* one sample off the line and what follows from it */
void Station::hear(double in)
{
	rx_->feed(in);
	if (rx_->id() >= 0 && !first_sync_)
		first_sync_ = std::max<u64>(now_ - mode_at_, 1);
	Table t;
	if (rx_->proposal(&t)) {
		/* never the mark that arrives now (6.3) */
		auto after = [](u8 m) { return static_cast<u8>(m + 1 >= 4 ? 1 :
							       m + 1); };
		u8 mark = rx_->id() == next_mark_ ? after(next_mark_) :
			next_mark_;
		next_mark_ = after(mark);
		rx_->expect(mark, t);
		offered_ = true;
		offered_mark_ = mark;
		offered_table_ = t;
		proposed_at_ = now_;
		proposals++;
	}
	Arrived a;
	while (rx_->take(&a)) {
		if (a.lost) {
			lost++;
			lost_run_++;
			unpacker_.lost();
			continue;
		}
		Decoded d = unpacker_.take(a.line.data(), a.layout,
					   a.erased.empty() ? nullptr :
					   a.erased.data());
		blocks++;
		words += static_cast<u64>(d.words);
		failed += static_cast<u64>(d.failed);
		corrected += static_cast<u64>(d.corrected);
		words_lately_ += static_cast<u64>(d.words);
		failed_lately_ += static_cast<u64>(d.failed);
		lost_run_ = 0;
		trouble_ = d.failed ? trouble_ + 4 : std::max(0, trouble_ - 1);
		if (d.failed * 4 >= d.words * 3) {
			if (starved_since_ < 0)
				starved_since_ = static_cast<s64>(now_);
		} else {
			starved_since_ = -1;
		}
		if (d.failed && rx_->direct())
			rx_->back_off(0);
	}
	bool own = hears_loaded();
	silent_for_++;
	if (rx_->id() > 0 && silent_for_ > static_cast<u64>(fs_ * 2.5)) {
		/* no frame for 2.5 s on a table other than mark 0 (6.4) */
		resets++;
		silent_for_ = 0;
		starved_since_ = -1;
		trouble_ = 0;
		offered_ = false;
		wants_reset_ = true;
		tx_->reset();
		rx_->remeasure(own ? 3.0 : 0.0);
	} else if (own && starved_since_ >= 0 &&
		   now_ - static_cast<u64>(starved_since_) >
		   static_cast<u64>(fs_)) {
		/* nearly all codewords fail for 1 s (6.4) */
		resets++;
		starved_since_ = -1;
		trouble_ = 0;
		offered_ = false;
		wants_reset_ = true;
		tx_->reset();
		rx_->remeasure(3.0);
	} else if (trouble_ >= 12 && own &&
		   now_ - std::max(proposed_at_, weighed_at_) >
		   static_cast<u64>(2 * fs_)) {
		/* codewords fail now and then: a lower table when one in
		   FAILED_ONE_IN fails */
		bool many = failed_lately_ * FAILED_ONE_IN >= words_lately_;
		trouble_ = 0;
		words_lately_ = failed_lately_ = 0;
		weighed_at_ = now_;
		if (many)
			rx_->back_off(1.5);
	}
	if (rx_->id() == 0)
		wants_reset_ = false;
	u8 kind;
	std::vector<u8> body;
	Report r;
	while (unpacker_.pop(&kind, &body)) {
		silent_for_ = 0;
		switch (kind) {
		case K_TABLE:
			if (body.size() >= 1 && body[0] >= 1 && body[0] <= 3 &&
			    body[0] != tx_->id() &&
			    Table::decode(body.data() + 1, body.size() - 1, &t))
				tx_->adopt(body[0], t);
			break;
		case K_RESET:
			if (tx_->id() != 0)
				tx_->reset();
			break;
		case K_REPORT:
			if (Report::decode(body.data(), body.size(), &r))
				mind_level(r);
			break;
		case K_LEVEL:
			rx_->remeasure(0);
			offered_ = false;
			break;
		case K_DATA:
			arq.on_data(body);
			break;
		case K_ACK:
			arq.on_ack(now_, body);
			break;
		case K_SQUEEZE:
			arq.on_squeeze(body);
			break;
		default:
			break;
		}
	}
}

/* the next sample to the line */
double Station::speak()
{
	Layout l;
	if (tx_->wants(&l)) {
		if (!packer_.urgent_waiting()) {
			if (lost_run_ >= 2 || wants_reset_) {
				packer_.push_urgent(K_RESET, nullptr, 0);
			} else if (offered_ && rx_->id() != offered_mark_) {
				std::vector<u8> b(1, offered_mark_);
				std::vector<u8> e = offered_table_.encode();
				b.insert(b.end(), e.begin(), e.end());
				packer_.push_urgent(K_TABLE, b.data(), b.size());
			}
			/* LEVEL on mark 0, which the far end reads at any
			   level */
			if (level_owed_ && tx_->id() == 0) {
				level_owed_ = false;
				packer_.push_urgent(K_LEVEL, nullptr, 0);
			}
			if (report_owed_) {
				report_owed_ = false;
				std::vector<u8> r = here_.encode();
				packer_.push_urgent(K_REPORT, r.data(), r.size());
			}
		}
		size_t room = static_cast<size_t>(l.payload);
		size_t chunk = std::min<size_t>(
			std::max<size_t>(room > 16 ? room - 16 : 0, 32), CHUNK);
		bool live = rx_->health().locked || sends_loaded();
		u8 kind;
		std::vector<u8> body;
		while (live && packer_.backlog() < room &&
		       arq.next_frame(now_, chunk, &kind, &body)) {
			if (kind == K_ACK || kind == K_SQUEEZE)
				packer_.push_urgent(kind, body.data(), body.size());
			else
				packer_.push(kind, body.data(), body.size());
		}
		std::vector<u8> line(static_cast<size_t>(l.room));
		packer_.fill(l, line.data());
		tx_->give(line.data());
	}
	return tx_->next();
}

/* See varc.h. */
void Station::listen(double in)
{
	measure(in);
	hear(in);
	now_++;
}

/* See varc.h. */
void Station::send_with(std::unique_ptr<Sender> tx)
{
	tx_ = std::move(tx);
	if (trim_db_ > 0)
		tx_->trim(trim_db_);
}

/* See varc.h. */
void Station::listen_with(std::unique_ptr<Receiver> rx)
{
	rx_ = std::move(rx);
	unpacker_ = Unpacker();
	offered_ = false;
	lost_run_ = 0;
	trouble_ = 0;
	starved_since_ = -1;
	wants_reset_ = false;
	silent_for_ = 0;
}

/* See varc.h. */
double Station::step(double in)
{
	measure(in);
	hear(in);
	double out = speak();
	now_++;
	return out;
}

/* See varc.h. */
void G711Station::init(bool alaw, double fs)
{
	auto rx = std::make_unique<G711Rx>();
	rx->init(alaw);
	Station::init(std::make_unique<G711Tx>(), std::move(rx), fs,
		      alaw ? LineKind::ALAW : LineKind::MU);
}

/*
 *    V.ARC/L16
 */

/* See varc.h. */
void l16_sync(u8 mark, s16 *out)
{
	u32 x = 0xA5C33C5Au ^ (mark * 0x9E3779B9u);
	for (s32 n = 0; n < L16_SYNC; n++) {
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		s16 v = static_cast<s16>(static_cast<u16>(x >> 8));
		out[n] = v ? v : static_cast<s16>(0x5A5A);
	}
}

/* the layout of V.ARC/L16 with p check octets (the full code if p does
   not give one) */
static Layout l16_layout(u8 p)
{
	Layout l;
	if (!l.init(L16_OCTETS, p))
		l.init(L16_OCTETS, L16_FULL);
	return l;
}

/* the table of V.ARC/L16 with p check octets: 16 bits a sample */
static Table l16_table(u8 p)
{
	return Table{ p, { 16 } };
}

/* See varc.h. */
bool L16Tx::wants(Layout *l) const
{
	if (!wanting_)
		return false;
	*l = l16_layout(check_[id_ & 3]);
	return true;
}

/* See varc.h. */
void L16Tx::give(const u8 *line)
{
	std::memcpy(block_, line, L16_OCTETS);
	wanting_ = false;
}

/* See varc.h. */
s16 L16Tx::next_sample()
{
	static s16 sync[4][L16_SYNC];
	static bool made = false;
	if (!made) {
		for (u8 m = 0; m < 4; m++)
			l16_sync(m, sync[m]);
		made = true;
	}
	s16 v;
	if (at_ < L16_SYNC) {
		v = sync[id_ & 3][at_];
	} else if (wanting_) {
		v = L16_FILL;
	} else {
		s32 i = 2 * (at_ - L16_SYNC);
		v = static_cast<s16>(static_cast<u16>(block_[i] << 8 |
						      block_[i + 1]));
	}
	if (++at_ == L16_SYNC + L16_BLOCK) {
		at_ = 0;
		if (next_ >= 0) {
			id_ = static_cast<u8>(next_);
			next_ = -1;
		}
		wanting_ = true;
	}
	return v;
}

/* See varc.h. */
void L16Tx::adopt(u8 mark, const Table &t)
{
	mark &= 3;
	if (mark)
		check_[mark] = t.check;
	next_ = mark;
}

/* the payload bit/s of V.ARC/L16 with p check octets: 4 superframes a
   second at 8000 Hz */
static s32 l16_bps(u8 p)
{
	return l16_layout(p).payload * 8 * 8000 / (L16_SYNC + L16_BLOCK);
}

/* See varc.h. */
s32 L16Tx::bps() const
{
	return l16_bps(check_[id_ & 3]);
}

/* See varc.h. */
L16Rx::L16Rx()
{
	for (u8 m = 0; m < 4; m++)
		l16_sync(m, sync_[m]);
}

/* See varc.h: the mark of the sync word that the last samples are, -1
   for none */
s16 L16Rx::word() const
{
	s16 newest = recent_[(recent_at_ + L16_SYNC - 1) % L16_SYNC];
	for (u8 m = 0; m < 4; m++) {
		if (sync_[m][L16_SYNC - 1] != newest)
			continue;
		s32 i = 0;
		while (i < L16_SYNC &&
		       recent_[(recent_at_ + i) % L16_SYNC] == sync_[m][i])
			i++;
		if (i == L16_SYNC)
			return m;
	}
	return -1;
}

/* ask for the full code, if that is not what was asked for last */
void L16Rx::strong()
{
	clean_ = 0;
	if (asked_ != L16_FULL) {
		asked_ = L16_FULL;
		proposal_ = l16_table(L16_FULL);
		have_proposal_ = true;
	}
}

/* a sync word of mark: a block follows */
void L16Rx::found(u8 mark)
{
	id_ = mark;
	missed_ = 0;
	in_block_ = true;
	block_.clear();
	between_ = 0;
	syncs++;
	if (!proposed_) {
		proposed_ = true;
		proposal_ = l16_table(L16_FULL);
		have_proposal_ = true;
	}
}

/* a whole block: its octets, its holes as erasures, the table it asks
   for, the block to take() */
void L16Rx::finish()
{
	Arrived a;
	a.erased.assign(L16_OCTETS, 0);
	a.line.resize(L16_OCTETS);
	s32 run = 0;
	bool hole = false;
	for (s32 i = 0; i < L16_BLOCK; i++) {
		s16 v = block_[static_cast<size_t>(i)];
		a.line[static_cast<size_t>(2 * i)] =
			static_cast<u8>(static_cast<u16>(v) >> 8);
		a.line[static_cast<size_t>(2 * i + 1)] = static_cast<u8>(v);
		run = v == 0 ? run + 1 : 0;
		s32 from = run == G711_HOLE ? i + 1 - G711_HOLE :
			run > G711_HOLE ? i : L16_BLOCK;
		for (s32 k = from; k <= i; k++) {
			a.erased[static_cast<size_t>(2 * k)] = 1;
			a.erased[static_cast<size_t>(2 * k + 1)] = 1;
		}
		hole = hole || run >= G711_HOLE;
	}
	blocks++;
	for (u8 e : a.erased)
		erased += e;
	if (hole) {
		strong();
	} else if (++clean_ >= G711_CLEAN && asked_ != L16_LIGHT) {
		asked_ = L16_LIGHT;
		proposal_ = l16_table(L16_LIGHT);
		have_proposal_ = true;
	}
	a.layout = l16_layout(check_[(id_ < 0 ? 0 : id_) & 3]);
	block_.clear();
	arrived_.push_back(std::move(a));
}

/* See varc.h. */
void L16Rx::feed(double x)
{
	double v = std::round(x * 32768.0);
	feed_sample(static_cast<s16>(std::min(32767.0,
					      std::max(-32768.0, v))));
}

/* See varc.h. */
void L16Rx::feed_sample(s16 v)
{
	recent_[recent_at_] = v;
	recent_at_ = (recent_at_ + 1) % L16_SYNC;
	if (in_block_) {
		block_.push_back(v);
		if (static_cast<s32>(block_.size()) == L16_BLOCK) {
			in_block_ = false;
			finish();
			between_ = L16_SYNC;
		}
		return;
	}
	if (between_ > 0) {
		if (--between_ > 0)
			return;
		s16 m = word();
		if (m >= 0) {
			found(static_cast<u8>(m));
			return;
		}
		bool quiet = false;
		for (s32 i = 0; i < L16_SYNC; i++)
			quiet = quiet || recent_[i] == 0;
		if (quiet && missed_ < G711_MISSED) {
			missed_++;
			in_block_ = true;
			block_.clear();
		} else {
			losses++;
			id_ = -1;
			Arrived a;
			a.lost = true;
			arrived_.push_back(std::move(a));
		}
		return;
	}
	s16 m = word();
	if (m >= 0)
		found(static_cast<u8>(m));
}

/* See varc.h. */
bool L16Rx::take(Arrived *a)
{
	if (arrived_.empty())
		return false;
	*a = std::move(arrived_.front());
	arrived_.pop_front();
	return true;
}

/* See varc.h. */
bool L16Rx::proposal(Table *t)
{
	if (!have_proposal_)
		return false;
	have_proposal_ = false;
	*t = proposal_;
	return true;
}

/* See varc.h. */
void L16Rx::expect(u8 mark, const Table &t)
{
	if (mark & 3)
		check_[mark & 3] = t.check;
}

/* See varc.h. */
Health L16Rx::health() const
{
	Health h;
	h.locked = h.steady = id_ >= 0;
	h.snr_db = h.locked ? 90 : 0;
	return h;
}

/* See varc.h. */
s32 L16Rx::bps() const
{
	return id_ < 0 ? 0 : l16_bps(check_[id_ & 3]);
}

} // namespace varc
} // namespace dsp
