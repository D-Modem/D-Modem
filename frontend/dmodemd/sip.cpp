/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 */
/*
 *
 *    sip.cpp - dmodemd's telephone line: a SIP user agent on libre
 *              (baresip's re), with SDP, RTP and UDPTL of its own
 *              (sip.h)
 *
 *    One call at a time, the current call.  libre runs in a thread of
 *    ours (the SIP thread), which alone has the SIP side: the modem's
 *    requests (dial, answer) come to it through libre's queue, it writes
 *    the RING, CANCEL, T38 and AUDIO lines, and it alone has the current
 *    call.
 *
 *    A call's audio has a thread of its own on a clock of 20 ms: on each
 *    tick a frame from the jitter buffer to the modem's socket, the
 *    modem's answer to the frame before from it, and that in RTP to the
 *    far end.  G.711 both ways, the modem's samples G.711's own values,
 *    so that its codes pass through as they are.  The jitter buffer is
 *    fixed (60 ms, $SIP_JITTER: V.152's constant latency) and drops
 *    nothing to shrink (a slip the modem can't take): it starts over
 *    only when the far end does (another source, a jump in time), when
 *    its backlog passes 2 s, or when it has run dry with the far end's
 *    packets late (its clock slower than ours).  A start over of the
 *    same source moves the play-out by a whole number of PCM frames
 *    (24 samples), so that a 56k modem's receiver keeps its frames.  A packet that never
 *    comes is silence in its place: a modem's receiver takes that as the
 *    error it is (V.42 sends it again), where audio made up to fill it
 *    would pass for data.
 *
 *    V.152's voice band data: our G.711 formats marked a=gpmd:<pt>
 *    vbd=yes, with a=maxmptime (20 ms), and a VBD format of an offer's
 *    taken first.  Our packets are no longer than the far end's
 *    a=maxmptime (or a=ptime) for the format: 20, 10 or 5 ms.  Its assured mode, for a lossy trunk: RFC 2198's
 *    redundancy (red/8000, $SIP_RED frames again, 2 unless set),
 *    offered on every call and taken when an offer has it: each packet
 *    we send has the frames before it again, and a packet of the far
 *    end's that was lost on the way is had from those after it, while
 *    there is time to play it (rtp_red.h).
 *
 *    Telephone-events (RFC 4733), offered and taken on every call: the
 *    modem's hook flash (sip::flash()) goes as event 16, in place of the
 *    audio while it lasts, and the far end's DTMF digits and RFC 4734's
 *    tones (answer tones, CNG, CT, ...) sent as events reach the modem as
 *    their tones (rtp_events.h).
 *
 *    T.38: an offer of it (a re-INVITE with an image line) is answered at
 *    once while the modem is in fax mode, our image line in its place,
 *    the other lines off.  Our own ask, a second after we answered a fax
 *    call, has our image line in the audio line's place (SIP_T38: on
 *    UDPTL, TCP or RTP).  An offer on UDPTL, TCP (TPKT, its connection as
 *    RFC 4145's a=setup has it) or RTP (t38/8000) is taken.  On T.38 the
 *    audio stops (its thread stays, for the call's end), and the modem's
 *    fax engine has the call's T.38 socket (t38()).
 *
 */

#include <cassert>
#include <cctype>
#include <cerrno>
#include <cinttypes>
#include <climits>
#include <csignal>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cwchar>

#include <fcntl.h>
#include <strings.h>
#include <sys/types.h>
#include <unistd.h>
#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/mach_error.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#endif

/* libre's declarations in a namespace of their own: its struct sip
   would be the namespace sip's name (the system headers it has are
   above; on Windows Winsock's, by portable.h) */
#include "dm_types.h"
#include "portable.h"
namespace libre {
#include <re.h>
}

#include <log.h>
#include <q850.h>
#include <str.h>

#include "g711.h"
#include "line_recorder.h"
#include "peer_filter.h"
#include "portable.h"
#include "rtcp.h"
#include "rtp_events.h"
#include "rtp_nse.h"
#include "rtp_red.h"
#include "sip.h"
#include "t38.h"
#include "v150.h"
#include "reinit.h"

namespace sip {

namespace {

using namespace libre;

/* the modem's audio: 8000 Hz, mono, 16 bit, frames of 20 ms */
const u32 RATE = 8000;
const u16 SAMPLES = RATE / 50;
const size_t FRAME = SAMPLES * 2;
const s32 TICK_NS = 1000000000L / 50;

/* the jitter buffer, fixed (samples): its longest backlog; its delay
   (ms), the least and most $SIP_JITTER can have */
const s32 JB_MAX = 2000 * RATE / 1000;
const s16 JB_MIN_MS = 20, JB_MAX_MS = 1000;

/* late packets in a row, the buffer dry, for it to start over (a
   moment's lateness only loses their time) */
const u16 LATE_RUN = 5;

/* the audio thread's clock: behind by more than this (ns), it starts
   over from now */
const s32 LATE_NS = 200000000L;

/* a ringing call's RING lines, the look at the current call (ms) */
const s16 RING_MS = 3000;
const s16 POLL_MS = 200;

/* T.38: our ask, after answering a fax call (ms): one sooner may cross
   the call's ACK */
const s16 T38_ASK_MS = 1000;
/* the payload type of our T.38 over RTP (t38/8000, RFC 4612): a
   dynamic one that our other lines do not use */
const s16 T38_RTP_PT = 96;

/* the registration's lifetime (s); the longest stop() waits for the
   last transactions (ms) */
const u32 REG_EXPIRES = 300;
const s16 QUIT_MS = 2000;

/* the SIP thread's queue */
enum { MQ_DIAL, MQ_ANSWER, MQ_MODEM_GONE, MQ_QUIT };

/* RFC 4733 telephone-events: the payload type of ours in an offer; the
   events (hook flash), the longest one (its 16 bit duration, in
   samples), the copies of its last packet */
const s16 TE_PT = 101;
/* RFC 4040's CLEARMODE (a 64 kbit/s clear channel): the payload type of
   ours in an offer */
const s16 CLEAR_PT = 97;
/* RFC 2198's redundancy (red/8000): the payload types of ours in an
   offer, for PCMU, PCMA and CLEARMODE; the most frames again */
const s16 RED_PCMU_PT = 104, RED_PCMA_PT = 105, RED_CLEAR_PT = 106;
const s16 RED_MAX = 3;
/* V.150.1: the payload types of ours in an offer, SSE's (RTP's
   v150fw) and SPRT's (v150mr, not one of RTP's); RFC 4734's ANSam, the
   answerer's answer tone as an event; our SPRT line's parameters (U-MR,
   double trans-compression, the audio's answer tone, the modulations
   of v150.h's OUR_MODS) */
const s16 SSE_PT = 118;
/* Cisco's NSE (X-NSE) in our offer: the payload type of an IOS
   gateway's default */
const s16 NSE_PT = 100;
/* L16/8000 (RFC 3551): the payload type of ours in an offer */
const s16 L16_PT = 107;
const s16 SPRT_PT = 120;
const u16 EV_ANSAM = 34;
const char *const SPRT_FMTP = "mr=1;mg=2;CDSCselect=1;mrmods=1,3-4,12;"
			      "jmdelay=no";
const u16 EV_FLASH = 16;
const u32 EV_MAX = 65535;
const s16 EV_ENDS = 3;

/* start()'s copy of the configuration */
Config cfg_;
std::string user_, password_, domain_, dns_;

/* no account (sip.h's Config::user): no registration, From anonymous,
   only URIs dialled */
bool anonymous_()
{
	return user_.empty() || domain_.empty();
}
s32 log_level = 4;

dmd::LineRecorder rec;
int ctl[2] = { -1, -1 };        /* our lines: written to [0] */
/* the current call's format: 1 PCMU, 2 PCMA, 3 CLEARMODE (its octets
   taken as A-law samples, which give each one back), 4 L16 (16-bit
   linear samples, the most significant octet first), 0 not known yet */
std::atomic<s16> law_{0};
/* the current call is a clear channel: its offer asked for CLEARMODE
   first, or its audio is in CLEARMODE */
std::atomic<bool> clear_{false};
/* the modem wants a clear channel: our offers have CLEARMODE first */
std::atomic<bool> want_clear_{false};
/* the current call's telephone-event payload type (the far end's), -1
   if it has none; a hook flash asked for (ms), 0 if none */
std::atomic<s16> te_pt_{-1};
std::atomic<u32> flash_ms_{0};
std::atomic<bool> fax_{false};
std::atomic<bool> t38_offers_{false};
std::atomic<bool> running{false};       /* the SIP thread takes requests */
std::thread sip_thread;

/* the SIP thread's start: 0 under way, 1 up, -1 failed */
std::mutex start_mu;
std::condition_variable start_cv;
s16 start_state;


/*
 *    helpers
 */

/* a line of the log at level (1 errors, 3 the calls, 4 more, with the
   SIP messages), if the configuration's level has it: to the modem's
   log hook if it has one, else to stderr with the time */
void say(s16 level, const char *fmt, ...) DMODEM_PRINTF(2, 3);
/* (as declared above) */
void say(s16 level, const char *fmt, ...)
{
	static const char pre[] = "sip: ";
	const size_t pl = sizeof(pre) - 1;
	struct timespec ts;
	struct tm tm;
	va_list ap;
	/* (a line that is longer goes to big, on the heap) */
	char line[512];
	std::string big;
	char *buf = line;
	size_t room = sizeof(line);
	int n;

	if (level > log_level)
		return;
	memcpy(buf, pre, pl);
	/* (room for the text, "\n" and the NUL after the prefix) */
	va_start(ap, fmt);
	n = vsnprintf(buf + pl, room - pl - 1, fmt, ap);
	va_end(ap);
	if (n < 0)
		return;
	if (pl + static_cast<size_t>(n) + 2 > room) {
		big.resize(pl + static_cast<size_t>(n) + 2);
		buf = &big[0];
		room = big.size();
		memcpy(buf, pre, pl);
		va_start(ap, fmt);
		vsnprintf(buf + pl, room - pl - 1, fmt, ap);
		va_end(ap);
	}
	if (dcore::log_hooked()) {
		buf[pl + n] = '\n';
		buf[pl + n + 1] = '\0';
		dcore::log_line(buf);
		return;
	}
	clock_gettime(CLOCK_REALTIME, &ts);
	dmd::local_time(ts.tv_sec, &tm);
	fprintf(stderr, "%02d:%02d:%02d.%03ld %s\n", tm.tm_hour, tm.tm_min,
		tm.tm_sec, ts.tv_nsec / 1000000, buf);
}

/* the calling thread (the audio thread) woken on time for each tick of
   20 ms (macOS; elsewhere nothing is done).  macOS coalesces the timers
   of an ordinary thread, and its sleeps can run tens of ms long: then
   the far end's jitter buffer plays the late frames as silence, and a
   modem's training fails.  Mach's time constraint policy, as audio
   threads have it, keeps the ticks on time and needs no root.  A thread
   made later does not get the policy of the thread that made it, so
   dmodemd's go_realtime() (main.cpp) does not give it to this thread.
   Up to 5 ms of each tick to run; true if the policy is set. */
bool clock_on_time()
{
#ifdef __APPLE__
	mach_timebase_info_data_t tb;
	thread_time_constraint_policy_data_t p;

	mach_timebase_info(&tb);
	const f64 per_ms = 1e6 * tb.denom / tb.numer;
	p.period = static_cast<uint32_t>(20 * per_ms);
	p.computation = static_cast<uint32_t>(5 * per_ms);
	p.constraint = static_cast<uint32_t>(20 * per_ms);
	p.preemptible = TRUE;
	kern_return_t r = thread_policy_set(
		pthread_mach_thread_np(pthread_self()),
		THREAD_TIME_CONSTRAINT_POLICY,
		reinterpret_cast<thread_policy_t>(&p),
		THREAD_TIME_CONSTRAINT_POLICY_COUNT);
	if (r != KERN_SUCCESS) {
		say(1, "audio: no time constraint policy: %s",
		    mach_error_string(r));
		return false;
	}
	say(4, "audio: Mach's time constraint policy");
	return true;
#else
	return false;
#endif
}

/* p as a string ("" if it has none) */
std::string str(const struct pl &p)
{
	return std::string(p.p ? p.p : "", p.p ? p.l : 0);
}

/* s in lower case */
std::string lower(std::string s)
{
	for (char &c : s)
		c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
	return s;
}

/* a's address, without its port */
std::string ip_of(const struct sa *a)
{
	char buf[64] = "";
	if (sa_ntop(a, buf, sizeof(buf)))
		return std::string();
	return buf;
}

/* a's address and port */
std::string addr_of(const struct sa *a)
{
	std::string ip = ip_of(a);
	if (ip.find(':') != std::string::npos)
		ip = "[" + ip + "]";
	return ip + ":" + std::to_string(sa_port(a));
}

/* n bytes from fd into buf, in as many reads as it takes; false if it
   fails or ends before */
bool read_all(int fd, void *buf, size_t n)
{
	char *p = static_cast<char *>(buf);
	while (n) {
		ssize_t r = dmd::fd_read(fd, p, static_cast<int>(n));
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return false;
		p += r;
		n -= r;
	}
	return true;
}

/* n bytes of buf to the socket fd, all of them; false if that fails */
bool write_all(int fd, const void *buf, size_t n)
{
	const char *p = static_cast<const char *>(buf);
	while (n) {
		ssize_t r =
			send(fd, p, static_cast<int>(n), dmd::SEND_NOSIGNAL);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return false;
		p += r;
		n -= r;
	}
	return true;
}

/* the modem has closed its end of fd (seen without reading from it) */
bool peer_closed(int fd)
{
	return dmd::peer_closed(fd);
}

/* (SIP thread) a line to main.cpp's control descriptor (CALLER, RING,
   CANCEL, T38, AUDIO) */
void ctl_line(const char *s)
{
	say(4, "control: %.*s", static_cast<int>(strlen(s)) - 1, s);
	if (!write_all(ctl[0], s, strlen(s)))
		say(1, "control socket: %s", strerror(errno));
}

/* a UDP socket on a port of its own (into *port), both IPv6 and IPv4 if
   it can (its family into *family); -1 if it can't be had.  With want
   (not 0), on that port and in family *family only */
int open_udp(s32 *port, int *family, s32 want = 0)
{
	for (int af : { AF_INET6, AF_INET }) {
		struct sockaddr_storage a = {};
		socklen_t len = af == AF_INET6 ? sizeof(struct sockaddr_in6) :
			sizeof(struct sockaddr_in);
		int off = 0;

		if (want && af != *family)
			continue;
		int fd = dmd::socket_cloexec(af, SOCK_DGRAM, 0);
		if (fd < 0)
			continue;
		a.ss_family = static_cast<decltype(a.ss_family)>(af);
		if (af == AF_INET6)
			reinterpret_cast<struct sockaddr_in6 *>(&a)->sin6_port =
				htons(static_cast<u16>(want));
		else
			reinterpret_cast<struct sockaddr_in *>(&a)->sin_port =
				htons(static_cast<u16>(want));
		if ((af == AF_INET6 &&
		     setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY,
				reinterpret_cast<const char *>(&off),
				sizeof(off)) < 0) ||
		    bind(fd, reinterpret_cast<struct sockaddr *>(&a), len) <
			    0 ||
		    getsockname(fd, reinterpret_cast<struct sockaddr *>(&a),
				&len) < 0) {
			dmd::fd_close(fd);
			continue;
		}
#ifdef _WIN32
		/* (no MSG_DONTWAIT: the socket itself doesn't wait) */
		dmd::set_nonblocking(fd);
#endif
		*port = ntohs(af == AF_INET6 ?
			reinterpret_cast<struct sockaddr_in6 *>(&a)->sin6_port :
			reinterpret_cast<struct sockaddr_in *>(&a)->sin_port);
		*family = af;
		return fd;
	}
	if (!want)
		say(1, "a UDP socket: %s", strerror(errno));
	return -1;
}

/* RTP's and RTCP's UDP sockets (RFC 3550 11): RTP on an even port (into
   *port), RTCP on the next (into *rtcp, -1 if no pair could be had:
   RTP alone then), the family into *family; -1 if RTP can't be had */
int open_rtp(s32 *port, int *family, int *rtcp)
{
	*rtcp = -1;
	for (int i = 0; i < 64; i++) {
		int fd = open_udp(port, family);
		if (fd < 0)
			return -1;
		if (*port % 2 == 0 && *port < 65535) {
			s32 p2;
			*rtcp = open_udp(&p2, family, *port + 1);
			if (*rtcp >= 0)
				return fd;
		}
		dmd::fd_close(fd);
	}
	say(3, "no even UDP port with a free port after it: RTP with no "
	    "RTCP");
	return open_udp(port, family);
}

/* a TCP socket that listens on a port of its own (into *port), for one
   connection, both IPv6 and IPv4 if it can (its family into *family);
   its accept() does not wait.  -1 if it can't be had */
int open_tcp(s32 *port, int *family)
{
	for (int af : { AF_INET6, AF_INET }) {
		struct sockaddr_storage a = {};
		socklen_t len = af == AF_INET6 ? sizeof(struct sockaddr_in6) :
			sizeof(struct sockaddr_in);
		int off = 0;
		int fd = dmd::socket_cloexec(af, SOCK_STREAM, 0);

		if (fd < 0)
			continue;
		a.ss_family = static_cast<decltype(a.ss_family)>(af);
		if ((af == AF_INET6 &&
		     setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY,
				reinterpret_cast<const char *>(&off),
				sizeof(off)) < 0) ||
		    bind(fd, reinterpret_cast<struct sockaddr *>(&a), len) <
			    0 ||
		    listen(fd, 1) < 0 ||
		    getsockname(fd, reinterpret_cast<struct sockaddr *>(&a),
				&len) < 0) {
			dmd::fd_close(fd);
			continue;
		}
		dmd::set_nonblocking(fd);
		*port = ntohs(af == AF_INET6 ?
			reinterpret_cast<struct sockaddr_in6 *>(&a)->sin6_port :
			reinterpret_cast<struct sockaddr_in *>(&a)->sin_port);
		*family = af;
		return fd;
	}
	return -1;
}

/* the socket address of addr:port for a socket of family (an IPv4
   address mapped for an IPv6 one); false if addr is none of either */
bool sockaddr_of(const std::string &addr, s32 port, int family,
		 struct sockaddr_storage *a, socklen_t *len)
{
	struct sockaddr_in *a4 = reinterpret_cast<struct sockaddr_in *>(a);
	struct sockaddr_in6 *a6 = reinterpret_cast<struct sockaddr_in6 *>(a);
	struct in_addr in4;

	dsp::zero(*a);
	if (inet_pton(AF_INET, addr.c_str(), &in4) == 1) {
		if (family == AF_INET) {
			a4->sin_family = AF_INET;
			a4->sin_addr = in4;
			a4->sin_port = htons((u16)port);
			*len = sizeof(*a4);
			return true;
		}
		a6->sin6_family = AF_INET6;
		a6->sin6_addr.s6_addr[10] = 0xff;
		a6->sin6_addr.s6_addr[11] = 0xff;
		memcpy(&a6->sin6_addr.s6_addr[12], &in4, 4);
		a6->sin6_port = htons((u16)port);
		*len = sizeof(*a6);
		return true;
	}
	if (family == AF_INET6 &&
	    inet_pton(AF_INET6, addr.c_str(), &a6->sin6_addr) == 1) {
		a6->sin6_family = AF_INET6;
		a6->sin6_port = htons((u16)port);
		*len = sizeof(*a6);
		return true;
	}
	return false;
}


/*
 *    SDP
 */

/* the most that we read of an SDP: its media lines, a line's formats
   (RTP has 128 payload types) and all its attributes.  Each format is
   compared with each attribute, so a large SDP with no limit could stop
   the SIP thread */
const size_t SDP_MAX_MEDIA = 64;
const size_t SDP_MAX_FMTS = 128;
const size_t SDP_MAX_ATTRS = 1024;

/* an SDP's media line */
struct SdpMedia {
	std::string type;               /* audio, image */
	s32 port = 0;
	std::string proto;              /* RTP/AVP, udptl */
	std::vector<std::string> fmts;
	std::string addr;               /* its c= (or the session's) */
	std::vector<std::pair<std::string, std::string>> attrs;

	/* the value of its attribute name (any case), NULL if none */
	const std::string *attr(const char *name) const
	{
		for (const auto &a : attrs)
			if (dcore::same_nocase(a.first, name))
				return &a.second;
		return nullptr;
	}
};

/* an SDP: the session's attributes, the media lines in their order */
struct Sdp {
	std::vector<std::pair<std::string, std::string>> attrs;
	std::vector<SdpMedia> media;
};

/* the SDP of body (n octets) into s, without the formats and attributes
   past the limits; false if it has no media line or too many */
bool sdp_parse(const char *body, size_t n, Sdp *s)
{
	std::string text(body, n), session_addr;
	size_t at = 0, nattrs = 0;

	*s = Sdp();
	while (at < text.size()) {
		size_t eol = text.find('\n', at);
		std::string line = text.substr(at, eol == std::string::npos ?
					       std::string::npos : eol - at);
		at = eol == std::string::npos ? text.size() : eol + 1;
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		if (line.size() < 2 || line[1] != '=')
			continue;
		std::string v = line.substr(2);
		switch (line[0]) {
		case 'c': {
			/* IN IP4 <addr> */
			size_t sp = v.rfind(' ');
			std::string a = sp == std::string::npos ? v :
				v.substr(sp + 1);
			a = a.substr(0, a.find('/'));
			if (s->media.empty())
				session_addr = a;
			else
				s->media.back().addr = a;
			break;
		}
		case 'm': {
			/* <media> <port>[/<count>] <proto> <fmt>... */
			SdpMedia m;
			std::vector<std::string> w;
			s32 port;
			for (size_t i = 0; i < v.size();) {
				size_t e = v.find(' ', i);
				if (e == std::string::npos)
					e = v.size();
				if (e > i)
					w.push_back(v.substr(i, e - i));
				i = e + 1;
			}
			if (w.size() < 3 ||
			    !dcore::parse_long(w[1].substr(0, w[1].find('/')),
					       port) ||
			    s->media.size() >= SDP_MAX_MEDIA)
				return false;
			if (w.size() > 3 + SDP_MAX_FMTS)
				w.resize(3 + SDP_MAX_FMTS);
			m.type = w[0];
			m.port = static_cast<s32>(port);
			m.proto = w[2];
			m.addr = session_addr;
			m.fmts.assign(w.begin() + 3, w.end());
			s->media.push_back(m);
			break;
		}
		case 'a': {
			if (++nattrs > SDP_MAX_ATTRS)
				break;
			size_t colon = v.find(':');
			auto a = std::make_pair(v.substr(0, colon),
				colon == std::string::npos ? std::string() :
				v.substr(colon + 1));
			if (s->media.empty())
				s->attrs.push_back(a);
			else
				s->media.back().attrs.push_back(a);
			break;
		}
		default:
			break;
		}
	}
	return !s->media.empty();
}

