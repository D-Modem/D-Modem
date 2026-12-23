/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 * call_test.cpp - calls through dmodem-dpbx: the test is the D-PBX core
 *                 on the media bus.  It starts the worker, opens calls,
 *                 and puts a calling modem or a fax machine on the far
 *                 end of each.  One frame goes to the worker, then the
 *                 test waits for its frame back, so the calls go faster
 *                 than real time.
 */
#include <gtest/gtest.h>

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <dirent.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "bus.h"
#include "dmodem.h"
#include "fax_util.h"
#include "portable.h"

namespace {

constexpr int FRAME = 160;              /* 20 ms of G.711 */
constexpr uint8_t IDLE = 0xff;          /* mu-law silence */

/* The far end of a call: it takes the worker's frame and gives the
   next frame to the worker. */
class Peer {
public:
	virtual ~Peer() = default;
	/* One frame: in is the worker's last frame, out the next frame to
	   the worker. */
	virtual void step(const uint8_t *in, uint8_t *out) = 0;
	/* The event of kind CONNECT came from the worker. */
	virtual void connected() {}
};

/* A calling modem with its DTE on a socket pair.  After the CONNECT it
   sends a line, waits for the line back (the profile's program is
   cat), and hangs up. */
class ModemPeer : public Peer {
public:
	/* init: the modem's AT commands */
	explicit ModemPeer(const char *init)
	{
		struct dmodem_config cfg = {};
		dmd::stream_pair(dte_);
		dmd::set_nonblocking(dte_[0]);
		dmd::set_nonblocking(dte_[1]);
		cfg.name = "caller";
		cfg.dte_fd = dte_[0];
		cfg.law = DMODEM_LAW_ULAW;
		cfg.init = init;
		d_ = dmodem_create(&cfg);
		dmodem_dial(d_, "");
	}
	/* The modem and its DTE gone. */
	~ModemPeer() override
	{
		dmodem_destroy(d_);
		close(dte_[0]);
		close(dte_[1]);
	}
	/* The modem on the frame; the DTE's data after the CONNECT. */
	void step(const uint8_t *in, uint8_t *out) override
	{
		char buf[256];
		ssize_t n;

		dmodem_process_g711(d_, in, out, FRAME);
		dmodem_poll_dte(d_);
		while ((n = read(dte_[1], buf, sizeof(buf))) > 0)
			got.append(buf, static_cast<size_t>(n));
		if (online_ && ++frames_ == 100) {
			/* 2 s after the CONNECT: the line to the program */
			ssize_t w = write(dte_[1], LINE, strlen(LINE));
			(void)w;
		}
		if (online_ && !hung_up_ && got.find(LINE) != std::string::npos) {
			dmodem_hangup(d_);
			hung_up_ = true;
		}
	}
	/* The worker's CONNECT: the data can go. */
	void connected() override { online_ = true; }

	static constexpr const char *LINE = "hello through D-PBX\r";
	std::string got;        /* the DTE's data */

private:
	struct dmodem *d_;
	int dte_[2];
	bool online_ = false, hung_up_ = false;
	int frames_ = 0;
};

/* A fax machine that sends the two pages of the test document, or
   receives a document into a file. */
class FaxPeer : public Peer {
public:
	/* file: the TIFF to send, or with receive, the TIFF to write */
	explicit FaxPeer(const std::string &file, bool receive = false)
	{
		struct dmodem_fax_config cfg = {};
		cfg.law = DMODEM_LAW_ULAW;
		cfg.dir = receive ? DMODEM_FAX_RECEIVE : DMODEM_FAX_SEND;
		cfg.file = file.c_str();
		cfg.ident = "+1 555 0100";
		f_ = dmodem_fax_create(&cfg);
	}
	/* The fax machine gone. */
	~FaxPeer() override { dmodem_fax_destroy(f_); }
	/* The fax machine on the frame. */
	void step(const uint8_t *in, uint8_t *out) override
	{
		dmodem_fax_process_g711(f_, in, out, FRAME);
	}
	/* The status of the fax now. */
	struct dmodem_fax_status status()
	{
		struct dmodem_fax_status st;
		dmodem_fax_status(f_, &st);
		return st;
	}
	/* True if the document could be read. */
	bool ready() const { return f_ != nullptr; }

private:
	struct dmodem_fax *f_;
};

/* What came from the worker for one call. */
struct Result {
	std::vector<bus::Message> events;
	bool closed = false;
	uint16_t cause = 0;
	std::string reason;
	int frames = 0;         /* frames out of the worker */

