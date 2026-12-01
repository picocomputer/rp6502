#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
#
# stamp.py --version <the build's version> --out <mister_stamp_pkg.sv>
#
# Writes mister_stamp_pkg, the OSD's version line, VERSION_CONF, a text
# line on the root page between gen/version.py's TITLE_CONF and DOCS_CONF.
# It is a package of its own because version.py, like every generator,
# takes nothing from CMake, and the version is CMake's to give
# (src/host/mister/CMakeLists.txt). The text must pass version.py's
# osd_text, as every OSD text line does. The file is written only when its
# bytes change, so the export, and the fit after it, run again only for a
# new version.
#
# The exported tree carries the package in rtl/, so the branch mister
# holds the release's version and a rebuild of it with Quartus alone shows
# the same line.

import argparse

import build

version = build.load_module(build.ROOT / "src/host/mister/gen/version.py",
                            "mister_version")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    conf = version.osd_text(a.version, "the OSD's version")
    with build.open_text(a.out) as f:
        f.write("// Written by src/host/mister/gen/stamp.py from the "
                "build's version -- do not edit.\n")
        f.write("package mister_stamp_pkg;\n")
        f.write(f"localparam VERSION_CONF = \"{conf}\";\n")
        f.write("endpackage\n")


if __name__ == "__main__":
    main()
