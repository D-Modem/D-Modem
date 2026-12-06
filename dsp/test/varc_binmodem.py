#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
#
# varc_binmodem.py - a V.ARC call between D-Modem (half_open8) and BinModem
# (binmodem-pipe), back to back on a G.711 line.
#
# binmodem-pipe is a separate program. It links BinModem, which is
# GPL-3.0, so it is not part of D-Modem (docs/varc-spec.md). Its line is
# G.711 codewords on stdin and stdout. half_open8's line is 16-bit linear
# samples on fds 3 and 4, and its DTE is a pty. This script converts the
# samples to codewords and back, and is the DTE of D-Modem.
#
#   varc_binmodem.py --half PATH --binmodem PATH [--law mu|a]
#                    [--dmodem-calls] [--seconds S] [--log FILE]
#                    [--after S] [--line codeword|wave] [--pad DB]
#                    [--expect-mode TEXT]... [--dm-at CMDS]
#                    [--bm-at CMD]... [--ms NAME] [--dm-ms NAME]
#
# --law l16 makes the line 16-bit linear samples, as on an L16 call: the
# two modems see the samples as they are sent (V.ARC/L16).
# --line wave tells BinModem that its line is not a G.711 call, so the
# handshake selects V.ARC/DMT. --pad DB puts a digital pad of DB dB on
# the path in each direction: it changes the codewords, so V.ARC/G.711
# finds no sync word and the two modems go on as V.ARC/DMT.
# --expect-mode TEXT: D-Modem's log must have TEXT (each one given).
# --dm-at CMDS goes into D-Modem's AT command line before +MS (for
# example +VARCZ=1). --bm-at CMD is an AT command for BinModem.
# --ms NAME is the +MS of the two modems; --dm-ms NAME is D-Modem's if it
# is not the same (for example 34 with +VARCBIS).
#
# The call passes when the two modems connect and each receives the text
# of the other. The exit status is 0 for a pass, 1 for a failure and 77
# when a program is missing (a skipped test).
import argparse
import math
import os
import re
import select
import subprocess
import sys
import threading
import time

# The G.711 tables of ITU-T G.711, as dsp/g711.h has them.


def ulaw2lin(u):
    """The 16-bit linear value of the mu-law codeword u."""
    u = ~u & 0xFF
    t = ((u & 15) << 3) + 0x84
    t <<= (u & 0x70) >> 4
    return 0x84 - t if u & 0x80 else t - 0x84


def alaw2lin(a):
    """The 16-bit linear value of the A-law codeword a."""
    a ^= 0x55
    t = (a & 15) << 4
    seg = (a & 0x70) >> 4
    if seg == 0:
        t += 8
    elif seg == 1:
        t += 0x108
    else:
        t = (t + 0x108) << (seg - 1)
    return t if a & 0x80 else -t


def nearest_table(dec):
    """A function that gives the codeword nearest to a linear value."""
    levels = sorted((dec(c), c) for c in range(256))
    # silence first among equal levels (mu-law 0xFF before 0x7F)
    keys, codes = [], []
    for v, c in levels:
        if keys and keys[-1] == v:
            if c == 0xFF:
                codes[-1] = c
            continue
        keys.append(v)
        codes.append(c)
    import bisect

    def enc(x):
        """The codeword nearest to x."""
        i = bisect.bisect_left(keys, x)
        if i == 0:
            return codes[0]
        if i == len(keys):
            return codes[-1]
        return codes[i] if keys[i] - x < x - keys[i - 1] else codes[i - 1]
    return enc


def lowpass(hz, dec_t, enc):
    """A filter of codewords: a windowed sinc low-pass at hz (65 taps),
    as a function of 160 codewords that keeps its history; None for 0."""
    if not hz:
        return None
    n = 65
    fc = hz / 8000
    taps = []
    for i in range(n):
        x = i - (n - 1) / 2
        sinc = 2 * fc if x == 0 else math.sin(2 * math.pi * fc * x) / (
            math.pi * x)
        win = 0.54 - 0.46 * math.cos(2 * math.pi * i / (n - 1))
        taps.append(sinc * win)
    gain = sum(taps)
    taps = [t / gain for t in taps]
    past = [0.0] * n

    def run(codewords):
        out = bytearray()
        for c in codewords:
            past.pop()
            past.insert(0, dec_t[c])
            y = sum(t * p for t, p in zip(taps, past))
            out.append(enc(int(round(max(-32768, min(32767, y))))))
        return bytes(out)
    return run


