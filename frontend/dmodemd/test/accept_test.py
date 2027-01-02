#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
#
# accept_test.py <dmodemd>: the hosts that can send requests to dmodemd
# (SIP_ACCEPT_FROM), against this script as the registrar on 127.0.0.1
# and as an other host (127.0.0.2, or else an address of the machine that
# is not a loopback address).
#
# Registered (-L): an INVITE and an OPTIONS from the other host get 403;
# an INVITE from the registrar's address rings (180).
# SIP_ACCEPT_FROM=<other host>: an INVITE from it rings.
# SIP_ACCEPT_FROM=any: an INVITE from the other host rings.
# Anonymous (SIP_LOGIN=anonymous, -L): an INVITE from any host rings, as
# before; with SIP_ACCEPT_FROM=127.0.0.1, an INVITE from the other host
# gets 403.  A large SDP: too many media lines are refused (488), many
# formats and attributes are not.
#
# Exit 77 (skipped) if the machine has no other address to send from.
#
# DMODEMD_DEBUG=<level>: dmodemd's -d (its log in $TMPDIR/accept.log)
import os, random, re, shutil, socket, subprocess, sys, tempfile
import threading, time, tty

dmodemd = sys.argv[1]
log = open(os.path.join(tempfile.gettempdir(), "accept.log"), "wb")

# the reason, and the end of the log, then exit 1
def fail(why):
    print("FAIL:", why, flush=True)
    log.flush()
    try:
        with open(log.name, "rb") as f:
            sys.stdout.write(f.read()[-6000:].decode(errors="replace"))
    except OSError:
        pass
    sys.exit(1)

# a UDP socket on 127.0.0.1 at a port whose next port is free too
# (dmodemd's SIP_PORT)
def free_pair():
    for _ in range(50):
        port = 17200 + random.randrange(500) * 2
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
    fail("no free pair of UDP ports in 17200-18200")

# a UDP socket of the other host: 127.0.0.2, else the address of the
# machine toward the documentation network (no packet goes out); None
# if there is no such address
def other_socket():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.bind(("127.0.0.2", 0))
        return s
    except OSError:
        s.close()
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        probe.connect(("192.0.2.1", 9))
        addr = probe.getsockname()[0]
    except OSError:
        return None
    finally:
        probe.close()
    if addr.startswith("127.") or addr == "0.0.0.0":
        return None
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((addr, 0))
    return s

reg, SIP_PORT = free_pair()
DM_PORT = SIP_PORT + 1
other = other_socket()
if other is None:
    print("SKIP: no address other than 127.0.0.1 to send from", flush=True)
    sys.exit(77)
OTHER = other.getsockname()[0]

# a SIP message on s, None after t seconds: (first line, headers, body,
# source)
def sip_recv(s, t):
    s.settimeout(t)
    try:
        d, a = s.recvfrom(65535)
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

# send msg on s to a
def sip_send(s, msg, a):
    log.write(b">>> " + msg.encode() + b"\n"); log.flush()
    s.sendto(msg.encode(), a)

# the Via lines of a request's head
def vias(head):
    return [l for l in head.split("\r\n")[1:] if re.match(r"(?i)via\s*:", l)]

# a response (code, text) to request req, to a
def reply(s, req, code, text, a):
    first, hdrs, _, _, head = req
    to = hdrs["to"] + ("" if "tag=" in hdrs["to"] else ";tag=reg1")
    m = "SIP/2.0 %d %s\r\n" % (code, text) + "\r\n".join(vias(head)) + \
        "\r\nFrom: %s\r\nTo: %s\r\nCall-ID: %s\r\nCSeq: %s\r\n" % (
            hdrs["from"], to, hdrs["call-id"], hdrs["cseq"]) + \
        "Contact: %s\r\nExpires: 300\r\nContent-Length: 0\r\n\r\n" % (
            hdrs.get("contact", "<sip:dm@127.0.0.1>"))
    sip_send(s, m, a)

# dmodemd started as nobody when we are root (see clearmode_test.py)
def as_nobody():
    if os.geteuid() == 0:
        os.setgroups([])
        os.setgid(65534)
        os.setuid(65534)

# dmodemd with SIP_LOGIN login, -L, the extra environment; its process
# and the descriptor of its pty
def start_dmodemd(login, extra_env=None):
    env = dict(os.environ, SIP_LOGIN=login, SIP_PORT=str(DM_PORT))
    for k in ("SIP_ACCEPT_FROM", "SIP_LISTEN_ADDR", "SIP_REALM"):
        env.pop(k, None)
    env.update(extra_env or {})
    pre = ["stdbuf", "-oL", "-eL"] if shutil.which("stdbuf") else []
    p = subprocess.Popen(pre + [dmodemd,
                          "-d" + os.environ.get("DMODEMD_DEBUG", "1"), "-L"],
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         env=env, preexec_fn=as_nobody)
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
    return p, fd

# the registration: dmodemd's REGISTER answered 200 OK from 127.0.0.1
def register():
    end = time.time() + 5
    while time.time() < end:
        req = sip_recv(reg, end - time.time())
        if req and req[0].startswith("REGISTER"):
            reply(reg, req, 200, "OK", req[3])
            time.sleep(0.3)
            return
    fail("no REGISTER")

