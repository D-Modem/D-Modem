/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    interop_call.cpp - calls between two modem processes in real time
 *                       (see interop_call.h)
 *
 */

#include "interop_call.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <regex.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <regex>
#include <string>
#include <thread>
#include <vector>

extern char **environ;

namespace interop {

namespace {

using Clock = std::chrono::steady_clock;

/* seconds on the steady clock */
double now()
{
	return std::chrono::duration<double>(Clock::now().time_since_epoch())
		.count();
}

/* sleeps s seconds (none if s <= 0) */
void sleep_s(double s)
{
	if (s > 0)
		std::this_thread::sleep_for(std::chrono::duration<double>(s));
}

/* a call's time, for what it does when (STREAM, MIDCALL, the pauses)
   and how long it waits for the modems: with them unpaced (no
   MODEM_REALTIME) they keep time by the line's samples, faster or slower
   than the wall clock as the machine goes, and so does this, by
   netsim's NET_CLOCK_FD (a data call with NET) or by the driver's own
   relay of the line (a fax call, or a data call without NET); while the line stands still for more than a
   second (a modem gone, or not yet started), the wall clock's on top,
   so that the waits still end; with the modems paced (or no line), the
   wall clock's */
class CallClock {
	int fd_ = -1;
	long long *line_ = nullptr;     /* the line's microseconds */
	long long own_ = 0;             /* (own_line()'s) */
	double start_ = now();
	/* the line's last value, when it came, and the wall clock's time
	   added for the line's stops so far */
	mutable long long last_ = -1;
	mutable double moved_ = start_, stopped_ = 0;
	static constexpr double GRACE = 1;      /* s the line may stand */

public:
	CallClock() = default;
	CallClock(const CallClock &) = delete;
	CallClock &operator=(const CallClock &) = delete;
	/* the line's clock unmapped (unless it is own_) and its memfd closed */
	~CallClock()
	{
		if (line_ && line_ != &own_)
			munmap(line_, sizeof(*line_));
		if (fd_ >= 0)
			close(fd_);
	}

	/* the memfd for netsim's NET_CLOCK_FD, made; false if it cannot be
	   (the wall clock's time then) */
	bool open_line()
	{
		fd_ = memfd_create("line_clock", MFD_CLOEXEC);
		if (fd_ < 0 || ftruncate(fd_, sizeof(*line_)) < 0)
			return false;
		void *m = mmap(nullptr, sizeof(*line_), PROT_READ | PROT_WRITE,
			       MAP_SHARED, fd_, 0);
		if (m == MAP_FAILED)
			return false;
		line_ = (long long *)m;
		return true;
	}
	/* the line's microseconds for the caller to set (atomically), as
	   its relay of the line passes the samples on */
	long long *own_line() { return line_ = &own_; }
	/* netsim's NET_CLOCK_FD (-1: none) */
	int fd() const { return line_ && line_ != &own_ ? fd_ : -1; }
	/* whether the line keeps the time */
	bool line() const { return line_ != nullptr; }
	/* whether the line keeps the time and has run for 0.25 s (the two
	   modems have read it by then) */
	bool line_runs() const
	{
		return line_ &&
		       __atomic_load_n(line_, __ATOMIC_RELAXED) >= 250000;
	}
	/* seconds since the call's start */
	double operator()() const
	{
		double w = now();
		if (!line_)
			return w - start_;
		long long l = __atomic_load_n(line_, __ATOMIC_RELAXED);
		if (l != last_) {
			/* the line moves (again): its stop beyond the grace
			   counted for good */
			if (w - moved_ > GRACE)
				stopped_ += w - moved_ - GRACE;
			last_ = l;
			moved_ = w;
		}
		return l * 1e-6 + stopped_ +
			(w - moved_ > GRACE ? w - moved_ - GRACE : 0);
	}
};

/* the environment's name, def if unset */
std::string env(const char *name, const std::string &def = "")
{
	const char *v = getenv(name);
	return v ? v : def;
}

/* The variables of ENV_A (or ENV_B) for one modem alone: its value
   split at the spaces, each one NAME=value (they go ahead of the
   environment, so they override it for that modem) */
std::vector<std::string> modem_env(const char *name)
{
	std::vector<std::string> v;
	std::string s = env(name), w;
	for (char c : s + " ") {
		if (c == ' ') {
			if (!w.empty())
				v.push_back(w);
			w.clear();
		} else {
			w += c;
		}
	}
	return v;
}

/* in a child: SIGKILL when the driver (parent) dies, so that the modems
   and netsim don't run on without it */
void die_with(pid_t parent)
{
	prctl(PR_SET_PDEATHSIG, SIGKILL);
	if (getppid() != parent)
		_exit(1);
}

/* s in pieces at each sep (empty pieces kept) */
std::vector<std::string> split(const std::string &s, char sep)
{
	std::vector<std::string> out;
	size_t i = 0;
	for (;;) {
		size_t j = s.find(sep, i);
		out.push_back(s.substr(i, j - i));
		if (j == std::string::npos)
			return out;
		i = j + 1;
	}
}

/* the ';' separated AT commands of s, the empty ones left out */
std::vector<std::string> commands(const std::string &s)
{
	std::vector<std::string> out;
	for (auto &c : split(s, ';'))
		if (!c.empty())
			out.push_back(c);
	return out;
}

/* printable, as Python prints bytes */
std::string show(const std::string &s)
{
	std::string out = "b'";
	for (unsigned char c : s) {
		char t[8];
		if (c == '\r')
			out += "\\r";
		else if (c == '\n')
			out += "\\n";
		else if (c == '\\' || c == '\'')
			out += std::string("\\") + (char)c;
		else if (c < 32 || c > 126) {
			snprintf(t, sizeof(t), "\\x%02x", c);
			out += t;
		} else
			out += (char)c;
	}
	return out + "'";
}

/* printf, flushed at once */
void say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	fflush(stdout);
}

/* the end of a call: done(ok) in the drivers */
struct Done {
	bool ok;
};

/* dir and each directory above it made (those there already are fine) */
void make_dirs(const std::string &dir)
{
	std::string p;
	for (auto &part : split(dir, '/')) {
		p += part + "/";
		mkdir(p.c_str(), 0777);
	}
}

/* fd's FD_CLOEXEC on or off */
void cloexec(int fd, bool on)
{
	int f = fcntl(fd, F_GETFD);
	fcntl(fd, F_SETFD, on ? f | FD_CLOEXEC : f & ~FD_CLOEXEC);
}

struct Pipe {
	int r = -1, w = -1;
	/* both ends close on exec; -1 if pipe2 fails */
	Pipe()
	{
		int p[2];
		if (pipe2(p, O_CLOEXEC) == 0) {
			r = p[0];
			w = p[1];
		}
	}
};

/* a modem process: line audio on fds 3 and 4, its pty, its output in a
   log file */
struct Modem {
	pid_t pid = -1;
	int out = -1;           /* its stdout and stderr */
	std::string pty;
	std::thread logger;
	int nice_inc = 0;       /* run it that much nicer (unpaced: the paced
				   calls next to it first) */
	int hook_fd = -1;       /* NET_RING: its fd 5 (MODEM_HOOK_FD), the
				   hook's changes to netsim */
	std::string country;    /* COUNTRY_A, COUNTRY_B: --country=<it> */

	/* killed if still there */
	~Modem() { stop(true); }

	/* exe --debug=<debug> with rfd as its fd 3, wfd as fd 4, MODEM_NAME and
	   extra_env ahead of our environment; its pty from its "created" line
	   (60 s at most), its output from then on into log_path by a thread;
	   false if it has no pty */
	bool start(const std::string &exe, const std::string &name, int rfd,
		   int wfd, const std::string &debug,
		   const std::vector<std::string> &extra_env,
		   const std::string &log_path)
	{
		/* ours first: getenv takes the first */
		std::vector<std::string> envs = { "MODEM_NAME=" + name };
		if (hook_fd >= 0)
			envs.push_back("MODEM_HOOK_FD=5");
		for (auto &e : extra_env)
			envs.push_back(e);
		for (char **e = environ; *e; e++)
			envs.push_back(*e);
		std::vector<char *> envp, argv;
		for (auto &e : envs)
			envp.push_back((char *)e.c_str());
		envp.push_back(nullptr);
		std::string dbg = "--debug=" + debug;
		std::string cty = "--country=" + country;
		argv.push_back((char *)exe.c_str());
		argv.push_back((char *)dbg.c_str());
		if (!country.empty())
			argv.push_back((char *)cty.c_str());
		argv.push_back(nullptr);
		Pipe o;
		pid_t parent = getpid();
		pid = fork();
		if (pid == 0) {
			die_with(parent);
			if (nice_inc)
				setpriority(PRIO_PROCESS, 0, nice_inc);
			int a = fcntl(rfd, F_DUPFD, 10);
			int b = fcntl(wfd, F_DUPFD, 10);
			int h = hook_fd >= 0 ? fcntl(hook_fd, F_DUPFD, 10) : -1;
			dup2(o.w, 1);
			dup2(o.w, 2);
			dup2(a, 3);
			dup2(b, 4);
			if (h >= 0)
				dup2(h, 5);
			execve(exe.c_str(), argv.data(), envp.data());
			_exit(127);
		}
		close(o.w);
		out = o.r;
		if (pid < 0)
			return false;
		/* "created <name>: <pty>", within 60 s (the HSF modem takes
		   a few seconds of the processor to start, and runs nicer
		   than the calls in real time next to it) */
		std::string line;
		double end = now() + 60;
		static const std::regex created("created (\\S+): (\\S+)");
		while (now() < end) {
			struct pollfd p = { out, POLLIN, 0 };
			if (poll(&p, 1, 100) <= 0)
				continue;
			char c;
			if (read(out, &c, 1) != 1)
				break;
			if (c != '\n') {
				line += c;
				continue;
			}
			std::smatch m;
			if (std::regex_search(line, m, created)) {
				pty = m[2];
				break;
			}
			line.clear();
		}
		FILE *lf = fopen(log_path.c_str(), "wbe");
		int fd = out;
		logger = std::thread([fd, lf] {
			char b[4096];
			ssize_t n;
			while ((n = read(fd, b, sizeof(b))) > 0)
				if (lf) {
					fwrite(b, 1, n, lf);
					fflush(lf);
				}
			if (lf)
				fclose(lf);
		});
		return !pty.empty();
	}