/* the SDP of msg into s; false if it has none, or none we can read */
bool sdp_of(const struct sip_msg *msg, Sdp *s)
{
	if (!mbuf_get_left(msg->mb) ||
	    !msg_ctype_cmp(&msg->ctyp, "application", "sdp"))
		return false;
	return sdp_parse(reinterpret_cast<const char *>(mbuf_buf(msg->mb)),
			 mbuf_get_left(msg->mb), s);
}

/* the payload type that media line m maps to t38/8000 (RFC 4612), -1
   if none */
s16 t38_rtp_pt(const SdpMedia &m)
{
	for (const std::string &f : m.fmts) {
		long pt;
		if (!dcore::parse_long(f, pt) || pt < 0 || pt > 127)
			continue;
		for (const auto &a : m.attrs) {
			if (!dcore::same_nocase(a.first, "rtpmap"))
				continue;
			std::string v = lower(a.second);
			size_t sp = v.find(' ');
			if (sp != std::string::npos && v.substr(0, sp) == f &&
			    v.compare(sp + 1, 4, "t38/") == 0)
				return static_cast<s16>(pt);
		}
	}
	return -1;
}

/* the T.38 transport of media line m: T38::UDPTL (udptl), T38::TCP
   (TCP or tcptl: TPKT) or T38::RTP (RTP/AVP with t38/8000); -1 if m is
   no image line on one of them */
s16 t38_transport_of(const SdpMedia &m)
{
	std::string p = lower(m.proto);

	if (lower(m.type) != "image")
		return -1;
	if (p == "udptl")
		return T38::UDPTL;
	if (p == "tcp" || p == "tcptl")
		return T38::TCP;
	if (p == "rtp/avp" && t38_rtp_pt(m) >= 0)
		return T38::RTP;
	return -1;
}

/* m is a T.38 line (an image line on UDPTL, TCP or RTP) */
bool is_t38(const SdpMedia &m)
{
	return t38_transport_of(m) >= 0;
}

/* (below) */
bool is_sprt(const SdpMedia &m);

/* the first line of s on of type audio (not modem relay's) or (t38)
   T.38, -1 if none */
s16 line_of(const Sdp &s, bool t38)
{
	for (size_t i = 0; i < s.media.size(); i++)
		if (s.media[i].port > 0 &&
		    (t38 ? is_t38(s.media[i]) :
		     lower(s.media[i].type) == "audio" &&
		     !is_sprt(s.media[i])))
			return static_cast<s16>(i);
	return -1;
}

/*
 *    SRTP (RFC 3711) with its keys in the SDP (RFC 4568's a=crypto)
 */

/* a crypto suite libre's SRTP has: its name, and its master key and
   salt's length */
struct Suite {
	const char *name;
	enum srtp_suite id;
	size_t key;
};
const Suite suites[] = {
	{ "AES_CM_128_HMAC_SHA1_80", SRTP_AES_CM_128_HMAC_SHA1_80, 30 },
	{ "AES_CM_128_HMAC_SHA1_32", SRTP_AES_CM_128_HMAC_SHA1_32, 30 },
	{ "AES_256_CM_HMAC_SHA1_80", SRTP_AES_256_CM_HMAC_SHA1_80, 46 },
	{ "AES_256_CM_HMAC_SHA1_32", SRTP_AES_256_CM_HMAC_SHA1_32, 46 },
};
/* our master keys: as long as the longest suite's */
const size_t KEY_MAX = 46;

/* the far end's a=crypto: its tag, suite and master key (and salt) */
struct Crypto {
	s32 tag = -1;                   /* -1: none */
	const Suite *suite = nullptr;
	std::vector<u8> key;
};

/* m is an SRTP line (RTP/SAVP) */
bool is_savp(const SdpMedia &m)
{
	return lower(m.proto) == "rtp/savp";
}

/* the first a=crypto of line m with a suite we have, one key with no
   MKI, and no session parameter that we cannot obey (RFC 4568 6.1 and
   6.3), and its key (its lifetime left out: no call of ours lasts
   2^31 packets); tag -1 if none */
Crypto crypto_of(const SdpMedia &m)
{
	for (const auto &a : m.attrs) {
		if (!dcore::same_nocase(a.first, "crypto"))
			continue;
		/* <tag> <suite> inline:<key||salt>[|...][;...] [<params>] */
		std::vector<std::string> w;
		for (size_t i = 0; i < a.second.size();) {
			size_t e = a.second.find(' ', i);
			if (e == std::string::npos)
				e = a.second.size();
			if (e > i)
				w.push_back(a.second.substr(i, e - i));
			i = e + 1;
		}
		s32 tag;
		if (w.size() < 3 || !dcore::parse_long(w[0], tag) || tag < 0 ||
		    lower(w[2]).compare(0, 7, "inline:") != 0)
			continue;
		const Suite *suite = nullptr;
		for (const Suite &x : suites)
			if (dcore::same_nocase(w[1], x.name))
				suite = &x;
		if (!suite)
			continue;
		/* (one key: no MKI, which each packet would carry, and
		   no second key after a ";") */
		std::string kp = w[2].substr(7);
		if (kp.find(';') != std::string::npos)
			continue;
		size_t bar = kp.find('|');
		if (bar != std::string::npos &&
		    kp.find(':', bar) != std::string::npos)
			continue;
		/* (session parameters: the window size hint, the FEC
		   order (we have no FEC) and those that begin with "-"
		   are let go; any other, as KDR, UNENCRYPTED_SRTP and
		   unknown ones, makes the attribute one we cannot take:
		   6.3) */
		bool ok = true;
		for (size_t i = 3; i < w.size(); i++) {
			std::string n = w[i].substr(0, w[i].find('='));
			if (n.empty() || (n[0] != '-' &&
					  !dcore::same_nocase(n, "WSH") &&
					  !dcore::same_nocase(n, "FEC_ORDER")))
				ok = false;
		}
		if (!ok)
			continue;
		std::string b64 = kp.substr(0, bar);
		u8 key[64];
		size_t n = sizeof(key);
		if (base64_decode(b64.data(), b64.size(), key, &n) ||
		    n != suite->key)
			continue;
		Crypto c;
		c.tag = tag;
		c.suite = suite;
		c.key.assign(key, key + n);
		return c;
	}
	return Crypto();
}

/* line m's security is what we take: SRTP with a key we can use
   (unless SRTP is off), or plain RTP (unless SRTP is required) */
bool secure_ok(const SdpMedia &m)
{
	if (is_savp(m))
		return cfg_.srtp > 0 && crypto_of(m).tag >= 0;
	return cfg_.srtp < 2;
}

/* format f of audio line m is a voice band data one (V.152: a=gpmd:<f>
   vbd=yes) */
bool is_vbd(const SdpMedia &m, const std::string &f)
{
	for (const auto &a : m.attrs) {
		if (!dcore::same_nocase(a.first, "gpmd"))
			continue;
		size_t sp = a.second.find(' ');
		if (sp != std::string::npos && a.second.substr(0, sp) == f &&
		    lower(a.second.substr(sp + 1)).find("vbd=yes") !=
			    std::string::npos)
			return true;
	}
	return false;
}

/* true if the codec list (start()'s cfg_.codecs, $SIP_CODECS, without
   CLEARMODE for $SIP_CLEARMODE=no and L16 for $SIP_L16=no) has law
   (1 PCMU, 2 PCMA, 3 CLEARMODE, 4 L16) */
bool codec_on(s16 law)
{
	return (cfg_.codecs & (1u << (law - 1))) != 0;
}

/* the first format of audio line m that the codec list has (codec_on():
   PCMU, PCMA, CLEARMODE of RFC 4040, L16/8000), its law into *law (1 mu-law, 2 A-law, 3 CLEARMODE, 4 L16); with V.152 on, a G.711 format marked for voice band
   data rather than the first (unless that is CLEARMODE); -1 if it has
   none, or its security is not what we take (secure_ok()) */
s16 g711_pt(const SdpMedia &m, s16 *law)
{
	s16 first = -1, first_law = 0;

	if (!secure_ok(m))
		return -1;
	for (const std::string &f : m.fmts) {
		s32 pt;
		std::string enc;
		s16 l;

		if (!dcore::parse_long(f, pt) || pt < 0 || pt > 127)
			continue;
		for (const auto &a : m.attrs) {
			if (!dcore::same_nocase(a.first, "rtpmap"))
				continue;
			size_t sp = a.second.find(' ');
			if (sp != std::string::npos &&
			    a.second.substr(0, sp) == f)
				enc = lower(a.second.substr(sp + 1));
		}
		if (enc.empty())
			enc = pt == 0 ? "pcmu/8000" : pt == 8 ? "pcma/8000" : "";
		if (enc.compare(0, 9, "pcmu/8000") == 0)
			l = 1;
		else if (enc.compare(0, 9, "pcma/8000") == 0)
			l = 2;
		else if (enc.compare(0, 14, "clearmode/8000") == 0)
			l = 3;
		else if (enc == "l16/8000" || enc == "l16/8000/1")
			l = 4;
		else
			continue;
		if (!codec_on(l))
			continue;
		if (first < 0) {
			first = static_cast<s16>(pt);
			first_law = l;
			if (l >= 3 || !cfg_.v152)
				break;
		}
		if (l < 3 && is_vbd(m, f)) {
			*law = l;
			return static_cast<s16>(pt);
		}
	}
	if (first >= 0)
		*law = first_law;
	return first;
}

/* the dynamic format of audio line m whose rtpmap (attribute map) is
   enc (lower case), -1 if it has none */
s16 dyn_pt(const SdpMedia &m, const std::string &enc,
	   const char *map = "rtpmap")
{
	for (const std::string &f : m.fmts) {
		s32 pt;

		if (!dcore::parse_long(f, pt) || pt < 96 || pt > 127)
			continue;
		for (const auto &a : m.attrs) {
			if (!dcore::same_nocase(a.first, map))
				continue;
			size_t sp = a.second.find(' ');
			if (sp != std::string::npos &&
			    a.second.substr(0, sp) == f &&
			    lower(a.second.substr(sp + 1)).compare(
				    0, enc.size(), enc) == 0)
				return static_cast<s16>(pt);
		}
	}
	return -1;
}

/* the telephone-event format of audio line m, -1 if it has none */
s16 te_pt(const SdpMedia &m)
{
	return dyn_pt(m, "telephone-event/8000");
}

/* Cisco's NSE format (X-NSE/8000) of audio line m, -1 if it has none
   or $SIP_NSE=no (and none on a clear channel or L16, law:
   g711_pt()'s); its events that we know (192 to 194, as its a=fmtp
   has them: dmd::nse::fmtp_events()) into *events.  A format whose
   a=fmtp has none of them is not taken */
s16 nse_pt(const SdpMedia &m, s16 law, u8 *events)
{
	*events = 0;
	if (!cfg_.nse || law >= 3)
		return -1;
	s16 pt = dyn_pt(m, "x-nse/8000");
	if (pt < 0)
		return -1;
	std::string v;
	const std::string f = std::to_string(pt);
	for (const auto &a : m.attrs) {
		size_t sp = a.second.find(' ');
		if (dcore::same_nocase(a.first, "fmtp") &&
		    sp != std::string::npos && a.second.substr(0, sp) == f)
			v = a.second.substr(sp + 1);
	}
	*events = dmd::nse::fmtp_events(v);
	return *events ? pt : -1;
}

/* the packets of 20 ms of audio that format pt of audio line m takes
   (1, 2 or 4: 20, 10 or 5 ms each): V.152 7.1.0.2, no packet longer
   than the far end's maximum, its a=maxmptime entry for pt (a=ptime
   then ignored), else its a=ptime, else 20 ms */
s16 ptime_parts(const SdpMedia &m, s16 pt)
{
	s32 ms = 20;
	const std::string *mx = m.attr("maxmptime");
	const std::string *pt_attr = m.attr("ptime");
	if (mx) {
		std::vector<std::string> times;
		size_t at = 0;
		while (at < mx->size()) {
			size_t sp = mx->find(' ', at);
			if (sp == std::string::npos)
				sp = mx->size();
			if (sp > at)
				times.push_back(mx->substr(at, sp - at));
			at = sp + 1;
		}
		const std::string want = std::to_string(pt);
		for (size_t i = 0; i < m.fmts.size() && i < times.size(); i++) {
			s32 v;
			if (m.fmts[i] == want && dcore::parse_long(times[i], v) &&
			    v > 0)
				ms = v;
		}
	} else if (pt_attr) {
		s32 v;
		if (dcore::parse_long(*pt_attr, v) && v > 0)
			ms = v;
	}
	return ms >= 20 ? 1 : ms >= 10 ? 2 : 4;
}

/* RFC 2198's redundancy for format pt of audio line m: a red/8000
   format whose a=fmtp has only pt (or that has none), its frames again
   into *level (as its a=fmtp has them, else ours); -1 if it has none
   (or it has no frames again) */
s16 red_pt(const SdpMedia &m, s16 pt, s16 *level)
{
	for (const std::string &f : m.fmts) {
		s32 r;
		bool red = false, ok = true;
		s16 lv = cfg_.red;

		if (!dcore::parse_long(f, r) || r < 96 || r > 127)
			continue;
		for (const auto &a : m.attrs) {
			size_t sp = a.second.find(' ');
			if (sp == std::string::npos ||
			    a.second.substr(0, sp) != f)
				continue;
			if (dcore::same_nocase(a.first, "rtpmap"))
				red = lower(a.second.substr(sp + 1))
					      .compare(0, 8, "red/8000") == 0;
			else if (dcore::same_nocase(a.first, "fmtp")) {
				std::vector<s16> t = dmd::red::fmtp_types(
					a.second.substr(sp + 1));
				ok = !t.empty();
				for (s16 x : t)
					ok = ok && x == pt;
				lv = static_cast<s16>(t.size()) - 1;
			}
		}
		if (red && ok && lv > 0) {
			*level = std::min(lv, cfg_.red);
			return static_cast<s16>(r);
		}
	}
	return -1;
}

/* V.150.1's SSE format (v150fw) of audio line m, -1 if it has none */
s16 sse_pt(const SdpMedia &m)
{
	return dyn_pt(m, "v150fw/8000");
}

/* m is V.150.1's modem relay line (SPRT) */
bool is_sprt(const SdpMedia &m)
{
	return lower(m.proto) == "udpsprt";
}

/* the first modem relay line of s that is on, -1 if none */
s16 sprt_line(const Sdp &s)
{
	for (size_t i = 0; i < s.media.size(); i++)
		if (s.media[i].port > 0 && is_sprt(s.media[i]))
			return static_cast<s16>(i);
	return -1;
}

/* the v150mr format of modem relay line m (its sprtmap), -1 if none */
s16 sprt_pt(const SdpMedia &m)
{
	return dyn_pt(m, "v150mr/8000", "sprtmap");
}

/* the far end's media gateway type (its fmtp's mg: 0 no, 1 single, 2
   double trans-compression; 0 if it says not) on modem relay line m */
int sprt_mg(const SdpMedia &m)
{
	for (const auto &a : m.attrs) {
		if (!dcore::same_nocase(a.first, "fmtp"))
			continue;
		std::string v = lower(a.second);
		for (size_t at = v.find("mg="); at != std::string::npos;
		     at = v.find("mg=", at + 1))
			if (at == 0 || v[at - 1] == ' ' || v[at - 1] == ';')
				return static_cast<int>(
					dcore::leading_long(v.substr(at + 3)));
	}
	return 0;
}

/* the direction of line m of s: its own, else the session's */
std::string direction(const Sdp &s, const SdpMedia &m)
{
	static const char *const dirs[] = { "sendrecv", "sendonly",
					    "recvonly", "inactive" };
	for (const char *d : dirs)
		if (m.attr(d))
			return d;
	for (const char *d : dirs)
		for (const auto &a : s.attrs)
			if (dcore::same_nocase(a.first, d))
				return d;
	return "sendrecv";
}

/* the far end's T.38, from its image line */
struct Peer {
	std::string addr;
	s32 port = 0;
	s32 version = 0;
	s32 max_datagram = 0;
	bool redundancy = false;
	bool fec = false;               /* its T38FaxUdpEC is t38UDPFEC */
	std::string udp_ec;             /* its T38FaxUdpEC, as it is */
	bool local_tcf = false;         /* its T38FaxRateManagement is
					   localTCF (dsp::t38_local_tcf()) */
	s16 transport = T38::UDPTL;     /* T38::UDPTL, RTP or TCP */
	s16 rtp_pt = -1;                /* RTP: its t38/8000 */
	std::string setup;              /* TCP: its a=setup (RFC 4145),
					   lower case, "" if none */
	bool active = false;            /* TCP: we connect to it (else it
					   connects to us) */
	s16 our_pt = -1;                /* RTP: our t38/8000 (take_t38()) */
};

/* the T.38 settings of image line m */
Peer t38_params(const SdpMedia &m)
{
	Peer p;
	const char *rate = nullptr;

	p.addr = m.addr;
	p.port = m.port;
	p.transport = std::max<s16>(t38_transport_of(m), T38::UDPTL);
	p.rtp_pt = t38_rtp_pt(m);
	if (const std::string *v = m.attr("setup"))
		p.setup = lower(*v);
	for (const auto &a : m.attrs) {
		std::string n = lower(a.first);
		if (n == "t38faxversion")
			p.version =
				static_cast<s32>(dcore::leading_long(a.second));
		else if (n == "t38faxmaxdatagram" || n == "t38maxdatagram")
			p.max_datagram = static_cast<s32>(
				dcore::leading_long(a.second));
		else if (n == "t38faxudpec") {
			p.udp_ec = a.second;
			p.redundancy =
				dsp::t38_udp_ec_redundancy(a.second.c_str());
			p.fec = dsp::t38_udp_ec_fec(a.second.c_str());
		} else if (n == "t38faxratemanagement")
			rate = a.second.c_str();
	}
	p.local_tcf = dsp::t38_local_tcf(rate, p.transport == T38::TCP);
	return p;
}

/* a media line of ours: our audio (RTP), our T.38 (UDPTL), our modem
   relay (SPRT), or another line off */
struct Line {
	enum Kind { AUDIO, IMAGE, SPRT, OFF } kind = AUDIO;
	s16 pt = -1;                    /* audio: the format agreed, -1 if
					   none yet (both offered); SPRT:
					   v150mr's */
	s16 sse = -1;                   /* audio: V.150.1's SSE format, -1
					   for none */
	s16 law = 0;
	s16 te = -1;                    /* audio: telephone-event's format
					   agreed, -1 if none */
	s16 nse = -1;                   /* audio: Cisco's NSE format agreed
					   (the far end's), -1 if none, and */
	u8 nse_events = 0;              /* its events (dmd::nse's set) */
	s16 red = -1;                   /* audio: RFC 2198's redundancy's
					   format agreed, -1 if none, and */
	s16 red_level = 0;              /* the frames again in it */
	s32 crypto = -1;                /* audio: SRTP, the a=crypto tag
					   agreed (-1: plain RTP) */
	const Suite *suite = nullptr;   /* and its suite */
	std::string dir = "sendrecv";
	s32 version = 0;                /* image: T38FaxVersion */
	std::string udp_ec = "t38UDPRedundancy";  /* image: T38FaxUdpEC */
	bool local_tcf = false;         /* image: T38FaxRateManagement
					   localTCF, else transferredTCF */
	s16 transport = T38::UDPTL;     /* image: T38::UDPTL, RTP or TCP */
	s16 t38_pt = T38_RTP_PT;        /* image, RTP: our t38/8000 */
	std::string setup = "actpass";  /* image, TCP: our a=setup */
	std::string type, proto, fmts;  /* off: the far end's line */
};

/* our audio line in answer to line m of s (with a G.711 format) */
Line audio_answer(const Sdp &s, const SdpMedia &m)
{
	Line l;
	std::string d = direction(s, m);

	l.pt = g711_pt(m, &l.law);
	/* (no events on a clear channel: their tones would be data) */
	l.te = l.law == 3 ? -1 : te_pt(m);
	l.nse = nse_pt(m, l.law, &l.nse_events);
	/* (no redundancy for L16: its packets are twice as long) */
	l.red = cfg_.red > 0 && l.pt >= 0 && l.law != 4 ?
		red_pt(m, l.pt, &l.red_level) : -1;
	if (is_savp(m)) {
		Crypto c = crypto_of(m);
		l.crypto = c.tag;
		l.suite = c.suite;
	}
	l.dir = d == "sendonly" ? "recvonly" : d == "recvonly" ? "sendonly" :
		d == "inactive" ? "inactive" : "sendrecv";
	return l;
}

/* our image (T.38) line, T38FaxVersion version, T38FaxUdpEC udp_ec,
   on transport (T38::UDPTL, RTP or TCP); localTCF on TCP (T.38 clause
   8), else transferredTCF */
Line image_line(s32 version, const char *udp_ec = "t38UDPRedundancy",
		s16 transport = T38::UDPTL)
{
	Line l;
	l.kind = Line::IMAGE;
	l.version = version;
	l.udp_ec = udp_ec;
	l.transport = transport;
	l.local_tcf = transport == T38::TCP;
	return l;
}

/* our image line in answer to the far end's T.38 p, of T38FaxVersion
   version: its transport, its RTP payload type, its
   T38FaxRateManagement (Annex D: the answer has the offer's), and for
   TCP our a=setup (RFC 4145: active if we connect, else passive) */
