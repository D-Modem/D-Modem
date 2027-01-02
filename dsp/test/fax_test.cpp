/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    fax_test.cpp - the fax without a modem core: each class 1
 *    modulation from its transmitter into its receiver, the page coding
 *    (T.4/T.6, TIFF) also against libtiff, and two T.30 machines back to
 *    back sending a document: in black and white, colour (T.42, T.43,
 *    T.44) and with binary files (T.434)
 *
 *    fax_test --gtest_list_tests    the cases
 *    DSP_DEBUG=<level>              the DSP's log
 */

#include <functional>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <deque>
#include <random>
#include <string>
#include <vector>

#include "../fax.h"
#include "../fax_header.h"
#include "fax_util.h"
#include "t30.h"
#include "t4.h"
#include "t434.h"

using namespace dsp;

/* DSP_DEBUG into the DSP's log level */
static void debug_level()
{
	if (getenv("DSP_DEBUG"))
		dsplibs_debug_level = atoi(getenv("DSP_DEBUG"));
}

/*
 *    the modulations, transmitter -> receiver
 *
 */

struct Loopback {
	int code;       /* class 1 modulation code (+FTM) */
	f32 snr;      /* dB */
	long bits;
	int srate;
	int page;       /* the bits of a light test page of this seed in MH
			   (bits: at least so many a row), 0: PRBS */
};

/* a modulation's transmitter into its receiver (FaxModulation's and
   FaxHole's) */
class FaxLoop : public testing::Test {
protected:
	unsigned prbs = 0x1234567;
	std::vector<u8> txb, rxb;
	long ntx = 0, nrx = 0, maxbits = 0;
	Biquad tilt;
	f32 noise = 0;
	T4Bits page = {};
	f32 hole_s = 0;       /* > 0: the receiver's input silent from
				   then on (s after the signal starts) */
	f32 hole_ms = 0;      /* for this long (a lost packet) */
	long first_err = -1, last_err = -1;  /* bits, after a run() */

	/* the test page's bits freed */
	~FaxLoop() override { page.release(); }
	/* the transmitter's next bit: the page's or PRBS 2^23-1, kept in
	   txb; FAX_BIT_END after maxbits */
	static s16 get_bit(void *ctx) {
		FaxLoop *t = static_cast<FaxLoop *>(ctx);
		int b;
		if (t->ntx >= t->maxbits)
			return FAX_BIT_END;
		if (t->page.n) {
			t->txb[t->ntx] = (u8)t4_bits_get(&t->page, t->ntx);
			return t->txb[t->ntx++];
		}
		b = ((t->prbs >> 22) ^ (t->prbs >> 17)) & 1;
		t->prbs = (t->prbs << 1) | b;
		t->txb[t->ntx++] = b;
		return b;
	}
	/* a received bit into rxb (2 * maxbits at most) */
	static void put_bit(void *ctx, s16 bit) {
		FaxLoop *t = static_cast<FaxLoop *>(ctx);
		if (t->nrx < 2 * t->maxbits)
			t->rxb[t->nrx++] = bit;
	}

	/* one transmission: all bits must arrive intact (with a hole: all
	   but the bits within hole_ms + 60 ms of it) */
	testing::AssertionResult run(enum fax_mod mod, int short_train,
				     int srate, FaxRxMemory *mem);
};

class FaxModulation : public FaxLoop,
		      public testing::WithParamInterface<Loopback> {};

/* 0.1 s of silence, the signal through a delay of 64 samples, the tilt,
   a gain of 0.5 and the noise, and silence until the receiver loses
   the carrier (120 s at most); the offset of the received bits with
   the fewest errors in the first 256 sent (2000 at most), then every
   bit sent must have come at it, the last 64 excepted.  With hole_ms,
   the input is silent for that time hole_s after the signal starts,
   and the bit errors may span hole_ms + 60 ms of bits */
testing::AssertionResult FaxLoop::run(enum fax_mod mod, int short_train,
					    int srate, FaxRxMemory *mem)
{
	FaxTx tx;
	FaxRx rx;
	f32 delay[64] = { 0 };
	long n, best = -1, err, i, off;
	const char *train = short_train ? " (short train)" : "";
	/* the silent input's samples: [hole_at, hole_end) */
	const long hole_at = hole_ms > 0 ?
		srate / 10 + (long)(hole_s * srate) : -1;
	const long hole_end = hole_at + (long)(hole_ms * srate / 1000);

	ntx = nrx = 0;
	prbs = 0x1234567;
	tx.init(mod, short_train, srate, get_bit, this);
	if (rx.init(mod, short_train, srate, put_bit, this, mem))
		return testing::AssertionFailure() << "receiver init" << train;
	/* a little silence, the signal, silence */
	for (n = 0; n < srate * 120L; n++) {
		f32 y = n > srate / 10 ? tx.sample() : 0;
		f32 x = delay[n & 63];
		delay[n & 63] = y;
		x = tilt.run(x) * 0.5f + noise * gauss();
		if (n >= hole_at && n < hole_end)
			x = 0;
		rx.sample(x);
		if (tx.done && n % srate == 0 && !rx.carrier)
			break;
	}
	rx.save(mem);
	rx.release();
	/* the offset with the fewest errors in the first 256 bits */
	for (off = 0, err = 64; off < 2000 && off + 256 <= nrx; off++) {
		long e = 0;
		for (i = 0; i < 256; i++)
			e += rxb[off + i] != txb[i];
		if (e < err) {
			err = e;
			best = off;
		}
	}
	if (best < 0)
		return testing::AssertionFailure() << "sent " << ntx <<
			", received " << nrx << " bits" << train <<
			": no alignment";
	first_err = last_err = -1;
	for (err = 0, i = 0; i < ntx && best + i < nrx; i++)
		if (rxb[best + i] != txb[i]) {
			err++;
			if (first_err < 0)
				first_err = i;
			last_err = i;
		}
	/* (a hole: the errors within its bits and 60 ms) */
	const long hole_bits = (long)((hole_ms + 60) * fax_mod_bps(mod) / 1000);
	if (hole_ms > 0 && err && last_err - first_err <= hole_bits)
		err = 0;
	if (err || i < ntx - 64)
		return testing::AssertionFailure() << train << " sent " << ntx <<
			", received " << nrx << " (offset " << best <<
			"), compared " << i << ", errors " << err <<
			" (bits " << first_err << " to " << last_err << ")";
	return testing::AssertionSuccess();
}

/* a class 1 code at its SNR and sample rate, the noise relative to its
   transmit level; a short train code after its long train */
TEST_P(FaxModulation, BitsArriveIntact)
{
	const Loopback &p = GetParam();
	enum fax_mod mod;
	s16 short_train;
	FaxRxMemory mem;

	debug_level();
	ASSERT_TRUE(fax_mod_from_code(p.code, &mod, &short_train));
	maxbits = p.bits;
	if (p.page) {
		T4Page pg;
		test_page(&pg, 0, p.page, 300);
		pg.encode_mh(&page, p.bits, 0, 1);
		pg.release();
		maxbits = (long)page.n;
	}
	txb.assign(maxbits, 0);
	rxb.assign(2 * maxbits, 0);
	srand(1);
	memset(&mem, 0, sizeof(mem));
	noise = fax_tx_rms(mod) * 0.5f * powf(10, -p.snr / 20);
	tilt.lowpass(3000, 0.6f, p.srate);
	/* V.17 short train codes: the long train at the same rate first,
	   then the short one with the equalizer kept */
	if (short_train) {
		EXPECT_TRUE(run(mod, 0, p.srate, &mem));
	}
	EXPECT_TRUE(run(mod, short_train, p.srate, &mem));
}

/* m<code>, then _snr<dB> and _<rate> if not 30 dB and 9600 Hz, and
   _page<seed>_min<bits> for a page */
static std::string loopback_name(const testing::TestParamInfo<Loopback> &i)
{
	std::string n = "m" + std::to_string(i.param.code);
	if (i.param.snr != 30)
		n += "_snr" + std::to_string((int)i.param.snr);
	if (i.param.srate != 9600)
		n += "_" + std::to_string(i.param.srate);
	if (i.param.page)
		n += "_page" + std::to_string(i.param.page) + "_min" +
			std::to_string(i.param.bits);
	return n;
}

INSTANTIATE_TEST_SUITE_P(Class1, FaxModulation, testing::Values(
	Loopback{ 24, 30, 20000, 9600 }, Loopback{ 48, 30, 20000, 9600 },
	Loopback{ 72, 30, 20000, 9600 }, Loopback{ 73, 30, 20000, 9600 },
	Loopback{ 74, 30, 20000, 9600 }, Loopback{ 96, 30, 20000, 9600 },
	Loopback{ 97, 30, 20000, 9600 }, Loopback{ 98, 30, 20000, 9600 },
	Loopback{ 121, 30, 20000, 9600 }, Loopback{ 122, 30, 20000, 9600 },
	Loopback{ 145, 30, 20000, 9600 }, Loopback{ 146, 30, 20000, 9600 },
	/* noise; V.17 short train at 8000 Hz */
	Loopback{ 48, 20, 20000, 9600 }, Loopback{ 96, 25, 20000, 9600 },
	Loopback{ 98, 25, 20000, 8000 },
	/* V.17 14400, long and short train, with pages that once lost a
	   row: their runs of the same few patterns moved the AGC and the
	   timing loop */
	Loopback{ 146, 30, 0, 9600, 7 }, Loopback{ 146, 30, 144, 9600, 16 },
	Loopback{ 146, 30, 0, 8000, 22 }, Loopback{ 146, 30, 144, 8000, 13 }),
	loopback_name);

/* the data bits that v27_get_bit() gave */
static int v27_bits;

/* a class 1 code and the length of a hole (ms) */
struct HoleCase {
	int code;
	int ms;
};

class FaxHole : public FaxLoop,
		public testing::WithParamInterface<HoleCase> {};

/* a lost packet in the data (the receiver's input silent for 10 to 40
   ms, 1.5 s after the signal starts): only the bits near the hole are
   wrong, the receiver does not lose the data after it */
TEST_P(FaxHole, OnlyTheHoleIsLost)
{
	const HoleCase &p = GetParam();
	enum fax_mod mod;
	s16 short_train;
	FaxRxMemory mem;

	debug_level();
	ASSERT_TRUE(fax_mod_from_code(p.code, &mod, &short_train));
	maxbits = 4 * fax_mod_bps(mod);
	txb.assign(maxbits, 0);
	rxb.assign(2 * maxbits, 0);
	srand(1);
	noise = fax_tx_rms(mod) * 0.5f * powf(10, -30.0f / 20);
	tilt.lowpass(3000, 0.6f, 9600);
	hole_s = 1.5f;
	hole_ms = static_cast<f32>(p.ms);
	memset(&mem, 0, sizeof(mem));
	EXPECT_TRUE(run(mod, short_train, 9600, &mem));
}

INSTANTIATE_TEST_SUITE_P(Class1, FaxHole, testing::Values(
	HoleCase{ 48, 20 }, HoleCase{ 48, 40 }, HoleCase{ 96, 20 },
	HoleCase{ 96, 40 }, HoleCase{ 145, 10 }, HoleCase{ 145, 20 },
	HoleCase{ 145, 40 }),
	[](const testing::TestParamInfo<HoleCase> &i) {
		return "m" + std::to_string(i.param.code) + "_" +
			std::to_string(i.param.ms) + "ms";
	});

/* the V.27 ter transmitter's data: 400 ones, then FAX_BIT_END */
static s16 v27_get_bit(void *)
{
	return ++v27_bits > 400 ? FAX_BIT_END : 1;
}

/* the V.27 ter transmitter at mod (FM_V27_4800 or FM_V27_2400) at 8000
   Hz, 400 data bits (ones), then the end: the times of its signal (ms):
   [0] the unmodulated carrier (segment 1), [1] the silence after it
   (segment 2), [2] the signal from the data's end to the last sample
   with energy (segment A of the turn-off, with the pulse shaping's
   tail), [3] from there to the end of the transmitter (segment B) */
static std::vector<f64> v27_times(enum fax_mod mod)
{
	FaxTx t;
	v27_bits = 0;
	t.init(mod, 0, 8000, v27_get_bit, nullptr);
	std::vector<f32> x;
	long end_at = -1;
	while (!t.done && x.size() < 8000 * 10) {
		x.push_back(t.sample());
		if (end_at < 0 && v27_bits > 400)
			end_at = static_cast<long>(x.size());
	}
	/* the first run of 2 ms or more without energy (40 dB under the
	   signal: the pulse shaping's tails below that), and its end */
	long n = static_cast<long>(x.size()), i = 0, gap0 = -1, gap1 = -1;
	for (long run = 0; i < n; i++) {
		run = fabsf(x[i]) < 33 ? run + 1 : 0;
		if (gap0 < 0 && run >= 16)
			gap0 = i - 15;
		if (gap0 >= 0 && run == 0) {
			gap1 = i;
			break;
		}
	}
	long last = n - 1;
	while (last > 0 && fabsf(x[last]) < 33)
		last--;
	return { gap0 / 8.0, (gap1 - gap0) / 8.0, (last - end_at) / 8.0,
		 (n - 1 - last) / 8.0 };
}

/* Tables 3 and 5/V.27 ter on the line, with protection against talker
   echo (the fax use): segment 1 185 to 200 ms, segment 2 20 to 25 ms;
   in the turn-off 5 to 10 ms of the data's end and ones (segment A),
   about 20 ms of silence (segment B), A and B 25 to 30 ms (1 ms more
   allowed for the edges) */
TEST(V27ter, SegmentTimes)
{
	for (enum fax_mod m : { FM_V27_4800, FM_V27_2400 }) {
		std::vector<f64> t = v27_times(m);
		const char *r = m == FM_V27_4800 ? "4800" : "2400";
		EXPECT_GE(t[0], 185) << r;
		EXPECT_LE(t[0], 200) << r;
		EXPECT_GE(t[1], 20) << r;
		EXPECT_LE(t[1], 25) << r;
		EXPECT_GE(t[2], 5) << r;
		EXPECT_LE(t[2], 10) << r;
		EXPECT_GE(t[3], 18) << r;
		EXPECT_LE(t[3], 23) << r;
		EXPECT_GE(t[2] + t[3], 25) << r;
		EXPECT_LE(t[2] + t[3], 31) << r;
	}
}

/* the V.29 transmitter's data: ones for as long as it runs */
static s16 v29_ones(void *)
{
	return 1;
}

/* the V.29 receiver's bits: discarded */
static void v29_sink(void *, s16)
{
}

