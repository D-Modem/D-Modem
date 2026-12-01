#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
"""Tests of the hardware test harness (modemlink.py, modem-agent.py and
hwtest.py), with two fake modems on a fake line.

Run: python3 tools/hwtest/test_hwtest.py
"""
import importlib.util
import json
import os
import shutil
import socket
import sys
import tempfile
import threading
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import modemlink  # noqa: E402


def load(name, file):
    """Load the Python file file of this folder as the module name."""
    spec = importlib.util.spec_from_file_location(
        name, os.path.join(HERE, file))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


hwtest = load('hwtest', 'hwtest.py')
agent_mod = hwtest.agent_mod


class FakeModem(object):
    """A modem with a few AT commands on a TCP port.  It calls its peer
    on the fake line with ATD, answers with ATA, sends the data of a
    call to the peer, and obeys +++ and ATH."""

    def __init__(self, name, rate=14400, mod='V32B', drop_every=0):
        """Listen on a free TCP port of 127.0.0.1.  drop_every > 0
        changes each byte at that interval, as a bad line does."""
        self.name = name
        self.rate = rate
        self.mod = mod
        self.drop_every = drop_every
        self.peer = None
        self.conn = None
        self.state = 'command'      # command, ringing, dialing, data
        self.lock = threading.Lock()
        self.srv = socket.socket()
        self.srv.bind(('127.0.0.1', 0))
        self.srv.listen(1)
        self.address = 'tcp://127.0.0.1:%d' % self.srv.getsockname()[1]
        self.sent = 0
        t = threading.Thread(target=self.serve)
        t.daemon = True
        t.start()

    def out(self, text):
        """Send text to the DTE."""
        if self.conn is not None:
            self.conn.sendall(text.encode('latin-1'))

    def serve(self):
        """Take one DTE connection and obey it."""
        self.conn, _ = self.srv.accept()
        line = b''
        last = time.time()
        while True:
            try:
                data = self.conn.recv(4096)
            except OSError:
                return
            if not data:
                return
            now = time.time()
            quiet = now - last
            last = now
            with self.lock:
                state = self.state
            if state == 'data':
                if data == b'+++' and quiet > 0.8:
                    time.sleep(1.0)
                    with self.lock:
                        self.state = 'online-command'
                    self.out('\r\nOK\r\n')
                    continue
                self.forward(data)
                continue
            line += data
            while b'\r' in line:
                cmd, _, line = line.partition(b'\r')
                self.command(cmd.decode('latin-1').strip().upper())

    def forward(self, data):
        """Send the data of the call to the peer, with the errors of the
        line."""
        out = bytearray(data)
        if self.drop_every:
            for i in range(len(out)):
                self.sent += 1
                if self.sent % self.drop_every == 0:
                    out[i] ^= 0x01
        self.peer.out(bytes(out).decode('latin-1'))

    def connect_text(self):
        """The result lines of a connection."""
        return ('\r\n+MCR: %s\r\n\r\n+MRR: %d\r\n\r\n+ER: LAPM\r\n'
                '\r\nCONNECT %d\r\n' % (self.mod, self.rate, self.rate))

    def command(self, cmd):
        """Obey one AT command."""
        if not cmd:
            return
        if cmd.startswith('ATD'):
            with self.lock:
                self.state = 'dialing'
            self.peer.ring()
            return
        if cmd == 'ATA':
            with self.lock:
                ringing = self.state == 'ringing'
            if not ringing:
                self.out('\r\nNO CARRIER\r\n')
                return
            time.sleep(0.3)
            for m in (self, self.peer):
                with m.lock:
                    m.state = 'data'
                m.out(m.connect_text())
            return
        if cmd.startswith('ATH'):
            with self.lock:
                was = self.state
                self.state = 'command'
            with self.peer.lock:
                peer_was = self.peer.state
                if was in ('data', 'online-command'):
                    self.peer.state = 'command'
            if was in ('data', 'online-command') and \
                    peer_was in ('data', 'online-command'):
                self.peer.out('\r\nNO CARRIER\r\n')
            self.out('\r\nOK\r\n')
            return
        if cmd == 'AT&V1':
            self.out('\r\nTERMINATION REASON.... LOCAL REQUEST\r\n'
                     '\r\nOK\r\n')
            return
        if cmd == 'AT+MS=K56':
            self.out('\r\nERROR\r\n')
            return
        self.out('\r\nOK\r\n')

    def ring(self):
        """A call from the peer: send RING."""
        with self.lock:
            self.state = 'ringing'
        self.out('\r\nRING\r\n')


def pair(**kw):
    """Make two fake modems on one fake line."""
    a = FakeModem('a', **kw)
    b = FakeModem('b', **kw)
    a.peer, b.peer = b, a
    return a, b


class PatternTest(unittest.TestCase):
    """The test data stream."""

    def test_same_seed_same_stream(self):
        """Two streams with one seed are equal, in chunks of any
        size."""
        p, q = modemlink.Pattern(7), modemlink.Pattern(7)
        whole = p.take(1000)
        parts = q.take(1) + q.take(499) + q.take(500)
        self.assertEqual(whole, parts)

    def test_no_control_bytes(self):
        """The stream has only letters and digits."""
        data = modemlink.Pattern(1).take(5000)
        self.assertTrue(data.isalnum())
        self.assertNotEqual(modemlink.Pattern(2).take(100), data[:100])