Line image_answer(const Peer &p, s32 version)
{
	Line l = image_line(version,
		dsp::t38_udp_ec_answer(p.udp_ec.c_str()), p.transport);
	l.local_tcf = p.local_tcf;
	if (p.rtp_pt >= 0)
		l.t38_pt = p.rtp_pt;
	l.setup = p.active ? "active" : "passive";
	return l;
}

/* our answer to s: l in line i's place, the other lines off */
std::vector<Line> mirror(const Sdp &s, size_t i, const Line &l)
{
	std::vector<Line> v;

	for (size_t k = 0; k < s.media.size(); k++) {
		if (k == i) {
			v.push_back(l);
			continue;
		}
		Line off;
		off.kind = Line::OFF;
		off.type = s.media[k].type;
		off.proto = s.media[k].proto;
		for (const std::string &f : s.media[k].fmts)
			off.fmts += (off.fmts.empty() ? "" : " ") + f;
		if (off.fmts.empty())
			off.fmts = "0";
		v.push_back(off);
	}
	return v;
}

/* our modem relay line, v150mr in format pt */
Line sprt_line_of(s16 pt)
{
	Line l;
	l.kind = Line::SPRT;
	l.pt = pt;
	return l;
}

/* the index of the first of lines of kind, -1 if none */
s16 find(const std::vector<Line> &lines, Line::Kind kind)
{
	for (size_t i = 0; i < lines.size(); i++)
		if (lines[i].kind == kind)
			return static_cast<s16>(i);
	return -1;
}

/* our T.38 line's attributes: version, T38FaxUdpEC udp_ec (none if
   it is ""), localTCF (local_tcf) or transferredTCF, datagrams of 400
   octets */
std::string t38_attrs(s32 version, const std::string &udp_ec,
		      bool local_tcf)
{
	return "a=T38FaxVersion:" + std::to_string(version) + "\r\n"
		"a=T38MaxBitRate:14400\r\n"
		"a=T38FaxRateManagement:" +
		(local_tcf ? "localTCF" : "transferredTCF") + "\r\n"
		"a=T38FaxMaxBuffer:2000\r\n"
		"a=T38FaxMaxDatagram:400\r\n" +
		(udp_ec.empty() ? std::string() :
		 "a=T38FaxUdpEC:" + udp_ec + "\r\n");
}

/* V.152's a=maxmptime for an audio line of audio formats of ours (20
   ms each) and then others (events, redundancy: "-" each) */
std::string maxmptime(int audio, int others)
{
	std::string s = "a=maxmptime:";
	for (int i = 0; i < audio + others; i++)
		s += std::string(i ? " " : "") + (i < audio ? "20" : "-");
	return s + "\r\n";
}

/* an mbuf of s, at its start; NULL if there is no memory for it */
struct mbuf *mbuf_of(const std::string &s)
{
	struct mbuf *mb = mbuf_alloc(s.size() + 1);

	if (!mb)
		return nullptr;
	if (mbuf_write_mem(mb, reinterpret_cast<const u8 *>(s.data()),
			   s.size())) {
		mem_deref(mb);
		return nullptr;
	}
	mbuf_set_pos(mb, 0);
	return mb;
}


/*
 *    the audio
 */

/* the far end's samples by their RTP timestamps, played out at a fixed
   delay behind the first (the audio thread's) */
class Jitter {
public:
	/* empty, to start over with the next packet */
	void reset() { started_ = false; }

	/* its delay from the next start on: ms */
	void delay(s16 ms) { delay_ = ms * static_cast<s32>(RATE / 1000); }

	/* the sample k of a packet p in law (G.711's: 1 mu-law, 2 and 3
	   A-law; 4 L16, two octets a sample, the most significant first) */
	static s16 sample(const u8 *p, size_t k, s16 law)
	{
		if (law == 4)
			return static_cast<s16>(static_cast<u16>(
				p[2 * k] << 8 | p[2 * k + 1]));
		return static_cast<s16>(dsp::g711::decode(law >= 2, p[k]));
	}

	/* a packet of octets (n of them) in law (see sample()) at ts from
	   source ssrc; why the buffer started over for it, or NULL */
	const char *put(u32 ssrc, u32 ts, const u8 *p,
			size_t n, s16 law)
	{
		const char *why = nullptr;
		s32 d;

		if (law == 4)
			n /= 2;
		if (!n || n > static_cast<size_t>(JB_MAX))
			return nullptr;
		packets++;
		if (!started_ || ssrc != ssrc_) {
			if (started_)
				why = "another source";
			restart(ssrc, ts);
		}
		d = static_cast<s32>(ts - play_);
		if (d + static_cast<s32>(n) > JB_MAX || d < -JB_MAX) {
			/* a jump, or the backlog too long */
			why = "a jump in time";
			restart(ssrc, ts);
		} else if (d + static_cast<s32>(n) <= 0) {
			/* late: dropped (its time played as silence),
			   unless they have been late for a while, the
			   buffer dry (the far end's clock slower than
			   ours) */
			late++;
			late_max = std::max(late_max,
					    static_cast<u32>(-d));
			if (static_cast<s32>(end_ - play_) > 0 ||
			    ++late_run < LATE_RUN)
				return nullptr;
			why = "run dry";
			restart(ssrc, ts);
		}
		late_run = 0;
		if (why)
			restarts++;
		d = static_cast<s32>(ts - play_);
		for (size_t k = 0; k < n; k++) {
			u32 i;
			if (d + static_cast<s32>(k) < 0)
				continue;
			i = (ts + static_cast<u32>(k)) & MASK;
			buf_[i] = sample(p, k, law);
			valid_[i] = 1;
		}
		if (static_cast<s32>(ts + static_cast<u32>(n) - end_) >
		    0)
			end_ = ts + static_cast<u32>(n);
		return why;
	}

	/* a redundant copy (RFC 2198) of n octets in law (see sample())
	   at ts from source ssrc, of a packet that may not have come: the
	   samples of it that have not, while there is time to play them
	   (none if the buffer has not started, or has another source);
	   true if it had any */
	bool fill(u32 ssrc, u32 ts, const u8 *p, size_t n, s16 law)
	{
		bool any = false;

		if (law == 4)
			n /= 2;
		if (!started_ || ssrc != ssrc_ || !n ||
		    n > static_cast<size_t>(JB_MAX))
			return false;
		s32 d = static_cast<s32>(ts - play_);
		if (d + static_cast<s32>(n) <= 0 ||
		    d + static_cast<s32>(n) > JB_MAX)
			return false;
		for (size_t k = 0; k < n; k++) {
			u32 i;
			if (d + static_cast<s32>(k) < 0)
				continue;
			i = (ts + static_cast<u32>(k)) & MASK;
			if (valid_[i])
				continue;
			buf_[i] = sample(p, k, law);
			valid_[i] = 1;
			any = true;
		}
		if (any)
			recovered++;
		return any;
	}

	/* the packets put, those late and the latest of them (samples),
	   the times it started over; the redundant copies that filled a
	   gap (fill()), the samples played as silence for want of a
	   packet with later ones come */
	u32 packets = 0, late = 0, late_max = 0, restarts = 0;
	u32 recovered = 0, lost = 0;

	/* the next n samples to play (silence where none came) */
	void get(s16 *out, size_t n)
	{
		for (size_t k = 0; k < n; k++) {
			u32 t = play_ + static_cast<u32>(k);
			u32 i = t & MASK;
			out[k] = started_ && valid_[i] ? buf_[i] : 0;
			if (started_ && !valid_[i] &&
			    static_cast<s32>(t - first_) >= 0 &&
			    static_cast<s32>(end_ - t) > 0)
				lost++;
			valid_[i] = 0;
		}
		if (started_)
			play_ += static_cast<u32>(n);
	}

private:
	static const u32 SIZE = 32768, MASK = SIZE - 1;
	s16 buf_[SIZE];
	u8 valid_[SIZE] = {};
	bool started_ = false;
	u16 late_run = 0;       /* late packets in a row, the buffer dry */
	u32 ssrc_ = 0;
	u32 play_ = 0;          /* the timestamp to play next */
	u32 end_ = 0;           /* the end of the latest packet */
	u32 first_ = 0;         /* the first packet's, since the start */
	s32 delay_ = 60 * RATE / 1000;  /* (samples) */

	/* PCM modems send frames of 6 samples (V.90, V.92, x2, V.91, and
	   the robbed bits of the network) or 8 (K56flex): a start over of
	   the same source moves the play-out by a multiple of both, so
	   the frames stay where the modem's receiver has them */
	static const s32 FRAME_SAMPLES = 24;

	/* started over at ts of stream ssrc: empty, playing delay_ behind
	   it.  For the same source (a jump, a backlog too long, run dry)
	   the delay is up to 23 samples (3 ms) longer, so that the
	   play-out moves by a whole number of PCM frames
	   (FRAME_SAMPLES) */
	void restart(u32 ssrc, u32 ts)
	{
		u32 play = ts - static_cast<u32>(delay_);
		if (started_ && ssrc == ssrc_) {
			s32 d = static_cast<s32>(play - play_) %
				FRAME_SAMPLES;
			if (d < 0)
				d += FRAME_SAMPLES;
			play -= static_cast<u32>(d);
		}
		dsp::zero(valid_);
		started_ = true;
		ssrc_ = ssrc;
		play_ = play;
		end_ = first_ = ts;
	}
};

/* a call's SRTP: our packets protected with our key, the far end's
   checked and opened with theirs (libre's SRTP) */
class Srtp {
public:
	/* for suite x with our key ours and theirs (x.key octets each);
	   NULL if it cannot be (no AES in libre's build) */
	static std::shared_ptr<Srtp> make(const Suite &x, const u8 *ours,
					  const u8 *theirs)
	{
		std::shared_ptr<Srtp> p(new Srtp);
		if (srtp_alloc(&p->tx_, x.id, ours, x.key, 0) ||
		    srtp_alloc(&p->rx_, x.id, theirs, x.key, 0))
			return nullptr;
		return p;
	}
	/* the contexts freed */
	~Srtp()
	{
		mem_deref(tx_);
		mem_deref(rx_);
	}
	Srtp(const Srtp &) = delete;
	Srtp &operator=(const Srtp &) = delete;

	/* RTP packet p of n octets (room for TAG_MAX more) protected in
	   place: its new length, 0 if it can't be */
	size_t protect(u8 *p, size_t n) { return run(tx_, p, n, true); }
	/* SRTP packet p of n octets checked and opened in place: the RTP
	   packet's length, 0 if it is not good */
	size_t open(u8 *p, size_t n) { return run(rx_, p, n, false); }
	/* RTCP packet p of n octets protected in place (SRTCP, RFC 3711
	   3.4): its new length, 0 if it can't be */
	size_t protect_rtcp(u8 *p, size_t n)
	{
		return run(tx_, p, n, true, true);
	}
	/* SRTCP packet p of n octets checked and opened in place: the
	   RTCP packet's length, 0 if it is not good */
	size_t open_rtcp(u8 *p, size_t n)
	{
		return run(rx_, p, n, false, true);
	}

	/* (SRTCP: its index, 4 octets, and the tag) */
	static const size_t TAG_MAX = 16;

private:
	Srtp() = default;
	struct srtp *tx_ = nullptr, *rx_ = nullptr;

	/* p (n octets) through ctx in place, encrypting or not, RTP or
	   RTCP: see protect().  No buffer is allocated: libre's mbuf is
	   p itself.  Its size is n, and TAG_MAX more to encrypt, which
	   each suite of ours needs at the most (RFC 3711: an HMAC-SHA1
	   tag of 10 octets, and SRTCP's index of 4 before it; libre also
	   writes the ROC, 4 octets, where the tag goes).  Thus libre never
	   grows the buffer, which is not one of its own. */
	static size_t run(struct srtp *ctx, u8 *p, size_t n, bool encrypt,
			  bool rtcp = false)
	{
		struct mbuf mb;

		mb.buf = p;
		mb.size = n + (encrypt ? TAG_MAX : 0);
		mb.pos = 0;
		mb.end = n;
		int err = rtcp ?
			(encrypt ? srtcp_encrypt(ctx, &mb) :
			 srtcp_decrypt(ctx, &mb)) :
			(encrypt ? srtp_encrypt(ctx, &mb) :
			 srtp_decrypt(ctx, &mb));
		if (err || mb.buf != p || mb.end > n + TAG_MAX ||
		    mb.pos > mb.end)
			return 0;
		size_t out = mb.end - mb.pos;
		if (mb.pos)
			memmove(p, p + mb.pos, out);
		return out;
	}
};

/* a call's audio: the modem's socket and the call's RTP, a thread on
   the clock between them.  Until active(), and while on T.38, no
   frames pass (the thread looks for the modem's hanging up); a failed
   socket is told to the SIP thread (MQ_MODEM_GONE) */
/*
 *    V.150.1's modem relay: the session (v150.h) and its SPRT socket,
 *    the audio thread's (its SSE, SPRT's packets each tick) and the
 *    modem's (its state, its octets) both
 */
class Relay {
public:
	/* the caller's or the answerer's session on SPRT socket fd to the
	   far end's peer (len), v150mr in format pt, the far end's mg;
	   call serial */
	Relay(bool caller, int fd, const struct sockaddr_storage &peer,
	      socklen_t len, s16 pt, int mg, u32 serial)
		: s_(caller, static_cast<u8>(pt), mg), fd_(fd), peer_(peer),
		  len_(len), serial_(serial)
	{
		latch_.expect(reinterpret_cast<const struct sockaddr *>(
			&peer_));
	}

	/* the far end's SPRT packets in, ours out (at now, ms); a change
	   of phase told */
	void tick(u64 now)
	{
		u8 b[2048];
		std::lock_guard<std::mutex> lk(mu_);

		for (;;) {
			struct sockaddr_storage from = {};
			socklen_t from_len = sizeof(from);
			ssize_t n = recvfrom(fd_, reinterpret_cast<char *>(b),
					     sizeof(b), MSG_DONTWAIT,
					     reinterpret_cast<struct sockaddr *>(
						     &from), &from_len);
			const struct sockaddr *src =
				reinterpret_cast<const struct sockaddr *>(&from);
			if (n < 0 && errno == EINTR)
				continue;
			if (n < 0)
				break;
			/* (only the far end's: peer_filter.h) */
			if (!latch_.allow(src))
				continue;
			if (s_.packet_in(b, static_cast<size_t>(n), now))
				latch_.take(src);
		}
		out_.clear();
		s_.poll(now, &out_);
		for (const auto &p : out_)
			(void)sendto(fd_, reinterpret_cast<const char *>(
					     p.data()), p.size(), MSG_DONTWAIT,
				     reinterpret_cast<const struct sockaddr *>(
					     &peer_), len_);
		told();
	}
	/* the far end's SSE in (its payload p, n octets) */
	void sse_in(const u8 *p, size_t n)
	{
		dmd::v150::Sse e;
		if (!dmd::v150::sse_decode(p, n, &e))
			return;
		std::lock_guard<std::mutex> lk(mu_);
		say(4, "call %" PRIu32 ": SSE in: event %u, reason %u, %04x",
		    serial_, e.event, e.ric, e.info);
		s_.sse_in(e, tmr_jiffies());
		told();
	}
	/* an SSE of ours to send, false for none */
	bool sse_out(dmd::v150::Sse *e)
	{
		std::lock_guard<std::mutex> lk(mu_);
		return s_.sse_out(e);
	}
	/* the answerer's answer tone is on */
	bool answer_tone()
	{
		std::lock_guard<std::mutex> lk(mu_);
		return s_.answer_tone();
	}
	/* modem relay is on (no audio) */
	bool relaying()
	{
		std::lock_guard<std::mutex> lk(mu_);
		return s_.relaying();
	}
	/* (sip::relay_state()) the session started, its state */
	s16 state(s32 *tx, s32 *rx)
	{
		std::lock_guard<std::mutex> lk(mu_);
		s_.start(tmr_jiffies());
		return static_cast<s16>(s_.state(tx, rx));
	}
	/* (sip::relay_read()) */
	s32 read(u8 *buf, s32 max)
	{
		std::lock_guard<std::mutex> lk(mu_);
		return static_cast<s32>(
			s_.read(buf, static_cast<size_t>(max)));
	}
	/* (sip::relay_write()) */
	s32 write(const u8 *buf, s32 n)
	{
		std::lock_guard<std::mutex> lk(mu_);
		return static_cast<s32>(s_.write(
			buf, static_cast<size_t>(n), tmr_jiffies()));
	}
	/* our end hangs up: its CLEARDOWN out at once */
	void hangup()
	{
		u64 now = tmr_jiffies();
		{
			std::lock_guard<std::mutex> lk(mu_);
			if (s_.phase() == dmd::v150::Session::OVER)
				return;
			s_.hangup(now);
		}
		tick(now);
	}

private:
	/* (under mu_) a new phase, to the log */
	void told()
	{
		using dmd::v150::Session;
		Session::Phase p = s_.phase();
		if (p == told_)
			return;
		told_ = p;
		if (p == Session::RELAY)
			say(3, "call %" PRIu32 ": modem relay on (SPRT)",
			    serial_);
		else if (p == Session::UP) {
			s32 tx = 0, rx = 0;
			s_.state(&tx, &rx);
			say(3, "call %" PRIu32 ": modem relay up, %" PRId32
			    "/%" PRId32 " bit/s", serial_, tx, rx);
		} else if (p == Session::OVER)
			say(3, "call %" PRIu32 ": modem relay over: %s "
			    "(%u retransmitted)", serial_, s_.why().c_str(),
			    s_.sprt().retransmits());
	}

	std::mutex mu_;
	dmd::v150::Session s_;
	dmd::v150::Packets out_;        /* tick()'s, its room kept */
	dmd::v150::Session::Phase told_ = dmd::v150::Session::IDLE;
	int fd_;
	struct sockaddr_storage peer_;
	socklen_t len_;
	u32 serial_;
	dmd::Latch latch_;              /* (under mu_) the far end's
					   address */
};

class Media {
public:
	/* audio for the modem's socket modem, RTP socket rtp and RTCP
	   socket rtcp (-1: none), of family, call serial, told on mq; not
	   yet started */
	Media(int modem, int rtp, int rtcp, int family, u32 serial,
	      struct mqueue *mq)
		: modem_(modem), rtp_(rtp), rtcp_(rtcp), family_(family),
		  serial_(serial), mq_(mq), seq_(rand_u16()), ts_(rand_u32()),
		  ssrc_(rand_u32())
	{
		u8 r[12];

		jb_.delay(cfg_.jitter_ms);
		rand_bytes(r, sizeof(r));
		cname_ = dmd::rtcp::cname(r);
	}
	/* the thread stopped */
	~Media() { stop(); }
	Media(const Media &) = delete;
	Media &operator=(const Media &) = delete;

	/* the RTP socket's address family */
	int family() const { return family_; }

	/* the thread started; false if it can't be */
	bool start()
	{
		try {
			thread_ = std::thread(&Media::run, this);
		} catch (const std::system_error &e) {
			say(1, "the audio thread: %s", e.what());
			return false;
		}
		return true;
	}

	/* the thread ended, the modem's socket shut down first (a read the
	   thread waits in returns, and the modem sees the call end) and
	   closed */
	void stop()
	{
		quit_ = true;
		if (modem_ >= 0)
			shutdown(modem_, SHUT_RDWR);
		if (thread_.joinable()) {
			thread_.join();
			say(4, "call %" PRIu32 ": audio: %" PRIu32 " packets "
			    "in, %" PRIu32 " late (by %" PRIu32 " ms at the "
			    "most), "
			    "%" PRIu32 " restarts", serial_,
			    jb_.packets, jb_.late, jb_.late_max / (RATE / 1000),
			    jb_.restarts);
			if (jb_.lost || jb_.recovered || red_sent_)
				say(3, "call %" PRIu32 ": audio: %" PRIu32 " ms "
				    "lost (played as silence), %" PRIu32
				    " packets recovered from redundancy, %"
				    PRIu32 " sent with it (RFC 2198)", serial_,
				    jb_.lost / (RATE / 1000), jb_.recovered,
				    red_sent_);
			if (bad_)
				say(3, "call %" PRIu32 ": %" PRIu32 " SRTP "
				    "packets failed their check", serial_,
				    bad_);
			if (latch_.dropped())
				say(3, "call %" PRIu32 ": %" PRIu32 " RTP "
				    "packets from an address that is not the "
				    "far end's dropped", serial_,
				    latch_.dropped());
			if (ticks_late_ || ticks_reset_)
				say(3, "call %" PRIu32 ": audio clock: %"
				    PRIu32 " ticks late by 20 ms or more (by "
				    "%" PRIu32 " ms at the most), %" PRIu32
				    " starts over; the modem's answer took %"
				    PRIu32 " ms at the most", serial_,
				    ticks_late_, late_ms_max_, ticks_reset_,
				    answer_ms_max_);
		}
		if (modem_ >= 0) {
			say(4, "audio socket %d closed", modem_);
			dmd::fd_close(modem_);
		}
		modem_ = -1;
	}

	/* the far end's RTP at a (len), its RTCP at ra (rlen), in payload
	   type pt of law, its telephone-events in te (-1: none), RFC 2198's
	   redundancy in red with level frames again (-1: none), each 20 ms
	   of ours in parts packets (1, 2 or 4: ptime_parts()); send:
	   whether it is to have ours */
	void remote(const struct sockaddr_storage &a, socklen_t len,
		    const struct sockaddr_storage &ra, socklen_t rlen, s16 pt,
		    s16 law, s16 te, s16 red, s16 level, s16 parts, bool send)
	{
		std::lock_guard<std::mutex> lk(mu_);
		parts_ = parts;
		peer_ = a;
		peer_len_ = len;
		rtcp_peer_ = ra;
		rtcp_len_ = rlen;
		peer_gen_++;
		pt_ = pt;
		law_ = law;
		te_ = te;
		red_ = red;
		red_level_ = std::min(level, RED_MAX);
		send_ = send;
	}

	/* Cisco's NSE in format pt from now on (-1: none), the events
	   agreed (dmd::nse's set) */
	void nse(s16 pt, u8 events)
	{
		std::lock_guard<std::mutex> lk(mu_);
		nse_ = pt;
		nse_events_ = pt >= 0 ? events : 0;
	}