	/* The text of the first event of kind k that starts with prefix,
	   or "" */
	std::string event(bus::EventKind k, const std::string &prefix = "") const
	{
		for (const auto &e : events)
			if (e.kind == k && e.text.compare(0, prefix.size(),
							  prefix) == 0)
				return e.text;
		return "";
	}
};

/* The test as the D-PBX core: a socket, the worker on it, and the
   calls. */
class DpbxCall : public testing::Test {
protected:
	/* A directory of the test, its dmodem.conf and the socket. */
	void SetUp() override
	{
		char tmpl[] = "/tmp/dpbx_call_test.XXXXXX";
		ASSERT_NE(mkdtemp(tmpl), nullptr);
		dir_ = tmpl;
		std::ofstream conf(dir_ + "/dmodem.conf");
		conf << "[general]\nfax_dir = " << dir_ << "/fax\n"
		     << "[echo]\nmode = exec\ncommand = exec cat\n";
		conf.close();
		dmodem_init();
	}

	/* The worker and the directory gone. */
	void TearDown() override
	{
		if (bus_ >= 0)
			close(bus_);
		if (pid_ > 0) {
			/* the worker stops when the bus closes */
			int st;
			for (int i = 0; i < 50 && waitpid(pid_, &st, WNOHANG) == 0;
			     i++)
				usleep(100000);
			kill(pid_, SIGKILL);
			waitpid(pid_, &st, 0);
		}
		std::string cmd = "rm -rf '" + dir_ + "'";
		EXPECT_EQ(system(cmd.c_str()), 0);
	}

	/* Starts the worker program at path and reads its Hello into
	   *hello. */
	testing::AssertionResult start(const char *path, bus::Message *hello)
	{
		std::string sock = dir_ + "/bus.sock", conf = dir_ + "/dmodem.conf";
		struct sockaddr_un a = {};
		int ln = socket(AF_UNIX, SOCK_STREAM, 0);

		a.sun_family = AF_UNIX;
		snprintf(a.sun_path, sizeof(a.sun_path), "%s", sock.c_str());
		if (bind(ln, reinterpret_cast<struct sockaddr *>(&a), sizeof(a)) ||
		    listen(ln, 1))
			return testing::AssertionFailure() << strerror(errno);
		pid_ = fork();
		if (pid_ == 0) {
			execl(path, path, "-c", conf.c_str(), "-s", sock.c_str(),
			      getenv("DPBX_VERBOSE") ? "-vv" : nullptr,
			      static_cast<char *>(nullptr));
			_exit(127);
		}
		struct pollfd pf = { ln, POLLIN, 0 };
		if (poll(&pf, 1, 10000) != 1) {
			close(ln);
			return testing::AssertionFailure() << "no worker";
		}
		bus_ = accept(ln, nullptr, nullptr);
		close(ln);
		if (!read_msg(hello) || hello->type != bus::HELLO)
			return testing::AssertionFailure() << "no Hello";
		bus::Message core;
		core.type = bus::HELLO;
		core.role = bus::CORE;
		core.name = "call_test";
		send(core);
		return testing::AssertionSuccess();
	}

	/* Writes m to the worker. */
	void send(const bus::Message &m)
	{
		std::vector<uint8_t> b;
		ASSERT_TRUE(bus::encode(m, b));
		ASSERT_EQ(write(bus_, b.data(), b.size()),
			  static_cast<ssize_t>(b.size()));
	}

	/* Reads n bytes, 10 s at most. */
	bool read_full(uint8_t *p, size_t n)
	{
		while (n > 0) {
			struct pollfd pf = { bus_, POLLIN, 0 };
			if (poll(&pf, 1, 10000) != 1)
				return false;
			ssize_t r = read(bus_, p, n);
			if (r <= 0)
				return false;
			p += r;
			n -= static_cast<size_t>(r);
		}
		return true;
	}

	/* The next message from the worker into *m. */
	bool read_msg(bus::Message *m)
	{
		uint8_t hdr[bus::HEADER];
		uint32_t len;
		if (!read_full(hdr, sizeof(hdr)) ||
		    !bus::decode_header(hdr, m, &len))
			return false;
		std::vector<uint8_t> body(len);
		return read_full(body.data(), len) &&
			bus::decode_body(body.data(), len, m);
	}

