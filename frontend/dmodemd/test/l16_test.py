#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
#
# l16_test.py <dmodemd>: 16-bit linear samples over SIP (L16/8000, RFC
# 3551), where V.ARC sends the samples as the data (V.ARC/L16), against
# this script as the far end: a SIP peer of its own on 127.0.0.1 and the
# call's RTP.
#
# Out: dmodemd (SIP_L16=yes, AT+MS=VARC) dials; its offer must have
# L16/8000 first, then PCMU and PCMA; we answer in L16; each of
# dmodemd's packets must be 320 octets (160 samples, 20 ms).
# In: dmodemd (-L, SIP_L16 unset) registers with us; we call it with
# L16/8000 first in the offer; it answers (S0=1) in L16, and its answer
# tone arrives as 2100 Hz in samples with the most significant octet
# first (RFC 3551).
#
# DMODEMD_DEBUG=<level>: dmodemd's -d (its log in $TMPDIR/l16.log)
import math, os, random, re, shutil, socket, struct, subprocess, sys
import tempfile, threading, time, tty

dmodemd = sys.argv[1]
L16 = 107
log = open(os.path.join(tempfile.gettempdir(), "l16.log"), "wb")


def fail(why):
    """Say why the test failed, with the end of the log, and stop."""
    print("FAIL:", why, flush=True)
    log.flush()
    with open(log.name, "rb") as f:
        sys.stdout.write(f.read()[-6000:].decode("latin-1"))
    sys.stdout.flush()
    sys.exit(1)


def free_pair():
    """Our SIP socket on a port whose next port (dmodemd's) is free."""
    for _ in range(50):
        port = 16100 + random.randrange(500) * 2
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
    fail("no free pair of UDP ports in 16100-17100")


sip, SIP_PORT = free_pair()
DM_PORT = SIP_PORT + 1
rtp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
rtp.bind(("127.0.0.1", 0))
RTP_PORT = rtp.getsockname()[1]


def sip_recv(t):
    """A SIP message from dmodemd (None after t s): its first line, its
    headers (lower case names, first of each), its body, its address and
    its head."""
    sip.settimeout(t)
    try:
        d, a = sip.recvfrom(65535)
    except socket.timeout:
        return None
    head, _, body = d.decode(errors="replace").partition("\r\n\r\n")
    lines = head.split("\r\n")
    hdrs = {}
    for ln in lines[1:]:
        n, _, v = ln.partition(":")
        hdrs.setdefault(n.strip().lower(), v.strip())
    log.write(b"<<< " + d + b"\n")
    log.flush()
    return lines[0], hdrs, body, a, head


def sip_send(msg, a):
    """Send the SIP message msg to a."""
    log.write(b">>> " + msg.encode() + b"\n")
    log.flush()
    sip.sendto(msg.encode(), a)


def vias(head):
    """All the Via lines of a request."""
    return [ln for ln in head.split("\r\n")[1:]
            if re.match(r"(?i)via\s*:", ln)]


def reply(req, code, text, a, body=""):
    """A response to request req with code, To tagged, and a body."""
    _, hdrs, _, _, head = req
    to = hdrs["to"] + ("" if "tag=" in hdrs["to"] or code == 100
                       else ";tag=far1")
    m = "SIP/2.0 %d %s\r\n" % (code, text) + "\r\n".join(vias(head)) + \
        "\r\nFrom: %s\r\nTo: %s\r\nCall-ID: %s\r\nCSeq: %s\r\n" % (
            hdrs["from"], to, hdrs["call-id"], hdrs["cseq"]) + \
        "Contact: <sip:far@127.0.0.1:%d>\r\n" % SIP_PORT
    if body:
        m += "Content-Type: application/sdp\r\n"
    m += "Content-Length: %d\r\n\r\n%s" % (len(body), body)
    sip_send(m, a)


def sdp(fmts, rtpmaps):
    """Our SDP body: an audio line of fmts with the rtpmaps."""
    return ("v=0\r\no=far 1 1 IN IP4 127.0.0.1\r\ns=far\r\n"
            "c=IN IP4 127.0.0.1\r\nt=0 0\r\nm=audio %d RTP/AVP %s\r\n" % (
                RTP_PORT, fmts) +
            "".join("a=rtpmap:%s\r\n" % r for r in rtpmaps) +
            "a=ptime:20\r\n")


