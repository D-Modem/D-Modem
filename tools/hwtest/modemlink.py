# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
"""The serial link to one modem, and the AT dialogue with it.

The hardware test (hwtest.py) and the modem agent (modem-agent.py) both
use this module.  It has no dependencies outside the Python standard
library, and it runs on Python 3.4 and later, so that it runs on a
Windows XP machine (Python 3.4.4 is the last release for XP).

A port is given as a text:

    /dev/ttyUSB0 or /dev/ttyDM0     a POSIX serial device or pty
    COM3                            a Windows COM port
    tcp://host:port                 a raw TCP socket (a serial server,
                                    or the fake modem of the tests)

A suffix ",<baud>" sets the speed (for example COM3,115200).  The
default is 115200.  The flow control is RTS/CTS on the serial ports.
"""

import os
import re
import socket
import sys
import time

VERSION = 1

# The final result codes of an AT command.
FINAL_RESULTS = ('OK', 'ERROR', 'NO CARRIER', 'BUSY', 'NO DIALTONE',
                 'NO DIAL TONE', 'NO ANSWER', 'DELAYED', 'BLACKLISTED')

# The results that end a dial or an answer.
CALL_RESULTS = ('CONNECT',) + FINAL_RESULTS

DEFAULT_BAUD = 115200


def split_port(spec):
    """Split a port text into its name and its baud rate.

    The text is "<name>" or "<name>,<baud>".  A tcp:// name keeps its
    colons."""
    name, baud = spec, DEFAULT_BAUD
    if ',' in spec:
        name, _, rate = spec.rpartition(',')
        baud = int(rate)
    return name, baud


def open_port(spec):
    """Open the port that the text spec names, and return it.

    The object that it returns has read(), write(), set_dtr() and
    close()."""
    name, baud = split_port(spec)
    if name.startswith('tcp://'):
        return TcpPort(name[len('tcp://'):])
    if sys.platform == 'win32':
        return Win32Port(name, baud)
    return PosixPort(name, baud)


class TcpPort(object):
    """A raw TCP connection that operates as a serial port."""

    def __init__(self, address):
        """Connect to address, which is "host:port"."""
        host, _, port = address.rpartition(':')
        self.sock = socket.create_connection((host, int(port)), 10)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def read(self, size, timeout):
        """Read up to size bytes.  Wait up to timeout seconds for the
        first byte.  Return b'' if no byte came."""
        self.sock.settimeout(max(timeout, 0.001))
        try:
            data = self.sock.recv(size)
        except socket.timeout:
            return b''
        if not data:
            raise IOError('the TCP port closed')
        return data

    def write(self, data):
        """Write all of data."""
        self.sock.settimeout(None)
        self.sock.sendall(data)

    def set_dtr(self, on):
        """A TCP port has no DTR.  Do nothing."""

    def close(self):
        """Close the connection."""
        self.sock.close()


class PosixPort(object):
    """A serial device or a pty on Linux, macOS, the BSDs or Haiku."""

    def __init__(self, path, baud):
        """Open path in raw mode at baud, with RTS/CTS flow control
        where the device has it."""
        import termios
        self.termios = termios
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        attrs = termios.tcgetattr(self.fd)
        iflag, oflag, cflag, lflag, ispeed, ospeed, cc = attrs
        iflag &= ~(termios.IGNBRK | termios.BRKINT | termios.PARMRK |
                   termios.ISTRIP | termios.INLCR | termios.IGNCR |
                   termios.ICRNL | termios.IXON | termios.IXOFF |
                   termios.IXANY)
        oflag &= ~termios.OPOST
        lflag &= ~(termios.ECHO | termios.ECHONL | termios.ICANON |
                   termios.ISIG | termios.IEXTEN)
        cflag &= ~(termios.CSIZE | termios.PARENB | termios.CSTOPB)
        cflag |= termios.CS8 | termios.CREAD | termios.CLOCAL
        if hasattr(termios, 'CRTSCTS'):
            cflag |= termios.CRTSCTS
        speed = getattr(termios, 'B%d' % baud, None)
        if speed is not None:
            ispeed = ospeed = speed
        cc[termios.VMIN] = 0
        cc[termios.VTIME] = 0
        try:
            termios.tcsetattr(self.fd, termios.TCSANOW,
                              [iflag, oflag, cflag, lflag, ispeed, ospeed,
                               cc])
        except termios.error:
            # Some ptys refuse the speed or the flow control.  The raw
            # mode is the necessary part.
            cflag &= ~getattr(termios, 'CRTSCTS', 0)
            termios.tcsetattr(self.fd, termios.TCSANOW,
                              [iflag, oflag, cflag, lflag, attrs[4],
                               attrs[5], cc])

    def read(self, size, timeout):
        """Read up to size bytes.  Wait up to timeout seconds for the
        first byte.  Return b'' if no byte came."""
        import select
        ready, _, _ = select.select([self.fd], [], [], max(timeout, 0))
        if not ready:
            return b''
        try:
            return os.read(self.fd, size)
        except OSError as e:
            if e.errno in (11, 35):     # EAGAIN, EWOULDBLOCK
                return b''
            raise

    def write(self, data):
        """Write all of data.  Wait while the device is full."""
        import select
        view = memoryview(data)
        while len(view):
            select.select([], [self.fd], [], 1.0)
            try:
                n = os.write(self.fd, view)
            except OSError as e:
                if e.errno in (11, 35):
                    continue
                raise
            view = view[n:]

    def set_dtr(self, on):
        """Set or clear DTR.  A pty has no DTR, so ignore the error."""
        import fcntl
        import struct
        req = getattr(self.termios, 'TIOCMBIS' if on else 'TIOCMBIC', None)
        bit = getattr(self.termios, 'TIOCM_DTR', None)
        if req is None or bit is None:
            return
        try:
            fcntl.ioctl(self.fd, req, struct.pack('I', bit))
        except (IOError, OSError):
            pass

    def close(self):
        """Close the device."""
        os.close(self.fd)