	/* the call's SRTP from now on (NULL: plain RTP) */
	void keys(std::shared_ptr<Srtp> k)
	{
		std::lock_guard<std::mutex> lk(mu_);
		srtp_ = std::move(k);
	}
	/* it has SRTP */
	bool secure()
	{
		std::lock_guard<std::mutex> lk(mu_);
		return srtp_ != nullptr;
	}

	/* frames pass (on) or not */
	void active(bool on)
	{
		std::lock_guard<std::mutex> lk(mu_);
		active_ = on;
	}

	/* V.150.1's modem relay r for the call (NULL: none), its SSE in
	   format sse */
	void relay(std::shared_ptr<Relay> r, s16 sse)
	{
		std::lock_guard<std::mutex> lk(mu_);
		relay_ = std::move(r);
		sse_ = sse;
	}

private:
	int modem_, rtp_, rtcp_, family_;
	u32 serial_;
	struct mqueue *mq_;
	std::thread thread_;
	std::atomic<bool> quit_{false};

	/* (under mu_) as remote() and active() have it */
	std::mutex mu_;
	bool active_ = false, send_ = false;
	struct sockaddr_storage peer_ = {};
	socklen_t peer_len_ = 0;
	struct sockaddr_storage rtcp_peer_ = {};
	socklen_t rtcp_len_ = 0;
	u32 peer_gen_ = 0;              /* remote() calls */
	s16 pt_ = 0, law_ = 1, te_ = -1, red_ = -1, red_level_ = 0;
	s16 parts_ = 1;                 /* packets for each 20 ms of ours */
	std::shared_ptr<Srtp> srtp_;
	std::shared_ptr<Relay> relay_;
	s16 sse_ = -1;
	s16 nse_ = -1;                  /* Cisco's NSE format, -1 if none, */
	u8 nse_events_ = 0;             /* and its events agreed */

	/* the thread's own */
	std::shared_ptr<Srtp> crypt_;   /* srtp_, this tick's */
	/* the far end's address: the packets from other addresses are
	   dropped (peer_filter.h); the remote() call it expects */
	dmd::Latch latch_;
	u32 latch_gen_ = 0;
	Jitter jb_;
	u32 bad_ = 0;                   /* SRTP packets that failed */
	u16 seq_;
	u32 ts_, ssrc_;
	bool marker_ = true;
	/* the far end's packets had our SSRC (RFC 3550 8.2): ours was
	   changed once; after that it is a loop, only logged */
	bool collided_ = false;

	/* RTCP (RFC 3550 6): the far end's source's statistics, what we
	   sent (all of it, and since the last report), our CNAME, the
	   time of the next report (ms on tmr_jiffies()'s clock, 0: none
	   yet), whether a report has gone (a BYE at the end then) */
	dmd::rtcp::Receiver rtcp_rx_;
	dmd::rtcp::Sender rtcp_tx_;
	bool sent_since_report_ = false;
	std::string cname_;
	u64 rtcp_next_ = 0;
	bool rtcp_sent_ = false;
	/* the far end's RTCP address, this tick's (rtcp_peer_) */
	struct sockaddr_storage rtcp_peer_tick_ = {};
	socklen_t rtcp_len_tick_ = 0;

	/* RFC 2198: the frames we sent last (oldest first), to go again;
	   the packets sent with them */
	struct Past {
		u32 ts;
		s16 pt;
		u16 n;                  /* its samples in d */
		u8 d[2 * SAMPLES];      /* (two octets a sample in L16) */
	};
	std::vector<Past> past_;
	u32 red_sent_ = 0;
	/* the audio thread's clock: the ticks that woke a tick or more
	   late, the latest of them (ms), its starts over from now; the
	   modem's slowest answer to a frame (ms) */
	u32 ticks_late_ = 0, late_ms_max_ = 0, ticks_reset_ = 0;
	s16 nse_tick_ = -1;             /* nse_ for this tick */
	dmd::nse::Session nse_s_;       /* the call's NSE state */
	dmd::nse::ToneWatch nse_tone_;  /* our modem's answer tone */
	/* an NSE of ours to send: its event, timestamp, the copies left */
	struct NseTx {
		u8 ev;
		u32 ts;
		s16 left;
	};
	std::vector<NseTx> nse_tx_;
	u32 answer_ms_max_ = 0;
	std::vector<dmd::red::Block> blocks_;

	/* the hook flash being sent (RFC 4733): its timestamp, length and
	   duration so far (samples), its last packet's copies sent (0 while
	   it lasts), whether one is on */
	u32 ev_ts_ = 0;
	u32 ev_len_ = 0, ev_dur_ = 0;
	s16 ev_ends_ = 0;
	bool ev_on_ = false, ev_first_ = false;

	/* the far end's telephone-events, played into the modem's audio
	   as the tones they stand for (rtp_events.h) */
	dmd::EventPlayer rx_events_;

	/* the modem relay (relay_, this tick's); our SSEs going, each
	   three times with its timestamp; the answerer's ANSam as RFC
	   4733 events: its timestamp, duration so far, the copies of its
	   last packet sent (0 while it lasts), whether it is on */
	std::shared_ptr<Relay> rl_;
	struct SseTx {
		dmd::v150::Sse e;
		u32 ts;
		s16 left;
	};
	std::vector<SseTx> sse_tx_;
	u32 ans_ts_ = 0, ans_dur_ = 0;
	s16 ans_ends_ = 0;
	/* the last segment of a long ANSam: its timestamp, the copies of
	   its last packet still to go */
	u32 ans_seg_ts_ = 0;
	s16 ans_seg_left_ = 0;
	bool ans_on_ = false;

	/* the socket has failed (what): told once, the thread to end */
	void failed(const char *what)
	{
		say(4, "audio socket %d: %s", modem_, what);
		mqueue_push(mq_, MQ_MODEM_GONE,
			    reinterpret_cast<void *>(
				    static_cast<uintptr_t>(serial_)));
	}

	/* a Cisco NSE packet's payload b (n octets) at timestamp ts: told
	   once for each event (its copies have the same timestamp), not
	   played.  192 and 193 from the far end go back to it (the end
	   that did not hear the tone answers so), 194 (back to voice)
	   lets our tone start passthrough again */
	void nse_in(const u8 *b, size_t n, u32 ts)
	{
		u8 reply = 0;
		u8 e = nse_s_.packet(b, n, ts, &reply);
		if (!e)
			return;
		say(3, "call %" PRIu32 ": the far end's NSE %u (%s)", serial_,
		    unsigned{e}, dmd::nse::name(e));
		if (e == dmd::nse::VOICE)
			nse_tone_.reset();
		if (reply)
			nse_send(reply, "back");
	}

	/* our NSE e to the far end: three copies, a frame apart, at this
	   frame's timestamp (how is for the log) */
	void nse_send(u8 e, const char *how)
	{
		say(3, "call %" PRIu32 ": NSE %u (%s) %s", serial_,
		    unsigned{e}, dmd::nse::name(e), how);
		nse_tx_.push_back({ e, ts_, 3 });
	}

	/* this frame's part of Cisco's NSE: our modem's audio (out) into
	   the tone watch (192 at its 2100 Hz tone, 193 at its phase
	   reversals, once each), then a copy of each NSE that waits to
	   the far end in format nse.  None if send is false */
	void nse_frame(const s16 *out, s16 nse, bool send,
		       const struct sockaddr_storage &peer, socklen_t len)
	{
		u8 p[12 + 4 + Srtp::TAG_MAX];

		if (nse < 0 || !send) {
			nse_tx_.clear();
			return;
		}
		u8 found = nse_tone_.feed(out, SAMPLES);
		for (u8 e : { dmd::nse::UPSPEED, dmd::nse::EC_OFF })
			if ((found & dmd::nse::bit(e)) && nse_s_.ours(e))
				nse_send(e, e == dmd::nse::UPSPEED ?
					 "out: our answer tone" :
					 "out: its phase reversal");
		for (NseTx &t : nse_tx_) {
			header(p, nse, t.left == 3, t.ts);
			dmd::nse::encode(t.ev, p + 12);
			send_packet(p, 12 + 4, peer, len);
			t.left--;
		}
		nse_tx_.erase(std::remove_if(nse_tx_.begin(), nse_tx_.end(),
					     [](const NseTx &t) {
						     return t.left <= 0;
					     }),
			      nse_tx_.end());
	}

	/* a telephone-event packet's payload b (n octets) at timestamp ts
	   to the player; what began, told */
	void event_in(const u8 *b, size_t n, u32 ts)
	{
		dmd::EventPlayer::Began e = rx_events_.packet(b, n, ts);

		switch (e.kind) {
		case dmd::EventPlayer::PLAYED:
			say(4, "call %" PRIu32 ": %s (RFC 4733 event %d), "
			    "played as its tone", serial_, e.name, e.event);
			break;
		case dmd::EventPlayer::FLASH:
			say(3, "call %" PRIu32 ": the far end's hook flash "
			    "(RFC 4733 event 16): no signal of a line stands "
			    "for it, ignored", serial_);
			break;
		case dmd::EventPlayer::NOT_PLAYED:
			say(4, "call %" PRIu32 ": %s (RFC 4733 event %d): its "
			    "signal is in the audio", serial_, e.name, e.event);
			break;
		case dmd::EventPlayer::UNKNOWN:
			say(3, "call %" PRIu32 ": RFC 4733 event %d, unknown: "
			    "ignored", serial_, e.event);
			break;
		default:
			break;
		}
	}

	/* a block of audio, format p, n octets at ts from ssrc (primary:
	   the packet's own, else a redundant copy): to the jitter buffer
	   if it is in G.711 or L16 (pt of law, or a static G.711 one) */
	void audio_in(s16 p, u32 ssrc, u32 ts, const u8 *d, size_t n,
		      bool primary, s16 pt, s16 law)
	{
		s16 l;

		if (p == pt)
			l = law;
		else if (p == 0 || p == 8)
			l = p == 8 ? 2 : 1;
		else
			return;
		if (!primary) {
			jb_.fill(ssrc, ts, d, n, l);
			return;
		}
		const char *why = jb_.put(ssrc, ts, d, n, l);
		if (why)
			say(3, "call %" PRIu32 ": the jitter buffer "
			    "starts over (%s)", serial_, why);
	}

	/* the packets that have come: into the jitter buffer if on, those
	   in G.711 (pt of law, or a static one), in RFC 2198's redundancy
	   (red) the primary block and the copies of those before it;
	   telephone-events (te) to event_in(); V.150.1's SSEs (sse) to
	   the relay */
	void drain(bool on, s16 pt, s16 law, s16 te, s16 sse, s16 red)
	{
		u8 b[2048];
		/* (now in RTP timestamp units, for the jitter) */
		const u32 arrival = static_cast<u32>(tmr_jiffies_usec() *
						     (RATE / 1000) / 1000);

		for (;;) {
			struct sockaddr_storage from = {};
			socklen_t from_len = sizeof(from);
			ssize_t n = recvfrom(rtp_, reinterpret_cast<char *>(b),
					     sizeof(b), MSG_DONTWAIT,
					     reinterpret_cast<struct sockaddr *>(
						     &from), &from_len);
			const struct sockaddr *src =
				reinterpret_cast<const struct sockaddr *>(&from);
			size_t h, end;
			s16 p;
			u32 ts, ssrc;

			if (n < 0 && errno == EINTR)
				continue;
			if (n < 0)
				return;
			if (!on || n < 12 || (b[0] >> 6) != 2 ||
			    !latch_.allow(src))
				continue;
			if (crypt_) {
				n = static_cast<ssize_t>(crypt_->open(
					b, static_cast<size_t>(n)));
				if (n < 12) {
					bad_++;
					continue;
				}
			}
			h = 12 + 4 * static_cast<size_t>(b[0] & 15);
			if (b[0] & 0x10) {
				if (static_cast<size_t>(n) < h + 4)
					continue;
				h += 4 +
				     4 * (static_cast<size_t>(b[h + 2]) << 8 |
					  b[h + 3]);
			}
			end = static_cast<size_t>(n);
			if ((b[0] & 0x20) && b[n - 1] <= end)
				end -= b[n - 1];
			if (h >= end)
				continue;
			/* (RTCP on the RTP port, RFC 5761 4: not ours to
			   take, as we did not offer a=rtcp-mux) */
			if (b[1] >= dmd::rtcp::FIRST_TYPE &&
			    b[1] <= dmd::rtcp::LAST_TYPE)
				continue;
			/* (a valid packet: its address is the far end's
			   if none is yet) */
			latch_.take(src);
			p = b[1] & 0x7f;
			ts = static_cast<u32>(b[4]) << 24 | u32{b[5]} << 16 |
			     u32{b[6]} << 8 | b[7];
			ssrc = static_cast<u32>(b[8]) << 24 |
			       u32{b[9]} << 16 | u32{b[10]} << 8 | b[11];
			if (ssrc == ssrc_)
				ssrc_collision();
			rtcp_rx_.packet(ssrc,
					static_cast<u16>(b[2] << 8 | b[3]),
					ts, arrival);
			if (p == sse && sse >= 0 && rl_) {
				rl_->sse_in(b + h, end - h);
				continue;
			}
			if (p == te && te >= 0) {
				event_in(b + h, end - h, ts);
				continue;
			}
			if (p == nse_tick_ && nse_tick_ >= 0) {
				nse_in(b + h, end - h, ts);
				continue;
			}
			if (p != red || red < 0) {
				audio_in(p, ssrc, ts, b + h, end - h, true, pt,
					 law);
				continue;
			}
			/* RED: the primary first (it may start the buffer
			   over), then the copies into what it lacks (a
			   copy of an event is not played: its packets
			   come again on their own) */
			if (!dmd::red::decode(b + h, end - h, ts, &blocks_))
				continue;
			const dmd::red::Block &pri = blocks_.back();
			if (pri.pt == te && te >= 0)
				event_in(pri.data, pri.n, ts);
			else
				audio_in(pri.pt, ssrc, ts, pri.data, pri.n,
					 true, pt, law);
			for (size_t k = 0; k + 1 < blocks_.size(); k++)
				audio_in(blocks_[k].pt, ssrc, blocks_[k].ts,
					 blocks_[k].data, blocks_[k].n, false,
					 pt, law);
		}
	}

	/* an RTP header into p: payload type pt, the marker if marker,
	   timestamp ts, the next sequence number */
	void header(u8 *p, s16 pt, bool marker, u32 ts)
	{
		p[0] = 0x80;
		p[1] = static_cast<u8>((marker ? 0x80 : 0) | (pt & 0x7f));
		p[2] = static_cast<u8>(seq_ >> 8);
		p[3] = static_cast<u8>(seq_);
		p[4] = static_cast<u8>(ts >> 24);
		p[5] = static_cast<u8>(ts >> 16);
		p[6] = static_cast<u8>(ts >> 8);
		p[7] = static_cast<u8>(ts);
		p[8] = static_cast<u8>(ssrc_ >> 24);
		p[9] = static_cast<u8>(ssrc_ >> 16);
		p[10] = static_cast<u8>(ssrc_ >> 8);
		p[11] = static_cast<u8>(ssrc_);
		seq_++;
	}

	/* packet p (n octets, room for Srtp::TAG_MAX more) to peer, in
	   SRTP if the call has it */
	void send_packet(u8 *p, size_t n, const struct sockaddr_storage &peer,
			 socklen_t len)
	{
		rtcp_tx_.packets++;
		rtcp_tx_.octets += static_cast<u32>(n - 12);
		sent_since_report_ = true;
		if (crypt_ && !(n = crypt_->protect(p, n)))
			return;
		(void)sendto(rtp_, reinterpret_cast<const char *>(p), n,
			     MSG_DONTWAIT,
			     reinterpret_cast<const struct sockaddr *>(&peer),
			     len);
	}

	/* a frame of the modem's (out) in RTP to peer, in parts packets
	   (1, 2 or 4, V.152's packet time): each in format pt, or with
	   RFC 2198's redundancy (level of the packets before it again, in
	   format red) */
	void send_rtp(const s16 *out, s16 pt, s16 law, s16 red, s16 level,
		      s16 parts, const struct sockaddr_storage &peer,
		      socklen_t len)
	{
		const u16 n = static_cast<u16>(SAMPLES / parts);
		for (s16 k = 0; k < parts; k++)
			send_part(out + k * n, n,
				  static_cast<u32>(ts_ + k * n), pt, law, red,
				  level, peer, len);
	}

	/* n samples of the modem's (out) at timestamp ts in one RTP
	   packet to peer (see send_rtp()) */
	void send_part(const s16 *out, u16 n, u32 ts, s16 pt, s16 law,
		       s16 red, s16 level,
		       const struct sockaddr_storage &peer, socklen_t len)
	{
		u8 p[12 + 4 * RED_MAX + 1 + (RED_MAX + 1) * 2 * SAMPLES +
		     Srtp::TAG_MAX];
		Past now;
		/* (the marker on the first packet after a start, RFC 3551
		   4.1; never on a clear channel's, RFC 4040 3) */
		const bool mark = marker_ && law != 3;

		now.ts = ts;
		now.pt = pt;
		now.n = n;
		if (law == 4) {
			/* L16: the most significant octet first */
			for (u16 i = 0; i < n; i++) {
				now.d[2 * i] = static_cast<u8>(
					static_cast<u16>(out[i]) >> 8);
				now.d[2 * i + 1] = static_cast<u8>(out[i]);
			}
		} else {
			for (u16 i = 0; i < n; i++)
				now.d[i] = dsp::g711::encode(law >= 2, out[i]);
		}
		const u16 octets = static_cast<u16>(law == 4 ? 2 * n : n);
		/* (a new start: none before it to go again) */
		if (marker_ || red < 0 || level <= 0)
			past_.clear();
		if (red < 0 || level <= 0) {
			header(p, pt, mark, ts);
			memcpy(p + 12, now.d, octets);
			send_packet(p, 12 + octets, peer, len);
			marker_ = false;
			return;
		}
		dmd::red::Block r[RED_MAX];
		size_t nr = 0;
		for (const Past &x : past_)
			r[nr++] = { static_cast<u8>(x.pt), x.ts, x.d, x.n };
		dmd::red::Block pri = { static_cast<u8>(pt), ts, now.d,
					octets };
		header(p, red, mark, ts);
		size_t m = dmd::red::encode(r, nr, pri, p + 12,
					    sizeof(p) - 12 - Srtp::TAG_MAX);
		if (m) {
			send_packet(p, 12 + m, peer, len);
			if (nr)
				red_sent_++;
		}
		marker_ = false;
		past_.push_back(now);
		while (past_.size() > static_cast<size_t>(level))
			past_.erase(past_.begin());
	}

	/* the hook flash's packet in payload type te to peer (RFC 4733:
	   event 16, its duration so far, the end bit on its last; the
	   marker on its first) */
	void send_flash(s16 te, const struct sockaddr_storage &peer,
			socklen_t len)
	{
		u8 p[12 + 4 + Srtp::TAG_MAX];
		bool end = ev_ends_ > 0;

		header(p, te, ev_first_, ev_ts_);
		ev_first_ = false;
		p[12] = EV_FLASH;
		p[13] = end ? 0x80 : 0;
		p[14] = static_cast<u8>(ev_dur_ >> 8);
		p[15] = static_cast<u8>(ev_dur_);
		send_packet(p, 12 + 4, peer, len);
	}

	/* this frame's part of a hook flash: one asked for started (if
	   the far end takes telephone-events and has our RTP; one asked
	   for while another is on waits for its end), its packet while it
	   lasts (true: no audio with it), the copies of its last after
	   it */
	bool flash(s16 te, bool send, const struct sockaddr_storage &peer,
		   socklen_t len)
	{
		u32 ms = ev_on_ ? 0 : flash_ms_.exchange(0);

		if (ms) {
			if (te < 0 || !send) {
				say(3, "call %" PRIu32 ": hook flash of %"
				    PRIu32 " ms not sent (%s)", serial_, ms,
				    te < 0 ?
				    "no telephone-event" :
				    "the far end has no audio of ours");
			} else {
				ev_on_ = true;
				ev_ts_ = ts_;
				ev_len_ = std::min(ms * (RATE / 1000), EV_MAX);
				ev_dur_ = 0;
				ev_ends_ = 0;
				ev_first_ = true;
				say(3, "call %" PRIu32 ": hook flash, %" PRIu32
				    " ms (RFC 4733)", serial_,
				    ev_len_ / (RATE / 1000));
			}
		}
		if (!ev_on_ || !send || te < 0) {
			ev_on_ = false;
			return false;
		}
		if (ev_ends_ == 0) {
			ev_dur_ = std::min(ev_dur_ + SAMPLES, ev_len_);
			if (ev_dur_ >= ev_len_)
				ev_ends_ = 1;
			send_flash(te, peer, len);
			return true;
		}
		send_flash(te, peer, len);
		if (++ev_ends_ >= EV_ENDS)
			ev_on_ = false;
		return false;
	}

	/* ANSam's event packet (RFC 4734 event 34, -12 dBm0) into p, in
	   payload type te to peer: the marker if first, at timestamp ts,
	   duration dur, the E bit if end */
	void ansam_packet(u8 *p, s16 te, bool first, u32 ts, u32 dur,
			  bool end, const struct sockaddr_storage &peer,
			  socklen_t len)
	{
		header(p, te, first, ts);
		p[12] = EV_ANSAM;
		p[13] = static_cast<u8>((end ? 0x80 : 0) | 12);
		p[14] = static_cast<u8>(dur >> 8);
		p[15] = static_cast<u8>(dur);
		send_packet(p, 12 + 4, peer, len);
	}

