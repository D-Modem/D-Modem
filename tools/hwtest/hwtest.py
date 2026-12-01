#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
"""The hardware test: D-Modem calls a physical modem, and the physical
modem calls D-Modem.

Run this program on the machine that runs dmodemd.  It operates the pty
of dmodemd directly.  It operates the physical modem through the modem
agent (modem-agent.py) on the other machine, or directly on a local
serial port.

    python3 hwtest.py --dmodem /dev/ttyDM0 --agent 192.168.1.20:7356 \\
        --token abc --hw-profile conexant-hcf \\
        --dial-dmodem 100 --dial-hw sip:modem@192.168.1.30

For each case of the test matrix, it sets the modulation on the two
modems, makes the call, sends test data in the two directions, stops the
call, and reads the call statistics.  It writes results.json, summary.md
and a transcript for each case in the output folder.

docs/hwtest.md tells how to set up the two machines.
"""

import argparse
import fnmatch
import importlib.util
import json
import os
import socket
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import modemlink  # noqa: E402

_spec = importlib.util.spec_from_file_location(
    'modem_agent', os.path.join(HERE, 'modem-agent.py'))
agent_mod = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(agent_mod)


class LocalEnd(object):
    """One modem on a port of this machine.  It obeys the same requests
    as the modem agent, without the network."""

    def __init__(self, port_spec, name, log=None):
        """Use the port port_spec.  name labels the transcript."""
        self.agent = agent_mod.Agent(port_spec)
        self.name = name
        self.agent.log = log or (lambda entry: None)
        self.agent.get_modem().name = name

    def call(self, op, **kw):
        """Obey the request op with the arguments kw.  Return the reply.
        Raise RuntimeError if the request failed."""
        kw['op'] = op
        reply = self.agent.reply_to(kw, True)
        if not reply.get('ok'):
            raise RuntimeError('%s: %s: %s' % (self.name, op,
                                                reply.get('error')))
        return reply

    def close(self):
        """Close the port."""
        self.agent.close_modem()


class RemoteEnd(object):
    """One modem behind a modem agent on a different machine."""

    def __init__(self, address, name, token=None):
        """Connect to the agent at address ("host:port") and send
        hello."""
        host, _, port = address.rpartition(':')
        self.sock = socket.create_connection((host, int(port)), 15)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.sock.settimeout(None)
        self.rfile = self.sock.makefile('rb')
        self.name = name
        self.next_id = 1
        self.hello = self.call('hello', token=token)

    def call(self, op, **kw):
        """Send the request op with the arguments kw and wait for the
        reply.  Raise RuntimeError if the request failed."""
        kw['op'] = op
        kw['id'] = self.next_id
        self.next_id += 1
        self.sock.sendall((json.dumps(kw) + '\n').encode('utf-8'))
        line = self.rfile.readline()
        if not line:
            raise RuntimeError('%s: the agent closed the connection'
                               % self.name)
        reply = json.loads(line.decode('utf-8'))
        if not reply.get('ok'):
            raise RuntimeError('%s: %s: %s' % (self.name, op,
                                                reply.get('error')))
        return reply

    def close(self):
        """Close the connection.  The agent keeps the port open."""
        self.sock.close()


def in_thread(fn, *args, **kw):
    """Start fn(*args, **kw) in a thread.  Return a function that waits
    for the thread and returns the result of fn (or raises its
    exception)."""
    box = {}

    def run():
        """Run fn and keep its result or its exception."""
        try:
            box['result'] = fn(*args, **kw)
        except Exception as e:      # given to the caller of wait()
            box['error'] = e

    t = threading.Thread(target=run)
    t.daemon = True
    t.start()

    def wait():
        """Wait for the thread, and give its result."""
        t.join()
        if 'error' in box:
            raise box['error']
        return box['result']
    return wait


def load_json(path):
    """Read the JSON file path."""
    with open(path) as f:
        return json.load(f)