class Win32Port(object):
    """A Windows COM port, through the Win32 API (ctypes).  It runs on
    Windows XP and later."""

    def __init__(self, name, baud):
        """Open the COM port name at baud, 8N1, with RTS/CTS flow
        control and DTR on."""
        import ctypes
        from ctypes import wintypes
        self.ctypes = ctypes
        self.k32 = ctypes.WinDLL('kernel32', use_last_error=True)
        path = name if name.startswith('\\\\') else '\\\\.\\' + name
        self.k32.CreateFileW.restype = wintypes.HANDLE
        self.k32.CreateFileW.argtypes = [
            wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
            ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD,
            wintypes.HANDLE]
        handle = self.k32.CreateFileW(
            path, 0xC0000000, 0, None, 3, 0, None)  # R/W, OPEN_EXISTING
        if handle in (None, wintypes.HANDLE(-1).value):
            raise IOError('cannot open %s (Windows error %d)'
                          % (name, ctypes.get_last_error()))
        # A HANDLE object, so that ctypes passes all of its bits on a
        # 64-bit Windows.
        self.handle = wintypes.HANDLE(handle)
        # The DCB: BuildCommDCB fills it from a mode text.
        dcb = ctypes.create_string_buffer(28)
        ctypes.cast(dcb, ctypes.POINTER(wintypes.DWORD))[0] = 28
        mode = 'baud=%d parity=N data=8 stop=1 dtr=on rts=hs octs=on' % baud
        if not self.k32.BuildCommDCBW(mode, dcb):
            raise IOError('BuildCommDCB failed for %s' % name)
        if not self.k32.SetCommState(self.handle, dcb):
            raise IOError('SetCommState failed for %s' % name)
        self.timeouts = (wintypes.DWORD * 5)()
        self.k32.SetupComm(self.handle, 65536, 65536)
        self.k32.PurgeComm(self.handle, 0x000F)

    def _set_read_timeout(self, timeout):
        """Make ReadFile return when a byte comes, or after timeout
        seconds."""
        ms = max(1, int(timeout * 1000))
        t = self.timeouts
        t[0], t[1], t[2] = 0xFFFFFFFF, 0xFFFFFFFF, ms
        t[3], t[4] = 0, 0
        self.k32.SetCommTimeouts(self.handle, self.ctypes.byref(t))

    def read(self, size, timeout):
        """Read up to size bytes.  Wait up to timeout seconds for the
        first byte.  Return b'' if no byte came."""
        ctypes = self.ctypes
        self._set_read_timeout(timeout)
        buf = ctypes.create_string_buffer(size)
        got = ctypes.c_ulong(0)
        if not self.k32.ReadFile(self.handle, buf, size, ctypes.byref(got),
                                 None):
            raise IOError('ReadFile failed (Windows error %d)'
                          % ctypes.get_last_error())
        return buf.raw[:got.value]

    def write(self, data):
        """Write all of data."""
        ctypes = self.ctypes
        view = bytes(data)
        while view:
            done = ctypes.c_ulong(0)
            if not self.k32.WriteFile(self.handle, view, len(view),
                                      ctypes.byref(done), None):
                raise IOError('WriteFile failed (Windows error %d)'
                              % ctypes.get_last_error())
            view = view[done.value:]

    def set_dtr(self, on):
        """Set (on) or clear DTR."""
        self.k32.EscapeCommFunction(self.handle, 5 if on else 6)

    def close(self):
        """Close the COM port."""
        self.k32.CloseHandle(self.handle)