	/* this frame's part of the modem relay: our SSEs (each three
	   times, a frame apart), the answerer's ANSam as events while it
	   lasts and the copies of its last after it (in te, the far end's
	   telephone-event); true while the audio is not to go (ANSam, or
	   modem relay on) */
	bool relay_frame(s16 sse, s16 te, bool send,
			 const struct sockaddr_storage &peer, socklen_t len)
	{
		u8 p[12 + 4 + Srtp::TAG_MAX];
		dmd::v150::Sse e;

		while (rl_->sse_out(&e)) {
			say(4, "call %" PRIu32 ": SSE out: event %u, reason "
			    "%u, %04x", serial_, e.event, e.ric, e.info);
			sse_tx_.push_back({ e, ts_, 3 });
		}
		/* (one that cannot go is let go) */
		if (!send || sse < 0)
			sse_tx_.clear();
		for (SseTx &t : sse_tx_) {
			header(p, sse, false, t.ts);
			dmd::v150::sse_encode(t.e, p + 12);
			send_packet(p, 12 + 4, peer, len);
			t.left--;
		}
		sse_tx_.erase(std::remove_if(sse_tx_.begin(), sse_tx_.end(),
					     [](const SseTx &t) {
						     return t.left <= 0;
					     }),
			      sse_tx_.end());
		bool tone = rl_->answer_tone();
		if (tone && !ans_on_) {
			ans_on_ = true;
			ans_ts_ = ts_;
			ans_dur_ = 0;
			ans_ends_ = 0;
			ans_seg_left_ = 0;
			if (te < 0)
				say(3, "call %" PRIu32 ": no telephone-event: "
				    "the far end has no answer tone of ours",
				    serial_);
			else
				say(4, "call %" PRIu32 ": ANSam (RFC 4733 "
				    "event 34) on", serial_);
		}
		if (ans_on_ && te >= 0 && send) {
			bool first = ans_dur_ == 0;
			if (tone) {
				ans_dur_ += SAMPLES;
				/* (past the 16 bit duration: the segment
				   ends at 0xFFFF, no E bit, and the next
				   begins at its end, no marker; RFC 4733
				   2.5.1.3) */
				if (ans_dur_ > EV_MAX) {
					ans_seg_ts_ = ans_ts_;
					ans_seg_left_ = EV_ENDS;
					ans_ts_ += EV_MAX;
					ans_dur_ -= EV_MAX;
				}
			} else {
				ans_ends_++;
			}
			/* (the segment's last packet, 3 times in all at
			   the update interval: 2.5.1.4) */
			if (ans_seg_left_ > 0) {
				ans_seg_left_--;
				ansam_packet(p, te, false, ans_seg_ts_, EV_MAX,
					     false, peer, len);
			}
			ansam_packet(p, te, first, ans_ts_, ans_dur_, !tone,
				     peer, len);
		}
		if (ans_on_ && !tone && (ans_ends_ >= EV_ENDS || te < 0 ||
					 !send))
			ans_on_ = false;
		return tone || ans_on_ || rl_->relaying();
	}

	/* the far end's RTCP packets taken in (from its RTP's host only;
	   SRTCP if the call has SRTP): the time of its SRs, for our
	   reports' LSR and DLSR */
	void drain_rtcp()
	{
		u8 b[1500];

		if (rtcp_ < 0)
			return;
		for (;;) {
			struct sockaddr_storage from = {};
			socklen_t from_len = sizeof(from);
			ssize_t n = recvfrom(rtcp_, reinterpret_cast<char *>(b),
					     sizeof(b), MSG_DONTWAIT,
					     reinterpret_cast<struct sockaddr *>(
						     &from), &from_len);
			if (n < 0 && errno == EINTR)
				continue;
			if (n < 0)
				return;
			if (!rtcp_len_tick_ ||
			    !dmd::same_host(
				    reinterpret_cast<const struct sockaddr *>(
					    &from),
				    reinterpret_cast<const struct sockaddr *>(
					    &rtcp_peer_tick_),
				    false))
				continue;
			if (crypt_) {
				n = static_cast<ssize_t>(crypt_->open_rtcp(
					b, static_cast<size_t>(n)));
				if (n <= 0)
					continue;
			}
			(void)dmd::rtcp::parse(b, static_cast<size_t>(n),
					       &rtcp_rx_, tmr_jiffies_usec());
		}
	}

	/* packet p (n octets, room for Srtp::TAG_MAX more) to the far
	   end's RTCP, in SRTCP if the call has SRTP */
	void send_rtcp(u8 *p, size_t n)
	{
		if (crypt_ && !(n = crypt_->protect_rtcp(p, n)))
			return;
		(void)sendto(rtcp_, reinterpret_cast<const char *>(p), n,
			     MSG_DONTWAIT,
			     reinterpret_cast<const struct sockaddr *>(
				     &rtcp_peer_tick_),
			     rtcp_len_tick_);
	}

	/* our report, when it is time (RFC 3550 6.2, 6.4): an SR if we
	   sent RTP since the last one, else an RR; the next in about 5 s
	   (the first at once) */
	void rtcp_tick()
	{
		u8 p[dmd::rtcp::MAX_PACKET + Srtp::TAG_MAX];
		u64 now = tmr_jiffies();

		if (rtcp_ < 0 || !rtcp_len_tick_ || (rtcp_next_ &&
						     now < rtcp_next_))
			return;
		rtcp_next_ = now + dmd::rtcp::interval_ms(rand_u32());
		size_t n = dmd::rtcp::report(
			p, dmd::rtcp::MAX_PACKET, ssrc_,
			sent_since_report_ ? &rtcp_tx_ : nullptr,
			dmd::rtcp::ntp_now(), ts_, &rtcp_rx_,
			tmr_jiffies_usec(), cname_);
		sent_since_report_ = false;
		if (!n)
			return;
		send_rtcp(p, n);
		rtcp_sent_ = true;
	}

	/* the far end's RTP has our SSRC (RFC 3550 8.2): a BYE for it,
	   and a new random one for us, with new sender statistics.  The
	   second time it is taken as a loop of our own packets: it is
	   logged, and the SSRC stays */
	void ssrc_collision()
	{
		if (collided_) {
			say(4, "call %" PRIu32 ": RTP: our SSRC %08" PRIx32
			    " again from the far end (a loop)", serial_,
			    ssrc_);
			return;
		}
		collided_ = true;
		const u32 old = ssrc_;
		if (rtcp_ >= 0 && rtcp_len_tick_) {
			u8 p[dmd::rtcp::MAX_PACKET + Srtp::TAG_MAX];
			size_t n = dmd::rtcp::bye(p, dmd::rtcp::MAX_PACKET,
						  old, cname_);
			if (n)
				send_rtcp(p, n);
		}
		do
			ssrc_ = rand_u32();
		while (ssrc_ == old);
		rtcp_tx_ = dmd::rtcp::Sender();
		sent_since_report_ = false;
		say(3, "call %" PRIu32 ": RTP: the far end has our SSRC %08"
		    PRIx32 ": ours is %08" PRIx32 " now", serial_, old, ssrc_);
	}

	/* our BYE (RFC 3550 6.6), if we sent a report */
	void rtcp_bye()
	{
		u8 p[dmd::rtcp::MAX_PACKET + Srtp::TAG_MAX];

		if (rtcp_ < 0 || !rtcp_sent_ || !rtcp_len_tick_)
			return;
		size_t n = dmd::rtcp::bye(p, dmd::rtcp::MAX_PACKET, ssrc_,
					  cname_);
		if (n)
			send_rtcp(p, n);
		say(4, "call %" PRIu32 ": RTCP: %" PRIu32 " packets in, %"
		    PRId32 " lost, jitter %" PRIu32 " ms", serial_,
		    rtcp_rx_.received(), rtcp_rx_.lost(),
		    rtcp_rx_.jitter() / (RATE / 1000));
	}

	/* every 20 ms: the packets taken in; if active, a frame to the
	   modem, the modem's answer to the frame before back (it keeps one
	   in flight), and that to the far end */
	void run()
	{
		struct timespec next;
		bool was_on = false;

		clock_on_time();
		clock_gettime(CLOCK_MONOTONIC, &next);
		while (!quit_) {
			struct timespec now;
			struct sockaddr_storage peer;
			socklen_t len;
			s16 in[SAMPLES], out[SAMPLES];
			bool on, send;
			s16 pt, law, te, sse, red, level, parts;

			next.tv_nsec += TICK_NS;
			if (next.tv_nsec >= 1000000000L) {
				next.tv_nsec -= 1000000000L;
				next.tv_sec++;
			}
			dmd::sleep_until(&next);
			if (quit_)
				break;
			clock_gettime(CLOCK_MONOTONIC, &now);
			s64 lag = (now.tv_sec - next.tv_sec) *
				INT64_C(1000000000) +
				(now.tv_nsec - next.tv_nsec);
			if (lag >= TICK_NS) {
				ticks_late_++;
				late_ms_max_ = std::max(late_ms_max_,
					static_cast<u32>(lag / 1000000));
			}
			if (lag > LATE_NS) {
				ticks_reset_++;
				next = now;
			}
			{
				std::lock_guard<std::mutex> lk(mu_);
				on = active_;
				send = send_ && peer_len_;
				peer = peer_;
				len = peer_len_;
				pt = pt_;
				law = law_;
				te = te_;
				red = red_;
				level = red_level_;
				parts = parts_;
				crypt_ = srtp_;
				rtcp_peer_tick_ = rtcp_peer_;
				rtcp_len_tick_ = send_ ? rtcp_len_ : 0;
				rl_ = relay_;
				sse = sse_;
				nse_tick_ = nse_;
				nse_s_.agreed(nse_events_);
				if (latch_gen_ != peer_gen_) {
					latch_gen_ = peer_gen_;
					latch_.expect(len ?
						reinterpret_cast<const struct
							sockaddr *>(&peer) :
						nullptr);
				}
			}
			drain(on, pt, law, te, sse, red);
			drain_rtcp();
			if (rl_)
				rl_->tick(tmr_jiffies());
			if (!on) {
				was_on = false;
				ts_ += SAMPLES;
				if (peer_closed(modem_)) {
					failed("closed by the modem");
					break;
				}
				continue;
			}
			if (!was_on) {
				jb_.reset();
				rx_events_.reset();
				nse_s_.reset();
				nse_tone_.reset();
				nse_tx_.clear();
				marker_ = true;
				was_on = true;
			}
			jb_.get(in, SAMPLES);
			rx_events_.fill(in, SAMPLES);
			/* (modem relay on: the line's audio is not the
			   call's) */
			if (rl_ && rl_->relaying())
				std::fill(in, in + SAMPLES, s16{0});
			rec.rx(in, FRAME);
			if (!write_all(modem_, in, FRAME)) {
				failed("write failed");
				break;
			}
			if (!read_all(modem_, out, FRAME)) {
				failed("read failed or ended");
				break;
			}
			{
				struct timespec t;
				clock_gettime(CLOCK_MONOTONIC, &t);
				s64 ms = (t.tv_sec - now.tv_sec) * 1000 +
					(t.tv_nsec - now.tv_nsec) / 1000000;
				answer_ms_max_ = std::max(answer_ms_max_,
					static_cast<u32>(ms));
			}
			rec.tx(out, FRAME);
			bool quiet = rl_ && relay_frame(sse, te, send, peer,
							 len);
			if (!flash(te, send, peer, len) && send && !quiet)
				send_rtp(out, pt, law, red, level, parts,
					 peer, len);
			nse_frame(out, nse_tick_, send, peer, len);
			ts_ += SAMPLES;
			rtcp_tick();
		}
		rtcp_bye();
	}
};


/*
 *    the SIP side (all of it the SIP thread's)
 */

/* the current call */
struct Call {
	u32 serial;                     /* for the log */
	struct sipsess *sess = nullptr;
	bool incoming = false;
	bool ringing = false;           /* came in, not answered yet */
	bool modem_on = false;          /* the modem took its audio */
	bool confirmed = false;
	bool closed = false;            /* by the far end, or failed */
	u64 up = 0;                     /* confirmed then (ms) */
	struct tmr ring_tmr, poll_tmr;
	struct tmr tell_tmr;            /* the T38 and AUDIO lines, after
					   the SIP message that has them */
	std::string tell;

	std::unique_ptr<Media> media;   /* from dial or answer on */
	int rtp = -1;
	int rtcp = -1;                  /* on rtp_port + 1 (-1: none) */
	s32 rtp_port = 0;
	std::string ip;                 /* our address, in our SDP */
	bool audio_up = false;          /* its audio agreed, once */

	/* the INVITE's offer, answered by answer() */
	bool have_offer = false;
	Sdp offer;

	/* our SDP: its lines as agreed, and as we last offered them; its
	   session id and version, the media lines of the version */
	std::vector<Line> lines, offered;
	std::string sdp_id;
	u32 sdp_version = 0;
	std::string sdp_media;

	/* T.38 */
	bool t38_asked = false;         /* by us or the far end: not again */
	bool t38 = false;               /* the call is on T.38 */
	bool restore = false;           /* our ask refused, the audio off:
					   to ask for the audio again */
	int udptl = -1, udptl_family = AF_INET;  /* UDPTL and RTP */
	s32 udptl_port = 0;
	int t38_tcp = -1, t38_tcp_family = AF_INET;  /* TCP: listening */
	s32 t38_tcp_port = 0;

	/* V.150.1's modem relay: our SPRT socket */
	int sprt = -1, sprt_family = AF_INET;
	s32 sprt_port = 0;

	/* our SRTP master key (and salt), the call's: as much of it as a
	   suite takes */
	u8 key[KEY_MAX];

	/* call serial s: no timers running, a new SDP session id, a new
	   SRTP key */
	explicit Call(u32 s) : serial(s)
	{
		tmr_init(&ring_tmr);
		tmr_init(&poll_tmr);
		tmr_init(&tell_tmr);
		sdp_id = std::to_string(rand_u32());
		rand_bytes(key, sizeof(key));
	}
	/* its timers cancelled */
	~Call()
	{
		tmr_cancel(&ring_tmr);
		tmr_cancel(&poll_tmr);
		tmr_cancel(&tell_tmr);
	}
	Call(const Call &) = delete;
	Call &operator=(const Call &) = delete;

	/* our a=crypto line of tag for suite x, with our key */
	std::string crypto_line(s32 tag, const Suite &x) const
	{
		char b64[96];
		size_t n = sizeof(b64) - 1;
		if (base64_encode(key, x.key, b64, &n))
			n = 0;
		b64[n] = 0;
		return "a=crypto:" + std::to_string(tag) + " " + x.name +
			" inline:" + b64 + "\r\n";
	}

	/* our SDP of lines: its version a new one if its media lines are */
	std::string sdp(const std::vector<Line> &v)
	{
		std::string m, in = ip.find(':') != std::string::npos ?
			"IN IP6 " : "IN IP4 ";

		for (const Line &l : v) {
			switch (l.kind) {
			case Line::AUDIO: {
				/* our offer SRTP if it is required, our answer
				   if the far end's offer was */
				bool srtp = l.pt < 0 ? cfg_.srtp == 2 :
					l.crypto >= 0;
				m += "m=audio " + std::to_string(rtp_port) +
					(srtp ? " RTP/SAVP " : " RTP/AVP ");
				if (l.pt < 0) {
					std::string te = std::to_string(TE_PT);
					std::string cl = std::to_string(CLEAR_PT);
					std::string se = std::to_string(l.sse);
					/* CLEARMODE first when the modem
					   wants a clear channel, or when the
					   codec list has nothing else */
					bool clear = codec_on(3) &&
						(want_clear_ ||
						 !(cfg_.codecs &
						   (CODEC_G711 | CODEC_L16)));
					/* $SIP_L16=yes: L16 first, for
					   V.ARC/L16; also when the codec list
					   has no G.711 law */
					bool l16 = !clear && codec_on(4) &&
						(cfg_.l16 == 2 ||
						 !(cfg_.codecs & CODEC_G711));
					/* the G.711 laws in the codec list:
					   A-law first after CLEARMODE (its
					   octets are A-law's), else mu-law */
					std::vector<s16> laws;
					for (s16 law : { clear ? 2 : 1,
							 clear ? 1 : 2 })
						if (codec_on(law))
							laws.push_back(law);
					/* RFC 2198's redundancy, a format
					   for each of ours (none for L16) */
					std::string reds, red_maps;
					if (cfg_.red > 0) {
						std::vector<std::pair<s16, s16>> rv;
						if (clear)
							rv.push_back({ RED_CLEAR_PT,
								       CLEAR_PT });
						for (s16 law : laws)
							rv.push_back(law == 1 ?
								std::make_pair(RED_PCMU_PT,
									       s16(0)) :
								std::make_pair(RED_PCMA_PT,
									       s16(8)));
						for (const auto &r : rv) {
							std::string x =
								std::to_string(r.first);
							reds += " " + x;
							red_maps += "a=rtpmap:" + x +
								" red/8000\r\na=fmtp:" +
								x + " " +
								dmd::red::fmtp(r.second,
									       cfg_.red) +
								"\r\n";
						}
					}
					std::string l16s = std::to_string(L16_PT);
					/* $SIP_NSE (not "no"): Cisco's NSE,
					   for an IOS gateway's modem
					   passthrough */
					std::string ns = std::to_string(NSE_PT);
					std::string fmts = clear ? cl + " " :
						l16 ? l16s + " " : "";
					for (s16 law : laws)
						fmts += law == 1 ? "0 " : "8 ";
					m += fmts + te +
						(cfg_.nse ? " " + ns : "") +
						(l.sse >= 0 ? " " + se : "") +
						reds + "\r\n";
					if (cfg_.v152)
						m += maxmptime(static_cast<int>(
								       laws.size()) +
							       (clear || l16),
							       1 + cfg_.nse +
							       (l.sse >= 0) +
							       (cfg_.red > 0 ?
								static_cast<int>(
									laws.size()) +
								clear : 0));
					if (clear)
						m += "a=rtpmap:" + cl +
							" CLEARMODE/8000\r\n";
					if (l16)
						m += "a=rtpmap:" + l16s +
							" L16/8000\r\n";
					if (codec_on(1))
						m += "a=rtpmap:0 PCMU/8000\r\n";
					if (codec_on(2))
						m += "a=rtpmap:8 PCMA/8000\r\n";
					m += "a=rtpmap:" + te +
						" telephone-event/8000\r\n"
						"a=fmtp:" + te +
						(l.sse >= 0 ? " 0-16,32-35\r\n" :
						 " 0-16\r\n");
					if (cfg_.nse)
						m += "a=rtpmap:" + ns +
							" X-NSE/8000\r\n"
							"a=fmtp:" + ns + " " +
							dmd::nse::fmtp(
								dmd::nse::ALL) +
							"\r\n";
					if (l.sse >= 0)
						m += "a=rtpmap:" + se +
							" v150fw/8000\r\n";
					m += red_maps;
					if (cfg_.v152)
						for (s16 law : { 1, 2 })
							if (codec_on(law))
								m += law == 1 ?
									"a=gpmd:0 vbd=yes\r\n" :
									"a=gpmd:8 vbd=yes\r\n";
					if (srtp)
						m += crypto_line(1, suites[0]) +
							crypto_line(2,
								    suites[1]);
				} else {
					std::string pt = std::to_string(l.pt);
					std::string te = std::to_string(l.te);
					std::string se = std::to_string(l.sse);
					std::string rd = std::to_string(l.red);
					std::string ns = std::to_string(l.nse);
					m += pt + (l.te >= 0 ? " " + te : "") +
						(l.nse >= 0 ? " " + ns : "") +
						(l.sse >= 0 ? " " + se : "") +
						(l.red >= 0 ? " " + rd : "") +
						"\r\n";
					if (cfg_.v152)
						m += maxmptime(1, (l.te >= 0) +
							       (l.nse >= 0) +
							       (l.sse >= 0) +
							       (l.red >= 0));
					m += "a=rtpmap:" + pt +
						(l.law == 3 ? " CLEARMODE" :
						 l.law == 4 ? " L16" :
						 l.law == 2 ? " PCMA" : " PCMU") +
						"/8000\r\n";
					if (l.te >= 0)
						m += "a=rtpmap:" + te +
							" telephone-event/8000\r\n"
							"a=fmtp:" + te +
							(l.sse >= 0 ?
							 " 0-16,32-35\r\n" :
							 " 0-16\r\n");
					/* (Cisco's: up-speed to passthrough,
					   echo canceller off, back to voice) */
					if (l.nse >= 0)
						m += "a=rtpmap:" + ns +
							" X-NSE/8000\r\n"
							"a=fmtp:" + ns + " " +
							dmd::nse::fmtp(
								l.nse_events) +
							"\r\n";
					if (l.sse >= 0)
						m += "a=rtpmap:" + se +
							" v150fw/8000\r\n";
					if (l.red >= 0)
						m += "a=rtpmap:" + rd +
							" red/8000\r\na=fmtp:" + rd +
							" " +
							dmd::red::fmtp(l.pt,
								       l.red_level) +
							"\r\n";
					if (cfg_.v152 && l.law < 3)
						m += "a=gpmd:" + pt +
							" vbd=yes\r\n";
					if (srtp && l.suite)
						m += crypto_line(l.crypto,
								 *l.suite);
				}
				m += "a=ptime:20\r\na=" + l.dir + "\r\n";
				break;
			}
			case Line::IMAGE:
				if (l.transport == T38::TCP) {
					/* (active: no port of ours, RFC
					   4145's 9) */
					m += "m=image " + std::to_string(
						l.setup == "active" ? 9 :
						t38_tcp_port) +
						" TCP t38\r\na=setup:" +
						l.setup + "\r\n"
						"a=connection:new\r\n" +
						t38_attrs(l.version, "",
							  l.local_tcf);
				} else if (l.transport == T38::RTP) {
					std::string pt =
						std::to_string(l.t38_pt);
					m += "m=image " +
						std::to_string(udptl_port) +
						" RTP/AVP " + pt + "\r\n"
						"a=rtpmap:" + pt +
						" t38/8000\r\n" +
						t38_attrs(l.version, "",
							  l.local_tcf);
				} else {
					m += "m=image " +
						std::to_string(udptl_port) +
						" udptl t38\r\n" +
						t38_attrs(l.version, l.udp_ec,
							  l.local_tcf);
				}
				break;
			case Line::SPRT: {
				std::string pt = std::to_string(l.pt);
				m += "m=audio " + std::to_string(sprt_port) +
					" udpsprt " + pt + "\r\n"
					"a=sprtmap:" + pt + " v150mr/8000\r\n"
					"a=fmtp:" + pt + " " + SPRT_FMTP + "\r\n";
				break;
			}
			case Line::OFF:
				m += "m=" + l.type + " 0 " + l.proto + " " +
					l.fmts + "\r\n";
				break;
			}
		}
		if (m != sdp_media) {
			sdp_media = m;
			sdp_version++;
		}
		return "v=0\r\n"
			"o=dmodem " + sdp_id + " " +
			std::to_string(sdp_version) + " " + in + ip + "\r\n"
			"s=dmodem\r\n"
			"c=" + in + ip + "\r\n"
			"t=0 0\r\n" + m;
	}
};