class Runner(object):
    """The test matrix on the two ends: dm (D-Modem) and hw (the
    physical modem)."""

    def __init__(self, dm, hw, dm_profile, hw_profile, args):
        """Keep the two ends, their profiles and the options."""
        self.dm = dm
        self.hw = hw
        self.dm_profile = dm_profile
        self.hw_profile = hw_profile
        self.args = args

    def ends(self):
        """Return the two ends as (name, end, profile) tuples."""
        return (('dmodem', self.dm, self.dm_profile),
                ('hw', self.hw, self.hw_profile))

    def make_ready(self, end):
        """Make sure that the modem is in command mode.  A modem can
        stay in a call after an earlier run stopped.  If AT does not give
        OK, stop the call."""
        end.call('flush')
        if end.call('at', cmd='AT', timeout=3)['final'] == 'OK':
            return
        end.call('hangup')
        end.call('at', cmd='AT', timeout=3)

    def setup(self, end, profile, mode, extra):
        """Send the init commands, the commands of mode and the extra
        commands of the case.  Return the list of commands that failed."""
        failed = []
        cmds = list(profile.get('init', [])) + \
            list(profile['modes'][mode]) + list(extra)
        for cmd in cmds:
            r = end.call('at', cmd=cmd, timeout=5)
            if r['final'] != 'OK':
                failed.append('%s -> %s' % (cmd, r['final']))
        return failed

    def probe(self):
        """Send the probe commands of each profile, and return the
        answers."""
        out = {}
        for name, end, profile in self.ends():
            answers = []
            for cmd in profile.get('probe', ['ATI0', 'ATI3', 'AT+GMR']):
                r = end.call('at', cmd=cmd, timeout=5)
                answers.append({'cmd': cmd, 'final': r['final'],
                                'lines': r['lines']})
            out[name] = answers
        return out

    def transfer(self, sender, receiver, seed, count, rate):
        """Send count bytes from sender to receiver.  rate is the lowest
        CONNECT rate (bit/s) or None.  Return the result of the receiver,
        with bit/s."""
        expect = count * 10.0 / (rate or 2400)
        timeout = expect * 2 + 30
        wait = in_thread(receiver.call, 'recv', seed=seed, count=count,
                         timeout=timeout, idle=self.args.idle)
        time.sleep(0.2)
        sender.call('send', seed=seed, count=count)
        result = wait()
        result = dict((k, v) for k, v in result.items()
                      if k not in ('ok', 'id'))
        if result['seconds'] > 0:
            result['bps'] = int(result['received'] * 8 / result['seconds'])
        result['ok'] = (result['received'] == count and
                        result['errors'] == 0)
        return result

    def run_case(self, case, index):
        """Run one case.  Return its result (a dict)."""
        args = self.args
        mode = case['mode']
        caller = case.get('caller', 'hw')
        res = {'case': case['name'], 'run': index, 'mode': mode,
               'caller': caller, 'start': time.strftime('%Y-%m-%d %H:%M:%S')}
        for name, _, profile in self.ends():
            if not profile['modes'].get(mode):
                res['verdict'] = 'skipped'
                res['reason'] = 'the %s profile has no mode %s' % (name, mode)
                return res
        try:
            for name, end, profile in self.ends():
                self.make_ready(end)
                bad = self.setup(end, profile, mode,
                                 case.get(name + '_extra', []))
                if bad:
                    res.setdefault('setup_errors', {})[name] = bad
            if caller == 'hw':
                answerer, dialer = self.dm, self.hw
                dial_cmd = self.hw_profile.get('dial', 'ATDT') + \
                    args.dial_dmodem
                ans_cmd = self.dm_profile.get('answer', 'ATA')
                names = ('dmodem', 'hw')
            else:
                answerer, dialer = self.hw, self.dm
                dial_cmd = self.dm_profile.get('dial', 'ATD') + args.dial_hw
                ans_cmd = self.hw_profile.get('answer', 'ATA')
                names = ('hw', 'dmodem')
            wait_answer = in_thread(answerer.call, 'answer',
                                    timeout=args.dial_timeout, cmd=ans_cmd)
            time.sleep(0.5)
            t0 = time.time()
            dialed = dialer.call('dial', cmd=dial_cmd,
                                 timeout=args.dial_timeout)
            answered = wait_answer()
            res['connect_seconds'] = round(time.time() - t0, 1)
            res[names[0]] = {'final': answered['final'],
                             'info': answered['info']}
            res[names[1]] = {'final': dialed['final'],
                             'info': dialed['info']}
            connected = answered['final'].startswith('CONNECT') and \
                dialed['final'].startswith('CONNECT')
            if connected:
                self.data_phase(res, case)
            self.stop_call(res)
            self.diagnostics(res)
            res['verdict'] = self.verdict(res, case, connected)
        except Exception as e:      # one bad case does not stop the run
            res['verdict'] = 'error'
            res['reason'] = '%s: %s' % (type(e).__name__, e)
            try:
                self.stop_call(res)
            except Exception:       # the original error is the report
                pass
        return res

    def data_phase(self, res, case):
        """Send the test data in the two directions, and add the
        results to res."""
        count = int(case.get('bytes', self.args.bytes))
        if count <= 0:
            return
        rates = [res[n]['info'].get('connect_rate') for n in
                 ('dmodem', 'hw')]
        rates = [r for r in rates if r]
        rate = min(rates) if rates else None
        seed = int(time.time()) & 0xFFFF
        res['dm_to_hw'] = self.transfer(self.dm, self.hw, seed, count, rate)
        res['hw_to_dm'] = self.transfer(self.hw, self.dm, seed + 1, count,
                                        rate)

    def stop_call(self, res):
        """Stop the call on the two ends.  D-Modem stops first."""
        res['hangup'] = {}
        for name, end, _ in self.ends():
            res['hangup'][name] = end.call('hangup')['final']

    def diagnostics(self, res):
        """Read the statistics of the last call from the two ends."""
        res['diag'] = {}
        for name, end, profile in self.ends():
            out = []
            for cmd in profile.get('diag', []):
                r = end.call('at', cmd=cmd, timeout=10)
                out.append({'cmd': cmd, 'final': r['final'],
                            'lines': r['lines']})
            res['diag'][name] = out

    def verdict(self, res, case, connected):
        """Return 'pass' or 'fail', and put the reasons in res."""
        reasons = []
        if not connected:
            reasons.append('no connection (dmodem %s, hw %s)' % (
                res['dmodem']['final'], res['hw']['final']))
        expect = case.get('expect', {})
        mods = [m.upper() for m in expect.get('modulation', [])]
        if connected and mods:
            seen = [res[n]['info'].get('modulation') for n in
                    ('dmodem', 'hw')]
            seen = [s for s in seen if s]
            if seen and not any(s in mods for s in seen):
                reasons.append('modulation %s, expected %s' % (
                    '/'.join(seen), '/'.join(mods)))
        for key in ('dm_to_hw', 'hw_to_dm'):
            if key in res and not res[key]['ok']:
                reasons.append('%s: %d of %d bytes, %d errors (%s)' % (
                    key, res[key]['received'],
                    int(case.get('bytes', self.args.bytes)),
                    res[key]['errors'], res[key]['status']))
        low = expect.get('min_rate')
        if connected and low:
            rate = res['dmodem']['info'].get('connect_rate')
            if rate and rate < low:
                reasons.append('CONNECT %d, expected %d or more'
                               % (rate, low))
        if reasons:
            res['reason'] = '; '.join(reasons)
            return 'fail'
        return 'pass'