class Pattern(object):
    """The test data: a stream of bytes that the two ends make from the
    same seed.  It uses only letters and digits, so that no byte is a
    flow control character or the escape character of the modem."""

    ALPHABET = (b'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz'
                b'0123456789')

    def __init__(self, seed):
        """Start the stream for seed (an integer)."""
        self.state = (seed * 2654435761 + 0x9E3779B9) & 0xFFFFFFFF or 1

    def take(self, count):
        """Return the next count bytes of the stream."""
        out = bytearray(count)
        s = self.state
        alphabet = self.ALPHABET
        for i in range(count):
            # xorshift32
            s ^= (s << 13) & 0xFFFFFFFF
            s ^= s >> 17
            s ^= (s << 5) & 0xFFFFFFFF
            out[i] = alphabet[s % 62]
        self.state = s
        return bytes(out)


def parse_connect(lines):
    """Read the call data from the result lines of a dial or an answer.

    It reads V.250 reports (+MCR, +MRR, +ER, +DR), the Rockwell reports
    (CARRIER, PROTOCOL, COMPRESSION) and the CONNECT line.  It returns a
    dict.  Each key is present only when a line gave it."""
    info = {}
    for line in lines:
        m = re.match(r'\+MCR:\s*(\S+)', line)
        if m:
            info['modulation'] = m.group(1).upper()
            continue
        m = re.match(r'\+MRR:\s*(\d+)(?:\s*,\s*(\d+))?', line)
        if m:
            info['rx_rate'] = int(m.group(1))
            if m.group(2):
                info['tx_rate'] = int(m.group(2))
            continue
        m = re.match(r'\+ER:\s*(\S+)', line)
        if m:
            info['protocol'] = m.group(1).upper()
            continue
        m = re.match(r'\+DR:\s*(\S+)', line)
        if m:
            info['compression'] = m.group(1).upper()
            continue
        m = re.match(r'CARRIER\s+(\d+)(?:\s*/\s*(\d+))?', line)
        if m:
            info.setdefault('carrier', int(m.group(1)))
            continue
        m = re.match(r'PROTOCOL:\s*(.+)', line)
        if m:
            info.setdefault('protocol', m.group(1).strip().upper())
            continue
        m = re.match(r'COMPRESSION:\s*(.+)', line)
        if m:
            info.setdefault('compression', m.group(1).strip().upper())
            continue
        m = re.match(r'CONNECT(?:\s+(\d+))?(?:\s*/\s*(\d+))?(.*)', line)
        if m:
            info['connect'] = line
            if m.group(1):
                info['connect_rate'] = int(m.group(1))
            if m.group(2):
                info['connect_rate2'] = int(m.group(2))
    return info


