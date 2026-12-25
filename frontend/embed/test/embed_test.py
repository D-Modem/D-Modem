#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
#
# embed_test.py <embed_cat>: the modem of dmodem_embed.h in two programs
# (test/embed_cat.c), each on an anonymous SIP line on 127.0.0.1.
#
# 1. Each modem answers AT and ATI3 on its descriptor.
# 2. Modem A takes calls (-L, ATS0=1). Modem B dials it with
#    ATDsip:a@127.0.0.1:<A's port>. The two modems train and both give
#    CONNECT. Text that B sends after CONNECT comes out of A.
# 3. Modem C takes calls with sip_accept_from set to a host that is not
#    127.0.0.1 (-A 192.0.2.1). Modem D dials C. C refuses the call (403),
#    and D gives no CONNECT.
# 4. At the end of stdin, program A closes its descriptor, and program B
#    calls dmodem_embed_stop() (-s). Each modem stops with status 0
#    ("exit 0").
import os, random, socket, subprocess, sys, threading, time

embed_cat = sys.argv[1]

def fail(why, procs=()):
    """Print why the test failed and the stderr of each program, then
    exit with status 1."""
    print("FAIL:", why, flush=True)
    for p in procs:
        p.kill()
        print("--- stderr of", p.name, "---")
        sys.stdout.write(p.err[-6000:])
    sys.exit(1)

def free_port():
    """Return a port on 127.0.0.1 that no program uses now for UDP or
    TCP (SIP uses the two). Another test can take it before the modem
    binds it: start_modem() then tries again with a new port."""
    for _ in range(50):
        port = 17200 + random.randrange(1000) * 2
        if port in used_ports:
            continue
        free = True
        for kind in (socket.SOCK_DGRAM, socket.SOCK_STREAM):
            s = socket.socket(socket.AF_INET, kind)
            try:
                s.bind(("127.0.0.1", port))
            except OSError:
                free = False
            finally:
                s.close()
        if free:
            used_ports.add(port)
            return port
    fail("no free port in 17200-19200")

used_ports = set()

def start(name, *args):
    """Start embed_cat with args. Two threads collect its stdout (p.out)
    and its stderr (p.err)."""
    p = subprocess.Popen([embed_cat, *args], stdin=subprocess.PIPE,
                         stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    p.name = name
    p.out = ""
    p.err = ""
    def pump(stream, attr):
        """Add the text of stream to the attribute attr of p, until the
        end of the stream."""
        while True:
            b = stream.read1(4096) if hasattr(stream, "read1") else stream.read(1)
            if not b:
                return
            setattr(p, attr, getattr(p, attr) + b.decode(errors="replace"))
    threading.Thread(target=pump, args=(p.stdout, "out"), daemon=True).start()
    threading.Thread(target=pump, args=(p.stderr, "err"), daemon=True).start()
    return p

def send(p, text, procs=()):
    """Write text to the stdin of p (the DTE of its modem). If p has
    stopped, fail and show the stderr of procs."""
    try:
        p.stdin.write(text.encode())
        p.stdin.flush()
    except BrokenPipeError:
        p.wait(5)
        fail("%s stopped (status %s)" % (p.name, p.returncode),
             procs or (p,))

def start_modem(name, *args):
    """Start embed_cat on a free SIP port with args, and wait for OK to
    AT. If the program stops first (another program took the port), try
    again with a new port, 5 times at most. Return (process, port)."""
    for attempt in range(5):
        port = free_port()
        p = start(name, "-p", str(port), *args)
        try:
            p.stdin.write(b"AT\r")
            p.stdin.flush()
        except BrokenPipeError:
            pass
        end = time.time() + 10
        while time.time() < end and "OK" not in p.out and p.poll() is None:
            time.sleep(0.05)
        if "OK" in p.out:
            return p, port
        p.kill()
        p.wait(5)
        print("%s: no OK on port %d (status %s), again on a new port:"
              % (name, port, p.returncode), p.err[-400:], flush=True)
    fail("%s: did not start in 5 attempts" % name, (p,))

def wait_for(p, text, t, procs, since=0):
    """Wait t seconds at most for text in the output of p after the
    position since. Return the position after text, or fail."""
    end = time.time() + t
    while time.time() < end:
        if text in p.out[since:]:
            return p.out.index(text, since) + len(text)
        time.sleep(0.05)
    fail("%s: no %r in %.0f s; output %r" % (p.name, text, t, p.out[-400:]),
         procs)

# (-d 2: the modem log on stderr, so that a failure shows the cause)
a, port_a = start_modem("A", "-L", "-d", "2", "-S", "4")
b, port_b = start_modem("B", "-s", "-d", "2", "-S", "4")
procs = (a, b)

for p in procs:
    since = len(p.out)
    send(p, "ATI3\r", procs)
    wait_for(p, "OK", 10, procs, since)
print("AT and ATI3: OK on both")

since = len(a.out)
send(a, "ATS0=1\r", procs)
wait_for(a, "OK", 10, procs, since)
send(b, "ATX3DTsip:a@127.0.0.1:%d\r" % port_a, procs)
wait_for(b, "CONNECT", 90, procs)
wait_for(a, "CONNECT", 30, procs)
print("CONNECT on both:", b.out[b.out.index("CONNECT"):].split("\r")[0])
time.sleep(1)
since = len(a.out)
send(b, "hello from B\r", procs)
wait_for(a, "hello from B", 20, procs, since)
print("data from B to A")

c, port_c = start_modem("C", "-L", "-A", "192.0.2.1", "-d", "2", "-S", "4")
d, port_d = start_modem("D", "-s", "-d", "2", "-S", "4")
procs = (a, b, c, d)
since = len(c.out)
send(c, "ATS0=1\r", procs)
wait_for(c, "OK", 10, procs, since)
time.sleep(1)
since = len(d.out)
send(d, "ATX3DTsip:c@127.0.0.1:%d\r" % port_c, procs)
end = time.time() + 60
results = ("NO CARRIER", "BUSY", "NO ANSWER", "NO DIALTONE", "ERROR")
while time.time() < end:
    if "CONNECT" in d.out[since:]:
        fail("D: CONNECT to C, which does not accept 127.0.0.1", procs)
    if any(r in d.out[since:] for r in results):
        break
    time.sleep(0.05)
else:
    fail("D: no result for the call to C", procs)
if "CONNECT" in c.out or "RING" in c.out:
    fail("C: the call from 127.0.0.1 came to the modem", procs)
if "403" not in c.err:
    fail("C: no 403 in the log", procs)
print("C refused the call from 127.0.0.1 (sip_accept_from)")

for p in procs:
    p.stdin.close()
for p in procs:
    try:
        p.wait(30)
    except subprocess.TimeoutExpired:
        fail("%s did not stop when its descriptor closed" % p.name, procs)
    time.sleep(0.2)
    if "exit 0" not in p.err:
        fail("%s: no 'exit 0'" % p.name, procs)
    if p.returncode != 0:
        fail("%s: exit status %d" % (p.name, p.returncode), procs)
print("PASS")