def summary_markdown(results, meta):
    """Return the summary table of the results, as Markdown."""
    out = ['# D-Modem hardware test', '']
    for key in ('date', 'dmodem', 'hw', 'hw_profile'):
        out.append('- %s: %s' % (key, meta.get(key, '')))
    out += ['', '| Case | Run | Result | Modulation | D-Modem | Modem |'
            ' D-Modem to modem | Modem to D-Modem | Notes |',
            '|---|---|---|---|---|---|---|---|---|']
    for r in results:
        def side(name):
            """The CONNECT text of one end."""
            s = r.get(name)
            if not s:
                return ''
            return s['info'].get('connect', s['final'])

        def data(key):
            """The data result of one direction."""
            d = r.get(key)
            if not d:
                return ''
            text = '%d B, %d err' % (d['received'], d['errors'])
            if d.get('bps'):
                text += ', %d bit/s' % d['bps']
            return text
        mods = [r[n]['info'].get('modulation', '') for n in ('dmodem', 'hw')
                if r.get(n)]
        out.append('| %s | %d | %s | %s | %s | %s | %s | %s | %s |' % (
            r['case'], r['run'], r['verdict'],
            '/'.join(m for m in mods if m), side('dmodem'), side('hw'),
            data('dm_to_hw'), data('hw_to_dm'),
            r.get('reason', '').replace('|', '/')))
    passed = sum(1 for r in results if r['verdict'] == 'pass')
    out += ['', '%d of %d runs passed.' % (passed, len(results)), '']
    return '\n'.join(out)


def write_transcripts(path, ends):
    """Write the transcripts of the ends to path, one section for each
    end."""
    with open(path, 'w') as f:
        for name, end in ends:
            f.write('== %s\n' % name)
            for line in end.call('transcript')['lines']:
                f.write(line + '\n')


def select_cases(matrix, args):
    """Return the cases of the matrix that the --case and --mode options
    select."""
    cases = matrix['cases']
    if args.case:
        cases = [c for c in cases
                 if any(fnmatch.fnmatch(c['name'], p) for p in args.case)]
    if args.mode:
        cases = [c for c in cases if c['mode'] in args.mode]
    return cases