class ParseTest(unittest.TestCase):
    """The reports of a connection."""

    def test_v250_reports(self):
        """+MCR, +MRR, +ER, +DR and CONNECT."""
        info = modemlink.parse_connect(
            ['+MCR: V90', '+MRR: 31200', '+ER: LAPM', '+DR: V42B',
             'CONNECT 50666/V42b'])
        self.assertEqual(info['modulation'], 'V90')
        self.assertEqual(info['rx_rate'], 31200)
        self.assertEqual(info['protocol'], 'LAPM')
        self.assertEqual(info['compression'], 'V42B')
        self.assertEqual(info['connect_rate'], 50666)

    def test_rockwell_reports(self):
        """CARRIER, PROTOCOL and COMPRESSION."""
        info = modemlink.parse_connect(
            ['CARRIER 48000', 'PROTOCOL: LAP-M', 'COMPRESSION: V.42BIS',
             'CONNECT 115200'])
        self.assertEqual(info['carrier'], 48000)
        self.assertEqual(info['protocol'], 'LAP-M')
        self.assertEqual(info['connect_rate'], 115200)


class HarnessTest(unittest.TestCase):
    """The whole harness: hwtest.py on one fake modem, the modem agent
    on the other."""

    def setUp(self):
        """Make the output folder."""
        self.out = tempfile.mkdtemp(prefix='hwtest-')

    def tearDown(self):
        """Remove the output folder."""
        shutil.rmtree(self.out, ignore_errors=True)

    def start_agent(self, port, token):
        """Start a modem agent on port.  Return its TCP address."""
        agent = agent_mod.Agent(port, token)
        srv = socket.socket()
        srv.bind(('127.0.0.1', 0))
        srv.listen(1)

        def serve():
            """Serve one client."""
            conn, addr = srv.accept()
            agent.serve_client(conn, addr)
        t = threading.Thread(target=serve)
        t.daemon = True
        t.start()
        return '127.0.0.1:%d' % srv.getsockname()[1]

    def run_hwtest(self, extra, **kw):
        """Run hwtest.py with the fake modems.  Return its exit code and
        the results."""
        a, b = pair(**kw)
        agent = self.start_agent(b.address, 'secret')
        argv = ['--dmodem', a.address, '--agent', agent,
                '--token', 'secret', '--hw-profile', 'generic-v250',
                '--dial-dmodem', '100', '--dial-hw', 'sip:b@ata',
                '--bytes', '3000', '--pause', '0', '--idle', '3',
                '--out', self.out] + extra
        code = hwtest.main(argv)
        with open(os.path.join(self.out, 'results.json')) as f:
            return code, json.load(f)['results']

    def test_both_directions_pass(self):
        """A call each way connects, and the data arrives without
        errors."""
        code, results = self.run_hwtest(['--case', 'v32bis-*'])
        self.assertEqual(code, 0)
        self.assertEqual([r['verdict'] for r in results], ['pass', 'pass'])
        r = results[0]
        self.assertEqual(r['dmodem']['info']['modulation'], 'V32B')
        self.assertEqual(r['dm_to_hw']['received'], 3000)
        self.assertEqual(r['hw_to_dm']['errors'], 0)
        self.assertEqual(r['diag']['hw'][0]['cmd'], 'AT&V1')
        with open(os.path.join(self.out, 'summary.md')) as f:
            self.assertIn('2 of 2 runs passed', f.read())
        self.assertTrue(os.path.exists(
            os.path.join(self.out, 'v32bis-dm-calls-1.log')))

    def test_errors_and_skips(self):
        """A bad line fails the case.  A mode that the profile does not
        have is skipped."""
        code, results = self.run_hwtest(['--case', 'v22bis-hw-calls',
                                          '--case', 'k56flex-hw-calls'],
                                         drop_every=500, mod='V22B')
        self.assertEqual(code, 1)
        verdicts = dict((r['case'], r) for r in results)
        self.assertEqual(verdicts['k56flex-hw-calls']['verdict'], 'skipped')
        bad = verdicts['v22bis-hw-calls']
        self.assertEqual(bad['verdict'], 'fail')
        # The matrix sends 8000 bytes in v22bis: one bad byte in 500.
        self.assertEqual(bad['dm_to_hw']['received'], 8000)
        self.assertEqual(bad['dm_to_hw']['errors'], 16)

    def test_wrong_modulation(self):
        """A connection at a different modulation fails the case."""
        code, results = self.run_hwtest(['--case', 'v34-hw-calls'],
                                        mod='V32B')
        self.assertEqual(code, 1)
        self.assertIn('modulation V32B', results[0]['reason'])

    def test_wrong_token(self):
        """The agent refuses a client with a wrong token."""
        a, b = pair()
        agent = self.start_agent(b.address, 'secret')
        with self.assertRaises(RuntimeError):
            hwtest.RemoteEnd(agent, 'hw', 'wrong')


if __name__ == '__main__':
    unittest.main()
