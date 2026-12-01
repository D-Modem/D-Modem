#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
"""The modem agent of the hardware test.

Run this program on the machine that has the physical modem.  It opens
the serial port of the modem and waits for the hardware test
(hwtest.py) on a TCP port.  hwtest.py sends requests, and the agent
operates the modem and sends the results.

    python modem-agent.py --port COM3 --listen 0.0.0.0:7356 --token abc

The agent needs modemlink.py in the same folder.  It runs on Python 3.4
and later, with no other packages.  Thus it runs on Windows XP.

The protocol is JSON, one object on each line.  docs/hwtest-details.md
tells the requests and the replies.
"""

import argparse
import json
import os
import socket
import sys
import threading

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import modemlink  # noqa: E402


class Agent(object):
    """The requests that the agent obeys, on one modem."""

    def __init__(self, port_spec, token=None, log_file=None, echo=False):
        """Keep the settings.  The port opens at the first request that
        needs it."""
        self.port_spec = port_spec
        self.token = token
        self.log_file = log_file
        self.echo = echo
        self.modem = None
        self.lock = threading.Lock()

    def log(self, entry):
        """Write a transcript line to the log file and, with --verbose,
        to the console."""
        if self.echo:
            print(entry)
            sys.stdout.flush()
        if self.log_file:
            with open(self.log_file, 'a') as f:
                f.write(entry + '\n')

    def get_modem(self):
        """Return the Modem.  Open the port if it is not open."""
        if self.modem is None:
            port = modemlink.open_port(self.port_spec)
            self.modem = modemlink.Modem(port, 'hw', self.log)
            self.modem.note('#', 'port %s open' % self.port_spec)
        return self.modem

    def close_modem(self):
        """Close the port, if it is open."""
        if self.modem is not None:
            try:
                self.modem.port.close()
            finally:
                self.modem = None

    def handle(self, req):
        """Obey one request (a dict) and return the reply (a dict)."""
        op = req.get('op')
        if op == 'hello':
            return {'agent': 'd-modem-hwtest', 'version': modemlink.VERSION,
                    'port': self.port_spec, 'platform': sys.platform,
                    'python': sys.version.split()[0]}
        if op == 'close':
            self.close_modem()
            return {}
        modem = self.get_modem()
        if op == 'at':
            final, lines = modem.command(req['cmd'],
                                         float(req.get('timeout', 5)))
            return {'final': final, 'lines': lines}
        if op == 'dial':
            final, lines = modem.dial(req['cmd'], float(req['timeout']))
            return {'final': final, 'lines': lines,
                    'info': modemlink.parse_connect(lines + [final])}
        if op == 'answer':
            final, lines = modem.answer(float(req['timeout']),
                                        req.get('cmd', 'ATA'))
            return {'final': final, 'lines': lines,
                    'info': modemlink.parse_connect(lines + [final])}
        if op == 'hangup':
            return {'final': modem.hangup(float(req.get('guard', 1.2)))}
        if op == 'send':
            seconds = modem.send_pattern(int(req['seed']), int(req['count']))
            return {'seconds': seconds}
        if op == 'recv':
            return modem.recv_pattern(int(req['seed']), int(req['count']),
                                      float(req['timeout']),
                                      float(req.get('idle', 20)))
        if op == 'flush':
            modem.flush()
            return {}
        if op == 'transcript':
            return {'lines': modem.take_transcript()}
        raise ValueError('unknown op %r' % op)

    def serve_client(self, conn, addr):
        """Read requests from one TCP client and send the replies, until
        the client closes the connection."""
        self.log('# client %s:%d' % addr[:2])
        rfile = conn.makefile('rb')
        authorized = self.token is None
        try:
            for raw in rfile:
                try:
                    req = json.loads(raw.decode('utf-8'))
                except ValueError:
                    reply = {'ok': False, 'error': 'bad JSON'}
                else:
                    reply = self.reply_to(req, authorized)
                    if req.get('op') == 'hello' and reply.get('ok'):
                        authorized = True
                    reply['id'] = req.get('id')
                data = (json.dumps(reply) + '\n').encode('utf-8')
                conn.sendall(data)
        except (IOError, OSError) as e:
            self.log('# client %s:%d: %s' % (addr[0], addr[1], e))
        finally:
            conn.close()
            self.log('# client %s:%d closed' % addr[:2])

    def reply_to(self, req, authorized):
        """Check the token and obey req.  Return the reply with "ok"."""
        if req.get('op') == 'hello' and self.token is not None and \
                req.get('token') != self.token:
            return {'ok': False, 'error': 'wrong token'}
        if not authorized and req.get('op') != 'hello':
            return {'ok': False, 'error': 'send hello with the token first'}
        try:
            with self.lock:
                reply = self.handle(req)
        except Exception as e:      # the client gets each failure
            if isinstance(e, (IOError, OSError)):
                self.close_modem()
            return {'ok': False, 'error': '%s: %s' % (type(e).__name__, e)}
        reply['ok'] = True
        return reply


def parse_listen(text):
    """Split "host:port" (or "port") into a (host, port) tuple."""
    host, _, port = text.rpartition(':')
    return (host or '127.0.0.1', int(port))


def main(argv=None):
    """Read the command line and serve the clients, one at a time."""
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--port', required=True,
                    help='the serial port of the modem: COM3, '
                         '/dev/ttyUSB0, /dev/ttyACM0,115200 or '
                         'tcp://host:port')
    ap.add_argument('--listen', default='127.0.0.1:7356',
                    help='the TCP address for hwtest.py '
                         '(default 127.0.0.1:7356; use 0.0.0.0:7356 to '
                         'accept other machines)')
    ap.add_argument('--token', help='a shared password; hwtest.py must '
                                    'send the same --token')
    ap.add_argument('--log', help='append the transcript to this file')
    ap.add_argument('-v', '--verbose', action='store_true',
                    help='print the transcript on the console')
    args = ap.parse_args(argv)

    agent = Agent(args.port, args.token, args.log, args.verbose)
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(parse_listen(args.listen))
    srv.listen(1)
    print('modem agent: port %s, listen %s:%d' %
          ((args.port,) + srv.getsockname()[:2]))
    if args.token is None and not args.listen.startswith('127.'):
        print('modem agent: warning: no --token, so each machine that '
              'can connect can operate the modem')
    sys.stdout.flush()
    try:
        while True:
            conn, addr = srv.accept()
            conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            agent.serve_client(conn, addr)
    except KeyboardInterrupt:
        pass
    finally:
        agent.close_modem()
        srv.close()
    return 0


if __name__ == '__main__':
    sys.exit(main())
