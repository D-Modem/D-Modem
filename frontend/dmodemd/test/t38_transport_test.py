#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
#
# t38_transport_test.py <dmodemd>: dmodemd's T.38 over TCP (TPKT, RFC
# 1006) and over RTP (RFC 4612's t38/8000), against this script as the
# far end: a SIP peer of its own on 127.0.0.1, and the far end's T.38.
#
# Each case: dmodemd (-L, AT+FCLASS=1, fax class 1) registers with us; we
# call it with G.711 audio; its DTE (this script, on its pty) answers
# (ATA).  Then the call goes over to T.38:
#   tcp-in:  we ask (a re-INVITE, m=image <port> TCP t38, a=setup:actpass,
#            T38FaxVersion 3, localTCF); dmodemd must answer m=image 9
#            TCP t38 with a=setup:active and localTCF, and connect to us.
#   rtp-in:  we ask with m=image <port> RTP/AVP 98 and a=rtpmap:98
#            t38/8000; dmodemd must answer RTP/AVP 98 with t38/8000 and
#            our transferredTCF.
#   tcp-out: dmodemd (SIP_T38=tcp) asks, a second after it answered: its
#            offer must be m=image <port> TCP t38, a=setup:actpass,
#            T38FaxVersion 3, localTCF (T.38 clause 8: TCP's TCF is
#            local); we answer a=setup:active and connect to it.
#   rtp-out: dmodemd (SIP_T38=rtp) asks: m=image <port> RTP/AVP 96,
#            a=rtpmap:96 t38/8000, transferredTCF; we answer with the
#            same.
#   tcp-v0:  we ask for TCP of T38FaxVersion 0, which has no TPKT:
#            dmodemd must refuse it (488).
#   udptl-local: we ask for UDPTL with localTCF: dmodemd must answer
#            localTCF (Annex D: the answer has the offer's
#            T38FaxRateManagement).
# On T.38 the fax goes both ways: the DTE's DIS frame (its answer's
# CONNECT, a frame, DLE ETX) must come to us in IFP packets (a
# v21-preamble indicator, then the frame's octets in hdlc-data) in TPKT
# or in RTP of dmodemd's payload type; and a frame of ours (a
# v21-preamble, hdlc-data, hdlc-fcs-OK-sig-end) to the DTE's AT+FRH=3
# (CONNECT, the frame, DLE ETX).
#
# CASES="tcp-in rtp-out" runs only those.  DMODEMD_DEBUG=<level>:
# dmodemd's -d (its log in $TMPDIR/t38_transport.log)
import os, random, re, shutil, socket, struct, subprocess, sys, tempfile
import threading, time, tty

dmodemd = sys.argv[1]
log = open(os.path.join(tempfile.gettempdir(), "t38_transport.log"), "wb")

# the test failed (why): the end of the log, exit 1
def fail(why):
    print("FAIL:", why, flush=True)
    log.flush()
    try:
        with open(log.name, "rb") as f:
            sys.stdout.write(f.read()[-8000:].decode(errors="replace"))
    except OSError:
        pass
    sys.exit(1)

# a UDP socket on a port whose next port is free too (dmodemd's SIP)
def free_pair():
    for _ in range(50):
        port = 17100 + random.randrange(500) * 2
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
    fail("no free pair of UDP ports in 17100-18100")

sip, SIP_PORT = free_pair()
DM_PORT = SIP_PORT + 1
DM = ("127.0.0.1", DM_PORT)
rtp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
rtp.bind(("127.0.0.1", 0))
RTP_PORT = rtp.getsockname()[1]

# a SIP message from dmodemd (None after t s): its first line, its
# headers (lower case names, first of each), its body, where it came
# from, its head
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

# msg to a
def sip_send(msg, a):
    log.write(b">>> " + msg.encode() + b"\n"); log.flush()
    sip.sendto(msg.encode(), a)

# all the Via lines of a request
def vias(head):
    return [l for l in head.split("\r\n")[1:] if re.match(r"(?i)via\s*:", l)]

# a response to req with code, its To tagged, a body
def reply(req, code, text, a, body=""):
    first, hdrs, _, _, head = req
    to = hdrs["to"] + ("" if "tag=" in hdrs["to"] or code == 100 else ";tag=far1")
    m = "SIP/2.0 %d %s\r\n" % (code, text) + "\r\n".join(vias(head)) + "\r\n" + \
        "From: %s\r\nTo: %s\r\nCall-ID: %s\r\nCSeq: %s\r\n" % (
            hdrs["from"], to, hdrs["call-id"], hdrs["cseq"]) + \
        "Contact: <sip:far@127.0.0.1:%d>\r\n" % SIP_PORT
    if body:
        m += "Content-Type: application/sdp\r\n"
    m += "Content-Length: %d\r\n\r\n%s" % (len(body), body)
    sip_send(m, a)

