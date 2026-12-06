/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    varc_wide_test.cpp - V.ARC at wideband rates under the whole modem:
 *    two of libdmodem's modems on a line of 48000 or 96000 Hz (each
 *    direction on a path of its own, a delay, a gain and a little
 *    noise), AT&L1 and AT+MS=VARC, VARCQ or VARCP.  V.8 runs at 8000 Hz
 *    on the line's samples (as BinModem does it on a sound card), then
 *    the V.ARC handshake agrees on the line's rate.  Then bulk data both
 *    ways at once, byte for byte.
 *
 *    Built with VARC_WIDE_BINMODEM (varc_wide_binmodem_test), it has
 *    instead the calls against BinModem: binmodem-pipe (the path in
 *    DMODEM_BINMODEM_PIPE; skipped without it) on a sound card at
 *    48000 Hz, as BinModem steps one (V.8 at 8000 Hz on the card's
 *    samples, then V.ARC at 48000 Hz), each modem calling.
 *    binmodem-pipe links BinModem (GPL-3.0) and is not part of D-Modem.
 *
 *    VARC_DEBUG=<level>   libdmodem's log
 */

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "dmodem.h"
#include "portable.h"

#if defined(VARC_WIDE_BINMODEM) && !defined(_WIN32)
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

/* a DTE: a non-blocking socketpair, fd[0] the modem's end */
struct Dte {
	int fd[2];
	/* the pair */
	Dte()
	{
		if (dmd::stream_pair(fd))
			throw std::runtime_error("socketpair");
		for (int f : fd)
			dmd::set_nonblocking(f);
	}
	/* both ends closed */
	~Dte()
	{
		dmd::fd_close(fd[0]);
		dmd::fd_close(fd[1]);
	}
	Dte(const Dte &) = delete;
	Dte &operator=(const Dte &) = delete;
	/* what the modem wrote */
	std::string read_all()
	{
		std::string s;
		char buf[4096];
		ssize_t n;
		while ((n = dmd::fd_read(fd[1], buf, sizeof(buf))) > 0)
			s.append(buf, static_cast<size_t>(n));
		return s;
	}
	/* as much of s from at as the modem takes: how much */
	size_t write_some(const std::string &s, size_t at)
	{
		if (at >= s.size())
			return 0;
		ssize_t n = dmd::fd_write(fd[1], s.data() + at,
					  std::min<size_t>(s.size() - at, 4096));
		return n > 0 ? static_cast<size_t>(n) : 0;
	}
};

#if !defined(VARC_WIDE_BINMODEM)
/* bulk data that does not compress, side's own */
std::string bulk(size_t n, unsigned side)
{
	std::string s(n, '\0');
	for (size_t k = 0; k < n; k++) {
		unsigned h = static_cast<unsigned>(k) * 2654435761u + side;
		h = ((h >> 16) ^ h) * 0x45d9f3b;
		h = ((h >> 16) ^ h) * 0x45d9f3b;
		s[k] = static_cast<char>((h >> 16) ^ h);
	}
	return s;
}
#endif

/* one end: the modem and its DTE, what the DTE got in command state
   (results) and online (data) */