# a request (INVITE or OPTIONS) from socket s to dmodemd; the first
# final or ringing status code of the responses (0 if none came)
def request(s, method):
    host, port = s.getsockname()
    via = "Via: SIP/2.0/UDP %s:%d;branch=z9hG4bK%d;rport" % (
        host, port, random.randrange(10**9))
    call_id = "acc%d@%s" % (random.randrange(10**9), host)
    body = ("v=0\r\no=far 1 1 IN IP4 %s\r\ns=-\r\nc=IN IP4 %s\r\nt=0 0\r\n"
            "m=audio 40000 RTP/AVP 0\r\na=rtpmap:0 PCMU/8000\r\n" % (
                host, host)) if method == "INVITE" else ""
    sip_send(s, "%s sip:dm@127.0.0.1:%d SIP/2.0\r\n%s\r\nMax-Forwards: 70\r\n"
             "From: <sip:far@%s:%d>;tag=far1\r\nTo: <sip:dm@127.0.0.1:%d>\r\n"
             "Call-ID: %s\r\nCSeq: 1 %s\r\nContact: <sip:far@%s:%d>\r\n"
             "%sContent-Length: %d\r\n\r\n%s" % (
                 method, DM_PORT, via, host, port, DM_PORT, call_id, method,
                 host, port,
                 "Content-Type: application/sdp\r\n" if body else "",
                 len(body), body), ("127.0.0.1", DM_PORT))
    end = time.time() + 3
    while time.time() < end:
        r = sip_recv(s, end - time.time())
        if not r or not r[0].startswith("SIP/2.0 "):
            continue
        code = int(r[0].split()[1])
        if code >= 180:
            return code
    return 0

# dmodemd with login and env; check(p) then; dmodemd stopped
def run(login, env, check):
    p, fd = start_dmodemd(login, env)
    try:
        if login != "anonymous":
            register()
        else:
            time.sleep(0.3)
        check()
    finally:
        p.kill()
        p.wait()
        os.close(fd)

def registered():
    def check():
        c = request(other, "INVITE")
        if c != 403:
            fail("an INVITE from %s, not the registrar: %d, not 403" %
                 (OTHER, c))
        c = request(other, "OPTIONS")
        if c != 403:
            fail("an OPTIONS from %s, not the registrar: %d, not 403" %
                 (OTHER, c))
        c = request(reg, "INVITE")
        if c != 180:
            fail("an INVITE from the registrar: %d, not 180" % c)
    run("dm:secret@127.0.0.1:%d" % SIP_PORT, None, check)
    print("registered: requests from %s refused (403), the registrar's "
          "taken" % OTHER, flush=True)

def accept_list():
    def check():
        c = request(other, "INVITE")
        if c != 180:
            fail("an INVITE from %s (in SIP_ACCEPT_FROM): %d, not 180" %
                 (OTHER, c))
    run("dm:secret@127.0.0.1:%d" % SIP_PORT, {"SIP_ACCEPT_FROM": OTHER},
        check)
    run("dm:secret@127.0.0.1:%d" % SIP_PORT, {"SIP_ACCEPT_FROM": "any"},
        check)
    print("SIP_ACCEPT_FROM: a host of it, and any, taken", flush=True)

def anonymous():
    def taken():
        c = request(other, "INVITE")
        if c != 180:
            fail("anonymous: an INVITE from %s: %d, not 180" % (OTHER, c))
    def refused():
        c = request(other, "INVITE")
        if c != 403:
            fail("anonymous, SIP_ACCEPT_FROM=127.0.0.1: an INVITE from "
                 "%s: %d, not 403" % (OTHER, c))
    run("anonymous", None, taken)
    run("anonymous", {"SIP_ACCEPT_FROM": "127.0.0.1"}, refused)
    print("anonymous: all hosts taken; SIP_ACCEPT_FROM limits them",
          flush=True)

# the first final or ringing status code (0 if none came) of an INVITE
# with the SDP lines media, over TCP: an SDP this large is too long for UDP
def invite_tcp(media):
    with socket.create_connection(("127.0.0.1", DM_PORT), 3) as s:
        host, port = s.getsockname()
        body = ("v=0\r\no=far 1 1 IN IP4 %s\r\ns=-\r\nc=IN IP4 %s\r\n"
                "t=0 0\r\n%s" % (host, host, media))
        s.sendall((
            "INVITE sip:dm@127.0.0.1:%d SIP/2.0\r\n"
            "Via: SIP/2.0/TCP %s:%d;branch=z9hG4bK%d\r\n"
            "Max-Forwards: 70\r\nFrom: <sip:far@%s:%d>;tag=far1\r\n"
            "To: <sip:dm@127.0.0.1:%d>\r\nCall-ID: big%d@%s\r\n"
            "CSeq: 1 INVITE\r\nContact: <sip:far@%s:%d;transport=tcp>\r\n"
            "Content-Type: application/sdp\r\nContent-Length: %d\r\n\r\n%s" % (
                DM_PORT, host, port, random.randrange(10**9), host, port,
                DM_PORT, random.randrange(10**9), host, host, port,
                len(body), body)).encode())
        d = b""
        try:
            while True:
                r = s.recv(65535)
                if not r:
                    return 0
                d += r
                for c in re.findall(rb"SIP/2\.0 (\d+) ", d):
                    if int(c) >= 180:
                        return int(c)
        except socket.timeout:
            return 0

# an SDP with more media lines than dmodemd reads is refused; one with
# many formats and attributes rings
def large_sdp():
    def check():
        c = invite_tcp("m=audio 40000 RTP/AVP 0\r\n" * 65)
        if c != 488:
            fail("an INVITE with 65 media lines: %d, not 488" % c)
        c = invite_tcp("m=audio 40000 RTP/AVP 0" + " 9" * 12000 + "\r\n" +
                       "a=rtpmap:9 \r\n" * 2500)
        if c != 180:
            fail("an INVITE with a large SDP: %d, not 180" % c)
    run("anonymous", None, check)
    print("a large SDP taken; one with 65 media lines refused", flush=True)

registered()
accept_list()
anonymous()
large_sdp()