# an SDP body of ours (version ver) with media lines media
def sdp(media, ver=1):
    return ("v=0\r\no=far 1 %d IN IP4 127.0.0.1\r\ns=far\r\n"
            "c=IN IP4 127.0.0.1\r\nt=0 0\r\n" % ver) + media

AUDIO = "m=audio %d RTP/AVP 0\r\na=rtpmap:0 PCMU/8000\r\na=ptime:20\r\n" % RTP_PORT
T38_ATTRS = ("a=T38FaxVersion:3\r\na=T38MaxBitRate:14400\r\n"
             "a=T38FaxRateManagement:transferredTCF\r\n"
             "a=T38FaxMaxDatagram:400\r\n")
T38_LOCAL = T38_ATTRS.replace("transferredTCF", "localTCF")

# the T38FaxRateManagement of attributes attrs is value (else the test
# fails: how, what)
def rate_management(attrs, value, how):
    m = re.search(r"a=T38FaxRateManagement:(\S+)", attrs)
    if not m or m.group(1) != value:
        fail("%s: T38FaxRateManagement not %s: %r" % (how, value, attrs))

# a request in our dialog with dmodemd (method, CSeq number n), a body
def request(d, method, n, body=""):
    via = "Via: SIP/2.0/UDP 127.0.0.1:%d;branch=z9hG4bK%d;rport" % (
        SIP_PORT, random.randrange(10**9))
    m = ("%s %s SIP/2.0\r\n%s\r\nMax-Forwards: 70\r\nFrom: %s\r\nTo: %s\r\n"
         "Call-ID: %s\r\nCSeq: %d %s\r\nContact: <sip:far@127.0.0.1:%d>\r\n" % (
             method, d["ruri"], via, d["from"], d["to"], d["call_id"], n,
             method, SIP_PORT))
    if body:
        m += "Content-Type: application/sdp\r\n"
    m += "Content-Length: %d\r\n\r\n%s" % (len(body), body)
    sip_send(m, DM)

# the response to our request (method), its final one; None after t s
def final(method, t):
    end = time.time() + t
    while time.time() < end:
        r = sip_recv(end - time.time())
        if r and r[0].startswith("SIP/2.0") and \
           r[1].get("cseq", "").endswith(method) and \
           not r[0].startswith("SIP/2.0 1"):
            return r
    return None

# run as nobody when root (as clearmode_test.py)
def as_nobody():
    if os.geteuid() == 0:
        os.setgroups([])
        os.setgid(65534)
        os.setuid(65534)

