/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dmodem_bridge_test.cpp - the PBX modules' call (frontend/pbx/
 *    dmodem_bridge.c) answering several callers at once, every call
 *    connected to one server on a unix socket (as dmodem-login -serve or the
 *    BBS listen there): each call a connection of its own, its own
 *    header first, its bytes never another call's; and a server that
 *    takes no more connections costs a call its server, not the line
 *    for ever.  The same with the handoff (the modem's DTE passed to the
 *    server, SCM_RIGHTS): the server on the modem's bytes themselves
 *
 *    BRIDGE_DEBUG=<level>   libdmodem's log, and the bridge's.  (Not
 *                           DMODEM_DEBUG: the test runner sets that to 5
 *                           for each test, cmake/test_run.sh, and the
 *                           log of 16 modems at that level is too much
 *                           for ctest's pipe.  On macOS the modems then
 *                           wait on the pipe, and the calls do not end
 *                           in their 90 s)
 */

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "dmodem_bridge.h"

#define FRAME 160               /* 20 ms */

/* Linux: what a TCP socket has not sent yet (linux/sockios.h, which
   older headers do not have) */
#if defined(__linux__) && !defined(SIOCOUTQNSQ)
#define SIOCOUTQNSQ 0x894B
#endif

/* V.22: online in under 6 s of line time, which runs here far faster
   than the wall's */
static const char line_ms[] = "+MS=22";

static std::mutex log_mu;
static std::vector<std::string> log_lines;

/* the bridge's log: kept for the tests, printed with BRIDGE_DEBUG */
static void host_log(void *call, enum dmbridge_level level, const char *line)
{
	std::lock_guard<std::mutex> l(log_mu);
	log_lines.push_back(line);
	if (getenv("BRIDGE_DEBUG"))
		printf("[%s] %d %s\n", call ? (const char *)call : "-", level,
		       line);
}

/* yes, on or 1 */
static int host_is_true(const char *v)
{
	return !strcasecmp(v, "yes") || !strcasecmp(v, "on") ||
	       !strcmp(v, "1");
}

static std::mutex threads_mu;
static std::vector<std::thread> threads;

/* the bridge's threads (its connects, and the reaps of those it no
   longer waits for): kept to be joined, as a connect can end after its
   call and log then */
static int host_thread(void *(*fn)(void *), void *arg)
{
	std::lock_guard<std::mutex> l(threads_mu);
	threads.emplace_back(fn, arg);
	return 0;
}

/* the bridge's threads joined after the last test: before the log
   (log_lines) is destroyed, which a thread that logs late would
   otherwise use at the exit */
class JoinThreads : public ::testing::Environment {
public:
	/* each thread joined, those it started too */
	void TearDown() override
	{
		for (;;) {
			std::thread t;
			{
				std::lock_guard<std::mutex> l(threads_mu);
				if (threads.empty())
					return;
				t = std::move(threads.back());
				threads.pop_back();
			}
			t.join();
		}
	}
};
static ::testing::Environment *const join_threads =
	::testing::AddGlobalTestEnvironment(new JoinThreads);

static const struct dmbridge_host host = { host_log, host_is_true, nullptr,
					   nullptr, host_thread };

/* whether a line of the log has s */
static bool logged(const char *s)
{
	std::lock_guard<std::mutex> l(log_mu);
	for (auto &line : log_lines)
		if (line.find(s) != std::string::npos)
			return true;
	return false;
}

/* a socket path of the test's own */
static std::string socket_path(const char *name)
{
	const char *dir = getenv("TMPDIR");
	return std::string(dir && *dir ? dir : "/tmp") + "/dmbridge-" +
	       std::to_string(getpid()) + "-" + name;
}

/* a unix socket listening at path (backlog n); -1 on failure */
static int listen_at(const std::string &path, int n)
{
	struct sockaddr_un a = {};
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);

	a.sun_family = AF_UNIX;
	snprintf(a.sun_path, sizeof(a.sun_path), "%s", path.c_str());
	unlink(path.c_str());
	if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof(a)) ||
	    listen(fd, n)) {
		if (fd >= 0)
			close(fd);
		return -1;
	}
	return fd;
}

/* what came on fd into buf (as read()), and in *got a descriptor that
   came with it (SCM_RIGHTS), if one did */
static int recv_fd(int fd, char *buf, size_t size, int *got)
{
	struct msghdr m = {};
	struct iovec v = { buf, size };
	union {
		struct cmsghdr h;
		char b[CMSG_SPACE(sizeof(int))];
	} u;
	int n;

	m.msg_iov = &v;
	m.msg_iovlen = 1;
	m.msg_control = u.b;
	m.msg_controllen = sizeof(u.b);
	n = (int)recvmsg(fd, &m, 0);
	for (struct cmsghdr *c = CMSG_FIRSTHDR(&m); n >= 0 && c;
	     c = CMSG_NXTHDR(&m, c))
		if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS)
			memcpy(got, CMSG_DATA(c), sizeof(int));
	return n;
}

/* the server: as dmodem-login -serve, a connection for each call, served
   at once; its header read, then a greeting naming the call its header
   names, then each line back with that name in front, until a line
   "quit": "bye" then, and the session ends.  With handoff the modem's
   DTE comes with the header, and the caller's bytes are on it */
struct Server {
	bool handoff = false;
	std::atomic<int> fds{ 0 };      /* descriptors handed over */
	int ln = -1;
	std::atomic<bool> stop{ false };
	std::atomic<int> active{ 0 }, most{ 0 }, served{ 0 };
	std::mutex mu;
	std::set<std::string> callers;  /* the headers' DMODEM_CALLERID */
	std::vector<std::string> failures;
	std::vector<std::thread> conns;
	std::thread accepter;

	/* one connection, until the call hangs up */
	void serve(int fd)
	{
		std::string in, id;
		char buf[512];
		bool header = true, quit = false;
		int n, data = fd, passed = -1;

		served++;
		int now = ++active;
		for (int m = most; now > m && !most.compare_exchange_weak(m, now);)
			;
		while (!quit && (n = header && handoff ?
				 recv_fd(fd, buf, sizeof(buf), &passed) :
				 (int)read(data, buf, sizeof(buf))) > 0) {
			in.append(buf, n);
			if (header) {
				size_t end = in.find("\n\n");
				if (end == std::string::npos)
					continue;
				std::string h = in.substr(0, end + 1);
				in.erase(0, end + 2);
				size_t at = h.find("DMODEM_CALLERID=");
				if (at == std::string::npos) {
					fail("no DMODEM_CALLERID in [" + h + "]");
					break;
				}
				id = h.substr(at + 16, h.find('\n', at) - at - 16);
				{
					std::lock_guard<std::mutex> l(mu);
					if (!callers.insert(id).second)
						failures.push_back("caller " + id +
							" connected twice");
				}
				header = false;
				if (handoff) {
					if (passed < 0) {
						fail("caller " + id + ": no descriptor");
						break;
					}
					fds++;
					data = passed;
					/* the line's terminal: a session,
					   pppd, run on it */
					if (!isatty(data))
						fail("caller " + id + ": not a terminal");
					fcntl(data, F_SETFL,
					      fcntl(data, F_GETFL) & ~O_NONBLOCK);
					/* (what came after the header, on
					   the connection: nothing should) */
					if (!in.empty())
						fail("caller " + id + ": bytes on the connection");
				}
				std::string hello = "hello " + id + "\r\n";
				if (write(data, hello.data(), hello.size()) < 0)
					break;
			}
			size_t eol;
			while ((eol = in.find('\n')) != std::string::npos) {
				std::string line = id + ":" + in.substr(0, eol + 1);
				in.erase(0, eol + 1);
				if (line == id + ":quit\r\n") {
					line = "bye\r\n";
					quit = true;
				}
				if (write(data, line.data(), line.size()) < 0 || quit)
					break;
			}
		}
		active--;
		if (data != fd)
			close(data);
		close(fd);
	}

