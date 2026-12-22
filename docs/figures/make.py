#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
"""Write the SVG figures of the documentation.

Usage: make.py [--check]

Each module in SETS has a FIGURES dict and the folder for its files.
The script writes each figure to that folder. With --check, it writes
nothing and returns 1 if a file in the repository is not the same as
the output of its function. CI uses --check to find figures that a
person changed by hand, or that nobody made again after a change.
"""
import os
import sys

import standards

HERE = os.path.dirname(os.path.abspath(__file__))
DOCS = os.path.dirname(HERE)
# (module, output folder relative to docs/)
SETS = [(standards, "standards/fig")]


def main():
    """Write or check all figures. Return the exit status."""
    check = "--check" in sys.argv[1:]
    stale = []
    for module, folder in SETS:
        out = os.path.join(DOCS, folder)
        os.makedirs(out, exist_ok=True)
        for name, make in module.FIGURES.items():
            path = os.path.join(out, name)
            svg = make().svg()
            if check:
                old = open(path, encoding="utf-8").read() if os.path.exists(path) else ""
                if old != svg:
                    stale.append(os.path.relpath(path, DOCS))
            else:
                with open(path, "w", encoding="utf-8") as f:
                    f.write(svg)
    for path in stale:
        print(f"docs/{path} is not the output of docs/figures/make.py", file=sys.stderr)
    return 1 if stale else 0


if __name__ == "__main__":
    sys.exit(main())
