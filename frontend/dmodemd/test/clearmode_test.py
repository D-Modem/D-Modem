#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
#
# clearmode_test.py <dmodemd>: dmodemd's clear 64 kbit/s channel over SIP
# (RFC 4040's CLEARMODE, an ISDN data call's), against this script as the
# far end: a SIP peer of its own on 127.0.0.1 and, on the call's RTP, the
# far end of the clear channel pump (dsp/dp_clear.cpp: HDLC flags until
# it hears 32 of ours, 64 more, 64 octets of ones, then data) with plain
# asynchronous characters (start bit, 8 data bits, stop bit; \N0 at
# dmodemd, and AT+B2=7, the modem link, as a clear channel's default
# is X.75), each octet's first bit its most significant (I.460, RFC 4040).
#
# Out: dmodemd (AT\N0+B2=7+MS=CLEAR) dials; its offer must have CLEARMODE
# first, then PCMA and PCMU; we answer in CLEARMODE; CONNECT 64000 at
# dmodemd, and a line of text each way.
# In: dmodemd (-L, the default +MS) registers with us; we call it with
# CLEARMODE first in the offer; it answers (S0=1) in CLEARMODE, with no
# telephone-event, CONNECT 64000, and a line each way.
#
# Both ways, dmodemd's offer must mark its G.711 formats as voice band
# data (V.152's a=gpmd:<pt> vbd=yes).
#
# --srtp: the same calls in SRTP (RTP/SAVP, RFC 4568's a=crypto,
# AES_CM_128_HMAC_SHA1_80; srtp.py): out, dmodemd with SIP_SRTP=require
# must offer RTP/SAVP; in, it answers our RTP/SAVP offer as it is
# (SIP_SRTP's default).
#
# --red: the same calls over a lossy trunk, with RFC 2198's redundancy
# (V.152's assured VBD mode): dmodemd's offer must have red/8000 for
# CLEARMODE (a=fmtp 97/97/97) and V.152's a=maxmptime, its answer to
# ours red/8000 too; both ways one packet in three is lost (we send it
# not, and drop it of dmodemd's), and each is had from the packets after
# it: none of dmodemd's missing at the far end, and dmodemd's log at the
# call's end (our BYE) must have recovered some of ours.
#
# --ptime10: the same calls with a far end of 10 ms packets (V.152
# 7.1.0.2): out, our answer has a=ptime:10; in, our offer has
# a=maxmptime:10 for each format and a=ptime:20, which it overrides;
# each of dmodemd's packets must be 10 ms (80 octets) at most, and the
# data must go both ways.
#
# DMODEMD_DEBUG=<level>: dmodemd's -d (its log in $TMPDIR/clearmode.log)
import base64, os, random, re, select, shutil, socket, subprocess, sys
import tempfile, threading
import time, tty
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import srtp

dmodemd = sys.argv[1]
SRTP = "--srtp" in sys.argv[2:]
RED = "--red" in sys.argv[2:]
PTIME10 = "--ptime10" in sys.argv[2:]
# our packets' time (ms) and octets
PTIME = 10 if PTIME10 else 20
N = 8 * PTIME
RED_PT, LEVEL = 106, 2
SUITE = "AES_CM_128_HMAC_SHA1_80"
OUR_KEY = os.urandom(30)          # our master key || salt
# SIP_PORT, ours, and DM_PORT (SIP_PORT + 1), dmodemd's: picked below,
# a pair both free (dmodemd_clearmode, dmodemd_srtp and dmodemd_red run it
# side by side, and the runner may hold a port of its own)
log = open(os.path.join(tempfile.gettempdir(),
            "clearmode%s.log" % ("-srtp" if SRTP else
                                 "-red" if RED else
                                 "-ptime10" if PTIME10 else "")), "wb")
FLAG, ONES = 0x7E, 0xFF

# the reason, and the end of the log (SIP and dmodemd's output) for CI
def fail(why):
    print("FAIL:", why, flush=True)
    try:
        log.flush()
        with open(log.name, "rb") as f:
            all = f.read()
        # (libre built with no AES, an installed one, has no SRTP: skipped)
        if SRTP and b"SRTP: not in this build" in all:
            print("SKIP: no SRTP in this build", flush=True)
            sys.exit(77)
        sys.stdout.write(all[-6000:].decode("latin-1"))
    except OSError:
        pass
    sys.stdout.flush()
    sys.exit(1)