	/* kill it (SIGKILL), or terminate it and give it 2 s */
	void stop(bool hard)
	{
		if (pid > 0) {
			pid_t r = 0;
			if (!hard) {
				kill(pid, SIGTERM);
				double end = now() + 2;
				while (now() < end &&
				       (r = waitpid(pid, nullptr, WNOHANG)) == 0)
					sleep_s(0.02);
			}
			/* (once reaped, the pid may be another process's) */
			if (r != pid) {
				kill(pid, SIGKILL);
				waitpid(pid, nullptr, 0);
			}
			pid = -1;
		}
		if (logger.joinable())
			logger.join();
		if (out >= 0)
			close(out);
		out = -1;
	}
};

/* the modem's pty, raw (the DTE's end); -1 if it cannot be opened */
int open_pty(const std::string &path)
{
	int fd = open(path.c_str(), O_RDWR | O_NOCTTY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	struct termios t;
	if (tcgetattr(fd, &t) == 0) {
		cfmakeraw(&t);
		tcsetattr(fd, TCSAFLUSH, &t);
	}
	return fd;
}

/* s to fd, all of it unless a write fails */
void write_all(int fd, const std::string &s)
{
	size_t i = 0;
	while (i < s.size()) {
		ssize_t n = write(fd, s.data() + i, s.size() - i);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return;
		i += n;
	}
}

/* the DTE side of the two modems: what each has said so far */
struct Dte {
	int fd[2] = { -1, -1 };
	std::string buf[2];
	double slice;           /* the longest poll */
	const CallClock *clock = nullptr;       /* the time it counts in
						   (else the wall clock's) */
	/* where we are, for a relay of the line that holds it while we
	   have not answered what a modem said (hold()): polling (in
	   poll()), writing to a modem, or deciding (anything else: what to
	   answer, or a wait that is not a poll); gate: the relay asks
	   hold() at all */
	enum { POLLING, DECIDING, WRITING };
	std::atomic<int> state{DECIDING};
	std::atomic<bool> gate{false};

	/* polls of slice seconds at most; the fds set by the caller */
	explicit Dte(double slice) : slice(slice) {}
	/* the ptys closed */
	~Dte()
	{
		for (int f : fd)
			if (f >= 0)
				close(f);
	}

	/* one poll of both ptys, t seconds at most; what came onto buf[] */
	void pump_once(double t)
	{
		struct pollfd p[2] = { { fd[0], POLLIN, 0 },
				       { fd[1], POLLIN, 0 } };
		state = POLLING;
		int r = poll(p, 2, (int)(t * 1000));
		state = DECIDING;
		if (r <= 0)
			return;
		for (int k = 0; k < 2; k++)
			if (p[k].revents & POLLIN) {
				char b[4096];
				ssize_t n = read(fd[k], b, sizeof(b));
				if (n > 0)
					buf[k].append(b, n);
			} else if (p[k].revents & (POLLHUP | POLLERR))
				/* the modem has gone: do not spin */
				sleep_s(0.01);
	}

	/* the time pump() and the waits count in: clock's, else the wall
	   clock's */
	double t() const { return clock ? (*clock)() : now(); }

	/* reads for t seconds (one poll at least) */
	void pump(double t)
	{
		double end = this->t() + t;
		do
			pump_once(std::min(slice,
					   std::max(0.0, end - this->t())));
		while (this->t() < end);
	}

	/* s to modem k (the line runs meanwhile: a page waits for the
	   modem to send it) */
	void send(int k, const std::string &s)
	{
		state = WRITING;
		write_all(fd[k], s);
		state = DECIDING;
	}
	/* the command s (and CR) to modem k */
	void cmd(int k, const std::string &s) { send(k, s + "\r"); }

	/* (a relay's question) whether the line waits for us: we decide
	   what to answer, or a modem's output waits to be read */
	bool hold() const
	{
		if (!gate)
			return false;
		int st = state;
		if (st == WRITING)
			return false;
		if (st == DECIDING)
			return true;
		struct pollfd p[2] = { { fd[0], POLLIN, 0 },
				       { fd[1], POLLIN, 0 } };
		return poll(p, 2, 0) > 0 &&
		       ((p[0].revents | p[1].revents) & POLLIN);
	}

	/* reads until modem k's output from mark on has pat, t seconds at
	   most; whether it came */
	bool wait_from(int k, const std::regex &pat, size_t mark, double t)
	{
		double end = this->t() + t;
		while (this->t() < end) {
			pump(slice);
			if (mark < buf[k].size() &&
			    std::regex_search(buf[k].begin() + mark,
					      buf[k].end(), pat))
				return true;
		}
		return false;
	}

	/* the same from the start of its buffer */
	bool wait(int k, const std::regex &pat, double t)
	{
		return wait_from(k, pat, 0, t);
	}
};

const char *const NAME[2] = { "modemA", "modemB" };

/* EXPECT_A, EXPECT_B, REJECT_B, EXPECT_MIDCALL_A (_B): POSIX extended,
   in which '.' takes newlines ((?s) is Python's way of saying so); text
   has pat */
static bool text_has(std::string text, std::string pat)
{
	if (pat.compare(0, 4, "(?s)") == 0)
		pat.erase(0, 4);
	std::replace(text.begin(), text.end(), '\0', ' ');
	regex_t re;
	if (regcomp(&re, pat.c_str(), REG_EXTENDED | REG_NOSUB) != 0) {
		say("bad regex %s\n", pat.c_str());
		return false;
	}
	bool ok = regexec(&re, text.c_str(), 0, nullptr, 0) == 0;
	regfree(&re);
	return ok;
}

/* (see text_has()) the file at path has pat */
bool log_has(const std::string &path, std::string pat)
{
	FILE *f = fopen(path.c_str(), "rbe");
	if (!f)
		return false;
	std::string text;
	char b[65536];
	size_t n;
	while ((n = fread(b, 1, sizeof(b), f)) > 0)
		text.append(b, n);
	fclose(f);
	return text_has(text, pat);
}

/* BULK: text, binary octets, long repeats and noise in turn (what a
   compressor has to get right: its dictionary filling up, 8 bit
   characters, string extensions, and the Agere modem's switch to
   transparent mode on what does not compress); no XON/XOFF */
std::string bulk(size_t n, unsigned seed)
{
	static const char *const words[] = { "modem", "line", "the", "of",
		"compression", "V.44", "dictionary", "history", "string",
		"codeword", "data" };
	unsigned long long x = seed * 0x9E3779B97F4A7C15ull + 1;
	/* 0 .. m - 1 (Knuth's MMIX LCG, its high bits) */
	auto rnd = [&x](unsigned m) {
		x = x * 6364136223846793005ull + 1442695040888963407ull;
		return (unsigned)((x >> 33) % m);
	};
	std::string out;
	while (out.size() < n) {
		switch (out.size() / 2048 % 4) {
		case 0:
			for (int i = 0; i < 300; i++) {
				if (i)
					out += ' ';
				out += words[rnd(11)];
			}
			out += "\r\n";
			break;
		case 1:
			for (int i = 0; i < 1024; i++)
				out += (char)(128 + rnd(128));
			break;
		case 2: {
			std::string s;
			for (int i = 0; i < 16; i++)
				s += "abc"[rnd(3)];
			for (int i = 0; i < 64; i++)
				out += s;
			break;
		}
		default:
			for (int i = 0; i < 2048; i++)
				out += (char)rnd(256);
		}
	}
	/* no XON (0x11) or XOFF (0x13): the modems' flow control */
	out.erase(std::remove_if(out.begin(), out.end(), [](char c) {
		return c == 0x11 || c == 0x13; }), out.end());
	out.resize(std::min(out.size(), n));
	return out;
}

/*
 *    V.80 Synchronous Access Mode (V80=1)
 */

/* the in-band codes (Table 9/V.80) the exchange uses */
enum : unsigned char {
	V80_EM = 0x19, V80_MARK = 0xb0, V80_FLAG = 0xb1, V80_ERR = 0xb2,
	V80_BNUM = 0xb8, V80_UNUM = 0xb9, V80_RATE = 0xbe,
};

/* f for a V.80 DCE: EM, 99h, DC1 and DC3 shielded (T1 to T4) */
std::string v80_shield(const std::string &f)
{
	std::string s;
	for (char c : f) {
		unsigned char u = (unsigned char)c;
		int t = u == 0x19 ? 0x5c : u == 0x99 ? 0x76 : u == 0x11 ? 0xa0 :
			u == 0x13 ? 0xa1 : -1;
		if (t < 0) {
			s += c;
		} else {
			s += (char)V80_EM;
			s += (char)t;
		}
	}
	return s;
}

/* what a V.80 DCE gave its DTE: the frames it ended with <EM><flag>
   (good) and with <EM><err> (bad; empty ones, a hunt's flag, left out),
   and the other indications as text ("<b4>", "<be 2c 2c>").  An EM
   followed by an EM is dropped and counted (stray): the Agere modem
   strips a checked FCS by the octets of its shielded output, and of an
   FCS octet it shields (19h, 99h) leaves the EM */
struct V80In {
	std::vector<std::string> good, bad;
	std::string rest;       /* the octets after the last frame (all
				   of them, transparent) */
	std::string other;
	int stray = 0;          /* EMs followed by another EM, dropped */
};

/* (see V80In) from the octets in */
V80In v80_parse(const std::string &in)
{
	/* the shielding codes T1 to T20: the octets they stand for */
	static const unsigned char set[4] = { 0x19, 0x99, 0x11, 0x13 };
	V80In r;
	std::string frame;
	for (size_t i = 0; i < in.size(); i++) {
		unsigned char c = (unsigned char)in[i];
		if ((c != 0x19 && c != 0x99) || i + 1 == in.size()) {
			frame += (char)c;
			continue;
		}
		unsigned char code = (unsigned char)in[i + 1];
		if (code == 0x19 || code == 0x99) {
			r.stray++;
			continue;
		}
		i++;
		static const unsigned char one[4] = { 0x5c, 0x76, 0xa0, 0xa1 },
			two[4] = { 0x5d, 0x77, 0xa2, 0xa3 };
		bool shield = false;
		for (int k = 0; k < 4; k++) {
			if (code == one[k]) {
				frame += (char)set[k];
				shield = true;
			} else if (code == two[k]) {
				frame += std::string(2, (char)set[k]);
				shield = true;
			}
		}
		if (code >= 0xa4 && code <= 0xaf) {
			int k = code - 0xa4, a = k / 3, b = k % 3;
			if (b >= a)
				b++;
			frame += (char)set[a];
			frame += (char)set[b];
			shield = true;
		}
		if (shield)
			continue;
		if (code == V80_FLAG || code == V80_ERR) {
			if (!frame.empty())
				(code == V80_FLAG ? r.good : r.bad).push_back(frame);
			frame.clear();
			continue;
		}
		char t[32];
		int par = code == V80_BNUM || code == V80_UNUM ||
			code == V80_RATE ? 2 : 0;
		int n = snprintf(t, sizeof(t), "<%02x", code);
		for (int k = 0; k < par && i + 1 < in.size(); k++)
			n += snprintf(t + n, sizeof(t) - n, " %02x",
				      (unsigned char)in[++i]);
		snprintf(t + n, sizeof(t) - n, ">");
		/* (<bnum>s, which come every report period: once) */
		if (code != V80_BNUM || r.other.find("<b8") == std::string::npos)
			r.other += t;
	}
	r.rest = frame;
	return r;
}

/* V80=2: the transparent sub-mode with the receivers hunting for the
   SYN (the AT commands' +ESA=1 or 2; V80_SYN=<hex> its <syn1>, or
   <syn1> <syn2>: 16, or 1696 for 16h then 96h).  Each DCE idles with
   the SYN, which the other's receiver finds; then each DTE sends 3000
   octets, which the other's must get whole, with only the SYN idle
   before them from the CONNECT on, the SYN first (in its order: no
   octet of it off its alignment).
   V80_HUNT=1: then A's DTE sends <EM><hunt>, and B's 1000 more octets,
   which A's must get the same way.  V80_PAIR_LOST=A (B): that side's
   DCE loses the first of two octets in a row it shields (the Agere and
   Broadcom modems): the octets for it have no such pair.
   V80_IDLE_FIRST=A (B): that DTE's octets may begin anywhere in the SYN
   idle (the Agere modem calling, with <syn1> <syn2>: <syn2> first).
   rate: the slower direction's */
bool v80_transparent(Dte &dte, long rate)
{
	std::string syn;
	std::string hex = env("V80_SYN", "16");
	for (size_t i = 0; i + 1 < hex.size(); i += 2)
		syn += (char)strtol(hex.substr(i, 2).c_str(), nullptr, 16);
	dte.pump(1.5);
	/* from after the CONNECT line */
	for (int k = 0; k < 2; k++) {
		size_t c = dte.buf[k].find("CONNECT");
		size_t e = c == std::string::npos ? c :
			dte.buf[k].find("\r\n", c);
		if (e != std::string::npos)
			dte.buf[k].erase(0, e + 2);
	}
	std::string block[2];
	auto shielded = [](char c) {
		unsigned char u = (unsigned char)c;
		return u == 0x19 || u == 0x99 || u == 0x11 || u == 0x13;
	};
	for (int k = 0; k < 2; k++) {
		unsigned x = 4242 + 999 * k;
		bool no_pair = env("V80_PAIR_LOST") == std::string(1, "BA"[k]);
		for (int j = 0; j < 3000; j++) {
			x = x * 1103515245 + 12345;
			char c = (char)(j < 256 ? j : (x >> 16) & 0xff);
			if (no_pair && j && shielded(c) && shielded(block[k][j - 1]))
				c = (char)(c ^ 0x40);
			block[k] += c;
		}
		dte.send(k, v80_shield(block[k]));
	}
	auto got = [&](int k, const std::string &want, size_t from) {
		return v80_parse(dte.buf[k].substr(from)).rest.find(want) !=
			std::string::npos;
	};
	double end = dte.t() + 20 + 15.0 * 3000 / rate;
	while (dte.t() < end && !(got(0, block[1], 0) && got(1, block[0], 0)))
		dte.pump(0.2);
	/* the octets from where the DTE's buffer starts: the SYN idle,
	   octet by octet in its order, then want */
	auto check = [&](int k, const std::string &want, size_t from) {
		V80In in = v80_parse(dte.buf[k].substr(from));
		size_t at = in.rest.find(want);
		size_t idle = 0;
		if (at != std::string::npos && at > 0) {
			size_t p = syn.find(in.rest[0]);
			while (p != std::string::npos && idle < at &&
			       in.rest[idle] == syn[p]) {
				idle++;
				p = (p + 1) % syn.size();
			}
		}
		say("%c: %zu octets, %s first; the data %s%s, %zu SYN octets "
		    "before it; %s\n", "AB"[k], in.rest.size(),
		    show(in.rest.substr(0, 8)).c_str(),
		    at == std::string::npos ? "not there" : "at ",
		    at == std::string::npos ? "" : std::to_string(at).c_str(),
		    idle, in.other.c_str());
		/* from the CONNECT: the SYN first, as the hunt found it (or,
		   V80_IDLE_FIRST, any octet of the SYN idle) */
		bool first = from || !in.rest.compare(0, syn.size(), syn) ||
			(env("V80_IDLE_FIRST") == std::string(1, "AB"[k]) &&
			 !in.rest.empty() &&
			 syn.find(in.rest[0]) != std::string::npos);
		if (!first)
			say("%c: not the SYN first\n", "AB"[k]);
		return first && at != std::string::npos && at > 0 &&
			idle == at;
	};
	bool ok = true;
	for (int k = 0; k < 2; k++) {
		/* what came, for a look */
		FILE *f = fopen((env("LOG_DIR", ".") + "/v80_rx_" + "AB"[k])
				.c_str(), "wbe");
		if (f) {
			fwrite(dte.buf[k].data(), 1, dte.buf[k].size(), f);
			fclose(f);
		}
		ok = check(k, block[1 - k], 0) && ok;
	}
	if (env("V80_HUNT").empty() || !ok)
		return ok;
	dte.send(0, std::string{ (char)V80_EM, (char)0xb3 });
	dte.pump(1.0);
	size_t from = dte.buf[0].size();
	std::string more = block[1].substr(500, 1000);
	dte.send(1, v80_shield(more));
	end = dte.t() + 20 + 15.0 * 1000 / rate;
	while (dte.t() < end && !got(0, more, from))
		dte.pump(0.2);
	say("A after its <EM><hunt>:\n");
	return check(0, more, from);
}

/* V80=1: after CONNECT (both in V.80's Synchronous Access Mode, by the
   AT commands: +ES=6, +ES=,,8) each DTE goes over to the framed
   sub-mode (<EM><flag>) and sends a frame that may be lost, then V80_FRAMES frames (20) of 1 to 250
   octets, every octet value among them, each ended by <EM><flag>.  Each
   side must get the other's frames, in order, each ended by <EM><flag>;
   V80_EXTRA_A=<n> (or _B): that side's frames come with n octets more at
   their end (the FCS, from a DCE that passes it on); V80_STRAY_A=1 (_B):
   stray EMs allowed there (see v80_parse()); V80_ONLY=A (B): only that
   side's frames checked; V80_PAD_A=<octets> (_B): that DTE's frames
   sent with these after them (to see what a DCE does with a frame's
   last octets).  rate: the slower
   direction's, for how long it may take */
bool v80_exchange(Dte &dte, long rate)
{
	std::string em_flag = { (char)V80_EM, (char)V80_FLAG };
	/* framed, then a frame each that need not come through: the SM56
	   modem's receiver starts its hunt only with its own first frame
	   (after its DTE's <EM><flag> it still gives the line's octets as
	   they are) */
	const std::string warm = "V.80 warm-up";
	for (int k = 0; k < 2; k++)
		dte.send(k, em_flag + warm + em_flag);
	dte.pump(1.5);
	for (int k = 0; k < 2; k++) {
		say("%c: the warm-up frame %s\n", "AB"[k],
		    dte.buf[k].find(warm + em_flag) != std::string::npos ?
		    "came" : "did not come");
		const std::string &b = dte.buf[k];
		say("%c before the frames (%zu octets): ...%s\n", "AB"[k],
		    b.size(), show(b.substr(b.size() > 48 ? b.size() - 48 : 0))
		    .c_str());
		dte.buf[k].clear();
	}
	int n = atoi(env("V80_FRAMES", "20").c_str());
	std::vector<std::string> frames[2];
	std::string out[2];
	size_t total = 0;
	for (int k = 0; k < 2; k++) {
		unsigned x = 12345 + 777 * k;
		for (int i = 0; i < n; i++) {
			size_t len = 1 + (i * 97 + k * 13) % 250;
			std::string f;
			for (size_t j = 0; j < len; j++) {
				x = x * 1103515245 + 12345;
				/* every value in the first frames, then noise */
				f += (char)(i < 2 ? (j + i * 128) & 0xff :
					    (x >> 16) & 0xff);
			}
			frames[k].push_back(f);
			out[k] += v80_shield(f + env(k ? "V80_PAD_B" :
						     "V80_PAD_A")) + em_flag;
			total += len;
		}
	}
	size_t at[2] = { 0, 0 };
	for (int f : dte.fd)
		fcntl(f, F_SETFL, fcntl(f, F_GETFL) | O_NONBLOCK);
	double end = dte.t() + 40 + 15.0 * total / 2 / rate;
	while ((at[0] < out[0].size() || at[1] < out[1].size()) &&
	       dte.t() < end) {
		for (int k = 0; k < 2; k++)
			if (at[k] < out[k].size()) {
				ssize_t w = write(dte.fd[k], out[k].data() + at[k],
						  out[k].size() - at[k]);
				if (w > 0)
					at[k] += w;
			}
		/* (the pty kept full: a DCE that runs out in a frame aborts
		   it) */
		dte.pump(0.01);
	}
	if (at[0] < out[0].size() || at[1] < out[1].size()) {
		say("v80: only %zu and %zu of %zu, %zu octets written\n", at[0],
		    at[1], out[0].size(), out[1].size());
		return false;
	}
	/* until each has the other's frames (or time is up) */
	auto have = [&](int k) {
		return (int)v80_parse(dte.buf[k]).good.size() +
			(int)v80_parse(dte.buf[k]).bad.size() >= n;
	};
	while (dte.t() < end && !(have(0) && have(1)))
		dte.pump(0.2);
	dte.pump(0.5);
	bool ok = true;
	for (int k = 0; k < 2; k++) {
		char who = "AB"[k];
		/* what came, as it came, and what was sent, for a look */
		std::string dir = env("LOG_DIR", ".");
		for (auto [name, data] : { std::make_pair("rx", &dte.buf[k]),
					   std::make_pair("tx", &out[k]) }) {
			FILE *f = fopen((dir + "/v80_" + name + "_" + who)
					.c_str(), "wbe");
			if (f) {
				fwrite(data->data(), 1, data->size(), f);
				fclose(f);
			}
		}
		V80In in = v80_parse(dte.buf[k]);
		const auto &want = frames[1 - k];
		size_t extra = atoi(env(k ? "V80_EXTRA_B" : "V80_EXTRA_A",
					"0").c_str());
		size_t same = 0, longer = 0;
		std::map<long, int> diffs;
		for (size_t i = 0; i < in.good.size() && i < want.size(); i++) {
			const std::string &g = in.good[i], &w = want[i];
			if (g.size() == w.size() + extra &&
			    !g.compare(0, w.size(), w))
				same++;
			else if (g.size() > w.size() && !g.compare(0, w.size(), w))
				longer++;
			diffs[(long)g.size() - (long)w.size()]++;
		}
		std::string d;
		for (auto &[delta, c] : diffs)
			d += " " + std::to_string(delta) + ":" + std::to_string(c);
		say("%c: %zu good frames, %zu bad, %zu as sent%s, %zu with "
		    "more octets at the end; length - sent's:%s; %d stray "
		    "EMs; %s\n", who, in.good.size(), in.bad.size(), same,
		    extra ? (" (+" + std::to_string(extra) + ")").c_str() : "",
		    longer, d.c_str(), in.stray, in.other.c_str());
		if (in.stray && env(k ? "V80_STRAY_B" : "V80_STRAY_A").empty() &&
		    (env("V80_ONLY").empty() || env("V80_ONLY")[0] == who))
			ok = false;
		if (!in.good.empty() && same < in.good.size()) {
			size_t i = 0;
			while (i < in.good.size() && i < want.size() &&
			       in.good[i].size() == want[i].size() + extra &&
			       !in.good[i].compare(0, want[i].size(), want[i]))
				i++;
			if (i < in.good.size() && i < want.size())
				say("%c frame %zu: %s, sent %s\n", who, i,
				    show(in.good[i].substr(0, 48)).c_str(),
				    show(want[i].substr(0, 48)).c_str());
		}
		/* V80_ONLY=<A|B>: only that side's frames checked (the other's
		   shown) */
		std::string only = env("V80_ONLY");
		if (!only.empty() && only[0] != who)
			continue;
		ok = ok && same == want.size() && in.good.size() == want.size();
	}
	return ok;
}

} // namespace

namespace {

/* The line's rate for a data call without NET, which has no netsim to
   keep the call's time: LINE_RATE, else 9600 Hz for our modem at its
   own rate (half_open) or a peer set to it (<NAME>_RATE=9600), else
   8000 Hz */
int plain_line_rate(const std::string &exe_a)
{
	if (getenv("LINE_RATE"))
		return atoi(getenv("LINE_RATE"));
	size_t sl = exe_a.rfind('/');
	if (exe_a.substr(sl == std::string::npos ? 0 : sl + 1) == "half_open")
		return 9600;
	for (char **e = environ; *e; e++) {
		std::string v = *e;
		size_t q = v.find("_RATE=9600");
		if (q != std::string::npos && q + 10 == v.size() &&
		    v.compare(0, 5, "DATA_") && v.compare(0, 6, "CODEC_"))
			return 9600;
	}
	return 8000;
}

/* src to dst until src ends or dst is gone; the samples (16 bit) counted
   into *us (if any) as the line's microseconds at rate.  Both fds are
   the relay's own, closed at the end */
void count_relay(int src, int dst, long long *us, int rate)
{
	char b[4096];
	ssize_t n;
	long long bytes = 0;

	while ((n = read(src, b, sizeof(b))) > 0) {
		ssize_t i = 0;
		while (i < n) {
			ssize_t w = write(dst, b + i, n - i);
			if (w < 0 && errno == EINTR)
				continue;
			if (w <= 0)
				break;
			i += w;
		}
		if (i < n)
			break;
		bytes += n;
		if (us)
			__atomic_store_n(us, bytes / 2 * 1000000 / rate,
					 __ATOMIC_RELAXED);
	}
	close(src);
	close(dst);
}

} // namespace

/* (interop_call.h) the modems (through netsim with NET) set up with
   ATZ and proto, CALLS calls of B answering and A dialing, then the
   data (two lines, STREAM, or BULK) both ways and checked, EXPECT_A
   and EXPECT_B in their logs; PASS or FAIL printed; the processes
   stopped and the fds closed before it returns */
bool data_call(const std::string &exe_a, const std::string &exe_b,
	       const std::string &proto)
{
	signal(SIGPIPE, SIG_IGN);
	/* the modems take the DTE's commands at fixed samples of the line
	   (0: as they come), so that a call meets the other modem at the
	   same alignment every run */
	setenv("PIPE_SYNC", "4800", 0);
	for (const char *v : { "AGERE_SYNC", "SM56_SYNC", "SPANDSP_SYNC",
			       "PCTEL_SYNC", "HSF_SYNC", "BROADCOM_SYNC",
			       "INTEL_SYNC", "ESS_SYNC", "HDA_SYNC",
			       "COURIER_SYNC" })
		setenv(v, getenv("PIPE_SYNC"), 0);
	std::string log_dir = env("LOG_DIR", ".");
	make_dirs(log_dir);
	std::string dbg = env("DBG", "3");
	/* unpaced, the modems and netsim keep time by the line: the call's
	   time is the line's (netsim's clock), and they run nicer than the
	   paced calls next to them, which keep up with the wall clock */
	bool unpaced = !getenv("MODEM_REALTIME");
	int nice_inc = unpaced ? 10 : 0;
	CallClock clock;

	Pipe ab, ba;    /* A -> B, B -> A */
	int a_in = ba.r, a_out = ab.w, b_in = ab.r, b_out = ba.w;
	std::vector<int> fds = { ab.r, ab.w, ba.r, ba.w };
	pid_t pn = -1;
	std::string net = env("NET");
	/* NET_RING: the modems' hooks to netsim, which rings B's line */
	bool ringing = !net.empty() && !env("NET_RING").empty();
	Pipe hook[2];
	if (ringing)
		for (auto &h : hook) {
			fds.push_back(h.r);
			fds.push_back(h.w);
		}
	if (!net.empty()) {
		auto r = split(net, ':');
		if (r.size() != 3) {
			say("NET=%s: <rate A>:<rate B>:<law>\n", net.c_str());
			return false;
		}
		Pipe an, na, bn, nb;
		for (int f : { an.r, an.w, na.r, na.w, bn.r, bn.w, nb.r,
			       nb.w })
			fds.push_back(f);
		if (!env("WAV").empty()) {
			char *p = realpath(env("WAV").c_str(), nullptr);
			std::string w = env("WAV");
			if (!p && w[0] != '/') {
				char cwd[4096];
				if (getcwd(cwd, sizeof(cwd)))
					w = std::string(cwd) + "/" + w;
			}
			setenv("NET_WAV", p ? p : w.c_str(), 1);
			free(p);
		}
		std::string netsim = env("NETSIM", "netsim");
		std::vector<std::string> args = { netsim, r[0], r[1], r[2],
			std::to_string(an.r), std::to_string(na.w),
			std::to_string(bn.r), std::to_string(nb.w) };
		std::vector<char *> argv;
		for (auto &s : args)
			argv.push_back((char *)s.c_str());
		argv.push_back(nullptr);
		/* netsim's environment: ours, and the line's clock to tick */
		std::vector<std::string> envs;
		if (unpaced && clock.open_line())
			envs.push_back("NET_CLOCK_FD=" +
				       std::to_string(clock.fd()));
		if (ringing) {
			envs.push_back("NET_HOOK_A=" + std::to_string(hook[0].r));
			envs.push_back("NET_HOOK_B=" + std::to_string(hook[1].r));
		}
		for (char **e = environ; *e; e++)
			envs.push_back(*e);
		std::vector<char *> envp;
		for (auto &e : envs)
			envp.push_back((char *)e.c_str());
		envp.push_back(nullptr);
		pid_t parent = getpid();
		pn = fork();
		if (pn == 0) {
			die_with(parent);
			if (nice_inc)
				setpriority(PRIO_PROCESS, 0, nice_inc);
			for (int f : { an.r, na.w, bn.r, nb.w, clock.fd(),
				       ringing ? hook[0].r : -1,
				       ringing ? hook[1].r : -1 })
				if (f >= 0)
					cloexec(f, false);
			if (netsim.find('/') != std::string::npos)
				execve(netsim.c_str(), argv.data(),
				       envp.data());
			else
				execvpe(netsim.c_str(), argv.data(),
					envp.data());
			_exit(127);
		}
		a_in = na.r;
		a_out = an.w;
		b_in = nb.r;
		b_out = bn.w;
	}

	/* no NET: the two modems' pipes through our own relay, which counts
	   A's samples for the call's time.  (By the wall clock, a machine
	   under load ended the waits before the line had gone that far: a
	   call at 4800 bit/s lost the end of its data) */
	std::vector<std::thread> relays;
	if (net.empty() && unpaced) {
		Pipe ra, rb;
		for (int f : { ra.r, ra.w, rb.r, rb.w })
			fds.push_back(f);
		relays.emplace_back(count_relay,
				    fcntl(ab.r, F_DUPFD_CLOEXEC, 0),
				    fcntl(rb.w, F_DUPFD_CLOEXEC, 0),
				    clock.own_line(), plain_line_rate(exe_a));
		relays.emplace_back(count_relay,
				    fcntl(ba.r, F_DUPFD_CLOEXEC, 0),
				    fcntl(ra.w, F_DUPFD_CLOEXEC, 0), nullptr, 0);
		a_in = ra.r;
		b_in = rb.r;
	}

	/* (polls short enough for the line's clock, which runs fast) */
	Dte dte(clock.line() ? 0.01 : 0.1);
	dte.clock = &clock;
	std::unique_ptr<Modem> m[2] = { std::make_unique<Modem>(),
					std::make_unique<Modem>() };
	for (int k = 0; k < 2; k++) {
		m[k]->nice_inc = nice_inc;
		if (ringing)
			m[k]->hook_fd = hook[k].w;
		m[k]->country = env(k ? "COUNTRY_B" : "COUNTRY_A");
	}
	int wav_marks = 0;
	bool wav = pn > 0 && !env("WAV").empty();
	/* NET_WAV's start (dial) or end (data done): SIGUSR2 to netsim, twice
	   at most */
	auto wav_mark = [&] {
		if (wav && wav_marks < 2) {
			kill(pn, SIGUSR2);
			wav_marks++;
		}
	};
	/* the modems killed, the ptys and pipes closed, netsim given 5 s to
	   end on its inputs' end (and write its WAV), then killed */
	auto cleanup = [&] {
		for (auto &x : m)
			x->stop(true);
		for (int &f : dte.fd)
			if (f >= 0) {
				close(f);
				f = -1;
			}
		for (int f : fds)
			close(f);
		fds.clear();
		if (pn > 0) {
			/* netsim ends on its inputs' end (and writes its
			   WAV then) */
			double end = now() + 5;
			pid_t r = 0;
			while (now() < end &&
			       (r = waitpid(pn, nullptr, WNOHANG)) == 0)
				sleep_s(0.02);
			/* (once reaped, the pid may be another process's) */
			if (r != pn) {
				kill(pn, SIGKILL);
				waitpid(pn, nullptr, 0);
			}
			pn = -1;
		}
	};
	/* the call's end: the modems killed, EXPECT_A and EXPECT_B checked
	   if ok, PASS or FAIL; thrown as Done for the catch below (never
	   returns) */
	/* what each modem answered MIDCALL's commands (EXPECT_MIDCALL_A,
	   _B) */
	std::string midcall_said[2];
	auto done = [&](bool ok) {
		if (wav_marks == 1)
			wav_mark();     /* a call that failed: up to here */
		for (auto &x : m)
			x->stop(true);
		/* EXPECT_A, EXPECT_B: that modem's log must have it as well
		   (e.g. that the call took a certain path) */
		for (char w : { 'A', 'B' }) {
			std::string pat = env((std::string("EXPECT_") + w).c_str());
			if (!ok || pat.empty())
				continue;
			sleep_s(0.5);
			if (!log_has(log_dir + "/modem" + w + ".log", pat)) {
				say("modem%c's log has no %s\n", w, pat.c_str());
				ok = false;
			}
		}
		/* REJECT_B (REJECT_A): and must not have this (e.g. a
		   retrain the call can do without) */
		for (char w : { 'A', 'B' }) {
			std::string pat = env(w == 'A' ? "REJECT_A" : "REJECT_B");
			if (!ok || pat.empty())
				continue;
			sleep_s(0.5);
			if (log_has(log_dir + "/modem" + w + ".log", pat)) {
				say("modem%c's log has %s\n", w, pat.c_str());
				ok = false;
			}
		}
		/* EXPECT_MIDCALL_A, _B: and its answers to MIDCALL's
		   commands this */
		for (int k = 0; k < 2; k++) {
			std::string pat = env(k ? "EXPECT_MIDCALL_B" :
					      "EXPECT_MIDCALL_A");
			if (!ok || pat.empty())
				continue;
			if (!text_has(midcall_said[k], pat)) {
				say("modem%c's midcall answers have no %s\n",
				    "AB"[k], pat.c_str());
				ok = false;
			}
		}
		say("%s\n", ok ? "PASS" : "FAIL");
		throw Done{ ok };
	};

	bool result;
	try {
		if (!m[0]->start(exe_a, "modemA", a_in, a_out, dbg,
				 modem_env("ENV_A"),
				 log_dir + "/modemA.log") ||
		    !m[1]->start(exe_b, "modemB", b_in, b_out, dbg,
				 modem_env("ENV_B"),
				 log_dir + "/modemB.log")) {
			say("a modem did not start\n");
			done(false);
		}
		for (int k = 0; k < 2; k++)
			dte.fd[k] = open_pty(m[k]->pty);
		static const std::regex ok_re("OK"), ok_err("OK|ERROR"),
			hung_re("OK|NO CARRIER"),
			connect_a("(CONNECT[^\r]*|NO CARRIER|NO ANSWER|BUSY)\r"),
			connect_b("(CONNECT[^\r]*|NO CARRIER)\r"),
			ok_cr("OK\r"),
			result_re("(OK|ERROR|CONNECT[^\r]*|NO CARRIER)\r");
		std::string proto_b = getenv("PROTO_B") ? env("PROTO_B") : proto;

		/* modem k's AT commands (proto, or PROTO_B for B) one by
		   one, each to say OK; done(false) otherwise */
		auto setup = [&](int k) {
			for (auto &c : commands(k ? proto_b : proto)) {
				dte.cmd(k, c);
				if (!dte.wait(k, ok_err, 5) ||
				    dte.buf[k].find("ERROR") != std::string::npos) {
					say("%s %s %s\n", NAME[k], c.c_str(),
					    show(dte.buf[k]).c_str());
					done(false);
				}
				dte.buf[k].clear();
			}
		};
		/* the first command when the line runs, half way into the
		   first period (0.5 s): a modem with PIPE_SYNC takes a
		   command at once while its line stands still, and at the
		   next period when it runs.  (A machine under load gave ATZ
		   before the line ran: all the commands, and the call, were
		   one period earlier against netsim's noise) */
		for (double end = now() + 5; clock.line() &&
		     !clock.line_runs() && now() < end;)
			sleep_s(0.002);
		for (int k = 0; k < 2; k++)
			dte.cmd(k, "ATZ");
		for (int k = 0; k < 2; k++) {
			if (!dte.wait(k, ok_re, 5)) {
				say("%s %s\n", NAME[k], show(dte.buf[k]).c_str());
				done(false);
			}
			dte.buf[k].clear();
		}
		for (int k = 0; k < 2; k++)
			setup(k);
		/* NET_RING: B answers when its line rings, after RING_ANSWER
		   rings (1) */
		auto auto_answer = [&] {
			dte.cmd(1, "ATS0=" + env("RING_ANSWER", "1"));
			if (!dte.wait(1, ok_re, 5)) {
				say("B ATS0 %s\n", show(dte.buf[1]).c_str());
				done(false);
			}
			dte.buf[1].clear();
		};
		if (ringing)
			auto_answer();

		int calls = atoi(env("CALLS", "1").c_str());
		for (int call = 0; call < calls; call++) {
			if (call) {
				/* hang up: escape both (their OK, after the
				   guard time), ATH and its OK, then wait for
				   the line to clear */
				dte.pump(1.5);
				for (int k = 0; k < 2; k++) {
					dte.buf[k].clear();
					dte.send(k, "+++");
				}
				for (int k = 0; k < 2; k++)
					dte.wait(k, ok_re, 5);
				for (int k = 0; k < 2; k++) {
					dte.buf[k].clear();
					dte.cmd(k, "ATH");
					/* (PCTel's: NO CARRIER) */
					if (!dte.wait(k, hung_re, 10)) {
						say("%s ATH %s\n", NAME[k],
						    show(dte.buf[k]).c_str());
						done(false);
					}
				}
				/* HANGUP_WAIT: on hook that long (PCTel's
				   second call stops in phase 2 after 2 s) */
				dte.pump(atof(env("HANGUP_WAIT", "2").c_str()));
				if (!env("RESTART_B").empty()) {
					m[1]->stop(true);
					close(dte.fd[1]);
					dte.fd[1] = -1;
					m[1] = std::make_unique<Modem>();
					m[1]->nice_inc = nice_inc;
					if (ringing)
						m[1]->hook_fd = hook[1].w;
					m[1]->country = env("COUNTRY_B");
					if (!m[1]->start(exe_b, "modemB2", b_in,
							 b_out, dbg, modem_env("ENV_B"),
							 log_dir + "/modemB2.log")) {
						say("modemB2 did not start\n");
						done(false);
					}
					dte.fd[1] = open_pty(m[1]->pty);
					dte.buf[1].clear();
					dte.cmd(1, "ATZ");
					if (!dte.wait(1, ok_re, 5)) {
						say("modemB ATZ %s\n",
						    show(dte.buf[1]).c_str());
						done(false);
					}
					dte.buf[1].clear();
					setup(1);
					if (ringing)
						auto_answer();
				}
				dte.buf[0].clear();
				dte.buf[1].clear();
			}
			if (!call)
				wav_mark();
			/* ANSWER_AFTER: B off hook once A has dialed (its
			   blind dial wait and digits), as the call rings only
			   then on a line; else both at once */
			double t_call = dte.t();
			double ans_after = atof(env("ANSWER_AFTER", "0").c_str());
			if (ringing) {
				dte.cmd(0, "ATD" + env("DIAL"));
			} else if (ans_after > 0) {
				dte.cmd(0, "ATD" + env("DIAL"));
				dte.pump(ans_after);
				dte.cmd(1, "ATA");
			} else {
				dte.cmd(1, "ATA");
				dte.cmd(0, "ATD" + env("DIAL"));
			}
			if (dte.wait(0, connect_a, 90) &&
			    dte.buf[0].find("CONNECT") != std::string::npos)
				dte.wait(1, connect_b, 15);
			say("A: %s\n", show(dte.buf[0]).c_str());
			say("B: %s\n", show(dte.buf[1]).c_str());
			say("call %d: %.1f s to CONNECT\n", call + 1,
			    dte.t() - t_call);
			bool connected =
				dte.buf[0].find("CONNECT") != std::string::npos &&
				dte.buf[1].find("CONNECT") != std::string::npos;
			/* EXPECT_FAIL: the call is to end before CONNECT
			   (EXPECT_A and EXPECT_B say how) */
			std::string fail = env("EXPECT_FAIL");
			if (!fail.empty())
				done(!connected &&
				     dte.buf[0].find(fail == "1" ? "NO CARRIER" :
						     fail) != std::string::npos);
			if (!connected)
				done(false);
			/* CONNECT_ONLY=1: the call passes at CONNECT (a
			   modulation whose start-up works but not yet its
			   data) */
			if (env("CONNECT_ONLY") == "1")
				done(true);
			/* (B answered the ringing, not by itself) */
			if (ringing &&
			    dte.buf[1].find("RING") == std::string::npos) {
				say("B answered with no RING\n");
				done(false);
			}
		}
		/* NET_SYNC: netsim's NET_DROP, NET_STEP and NET_NOISE times
		   count from here */
		if (pn > 0 && !env("NET_SYNC").empty())
			kill(pn, SIGUSR1);
		/* the slowest direction sets how long the data takes (V.23:
		   75 bit/s) */
		long rate = 0;
		static const std::regex rate_re("CONNECT (\\d+)");
		for (int k = 0; k < 2; k++)
			for (std::sregex_iterator i(dte.buf[k].begin(),
						    dte.buf[k].end(), rate_re), e;
			     i != e; ++i) {
				long r = atol((*i)[1].str().c_str());
				rate = rate ? std::min(rate, r) : r;
			}
		if (!rate)
			rate = 1200;
		/* DATA_RATE: when the CONNECTs say less (a modem that
		   gives the DTE's rate; V.23's 75 bit/s back channel) */
		if (atol(env("DATA_RATE", "0").c_str()))
			rate = atol(env("DATA_RATE").c_str());
		/* a DTE's moment after CONNECT before its data (the SM56
		   says CONNECT a little ahead of taking data, and echoes
		   what comes sooner as a command line; unpaced, we might
		   answer in no time of the line's; DATA_WAIT=<s> longer,
		   for a modem that takes a while to receive after it) */
		/* V80=2: the DTEs' octets from the CONNECT on (the
		   receivers' first ones must be the SYN) */
		if (env("V80") == "2")
			done(v80_transparent(dte, rate));
		dte.pump(atof(env("DATA_WAIT", "0.1").c_str()));
		dte.buf[0].clear();
		dte.buf[1].clear();
		/* V80: V.80 frames both ways instead of the data */
		if (!env("V80").empty())
			done(v80_exchange(dte, rate));

		std::string msg[2];
		for (int c = 32; c < 127; c++)
			msg[0] += (char)c;
		msg[0] = msg[0] + msg[0] + msg[0] + msg[0] + "\r\n";
		for (int i = 0; i < 8; i++)
			msg[1] += "The quick brown fox jumps over the lazy dog. ";
		size_t bulk_n = atol(env("BULK", "0").c_str());
		double bench_t0 = 0;    /* when BULK's data started */
		double stream = atof(env("STREAM", "0").c_str());
		if (stream) {
			std::string sent[2];
			double t_end = dte.t() + stream;
			struct Mid {
				double at;
				std::string cmds;
			};
			std::map<int, Mid> mids;
			for (int k = 0; k < 2; k++) {
				std::string v = env(k ? "MIDCALL_B" : "MIDCALL_A");
				size_t c = v.find(':');
				if (c != std::string::npos)
					mids[k] = { dte.t() + atof(v.substr(0, c)
								   .c_str()),
						    v.substr(c + 1) };
			}
			for (int n = 0; dte.t() < t_end; n++) {
				for (auto &[k, mid] : mids) {
					if (!mid.at || dte.t() < mid.at)
						continue;
					mid.at = 0;
					char name[16];
					snprintf(name, sizeof(name), "midcall %c",
						 "AB"[k]);
					dte.pump(1.2);
					size_t kept = dte.buf[k].size();
					dte.send(k, "+++");
					/* the remote gets it too */
					sent[k] += "+++";
					dte.wait_from(k, ok_cr, kept, 5);
					/* the remote's data that came ahead of the
					   OK (on its way when the modem escaped) */
					std::string held = dte.buf[k].substr(kept);
					size_t ok = held.rfind("OK\r");
					if (ok != std::string::npos)
						held.erase(ok >= 2 &&
							   !held.compare(ok - 2, 2,
									 "\r\n") ?
							   ok - 2 : ok);
					for (auto &c : split(mid.cmds, ';')) {
						if (c.compare(0, 5, "WAIT ") == 0) {
							dte.pump(atof(c.c_str() + 5));
							continue;
						}
						size_t mark = dte.buf[k].size();
						dte.cmd(k, c);
						dte.wait_from(k, result_re, mark, 30);
						midcall_said[k] +=
							dte.buf[k].substr(mark);
						say("%s: %s %s\n", name, c.c_str(),
						    show(dte.buf[k].substr(mark))
						    .c_str());
					}
					size_t mark = dte.buf[k].size();
					/* MIDCALL_ATO_A (_B): back with this (ATO1:
					   a retrain) */
					dte.cmd(k, env(k ? "MIDCALL_ATO_B" :
						       "MIDCALL_ATO_A", "ATO"));
					dte.wait_from(k, connect_b, mark, 60);
					/* ATO's echo and result; the remote's data
					   may follow at once */
					std::string ato = dte.buf[k].substr(mark);
					std::smatch r;
					size_t end = ato.size();
					if (std::regex_search(ato, r, connect_b)) {
						end = r.position(0) + r.length(0);
						if (end < ato.size() &&
						    ato[end] == '\n')
							end++;
					}
					say("%s: ATO %s\n", name,
					    show(ato.substr(0, end)).c_str());
					/* what the commands put in its buffer is
					   not data; what came around them is */
					dte.buf[k].resize(kept);
					dte.buf[k] += held + ato.substr(end);
					/* (the moment after CONNECT, above) */
					dte.pump(0.1);
				}
				char line[16];
				snprintf(line, sizeof(line), "%06d ", n);
				for (int k = 0; k < 2; k++) {
					dte.send(k, line + msg[k]);
					sent[k] += line + msg[k];
				}
				dte.pump(0.5);
			}
			msg[0] = sent[0];
			msg[1] = sent[1];
		} else if (bulk_n || !env("BULK_FILE").empty()) {
			msg[0] = bulk(bulk_n, 1);
			msg[1] = bulk(bulk_n, 2);
			/* BULK_FILE: a file's octets both ways (no XON or
			   XOFF: the modems' flow control) */
			if (!env("BULK_FILE").empty()) {
				std::ifstream bf(env("BULK_FILE"),
						 std::ios::binary);
				std::string s((std::istreambuf_iterator<char>(bf)),
					      {});
				if (s.empty()) {
					say("bulk: no data in %s\n",
					    env("BULK_FILE").c_str());
					done(false);
				}
				s.erase(std::remove_if(s.begin(), s.end(),
					[](char c) { return c == 0x11 || c == 0x13; }),
					s.end());
				msg[0] = msg[1] = s;
				bulk_n = s.size();
			}
			bench_t0 = dte.t();
			size_t at[2] = { 0, 0 };
			for (int f : dte.fd)
				fcntl(f, F_SETFL, fcntl(f, F_GETFL) | O_NONBLOCK);
			/* (as long as the wait for it below: a modem that
			   stops taking data or goes away ends the call) */
			double bulk_end = dte.t() + 40 + 15.0 * bulk_n / rate;
			while (at[0] < msg[0].size() || at[1] < msg[1].size()) {
				if (dte.t() > bulk_end) {
					say("bulk: only %zu and %zu of %zu octets "
					    "written\n", at[0], at[1], bulk_n);
					done(false);
				}
				for (int k = 0; k < 2; k++)
					if (at[k] < msg[k].size()) {
						ssize_t w = write(dte.fd[k],
							msg[k].data() + at[k],
							std::min<size_t>(1024,
							msg[k].size() - at[k]));
						if (w > 0)
							at[k] += w;
						else if (w < 0 && errno != EAGAIN &&
							 errno != EINTR) {
							say("bulk: write to %c: %s\n",
							    "AB"[k], strerror(errno));
							done(false);
						}
					}
				dte.pump(0.05);
			}
		} else
			for (int k = 0; k < 2; k++)
				dte.send(k, msg[k]);
		/* EXPECT_DROP: the call is to end on the way (EXPECT_B says
		   how), the data is not checked */
		if (!env("EXPECT_DROP").empty()) {
			dte.pump(1);
			done(true);
		}
		/* 10 bits a character, and half as much again for V.42
		   framing */
		double end = dte.t() + 40 + stream + 15.0 *
			std::max(msg[0].size(), msg[1].size()) / rate;
		/* when each side had it all (for "bench:") */
		double got_t[2] = { 0, 0 };
		while (dte.t() < end && (dte.buf[1].size() < msg[0].size() ||
				       dte.buf[0].size() < msg[1].size())) {
			dte.pump(bench_t0 > 0 ? 0.05 : 0.2);
			for (int k = 0; k < 2; k++)
				if (!got_t[k] &&
				    dte.buf[k].size() >= msg[1 - k].size())
					got_t[k] = dte.t();
		}
		if (bench_t0 > 0)
			say("bench: %zu octets each way: to A %.2f s, to B "
			    "%.2f s\n", msg[0].size(),
			    (got_t[0] ? got_t[0] : dte.t()) - bench_t0,
			    (got_t[1] ? got_t[1] : dte.t()) - bench_t0);
		wav_mark();
		if (wav)
			say("wav: %s\n", env("NET_WAV").c_str());
		bool ok_a = dte.buf[0] == msg[1], ok_b = dte.buf[1] == msg[0];
		say("A received %zu/%zu ok=%s\n", dte.buf[0].size(),
		    msg[1].size(), ok_a ? "True" : "False");
		say("B received %zu/%zu ok=%s\n", dte.buf[1].size(),
		    msg[0].size(), ok_b ? "True" : "False");
		/* where what came differs from what was sent */
		for (int k = 0; k < 2; k++) {
			const std::string &got = dte.buf[k], &want = msg[1 - k];
			if (got == want)
				continue;
			size_t i = std::mismatch(got.begin(), got.begin() +
						 std::min(got.size(), want.size()),
						 want.begin()).first - got.begin();
			size_t from = i < 16 ? 0 : i - 16;
			say("%c received from octet %zu: %s, sent %s\n",
			    "AB"[k], i, show(got.substr(from, 64)).c_str(),
			    show(want.substr(from, 64)).c_str());
		}
		/* STREAM_ONLY=A or B: only that modem's data must come
		   right (a peer whose own transmitter is not yet right) */
		std::string only = env("STREAM_ONLY");
		if (only == "A")
			ok_b = true;
		else if (only == "B")
			ok_a = true;
		done(ok_a && ok_b);
		result = false;
	} catch (const Done &d) {
		result = d.ok;
	}
	cleanup();
	/* (the modems are gone and our ends closed: the relays end) */
	for (auto &t : relays)
		t.join();
	return result;
}

/* --- fax ---------------------------------------------------------- */

namespace {

struct Fail {
	std::string msg;
};

/* the fax call failed: msg, thrown to fax_call's catch */
[[noreturn]] void fail(const std::string &msg) { throw Fail{ msg }; }

const char *const FAX_NAME[2] = { "A", "B" };

/* data for the modem in class 1 data mode: each DLE doubled, DLE ETX
   at its end */
std::string shield(const std::string &data)
{
	std::string out;
	for (char c : data) {
		out += c;
		if (c == 0x10)
			out += c;
	}
	return out + "\x10\x03";
}

/* the data before DLE ETX, whether it came, and where it ends */
std::string unshield(const std::string &data, bool *ended, size_t *end)
{
	std::string out;
	size_t i = 0;
	*ended = false;
	while (i < data.size()) {
		unsigned char c = data[i];
		if (c == 0x10 && i + 1 < data.size()) {
			unsigned char n = data[i + 1];
			i += 2;
			if (n == 0x10)
				out += (char)0x10;
			else if (n == 0x03) {
				*ended = true;
				break;
			}
			continue;
		}
		out += (char)c;
		i++;
	}
	*end = i;
	return out;
}

struct FaxDte : Dte {
	/* polls of 20 ms: the T.30 timing (the caller makes them shorter
	   for the line's clock, which runs fast) */
	FaxDte() : Dte(0.02) {}