def main():
    """Run the call and return the exit status."""
    ap = argparse.ArgumentParser()
    ap.add_argument("--half", required=True)
    ap.add_argument("--binmodem", required=True)
    ap.add_argument("--law", default="mu")
    ap.add_argument("--dmodem-calls", action="store_true")
    ap.add_argument("--seconds", type=float, default=40)
    ap.add_argument("--log", default=None)
    ap.add_argument("--after", type=float, default=1,
                    help="seconds after CONNECT before each modem sends")
    ap.add_argument("--line", default="codeword")
    ap.add_argument("--pad", type=float, default=0)
    ap.add_argument("--expect-mode", action="append", default=[])
    ap.add_argument("--dm-at", default="",
                    help="more AT commands for D-Modem, as +VARCZ=1")
    ap.add_argument("--bm-at", action="append", default=[],
                    help="an AT command for BinModem, as +VARCZ=1")
    ap.add_argument("--lowpass-to-bm", type=float, default=0,
                    help="a low-pass filter at HZ toward BinModem")
    ap.add_argument("--lowpass-to-dm", type=float, default=0,
                    help="a low-pass filter at HZ toward D-Modem")
    ap.add_argument("--bm-retrain-after", type=float, default=0,
                    help="BinModem asks for a retrain S after CONNECT")
    ap.add_argument("--ms", default="VARC",
                    help="the +MS name of both modems: VARC or VARCP")
    ap.add_argument("--dm-ms", default="",
                    help="the +MS name of D-Modem, if not --ms")
    o = ap.parse_args()
    for p in (o.half, o.binmodem):
        if not os.access(p, os.X_OK):
            print(f"varc_binmodem: {p} is missing: skipped")
            return 77
    alaw = o.law == "a"
    l16 = o.law == "l16"
    # the octets of 160 samples on the line: one codeword each, or two
    # octets of a linear sample (L16)
    frame = 320 if l16 else 160
    dec = alaw2lin if alaw else ulaw2lin
    enc = nearest_table(dec)
    dec_t = [dec(c) for c in range(256)]
    quiet = 0xD5 if alaw else 0xFF
    silence = b"\0" * 320 if l16 else bytes([quiet]) * 160
    # the pad: each codeword decoded, made lower and encoded again
    gain = 10 ** (-o.pad / 20)
    pad_t = bytes(enc(int(round(dec(c) * gain))) for c in range(256))

    lp_bm = lowpass(o.lowpass_to_bm, dec_t, enc)
    lp_dm = lowpass(o.lowpass_to_dm, dec_t, enc)

    # codewords for D-Modem, as samples, and back: high fds, so that
    # fds 3 and 4 of the child are free for them
    def high_pipe():
        """A pipe whose two fds are above 4, inheritable."""
        p = os.pipe()
        q = [os.dup(f) for f in p]
        for f in p:
            os.close(f)
        for f in q:
            os.set_inheritable(f, True)
        return q
    to_d, from_d = high_pipe(), high_pipe()
    env = dict(os.environ, MODEM_NAME="dmodem")
    if alaw:
        env["DSP_G711"] = "alaw"
    if l16:
        env["DSP_G711"] = "l16"
    if o.log:
        os.makedirs(os.path.dirname(os.path.abspath(o.log)), exist_ok=True)
    log = open(o.log, "wb") if o.log else None
    half = subprocess.Popen(
        [o.half, "--debug=3"], env=env, stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT, pass_fds=(3, 4),
        preexec_fn=lambda: (os.dup2(to_d[0], 3), os.dup2(from_d[1], 4)))
    os.close(to_d[0])
    os.close(from_d[1])
    m = None
    for _ in range(50):
        line = half.stdout.readline().decode(errors="replace")
        m = re.search(r"^created \S+: (\S+)", line)
        if m or not line:
            break
    if not m:
        print("varc_binmodem: half_open8 gave no pty:", line)
        half.kill()
        return 1
    # the rest of its output (its log) to the log file
    d_log = []

    def copy_log():
        """Copy half_open8's output to the log until it ends."""
        for ln in half.stdout:
            d_log.append(ln)
            if o.log:
                log.write(ln)
                log.flush()
    threading.Thread(target=copy_log, daemon=True).start()
    pty = os.open(m.group(1), os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)

    b_text = "BinModem to D-Modem over V.ARC/G.711\r\n" * 20
    d_text = "D-Modem to BinModem over V.ARC/G.711\r\n" * 20
    bm = subprocess.Popen(
        [o.binmodem, "--law", "mu" if l16 else o.law,
         "--answer" if o.dmodem_calls else "--call", "--ms", o.ms,
         "--line", "l16" if l16 else o.line, "--linger", "5",
         "--send", b_text, "--send-after", str(o.after),
         "--expect", d_text, "--seconds", str(o.seconds)] +
        [a for at in o.bm_at for a in ("--at", at)] +
        (["--retrain-after", str(o.bm_retrain_after)]
         if o.bm_retrain_after else []),
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)

    dte = b""

    def dte_read():
        """What D-Modem said to its DTE."""
        nonlocal dte
        while True:
            try:
                got = os.read(pty, 4096)
            except BlockingIOError:
                return
            except OSError:
                return
            if not got:
                return
            dte += got

    os.write(pty, b"ATE0X3" + o.dm_at.encode() + b"+MS=" +
             (o.dm_ms or o.ms).encode() +
             b"\r")
    time.sleep(0.3)
    os.write(pty, b"ATD1\r" if o.dmodem_calls else b"ATA\r")
    to_bm = silence
    to_dm = silence
    n = 0
    connected_at = None
    sent = False
    ok = False
    while n < o.seconds * 8000:
        # D-Modem: samples in, samples out
        samples = to_dm if l16 else b"".join(
            dec_t[c].to_bytes(2, "little", signed=True) for c in to_dm)
        os.write(to_d[1], samples)
        got = b""
        while len(got) < 320:
            r, _, _ = select.select([from_d[0]], [], [], 5)
            if not r:
                break
            part = os.read(from_d[0], 320 - len(got))
            if not part:
                break
            got += part
        got += b"\0" * (320 - len(got))
        d_out = got if l16 else bytes(
            enc(int.from_bytes(got[i:i + 2], "little", signed=True))
            for i in range(0, 320, 2))
        # BinModem: codewords in, codewords out
        b_out = silence
        if bm.poll() is None:
            try:
                bm.stdin.write(to_bm)
                bm.stdin.flush()
                b_out = b""
                while len(b_out) < frame:
                    part = os.read(bm.stdout.fileno(), frame - len(b_out))
                    if not part:
                        break
                    b_out += part
                b_out += silence[len(b_out):]
            except (BrokenPipeError, OSError):
                b_out = silence
        if o.pad:
            d_out, b_out = d_out.translate(pad_t), b_out.translate(pad_t)
        if lp_bm:
            d_out = lp_bm(d_out)
        if lp_dm:
            b_out = lp_dm(b_out)
        to_bm, to_dm = d_out, b_out
        n += 160
        dte_read()
        if connected_at is None and b"CONNECT" in dte:
            connected_at = n
            print(f"varc_binmodem: D-Modem: "
                  f"{dte.decode(errors='replace').strip()} "
                  f"at {n / 8000:.1f} s")
        if connected_at is not None and not sent and \
                n - connected_at >= o.after * 8000:
            os.write(pty, d_text.encode())
            sent = True
        if b"NO CARRIER" in dte or b"ERROR" in dte:
            break
        if b_text.encode() in dte and bm.poll() is not None:
            ok = True
            break
    try:
        bm.stdin.close()
    except OSError:
        pass
    try:
        bm.wait(timeout=5)
    except subprocess.TimeoutExpired:
        bm.kill()
    bm_err = bm.stderr.read().decode(errors="replace")
    half.kill()
    half.wait()
    print("varc_binmodem: BinModem:")
    for ln in bm_err.splitlines()[-12:]:
        print("   ", ln)
    got_b = b_text.encode() in dte
    print(f"varc_binmodem: D-Modem received BinModem's text: {got_b}")
    print(f"varc_binmodem: BinModem exit {bm.returncode} "
          f"(0: it received D-Modem's text)")
    mode_ok = True
    for want in o.expect_mode:
        has = want.encode() in b"".join(d_log)
        print(f"varc_binmodem: D-Modem's log has {want!r}: {has}")
        mode_ok = mode_ok and has
    return 0 if ok and got_b and bm.returncode == 0 and mode_ok else 1


sys.exit(main())