# RFC 2198: a RED payload of frames (ts, pt, data), oldest first, the
# last the primary at ts; and back: the blocks (ts, pt, data) of one at
# ts, None if it is malformed
def red_encode(frames, ts):
    hdr, data = b"", b""
    for t, pt, d in frames[:-1]:
        off = (ts - t) & 0xFFFFFFFF
        hdr += bytes([0x80 | pt, off >> 6, (off & 0x3F) << 2 | len(d) >> 8,
                      len(d) & 255])
        data += d
    return hdr + bytes([frames[-1][1]]) + data + frames[-1][2]
def red_decode(p, ts):
    at, blocks = 0, []
    while True:
        if at >= len(p):
            return None
        if not p[at] & 0x80:
            blocks.append([ts, p[at] & 0x7F, 0])
            at += 1
            break
        if at + 4 > len(p):
            return None
        off = p[at + 1] << 6 | p[at + 2] >> 2
        blocks.append([(ts - off) & 0xFFFFFFFF, p[at] & 0x7F,
                       (p[at + 2] & 3) << 8 | p[at + 3]])
        at += 4
    rest = len(p) - at - sum(b[2] for b in blocks[:-1])
    if rest < 0:
        return None
    blocks[-1][2] = rest
    out = []
    for t, pt, n in blocks:
        out.append((t, pt, p[at:at + n]))
        at += n
    return out

