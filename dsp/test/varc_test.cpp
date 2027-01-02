/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_test.cpp - V.ARC (dsp/varc.h, dsp/varc_hello.h): the examples of
 *                    docs/varc-spec-details.md, the framing layer with
 *                    frames that cross blocks and with erasures, the
 *                    link layer with lost blocks, two V.ARC/G.711 ends
 *                    back to back, two V.ARC/DMT ends back to back,
 *                    two V.ARC/PCM locked ends back to back on paths
 *                    that change codewords, and two handshakes back to
 *                    back
 *
 */

#include <algorithm>
#include <array>
#include <bitset>
#include <set>
#include <cstring>
#include <deque>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "g711.h"
#include "varc.h"
#include "varc_dmt.h"
#include "varc_hello.h"
#include "varc_survey.h"
#include "varc_ldpc.h"
#include "varc_locked.h"
#include "varc_pace.h"
#include "varc_sc.h"
#include "varc_lz.h"
#include "varc_squeeze.h"
#include "modem_defs.h"
#include "varcz.h"

using namespace dsp;
using namespace dsp::varc;

namespace {

/* n random octets from seed */
std::vector<u8> stream(unsigned seed, size_t n)
{
	std::mt19937 g(seed);
	std::vector<u8> v(n);
	for (auto &o : v)
		o = static_cast<u8>(g());
	return v;
}

} // namespace

/* 3.2: the block with flags 0 in a V.8 menu, and the receiver's find */
TEST(Varc, V8Block)
{
	static const u8 want[V8_OCTETS] = { 0x0F, 0x51, 0xD0, 0xD7, 0xD7, 0x57,
					    0x12, 0x50, 0x50, 0x51, 0x93, 0xD3,
					    0xD2, 0x94, 0x10, 0x10, 0x10 };
	u8 b[V8_OCTETS];
	ASSERT_EQ(v8_block(0, b), V8_OCTETS);
	EXPECT_EQ(0, std::memcmp(b, want, V8_OCTETS));
	/* in a CM after the standard categories */
	std::vector<u8> cm = { 0xE0, 0xC1, 0x05, 0x10, 0x10, 0x4A, 0x34 };
	u8 f = 0xAA;
	EXPECT_FALSE(v8_find(cm.data(), static_cast<s16>(cm.size()), &f));
	v8_block(2, b);
	cm.insert(cm.end(), b, b + V8_OCTETS);
	EXPECT_TRUE(v8_find(cm.data(), static_cast<s16>(cm.size()), &f));
	EXPECT_EQ(f, 2);
}

/* 4.4: the CL of a mu-law caller, its FCS; 4.5: the agreement */
TEST(Varc, ClAndAgreement)
{
	Caps c;
	c.line = L_ULAW;
	std::vector<u8> m = message(M_CL, &c);
	static const u8 want[] = { 0x12, 0x0C, 0x00, 0x01, 0x40, 0x1F, 0x00,
				   0x40, 0x1F, 0x00, 0x00, 0x00, 0x00 };
	ASSERT_EQ(m.size(), sizeof(want));
	EXPECT_EQ(0, std::memcmp(m.data(), want, sizeof(want)));
	u16 fcs = crc16(m.data(), m.size());
	EXPECT_EQ(fcs & 0xFF, 0x18);
	EXPECT_EQ(fcs >> 8, 0x6D);
	Caps d;
	ASSERT_TRUE(Caps::decode(&m[1], &d));
	EXPECT_EQ(d.line, L_ULAW);
	EXPECT_EQ(d.rx_rate, 8000u);
	EXPECT_EQ(agree(c, d), SEL_DIRECT);
	/* A-law against mu-law: not direct */
	d.line = L_ALAW;
	EXPECT_EQ(agree(c, d), 0);
	/* 44100 against 48000: no agreement */
	Caps w1, w2;
	w1.rx_rate = w1.tx_rate = 44100;
	w2.rx_rate = w2.tx_rate = 48000;
	EXPECT_EQ(agree(w1, w2), NO_MODE);
	/* two sound cards at one rate: two wires */
	w2.rx_rate = w2.tx_rate = 44100;
	EXPECT_EQ(agree(w1, w2), SEL_TWO_WIRE);
}

/* 5.1, 5.4, 5.5, 6.2: the layout, the scrambler, a frame, a table */
TEST(Varc, FramingExamples)
{
	Layout l;
	ASSERT_TRUE(l.init(G711_BLOCK, 48));
	EXPECT_EQ(l.len.size(), 4u);
	EXPECT_EQ(l.len[0], 238);
	EXPECT_EQ(l.payload, 760);
	EXPECT_FALSE(l.init(20, 10));
	u8 z[16] = {};
	scramble(z, 16);
	static const u8 mask[16] = { 0xBF, 0x03, 0x82, 0x09, 0x0C, 0x36,
				     0x28, 0xB4, 0xF3, 0xBA, 0x29, 0x9C,
				     0xF5, 0x4A, 0x3F, 0xBC };
	EXPECT_EQ(0, std::memcmp(z, mask, 16));
	static const u8 ack[7] = { 4, 4, 0, 0, 0, 0, 0 };
	EXPECT_EQ(crc32(ack, 7), 0xF2B2B97Bu);
	Table t{ 48, { 8 } };
	std::vector<u8> e = t.encode();
	EXPECT_EQ(e, (std::vector<u8>{ 0x30, 0x01, 0x00, 0x01, 0x08 }));
	Table u;
	ASSERT_TRUE(Table::decode(e.data(), e.size(), &u));
	EXPECT_EQ(u.check, 48);
	EXPECT_EQ(u.entries, t.entries);
}

/* 7.1: the sync words' first and last octets */
TEST(Varc, G711Sync)
{
	u8 s[G711_SYNC];
	g711_sync(0, s);
	EXPECT_EQ(s[0], 0xC7);
	EXPECT_EQ(s[47], 0x9F);
	g711_sync(1, s);
	EXPECT_EQ(s[0], 0x81);
	EXPECT_EQ(s[47], 0x7B);
	g711_sync(2, s);
	EXPECT_EQ(s[0], 0x4B);
	EXPECT_EQ(s[47], 0xE0);
	g711_sync(3, s);
	EXPECT_EQ(s[0], 0x14);
	EXPECT_EQ(s[47], 0x8D);
}

/* frames that cross blocks arrive whole and in order; erasures up to the
   code's power are corrected; a lost block costs its frames only */
TEST(Varc, PackerUnpacker)
{
	Layout l;
	l.init(G711_BLOCK, 48);
	Packer p;
	Unpacker u;
	std::vector<std::vector<u8>> sent;
	for (unsigned i = 0; i < 40; i++) {
		sent.push_back(stream(i, 50 + 37 * i));
		p.push(K_DATA, sent.back().data(), sent.back().size());
	}
	std::vector<std::vector<u8>> got;
	std::vector<u8> line(G711_BLOCK), er(G711_BLOCK);
	std::mt19937 g(7);
	for (int b = 0; b < 60; b++) {
		p.fill(l, line.data());
		/* 40 erasures and 10 errors, spread over the codewords */
		std::fill(er.begin(), er.end(), 0);
		for (int k = 0; k < 40; k++)
			er[g() % G711_BLOCK] = 1;
		for (size_t k = 0; k < er.size(); k++)
			if (er[k])
				line[k] ^= 0x5A;
		Decoded d = u.take(line.data(), l, er.data());
		EXPECT_EQ(d.failed, 0);
		u8 kind;
		std::vector<u8> body;
		while (u.pop(&kind, &body)) {
			EXPECT_EQ(kind, K_DATA);
			got.push_back(body);
		}
	}
	EXPECT_EQ(got, sent);
}

/* the link layer through a channel that loses blocks: the stream
   arrives whole */