struct End {
	Dte dte;
	struct dmodem *m = nullptr;
	std::string text;               /* everything it wrote */
	std::string data;               /* since its last CONNECT */
	bool online = false;
	size_t sent = 0;
	int32_t rate;
	/* 2: a stereo card (dmodem_process_frames), the line on both
	   channels, louder on one */
	int channels = 1;
	/* one step of the modem: in, out of the line's samples */
	void process(std::vector<s16> &in, std::vector<s16> &out)
	{
		if (channels == 1) {
			dmodem_process(m, in.data(), out.data(),
				       static_cast<int32_t>(in.size()));
			return;
		}
		std::vector<s16> si(2 * in.size()), so(2 * in.size());
		for (size_t i = 0; i < in.size(); i++) {
			si[2 * i] = static_cast<s16>(in[i] * 3 / 2);
			si[2 * i + 1] = static_cast<s16>(in[i] / 2);
		}
		dmodem_process_frames(m, si.data(), so.data(),
				      static_cast<int32_t>(in.size()), 2);
		for (size_t i = 0; i < in.size(); i++) {
			out[i] = so[2 * i];
			if (so[2 * i] != so[2 * i + 1])
				same = false;
		}
	}
	/* the channels said the same each time */
	bool same = true;
	/* the modem at rate, its first commands init */
	End(const char *name, const char *init, int32_t rate_) : rate(rate_)
	{
		dmodem_config c{};
		c.name = name;
		c.dte_fd = dte.fd[0];
		c.init = init;
		m = dmodem_create_rate(&c, rate_);
	}
	/* (see End()) */
	~End() { dmodem_destroy(m); }
	End(const End &) = delete;
	End &operator=(const End &) = delete;
	/* what the DTE has now: results, and data once online */
	void take()
	{
		dmodem_poll_dte(m);
		std::string s = dte.read_all();
		if (s.empty())
			return;
		text += s;
		if (!online) {
			size_t at = s.find("CONNECT");
			if (at == std::string::npos)
				return;
			size_t e = s.find("\r\n", at);
			online = true;
			data = e == std::string::npos ? std::string() :
				s.substr(e + 2);
			return;
		}
		data += s;
	}
};

/* one direction of the line: a delay, a gain, white noise, and a clock
   ppm parts in a million faster at the receiving end (it reads the
   line through a windowed sinc) */
struct Path {
	std::deque<double> q;
	double gain;
	std::normal_distribution<double> noise;
	double step = 1, at = 0;
	static constexpr int HALF = 24;
	/* delay samples late, gain times, noise of rms sigma (of full
	   scale), the clock ppm faster */
	Path(size_t delay, double gain_, double sigma, double ppm = 0,
	     double ratio = 1) :
		q(delay + (ppm != 0 || ratio != 1 ? 2000 : 0), 0.0),
		gain(gain_), noise(0, sigma * 32768),
		step((1 + ppm * 1e-6) * ratio), at(HALF) {}
	/* the line at time t (in samples of q) */
	double read(double t) const
	{
		long i0 = static_cast<long>(std::floor(t));
		double f = t - static_cast<double>(i0), y = 0;
		for (long k = -HALF + 1; k <= HALF; k++) {
			double x = static_cast<double>(k) - f;
			double sinc = std::fabs(x) < 1e-12 ? 1 :
				std::sin(M_PI * x) / (M_PI * x);
			double r = x / HALF;
			double w = std::fabs(r) >= 1 ? 0 :
				0.42 + 0.5 * std::cos(M_PI * r) +
				0.08 * std::cos(2 * M_PI * r);
			y += q[static_cast<size_t>(i0 + k)] * sinc * w;
		}
		return y;
	}
	/* the receiving end's own echo on one pair of wires: its line
	   (own) back to it on y, late by echo_late samples, through
	   echo taps (none: a wire each way) */
	std::vector<double> echo;
	std::deque<double> eq;
	size_t echo_late = 0;
	/* own's echo added to y */
	void mix(const std::vector<s16> &own, std::vector<s16> &y)
	{
		if (echo.empty())
			return;
		if (eq.empty())
			eq.assign(echo_late + echo.size(), 0.0);
		for (size_t i = 0; i < y.size(); i++) {
			eq.push_back(own[i]);
			eq.pop_front();
			double e = 0;
			for (size_t k = 0; k < echo.size(); k++)
				e += echo[k] * eq[eq.size() - 1 - echo_late - k];
			double v = y[i] + e;
			v = std::max(-32768.0, std::min(32767.0, v));
			y[i] = static_cast<s16>(std::lround(v));
		}
	}
	/* samples carried; from cut_at on (if not 0), nothing arrives */
	size_t carried = 0, cut_at = 0;
	/* x in, y.size() out to y (as many as x at the same rate at each
	   end) */
	void carry(const std::vector<s16> &x, std::vector<s16> &y,
		   std::mt19937 &rng)
	{
		for (s16 v : x)
			q.push_back(v);
		for (size_t i = 0; i < y.size(); i++) {
			double v;
			if (step == 1) {
				v = q.front();
				q.pop_front();
			} else {
				v = read(at);
				at += step;
				while (at > HALF + 1) {
					q.pop_front();
					at -= 1;
				}
			}
			v = v * gain + noise(rng);
			if (cut_at && ++carried > cut_at)
				v = 0;
			if (v > 32767)
				v = 32767;
			if (v < -32768)
				v = -32768;
			y[i] = static_cast<s16>(v);
		}
	}
};