	/* a failure, for the test */
	void fail(const std::string &s)
	{
		std::lock_guard<std::mutex> l(mu);
		failures.push_back(s);
	}

	/* listening at path, accepting until stopped */
	bool start(const std::string &path)
	{
		ln = listen_at(path, 16);
		if (ln < 0)
			return false;
		accepter = std::thread([this] {
			while (!stop) {
				struct pollfd p = { ln, POLLIN, 0 };
				if (poll(&p, 1, 50) <= 0)
					continue;
				int fd = accept(ln, nullptr, nullptr);
				if (fd >= 0)
					conns.emplace_back(&Server::serve, this, fd);
			}
		});
		return true;
	}

	/* stopped, every connection ended */
	void end()
	{
		stop = true;
		if (accepter.joinable())
			accepter.join();
		for (auto &t : conns)
			t.join();
		if (ln >= 0)
			close(ln);
	}
};

/* one call: the caller's modem dials the bridge's, which answers and,
   once online, connects the call to the server */
struct Call {
	int id;
	std::string name;
	const struct dmbridge_profile *p;
	std::atomic<int> *ready;        /* the calls through to the server */
	int calls;                      /* how many there are */
	bool quit = false;              /* the caller ends it by "quit" */
	const char *status = "";
	std::string got;                /* what the caller's DTE received */
	std::vector<std::string> failures;
};

/* fd non-blocking */
static void nonblock(int fd)
{
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
}

/* a call's thread: up to 90 s; the caller waits for the
   server's greeting, sends a line and waits for it back, then holds the
   line until every call has had its greeting (so that they all are on
   the server at once) and hangs up */
static void run_call(Call *k)
{
	struct dmbridge_call c;
	struct dmodem_config cfg = {};
	struct dmodem *a;
	int sa[2];
	short ab[FRAME] = { 0 }, ba[FRAME] = { 0 }, oa[FRAME], ob[FRAME];
	char init[64], buf[512];
	std::string cid = std::to_string(k->id);
	std::string hello = "hello " + cid + "\r\n";
	std::string ping = "ping " + cid + "\r\n";
	std::string pong = cid + ":" + ping;
	const char *env[] = { "DMODEM_CALLERID", cid.c_str(), "DMODEM_RATE",
			      "", nullptr };
	bool greeted = false, pinged = false, ponged = false;
	bool hung_up = false;
	enum dmbridge_event ev = DMBRIDGE_RUN;
	int n;

	socketpair(AF_UNIX, SOCK_STREAM, 0, sa);
	nonblock(sa[0]);
	nonblock(sa[1]);
	snprintf(init, sizeof(init), "ATE0Q1X3%s\r", line_ms);
	cfg.init = init;
	cfg.law = DMODEM_LAW_ULAW;
	cfg.name = "caller";
	cfg.dte_fd = sa[0];
	a = dmodem_create(&cfg);

	dmbridge_call_init(&c);
	if (dmbridge_call_start(&c, &host, (void *)k->name.c_str(), k->p,
				k->name.c_str(), DMODEM_LAW_ULAW, 0)) {
		k->failures.push_back("dmbridge_call_start failed");
		ev = DMBRIDGE_END;
	} else
		dmodem_dial(a, "");

	/* (a time limit on the wall: a call through waits for the others,
	   eight modems on fewer cores) */
	auto until = std::chrono::steady_clock::now() + std::chrono::seconds(90);
	while (ev != DMBRIDGE_END && std::chrono::steady_clock::now() < until) {
		dmodem_process(a, ba, oa, FRAME);
		dmodem_process(c.d, ab, ob, FRAME);
		memcpy(ab, oa, sizeof(ab));
		memcpy(ba, ob, sizeof(ba));
		dmodem_poll_dte(a);
		ev = dmbridge_call_step(&c, FRAME);
		if (ev == DMBRIDGE_CONNECTED) {
			/* the connection's modulation and error correction
			   known with the rate */
			if (!c.modulation[0] || !c.protocol[0] ||
			    !c.compression[0])
				k->failures.push_back("no modulation, protocol "
						      "or compression");
			snprintf(buf, sizeof(buf), "%s", c.rate);
			env[3] = buf;
			ev = dmbridge_call_serve(&c, env);
		}
		while ((n = read(sa[1], buf, sizeof(buf))) > 0)
			k->got.append(buf, n);
		if (!greeted && k->got.find(hello) != std::string::npos) {
			greeted = true;
			(*k->ready)++;
		}
		if (greeted && !pinged) {
			pinged = write(sa[1], ping.data(), ping.size()) > 0;
		}
		if (pinged && k->got.find(pong) != std::string::npos)
			ponged = true;
		/* the server is real time, the line here faster: a little
		   wall time for each frame while the server has work */
		if (c.connecting >= 0 || (greeted && *k->ready < k->calls))
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		if (ponged && *k->ready >= k->calls && !hung_up) {
			if (k->quit) {
				ssize_t w = write(sa[1], "quit\r\n", 6);
				(void)w;
			} else {
				dmodem_hangup(a);
			}
			hung_up = true;
		}
	}
	if (ev != DMBRIDGE_END) {
		dmbridge_call_hangup(&c);
		k->status = "(still up)";
	} else
		k->status = c.status;
	dmbridge_call_end(&c);
	dmodem_destroy(a);
	close(sa[0]);
	close(sa[1]);
	if (!k->p->header)
		return;
	/* nothing of another call's: the greeting and the echo are this
	   call's alone */
	for (size_t at = 0; (at = k->got.find("hello ", at)) != std::string::npos; at++)
		if (k->got.compare(at, hello.size(), hello))
			k->failures.push_back("another call's greeting: [" +
					      k->got + "]");
	if (!ponged)
		k->failures.push_back("no echo; got [" + k->got + "]");
	if (k->quit && k->got.find("bye\r\n") == std::string::npos)
		k->failures.push_back("no bye; got [" + k->got + "]");
}

/* the bridge's profile for a server at path: mode unix, the header,
   V.22, timeout s, and the handoff if handoff */
static void unix_profile(struct dmbridge_profile *p, const std::string &path,
			 int timeout, bool handoff = false)
{
	dmbridge_profile_init(p);
	ASSERT_TRUE(dmbridge_profile_option(&host, p, "test", "mode", "unix"));
	ASSERT_TRUE(dmbridge_profile_option(&host, p, "test", "path", path.c_str()));
	ASSERT_TRUE(dmbridge_profile_option(&host, p, "test", "header", "yes"));
	ASSERT_TRUE(dmbridge_profile_option(&host, p, "test", "init", line_ms));
	if (handoff) {
		ASSERT_TRUE(dmbridge_profile_option(&host, p, "test", "handoff", "yes"));
	}
	p->timeout = timeout;
	ASSERT_EQ(dmbridge_profile_check(&host, p, "test"), 0);
}

class Bridge : public testing::Test {
protected:
	/* libdmodem, its log as BRIDGE_DEBUG says; a write to a gone
	   server an error, not the end of the test (as the PBXs have it) */
	void SetUp() override
	{
		dmodem_init();
		if (getenv("BRIDGE_DEBUG"))
			dmodem_set_debug(atoi(getenv("BRIDGE_DEBUG")));
		signal(SIGPIPE, SIG_IGN);
		std::lock_guard<std::mutex> l(log_mu);
		log_lines.clear();
	}
};

/* eight calls at once to one server, with the handoff or not; every
   failure of each, and of the server */