TEST(Varc, ArqThroughLoss)
{
	Arq a, b;
	a.set_rate(8000);
	b.set_rate(8000);
	std::vector<u8> data = stream(3, 200000), out;
	a.write(data.data(), data.size());
	std::mt19937 g(11);
	u64 now = 0;
	std::deque<std::pair<u64, std::pair<u8, std::vector<u8>>>> ab, ba;
	for (int t = 0; t < 4000 && out.size() < data.size(); t++) {
		now += 1000;
		u8 kind;
		std::vector<u8> body;
		for (int k = 0; k < 4 && a.next_frame(now, 700, &kind, &body);
		     k++)
			if (g() % 10)
				ab.push_back({ now + 2000, { kind, body } });
		while (b.next_frame(now, 700, &kind, &body))
			if (g() % 10)
				ba.push_back({ now + 2000, { kind, body } });
		while (!ab.empty() && ab.front().first <= now) {
			b.on_data(ab.front().second.second);
			ab.pop_front();
		}
		while (!ba.empty() && ba.front().first <= now) {
			a.on_ack(now, ba.front().second.second);
			ba.pop_front();
		}
		b.read(&out);
	}
	EXPECT_EQ(out, data);
	EXPECT_GT(a.resent, 0u);
}

/* two V.ARC/G.711 ends back to back, mu-law: they load the line, go to
   the light code, go back to the full code after lost packets, and carry a stream each way through lost packets */
TEST(Varc, G711Stations)
{
	for (bool alaw : { false, true }) {
		G711Station s[2];
		s[0].init(alaw);
		s[1].init(alaw);
		std::vector<u8> d0 = stream(1, 60000), d1 = stream(2, 40000);
		std::vector<u8> r0, r1;
		u8 x[2] = { 0xFF, 0xFF };
		std::mt19937 g(5);
		const u8 quiet = alaw ? 0xD5 : 0xFF;
		s32 drop[2] = { 0, 0 };
		bool loaded = false;
		u64 loaded_at = 0;
		s32 light_tx = 0, light_rx = 0;
		for (u64 n = 0; n < 8000 * 30; n++) {
			if (n == 8000 * 2) {
				s[0].arq.write(d0.data(), d0.size());
				s[1].arq.write(d1.data(), d1.size());
			}
			u8 y0 = s[0].step(x[1]), y1 = s[1].step(x[0]);
			/* a lost packet of 160 codewords now and then,
			   after the light code */
			for (int k = 0; k < 2; k++) {
				if (n > 8000 * 12 && n % 160 == 0 &&
				    g() % 200 == 0)
					drop[k] = 160;
			}
			x[0] = drop[0] > 0 ? (drop[0]--, quiet) : y0;
			x[1] = drop[1] > 0 ? (drop[1]--, quiet) : y1;
			/* mu-law's other zero becomes the first */
			if (!alaw && x[0] == 0x7F)
				x[0] = 0xFF;
			if (!alaw && x[1] == 0x7F)
				x[1] = 0xFF;
			if (!loaded && s[0].loaded() && s[1].loaded()) {
				loaded = true;
				loaded_at = n;
			}
			s[0].arq.read(&r1);
			s[1].arq.read(&r0);
			/* the light code, before the lost packets */
			if (n == 8000 * 11) {
				light_tx = s[0].tx_bps();
				light_rx = s[1].rx_bps();
			}
		}
		EXPECT_TRUE(loaded);
		EXPECT_LT(loaded_at, 8000u);
		EXPECT_EQ(light_tx, alaw ? 60928 : 56832);
		EXPECT_EQ(light_rx, alaw ? 60928 : 56832);
		/* the lost packets: back to the full code */
		EXPECT_EQ(s[0].tx_bps(), 48640);
		EXPECT_EQ(r0, d0);
		EXPECT_EQ(r1, d1);
	}
}

/* 7.6: the first 8 samples of the sync word of mark 0 */
TEST(Varc, L16Sync)
{
	s16 s[L16_SYNC];
	l16_sync(0, s);
	const u16 first[8] = { 0x4BB2, 0x9D8A, 0xA446, 0x1EA1,
			       0xCFB9, 0xCBEA, 0x481C, 0x6C8F };
	for (int i = 0; i < 8; i++)
		EXPECT_EQ(static_cast<u16>(s[i]), first[i]) << i;
	for (u8 m = 0; m < 4; m++) {
		l16_sync(m, s);
		for (int i = 0; i < L16_SYNC; i++)
			EXPECT_NE(s[i], 0);
	}
}

/* two V.ARC/L16 ends back to back: the light code on a clean line, then
   lost packets of 160 samples (silence): the full code again, and the
   two streams whole */
TEST(Varc, L16Stations)
{
	Station s[2];
	for (Station &t : s)
		t.init(std::make_unique<L16Tx>(), std::make_unique<L16Rx>(),
		       8000, LineKind::WAVE);
	std::vector<u8> d0 = stream(3, 120000), d1 = stream(4, 90000);
	std::vector<u8> r0, r1;
	f64 x[2] = { 0, 0 };
	std::mt19937 g(7);
	s32 drop[2] = { 0, 0 };
	bool loaded = false;
	s32 light_tx = 0, light_rx = 0, least = 1 << 30;
	for (u64 n = 0; n < 8000 * 30; n++) {
		if (n == 8000 * 2) {
			s[0].arq.write(d0.data(), d0.size());
			s[1].arq.write(d1.data(), d1.size());
		}
		if (n > 8000 * 12)
			least = std::min(least, s[0].tx_bps());
		f64 y0 = s[0].step(x[1]), y1 = s[1].step(x[0]);
		for (int k = 0; k < 2; k++)
			if (n > 8000 * 12 && n % 160 == 0 && g() % 200 == 0)
				drop[k] = 160;
		x[0] = drop[0] > 0 ? (drop[0]--, 0.0) : y0;
		x[1] = drop[1] > 0 ? (drop[1]--, 0.0) : y1;
		loaded = loaded || (s[0].loaded() && s[1].loaded());
		s[0].arq.read(&r1);
		s[1].arq.read(&r0);
		if (n == 8000 * 11) {
			light_tx = s[0].tx_bps();
			light_rx = s[1].rx_bps();
		}
	}
	EXPECT_TRUE(loaded);
	/* 4000 octets a block, 3.876 blocks a second */
	EXPECT_GT(light_tx, 120000);
	EXPECT_EQ(light_tx, light_rx);
	/* the lost packets: the full code for a while */
	EXPECT_LT(least, light_tx);
	EXPECT_EQ(r0, d0);
	EXPECT_EQ(r1, d1);
	printf("L16: light %d, full %d bit/s\n", light_tx, least);
}

/* V.ARC/PCM locked: the sync words, the sizes of the starting table,
   the rates and the tables (10.1 to 10.3) */
TEST(Varc, LockedPlan)
{
	EXPECT_EQ(locked_sync(0), 0x305F050C368Dull);
	char signs[17] = {};
	for (s32 i = 0; i < 16; i++)
		signs[i] = (locked_sync(0) >> (47 - i)) & 1 ? '+' : '-';
	printf("mark 0: %012llx %s\n",
	       static_cast<unsigned long long>(locked_sync(0)), signs);
	for (u8 m = 1; m < 4; m++)
		EXPECT_NE(locked_sync(m), locked_sync(0));
	/* each size once in 128 places, and again 127 places on */
	EXPECT_EQ(locked_size(0), 0);
	EXPECT_EQ(locked_size(1), 53);
	EXPECT_EQ(locked_size(3), 31);
	EXPECT_EQ(locked_size(128), locked_size(1));
	std::vector<bool> got(128, false);
	for (s32 p = 0; p < 128; p++)
		got[locked_size(p)] = true;
	EXPECT_EQ(std::count(got.begin(), got.end(), true), 128);
	EXPECT_EQ(locked_bps(7, 0), 53312);
	EXPECT_EQ(locked_bps(1, 48), 4544);
	std::vector<u8> set;
	for (u32 c = 0; c < 256; c += 2)
		set.push_back(static_cast<u8>(c));
	Table t = locked_table(16, set);
	EXPECT_EQ(t.entries.size(), 32u);
	EXPECT_EQ(t.entries[0], 0x55);
	EXPECT_EQ(locked_set(t), set);
	set.pop_back();
	EXPECT_TRUE(locked_set(locked_table(16, set)).empty());
}

/* two V.ARC/PCM locked ends back to back: a in A-law (else mu-law)
   at each end, the path of each direction, the bits a sample that each
   asks for at least; true if the streams arrive */