def main(argv=None):
    """Read the command line, run the selected cases and write the
    reports.  Return 0 if all runs passed."""
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--dmodem', help='the pty of dmodemd (/dev/ttyDM0), '
                                     'or a COM port or tcp://host:port')
    hw = ap.add_mutually_exclusive_group()
    hw.add_argument('--agent', help='host:port of modem-agent.py')
    hw.add_argument('--hw-port', help='the serial port of a physical '
                                      'modem on this machine')
    ap.add_argument('--token', help='the --token of the agent')
    ap.add_argument('--hw-profile', default='conexant-hcf',
                    help='the profile of the physical modem '
                         '(default conexant-hcf)')
    ap.add_argument('--dmodem-profile', default='dmodem')
    ap.add_argument('--profiles', default=os.path.join(HERE,
                                                       'profiles.json'))
    ap.add_argument('--matrix', default=os.path.join(HERE, 'matrix.json'))
    ap.add_argument('--dial-dmodem', default='',
                    help='the number that the physical modem dials to '
                         'get to D-Modem')
    ap.add_argument('--dial-hw', default='',
                    help='the number or SIP URI that D-Modem dials to get '
                         'to the physical modem')
    ap.add_argument('--case', action='append',
                    help='run only the cases with this name (wildcards '
                         'are permitted); you can give it more than once')
    ap.add_argument('--mode', action='append',
                    help='run only the cases of this mode (v92, v90, '
                         'k56flex, v34, ...)')
    ap.add_argument('--repeat', type=int, default=1,
                    help='run each case this number of times')
    ap.add_argument('--bytes', type=int, default=20000,
                    help='test data in each direction (default 20000)')
    ap.add_argument('--dial-timeout', type=float, default=90,
                    help='seconds for the call to connect (default 90)')
    ap.add_argument('--idle', type=float, default=20,
                    help='stop the data test after this number of '
                         'seconds with no data (default 20)')
    ap.add_argument('--pause', type=float, default=5,
                    help='seconds between two calls (default 5)')
    ap.add_argument('--out', default=None,
                    help='the output folder (default '
                         'hwtest-<date>-<time>)')
    ap.add_argument('--list', action='store_true',
                    help='print the selected cases, and stop')
    ap.add_argument('--probe', action='store_true',
                    help='send the identification commands to the two '
                         'modems, write probe.json, and stop')
    ap.add_argument('-v', '--verbose', action='store_true',
                    help='print the transcripts on the console')
    args = ap.parse_args(argv)

    profiles = load_json(args.profiles)
    matrix = load_json(args.matrix)
    cases = select_cases(matrix, args)
    if args.list:
        for c in cases:
            print('%-22s mode %-8s caller %s' % (c['name'], c['mode'],
                                                 c.get('caller', 'hw')))
        return 0
    if not args.dmodem or not (args.agent or args.hw_port):
        ap.error('give --dmodem, and --agent or --hw-port')
    for need, opt in (('hw', 'dial_dmodem'), ('dmodem', 'dial_hw')):
        if not args.probe and any(c.get('caller', 'hw') == need
                                  for c in cases) and not getattr(args, opt):
            ap.error('give --%s for the cases that %s calls' %
                     (opt.replace('_', '-'), need))
    for name in (args.dmodem_profile, args.hw_profile):
        if name not in profiles:
            ap.error('no profile %s in %s' % (name, args.profiles))

    log = print if args.verbose else None
    dm = LocalEnd(args.dmodem, 'dmodem', log)
    if args.agent:
        hw_end = RemoteEnd(args.agent, 'hw', args.token)
    else:
        hw_end = LocalEnd(args.hw_port, 'hw', log)
    runner = Runner(dm, hw_end, profiles[args.dmodem_profile],
                    profiles[args.hw_profile], args)

    out = args.out or time.strftime('hwtest-%Y%m%d-%H%M%S')
    if not os.path.isdir(out):
        os.makedirs(out)
    meta = {'date': time.strftime('%Y-%m-%d %H:%M:%S'),
            'dmodem': args.dmodem, 'hw': args.agent or args.hw_port,
            'hw_profile': args.hw_profile}
    if args.probe:
        result = runner.probe()
        with open(os.path.join(out, 'probe.json'), 'w') as f:
            json.dump(result, f, indent=2)
        for name, answers in sorted(result.items()):
            for a in answers:
                print('%s %s: %s %s' % (name, a['cmd'],
                                        ' | '.join(a['lines']), a['final']))
        return 0

    results = []
    for case in cases:
        for run in range(1, args.repeat + 1):
            print('%s run %d ...' % (case['name'], run))
            sys.stdout.flush()
            r = runner.run_case(case, run)
            results.append(r)
            write_transcripts(os.path.join(
                out, '%s-%d.log' % (case['name'], run)),
                (('dmodem', dm), ('hw', hw_end)))
            print('  %s %s' % (r['verdict'], r.get('reason', '')))
            with open(os.path.join(out, 'results.json'), 'w') as f:
                json.dump({'meta': meta, 'results': results}, f, indent=2)
            if r['verdict'] != 'skipped':
                time.sleep(args.pause)
    text = summary_markdown(results, meta)
    with open(os.path.join(out, 'summary.md'), 'w') as f:
        f.write(text)
    print(text)
    dm.close()
    hw_end.close()
    bad = [r for r in results if r['verdict'] in ('fail', 'error')]
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
