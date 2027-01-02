#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
#
# fit_key.py <out> <base> <file or folder>...
#
# Writes to <out> a checksum of everything a fit is made from: the name,
# from <base>, and the bytes of each file, those of a folder at any depth.
# Two builds with one key have the same bitstream, so CI fits only once for
# each.

import hashlib
import os
import sys
from pathlib import Path


def main():
    out, base, *inputs = sys.argv[1:]
    files = set()
    for item in map(Path, inputs):
        if item.is_dir():
            files.update(p for p in item.rglob("*") if p.is_file())
        elif item.is_file():
            files.add(item)
        else:
            sys.exit(f"fit_key.py: no {item}")
    key = hashlib.sha256()
    names = {Path(os.path.relpath(f, base)).as_posix(): f for f in files}
    for name in sorted(names):
        data = names[name].read_bytes()
        key.update(f"{name}\0{len(data)}\0".encode())
        key.update(data)
    Path(out).write_text(key.hexdigest() + "\n", encoding="ascii")


main()