	/* One call: Open with app and args, then frames between the worker
	   and peer until the worker sends Close, or max frames. */
	Result call(const std::string &app, const std::string &args, Peer &peer,
		    int max)
	{
		Result r;
		bus::Message open;
		uint8_t in[FRAME], out[FRAME];

		open.type = bus::OPEN;
		open.call = ++call_id_;
		open.app = app;
		open.args = args;
		open.caller = "5551000";
		send(open);
		memset(in, IDLE, sizeof(in));
		for (int n = 0; n < max && !r.closed; n++) {
			peer.step(in, out);
			bus::Message a;
			a.type = bus::AUDIO;
			a.call = open.call;
			a.payload.assign(out, out + FRAME);
			send(a);
			/* the worker's messages to its frame or its Close */
			for (;;) {
				bus::Message m;
				if (!read_msg(&m)) {
					ADD_FAILURE() << "the bus stopped";
					return r;
				}
				if (m.type == bus::EVENT) {
					if (m.kind == bus::CONNECT)
						peer.connected();
					r.events.push_back(m);
				} else if (m.type == bus::CLOSE) {
					r.closed = true;
					r.cause = m.cause;
					r.reason = m.text;
					break;
				} else if (m.type == bus::AUDIO) {
					size_t k = m.payload.size() < FRAME ?
						m.payload.size() : FRAME;
					memcpy(in, m.payload.data(), k);
					r.frames++;
					break;
				}
			}
		}
		if (!r.closed) {
			/* the far end hangs up */
			bus::Message c;
			c.type = bus::CLOSE;
			c.call = open.call;
			send(c);
		}
		return r;
	}

	/* The names of the files in the fax directory. */
	std::vector<std::string> faxes()
	{
		std::vector<std::string> names;
		DIR *d = opendir((dir_ + "/fax").c_str());
		if (!d)
			return names;
		while (struct dirent *e = readdir(d))
			if (e->d_name[0] != '.')
				names.push_back(e->d_name);
		closedir(d);
		return names;
	}