static void many_callers(bool handoff)
{
	const int calls = 8;
	std::string path = socket_path("many");
	struct dmbridge_profile p;
	Server srv;
	std::atomic<int> ready{ 0 };
	std::vector<Call> k(calls);
	std::vector<std::thread> th;

	srv.handoff = handoff;
	ASSERT_TRUE(srv.start(path)) << path << ": " << strerror(errno);
	unix_profile(&p, path, 20, handoff);
	for (int i = 0; i < calls; i++) {
		k[i].id = 100 + i;
		k[i].name = "call" + std::to_string(i);
		k[i].p = &p;
		k[i].ready = &ready;
		k[i].calls = calls;
		k[i].quit = handoff && i % 2;   /* half end it on the server */
		th.emplace_back(run_call, &k[i]);
	}
	for (auto &t : th)
		t.join();
	srv.end();
	unlink(path.c_str());

	for (auto &c : k) {
		for (auto &f : c.failures)
			ADD_FAILURE() << c.name << ": " << f;
		EXPECT_STREQ(c.status, c.quit ? "LOCAL" : "REMOTE") << c.name;
	}
	for (auto &f : srv.failures)
		ADD_FAILURE() << "server: " << f;
	EXPECT_EQ(srv.served, calls) << "connections to the server";
	EXPECT_EQ((int)srv.callers.size(), calls) << "distinct headers";
	EXPECT_EQ(srv.most, calls) << "calls on the server at once";
	EXPECT_EQ(srv.fds, handoff ? calls : 0) << "modems' DTEs handed over";
	if (handoff) {
		EXPECT_FALSE(logged("not sent at the hangup"));
	}
}

/* eight callers at once on one server's unix socket: each a connection of
   its own with its own header, all of them on the server together, every
   call's bytes its own; each call ends when its caller hangs up */
TEST_F(Bridge, ManyCallersOneUnixServer)
{
	many_callers(false);
}

/* the same with the handoff: each call's modem DTE passed to the server
   with its header, the bytes between the caller and the server through
   no one; half the calls end by the caller hanging up (REMOTE), half by
   the server ending the session (LOCAL, its last line delivered) */
TEST_F(Bridge, ManyCallersHandedOver)
{
	many_callers(true);
}

/* handoff with what cannot have it: mode tcp, or no header */
TEST_F(Bridge, HandoffNeedsUnixAndHeader)
{
	struct dmbridge_profile p;

	dmbridge_profile_init(&p);
	dmbridge_profile_option(&host, &p, "t", "host", "localhost");
	dmbridge_profile_option(&host, &p, "t", "port", "23");
	dmbridge_profile_option(&host, &p, "t", "header", "yes");
	dmbridge_profile_option(&host, &p, "t", "handoff", "yes");
	EXPECT_EQ(dmbridge_profile_check(&host, &p, "t"), -1);
	dmbridge_profile_option(&host, &p, "t", "mode", "unix");
	dmbridge_profile_option(&host, &p, "t", "path", "/x");
	EXPECT_EQ(dmbridge_profile_check(&host, &p, "t"), 0);
	dmbridge_profile_option(&host, &p, "t", "header", "no");
	EXPECT_EQ(dmbridge_profile_check(&host, &p, "t"), -1);
}

/* a server that has stopped taking connections (its listen queue full):
   the call ends (ERROR) at the profile's timeout, the line not held */
TEST_F(Bridge, ServerThatTakesNoMore)
{
	std::string path = socket_path("full");
	struct dmbridge_profile p;
	std::vector<int> queued;
	std::atomic<int> ready{ 0 };
	Call k;
	int ln = listen_at(path, 0);

	ASSERT_GE(ln, 0) << path << ": " << strerror(errno);
	bool full = false;

	/* connections it never accepts until its queue takes no more */
	for (int i = 0; i < 64; i++) {
		struct sockaddr_un a = {};
		int fd = socket(AF_UNIX, SOCK_STREAM, 0);
		a.sun_family = AF_UNIX;
		snprintf(a.sun_path, sizeof(a.sun_path), "%s", path.c_str());
		nonblock(fd);
		if (connect(fd, (struct sockaddr *)&a, sizeof(a))) {
			close(fd);
			full = true;
			break;
		}
		queued.push_back(fd);
	}
	if (!full) {
		/* (macOS: a unix socket's queue takes every connection, and
		   the call's connect with them) */
		for (int fd : queued)
			close(fd);
		close(ln);
		unlink(path.c_str());
		GTEST_SKIP() << "the listen queue never filled";
	}
	unix_profile(&p, path, 10);
	k.id = 1;
	k.name = "full";
	k.p = &p;
	k.ready = &ready;
	k.calls = 1;
	auto t0 = std::chrono::steady_clock::now();
	run_call(&k);
	double s = std::chrono::duration<double>(
		std::chrono::steady_clock::now() - t0).count();
	for (int fd : queued)
		close(fd);
	close(ln);
	unlink(path.c_str());

	EXPECT_STREQ(k.status, "ERROR");
	EXPECT_TRUE(logged("cannot connect to") ||
		    logged("did not take the call"));
	EXPECT_LT(s, 30.0) << "seconds for the call to end";
}

/*
 *    voice: a person to the profile's extension, back to data, DSVD
 */

/* a voice profile: a server at path as unix_profile(), voice to 200 at
   default, listening listen s; DSVD and ASVD's voice there too if dsvd */
static void voice_profile(struct dmbridge_profile *p, const std::string &path,
			  int listen, bool dsvd)
{
	unix_profile(p, path, 30);
	ASSERT_TRUE(dmbridge_profile_option(&host, p, "t", "voice", "200@default"));
	ASSERT_TRUE(dmbridge_profile_option(&host, p, "t", "voice-listen",
					    std::to_string(listen).c_str()));
	ASSERT_TRUE(dmbridge_profile_option(&host, p, "t", "voice_dsvd",
					    dsvd ? "yes" : "no"));
}

/* a frame of a voice (a pitch moving 100 to 250 Hz, its harmonics),
   at sample i of the call */
static void speech(short *x, long i)
{
	static double ph;
	for (int k = 0; k < FRAME; k++, i++) {
		double t = (double)i / DMODEM_RATE, v = 0;
		double pitch = 175 + 75 * sin(2 * M_PI * t / 0.8);
		ph += 2 * M_PI * pitch / DMODEM_RATE;
		for (int h = 1; h * pitch < 3500; h++)
			v += 3000.0 / h * sin(h * ph);
		x[k] = (short)v;
	}
}

/* a frame of V.25's calling tone (1300 Hz) */
static void calling_tone(short *x, long i)
{
	for (int k = 0; k < FRAME; k++, i++)
		x[k] = (short)(6000 * sin(2 * M_PI * 1300 * i / DMODEM_RATE));
}

/* a person calls: speaking into the silent line, the call goes to the
   voice leg (VOICE) well before the modem would answer; there the
   caller's speech is nothing, its modem's calling tone is DATA; after
   dmbridge_call_resume() the modem answers on the same call and the
   caller's modem (dialling now) connects to the server */