	/* a result code: the text before it and the code ("" if none came),
	   both taken off the buffer */
	std::string wait_code(int k, const std::regex &pat, double t,
			      std::string *before = nullptr)
	{
		double end = this->t() + t;
		while (this->t() < end) {
			pump(0.02);
			std::smatch m;
			if (std::regex_search(buf[k], m, pat)) {
				if (before)
					*before = m.prefix();
				std::string r = m[1];
				buf[k] = m.suffix();
				return r;
			}
		}
		if (before)
			*before = buf[k];
		return "";
	}
};

/* a class 1 result code (its CRLF before it optional) */
const std::regex &fax_result()
{
	static const std::regex r(
		"(?:\r\n)?(OK|CONNECT|NO CARRIER|ERROR|NO ANSWER|BUSY)\r\n");
	return r;
}

struct Fax {
	FaxDte dte;

	/* the command s to modem k and its result code (expect, else OK or
	   ERROR), t seconds at most; "" if none came */
	std::string cmd(int k, const std::string &s,
			const std::regex *expect = nullptr, double t = 5)
	{
		static const std::regex ok_err("(OK|ERROR)\r\n");
		dte.cmd(k, s);
		std::string r = dte.wait_code(k, expect ? *expect : ok_err, t);
		say("%s: %-12s -> %s\n", FAX_NAME[k], s.c_str(),
		    r.empty() ? "None" : r.c_str());
		return r;
	}

