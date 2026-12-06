#!/usr/bin/env python3
"""Look for the ZyX and V.34 tables of D-Modem in a ZyXEL firmware image.

Usage: tools/zyxel-check-tables.py IMAGE [IMAGE ...]

The tool reads the tables in dsp/zyx_tables.cpp, dsp/v34_tables.cpp and
dsp/v34_data.cpp. It writes each table in the format of the ZyXEL 68000
firmware and searches the image for these bytes. "found" means that the
firmware has the same table, value for value.

The ZyXEL formats (Elite 2864I V.90 server build 2.01D, EIDA201D.BIN):
- ZyX points: 2 signed bytes for each point (x, y).
- The ZyX ring table: 4096 big-endian words. The ring of symbol k is in
  bits (5 + 2k) mod 16 and the next bit, with bit 0 after bit 15 (the firmware rotates the word right by 2 before
  each symbol and reads bits 3 and 4).
- V.34 b, M (no shaping) and M (shaping): bytes, one row of 8 for each
  rate (N * 2400 bit/s, then N * 2400 + 200 with the auxiliary channel),
  one column for each symbol rate, 0xFF where the rate does not exist.
- V.34 J and P - 1: one big-endian word for each symbol rate.

The firmware images are not in this repository. They are in the project
files (firmware/zyxel/).
"""
import os
import re
import struct
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')


def source(path):
    """Return the text of a file of the repository."""
    with open(os.path.join(ROOT, path)) as fh:
        return fh.read()


def c_array(text, name):
    """Return the text between the braces of the C array name."""
    i = text.index(name + '[')
    i = text.index('{', i)
    depth = 0
    for j in range(i, len(text)):
        if text[j] == '{':
            depth += 1
        elif text[j] == '}':
            depth -= 1
            if depth == 0:
                return text[i + 1:j]
    raise ValueError(name)


def pairs(body):
    """Return the (x, y) pairs of a cplx array body."""
    return [(int(x), int(y)) for x, y in re.findall(r'\{\s*(-?\d+)\s*,\s*(-?\d+)\s*\}', body)]


def triples_by_baud(body):
    """Return the {b, m_min, m_exp} rows of a v34_rate array, one list for each symbol rate."""
    out = []
    depth = 0
    start = 0
    for j, ch in enumerate(body):
        if ch == '{':
            depth += 1
            if depth == 1:
                start = j + 1
        elif ch == '}':
            depth -= 1
            if depth == 0:
                row = body[start:j]
                out.append([tuple(int(v) for v in t)
                            for t in re.findall(r'\{\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\}', row)])
    return out


def points_bytes(pts):
    """Return the ZyXEL bytes of a point table."""
    return b''.join(struct.pack('bb', x, y) for x, y in pts)


def rings_bytes(rings):
    """Return the ZyXEL words of the ring table."""
    out = []
    for v in rings:
        w = 0
        for k in range(8):
            f = ((v >> (2 * k)) & 3) << ((5 + 2 * k) % 16)
            w |= (f | f >> 16) & 0xFFFF
        out.append(struct.pack('>H', w))
    return b''.join(out)


def v34_bytes(rates, aux, field):
    """Return the ZyXEL rows of field (0 b, 1 m_min, 2 m_exp) of the V.34 tables."""
    out = bytearray()
    for n in range(14):
        for tbl in (rates, aux):
            row = bytearray()
            for baud in range(6):
                r = tbl[baud][n] if n < len(tbl[baud]) else (0, 0, 0)
                row.append(r[field] if r[0] else 0xFF)
            out += row + b'\xff\xff'
    return bytes(out)


def tables():
    """Return [(name, bytes)] of the tables of D-Modem in the ZyXEL format."""
    zyx = source('dsp/zyx_tables.cpp')
    v34 = source('dsp/v34_tables.cpp')
    out = []
    for name in ('zyx_points_32', 'zyx_points_64', 'zyx_points_128', 'zyx_points_256', 'zyx_points_19200'):
        out.append((name, points_bytes(pairs(c_array(zyx, name)))))
    rings = [int(v, 0) for v in re.findall(r'0x[0-9a-fA-F]+|\b\d+\b', c_array(zyx, 'zyx_rings'))]
    out.append(('zyx_rings', rings_bytes(rings)))
    rates = triples_by_baud(c_array(v34, 'v34_rates'))
    aux = triples_by_baud(c_array(v34, 'v34_aux_rates'))
    out.append(('v34 b (Table 10, with aux)', v34_bytes(rates, aux, 0)))
    out.append(('v34 M without shaping', v34_bytes(rates, aux, 1)))
    out.append(('v34 M with shaping', v34_bytes(rates, aux, 2)))
    bauds = re.findall(r'\{\s*\d+,\s*\d+,\s*\d+,\s*\{[^}]*\},\s*\{[^}]*\},\s*(\d+),\s*(\d+)\s*\}',
                       c_array(v34, 'v34_bauds'))
    out.append(('v34 J', b''.join(struct.pack('>h', int(j)) for j, p in bauds)))
    out.append(('v34 P - 1', b''.join(struct.pack('>h', int(p) - 1) for j, p in bauds)))
    return out


def main():
    """Check each image."""
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    tb = tables()
    bad = 0
    for path in sys.argv[1:]:
        with open(path, 'rb') as fh:
            d = fh.read()
        print(path)
        for name, b in tb:
            i = d.find(b)
            if i >= 0:
                print('  %-28s found at file 0x%05X (%d bytes)' % (name, i, len(b)))
            else:
                print('  %-28s not found' % name)
                bad += 1
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