/* the 4-wire V.29 receiver's circuit 109 (FaxRx with V29_ON_AMP,
   V29_OFF_AMP and V29_OFF_MS) at 8000 Hz: after 1 s of silence and 2 s
   of a V.29 9600 bit/s signal at dbm0, ON (true) or OFF; *off_ms: the
   ms to OFF after the signal stops */
static bool v29_109(f64 dbm0, f64 *off_ms)
{
	FaxTx t;
	t.init(FM_V29_9600, 0, 8000, v29_ones, nullptr);
	FaxRx r;
	EXPECT_EQ(r.init(FM_V29_9600, 0, 8000, v29_sink, nullptr, nullptr), 0);
	r.set_detector(V29_ON_AMP, V29_OFF_AMP, V29_OFF_MS);
	/* the transmitter's rms (3446) to dbm0 (0 dBm0: a sine of rms
	   15768) */
	const f64 g = 15768 * pow(10, dbm0 / 20) / 3446;
	for (int i = 0; i < 8000; i++)
		r.sample(0);
	for (int i = 0; i < 16000; i++)
		r.sample(static_cast<f32>(g * t.sample()));
	bool on = r.carrier != 0;
	int n = 0;
	for (; r.carrier && n < 8000; n++)
		r.sample(0);
	*off_ms = n / 8.0;
	r.release();
	return on;
}

/* 5.2/V.29 (a leased line): circuit 109 ON above -26 dBm, OFF below
   -31 dBm, ON to OFF in 30 +- 9 ms */
TEST(V29, Circuit109)
{
	f64 off;
	EXPECT_TRUE(v29_109(-25.5, &off));
	EXPECT_FALSE(v29_109(-31.5, &off));
	for (f64 l : { 0.0, -10.0, -20.0, -25.0 }) {
		ASSERT_TRUE(v29_109(l, &off)) << l;
		EXPECT_GE(off, 21) << l << " dBm0";
		EXPECT_LE(off, 39) << l << " dBm0";
	}
}

/* the V.17 receiver's circuit 109 at 8000 Hz (v33: the 4-wire V.33
   receiver's, with V33_ON_AMP, V33_OFF_AMP and V33_OFF_MS): after 1 s
   of silence and 2 s of a V.17 14400 bit/s signal (ones) at dbm0, ON
   (true) or OFF; *off_ms: the ms to OFF after the signal stops */
static bool v17_109(f64 dbm0, f64 *off_ms, bool v33 = false)
{
	FaxTx t;
	t.init(FM_V17_14400, 0, 8000, v29_ones, nullptr);
	FaxRx r;
	EXPECT_EQ(r.init(FM_V17_14400, 0, 8000, v29_sink, nullptr, nullptr),
		  0);
	if (v33)
		r.set_detector(V33_ON_AMP, V33_OFF_AMP, V33_OFF_MS);
	/* the transmitter's rms (3920) to dbm0 */
	const f64 g = 15768 * pow(10, dbm0 / 20) / 3920;
	for (int i = 0; i < 8000; i++)
		r.sample(0);
	for (int i = 0; i < 16000; i++)
		r.sample(static_cast<f32>(g * t.sample()));
	bool on = r.carrier != 0;
	int n = 0;
	for (; r.carrier && n < 8000; n++)
		r.sample(0);
	*off_ms = n / 8.0;
	r.release();
	return on;
}

/* 3.6 and 3.7/V.17: circuit 109 ON above -43 dBm, OFF below -48 dBm,
   ON to OFF 30 to 50 ms after the level falls */
TEST(V17, Circuit109)
{
	f64 off;
	EXPECT_TRUE(v17_109(-42.5, &off));
	EXPECT_FALSE(v17_109(-48.5, &off));
	for (f64 l : { 0.0, -10.0, -20.0, -30.0, -40.0 }) {
		ASSERT_TRUE(v17_109(l, &off)) << l;
		EXPECT_GE(off, 30) << l << " dBm0";
		EXPECT_LE(off, 50) << l << " dBm0";
	}
}

/* 5.2/V.33 (a leased line): circuit 109 ON above -26 dBm, OFF below
   -33 dBm, ON to OFF in 40 +- 10 ms */
TEST(V33, Circuit109)
{
	f64 off;
	EXPECT_TRUE(v17_109(-25.5, &off, true));
	EXPECT_FALSE(v17_109(-33.5, &off, true));
	for (f64 l : { 0.0, -10.0, -20.0, -25.0 }) {
		ASSERT_TRUE(v17_109(l, &off, true)) << l;
		EXPECT_GE(off, 30) << l << " dBm0";
		EXPECT_LE(off, 50) << l << " dBm0";
	}
}

/*
 *    the page coding and TIFF files
 *
 */

/* the document read and written again: the same pages */
TEST(T4, TiffRoundTrip)
{
	std::string doc = fax_file("doc.tif"), copy = fax_file("copy.tif");
	TiffIn in;
	TiffOut out;
	T4Page p;
	int pages = 0;

	ASSERT_TRUE(write_test_doc(doc, false));
	ASSERT_EQ(in.open(doc.c_str()), 0);
	ASSERT_EQ(out.open(copy.c_str()), 0);
	while (in.read_page(&p) == 1) {
		out.write_page(&p);
		p.release();
		pages++;
	}
	in.close();
	ASSERT_EQ(out.close(), 0);
	EXPECT_EQ(pages, 2);
	EXPECT_TRUE(same_pages(doc, copy));
}

/* T.4 4.2 (MR, k 1, 2 and 4, with fill and EOLs on octets) and T.6
   (MMR) of the test pages, read back by our decoder: the same rows */
TEST(T4, MrAndMmrRoundTrip)
{
	for (int fine = 0; fine < 2; fine++) {
		T4Page p, back;
		T4Bits bits;
		test_page(&p, fine, 3 + fine, 300);
		for (int k : {1, 2, 4, 0}) {
			for (int fill : {0, 300}) {
				bits.release();
				if (k)
					p.encode_mr(&bits, (s16)k, (s16)fill, (s16)(fill != 0), 1);
				else if (fill)
					continue;
				else
					p.encode_mmr(&bits);
				back.release();
				back.init(p.width, p.fine);
				ASSERT_GE(back.decode(bits.buf.data(), (bits.n + 7) / 8, k ? 3 : 4,
						      k ? 1 : 0, 1, p.rows), 0)
					<< "fine " << fine << " k " << k << " fill " << fill;
				EXPECT_EQ(back.rows, p.rows) << "k " << k << " fill " << fill;
				EXPECT_EQ(back.bad_rows, 0) << "k " << k << " fill " << fill;
				EXPECT_EQ(memcmp(back.bits.data(), p.bits.data(),
						 (size_t)p.rows * T4_STRIDE(p.width)), 0)
					<< "fine " << fine << " k " << k << " fill " << fill;
			}
		}
		bits.release();
		back.release();
		p.release();
	}
}

/* T.4 Table 5: a page of noise and text (dithered rows are shorter in
   the uncompressed mode) in MH-with-MR (k 1 and 4) and MMR with the
   uncompressed mode, read back by our decoder and by the line decoder
   (T4Rx): the same rows, and shorter than without it */
TEST(T4, UncompressedModeRoundTrip)
{
	T4Page p, back;
	T4Bits with, without;
	std::mt19937 rng(5);

	p.init(T4_WIDTH, 0);
	std::vector<unsigned char> row(T4_STRIDE(T4_WIDTH));
	for (int y = 0; y < 120; y++) {
		for (size_t i = 0; i < row.size(); i++)
			row[i] = y % 3 == 2 ? (unsigned char)(i % 7 ? 0 : 0xf0)
					    : (unsigned char)rng();
		p.add_row(row.data());
	}
	for (int k : {1, 4, 0}) {
		with.release();
		without.release();
		if (k) {
			p.encode_mr(&with, (s16)k, 0, 0, 1, 1);
			p.encode_mr(&without, (s16)k, 0, 0, 1, 0);
		} else {
			p.encode_mmr(&with, 1);
			p.encode_mmr(&without, 0);
		}
		EXPECT_LT(with.n, without.n) << "k " << k;
		back.release();
		back.init(p.width, p.fine);
		ASSERT_GE(back.decode(with.buf.data(), (with.n + 7) / 8, k ? 3 : 4, k ? 1 : 0, 1, p.rows), 0);
		EXPECT_EQ(back.rows, p.rows) << "k " << k;
		EXPECT_EQ(back.bad_rows, 0) << "k " << k;
		EXPECT_EQ(memcmp(back.bits.data(), p.bits.data(), (size_t)p.rows * T4_STRIDE(p.width)), 0)
			<< "k " << k;
		if (k) {
			/* bit by bit, as on the line */
			T4Page line;
			T4Rx rx;
			line.init(p.width, p.fine);
			rx.init(&line, 1);
			for (size_t i = 0; i < with.n && !rx.bit(t4_bits_get(&with, i)); i++)
				;
			EXPECT_EQ(line.rows, p.rows) << "k " << k;
			EXPECT_EQ(line.bad_rows, 0) << "k " << k;
			EXPECT_EQ(memcmp(line.bits.data(), p.bits.data(), (size_t)p.rows * T4_STRIDE(p.width)), 0)
				<< "k " << k;
			rx.release();
			line.release();
		}
	}
	with.release();
	without.release();
	back.release();
	p.release();
}

/* T.4 Table 5 in the middle of a one dimensional row: 10 white pels,
   then uncompressed black, white black, 5 white, 1 white and the exit
   with tag 1, then black to the end: those pels */
TEST(T4, UncompressedModeMidRow)
{
	T4Bits b;
	T4Page p;
	b.put_eol(0);
	b.put_run(10, 0);
	b.put_code("000000001111");             /* the entrance (1-D) */
	b.put_code("1");                        /* B */
	b.put_code("01");                       /* W B */
	b.put_code("000001");                   /* W W W W W */
	b.put_code("00000001");                 /* W, the exit */
	b.put_code("1");                        /* the tag: black next */
	b.put_run(T4_WIDTH - 19, 1);
	b.put_eol(0);
	p.init(T4_WIDTH, 0);
	ASSERT_GE(p.decode(b.buf.data(), (b.n + 7) / 8, 3, 0, 1, 1), 0);
	ASSERT_EQ(p.rows, 1);
	EXPECT_EQ(p.bad_rows, 0);
	const char *want = "0000000000" "1" "01" "00000" "0";
	for (int x = 0; x < T4_WIDTH; x++) {
		int black = (p.bits[(size_t)x / 8] >> (7 - x % 8)) & 1;
		int w = x < 19 ? want[x] - '0' : 1;
		ASSERT_EQ(black, w) << "pel " << x;
	}
	b.release();
	p.release();
}

/* libtiff (tiffcp) codes our document again each way; we read it */
class T4Libtiff : public testing::TestWithParam<const char *> {};

/* the document through tiffcp -c <coding>: the same pages (skipped
   without tiffcp) */
TEST_P(T4Libtiff, ReadsItsCoding)
{
	std::string doc = fax_file("doc.tif"), lib = fax_file("lib.tif");
	std::string cmd;

	if (!*TIFFCP)
		GTEST_SKIP() << "no tiffcp";
	ASSERT_TRUE(write_test_doc(doc, false));
	cmd = std::string(TIFFCP) + " -c " + GetParam() + " " + doc + " " + lib;
	ASSERT_EQ(system(cmd.c_str()), 0) << cmd;
	EXPECT_TRUE(same_pages(doc, lib));
}

INSTANTIATE_TEST_SUITE_P(Compression, T4Libtiff,
	/* also in strips of 16 rows (-r 16) */
	testing::Values("none", "g3:1d", "g3:2d", "g4", "g3:1d -r 16",
			"g3:2d -r 16"),
	/* the coding's name, its ':' and ' -r ' as '_' */
	[](const testing::TestParamInfo<const char *> &i) {
		std::string n;
		for (const char *c = i.param; *c; c++)
			if (isalnum((unsigned char)*c))
				n += *c;
			else if (n.back() != '_')
				n += '_';
		return n;
	});

/* MH bits, as written, into data (the first in the top bit) */
static void put_bits(std::vector<unsigned char> &data, size_t &n, const char *bits)
{
	for (; *bits; bits++, n++) {
		if (n / 8 >= data.size())
			data.push_back(0);
		if (*bits == '1')
			data[n / 8] |= 0x80 >> (n % 8);
	}
}

/* a row of runs of length 0, more than the row has pels: not a row
   (and no write past the decoder's changes) */
TEST(T4, ZeroRunsAreNoRow)
{
	std::vector<unsigned char> data;
	size_t n = 0;
	T4Page p;

	for (int i = 0; i < 100; i++) {
		put_bits(data, n, "00110101");         /* white 0 */
		put_bits(data, n, "0000110111");       /* black 0 */
	}
	put_bits(data, n, "101010");                   /* white 16 */
	ASSERT_EQ(p.init(16, 0), 0);
	p.decode(data.data(), data.size(), 2, 0, 1, 1);
	EXPECT_EQ(p.rows, 0);
	p.release();
}

/* T.4 3.2: a total coded scan line of more than 13 s (here fill alone,
   at 9600 bit/s) is too long, and the receiver must disconnect; the
   next EOL starts the count again */
TEST(T4, LineTimeLimit)
{
	T4Page p;
	T4Rx rx;
	const s32 bps = 9600;

	ASSERT_EQ(p.init(T4_WIDTH, 0), 0);
	rx.init(&p, 0);
	for (int i = 0; i < 11; i++)
		rx.bit(0);
	rx.bit(1);                                     /* EOL */
	for (s32 i = 0; i < 13 * bps - 1; i++)
		rx.bit(0);
	EXPECT_FALSE(rx.line_too_long(bps));
	rx.bit(0);
	rx.bit(0);
	EXPECT_TRUE(rx.line_too_long(bps));
	rx.bit(1);                                     /* an EOL again */
	EXPECT_FALSE(rx.line_too_long(bps));
	rx.release();
	p.release();
}

/* a page whose IFD links back to itself: one page, not the same one
   again and again */