	std::string dir_;
	int bus_ = -1;
	pid_t pid_ = -1;
	uint32_t call_id_ = 0;
};

/* dmodem-dpbx tells its applications in its Hello. */
TEST_F(DpbxCall, Hello)
{
	bus::Message h;
	ASSERT_TRUE(start(DPBX_WORKER, &h));
	EXPECT_EQ(h.role, bus::WORKER);
	EXPECT_EQ(h.name, "dmodem-dpbx");
	EXPECT_EQ(h.apps, "modem fax faxsend");
}

/* A modem calls the profile [echo]: CONNECT, the data back from cat,
   and the end when the caller hangs up. */
TEST_F(DpbxCall, ModemCall)
{
	bus::Message h;
	ASSERT_TRUE(start(DPBX_WORKER, &h));
	ModemPeer modem("ATE0Q1X3+MS=V32B\r");
	Result r = call("modem", "echo", modem, 50 * 120);
	EXPECT_NE(r.event(bus::CONNECT, "CONNECT "), "");
	EXPECT_NE(modem.got.find(ModemPeer::LINE), std::string::npos)
		<< "the line did not come back: " << modem.got;
	ASSERT_TRUE(r.closed);
	EXPECT_EQ(r.cause, 16);
	EXPECT_NE(r.reason, "ERROR");
	EXPECT_EQ(r.event(bus::STATS), "") << "the usual engine has no STATS";
}

/* The application "fax": a fax machine sends two pages. They go into
   the fax directory, and the Statistics event has the result. */
TEST_F(DpbxCall, FaxLine)
{
	bus::Message h;
	std::string doc = fax_file("dpbx_doc.tif");
	ASSERT_TRUE(write_test_doc(doc, true));
	ASSERT_TRUE(start(DPBX_WORKER, &h));
	FaxPeer fax(doc);
	ASSERT_TRUE(fax.ready());
	Result r = call("fax", "", fax, 50 * 600);
	ASSERT_TRUE(r.closed);
	EXPECT_EQ(r.reason, "FAX");
	EXPECT_TRUE(fax.status().ok) << fax.status().result;
	std::string stats = r.event(bus::STATS);
	EXPECT_NE(stats.find("fax=1 result=NO_ERROR pages=2 "),
		  std::string::npos) << stats;
	EXPECT_NE(stats.find("remote=+1_555_0100"), std::string::npos) << stats;
	EXPECT_NE(r.event(bus::PROGRESS, "FAX "), "");
	std::vector<std::string> files = faxes();
	ASSERT_EQ(files.size(), 1u);
	EXPECT_NE(files[0].find("-5551000-call"), std::string::npos) << files[0];
	EXPECT_TRUE(same_pages(doc, dir_ + "/fax/" + files[0]));
}

/* A fax machine calls a modem profile (fax on, the default): the fax
   receiver takes the call. */
TEST_F(DpbxCall, FaxCallerOnModemProfile)
{
	bus::Message h;
	std::string doc = fax_file("dpbx_doc2.tif");
	ASSERT_TRUE(write_test_doc(doc, true));
	ASSERT_TRUE(start(DPBX_WORKER, &h));
	FaxPeer fax(doc);
	ASSERT_TRUE(fax.ready());
	Result r = call("modem", "echo", fax, 50 * 600);
	ASSERT_TRUE(r.closed);
	EXPECT_EQ(r.reason, "FAX");
	EXPECT_TRUE(fax.status().ok) << fax.status().result;
	EXPECT_NE(r.event(bus::STATS, "fax=1 result=NO_ERROR pages=2 "), "");
	EXPECT_EQ(faxes().size(), 1u);
}

/* The application "faxsend": the worker sends a TIFF file to a fax
   machine that answered.  The pages arrive, and the Statistics event
   has send=1 and the result. */
TEST_F(DpbxCall, FaxSend)
{
	bus::Message h;
	std::string doc = fax_file("dpbx_send_doc.tif");
	std::string got = fax_file("dpbx_send_got.tif");
	ASSERT_TRUE(write_test_doc(doc, true));
	unlink(got.c_str());
	ASSERT_TRUE(start(DPBX_WORKER, &h));
	FaxPeer fax(got, true);
	ASSERT_TRUE(fax.ready());
	Result r = call("faxsend", doc, fax, 50 * 600);
	ASSERT_TRUE(r.closed);
	EXPECT_EQ(r.reason, "FAX");
	std::string stats = r.event(bus::STATS);
	EXPECT_NE(stats.find("fax=1 send=1 result=NO_ERROR pages=2 "),
		  std::string::npos) << stats;
	EXPECT_TRUE(same_pages(doc, got));
	EXPECT_TRUE(faxes().empty()) << "a sent fax is not received";
}

/* "faxsend" with no file, or a file that is not there. */
TEST_F(DpbxCall, FaxSendNoFile)
{
	bus::Message h;
	ASSERT_TRUE(start(DPBX_WORKER, &h));
	FaxPeer fax(fax_file("dpbx_send_none.tif"), true);
	Result r = call("faxsend", "", fax, 50);
	ASSERT_TRUE(r.closed);
	EXPECT_EQ(r.cause, 47);
	r = call("faxsend", dir_ + "/missing.tif", fax, 50);
	ASSERT_TRUE(r.closed);
	EXPECT_NE(r.event(bus::STATS, "fax=1 send=1 result=FILE"), "");
}

/* The usual worker refuses the application "diag" (cause 79). */
TEST_F(DpbxCall, NoDiagInUsualWorker)
{
	bus::Message h;
	ASSERT_TRUE(start(DPBX_WORKER, &h));
	ModemPeer modem("ATE0Q1X3\r");
	Result r = call("diag", "echo", modem, 50);
	ASSERT_TRUE(r.closed);
	EXPECT_EQ(r.cause, 79);
}

/* dmodem-dpbx-diag: the application "diag" with AT commands after the
   profile (V.22bis for this call), and the final STATS of the call in
   a Statistics event. */
TEST_F(DpbxCall, DiagCall)
{
	if (access(DPBX_WORKER_DIAG, X_OK))
		GTEST_SKIP() << "build dmodem-dpbx-diag for this test";
	bus::Message h;
	ASSERT_TRUE(start(DPBX_WORKER_DIAG, &h));
	EXPECT_EQ(h.name, "dmodem-dpbx-diag");
	EXPECT_EQ(h.apps, "diag fax faxsend");
	ModemPeer modem("ATE0Q1X3\r");
	Result r = call("diag", "echo +MS=V22B", modem, 50 * 120);
	std::string connect = r.event(bus::CONNECT, "CONNECT ");
	EXPECT_NE(connect.find("V22"), std::string::npos) << connect;
	ASSERT_TRUE(r.closed);
	std::string stats = r.event(bus::STATS);
	EXPECT_NE(stats.find("state=ended"), std::string::npos) << stats;
	EXPECT_NE(stats.find("modulation=V22"), std::string::npos) << stats;
}

} // namespace