#if !defined(VARC_WIDE_BINMODEM)
/* the two ends at rate for secs of line time (stop() true ends it
   sooner), each step of 1 ms (the DTEs read often: a socketpair holds
   few writes of one character) */
template <class Stop>
double run(End &c, End &a, Path &to_a, Path &to_c, std::mt19937 &rng,
	   double secs, Stop stop)
{
	const size_t cs = static_cast<size_t>(c.rate / 1000),
		as = static_cast<size_t>(a.rate / 1000);
	static thread_local std::vector<s16> c_in, a_in, c_out, a_out;
	c_in.resize(cs, 0);
	a_in.resize(as, 0);
	c_out.resize(cs);
	a_out.resize(as);
	double t = 0;
	while (t < secs) {
		c.process(c_in, c_out);
		a.process(a_in, a_out);
		to_a.carry(c_out, a_in, rng);
		to_c.carry(a_out, c_in, rng);
		to_a.mix(a_out, a_in);
		to_c.mix(c_out, c_in);
		c.take();
		a.take();
		t += 0.001;
		if (stop())
			break;
	}
	return t;
}
#endif

/* the log level from VARC_DEBUG */
void debug()
{
	if (getenv("VARC_DEBUG"))
		dmodem_set_debug(atoi(getenv("VARC_DEBUG")));
}

#if !defined(VARC_WIDE_BINMODEM)
/* the call at rate with +MS=ms: CONNECT both ways, then n bytes each way
   at once, byte for byte; the pump's rate each way at least least
   bit/s */
void call(int32_t rate, const char *ms, size_t n, u32 least,
	  double ppm = 0, bool echo = false, int channels = 1)
{
	dmodem_init();
	debug();
	std::mt19937 rng(7);
	Path to_a(37, 0.5, 1e-4, ppm), to_c(41, 0.5, 1e-4, -ppm);
	if (echo) {
		/* a hybrid: each end hears itself back about as loud as
		   the far end, some milliseconds late */
		to_a.echo = {0.3, -0.15, 0.1, 0.05, -0.03};
		to_a.echo_late = static_cast<size_t>(rate / 100);
		to_c.echo = {0.25, 0.12, -0.08, 0.04};
		to_c.echo_late = static_cast<size_t>(rate * 7 / 1000);
	}
	std::string ci = std::string("ATE0X4&L1+MS=") + ms + "\r";
	std::string ai = std::string("ATE0X4&L1S0=1+MS=") + ms + "\r";
	End c("caller", ci.c_str(), rate), a("answerer", ai.c_str(), rate);
	c.channels = channels;
	ASSERT_TRUE(c.m && a.m);
	ASSERT_EQ(dmodem_dial(c.m, ""), 0);
	run(c, a, to_a, to_c, rng, 40,
	    [&] { return c.online && a.online; });
	ASSERT_TRUE(c.online) << c.text;
	ASSERT_TRUE(a.online) << a.text;
	/* the first call: the caller waited for the answer tone */
	EXPECT_EQ(c.text.find("NO CARRIER"), std::string::npos) << c.text;
	struct dmodem_status st;
	dmodem_status(c.m, &st);
	printf("%s at %d Hz: caller %s", ms, rate, c.text.c_str());
	printf("pump %u/%u bit/s\n", st.tx_rate, st.rx_rate);
	EXPECT_GE(st.tx_rate, least);
	EXPECT_GE(st.rx_rate, least);

	std::string to_answerer = bulk(n, 1), to_caller = bulk(n, 2);
	double t = run(c, a, to_a, to_c, rng, 120, [&] {
		c.sent += c.dte.write_some(to_answerer, c.sent);
		a.sent += a.dte.write_some(to_caller, a.sent);
		return a.data.size() >= n && c.data.size() >= n;
	});
	EXPECT_EQ(a.data.size(), n);
	EXPECT_EQ(c.data.size(), n);
	EXPECT_TRUE(a.data == to_answerer) << "caller to answerer";
	EXPECT_TRUE(c.data == to_caller) << "answerer to caller";
	printf("%zu bytes each way in %.1f s: %.0f bit/s each way\n", n, t,
	       n * 8 / t);
	EXPECT_TRUE(c.same) << "the channels said different things";
}
#endif