struct sip *sip_;
struct dnsc *dnsc_;
struct sipsess_sock *sock_;
struct sip_lsnr *lsnr_;
struct sipreg *reg_;
struct mqueue *mq_;
struct tmr quit_tmr;
bool quitting;
bool sip_closing, sip_closed;
bool registered;
u32 last_serial;
Call *cur;

/* (under mu) the current call's T.38, for t38() */
std::mutex mu;
bool t38_on_;
int t38_fd_ = -1, t38_family_;
Peer t38_peer_;
/* (under mu) the current call's modem relay, NULL if it has none */
std::shared_ptr<Relay> call_relay_;

/* the hosts that can send us requests: those of $SIP_ACCEPT_FROM (set
   by start(), not changed after it).  (Under mu) the addresses that the
   registrar's responses came from, and the hosts of the current call's
   SIP messages. */
dmd::AddrList accept_;
bool accept_given_;             /* $SIP_ACCEPT_FROM has an entry */
dmd::AddrList registrar_;
dmd::AddrList call_peers_;
/* $SIP_LISTEN_ADDR: our addresses for SIP; empty: all of them */
dmd::AddrList listen_addrs_;

/* Return true if a request from a can come in: a host of
   $SIP_ACCEPT_FROM ("any": all the hosts), or, if we register, an
   address of the registrar.  With no account and an empty
   $SIP_ACCEPT_FROM, all the hosts can (as before). */
bool from_ok(const struct sa *a)
{
	if (accept_.match(&a->u.sa))
		return true;
	if (anonymous_())
		return !accept_given_;
	std::lock_guard<std::mutex> lk(mu);
	return registrar_.match(&a->u.sa);
}

/* Keep the host of the SIP message msg as a host of the current call's
   SIP peer (t38_host_ok()). */
void note_peer(const struct sip_msg *msg)
{
	std::lock_guard<std::mutex> lk(mu);
	call_peers_.add(&msg->src.u.sa);
}

/* (under mu) Return true if the host of a is the host of the current
   call's SIP peer, the registrar, or a host of $SIP_ACCEPT_FROM. */
bool peer_host_ok(const struct sockaddr *a)
{
	return accept_.match(a) || registrar_.match(a) ||
	       call_peers_.match(a);
}

/* a modem's request: dial number, or answer; the call's audio on fd */
struct Request {
	std::string number;
	int fd;
};

/* on_auth()'s arg for the registration: the realm of its challenge
   is the account's realm from then on */
char reg_tag;

/* the realm that the registrar's challenge gave, "" if none yet */
std::string reg_realm_;

/* the realms that $SIP_REALM gives (a list, separated by commas) */
std::vector<std::string> realms_;

/* realm is a realm of the account: the account's domain, the realm of
   the registrar's challenge, or one of $SIP_REALM */
bool realm_ok(const char *realm)
{
	if (!realm || !*realm)
		return false;
	/* (the domain's host without its port: "host:5060", "[::1]:5060") */
	std::string host = domain_;
	size_t colon = host.rfind(':');
	if (colon != std::string::npos &&
	    host.find(':') == colon)
		host.erase(colon);
	else if (!host.empty() && host[0] == '[' &&
		 host.find(']') != std::string::npos)
		host = host.substr(1, host.find(']') - 1);
	if (dcore::same_nocase(domain_, realm) ||
	    dcore::same_nocase(host, realm) ||
	    (!reg_realm_.empty() && reg_realm_ == realm))
		return true;
	for (const std::string &r : realms_)
		if (dcore::same_nocase(r, realm))
			return true;
	return false;
}

/* SIP's credentials, only for a realm of the account (realm_ok()): a
   far end that asks with another realm gets none, so that a caller can
   not have a response made with our password */
int on_auth(char **user, char **pass, const char *realm, void *arg)
{
	/* (arg: a URI dialled at another host than the account's, which
	   our credentials are not for; &reg_tag: the registration) */
	if (anonymous_() || (arg && arg != &reg_tag))
		return EACCES;  /* no credentials: the 401 or 407 stands */
	if (arg == &reg_tag) {
		if (realm && *realm)
			reg_realm_ = realm;
	} else if (!realm_ok(realm)) {
		say(1, "SIP: credentials asked for realm \"%s\", which is not "
		    "the account's: none given (see SIP_REALM)",
		    realm ? realm : "");
		return EACCES;
	}
	int err = str_dup(user, user_.c_str());
	return err ? err : str_dup(pass, password_.c_str());
}

/* the call's UDPTL socket, once; false if it can't be had */
bool open_udptl(Call *c)
{
	if (c->udptl < 0)
		c->udptl = open_udp(&c->udptl_port, &c->udptl_family);
	return c->udptl >= 0;
}

/* the call's socket for T.38 on transport (T38::UDPTL, RTP or TCP),
   once: UDP, or for TCP a listening socket (none if active: we
   connect); false if it can't be had */
bool open_t38(Call *c, s16 transport, bool active = false)
{
	if (transport != T38::TCP)
		return open_udptl(c);
	if (active)
		return true;
	if (c->t38_tcp < 0)
		c->t38_tcp = open_tcp(&c->t38_tcp_port, &c->t38_tcp_family);
	return c->t38_tcp >= 0;
}

/* the call's SPRT socket, once; false if it can't be had */
bool open_sprt(Call *c)
{
	if (c->sprt < 0)
		c->sprt = open_udp(&c->sprt_port, &c->sprt_family);
	return c->sprt >= 0;
}

/* our first offer: our audio, with V.150.1's SSE and our modem relay
   line when $SIP_V150 has it and the modem's call is for data */
std::vector<Line> our_offer(Call *c)
{
	std::vector<Line> v = { Line() };
	if (cfg_.v150 && !want_clear_ && !fax_ && open_sprt(c)) {
		v[0].sse = SSE_PT;
		v.push_back(sprt_line_of(SPRT_PT));
	}
	return v;
}

/* modem relay for the call (once): to the far end's SPRT line m, v150mr
   in format pt, its SSE in format sse, we the caller or not; false if
   it can't be had */
bool take_relay(Call *c, const SdpMedia &m, s16 pt, s16 sse, bool caller)
{
	struct sockaddr_storage a;
	socklen_t len;

	{
		std::lock_guard<std::mutex> lk(mu);
		if (call_relay_)
			return true;
	}
	if (!c->media || c->sprt < 0)
		return false;
	if (!sockaddr_of(m.addr, m.port, c->sprt_family, &a, &len)) {
		say(1, "call %" PRIu32 ": no address in `%s'", c->serial,
		    m.addr.c_str());
		return false;
	}
	int mg = sprt_mg(m);
	auto r = std::make_shared<Relay>(caller, c->sprt, a, len, pt, mg,
					 c->serial);
	{
		std::lock_guard<std::mutex> lk(mu);
		call_relay_ = r;
	}
	c->media->relay(r, sse);
	say(3, "call %" PRIu32 ": V.150.1 modem relay agreed, SPRT to "
	    "%s:%" PRId32 " (its gateway mg=%d), SSE in format %d",
	    c->serial, m.addr.c_str(), m.port, mg, sse);
	return true;
}

/* our answer v to s, its audio in line i: modem relay as well when s
   offers it (its SSE with the audio), $SIP_V150 has it and the modem is
   not in fax mode (our SPRT line in its line's place, our SSE); its
   line, or -1 */
s16 answer_relay(Call *c, const Sdp &s, size_t i, std::vector<Line> *v)
{
	s16 j = sprt_line(s);
	if (j < 0)
		return -1;
	s16 sse = sse_pt(s.media[i]);
	if (!cfg_.v150 || fax_ || sse < 0 || !open_sprt(c)) {
		say(3, "call %" PRIu32 ": V.150.1 modem relay offered, not "
		    "taken (%s)", c->serial,
		    !cfg_.v150 ? "SIP_V150 is not yes" :
		    fax_ ? "the modem is in fax mode" :
		    sse < 0 ? "no SSE (v150fw) with the audio" :
			      "no socket for it");
		return -1;
	}
	s16 pt = sprt_pt(s.media[j]);
	if (pt < 0)
		pt = SPRT_PT;
	(*v)[i].sse = sse;
	(*v)[j] = sprt_line_of(pt);
	return j;
}

/* the current call ended: its audio first (the modem sees the call
   end), hung up unless it is over, the line free */
void end_call()
{
	Call *c = cur;

	if (!c)
		return;
	cur = nullptr;
	te_pt_ = -1;
	clear_ = false;
	flash_ms_ = 0;
	tmr_cancel(&c->ring_tmr);
	tmr_cancel(&c->poll_tmr);
	tmr_cancel(&c->tell_tmr);
	std::shared_ptr<Relay> r;
	{
		std::lock_guard<std::mutex> lk(mu);
		r = std::move(call_relay_);
		call_relay_.reset();
	}
	if (r)
		r->hangup();
	if (c->media)
		c->media->stop();
	if (c->sess) {
		if (!c->closed)
			say(3, "call %" PRIu32 ": hanging up", c->serial);
		mem_deref(c->sess);
		c->sess = nullptr;
	}
	{
		std::lock_guard<std::mutex> lk(mu);
		t38_on_ = false;
		t38_fd_ = -1;
		call_peers_.clear();
	}
	c->media.reset();
	if (c->rtp >= 0)
		dmd::fd_close(c->rtp);
	if (c->rtcp >= 0)
		dmd::fd_close(c->rtcp);
	if (c->udptl >= 0)
		dmd::fd_close(c->udptl);
	if (c->t38_tcp >= 0)
		dmd::fd_close(c->t38_tcp);
	if (c->sprt >= 0)
		dmd::fd_close(c->sprt);
	delete c;
}

/* the lines the call has for main.cpp */
void on_tell(void *arg)
{
	Call *c = static_cast<Call *>(arg);

	if (c != cur)
		return;
	for (size_t at = 0; at < c->tell.size();) {
		size_t nl = c->tell.find('\n', at);
		ctl_line(c->tell.substr(at, nl + 1 - at).c_str());
		at = nl + 1;
	}
	c->tell.clear();
}

/* line for main.cpp once the SIP message being answered (or acked) has
   gone: the far end has our answer before our UDPTL comes */
void tell(Call *c, const char *line)
{
	c->tell += line;
	tmr_start(&c->tell_tmr, 0, on_tell, c);
}

/* the call's audio on the modem's socket fd: its RTP socket, its
   thread, a frame of silence in the socket ahead of everything (the
   modem keeps one in flight); false (fd closed) if that can't be */
bool attach(Call *c, int fd)
{
	static const char silence[FRAME] = {};
	int family;

	law_ = 0;
	te_pt_ = -1;
	flash_ms_ = 0;
	if (!write_all(fd, silence, FRAME)) {
		say(1, "audio socket %d: %s", fd, strerror(errno));
		dmd::fd_close(fd);
		return false;
	}
	c->rtp = open_rtp(&c->rtp_port, &family, &c->rtcp);
	if (c->rtp < 0) {
		dmd::fd_close(fd);
		return false;
	}
	c->media.reset(new Media(fd, c->rtp, c->rtcp, family, c->serial,
				 mq_));
	c->modem_on = c->media->start();
	return c->modem_on;
}

/* the far end's audio, line m of s: where our RTP goes, in what, and
   the audio on (from T.38 back to it: an AUDIO line); false if it has
   none we can take */
bool take_audio(Call *c, const Sdp &s, const SdpMedia &m)
{
	struct sockaddr_storage a;
	socklen_t len;
	std::string d = direction(s, m);
	s16 law = 0, pt = g711_pt(m, &law);

	if (pt < 0 || !c->media)
		return false;
	if (!sockaddr_of(m.addr, m.port, c->media->family(), &a, &len)) {
		say(1, "call %" PRIu32 ": no address in `%s'", c->serial,
		    m.addr.c_str());
		return false;
	}
	s16 te = law == 3 ? -1 : te_pt(m);
	s16 level = 0;
	s16 red = cfg_.red > 0 && law != 4 ? red_pt(m, pt, &level) : -1;
	/* SRTP: ours in the suite agreed with our key, theirs with
	   theirs */
	std::shared_ptr<Srtp> srtp;
	if (is_savp(m)) {
		Crypto k = crypto_of(m);
		srtp = Srtp::make(*k.suite, c->key, k.key.data());
		if (!srtp) {
			say(1, "call %" PRIu32 ": SRTP (%s) cannot start",
			    c->serial, k.suite->name);
			return false;
		}
		if (!c->media->secure())
			say(3, "call %" PRIu32 ": SRTP, %s", c->serial,
			    k.suite->name);
	}
	c->media->keys(srtp);
	/* its RTCP: as its a=rtcp has it (RFC 3605), else on the port
	   after its RTP's (RFC 3550 11) */
	struct sockaddr_storage ra;
	socklen_t rlen = 0;
	{
		s32 rport = m.port + 1;
		std::string raddr = m.addr;
		if (const std::string *v = m.attr("rtcp")) {
			std::vector<std::string> w;
			for (size_t i = 0; i < v->size();) {
				size_t e = v->find(' ', i);
				if (e == std::string::npos)
					e = v->size();
				if (e > i)
					w.push_back(v->substr(i, e - i));
				i = e + 1;
			}
			s32 x;
			if (!w.empty() && dcore::parse_long(w[0], x) && x > 0 &&
			    x < 65536)
				rport = x;
			if (w.size() >= 4)
				raddr = w[3];
		}
		if (rport > 65535 ||
		    !sockaddr_of(raddr, rport, c->media->family(), &ra, &rlen))
			rlen = 0;
	}
	u8 nse_events;
	s16 nse = nse_pt(m, law, &nse_events);
	if (nse >= 0)
		say(3, "call %" PRIu32 ": Cisco NSE (X-NSE) in format %d, "
		    "events %s", c->serial, nse,
		    dmd::nse::fmtp(nse_events).c_str());
	c->media->nse(nse, nse_events);
	c->media->remote(a, len, ra, rlen, pt, law, te, red, level,
			 ptime_parts(m, pt),
			 d != "sendonly" && d != "inactive" &&
			 m.addr != "0.0.0.0");
	law_ = law;
	te_pt_ = te;
	clear_ = law == 3;
	if (!c->audio_up) {
		c->audio_up = true;
		say(3, "call %" PRIu32 ": media up%s, %s%s, to %s:%" PRId32,
		    c->serial,
		    c->incoming || c->confirmed ? "" : " (early media)",
		    law == 1 ? "PCMU" : law == 2 ? "PCMA" :
		    law == 4 ? "L16" : "CLEARMODE",
		    red < 0 ? "" : level == 1 ?
		    ", a frame again in each packet (RFC 2198)" :
		    level == 2 ? ", 2 frames again in each packet (RFC 2198)" :
		    ", 3 frames again in each packet (RFC 2198)",
		    m.addr.c_str(), m.port);
	}
	c->media->active(true);
	if (c->t38) {
		c->t38 = false;
		{
			std::lock_guard<std::mutex> lk(mu);
			t38_on_ = false;
		}
		say(3, "call %" PRIu32 ": back on the audio", c->serial);
		tell(c, "AUDIO\n");
	}
	return true;
}

/* the call over to T.38 with the far end's p: its audio stopped, a T38
   line */
void take_t38(Call *c, const Peer &p)
{
	bool tcp = p.transport == T38::TCP;

	/* (UDPTL's line as it was: the tests count "T.38 on, to") */
	say(3, "call %" PRIu32 ": T.38 on, to %s:%" PRId32 " (version %d%s%s)",
	    c->serial, p.addr.c_str(), p.port, p.version,
	    tcp ? (p.active ? ", TCP (TPKT), we connect" :
		   ", TCP (TPKT), it connects") :
	    p.transport == T38::RTP ? ", RTP" :
	    p.fec ? ", FEC" : p.redundancy ? ", redundancy" : "",
	    p.local_tcf ? ", local TCF" : "");
	if (c->media)
		c->media->active(false);
	{
		std::lock_guard<std::mutex> lk(mu);
		t38_on_ = true;
		t38_fd_ = tcp ? c->t38_tcp : c->udptl;
		t38_family_ = tcp ? c->t38_tcp_family : c->udptl_family;
		t38_peer_ = p;
		s16 i = find(c->lines, Line::IMAGE);
		t38_peer_.our_pt = i >= 0 ? c->lines[i].t38_pt : T38_RTP_PT;
	}
	if (!c->t38) {
		c->t38 = true;
		tell(c, "T38\n");
	}
}

/* our offer of the outgoing call's audio (the call's address now ours
   towards the far end) */
int on_desc(struct mbuf **descp, const struct sa *src, const struct sa *,
	    void *arg)
{
	Call *c = static_cast<Call *>(arg);

	c->ip = ip_of(src);
	c->offered = our_offer(c);
	*descp = mbuf_of(c->sdp(c->offered));
	return *descp ? 0 : ENOMEM;
}

/* the far end's offer in a re-INVITE (or UPDATE), our answer into
   *descp: T.38 taken while the modem is in fax mode (our image line in
   its place, the rest off), else its audio; an error is a 488.  An
   INVITE without one has our offer */
int on_offer(struct mbuf **descp, const struct sip_msg *msg, void *arg)
{
	Call *c = static_cast<Call *>(arg);
	Sdp s;
	s16 i, law;

	if (c != cur)
		return EPROTO;
	note_peer(msg);
	if (!mbuf_get_left(msg->mb)) {
		c->offered = c->lines.empty() ?
			std::vector<Line>{ Line() } : c->lines;
		*descp = mbuf_of(c->sdp(c->offered));
		return *descp ? 0 : ENOMEM;
	}
	if (!sdp_of(msg, &s)) {
		say(1, "call %" PRIu32 ": an offer we can't read", c->serial);
		return EBADMSG;
	}
	i = line_of(s, true);
	if (i >= 0) {
		Peer p = t38_params(s.media[i]);
		p.version = std::min(p.version, 3);
		/* (TCP: RFC 4145, an offer's a=setup is active if it has
		   none; we connect to one that is actpass or passive) */
		p.active = p.transport == T38::TCP &&
			(p.setup == "actpass" || p.setup == "passive");
		/* (TPKT is of version 1 and up: on TCP version 0 is not
		   taken) */
		if (cfg_.t38 && (fax_ || t38_offers_) &&
		    !(p.transport == T38::TCP && p.version < 1) &&
		    open_t38(c, p.transport, p.active)) {
			c->t38_asked = true;
			c->lines = mirror(s, i, image_answer(p, p.version));
			*descp = mbuf_of(c->sdp(c->lines));
			if (!*descp)
				return ENOMEM;
			say(3, "call %" PRIu32 ": T.38 offered, taken (%s "
			    "port %" PRId32 ")", c->serial,
			    p.transport == T38::TCP ? "TCP" :
			    p.transport == T38::RTP ? "RTP" : "UDPTL",
			    p.transport == T38::TCP ? p.active ? 9 :
			    c->t38_tcp_port : c->udptl_port);
			take_t38(c, p);
			return 0;
		}
		say(3, "call %" PRIu32 ": T.38 offered, not taken", c->serial);
	}
	i = line_of(s, false);
	if (i < 0 || g711_pt(s.media[i], &law) < 0) {
		say(3, "call %" PRIu32 ": an offer without G.711 audio, "
		    "refused", c->serial);
		return EPROTO;
	}
	c->lines = mirror(s, i, audio_answer(s, s.media[i]));
	s16 j = answer_relay(c, s, static_cast<size_t>(i), &c->lines);
	*descp = mbuf_of(c->sdp(c->lines));
	if (!*descp)
		return ENOMEM;
	if (take_audio(c, s, s.media[i]) && j >= 0)
		take_relay(c, s.media[j], c->lines[j].pt, c->lines[i].sse,
			   !c->incoming);
	return 0;
}

/* the far end's answer to our offer: to our T.38 ask its image line on
   (T.38), or off (the audio to ask for again); else its audio.  An
   answer without G.711 audio ends a call that is not up yet */
int on_answer(const struct sip_msg *msg, void *arg)
{
	Call *c = static_cast<Call *>(arg);
	Sdp s;
	s16 i;

	if (c != cur)
		return 0;
	note_peer(msg);
	if (!sdp_of(msg, &s)) {
		say(1, "call %" PRIu32 ": an answer we can't read", c->serial);
		return c->confirmed ? 0 : EBADMSG;
	}
	i = find(c->offered, Line::IMAGE);
	if (i >= 0) {
		c->lines = c->offered;
		if (static_cast<size_t>(i) < s.media.size() &&
		    t38_transport_of(s.media[i]) ==
			    c->offered[i].transport &&
		    s.media[i].port > 0) {
			Peer p = t38_params(s.media[i]);
			p.version = std::min(p.version, c->offered[i].version);
			/* (TCP: our actpass; RFC 4145, an answer's a=setup
			   is passive if it has none: then we connect) */
			p.active = p.transport == T38::TCP &&
				p.setup != "active";
			take_t38(c, p);
		} else if (!c->t38) {
			say(3, "call %" PRIu32 ": T.38 refused", c->serial);
			c->restore = true;
		}
		return 0;
	}
	i = line_of(s, false);
	if (i < 0 || static_cast<size_t>(i) >= c->offered.size() ||
	    c->offered[i].kind != Line::AUDIO) {
		say(1, "call %" PRIu32 ": an answer without our audio",
		    c->serial);
		return c->confirmed ? 0 : EPROTO;
	}
	Line l = c->offered[i];
	l.pt = g711_pt(s.media[i], &l.law);
	l.te = l.law == 3 ? -1 : te_pt(s.media[i]);
	l.red = cfg_.red > 0 && l.pt >= 0 ?
		red_pt(s.media[i], l.pt, &l.red_level) : -1;
	if (is_savp(s.media[i])) {
		Crypto k = crypto_of(s.media[i]);
		l.crypto = k.tag;
		l.suite = k.suite;
	}
	if (l.pt < 0 || !take_audio(c, s, s.media[i])) {
		say(1, "call %" PRIu32 ": an answer without G.711", c->serial);
		return c->confirmed ? 0 : EPROTO;
	}
	c->lines = c->offered;
	c->lines[i] = l;
	s16 j = find(c->offered, Line::SPRT);
	if (j >= 0) {
		const SdpMedia *m = static_cast<size_t>(j) < s.media.size() ?
			&s.media[j] : nullptr;
		s16 sse = sse_pt(s.media[i]);
		if (m && is_sprt(*m) && m->port > 0 && sse >= 0) {
			s16 pt = sprt_pt(*m);
			c->lines[i].sse = sse;
			c->lines[j].pt = pt >= 0 ? pt : SPRT_PT;
			take_relay(c, *m, c->lines[j].pt, sse, !c->incoming);
		} else {
			say(3, "call %" PRIu32 ": the far end has no V.150.1 "
			    "modem relay", c->serial);
			c->lines[i].sse = -1;
			Line off;
			off.kind = Line::OFF;
			off.type = "audio";
			off.proto = "udpsprt";
			off.fmts = std::to_string(SPRT_PT);
			c->lines[j] = off;
		}
	}
	return 0;
}

