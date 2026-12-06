#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
#
# sip_tcp_test.py <dmodemd>: RFC 3261 18.1.1 at dmodemd (libre's
# src/sip/request.c, the D-Modem/re fork from v4.13.0-dmodem.2).  A
# request larger than 1300 octets goes over TCP, not UDP.  If the TCP
# connection is refused, the request goes over UDP.
#
# This script is the SIP peer on 127.0.0.1.  It listens on UDP and TCP on
# the same port.  dmodemd has a long user name and dials a long number,
# so its INVITE is larger than 1300 octets:
#   1. With TCP open, the INVITE must come over TCP, with a Via of
#      SIP/2.0/TCP.
#   2. With no TCP listener, the INVITE must come over UDP.
# A REGISTER smaller than 1300 octets must not come over TCP.
#
# DMODEMD_DEBUG=<level>: dmodemd's -d (its log in $TMPDIR/sip_tcp.log)
import os, random, re, select, shutil, socket, subprocess, sys, tempfile
import threading, time, tty

dmodemd = sys.argv[1]
log = open(os.path.join(tempfile.gettempdir(), "sip_tcp.log"), "wb")

# fail: tell why and stop with status 1
def fail(why):
    print("sip_tcp_test: " + why)
    sys.exit(1)

# as nobody when root (see clearmode_test.py)
def as_nobody():
    if os.geteuid() == 0:
        os.setgroups([])
        os.setgid(65534)
        os.setuid(65534)

# a free UDP port and the port after it; the UDP socket on the first
def free_pair():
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

# the first INVITE from dmodemd on UDP or on a TCP connection (None after
# t s): (transport, message text).  Other requests are logged; a REGISTER
# over TCP is an error.
def invite(udp, tcp, t):
    conns, bufs = [], {}
    end = time.time() + t
    while time.time() < end:
        rd = [udp] + ([tcp] if tcp else []) + conns
        r, _, _ = select.select(rd, [], [], max(end - time.time(), 0.01))
        for s in r:
            if s is udp:
                d, a = udp.recvfrom(65535)
                log.write(b"<<< UDP " + d + b"\n"); log.flush()
                m = d.decode(errors="replace")
                if m.startswith("INVITE"):
                    return "UDP", m, len(d)
                continue
            if s is tcp:
                c, _ = tcp.accept()
                conns.append(c)
                bufs[c] = b""
                continue
            d = s.recv(65535)
            if not d:
                conns.remove(s)
                continue
            bufs[s] += d
            m = bufs[s].decode(errors="replace")
            head, sep, body = m.partition("\r\n\r\n")
            n = re.search(r"(?im)^(?:content-length|l)\s*:\s*(\d+)", head)
            if not sep or len(body.encode()) < int(n.group(1) if n else 0):
                continue
            log.write(b"<<< TCP " + bufs[s] + b"\n"); log.flush()
            if head.startswith("REGISTER"):
                fail("a short REGISTER over TCP")
            if head.startswith("INVITE"):
                return "TCP", m, len(bufs[s])
    return None

# a long user name: it is in the From and the Contact of each request
USER = "dm" + "-modem" * 50

# dmodemd with us as its registrar, and its pty in raw mode
def start_dmodemd(port):
    env = dict(os.environ, SIP_LOGIN="%s:secret@127.0.0.1:%d" % (USER, port),
               SIP_PORT=str(port + 1))
    pre = ["stdbuf", "-oL", "-eL"] if shutil.which("stdbuf") else []
    p = subprocess.Popen(pre + [dmodemd, "-d" + os.environ.get("DMODEMD_DEBUG", "1")],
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
    # drain: copy the rest of dmodemd's output to the log
    def drain():
        for l in p.stdout:
            log.write(l); log.flush()
    threading.Thread(target=drain, daemon=True).start()
    fd = os.open(pty, os.O_RDWR | os.O_NOCTTY)
    tty.setraw(fd)
    return p, fd

# one call: dmodemd dials a long number; the INVITE's transport must be
# want
def call(with_tcp, want):
    udp, port = free_pair()
    tcp = None
    if with_tcp:
        tcp = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        tcp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        tcp.bind(("127.0.0.1", port))
        tcp.listen(4)
    p, fd = start_dmodemd(port)
    try:
        os.write(fd, b"ATD" + b"1234567890" * 6 + b"\r")
        got = invite(udp, tcp, 10)
        if not got:
            fail("no INVITE (TCP %s)" % ("open" if with_tcp else "closed"))
        tp, m, size = got
        if size <= 1300:
            fail("an INVITE of only %d octets" % size)
        if tp != want:
            fail("an INVITE of %d octets over %s, not %s" % (size, tp, want))
        via = re.search(r"(?im)^(?:via|v)\s*:\s*SIP/2\.0/(\w+)", m)
        if not via or via.group(1).upper() != want:
            fail("the INVITE's Via is not SIP/2.0/%s: %r" % (want, via and via.group(0)))
        return size
    finally:
        p.kill()
        p.wait()
        udp.close()
        if tcp:
            tcp.close()

size = call(True, "TCP")
call(False, "UDP")
print("sip_tcp_test: an INVITE of %d octets over TCP; over UDP when TCP is "
      "refused" % size)
