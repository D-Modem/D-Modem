#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
#
# diag_probe.py - the program of diag.sh's answering profile: it runs the
# test BBS (bbs_sim.py --stdio) on the pty and, at the same time, sends
# STATS on the control channel (descriptor 3) each 0.5 s.  It writes
# each answer to DIAG_LOG.  At the end it sends RETRAIN once while the
# call is up, and writes its answer too.
import os, subprocess, sys, threading, time

here = os.path.dirname(os.path.abspath(__file__))
log = open(os.environ["DIAG_LOG"], "w", buffering=1)
ctl = int(os.environ.get("DMODEM_CONTROL", "3"))
log.write("ENV codec=%s rate=%s\n" % (os.environ.get("DMODEM_CODEC", ""),
                                      os.environ.get("DMODEM_RATE", "")))


def ask(cmd):
    """Send one command on the control channel and return its answer."""
    os.write(ctl, cmd.encode() + b"\n")
    buf = b""
    while not buf.endswith(b"\n"):
        b = os.read(ctl, 4096)
        if not b:
            break
        buf += b
    return buf.decode().strip()


bbs = subprocess.Popen([sys.executable, "-I",
                        os.path.join(here, "bbs_sim.py"), "--stdio"])
asked = False
while bbs.poll() is None:
    log.write(ask("STATS") + "\n")
    if not asked:
        log.write("RETRAIN " + ask("RETRAIN") + "\n")
        asked = True
    time.sleep(0.5)
log.write("DONE %d\n" % bbs.returncode)
sys.exit(bbs.returncode)
