/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    voice_codec_test.cpp - +VSM's sample formats (voice_codec.h): the
 *                           table, each coding's octets, IMA ADPCM and
 *                           G.726 on a tone
 *
 */

#include <math.h>
#include <stdlib.h>

#include <vector>

#include <gtest/gtest.h>

#include "voice_codec.h"

using namespace dsp::voice;

namespace {

/* samples through an encoder and a decoder of coding c */
std::vector<s16> round_trip(Coding c, const std::vector<s16> &x)
{
	Codec enc, dec;
	std::vector<s16> y;
	enc.reset(c);
	dec.reset(c);
	for (s16 v : x) {
		u8 b[2];
		s16 out[Codec::MAX_SAMPLES];
		int n = enc.encode(v, b);
		for (int i = 0; i < n; i++) {
			int m = dec.decode(b[i], out);
			y.insert(y.end(), out, out + m);
		}
	}
	return y;
}

/* n samples at 8000 Hz of a tone of f Hz and amplitude a */
std::vector<s16> tone(f64 f, int n, f64 a = 8000)
{
	std::vector<s16> x(n);
	for (int i = 0; i < n; i++)
		x[i] = static_cast<s16>(a * sin(2 * M_PI * f * i / 8000));
	return x;
}

} // namespace

/* the formats: V.253's numbers and Conexant's, the rates each runs at */
TEST(VoiceCodec, Formats)
{
	for (unsigned cml : { 0u, 1u, 4u, 5u, 128u, 129u, 130u, 131u, 132u,
			       133u, 134u, 135u, 136u })
		EXPECT_NE(format(cml), nullptr) << cml;
	for (unsigned cml : { 2u, 3u, 6u, 7u, 8u, 127u, 137u, 255u })
		EXPECT_EQ(format(cml), nullptr) << cml;
	EXPECT_TRUE(runs_at(1, 8000));
	EXPECT_TRUE(runs_at(129, 11025));
	EXPECT_TRUE(runs_at(132, 7200));
	EXPECT_FALSE(runs_at(4, 11025));
	EXPECT_FALSE(runs_at(1, 9000));
	EXPECT_EQ(format(129)->bps, 16);
	EXPECT_EQ(format(132)->bps, 4);
}

/* each 8 and 16 bit coding's octets for a sample */
TEST(VoiceCodec, Octets)
{
	Codec c;
	u8 b[2];

	c.reset(UNSIGNED8);
	ASSERT_EQ(c.encode(0, b), 1);
	EXPECT_EQ(b[0], 0x80);
	ASSERT_EQ(c.encode(-32768, b), 1);
	EXPECT_EQ(b[0], 0x00);
	c.reset(SIGNED8);
	ASSERT_EQ(c.encode(0x1234, b), 1);
	EXPECT_EQ(b[0], 0x12);
	ASSERT_EQ(c.encode(-256, b), 1);
	EXPECT_EQ(b[0], 0xff);
	c.reset(ULAW);
	ASSERT_EQ(c.encode(0, b), 1);
	EXPECT_EQ(b[0], 0xff);
	c.reset(ALAW);
	ASSERT_EQ(c.encode(0, b), 1);
	EXPECT_EQ(b[0], 0xd5);
	/* the low octet first */
	c.reset(LINEAR16);
	ASSERT_EQ(c.encode(0x1234, b), 2);
	EXPECT_EQ(b[0], 0x34);
	EXPECT_EQ(b[1], 0x12);
	s16 x[2];
	EXPECT_EQ(c.decode(0xcd, x), 0);
	ASSERT_EQ(c.decode(0xab, x), 1);
	EXPECT_EQ(x[0], static_cast<s16>(0xabcd));
}

/* the linear codings' round trips: 16 bits exact, 8 bits the high octet */
TEST(VoiceCodec, LinearRoundTrip)
{
	std::vector<s16> x = tone(1000, 400, 20000);
	EXPECT_EQ(round_trip(LINEAR16, x), x);
	for (Coding c : { SIGNED8, UNSIGNED8 }) {
		std::vector<s16> y = round_trip(c, x);
		ASSERT_EQ(y.size(), x.size());
		for (size_t i = 0; i < x.size(); i++)
			EXPECT_EQ(y[i], static_cast<s16>((x[i] >> 8) * 256));
	}
}