#if defined(VARC_WIDE_BINMODEM) && !defined(_WIN32)
/* binmodem-pipe as a child: its line on two pipes (16-bit samples, the
   least significant octet first), its notes to a file */
struct Pipe {
	pid_t pid = -1;
	int to = -1, from = -1;
	/* path with args, its notes to log */
	Pipe(const std::string &path, const std::vector<std::string> &args,
	     const std::string &log)
	{
		int in[2], out[2];
		if (pipe(in) || pipe(out))
			return;
		pid = fork();
		if (pid == 0) {
			dup2(in[0], 0);
			dup2(out[1], 1);
			FILE *f = fopen(log.c_str(), "w");
			if (f)
				dup2(fileno(f), 2);
			close(in[0]);
			close(in[1]);
			close(out[0]);
			close(out[1]);
			std::vector<char *> v;
			v.push_back(const_cast<char *>(path.c_str()));
			for (const std::string &a : args)
				v.push_back(const_cast<char *>(a.c_str()));
			v.push_back(nullptr);
			execv(path.c_str(), v.data());
			_exit(127);
		}
		close(in[0]);
		close(out[1]);
		to = in[1];
		from = out[0];
	}
	/* the child stopped and gone */
	~Pipe()
	{
		if (to >= 0)
			close(to);
		if (from >= 0)
			close(from);
		if (pid > 0) {
			kill(pid, SIGKILL);
			waitpid(pid, nullptr, 0);
		}
	}
	Pipe(const Pipe &) = delete;
	Pipe &operator=(const Pipe &) = delete;
	/* x to its line, as many of its samples to y: false once it has
	   ended */
	bool step(const std::vector<s16> &x, std::vector<s16> &y)
	{
		std::vector<unsigned char> b(2 * x.size());
		for (size_t i = 0; i < x.size(); i++) {
			b[2 * i] = static_cast<unsigned char>(x[i] & 0xFF);
			b[2 * i + 1] = static_cast<unsigned char>(
				(static_cast<u16>(x[i]) >> 8) & 0xFF);
		}
		if (write(to, b.data(), b.size()) !=
		    static_cast<ssize_t>(b.size()))
			return false;
		size_t got = 0;
		while (got < b.size()) {
			ssize_t n = read(from, b.data() + got, b.size() - got);
			if (n <= 0)
				return false;
			got += static_cast<size_t>(n);
		}
		y.resize(x.size());
		for (size_t i = 0; i < y.size(); i++)
			y[i] = static_cast<s16>(b[2 * i] | b[2 * i + 1] << 8);
		return true;
	}
	/* its exit status once it ends by itself in secs, -1 if not */
	int status()
	{
		close(to);
		to = -1;
		int st = 0;
		for (int i = 0; i < 500; i++) {
			if (waitpid(pid, &st, WNOHANG) == pid) {
				pid = -1;
				return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
			}
			usleep(10000);
		}
		return -1;
	}
};

/* D-Modem (calling, or answering) against binmodem-pipe at 48000 Hz,
   +MS=ms: CONNECT, then a text each way; the line runs until
   binmodem-pipe ends by itself (3 s after it received D-Modem's text) */
