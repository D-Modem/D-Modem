/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    v92_pf_bench.cpp - the CPU time of the prefilter design of the
 *    V.92 digital modem (V92Up::pf_design(), issue 388), on simulated
 *    lines (v92_pf_line.h).  Each line shows the time of the channel's
 *    fit, of the prefilter and of the whole design (the fastest of the
 *    repeats), the number of parts of the design in parts and the time
 *    of its longest part (the most that one audio frame gets), the
 *    rate, the delay and a fingerprint of the result.
 *    If a change keeps the fingerprint of each line, the change keeps
 *    the result bit-exact.  The last column is the fingerprint of the
 *    CPd alone: what the analogue modem gets.
 *
 *    usage: v92_pf_bench [-r repeats] [-u] [-x count] [line ...]
 *
 *    -r repeats   the runs of each line (default 5)
 *    -u           mu-law (default A-law)
 *    -x count     also count random lines (rand0, rand1 ...): low
 *                 passes of 1200 to 3600 Hz, high passes of 0 to
 *                 400 Hz, noise of 0 to 40 rms.  The same on all
 *                 systems, to compare two versions of the design
 *    line         the names of the lines (default: all)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <chrono>
#include <string>
#include <vector>

#include "v92_pf_line.h"

using namespace dsp;

namespace {

/* the time of f() in ms, the fastest of reps runs; each run on a new
   copy of the state */
template <class F>
f64 best_ms(const V92Up &s, int reps, F f)
{
	f64 best = 1e30;
	auto u = std::make_unique<V92Up>();
	for (int r = 0; r < reps; r++) {
		memcpy(static_cast<void *>(u.get()), &s, sizeof(V92Up));
		auto t0 = std::chrono::steady_clock::now();
		f(*u);
		auto t1 = std::chrono::steady_clock::now();
		f64 ms = std::chrono::duration<f64, std::milli>(
				    t1 - t0).count();
		if (ms < best)
			best = ms;
	}
	return best;
}

} // namespace

/**
 * Run the benchmark: parse the options, then time the design on each
 * line and print one line of results for it.
 *
 * @param argc  the number of arguments
 * @param argv  the options and the names of the lines
 * @return      0, or 2 for a wrong option
 */
int main(int argc, char **argv)
{
	int reps = 5, extra = 0, i;
	s16 alaw = 1;

	for (i = 1; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "-r") && i + 1 < argc)
			reps = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-u"))
			alaw = 0;
		else if (!strcmp(argv[i], "-x") && i + 1 < argc)
			extra = atoi(argv[++i]);
		else {
			fprintf(stderr, "usage: v92_pf_bench [-r repeats] [-u] "
				"[-x count] [line ...]\n");
			return 2;
		}
	}
	printf("%-12s %8s %8s %8s %5s %8s %6s %4s  %-16s  %s\n", "line",
	       "fit_ms", "filt_ms", "all_ms", "parts", "part_ms", "rate", "d",
	       "fingerprint", "cpd");
	/* the lines: the fixed ones, then the random ones */
	std::vector<V92PfLine> lines(std::begin(v92_pf_lines),
				     std::end(v92_pf_lines));
	std::vector<std::string> names(extra);
	u32 st = 388;
	for (int x = 0; x < extra; x++) {
		names[x] = "rand" + std::to_string(x);
		f64 lp = 1200 + 2400 * (v92_pf_rand(&st) / 16777216.0),
		    hp = 400 * (v92_pf_rand(&st) / 16777216.0),
		    nz = 40 * (v92_pf_rand(&st) / 16777216.0);
		lines.push_back({ names[x].c_str(), hp, lp, nz,
				  static_cast<u32>(1000 + x) });
	}
	f64 tot = 0;
	for (const V92PfLine &l : lines) {
		bool want = i >= argc;
		for (int k = i; k < argc; k++)
			want |= !strcmp(argv[k], l.name);
		if (!want)
			continue;
		auto s = v92_pf_make(l, alaw);
		/* the parts of pf_design(), on the state it has before
		   them (pf_filter() after the fit) */
		f64 e2, q2, resid;
		f64 fit = best_ms(*s, reps, [&](V92Up &u) {
			u.ch_fit(&e2, &q2);
		});
		auto f = std::make_unique<V92Up>();
		memcpy(static_cast<void *>(f.get()), s.get(), sizeof(V92Up));
		f->ch_fit(&e2, &q2);
		f64 filt = best_ms(*f, reps, [&](V92Up &u) {
			u.pf_filter(1e-3, &resid);
		});
		f64 all = best_ms(*s, reps, [&](V92Up &u) {
			u.pf_design(-1);
		});
		/* the design in parts: the longest part, each the fastest
		   of the repeats */
		int parts = 0;
		f64 part = 0;
		memcpy(static_cast<void *>(f.get()), s.get(), sizeof(V92Up));
		f->pfj_fix = -1;
		f->pfj = V92_PFJ_FIT;
		while (f->pfj < V92_PFJ_YES) {
			f64 ms = best_ms(*f, reps, [&](V92Up &u) {
				u.pf_part();
			});
			f->pf_part();
			parts++;
			if (ms > part)
				part = ms;
		}
		s->pf_design(-1);
		printf("%-12s %8.2f %8.2f %8.2f %5d %8.2f %6d %4d  %016llx  "
		       "%016llx\n", l.name, fit, filt, all, parts, part,
		       s->pf ? (s->cpd.drn + 17) * 8000 / 6 : 0, s->pf_d,
		       static_cast<unsigned long long>(v92_pf_print(*s)),
		       static_cast<unsigned long long>(v92_pf_fnv(
			       0xcbf29ce484222325ull, &s->cpd,
			       sizeof(s->cpd))));
		tot += all;
	}
	printf("total %.2f ms\n", tot);
	return 0;
}