	/* after CONNECT: HDLC frames, the last one final */
	void send_frames(int k, const std::vector<std::string> &frames)
	{
		for (size_t i = 0; i < frames.size(); i++) {
			dte.send(k, shield(frames[i]));
			std::string out;
			std::string r = dte.wait_code(k, fax_result(), 10, &out);
			std::string want = i == frames.size() - 1 ? "OK" :
				"CONNECT";
			say("%s: frame %s -> %s\n", FAX_NAME[k],
			    hex(frames[i].substr(0, 3)).c_str(),
			    r.empty() ? "None" : r.c_str());
			if (r != want)
				fail(std::string(FAX_NAME[k]) +
				     " sending frame: " + r + " " + show(out));
		}
	}

	/* after CONNECT: received data up to DLE ETX and the result */
	std::string recv_until_etx(int k, double t, std::string *r,
				   const char *what)
	{
		double end = dte.t() + t;
		while (dte.t() < end) {
			dte.pump(what ? 0.02 : 0.05);
			bool ended;
			size_t j;
			std::string data = unshield(dte.buf[k], &ended, &j);
			if (ended) {
				dte.buf[k].erase(0, j);
				*r = dte.wait_code(k, fax_result(), 5);
				return data;
			}
		}
		if (what)
			fail(std::string(FAX_NAME[k]) + ": no frame, have " +
			     show(dte.buf[k].substr(0, 80)));
		fail(std::string(FAX_NAME[k]) + ": data did not end (" +
		     std::to_string(dte.buf[k].size()) + " bytes)");
	}