void binmodem(bool dmodem_calls, const char *ms)
{
	const char *path = getenv("DMODEM_BINMODEM_PIPE");
	if (!path || !*path)
		GTEST_SKIP() << "DMODEM_BINMODEM_PIPE is not set";
	const int32_t rate = 48000;
	/* binmodem-pipe ends by itself: a write to it then fails */
	signal(SIGPIPE, SIG_IGN);
	dmodem_init();
	debug();
	std::string b_text, d_text;
	for (int i = 0; i < 20; i++) {
		b_text += "BinModem to D-Modem over V.ARC at 48 kHz\r\n";
		d_text += "D-Modem to BinModem over V.ARC at 48 kHz\r\n";
	}
	std::string log = std::string("varc_wide_binmodem_") +
		(dmodem_calls ? "call_" : "answer_") + ms + ".log";
	Pipe bm(path, { dmodem_calls ? "--answer" : "--call", "--ms", ms,
			"--rate", "48000", "--linger", "3", "--send", b_text,
			"--send-after", "1", "--expect", d_text,
			"--seconds", "60" }, log);
	ASSERT_GT(bm.pid, 0);
	std::string init = std::string("ATE0X4&L1") +
		(dmodem_calls ? "" : "S0=1") + "+MS=" + ms + "\r";
	End d("dmodem", init.c_str(), rate);
	ASSERT_TRUE(d.m);
	if (dmodem_calls) {
		ASSERT_EQ(dmodem_dial(d.m, ""), 0);
	}
	std::mt19937 rng(7);
	Path to_b(29, 0.5, 1e-4), to_d(31, 0.5, 1e-4);
	const size_t step = static_cast<size_t>(rate / 1000);
	std::vector<s16> d_in(step, 0), d_out(step), b_in(step, 0), b_out;
	bool sent = false, alive = true;
	double t = 0, online_at = -1;
	while (t < 60 && alive) {
		dmodem_process(d.m, d_in.data(), d_out.data(),
			       static_cast<int32_t>(step));
		alive = bm.step(b_in, b_out);
		to_b.carry(d_out, b_in, rng);
		to_d.carry(b_out, d_in, rng);
		d.take();
		t += 0.001;
		if (d.online && online_at < 0)
			online_at = t;
		if (d.online && !sent && t >= online_at + 1) {
			d.dte.write_some(d_text, 0);
			sent = true;
		}
	}
	int st = bm.status();
	printf("D-Modem: %s", d.text.substr(0, 40).c_str());
	printf("\nbinmodem-pipe's notes: %s\n", log.c_str());
	EXPECT_TRUE(d.online) << d.text;
	EXPECT_NE(d.data.find(b_text), std::string::npos)
		<< "BinModem's text did not arrive";
	EXPECT_EQ(st, 0) << "binmodem-pipe did not receive D-Modem's text";
}
#endif

} // namespace

#if defined(VARC_WIDE_BINMODEM)
#if !defined(_WIN32)
/* V.ARC/DMT at 48000 Hz: D-Modem answers */
TEST(VarcWideBinModem, DmtAnswer)
{
	binmodem(false, "VARC");
}

/* V.ARC/DMT at 48000 Hz: D-Modem calls */
TEST(VarcWideBinModem, DmtCall)
{
	binmodem(true, "VARC");
}

/* V.ARC/QAM at 48000 Hz: BinModem asks for the low-density code;
   D-Modem calls */
TEST(VarcWideBinModem, QamCall)
{
	binmodem(true, "VARCQ");
}

/* V.ARC/QAM at 48000 Hz: D-Modem answers */
TEST(VarcWideBinModem, QamAnswer)
{
	binmodem(false, "VARCQ");
}

/* V.ARC/PCM as a waveform at 48000 Hz: D-Modem calls */
TEST(VarcWideBinModem, PcmCall)
{
	binmodem(true, "VARCP");
}

/* V.ARC/PCM as a waveform at 48000 Hz: D-Modem answers */
TEST(VarcWideBinModem, PcmAnswer)
{
	binmodem(false, "VARCP");
}
#endif
#else
/* V.ARC/DMT at 48000 Hz */
TEST(VarcWide, Dmt48000)
{
	call(48000, "VARC", 300000, 200000);
}

/* V.ARC/QAM at 48000 Hz */
TEST(VarcWide, Qam48000)
{
	call(48000, "VARCQ", 300000, 50000);
}

/* V.ARC/PCM as a waveform at 48000 Hz */
TEST(VarcWide, Pcm48000)
{
	call(48000, "VARCP", 300000, 50000);
}

