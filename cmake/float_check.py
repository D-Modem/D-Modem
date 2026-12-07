#!/usr/bin/env python3
#
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
#
#    float_check.py - the project's C and C++ sources name their floating
#                     point types f32 and f64 (include/dm_types.h), not
#                     float and double
#
#    usage: float_check.py SOURCE_DIR [FILE...]
#
#    Without FILEs, the sources are git's tracked *.c, *.cpp, *.h and
#    *.hpp (or, outside a git checkout, those under the source
#    directories).  Prints each float or double in the code as file:line
#    and exits 1 if there are any.  Comments, strings and character
#    constants are not code.
#
#    The files of KEEP have the standard names: the public headers, which
#    must not give their users our short names, and the modules built
#    inside another project's tree (docs/floating-point.md).
#

import os
import re
import subprocess
import sys

DIRS = ('core', 'dsp', 'frontend', 'include', 'link', 'platforms')
EXTS = ('.c', '.cpp', '.h', '.hpp')
KEEP = ('include/dm_types.h', 'frontend/dmodemd/dmodem.h',
        'frontend/asterisk/', 'frontend/freeswitch/', 'frontend/pbx/')
TOK = re.compile(r'''
    (?P<lc>//[^\n]*)
  | (?P<bc>/\*.*?\*/)
  | (?P<raw>R"(?P<d>[^()\\ ]{0,16})\(.*?\)(?P=d)")
  | (?P<str>"(?:\\.|[^"\\\n])*")
  | (?P<chr>'(?:\\.|[^'\\\n])*')
  | (?P<id>[A-Za-z_][A-Za-z_0-9]*)
''', re.S | re.X)
NAMES = {'float': 'f32', 'double': 'f64'}


def found(text):
    """the (line, name) of each float and double in the code of text"""
    out = []
    for m in TOK.finditer(text):
        if m.lastgroup == 'id' and m.group() in NAMES:
            out.append((text.count('\n', 0, m.start()) + 1, m.group()))
    return out


def sources(root):
    """the project's C and C++ sources, relative to root"""
    try:
        out = subprocess.run(['git', 'ls-files', '--'] +
                             ['*' + e for e in EXTS], cwd=root,
                             capture_output=True, text=True, check=True)
        files = out.stdout.split()
        if files:
            return files
    except (OSError, subprocess.CalledProcessError):
        pass
    files = []
    for d in DIRS:
        for top, _, names in os.walk(os.path.join(root, d)):
            files += [os.path.relpath(os.path.join(top, f), root)
                      for f in names if f.endswith(EXTS)]
    return sorted(files)


def main():
    """checks the files; the exit status"""
    if len(sys.argv) < 2:
        print('usage: float_check.py SOURCE_DIR [FILE...]')
        return 2
    root = sys.argv[1]
    files = sys.argv[2:] or sources(root)
    bad = 0
    for f in files:
        if f.replace(os.sep, '/').startswith(KEEP):
            continue
        with open(os.path.join(root, f), errors='replace') as fp:
            text = fp.read()
        for line, name in found(text):
            print(f'{f}:{line}: {name}: use {NAMES[name]} (dm_types.h)')
            bad += 1
    if bad:
        print(f'{bad} float or double in {len(files)} files')
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