	/* an HDLC frame of modem k (+FRH's data, its FCS last) and its result
	   code in *r; 10 s at most, else fail */
	std::string recv_frame(int k, std::string *r)
	{
		std::string fr = recv_until_etx(k, 10, r, "frame");
		say("%s: got frame %s (%zu bytes) -> %s\n", FAX_NAME[k],
		    hex(fr.substr(0, 3)).c_str(), fr.size(),
		    r->empty() ? "None" : r->c_str());
		return fr;
	}

	/* frames up to the final one (control field 0x13); like fax
	   software, +FRH again after a false start */
	std::vector<std::string> recv_frames(int k)
	{
		std::vector<std::string> frames;
		int retries = 0;
		for (;;) {
			std::string r;
			std::string fr = recv_frame(k, &r);
			if (r == "OK") {
				frames.push_back(fr.substr(0, fr.size() - 2));
				if (fr.size() > 1 && (unsigned char)fr[1] == 0x13)
					return frames;
			} else if (retries < 3)
				retries++;
			else
				fail(std::string(FAX_NAME[k]) + ": bad frame " +
				     show(fr));
			r = cmd(k, "AT+FRH=3", &fax_result(), 10);
			if (r != "CONNECT")
				fail(std::string(FAX_NAME[k]) + " FRH: " + r);
		}
	}