TEST(T4, TiffIfdCycle)
{
	std::string doc = fax_file("cycle.tif");
	TiffIn in;
	T4Page p;
	int pages = 0;
	FILE *f;
	unsigned char b[4];
	unsigned long ifd, n;

	ASSERT_TRUE(write_test_doc(doc, false));
	/* the first IFD's next IFD: itself (the file is "II") */
	ASSERT_TRUE((f = fopen(doc.c_str(), "r+b")) != NULL);
	ASSERT_EQ(fseek(f, 4, SEEK_SET), 0);
	ASSERT_EQ(fread(b, 1, 4, f), 4u);
	ifd = b[0] | b[1] << 8 | b[2] << 16 | (unsigned long)b[3] << 24;
	ASSERT_EQ(fseek(f, ifd, SEEK_SET), 0);
	ASSERT_EQ(fread(b, 1, 2, f), 2u);
	n = b[0] | b[1] << 8;
	ASSERT_EQ(fseek(f, ifd + 2 + n * 12, SEEK_SET), 0);
	for (int i = 0; i < 4; i++)
		b[i] = ifd >> (8 * i);
	ASSERT_EQ(fwrite(b, 1, 4, f), 4u);
	fclose(f);

	ASSERT_EQ(in.open(doc.c_str()), 0);
	while (pages < 10 && in.read_page(&p) == 1) {
		p.release();
		pages++;
	}
	in.close();
	EXPECT_EQ(pages, 1);
}

/* a one page TIFF file by hand: its octets */
struct TinyTiff {
	std::vector<unsigned char> b = { 'I', 'I', 42, 0, 0, 0, 0, 0 };
	/* a tag: its number, type (3 SHORT, 4 LONG), count and value */
	struct Tag {
		unsigned tag, type;
		unsigned long count, value;
	};

	/* n octets of v, little endian, at the end */
	void put(unsigned long v, int n)
	{
		for (int i = 0; i < n; i++)
			b.push_back((unsigned char)(v >> (8 * i)));
	}
	/* the page's tags, then the file to path */
	void write(const std::string &path, const std::vector<Tag> &tags)
	{
		for (int i = 0; i < 4; i++)
			b[4 + i] = (unsigned char)(b.size() >> (8 * i));
		put(tags.size(), 2);
		for (const Tag &t : tags) {
			put(t.tag, 2);
			put(t.type, 2);
			put(t.count, 4);
			put(t.value, 4);
		}
		put(0, 4);
		FILE *f = fopen(path.c_str(), "wb");
		ASSERT_NE(f, nullptr);
		ASSERT_EQ(fwrite(b.data(), 1, b.size(), f), b.size());
		fclose(f);
	}
};

/* 2000 strips that are all the same 64 octets (a row of MMR a bit) and
   4 billion rows: the page ends where the strips are longer than the
   file */
TEST(T4, TiffSameStripAgain)
{
	const std::string doc = fax_file("strips.tif");
	const unsigned strips = 2000, octets = 64;
	TinyTiff t;
	TiffIn in;
	T4Page p;
	t.b.insert(t.b.end(), octets, 0xff);
	const unsigned long off = t.b.size();
	for (unsigned i = 0; i < strips; i++)
		t.put(8, 4);
	const unsigned long len = t.b.size();
	for (unsigned i = 0; i < strips; i++)
		t.put(octets, 4);
	t.write(doc, { { 256, 4, 1, 1728 }, { 257, 4, 1, 0xffffffff },
		       { 259, 3, 1, 4 }, { 273, 4, strips, off },
		       { 278, 4, 1, 0xffffffff }, { 279, 4, strips, len } });
	ASSERT_EQ(in.open(doc.c_str()), 0);
	ASSERT_EQ(in.read_page(&p), 1);
	EXPECT_GE(p.rows, 8 * (s32)octets);
	EXPECT_LE(p.rows, TIFF_MAX_ROWS);
	p.release();
	in.close();

	/* a strip table that the file does not have */
	TinyTiff u;
	u.b.insert(u.b.end(), octets, 0xff);
	u.write(doc, { { 256, 4, 1, 1728 }, { 257, 4, 1, 0xffffffff },
		       { 259, 3, 1, 4 }, { 273, 4, 0xffffffff, 8 },
		       { 278, 4, 1, 1 }, { 279, 4, 0xffffffff, 8 } });
	ASSERT_EQ(in.open(doc.c_str()), 0);
	ASSERT_EQ(in.read_page(&p), 1);
	EXPECT_LE(p.rows, (s32)u.b.size());
	p.release();
	in.close();
}

/* a grey page in strips of 3 rows, white as 0, the last strip cut short:
   each row from its strip, what is not there white; and one of 20000
   rows that has no strips in it */
TEST(T4, TiffGreyStrips)
{
	const std::string doc = fax_file("grey.tif");
	const unsigned w = T4_WIDTH, rows = 7, rps = 3;
	TinyTiff t;
	TiffIn in;
	T4Page p;
	for (unsigned y = 0; y < rows; y++)
		t.b.insert(t.b.end(), w, (unsigned char)(10 * (y + 1)));
	const unsigned long off = t.b.size();
	for (unsigned i = 0; i < 3; i++)
		t.put(8 + i * rps * w, 4);
	const unsigned long len = t.b.size();
	t.put(rps * w, 4);
	t.put(rps * w, 4);
	t.put(w / 2, 4);
	t.write(doc, { { 256, 4, 1, w }, { 257, 4, 1, rows },
		       { 258, 3, 1, 8 }, { 273, 4, 3, off },
		       { 278, 4, 1, rps }, { 279, 4, 3, len } });
	ASSERT_EQ(in.open(doc.c_str()), 0);
	ASSERT_EQ(in.read_page(&p), 1);
	ASSERT_EQ(p.rows, (s32)rows);
	ASSERT_EQ(p.pix.size(), (size_t)w * rows);
	for (unsigned y = 0; y < rows; y++) {
		const int v = 255 - 10 * ((int)y + 1);
		EXPECT_EQ(p.pix[(size_t)y * w], v) << y;
		EXPECT_EQ(p.pix[(size_t)y * w + w - 1], y == 6 ? 255 : v) << y;
	}
	p.release();
	in.close();

	TinyTiff u;
	u.write(doc, { { 256, 4, 1, 10000 }, { 257, 4, 1, 20000 },
		       { 258, 3, 1, 8 }, { 262, 3, 1, 2 }, { 273, 4, 1, 8 },
		       { 277, 3, 1, 3 }, { 279, 4, 1, 1 } });
	ASSERT_EQ(in.open(doc.c_str()), 0);
	ASSERT_EQ(in.read_page(&p), 1);
	EXPECT_EQ(p.pix[p.pix.size() - 1], 255);
	p.release();
	in.close();
}

/*
 *    two T.30 machines back to back
 *
 */

struct Session {
	int bps;        /* the highest rate */
	bool ecm;       /* both with error correction mode */
	f64 snr;     /* dB, 0: no noise */
	bool light;     /* the lighter document */
	bool no_t85;    /* ECM in MH, not T.85 (JBIG) */
};

struct Doc {
	TiffIn in;
	TiffOut out;
};

/* the sender's next page (t30_config next_page): read_page's result */
static s16 next_page(void *ctx, T4Page *p)
{
	return static_cast<Doc *>(ctx)->in.read_page(p);
}

/* a page received, into the receiver's TIFF */
static void page_received(void *ctx, T4Page *p)
{
	static_cast<Doc *>(ctx)->out.write_page(p);
}

/* the document in from a sender to a receiver, the audio through G.711
   both ways with noise for the SNR: both end OK with its 2 pages, the
   receiver's copy the same */
static void send_document(const Session &s, const std::string &in)
{
	std::string out = fax_file("out.tif");
	Doc tx, rx;
	struct t30_config c = {};
	struct t30_status sa = {}, sb = {};
	short ab[160] = { 0 }, ba[160] = { 0 }, oa[160], ob[160];
	f64 sigma = s.snr ? 3000 / pow(10, s.snr / 20) : 0;
	long n;

	ASSERT_EQ(tx.in.open(in.c_str()), 0);
	ASSERT_EQ(rx.out.open(out.c_str()), 0);
	c.srate = 8000;
	c.max_bps = s.bps;
	c.ecm = s.ecm;
	c.no_t85 = s.no_t85;
	c.sending = 1;
	c.ident = "+1 555 0100";
	c.next_page = next_page;
	c.ctx = &tx;
	T30 *a = t30_create(&c);
	c.sending = 0;
	c.ident = "+1 555 0199";
	c.next_page = NULL;
	c.page_received = page_received;
	c.ctx = &rx;
	T30 *b = t30_create(&c);

	for (n = 0; n < 8000L * 600; n += 160) {
		t30_process(a, ba, oa, 160);
		t30_process(b, ab, ob, 160);
		for (int i = 0; i < 160; i++) {
			ab[i] = g711_ulaw((short)(oa[i] + sigma * gauss()));
			ba[i] = g711_ulaw((short)(ob[i] + sigma * gauss()));
		}
		t30_get_status(a, &sa);
		t30_get_status(b, &sb);
		if (sa.result != T30_RUNNING && sb.result != T30_RUNNING)
			break;
	}
	rx.out.close();
	tx.in.close();
	EXPECT_EQ(sa.result, T30_OK) << "sender: " << t30_result_text(sa.result);
	EXPECT_EQ(sb.result, T30_OK) << "receiver: " << t30_result_text(sb.result);
	EXPECT_EQ(sa.pages, 2);
	EXPECT_EQ(sb.pages, 2);
	EXPECT_EQ(!!sa.ecm, s.ecm);
	EXPECT_EQ(!!sa.t85, s.ecm && !s.no_t85);
	EXPECT_EQ(!!sb.t85, s.ecm && !s.no_t85);
	/* T.4 4.2 and T.6: MR without ECM, MMR with ECM if not T.85 */
	EXPECT_EQ(!!sa.mr, !s.ecm);
	EXPECT_EQ(!!sb.mr, !s.ecm);
	EXPECT_EQ(!!sa.mmr, s.ecm && s.no_t85);
	EXPECT_EQ(!!sb.mmr, s.ecm && s.no_t85);
	EXPECT_STREQ(sa.remote_ident, "+1 555 0199");
	EXPECT_STREQ(sb.remote_ident, "+1 555 0100");
	printf("%d pages at %d bit/s%s%s in %.1f s\n", sa.pages, sa.bps,
	       sa.ecm ? " (ECM)" : "", sa.t85 ? " T.85" : "", n / 8000.0);
	t30_free(a);
	t30_free(b);
	EXPECT_TRUE(same_pages(in, out));
}

/* the document in from a sender to a receiver at 14400 bit/s through
   G.711 (no noise): the sender reads it with TiffIn's wide = tx_wide
   and has t30_config's wide = tx_wide, the receiver wide = rx_wide;
   ECM as ecm; no_unc for both as no_unc.  The results in *sa and *sb */
static void wide_call(const std::string &in, const std::string &out, int tx_wide, int rx_wide, int ecm,
		      int no_unc, struct t30_status *sa, struct t30_status *sb,
		      const std::function<void(struct t30_config &, bool)> &tune = nullptr)
{
	Doc tx, rx;
	struct t30_config c = {};
	short ab[160] = { 0 }, ba[160] = { 0 }, oa[160], ob[160];

	debug_level();
	ASSERT_EQ(tx.in.open(in.c_str()), 0);
	tx.in.wide = static_cast<s16>(tx_wide);
	ASSERT_EQ(rx.out.open(out.c_str()), 0);
	c.srate = 8000;
	c.max_bps = 14400;
	c.ecm = static_cast<s16>(ecm);
	c.no_t85 = 1;
	c.no_unc = static_cast<s16>(no_unc);
	c.sending = 1;
	c.wide = static_cast<s16>(tx_wide);
	c.ident = "+1 555 0100";
	c.next_page = next_page;
	c.ctx = &tx;
	if (tune)
		tune(c, true);
	T30 *a = t30_create(&c);
	c = {};
	c.srate = 8000;
	c.max_bps = 14400;
	c.ecm = static_cast<s16>(ecm);
	c.no_t85 = 1;
	c.no_unc = static_cast<s16>(no_unc);
	c.wide = static_cast<s16>(rx_wide);
	c.ident = "+1 555 0199";
	c.page_received = page_received;
	c.ctx = &rx;
	if (tune)
		tune(c, false);
	T30 *b = t30_create(&c);
	for (long n = 0; n < 8000L * 900; n += 160) {
		t30_process(a, ba, oa, 160);
		t30_process(b, ab, ob, 160);
		for (int i = 0; i < 160; i++) {
			ab[i] = g711_ulaw(oa[i]);
			ba[i] = g711_ulaw(ob[i]);
		}
		t30_get_status(a, sa);
		t30_get_status(b, sb);
		if (sa->result != T30_RUNNING && sb->result != T30_RUNNING)
			break;
	}
	rx.out.close();
	tx.in.close();
	t30_free(a);
	t30_free(b);
}

/* T.4 2.2, T.30 DIS/DCS bits 17 and 18: A3, B4 and A4 pages between two
   machines that take them, with and without ECM (MMR, MR): each page at
   its width (a new DCS for each), the same pels */
TEST(T30Wide, SendsA3AndB4)
{
	std::string in = fax_file("wide.tif"), out = fax_file("out.tif");
	ASSERT_TRUE(write_wide_doc(in));
	for (int ecm = 0; ecm < 2; ecm++) {
		struct t30_status sa = {}, sb = {};
		wide_call(in, out, 1, 1, ecm, 0, &sa, &sb);
		EXPECT_EQ(sa.result, T30_OK) << "ecm " << ecm << ": " << t30_result_text(sa.result);
		EXPECT_EQ(sb.result, T30_OK) << "ecm " << ecm << ": " << t30_result_text(sb.result);
		EXPECT_EQ(sb.pages, 3) << "ecm " << ecm;
		EXPECT_TRUE(same_pages(in, out, true)) << "ecm " << ecm;
	}
}

/* ... to a receiver that takes A4 only (as before): the pages scaled to
   A4, the same as TiffIn scales them */
TEST(T30Wide, NarrowReceiverGetsA4)
{
	std::string in = fax_file("wide.tif"), out = fax_file("out.tif");
	struct t30_status sa = {}, sb = {};
	ASSERT_TRUE(write_wide_doc(in));
	wide_call(in, out, 1, 0, 0, 0, &sa, &sb);
	EXPECT_EQ(sa.result, T30_OK) << t30_result_text(sa.result);
	EXPECT_EQ(sb.pages, 3);
	EXPECT_EQ(sb.width, T4_WIDTH);
	EXPECT_TRUE(same_pages(in, out, false));
	TiffIn t;
	T4Page p;
	ASSERT_EQ(t.open(out.c_str()), 0);
	t.wide = 1;
	while (t.read_page(&p) == 1) {
		EXPECT_EQ(p.width, T4_WIDTH);
		p.release();
	}
	t.close();
}