void locked_pair(const bool alaw[2],
		 const std::function<u8(s32 dir, u64 n, u8 c)> &path,
		 s32 bits, s32 bps)
{
	Station s[2];
	for (int k = 0; k < 2; k++)
		s[k].init(std::make_unique<LockedTx>(),
			  std::make_unique<LockedRx>(alaw[k]), 8000,
			  alaw[k] ? LineKind::ALAW : LineKind::MU);
	std::vector<u8> d0 = stream(1, 120000), d1 = stream(2, 90000);
	std::vector<u8> r0, r1;
	u8 x[2] = { static_cast<u8>(alaw[0] ? 0xD5 : 0xFF),
		    static_cast<u8>(alaw[1] ? 0xD5 : 0xFF) };
	u64 loaded_at = 0;
	for (u64 n = 0; n < 8000 * 40; n++) {
		if (n == 8000 * 2) {
			s[0].arq.write(d0.data(), d0.size());
			s[1].arq.write(d1.data(), d1.size());
		}
		u8 y0 = static_cast<u8>(s[0].step(x[0]));
		u8 y1 = static_cast<u8>(s[1].step(x[1]));
		x[1] = path(0, n, y0);
		x[0] = path(1, n, y1);
		s[0].arq.read(&r1);
		s[1].arq.read(&r0);
		if (!loaded_at && s[0].loaded() && s[1].loaded())
			loaded_at = n;
		if (r0.size() == d0.size() && r1.size() == d1.size())
			break;
	}
	const auto &rx0 = static_cast<const LockedRx &>(s[0].receiver());
	const auto &rx1 = static_cast<const LockedRx &>(s[1].receiver());
	printf("loaded at %.1f s; %d and %d bits a sample, %d and %d bit/s, "
	       "%llu failed\n", loaded_at / 8000.0, rx1.asked_bits(),
	       rx0.asked_bits(), s[0].tx_bps(), s[1].tx_bps(),
	       static_cast<unsigned long long>(s[0].failed + s[1].failed));
	EXPECT_GT(loaded_at, 0u);
	EXPECT_LT(loaded_at, 8000u * 5);
	EXPECT_GE(rx0.asked_bits(), bits);
	EXPECT_GE(rx1.asked_bits(), bits);
	EXPECT_GE(s[0].tx_bps(), bps);
	EXPECT_GE(s[1].tx_bps(), bps);
	EXPECT_EQ(r0, d0);
	EXPECT_EQ(r1, d1);
}

/* a codeword of one law as the nearest of the other */
u8 transcode(bool from_alaw, u8 c)
{
	s16 v = g711::decode(from_alaw, c);
	return from_alaw ? g711::lin2ulaw(v) : g711::lin2alaw(v);
}

/* a clean path: seven bits a sample, and the light code */
TEST(Varc, LockedClean)
{
	for (bool a : { false, true }) {
		const bool alaw[2] = { a, a };
		locked_pair(alaw, [](s32, u64, u8 c) { return c; }, 7, 53312);
	}
}

/* one end in mu-law, the other in A-law: the network changes the law
   each way */
TEST(Varc, LockedTwoLaws)
{
	const bool alaw[2] = { false, true };
	locked_pair(alaw, [](s32 dir, u64, u8 c) {
		return transcode(dir == 1, c);
	}, 7, 40000);
}

/* a robbed bit in every sixth codeword, and lost packets now and then:
   a smaller set */
TEST(Varc, LockedRobbedBit)
{
	const bool alaw[2] = { false, false };
	std::mt19937 g(7);
	s32 drop[2] = { 0, 0 };
	locked_pair(alaw, [&](s32 dir, u64 n, u8 c) {
		if (n > 8000 * 8 && n % 160 == 0 && g() % 300 == 0)
			drop[dir] = 160;
		if (drop[dir] > 0) {
			drop[dir]--;
			return static_cast<u8>(0xFF);
		}
		return n % 6 == 5 ? static_cast<u8>(c | 1) : c;
	}, 6, 30000);
}

/* the trellis grid (11.6): each frame number has its own rings, the
   quiet frames first; the encoder ends a block in state 0; the points
   have a mean power of 1 */
TEST(Varc, TrellisGrid)
{
	for (u16 f : { 24, 27, 29, 32 }) {
		TrellisGrid g(f);
		std::set<std::array<s32, TRELLIS_FRAME>> seen;
		s32 last = 0;
		for (u64 n = 0; n < (1ull << g.shell_bits()); n++) {
			auto r = g.rings_for(n);
			s32 total = 0;
			for (s32 x : r) {
				EXPECT_LT(x, g.rings());
				total += x;
			}
			EXPECT_TRUE(seen.insert(r).second) << f << " " << n;
			EXPECT_GE(total, last);
			last = total;
		}
	}
	EXPECT_EQ((trellis_subset(1, 1) & 1) ^ (trellis_subset(3, 1) & 1), 1);
	for (u16 f : { 24, 52, 100, 105, 160 }) {
		TrellisGrid g(f);
		std::vector<u8> d = stream(f, 4 * 992 / 8 * f / 8 + 64);
		BitReader r;
		r.init(d.data(), d.size());
		f64 p = 0;
		s32 n = 0;
		for (s32 b = 0; b < 4; b++)
			for (auto z : g.encode(&r, 992)) {
				p += std::norm(z);
				n++;
			}
		EXPECT_NEAR(p / n, 1.0, 0.15) << f;
	}
	/* four reads bring each state home */
	for (u32 s0 = 0; s0 < 64; s0++) {
		bool home = false;
		for (u32 run = 0; run < 256 && !home; run++) {
			u8 s = static_cast<u8>(s0);
			for (s32 i = 0; i < 4; i++)
				trellis_step(s, (run >> (2 * i)) & 3, &s);
			home = s == 0;
		}
		EXPECT_TRUE(home);
	}
}

/* the Viterbi decoder of the trellis code: number_of() undoes
   rings_for(); a block through noise 3 dB above the limit of f / 8 bits
   a symbol (wide grids too) comes back whole, and a clean one at
   once */
TEST(Varc, TrellisDecode)
{
	for (u16 f : { 24, 27, 29 }) {
		TrellisGrid g(f);
		for (u64 n = 0; n < (1ull << g.shell_bits()); n++)
			EXPECT_EQ(g.number_of(g.rings_for(n)), n) << f;
	}
	std::mt19937 rng(9);
	std::normal_distribution<f64> gauss(0, 1);
	for (u16 f : { 24, 48, 64, 100, 105, 130, 160 }) {
		TrellisGrid g(f);
		const s32 symbols = 992;
		size_t octets = static_cast<size_t>(
			TrellisGrid::block_bits(f, symbols) / 8);
		for (s32 k = 0; k < 2; k++) {
			std::vector<u8> d(octets);
			for (u8 &o : d)
				o = static_cast<u8>(rng());
			BitReader r;
			r.init(d.data(), d.size());
			std::vector<std::complex<f64>> z = g.encode(&r, symbols);
			if (k == 1) {
				f64 snr = 10 * std::log10(std::pow(
					2.0, f / 8.0) - 1) + 4.5;
				f64 sigma = std::sqrt(std::pow(10.0, -snr / 10) / 2);
				for (auto &v : z)
					v += std::complex<f64>(sigma * gauss(rng),
								  sigma * gauss(rng));
			}
			BitWriter w;
			g.decode(z, symbols, &w);
			EXPECT_TRUE(w.finish(octets) == d) << f << " " << k;
		}
	}
}

/* two single-carrier ends back to back through mu-law with a delay:
   make() gives each end's transmitter and receiver; true if each
   stream arrives and the rates are at least bps */