# the far end of the clear channel on an RTP socket, its own thread: the
# start, then characters to send (send()) and those received (got); in
# SRTP with key (ours) and theirs, the far end's master keys.  With red
# (RFC 2198's format), each packet has LEVEL frames before it again, one
# in three of ours is not sent and one in three of dmodemd's dropped,
# and theirs are taken in their order, a lost one from the copies after
# it (missing: the frames had from none)
class ClearEnd:
    def __init__(self, rtp, peer, pt, key=None, theirs=None, red=None):
        self.rtp, self.peer, self.pt, self.red = rtp, peer, pt, red
        self.past = []              # (ts, pt, payload) we sent last
        self.rx = {}                # dmodemd's frames by their ts
        self.rx_next = None         # the next of them to take
        self.rx_newest = None
        self.rx_count = 0
        self.missing = 0
        self.longest = 0            # dmodemd's longest packet (octets)
        self.tx = srtp.Srtp(key) if key else None
        self.unprotect = srtp.Srtp(theirs) if theirs else None
        self.tx_bits = []           # characters' bits waiting
        self.got = b""
        self.heard = self.open = False
        self.run = self.tail = self.mark = 0
        self.rx_bits = []
        self.stop = False
        # RFC 3550 8.2: with collide, our SSRC becomes dmodemd's after
        # its tenth packet; dm_ssrcs has dmodemd's SSRCs in order
        self.collide = False
        self.dm_ssrcs = []
        self.dm_packets = 0
        self.lock = threading.Lock()
        threading.Thread(target=self.loop, daemon=True).start()
    # a string's characters, 8N1, LSB first
    def send(self, s):
        with self.lock:
            for c in s:
                self.tx_bits += [0] + [(c >> k) & 1 for k in range(8)] + [1]
    # the next octet to send
    def out_octet(self):
        if not self.heard or self.tail < 64:
            if self.heard:
                self.tail += 1
            return FLAG
        if self.mark < 64:
            self.mark += 1
            return ONES
        with self.lock:
            bits = self.tx_bits[:8]
            del self.tx_bits[:8]
        bits += [1] * (8 - len(bits))
        return sum(b << (7 - k) for k, b in enumerate(bits))
    # an octet received
    def in_octet(self, o):
        if not self.heard:
            self.run = self.run + 1 if o == FLAG else 0
            self.heard = self.run >= 32
            return
        if not self.open:
            self.open = o == ONES
            if not self.open:
                return
        self.rx_bits += [(o >> (7 - k)) & 1 for k in range(8)]
        while True:
            try:
                i = self.rx_bits.index(0)
            except ValueError:
                self.rx_bits = []
                return
            if len(self.rx_bits) < i + 10:
                del self.rx_bits[:i]
                return
            c = sum(self.rx_bits[i + 1 + k] << k for k in range(8))
            if self.rx_bits[i + 9] == 1:
                self.got += bytes([c])
            del self.rx_bits[:i + 10]
    def loop(self):
        seq, ts, ssrc = 0, 0, 0x1234
        nxt = time.time()
        while not self.stop:
            # PTIME ms of octets out, what came in
            payload = bytes(self.out_octet() for _ in range(N))
            pt = self.pt
            if self.red is not None:
                frames = self.past + [(ts, self.pt, payload)]
                self.past = frames[-LEVEL:]
                payload, pt = red_encode(frames, ts), self.red
            hdr = bytes([0x80, pt, seq >> 8 & 255, seq & 255]) + \
                ts.to_bytes(4, "big") + ssrc.to_bytes(4, "big")
            pkt = hdr + payload
            if self.red is None or seq % 3 != 1:
                self.rtp.sendto(self.tx.protect(pkt) if self.tx else pkt,
                                self.peer)
            seq, ts = (seq + 1) & 0xFFFF, ts + N
            nxt += PTIME / 1000
            while True:
                left = nxt - time.time()
                r, _, _ = select.select([self.rtp], [], [], max(left, 0))
                if not r:
                    break
                d, src = self.rtp.recvfrom(2048)
                # (the socket is the one call after another: a packet
                # the last call's dmodemd sent before its kill, still
                # queued, is not this call's, nor in its SRTP key)
                if src != self.peer:
                    continue
                if self.unprotect:
                    d = self.unprotect.unprotect(d)
                    if d is None:
                        fail("an SRTP packet failed its tag")
                # (RFC 4040 3: a clear channel's marker bit is 0)
                if len(d) > 12 and d[1] & 0x80:
                    fail("a CLEARMODE packet with the marker bit set")
                if len(d) > 12:
                    s = int.from_bytes(d[8:12], "big")
                    if s not in self.dm_ssrcs:
                        self.dm_ssrcs.append(s)
                    self.dm_packets += 1
                    if self.collide and self.dm_packets == 10:
                        ssrc = s
                if len(d) > 12 and d[1] & 0x7F == self.pt:
                    self.longest = max(self.longest, len(d) - 12)
                    for o in d[12:]:
                        self.in_octet(o)
                elif self.red is not None and len(d) > 12 and \
                        d[1] & 0x7F == self.red:
                    self.red_in(d)
    # a RED packet of dmodemd's (one in three dropped): its frames, and
    # those now in order taken; a frame still not had once two newer
    # have come, missing
    def red_in(self, d):
        self.rx_count += 1
        if self.rx_count % 3 == 2:
            return
        ts = int.from_bytes(d[4:8], "big")
        blocks = red_decode(d[12:], ts)
        if blocks is None:
            fail("a RED packet we can't read: %r" % d[12:40])
        for t, pt, data in blocks:
            if pt != self.pt or len(data) != N:
                fail("a RED block of format %d, %d octets" % (pt, len(data)))
            self.rx.setdefault(t, data)
        if self.rx_next is None:
            self.rx_next = blocks[0][0]
        if self.rx_newest is None or ((ts - self.rx_newest) & 0x80000000) == 0:
            self.rx_newest = ts
        while True:
            if self.rx_next in self.rx:
                for o in self.rx.pop(self.rx_next):
                    self.in_octet(o)
            elif ((self.rx_newest - self.rx_next) & 0xFFFFFFFF) >= \
                    N * (LEVEL + 1) and \
                    (self.rx_newest - self.rx_next) & 0x80000000 == 0:
                self.missing += 1
            else:
                break
            self.rx_next = (self.rx_next + N) & 0xFFFFFFFF

# SIP
def free_pair():
    for _ in range(50):
        port = 15090 + random.randrange(500) * 2
        ours = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            ours.bind(("127.0.0.1", port))
            probe.bind(("127.0.0.1", port + 1))
        except OSError:
            ours.close()
            continue
        finally:
            probe.close()
        return ours, port
    fail("no free pair of UDP ports in 15090-16090")

sip, SIP_PORT = free_pair()
DM_PORT = SIP_PORT + 1
rtp, RTP_PORT = free_pair()
rtcp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
rtcp.bind(("127.0.0.1", RTP_PORT + 1))