/* the outgoing call's provisional responses */
void on_progress(const struct sip_msg *msg, void *arg)
{
	Call *c = static_cast<Call *>(arg);

	say(3, "call %" PRIu32 ": %u %s", c->serial, msg->scode,
	    str(msg->reason).c_str());
}

/* the call up (its 2xx, or its ACK): an ANSWERED line for a call we
   made */
void on_estab(const struct sip_msg *, void *arg)
{
	Call *c = static_cast<Call *>(arg);

	if (c != cur)
		return;
	c->confirmed = true;
	c->up = tmr_jiffies();
	say(3, "call %" PRIu32 ": CONFIRMED", c->serial);
	if (!c->incoming)
		ctl_line("ANSWERED\n");
}

/* the call over (the far end hung up, or the call failed): CANCEL if
   it still rang, the call ended */
void on_close(int err, const struct sip_msg *msg, void *arg)
{
	Call *c = static_cast<Call *>(arg);

	if (c != cur)
		return;
	if (msg && msg->scode)
		say(3, "call %" PRIu32 ": DISCONNECTED (%u %s)", c->serial,
		    msg->scode, str(msg->reason).c_str());
	else if (msg)
		say(3, "call %" PRIu32 ": DISCONNECTED (%s)", c->serial,
		    str(msg->met).c_str());
	else
		say(3, "call %" PRIu32 ": DISCONNECTED (%s)", c->serial,
		    err == ECONNRESET ? "BYE" : err ? strerror(err) : "closed");
	c->closed = true;
	if (c->ringing)
		ctl_line("CANCEL\n");
	/* the far end's Q.850 cause (RFC 3326), for AT+CEER */
	if (msg) {
		u8 q = 0;
		sip_msg_hdr_apply(msg, true, SIP_HDR_REASON,
				  [](const struct sip_hdr *h,
				     const struct sip_msg *, void *arg) {
					  u8 *out = static_cast<u8 *>(arg);
					  *out = dcore::q850::from_reason(
						  std::string_view(h->val.p,
								   h->val.l));
					  return *out != 0;
				  }, &q);
		if (q)
			ctl_line(("CAUSE " + dcore::dec(q) + "\n").c_str());
	}
	/* a call we made that never came up: why, ahead of its audio's
	   end */
	if (!c->incoming && !c->confirmed) {
		ctl_line(("FAILED " + dcore::dec(msg ? msg->scode : 0) +
			  "\n").c_str());
	}
	end_call();
}

/* our T.38 ask: a re-INVITE with our image line in the audio's place
   (once only, taken or not) */
void ask_t38(Call *c)
{
	struct mbuf *mb;
	s16 i = find(c->lines, Line::AUDIO);
	int err;

	c->t38_asked = true;
	if (i < 0 || !open_t38(c, cfg_.t38_transport))
		return;
	std::vector<Line> v = c->lines;
	/* (UDPTL: version 0, which all have; TPKT on TCP is of version 1
	   and up, and RTP's gateways are newer: version 3) */
	v[i] = image_line(cfg_.t38_transport == T38::UDPTL ? 0 : 3,
			  "t38UDPRedundancy", cfg_.t38_transport);
	mb = mbuf_of(c->sdp(v));
	err = mb ? sipsess_modify(c->sess, mb) : ENOMEM;
	mem_deref(mb);
	if (err) {
		say(1, "call %" PRIu32 ": asking for T.38: %s", c->serial,
		    strerror(err));
		return;
	}
	c->offered = v;
	say(3, "call %" PRIu32 ": asking for T.38 (%s port %" PRId32 ")",
	    c->serial,
	    cfg_.t38_transport == T38::TCP ? "TCP" :
	    cfg_.t38_transport == T38::RTP ? "RTP" : "UDPTL",
	    cfg_.t38_transport == T38::TCP ? c->t38_tcp_port :
	    c->udptl_port);
}

/* our ask refused with the image line off: a re-INVITE with our audio
   in its place */
void ask_audio(Call *c)
{
	struct mbuf *mb;
	s16 i = find(c->lines, Line::IMAGE);
	int err;

	if (i < 0)
		return;
	std::vector<Line> v = c->lines;
	v[i] = Line();
	mb = mbuf_of(c->sdp(v));
	err = mb ? sipsess_modify(c->sess, mb) : ENOMEM;
	mem_deref(mb);
	if (err) {
		say(1, "call %" PRIu32 ": asking for the audio: %s", c->serial,
		    strerror(err));
		return;
	}
	c->offered = v;
	say(3, "call %" PRIu32 ": asking for the audio again", c->serial);
}

/* the look at the current call every POLL_MS: the audio to ask for
   again, our T.38 ask a second after we answered a fax call */
void on_poll(void *arg)
{
	Call *c = static_cast<Call *>(arg);

	if (c != cur)
		return;
	tmr_start(&c->poll_tmr, POLL_MS, on_poll, c);
	if (c->restore) {
		c->restore = false;
		ask_audio(c);
	}
	if (cfg_.t38 && fax_ && c->incoming && c->confirmed && !c->t38_asked &&
	    !c->t38 && tmr_jiffies() >= c->up + T38_ASK_MS)
		ask_t38(c);
}

/* a ringing call's RING lines */
void on_ring(void *arg)
{
	Call *c = static_cast<Call *>(arg);

	if (c != cur || !c->ringing)
		return;
	ctl_line("RING\n");
	tmr_start(&c->ring_tmr, RING_MS, on_ring, c);
}

/* the CALLER line of an INVITE that rings, ahead of its first RING:
   the local date and time, then the caller (P-Asserted-Identity's if it
   has one, else From's) */
void tell_caller(const struct sip_msg *msg)
{
	const struct sip_hdr *h;
	struct sip_addr pai;
	struct pl auri = msg->from.auri, dname = msg->from.dname;
	std::string privacy;
	time_t now = time(nullptr);
	struct tm tm {};
	char date[48];	/* (room for any int GCC can't rule out) */

	h = sip_msg_hdr(msg, SIP_HDR_P_ASSERTED_IDENTITY);
	if (h && !sip_addr_decode(&pai, &h->val)) {
		auri = pai.auri;
		dname = pai.dname;
	}
	h = sip_msg_hdr(msg, SIP_HDR_PRIVACY);
	if (h)
		privacy = str(h->val);
	Caller who = caller_of(str(auri), str(dname), privacy);
	dmd::local_time(now, &tm);
	snprintf(date, sizeof(date), "%02d%02d%02d%02d", tm.tm_mon + 1,
		 tm.tm_mday, tm.tm_hour, tm.tm_min);
	std::string line = std::string("CALLER ") + date + "\t" +
		(who.number_withheld ? "-" : "=" + who.number) + "\t" +
		(who.name_withheld ? "-" : "=" + who.name) + "\n";
	ctl_line(line.c_str());
}

/* a Require header's option tags into arg (a std::string, comma
   separated): we have no extension that a request can require */
bool on_require(const struct sip_hdr *hdr, const struct sip_msg *,
		void *arg)
{
	auto *tags = static_cast<std::string *>(arg);

	if (!tags->empty())
		*tags += ", ";
	*tags += str(hdr->val);
	return false;
}

/* an INVITE: 420 if it requires an extension (RFC 3261 8.2.2.3), 415
   if its body is not SDP (8.2.3), 480 unless listening, 486 if the line
   is busy (a call being dialled too), 488 if its offer has no G.711
   audio; else the call is current and rings (180) */
void on_invite(const struct sip_msg *msg, void *)
{
	std::string from = str(msg->from.auri);
	Sdp s;
	bool sdp = mbuf_get_left(msg->mb) > 0;
	s16 law, i = -1;
	int err;
	Call *c;

	if (!from_ok(&msg->src)) {
		say(3, "call from %s at %s: the host is not the registrar "
		    "or in SIP_ACCEPT_FROM, 403", from.c_str(),
		    ip_of(&msg->src).c_str());
		sip_treply(nullptr, sip_, msg, 403, "Forbidden");
		return;
	}
	std::string tags;
	(void)sip_msg_hdr_apply(msg, true, SIP_HDR_REQUIRE, on_require,
				&tags);
	if (!tags.empty()) {
		say(3, "call from %s: requires %s, 420", from.c_str(),
		    tags.c_str());
		sip_treplyf(nullptr, nullptr, sip_, msg, false, 420,
			    "Bad Extension", "Unsupported: %s\r\n"
			    "Content-Length: 0\r\n\r\n", tags.c_str());
		return;
	}
	if (sdp && !msg_ctype_cmp(&msg->ctyp, "application", "sdp")) {
		say(3, "call from %s: its body is not SDP, 415",
		    from.c_str());
		sip_treplyf(nullptr, nullptr, sip_, msg, false, 415,
			    "Unsupported Media Type",
			    "Accept: application/sdp\r\n"
			    "Content-Length: 0\r\n\r\n");
		return;
	}
	if (sdp && sdp_of(msg, &s))
		i = line_of(s, false);
	if (!cfg_.listen || quitting) {
		say(3, "call from %s: 480", from.c_str());
		sip_treply(nullptr, sip_, msg, 480, "Temporarily Unavailable");
		return;
	}
	if (cur) {
		say(3, "call from %s: 486", from.c_str());
		sip_treply(nullptr, sip_, msg, 486, "Busy Here");
		return;
	}
	if (sdp && (i < 0 || g711_pt(s.media[i], &law) < 0)) {
		say(3, "call from %s: no G.711 audio, 488", from.c_str());
		sip_treply(nullptr, sip_, msg, 488, "Not Acceptable Here");
		return;
	}
	c = new Call(++last_serial);
	c->incoming = c->ringing = true;
	c->have_offer = sdp;
	c->offer = s;
	/* (an ISDN data call: the modem answers on a clear channel) */
	clear_ = sdp && law == 3;
	c->ip = ip_of(&msg->dst);
	cur = c;
	note_peer(msg);
	err = sipsess_accept(&c->sess, sock_, msg, 180, "Ringing",
			     REL100_DISABLED,
			     anonymous_() ? "dmodem" : user_.c_str(),
			     "application/sdp",
			     nullptr, on_auth, nullptr, false, on_offer,
			     on_answer, on_estab, nullptr, nullptr, on_close, c,
			     nullptr);
	if (err) {
		say(1, "call from %s: accepting it: %s", from.c_str(),
		    strerror(err));
		c->sess = nullptr;
		c->closed = true;
		end_call();
		sip_treply(nullptr, sip_, msg, 500, "Server Internal Error");
		return;
	}
	say(3, "call %" PRIu32 " from %s: ringing", c->serial, from.c_str());
	tell_caller(msg);
	on_ring(c);
	tmr_start(&c->poll_tmr, POLL_MS, on_poll, c);
}

/* dial number with the call's audio on fd, unless the line is busy (fd
   closed) */
void do_dial(const std::string &number, int fd)
{
	std::string uri = dial_uri(number.c_str(), domain_);
	bool anon = anonymous_();
	/* (RFC 3323's anonymous From, when there is no account) */
	std::string from = anon ? "sip:anonymous@anonymous.invalid" :
				  "sip:" + user_ + "@" + domain_;
	const char *contact = anon ? "dmodem" : user_.c_str();
	/* a URI of its own at another host: the account's credentials
	   kept from it */
	bool foreign = false;
	if (!anon && dial_is_uri(number.c_str())) {
		size_t at = uri.rfind('@');
		std::string host = uri.substr(at == std::string::npos ?
					      uri.find(':') + 1 : at + 1);
		host = host.substr(0, host.find_first_of(";>?"));
		std::string dom = domain_;
		for (char &ch : host)
			ch = static_cast<char>(
				tolower(static_cast<unsigned char>(ch)));
		for (char &ch : dom)
			ch = static_cast<char>(
				tolower(static_cast<unsigned char>(ch)));
		/* (host[:port], 5060 when it has none) */
		for (std::string *h : {&host, &dom}) {
			size_t colon = h->rfind(':');
			if (colon == std::string::npos ||
			    h->find(']', colon) != std::string::npos)
				*h += ":5060";
		}
		foreign = host != dom;
	}
	Call *c;
	int err;

	if (uri.empty()) {
		say(1, "dial %s: no SIP account, so only a SIP URI "
		    "(sip:user@host) can be dialled", number.c_str());
		dmd::fd_close(fd);
		return;
	}
	/* the modem dials only on hook: a call it took is over for it,
	   though the audio thread has not seen its socket close yet
	   (MQ_MODEM_GONE comes after this request) */
	if (cur && cur->modem_on) {
		say(3, "call %" PRIu32 ": the modem has gone (it dials "
		    "again)", cur->serial);
		end_call();
	}
	if (cur) {
		say(3, "dial %s: the line is busy", number.c_str());
		dmd::fd_close(fd);
		return;
	}
	c = cur = new Call(++last_serial);
	if (!attach(c, fd)) {
		end_call();
		return;
	}
	say(3, "call %" PRIu32 ": dialling %s", c->serial, uri.c_str());
	{
		bool srv_only = false;
		std::string host = service_host(uri, &srv_only);
		if (!host.empty())
			say(3, "call %" PRIu32 ": %s found by DNS: %s, then "
			    "A/AAAA (RFC 3263)", c->serial, host.c_str(),
			    srv_only ? "SRV" : "NAPTR, else SRV");
	}
	err = sipsess_connect(&c->sess, sock_, uri.c_str(),
			      anon ? "Anonymous" : nullptr, from.c_str(),
			      contact, nullptr, 0,
			      "application/sdp", on_auth,
			      foreign ? reinterpret_cast<void *>(1) : nullptr,
			      false,
			      nullptr, on_desc, on_offer, on_answer,
			      on_progress, on_estab, nullptr, nullptr,
			      on_close, c, nullptr);
	if (err) {
		say(1, "call %" PRIu32 ": making the call: %s", c->serial,
		    strerror(err));
		c->closed = true;
		end_call();
		return;
	}
	tmr_start(&c->poll_tmr, POLL_MS, on_poll, c);
}

/* answer the call that rings with its audio on fd (fd closed if none
   rings): our answer to its offer, or our offer if it had none */
void do_answer(int fd)
{
	Call *c = cur;
	std::vector<Line> v;
	struct mbuf *mb;
	s16 i = -1;
	int err;

	if (!c || !c->ringing) {
		say(3, "answer: no call rings");
		dmd::fd_close(fd);
		return;
	}
	c->ringing = false;
	tmr_cancel(&c->ring_tmr);
	if (!attach(c, fd)) {
		end_call();
		return;
	}
	say(3, "call %" PRIu32 ": answering", c->serial);
	s16 j = -1;
	if (c->have_offer) {
		i = line_of(c->offer, false);
		v = mirror(c->offer, i, audio_answer(c->offer,
						      c->offer.media[i]));
		j = answer_relay(c, c->offer, static_cast<size_t>(i), &v);
	} else {
		v = our_offer(c);
	}
	mb = mbuf_of(c->sdp(v));
	err = mb ? sipsess_answer(c->sess, 200, "OK", mb, nullptr) : ENOMEM;
	mem_deref(mb);
	if (err) {
		say(1, "call %" PRIu32 ": answering: %s", c->serial,
		    strerror(err));
		end_call();
		return;
	}
	if (c->have_offer) {
		c->lines = v;
		if (take_audio(c, c->offer, c->offer.media[i]) && j >= 0)
			take_relay(c, c->offer.media[j], v[j].pt, v[i].sse,
				   false);
	} else {
		c->offered = v;
	}
}

/* the stack's last transactions done (sip_close()) */
void on_sip_exit(void *)
{
	sip_closed = true;
	re_cancel();
}

/* the end: the call hung up, unregistered, the stack closed once its
   last transactions are done (QUIT_MS at the most) */
void quit()
{
	quitting = true;
	end_call();
	reg_ = static_cast<struct sipreg *>(mem_deref(reg_));
	lsnr_ = static_cast<struct sip_lsnr *>(mem_deref(lsnr_));
	sock_ = static_cast<struct sipsess_sock *>(mem_deref(sock_));
	tmr_start(&quit_tmr, QUIT_MS, [](void *) { re_cancel(); }, nullptr);
	sip_closing = true;
	sip_close(sip_, false);
}

/* the SIP thread's queue: the modem's requests, its audio socket
   failed, the end */
void on_mq(int id, void *data, void *)
{
	switch (id) {
	case MQ_DIAL:
	case MQ_ANSWER: {
		std::unique_ptr<Request> r(static_cast<Request *>(data));
		if (quitting)
			dmd::fd_close(r->fd);
		else if (id == MQ_DIAL)
			do_dial(r->number, r->fd);
		else
			do_answer(r->fd);
		break;
	}
	case MQ_MODEM_GONE:
		if (cur && static_cast<uintptr_t>(cur->serial) ==
		    reinterpret_cast<uintptr_t>(data)) {
			say(3, "call %" PRIu32 ": the modem has gone",
			    cur->serial);
			end_call();
		}
		break;
	case MQ_QUIT:
		if (!quitting)
			quit();
		break;
	}
}

/* requests outside a call: OPTIONS answered */
bool on_request(const struct sip_msg *msg, void *)
{
	if (pl_strcmp(&msg->met, "OPTIONS"))
		return false;
	if (!from_ok(&msg->src)) {
		say(4, "OPTIONS from %s: the host is not the registrar or in "
		    "SIP_ACCEPT_FROM, 403", ip_of(&msg->src).c_str());
		sip_treply(nullptr, sip_, msg, 403, "Forbidden");
		return true;
	}
	sip_treplyf(nullptr, nullptr, sip_, msg, false, 200, "OK",
		    "Allow: INVITE, ACK, BYE, CANCEL, OPTIONS, UPDATE\r\n"
		    "Accept: application/sdp\r\n"
		    "Content-Length: 0\r\n"
		    "\r\n");
	return true;
}

/* the registration's responses */
void on_reg(int err, const struct sip_msg *msg, void *)
{
	/* (the registrar's address: requests from it come in) */
	if (!err && msg) {
		bool known;
		{
			std::lock_guard<std::mutex> lk(mu);
			known = registrar_.match(&msg->src.u.sa);
			registrar_.add(&msg->src.u.sa);
		}
		if (!known && !accept_.any())
			say(3, "registrar at %s: calls from it come in",
			    ip_of(&msg->src).c_str());
	}
	if (err)
		say(1, "registration with %s: %s", domain_.c_str(),
		    strerror(err));
	else if (msg->scode >= 300)
		say(1, "registration with %s: %u %s", domain_.c_str(),
		    msg->scode, str(msg->reason).c_str());
	else if (msg->scode >= 200) {
		say(registered ? 4 : 3, "registered with %s (%u %s)",
		    domain_.c_str(), msg->scode, str(msg->reason).c_str());
		registered = true;
	}
}

/* the SIP messages, into the log */
void on_trace(bool tx, enum sip_transp, const struct sa *src,
	      const struct sa *dst, const u8 *pkt, size_t len, void *)
{
	say(4, "%s %s:\n%.*s", tx ? "TX to" : "RX from",
	    addr_of(tx ? dst : src).c_str(), static_cast<int>(len),
	    reinterpret_cast<const char *>(pkt));
}

/* SIP over UDP on each address of ours (the local port, as the far end
   has it, then the address it came to) */
bool add_transport(const char *ifname, const struct sa *a, void *arg)
{
	auto *added = static_cast<std::vector<struct sa> *>(arg);
	struct sa l;
	int err;

	if (sa_is_linklocal(a))
		return false;
	if (!listen_addrs_.empty() && !listen_addrs_.match(&a->u.sa))
		return false;
	sa_cpy(&l, a);
	sa_set_port(&l, static_cast<u16>(cfg_.port));
	for (const struct sa &o : *added)
		if (sa_cmp(&o, &l, SA_ADDR))
			return false;
	err = sip_transp_add(sip_, SIP_TRANSP_UDP, &l);
	if (err) {
		say(1, "SIP on %s (%s): %s", addr_of(&l).c_str(), ifname,
		    strerror(err));
		return false;
	}
	added->push_back(l);
	say(4, "SIP on %s (%s)", addr_of(&l).c_str(), ifname);
	/* (and TCP's, for a host whose NAPTR or SRV records name it; UDP
	   alone if it can't be had) */
	if (cfg_.tcp) {
		err = sip_transp_add(sip_, SIP_TRANSP_TCP, &l);
		if (err)
			say(3, "SIP over TCP on %s (%s): %s",
			    addr_of(&l).c_str(), ifname, strerror(err));
		else
			say(4, "SIP over TCP on %s (%s)",
			    addr_of(&l).c_str(), ifname);
	}
	return false;
}

/* the DNS servers of a list (addresses apart by commas or spaces, with
   :port or port 53) into srvv, max at most: how many (one that can't be
   read left out, with a message) */
u32 dns_servers(const std::string &list, struct sa *srvv, u32 max)
{
	u32 n = 0;
	size_t i = 0;

	while (i < list.size() && n < max) {
		size_t end = list.find_first_of(", ", i);
		std::string a = list.substr(i, end == std::string::npos ?
					    std::string::npos : end - i);
		i = end == std::string::npos ? list.size() : end + 1;
		if (a.empty())
			continue;
		if (sa_decode(&srvv[n], a.c_str(), a.size()) &&
		    sa_set_str(&srvv[n], a.c_str(), DNS_PORT)) {
			say(1, "DNS server `%s': not an address", a.c_str());
			continue;
		}
		n++;
	}
	return n;
}

/* libre and the stack up: its transports, calls taken, the queue, the
   registration when listening; false (with a message) if any of it
   fails */