void sc_pair(const std::function<void(int, std::unique_ptr<Sender> *,
				      std::unique_ptr<Receiver> *)> &make,
	     s32 bps, f64 seconds)
{
	Station s[2];
	for (int k = 0; k < 2; k++) {
		std::unique_ptr<Sender> tx;
		std::unique_ptr<Receiver> rx;
		make(k, &tx, &rx);
		s[k].init(std::move(tx), std::move(rx), 8000, LineKind::WAVE);
	}
	std::vector<u8> d0 = stream(1, 20000), d1 = stream(2, 15000);
	std::vector<u8> r0, r1;
	std::deque<f64> delay(29, 0.0);
	f64 x[2] = { 0, 0 };
	auto law = [](f64 v) {
		s32 c = static_cast<s32>(std::lround(v * 32767));
		return g711::ulaw2lin(g711::lin2ulaw(c)) / 32768.0;
	};
	u64 loaded_at = 0;
	for (u64 n = 0; n < static_cast<u64>(8000 * seconds); n++) {
		if (n == 8000 * 2) {
			s[0].arq.write(d0.data(), d0.size());
			s[1].arq.write(d1.data(), d1.size());
		}
		f64 y0 = s[0].step(x[1]);
		f64 y1 = s[1].step(x[0]);
		delay.push_back(law(y0));
		x[0] = delay.front();
		delay.pop_front();
		x[1] = law(y1);
		s[0].arq.read(&r1);
		s[1].arq.read(&r0);
		if (!loaded_at && s[0].loaded() && s[1].loaded())
			loaded_at = n;
		if (r0.size() == d0.size() && r1.size() == d1.size())
			break;
	}
	printf("loaded at %.1f s, %d and %d bit/s, SNR %.1f and %.1f dB, "
	       "%llu failed, %llu lost\n", loaded_at / 8000.0, s[0].tx_bps(),
	       s[1].tx_bps(), s[0].health().snr_db, s[1].health().snr_db,
	       static_cast<unsigned long long>(s[0].failed + s[1].failed),
	       static_cast<unsigned long long>(s[0].lost + s[1].lost));
	EXPECT_GT(loaded_at, 0u);
	EXPECT_GE(s[0].tx_bps(), bps);
	EXPECT_GE(s[1].tx_bps(), bps);
	EXPECT_EQ(r0, d0);
	EXPECT_EQ(r1, d1);
}

/* V.ARC/QAM as built at 8000 Hz: 2667 baud */
TEST(Varc, QamStations)
{
	sc_pair([](int k, std::unique_ptr<Sender> *tx,
		   std::unique_ptr<Receiver> *rx) {
		ScShape s = ScShape::qam(), h = s;
		s.pace = h.pace = 8000 / SC_BUILT;
		s.colour = k ? 8 : 0;
		h.colour = k ? 0 : 8;
		*tx = std::make_unique<ScTx>(s);
		*rx = std::make_unique<ScRx>(h);
	}, 18000, 60);
}

/* the shaping filter is even about its middle tap (ScRx's matched
   filter uses each tap for two samples) */
TEST(Varc, ScPulseEven)
{
	for (const ScShape &s : { ScShape::qam(), ScShape::pcm(),
				  ScShape::fitted(10500, 0.05) }) {
		std::vector<f64> h = s.pulse();
		ASSERT_EQ(h.size() % 2, 0u);
		size_t mid = h.size() / 2;
		for (size_t j = 1; j < mid; j++)
			EXPECT_NEAR(h[mid - j], h[mid + j], 1e-12) << j;
	}
}

/* V.ARC/QAM at 48000 Hz through noise 50 dB down: the receiver asks
   for the low-density code (11.10), and reads each block of it */
TEST(Varc, QamLdpcReceiver)
{
	ScShape s = ScShape::qam();
	ScTx tx(s);
	ScRx rx(s);
	tx.reset();
	std::mt19937 rng(11);
	std::normal_distribution<f64> gauss(0, 1);
	std::set<std::vector<u8>> given;
	f64 sigma = SC_LEVEL * std::pow(10.0, -50.0 / 20);
	bool asked = false;
	s32 after = 0, read = 0, unread = 0;
	for (s64 n = 0; n < 48000 * 8 && after < 48000 * 3; n++) {
		Layout l;
		if (tx.wants(&l)) {
			std::vector<u8> line(static_cast<size_t>(l.room));
			for (u8 &o : line)
				o = static_cast<u8>(rng());
			tx.give(line.data());
			given.insert(line);
		}
		rx.feed(tx.next() + sigma * gauss(rng));
		Table t;
		if (rx.proposal(&t) && !asked) {
			ASSERT_EQ(t.entries.size(), 3u) << rx.health().snr_db;
			EXPECT_EQ(t.entries[2], 1);
			EXPECT_EQ(t.check, 0);
			EXPECT_GE(8 * t.entries[0] + t.entries[1], 104);
			rx.expect(1, t);
			tx.adopt(1, t);
			asked = true;
		}
		if (asked)
			after++;
		Arrived a;
		while (rx.take(&a)) {
			if (a.lost || rx.id() != 1)
				continue;
			if (!a.erased.empty())
				unread++;
			else if (given.count(a.line))
				read++;
		}
	}
	printf("SNR %.1f dB, %d bit/s, %d blocks read, %d not\n",
	       rx.health().snr_db, rx.bps(), read, unread);
	EXPECT_TRUE(asked);
	EXPECT_GT(read, 20);
	EXPECT_EQ(unread, 0);
	EXPECT_EQ(rx.ldpc_unread, 0u);
	EXPECT_GT(rx.bps(), 230000);
}

/* V.ARC/PCM as a waveform at 8000 Hz: 5333 baud */
TEST(Varc, PcmWaveStations)
{
	sc_pair([](int k, std::unique_ptr<Sender> *tx,
		   std::unique_ptr<Receiver> *rx) {
		ScShape s = ScShape::pcm(), h = s;
		s.pace = h.pace = 2 * 8000 / SC_BUILT;
		s.colour = k ? 8 : 0;
		h.colour = k ? 0 : 8;
		*tx = std::make_unique<Twice>(std::make_unique<ScTx>(s));
		*rx = std::make_unique<Half>(std::make_unique<ScRx>(h));
	}, 18000, 60);
}

/* V.ARC/QAM fitted (fit 1): 3700 baud */
TEST(Varc, QamFittedStations)
{
	sc_pair([](int k, std::unique_ptr<Sender> *tx,
		   std::unique_ptr<Receiver> *rx) {
		const f64 baud = 0.4625, carrier = 0.25, roll = 0.05;
		f64 own = 3 * baud * 8000;
		ScShape s = ScShape::fitted(SC_BAUD * carrier / baud, roll), h = s;
		s.pace = h.pace = own / SC_BUILT;
		s.colour = k ? 8 : 0;
		h.colour = k ? 0 : 8;
		*tx = std::make_unique<Fitted>(std::make_unique<ScTx>(s), own,
					       8000);
		*rx = std::make_unique<Unfitted>(std::make_unique<ScRx>(h), own,
						 8000);
	}, 24000, 60);
}

/* two handshakes back to back through mu-law: both select
   V.ARC/G.711 */
TEST(Varc, Hello)
{
	Caps c;
	c.line = L_ULAW;
	Hello h[2];
	h[0].init(true, 8000, c);
	h[1].init(false, 8000, c);
	f32 x[2] = { 0, 0 };
	int n;
	for (n = 0; n < 8000 * 10; n++) {
		f32 y0 = h[0].sample(x[1]), y1 = h[1].sample(x[0]);
		x[0] = g711::ulaw2lin(g711::lin2ulaw(
			static_cast<s32>(y0 * 32767))) / 32768.0f;
		x[1] = g711::ulaw2lin(g711::lin2ulaw(
			static_cast<s32>(y1 * 32767))) / 32768.0f;
		if (h[0].state() != Hello::RUNNING &&
		    h[1].state() != Hello::RUNNING)
			break;
	}
	EXPECT_EQ(h[0].state(), Hello::DONE) << h[0].why();
	EXPECT_EQ(h[1].state(), Hello::DONE) << h[1].why();
	EXPECT_EQ(h[0].selected(), SEL_DIRECT);
	EXPECT_EQ(h[1].selected(), SEL_DIRECT);
	EXPECT_LT(n, 8000 * 2);
}

/* 9.2: each value of a ladder and of a grid has its own point, which
   slices back; neighbouring levels differ in one bit; a grid's mean
   power is 1 */