# RFC 3550: dmodemd's RTP on an even port, and its RTCP report from the
# port after it, an SR or RR then SDES (SRTCP with --srtp, in its master
# key theirs: RFC 3711 3.4)
def check_rtcp(dm_rtp, theirs):
    dm_rtp = dm_rtp[1]
    if dm_rtp % 2:
        fail("dmodemd's RTP on an odd port, %d" % dm_rtp)
    end = time.time() + 10
    while time.time() < end:
        rtcp.settimeout(max(end - time.time(), 0.01))
        try:
            d, a = rtcp.recvfrom(2048)
        except socket.timeout:
            break
        if a[1] != dm_rtp + 1:
            continue
        if theirs:
            d = srtp.Srtp(theirs).unprotect_rtcp(d)
            if d is None:
                fail("an SRTCP packet failed its tag")
        if len(d) < 8 or d[0] >> 6 != 2 or d[1] not in (200, 201):
            fail("an RTCP packet that is not an SR or RR: %r" % d[:16])
        words = (d[2] << 8 | d[3]) + 1
        if 4 * words + 8 > len(d) or d[4 * words + 1] != 202:
            fail("no SDES after the report: %r" % d)
        return
    fail("no RTCP from dmodemd's port %d" % (dm_rtp + 1))

# a SIP message from dmodemd (None after t s): its first line, its
# headers (lower case names, first of each), its body, where it came from
def sip_recv(t):
    sip.settimeout(t)
    try:
        d, a = sip.recvfrom(65535)
    except socket.timeout:
        return None
    head, _, body = d.decode(errors="replace").partition("\r\n\r\n")
    lines = head.split("\r\n")
    hdrs = {}
    for l in lines[1:]:
        n, _, v = l.partition(":")
        hdrs.setdefault(n.strip().lower(), v.strip())
    log.write(b"<<< " + d + b"\n"); log.flush()
    return lines[0], hdrs, body, a, head
def sip_send(msg, a):
    log.write(b">>> " + msg.encode() + b"\n"); log.flush()
    sip.sendto(msg.encode(), a)
# all the Via lines of a request
def vias(head):
    return [l for l in head.split("\r\n")[1:] if re.match(r"(?i)via\s*:", l)]
# a response to request (first, hdrs, head) with code, To tagged, a body
def reply(req, code, text, a, body="", tag="far1"):
    first, hdrs, _, _, head = req
    to = hdrs["to"] + ("" if "tag=" in hdrs["to"] or code == 100 else ";tag=" + tag)
    m = "SIP/2.0 %d %s\r\n" % (code, text) + "\r\n".join(vias(head)) + "\r\n" + \
        "From: %s\r\nTo: %s\r\nCall-ID: %s\r\nCSeq: %s\r\n" % (
            hdrs["from"], to, hdrs["call-id"], hdrs["cseq"]) + \
        "Contact: <sip:far@127.0.0.1:%d>\r\n" % SIP_PORT
    if body:
        m += "Content-Type: application/sdp\r\n"
    m += "Content-Length: %d\r\n\r\n%s" % (len(body), body)
    sip_send(m, a)
# (in SRTP, with our key under crypto tag; with bad, first two a=crypto
# lines that dmodemd must not take, RFC 4568 6.1 and 6.3: tag 1 has an
# MKI, tag 2 a session parameter that it cannot obey)
def sdp(fmts, rtpmaps, tag=1, fmtps=(), maxmptime=None, ptime=20, bad=False):
    key = base64.b64encode(OUR_KEY).decode()
    return ("v=0\r\no=far 1 1 IN IP4 127.0.0.1\r\ns=far\r\nc=IN IP4 127.0.0.1\r\n"
            "t=0 0\r\nm=audio %d RTP/%s %s\r\n" % (
                RTP_PORT, "SAVP" if SRTP else "AVP", fmts) +
            "".join("a=rtpmap:%s\r\n" % r for r in rtpmaps) +
            "".join("a=fmtp:%s\r\n" % f for f in fmtps) +
            "a=ptime:%d\r\n" % ptime +
            ("a=maxmptime:%s\r\n" % maxmptime if maxmptime else "") +
            ("a=crypto:1 %s inline:%s|2^20|1:4\r\n"
             "a=crypto:2 %s inline:%s UNENCRYPTED_SRTP\r\n" % (
                 SUITE, key, SUITE, key) if SRTP and bad else "") +
            ("a=crypto:%d %s inline:%s\r\n" % (tag, SUITE, key) if SRTP else ""))