/* T.4 Table 5: a page of noise (rows shorter uncompressed) in MR and in
   MMR: the uncompressed mode in use (DCS bit 26), the same pels; with
   no_unc not in use, and the same pels */
TEST(T30Unc, SendsNoise)
{
	std::string in = fax_file("noise.tif"), out = fax_file("out.tif");
	{
		TiffOut t;
		T4Page p;
		std::mt19937 rng(9);
		std::vector<unsigned char> row(T4_STRIDE(T4_WIDTH));
		ASSERT_EQ(t.open(in.c_str()), 0);
		p.init(T4_WIDTH, 0);
		for (int y = 0; y < 300; y++) {
			for (auto &c : row)
				c = y < 150 ? (unsigned char)rng() : (unsigned char)(y % 9 ? 0 : 0x3c);
			p.add_row(row.data());
		}
		t.write_page(&p);
		p.release();
		ASSERT_EQ(t.close(), 0);
	}
	for (int ecm = 0; ecm < 2; ecm++)
		for (int no_unc = 0; no_unc < 2; no_unc++) {
			struct t30_status sa = {}, sb = {};
			wide_call(in, out, 0, 0, ecm, no_unc, &sa, &sb);
			EXPECT_EQ(sa.result, T30_OK) << "ecm " << ecm << " no_unc " << no_unc;
			EXPECT_EQ(sb.result, T30_OK) << "ecm " << ecm << " no_unc " << no_unc;
			EXPECT_EQ(sb.pages, 1);
			EXPECT_EQ(!!sa.unc, !no_unc) << "ecm " << ecm;
			EXPECT_EQ(!!sa.mmr, ecm == 1);
			EXPECT_TRUE(same_pages(in, out)) << "ecm " << ecm << " no_unc " << no_unc;
		}
}

/* T.30 5.3.6.2.12 and .14, DIS bits 49 and 50: the sender's SUB and SID
   (with TSI and DCS: four frames, more than T4 with the preamble) to a
   receiver that takes them; none to one that does not */
TEST(T30Addr, SendsSubaddressAndPassword)
{
	std::string in = fax_file("in.tif"), out = fax_file("out.tif");
	ASSERT_TRUE(write_test_doc(in, true));
	for (int take = 0; take < 2; take++)
		for (int ecm = 0; ecm < 2; ecm++) {
			struct t30_status sa = {}, sb = {};
			wide_call(in, out, 0, 0, ecm, 0, &sa, &sb, [take](struct t30_config &c, bool tx) {
				if (tx) {
					c.sub = "4242 1234567890";
					c.pwd = "secret 5678";
				} else {
					c.take_sub = c.take_pwd = static_cast<s16>(take);
				}
			});
			EXPECT_EQ(sa.result, T30_OK) << "take " << take << " ecm " << ecm;
			EXPECT_EQ(sb.result, T30_OK) << "take " << take << " ecm " << ecm;
			EXPECT_STREQ(sb.remote_sub, take ? "4242 1234567890" : "");
			EXPECT_STREQ(sb.remote_pwd, take ? "secret 5678" : "");
			EXPECT_STREQ(sb.remote_ident, "+1 555 0100");
			EXPECT_TRUE(same_pages(in, out)) << "take " << take << " ecm " << ecm;
		}
}

/* T.30 5.3.6.2.4, 5.3.6.2.5: the receiver's NSF with its DIS and the
   sender's NSS (40 octets) with its DCS, their FIF in the other's
   status as sent */
TEST(T30Nsf, SendsNsfAndNss)
{
	std::string in = fax_file("in.tif"), out = fax_file("out.tif");
	static const unsigned char nsf[] = { 0xb5, 0x00, 0x01, 'D', 'M' };
	unsigned char nss[40];
	for (size_t k = 0; k < sizeof(nss); k++)
		nss[k] = static_cast<unsigned char>(k * 7 + 3);
	ASSERT_TRUE(write_test_doc(in, true));
	for (int ecm = 0; ecm < 2; ecm++) {
		struct t30_status sa = {}, sb = {};
		wide_call(in, out, 0, 0, ecm, 0, &sa, &sb, [&](struct t30_config &c, bool tx) {
			c.nsf = tx ? nss : nsf;
			c.nsf_len = static_cast<s16>(tx ? sizeof(nss) : sizeof(nsf));
		});
		EXPECT_EQ(sa.result, T30_OK) << "ecm " << ecm;
		EXPECT_EQ(sb.result, T30_OK) << "ecm " << ecm;
		EXPECT_EQ(std::string(sa.remote_nsf, sa.remote_nsf + sa.remote_nsf_len),
			  std::string(nsf, nsf + sizeof(nsf)));
		EXPECT_EQ(std::string(sb.remote_nss, sb.remote_nss + sb.remote_nss_len),
			  std::string(nss, nss + sizeof(nss)));
		EXPECT_EQ(sb.remote_nsf_len, 0);
		EXPECT_EQ(sa.remote_nss_len, 0);
		EXPECT_STREQ(sb.remote_ident, "+1 555 0100");
		EXPECT_STREQ(sa.remote_ident, "+1 555 0199");
		EXPECT_TRUE(same_pages(in, out)) << "ecm " << ecm;
	}
}

/* T.30 5.3.6.1.4: a calling host polls an answerer that has the test
   document (standard, then fine: EOM between them). The poller's DIS
   after EOM has its X bit, the DTC's octet: the polled one takes it as
   the DIS, and both end OK with the 2 pages */
TEST(T30Poll, EomAfterPoll)
{
	std::string in = fax_file("in.tif"), out = fax_file("out.tif");
	ASSERT_TRUE(write_test_doc(in, true));
	for (int ecm = 0; ecm < 2; ecm++) {
		Doc tx, rx;
		struct t30_config c = {};
		struct t30_status sa = {}, sb = {};
		short ab[160] = { 0 }, ba[160] = { 0 }, oa[160], ob[160];
		int polls = 0;

		ASSERT_EQ(tx.in.open(in.c_str()), 0);
		ASSERT_EQ(rx.out.open(out.c_str()), 0);
		c.srate = 8000;
		c.max_bps = 14400;
		c.ecm = static_cast<s16>(ecm);
		/* the poller: calling, a host, no pages of its own */
		c.sending = 1;
		c.host = 1;
		c.ident = "+1 555 0100";
		c.page_received = page_received;
		c.ctx = &rx;
		T30 *a = t30_create(&c);
		/* the polled one: answering, with the document */
		c.sending = 0;
		c.host = 0;
		c.polled = 1;
		c.ident = "+1 555 0199";
		c.page_received = NULL;
		c.next_page = next_page;
		c.ctx = &tx;
		T30 *b = t30_create(&c);
		for (long n = 0; n < 8000L * 600; n += 160) {
			t30_process(a, ba, oa, 160);
			t30_process(b, ab, ob, 160);
			for (int i = 0; i < 160; i++) {
				ab[i] = g711_ulaw(oa[i]);
				ba[i] = g711_ulaw(ob[i]);
			}
			t30_get_status(a, &sa);
			t30_get_status(b, &sb);
			if (sa.waiting == T30_WAIT_DCS) {
				ASSERT_TRUE(sa.remote_poll);
				ASSERT_EQ(t30_poll(a), 0);
				polls++;
			}
			if (sa.result != T30_RUNNING && sb.result != T30_RUNNING)
				break;
		}
		rx.out.close();
		tx.in.close();
		EXPECT_EQ(polls, 1) << "ecm " << ecm;
		EXPECT_EQ(sa.result, T30_OK) << "poller: " << t30_result_text(sa.result);
		EXPECT_EQ(sb.result, T30_OK) << "polled: " << t30_result_text(sb.result);
		EXPECT_EQ(sa.pages, 2) << "ecm " << ecm;
		EXPECT_EQ(sb.pages, 2) << "ecm " << ecm;
		EXPECT_STREQ(sa.remote_ident, "+1 555 0199");
		t30_free(a);
		t30_free(b);
		EXPECT_TRUE(same_pages(in, out)) << "ecm " << ecm;
	}
}

/* a call of in to out on G.711 as wide_call() makes it (A4; ECM if
   ecm), with the interrupts of t30_config as a_int and b_int (and its
   duplex as a_dup and b_dup); step(a, b, sa, sb) after each 20 ms; the
   results in *sa and *sb */
static void pri_call(const std::string &in, const std::string &out, int a_int, int b_int,
		     const std::function<void(T30 *, T30 *, const struct t30_status &,
					      const struct t30_status &)> &step,
		     struct t30_status *sa, struct t30_status *sb, int ecm = 0,
		     int a_dup = 0, int b_dup = 0, const std::string &swap_out = "")
{
	Doc tx, rx;
	struct t30_config c = {};
	short ab[160] = { 0 }, ba[160] = { 0 }, oa[160], ob[160];
	const bool swap = !swap_out.empty();

	debug_level();
	ASSERT_EQ(tx.in.open(in.c_str()), 0);
	ASSERT_EQ(rx.out.open(out.c_str()), 0);
	if (swap) {
		ASSERT_EQ(tx.out.open(swap_out.c_str()), 0);
		ASSERT_EQ(rx.in.open(in.c_str()), 0);
	}
	c.srate = 8000;
	c.max_bps = 14400;
	c.no_t85 = 1;
	c.sending = 1;
	c.ident = "+1 555 0100";
	c.next_page = next_page;
	c.ctx = &tx;
	c.interrupts = static_cast<s16>(a_int);
	c.ecm = static_cast<s16>(ecm);
	c.duplex = static_cast<s16>(a_dup);
	if (swap)
		c.page_received = page_received;
	T30 *a = t30_create(&c);
	c = {};
	c.srate = 8000;
	c.max_bps = 14400;
	c.no_t85 = 1;
	c.ident = "+1 555 0199";
	c.page_received = page_received;
	c.ctx = &rx;
	c.interrupts = static_cast<s16>(b_int);
	c.ecm = static_cast<s16>(ecm);
	c.duplex = static_cast<s16>(b_dup);
	if (swap)
		c.next_page = next_page;
	T30 *b = t30_create(&c);
	*sa = {};
	*sb = {};
	for (long n = 0; n < 8000L * 900; n += 160) {
		step(a, b, *sa, *sb);
		t30_process(a, ba, oa, 160);
		t30_process(b, ab, ob, 160);
		for (int i = 0; i < 160; i++) {
			ab[i] = g711_ulaw(oa[i]);
			ba[i] = g711_ulaw(ob[i]);
		}
		t30_get_status(a, sa);
		t30_get_status(b, sb);
		if (sa->result != T30_RUNNING && sb->result != T30_RUNNING)
			break;
	}
	rx.out.close();
	tx.in.close();
	if (swap) {
		tx.out.close();
		rx.in.close();
	}
	t30_free(a);
	t30_free(b);
}

/* T.30 5.3.6.1.6, .7, Figure 5-2: the sender asks for a procedure
   interrupt (PRI-MPS after page 1).  A receiver with interrupts whose
   host takes it answers PIP: both stop (T30_WAIT_RESUME, interrupt 1),
   then phase B again (the receiver answers) and page 2.  One without
   interrupts answers MCF; one whose host does not answer answers MCF
   after T3.  Each time both pages come.  The same with ECM (A.6:
   PPS-PRI-MPS) */
TEST(T30Pri, SenderAsks)
{
	std::string in = fax_file("in.tif"), out = fax_file("out.tif");
	ASSERT_TRUE(write_test_doc(in, true));
	for (int run = 0; run < 6; run++) {
		const int mode = run % 3, ecm = run / 3;
		struct t30_status sa, sb;
		bool asked = false, stopped = false, waited = false;
		long t = 0, t_wait = 0, t_resp = 0;
		pri_call(in, out, 0, mode != 1, [&](T30 *a, T30 *b, const struct t30_status &xa,
						     const struct t30_status &xb) {
			t++;
			if (!asked) {
				t30_interrupt(a);
				asked = true;
			}
			if (xb.waiting == T30_WAIT_RESPONSE) {
				if (!waited)
					t_wait = t;
				waited = true;
				if (mode == 0) {
					t30_interrupt(b);
					t30_resume(b);
				}
			} else if (waited && !t_resp) {
				t_resp = t;
			}
			if (xa.waiting == T30_WAIT_RESUME && xb.waiting == T30_WAIT_RESUME) {
				EXPECT_EQ(xa.interrupt, 1);
				EXPECT_EQ(xb.interrupt, 1);
				EXPECT_EQ(xb.pages, 1);
				stopped = true;
				t30_restart(b, 1);
				t30_restart(a, 0);
			}
		}, &sa, &sb, ecm);
		SCOPED_TRACE("ecm " + std::to_string(ecm));
		EXPECT_EQ(sa.ecm, ecm);
		EXPECT_EQ(stopped, mode == 0) << mode;
		EXPECT_EQ(waited, mode != 1) << mode;
		if (mode == 2) {
			/* T3: 8 s */
			EXPECT_GE((t_resp - t_wait) * 20, 7900) << mode;
			EXPECT_LE((t_resp - t_wait) * 20, 8100) << mode;
		}
		EXPECT_EQ(sa.result, T30_OK) << mode << ": " << t30_result_text(sa.result);
		EXPECT_EQ(sb.result, T30_OK) << mode << ": " << t30_result_text(sb.result);
		EXPECT_EQ(sb.pages, 2) << mode;
		EXPECT_EQ(sa.interrupt, 0) << mode;
		EXPECT_TRUE(same_pages(in, out)) << mode;
	}
}

/* the roles swap at a procedure interrupt (T.32 8.3.2.4: +FVO, then
   ATA on the side that sent): the first sender answers and receives
   in ECM.  It was made as a sender, without the ECM block's buffer;
   it gets one for the page, and the pages come
   (GHSA-9v4x-q444-4332) */
TEST(T30Pri, RolesSwapWithEcm)
{
	std::string in = fax_file("in.tif"), out = fax_file("out.tif");
	std::string back = fax_file("back.tif");
	ASSERT_TRUE(write_test_doc(in, true));
	struct t30_status sa, sb;
	bool asked = false, stopped = false;
	pri_call(in, out, 0, 1, [&](T30 *a, T30 *b, const struct t30_status &xa,
				     const struct t30_status &xb) {
		if (!asked) {
			t30_interrupt(a);
			asked = true;
		}
		if (xb.waiting == T30_WAIT_RESPONSE) {
			t30_interrupt(b);
			t30_resume(b);
		}
		if (!stopped && xa.waiting == T30_WAIT_RESUME &&
		    xb.waiting == T30_WAIT_RESUME) {
			stopped = true;
			t30_restart(a, 1);
			t30_restart(b, 0);
		}
	}, &sa, &sb, 1, 0, 0, back);
	EXPECT_TRUE(stopped);
	EXPECT_EQ(sa.ecm, 1);
	EXPECT_EQ(sa.result, T30_OK) << t30_result_text(sa.result);
	EXPECT_EQ(sb.result, T30_OK) << t30_result_text(sb.result);
	EXPECT_GE(sa.pages, 1);
}

