#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
#
# nse_test.py <dmodemd>: Cisco NSE (X-NSE/8000), against this script as a
# Cisco gateway's SIP leg on 127.0.0.1.  dmodemd (-L, S0=1) registers with
# us; we call it with an offer as an IOS gateway with "modem passthrough
# nse" makes one (PCMU, telephone-event 101, X-NSE 100).
#
# With SIP_NSE unset (the default: on):
# - its answer has X-NSE in our format, with the events of our a=fmtp;
# - an NSE 192 that we send (three copies, one timestamp) is told once in
#   its log, and dmodemd sends 192 back (three copies, one timestamp);
# - at its modem's ANSam, dmodemd sends 193 (the phase reversals), and
#   not 192 again;
# - when dmodemd dials, its offer has X-NSE 100 with 192-194.
# With SIP_NSE=no: no X-NSE in its answer or its offer, and no NSE packets.
#
# DMODEMD_DEBUG=<level>: dmodemd's -d (default 3, where NSEs are told)
import os, random, re, shutil, socket, struct, subprocess, sys
import tempfile, threading, time, tty

dmodemd = sys.argv[1]
log = open(os.path.join(tempfile.gettempdir(), "nse.log"), "wb")
TE_PT, NSE_PT = 101, 100
out_lines = []

def fail(why):
    print("FAIL:", why, flush=True)
    try:
        log.flush()
        with open(log.name, "rb") as f:
            sys.stdout.write(f.read()[-8000:].decode("latin-1"))
    except OSError:
        pass
    sys.stdout.flush()
    os._exit(1)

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
    fail("no free pair of UDP ports")

sip, SIP_PORT = free_pair()
DM_PORT = SIP_PORT + 1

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
def vias(head):
    return [l for l in head.split("\r\n")[1:] if re.match(r"(?i)via\s*:", l)]
def reply(req, code, text, a):
    first, hdrs, _, _, head = req
    to = hdrs["to"] + ("" if "tag=" in hdrs["to"] else ";tag=far1")
    sip_send("SIP/2.0 %d %s\r\n" % (code, text) + "\r\n".join(vias(head)) +
             "\r\nFrom: %s\r\nTo: %s\r\nCall-ID: %s\r\nCSeq: %s\r\n"
             "Contact: <sip:far@127.0.0.1:%d>\r\nContent-Length: 0\r\n\r\n" % (
                 hdrs["from"], to, hdrs["call-id"], hdrs["cseq"], SIP_PORT), a)

# an offer as IOS 15.1 makes one with modem passthrough nse
def cisco_sdp(rtp_port):
    return ("v=0\r\no=CiscoSystemsSIP-GW-UserAgent 1 1 IN IP4 127.0.0.1\r\n"
            "s=SIP Call\r\nc=IN IP4 127.0.0.1\r\nt=0 0\r\n"
            "m=audio %d RTP/AVP 0 %d %d\r\nc=IN IP4 127.0.0.1\r\n" % (
                rtp_port, TE_PT, NSE_PT) +
            "a=rtpmap:0 PCMU/8000\r\na=rtpmap:%d telephone-event/8000\r\n"
            "a=fmtp:%d 0-16\r\na=rtpmap:%d X-NSE/8000\r\n"
            "a=fmtp:%d 192-194\r\na=ptime:20\r\n" % (
                TE_PT, TE_PT, NSE_PT, NSE_PT))

def as_nobody():
    if os.geteuid() == 0:
        os.setgroups([])
        os.setgid(65534)
        os.setuid(65534)
