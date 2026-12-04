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
 *    usage: dmodem_bench [-s seconds] [-r repeats] [case ...]
 *
 *    -s seconds   the line time of each case (default: the case's own)
 *    -r repeats   run each case this many times, report the fastest
 *    -l           list the cases and stop
 *    case         the names of the cases to run (default: all)
 *
 *    DMODEM_DEBUG=<level>   libdmodem's log
 *
 *    Output: one line for each case, then the total.  The columns are:
 *    the case, the line time, the CPU time, the line time divided by
 *    the CPU time (the "x real time" speed of one call), the CPU time
 *    for each second of line time, the rates, the bytes received each
 *    way and the fingerprint.
 */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#include <windows.h>
#endif

#include <string>
#include <vector>

#include "dmodem.h"
#include "portable.h"
#include "fax_util.h"

#define FRAME 160               /* 20 ms at 8000 Hz */

/* the network between the two modems */
enum BenchNet {
	BNET_LINEAR,    /* 16 bit samples, not changed */
	BNET_G711,      /* G.711 octets, not changed */
};

/* one case of the benchmark */
struct BenchCase {
	const char *name;
	const char *what;               /* a short description */
	const char *init_a;             /* the caller's AT commands */
	const char *init_b;             /* the answerer's AT commands */
	BenchNet net;
	int seconds;                    /* line time */
	bool fax;                       /* a fax call, not a data call */
	int fax_modems;                 /* DMODEM_FAX_V17 ... (fax only) */
};

/* the cases.  For V.92 and V.90 the answerer is the digital modem
   (S117=1) and the caller is the analogue modem (S117=2), on a G.711
   network */
static const BenchCase cases[] = {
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
	  nullptr, nullptr, BNET_G711, 120, true, DMODEM_FAX_V17 },
	{ "fax_v29", "fax: V.29 9600 bit/s, two pages, G.711",
	  nullptr, nullptr, BNET_G711, 120, true, DMODEM_FAX_V29 },
};