# the audio line of an SDP body: its address, port and formats, the
# rtpmaps
def audio_of(body):
    m = re.search(r"m=audio (\d+) RTP/S?AVP ([\d ]+)", body)
    c = re.search(r"c=IN IP4 (\S+)", body)
    return (c.group(1), int(m.group(1))), m.group(2).split(), \
        dict(re.findall(r"a=rtpmap:(\d+) (\S+)", body))

# dmodemd and its pty.  Run as root (CI's containers), it goes on as
# nobody from the start: as root it would make /dev/ttyDM0 and save
# /var/lib/dmodem/data.dmodem0, which root_test.py (run beside it)
# counts as its own
def as_nobody():
    if os.geteuid() == 0:
        os.setgroups([])
        os.setgid(65534)
        os.setuid(65534)
def start_dmodemd(listen):
    env = dict(os.environ, SIP_LOGIN="dm:secret@127.0.0.1:%d" % SIP_PORT,
               SIP_PORT=str(DM_PORT))
    env.pop("SIP_SRTP", None)
    if SRTP and not listen:
        env["SIP_SRTP"] = "require"
    # (its lines as they come, where stdbuf is: not busybox's)
    pre = ["stdbuf", "-oL", "-eL"] if shutil.which("stdbuf") else []
    p = subprocess.Popen(pre + [dmodemd,
                          "-d" + os.environ.get("DMODEMD_DEBUG", "1")] +
                         (["-L"] if listen else []),
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env,
                         preexec_fn=as_nobody)
    pty = None
    t0 = time.time()
    while time.time() - t0 < 10:
        l = p.stdout.readline()
        log.write(l); log.flush()
        m = re.search(rb"TTY is `(\S+)'", l)
        if m:
            pty = m.group(1).decode()
            break
    if not pty:
        p.kill()
        fail("dmodemd gave no pty")
    def drain():
        for l in p.stdout:
            log.write(l); log.flush()
    threading.Thread(target=drain, daemon=True).start()
    fd = os.open(pty, os.O_RDWR | os.O_NOCTTY)
    tty.setraw(fd)
    os.set_blocking(fd, False)
    return p, fd
class Dte:
    def __init__(self, fd):
        self.fd, self.buf = fd, b""
    def send(self, b):
        os.write(self.fd, b)
    # the first match of pat (None after t s)
    def expect(self, pat, t):
        end = time.time() + t
        while time.time() < end:
            m = re.search(pat, self.buf)
            if m:
                self.buf = self.buf[m.end():]
                return m
            try:
                self.buf += os.read(self.fd, 4096)
            except BlockingIOError:
                time.sleep(0.02)
        return None

# an SDP body's SRTP: its proto must be RTP/SAVP (RTP/AVP without
# --srtp), and the far end's master key under crypto tag (our suite)
def their_key(body, tag):
    proto = re.search(r"m=audio \d+ (\S+)", body).group(1)
    if proto != ("RTP/SAVP" if SRTP else "RTP/AVP"):
        fail("the audio line is %s: %r" % (proto, body))
    if not SRTP:
        if "a=crypto" in body:
            fail("a=crypto in RTP/AVP: %r" % body)
        return None
    m = re.search(r"a=crypto:%d (\S+) inline:([A-Za-z0-9+/=]+)" % tag, body)
    if not m or m.group(1) != SUITE:
        fail("no a=crypto:%d %s: %r" % (tag, SUITE, body))
    key = base64.b64decode(m.group(2))
    if len(key) != 30:
        fail("a %d byte master key" % len(key))
    return key

# a line each way.  Each is sent again, a second after the last, until
# it has come: this script's far end is Python on a clock of its own, and
# on a loaded runner (CI's macOS) it can stall past dmodemd's jitter
# buffer (60 ms); its late packets are dropped, their time played as
# silence (on a clear channel, A-law 0xD5 octets, which come out at the
# DTE as "u]W" over and over), and a line sent then is lost: plain
# asynchronous characters (\N0) have no retransmission of their own
def data_both_ways(dte, far):
    m = dte.expect(rb"CONNECT (\d+)", 5)
    if not m or m.group(1) != b"64000":
        fail("no CONNECT 64000: %r" % dte.buf)
    time.sleep(0.2)
    to_far, to_dte = b"hello from dmodemd\r\n", b"hello from the far end\r\n"
    dte_ok = False
    end = time.time() + 15
    last = 0
    while True:
        far_ok = to_far in far.got
        dte_ok = dte_ok or dte.expect(re.escape(to_dte), 0.05) is not None
        if far_ok and dte_ok:
            return
        if time.time() > end:
            if not far_ok:
                fail("the far end got %r" % far.got)
            fail("dmodemd's DTE got %r" % dte.buf)
        if time.time() - last >= 1:
            last = time.time()
            if not far_ok:
                dte.send(to_far)
            # (the far end's line again once the last has gone)
            with far.lock:
                idle = not far.tx_bits
            if not dte_ok and idle:
                far.send(to_dte)

