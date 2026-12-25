#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
#
# alsa_test.py <dmodemd> <line_exchange> <plugin dir> [<fake hwdep>]: dmodemd on a
# softmodem codec through ALSA (-a), two of them on fake modem cards
# (fake_modem_card.cpp, alsa-lib's plugins, loaded through an ALSA
# configuration of their own) whose lines are line_exchange's, 1001 and
# 1002:
#
# - 1001 dials 1002 (ATX4: after the dial tone, in DTMF); 1002 rings
#   (its ring signal heard on hook), shows the caller ID between the
#   first two rings (AT#CID=1), answers at the second (ATS0=2); both
#   CONNECT, and a line of text goes each way; 1001 hangs up (+++ ATH),
#   1002 NO CARRIER.  1001's speaker (--speaker, ATM1) is a PCM of
#   alsa-lib's file plugin: it has the call's audio until CONNECT, and
#   nothing after;
# - 1001 stopped for 0.6 s (SIGSTOP): its codec overruns, the line
#   starts again (its log says so), and it goes on;
# - 1002 off hook (ATH1), 1001 dials it again: BUSY (the busy tone);
# - 1001 dials 1002 in pulses (ATDP: the hook switch broken and made,
#   the exchange counts them): 1002 rings and answers, both CONNECT;
# - in voice mode (+FCLASS=8) 1001 dials 1002 (DTMF after 2 s), hears
#   its ringing tone (<DLE>r); 1002, in voice mode too, has the caller ID
#   as V.253's packet (<DLE>X NMBR = 1001 ... <DLE>.) and answers after
#   it (+VLS=1);
#   1001's OK comes once the ringing tone has been gone +VRA (5 s);
#   1001's +VTS=5 is 1002's <DLE>5; 1002 hangs up (+VLS=0), and 1001
#   hears the exchange's busy tone (<DLE>b);
# - with a fake HD-audio Si3054's hwdep device (fake_hda_hwdep.cpp,
#   LD_PRELOAD): the country's line settings in its registers (-c UK's,
#   then South Africa's after AT+GCI=9F, its RZ cleared off hook and set
#   again on hook, and Australia's), none written to a codec of another
#   chip ID, and the kernel driver's kept on a card without one.
#
# The calls run in real time (the exchange's clock).  RATE=<Hz> the
# codec's rate (9600, or 8000); LINE_LOSS, LINE_ECHO (line_exchange's)
# the line's; DMODEMD_DEBUG dmodemd's -d (3).  The logs (exchange.log,
# dmodemd-<line>.log) go to DMODEM_TEST_DIR (the test's directory of the
# run's test logs, cmake/test_logs.cmake); without it to the temporary
# directory, kept with KEEP=1 (and printed).
import os, re, select, shutil, signal, subprocess, sys, tempfile, threading, time, tty

dmodemd, exchange, plugdir = sys.argv[1:4]
hwdep = os.path.abspath(sys.argv[4]) if len(sys.argv) > 4 else None
rate = os.environ.get("RATE", "9600")
tmp = tempfile.mkdtemp(prefix="dmodem-alsa-")
os.chmod(tmp, 0o755)
logs = os.environ.get("DMODEM_TEST_DIR") or tmp
debug = os.environ.get("DMODEMD_DEBUG", "3")
lib = os.path.join(os.path.abspath(plugdir), "libasound_module_dmline.so")
conf = os.path.join(tmp, "asound.conf")
with open(conf, "w") as f:
    f.write('pcm_type.dmline { lib "%s" }\nctl_type.dmline { lib "%s" }\n' % (lib, lib))
    for n in ("1001", "1002"):
        s = os.path.join(tmp, n + ".sock")
        f.write('pcm.line%s { type dmline socket "%s" }\n' % (n, s))
        f.write('ctl.line%s { type dmline socket "%s" }\n' % (n, s))
    # 1001's speaker: its samples to a raw file (made here: the plugin
    # opens it after dmodemd has gone on as nobody)
    speaker_raw = os.path.join(tmp, "speaker.raw")
    open(speaker_raw, "wb").close()
    os.chmod(speaker_raw, 0o666)
    f.write('pcm.speaker { type file slave.pcm { type null } file "%s" format "raw" }\n'
            % speaker_raw)