def audio_of(body):
    """The audio line of an SDP body: its address and port, its formats
    and the rtpmaps."""
    m = re.search(r"m=audio (\d+) RTP/S?AVP ([\d ]+)", body)
    c = re.search(r"c=IN IP4 (\S+)", body)
    return (c.group(1), int(m.group(1))), m.group(2).split(), \
        dict(re.findall(r"a=rtpmap:(\d+) (\S+)", body))


def as_nobody():
    """Run as nobody when root (as clearmode_test.py does)."""
    if os.geteuid() == 0:
        os.setgroups([])
        os.setgid(65534)
        os.setuid(65534)


def start_dmodemd(listen, l16):
    """dmodemd (-L if listen; SIP_L16=yes if l16) and its pty."""
    env = dict(os.environ, SIP_LOGIN="dm:secret@127.0.0.1:%d" % SIP_PORT,
               SIP_PORT=str(DM_PORT))
    env.pop("SIP_SRTP", None)
    env.pop("SIP_L16", None)
    if l16:
        env["SIP_L16"] = "yes"
    pre = ["stdbuf", "-oL", "-eL"] if shutil.which("stdbuf") else []
    p = subprocess.Popen(pre + [dmodemd,
                                "-d" + os.environ.get("DMODEMD_DEBUG", "1")] +
                         (["-L"] if listen else []),
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         env=env, preexec_fn=as_nobody)
    pty = None
    t0 = time.time()
    while time.time() - t0 < 10:
        ln = p.stdout.readline()
        log.write(ln)
        log.flush()
        m = re.search(rb"TTY is `(\S+)'", ln)
        if m:
            pty = m.group(1).decode()
            break
    if not pty:
        p.kill()
        fail("dmodemd gave no pty")

    def drain():
        """Copy dmodemd's output to the log."""
        for ln in p.stdout:
            log.write(ln)
            log.flush()
    threading.Thread(target=drain, daemon=True).start()
    fd = os.open(pty, os.O_RDWR | os.O_NOCTTY)
    tty.setraw(fd)
    os.set_blocking(fd, False)
    return p, fd


def expect_ok(fd, t):
    """True if dmodemd's DTE side says OK within t s."""
    buf, end = b"", time.time() + t
    while time.time() < end:
        try:
            buf += os.read(fd, 4096)
        except BlockingIOError:
            time.sleep(0.02)
        if b"OK" in buf:
            return True
    return False


def rtp_packets(peer, pt, seconds):
    """dmodemd's RTP packets for seconds, while we send it packets of
    160 silent L16 samples in format pt: their payloads."""
    got, seq, ts = [], 0, 0
    rtp.settimeout(0.02)
    end = time.time() + seconds
    while time.time() < end:
        rtp.sendto(struct.pack("!BBHII", 0x80, pt, seq, ts, 0x1234) +
                   b"\0" * 320, peer)
        seq, ts = (seq + 1) & 0xFFFF, ts + 160
        try:
            d, _ = rtp.recvfrom(2048)
            got.append((d[1] & 0x7F, d[12:]))
        except socket.timeout:
            pass
    return got


def outgoing():
    """dmodemd dials with SIP_L16=yes: L16 first in its offer, and
    packets of 320 octets once we answer in L16."""
    p, fd = start_dmodemd(False, True)
    try:
        os.write(fd, b"ATE0X3+MS=VARC\r")
        if not expect_ok(fd, 3):
            fail("no OK")
        os.write(fd, b"ATD1234\r")
        while True:
            req = sip_recv(5)
            if not req:
                fail("no INVITE")
            if req[0].startswith("INVITE"):
                break
        _, hdrs, body, a, _ = req
        dm_rtp, fmts, maps = audio_of(body)
        names = [maps.get(f, {"0": "PCMU/8000", "8": "PCMA/8000"}.get(f, ""))
                 .upper() for f in fmts]
        if names[:3] != ["L16/8000", "PCMU/8000", "PCMA/8000"]:
            fail("the offer's formats: %r" % names)
        reply(req, 100, "Trying", a)
        reply(req, 200, "OK", a, sdp(fmts[0], [fmts[0] + " L16/8000"]))
        while True:
            r = sip_recv(5)
            if not r:
                fail("no ACK")
            if r[0].startswith("ACK"):
                break
        got = rtp_packets(dm_rtp, int(fmts[0]), 2)
        if len(got) < 20:
            fail("%d RTP packets from dmodemd" % len(got))
        bad = [(pt, len(d)) for pt, d in got
               if pt != int(fmts[0]) or len(d) != 320]
        if bad:
            fail("packets not 320 octets of L16: %r" % bad[:5])
        print("out: L16 offered first, %d packets of 320 octets" % len(got),
              flush=True)
    finally:
        p.kill()
        p.wait()
        os.close(fd)