TEST(Varc, Points)
{
	for (u32 bits = 1; bits <= 12; bits++) {
		s32 m = 1 << bits;
		std::vector<u32> by_level(static_cast<size_t>(m));
		for (u32 v = 0; v < static_cast<u32>(m); v++) {
			s32 l = pam_level(v, bits), back;
			EXPECT_EQ(pam_slice(l + 0.4, bits, &back), v);
			EXPECT_EQ(back, l);
			by_level[static_cast<size_t>((l + m - 1) / 2)] = v;
		}
		for (size_t i = 1; i < by_level.size(); i++)
			EXPECT_EQ(std::bitset<32>(by_level[i] ^
						  by_level[i - 1]).count(), 1u);
	}
	for (u8 bits = 1; bits <= 14; bits++) {
		f64 p = 0;
		for (u32 v = 0; v < (1u << bits); v++) {
			std::complex<f64> z = qam_point(v, bits);
			p += std::norm(z);
			EXPECT_EQ(qam_slice(z, bits), v);
		}
		EXPECT_NEAR(p / (1u << bits), 1.0, 1e-9);
	}
	/* 2 bits: (I, Q) from the high and the low bit */
	EXPECT_NEAR(qam_point(2, 2).real(), std::sqrt(0.5), 1e-12);
	EXPECT_NEAR(qam_point(2, 2).imag(), -std::sqrt(0.5), 1e-12);
}

/* 9.1: the plan at 8000 Hz, the starting table and its rate, and the
   first known points */
TEST(Varc, DmtPlan)
{
	DmtPlan p = DmtPlan::for_rate(8000);
	EXPECT_EQ(p.n, 512);
	EXPECT_EQ(p.cp, 32);
	EXPECT_EQ(p.top(), 220);
	std::vector<s16> s = p.spread();
	EXPECT_EQ(s[1], -1);
	EXPECT_EQ(s[2], 0);
	EXPECT_EQ(s[16], -1);
	EXPECT_EQ(s[17], 14);
	EXPECT_EQ(s[221], -1);
	Table t = p.start_table();
	EXPECT_EQ(table_bits(t), 96);
	EXPECT_EQ(p.group(t), 32);
	Layout l;
	ASSERT_TRUE(p.layout(t, &l));
	EXPECT_EQ(l.room, 384);
	EXPECT_EQ(l.payload, 256);
	EXPECT_EQ(p.net(t), 912);
	/* the signs of carriers 0 to 7 of rows 0 and 1, colours 0 and 8 */
	auto signs = [](const std::vector<std::complex<f64>> &row) {
		std::string o;
		for (size_t i = 0; i < 8; i++) {
			o += row[i].real() > 0 ? '+' : '-';
			o += row[i].imag() > 0 ? '+' : '-';
		}
		return o;
	};
	auto k = p.known();
	EXPECT_EQ(k.size(), 36u);
	EXPECT_EQ(signs(k[0]), "+-++++--+++-+-++");
	EXPECT_EQ(signs(k[1]), "-++-++++++++-+-+");
	p.colour = 8;
	k = p.known();
	EXPECT_EQ(signs(k[0]), "+-+-+++-+++---+-");
	EXPECT_EQ(signs(k[1]), "----++-++-+++-+-");
	EXPECT_EQ(checks_for(0.75, 765), 64);
	EXPECT_EQ(checks_for(1.0, 765), 0);
	EXPECT_EQ(checks_for(0.99, 765), 2);
	EXPECT_EQ(checks_for(0.25, 1000), 188);
}

/* two V.ARC/DMT ends back to back at 8000 Hz through mu-law, one with
   a delay: they load the line and carry a stream each way */
TEST(Varc, DmtStations)
{
	DmtPlan plan = DmtPlan::for_rate(8000);
	Station s[2];
	for (auto &st : s)
		st.init(std::make_unique<DmtTx>(plan),
			std::make_unique<DmtRx>(plan), 8000, LineKind::WAVE);
	std::vector<u8> d0 = stream(1, 20000), d1 = stream(2, 15000);
	std::vector<u8> r0, r1;
	std::deque<f64> delay(37, 0.0);
	f64 x[2] = { 0, 0 };
	auto law = [](f64 v) {
		s32 c = static_cast<s32>(std::lround(v * 32767));
		return g711::ulaw2lin(g711::lin2ulaw(c)) / 32768.0;
	};
	u64 loaded_at = 0;
	for (u64 n = 0; n < 8000 * 40; n++) {
		if (n == 8000 * 2) {
			s[0].arq.write(d0.data(), d0.size());
			s[1].arq.write(d1.data(), d1.size());
		}
		f64 y0 = s[0].step(x[1]);
		f64 y1 = s[1].step(x[0]);
		delay.push_back(law(y0));
		x[0] = delay.front();
		delay.pop_front();
		x[1] = law(y1);
		s[0].arq.read(&r1);
		s[1].arq.read(&r0);
		if (!loaded_at && s[0].loaded() && s[1].loaded())
			loaded_at = n;
		if (r0.size() == d0.size() && r1.size() == d1.size())
			break;
	}
	printf("loaded at %.1f s, %d and %d bit/s, %llu failed\n",
	       loaded_at / 8000.0, s[0].tx_bps(), s[1].tx_bps(),
	       static_cast<unsigned long long>(s[0].failed + s[1].failed));
	EXPECT_GT(loaded_at, 0u);
	EXPECT_LT(loaded_at, 8000u * 20);
	EXPECT_GT(s[0].tx_bps(), 20000);
	EXPECT_GT(s[1].tx_bps(), 20000);
	EXPECT_EQ(r0, d0);
	EXPECT_EQ(r1, d1);
}

/* text of n octets: lines that repeat, with numbers that do not */
static std::vector<u8> text(size_t n, unsigned seed = 1)
{
	static const char *words[] = { "the ", "line ", "carries ", "what ",
				       "the terminal ", "wrote, ", "and ",
				       "most ", "of that ", "is text. " };
	std::mt19937 g(seed);
	std::vector<u8> t;
	while (t.size() < n) {
		std::string w = words[g() % 10];
		if (g() % 7 == 0)
			w = std::to_string(g() % 100000) + " ";
		t.insert(t.end(), w.begin(), w.end());
	}
	t.resize(n);
	return t;
}

/* the specification's LZ example (12.2): two writes, of 10 octets
   (stored) and of the rest (coded) */
TEST(Varc, LzExample)
{
	const char *plain = "the line carries what the terminal wrote, and "
		"most of that is text. the line carries what the terminal "
		"wrote. abcabcabcabcabcabc";
	static const u8 coded[] = {
		0x14, 0x74, 0x68, 0x65, 0x20, 0x6c, 0x69, 0x6e, 0x65, 0x20,
		0x63, 0xed, 0x01, 0x42, 0x00, 0x30, 0x9e, 0x3f, 0xab, 0xce,
		0xd5, 0xb3, 0x59, 0xd4, 0x6d, 0x9d, 0x6e, 0x13, 0xcb, 0xc9,
		0xa7, 0x32, 0x1d, 0x4b, 0x73, 0x79, 0x86, 0x41, 0x61, 0xcb,
		0x5d, 0xb3, 0x01, 0x5f, 0x93, 0xaf, 0xac, 0x66, 0x42, 0x89,
		0x50, 0x5e, 0x1a, 0x2f, 0xb6, 0x8c, 0x4a, 0x82, 0x39, 0x73,
		0xc3, 0x8f, 0xc0, 0x61, 0x3b, 0x0a, 0x54, 0xc8, 0x0a, 0x54,
		0x54, 0x1a, 0xc0, 0xcf, 0x42, 0x58, 0x02, 0x54, 0x54, 0x00 };
	std::vector<u8> p(plain, plain + strlen(plain));
	/* the decoder, one octet at a time */
	LzDecoder d;
	std::vector<u8> out;
	for (u8 o : coded)
		ASSERT_TRUE(d.decode(&o, 1, &out));
	EXPECT_EQ(out, p);
	/* this encoder makes the same choices here */
	LzEncoder e;
	std::vector<u8> c;
	e.encode(p.data(), 10, &c);
	e.encode(p.data() + 10, p.size() - 10, &c);
	EXPECT_EQ(c, std::vector<u8>(coded, coded + sizeof(coded)));
}