TEST_F(Bridge, PersonToExtensionThenData)
{
	std::string path = socket_path("voice");
	struct dmbridge_profile p;
	struct dmbridge_call c;
	Server srv;
	short in[FRAME], out[FRAME], oa[FRAME];
	long i = 0;
	enum dmbridge_event ev = DMBRIDGE_RUN;

	ASSERT_TRUE(srv.start(path));
	voice_profile(&p, path, 3, false);
	dmbridge_call_init(&c);
	ASSERT_EQ(dmbridge_call_start(&c, &host, (void *)"v", &p, "v",
				      DMODEM_LAW_ULAW, 0), 0);
	/* listening: the modem silent */
	for (; i < 3L * DMODEM_RATE && ev == DMBRIDGE_RUN; i += FRAME) {
		speech(in, i);
		dmodem_process(c.d, in, out, FRAME);
		for (short s : out)
			ASSERT_EQ(s, 0) << "the modem spoke while listening";
		ev = dmbridge_call_step(&c, FRAME);
	}
	ASSERT_EQ(ev, DMBRIDGE_VOICE);
	EXPECT_LT(i, DMODEM_RATE) << "samples before the voice leg";
	EXPECT_STREQ(c.status, "VOICE");

	/* the voice leg: speech goes on, then a calling tone */
	for (long end = i + 2L * DMODEM_RATE; i < end; i += FRAME) {
		speech(in, i);
		dmodem_process(c.d, in, out, FRAME);
		ASSERT_EQ(dmbridge_voice_step(&c, FRAME), DMBRIDGE_RUN);
	}
	ev = DMBRIDGE_RUN;
	for (long end = i + DMODEM_RATE; i < end && ev == DMBRIDGE_RUN;
	     i += FRAME) {
		calling_tone(in, i);
		dmodem_process(c.d, in, out, FRAME);
		ev = dmbridge_voice_step(&c, FRAME);
	}
	ASSERT_EQ(ev, DMBRIDGE_DATA);

	/* back to data: the modem answers, the caller's modem dials */
	ASSERT_EQ(dmbridge_call_resume(&c), 0);
	struct dmodem_config cfg = {};
	int sa[2];
	char init[64];
	socketpair(AF_UNIX, SOCK_STREAM, 0, sa);
	nonblock(sa[0]);
	snprintf(init, sizeof(init), "ATE0Q1X3%s\r", line_ms);
	cfg.init = init;
	cfg.law = DMODEM_LAW_ULAW;
	cfg.name = "caller";
	cfg.dte_fd = sa[0];
	struct dmodem *a = dmodem_create(&cfg);
	dmodem_dial(a, "");
	memset(in, 0, sizeof(in));
	const char *env[] = { "DMODEM_CALLERID", "1", nullptr };
	ev = DMBRIDGE_RUN;
	for (int f = 0; f < 30 * 50 && ev != DMBRIDGE_END &&
	     ev != DMBRIDGE_CONNECTED; f++) {
		dmodem_process(a, out, oa, FRAME);
		dmodem_process(c.d, oa, out, FRAME);
		ev = dmbridge_call_step(&c, FRAME);
	}
	EXPECT_EQ(ev, DMBRIDGE_CONNECTED);
	if (ev == DMBRIDGE_CONNECTED)
		dmbridge_call_serve(&c, env);
	dmbridge_call_hangup(&c);
	dmbridge_call_end(&c);
	dmodem_destroy(a);
	close(sa[0]);
	close(sa[1]);
	srv.end();
	unlink(path.c_str());
}

/* a modem calls a voice profile: it sends nothing before an answer tone,
   so the line is quiet until the listening ends; then the modem answers
   and they connect, with no voice leg */
TEST_F(Bridge, ModemCallerToVoiceProfile)
{
	std::string path = socket_path("vmodem");
	struct dmbridge_profile p;
	std::atomic<int> ready{ 0 };
	Server srv;
	Call k;

	ASSERT_TRUE(srv.start(path));
	voice_profile(&p, path, 2, false);
	k.id = 7;
	k.name = "vmodem";
	k.p = &p;
	k.ready = &ready;
	k.calls = 1;
	run_call(&k);
	srv.end();
	unlink(path.c_str());
	for (auto &f : k.failures)
		ADD_FAILURE() << f;
	EXPECT_STREQ(k.status, "REMOTE");
	EXPECT_FALSE(logged("a person is calling"));
	EXPECT_TRUE(logged("the modem answers"));
}

/* the caller's side of a DSVD voice channel: its state, a tone it
   speaks, what it hears */
struct Phone {
	int on = 0, opened = 0;
	long said = 0;
	double heard = 0;
};

/* a DSVD caller (V.8 bis, DSVD offered, a voice path of its own) and the
   bridge with DSVD to the extension: online, the caller's voice channel
   opening is DSVD_OPEN; its speech comes out of dmbridge_dsvd_ear(), the
   extension's (dmbridge_dsvd_mic()) reaches it; dmbridge_dsvd_close()
   closes the channel at both ends and the data goes on */
TEST_F(Bridge, DsvdVoiceToExtension)
{
	std::string path = socket_path("dsvd");
	struct dmbridge_profile p;
	struct dmbridge_call c;
	Server srv;
	Phone ph;
	struct dmodem_voice v = {};
	struct dmodem_config cfg = {};
	short ab[FRAME] = {}, ba[FRAME] = {}, oa[FRAME], ob[FRAME];
	int sa[2];
	enum dmbridge_event ev = DMBRIDGE_RUN;
	const char *env[] = { "DMODEM_CALLERID", "9", nullptr };

	ASSERT_TRUE(srv.start(path));
	voice_profile(&p, path, 3, true);
	/* (the modulation V.8 picks: two D-Modems on G.711, V.91) */
	p.init[0] = '\0';
	socketpair(AF_UNIX, SOCK_STREAM, 0, sa);
	nonblock(sa[0]);
	nonblock(sa[1]);
	cfg.init = "ATE0Q1X3+A8E=1,1,,1+DSVD=1\r";
	cfg.law = DMODEM_LAW_ULAW;
	cfg.name = "dsvd-caller";
	cfg.dte_fd = sa[0];
	struct dmodem *a = dmodem_create(&cfg);
	v.state = [](void *arg, int on) {
		Phone *q = (Phone *)arg;
		q->on = on;
		q->opened += on;
	};
	v.mic = [](void *arg, int16_t *pcm, int n) {
		Phone *q = (Phone *)arg;
		for (int k = 0; k < n; k++, q->said++)
			pcm[k] = (int16_t)(8000 * sin(2 * M_PI * 440 *
						    q->said / DMODEM_RATE));
		return n;
	};
	v.ear = [](void *arg, const int16_t *pcm, int n) {
		Phone *q = (Phone *)arg;
		for (int k = 0; k < n; k++)
			q->heard += (double)pcm[k] * pcm[k];
	};
	v.arg = &ph;
	dmodem_set_voice(a, &v);

	dmbridge_call_init(&c);
	ASSERT_EQ(dmbridge_call_start(&c, &host, (void *)"d", &p, "d",
				      DMODEM_LAW_ULAW, 0), 0);
	dmodem_dial(a, "");
	int16_t pcm[FRAME];
	double ext_heard = 0;
	bool opened = false, closed = false;
	long frames_open = 0;
	for (int f = 0; f < 90 * 50 && ev != DMBRIDGE_END; f++) {
		dmodem_process(a, ba, oa, FRAME);
		dmodem_process(c.d, ab, ob, FRAME);
		memcpy(ab, oa, sizeof(ab));
		memcpy(ba, ob, sizeof(ba));
		dmodem_poll_dte(a);
		ev = dmbridge_call_step(&c, FRAME);
		if (ev == DMBRIDGE_CONNECTED)
			ev = dmbridge_call_serve(&c, env);
		ASSERT_NE(ev, DMBRIDGE_VOICE) << "a modem taken for a person";
		if (ev == DMBRIDGE_DSVD_OPEN)
			opened = true;
		if (ev == DMBRIDGE_DSVD_CLOSED)
			ADD_FAILURE() << "closed before we closed it";
		if (!opened || closed)
			continue;
		/* the extension: hears the caller, speaks a tone */
		int n = dmbridge_dsvd_ear(&c, pcm, FRAME);
		for (int k = 0; k < n; k++)
			ext_heard += (double)pcm[k] * pcm[k];
		for (int k = 0; k < FRAME; k++)
			pcm[k] = (int16_t)(8000 * sin(2 * M_PI * 1000 *
				(frames_open * FRAME + k) / DMODEM_RATE));
		dmbridge_dsvd_mic(&c, pcm, FRAME);
		/* 3 s of talk, then the extension hangs up */
		if (++frames_open == 150) {
			dmbridge_dsvd_close(&c);
			closed = true;
		}
		if (closed)
			break;
	}
	ASSERT_TRUE(opened) << "no voice channel";
	EXPECT_TRUE(closed);
	EXPECT_EQ(ph.opened, 1);
	EXPECT_GT(ext_heard, 1e9) << "the extension heard the caller";
	EXPECT_GT(ph.heard, 1e9) << "the caller heard the extension";
	/* the close reaches the caller; the data goes on */
	for (int f = 0; f < 100; f++) {
		dmodem_process(a, ba, oa, FRAME);
		dmodem_process(c.d, ab, ob, FRAME);
		memcpy(ab, oa, sizeof(ab));
		memcpy(ba, ob, sizeof(ba));
		ev = dmbridge_call_step(&c, FRAME);
		EXPECT_NE(ev, DMBRIDGE_END);
		EXPECT_NE(ev, DMBRIDGE_DSVD_CLOSED);
	}
	EXPECT_EQ(ph.on, 0) << "the caller's voice channel still open";
	struct dmodem_status st;
	dmodem_status(c.d, &st);
	EXPECT_EQ(st.link, DMODEM_ONLINE);
	dmbridge_call_hangup(&c);
	dmbridge_call_end(&c);
	dmodem_destroy(a);
	close(sa[0]);
	close(sa[1]);
	srv.end();
	unlink(path.c_str());
}