# --red: an SDP body of dmodemd's must have red/8000 in format RED_PT
# for CLEARMODE, LEVEL frames again (and, an offer, V.152's a=maxmptime)
def check_red(body, offer):
    _, fmts, maps = audio_of(body)
    if str(RED_PT) not in fmts or \
            maps.get(str(RED_PT), "").lower() != "red/8000":
        fail("no red/8000 in format %d: %r" % (RED_PT, body))
    f = "a=fmtp:%d %s" % (RED_PT, "/".join(["97"] * (LEVEL + 1)))
    if f not in body:
        fail("no %s: %r" % (f, body))
    m = re.search(r"a=maxmptime:([^\r]*)", body)
    if offer and (not m or len(m.group(1).split()) != len(fmts) or
                  m.group(1).split()[0] != "20"):
        fail("no a=maxmptime of a time for each format: %r" % body)

# --red: our BYE (request uri ruri, From and To as the dialog has them,
# Call-ID, CSeq number), and the line of dmodemd's log at the call's end
# that has the frames had from our redundancy (some must be)
def bye_and_check(ruri, frm, to, call_id, cseq, far):
    log.flush()
    start = os.path.getsize(log.name)
    via = "Via: SIP/2.0/UDP 127.0.0.1:%d;branch=z9hG4bKbye%d;rport" % (
        SIP_PORT, random.randrange(10**9))
    sip_send("BYE %s SIP/2.0\r\n%s\r\nMax-Forwards: 70\r\nFrom: %s\r\n"
             "To: %s\r\nCall-ID: %s\r\nCSeq: %d BYE\r\n"
             "Content-Length: 0\r\n\r\n" % (ruri, via, frm, to, call_id, cseq),
             ("127.0.0.1", DM_PORT))
    pat = re.compile(rb"audio: \d+ ms lost \(played as silence\), (\d+) packets "
                     rb"recovered from redundancy, (\d+) sent with it")
    end = time.time() + 5
    while time.time() < end:
        sip_recv(0.2)
        log.flush()
        with open(log.name, "rb") as f:
            f.seek(start)
            m = pat.search(f.read())
        if m:
            break
    else:
        fail("no line of the audio's redundancy in dmodemd's log")
    if int(m.group(1)) == 0 or int(m.group(2)) == 0:
        fail("redundancy: %s" % m.group(0).decode())
    if far.missing:
        fail("%d frames of dmodemd's not had from its redundancy" % far.missing)
    return m.group(0).decode()

# --ptime10: none of dmodemd's packets longer than ours (N octets)
def check_ptime(far):
    if far.longest > N:
        fail("a packet of %d octets to a far end of %d ms" % (far.longest, PTIME))