def incoming():
    """dmodemd answers our offer of L16 first in L16, and its answer
    tone is 2100 Hz in samples with the most significant octet first."""
    p, fd = start_dmodemd(True, False)
    try:
        req = sip_recv(5)
        if not req or not req[0].startswith("REGISTER"):
            fail("no REGISTER: %r" % (req,))
        reply(req, 200, "OK", req[3])
        os.write(fd, b"ATE0S0=1\r")
        if not expect_ok(fd, 3):
            fail("no OK")
        dm = ("127.0.0.1", DM_PORT)
        call_id = "l16%d@127.0.0.1" % random.randrange(10**9)
        body = sdp("%d 0 8" % L16,
                   ["%d L16/8000" % L16, "0 PCMU/8000", "8 PCMA/8000"])
        via = "Via: SIP/2.0/UDP 127.0.0.1:%d;branch=z9hG4bK%d;rport" % (
            SIP_PORT, random.randrange(10**9))
        frm = "<sip:far@127.0.0.1:%d>;tag=far2" % SIP_PORT
        to = "<sip:dm@127.0.0.1:%d>" % DM_PORT
        sip_send("INVITE sip:dm@127.0.0.1:%d SIP/2.0\r\n%s\r\n"
                 "Max-Forwards: 70\r\nFrom: %s\r\nTo: %s\r\nCall-ID: %s\r\n"
                 "CSeq: 1 INVITE\r\nContact: <sip:far@127.0.0.1:%d>\r\n"
                 "Content-Type: application/sdp\r\nContent-Length: %d\r\n"
                 "\r\n%s" % (DM_PORT, via, frm, to, call_id, SIP_PORT,
                             len(body), body), dm)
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
        if fmts[0] != str(L16) or maps.get(fmts[0], "").upper() != "L16/8000":
            fail("the answer is not L16: %r" % ok[2])
        sip_send("ACK sip:dm@127.0.0.1:%d SIP/2.0\r\n%s\r\nMax-Forwards: 70\r\n"
                 "From: %s\r\nTo: %s\r\nCall-ID: %s\r\nCSeq: 1 ACK\r\n"
                 "Content-Length: 0\r\n\r\n" % (
                     DM_PORT, via.replace("branch=z9hG4bK", "branch=z9hG4bKa"),
                     frm, ok[1]["to"], call_id), dm)
        got = rtp_packets(dm_rtp, L16, 3)
        tone = b"".join(d for pt, d in got if pt == L16 and len(d) == 320)
        x = struct.unpack("!%dh" % (len(tone) // 2), tone)
        loud = [v for v in x if abs(v) > 500]
        if len(loud) < 4000:
            fail("no answer tone: %d loud samples of %d" % (len(loud), len(x)))
        # 2100 Hz: 4200 zero crossings a second, in the loud part
        start = x.index(loud[0])
        part = x[start:start + 4000]
        cross = sum(1 for i in range(1, len(part))
                    if (part[i - 1] < 0) != (part[i] < 0))
        hz = cross * 8000 / (2 * len(part))
        if not 1900 < hz < 2300:
            fail("the answer tone is at %.0f Hz (octet order?)" % hz)
        print("in: answered in L16, its answer tone at %.0f Hz" % hz,
              flush=True)
    finally:
        p.kill()
        p.wait()
        os.close(fd)


outgoing()
incoming()
print("PASS", flush=True)
