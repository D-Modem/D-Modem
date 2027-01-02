/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 * dmodem_dpbx.cpp - dmodem-dpbx: D-Modem as a worker of D-PBX
 *                   (docs/dpbx.md).  It connects to the media bus socket
 *                   of D-PBX's app.worker, and answers each call that
 *                   D-PBX opens on it with the modem of the PBX modules
 *                   (frontend/pbx/dmodem_bridge.c), the profile from
 *                   dmodem.conf that the Open message names.  The
 *                   application "fax" answers as a fax machine.  The
 *                   diagnostic build (dmodem-dpbx-diag, with
 *                   DMODEM_DIAG) has the application "diag": the modem
 *                   of the debug line (docs/debug-line.md).
 */
#include <cctype>
#include <cerrno>
#include <cinttypes>
#include <ctime>
#include <condition_variable>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "bus.h"
#include "dmodem_bridge.h"

namespace {

int verbose = 0;
int bus_fd = -1;
std::mutex write_mu;    /* one message at a time on bus_fd */

/* One line to stderr, with a newline. */
void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* One line to stderr, with a newline (the definition). */
void say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

/*
 *    dmodem.conf: [general] and the profiles, as dmodem-ari reads it
 */

using Section = std::vector<std::pair<std::string, std::string>>;
std::map<std::string, Section> conf;

/* s without the white space at its two ends */
std::string trim(const std::string &s)
{
	size_t a = s.find_first_not_of(" \t\r\n");
	size_t b = s.find_last_not_of(" \t\r\n");
	return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

/* Reads the INI file at path into conf. ';' starts a comment ("\;" is a
   ';'), "name => value" is the same as "name = value". Returns false if
   the file cannot be opened. */
bool read_conf(const char *path)
{
	std::ifstream in(path);
	std::string line, section = "general";

	if (!in)
		return false;
	/* (there from the start: the calls' threads only read conf) */
	conf[section];
	while (std::getline(in, line)) {
		std::string l;
		for (size_t i = 0; i < line.size(); i++) {
			if (line[i] == '\\' && i + 1 < line.size() &&
			    line[i + 1] == ';') {
				l += ';';
				i++;
			} else if (line[i] == ';') {
				break;
			} else {
				l += line[i];
			}
		}
		l = trim(l);
		if (l.empty())
			continue;
		if (l[0] == '[') {
			size_t e = l.find(']');
			section = trim(l.substr(1, e == std::string::npos ?
						e : e - 1));
			conf[section];
			continue;
		}
		size_t eq = l.find('=');
		if (eq == std::string::npos)
			continue;
		std::string value = l.substr(eq + 1);
		if (!value.empty() && value[0] == '>')
			value.erase(0, 1);
		conf[section].emplace_back(trim(l.substr(0, eq)), trim(value));
	}
	return true;
}

/* The bridge's log lines, under the call's name. */
void bridge_log(void *call, enum dmbridge_level level, const char *line)
{
	static const char *const tag[] = { "ERROR ", "WARNING ", "", "" };
	if ((level == DMBRIDGE_DEBUG && verbose < 2) ||
	    (level == DMBRIDGE_INFO && verbose < 1))
		return;
	say("%s%s: %s", tag[level],
	    call ? static_cast<const char *>(call) : "dmodem", line);
}

/* yes, true, on, 1 */
int bridge_true(const char *v)
{
	return !strcasecmp(v, "yes") || !strcasecmp(v, "true") ||
		!strcasecmp(v, "on") || !strcmp(v, "1");
}

const struct dmbridge_host host = {
	bridge_log, bridge_true, nullptr, nullptr, nullptr,
};

/* The fax settings of the profile [name] into f: the built-in ones,
   then those of [general], then the profile's own.  An empty name, or
   "general", gives the settings of [general].  Returns false if there
   is no such profile. */
bool load_fax(const std::string &name, struct dmbridge_fax *f)
{
	dmbridge_fax_defaults(f, "/var/spool/dmodem/fax");
	for (const auto &v : conf["general"])
		dmbridge_fax_option(&host, f, v.first.c_str(), v.second.c_str());
	if (name.empty() || name == "general")
		return true;
	auto s = conf.find(name);
	if (s == conf.end())
		return false;
	/* (the options that are not fax options are not changed) */
	for (const auto &v : s->second)
		dmbridge_fax_option(&host, f, v.first.c_str(), v.second.c_str());
	return true;
}

/* Loads the profile [name] into p, with the fax settings of [general]
   first. Returns false if there is no such profile or it is
   incomplete. */
bool load_profile(const std::string &name, struct dmbridge_profile *p)
{
	std::string where = "[" + name + "]";
	auto s = conf.find(name);

	dmbridge_profile_init(p);
	if (s == conf.end() || name == "general") {
		say("ERROR dmodem.conf: no profile %s", where.c_str());
		return false;
	}
	load_fax("general", &p->fax);
	for (const auto &v : s->second)
		dmbridge_profile_option(&host, p, where.c_str(),
					v.first.c_str(), v.second.c_str());
	return !dmbridge_profile_check(&host, p, where.c_str());
}

/* Makes the directory dir and the directories above it (mode 0755). */
void make_dirs(const std::string &dir)
{
	for (size_t i = 1; i <= dir.size(); i++)
		if (i == dir.size() || dir[i] == '/')
			mkdir(dir.substr(0, i).c_str(), 0755);
}

/* A value of a Statistics event: no space, no control character (each
   becomes '_'); "-" for an empty value. */
std::string stats_value(const std::string &v)
{
	std::string r = v.empty() ? "-" : v;
	for (char &ch : r)
		if (isspace(static_cast<unsigned char>(ch)) ||
		    iscntrl(static_cast<unsigned char>(ch)))
			ch = '_';
	return r;
}

/*
 *    the bus
 */

/* Writes one message to the bus. Returns false if the write failed. */
bool send(const bus::Message &m)
{
	std::vector<uint8_t> b;
	if (!bus::encode(m, b))
		return false;
	std::lock_guard<std::mutex> lock(write_mu);
	size_t off = 0;
	while (off < b.size()) {
		ssize_t n = write(bus_fd, b.data() + off, b.size() - off);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return false;
		off += static_cast<size_t>(n);
	}
	return true;
}

/* Sends an Event of a kind, with its text, for a call. */
void send_event(uint32_t call, bus::EventKind kind, const std::string &text)
{
	bus::Message m;
	m.type = bus::EVENT;
	m.call = call;
	m.kind = kind;
	m.text = text;
	send(m);
}

/* Sends Close for a call. */
void send_close(uint32_t call, uint16_t cause, const std::string &reason)
{
	bus::Message m;
	m.type = bus::CLOSE;
	m.call = call;
	m.cause = cause;
	m.text = reason;
	send(m);
}

/* Reads exactly n bytes. Returns false at the end of the connection. */
bool read_full(uint8_t *buf, size_t n)
{
	while (n > 0) {
		ssize_t r = read(bus_fd, buf, n);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return false;
		buf += r;
		n -= static_cast<size_t>(r);
	}
	return true;
}

/*
 *    the calls
 */

/* One call: the frames from D-PBX wait in a queue for the modem's
   thread. */
struct Call {
	uint32_t id;
	std::string name;       /* for the log: "call <id>" */
	bus::Message open;
	std::mutex mu;
	std::condition_variable cv;
	std::deque<std::vector<uint8_t>> frames;
	bool closed = false;    /* D-PBX sent Close, or the bus is gone */
	uint16_t seq = 0;       /* our Audio's */
	uint32_t timestamp = 0;
	/* The frame in and the frame out of the call's thread.  They are
	   here, not on the thread's stack: musl gives a thread 128 KiB. */
	std::vector<uint8_t> in = std::vector<uint8_t>(bus::MAX_BODY);
	std::vector<uint8_t> out = std::vector<uint8_t>(bus::MAX_BODY);
};

std::mutex calls_mu;
std::map<uint32_t, std::shared_ptr<Call>> calls;

/* The next frame of c into in: its sample count, 0 when the call is
   closed, or after 10 s with no frame (D-PBX sends a frame each 20
   ms). */
int next_frame(Call &c, uint8_t *in, size_t max)
{
	std::unique_lock<std::mutex> lock(c.mu);
	if (!c.cv.wait_for(lock, std::chrono::seconds(10), [&] {
		    return c.closed || !c.frames.empty();
	    }) || c.frames.empty())
		return 0;
	std::vector<uint8_t> f = std::move(c.frames.front());
	c.frames.pop_front();
	size_t n = f.size() < max ? f.size() : max;
	memcpy(in, f.data(), n);
	return static_cast<int>(n);
}

/* Sends the modem's n samples in out to D-PBX as one Audio message. */
void send_audio(Call &c, const uint8_t *out, int n)
{
	bus::Message m;
	m.type = bus::AUDIO;
	m.call = c.id;
	m.seq = c.seq++;
	m.timestamp = c.timestamp;
	c.timestamp += static_cast<uint32_t>(n);
	m.payload.assign(out, out + n);
	send(m);
}

/* The applications of this build, for the Hello: the core sends each
   call to a worker that has the route's application. */
#ifdef DMODEM_DIAG
const char *const APPS = "diag fax faxsend";
const char *const WORKER_NAME = "dmodem-dpbx-diag";
#else
const char *const APPS = "modem fax faxsend";
const char *const WORKER_NAME = "dmodem-dpbx";
#endif

/* The codec of the call as the PBX modules name it in DMODEM_CODEC. */
const char *codec_name(bus::Codec codec)
{
	switch (codec) {
	case bus::PCMA: return "alaw";
	case bus::CLEARMODE: return "clearmode";
	default: return "ulaw";
	}
}

/* The end of a call to D-PBX: Event (kind 3) and Close with cause 16,
   the two with the status. */
void end_call(Call &c, const std::string &status)
{
	send_event(c.id, bus::DISCONNECT, status);
	send_close(c.id, 16, status);
	if (verbose >= 1)
		say("%s: %s", c.name.c_str(), status.c_str());
}

/* Where a received fax goes: <dir>/<date>-<time>-<caller>-<call>.tif,
   as the PBX modules name it ("unknown" if there is no caller ID). */
std::string fax_file_name(const Call &c, const char *dir)
{
	char when[32];
	time_t now = time(nullptr);
	std::string caller;

	strftime(when, sizeof(when), "%Y%m%d-%H%M%S", localtime(&now));
	for (char ch : c.open.caller)
		if ((isalnum(static_cast<unsigned char>(ch)) || ch == '+') &&
		    caller.size() < 31)
			caller += ch;
	return std::string(dir) + "/" + when + "-" +
		(caller.empty() ? "unknown" : caller) + "-call" +
		std::to_string(c.id) + ".tif";
}

/* Runs a fax machine on the call's line with the fax settings fs: it
   receives into a new file of fs.dir, or (dir DMODEM_FAX_SEND) sends
   the TIFF file send.  Each fax phase goes to D-PBX as a Progress
   event, and the result as a Statistics event:
   fax=1 result=<code> pages= rate= resolution= ecm= remote= file=, with
   send=1 after fax=1 for a sent fax.  Returns the error code of the fax
   (NO_ERROR when the document went through). */
std::string run_fax(Call &c, const struct dmbridge_fax &fs,
		    enum dmodem_law law, enum dmodem_fax_dir dir,
		    const std::string &send)
{
	struct dmodem_fax_config cfg = {};
	struct dmodem_fax_status st = {};
	uint8_t *in = c.in.data(), *out = c.out.data();
	const char *phase = nullptr;
	const char *what = dir == DMODEM_FAX_SEND ? "fax=1 send=1" : "fax=1";
	std::string file = send;

	if (dir == DMODEM_FAX_RECEIVE) {
		make_dirs(fs.dir);
		file = fax_file_name(c, fs.dir);
	}
	cfg.law = law;
	cfg.dir = dir;
	cfg.file = file.c_str();
	cfg.ident = fs.ident;
	if (dir == DMODEM_FAX_SEND && fs.header[0])
		cfg.header = fs.header;
	cfg.max_bps = fs.max_bps;
	cfg.min_bps = fs.min_bps;
	cfg.no_ecm = !fs.ecm;
	cfg.modems = fs.modems;
	struct dmodem_fax *f = dmodem_fax_create(&cfg);
	if (!f) {
		say("WARNING %s: cannot %s the fax file %s", c.name.c_str(),
		    dir == DMODEM_FAX_SEND ? "read" : "write", file.c_str());
		send_event(c.id, bus::STATS, std::string(what) +
			   " result=FILE file=" + stats_value(file));
		return "FILE";
	}
	if (verbose >= 1)
		say("%s: %s %s", c.name.c_str(), dir == DMODEM_FAX_SEND ?
		    "sending the fax" : "receiving a fax into", file.c_str());
	for (;;) {
		int n = next_frame(c, in, c.in.size());
		if (n <= 0) {
			dmodem_fax_hangup(f);
			break;
		}
		dmodem_fax_process_g711(f, in, out, n);
		send_audio(c, out, n);
		dmodem_fax_status(f, &st);
		/* the phases for the log of D-PBX */
		if (st.phase && (!phase || strcmp(phase, st.phase))) {
			send_event(c.id, bus::PROGRESS,
				   std::string("FAX ") + st.phase);
			phase = st.phase;
		}
		if (st.done)
			break;
	}
	dmodem_fax_status(f, &st);
	/* (the received file is closed with it) */
	dmodem_fax_destroy(f);
	std::string error = st.error ? st.error : "HOST";
	send_event(c.id, bus::STATS,
		   std::string(what) + " result=" + error +
		   " pages=" + std::to_string(st.pages) +
		   " rate=" + std::to_string(st.bps) +
		   " resolution=" + (st.fine ? "fine" : "standard") +
		   " ecm=" + (st.ecm ? "yes" : "no") +
		   " remote=" + stats_value(st.remote_ident) +
		   " file=" + stats_value(file));
	if (verbose >= 1)
		say("%s: fax %s: %d pages at %" PRId32 " bit/s, remote '%s'",
		    c.name.c_str(), error.c_str(), st.pages, st.bps,
		    st.remote_ident);
	return error;
}

/* The application "fax": the call's line to a fax machine of ours.
   The argument is a profile for the fax settings (none: those of
   [general]). */
void run_fax_call(Call &c, enum dmodem_law law)
{
	struct dmbridge_fax fs;
	const std::string &profile = c.open.args;

	if (!load_fax(profile, &fs)) {
		say("ERROR dmodem.conf: no profile [%s]", profile.c_str());
		send_close(c.id, 47, "no profile " + profile);
		return;
	}
	if (verbose >= 1)
		say("%s: answering as a fax machine", c.name.c_str());
	std::string error = run_fax(c, fs, law, DMODEM_FAX_RECEIVE, "");
	end_call(c, error == "NO_ERROR" ? "FAX" : "FAX " + error);
}

/* The application "faxsend": a fax machine of ours that sends a TIFF
   file on a call that D-PBX made.  The arguments are the path of the
   file, then optionally a profile for the fax settings (none: those of
   [general]); the path has no spaces.  The far end answered already. */
void run_faxsend_call(Call &c, enum dmodem_law law)
{
	struct dmbridge_fax fs;
	std::string file, profile;
	std::istringstream words(c.open.args);

	words >> file >> profile;
	if (file.empty()) {
		say("ERROR %s: faxsend: no file", c.name.c_str());
		send_close(c.id, 47, "no file to send");
		return;
	}
	if (!load_fax(profile, &fs)) {
		say("ERROR dmodem.conf: no profile [%s]", profile.c_str());
		send_close(c.id, 47, "no profile " + profile);
		return;
	}
	std::string error = run_fax(c, fs, law, DMODEM_FAX_SEND, file);
	end_call(c, error == "NO_ERROR" ? "FAX" : "FAX " + error);
}

/* The applications "modem" and "diag": the modem on the call until it
   ends; a fax machine that calls a profile with fax on is received.
   The arguments are the name of the profile (default dpbx); in the
   diagnostic build, the words after it are AT commands for the init
   of this call (as DMODEMDIAGINIT of the debug line, for example
   "+MS=V34"). */
void run_modem_call(Call &c, enum dmodem_law law)
{
	struct dmbridge_profile p;
	/* (40 KiB: on the heap, as the frames) */
	auto bcp = std::make_unique<struct dmbridge_call>();
	struct dmbridge_call &bc = *bcp;
	uint8_t *in = c.in.data(), *out = c.out.data();
	char *who = const_cast<char *>(c.name.c_str());
	std::string profile = c.open.args, extra;
	bool fax = false;

	size_t sp = profile.find(' ');
	if (sp != std::string::npos) {
		extra = profile.substr(sp + 1);
		profile.erase(sp);
	}
	if (profile.empty())
		profile = "dpbx";
	if (!load_profile(profile, &p)) {
		send_close(c.id, 47, "no profile " + profile);
		return;
	}
#ifdef DMODEM_DIAG
	dmbridge_diag_init(&p, extra.c_str());
#endif
	/* an ISDN data call's V.110 or V.120, from D-PBX's SETUP */
	if (dmbridge_bearer_init(&p, c.open.bearer.c_str()) < 0)
		say("%s: no AT command for the protocol \"%s\": the "
		    "profile's protocol", who, c.open.bearer.c_str());
	dmbridge_call_init(&bc);
	/* CLEARMODE: an ISDN data call, the octets as they are */
	bc.digital = c.open.codec == bus::CLEARMODE;
	if (dmbridge_call_start(&bc, &host, who, &p, who, law, 0)) {
		dmbridge_call_end(&bc);
		send_close(c.id, 47, "the modem did not start");
		return;
	}
	if (verbose >= 1)
		say("%s: answering (profile %s)", who, profile.c_str());
	for (;;) {
		int n = next_frame(c, in, c.in.size());
		if (n <= 0) {
			bc.status = "HANGUP";
			break;
		}
		/* a frame out for each frame in */
		dmodem_process_g711(bc.d, in, out, n);
		send_audio(c, out, n);
		enum dmbridge_event ev = dmbridge_call_step(&bc, n);
		if (ev == DMBRIDGE_CONNECTED) {
			std::string text = std::string("CONNECT ") + bc.rate +
				" " + bc.modulation + " " + bc.protocol;
			send_event(c.id, bus::CONNECT, text);
			if (verbose >= 1)
				say("%s: %s", who, text.c_str());
			const char *env[] = {
				"DMODEM_CHANNEL", who,
				"DMODEM_PROFILE", profile.c_str(),
				"DMODEM_RATE", bc.rate,
				"DMODEM_MODULATION", bc.modulation,
				"DMODEM_PROTOCOL", bc.protocol,
				"DMODEM_COMPRESSION", bc.compression,
				"DMODEM_CODEC", codec_name(c.open.codec),
				"DMODEM_CALLERID", c.open.caller.c_str(),
				"DMODEM_CALLERNAME", c.open.caller_name.c_str(),
				"DMODEM_DIALED", c.open.dialed.c_str(),
				nullptr
			};
			ev = dmbridge_call_serve(&bc, env);
		}
		if (ev == DMBRIDGE_FAX) {
			/* the modem is gone: the line is the fax receiver's */
			if (verbose >= 1)
				say("%s: a fax machine is calling", who);
			run_fax(c, p.fax, law, DMODEM_FAX_RECEIVE, "");
			fax = true;
			break;
		}
		/* No voice leg here: a person who calls ends the call. */
		if (ev == DMBRIDGE_END || ev == DMBRIDGE_VOICE)
			break;
	}
	if (!fax && dmbridge_call_hangup(&bc)) {
		/* the modem's goodbye (the link's DISC, V.34's cleardown) */
		for (;;) {
			int n = next_frame(c, in, c.in.size());
			if (n <= 0)
				break;
			dmodem_process_g711(bc.d, in, out, n);
			send_audio(c, out, n);
			if (!dmbridge_call_drain(&bc, n))
				break;
		}
	}
#ifdef DMODEM_DIAG
	if (!fax) {
		/* the statistics of the call, also of a call that did not
		   connect (docs/debug-line.md) */
		char stats[1024];
		dmbridge_stats_text(&bc, 1, stats, sizeof(stats));
		if (stats[0])
			send_event(c.id, bus::STATS, stats);
	}
#endif
	end_call(c, fax ? "FAX" : bc.status ? bc.status : "ERROR");
	dmbridge_call_end(&bc);
}

/* A call from its Open message to its Close: the application of the
   Open selects what answers. */
void run_call(std::shared_ptr<Call> cp)
{
	Call &c = *cp;
	enum dmodem_law law = c.open.codec == bus::PCMA ? DMODEM_LAW_ALAW :
		DMODEM_LAW_ULAW;
	const std::string &app = c.open.app;

	if (app == "fax") {
		run_fax_call(c, law);
		return;
	}
	if (app == "faxsend") {
		run_faxsend_call(c, law);
		return;
	}
#ifdef DMODEM_DIAG
	if (app == "modem" || app == "diag") {
#else
	if (app == "modem") {
#endif
		run_modem_call(c, law);
		return;
	}
	say("ERROR %s: the application %s is not known%s", c.name.c_str(),
	    app.c_str(), app == "diag" ? " (it is in dmodem-dpbx-diag)" : "");
	send_close(c.id, 79, "unknown application " + app);
}

/* Starts a call for an Open message. */
void open_call(const bus::Message &m)
{
	auto c = std::make_shared<Call>();
	c->id = m.call;
	c->name = "call " + std::to_string(m.call);
	c->open = m;
	{
		std::lock_guard<std::mutex> lock(calls_mu);
		calls[m.call] = c;
	}
	std::thread([c] {
		run_call(c);
		std::lock_guard<std::mutex> lock(calls_mu);
		calls.erase(c->id);
	}).detach();
}

/* The call of an ID, or nullptr. */
std::shared_ptr<Call> find_call(uint32_t id)
{
	std::lock_guard<std::mutex> lock(calls_mu);
	auto it = calls.find(id);
	return it == calls.end() ? nullptr : it->second;
}

/* Marks a call closed, so its modem thread ends. */
void close_call(Call &c)
{
	std::lock_guard<std::mutex> lock(c.mu);
	c.closed = true;
	c.cv.notify_all();
}

/* Reads the bus until it ends: the Hello of the core, then the calls'
   messages. Returns 0 when D-PBX closes the connection, 1 on an
   error. */
int serve()
{
	uint8_t hdr[bus::HEADER];
	std::vector<uint8_t> body;
	bool hello = false;

	for (;;) {
		bus::Message m;
		uint32_t len;
		if (!read_full(hdr, sizeof(hdr)))
			return 0;
		if (!bus::decode_header(hdr, &m, &len)) {
			say("ERROR bus: a header of version %u or too long", hdr[0]);
			return 1;
		}
		body.resize(len);
		if (!read_full(body.data(), len))
			return 0;
		if (!bus::decode_body(body.data(), len, &m))
			continue;       /* an unknown type: later versions */
		if (!hello) {
			if (m.type != bus::HELLO || m.role != bus::CORE) {
				say("ERROR bus: the first message is not the Hello of a core");
				return 1;
			}
			hello = true;
			if (verbose >= 1)
				say("connected to %s", m.name.c_str());
			continue;
		}
		switch (m.type) {
		case bus::OPEN:
			open_call(m);
			break;
		case bus::AUDIO:
			if (auto c = find_call(m.call)) {
				std::lock_guard<std::mutex> lock(c->mu);
				c->frames.push_back(std::move(m.payload));
				c->cv.notify_all();
			}
			break;
		case bus::CLOSE:
			if (auto c = find_call(m.call))
				close_call(*c);
			break;
		case bus::PING: {
			bus::Message pong;
			pong.type = bus::PONG;
			pong.nonce = m.nonce;
			send(pong);
			break;
		}
		default:
			break;
		}
	}
}

/* Connects to the unix socket at path. Returns the descriptor or -1. */
int connect_bus(const char *path)
{
	struct sockaddr_un a = {};
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);

	if (fd < 0)
		return -1;
	a.sun_family = AF_UNIX;
	snprintf(a.sun_path, sizeof(a.sun_path), "%s", path);
	if (connect(fd, reinterpret_cast<struct sockaddr *>(&a),
		    sizeof(a)) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

/* The command line's options, to stderr. */
void usage(const char *prog)
{
	fprintf(stderr,
		"usage: %s [-c dmodem.conf] [-s socket] [-v]\n"
		"  -c  the profiles (default /etc/dmodem/dmodem.conf)\n"
		"  -s  the media bus socket of D-PBX (default dpbx-bus.sock)\n"
		"  -v  more log lines (twice: the bridge's details)\n",
		prog);
}

} // namespace

/* Reads the options and the configuration, then serves D-PBX until it stops. */
int main(int argc, char **argv)
{
	const char *conf_path = "/etc/dmodem/dmodem.conf";
	const char *socket_path = "dpbx-bus.sock";
	int opt;

	while ((opt = getopt(argc, argv, "c:s:vh")) != -1) {
		switch (opt) {
		case 'c': conf_path = optarg; break;
		case 's': socket_path = optarg; break;
		case 'v': verbose++; break;
		default: usage(argv[0]); return 2;
		}
	}
	if (!read_conf(conf_path)) {
		say("ERROR %s: %s", conf_path, strerror(errno));
		return 1;
	}
	signal(SIGPIPE, SIG_IGN);
	if (dmodem_init()) {
		say("ERROR libdmodem did not start");
		return 1;
	}
	/* D-PBX can start after us: try again each second */
	for (;;) {
		bus_fd = connect_bus(socket_path);
		if (bus_fd >= 0)
			break;
		if (verbose >= 1)
			say("%s: %s, trying again", socket_path, strerror(errno));
		sleep(1);
	}
	bus::Message hello;
	hello.type = bus::HELLO;
	hello.role = bus::WORKER;
	hello.name = WORKER_NAME;
	hello.apps = APPS;
	if (!send(hello)) {
		say("ERROR bus: the Hello did not go");
		return 1;
	}
	int r = serve();
	/* the calls' modems end with the bus */
	{
		std::lock_guard<std::mutex> lock(calls_mu);
		for (auto &c : calls)
			close_call(*c.second);
	}
	sleep(1);
	return r;
}