	/* tx sends HDLC frames to rx; like T.30, a command that got no
	   answer is repeated */
	void exchange(int tx, int rx, const std::vector<std::string> &frames,
		      int tries = 3)
	{
		dte.send(rx, "AT+FRH=3\r");
		dte.pump(0.1);
		for (int attempt = 0; attempt < tries; attempt++) {
			std::string r = cmd(tx, "AT+FTH=3", &fax_result(), 10);
			if (r != "CONNECT")
				fail(std::string(FAX_NAME[tx]) + " FTH: " + r);
			send_frames(tx, frames);
			std::vector<std::string> got;
			r = dte.wait_code(rx, fax_result(), 6);
			say("%s: AT+FRH=3 -> %s\n", FAX_NAME[rx],
			    r.empty() ? "None" : r.c_str());
			while (r == "CONNECT") {
				std::string fr = recv_frame(rx, &r);
				if (r != "OK")
					break;
				got.push_back(fr.substr(0, fr.size() - 2));
				if (fr.size() > 1 && (unsigned char)fr[1] == 0x13)
					break;
				r = cmd(rx, "AT+FRH=3", &fax_result(), 6);
			}
			if (got == frames)
				return;
			if (!r.empty())     /* gave up on a false start */
				dte.send(rx, "AT+FRH=3\r");
			dte.pump(0.1);
		}
		fail(std::string(FAX_NAME[rx]) + " did not get the frames");
	}