/* LZ: writes of all sizes, cut anywhere on the way, come out whole */
TEST(Varc, LzStream)
{
	std::mt19937 g(5);
	LzEncoder e;
	LzDecoder d;
	std::vector<u8> line, got;
	std::vector<u8> all = text(400000);
	std::vector<u8> noise = stream(9, 70000);
	all.insert(all.begin() + 100000, noise.begin(), noise.end());
	size_t at = 0;
	while (at < all.size()) {
		size_t n = std::min<size_t>(all.size() - at,
					    g() % 3 == 0 ? g() % 30 :
					    g() % 3 == 1 ? g() % 3000 :
					    g() % 100000);
		e.encode(all.data() + at, n, &line);
		at += n;
	}
	for (size_t i = 0; i < line.size();) {
		size_t n = std::min<size_t>(line.size() - i, g() % 500 + 1);
		ASSERT_TRUE(d.decode(line.data() + i, n, &got));
		i += n;
	}
	EXPECT_TRUE(got == all);
	/* text is a third of its size or less; the noise does not grow
	   much */
	EXPECT_LT(line.size(), all.size() / 2);
	LzEncoder e2;
	std::vector<u8> c;
	e2.encode(noise.data(), noise.size(), &c);
	EXPECT_LT(c.size(), noise.size() + noise.size() / 50);
	/* a stream that is not one */
	LzDecoder bad;
	u8 zero = 0;
	EXPECT_FALSE(bad.decode(&zero, 1, &got));
	EXPECT_FALSE(bad.decode(&zero, 1, &got));
}

/* two ends' compression with the frames between them, which can be
   lost, and a line each way that delivers in order */
struct ZPair {
	Squeeze s[2];
	u64 now = 0;
	std::vector<u8> line[2], got[2];
	bool deaf = false;
	size_t frames = 0;

	/* a tenth of a second: the frames each way, then the lines */
	void tick()
	{
		now += 801;
		std::vector<u8> b[2];
		bool said[2];
		for (int k = 0; k < 2; k++) {
			said[k] = s[k].say(now, 8000, &b[k]);
			frames += said[k];
		}
		for (int k = 0; k < 2; k++)
			if (said[k] && !deaf)
				s[1 - k].hear(b[k].data(), b[k].size(),
					      &line[1 - k]);
		for (int k = 0; k < 2; k++) {
			s[1 - k].read(line[k].data(), line[k].size(),
				      &got[1 - k]);
			line[k].clear();
		}
	}
	/* n octets written at end k */
	void write(int k, const std::vector<u8> &d)
	{
		s[k].write(d.data(), d.size(), &line[k]);
	}
};

/* V.42bis and V.44 of the core */
static struct dp_varcz core_z()
{
	struct dp_varcz z = {};
	z.methods = Z_V42BIS | Z_V44;
	dcore::varcz_coders(&z);
	return z;
}

/* each pair of ends agrees on the best method that both have, while the
   stream runs, and then says nothing more */
TEST(Varc, SqueezeAgrees)
{
	struct dp_varcz z = core_z();
	struct {
		u8 a, b, each;
	} cases[] = { { Z_ALL, Z_ALL, Z_LZ }, { Z_ALL, Z_V44 | Z_V42BIS, Z_V44 },
		      { Z_V42BIS, Z_ALL, Z_V42BIS }, { Z_LZ, Z_LZ, Z_LZ } };
	for (const auto &c : cases) {
		ZPair p;
		p.s[0].offer(c.a, &z);
		p.s[1].offer(c.b, &z);
		std::vector<u8> sent[2];
		for (int i = 0; i < 80; i++) {
			/* written before, while and after they agree */
			std::vector<u8> t = text(300 + 7 * i, i);
			p.write(0, t);
			sent[0].insert(sent[0].end(), t.begin(), t.end());
			t.resize(t.size() / 2);
			p.write(1, t);
			sent[1].insert(sent[1].end(), t.begin(), t.end());
			p.tick();
		}
		for (int i = 0; i < 5; i++)
			p.tick();
		EXPECT_TRUE(p.got[1] == sent[0]) << int(c.a) << "/" << int(c.b);
		EXPECT_TRUE(p.got[0] == sent[1]) << int(c.a) << "/" << int(c.b);
		for (int k = 0; k < 2; k++) {
			EXPECT_EQ(p.s[k].method_out(), c.each);
			EXPECT_EQ(p.s[k].method_in(), c.each);
			EXPECT_FALSE(p.s[k].broken());
		}
		EXPECT_LT(p.s[0].coded_out * 2, p.s[0].plain_out);
		/* once agreed, nothing more to say */
		size_t before = p.frames;
		for (int i = 0; i < 50; i++) {
			p.write(0, text(50, i));
			p.tick();
		}
		EXPECT_EQ(p.frames, before);
	}
}

/* lost SQUEEZE frames cost time and nothing else */
TEST(Varc, SqueezeLostFrames)
{
	ZPair p;
	p.s[0].offer(Z_ALL, nullptr);
	p.s[1].offer(Z_ALL, nullptr);
	std::vector<u8> sent;
	for (int i = 0; i < 120; i++) {
		/* most frames lost, at each stage */
		p.deaf = i % 7 != 0;
		std::vector<u8> t = text(200, i);
		p.write(0, t);
		sent.insert(sent.end(), t.begin(), t.end());
		p.tick();
	}
	p.deaf = false;
	for (int i = 0; i < 10; i++)
		p.tick();
	EXPECT_TRUE(p.got[1] == sent);
	EXPECT_EQ(p.s[0].method_out(), Z_LZ);
	EXPECT_EQ(p.s[0].held(), 0u);
}

/* the one frame that tells end 0 that end 1 knows its method is lost:
   end 0 asks again, and end 1 answers (12.1) */
TEST(Varc, SqueezeLostAnswer)
{
	ZPair p;
	p.s[0].offer(Z_ALL, nullptr);
	p.s[1].offer(Z_ALL, nullptr);
	std::vector<u8> sent;
	bool dropped = false;
	for (int i = 0; i < 40; i++) {
		std::vector<u8> t = text(200, i);
		p.write(0, t);
		sent.insert(sent.end(), t.begin(), t.end());
		p.now += 801;
		std::vector<u8> b[2];
		bool said[2];
		for (int k = 0; k < 2; k++)
			said[k] = p.s[k].say(p.now, 8000, &b[k]);
		for (int k = 0; k < 2; k++) {
			if (!said[k])
				continue;
			/* end 1's first frame with Heard: lost */
			bool heard = b[k].size() >= 19 &&
				!std::all_of(b[k].begin() + 11, b[k].begin() + 19,
					     [](u8 o) { return o == 0xFF; });
			if (k == 1 && heard && !dropped) {
				dropped = true;
				continue;
			}
			p.s[1 - k].hear(b[k].data(), b[k].size(),
					&p.line[1 - k]);
		}
		for (int k = 0; k < 2; k++) {
			p.s[1 - k].read(p.line[k].data(), p.line[k].size(),
					&p.got[1 - k]);
			p.line[k].clear();
		}
	}
	EXPECT_TRUE(dropped);
	EXPECT_TRUE(p.got[1] == sent);
	EXPECT_EQ(p.s[0].method_out(), Z_LZ);
	EXPECT_EQ(p.s[0].held(), 0u);
}

/* no common method, or a far end without compression: the stream as it
   is */
TEST(Varc, SqueezeNone)
{
	/* nothing in common: both speak, neither compresses */
	struct dp_varcz z = core_z();
	ZPair p;
	p.s[0].offer(Z_V44, &z);
	p.s[1].offer(Z_LZ, &z);
	std::vector<u8> w = { 'p', 'l', 'a', 'i', 'n' };
	for (int i = 0; i < 21; i++) {
		p.write(0, w);
		p.tick();
	}
	EXPECT_EQ(p.got[1].size(), 5u * 21);
	EXPECT_EQ(p.s[0].method_out(), 0);
	EXPECT_EQ(p.s[1].method_in(), 0);
	/* a far end that has none: the stream as it is, and it is not
	   asked for ever */
	ZPair q;
	q.s[0].offer(Z_ALL, nullptr);
	for (int i = 0; i < 400; i++) {
		q.write(0, w);
		q.tick();
	}
	EXPECT_EQ(q.got[1].size(), 5u * 400);
	size_t before = q.frames;
	for (int i = 0; i < 100; i++)
		q.tick();
	EXPECT_EQ(q.frames, before);
	/* V.42bis and V.44 are offered only with a core that has them */
	ZPair r;
	r.s[0].offer(Z_ALL, nullptr);
	r.s[1].offer(Z_V44, &z);
	for (int i = 0; i < 20; i++) {
		r.write(0, w);
		r.tick();
	}
	EXPECT_EQ(r.s[0].method_out(), 0);
	EXPECT_EQ(r.got[1].size(), 5u * 20);
}