def settled_size(path, quiet=0.5, t=5):
    """Return the size of the file at path (0 if there is none) when it
    has not changed for quiet s, or after t s at most."""
    end = time.time() + t
    size = os.path.getsize(path) if os.path.exists(path) else 0
    since = time.time()
    while time.time() < end and time.time() - since < quiet:
        time.sleep(0.05)
        now = os.path.getsize(path) if os.path.exists(path) else 0
        if now != size:
            size, since = now, time.time()
    return size

procs = []
def cleanup():
    for p in reversed(procs):
        if p.poll() is None:
            p.terminate()
    for p in procs:
        try:
            p.wait(5)
        except subprocess.TimeoutExpired:
            p.kill()
    if not os.environ.get("KEEP"):
        shutil.rmtree(tmp, ignore_errors=True)
    if logs != tmp or os.environ.get("KEEP"):
        print("logs in", logs)

ex_log = open(os.path.join(logs, "exchange.log"), "w")
events = []
ex = subprocess.Popen([exchange, rate, tmp, "1001", "1002"], stdin=subprocess.PIPE,
                      stdout=subprocess.PIPE, text=True)
procs.append(ex)
def exchange_out():
    for l in ex.stdout:
        ex_log.write("%.2f %s" % (time.time(), l)); ex_log.flush()
        events.append(l.strip())
threading.Thread(target=exchange_out, daemon=True).start()
t0 = time.time()
while "ready" not in events and time.time() - t0 < 5:
    time.sleep(0.05)