def start_dmodemd(nse):
    env = dict(os.environ, SIP_LOGIN="dm:secret@127.0.0.1:%d" % SIP_PORT,
               SIP_PORT=str(DM_PORT))
    env.pop("SIP_SRTP", None)
    env.pop("SIP_NSE", None)
    if not nse:
        env["SIP_NSE"] = "no"
    pre = ["stdbuf", "-oL", "-eL"] if shutil.which("stdbuf") else []
    p = subprocess.Popen(pre + [dmodemd, "-L",
                          "-d" + os.environ.get("DMODEMD_DEBUG", "3")],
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
            out_lines.append(l.decode(errors="replace"))
    threading.Thread(target=drain, daemon=True).start()
    fd = os.open(pty, os.O_RDWR | os.O_NOCTTY)
    tty.setraw(fd)
    os.set_blocking(fd, False)
    return p, fd

def expect_ok(fd, t):
    buf, end = b"", time.time() + t
    while time.time() < end:
        try:
            buf += os.read(fd, 4096)
        except BlockingIOError:
            time.sleep(0.02)
        if b"OK" in buf:
            return True
    return False

def rtp_packet(pt, seq, ts, ssrc, payload, marker=False):
    return struct.pack("!BBHII", 0x80, (0x80 if marker else 0) | pt,
                       seq & 0xffff, ts, ssrc) + payload

def call(nse):
    del out_lines[:]
    p, fd = start_dmodemd(nse)
    rtp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    rtp.bind(("127.0.0.1", 0))
    rtp_port = rtp.getsockname()[1]
    try:
        req = sip_recv(5)
        if not req or not req[0].startswith("REGISTER"):
            fail("no REGISTER: %r" % (req,))
        reply(req, 200, "OK", req[3])
        os.write(fd, b"ATE0S0=1\r")
        if not expect_ok(fd, 3):
            fail("no OK to ATS0=1")
        dm = ("127.0.0.1", DM_PORT)
        call_id = "nse%d@127.0.0.1" % random.randrange(10**9)
        body = cisco_sdp(rtp_port)
        via = "Via: SIP/2.0/UDP 127.0.0.1:%d;branch=z9hG4bK%d;rport" % (
            SIP_PORT, random.randrange(10**9))
        frm = "<sip:132@127.0.0.1:%d>;tag=cisco1" % SIP_PORT
        to = "<sip:141@127.0.0.1:%d>" % DM_PORT
        sip_send("INVITE sip:141@127.0.0.1:%d SIP/2.0\r\n%s\r\nMax-Forwards: 70\r\n"
                 "From: %s\r\nTo: %s\r\nCall-ID: %s\r\nCSeq: 101 INVITE\r\n"
                 "Contact: <sip:132@127.0.0.1:%d>\r\nContent-Type: application/sdp\r\n"
                 "Content-Length: %d\r\n\r\n%s" % (DM_PORT, via, frm, to, call_id,
                                                  SIP_PORT, len(body), body), dm)
        ok, end = None, time.time() + 15
        while time.time() < end:
            r = sip_recv(1)
            if r and r[0].startswith("SIP/2.0 200"):
                ok = r
                break
        if not ok:
            fail("no 200 OK")
        ans = ok[2]
        m = re.search(r"m=audio (\d+) RTP/AVP ([\d ]+)", ans)
        if not m:
            fail("no audio line in the answer: %r" % ans)
        fmts = m.group(2).split()
        has = (str(NSE_PT) in fmts,
               bool(re.search(r"a=rtpmap:%d X-NSE/8000" % NSE_PT, ans)),
               bool(re.search(r"a=fmtp:%d 192-194" % NSE_PT, ans)))
        if nse and has != (True, True, True):
            fail("SIP_NSE unset: X-NSE not answered (m= %s, rtpmap/fmtp %r): %r" % (
                fmts, has[1:], ans))
        if not nse and any(has):
            fail("SIP_NSE=no: X-NSE answered: %r" % ans)
        sip_send("ACK sip:141@127.0.0.1:%d SIP/2.0\r\n%s\r\nMax-Forwards: 70\r\n"
                 "From: %s\r\nTo: %s\r\nCall-ID: %s\r\nCSeq: 101 ACK\r\n"
                 "Content-Length: 0\r\n\r\n" % (
                     DM_PORT, via.replace("branch=z9hG4bK", "branch=z9hG4bKa"),
                     frm, ok[1]["to"], call_id), dm)
        dm_rtp = (re.search(r"c=IN IP4 (\S+)", ans).group(1), int(m.group(1)))
        # dmodemd's NSE packets: (event, timestamp) of each copy
        got = []
        stop = threading.Event()
        def take():
            rtp.settimeout(0.1)
            while not stop.is_set():
                try:
                    d, _ = rtp.recvfrom(2048)
                except socket.timeout:
                    continue
                except OSError:
                    return
                if len(d) >= 16 and d[1] & 0x7f == NSE_PT:
                    got.append((d[12], struct.unpack("!I", d[4:8])[0]))
        taker = threading.Thread(target=take, daemon=True)
        taker.start()
        # PCMU silence, with NSE 192 three times at one timestamp after
        # 200 ms (before dmodemd's answer tone), for 6 s: its ANSam
        # comes in them
        ssrc, seq, ts = random.randrange(1 << 32), 1, 160
        nse_ts = ts + 10 * 160
        end = time.time() + 6
        k = 0
        while time.time() < end:
            rtp.sendto(rtp_packet(0, seq, ts, ssrc, b"\xff" * 160), dm_rtp)
            seq, ts = seq + 1, ts + 160
            if 10 <= k < 13:
                rtp.sendto(rtp_packet(NSE_PT, seq, nse_ts, ssrc,
                                      bytes([192, 0, 0, 0]),
                                      marker=(k == 10)), dm_rtp)
                seq += 1
            k += 1
            time.sleep(0.02)
        stop.set()
        taker.join()
        told = [l for l in out_lines if "far end's NSE 192" in l]
        if nse and len(told) != 1:
            fail("NSE 192 told %d times, not once: %r" % (len(told), told))
        if not nse and (told or got):
            fail("NSE with SIP_NSE=no: told %r, sent %r" % (told, got[:6]))
        if nse:
            for e in (192, 193):
                c = [t for v, t in got if v == e]
                if len(c) != 3 or len(set(c)) != 1:
                    fail("NSE %d from dmodemd: %d copies at %r, not 3 at "
                         "one timestamp (all: %r)" % (e, len(c), c, got))
            if [v for v, _ in got][:3] != [192] * 3:
                fail("dmodemd's first NSE is not 192 back: %r" % got)
        print("%s: X-NSE %s, NSE 192 %s" % (
            "SIP_NSE unset" if nse else "SIP_NSE=no",
            "answered (192-194)" if nse else "not answered",
            "told once, sent back, 193 at the answer tone" if nse else
            "not told, none sent"), flush=True)
    finally:
        p.kill()
        p.wait()
        os.close(fd)

def dial(nse):
    """dmodemd dials: X-NSE 100 (192-194) in its offer, unless
    SIP_NSE=no."""
    p, fd = start_dmodemd(nse)
    try:
        os.write(fd, b"ATE0X3\r")
        if not expect_ok(fd, 3):
            fail("no OK to ATX3")
        os.write(fd, b"ATD1234\r")
        while True:
            req = sip_recv(5)
            if not req:
                fail("no INVITE")
            if req[0].startswith("REGISTER"):
                reply(req, 200, "OK", req[3])
                continue
            if req[0].startswith("INVITE"):
                break
        body = req[2]
        m = re.search(r"m=audio \d+ RTP/AVP ([\d ]+)", body)
        if not m:
            fail("no audio line in the offer: %r" % body)
        has = (str(NSE_PT) in m.group(1).split(),
               bool(re.search(r"a=rtpmap:%d X-NSE/8000" % NSE_PT, body)),
               bool(re.search(r"a=fmtp:%d 192-194" % NSE_PT, body)))
        if nse and has != (True, True, True):
            fail("SIP_NSE unset: X-NSE not offered %r: %r" % (has, body))
        if not nse and any(has):
            fail("SIP_NSE=no: X-NSE offered: %r" % body)
        reply(req, 486, "Busy Here", req[3])
        print("%s: X-NSE %s" % ("SIP_NSE unset" if nse else "SIP_NSE=no",
                                "offered (192-194)" if nse else
                                "not offered"), flush=True)
    finally:
        p.kill()
        p.wait()
        os.close(fd)

call(True)
call(False)
dial(True)
dial(False)
print("PASS", flush=True)