# out: dmodemd dials with +MS=CLEAR
def outgoing():
    p, fd = start_dmodemd(False)
    dte = Dte(fd)
    try:
        dte.send(b"ATE0\\N0X3+B2=7;+MS=CLEAR\r")
        if not dte.expect(rb"OK", 3):
            fail("no OK: %r" % dte.buf)
        dte.send(b"ATD1234\r")
        while True:
            req = sip_recv(5)
            if not req:
                fail("no INVITE")
            if req[0].startswith("INVITE"):
                break
        first, hdrs, body, a, head = req
        _, fmts, maps = audio_of(body)
        names = [maps.get(f, {"0": "PCMU/8000", "8": "PCMA/8000"}.get(f, "")).upper()
                 for f in fmts]
        if names[:3] != ["CLEARMODE/8000", "PCMA/8000", "PCMU/8000"]:
            fail("the offer's formats: %r" % names)
        if RED:
            check_red(body, True)
        for pt in ("0", "8"):
            if not re.search(r"a=gpmd:%s vbd=yes" % pt, body):
                fail("no a=gpmd:%s vbd=yes: %r" % (pt, body))
        theirs = their_key(body, 1)
        dm_rtp, _, _ = audio_of(body)
        reply(req, 100, "Trying", a)
        if RED:
            reply(req, 200, "OK", a, sdp("%s %d" % (fmts[0], RED_PT),
                                         [fmts[0] + " CLEARMODE/8000",
                                          "%d red/8000" % RED_PT],
                                         fmtps=["%d 97/97/97" % RED_PT]))
        else:
            reply(req, 200, "OK", a, sdp(fmts[0], [fmts[0] + " CLEARMODE/8000"],
                                         ptime=PTIME))
        while True:
            r = sip_recv(5)
            if not r:
                fail("no ACK")
            if r[0].startswith("ACK"):
                break
        far = ClearEnd(rtp, dm_rtp, int(fmts[0]),
                       OUR_KEY if SRTP else None, theirs,
                       RED_PT if RED else None)
        far.collide = not SRTP
        data_both_ways(dte, far)
        # (RFC 3550 8.2: dmodemd took a new SSRC when ours became its)
        if far.collide and len(far.dm_ssrcs) != 2:
            fail("dmodemd's SSRCs after ours became its own: %r" %
                 ["%08x" % s for s in far.dm_ssrcs])
        check_ptime(far)
        check_rtcp(dm_rtp, theirs)
        red = ""
        if RED:
            contact = re.search(r"<([^>]+)>", hdrs["contact"]).group(1)
            red = "; " + bye_and_check(
                contact, hdrs["to"] + ";tag=far1", hdrs["from"],
                hdrs["call-id"], 1, far)
        far.stop = True
        print("out: CONNECT 64000 in CLEARMODE%s, data both ways, RTCP%s%s" % (
            " over SRTP" if SRTP else
            " over a lossy trunk with redundancy" if RED else
            " in packets of 10 ms" if PTIME10 else "", red,
            ", a new SSRC after a collision" if far.collide else ""),
            flush=True)
    finally:
        p.kill()
        p.wait()
        os.close(fd)

# RFC 3261 8.2.2.3 and 8.2.3: an INVITE that requires an extension gets
# 420 with Unsupported, one with a body that is not SDP 415 with Accept
def refusals():
    dm = ("127.0.0.1", DM_PORT)
    for extra, body, code, want in (
            ("Require: foo, bar\r\nContent-Type: application/sdp\r\n",
             "", 420, "unsupported"),
            ("Content-Type: text/plain\r\n", "hello", 415, "accept")):
        call_id = "refuse%d@127.0.0.1" % random.randrange(10**9)
        via = "Via: SIP/2.0/UDP 127.0.0.1:%d;branch=z9hG4bK%d;rport" % (
            SIP_PORT, random.randrange(10**9))
        sip_send("INVITE sip:dm@127.0.0.1:%d SIP/2.0\r\n%s\r\n"
                 "Max-Forwards: 70\r\nFrom: <sip:far@127.0.0.1:%d>;tag=r1\r\n"
                 "To: <sip:dm@127.0.0.1:%d>\r\nCall-ID: %s\r\n"
                 "CSeq: 1 INVITE\r\nContact: <sip:far@127.0.0.1:%d>\r\n%s"
                 "Content-Length: %d\r\n\r\n%s" % (
                     DM_PORT, via, SIP_PORT, DM_PORT, call_id, SIP_PORT,
                     extra, len(body), body), dm)
        end = time.time() + 5
        while time.time() < end:
            r = sip_recv(1)
            if r and r[1].get("call-id") == call_id and \
                    not r[0].startswith("SIP/2.0 1"):
                break
        else:
            fail("no answer to an INVITE that must get %d" % code)
        if not r[0].startswith("SIP/2.0 %d" % code) or want not in r[1]:
            fail("not %d with %s: %r" % (code, want, r[0]))
        if code == 420 and r[1]["unsupported"].replace(" ", "") != "foo,bar":
            fail("Unsupported: %r" % r[1]["unsupported"])
        sip_send("ACK sip:dm@127.0.0.1:%d SIP/2.0\r\n%s\r\nMax-Forwards: 70\r\n"
                 "From: <sip:far@127.0.0.1:%d>;tag=r1\r\nTo: %s\r\n"
                 "Call-ID: %s\r\nCSeq: 1 ACK\r\nContent-Length: 0\r\n\r\n" % (
                     DM_PORT, via, SIP_PORT, r[1]["to"], call_id), dm)