/* T.30 bits 113 and 114 (Notes 66 to 68): double-sided pages.  The
   sender's mode goes in the DCS when the receiver's DIS has it
   (alternate: bit 113; continuous: bit 114, which the DIS sets with
   113), else the pages go as single-sided; both sides report the
   mode in t30_status */
TEST(T30, DoubleSided)
{
	std::string in = fax_file("in.tif"), out = fax_file("out.tif");
	ASSERT_TRUE(write_test_doc(in, true));
	static const struct {
		int a, b, want;
	} c[] = { { 1, 1, 1 }, { 1, 2, 1 }, { 2, 2, 2 }, { 2, 1, 0 }, { 1, 0, 0 },
		  { 0, 2, 0 } };
	for (const auto &k : c) {
		struct t30_status sa, sb;
		int seen_a = -1, seen_b = -1;
		pri_call(in, out, 0, 0, [&](T30 *, T30 *, const struct t30_status &xa,
					    const struct t30_status &xb) {
			if (xb.pages == 1) {
				seen_a = xa.duplex;
				seen_b = xb.duplex;
			}
		}, &sa, &sb, 0, k.a, k.b);
		std::string tag = std::to_string(k.a) + std::to_string(k.b);
		EXPECT_EQ(sa.result, T30_OK) << tag;
		EXPECT_EQ(sb.result, T30_OK) << tag;
		EXPECT_EQ(sb.pages, 2) << tag;
		EXPECT_EQ(seen_a, k.want) << tag;
		EXPECT_EQ(seen_b, k.want) << tag;
		EXPECT_TRUE(same_pages(in, out)) << tag;
	}
}

/* the receiver asks (PIP after page 1): a sender with interrupts
   answers PRI-EOM and both stop, then phase B again and page 2; one
   without interrupts goes on as after MCF.  Asked after page 1, the
   PIP goes after page 2 (EOP): the DCN of a sender without interrupts
   gives interrupt 3.  The same with ECM (PIP to PPS-MPS, then the
   sender's PPS-PRI-MPS) */
TEST(T30Pri, ReceiverAsks)
{
	std::string in = fax_file("in.tif"), out = fax_file("out.tif");
	ASSERT_TRUE(write_test_doc(in, true));
	for (int run = 0; run < 6; run++) {
		const int mode = run % 3, ecm = run / 3;
		int a_int = mode == 1;
		struct t30_status sa, sb;
		bool asked = false, stopped = false;
		pri_call(in, out, a_int, 0, [&](T30 *a, T30 *b, const struct t30_status &xa,
						 const struct t30_status &xb) {
			if (!asked && (mode < 2 || xa.pages == 1)) {
				t30_interrupt(b);
				asked = true;
			}
			if (xa.waiting == T30_WAIT_RESUME && xb.waiting == T30_WAIT_RESUME) {
				EXPECT_EQ(xa.interrupt, 1);
				EXPECT_EQ(xb.interrupt, 1);
				stopped = true;
				t30_restart(b, 1);
				t30_restart(a, 0);
			}
		}, &sa, &sb, ecm);
		SCOPED_TRACE("ecm " + std::to_string(ecm));
		EXPECT_EQ(sa.ecm, ecm);
		EXPECT_EQ(stopped, a_int == 1) << a_int;
		EXPECT_EQ(sb.interrupt, mode == 2 ? 3 : 0) << mode;
		EXPECT_EQ(sa.result, T30_OK) << a_int << ": " << t30_result_text(sa.result);
		EXPECT_EQ(sb.result, T30_OK) << a_int << ": " << t30_result_text(sb.result);
		EXPECT_EQ(sb.pages, 2) << a_int;
		EXPECT_TRUE(same_pages(in, out)) << a_int;
	}
}

/* 5.4.3.1/T.30, T5: an ECM receiver that answers RNR again and again
   ($DSP_T30_RNR) gets the sender's RR each time for 60 s from the first
   RNR, then DCN; the times at which the sender saw the first RNR and
   ended in *first, *end (s) */
static void rnr_call(f64 *first, f64 *end, std::string *log)
{
	std::string in = fax_file("in.tif"), out = fax_file("out.tif");
	Doc tx, rx;
	struct t30_config c = {};
	struct t30_status sa = {};
	short ab[160] = { 0 }, ba[160] = { 0 }, oa[160], ob[160];
	long n;

	*first = *end = -1;
	ASSERT_TRUE(write_test_doc(in, true));
	ASSERT_EQ(tx.in.open(in.c_str()), 0);
	ASSERT_EQ(rx.out.open(out.c_str()), 0);
	setenv("DSP_T30_RNR", "1", 1);
	dsplibs_debug_level = 2;
	testing::internal::CaptureStderr();
	c.srate = 8000;
	c.max_bps = 14400;
	c.ecm = 1;
	c.sending = 1;
	c.next_page = next_page;
	c.ctx = &tx;
	T30 *a = t30_create(&c);
	c.sending = 0;
	c.next_page = NULL;
	c.page_received = page_received;
	c.ctx = &rx;
	T30 *b = t30_create(&c);
	size_t seen = 0;
	for (n = 0; n < 8000L * 300; n += 160) {
		t30_process(a, ba, oa, 160);
		t30_process(b, ab, ob, 160);
		for (int i = 0; i < 160; i++) {
			ab[i] = g711_ulaw(oa[i]);
			ba[i] = g711_ulaw(ob[i]);
		}
		/* (the log so far: the sender's first RR) */
		if (*first < 0 && n % 8000 == 0) {
			std::string l = testing::internal::GetCapturedStderr();
			*log += l;
			testing::internal::CaptureStderr();
			if (log->find("send 1 frames, fcf 6f", seen) !=
			    std::string::npos)
				*first = n / 8000.0;
			seen = log->size() > 64 ? log->size() - 64 : 0;
		}
		t30_get_status(a, &sa);
		if (sa.result != T30_RUNNING) {
			*end = n / 8000.0;
			break;
		}
	}
	*log += testing::internal::GetCapturedStderr();
	unsetenv("DSP_T30_RNR");
	dsplibs_debug_level = 0;
	t30_get_status(a, &sa);
	EXPECT_EQ(sa.result, T30_ERR_NO_RESPONSE)
		<< t30_result_text(sa.result);
	t30_free(a);
	t30_free(b);
	rx.out.close();
	tx.in.close();
}

/* (see rnr_call()) the call ends 60 s after the first RNR, within the
   tolerance of 5 s and the last RR's time */
TEST(T30, T5EndsTheBusyReceiver)
{
	f64 first, end;
	std::string log;
	rnr_call(&first, &end, &log);
	ASSERT_GE(first, 0) << "no RR";
	ASSERT_GE(end, 0) << "the call did not end";
	printf("first RR at %.1f s, the end at %.1f s\n", first, end);
	if (getenv("T30_LOG"))
		fputs(log.c_str(), stdout);
	EXPECT_GE(end - first, 55.0);
	EXPECT_LE(end - first, 65.0);
	EXPECT_NE(log.find("T5: the receiver busy for 60 s"),
		  std::string::npos);
}

/* T.30 Annex A: an ECM receiver that answers PPR to every PPS
   ($DSP_T30_PPR: frame 0 never comes) gets CTC after the fourth PPR
   for a block, at the next rate down (V.29 9600 to 7200), and after
   four more EOR, there being no rate below; its ERR moves the sender
   on to the next page (each of the two a block) and the call ends, in
   T30_ERR_PAGE: the pages did not go whole.  It used to send CTC at the
   same rate for ever */
TEST(T30, PprEndsInEor)
{
	std::string in = fax_file("in.tif"), out = fax_file("out.tif");
	std::string log;
	Doc tx, rx;
	struct t30_config c = {};
	struct t30_status sa = {}, sb = {};
	short ab[160] = { 0 }, ba[160] = { 0 }, oa[160], ob[160];
	long n;

	ASSERT_TRUE(write_test_doc(in, true));
	ASSERT_EQ(tx.in.open(in.c_str()), 0);
	ASSERT_EQ(rx.out.open(out.c_str()), 0);
	setenv("DSP_T30_PPR", "1", 1);
	dsplibs_debug_level = 2;
	testing::internal::CaptureStderr();
	c.srate = 8000;
	c.max_bps = 9600;
	c.modems = T30_MODEM_V29;
	c.ecm = 1;
	c.sending = 1;
	c.next_page = next_page;
	c.ctx = &tx;
	T30 *a = t30_create(&c);
	c.sending = 0;
	c.next_page = NULL;
	c.page_received = page_received;
	c.ctx = &rx;
	T30 *b = t30_create(&c);
	for (n = 0; n < 8000L * 600; n += 160) {
		t30_process(a, ba, oa, 160);
		t30_process(b, ab, ob, 160);
		for (int i = 0; i < 160; i++) {
			ab[i] = g711_ulaw(oa[i]);
			ba[i] = g711_ulaw(ob[i]);
		}
		t30_get_status(a, &sa);
		t30_get_status(b, &sb);
		if (sa.result != T30_RUNNING && sb.result != T30_RUNNING)
			break;
	}
	log = testing::internal::GetCapturedStderr();
	unsetenv("DSP_T30_PPR");
	dsplibs_debug_level = 0;
	debug_level();
	printf("the end at %.1f s\n", n / 8000.0);
	if (getenv("T30_LOG"))
		fputs(log.c_str(), stdout);
	EXPECT_EQ(sa.result, T30_ERR_PAGE) << t30_result_text(sa.result);
	EXPECT_NE(sb.result, T30_RUNNING) << t30_result_text(sb.result);
	EXPECT_EQ(sb.pages, 0);
	EXPECT_EQ(sa.bps, 7200);
	EXPECT_EQ(sb.bps, 7200);        /* (CTC's rate taken) */
	/* CTC (13) and EOR (cf) once a page */
	size_t ctc = 0, eor = 0, i;
	for (i = 0; (i = log.find("fcf 13\n", i)) != std::string::npos; i++)
		ctc++;
	for (i = 0; (i = log.find("fcf cf\n", i)) != std::string::npos; i++)
		eor++;
	EXPECT_EQ(ctc, 2u);
	EXPECT_EQ(eor, 2u);
	EXPECT_NE(log.find("ERR: block 0 given up"), std::string::npos);
	t30_free(a);
	t30_free(b);
	rx.out.close();
	tx.in.close();
}

class T30Pair : public testing::TestWithParam<Session> {};

/* the session's two machines over the line, a document of two test
   pages (light or not) from one to the other, the pages the same */
TEST_P(T30Pair, SendsTheDocument)
{
	const Session &s = GetParam();
	std::string in = fax_file("in.tif");

	debug_level();
	ASSERT_TRUE(write_test_doc(in, s.light));
	send_document(s, in);
}

/* the third octet of the FIF of the frame what ("DIS", "DCS") the log
   shows first, -1 if none */
static int fif_octet3(const std::string &log, const char *what)
{
	size_t i = log.find(std::string("t30: ") + what + " fif");
	unsigned a, b, c;
	if (i == std::string::npos ||
	    sscanf(log.c_str() + i + 9 + strlen(what), " %x %x %x", &a, &b,
		   &c) != 3)
		return -1;
	return static_cast<int>(c);
}

/* Table 2/T.30, bits 19 and 20: the recording length.  0 1 is
   unlimited, 1 0 is A4 and B4.  Our receiver takes any length: its DIS
   says unlimited, and the sender's DCS chooses unlimited */
TEST(T30, RecordingLengthBits)
{
	std::string in = fax_file("in.tif");
	ASSERT_TRUE(write_test_doc(in, true));
	dsplibs_debug_level = 2;
	testing::internal::CaptureStderr();
	send_document(Session{ 9600, false, 0, true }, in);
	std::string log = testing::internal::GetCapturedStderr();
	dsplibs_debug_level = 0;
	int dis = fif_octet3(log, "DIS"), dcs = fif_octet3(log, "DCS");
	ASSERT_GE(dis, 0) << "no DIS in the log";
	ASSERT_GE(dcs, 0) << "no DCS in the log";
	/* bit 19 is 0x04 of the third octet, bit 20 0x08 */
	EXPECT_EQ(dis & 0x0c, 0x08) << std::hex << dis;
	EXPECT_EQ(dcs & 0x0c, 0x08) << std::hex << dcs;
}

/* error correction mode: the page in blocks of HDLC frames, coded in
   T.85 (JBIG) unless _mh; on a line of 19 dB the frames errors spoil
   are sent again (without ECM the page comes with bad rows) */
INSTANTIATE_TEST_SUITE_P(Rates, T30Pair, testing::Values(
	Session{ 14400, false, 0, true }, Session{ 12000, false, 0, true },
	Session{ 9600, false, 0, true }, Session{ 7200, false, 0, true },
	Session{ 4800, false, 0, true }, Session{ 2400, false, 0, true },
	Session{ 14400, true, 0, false }, Session{ 9600, true, 0, false },
	Session{ 14400, true, 19, true }, Session{ 14400, true, 0, false, true }),
	/* <bps>, then _ecm and _snr<dB> as the case has them */
	[](const testing::TestParamInfo<Session> &i) {
		std::string n = std::to_string(i.param.bps);
		if (i.param.ecm)
			n += "_ecm";
		if (i.param.snr)
			n += "_snr" + std::to_string((int)i.param.snr);
		if (i.param.no_t85)
			n += "_mh";
		return n;
	});

/*
 *    colour and grey-scale pages (T.42)
 *
 */

/* a colour (comps 3) or grey (1) picture of rows, smooth and with
   blocks of solid colour */
static void colour_page(T4Page *p, s16 comps, s32 rows)
{
	std::vector<unsigned char> pix((size_t)T4_WIDTH * rows * comps);
	for (s32 y = 0; y < rows; y++)
		for (int x = 0; x < T4_WIDTH; x++)
			for (int c = 0; c < comps; c++) {
				f64 v = 128 + 90 * sin((x + 40 * c) / 70.0) * cos((y + 25 * c) / 45.0);
				if ((x / 150 + y / 100) % 4 == 0)
					v = c == 0 ? 200 : c == 1 ? 40 : 90;
				pix[((size_t)y * T4_WIDTH + x) * comps + c] = (unsigned char)v;
			}
	p->init(T4_WIDTH, 1);
	p->set_pix(pix.data(), comps, T4_WIDTH, (u32)rows);
}