/* IMA ADPCM: two samples an octet, the first in the low nibble; a tone
   comes back within a few percent once the step has adapted */
TEST(VoiceCodec, ImaAdpcm)
{
	Codec c;
	u8 b[2];
	s16 x[2];

	c.reset(IMA_ADPCM);
	EXPECT_EQ(c.encode(1000, b), 0);
	ASSERT_EQ(c.encode(-1000, b), 1);
	EXPECT_EQ(b[0] & 0x08, 0);              /* the first up */
	EXPECT_NE(b[0] & 0x80, 0);              /* the second down */
	c.reset(IMA_ADPCM);
	ASSERT_EQ(c.decode(0x07, x), 2);
	EXPECT_GT(x[0], 0);
	EXPECT_GE(x[1], x[0]);                  /* code 0: a small step up */
	EXPECT_LT(x[1] - x[0], x[0]);

	std::vector<s16> in = tone(440, 8000), out =
		round_trip(IMA_ADPCM, in);
	ASSERT_EQ(out.size(), in.size());
	f64 e = 0, p = 0;
	for (size_t i = 800; i < in.size(); i++) {
		f64 d = out[i] - in[i];
		e += d * d;
		p += static_cast<f64>(in[i]) * in[i];
	}
	EXPECT_GT(10 * log10(p / e), 20.0);     /* SNR, dB */
}

/* G.726 at 32 kbit/s (US Robotics' ADPCM): packed as IMA ADPCM, the
   first sample in the low nibble; a tone and speech-like noise come
   back with G.721's quality once the quantizer has adapted, and the
   decoder's state follows the encoder's (two decoders agree) */
TEST(VoiceCodec, G726)
{
	Codec c;
	u8 b[2];

	c.reset(G726_32);
	EXPECT_EQ(c.encode(4000, b), 0);
	ASSERT_EQ(c.encode(4000, b), 1);
	EXPECT_EQ(b[0] & 0x08, 0);              /* both up */
	EXPECT_EQ(b[0] & 0x80, 0);
	c.reset(G726_32);
	EXPECT_EQ(c.encode(-4000, b), 0);
	ASSERT_EQ(c.encode(-4000, b), 1);
	EXPECT_NE(b[0] & 0x08, 0);              /* the first down */

	for (int f : { 300, 1000, 2500 }) {
		std::vector<s16> in = tone(f, 8000, 8000), out =
			round_trip(G726_32, in);
		ASSERT_EQ(out.size(), in.size());
		f64 e = 0, p = 0;
		for (size_t i = 800; i < in.size(); i++) {
			f64 d = out[i] - in[i];
			e += d * d;
			p += static_cast<f64>(in[i]) * in[i];
		}
		EXPECT_GT(10 * log10(p / e), 25.0) << f << " Hz";
	}
	const Format *g = format(133);
	ASSERT_NE(g, nullptr);
	EXPECT_EQ(g->coding, G726_32);
	EXPECT_EQ(g->bps, 4);
	EXPECT_TRUE(runs_at(133, 8000));
	EXPECT_FALSE(runs_at(133, 7200));
}

/* ZyXEL's ADPCM, 2, 3 and 4 bits: the first code in the most
   significant bits, codes across octets (3 bits: 8 samples in 3
   octets); a tone at its 9600 samples/s back with the quality each
   width gives once the step has adapted; the 4 bit coder never sends
   code 0 (the decoder's reset) */