# in: dmodemd -L answers our CLEARMODE call
def incoming():
    p, fd = start_dmodemd(True)
    dte = Dte(fd)
    try:
        # its REGISTER: 200 OK
        req = sip_recv(5)
        if not req or not req[0].startswith("REGISTER"):
            fail("no REGISTER: %r" % (req,))
        reply(req, 200, "OK", req[3])
        if not (SRTP or RED or PTIME10):
            refusals()
        dte.send(b"ATE0\\N0S0=1+B2=7\r")
        if not dte.expect(rb"OK", 3):
            fail("no OK: %r" % dte.buf)
        dm = ("127.0.0.1", DM_PORT)
        call_id = "clear%d@127.0.0.1" % random.randrange(10**9)
        if RED:
            body = sdp("97 8 0 %d" % RED_PT,
                       ["97 CLEARMODE/8000", "8 PCMA/8000", "0 PCMU/8000",
                        "%d red/8000" % RED_PT],
                       fmtps=["%d 97/97/97/97" % RED_PT])
        else:
            body = sdp("97 8 0", ["97 CLEARMODE/8000", "8 PCMA/8000", "0 PCMU/8000"],
                       maxmptime="10 10 10" if PTIME10 else None, tag=3, bad=True)
        via = "Via: SIP/2.0/UDP 127.0.0.1:%d;branch=z9hG4bK%d;rport" % (
            SIP_PORT, random.randrange(10**9))
        frm = "<sip:far@127.0.0.1:%d>;tag=far2" % SIP_PORT
        to = "<sip:dm@127.0.0.1:%d>" % DM_PORT
        sip_send("INVITE sip:dm@127.0.0.1:%d SIP/2.0\r\n%s\r\nMax-Forwards: 70\r\n"
                 "From: %s\r\nTo: %s\r\nCall-ID: %s\r\nCSeq: 1 INVITE\r\n"
                 "Contact: <sip:far@127.0.0.1:%d>\r\nContent-Type: application/sdp\r\n"
                 "Content-Length: %d\r\n\r\n%s" % (DM_PORT, via, frm, to, call_id,
                                                  SIP_PORT, len(body), body), dm)
        ok = None
        end = time.time() + 15
        while time.time() < end:
            r = sip_recv(1)
            if r and r[0].startswith("SIP/2.0 200"):
                ok = r
                break
        if not ok:
            fail("no 200 OK")
        dm_rtp, fmts, maps = audio_of(ok[2])
        if fmts[0] != "97" or maps.get("97", "").upper() != "CLEARMODE/8000":
            fail("the answer is not CLEARMODE: %r" % ok[2])
        if any("telephone-event" in v for v in maps.values()):
            fail("telephone-event on a clear channel: %r" % ok[2])
        if RED:
            check_red(ok[2], False)
        theirs = their_key(ok[2], 1 if RED else 3)
        to_tagged = ok[1]["to"]
        sip_send("ACK sip:dm@127.0.0.1:%d SIP/2.0\r\n%s\r\nMax-Forwards: 70\r\n"
                 "From: %s\r\nTo: %s\r\nCall-ID: %s\r\nCSeq: 1 ACK\r\n"
                 "Content-Length: 0\r\n\r\n" % (
                     DM_PORT, via.replace("branch=z9hG4bK", "branch=z9hG4bKa"),
                     frm, to_tagged, call_id), dm)
        far = ClearEnd(rtp, dm_rtp, 97, OUR_KEY if SRTP else None, theirs,
                       RED_PT if RED else None)
        data_both_ways(dte, far)
        check_ptime(far)
        check_rtcp(dm_rtp, theirs)
        red = ""
        if RED:
            red = "; " + bye_and_check(
                "sip:dm@127.0.0.1:%d" % DM_PORT, frm, to_tagged, call_id, 2, far)
        far.stop = True
        print("in: answered in CLEARMODE%s, CONNECT 64000, data both ways, RTCP%s" % (
            " over SRTP" if SRTP else
            " over a lossy trunk with redundancy" if RED else
            " in packets of 10 ms" if PTIME10 else "", red),
            flush=True)
    finally:
        p.kill()
        p.wait()
        os.close(fd)

outgoing()
incoming()
print("PASS", flush=True)