/* V.ARC/DMT at 96000 Hz (a body of 2048 samples) */
TEST(VarcWide, Dmt96000)
{
	call(96000, "VARC", 600000, 400000);
}

/* two sound cards 50 parts in a million apart (+50 one way, -50 the
   other), 2 MB each way: V.ARC/DMT, V.ARC/QAM, V.ARC/PCM */
TEST(VarcWide, Dmt48000Clock)
{
	call(48000, "VARC", 2000000, 200000, 50);
}

/* (see Dmt48000Clock) */
TEST(VarcWide, Qam48000Clock)
{
	call(48000, "VARCQ", 2000000, 50000, 50);
}

/* (see Dmt48000Clock) */
TEST(VarcWide, Pcm48000Clock)
{
	call(48000, "VARCP", 2000000, 50000, 50);
}

/* the caller on a stereo card: it hears the mean of its two channels
   and says the same on both */
TEST(VarcWide, Dmt48000Stereo)
{
	call(48000, "VARC", 300000, 200000, 0, false, 2);
}

/* V.ARC/DMT on one pair of wires: each end hears its own echo about as
   loud as the far end; each cancels it after its turn alone (4.8) */
TEST(VarcWide, Dmt48000Echo)
{
	call(48000, "VARC", 2000000, 150000, 0, true);
}

/* (see Dmt48000Echo) */
TEST(VarcWide, Qam48000Echo)
{
	call(48000, "VARCQ", 2000000, 100000, 0, true);
}

/* (see Dmt48000Echo) */
TEST(VarcWide, Pcm48000Echo)
{
	call(48000, "VARCP", 2000000, 100000, 0, true);
}

/* the log lines of the modems */
std::string g_log;

/* a log line to g_log */
void to_log(const char *line)
{
	g_log += line;
}

/* one pair of wires, the answerer's line to the caller cut in the
   turns: no table either way; each end says AGAIN after 25 s of it
   (4.8) */
TEST(VarcWide, UnloadedAgain)
{
	dmodem_init();
	g_log.clear();
	dmodem_set_log(to_log);
	dmodem_set_debug(3);
	std::mt19937 rng(7);
	const int32_t rate = 48000;
	Path to_a(37, 0.5, 1e-4), to_c(41, 0.5, 1e-4);
	to_c.cut_at = static_cast<size_t>(12 * rate);
	End c("caller", "ATE0X4&L1+MS=VARC\r", rate),
		a("answerer", "ATE0X4&L1S0=1+MS=VARC\r", rate);
	ASSERT_TRUE(c.m && a.m);
	ASSERT_EQ(dmodem_dial(c.m, ""), 0);
	run(c, a, to_a, to_c, rng, 90, [&] {
		return g_log.find("AGAIN said (no tables agreed)") !=
			std::string::npos;
	});
	dmodem_set_log(nullptr);
	dmodem_set_debug(0);
	if (getenv("VARC_DEBUG"))
		fputs(g_log.c_str(), stderr);
	EXPECT_NE(g_log.find("the turns"), std::string::npos);
	EXPECT_NE(g_log.find("AGAIN said (no tables agreed)"),
		  std::string::npos);
}

/* +VARC=8000,50,4 at the caller: what it hears is at 8000 baud, 4 bits
   a symbol, half of each codeword data; the other way is the line's
   choice (4.4) */