/* SLOWED and AGAIN on the handshake's carrier (4.7), from each end to
   the other */
TEST(Varc, WatchMessages)
{
	for (int k = 0; k < 2; k++) {
		Watch a, b;
		a.init(k == 0, 8000);
		b.init(k != 0, 8000);
		a.tell(2);
		int slowed = 0, again = 0;
		u8 speed = 0;
		for (int i = 0; i < 2 * 8000; i++) {
			if (i == 8000)
				a.tell_again();
			Watch::Said s = b.hear(a.say(), &speed);
			slowed += s == Watch::SLOWED && speed == 2;
			again += s == Watch::AGAIN;
		}
		/* said three times; at least one heard */
		EXPECT_GE(slowed, 1) << k;
		EXPECT_LE(slowed, 3) << k;
		EXPECT_GE(again, 1) << k;
		EXPECT_FALSE(a.saying());
	}
}

/* the low-density code (11.10): each data column has three squares, no
   two columns meet twice in the same pair of rows (no loop of four); a
   codeword meets every check, and one bit changed does not; a word
   through noise 1.5 dB from the limit is read, and through much more
   noise it is not and the decoder says so */
TEST(Varc, LdpcCode)
{
	std::vector<s32> in_column(LDPC_COLUMNS, 0);
	for (s32 r = 0; r < LDPC_ROWS; r++)
		for (const LdpcSquare &sq : ldpc_row(r))
			in_column[sq.column]++;
	for (s32 c = 0; c < LDPC_COLUMNS - LDPC_ROWS; c++)
		EXPECT_EQ(in_column[c], 3) << c;
	for (s32 c1 = 0; c1 < LDPC_COLUMNS; c1++)
		for (s32 c2 = c1 + 1; c2 < LDPC_COLUMNS; c2++)
			for (s32 r1 = 0; r1 < LDPC_ROWS; r1++)
				for (s32 r2 = r1 + 1; r2 < LDPC_ROWS; r2++) {
					s32 t[2][2] = { { -1, -1 }, { -1, -1 } };
					for (const LdpcSquare &sq : ldpc_row(r1)) {
						if (sq.column == c1) t[0][0] = sq.turn;
						if (sq.column == c2) t[0][1] = sq.turn;
					}
					for (const LdpcSquare &sq : ldpc_row(r2)) {
						if (sq.column == c1) t[1][0] = sq.turn;
						if (sq.column == c2) t[1][1] = sq.turn;
					}
					if (t[0][0] < 0 || t[0][1] < 0 ||
					    t[1][0] < 0 || t[1][1] < 0)
						continue;
					s32 d = t[0][0] - t[1][0] - t[0][1] + t[1][1];
					EXPECT_NE(((d % LDPC_SIDE) + LDPC_SIDE) % LDPC_SIDE, 0)
						<< c1 << " " << c2;
				}
	std::mt19937 rng(3);
	std::normal_distribution<f64> g(0, 1);
	const f64 rate = static_cast<f64>(LDPC_DATA) / LDPC_LENGTH;
	for (s32 k = 0; k < 6; k++) {
		std::vector<u8> data(LDPC_DATA);
		for (u8 &b : data)
			b = rng() & 1;
		std::vector<u8> word = ldpc_encode(data);
		ASSERT_EQ(word.size(), static_cast<size_t>(LDPC_LENGTH));
		EXPECT_TRUE(std::equal(data.begin(), data.end(), word.begin()));
		EXPECT_TRUE(ldpc_holds(word));
		std::vector<u8> wrong = word;
		wrong[rng() % LDPC_LENGTH] ^= 1;
		EXPECT_FALSE(ldpc_holds(wrong));
		/* two levels through noise at Eb/N0 3.7 dB (k < 4), and at
		   1 dB */
		f64 ebn0 = k < 4 ? 3.7 : 1.0;
		f64 sigma = std::sqrt(1 / (2 * rate *
					      std::pow(10.0, ebn0 / 10)));
		std::vector<f32> sure(LDPC_LENGTH);
		for (s32 i = 0; i < LDPC_LENGTH; i++) {
			f64 x = (word[i] ? -1.0 : 1.0) + sigma * g(rng);
			sure[i] = static_cast<f32>(2 * x / (sigma * sigma));
		}
		std::vector<u8> got;
		bool read = ldpc_decode(sure, &got);
		if (k < 4) {
			EXPECT_TRUE(read) << k;
			EXPECT_TRUE(got == word) << k;
		} else {
			EXPECT_FALSE(read) << k;
		}
		/* the same decode in steps of some rows (as ScRx does it
		   over the samples): the same word */
		LdpcDecoder dec;
		dec.start(sure);
		s32 steps = 0;
		while (!dec.step(3))
			steps++;
		EXPECT_LE(steps, LDPC_ROWS * 40 / 3 + 1) << k;
		EXPECT_TRUE(dec.done()) << k;
		EXPECT_EQ(dec.read(), read) << k;
		EXPECT_TRUE(dec.word() == got) << k;
	}
}

/* the grid of the low-density code (11.10): each frame number of a
   small grid has its own rings and comes back from them; the points have a mean power of
   1; a block comes back as it went, without noise, and through noise
   2.6 dB above the limit of its bits from 104 bits a frame (13 a
   symbol, the least that BinModem asks for) */
TEST(Varc, LdpcCells)
{
	for (u16 f : { 36, 40, 43 }) {
		CellGrid g(f);
		ASSERT_LE(g.shell_bits(), 16u);
		std::set<std::array<s32, CELLS_FRAME>> seen;
		for (u64 n = 0; n < (1ull << g.shell_bits()); n++) {
			auto r = g.rings_for(n);
			for (s32 x : r)
				EXPECT_LT(x, g.rings());
			EXPECT_TRUE(seen.insert(r).second) << f << " " << n;
			EXPECT_EQ(g.number_of(r), n) << f;
		}
	}
	std::mt19937 rng(5);
	std::normal_distribution<f64> gauss(0, 1);
	for (u16 f : { 36, 64, 104, 123, 160, 181, 203 }) {
		CellGrid g(f);
		size_t octets = static_cast<size_t>(CellGrid::block_bits(f) / 8);
		for (s32 k = 0; k < 2; k++) {
			std::vector<u8> d(octets);
			for (u8 &o : d)
				o = static_cast<u8>(rng());
			BitReader r;
			r.init(d.data(), d.size());
			std::vector<std::complex<f64>> z = g.encode(&r);
			ASSERT_EQ(z.size(), static_cast<size_t>(CELLS_BLOCK));
			f64 p = 0;
			for (auto &v : z)
				p += std::norm(v);
			EXPECT_NEAR(10 * std::log10(p / CELLS_BLOCK), 0, 0.3) << f;
			/* k 1: noise 2.6 dB above the limit of f / 8 bits a
			   symbol */
			f64 noise = 1e-12;
			if (k == 1 && f < 104)
				continue;
			if (k == 1)
				noise = std::pow(10.0, -(10 * std::log10(
					std::pow(2.0, f / 8.0) - 1) + 2.6) / 10);
			f64 sigma = std::sqrt(noise / 2);
			for (auto &v : z)
				v += std::complex<f64>(sigma * gauss(rng),
							  sigma * gauss(rng));
			BitWriter w;
			EXPECT_TRUE(g.decode(z, noise, &w)) << f << " " << k;
			EXPECT_TRUE(w.finish(octets) == d) << f << " " << k;
		}
	}
}

/* The turns of two sound cards on one pair of wires (4.8): the caller
   sends alone, then the answerer, then the two together; never two
   alone at once.  The line adds the two ends, and a little noise. */