class Modem:
    """a dmodemd on line <n>'s card, its pty"""
    def __init__(self, n, name, tag="", args=(), **more):
        env = dict(os.environ, ALSA_CONFIG_PATH=conf)
        env.update(more)
        self.log = open(os.path.join(logs, "dmodemd-%s%s.log" % (n, tag)), "wb")
        self.p = subprocess.Popen([dmodemd, "-n", "-d" + debug, "-a", "line" + n, "-r", rate]
                                  + list(args) + [name],
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
        procs.append(self.p)
        pty = None
        t = time.time()
        while time.time() - t < 10:
            l = self.p.stdout.readline()
            if not l:
                break
            self.log.write(l); self.log.flush()
            m = re.search(rb"TTY is `(\S+)'", l)
            if m:
                pty = m.group(1).decode(); break
        if pty is None:
            raise RuntimeError("dmodemd %s gave no pty" % n)
        threading.Thread(target=lambda: [self.log.write(l) or self.log.flush()
                                         for l in self.p.stdout], daemon=True).start()
        self.fd = os.open(pty, os.O_RDWR | os.O_NOCTTY)
        tty.setraw(self.fd)
        self.buf = b""
        self.n = n

    def logged(self, text, t, times=1):
        """text in dmodemd's output (its log) times times within t s"""
        end = time.time() + t
        while time.time() < end:
            self.log.flush()
            if open(self.log.name, "rb").read().count(text) >= times:
                return True
            time.sleep(0.1)
        return False

    def stop(self):
        self.p.terminate()
        self.p.wait(5)
        os.close(self.fd)

    def expect(self, pat, t):
        end = time.time() + t
        while time.time() < end:
            m = re.search(pat, self.buf)
            if m:
                self.buf = self.buf[m.end():]
                return m
            r, _, _ = select.select([self.fd], [], [], 0.1)
            if r:
                try:
                    self.buf += os.read(self.fd, 4096)
                except OSError:
                    return None
        return None

    def cmd(self, c, pat=rb"OK\r\n", t=5):
        os.write(self.fd, c + b"\r")
        return self.expect(pat, t)

ok = True
def check(what, cond):
    global ok
    print("%s: %s" % (what, "yes" if cond else "NO"))
    ok = ok and bool(cond)

try:
    if hwdep:
        # Table 19 of the Si3054 datasheet, its HD audio columns, on
        # the kernel's values (node 13 0x200, 15 0x6000, 16 0x400, 18 0)
        c = Modem("1001", "dmodem40", "-country", ["-c", "UK"],
                  LD_PRELOAD=hwdep, FAKE_HDA_LOG="1")
        check("a Si3054 with a Si3018: found",
              c.logged(b"hw:0,0: a Si3054 (chip ID 1155)", 5))
        check("-c UK: TBR21 (ACT, ILIM, OHS2)",
              c.logged(b"UK's line: registers 13 0220, 15 6302, 16 0600, 18 0000", 5))
        check("-c UK: written to the codec", c.logged(b"fake hda: node 15 6302", 5))
        check("UK: ATE0", c.cmd(b"ATE0"))
        check("AT+GCI=9F (South Africa)", c.cmd(b"AT+GCI=9F"))
        sa = b"SOUTHAFRICA's line: registers 13 0204, 15 6300, 16 0400, 18 0000"
        check("South Africa: RZ on hook", c.logged(sa, 5))
        check("off hook (ATH1)", c.cmd(b"ATH1"))
        check("South Africa: RZ cleared off hook",
              c.logged(b"SOUTHAFRICA's line (off hook): registers 13 0200", 5))
        check("on hook (ATH)", c.cmd(b"ATH"))
        check("South Africa: RZ again on hook", c.logged(sa, 5, 2))
        check("AT+GCI=09 (Australia)", c.cmd(b"AT+GCI=09"))
        check("Australia: OHS, spark quenching, Japan's DC termination",
              c.logged(b"AUSTRALIA's line: registers 13 02a0, 15 6110, 16 0400, 18 5000", 5))
        c.stop()
        o = Modem("1001", "dmodem40", "-otherchip", LD_PRELOAD=hwdep,
                  FAKE_HDA_LOG="1", FAKE_HDA_CHIPID="1207")
        check("another line side: left alone",
              o.logged(b"not a Si3054 with a Si3018", 5) and
              not o.logged(b"fake hda: node", 1))
        o.stop()

    a = Modem("1001", "dmodem41", args=["--speaker", "speaker"])
    b = Modem("1002", "dmodem42")
    check("no hwdep device: the kernel driver's line settings",
          a.logged(b"line settings: the kernel driver's (no HD-audio codec device", 5))
    for m in (a, b):
        check("%s ATE0" % m.n, m.cmd(b"ATE0"))
    check("1002 caller ID on", b.cmd(b"AT#CID=1"))
    check("1002 answers at the 2nd ring", b.cmd(b"ATS0=2"))
    check("1001 waits for the dial tone", a.cmd(b"ATX4"))

    t = time.time()
    os.write(a.fd, b"ATD1002\r")
    r1 = b.expect(rb"RING\r\n", 15)
    check("1002 RING", r1)
    cid = b.expect(rb"NMBR = (\d+)\r\n", 6)
    check("1002 caller ID 1001", cid and cid.group(1) == b"1001")
    check("1002 RING again", b.expect(rb"RING\r\n", 8))
    ca = a.expect(rb"(CONNECT[^\r]*|NO CARRIER|BUSY|NO DIALTONE)\r\n", 40)
    cb = b.expect(rb"(CONNECT[^\r]*|NO CARRIER)\r\n", 5)
    print("1001: %s, 1002: %s, %.1f s" % (ca and ca.group(1).decode(),
                                         cb and cb.group(1).decode(), time.time() - t))
    check("both CONNECT", ca and cb and ca.group(1).startswith(b"CONNECT")
          and cb.group(1).startswith(b"CONNECT"))
    check("the exchange heard 1002 dialled", "1001 dialled 1002" in events)
    # (the speaker's samples: 16 bit, the codec's rate.  The speaker goes
    # off just after CONNECT, and ALSA's file plugin can write its last
    # period after that: the size is taken when it no longer changes)
    a.logged(b"speaker: off", 5)
    heard = settled_size(speaker_raw)
    peak = 0
    if heard:
        raw = open(speaker_raw, "rb").read()
        peak = max(abs(int.from_bytes(raw[i:i + 2], "little", signed=True))
                   for i in range(0, len(raw) - 1, 2))
    print("1001's speaker: %d samples, peak %d" % (heard // 2, peak))
    check("1001's speaker had the call until CONNECT (ATM1)",
          heard // 2 > int(rate) and peak > 1000)
    check("1001's log: the speaker on and off",
          a.logged(b"speaker: on, ATL3", 1) and a.logged(b"speaker: off", 1))
    os.write(a.fd, b"hello from 1001\r\n")
    check("1002 gets 1001's line", b.expect(rb"hello from 1001", 10))
    os.write(b.fd, b"hello from 1002\r\n")
    check("1001 gets 1002's line", a.expect(rb"hello from 1002", 10))
    time.sleep(1.2)
    check("1001's speaker silent online",
          os.path.getsize(speaker_raw) == heard)
    os.write(a.fd, b"+++")
    check("1001 +++ OK", a.expect(rb"OK\r\n", 5))
    check("1001 ATH", a.cmd(b"ATH"))
    check("1001 NO CARRIER", a.expect(rb"NO CARRIER\r\n", 5))
    check("1002 NO CARRIER", b.expect(rb"NO CARRIER\r\n", 30))

    os.kill(a.p.pid, signal.SIGSTOP)
    time.sleep(0.6)
    os.kill(a.p.pid, signal.SIGCONT)
    check("1001 after a stop", a.cmd(b"AT", t=5))
    a.log.flush()
    check("1001's line started again",
          b"both ways started again" in open(a.log.name, "rb").read())

    check("1002 off hook", b.cmd(b"ATH1"))
    m = a.cmd(b"ATD1002", rb"(CONNECT[^\r]*|NO CARRIER|BUSY|NO DIALTONE|NO ANSWER)\r\n", 30)
    check("1001 BUSY", m and m.group(1) == b"BUSY")
    check("1002 on hook", b.cmd(b"ATH"))

    # pulse dialling: ATDP, the hook broken and made at 10 pulses/s
    t = time.time()
    os.write(a.fd, b"ATDP1002\r")
    check("1002 RING (pulse)", b.expect(rb"RING\r\n", 30))
    ca = a.expect(rb"(CONNECT[^\r]*|NO CARRIER|BUSY|NO DIALTONE)\r\n", 60)
    cb = b.expect(rb"(CONNECT[^\r]*|NO CARRIER)\r\n", 10)
    print("pulse: 1001: %s, 1002: %s, %.1f s" % (ca and ca.group(1).decode(),
                                                cb and cb.group(1).decode(), time.time() - t))
    check("pulse dialled: 1001 1002 digits", all(
        "1001 pulse digit %s" % d in events for d in "102"))
    check("pulse dialled: both CONNECT", ca and cb and ca.group(1).startswith(b"CONNECT")
          and cb.group(1).startswith(b"CONNECT"))
    time.sleep(1.2)
    os.write(a.fd, b"+++")
    check("1001 +++ OK (pulse)", a.expect(rb"OK\r\n", 5))
    check("1001 ATH (pulse)", a.cmd(b"ATH"))
    check("1002 NO CARRIER (pulse)", b.expect(rb"NO CARRIER\r\n", 30))

    check("1002 no auto answer", b.cmd(b"ATS0=0"))
    check("1001 voice mode", a.cmd(b"AT+FCLASS=8"))
    check("1002 voice mode", b.cmd(b"AT+FCLASS=8"))
    t = time.time()
    os.write(a.fd, b"ATD1002\r")
    check("1002 RING (voice)", b.expect(rb"RING\r\n", 20))
    cid = b.expect(rb"\x10X([^\x10]*)\x10\.", 6)
    check("1002 caller ID packet with 1001",
          cid and b"NMBR = 1001\r\n" in cid.group(1))
    check("1002 answers: +VLS=1", b.cmd(b"AT+VLS=1", t=5))
    m = a.expect(rb"(\x10r)?(?:\r\n)?(OK|BUSY|NO ANSWER|ERROR)\r\n", 30)
    print("1001 voice dial: %s in %.1f s" % (m and m.group(2).decode(), time.time() - t))
    check("1001 heard the ringing tone and OK", m and m.group(1) and m.group(2) == b"OK")
    check("1001 +VTS=5", a.cmd(b"AT+VTS=5"))
    check("1002 <DLE>5", b.expect(rb"\x105", 5))
    check("1002 hangs up", b.cmd(b"AT+VLS=0"))
    check("1001 <DLE>b (the busy tone)", a.expect(rb"\x10b", 10))
    check("1001 ATH", a.cmd(b"ATH"))
finally:
    cleanup()
print("PASS" if ok else "FAIL")
sys.exit(0 if ok else 1)