/* exec: the program's control channel on its descriptor 3
   (DMODEM_CONTROL=3).  A feature read (X2UP=1) in a call that is on
   with V.42 is OK; enable and disable of one bit, and a line that is no
   command, are ERROR.  The program tells the caller what it got */
TEST_F(Bridge, ExecControlChannel)
{
	struct dmbridge_profile p;
	struct dmbridge_call c;
	struct dmodem_config cfg = {};
	struct dmodem *a;
	int sa[2], n;
	short ab[FRAME] = { 0 }, ba[FRAME] = { 0 }, oa[FRAME], ob[FRAME];
	char init[64], buf[512];
	const char *env[] = { "DMODEM_CALLERID", "7", nullptr };
	const char *want = "ctl 3 OK ERROR ERROR";
	enum dmbridge_event ev = DMBRIDGE_RUN;
	std::string got;

	dmbridge_profile_init(&p);
	ASSERT_TRUE(dmbridge_profile_option(&host, &p, "test", "mode", "exec"));
	ASSERT_TRUE(dmbridge_profile_option(&host, &p, "test", "command",
		"printf 'X2UP=1\\nX2UP=2,4,4\\r\\nPING\\n' >&3; "
		"read a <&3; read b <&3; read c <&3; "
		"echo \"ctl $DMODEM_CONTROL $a $b $c\"; sleep 5"));
	ASSERT_TRUE(dmbridge_profile_option(&host, &p, "test", "init", line_ms));
	p.timeout = 20;
	ASSERT_EQ(dmbridge_profile_check(&host, &p, "test"), 0);

	socketpair(AF_UNIX, SOCK_STREAM, 0, sa);
	nonblock(sa[0]);
	nonblock(sa[1]);
	snprintf(init, sizeof(init), "ATE0Q1X3%s\r", line_ms);
	cfg.init = init;
	cfg.law = DMODEM_LAW_ULAW;
	cfg.name = "caller";
	cfg.dte_fd = sa[0];
	a = dmodem_create(&cfg);
	dmbridge_call_init(&c);
	ASSERT_EQ(dmbridge_call_start(&c, &host, (void *)"exec", &p, "exec",
				      DMODEM_LAW_ULAW, 0), 0);
	dmodem_dial(a, "");

	auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
	while (ev != DMBRIDGE_END && std::chrono::steady_clock::now() < until &&
	       got.find(want) == std::string::npos) {
		dmodem_process(a, ba, oa, FRAME);
		dmodem_process(c.d, ab, ob, FRAME);
		memcpy(ab, oa, sizeof(ab));
		memcpy(ba, ob, sizeof(ba));
		dmodem_poll_dte(a);
		ev = dmbridge_call_step(&c, FRAME);
		if (ev == DMBRIDGE_CONNECTED)
			ev = dmbridge_call_serve(&c, env);
		while ((n = read(sa[1], buf, sizeof(buf))) > 0)
			got.append(buf, n);
		if (c.pid > 0)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	EXPECT_NE(got.find(want), std::string::npos) << "got [" << got << "]";
	EXPECT_TRUE(logged("control: X2UP=1: OK"));
	EXPECT_TRUE(logged("control: X2UP=2,4,4: ERROR"));
	if (ev != DMBRIDGE_END)
		dmbridge_call_hangup(&c);
	dmbridge_call_end(&c);
	dmodem_destroy(a);
	close(sa[0]);
	close(sa[1]);
}

/* a caller's modem and the bridge's modem on one line, the bridge's
   server a program that writes nothing (exec, sleep): the test puts
   the server's bytes in the bridge's DTE itself.  With a path, the
   server is a unix socket at path (no header) that the test serves */
struct LinePair {
	struct dmbridge_profile p;
	struct dmbridge_call c;
	struct dmodem *a = nullptr;
	int sa[2] = { -1, -1 };
	short ab[FRAME] = { 0 }, ba[FRAME] = { 0 }, oa[FRAME], ob[FRAME];
	std::string got;                /* what the caller's DTE received */
	bool cut = false;               /* the caller's audio gone */
	/* more of the caller's init (after line_ms), as "+DSZ=0" */
	const char *caller_init = "";
	enum dmbridge_event ev = DMBRIDGE_RUN;

	/* the profile (init and answer as given; the server at
	   127.0.0.1:port, at the unix socket path, or with neither the
	   program), the two modems, the call started */
	void start(const char *init_cmd, const char *answer,
		   const char *path = nullptr, const char *port = nullptr)
	{
		struct dmodem_config cfg = {};
		static char init[64];

		dmbridge_profile_init(&p);
		if (port) {
			ASSERT_TRUE(dmbridge_profile_option(&host, &p, "test",
							    "mode", "tcp"));
			ASSERT_TRUE(dmbridge_profile_option(&host, &p, "test",
							    "host", "127.0.0.1"));
			ASSERT_TRUE(dmbridge_profile_option(&host, &p, "test",
							    "port", port));
		} else if (path) {
			ASSERT_TRUE(dmbridge_profile_option(&host, &p, "test",
							    "mode", "unix"));
			ASSERT_TRUE(dmbridge_profile_option(&host, &p, "test",
							    "path", path));
		} else {
			ASSERT_TRUE(dmbridge_profile_option(&host, &p, "test",
							    "mode", "exec"));
			ASSERT_TRUE(dmbridge_profile_option(&host, &p, "test",
							    "command", "sleep 30"));
		}
		ASSERT_TRUE(dmbridge_profile_option(&host, &p, "test", "init",
						    init_cmd));
		ASSERT_TRUE(dmbridge_profile_option(&host, &p, "test",
						    "answer", answer));
		p.timeout = 20;
		ASSERT_EQ(dmbridge_profile_check(&host, &p, "test"), 0);
		socketpair(AF_UNIX, SOCK_STREAM, 0, sa);
		nonblock(sa[0]);
		nonblock(sa[1]);
		snprintf(init, sizeof(init), "ATE0Q1X3%s%s\r", line_ms,
			 caller_init);
		cfg.init = init;
		cfg.law = DMODEM_LAW_ULAW;
		cfg.name = "caller";
		cfg.dte_fd = sa[0];
		a = dmodem_create(&cfg);
		ASSERT_NE(a, nullptr);
		dmbridge_call_init(&c);
		ASSERT_EQ(dmbridge_call_start(&c, &host, (void *)"line", &p,
					      "line", DMODEM_LAW_ULAW, 0), 0);
		dmodem_dial(a, "");
	}
	/* one frame of the line; with cut, the bridge's modem hears
	   silence (the carrier lost).  before_step: called just before
	   dmbridge_call_step() */
	void frame(const std::function<void()> &before_step = nullptr)
	{
		char buf[512];
		int n;
		const char *env[] = { "DMODEM_CALLERID", "1", nullptr };

		dmodem_process(a, ba, oa, FRAME);
		if (cut)
			memset(ab, 0, sizeof(ab));
		dmodem_process(c.d, ab, ob, FRAME);
		memcpy(ab, oa, sizeof(ab));
		memcpy(ba, ob, sizeof(ba));
		dmodem_poll_dte(a);
		if (before_step)
			before_step();
		ev = dmbridge_call_step(&c, FRAME);
		if (ev == DMBRIDGE_CONNECTED)
			ev = dmbridge_call_serve(&c, env);
		while ((n = read(sa[1], buf, sizeof(buf))) > 0)
			got.append(buf, n);
	}
	/* frames for ms of line time, while the call goes on */
	void run(int ms)
	{
		for (int t = 0; t < ms && ev != DMBRIDGE_END; t += 20)
			frame();
	}
	/* online, and the program started: true; false after 60 s of line
	   time */
	bool online()
	{
		for (int t = 0; t < 60000 && ev != DMBRIDGE_END; t += 20) {
			frame();
			if (c.online && c.pid > 0)
				return true;
		}
		return false;
	}
	/* the call and the modems ended */
	~LinePair()
	{
		if (ev != DMBRIDGE_END)
			dmbridge_call_hangup(&c);
		dmbridge_call_end(&c);
		dmodem_destroy(a);
		if (sa[0] >= 0)
			close(sa[0]);
		if (sa[1] >= 0)
			close(sa[1]);
	}
};

/* the carrier lost while the server's last bytes wait: what the server
   wrote to the modem's DTE (and what the bridge holds for it) when the
   link goes down is discarded, not read as commands; the modem stays
   on hook (no ATD) */
TEST_F(Bridge, LinkDownDiscardsServerBytes)
{
	LinePair l;
	struct dmodem_status st;
	bool put = false;

	l.start(line_ms, "ATA");
	ASSERT_TRUE(l.online());
	l.run(500);
	l.cut = true;
	for (int t = 0; t < 60000 && l.ev != DMBRIDGE_END; t += 20) {
		l.frame([&]() {
			dmodem_status(l.c.d, &st);
			if (put || st.link == DMODEM_ONLINE)
				return;
			/* the server's bytes, just as the link goes down */
			static const char cmd[] = "ATD\r";
			ASSERT_EQ(write(l.c.dte[1], cmd, 4), 4);
			memcpy(l.c.to_line.data, cmd, 4);
			l.c.to_line.len = 4;
			put = true;
		});
	}
	ASSERT_TRUE(put);
	EXPECT_EQ(l.ev, DMBRIDGE_END);
	EXPECT_STREQ(l.c.status, "REMOTE");
	EXPECT_EQ(l.c.to_line.len, 0);
	/* (a few more frames: the modem does not dial) */
	for (int i = 0; i < 50; i++) {
		dmodem_process(l.c.d, l.ab, l.ob, FRAME);
		dmbridge_call_step(&l.c, FRAME);
	}
	dmodem_status(l.c.d, &st);
	EXPECT_NE(st.link, DMODEM_CONNECTING);
	EXPECT_NE(st.link, DMODEM_ONLINE);
	EXPECT_FALSE(st.offhook);
	char b;
	EXPECT_EQ(read(l.c.dte[0], &b, 1), -1) << "bytes left in the DTE";
}

/* a TCP server on 127.0.0.1 (any port); its listening socket, the port
   in port; -1 on failure */
static int listen_tcp(std::string *port)
{
	struct sockaddr_in a = {};
	socklen_t len = sizeof(a);
	int fd = socket(AF_INET, SOCK_STREAM, 0);

	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof(a)) ||
	    listen(fd, 1) || getsockname(fd, (struct sockaddr *)&a, &len)) {
		if (fd >= 0)
			close(fd);
		return -1;
	}
	*port = std::to_string(ntohs(a.sin_port));
	return fd;
}