TEST(Varc, TurnsOnePair)
{
	const f64 fs = 48000;
	varc::Turns c, a;
	/* the handshake's power: a tone at 0.3 */
	c.init(true, fs, 0.045);
	a.init(false, fs, 0.045);
	std::mt19937 rng(7);
	std::normal_distribution<f64> n(0, 1e-4);
	f64 sc = 0, sa = 0;
	s64 c_mine = -1, a_mine = -1, c_both = -1, a_both = -1;
	for (s64 k = 0; k < static_cast<s64>(20 * fs); k++) {
		f64 tone = 0.3 * std::sin(2 * M_PI * 1800 * k / fs);
		/* what each end sent at the last sample */
		f64 line = sc + sa + n(rng);
		varc::Turns::Step s1 = c.hear(line);
		varc::Turns::Step s2 = a.hear(line);
		EXPECT_FALSE(s1 == varc::Turns::MINE &&
			     s2 == varc::Turns::MINE) << k;
		if (s1 == varc::Turns::MINE && c_mine < 0)
			c_mine = k;
		if (s2 == varc::Turns::MINE && a_mine < 0)
			a_mine = k;
		if (s1 == varc::Turns::BOTH && c_both < 0)
			c_both = k;
		if (s2 == varc::Turns::BOTH && a_both < 0)
			a_both = k;
		sc = c.muted() ? 0 : tone;
		sa = a.muted() ? 0 : tone;
	}
	ASSERT_GE(c_mine, 0);
	ASSERT_GT(a_mine, c_mine);
	EXPECT_TRUE(c.heard_far());
	EXPECT_TRUE(a.heard_far());
	/* the caller's turn is 2 s; the answerer's starts 0.1 s after */
	EXPECT_NEAR(static_cast<f64>(a_mine - c_mine) / fs, 2.1, 0.05);
	/* the two go on together within 50 ms, 4 s after the turns
	   start */
	EXPECT_NEAR(static_cast<f64>(c_both - a_both) / fs, 0, 0.05);
	EXPECT_LT(static_cast<f64>(a_both) / fs, 5.0);
}

/* An answerer that hears no turn of the caller takes its own after
   4 s, then goes on (4.8). */
TEST(Varc, TurnsNoCaller)
{
	const f64 fs = 48000;
	varc::Turns a;
	a.init(false, fs, 0.045);
	s64 mine = -1, both = -1;
	for (s64 k = 0; k < static_cast<s64>(10 * fs); k++) {
		varc::Turns::Step s = a.hear(0);
		if (s == varc::Turns::MINE && mine < 0)
			mine = k;
		if (s == varc::Turns::BOTH && both < 0)
			both = k;
	}
	EXPECT_FALSE(a.heard_far());
	EXPECT_NEAR(static_cast<f64>(mine) / fs, 4.05, 0.05);
	EXPECT_NEAR(static_cast<f64>(both - mine) / fs, 2.0, 0.01);
}

/* the ear of the probe tones (4.2) on lines of different bands: the
   tones at 0.04 each, the gain of each as the line passes it */
TEST(Varc, ProbeFit)
{
	const f64 fr[7] = { 0.225, 0.375, 0.0125, 0.025, 0.45, 0.475,
			       0.4875 };
	/* the fit of a line with these gains (amplitude) of the 7 tones */
	auto fit = [&](std::array<f64, 7> g, f64 noise) {
		dsp::varc::ProbeEar e;
		e.init(8000);
		std::mt19937 rng(3);
		std::normal_distribution<f64> n(0, noise);
		for (int t = 0; t < 8000; t++) {
			f64 x = noise > 0 ? n(rng) : 0;
			for (int k = 0; k < 7; k++)
				x += g[k] * 0.04 * std::sin(2 * M_PI * fr[k] * t +
							    k);
			e.sample(static_cast<f32>(x));
		}
		return e.fit();
	};
	/* flat: the widest fit */
	EXPECT_EQ(fit({ 1, 1, 1, 1, 1, 1, 1 }, 1e-4), 1);
	/* 100 Hz 12 dB down: fit 2 (200 Hz to 3800 Hz) */
	EXPECT_EQ(fit({ 1, 1, 0.25, 1, 1, 1, 1 }, 1e-4), 2);
	/* the top above 3600 Hz gone too: fit 3 */
	EXPECT_EQ(fit({ 1, 1, 0.25, 1, 1, 0.1, 0.1 }, 1e-4), 3);
	/* a telephone band (300 to 3400 Hz): the carrier as built */
	EXPECT_EQ(fit({ 1, 1, 0.1, 0.1, 0.1, 0.05, 0.05 }, 1e-4), 0);
	/* 4 dB down at an edge still passes */
	EXPECT_EQ(fit({ 1, 1, 0.65, 1, 1, 1, 0.65 }, 1e-4), 1);
	/* no probe: nothing */
	EXPECT_EQ(fit({ 0, 0, 0, 0, 0, 0, 0 }, 1e-3), -1);
}

/* The probe of the whole band (4.8): two ends on one line with noise
   70 dB down hear the far comb, stop after 1 s, and each hears the
   choice of the other.  An end with no far comb stops after 2 s. */
TEST(Varc, SurveyBackToBack)
{
	const f64 fs = 48000;
	Survey s[2];
	s[0].init(true, fs, SC_LEVEL);
	s[1].init(false, fs, SC_LEVEL);
	std::mt19937 rng(3);
	std::normal_distribution<f64> n(0, SC_LEVEL * 3e-4);
	f64 y[2] = { 0, 0 };
	s64 k = 0;
	for (; k < static_cast<s64>(3 * fs) && !(s[0].done() && s[1].done());
	     k++) {
		/* one pair of wires: each end hears both combs */
		f64 line = y[0] + y[1] + n(rng);
		for (int e = 0; e < 2; e++) {
			s[e].hear(line);
			y[e] = s[e].say();
		}
	}
	EXPECT_NEAR(static_cast<f64>(k) / fs, 1.0, 0.01);
	for (int e = 0; e < 2; e++) {
		EXPECT_TRUE(s[e].heard_far()) << e;
		EXPECT_GT(s[e].clearest_db(), 40) << e;
	}
	s[0].choose(0);
	s[1].choose(5);
	for (s64 j = 0; j < static_cast<s64>(fs); j++) {
		f64 line = y[0] + y[1] + n(rng);
		for (int e = 0; e < 2; e++) {
			s[e].hear(line);
			y[e] = s[e].say();
		}
	}
	EXPECT_EQ(s[0].chosen(), 5);
	EXPECT_EQ(s[1].chosen(), 0);

	/* no far comb */
	Survey alone;
	alone.init(true, fs, SC_LEVEL);
	k = 0;
	for (; k < static_cast<s64>(3 * fs) && !alone.done(); k++)
		alone.hear(n(rng));
	EXPECT_FALSE(alone.heard_far());
	EXPECT_NEAR(static_cast<f64>(k) / fs, 2.0, 0.01);
}

/* V.ARC/QAM with wide fit 1 at 48000 Hz on a clean line, delayed by 0
   to 3 samples (a part of a symbol of the fit): the receiver finds the
   time between two samples, and measures 65 dB and more (4.8, 11.7) */
TEST(Varc, QamWideFitTiming)
{
	const Fit &f = WIDE_FITS[0];
	const f64 fs = 48000, own = 3 * f.baud * fs;
	for (int delay = 0; delay <= 3; delay++) {
		ScShape s = ScShape::fitted(SC_BAUD * f.carrier / f.baud,
					    f.rolloff);
		s.pace = own / SC_BUILT;
		Fitted tx(std::make_unique<ScTx>(s), own, fs);
		Unfitted rx(std::make_unique<ScRx>(s), own, fs);
		std::mt19937 rng(11);
		std::deque<f64> q(static_cast<size_t>(delay), 0.0);
		f64 snr = 0;
		for (s64 n = 0; n < 48000 * 3 && snr == 0; n++) {
			Layout l;
			if (tx.wants(&l)) {
				std::vector<u8> line(static_cast<size_t>(l.room));
				for (u8 &o : line)
					o = static_cast<u8>(rng());
				tx.give(line.data());
			}
			q.push_back(tx.next());
			rx.feed(q.front());
			q.pop_front();
			Table t;
			if (rx.proposal(&t))
				snr = rx.health().snr_db;
		}
		EXPECT_GT(snr, 65) << delay;
	}
}