bool init()
{
	std::vector<struct sa> added;
	struct sa nsv[8];
	u32 nsn = 8;
	char dom[256] = "";
	int err;

	/* nothing of a run before (start() after stop()) */
	quitting = sip_closing = sip_closed = registered = false;
	law_ = 0;
	te_pt_ = -1;
	clear_ = false;
	flash_ms_ = 0;

	err = libre_init();
	if (err) {
		say(1, "libre: %s", strerror(err));
		return false;
	}
	/* (its OpenSSL's set-up put a handler of its own) */
#ifdef SIGPIPE
	signal(SIGPIPE, SIG_IGN);
#endif
	tmr_init(&quit_tmr);

	/* names by the system's resolver, SRV and NAPTR by its servers:
	   the configuration's, else resolv.conf's */
	if (!dns_.empty())
		nsn = dns_servers(dns_, nsv, nsn);
	else if (dns_srv_get(dom, sizeof(dom), nsv, &nsn))
		nsn = 0;
	err = dnsc_alloc(&dnsc_, nullptr, nsn ? nsv : nullptr, nsn);
	if (err) {
		say(1, "DNS client: %s", strerror(err));
		return false;
	}
	dnsc_getaddrinfo(dnsc_, true);

	err = sip_alloc(&sip_, dnsc_, 32, 32, 32, "D-Modem " DMODEM_VERSION,
			on_sip_exit, nullptr);
	if (err) {
		say(1, "SIP stack: %s", strerror(err));
		return false;
	}
	if (log_level >= 4)
		sip_set_trace_handler(sip_, on_trace);
	net_if_apply(add_transport, &added);
	if (added.empty()) {
		say(1, "no address for SIP on port %" PRId32 "%s", cfg_.port,
		    listen_addrs_.empty() ? "" :
		    " (no address of ours is in SIP_LISTEN_ADDR)");
		return false;
	}
	err = sipsess_listen(&sock_, sip_, 32, on_invite, nullptr);
	if (!err)
		err = sip_listen(&lsnr_, sip_, true, on_request, nullptr);
	if (!err)
		err = mqueue_alloc(&mq_, on_mq, nullptr);
	if (err) {
		say(1, "SIP: %s", strerror(err));
		return false;
	}
	if (cfg_.listen && accept_.any())
		say(3, "calls taken from all the hosts (SIP_ACCEPT_FROM=any)");
	else if (cfg_.listen && anonymous_() && !accept_given_)
		say(3, "anonymous: calls taken from all the hosts; "
		    "SIP_ACCEPT_FROM can limit them");
	else if (cfg_.listen && anonymous_())
		say(3, "anonymous: calls taken only from the hosts of "
		    "SIP_ACCEPT_FROM");
	else if (cfg_.listen)
		say(3, "calls taken only from the registrar%s",
		    accept_.empty() ? " (SIP_ACCEPT_FROM can add hosts)" :
		    " and the hosts of SIP_ACCEPT_FROM");
	if (cfg_.listen && anonymous_()) {
		say(3, "anonymous: no registration; calls taken at our "
		    "address, port %" PRId32, cfg_.port);
	} else if (cfg_.listen) {
		std::string uri = "sip:" + domain_;
		std::string aor = "sip:" + user_ + "@" + domain_;
		std::string host = service_host(uri);
		if (!host.empty())
			say(3, "registration with %s: found by DNS: NAPTR, "
			    "else SRV, then A/AAAA (RFC 3263)", host.c_str());
		err = sipreg_alloc(&reg_, sip_, uri.c_str(), aor.c_str(),
				   nullptr, aor.c_str(), REG_EXPIRES,
				   user_.c_str(), nullptr, 0, 0, on_auth,
				   &reg_tag, false, on_reg, nullptr, nullptr,
				   nullptr);
		if (!err)
			err = sipreg_send(reg_);
		if (err)
			say(1, "registration with %s: %s", domain_.c_str(),
			    strerror(err));
	}
	return true;
}

/* what init() and the main loop leave, libre closed */
void cleanup()
{
	tmr_cancel(&quit_tmr);
	end_call();
	reg_ = static_cast<struct sipreg *>(mem_deref(reg_));
	lsnr_ = static_cast<struct sip_lsnr *>(mem_deref(lsnr_));
	sock_ = static_cast<struct sipsess_sock *>(mem_deref(sock_));
	if (sip_ && sip_closing && !sip_closed)
		/* (QUIT_MS passed: its own reference given up) */
		sip_close(sip_, true);
	else
		mem_deref(sip_);
	sip_ = nullptr;
	dnsc_ = static_cast<struct dnsc *>(mem_deref(dnsc_));
	mq_ = static_cast<struct mqueue *>(mem_deref(mq_));
	libre_close();
}

/* the SIP thread: libre's main loop, until quit() */
void serve()
{
	bool ok = init();

	{
		std::lock_guard<std::mutex> lk(start_mu);
		start_state = ok ? 1 : -1;
	}
	start_cv.notify_one();
	if (ok)
		re_main(nullptr);
	cleanup();
}

/* a request for the SIP thread; without one, fd closed at once */
void queue(s16 id, Request *r)
{
	if (!running || mqueue_push(mq_, id, r)) {
		dmd::fd_close(r->fd);
		delete r;
	}
}

} // namespace

/* see sip.h */
bool parse_codecs(const char *text, u8 *codecs, std::string *bad)
{
	static const struct {
		const char *name;
		u8 bits;
	} names[] = {
		{ "pcmu", CODEC_PCMU }, { "ulaw", CODEC_PCMU },
		{ "g711u", CODEC_PCMU }, { "pcma", CODEC_PCMA },
		{ "alaw", CODEC_PCMA }, { "g711a", CODEC_PCMA },
		{ "g711", CODEC_G711 }, { "clearmode", CODEC_CLEARMODE },
		{ "l16", CODEC_L16 }, { "all", CODEC_ALL },
	};
	std::string_view s = text ? text : "";
	u8 bits = 0;

	while (!s.empty()) {
		size_t at = s.find_first_not_of(", \t");
		if (at == std::string_view::npos)
			break;
		s.remove_prefix(at);
		size_t end = std::min(s.find_first_of(", \t"), s.size());
		std::string_view one = s.substr(0, end);
		s.remove_prefix(end);
		u8 found = 0;
		for (const auto &n : names)
			if (dcore::same_nocase(one, n.name))
				found = n.bits;
		if (!found) {
			if (bad)
				*bad = std::string(one);
			return false;
		}
		bits |= found;
	}
	if (!bits) {
		if (bad)
			bad->clear();
		return false;
	}
	*codecs = bits;
	return true;
}

/* see sip.h */
bool config_from_env(Config &cfg, bool listen)
{
	static std::string user, password, domain, record, dns;
	const char *login = getenv("SIP_LOGIN");
	const char *port = getenv("SIP_PORT");
	const char *rec_base = getenv("DMODEM_REC");
	const char *t38 = getenv("SIP_T38");
	const char *codecs = getenv("SIP_CODECS");
	const char *clearmode = getenv("SIP_CLEARMODE");
	const char *l16 = getenv("SIP_L16");
	const char *srtp = getenv("SIP_SRTP");
	const char *v152 = getenv("SIP_V152");
	const char *v150 = getenv("SIP_V150");
	const char *nse = getenv("SIP_NSE");
	const char *red = getenv("SIP_RED");
	const char *jitter = getenv("SIP_JITTER");
	const char *tcp = getenv("SIP_TCP");
	const char *dns_env = getenv("SIP_DNS");
	std::string s = login ? login : "";
	size_t at = s.rfind('@');
	size_t colon = s.find(':');

	/* SIP_LOGIN=anonymous: no account (sip.h) */
	if (login && dcore::same_nocase(login, "anonymous")) {
		user.clear();
		password.clear();
		domain.clear();
	}
	/* the password may have an @: the domain is after the last */
	else if (!login || at == std::string::npos ||
	    colon == std::string::npos || colon > at) {
		fprintf(stderr, "error: SIP_LOGIN=user:password@domain "
			"(or SIP_LOGIN=anonymous) needed\n");
		return false;
	} else {
		user = s.substr(0, colon);
		password = s.substr(colon + 1, at - colon - 1);
		domain = s.substr(at + 1);
	}
	record = rec_base && *rec_base ? rec_base : "";

	cfg.user = user.c_str();
	cfg.password = password.c_str();
	cfg.domain = domain.c_str();
	cfg.port = port && *port ?
		   static_cast<s32>(dcore::leading_long(port)) : 5060;
	cfg.listen = listen;
	cfg.record = record.empty() ? nullptr : record.c_str();
	cfg.t38 = !t38 || !(dcore::same_nocase(t38, "no") ||
			    std::string_view(t38) == "0" ||
			    dcore::same_nocase(t38, "off") ||
			    dcore::same_nocase(t38, "false"));
	cfg.t38_transport = !t38 ? T38::UDPTL :
		dcore::same_nocase(t38, "tcp") ? T38::TCP :
		dcore::same_nocase(t38, "rtp") ? T38::RTP : T38::UDPTL;
	cfg.clearmode = !clearmode ||
		!(dcore::same_nocase(clearmode, "no") ||
		  std::string_view(clearmode) == "0" ||
		  dcore::same_nocase(clearmode, "off") ||
		  dcore::same_nocase(clearmode, "false"));
	cfg.l16 = !l16 ? 1 :
		dcore::same_nocase(l16, "yes") || std::string_view(l16) == "1" ||
		dcore::same_nocase(l16, "on") ||
		dcore::same_nocase(l16, "true") ? 2 :
		dcore::same_nocase(l16, "no") || std::string_view(l16) == "0" ||
		dcore::same_nocase(l16, "off") ||
		dcore::same_nocase(l16, "false") ? 0 : 1;
	cfg.codecs = CODEC_ALL;
	if (codecs && *codecs) {
		std::string bad;
		if (!parse_codecs(codecs, &cfg.codecs, &bad)) {
			fprintf(stderr, "error: SIP_CODECS: `%s' is not one of "
				"pcmu (ulaw, g711u), pcma (alaw, g711a), "
				"g711, clearmode, l16, all\n",
				bad.c_str());
			return false;
		}
	}
	cfg.srtp = 1;
	if (srtp && (dcore::same_nocase(srtp, "no") ||
		     std::string_view(srtp) == "0" ||
		     dcore::same_nocase(srtp, "off") ||
		     dcore::same_nocase(srtp, "false")))
		cfg.srtp = 0;
	else if (srtp && (dcore::same_nocase(srtp, "require") ||
			  dcore::same_nocase(srtp, "required") ||
			  std::string_view(srtp) == "2"))
		cfg.srtp = 2;
	cfg.v152 = !v152 ||
		!(dcore::same_nocase(v152, "no") ||
		  std::string_view(v152) == "0" ||
		  dcore::same_nocase(v152, "off") ||
		  dcore::same_nocase(v152, "false"));
	cfg.red = 2;
	if (red && *red) {
		if (dcore::same_nocase(red, "no") ||
		    dcore::same_nocase(red, "off") ||
		    dcore::same_nocase(red, "false"))
			cfg.red = 0;
		else if (dcore::same_nocase(red, "yes") ||
			 dcore::same_nocase(red, "on") ||
			 dcore::same_nocase(red, "true"))
			cfg.red = 2;
		else
			cfg.red = static_cast<s16>(std::clamp<long>(
				dcore::leading_long(red), 0, RED_MAX));
	}
	cfg.jitter_ms = 60;
	if (jitter && *jitter)
		cfg.jitter_ms = static_cast<s16>(std::clamp<long>(
			dcore::leading_long(jitter), JB_MIN_MS, JB_MAX_MS));
	cfg.v150 = v150 && (dcore::same_nocase(v150, "yes") ||
			    std::string_view(v150) == "1" ||
			    dcore::same_nocase(v150, "on") ||
			    dcore::same_nocase(v150, "true"));
	cfg.nse = !nse || !(dcore::same_nocase(nse, "no") ||
			    std::string_view(nse) == "0" ||
			    dcore::same_nocase(nse, "off") ||
			    dcore::same_nocase(nse, "false"));
	cfg.tcp = !tcp || !(dcore::same_nocase(tcp, "no") ||
			    std::string_view(tcp) == "0" ||
			    dcore::same_nocase(tcp, "off") ||
			    dcore::same_nocase(tcp, "false"));
	dns = dns_env ? dns_env : "";
	cfg.dns = dns.empty() ? nullptr : dns.c_str();
	return true;
}

/* see sip.h */
int start(const Config &cfg)
{
	const char *level = getenv("SIP_LOG_LEVEL");

	cfg_ = cfg;
	cfg_.red = std::clamp<s16>(cfg_.red, 0, RED_MAX);
	cfg_.jitter_ms = std::clamp<s16>(cfg_.jitter_ms, JB_MIN_MS, JB_MAX_MS);
	/* the codec list without the formats that their own settings
	   turn off; at least one format must stay */
	cfg_.codecs &= CODEC_ALL;
	if (!cfg_.clearmode)
		cfg_.codecs &= static_cast<u8>(~CODEC_CLEARMODE);
	if (!cfg_.l16)
		cfg_.codecs &= static_cast<u8>(~CODEC_L16);
	if (!cfg_.codecs) {
		say(1, "SIP_CODECS: no audio format is left (SIP_CLEARMODE=no "
		    "or SIP_L16=no removed the only ones)");
		return -1;
	}
	user_ = cfg.user ? cfg.user : "";
	password_ = cfg.password ? cfg.password : "";
	domain_ = cfg.domain ? cfg.domain : "";
	dns_ = cfg.dns ? cfg.dns : "";
	cfg_.dns = nullptr;
	reg_realm_.clear();
	realms_.clear();
	if (const char *r = getenv("SIP_REALM")) {
		std::string list = r;
		for (size_t at = 0; at <= list.size();) {
			size_t e = list.find(',', at);
			if (e == std::string::npos)
				e = list.size();
			std::string one = list.substr(at, e - at);
			one.erase(0, one.find_first_not_of(" \t"));
			one.erase(one.find_last_not_of(" \t") + 1);
			if (!one.empty())
				realms_.push_back(one);
			at = e + 1;
		}
	}
	if (cfg.log_level >= 0)
		log_level = cfg.log_level;
	else
		log_level =
			level && *level ?
				static_cast<s32>(dcore::leading_long(level)) :
				4;
	/* the hosts that can send us requests, our addresses for SIP
	   (an entry that is not valid or does not resolve is left out:
	   the list is then smaller, not larger) */
	accept_.clear();
	listen_addrs_.clear();
	{
		std::lock_guard<std::mutex> lk(mu);
		registrar_.clear();
		call_peers_.clear();
	}
	const char *accept = cfg.accept_from ? cfg.accept_from :
		getenv("SIP_ACCEPT_FROM");
	const char *listen_addr = cfg.listen_addr ? cfg.listen_addr :
		getenv("SIP_LISTEN_ADDR");
	std::string bad;
	accept_given_ = accept &&
		std::string(accept).find_first_not_of(", \t") !=
		std::string::npos;
	if (accept && !accept_.parse(accept, &bad))
		say(1, "SIP_ACCEPT_FROM: `%s' is not an address, a network or "
		    "a host name that resolves: left out", bad.c_str());
	if (listen_addr && !listen_addrs_.parse(listen_addr, &bad)) {
		say(1, "SIP_LISTEN_ADDR: `%s' is not an address or a network",
		    bad.c_str());
		return -1;
	}
	if (listen_addrs_.any())
		listen_addrs_.clear();
	if (cfg.record)
		rec.open(cfg.record, ".rx", ".tx");
	/* libre built without AES (its stub: Mbed TLS off Apple) has no
	   SRTP: then RTP/SAVP is neither offered nor taken */
	if (cfg_.srtp) {
		u8 zero[KEY_MAX] = {};
		if (!Srtp::make(suites[0], zero, zero)) {
			say(cfg_.srtp == 2 ? 1 : 3,
			    "SRTP: not in this build, so off");
			cfg_.srtp = 0;
		}
	}

	if (dmd::socketpair_cloexec(AF_UNIX, SOCK_STREAM, 0, ctl) < 0) {
		say(1, "socketpair: %s", strerror(errno));
		ctl[0] = ctl[1] = -1;
		rec.close();
		return -1;
	}
	start_state = 0;
	try {
		sip_thread = std::thread(serve);
	} catch (const std::system_error &e) {
		say(1, "the SIP thread: %s", e.what());
	}
	if (sip_thread.joinable()) {
		std::unique_lock<std::mutex> lk(start_mu);
		start_cv.wait(lk, [] { return start_state != 0; });
		if (start_state > 0) {
			running = true;
			return ctl[1];
		}
		lk.unlock();
		sip_thread.join();
	}
	dmd::fd_close(ctl[0]);
	dmd::fd_close(ctl[1]);
	ctl[0] = ctl[1] = -1;
	rec.close();
	return -1;
}

/* see sip.h */
void stop()
{
	if (!sip_thread.joinable())
		return;
	running = false;
	if (mqueue_push(mq_, MQ_QUIT, nullptr))
		say(1, "the SIP thread can't be stopped");
	else
		sip_thread.join();
	rec.close();
	if (ctl[0] >= 0)
		dmd::fd_close(ctl[0]);
	ctl[0] = -1;
}

/* see sip.h */
void dial(const char *number, int audio_fd)
{
	queue(MQ_DIAL, new Request{ number ? number : "", audio_fd });
}

/* see sip.h */
void answer(int audio_fd)
{
	queue(MQ_ANSWER, new Request{ std::string(), audio_fd });
}

/* see sip.h */
s16 law()
{
	return law_;
}

/* see sip.h */
bool clear()
{
	return clear_;
}

/* see sip.h */
void set_clear(bool want)
{
	want_clear_ = want;
}

/* see sip.h */
void set_fax(bool fax)
{
	fax_ = fax;
}

/* see sip.h */
void set_t38_offers(bool take)
{
	t38_offers_ = take;
}

/* see sip.h */
bool can_flash()
{
	return te_pt_ >= 0;
}

/* see sip.h */
void flash(u32 ms)
{
	if (ms)
		flash_ms_ = ms;
}

/* see sip.h */
bool relay()
{
	std::lock_guard<std::mutex> lk(mu);
	return call_relay_ && !fax_;
}

/* the current call's relay, NULL if none */
static std::shared_ptr<Relay> current_relay()
{
	std::lock_guard<std::mutex> lk(mu);
	return call_relay_;
}

/* see sip.h */
s16 relay_state(s32 *tx, s32 *rx)
{
	std::shared_ptr<Relay> r = current_relay();
	return r ? r->state(tx, rx) : -1;
}

/* see sip.h */
s32 relay_read(u8 *buf, s32 max)
{
	std::shared_ptr<Relay> r = current_relay();
	return r ? r->read(buf, max) : 0;
}

/* see sip.h */
s32 relay_write(const u8 *buf, s32 n)
{
	std::shared_ptr<Relay> r = current_relay();
	return r ? r->write(buf, n) : 0;
}

/* see sip.h */
bool t38(T38 *t)
{
	std::lock_guard<std::mutex> lk(mu);

	const Peer &p = t38_peer_;
	bool connect = p.transport == T38::TCP && p.active;

	if (!t38_on_ || (!connect && t38_fd_ < 0) || (connect && p.port <= 0) ||
	    (p.transport != T38::TCP && p.port <= 0))
		return false;
	t->transport = p.transport;
	t->listening = p.transport == T38::TCP && !p.active;
	t->rtp_rx_pt = p.our_pt >= 0 ? p.our_pt : T38_RTP_PT;
	t->rtp_tx_pt = p.rtp_pt >= 0 ? p.rtp_pt : t->rtp_rx_pt;
	t->peer_len = 0;
	if (connect) {
		/* (a socket of the address's own family) */
		int af = AF_INET;
		if (!sockaddr_of(p.addr, p.port, af, &t->peer,
				 &t->peer_len)) {
			af = AF_INET6;
			if (!sockaddr_of(p.addr, p.port, af, &t->peer,
					 &t->peer_len)) {
				say(1, "T.38: no address in `%s'",
				    p.addr.c_str());
				return false;
			}
		}
		/* (only to a host that the call's SIP peer can use) */
		if (!peer_host_ok(reinterpret_cast<const struct sockaddr *>(
			    &t->peer))) {
			say(1, "T.38: %s is not the host of the call's SIP "
			    "peer, the registrar or SIP_ACCEPT_FROM: no TCP "
			    "connection to it", p.addr.c_str());
			return false;
		}
		t->fd = dmd::socket_cloexec(af, SOCK_STREAM, 0);
		if (t->fd < 0)
			return false;
		dmd::set_nonblocking(t->fd);
		if (dmd::connect_start(t->fd,
			reinterpret_cast<const struct sockaddr *>(&t->peer),
			t->peer_len) < 0) {
			say(1, "T.38: connecting to %s:%" PRId32 ": %s",
			    p.addr.c_str(), p.port, strerror(errno));
			dmd::fd_close(t->fd);
			return false;
		}
		say(3, "T.38: connecting to %s:%" PRId32 " (TCP)",
		    p.addr.c_str(), p.port);
	} else {
		if (p.transport != T38::TCP &&
		    !sockaddr_of(p.addr, p.port, t38_family_, &t->peer,
				 &t->peer_len)) {
			say(1, "T.38: no address in `%s'", p.addr.c_str());
			return false;
		}
		t->fd = dmd::fd_dup(t38_fd_);
		if (t->fd < 0)
			return false;
	}
	t->version = t38_peer_.version;
	t->max_datagram = t38_peer_.max_datagram;
	t->redundancy = t38_peer_.redundancy;
	t->fec = t38_peer_.fec;
	t->local_tcf = t38_peer_.local_tcf;
	return true;
}

/* see sip.h */
bool t38_host_ok(const struct sockaddr *a)
{
	std::lock_guard<std::mutex> lk(mu);
	struct sockaddr_storage sdp;
	socklen_t len;

	if (peer_host_ok(a))
		return true;
	/* (the host of the T.38 line of the SDP) */
	for (int af : { AF_INET6, AF_INET })
		if (sockaddr_of(t38_peer_.addr, 0, af, &sdp, &len) &&
		    dmd::same_host(reinterpret_cast<const struct sockaddr *>(
					   &sdp), a, false))
			return true;
	return false;
}

} // namespace sip
