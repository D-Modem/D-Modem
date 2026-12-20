#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
#
# codecs_test.py <dmodemd>: the codec list (SIP_CODECS) against this
# script as the far end: a SIP peer of its own on 127.0.0.1.
#
# Out: with no SIP_CODECS, the offer of dmodemd has PCMU and PCMA
# (both G.711 laws). With SIP_CODECS=pcmu, the offer has PCMU and no
# PCMA (no rtpmap, no V.152 a=gpmd, no redundancy for it). With
# SIP_CODECS=alaw, the offer has PCMA and no PCMU.
# In: dmodemd (-L, SIP_CODECS=ulaw) gets an offer of PCMA then PCMU,
# and answers in PCMU. An offer of PCMA only gets 488.
# A name that is not known (SIP_CODECS=amr-wb): dmodemd stops with an
# error.
#
# DMODEMD_DEBUG=<level>: dmodemd's -d (its log in $TMPDIR/codecs.log)
import math, os, random, re, shutil, socket, struct, subprocess, sys
import tempfile, threading, time, tty

dmodemd = sys.argv[1]
log = open(os.path.join(tempfile.gettempdir(), "codecs.log"), "wb")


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


def recv_register(t):
    """dmodemd's REGISTER (None after t s).  Other messages before it go:
    an ACK of the call that the dmodemd before this one made can arrive
    late on the same port."""
    end = time.time() + t
    while time.time() < end:
        r = sip_recv(max(end - time.time(), 0.01))
        if r and r[0].startswith("REGISTER"):
            return r
    return None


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


def start_dmodemd(listen, codecs):
    """dmodemd (-L if listen; SIP_CODECS=codecs if not None) and its
    pty."""
    env = dict(os.environ, SIP_LOGIN="dm:secret@127.0.0.1:%d" % SIP_PORT,
               SIP_PORT=str(DM_PORT))
    env.pop("SIP_SRTP", None)
    for k in ("SIP_L16", "SIP_CLEARMODE", "SIP_CODECS", "SIP_RED",
              "SIP_V152"):
        env.pop(k, None)
    if codecs is not None:
        env["SIP_CODECS"] = codecs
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




def offer_of(codecs):
    """The audio line of the offer of dmodemd when it dials with
    SIP_CODECS=codecs (None: not set): its formats, the rtpmaps and the
    SDP body."""
    p, fd = start_dmodemd(False, codecs)
    try:
        os.write(fd, b"ATE0X3\r")
        if not expect_ok(fd, 3):
            fail("no OK")
        os.write(fd, b"ATD1234\r")
        while True:
            req = sip_recv(5)
            if not req:
                fail("no INVITE (SIP_CODECS=%r)" % codecs)
            if req[0].startswith("INVITE"):
                break
        reply(req, 486, "Busy Here", req[3])
        _, fmts, maps = audio_of(req[2])
        return fmts, maps, req[2]
    finally:
        p.kill()
        p.wait()
        os.close(fd)


def audio_names(fmts, maps):
    """The names of the G.711, CLEARMODE and L16 formats of an offer, in
    its order."""
    static = {"0": "PCMU/8000", "8": "PCMA/8000"}
    names = [maps.get(f, static.get(f, "")).upper() for f in fmts]
    return [n for n in names
            if n in ("PCMU/8000", "PCMA/8000", "CLEARMODE/8000",
                     "L16/8000")]


def red_targets(body):
    """The formats that the offer's redundancy formats (red/8000) carry."""
    reds = [pt for pt, n in re.findall(r"a=rtpmap:(\d+) (\S+)", body)
            if n.lower() == "red/8000"]
    out = []
    for pt in reds:
        m = re.search(r"a=fmtp:%s (\d+)" % pt, body)
        if m:
            out.append(m.group(1))
    return out


