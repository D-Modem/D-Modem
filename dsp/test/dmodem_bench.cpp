/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dmodem_bench.cpp - the CPU benchmark of libdmodem.  Two modems (or
 *    two fax machines) are back to back in one thread.  Each case makes
 *    one call for a fixed line time and sends data that does not
 *    compress in the two directions.  The program measures the CPU time
 *    of the call.  It also calculates a fingerprint of all the samples
 *    and all the received data.  If a change keeps the fingerprint of
 *    each case, the change keeps the output bit-exact.
 *
 *    usage: dmodem_bench [-s seconds] [-r repeats] [-p] [-M] [-l]
 *                        [case ...]
 *
 *    -s seconds   the line time of each case (default: the case's own)
 *    -r repeats   run each case this many times, report the fastest
 *    -p           under Callgrind: the handshake's profile as a dump of
 *                 its own
 *    -M           the rate matrix: each modulation at each of its rates
 *                 (+MS with a maximum rate, the fax's maximum rate)
 *    -l           list the cases and stop
 *    case         the names of the cases to run (default: all of the
 *                 set, the standard set or with -M the matrix)
 *
 *    DMODEM_DEBUG=<level>   libdmodem's log
 *
 *    Output: one line for each case, then the total.  The columns are:
 *    the case, the line time, the CPU time, the line time divided by
 *    the CPU time (the "x real time" speed of one call), the CPU time
 *    for each second of line time, the CPU time of the handshake (to
 *    the moment the two modems are online) and of the data mode in ms
 *    for each second of each, the rates, the bytes received each way
 *    and the fingerprint.
 *
 *    With -p under Callgrind, a data call writes the profile of its
 *    handshake (to online) as a dump of its own
 *    (callgrind.out.<pid>.1).  A profile of the whole call (without
 *    -p) less this one gives the hot spots of the data mode
 *    (docs/benchmark.md).
 */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <string>
#include <vector>

#ifdef _WIN32
#include <process.h>
#define bench_pid() _getpid()
#else
#include <unistd.h>
#define bench_pid() getpid()
#endif

#include "dmodem.h"
#include "portable.h"            /* (and windows.h on Windows) */
#include "fax_util.h"
#include "g711.h"
#include "dsp_kernels.h"

#if defined(__has_include)
#if __has_include(<valgrind/callgrind.h>)
#include <valgrind/callgrind.h>
#endif
#endif
#ifndef CALLGRIND_DUMP_STATS_AT
#define CALLGRIND_DUMP_STATS_AT(x) do { } while (0)
#endif

#define FRAME 160               /* 20 ms at 8000 Hz */

/* the network between the two modems */
enum BenchNet {
	BNET_LINEAR,    /* 16 bit samples, not changed */
	BNET_G711,      /* G.711 octets, not changed */
};

/* one case of the benchmark */
struct BenchCase {
	std::string name;
	std::string what;               /* a short description */
	std::string init_a;             /* the caller's AT commands */
	std::string init_b;             /* the answerer's AT commands */
	BenchNet net;
	int seconds;                    /* line time */
	bool fax;                       /* a fax call, not a data call */
	int fax_modems;                 /* DMODEM_FAX_V17 ... (fax only) */
	int fax_bps = 0;                /* the fax's maximum rate (0: its
					   default) */
	f32 noise_dbm0 = -999;        /* white noise on the line each
					   way, dBm0 (below -100: none) */
	int rate = 8000;                /* the line's sample rate, Hz
					   (linear only) */
	bool leased = false;            /* a leased line (AT&L1): the
					   answerer does not answer */
};

/* the cases.  For V.92 and V.90 the answerer is the digital modem
   (S117=1) and the caller is the analogue modem (S117=2), on a G.711
   network */
static const BenchCase std_cases[] = {
	{ "v92", "V.92: analogue modem to digital modem, G.711",
	  "ATE0Q1X3S117=2+MS=V92\r", "ATE0Q1X3S117=1+MS=V92\r",
	  BNET_G711, 60, false, 0 },
	{ "v90", "V.90: analogue modem to digital modem, G.711",
	  "ATE0Q1X3S117=2+MS=V90\r", "ATE0Q1X3S117=1+MS=V90\r",
	  BNET_G711, 60, false, 0 },
	{ "v91", "V.91: digital modem to digital modem, G.711",
	  "ATE0Q1X3+MS=V91\r", "ATE0Q1X3+MS=V91\r",
	  BNET_G711, 60, false, 0 },
	{ "v34", "V.34: 33600 bit/s, linear",
	  "ATE0Q1X3+MS=V34\r", "ATE0Q1X3+MS=V34\r",
	  BNET_LINEAR, 60, false, 0 },
	{ "v32bis", "V.32bis: 14400 bit/s, linear",
	  "ATE0Q1X3+MS=132\r", "ATE0Q1X3+MS=132\r",
	  BNET_LINEAR, 60, false, 0 },
	{ "v22bis", "V.22bis: 2400 bit/s, linear",
	  "ATE0Q1X3+MS=122\r", "ATE0Q1X3+MS=122\r",
	  BNET_LINEAR, 60, false, 0 },
	{ "fax_v17", "fax: V.17 14400 bit/s, two pages, G.711",
	  "", "", BNET_G711, 120, true, DMODEM_FAX_V17 },
	{ "fax_v29", "fax: V.29 9600 bit/s, two pages, G.711",
	  "", "", BNET_G711, 120, true, DMODEM_FAX_V29 },
	{ "varc_g711", "V.ARC/G.711: digital to digital, G.711",
	  "ATE0Q1X3+MS=VARC\r", "ATE0Q1X3+MS=VARC\r",
	  BNET_G711, 60, false, 0 },
	{ "varc_dmt48", "V.ARC/DMT: 48000 Hz leased line, linear",
	  "ATE0Q1X3&L1+MS=VARC\r", "ATE0Q1X3&L1S0=1+MS=VARC\r",
	  BNET_LINEAR, 60, false, 0, 0, -999, 48000, true },
	{ "varc_qam48", "V.ARC/QAM: 48000 Hz leased line, linear",
	  "ATE0Q1X3&L1+MS=VARCQ\r", "ATE0Q1X3&L1S0=1+MS=VARCQ\r",
	  BNET_LINEAR, 60, false, 0, 0, -999, 48000, true },
	{ "varc_pcm48", "V.ARC/PCM waveform: 48000 Hz leased line, linear",
	  "ATE0Q1X3&L1+MS=VARCP\r", "ATE0Q1X3&L1S0=1+MS=VARCP\r",
	  BNET_LINEAR, 60, false, 0, 0, -999, 48000, true },
};

/* the rate matrix (-M): each modulation at each of its rates.  A data
   case limits the rate with +MS's maximum (V.250: +MS=<carrier>,
   <automode>,<min tx>,<max tx>,<min rx>,<max rx>); for V.92 and V.90
   the caller's maximum (both ways) limits the downstream rate */
static std::vector<BenchCase> matrix_cases(void)
{
	std::vector<BenchCase> m;
	char a[96], b[96], n[32], w[96];

	/* V.92 and V.90: +MS does not limit the PCM downstream rate, thus
	   white noise on the line makes the rates lower, as on a real line */
	for (const char *ms : { "V92", "V90" })
		for (int nz : { -999, -70, -60, -50, -45 }) {
			const char *v = ms[2] == '2' ? "v92" : "v90";
			if (nz < -100)
				snprintf(n, sizeof(n), "%s_clean", v);
			else
				snprintf(n, sizeof(n), "%s_n%d", v, -nz);
			snprintf(a, sizeof(a), "ATE0Q1X3S117=2+MS=%s\r", ms);
			snprintf(b, sizeof(b), "ATE0Q1X3S117=1+MS=%s\r", ms);
			snprintf(w, sizeof(w), "%s, noise %s", ms[2] == '2' ?
				 "V.92" : "V.90", nz < -100 ? "none" :
				 (std::to_string(nz) + " dBm0").c_str());
			BenchCase c = { n, w, a, b, BNET_G711, 30, false, 0 };
			c.noise_dbm0 = (f32)nz;
			m.push_back(c);
		}
	for (int r : { 33600, 28800, 24000, 19200, 14400, 9600, 4800,
		       2400 }) {
		snprintf(n, sizeof(n), "v34_%d", r);
		snprintf(a, sizeof(a), "ATE0Q1X3+MS=V34,0,300,%d,300,%d\r", r,
			 r);
		snprintf(w, sizeof(w), "V.34 at %d bit/s", r);
		m.push_back({ n, w, a, a, BNET_LINEAR, 30, false, 0 });
	}
	for (int r : { 14400, 12000, 9600, 7200, 4800 }) {
		snprintf(n, sizeof(n), "v32b_%d", r);
		snprintf(a, sizeof(a), "ATE0Q1X3+MS=V32B,0,300,%d,300,%d\r",
			 r, r);
		snprintf(w, sizeof(w), "V.32bis at %d bit/s", r);
		m.push_back({ n, w, a, a, BNET_LINEAR, 30, false, 0 });
	}
	m.push_back({ "v22b_2400", "V.22bis at 2400 bit/s",
		      "ATE0Q1X3+MS=V22B\r", "ATE0Q1X3+MS=V22B\r",
		      BNET_LINEAR, 30, false, 0 });
	m.push_back({ "v22_1200", "V.22 at 1200 bit/s", "ATE0Q1X3+MS=V22\r",
		      "ATE0Q1X3+MS=V22\r", BNET_LINEAR, 30, false, 0 });
	m.push_back({ "b212_1200", "Bell 212A at 1200 bit/s",
		      "ATE0Q1X3+MS=B212\r", "ATE0Q1X3+MS=B212\r",
		      BNET_LINEAR, 30, false, 0 });
	m.push_back({ "v21_300", "V.21 at 300 bit/s", "ATE0Q1X3+MS=V21\r",
		      "ATE0Q1X3+MS=V21\r", BNET_LINEAR, 30, false, 0 });
	m.push_back({ "b103_300", "Bell 103 at 300 bit/s",
		      "ATE0Q1X3+MS=B103\r", "ATE0Q1X3+MS=B103\r",
		      BNET_LINEAR, 30, false, 0 });
	struct { const char *n; int modems, bps; } fx[] = {
		{ "fax_v17_14400", DMODEM_FAX_V17, 14400 },
		{ "fax_v17_9600", DMODEM_FAX_V17, 9600 },
		{ "fax_v29_9600", DMODEM_FAX_V29, 9600 },
		{ "fax_v29_7200", DMODEM_FAX_V29, 7200 },
		{ "fax_v27_4800", DMODEM_FAX_V27, 4800 },
		{ "fax_v27_2400", DMODEM_FAX_V27, 2400 },
	};
	for (auto &f : fx) {
		BenchCase c = { f.n, "fax, two pages, G.711", "", "", BNET_G711,
				600, true, f.modems };
		c.fax_bps = f.bps;
		m.push_back(c);
	}
	return m;
}

/* the result of one case */
struct BenchResult {
	f64 line_s = 0;              /* line time */
	f64 cpu_s = 0;               /* CPU time of the thread */
	f64 hs_s = 0, hs_cpu = 0;    /* line time and CPU time to
					   online (the handshake) */
	f64 max_cpu = 0, max_s = 0;  /* the slowest frame: its CPU time
					   and its line time */
	unsigned tx_rate = 0, rx_rate = 0;
	long rx_a = 0, rx_b = 0;        /* bytes that each side received */
	uint64_t fp = 0;                /* the fingerprint */
	bool ok = false;
	std::string note;

	/**
	 * Keep the slowest frame.
	 *
	 * @param cpu    the CPU time of one side's frame, in seconds
	 * @param frame  the frame's number (20 ms each)
	 */
	void frame(f64 cpu, int frame)
	{
		if (cpu > max_cpu) {
			max_cpu = cpu;
			max_s = frame / 50.0;
		}
	}
};

/* FNV-1a, 64 bit: add n bytes at p to the hash h; return the new hash */
static uint64_t fnv(uint64_t h, const void *p, size_t n)
{
	const unsigned char *b = static_cast<const unsigned char *>(p);
	for (size_t i = 0; i < n; i++) {
		h ^= b[i];
		h *= 1099511628211ull;
	}
	return h;
}

/* the start value of the FNV-1a hash */
static const uint64_t FNV_START = 14695981039346656037ull;

/* the CPU time of this thread, in seconds: GetThreadTimes() on
   Windows (NT and later; Windows 9x has none, then the process's
   clock()), CLOCK_THREAD_CPUTIME_ID where POSIX has it, else clock() */
static f64 cpu_now(void)
{
#if defined(_WIN32)
	FILETIME c, e, k, u;
	if (GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u)) {
		ULARGE_INTEGER a, b;
		a.LowPart = k.dwLowDateTime;
		a.HighPart = k.dwHighDateTime;
		b.LowPart = u.dwLowDateTime;
		b.HighPart = u.dwHighDateTime;
		return (a.QuadPart + b.QuadPart) * 1e-7;
	}
	return (f64)clock() / CLOCKS_PER_SEC;
#elif defined(CLOCK_THREAD_CPUTIME_ID)
	struct timespec t;
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
#else
	return (f64)clock() / CLOCKS_PER_SEC;
#endif
}

/* byte k of a stream of data that does not compress; seed makes the
   streams of the two directions different */
static char bench_byte(long k, unsigned seed)
{
	unsigned h = (unsigned)k * 2654435761u + seed;
	h = ((h >> 16) ^ h) * 0x45d9f3b;
	h = ((h >> 16) ^ h) * 0x45d9f3b;
	return (char)((h >> 16) ^ h);
}

/* write the data stream with seed to fd, from byte *out on, as much as
   fd accepts now, but never more than 'ahead' bytes before 'in' (the
   bytes that the other side has received) */
static void feed(int fd, long *out, long in, long ahead, unsigned seed)
{
	char buf[1024];
	while (*out - in < ahead) {
		int m = (int)sizeof(buf), k;
		for (k = 0; k < m; k++)
			buf[k] = bench_byte(*out + k, seed);
		m = (int)dmd::fd_write(fd, buf, m);
		if (m <= 0)
			break;
		*out += m;
	}
}

/* read all that is on fd now; add it to the hash *h, count it into
   *in, and count the bytes that are not the stream with seed into
   *bad */
static void take(int fd, long *in, uint64_t *h, long *bad, unsigned seed)
{
	char buf[4096];
	int n;
	while ((n = (int)dmd::fd_read(fd, buf, sizeof(buf))) > 0) {
		for (int k = 0; k < n; k++)
			if (buf[k] != bench_byte(*in + k, seed))
				(*bad)++;
		*h = fnv(*h, buf, n);
		*in += n;
	}
}

/* -p: the handshake's own Callgrind dump */
static bool phase_dump = false;
/* -n: line noise for each data call in place of the noise of the case
   (below -100: the noise of the case); -S: the seed of the noise */
static f32 noise_all = -999;
static uint64_t noise_seed = 0x9e3779b97f4a7c15ull;

/* white Gaussian noise on the line, from a fixed seed (the same noise
   in each run) */
struct LineNoise {
	uint64_t st = 0x9e3779b97f4a7c15ull;
	f32 rms = 0;
	bool have = false;              /* a second value is ready */
	f32 spare = 0;

	/* the noise at dbm0 (below -100: none) */
	explicit LineNoise(f32 dbm0)
	{
		if (dbm0 >= -100)
			rms = (f32)sqrt(2.49e8 * pow(10.0, dbm0 / 10.0));
	}
	/* a uniform value in (0, 1] (xorshift64*) */
	f64 uniform()
	{
		st ^= st >> 12;
		st ^= st << 25;
		st ^= st >> 27;
		return ((st * 2685821657736338717ull) >> 11) *
			(1.0 / 9007199254740992.0) + 1e-300;
	}
	/* the next noise sample (Box-Muller, two at a time) */
	f32 next()
	{
		if (have) {
			have = false;
			return spare;
		}
		f64 r = sqrt(-2 * log(uniform())), a = 2 * M_PI * uniform();
		spare = (f32)(r * sin(a)) * rms;
		have = true;
		return (f32)(r * cos(a)) * rms;
	}
	/* a 16 bit sample with the noise added, clipped */
	short add(short x)
	{
		f32 v = x + next();
		return (short)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
	}
};

/* run the data call of case bc for 'seconds' of line time; return the
   result.  Data starts in the two directions when the two modems are
   online and continues to the end */
static BenchResult run_data(const BenchCase &bc, int seconds)
{
	BenchResult r;
	struct dmodem_config c = {};
	struct dmodem *a, *b;
	int sa[2], sb[2];
	/* a frame is 20 ms at the line's rate */
	const int fr = bc.net == BNET_LINEAR ? bc.rate / 50 : FRAME;
	std::vector<short> la(fr), lb(fr), oa(fr), ob(fr);
	unsigned char ga[FRAME], gb[FRAME], goa[FRAME], gob[FRAME];
	long out_a = 0, out_b = 0, in_a = 0, in_b = 0, bad = 0;
	int frames = seconds * 50, online = -1;
	uint64_t h = FNV_START;
	f64 t0;
	LineNoise noise(noise_all >= -100 ? noise_all : bc.noise_dbm0);

	noise.st = noise_seed;

	dmd::stream_pair(sa);
	dmd::stream_pair(sb);
	dmd::set_nonblocking(sa[0]); dmd::set_nonblocking(sa[1]);
	dmd::set_nonblocking(sb[0]); dmd::set_nonblocking(sb[1]);
	c.law = DMODEM_LAW_ULAW;
	c.name = "caller";
	c.dte_fd = sa[0];
	c.init = bc.init_a.c_str();
	a = bc.rate != 8000 ? dmodem_create_rate(&c, bc.rate) :
		dmodem_create(&c);
	c.name = "answerer";
	c.dte_fd = sb[0];
	c.init = bc.init_b.c_str();
	b = bc.rate != 8000 ? dmodem_create_rate(&c, bc.rate) :
		dmodem_create(&c);
	memset(ga, 0xff, sizeof(ga));
	memset(gb, 0xff, sizeof(gb));
	if (!bc.leased)
		dmodem_answer(b);
	dmodem_dial(a, "");

	t0 = cpu_now();
	for (int i = 0; i < frames; i++) {
		struct dmodem_status s1, s2;
		if (bc.net == BNET_LINEAR) {
			f64 c0 = cpu_now();
			dmodem_process(a, lb.data(), oa.data(), fr);
			f64 c1 = cpu_now();
			dmodem_process(b, la.data(), ob.data(), fr);
			r.frame(c1 - c0, i);
			r.frame(cpu_now() - c1, i);
			la = oa;
			lb = ob;
			if (noise.rms > 0)
				for (int k = 0; k < fr; k++) {
					la[k] = noise.add(la[k]);
					lb[k] = noise.add(lb[k]);
				}
			h = fnv(h, oa.data(), oa.size() * sizeof(short));
			h = fnv(h, ob.data(), ob.size() * sizeof(short));
		} else {
			f64 c0 = cpu_now();
			dmodem_process_g711(a, gb, goa, FRAME);
			f64 c1 = cpu_now();
			dmodem_process_g711(b, ga, gob, FRAME);
			r.frame(c1 - c0, i);
			r.frame(cpu_now() - c1, i);
			memcpy(ga, goa, sizeof(ga));
			memcpy(gb, gob, sizeof(gb));
			/* (the noise of the analogue lines at the two ends,
			   mu-law) */
			if (noise.rms > 0)
				for (int k = 0; k < FRAME; k++) {
					ga[k] = dsp::g711::encode(0, noise.add(
						dsp::g711::decode(0, ga[k])));
					gb[k] = dsp::g711::encode(0, noise.add(
						dsp::g711::decode(0, gb[k])));
				}
			h = fnv(h, goa, sizeof(goa));
			h = fnv(h, gob, sizeof(gob));
		}
		dmodem_poll_dte(a);
		dmodem_poll_dte(b);
		if (online < 0) {
			dmodem_status(a, &s1);
			dmodem_status(b, &s2);
			if (s1.link == DMODEM_ONLINE &&
			    s2.link == DMODEM_ONLINE) {
				online = i;
				r.hs_s = (i + 1) / 50.0;
				r.hs_cpu = cpu_now() - t0;
				if (phase_dump) {
					CALLGRIND_DUMP_STATS_AT("handshake");
				}
				r.tx_rate = s1.tx_rate;
				r.rx_rate = s1.rx_rate;
				/* the result codes and the like */
				char junk[256];
				while (dmd::fd_read(sa[1], junk, sizeof(junk)) > 0)
					;
				while (dmd::fd_read(sb[1], junk, sizeof(junk)) > 0)
					;
			}
			continue;
		}
		/* keep 4 kB in flight each way (at 8000 Hz; more on a
		   faster line) */
		long ahead = 4096L * (bc.net == BNET_LINEAR ? bc.rate / 8000 : 1);
		feed(sa[1], &out_a, in_b, ahead, 1);
		feed(sb[1], &out_b, in_a, ahead, 2);
		take(sb[1], &in_b, &h, &bad, 1);
		take(sa[1], &in_a, &h, &bad, 2);
	}
	r.cpu_s = cpu_now() - t0;
	r.line_s = seconds;
	r.rx_a = in_a;
	r.rx_b = in_b;
	r.fp = h;
	r.ok = online >= 0 && in_a > 0 && in_b > 0 && bad == 0;
	if (online < 0)
		r.note = "never online";
	else if (bad)
		r.note = std::to_string(bad) + " bytes wrong";
	else if (!in_a || !in_b)
		r.note = "no data";
	dmodem_destroy(a);
	dmodem_destroy(b);
	dmd::fd_close(sa[0]); dmd::fd_close(sa[1]);
	dmd::fd_close(sb[0]); dmd::fd_close(sb[1]);
	return r;
}

/* run the fax call of case bc: a sender and a receiver back to back,
   for 'seconds' of line time at most (the call can end before);
   return the result */
static BenchResult run_fax(const BenchCase &bc, int seconds)
{
	BenchResult r;
	struct dmodem_fax_config fc = {};
	struct dmodem_fax *snd, *rcv;
	struct dmodem_fax_status ss = {}, rs = {};
	unsigned char ab[FRAME], ba[FRAME], oa[FRAME], ob[FRAME];
	/* (the process id: two runs of a case at the same time) */
	std::string tag = bc.name + "_" + std::to_string((long)bench_pid());
	std::string in = "bench_" + tag + "_in.tif";
	std::string out = "bench_" + tag + "_out.tif";
	uint64_t h = FNV_START;
	int i;
	f64 t0;

	if (!write_test_doc(in, false)) {
		r.note = "cannot write " + in;
		return r;
	}
	memset(ab, 0xff, sizeof(ab));
	memset(ba, 0xff, sizeof(ba));
	fc.law = DMODEM_LAW_ULAW;
	fc.dir = DMODEM_FAX_SEND;
	fc.file = in.c_str();
	fc.ident = "+1 555 0100";
	fc.modems = bc.fax_modems;
	fc.max_bps = bc.fax_bps;
	snd = dmodem_fax_create(&fc);
	/* the receiver offers all (T.30 has no DIS code for V.17 alone at
	   9600 bit/s): the sender's limits choose the modem and rate */
	fc.modems = 0;
	fc.max_bps = 0;
	fc.dir = DMODEM_FAX_RECEIVE;
	fc.file = out.c_str();
	fc.ident = "+1 555 0199";
	rcv = dmodem_fax_create(&fc);
	if (!snd || !rcv) {
		r.note = "cannot make the fax machines";
		return r;
	}

	t0 = cpu_now();
	for (i = 0; i < seconds * 50; i++) {
		f64 c0 = cpu_now();
		dmodem_fax_process_g711(snd, ba, oa, FRAME);
		f64 c1 = cpu_now();
		dmodem_fax_process_g711(rcv, ab, ob, FRAME);
		r.frame(c1 - c0, i);
		r.frame(cpu_now() - c1, i);
		memcpy(ab, oa, sizeof(ab));
		memcpy(ba, ob, sizeof(ba));
		h = fnv(h, oa, sizeof(oa));
		h = fnv(h, ob, sizeof(ob));
		dmodem_fax_status(snd, &ss);
		dmodem_fax_status(rcv, &rs);
		if (ss.done && rs.done)
			break;
	}
	r.cpu_s = cpu_now() - t0;
	r.line_s = i / 50.0;
	r.tx_rate = r.rx_rate = (unsigned)ss.bps;
	r.rx_b = rs.pages;
	r.fp = h;
	r.ok = ss.ok && rs.ok;
	if (!r.ok)
		r.note = std::string("fax: ") + (ss.result ? ss.result : "?");
	dmodem_fax_destroy(snd);
	dmodem_fax_destroy(rcv);
	remove(in.c_str());
	remove(out.c_str());
	return r;
}

/* print the use of the program to stderr */
static void usage(void)
{
	fprintf(stderr, "usage: dmodem_bench [-s seconds] [-r repeats] "
		"[-p] [-M] [-n dBm0] [-S seed] [-l] [case ...]\n");
}

/* parse the arguments, run the cases and print one line for each;
   exit status 1 if a case did not connect or its data was wrong */
int main(int argc, char **argv)
{
	int seconds = 0, repeats = 1;
	bool list = false;
	std::vector<BenchCase> set(std::begin(std_cases), std::end(std_cases));
	std::vector<const char *> names;
	std::vector<const BenchCase *> run;
	f64 cpu_all = 0, line_all = 0;
	bool fail = false;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-s") && i + 1 < argc) {
			seconds = atoi(argv[++i]);
		} else if (!strcmp(argv[i], "-r") && i + 1 < argc) {
			repeats = atoi(argv[++i]);
		} else if (!strcmp(argv[i], "-n") && i + 1 < argc) {
			noise_all = (f32)atof(argv[++i]);
		} else if (!strcmp(argv[i], "-S") && i + 1 < argc) {
			/* (0 would stop xorshift) */
			noise_seed = strtoull(argv[++i], nullptr, 0) |
				     0x100000000ull;
		} else if (!strcmp(argv[i], "-p")) {
			phase_dump = true;
		} else if (!strcmp(argv[i], "-M")) {
			set = matrix_cases();
		} else if (!strcmp(argv[i], "-l")) {
			list = true;
		} else if (argv[i][0] == '-') {
			usage();
			return 2;
		} else {
			names.push_back(argv[i]);
		}
	}
	if (list) {
		for (const BenchCase &bc : set)
			printf("%-14s %3d s  %s\n", bc.name.c_str(), bc.seconds,
			       bc.what.c_str());
		return 0;
	}
	for (const char *nm : names) {
		const BenchCase *f = nullptr;
		for (const BenchCase &bc : set)
			if (bc.name == nm)
				f = &bc;
		if (!f) {
			fprintf(stderr, "no case %s (-l lists them)\n", nm);
			return 2;
		}
		run.push_back(f);
	}
	if (run.empty())
		for (const BenchCase &bc : set)
			run.push_back(&bc);
	if (repeats < 1)
		repeats = 1;

	dmodem_init();
	if (getenv("DMODEM_DEBUG"))
		dmodem_set_debug(atoi(getenv("DMODEM_DEBUG")));
	/* (the vector set on stderr: the table on stdout stays as it
	   was) */
	fprintf(stderr, "dmodem_bench: vector set %s\n", dsp::dsp_kernels_name());
	printf("%-14s %7s %8s %8s %9s %5s %6s %6s %6s %6s %13s %9s %9s  "
	       "%-16s\n", "case", "line_s", "cpu_s", "x_real", "ms_per_s",
	       "hs_s", "hs_ms", "dat_ms", "max_ms", "max_s", "rate", "rx_a",
	       "rx_b", "fingerprint");
	for (const BenchCase *bc : run) {
		BenchResult best;
		int s = seconds > 0 ? seconds : bc->seconds;
		for (int k = 0; k < repeats; k++) {
			BenchResult r = bc->fax ? run_fax(*bc, s) :
				run_data(*bc, s);
			if (k == 0 || r.cpu_s < best.cpu_s)
				best = r;
			if (k > 0 && r.fp != best.fp)
				best.note = "fingerprint changes between runs";
		}
		char rate[32];
		snprintf(rate, sizeof(rate), "%u/%u", best.tx_rate,
			 best.rx_rate);
		/* the handshake's and the data mode's ms of CPU for each
		   second of their line time (data calls only) */
		f64 ds = best.line_s - best.hs_s;
		f64 hs_ms = best.hs_s > 0 ? best.hs_cpu * 1000 / best.hs_s : 0;
		f64 dat_ms = !bc->fax && ds > 0 ?
			(best.cpu_s - best.hs_cpu) * 1000 / ds : 0;
		printf("%-14s %7.1f %8.3f %8.1f %9.2f %5.1f %6.2f %6.2f %6.2f "
		       "%6.1f %13s %9ld %9ld  %016llx%s%s\n",
		       bc->name.c_str(), best.line_s, best.cpu_s,
		       best.cpu_s > 0 ? best.line_s / best.cpu_s : 0,
		       best.line_s > 0 ? best.cpu_s * 1000 / best.line_s : 0,
		       best.hs_s, hs_ms, dat_ms, best.max_cpu * 1000,
		       best.max_s, rate, best.rx_a, best.rx_b,
		       (unsigned long long)best.fp,
		       best.note.empty() ? "" : "  ", best.note.c_str());
		fflush(stdout);
		cpu_all += best.cpu_s;
		line_all += best.line_s;
		fail |= !best.ok;
	}
	printf("%-14s %7.1f %8.3f %8.1f %9.2f\n", "total", line_all, cpu_all,
	       cpu_all > 0 ? line_all / cpu_all : 0,
	       line_all > 0 ? cpu_all * 1000 / line_all : 0);
	return fail;
}