/* the result of one case */
struct BenchResult {
	double line_s = 0;              /* line time */
	double cpu_s = 0;               /* CPU time of the thread */
	unsigned tx_rate = 0, rx_rate = 0;
	long rx_a = 0, rx_b = 0;        /* bytes that each side received */
	uint64_t fp = 0;                /* the fingerprint */
	bool ok = false;
	std::string note;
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
static double cpu_now(void)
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
	return (double)clock() / CLOCKS_PER_SEC;
#elif defined(CLOCK_THREAD_CPUTIME_ID)
	struct timespec t;
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
#else
	return (double)clock() / CLOCKS_PER_SEC;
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

/* run the data call of case bc for 'seconds' of line time; return the
   result.  Data starts in the two directions when the two modems are
   online and continues to the end */
static BenchResult run_data(const BenchCase &bc, int seconds)
{
	BenchResult r;
	struct dmodem_config c = {};
	struct dmodem *a, *b;
	int sa[2], sb[2];
	short la[FRAME] = { 0 }, lb[FRAME] = { 0 }, oa[FRAME], ob[FRAME];
	unsigned char ga[FRAME], gb[FRAME], goa[FRAME], gob[FRAME];
	long out_a = 0, out_b = 0, in_a = 0, in_b = 0, bad = 0;
	int frames = seconds * 50, online = -1;
	uint64_t h = FNV_START;
	double t0;

	dmd::stream_pair(sa);
	dmd::stream_pair(sb);
	dmd::set_nonblocking(sa[0]); dmd::set_nonblocking(sa[1]);
	dmd::set_nonblocking(sb[0]); dmd::set_nonblocking(sb[1]);
	c.law = DMODEM_LAW_ULAW;
	c.name = "caller";
	c.dte_fd = sa[0];
	c.init = bc.init_a;
	a = dmodem_create(&c);
	c.name = "answerer";
	c.dte_fd = sb[0];
	c.init = bc.init_b;
	b = dmodem_create(&c);
	memset(ga, 0xff, sizeof(ga));
	memset(gb, 0xff, sizeof(gb));
	dmodem_answer(b);
	dmodem_dial(a, "");

	t0 = cpu_now();
	for (int i = 0; i < frames; i++) {
		struct dmodem_status s1, s2;
		if (bc.net == BNET_LINEAR) {
			dmodem_process(a, lb, oa, FRAME);
			dmodem_process(b, la, ob, FRAME);
			memcpy(la, oa, sizeof(la));
			memcpy(lb, ob, sizeof(lb));
			h = fnv(h, oa, sizeof(oa));
			h = fnv(h, ob, sizeof(ob));
		} else {
			dmodem_process_g711(a, gb, goa, FRAME);
			dmodem_process_g711(b, ga, gob, FRAME);
			memcpy(ga, goa, sizeof(ga));
			memcpy(gb, gob, sizeof(gb));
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
		/* keep 4 kB in flight each way */
		feed(sa[1], &out_a, in_b, 4096, 1);
		feed(sb[1], &out_b, in_a, 4096, 2);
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
	std::string in = std::string("bench_") + bc.name + "_in.tif";
	std::string out = std::string("bench_") + bc.name + "_out.tif";
	uint64_t h = FNV_START;
	int i;
	double t0;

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
	snd = dmodem_fax_create(&fc);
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
		dmodem_fax_process_g711(snd, ba, oa, FRAME);
		dmodem_fax_process_g711(rcv, ab, ob, FRAME);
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
		"[-l] [case ...]\n");
}

/* parse the arguments, run the cases and print one line for each;
   exit status 1 if a case did not connect or its data was wrong */
int main(int argc, char **argv)
{
	int seconds = 0, repeats = 1;
	std::vector<const BenchCase *> run;
	double cpu_all = 0, line_all = 0;
	bool fail = false;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-s") && i + 1 < argc) {
			seconds = atoi(argv[++i]);
		} else if (!strcmp(argv[i], "-r") && i + 1 < argc) {
			repeats = atoi(argv[++i]);
		} else if (!strcmp(argv[i], "-l")) {
			for (const BenchCase &bc : cases)
				printf("%-8s %3d s  %s\n", bc.name, bc.seconds,
				       bc.what);
			return 0;
		} else if (argv[i][0] == '-') {
			usage();
			return 2;
		} else {
			const BenchCase *f = nullptr;
			for (const BenchCase &bc : cases)
				if (!strcmp(bc.name, argv[i]))
					f = &bc;
			if (!f) {
				fprintf(stderr, "no case %s (-l lists them)\n",
					argv[i]);
				return 2;
			}
			run.push_back(f);
		}
	}
	if (run.empty())
		for (const BenchCase &bc : cases)
			run.push_back(&bc);
	if (repeats < 1)
		repeats = 1;

	dmodem_init();
	if (getenv("DMODEM_DEBUG"))
		dmodem_set_debug(atoi(getenv("DMODEM_DEBUG")));
	printf("%-8s %7s %8s %8s %9s %13s %9s %9s  %-16s\n", "case", "line_s",
	       "cpu_s", "x_real", "ms_per_s", "rate", "rx_a", "rx_b",
	       "fingerprint");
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
		printf("%-8s %7.1f %8.3f %8.1f %9.2f %13s %9ld %9ld  "
		       "%016llx%s%s\n", bc->name, best.line_s, best.cpu_s,
		       best.cpu_s > 0 ? best.line_s / best.cpu_s : 0,
		       best.line_s > 0 ? best.cpu_s * 1000 / best.line_s : 0,
		       rate, best.rx_a, best.rx_b,
		       (unsigned long long)best.fp,
		       best.note.empty() ? "" : "  ", best.note.c_str());
		fflush(stdout);
		cpu_all += best.cpu_s;
		line_all += best.line_s;
		fail |= !best.ok;
	}
	printf("%-8s %7.1f %8.3f %8.1f %9.2f\n", "total", line_all, cpu_all,
	       cpu_all > 0 ? line_all / cpu_all : 0,
	       line_all > 0 ? cpu_all * 1000 / line_all : 0);
	return fail;
}