def outgoing():
    """The offers of dmodemd with no codec list, PCMU only and PCMA
    only."""
    fmts, maps, body = offer_of(None)
    names = audio_names(fmts, maps)
    if names[:2] != ["PCMU/8000", "PCMA/8000"]:
        fail("default offer: %r" % names)
    fmts, maps, body = offer_of("pcmu")
    names = audio_names(fmts, maps)
    if names != ["PCMU/8000"]:
        fail("SIP_CODECS=pcmu offer: %r" % names)
    if "PCMA" in body.upper() or "a=gpmd:8" in body:
        fail("SIP_CODECS=pcmu offer has PCMA: %r" % body)
    if any(t != "0" for t in red_targets(body)):
        fail("SIP_CODECS=pcmu redundancy: %r" % red_targets(body))
    fmts, maps, body = offer_of("alaw")
    names = audio_names(fmts, maps)
    if names != ["PCMA/8000"] or "PCMU" in body.upper():
        fail("SIP_CODECS=alaw offer: %r" % names)
    print("out: both laws by default; pcmu and alaw alone", flush=True)


def call_in(p, fd, fmts, rtpmaps, n):
    """Our INVITE (call n) to dmodemd with an audio line of fmts: the
    final response."""
    dm = ("127.0.0.1", DM_PORT)
    call_id = "codecs%d-%d@127.0.0.1" % (n, random.randrange(10**9))
    body = sdp(fmts, rtpmaps)
    via = "Via: SIP/2.0/UDP 127.0.0.1:%d;branch=z9hG4bK%d;rport" % (
        SIP_PORT, random.randrange(10**9))
    frm = "<sip:far@127.0.0.1:%d>;tag=far%d" % (SIP_PORT, n)
    to = "<sip:dm@127.0.0.1:%d>" % DM_PORT
    sip_send("INVITE sip:dm@127.0.0.1:%d SIP/2.0\r\n%s\r\n"
             "Max-Forwards: 70\r\nFrom: %s\r\nTo: %s\r\nCall-ID: %s\r\n"
             "CSeq: 1 INVITE\r\nContact: <sip:far@127.0.0.1:%d>\r\n"
             "Content-Type: application/sdp\r\nContent-Length: %d\r\n"
             "\r\n%s" % (DM_PORT, via, frm, to, call_id, SIP_PORT,
                         len(body), body), dm)
    end = time.time() + 15
    while time.time() < end:
        r = sip_recv(1)
        if r and re.match(r"SIP/2.0 [2-6]\d\d", r[0]) and \
                r[1].get("call-id") == call_id:
            return r
    fail("no final response to call %d" % n)


def incoming():
    """dmodemd (SIP_CODECS=ulaw) takes PCMU from an offer of PCMA then
    PCMU, and refuses an offer of PCMA only with 488."""
    p, fd = start_dmodemd(True, "ulaw")
    try:
        req = recv_register(5)
        if not req:
            fail("no REGISTER")
        reply(req, 200, "OK", req[3])
        os.write(fd, b"ATE0S0=0\r")
        if not expect_ok(fd, 3):
            fail("no OK")
        r = call_in(p, fd, "8", ["8 PCMA/8000"], 1)
        if not r[0].startswith("SIP/2.0 488"):
            fail("PCMA only: %r, not 488" % r[0])
        os.write(fd, b"ATS0=1\r")
        if not expect_ok(fd, 3):
            fail("no OK")
        r = call_in(p, fd, "8 0", ["8 PCMA/8000", "0 PCMU/8000"], 2)
        if not r[0].startswith("SIP/2.0 200"):
            fail("PCMA then PCMU: %r, not 200" % r[0])
        _, fmts, maps = audio_of(r[2])
        if fmts[0] != "0" or "PCMA" in r[2].upper():
            fail("the answer is not PCMU: %r" % r[2])
        print("in: PCMU taken, PCMA alone refused (488)", flush=True)
    finally:
        p.kill()
        p.wait()
        os.close(fd)


def bad_name():
    """SIP_CODECS=amr-wb: dmodemd stops with an error that names it."""
    env = dict(os.environ, SIP_LOGIN="dm:secret@127.0.0.1:%d" % SIP_PORT,
               SIP_PORT=str(DM_PORT), SIP_CODECS="pcmu,amr-wb")
    r = subprocess.run([dmodemd, "-d1"], env=env, capture_output=True,
                       timeout=10, preexec_fn=as_nobody)
    out = (r.stdout + r.stderr).decode(errors="replace")
    if r.returncode == 0 or "amr-wb" not in out:
        fail("SIP_CODECS=pcmu,amr-wb: exit %d, %r" % (r.returncode, out))
    print("bad name: refused", flush=True)


outgoing()
incoming()
bad_name()
print("PASS", flush=True)