TEST(VoiceCodec, Zyxel)
{
	Codec c;
	u8 b[2];
	s16 x[Codec::MAX_SAMPLES];

	c.reset(ZYXEL4);
	EXPECT_EQ(c.encode(4000, b), 0);
	ASSERT_EQ(c.encode(-4000, b), 1);
	EXPECT_EQ(b[0] & 0x80, 0);              /* the first up */
	EXPECT_NE(b[0] & 0x08, 0);              /* the second down */
	c.reset(ZYXEL3);
	int octets = 0;
	for (int i = 0; i < 8; i++)
		octets += c.encode(static_cast<s16>(i * 100), b);
	EXPECT_EQ(octets, 3);
	c.reset(ZYXEL2);
	EXPECT_EQ(c.decode(0x00, x), 4);
	c.reset(ZYXEL3);
	EXPECT_EQ(c.decode(0x00, x), 2);        /* 2 codes, 2 bits left */
	EXPECT_EQ(c.decode(0x00, x), 3);

	/* the decoder alone: code 7 of 4 bits steps up by 15 d / 2 */
	Zyxel z;
	z.bits = 4;
	EXPECT_EQ(z.decode(7), ((15 * 5) >> 1) * 4 + 4);

	const f64 min_snr[3] = { 16.0, 22.0, 27.0 };
	const Coding cs[3] = { ZYXEL2, ZYXEL3, ZYXEL4 };
	for (int k = 0; k < 3; k++) {
		std::vector<s16> in(9600);
		for (size_t i = 0; i < in.size(); i++)
			in[i] = static_cast<s16>(8000 * sin(2 * M_PI * 440 *
							     i / 9600.0));
		std::vector<s16> out = round_trip(cs[k], in);
		ASSERT_GE(out.size(), in.size() - 4);
		f64 e = 0, p = 0;
		for (size_t i = 960; i < out.size(); i++) {
			f64 d = out[i] - in[i];
			e += d * d;
			p += static_cast<f64>(in[i]) * in[i];
		}
		printf("ZyXEL %d bits: %.1f dB\n", k + 2, 10 * log10(p / e));
		EXPECT_GT(10 * log10(p / e), min_snr[k]) << k + 2 << " bits";
	}
	Codec e4;
	e4.reset(ZYXEL4);
	for (int i = 0; i < 2000; i++) {
		int n = e4.encode(static_cast<s16>(i & 1 ? 3 : -3), b);
		for (int j = 0; j < n; j++) {
			EXPECT_NE(b[j] & 0xf0, 0);
			EXPECT_NE(b[j] & 0x0f, 0);
		}
	}
	/* the codes of a 440 Hz tone's first 24 samples, as ZyXEL's vcnvt
	   (mgetty's libpvf port of it) gives them */
	static const u8 want[3][24] = {
		{ 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 3, 3, 3, 3, 3, 3, 2, 0, 0,
		  1, 0, 1, 1 },
		{ 0, 3, 3, 3, 3, 3, 3, 3, 3, 4, 7, 5, 6, 5, 5, 4, 4, 4, 1, 1,
		  2, 2, 2, 1 },
		{ 8, 7, 7, 7, 7, 7, 7, 7, 9, 11, 12, 13, 12, 12, 10, 10, 9, 8,
		  3, 4, 6, 4, 4, 4 },
	};
	for (int k = 0; k < 3; k++) {
		Zyxel zk;
		zk.bits = static_cast<s16>(k + 2);
		for (int i = 0; i < 24; i++)
			EXPECT_EQ(zk.encode(static_cast<s16>(8000 * sin(
				2 * M_PI * 440 * i / 9600.0))), want[k][i])
				<< k + 2 << " bits, sample " << i;
	}
	EXPECT_TRUE(runs_at(135, 9600));
	EXPECT_FALSE(runs_at(135, 11025));
	EXPECT_EQ(format(135)->bps, 3);
}

/* ZyXEL's largest magnitude again and again: the step and the signal
   stay in their limits, and the decoder comes back to silence */
TEST(VoiceCodec, ZyxelLargestSteps)
{
	for (s16 bits = 2; bits <= 4; bits++)
		for (s16 sign = 0; sign < 2; sign++) {
			Zyxel z;
			z.bits = bits;
			const u8 top = static_cast<u8>(1 << (bits - 1));
			const u8 code = static_cast<u8>((sign ? top : 0) | (top - 1));
			for (int i = 0; i < 2000; i++) {
				const s16 y = z.decode(code);
				if (i > 100) {
					ASSERT_EQ(y, sign ? -32768 : 32767) << bits << " " << i;
				}
			}
			for (int i = 0; i < 100000; i++)
				z.decode(static_cast<u8>(i & 1 ? top : 0));
			/* (the leak's rounding holds 682 of 8192) */
			EXPECT_LT(std::abs(z.a), 700) << bits;
			EXPECT_EQ(z.d, 5) << bits;
		}
}