class Modem(object):
    """The AT dialogue with one modem on an open port."""

    def __init__(self, port, name='modem', log=None):
        """Use port (from open_port).  name labels the transcript.  log,
        if given, is a function that gets each transcript line."""
        self.port = port
        self.name = name
        self.log = log
        self.buf = b''
        self.transcript = []
        self.t0 = time.time()

    def note(self, kind, text):
        """Add a line to the transcript.  kind is '<' for data to the
        modem, '>' for data from the modem, and '#' for a note."""
        stamp = time.time() - self.t0
        entry = '%9.3f %s %s %s' % (stamp, self.name, kind, text)
        self.transcript.append(entry)
        if self.log:
            self.log(entry)

    def take_transcript(self):
        """Return the transcript lines, and start a new transcript."""
        out, self.transcript = self.transcript, []
        return out

    def flush(self):
        """Discard the bytes that wait in the port."""
        self.buf = b''
        while True:
            data = self.port.read(4096, 0.05)
            if not data:
                return
            self.note('>', repr(data))

    def write_text(self, text):
        """Write text to the modem."""
        self.note('<', repr(text))
        self.port.write(text.encode('latin-1'))

    def read_line(self, deadline):
        """Return the next line that is not empty, without its CR and LF.
        Return None at the deadline (a time.time() value)."""
        while True:
            m = re.search(b'[\r\n]', self.buf)
            if m:
                line = self.buf[:m.start()]
                self.buf = self.buf[m.end():]
                if line.strip():
                    text = line.decode('latin-1').strip()
                    self.note('>', text)
                    return text
                continue
            left = deadline - time.time()
            if left <= 0:
                return None
            self.buf += self.port.read(4096, min(left, 0.5))

    def wait_final(self, timeout, finals, echo=None):
        """Read lines until a line starts with one of finals, or until
        timeout seconds pass.  Return (final, lines).  final is the
        final line, or 'TIMEOUT'.  lines has all the other lines, but
        not the echo of the command."""
        deadline = time.time() + timeout
        lines = []
        while True:
            line = self.read_line(deadline)
            if line is None:
                return 'TIMEOUT', lines
            if echo is not None and line == echo:
                echo = None
                continue
            for word in finals:
                if line == word or line.startswith(word + ' ') or \
                        line.startswith(word + '/') or \
                        (word == 'CONNECT' and line.startswith(word)):
                    return line, lines
            if line.startswith('+CME ERROR'):
                return line, lines
            lines.append(line)

    def command(self, cmd, timeout=5.0):
        """Send the AT command cmd and return (final, lines)."""
        self.flush()
        self.write_text(cmd + '\r')
        return self.wait_final(timeout, FINAL_RESULTS, echo=cmd)

    def dial(self, cmd, timeout):
        """Send the dial command cmd (for example ATDT100) and wait for
        the result.  Return (final, lines)."""
        self.flush()
        self.write_text(cmd + '\r')
        return self.wait_final(timeout, CALL_RESULTS, echo=cmd)

    def answer(self, timeout, cmd='ATA'):
        """Wait for RING, then send cmd and wait for the result.  Return
        (final, lines).  final is 'NO RING' if no RING came."""
        deadline = time.time() + timeout
        while True:
            line = self.read_line(deadline)
            if line is None:
                return 'NO RING', []
            if line == 'RING' or line.startswith('RING '):
                break
        self.write_text(cmd + '\r')
        return self.wait_final(max(deadline - time.time(), 5.0),
                               CALL_RESULTS, echo=cmd)

    def escape(self, guard=1.2):
        """Go from data mode to command mode with "+++" and the guard
        times.  Return True if the modem gave OK."""
        time.sleep(guard)
        self.buf = b''
        self.note('<', "'+++'")
        self.port.write(b'+++')
        final, _ = self.wait_final(guard + 3.0, FINAL_RESULTS)
        return final == 'OK' or final.startswith('NO CARRIER')

    def hangup(self, guard=1.2):
        """Stop the call.  Try "+++" and ATH.  If the modem does not
        obey, drop DTR for one second.  Return the final result of
        ATH."""
        in_command = self.escape(guard)
        if not in_command:
            self.note('#', 'no OK after +++, DTR drop')
            self.port.set_dtr(False)
            time.sleep(1.0)
            self.port.set_dtr(True)
            time.sleep(0.5)
        final, _ = self.command('ATH0', 10.0)
        if final != 'OK':
            final, _ = self.command('ATH0', 10.0)
        return final

    def send_pattern(self, seed, count, chunk=256):
        """Send count bytes of the stream for seed.  Return the number of
        seconds that the writes took."""
        pat = Pattern(seed)
        self.note('#', 'send %d bytes, seed %d' % (count, seed))
        start = time.time()
        left = count
        while left > 0:
            n = min(chunk, left)
            self.port.write(pat.take(n))
            left -= n
        return time.time() - start

    def recv_pattern(self, seed, count, timeout, idle=20.0):
        """Receive the stream for seed and compare it.  Stop when count
        bytes came, after timeout seconds, or after idle seconds with
        no byte.  Return a dict: received, errors (bytes that are
        different), first_error (an offset or None), seconds (from the
        first byte to the last byte) and status."""
        pat = Pattern(seed)
        got = 0
        errors = 0
        first_error = None
        first_t = last_t = None
        tail = b''
        start = time.time()
        deadline = start + timeout
        status = 'ok'
        data = self.buf
        self.buf = b''
        while got < count:
            if not data:
                now = time.time()
                if now >= deadline:
                    status = 'timeout'
                    break
                if now - (last_t or start) > idle:
                    status = 'idle'
                    break
                data = self.port.read(4096, min(deadline - now, 0.5))
                if not data:
                    continue
            if got == 0:
                # The LF (or CR LF) after the CONNECT line can wait in
                # the buffer.  The stream has no CR or LF, so drop them.
                data = data.lstrip(b'\r\n')
                if not data:
                    continue
            now = time.time()
            if first_t is None:
                first_t = now
            last_t = now
            data = data[:count - got]
            want = pat.take(len(data))
            for a, b in zip(data, want):
                if a != b:
                    if first_error is None:
                        first_error = got
                    errors += 1
                got += 1
            tail = (tail + data)[-64:]
            data = b''
        if b'NO CARRIER' in tail:
            status = 'no carrier'
        seconds = (last_t - first_t) if first_t and last_t else 0.0
        result = {'received': got, 'errors': errors,
                  'first_error': first_error, 'seconds': seconds,
                  'status': status}
        self.note('#', 'received %d of %d bytes, %d errors, %s'
                  % (got, count, errors, status))
        return result