/* the PSNR of two pages' samples, dB */
static f64 page_psnr(const T4Page &a, const T4Page &b)
{
	f64 e = 0;
	size_t n = std::min(a.pix.size(), b.pix.size());
	for (size_t i = 0; i < n; i++)
		e += ((f64)a.pix[i] - b.pix[i]) * ((f64)a.pix[i] - b.pix[i]);
	return n && e ? 10 * log10(255.0 * 255 * n / e) : 99;
}

/* a colour page, a black and white one, a grey one, from one machine to
   the other with ECM: in JPEG (EOM between them, for the DCS of each
   coding) the colour ones come close, the black and white one the
   same; to a receiver without colour (no_colour) all in black and
   white, the colour ones dithered; with 12 bits a component (DIS bit
   71) and in sYCC (bit 127, Annex K) when the sender asks for them */
TEST(T30Colour, SendsColourPages)
{
	std::string in = fax_file("colour_in.tif"), out = fax_file("colour_out.tif");
	T4Page pg[3];
	colour_page(&pg[0], 3, 300);
	test_page(&pg[1], 1, 5, 300);
	colour_page(&pg[2], 1, 200);
	{
		TiffOut t;
		ASSERT_EQ(t.open(in.c_str()), 0);
		for (auto &p : pg)
			t.write_page(&p);
		t.close();
	}
	debug_level();
	for (int variant = 0; variant < 4; variant++) {
		/* 0: CIELAB, 8 bits; 1: no_colour; 2: 12 bits; 3: sYCC */
		const int no_colour = variant == 1;
		int bits_seen[2] = { 0, 0 }, ycc_seen[2] = { 0, 0 };
		Doc tx, rx;
		struct t30_config c = {};
		struct t30_status sa = {}, sb = {};
		short ab[160] = { 0 }, ba[160] = { 0 }, oa[160], ob[160];
		bool jpeg_seen[3] = { false, false, false }; /* while sending each */
		ASSERT_EQ(tx.in.open(in.c_str()), 0);
		ASSERT_EQ(rx.out.open(out.c_str()), 0);
		c.srate = 8000;
		c.max_bps = 14400;
		c.ecm = 1;
		c.sending = 1;
		c.ident = "+1 555 0100";
		c.next_page = next_page;
		c.ctx = &tx;
		c.jpeg_bits = variant == 2 ? 12 : 0;
		c.jpeg_ycc = (s16)(variant == 3);
		T30 *a = t30_create(&c);
		c.sending = 0;
		c.jpeg_bits = 0;
		c.jpeg_ycc = 0;
		c.no_colour = (s16)no_colour;
		c.no_mrc = 1;   /* (T.44: T30Colour.SendsMrcPages) */
		c.next_page = NULL;
		c.page_received = page_received;
		c.ctx = &rx;
		T30 *b = t30_create(&c);
		for (long n = 0; n < 8000L * 900; n += 160) {
			t30_process(a, ba, oa, 160);
			t30_process(b, ab, ob, 160);
			for (int i = 0; i < 160; i++) {
				ab[i] = g711_ulaw(oa[i]);
				ba[i] = g711_ulaw(ob[i]);
			}
			t30_get_status(a, &sa);
			t30_get_status(b, &sb);
			if (sa.pages < 3)
				jpeg_seen[sa.pages] |= sa.jpeg != 0;
			if (sa.pages == 0 && sa.jpeg) {
				bits_seen[0] = sa.jpeg_bits;
				ycc_seen[0] = sa.jpeg_ycc;
			}
			if (sb.pages == 0 && sb.jpeg) {
				bits_seen[1] = sb.jpeg_bits;
				ycc_seen[1] = sb.jpeg_ycc;
			}
			if (sa.result != T30_RUNNING && sb.result != T30_RUNNING)
				break;
		}
		rx.out.close();
		tx.in.close();
		t30_free(a);
		t30_free(b);
		EXPECT_EQ(sa.result, T30_OK) << t30_result_text(sa.result);
		EXPECT_EQ(sb.result, T30_OK) << t30_result_text(sb.result);
		ASSERT_EQ(sb.pages, 3);
		EXPECT_EQ(jpeg_seen[0], !no_colour);
		for (int m = 0; m < 2 && !no_colour; m++) {
			EXPECT_EQ(bits_seen[m], variant == 2 ? 12 : 8) << "variant " << variant;
			EXPECT_EQ(ycc_seen[m], variant == 3) << "variant " << variant;
		}

		TiffIn ti, to;
		ASSERT_EQ(ti.open(in.c_str()), 0);
		ASSERT_EQ(to.open(out.c_str()), 0);
		for (int k = 0; k < 3; k++) {
			T4Page pi, po;
			ASSERT_EQ(ti.read_page(&pi), 1);
			ASSERT_EQ(to.read_page(&po), 1);
			ASSERT_EQ(pi.rows, po.rows) << "page " << k;
			if (k == 1 || no_colour) {
				EXPECT_EQ(po.comps, 0) << "page " << k;
				EXPECT_EQ(pi.bits, po.bits) << "page " << k;
			} else {
				EXPECT_EQ(po.comps, pi.comps) << "page " << k;
				f64 q = page_psnr(pi, po);
				printf("variant %d, page %d: %d components, %.1f dB\n",
				       variant, k + 1, po.comps, q);
				EXPECT_GT(q, 28) << "page " << k;
			}
		}
		ti.close();
		to.close();
	}
}

/*
 *    lossless colour and grey-scale pages (T.43)
 *
 */

/* a chart of few colours (comps 3: bars of five, on white) or grey
   levels (1: four), not saturated (T.42's CIELAB holds them) */
static void chart_page(T4Page *p, s16 comps, s32 rows)
{
	static const unsigned char cols[6][3] = {
		{255, 255, 255}, {200, 90, 80}, {80, 150, 90}, {90, 110, 190}, {220, 200, 90}, {40, 40, 40},
	};
	std::vector<unsigned char> pix((size_t)T4_WIDTH * rows * comps);
	for (s32 y = 0; y < rows; y++)
		for (int x = 0; x < T4_WIDTH; x++) {
			int k = 0;
			if (y > 20 && y < rows - 20 && x % 300 > 40 && x % 300 < 260 && y > rows - 1 - (x / 300 + 1) * rows / 7)
				k = 1 + (x / 300) % 4;
			if (y == rows / 2 || x == 30)
				k = 5;
			for (int c = 0; c < comps; c++)
				pix[((size_t)y * T4_WIDTH + x) * comps + c] =
					comps == 3 ? cols[k][c] : (unsigned char)(255 - 60 * (k % 5));
		}
	p->init(T4_WIDTH, 1);
	p->set_pix(pix.data(), comps, T4_WIDTH, (u32)rows);
}

/* the file in to out, a machine to the other with ECM; *seen: the
   status of the sender while sending each page (bit 0 JPEG, bit 1 T.43) */
static void send_file(const std::string &in, const std::string &out, s16 no_colour, s16 no_t43,
		      struct t30_status *sa, struct t30_status *sb, int *seen, int n_seen)
{
	Doc tx, rx;
	struct t30_config c = {};
	short ab[160] = { 0 }, ba[160] = { 0 }, oa[160], ob[160];
	ASSERT_EQ(tx.in.open(in.c_str()), 0);
	ASSERT_EQ(rx.out.open(out.c_str()), 0);
	c.srate = 8000;
	c.max_bps = 14400;
	c.ecm = 1;
	c.sending = 1;
	c.ident = "+1 555 0100";
	c.next_page = next_page;
	c.ctx = &tx;
	T30 *a = t30_create(&c);
	c.sending = 0;
	c.no_colour = no_colour;
	c.no_t43 = no_t43;
	c.no_mrc = 1;           /* (T.44: T30Colour.SendsMrcPages) */
	c.next_page = NULL;
	c.page_received = page_received;
	c.ctx = &rx;
	T30 *b = t30_create(&c);
	for (long n = 0; n < 8000L * 900; n += 160) {
		t30_process(a, ba, oa, 160);
		t30_process(b, ab, ob, 160);
		for (int i = 0; i < 160; i++) {
			ab[i] = g711_ulaw(oa[i]);
			ba[i] = g711_ulaw(ob[i]);
		}
		t30_get_status(a, sa);
		t30_get_status(b, sb);
		if (sa->pages < n_seen)
			seen[sa->pages] |= (sa->jpeg ? 1 : 0) | (sa->t43 ? 2 : 0);
		if (sa->result != T30_RUNNING && sb->result != T30_RUNNING)
			break;
	}
	rx.out.close();
	tx.in.close();
	t30_free(a);
	t30_free(b);
}

/* a chart in few colours, a black and white page, a grey chart: in
   T.43 the charts (a palette, grey levels) come back within T.42's
   rounding, the black and white one the same; to a receiver without
   T.43 the charts go in JPEG, close but not as close */
TEST(T30Colour, SendsChartsLossless)
{
	std::string in = fax_file("t43_in.tif"), out = fax_file("t43_out.tif");
	T4Page pg[3];
	chart_page(&pg[0], 3, 400);
	test_page(&pg[1], 1, 5, 300);
	chart_page(&pg[2], 1, 250);
	{
		TiffOut t;
		ASSERT_EQ(t.open(in.c_str()), 0);
		for (auto &p : pg)
			t.write_page(&p);
		t.close();
	}
	debug_level();
	for (int no_t43 = 0; no_t43 <= 1; no_t43++) {
		struct t30_status sa = {}, sb = {};
		int seen[3] = {0, 0, 0};
		send_file(in, out, 0, (s16)no_t43, &sa, &sb, seen, 3);
		EXPECT_EQ(sa.result, T30_OK) << t30_result_text(sa.result);
		EXPECT_EQ(sb.result, T30_OK) << t30_result_text(sb.result);
		ASSERT_EQ(sb.pages, 3);
		EXPECT_EQ(seen[0], no_t43 ? 1 : 2);
		EXPECT_EQ(seen[2] & 2, no_t43 ? 0 : 2);

		TiffIn ti, to;
		ASSERT_EQ(ti.open(in.c_str()), 0);
		ASSERT_EQ(to.open(out.c_str()), 0);
		for (int k = 0; k < 3; k++) {
			T4Page pi, po;
			ASSERT_EQ(ti.read_page(&pi), 1);
			ASSERT_EQ(to.read_page(&po), 1);
			ASSERT_EQ(pi.rows, po.rows) << "page " << k;
			if (k == 1) {
				EXPECT_EQ(po.comps, 0);
				EXPECT_EQ(pi.bits, po.bits);
				continue;
			}
			ASSERT_EQ(po.comps, pi.comps) << "page " << k;
			int worst = 0;
			for (size_t i = 0; i < pi.pix.size(); i++)
				worst = std::max(worst, abs((int)pi.pix[i] - po.pix[i]));
			f64 q = page_psnr(pi, po);
			printf("T.43 %s: page %d: %.1f dB, worst %d\n", no_t43 ? "off" : "on", k + 1, q, worst);
			if (!no_t43)
				EXPECT_LE(worst, 4) << "page " << k;
			else
				EXPECT_GT(worst, 4) << "page " << k;
		}
		ti.close();
		to.close();
	}
}

/*
 *    mixed raster content (T.44)
 *
 */

/* text over a picture: a smooth light picture in colour (comps 3) or
   grey (1), lines of letters (2 pels thick strokes) in black and, in
   colour, dark red; *text: where the letters are */
static void text_page(T4Page *p, s16 comps, s32 rows, std::vector<unsigned char> *text)
{
	std::vector<unsigned char> pix((size_t)T4_WIDTH * rows * comps);
	text->assign((size_t)T4_WIDTH * rows, 0);
	std::mt19937 rng(7);
	for (s32 y = 0; y < rows; y++)
		for (int x = 0; x < T4_WIDTH; x++)
			for (int c = 0; c < comps; c++) {
				f64 v = 205 + 35 * sin((x + 50 * c) / 90.0) * cos((y + 30 * c) / 60.0);
				pix[((size_t)y * T4_WIDTH + x) * comps + c] = (unsigned char)v;
			}
	for (s32 line = 0; (line + 1) * 40 < rows; line++) {
		bool red = comps == 3 && line % 3 == 2;
		for (int ch = 0; ch < T4_WIDTH / 14 - 4; ch++) {
			unsigned shape = rng();
			int x0 = 30 + ch * 14, y0 = 12 + line * 40;
			for (int k = 0; k < 6; k++) {
				if (!(shape >> k & 1))
					continue;
				/* strokes: 3 across (top, middle, bottom), 3 down
				   (left, middle, right) */
				int xa = k < 3 ? x0 : x0 + (k - 3) * 4, ya = k < 3 ? y0 + k * 7 : y0;
				int xb = k < 3 ? x0 + 10 : xa + 2, yb = k < 3 ? ya + 2 : y0 + 16;
				for (int y = ya; y < yb; y++)
					for (int x = xa; x < xb; x++) {
						(*text)[(size_t)y * T4_WIDTH + x] = 1;
						for (int c = 0; c < comps; c++)
							pix[((size_t)y * T4_WIDTH + x) * comps + c] =
								red && c == 0 ? 150 : 0;
					}
			}
		}
	}
	p->init(T4_WIDTH, 1);
	p->set_pix(pix.data(), comps, T4_WIDTH, (u32)rows);
}

/* a colour and a grey page of text over a picture: in T.44 (the text
   in the mask, sharp, the picture in JPEG), in the highest mode that
   the receiver's DIS offers (4: the masks in JBIG2; 3; 1: the mask in
   T.85 or, to a receiver without it, MH); to one without T.44 in
   JPEG.  With mrc_ycc, the image layers in YCC (DIS bit 119), in
   modes 4 and 1.  With mrc_jbig2, the mode 4 masks with lossy symbol
   matching, or refinement, and halftone regions */