# dmodemd -L with SIP_T38=t38, and its pty
def start_dmodemd(t38):
    env = dict(os.environ, SIP_LOGIN="dm:secret@127.0.0.1:%d" % SIP_PORT,
               SIP_PORT=str(DM_PORT), SIP_T38=t38)
    pre = ["stdbuf", "-oL", "-eL"] if shutil.which("stdbuf") else []
    p = subprocess.Popen(pre + [dmodemd, "-d" + os.environ.get("DMODEMD_DEBUG", "3"),
                                "-L"],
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

# the DTE: dmodemd's pty
class Dte:
    def __init__(self, fd):
        self.fd, self.buf = fd, b""
    def send(self, b):
        os.write(self.fd, b)
    # the first match of pat (None after t s)
    def expect(self, pat, t):
        end = time.time() + t
        while time.time() < end:
            m = re.search(pat, self.buf, re.S)
            if m:
                self.buf = self.buf[m.end():]
                return m
            try:
                self.buf += os.read(self.fd, 4096)
            except BlockingIOError:
                time.sleep(0.02)
        return None

# the octets with each one's bits in the other order (T.38's order of
# an HDLC frame against the DTE's)
def reverse(b):
    return bytes(int("{:08b}".format(x)[::-1], 2) for x in b)

# T.38's IFP packets (version 3): an indicator, V.21 data with fields
# (type, data or None)
def ifp_indicator(ind):
    return bytes([ind << 1])
def ifp_v21(fields):
    out = bytearray([0xc0, len(fields)])
    for t, d in fields:
        if d:
            out += bytes([0x80 | t << 3, (len(d) - 1) >> 8, (len(d) - 1) & 0xff]) + d
        else:
            out += bytes([t << 3])
    return bytes(out)
IND_V21_PREAMBLE = 3
HDLC_DATA, HDLC_FCS_OK_SIG_END = 0, 4

# the far end's T.38 on a transport: TCP (a connected socket: TPKT) or
# RTP (our socket, dmodemd's address, its payload type, ours)
class FarT38:
    def __init__(self, tcp=None, dm=None, pt_in=None, pt_out=None):
        self.tcp, self.dm, self.pt_in, self.pt_out = tcp, dm, pt_in, pt_out
        self.buf, self.seq, self.packets = b"", random.randrange(65536), []
    # an IFP packet of ours to dmodemd
    def send(self, ifp):
        if self.tcp:
            self.tcp.sendall(struct.pack(">BBH", 3, 0, len(ifp) + 4) + ifp)
        else:
            self.seq = (self.seq + 1) & 0xffff
            rtp.sendto(struct.pack(">BBHII", 0x80, self.pt_out, self.seq,
                                   self.seq * 160, 0x1234) + ifp, self.dm)
    # dmodemd's IFP packets for up to t s into self.packets; until one
    # for which until(packets) holds.  Each must be in TPKT, or RTP of
    # its payload type
    def receive(self, t, until):
        end = time.time() + t
        while time.time() < end:
            if until(self.packets):
                return True
            if self.tcp:
                self.tcp.settimeout(0.05)
                try:
                    d = self.tcp.recv(4096)
                except socket.timeout:
                    continue
                if not d:
                    fail("dmodemd closed the TCP connection")
                self.buf += d
                while len(self.buf) >= 4:
                    v, r, n = struct.unpack(">BBH", self.buf[:4])
                    if v != 3 or r != 0 or n < 5:
                        fail("not TPKT: %r" % self.buf[:8])
                    if len(self.buf) < n:
                        break
                    self.packets.append(self.buf[4:n])
                    self.buf = self.buf[n:]
            else:
                rtp.settimeout(0.05)
                try:
                    d, a = rtp.recvfrom(4096)
                except socket.timeout:
                    continue
                if len(d) < 12 or d[0] >> 6 != 2:
                    fail("not RTP: %r" % d[:12])
                if d[1] & 0x7f != self.pt_in:
                    # (its audio's last packets, before T.38)
                    continue
                if d[1] & 0x80:
                    fail("an RTP packet of T.38 with the marker bit")
                self.packets.append(d[12:])
        return until(self.packets)

# dmodemd's DIS frame, the DTE's, in its hdlc-data packets
DIS = bytes([0xff, 0x13, 0x80, 0x00, 0x46, 0x38])
# our frame to the DTE's AT+FRH=3 (a DCS)
DCS = bytes([0xff, 0x13, 0x83, 0x00, 0x46, 0x38])

# the octets of the hdlc-data fields of the data packets (version 3)
def hdlc_octets(packets):
    out = b""
    for p in packets:
        if len(p) < 2 or not p[0] & 0x40 or not p[0] & 0x80:
            continue
        at = 2
        for _ in range(p[1]):
            if at >= len(p):
                break
            f = p[at]
            at += 1 if f & 0x40 == 0 else 2
            if f & 0x80:
                n = (p[at] << 8 | p[at + 1]) + 1
                if (f >> 3) & 7 == HDLC_DATA and f & 0x40 == 0:
                    out += p[at + 2:at + 2 + n]
                at += 2 + n
    return out

# the frame of the DTE's in dmodemd's packets: the v21-preamble, then
# hdlc-data with its octets (in T.38's order)
def has_dis(packets):
    pre = any(p == ifp_indicator(IND_V21_PREAMBLE) for p in packets)
    return pre and reverse(DIS) in hdlc_octets(packets)

# the fax both ways on T.38 far: the DTE's frame to us, ours to the DTE
def fax_both_ways(dte, far, how):
    # (ATA's CONNECT: the modem sends V.21 flags, the DTE's frame now)
    if not dte.expect(rb"CONNECT\r\n", 15):
        fail("%s: no CONNECT to ATA: %r" % (how, dte.buf))
    dte.send(DIS.replace(b"\x10", b"\x10\x10") + b"\x10\x03")
    if not dte.expect(rb"OK", 10):
        fail("%s: no OK to the DTE's frame: %r" % (how, dte.buf))
    if not far.receive(10, has_dis):
        fail("%s: the DTE's frame did not come over T.38: %r" % (
            how, far.packets[:12]))
    dte.send(b"AT+FRH=3\r")
    time.sleep(0.3)
    far.send(ifp_indicator(IND_V21_PREAMBLE))
    time.sleep(0.3)
    far.send(ifp_v21([(HDLC_DATA, reverse(DCS)), (HDLC_FCS_OK_SIG_END, None)]))
    m = dte.expect(rb"CONNECT\r\n(.*?)\x10\x03", 10)
    if not m:
        fail("%s: our frame did not come to the DTE: %r" % (how, dte.buf))
    if not m.group(1).startswith(DCS):
        fail("%s: our frame came to the DTE as %r" % (how, m.group(1)))
    return len(far.packets)

# case name: a call to dmodemd (SIP_T38=t38) answered by its DTE, then
# on T.38 as go_t38(dialog, dte) has it (the far end's FarT38 and what
# it was)
def call(name, t38, go_t38):
    p, fd = start_dmodemd(t38)
    dte = Dte(fd)
    try:
        req = sip_recv(5)
        if not req or not req[0].startswith("REGISTER"):
            fail("no REGISTER: %r" % (req,))
        reply(req, 200, "OK", req[3])
        dte.send(b"ATE0+FCLASS=1\r")
        if not dte.expect(rb"OK", 3):
            fail("no OK: %r" % dte.buf)
        d = {"ruri": "sip:dm@127.0.0.1:%d" % DM_PORT,
             "from": "<sip:far@127.0.0.1:%d>;tag=far2" % SIP_PORT,
             "to": "<sip:dm@127.0.0.1:%d>" % DM_PORT,
             "call_id": "t38%d@127.0.0.1" % random.randrange(10**9)}
        request(d, "INVITE", 1, sdp(AUDIO))
        if not dte.expect(rb"RING", 5):
            fail("no RING: %r" % dte.buf)
        dte.send(b"ATA\r")
        ok = final("INVITE", 10)
        if not ok or not ok[0].startswith("SIP/2.0 200"):
            fail("no 200 OK: %r" % (ok,))
        d["to"] = ok[1]["to"]
        request(d, "ACK", 1)
        far, how = go_t38(d, dte)
        if not far:
            print("%s: %s" % (name, how), flush=True)
            return
        n = fax_both_ways(dte, far, how)
        print("%s: %s; the DTE's frame over it to us (%d packets), ours to "
              "the DTE" % (name, how, n), flush=True)
        request(d, "BYE", 3)
        final("BYE", 2)
    finally:
        p.kill()
        p.wait()
        os.close(fd)

# the image line of an SDP body: port, proto, formats, its attributes
def image_of(body):
    m = re.search(r"m=image (\d+) (\S+) ([^\r\n]+)", body)
    if not m:
        fail("no image line: %r" % body)
    attrs = body[m.end():].split("m=")[0]
    return int(m.group(1)), m.group(2), m.group(3).split(), attrs

# tcp-in: our TCP offer (actpass): dmodemd active, it connects
def tcp_in(d, dte):
    lsn = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    lsn.bind(("127.0.0.1", 0))
    lsn.listen(1)
    port = lsn.getsockname()[1]
    request(d, "INVITE", 2, sdp("m=image %d TCP t38\r\na=setup:actpass\r\n"
                                "a=connection:new\r\n" % port + T38_LOCAL, 2))
    ok = final("INVITE", 5)
    if not ok or not ok[0].startswith("SIP/2.0 200"):
        fail("tcp-in: our T.38 ask not taken: %r" % (ok,))
    dport, proto, _, attrs = image_of(ok[2])
    if proto != "TCP" or "a=setup:active" not in attrs:
        fail("tcp-in: the answer: %r" % ok[2])
    if dport != 9:
        fail("tcp-in: an active answer's port is %d, not 9" % dport)
    if not re.search(r"a=T38FaxVersion:3", attrs):
        fail("tcp-in: not version 3: %r" % attrs)
    rate_management(attrs, "localTCF", "tcp-in")
    request(d, "ACK", 2)
    lsn.settimeout(5)
    try:
        conn, _ = lsn.accept()
    except socket.timeout:
        fail("tcp-in: dmodemd did not connect")
    lsn.close()
    return FarT38(tcp=conn), "our TCP offer taken (a=setup:active, port 9), " \
        "dmodemd connected"

# rtp-in: our RTP offer (payload type 98)
def rtp_in(d, dte):
    request(d, "INVITE", 2, sdp("m=image %d RTP/AVP 98\r\na=rtpmap:98 t38/8000\r\n"
                                % RTP_PORT + T38_ATTRS, 2))
    ok = final("INVITE", 5)
    if not ok or not ok[0].startswith("SIP/2.0 200"):
        fail("rtp-in: our T.38 ask not taken: %r" % (ok,))
    dport, proto, fmts, attrs = image_of(ok[2])
    if proto != "RTP/AVP" or fmts != ["98"] or \
       not re.search(r"a=rtpmap:98 t38/8000", attrs, re.I):
        fail("rtp-in: the answer: %r" % ok[2])
    rate_management(attrs, "transferredTCF", "rtp-in")
    request(d, "ACK", 2)
    return FarT38(dm=("127.0.0.1", dport), pt_in=98, pt_out=98), \
        "our RTP offer taken (payload type 98)"

# dmodemd's T.38 ask (a re-INVITE), its image line checked by check
def their_ask(check):
    end = time.time() + 8
    while time.time() < end:
        r = sip_recv(end - time.time())
        if r and r[0].startswith("INVITE"):
            check(*image_of(r[2]))
            return r
    fail("dmodemd did not ask for T.38")

# tcp-out: dmodemd's TCP offer (actpass): we answer active, connect
def tcp_out(d, dte):
    def check(port, proto, fmts, attrs):
        if proto != "TCP" or "a=setup:actpass" not in attrs or \
           not re.search(r"a=T38FaxVersion:3", attrs) or port <= 9:
            fail("tcp-out: dmodemd's offer: %r" % attrs)
        rate_management(attrs, "localTCF", "tcp-out")
    r = their_ask(check)
    port = image_of(r[2])[0]
    reply(r, 200, "OK", r[3], sdp("m=image 9 TCP t38\r\na=setup:active\r\n"
                                  "a=connection:new\r\n" + T38_LOCAL, 2))
    conn = socket.create_connection(("127.0.0.1", port), 5)
    return FarT38(tcp=conn), "dmodemd's TCP offer (a=setup:actpass), we " \
        "connected to it"

# rtp-out: dmodemd's RTP offer (payload type 96)
def rtp_out(d, dte):
    def check(port, proto, fmts, attrs):
        if proto != "RTP/AVP" or fmts != ["96"] or \
           not re.search(r"a=rtpmap:96 t38/8000", attrs, re.I):
            fail("rtp-out: dmodemd's offer: %r" % attrs)
        rate_management(attrs, "transferredTCF", "rtp-out")
    r = their_ask(check)
    port = image_of(r[2])[0]
    reply(r, 200, "OK", r[3], sdp("m=image %d RTP/AVP 96\r\n"
                                  "a=rtpmap:96 t38/8000\r\n" % RTP_PORT +
                                  T38_ATTRS, 2))
    return FarT38(dm=("127.0.0.1", port), pt_in=96, pt_out=96), \
        "dmodemd's RTP offer (payload type 96)"

# tcp-v0: our TCP offer of T38FaxVersion 0 (no TPKT before version 1):
# refused (488), the call stays on its audio
def tcp_v0(d, dte):
    request(d, "INVITE", 2, sdp("m=image 5000 TCP t38\r\na=setup:actpass\r\n"
                                + T38_ATTRS.replace("Version:3", "Version:0"), 2))
    r = final("INVITE", 5)
    if not r or not r[0].startswith("SIP/2.0 488"):
        fail("tcp-v0: TCP of version 0 not refused: %r" % (r,))
    request(d, "ACK", 2)
    return None, "TCP of version 0 refused (488)"

# udptl-local: our UDPTL offer with localTCF: taken, the answer's
# T38FaxRateManagement localTCF too
def udptl_local(d, dte):
    request(d, "INVITE", 2, sdp("m=image %d udptl t38\r\n" % RTP_PORT +
                                T38_LOCAL, 2))
    ok = final("INVITE", 5)
    if not ok or not ok[0].startswith("SIP/2.0 200"):
        fail("udptl-local: our T.38 ask not taken: %r" % (ok,))
    _, proto, _, attrs = image_of(ok[2])
    if proto.lower() != "udptl":
        fail("udptl-local: the answer: %r" % ok[2])
    rate_management(attrs, "localTCF", "udptl-local")
    request(d, "ACK", 2)
    return None, "our UDPTL offer with localTCF taken, localTCF answered"

ALL = {"tcp-in": ("yes", tcp_in), "rtp-in": ("yes", rtp_in),
       "tcp-out": ("tcp", tcp_out), "rtp-out": ("rtp", rtp_out),
       "tcp-v0": ("yes", tcp_v0), "udptl-local": ("yes", udptl_local)}
for name in os.environ.get("CASES", " ".join(ALL)).split():
    t38, fn = ALL[name]
    call(name, t38, fn)
print("PASS", flush=True)