/* the server over a unix socket (false) or TCP (true) */
class BridgeAhead : public Bridge,
		    public testing::WithParamInterface<bool> {};

/* a server that writes as fast as the bridge takes its bytes (a ZMODEM
   sender, a file download), over a unix socket or TCP: the bridge is
   the modem's DTE as on a serial port with RTS/CTS, so it takes no more
   than the modem's DTE buffer (4 KB) holds, CTS off when it is full
   and on when it is half empty, as a modem's firmware does.  The
   server is then held back (the socket's flow control), and a caller's
   cancel stops the data in seconds, not minutes; the data still goes
   at the line's rate.  ahead: the bytes that the bridge took from the
   server and the caller has not yet got.  With TCP, the bridge's small
   receive window also keeps the bytes in the sockets few (issue #312) */
TEST_P(BridgeAhead, ServerHeldToTheLineRate)
{
	bool tcp = GetParam();
	/* (before the LinePair: its end needs a call that started) */
#ifndef SIOCOUTQNSQ
	if (tcp)
		GTEST_SKIP() << "no SIOCOUTQNSQ: the server's TCP queue "
				"cannot be told from the bridge's";
#endif
	std::string path = socket_path("ahead"), port;
	LinePair l;
	std::vector<char> block(4096);
	long long wrote = 0, ahead, most = 0, sockets = 0;
	size_t at_online = 0;
	int ln = tcp ? listen_tcp(&port) : listen_at(path, 1), s = -1, t;
	int queued, unsent;
	unsigned x = 12345;

	ASSERT_GE(ln, 0) << strerror(errno);
	nonblock(ln);
	/* (bytes that do not compress: V.42bis sends them as they are) */
	for (char &b : block) {
		x = x * 1103515245u + 12345u;
		b = (char)(x >> 16);
	}
	/* the caller as a modem of the time: V.42bis, not D-Modem's
	   zstd (whose encoder holds a block of its own) or V.44 */
	l.caller_init = "+DSZ=0+DS44=0";
	l.start(line_ms, "ATA", path.c_str(), tcp ? port.c_str() : nullptr);
	for (t = 0; t < 60000 && s < 0 && l.ev != DMBRIDGE_END; t += 20) {
		l.frame();
		s = accept(ln, nullptr, nullptr);
		if (s < 0)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	ASSERT_GE(s, 0) << "the bridge did not connect";
	nonblock(s);
	at_online = l.got.size();
	/* 30 s of line time, the server writing all it can */
	for (t = 0; t < 30000 && l.ev != DMBRIDGE_END; t += 20) {
		ssize_t n = write(s, block.data(), block.size());
		if (n > 0)
			wrote += n;
		l.frame();
		queued = unsent = 0;
		ASSERT_EQ(ioctl(l.c.fd, FIONREAD, &queued), 0);
#ifdef SIOCOUTQNSQ
		/* (what the server's TCP has not sent yet: not the
		   bridge's) */
		if (tcp) {
			ASSERT_EQ(ioctl(s, SIOCOUTQNSQ, &unsent), 0);
		}
#endif
		ahead = wrote - unsent - queued -
			(long long)(l.got.size() - at_online);
		if (ahead > most)
			most = ahead;
		if (queued > sockets)
			sockets = queued;
	}
	close(s);
	close(ln);
	if (!tcp)
		unlink(path.c_str());
	ASSERT_EQ(l.ev, DMBRIDGE_RUN);
	/* V.22, 1200 bit/s: 150 octets a second */
	long long got = (long long)(l.got.size() - at_online);
	/* the modem's DTE buffer, and LAPM's window (15 frames of 128) */
	EXPECT_LE(most, 4096 + 15 * 128) << "octets ahead of the line";
	EXPECT_TRUE(logged("CTS off: "));
	EXPECT_TRUE(logged("CTS on: "));
	EXPECT_GE(got, 150 * 30 / 2) << "octets to the caller in 30 s";
	/* (a unix socket's queue is the server's send buffer: the bridge
	   cannot make it smaller) */
	if (tcp) {
		EXPECT_LE(sockets, 16384) << "octets in the bridge's socket";
	}
}

INSTANTIATE_TEST_SUITE_P(Server, BridgeAhead, testing::Values(false, true),
			 [](const testing::TestParamInfo<bool> &i) {
				 return std::string(i.param ? "Tcp" : "Unix");
			 });

/* a profile whose init and answer set S2 to '+' (43): the bridge sets
   S2 to 255 again once online, thus the server's "+++" with guard
   times and the line after it go to the caller as data; the call
   stays up */
TEST_F(Bridge, ProfileCannotEnableEscape)
{
	LinePair l;
	struct dmodem_status st;

	l.start("+MS=22;S2=43", "ATS2=43A");
	ASSERT_TRUE(l.online());
	l.run(1200);
	l.got.clear();
	ASSERT_EQ(write(l.c.dte[1], "+++", 3), 3);
	l.run(2000);
	ASSERT_EQ(write(l.c.dte[1], "ATH\r", 4), 4);
	for (int t = 0; t < 10000 && l.got.size() < 7; t += 20)
		l.frame();
	EXPECT_EQ(l.got, "+++ATH\r");
	EXPECT_NE(l.ev, DMBRIDGE_END);
	dmodem_status(l.c.d, &st);
	EXPECT_EQ(st.link, DMODEM_ONLINE);
}

/* the modem lists of fax_modems and DMODEMFAXOPT(modems): res_fax's
   names, back as text */
TEST(BridgeFax, ModemLists)
{
	char t[32];
	EXPECT_EQ(dmbridge_fax_modems(""), 0);
	EXPECT_EQ(dmbridge_fax_modems("all"), 0);
	EXPECT_EQ(dmbridge_fax_modems("v17,v27,v29"),
		  DMODEM_FAX_V17 | DMODEM_FAX_V27 | DMODEM_FAX_V29);
	EXPECT_EQ(dmbridge_fax_modems("V29 v27"),
		  DMODEM_FAX_V27 | DMODEM_FAX_V29);
	EXPECT_EQ(dmbridge_fax_modems("v17,v34"), DMODEM_FAX_V17);
	EXPECT_EQ(dmbridge_fax_modems("v34"), -1);
	EXPECT_EQ(dmbridge_fax_modems("v22"), -1);
	dmbridge_fax_modems_text(DMODEM_FAX_V17 | DMODEM_FAX_V29, t,
				 sizeof(t));
	EXPECT_STREQ(t, "v17,v29");
	dmbridge_fax_modems_text(0, t, sizeof(t));
	EXPECT_STREQ(t, "v17,v27,v29");
	dmbridge_fax_modems_text(DMODEM_FAX_V27, t, sizeof(t));
	EXPECT_STREQ(t, "v27");
}

/* DMODEMFAXOPT(): the new items, a value not valid refused */
TEST(BridgeFax, FaxoptItems)
{
	struct dmbridge_fax f;
	dmbridge_fax_defaults(&f, "/tmp");
	EXPECT_EQ(dmbridge_faxopt(&host, &f, "modems", "v27"), 0);
	EXPECT_EQ(f.modems, DMODEM_FAX_V27);
	EXPECT_EQ(dmbridge_faxopt(&host, &f, "modems", "v99"), -1);
	EXPECT_EQ(f.modems, DMODEM_FAX_V27);
	EXPECT_EQ(dmbridge_faxopt(&host, &f, "headerinfo", "ACME | LTD"), 0);
	EXPECT_STREQ(f.header, "ACME | LTD");
	EXPECT_EQ(dmbridge_faxopt(&host, &f, "headerinfo",
				  std::string(64, 'x').c_str()), -1);
	EXPECT_EQ(dmbridge_fax_option(&host, &f, "fax_modems", "v17,v29"), 1);
	EXPECT_EQ(f.modems, DMODEM_FAX_V17 | DMODEM_FAX_V29);
	EXPECT_EQ(dmbridge_fax_option(&host, &f, "fax_header", "X"), 1);
	EXPECT_STREQ(f.header, "X");
}

/*
 *    the end of a V.34 call: the modem's goodbye on the line
 */

/* libdmodem's log lines, while a BridgeCleardown test runs */
static std::mutex dlog_mu;
static std::vector<std::string> dlog;

/* (dmodem_set_log's function) */
static void dlog_line(const char *line)
{
	std::lock_guard<std::mutex> l(dlog_mu);
	dlog.push_back(line);
	if (getenv("BRIDGE_DEBUG"))
		printf("%s", line);
}

/* the lines of libdmodem's log that have s */
static int dlogged_n(const char *s)
{
	std::lock_guard<std::mutex> l(dlog_mu);
	int n = 0;
	for (auto &line : dlog)
		n += line.find(s) != std::string::npos;
	return n;
}

/* whether a line of libdmodem's log has s */
static bool dlogged(const char *s)
{
	return dlogged_n(s) > 0;
}

/* Runs one V.34 call (+MS=34, with LAPM or without it) to a server at
   a unix socket. The server sends "bye". Then, if caller_ends is
   false, the server closes the connection (status LOCAL); else the
   caller's modem hangs up (status REMOTE). When drain is true, the
   module keeps the line after dmbridge_call_hangup() until
   dmbridge_call_drain() returns 0, as the PBX modules do. Returns the
   status and the caller modem's ATI11 text after the call. In
   *drained, it gives the samples that the drain took. */
static std::string v34_call_end(const char *link, bool caller_ends,
				bool drain, long *drained,
				const char *modulation = "+MS=34")
{
	std::string path = socket_path(drain ? "bye-d" : "bye");
	struct dmbridge_profile p;
	struct dmbridge_call c;
	struct dmodem_config cfg = {};
	struct dmodem_status st;
	struct dmodem *a;
	short ab[FRAME] = { 0 }, ba[FRAME] = { 0 }, oa[FRAME], ob[FRAME];
	char init[64], buf[512];
	std::string got, ms = std::string(modulation) + link;
	enum dmbridge_event ev = DMBRIDGE_RUN;
	bool hung_up = false;
	int sa[2], ln, n;
	long i;

	*drained = 0;
	ln = listen_at(path, 4);
	if (ln < 0)
		return "no listener";
	/* the server: "bye"; then the connection closed, or held until
	   the bridge closes it */
	std::thread srv([ln, caller_ends]() {
		int fd = accept(ln, nullptr, nullptr);
		char b[64];
		if (fd < 0)
			return;
		ssize_t w = write(fd, "bye\r\n", 5);
		(void)w;
		if (caller_ends) {
			while (read(fd, b, sizeof(b)) > 0)
				;
		}
		close(fd);
	});
	dmbridge_profile_init(&p);
	dmbridge_profile_option(&host, &p, "t", "mode", "unix");
	dmbridge_profile_option(&host, &p, "t", "path", path.c_str());
	dmbridge_profile_option(&host, &p, "t", "init", ms.c_str());
	p.timeout = 30;

	socketpair(AF_UNIX, SOCK_STREAM, 0, sa);
	nonblock(sa[0]);
	nonblock(sa[1]);
	snprintf(init, sizeof(init), "ATE0Q0X3%s\r", ms.c_str());
	cfg.init = init;
	cfg.law = DMODEM_LAW_ULAW;
	cfg.name = "caller";
	cfg.dte_fd = sa[0];
	a = dmodem_create(&cfg);
	dmbridge_call_init(&c);
	if (dmbridge_call_start(&c, &host, (void *)"bye", &p, "bye",
				DMODEM_LAW_ULAW, 0))
		ev = DMBRIDGE_END;
	else
		dmodem_dial(a, "");

	/* the call, up to 120 s of line time */
	for (i = 0; ev != DMBRIDGE_END && i < 120L * DMODEM_RATE;
	     i += FRAME) {
		dmodem_process(a, ba, oa, FRAME);
		dmodem_process(c.d, ab, ob, FRAME);
		memcpy(ab, oa, sizeof(ab));
		memcpy(ba, ob, sizeof(ba));
		dmodem_poll_dte(a);
		ev = dmbridge_call_step(&c, FRAME);
		if (ev == DMBRIDGE_CONNECTED)
			ev = dmbridge_call_serve(&c, nullptr);
		if (c.connecting >= 0)
			std::this_thread::sleep_for(
				std::chrono::milliseconds(1));
		while ((n = read(sa[1], buf, sizeof(buf))) > 0)
			got.append(buf, n);
		if (caller_ends && !hung_up &&
		    got.find("bye") != std::string::npos) {
			dmodem_hangup(a);
			hung_up = true;
		}
	}
	/* the module's hangup; with drain, the line kept for the goodbye */
	if (dmbridge_call_hangup(&c) && drain) {
		do {
			dmodem_process(a, ba, oa, FRAME);
			dmodem_process(c.d, ab, ob, FRAME);
			memcpy(ab, oa, sizeof(ab));
			memcpy(ba, ob, sizeof(ba));
			*drained += FRAME;
		} while (dmbridge_call_drain(&c, FRAME));
	}
	std::string status = c.status ? c.status : "";
	dmbridge_call_end(&c);
	/* the caller alone on the line now: silence, up to 10 s */
	memset(ba, 0, sizeof(ba));
	for (i = 0; i < 10L * DMODEM_RATE; i += FRAME) {
		dmodem_process(a, ba, oa, FRAME);
		dmodem_status(a, &st);
		if (!st.offhook)
			break;
	}
	while ((n = read(sa[1], buf, sizeof(buf))) > 0)
		got.append(buf, n);
	srv.join();
	close(ln);
	unlink(path.c_str());

	std::string res = "status " + status + "; ";
	if (got.find("bye") == std::string::npos)
		res += "no bye; ";
	if (got.find("NO CARRIER") == std::string::npos)
		res += "no NO CARRIER; ";
	n = write(sa[1], "ATI11\r", 6);
	(void)n;
	for (i = 0; i < DMODEM_RATE; i += FRAME) {
		dmodem_process(a, ba, oa, FRAME);
		dmodem_poll_dte(a);
	}
	std::string i11;
	while ((n = read(sa[1], buf, sizeof(buf))) > 0)
		i11.append(buf, n);
	dmodem_destroy(a);
	close(sa[0]);
	close(sa[1]);
	if (getenv("SHOW"))
		printf("%s%s\n[drained %ld]\n", res.c_str(), i11.c_str(),
		       *drained);
	return res + i11;
}

/* The end of a V.34 call, with LAPM or without it (issue #294). The
   tests keep libdmodem's log (level 2: the pumps' lines). */
class BridgeCleardown : public testing::TestWithParam<const char *> {
protected:
	/* (see Bridge::SetUp); libdmodem's log kept */
	void SetUp() override
	{
		dmodem_init();
		{
			std::lock_guard<std::mutex> l(dlog_mu);
			dlog.clear();
		}
		dmodem_set_log(dlog_line);
		dmodem_set_debug(getenv("BRIDGE_DEBUG") ?
				 atoi(getenv("BRIDGE_DEBUG")) : 2);
		signal(SIGPIPE, SIG_IGN);
	}

	/* libdmodem's log as before */
	void TearDown() override
	{
		dmodem_set_debug(getenv("BRIDGE_DEBUG") ?
				 atoi(getenv("BRIDGE_DEBUG")) : 0);
		dmodem_set_log(nullptr);
	}
};

/* The server ends the session (status LOCAL). With the module's drain
   after dmbridge_call_hangup(), the caller's modem gets the bridge
   modem's V.34 cleardown (and, with LAPM, its DISC first): its ATI11
   tells "Remote cleardown". The drain ends when the modem goes on
   hook, well before its 4 s limit. */
TEST_P(BridgeCleardown, ServerEndsTheSession)
{
	long drained;
	std::string r = v34_call_end(GetParam(), false, true, &drained);

	EXPECT_NE(r.find("status LOCAL;"), std::string::npos) << r;
	EXPECT_EQ(r.find("no bye"), std::string::npos) << r;
	EXPECT_EQ(r.find("no NO CARRIER"), std::string::npos) << r;
	EXPECT_NE(r.find("Remote cleardown"), std::string::npos) << r;
	EXPECT_TRUE(dlogged("v34: cleardown done (ours)"));
	EXPECT_GT(drained, 0);
	EXPECT_LT(drained, 4L * DMODEM_RATE) << "samples of the drain";
}

/* Without the drain (the modem gone at once, as before the fix), the
   caller's modem gets no cleardown: the call ends on the lost line. */
TEST_P(BridgeCleardown, NoDrainNoCleardown)
{
	long drained;
	std::string r = v34_call_end(GetParam(), false, false, &drained);

	EXPECT_NE(r.find("status LOCAL;"), std::string::npos) << r;
	EXPECT_EQ(r.find("Remote cleardown"), std::string::npos) << r;
}

/* The caller's modem hangs up (status REMOTE): its cleardown. With the
   drain, the bridge modem does its part to the end (its MP'; with LAPM,
   on the caller's DISC, a cleardown of its own), and both modems'
   cleardowns end as V.34 says, not on the lost signal. */
TEST_P(BridgeCleardown, CallerEndsTheCall)
{
	long drained;
	std::string r = v34_call_end(GetParam(), true, true, &drained);

	EXPECT_NE(r.find("status REMOTE;"), std::string::npos) << r;
	EXPECT_EQ(r.find("no NO CARRIER"), std::string::npos) << r;
	EXPECT_EQ(dlogged_n("v34: cleardown done"), 2);
	EXPECT_FALSE(dlogged("cleardown: the remote's signal gone"));
	EXPECT_FALSE(dlogged("cleardown: no answer"));
	EXPECT_LT(drained, 4L * DMODEM_RATE) << "samples of the drain";
}

INSTANTIATE_TEST_SUITE_P(Link, BridgeCleardown, testing::Values("", "\\N0"),
	[](const testing::TestParamInfo<const char *> &i) {
		return std::string(*i.param ? "plain" : "lapm");
	});

/* The server ends the session of a LAPM call on a modulation that has
   no cleardown (V.32bis, V.22bis): the bridge modem's DISC gets to the
   caller's modem, which ends the call on it (ATI11: "Remote
   cleardown"), not on the lost carrier. */
class BridgeDisc : public BridgeCleardown {};

/* (see BridgeDisc) */
TEST_P(BridgeDisc, ServerEndsTheSession)
{
	long drained;
	std::string r = v34_call_end("", false, true, &drained, GetParam());

	EXPECT_NE(r.find("status LOCAL;"), std::string::npos) << r;
	EXPECT_NE(r.find("Protocol Negotiation Result         LAPM"),
		  std::string::npos) << r;
	EXPECT_NE(r.find("Remote cleardown"), std::string::npos) << r;
	EXPECT_GT(drained, 0);
	EXPECT_LT(drained, 4L * DMODEM_RATE) << "samples of the drain";
}

INSTANTIATE_TEST_SUITE_P(Modulation, BridgeDisc,
	testing::Values("+MS=132", "+MS=122", "+MS=22"),
	[](const testing::TestParamInfo<const char *> &i) {
		return std::string(i.param + 4);
	});

/* The protocol of an ISDN data call from D-PBX: its AT command after the
   profile's init; one that is not known changes nothing */
TEST(BridgeBearer, Init)
{
	struct dmbridge_profile p;

	dmbridge_profile_init(&p);
	snprintf(p.init, sizeof(p.init), "+ES=3");
	EXPECT_EQ(dmbridge_bearer_init(&p, "v120"), 1);
	EXPECT_STREQ(p.init, "+ES=3+B2=9");

	dmbridge_profile_init(&p);
	EXPECT_EQ(dmbridge_bearer_init(&p, "v110 9600 async"), 1);
	EXPECT_STREQ(p.init, "+CBST=71,0");
	dmbridge_profile_init(&p);
	EXPECT_EQ(dmbridge_bearer_init(&p, "v110 38400 sync"), 1);
	EXPECT_STREQ(p.init, "+CBST=81,1");
	dmbridge_profile_init(&p);
	EXPECT_EQ(dmbridge_bearer_init(&p, "v110 0 async"), 1);
	EXPECT_STREQ(p.init, "+CBST=0,0");

	dmbridge_profile_init(&p);
	EXPECT_EQ(dmbridge_bearer_init(&p, "v110 7200 async"), -1)
		<< "a rate that +CBST does not have";
	EXPECT_EQ(dmbridge_bearer_init(&p, ""), 0);
	EXPECT_EQ(dmbridge_bearer_init(&p, nullptr), 0);
	EXPECT_EQ(dmbridge_bearer_init(&p, "x75"), 0);
	EXPECT_EQ(dmbridge_bearer_init(&p, "v110 9600 half"), 0);
	EXPECT_STREQ(p.init, "");
}