TEST(VarcWide, AskedByHand)
{
	dmodem_init();
	g_log.clear();
	dmodem_set_log(to_log);
	dmodem_set_debug(3);
	std::mt19937 rng(7);
	const int32_t rate = 48000;
	Path to_a(37, 0.5, 1e-4), to_c(41, 0.5, 1e-4);
	End c("caller", "ATE0X4&L1+MS=VARCQ+VARC=8000,50,4\r", rate),
		a("answerer", "ATE0X4&L1S0=1+MS=VARCQ\r", rate);
	ASSERT_TRUE(c.m && a.m);
	ASSERT_EQ(dmodem_dial(c.m, ""), 0);
	run(c, a, to_a, to_c, rng, 40,
	    [&] { return c.online && a.online; });
	const size_t n = 40000;
	std::string to_answerer = bulk(n, 1), to_caller = bulk(n, 2);
	run(c, a, to_a, to_c, rng, 60, [&] {
		c.sent += c.dte.write_some(to_answerer, c.sent);
		a.sent += a.dte.write_some(to_caller, a.sent);
		return a.data.size() >= n && c.data.size() >= n;
	});
	dmodem_set_log(nullptr);
	dmodem_set_debug(0);
	if (getenv("VARC_DEBUG"))
		fputs(g_log.c_str(), stderr);
	ASSERT_TRUE(c.online) << c.text;
	EXPECT_TRUE(a.data == to_answerer);
	EXPECT_TRUE(c.data == to_caller);
	/* the caller hears 8000 baud, the answerer sends it */
	EXPECT_NE(g_log.find("bauds asked for: 16000 out, 8000 in"),
		  std::string::npos);
	EXPECT_NE(g_log.find("bauds asked for: 8000 out, 16000 in"),
		  std::string::npos);
	/* 16 points, a code of about one half */
	EXPECT_NE(g_log.find("1 entries, first 4,"), std::string::npos);
	struct dmodem_status st;
	dmodem_status(c.m, &st);
	printf("pump %u/%u bit/s\n", st.tx_rate, st.rx_rate);
	EXPECT_GT(st.rx_rate, 12000u);
	EXPECT_LT(st.rx_rate, 17000u);
}

/* the caller's card at 96000 Hz, the answerer's at 48000 Hz: each
   direction runs at 48000 Hz, the caller's samples each two of its
   line's (4.5, rules 1 and 2); ms the mode */
void two_rates(const char *ms, u32 least)
{
	dmodem_init();
	g_log.clear();
	dmodem_set_log(to_log);
	dmodem_set_debug(3);
	std::mt19937 rng(7);
	Path to_a(37, 0.5, 1e-4, 0, 2.0), to_c(41, 0.5, 1e-4, 0, 0.5);
	std::string ci = std::string("ATE0X4&L1+MS=") + ms + "\r";
	std::string ai = std::string("ATE0X4&L1S0=1+MS=") + ms + "\r";
	End c("caller", ci.c_str(), 96000), a("answerer", ai.c_str(), 48000);
	ASSERT_TRUE(c.m && a.m);
	ASSERT_EQ(dmodem_dial(c.m, ""), 0);
	run(c, a, to_a, to_c, rng, 40, [&] { return c.online && a.online; });
	const size_t n = 300000;
	std::string to_answerer = bulk(n, 1), to_caller = bulk(n, 2);
	double t = run(c, a, to_a, to_c, rng, 60, [&] {
		c.sent += c.dte.write_some(to_answerer, c.sent);
		a.sent += a.dte.write_some(to_caller, a.sent);
		return a.data.size() >= n && c.data.size() >= n;
	});
	dmodem_set_log(nullptr);
	dmodem_set_debug(0);
	if (getenv("VARC_DEBUG"))
		fputs(g_log.c_str(), stderr);
	ASSERT_TRUE(c.online) << c.text;
	ASSERT_TRUE(a.online) << a.text;
	EXPECT_NE(g_log.find("48000 Hz out, 48000 Hz back"),
		  std::string::npos);
	EXPECT_TRUE(a.data == to_answerer) << "caller to answerer";
	EXPECT_TRUE(c.data == to_caller) << "answerer to caller";
	struct dmodem_status st;
	dmodem_status(c.m, &st);
	printf("%s: pump %u/%u bit/s; %zu bytes each way in %.1f s\n", ms,
	       st.tx_rate, st.rx_rate, n, t);
	EXPECT_GE(st.tx_rate, least);
	EXPECT_GE(st.rx_rate, least);
}

/* (see two_rates()) */
TEST(VarcWide, Dmt96000To48000)
{
	two_rates("VARC", 150000);
}

/* (see two_rates()) */
TEST(VarcWide, Qam96000To48000)
{
	two_rates("VARCQ", 100000);
}
#endif