	/* s in hex, two digits an octet */
	static std::string hex(const std::string &s)
	{
		std::string out;
		char t[4];
		for (unsigned char c : s) {
			snprintf(t, sizeof(t), "%02x", c);
			out += t;
		}
		return out;
	}
};

/* the bits of data, each octet LSB first (as on the line) */
std::vector<int> bits(const std::string &data)
{
	std::vector<int> out;
	for (unsigned char c : data)
		for (int i = 0; i < 8; i++)
			out.push_back(c >> i & 1);
	return out;
}

/* data into path (nothing if it cannot be made) */
void write_file(const std::string &path, const std::string &data)
{
	FILE *f = fopen(path.c_str(), "wbe");
	if (f) {
		fwrite(data.data(), 1, data.size(), f);
		fclose(f);
	}
}

} // namespace

/* (interop_call.h) the driver plays T.30 for both modems: B answers
   with CSI and DIS, A sends DCS and the TCF at mod's long train, B
   answers CFR, A sends the page (4 s of bits at mod), EOP, MCF, DCN;
   true if the page came with a bit error in 1000 at most (the last 64
   bits may be missing) */
bool fax_call(const std::string &exe_a, const std::string &exe_b, int mod,
	      const std::string &setup)
{
	signal(SIGPIPE, SIG_IGN);
	std::string log_dir = env("LOG_DIR", ".");
	make_dirs(log_dir);
	std::string record = env("RECORD");
	/* unpaced, the modems keep time by the line, and so does the call:
	   by our relay of it (A's samples at LINE_RATE); they run nicer
	   than the paced calls next to them.  Our modem and the original
	   library's take the DTE's commands every 192 samples (PIPE_SYNC:
	   their timers on the line's clock; 20 ms at 9600 Hz, the original
	   library's frame: its V.17 receiver takes a short train or not
	   depending on how its frames fall on it, so a training has to
	   start at the same point of them every time, however late we
	   answer), and go ten times as fast as real time at most
	   (MODEM_SPEED): the fax modems take so little that the line would
	   go a few hundred times as fast, and the milliseconds we take to
	   answer what a modem said would be most of a second of it, past
	   T.30's turnarounds */
	bool unpaced = !getenv("MODEM_REALTIME");
	int rate = atoi(env("LINE_RATE", "8000").c_str());
	CallClock clock;
	long long *line_us = unpaced && rate > 0 ? clock.own_line() : nullptr;
	std::vector<std::string> menv;
	if (unpaced && !getenv("PIPE_SYNC"))
		menv.push_back("PIPE_SYNC=192");
	if (unpaced && !getenv("MODEM_SPEED"))
		menv.push_back("MODEM_SPEED=10");
	Pipe ab, ba;
	/* the line's writers first: the relays end on their end */
	std::vector<int> fds = { ab.w, ba.w, ab.r, ba.r };
	int a_in = ba.r, b_in = ab.r;
	std::vector<std::thread> relays;
	Modem m[2];
	Fax fax;
	FaxDte &dte = fax.dte;
	dte.clock = &clock;
	/* unpaced, the relays hold the line while we have not answered
	   what a modem said: however late the scheduler lets us read and
	   answer, the answer comes at the same point of the line (T.30's
	   turnarounds, a frame after +FTH's CONNECT) */
	if (line_us) {
		dte.slice = 0.002;
		dte.gate = true;
	}
	if (!record.empty() || line_us) {
		/* RECORD=<dir>: the line both ways (16 bit, the modems'
		   rate) */
		if (!record.empty())
			make_dirs(record);
		Pipe ra, rb;
		for (int f : { ra.r, ra.w, rb.r, rb.w })
			fds.push_back(f);
		/* src to dst until src ends, recorded into path as it goes
		   (if any), its samples counted into *us (if any); 64
		   samples at a time, each when dte does not hold the line */
		auto relay = [rate, &dte](int src, int dst, std::string path,
					  long long *us) {
			FILE *f = path.empty() ? nullptr :
				fopen(path.c_str(), "wbe");
			char b[4096];
			ssize_t n;
			long long bytes = 0;
			while ((n = read(src, b, sizeof(b))) > 0) {
				if (f) {
					fwrite(b, 1, n, f);
					fflush(f);
				}
				for (ssize_t i = 0; i < n; i += 128) {
					ssize_t k = std::min<ssize_t>(128, n - i);
					while (dte.hold())
						usleep(100);
					write_all(dst, std::string(b + i, k));
					bytes += k;
					if (us)
						__atomic_store_n(us, bytes / 2 *
							1000000 / rate,
							__ATOMIC_RELAXED);
				}
			}
			if (f)
				fclose(f);
		};
		std::string rec = record.empty() ? "" : record + "/";
		relays.emplace_back(relay, ab.r, rb.w,
				    rec.empty() ? "" : rec + "a2b.raw",
				    line_us);
		relays.emplace_back(relay, ba.r, ra.w,
				    rec.empty() ? "" : rec + "b2a.raw",
				    nullptr);
		a_in = ra.r;
		b_in = rb.r;
	}
	bool page_ok = false;
	try {
		for (auto &x : m)
			x.nice_inc = unpaced ? 10 : 0;
		if (!m[0].start(exe_a, "modemA", a_in, ab.w, "3", menv,
				log_dir + "/modemA.log") ||
		    !m[1].start(exe_b, "modemB", b_in, ba.w, "3", menv,
				log_dir + "/modemB.log"))
			fail("a modem did not start");
		for (int k = 0; k < 2; k++)
			dte.fd[k] = open_pty(m[k].pty);

		bool v17 = mod == 73 || mod == 74 || mod == 97 || mod == 98 ||
			mod == 121 || mod == 122 || mod == 145 || mod == 146;
		int long_mod = (mod == 74 || mod == 98 || mod == 122 ||
				mod == 146) ? mod - 1 : mod;
		int page_mod = v17 ? long_mod + 1 : long_mod;
		static const std::map<int, int> bps_of = { { 24, 2400 },
			{ 48, 4800 }, { 72, 7200 }, { 96, 9600 }, { 73, 7200 },
			{ 97, 9600 }, { 121, 12000 }, { 145, 14400 } };
		if (!bps_of.count(long_mod))
			fail("no such modulation: " + std::to_string(mod));
		int bps = bps_of.at(long_mod);

		for (int k = 0; k < 2; k++) {
			std::vector<std::string> cs = { "ATZ", "AT+FCLASS=1" };
			for (auto &c : commands(setup))
				cs.push_back(c);
			/* SETUP_B: modemB's own commands after them */
			if (k == 1)
				for (auto &c : commands(env("SETUP_B")))
					cs.push_back(c);
			for (auto &c : cs)
				if (fax.cmd(k, c) != "OK")
					fail("setup");
		}
		double t0 = dte.t();
		/* ANSWER_AFTER: B off hook that long after A dialed (as on a
		   line, where the call rings first) */
		double ans_after = atof(env("ANSWER_AFTER", "0").c_str());
		std::string atd = "ATD" + env("DIAL") + "\r";
		if (ans_after > 0) {
			dte.send(0, atd);
			dte.pump(ans_after);
			dte.send(1, "ATA\r");
		} else {
			dte.send(1, env("ANSWER_VOICE").empty() ? "ATA\r" :
				 "AT+FCLASS=8;+VLS=1\r");
			dte.send(0, atd);
		}
		std::string answer;
		std::string r = dte.wait_code(1, fax_result(), 30, &answer);
		/* (ANSWER_VOICE: B takes the call in voice mode, +VLS=1's
		   OK first; with +FAA=1 its CONNECT follows the caller's
		   CNG) */
		for (int n = 0; r == "OK" && !env("ANSWER_VOICE").empty() &&
			     n < 3; n++) {
			std::string more;
			r = dte.wait_code(1, fax_result(), 30, &more);
			answer += more;
		}
		say("B: ATA -> %s\n", r.empty() ? "None" : r.c_str());
		if (r != "CONNECT")
			fail("answer");
		/* ANSWER_B: what B says before it (adaptive answer: FAX) */
		if (!env("ANSWER_B").empty() &&
		    answer.find(env("ANSWER_B")) == std::string::npos)
			fail("B's answer has no " + env("ANSWER_B") + ": " +
			     show(answer));
		std::string num = "   4321 555 1+";
		std::reverse(num.begin(), num.end());
		num.resize(20, ' ');
		std::string csi = std::string("\xff\x03\x40", 3) + num;
		std::string dis("\xff\x13\x80\x00\xce\xf4\x80\x80\x81\x80\x80"
				"\x80\x18", 13);
		std::string dcs("\xff\x13\x83\x00\xc6\x74", 6);
		fax.send_frames(1, { csi, dis });
		std::string before;
		r = dte.wait_code(0, fax_result(), 30, &before);
		/* +FCERROR (T.31 8.3.6): the dial's +FRH heard a carrier that
		   is not V.21's flags (the signals of B's adaptive answer
		   before its DIS).  A DTE gives +FRH=3 again */
		for (int n = 0; n < 20 && r == "ERROR" && before.size() >= 3 &&
			     before.compare(before.size() - 3, 3, "+FC") == 0;
		     n++) {
			say("A: ATD -> +FCERROR, AT+FRH=3 again\n");
			dte.send(0, "AT+FRH=3\r");
			r = dte.wait_code(0, fax_result(), 30, &before);
		}
		say("A: ATD -> %s\n", r.empty() ? "None" : r.c_str());
		if (r != "CONNECT")
			fail("dial");
		if (fax.recv_frames(0) != std::vector<std::string>{ csi, dis })
			fail("A did not get CSI, DIS");

		/* DCS + TCF */
		fax.exchange(0, 1, { dcs });
		dte.send(1, "AT+FRM=" + std::to_string(long_mod) + "\r");
		if (fax.cmd(0, "AT+FTS=8") != "OK")
			fail("FTS");
		r = fax.cmd(0, "AT+FTM=" + std::to_string(long_mod),
			    &fax_result(), 10);
		if (r != "CONNECT")
			fail("A FTM: " + r);
		std::string tcf(bps * 3 / 2 / 8, '\0');
		dte.send(0, shield(tcf));
		r = dte.wait_code(1, fax_result(), 10);
		say("B: AT+FRM=%d -> %s\n", long_mod,
		    r.empty() ? "None" : r.c_str());
		if (r != "CONNECT")
			fail("B FRM");
		std::string data = fax.recv_until_etx(1, 60, &r, nullptr);
		std::string ra = dte.wait_code(0, fax_result(), 10);
		/* like a T.30 receiver: the longest run of zeros */
		size_t run = 0, cur = 0;
		for (char c : data) {
			cur = c == 0 ? cur + 1 : 0;
			run = std::max(run, cur);
		}
		say("A: TCF sent -> %s, B: TCF %zu/%zu bytes, %zu zeros in a "
		    "row -> %s\n", ra.empty() ? "None" : ra.c_str(),
		    data.size(), tcf.size(), run,
		    r.empty() ? "None" : r.c_str());
		if (!env("SHOW_TCF").empty()) {
			say("non-zero TCF bytes:");
			int shown = 0;
			for (size_t k = 0; k < data.size() && shown < 60; k++)
				if (data[k]) {
					say(" (%zu, 0x%x)", k,
					    (unsigned char)data[k]);
					shown++;
				}
			say("\n");
		}
		if (run < tcf.size() * 2 / 3)
			fail("TCF");

		/* CFR */
		fax.exchange(1, 0, { std::string("\xff\x13\x84", 3) });

		/* the page */
		std::string page;
		unsigned long long x = mod;
		for (int i = 0; i < bps * 4 / 8; i++) {
			x = x * 6364136223846793005ull + 1442695040888963407ull;
			page += (char)(x >> 56);
		}
		dte.send(1, "AT+FRM=" + std::to_string(page_mod) + "\r");
		dte.pump(0.05);
		if (fax.cmd(0, "AT+FTS=8") != "OK")
			fail("FTS");
		r = fax.cmd(0, "AT+FTM=" + std::to_string(page_mod),
			    &fax_result(), 10);
		if (r != "CONNECT")
			fail("A FTM page: " + r);
		dte.send(0, shield(page));
		r = dte.wait_code(1, fax_result(), 10);
		say("B: AT+FRM=%d -> %s\n", page_mod,
		    r.empty() ? "None" : r.c_str());
		if (r != "CONNECT")
			fail("B FRM page");
		data = fax.recv_until_etx(1, 60, &r, nullptr);
		ra = dte.wait_code(0, fax_result(), 20);
		if (!record.empty()) {
			write_file(record + "/page.rx", data);
			write_file(record + "/page.tx", page);
		}
		/* the data is a bit stream: the page at any bit offset, where
		   its first 128 bits come with 8 wrong at most (one wrong bit
		   on the line is three after the descrambler; elsewhere some
		   64 are wrong).  The original library's V.17 receiver at
		   12000 bit/s may decide one point wrong near the start, as
		   anywhere in the page, which the error count takes. */
		std::vector<int> rb = bits(data), pb = bits(page);
		long i = -1;
		long lim = std::min<long>((long)rb.size() - 256, 4000);
		/* (and if the page's first octets came wrong, as from the ESS
		   modem's V.29 receiver now and then, by its next 128 bits: the
		   first 128 then left out of the page's check below) */
		long skip = 0;
		for (long w : { 0L, 128L })
			for (long k = w; k < lim + w && i < 0; k++) {
				int wrong = 0;
				for (int j = 0; j < 128 && wrong <= 8; j++)
					wrong += rb[k + j] != pb[w + j];
				if (wrong <= 8) {
					i = k - w;
					skip = w;
				}
			}
		long errs = -1;
		std::vector<long> pos;
		if (i >= 0) {
			errs = 0;
			for (size_t k = 0; k + i < rb.size() && k < pb.size(); k++)
				if (rb[k + i] != pb[k]) {
					errs++;
					pos.push_back(k);
				}
		}
		say("A: page sent -> %s, B: page %zu/%zu bytes at bit %ld, %ld "
		    "bits wrong -> %s\n", ra.empty() ? "None" : ra.c_str(),
		    data.size(), page.size(), i, errs,
		    r.empty() ? "None" : r.c_str());
		if (errs > 0) {
			say("wrong bits at");
			for (size_t k = 0; k < pos.size() && k < 10; k++)
				say(" %ld", pos[k]);
			say(" ... %ld of %zu\n", pos.back(), pb.size());
		}
		/* the end of the page may be cut short by the carrier going
		   off (a real page ends with RTC), and a page without ECM
		   survives a few bit errors (the original library makes some
		   even with itself) */
		const size_t tail = 64;
		if (i >= 0 && rb.size() - i + tail >= pb.size()) {
			size_t wrong = 0;
			for (size_t k = skip; k + tail < pb.size() &&
			     k + i < rb.size(); k++)
				wrong += rb[k + i] != pb[k];
			page_ok = wrong <= pb.size() / 1000;
		}

		/* EOP, MCF, DCN */
		fax.exchange(0, 1, { std::string("\xff\x13\x2f", 3) });
		fax.exchange(1, 0, { std::string("\xff\x13\x8c", 3) });
		if (fax.cmd(0, "AT+FTH=3", &fax_result(), 10) != "CONNECT")
			fail("A FTH DCN");
		fax.send_frames(0, { std::string("\xff\x13\xfb", 3) });
		for (int k = 0; k < 2; k++)
			fax.cmd(k, "ATH");
		say("call took %.1f s\n", dte.t() - t0);
		say("%s\n", page_ok ? "PASS" : "FAIL: page");
	} catch (const Fail &f) {
		say("FAIL: %s\n", f.msg.c_str());
		page_ok = false;
	}
	/* the line no longer waits for us: the relays run to the end */
	dte.gate = false;
	for (auto &x : m)
		x.stop(false);
	sleep_s(0.2);
	for (int &f : dte.fd)
		if (f >= 0) {
			close(f);
			f = -1;
		}
	close(ab.w);
	close(ba.w);
	/* the read ends the modems had (ra.r, rb.r): a relay stuck writing
	   to a modem that stopped reading gets EPIPE */
	for (size_t k = 4; k < fds.size(); k += 2) {
		close(fds[k]);
		fds[k] = -1;
	}
	for (auto &t : relays)
		t.join();
	for (size_t k = 2; k < fds.size(); k++)
		if (fds[k] >= 0)
			close(fds[k]);
	return page_ok;
}

} // namespace interop