TEST(T30Colour, SendsMrcPages)
{
	std::string in = fax_file("mrc_in.tif"), out = fax_file("mrc_out.tif");
	T4Page pg[2];
	std::vector<unsigned char> text[2];
	text_page(&pg[0], 3, 600, &text[0]);
	text_page(&pg[1], 1, 400, &text[1]);
	{
		TiffOut t;
		ASSERT_EQ(t.open(in.c_str()), 0);
		for (auto &p : pg)
			t.write_page(&p);
		t.close();
	}
	debug_level();
	for (int variant = 0; variant < 10; variant++) {
		/* 0: T.44 mode 4 (the masks in JBIG2); 1: the receiver
		   without T.85; 2: no T.44; 3: the receiver offers mode 1
		   only (the mask in T.85); 4: ... and no T.85 (the mask in
		   MH); 5: the receiver offers mode 3; 6: mode 4 in YCC;
		   7: mode 1 in YCC; 8: mode 4, lossy symbol matching; 9:
		   mode 4, refinement and halftone regions */
		static const s16 want_mode[10] = { 4, 4, 0, 1, 1, 3, 4, 1, 4, 4 };
		const int ycc = variant == 6 || variant == 7;
		int ycc_seen[2] = {0, 0};
		Doc tx, rx;
		struct t30_config c = {};
		struct t30_status sa = {}, sb = {};
		short ab[160] = { 0 }, ba[160] = { 0 }, oa[160], ob[160];
		int mrc_seen[2] = {0, 0}, jpeg_seen[2] = {0, 0}, mode_seen = 0;
		long n;
		ASSERT_EQ(tx.in.open(in.c_str()), 0);
		ASSERT_EQ(rx.out.open(out.c_str()), 0);
		c.srate = 8000;
		c.max_bps = 14400;
		c.ecm = 1;
		c.sending = 1;
		c.ident = "+1 555 0100";
		c.next_page = next_page;
		c.ctx = &tx;
		c.mrc_ycc = (s16)ycc;
		c.mrc_jbig2 = variant == 8 ? T30_JBIG2_MATCH :
			variant == 9 ? T30_JBIG2_REFINE | T30_JBIG2_HALFTONE : 0;
		T30 *a = t30_create(&c);
		c.sending = 0;
		c.mrc_ycc = 0;
		c.mrc_jbig2 = 0;
		c.no_t85 = (s16)(variant == 1 || variant == 4);
		c.no_mrc = (s16)(variant == 2);
		c.mrc_max = variant == 3 || variant == 4 || variant == 7 ? 1 : variant == 5 ? 3 : 0;
		c.next_page = NULL;
		c.page_received = page_received;
		c.ctx = &rx;
		T30 *b = t30_create(&c);
		for (n = 0; n < 8000L * 900; n += 160) {
			t30_process(a, ba, oa, 160);
			t30_process(b, ab, ob, 160);
			for (int i = 0; i < 160; i++) {
				ab[i] = g711_ulaw(oa[i]);
				ba[i] = g711_ulaw(ob[i]);
			}
			t30_get_status(a, &sa);
			t30_get_status(b, &sb);
			if (sa.pages < 2 && sa.phase && !strcmp(sa.phase, "send ECM block")) {
				mrc_seen[sa.pages] = sa.mrc;
				jpeg_seen[sa.pages] = sa.jpeg;
				mode_seen = sa.mrc_mode;
				ycc_seen[0] |= sa.mrc_ycc;
			}
			if (sb.mrc)
				ycc_seen[1] |= sb.mrc_ycc;
			if (sa.result != T30_RUNNING && sb.result != T30_RUNNING)
				break;
		}
		rx.out.close();
		tx.in.close();
		t30_free(a);
		t30_free(b);
		printf("the call: %.1f s\n", (f64)n / 8000);
		EXPECT_EQ(sa.result, T30_OK) << t30_result_text(sa.result);
		EXPECT_EQ(sb.result, T30_OK) << t30_result_text(sb.result);
		ASSERT_EQ(sb.pages, 2);
		EXPECT_EQ(mrc_seen[0], variant == 2 ? 0 : 2);
		EXPECT_EQ(mrc_seen[1], variant == 2 ? 0 : 1);
		EXPECT_EQ(jpeg_seen[0], variant == 2 ? 2 : 0);
		EXPECT_EQ(mode_seen, want_mode[variant]) << "variant " << variant;
		EXPECT_EQ(ycc_seen[0], ycc) << "variant " << variant;
		EXPECT_EQ(ycc_seen[1], ycc) << "variant " << variant;

		TiffIn ti, to;
		ASSERT_EQ(ti.open(in.c_str()), 0);
		ASSERT_EQ(to.open(out.c_str()), 0);
		for (int k = 0; k < 2; k++) {
			T4Page pi, po;
			ASSERT_EQ(ti.read_page(&pi), 1);
			ASSERT_EQ(to.read_page(&po), 1);
			ASSERT_EQ(pi.rows, po.rows) << "page " << k;
			ASSERT_EQ(po.comps, pi.comps) << "page " << k;
			/* the text: dark where it was, its edges sharp (the
			   pels at a stroke's side as they were) */
			size_t dark = 0, letters = 0, edge = 0;
			f64 edge_err = 0;
			const int nc = pi.comps;
			for (size_t i = 0; i + 1 < text[k].size(); i++) {
				const unsigned char *o = &po.pix[i * nc];
				int l = nc == 3 ? (299 * o[0] + 587 * o[1] + 114 * o[2]) / 1000 : o[0];
				if (text[k][i]) {
					letters++;
					dark += l < 110;
				}
				if (text[k][i] != text[k][i + 1])
					for (size_t j = i; j <= i + 1; j++, edge++)
						for (int ch = 0; ch < nc; ch++)
							edge_err += abs((int)pi.pix[j * nc + ch] - po.pix[j * nc + ch]);
			}
			edge_err /= (f64)edge * nc;
			f64 q = page_psnr(pi, po);
			printf("%s: page %d: %.1f dB, %zu of %zu text pels dark, %.1f off at its edges\n",
			       variant == 2 ? "JPEG" : variant == 3 ? "T.44 mode 1 (T.85 mask)" :
			       variant == 4 ? "T.44 mode 1 (MH mask)" : variant == 5 ? "T.44 mode 3" :
			       variant == 6 ? "T.44 mode 4 (YCC)" : variant == 7 ? "T.44 mode 1 (YCC)" :
			       variant == 8 ? "T.44 mode 4 (lossy JBIG2)" :
			       variant == 9 ? "T.44 mode 4 (JBIG2 refinement, halftone)" :
			       "T.44 mode 4",
			       k + 1, q, dark, letters, edge_err);
			EXPECT_GE(dark * 1000, letters * 995) << "page " << k;
			EXPECT_GT(q, variant < 2 || (variant >= 6 && variant != 7) ? 38 : 25) << "page " << k;
			if (variant < 2 || variant == 6 || variant == 9) {
				EXPECT_LT(edge_err, 5) << "page " << k;
			}
		}
		ti.close();
		to.close();
	}
}

/* black and white pages in T.44 (MRCbw, T.4 H.5.5: the mask alone) to
   a receiver with DIS bit 115, the sender's mrcbw set: exact, a
   standard page with each row two times (200 by 200 pels an inch); in
   the highest mode of the DIS (4: JBIG2, also without colour; 1: the
   mask in MH); in MMR without mrcbw */
TEST(T30Colour, SendsMrcBwPages)
{
	std::string in = fax_file("mrcbw_in.tif"), out = fax_file("mrcbw_out.tif");
	T4Page pg[2];
	std::mt19937 rng(5);
	for (int k = 0; k < 2; k++) {
		const int rows = k ? 300 : 500, s = T4_STRIDE(T4_WIDTH);
		std::vector<unsigned char> row(s);
		pg[k].init(T4_WIDTH, (s16)!k);
		for (int y = 0; y < rows; y++) {
			std::fill(row.begin(), row.end(), 0);
			if (y % 40 > 10 && y % 40 < 30)
				for (int x = 30; x < T4_WIDTH - 30; x++)
					if ((x / 7 + y / 40) % 3 && rng() % 4)
						row[x / 8] |= (unsigned char)(0x80 >> (x % 8));
			pg[k].add_row(row.data());
		}
	}
	{
		TiffOut t;
		ASSERT_EQ(t.open(in.c_str()), 0);
		for (auto &p : pg)
			t.write_page(&p);
		t.close();
	}
	debug_level();
	for (int variant = 0; variant < 4; variant++) {
		/* 0: mode 4; 1: the receiver offers mode 1 and no T.85 (an
		   MH mask); 2: the sender without mrcbw; 3: the receiver
		   without colour */
		static const s16 want_mode[4] = { 4, 1, 0, 4 };
		Doc tx, rx;
		struct t30_config c = {};
		struct t30_status sa = {}, sb = {};
		short ab[160] = { 0 }, ba[160] = { 0 }, oa[160], ob[160];
		int mrc_seen[2] = {-1, -1}, mode_seen = 0;
		long n;
		ASSERT_EQ(tx.in.open(in.c_str()), 0);
		ASSERT_EQ(rx.out.open(out.c_str()), 0);
		c.srate = 8000;
		c.max_bps = 14400;
		c.ecm = 1;
		c.sending = 1;
		c.mrcbw = (s16)(variant != 2);
		c.ident = "+1 555 0100";
		c.next_page = next_page;
		c.ctx = &tx;
		T30 *a = t30_create(&c);
		c.sending = 0;
		c.mrcbw = 0;
		c.no_t85 = (s16)(variant == 1);
		c.mrc_max = variant == 1 ? 1 : 0;
		c.no_colour = (s16)(variant == 3);
		c.next_page = NULL;
		c.page_received = page_received;
		c.ctx = &rx;
		T30 *b = t30_create(&c);
		for (n = 0; n < 8000L * 900; n += 160) {
			t30_process(a, ba, oa, 160);
			t30_process(b, ab, ob, 160);
			for (int i = 0; i < 160; i++) {
				ab[i] = g711_ulaw(oa[i]);
				ba[i] = g711_ulaw(ob[i]);
			}
			t30_get_status(a, &sa);
			t30_get_status(b, &sb);
			if (sa.pages < 2 && sa.phase && !strcmp(sa.phase, "send ECM block")) {
				mrc_seen[sa.pages] = sa.mrc;
				mode_seen = sa.mrc_mode;
			}
			if (sa.result != T30_RUNNING && sb.result != T30_RUNNING)
				break;
		}
		rx.out.close();
		tx.in.close();
		t30_free(a);
		t30_free(b);
		printf("the call: %.1f s\n", (f64)n / 8000);
		EXPECT_EQ(sa.result, T30_OK) << t30_result_text(sa.result);
		EXPECT_EQ(sb.result, T30_OK) << t30_result_text(sb.result);
		ASSERT_EQ(sb.pages, 2);
		EXPECT_EQ(mrc_seen[0], variant == 2 ? 0 : 3) << "variant " << variant;
		EXPECT_EQ(mrc_seen[1], variant == 2 ? 0 : 3) << "variant " << variant;
		EXPECT_EQ(mode_seen, want_mode[variant]) << "variant " << variant;

		TiffIn ti, to;
		ASSERT_EQ(ti.open(in.c_str()), 0);
		ASSERT_EQ(to.open(out.c_str()), 0);
		for (int k = 0; k < 2; k++) {
			T4Page pi, po;
			ASSERT_EQ(ti.read_page(&pi), 1);
			ASSERT_EQ(to.read_page(&po), 1);
			ASSERT_EQ(po.comps, 0) << "page " << k;
			/* (MRCbw: at 200 by 200; else as it was) */
			const int f = variant != 2 && !pi.fine ? 2 : 1;
			ASSERT_EQ(po.rows, pi.rows * f) << "variant " << variant << " page " << k;
			const int s = T4_STRIDE(T4_WIDTH);
			for (int y = 0; y < po.rows; y++)
				ASSERT_EQ(memcmp(&po.bits[(size_t)y * s], &pi.bits[(size_t)(y / f) * s], s), 0)
					<< "variant " << variant << " page " << k << " row " << y;
		}
		ti.close();
		to.close();
	}
}

/*
 *    binary files (T.434)
 *
 */

/* a document of pages and files: what the sender has left, and what
   the receiver got (a file's page with its message) */
struct Mixed {
	std::deque<T4Page> left;
	std::vector<T4Page> got;
};

/* the sender's next page or file (t30_config next_page) */
static s16 mixed_next(void *ctx, T4Page *p)
{
	Mixed *m = static_cast<Mixed *>(ctx);
	if (m->left.empty())
		return 0;
	*p = std::move(m->left.front());
	m->left.pop_front();
	return 1;
}

/* a page or file received, kept */
static void mixed_received(void *ctx, T4Page *p)
{
	static_cast<Mixed *>(ctx)->got.push_back(*p);
}

/* a file of n random octets, named */
static BftFile random_file(const char *name, size_t n, unsigned seed)
{
	std::mt19937 rng(seed);
	BftFile f;
	f.name = name;
	f.mime = "application/octet-stream";
	f.modified = "20261103120000Z";
	f.data.resize(n);
	for (auto &b : f.data)
		b = (unsigned char)rng();
	return f;
}

/* a page, a small file, one of 100000 octets (two ECM blocks, its last
   frame short), a page: with ECM to a receiver that takes files they
   come whole, between the pages (EOM around them: their own DCS); to
   one that takes none they are left out and the pages go */
TEST(T30Bft, SendsFiles)
{
	BftFile files[2] = { random_file("notes.txt", 37, 1),
			     random_file("data.bin", 100000, 2) };
	debug_level();
	for (int takes = 1; takes >= 0; takes--) {
		Mixed tx, rx;
		T4Page p;
		test_page(&p, 0, 5, 40);
		tx.left.push_back(p);
		for (const BftFile &f : files) {
			T4Page fp;
			t434_encode(f, &fp.file);
			tx.left.push_back(std::move(fp));
		}
		test_page(&p, 0, 6, 40);
		tx.left.push_back(std::move(p));

		struct t30_config c = {};
		struct t30_status sa = {}, sb = {};
		short ab[160] = { 0 }, ba[160] = { 0 }, oa[160], ob[160];
		bool bft_seen = false;
		c.srate = 8000;
		c.max_bps = 14400;
		c.ecm = 1;
		c.bft = 1;
		c.sending = 1;
		c.ident = "+1 555 0100";
		c.next_page = mixed_next;
		c.ctx = &tx;
		T30 *a = t30_create(&c);
		c.sending = 0;
		c.bft = (s16)takes;
		c.next_page = NULL;
		c.page_received = mixed_received;
		c.ctx = &rx;
		T30 *b = t30_create(&c);
		for (long n = 0; n < 8000L * 900; n += 160) {
			t30_process(a, ba, oa, 160);
			t30_process(b, ab, ob, 160);
			for (int i = 0; i < 160; i++) {
				ab[i] = g711_ulaw(oa[i]);
				ba[i] = g711_ulaw(ob[i]);
			}
			t30_get_status(a, &sa);
			t30_get_status(b, &sb);
			bft_seen |= sa.bft != 0;
			if (sa.result != T30_RUNNING && sb.result != T30_RUNNING)
				break;
		}
		t30_free(a);
		t30_free(b);
		EXPECT_EQ(sa.result, T30_OK) << t30_result_text(sa.result);
		EXPECT_EQ(sb.result, T30_OK) << t30_result_text(sb.result);
		EXPECT_EQ(sa.pages, 2);
		EXPECT_EQ(sb.pages, 2);
		EXPECT_EQ(bft_seen, takes != 0);
		EXPECT_EQ(sa.files, takes ? 2 : 0);
		EXPECT_EQ(sb.files, takes ? 2 : 0);
		EXPECT_EQ(sa.files_left_out, takes ? 0 : 2);
		/* in the order sent: a page, the files, a page */
		ASSERT_EQ(rx.got.size(), takes ? 4u : 2u);
		EXPECT_TRUE(rx.got.front().file.empty());
		EXPECT_TRUE(rx.got.back().file.empty());
		for (int k = 0; takes && k < 2; k++) {
			std::vector<BftFile> fs;
			const T4Page &g = rx.got[1 + k];
			ASSERT_EQ(t434_decode(g.file.data(), g.file.size(), &fs), 0);
			ASSERT_EQ(fs.size(), 1u);
			EXPECT_EQ(fs[0].name, files[k].name);
			EXPECT_EQ(fs[0].mime, files[k].mime);
			EXPECT_EQ(fs[0].modified, files[k].modified);
			EXPECT_EQ(fs[0].size, (s64)files[k].data.size());
			EXPECT_TRUE(fs[0].data == files[k].data) << "file " << k;
		}
	}
}

