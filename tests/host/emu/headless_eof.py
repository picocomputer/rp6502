#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""A pipe that ends without a newline, read with no window. The program copies
each line to stdout and writes "eof" at end of file, so the unfinished line
still arrives. A pipe is no terminal, so the line editor types plainly. An
empty pipe gives the waiting read no bytes, not an empty line."""

import subprocess

import rp6502
from rp6502_rom import main


def test_headless_eof():
    r = subprocess.run(rp6502.Emu.command("--headless"), input="bb",
                       capture_output=True, text=True, timeout=60)
    assert r.stdout == "bb\neof\n", f"stdout was {r.stdout!r}"
    r = subprocess.run(rp6502.Emu.command("--headless"), input="",
                       capture_output=True, text=True, timeout=60)
    assert r.stdout == "eof\n", f"empty: stdout was {r.stdout!r}"


def test_headless_frames():
    """--frames ends a run whose program waits on a pipe that stays open, and
    leaves the exit code of a program that ends in time alone."""
    # catches: a wait for input that keeps the frame limit from being reached
    for phi2 in ("8000", "0"):
        with subprocess.Popen(
                rp6502.Emu.command("--headless", "--phi2", phi2, "--frames", "30"),
                stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                stderr=subprocess.PIPE, text=True) as p:
            try:
                p.stdin.write("bb\n")
                p.stdin.flush()
                code = p.wait(timeout=60)
            finally:
                p.kill()
            out, err = p.stdout.read(), p.stderr.read()
        assert code == 124, f"exit code was {code}"
        assert out == "bb\n", f"stdout was {out!r}"
        assert "still running after 30 frames" in err, f"stderr was {err!r}"
    ended = [subprocess.run(rp6502.Emu.command("--headless", *frames), input="",
                            capture_output=True, text=True, timeout=60)
             for frames in ((), ("--frames", "600"))]
    assert ended[0].returncode == ended[1].returncode != 124, ended
    assert ended[1].stdout == "eof\n", f"stdout was {ended[1].stdout!r}"


TESTS = {"headless_eof": test_headless_eof,
         "headless_frames": test_headless_frames}
main(globals())