/* a file and no ECM: nothing to send it with (no pages either) */
TEST(T30Bft, NeedsEcm)
{
	Mixed tx, rx;
	T4Page fp;
	t434_encode(random_file("a", 10, 3), &fp.file);
	tx.left.push_back(std::move(fp));
	struct t30_config c = {};
	struct t30_status sa = {}, sb = {};
	short ab[160] = { 0 }, ba[160] = { 0 }, oa[160], ob[160];
	debug_level();
	c.srate = 8000;
	c.max_bps = 14400;
	c.ecm = 0;
	c.bft = 1;
	c.sending = 1;
	c.ident = "+1 555 0100";
	c.next_page = mixed_next;
	c.ctx = &tx;
	T30 *a = t30_create(&c);
	c.sending = 0;
	c.next_page = NULL;
	c.page_received = mixed_received;
	c.ctx = &rx;
	T30 *b = t30_create(&c);
	for (long n = 0; n < 8000L * 120; n += 160) {
		t30_process(a, ba, oa, 160);
		t30_process(b, ab, ob, 160);
		for (int i = 0; i < 160; i++) {
			ab[i] = g711_ulaw(oa[i]);
			ba[i] = g711_ulaw(ob[i]);
		}
		t30_get_status(a, &sa);
		t30_get_status(b, &sb);
		if (sa.done)
			break;
	}
	t30_free(a);
	t30_free(b);
	EXPECT_EQ(sa.result, T30_ERR_INCOMPATIBLE) << t30_result_text(sa.result);
	EXPECT_EQ(sa.files_left_out, 1);
	EXPECT_TRUE(rx.got.empty());
}

/*
 *    a response lost on the line (DSP_T30_LOSE)
 *
 */

struct Lost {
	const char *lose;       /* DSP_T30_LOSE: <fcf>[:<n>], the nth lost */
	bool same;              /* both pages standard: MPS between them */
	const char *name;
};

class T30Lost : public testing::TestWithParam<Lost> {};

/* the test document's first (standard) page twice */
static testing::AssertionResult write_standard_twice(const std::string &path)
{
	std::string doc = fax_file("doc.tif");
	TiffIn in;
	TiffOut out;
	T4Page p;

	if (!write_test_doc(doc, true) || in.open(doc.c_str()))
		return testing::AssertionFailure() << "cannot write " << doc;
	if (out.open(path.c_str()) || in.read_page(&p) != 1) {
		in.close();
		return testing::AssertionFailure() << "cannot write " << path;
	}
	out.write_page(&p);
	out.write_page(&p);
	p.release();
	in.close();
	if (out.close())
		return testing::AssertionFailure() << "cannot write " << path;
	return testing::AssertionSuccess();
}

/* without ECM our MCF lost: the sender's post-page command again after
   T4 gets MCF again, not RTN (with which the sender would send the page
   once more, and the receiver have it twice) */
TEST_P(T30Lost, McfAgain)
{
	const Lost &l = GetParam();
	std::string in = fax_file("in.tif"), log;

	if (l.same)
		ASSERT_TRUE(write_standard_twice(in));
	else
		ASSERT_TRUE(write_test_doc(in, true));
	setenv("DSP_T30_LOSE", l.lose, 1);
	dsplibs_debug_level = 2;
	testing::internal::CaptureStderr();
	send_document(Session{ 9600, false, 0, true }, in);
	log = testing::internal::GetCapturedStderr();
	dsplibs_debug_level = 0;
	debug_level();
	unsetenv("DSP_T30_LOSE");
	EXPECT_NE(log.find("t30: (test) this one lost"), std::string::npos);
	EXPECT_NE(log.find("the post-page command again: our 8c again"),
		  std::string::npos);
	if (HasFailure())       /* the T.30 lines of the log */
		for (size_t i = 0, e; i < log.size(); i = e + 1) {
			e = log.find('\n', i);
			if (e == std::string::npos)
				e = log.size();
			if (log.compare(i, 9, "dsp: t30:") == 0)
				printf("%.*s\n", (int)(e - i), &log[i]);
		}
}

/* the MCF to the first page's EOM (a fine page next) or MPS, and to the
   last page's EOP */
INSTANTIATE_TEST_SUITE_P(Mcf, T30Lost, testing::Values(
	Lost{ "8c", false, "eom" }, Lost{ "8c", true, "mps" },
	Lost{ "8c:2", false, "eop" }),
	[](const testing::TestParamInfo<Lost> &i) {
		return std::string(i.param.name);
	});

/*
 *    the lowest rate (t30_config's min_bps)
 *
 */

/* a sender (its rates up to tx_max, none below tx_min, on the modems
   of tx_modems) to a receiver (up to rx_max, none below rx_min, on
   rx_modems), audio through G.711 mu-law: the two results when both end
   (10 minutes of line at most) */
static void rate_call(s32 tx_max, s32 tx_min, u16 tx_modems, s32 rx_max,
		      s32 rx_min, u16 rx_modems, t30_status *sa,
		      t30_status *sb)
{
	std::string in = fax_file("min_in.tif"), out = fax_file("min_out.tif");
	Doc tx, rx;
	struct t30_config c = {};
	short ab[160] = { 0 }, ba[160] = { 0 }, oa[160], ob[160];

	ASSERT_TRUE(write_test_doc(in, true));
	ASSERT_EQ(tx.in.open(in.c_str()), 0);
	ASSERT_EQ(rx.out.open(out.c_str()), 0);
	c.srate = 8000;
	c.sending = 1;
	c.max_bps = tx_max;
	c.min_bps = tx_min;
	c.modems = tx_modems;
	c.ident = "+1 555 0100";
	c.next_page = next_page;
	c.ctx = &tx;
	T30 *a = t30_create(&c);
	c.sending = 0;
	c.max_bps = rx_max;
	c.min_bps = rx_min;
	c.modems = rx_modems;
	c.ident = "+1 555 0199";
	c.next_page = NULL;
	c.page_received = page_received;
	c.ctx = &rx;
	T30 *b = t30_create(&c);
	for (long n = 0; n < 8000L * 600; n += 160) {
		t30_process(a, ba, oa, 160);
		t30_process(b, ab, ob, 160);
		for (int i = 0; i < 160; i++) {
			ab[i] = g711_ulaw(oa[i]);
			ba[i] = g711_ulaw(ob[i]);
		}
		t30_get_status(a, sa);
		t30_get_status(b, sb);
		if (sa->result != T30_RUNNING && sb->result != T30_RUNNING)
			break;
	}
	rx.out.close();
	tx.in.close();
	t30_free(a);
	t30_free(b);
}

/* (rate_call() on all the modems) */
static void min_rate_call(s32 tx_max, s32 tx_min, s32 rx_max, s32 rx_min,
			  t30_status *sa, t30_status *sb)
{
	rate_call(tx_max, tx_min, 0, rx_max, rx_min, 0, sa, sb);
}

/* the sender's lowest rate above all the receiver has: nothing in
   common, no page */
TEST(T30MinRate, SenderMinAboveReceiverMax)
{
	t30_status sa = {}, sb = {};
	min_rate_call(14400, 9600, 4800, 0, &sa, &sb);
	EXPECT_EQ(sa.result, T30_ERR_INCOMPATIBLE)
		<< t30_result_text(sa.result);
	EXPECT_EQ(sa.pages, 0);
	EXPECT_EQ(sb.pages, 0);
}

/* the receiver's lowest rate above the sender's top rate: the DCS is
   refused, no page */
TEST(T30MinRate, ReceiverMinAboveSenderMax)
{
	t30_status sa = {}, sb = {};
	min_rate_call(4800, 0, 14400, 9600, &sa, &sb);
	EXPECT_EQ(sb.result, T30_ERR_TRAINING) << t30_result_text(sb.result);
	EXPECT_NE(sa.result, T30_OK);
	EXPECT_EQ(sb.pages, 0);
}

/* a lowest rate both can do: the document goes through at a rate not
   below it */
TEST(T30MinRate, DocumentAtOrAboveMin)
{
	t30_status sa = {}, sb = {};
	min_rate_call(14400, 9600, 14400, 9600, &sa, &sb);
	EXPECT_EQ(sa.result, T30_OK) << t30_result_text(sa.result);
	EXPECT_EQ(sb.result, T30_OK) << t30_result_text(sb.result);
	EXPECT_EQ(sa.pages, 2);
	EXPECT_GE(sa.bps, 9600);
}

/*
 *    the modems (t30_config's modems)
 *
 */

/* the sender on V.27ter only: the pages at 4800 bit/s */
TEST(T30Modems, SenderV27Only)
{
	t30_status sa = {}, sb = {};
	rate_call(14400, 0, T30_MODEM_V27, 14400, 0, 0, &sa, &sb);
	EXPECT_EQ(sa.result, T30_OK) << t30_result_text(sa.result);
	EXPECT_EQ(sa.pages, 2);
	EXPECT_EQ(sa.bps, 4800);
}

/* the receiver on V.29 only: its DIS offers V.29, the pages at 9600 */
TEST(T30Modems, ReceiverV29Only)
{
	t30_status sa = {}, sb = {};
	rate_call(14400, 0, 0, 14400, 0, T30_MODEM_V29, &sa, &sb);
	EXPECT_EQ(sb.result, T30_OK) << t30_result_text(sb.result);
	EXPECT_EQ(sb.pages, 2);
	EXPECT_EQ(sb.bps, 9600);
}

/* the receiver on V.17 and V.27ter (its DIS must offer V.29 too): the
   sender's V.17 goes */
TEST(T30Modems, ReceiverV17V27)
{
	t30_status sa = {}, sb = {};
	rate_call(14400, 0, 0, 14400, 0, T30_MODEM_V17 | T30_MODEM_V27, &sa,
		  &sb);
	EXPECT_EQ(sb.result, T30_OK) << t30_result_text(sb.result);
	EXPECT_EQ(sb.bps, 14400);
}

/* the sender on V.29 only, the receiver on V.17 and V.27ter: the
   sender's V.29 gets FTT, then no rate is left: no page */
TEST(T30Modems, NoModemInCommon)
{
	t30_status sa = {}, sb = {};
	rate_call(14400, 0, T30_MODEM_V29, 14400, 0,
		  T30_MODEM_V17 | T30_MODEM_V27, &sa, &sb);
	EXPECT_NE(sa.result, T30_OK);
	EXPECT_EQ(sa.pages, 0);
	EXPECT_EQ(sb.pages, 0);
}

/*
 *    the header line (fax_header.h)
 *
 */

/* the black pels of rows [from, to) of a page */
static long black_pels(const T4Page &p, s32 from, s32 to)
{
	s16 stride = T4_STRIDE(p.width);
	long n = 0;
	for (s32 r = from; r < to; r++)
		for (s16 b = 0; b < stride; b++)
			for (unsigned v = p.bits[(size_t)r * stride + b]; v;
			     v &= v - 1)
				n++;
	return n;
}

/* the header rows come above the page's own rows, which stay as they
   were; text in them, more for more characters; in fine twice the rows */
TEST(FaxHeader, RowsAboveThePage)
{
	T4Page p, q;
	unsigned char row[T4_STRIDE(T4_WIDTH)];

	memset(row, 0xf0, sizeof(row));
	ASSERT_EQ(p.init(T4_WIDTH, 0), 0);
	for (int r = 0; r < 100; r++)
		p.add_row(row);
	ASSERT_EQ(fax_header_add(&p, "26-NOV-2026 12:00  ACME  +1 555 0100  P.1"), 0);
	EXPECT_EQ(p.rows, 100 + fax_header_rows(0));
	EXPECT_GT(black_pels(p, 0, fax_header_rows(0)), 0);
	EXPECT_EQ(black_pels(p, fax_header_rows(0), p.rows), 100L * 864);
	/* the first and last rows of the header blank */
	EXPECT_EQ(black_pels(p, 0, 2), 0);
	EXPECT_EQ(black_pels(p, fax_header_rows(0) - 2, fax_header_rows(0)), 0);

	ASSERT_EQ(q.init(T4_WIDTH, 1), 0);
	ASSERT_EQ(fax_header_add(&q, "a"), 0);
	EXPECT_EQ(q.rows, fax_header_rows(1));
	EXPECT_EQ(fax_header_rows(1), 2 * fax_header_rows(0));
	/* a small letter as its capital, at twice the rows */
	T4Page a;
	ASSERT_EQ(a.init(T4_WIDTH, 0), 0);
	ASSERT_EQ(fax_header_add(&a, "A"), 0);
	EXPECT_EQ(black_pels(q, 0, q.rows), 2 * black_pels(a, 0, a.rows));
}

/* a colour page stays as it is (no header line) */
TEST(FaxHeader, ColourPageUnchanged)
{
	T4Page p;
	ASSERT_EQ(p.init(T4_WIDTH, 0), 0);
	p.add_row(nullptr);
	p.comps = 3;
	ASSERT_EQ(fax_header_add(&p, "X"), 0);
	EXPECT_EQ(p.rows, 1);
}
