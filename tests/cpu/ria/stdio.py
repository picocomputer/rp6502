#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

import subprocess

import rp6502
from rp6502_asm import (API_A, API_X, O_RDONLY, O_RDWR, OP_ATTR_GET,
                        OP_CLOSE, OP_EXIT, OP_OPEN, OP_READ_XSTACK,
                        OP_WRITE_XSTACK, XSTACK, Asm)
from rp6502_rom import main, rom, script

EXIT_CODE = 3
EXIT = 0x10  # zero page byte that holds the OR of the close results
ERR = "err\n"
EOF = "eof\n"
INPUT = "a\rbb\r"
# core/com/console.c follows each line read from stdin with a newline, whether a
# carriage return or a line feed ended the line in the input.
OUTPUT = "a\nbb\n" + EOF
# TTY_INPUT holds a 0x03. stdin on a pipe is a stream, where 0x03 is an
# ordinary byte that raises no SIGINT, so the SIGINT attribute is still clear
# when tty_pipe reads it before it exits.
ATTR_SIGINT = 0x08
TTY_FD = 0x0200
TTY_INPUT = "raw \x03 bytes."
TTY_END = "."
TTY_EXIT_CODE = 7
TTY_EXIT_SIGINT = 9


def write_str(p, fd, s):
    for c in reversed(s.encode("latin-1")):
        p.push(c)
    p.call_a(OP_WRITE_XSTACK, fd)


def prog():
    """Writes ERR to stderr and copies stdin to stdout. At end of file it
    writes EOF and exits with EXIT_CODE."""
    p = Asm()
    write_str(p, 2, ERR)

    p.symbol("next")
    p.push(0)
    p.push(1)
    p.call_a(OP_READ_XSTACK, 0)
    p.tax()
    with p.branch("beq"):
        p.lda_abs(XSTACK)
        p.sta_abs(XSTACK)
        p.call_a(OP_WRITE_XSTACK, 1)
        p.jmp_abs("next")
    write_str(p, 1, EOF)
    p.store(API_A, EXIT_CODE)
    p.store(API_X, 0)
    p.call(OP_EXIT)
    p.stp()
    return p


def prog_tty_pipe():
    """Copies TTY: to stdout a byte at a time up to TTY_END, then exits with
    TTY_EXIT_SIGINT if SIGINT was raised, else TTY_EXIT_CODE."""
    p = Asm()
    p.push_str("TTY:")
    p.lda_imm(O_RDONLY)
    p.sta_abs(API_A)
    p.call(OP_OPEN)
    p.sta_abs(TTY_FD)

    p.symbol("poll")
    p.push(0)
    p.push(1)
    p.lda_abs(TTY_FD)
    p.sta_abs(API_A)
    p.call(OP_READ_XSTACK)
    p.tax()
    with p.branch("beq"):
        p.lda_abs(XSTACK)
        p.sta_abs(TTY_FD + 1)
        p.sta_abs(XSTACK)
        p.call_a(OP_WRITE_XSTACK, 1)
        p.lda_abs(TTY_FD + 1)
        p.cmp_imm(ord(TTY_END))
        with p.branch("bne"):
            p.lda_abs(TTY_FD)
            p.sta_abs(API_A)
            p.call(OP_CLOSE)
            p.call_a(OP_ATTR_GET, ATTR_SIGINT)
            p.tax()
            with p.branch("beq"):
                p.store(API_A, TTY_EXIT_SIGINT)
                p.store(API_X, 0)
                p.call(OP_EXIT)
                p.stp()
            p.store(API_A, TTY_EXIT_CODE)
            p.store(API_X, 0)
            p.call(OP_EXIT)
            p.stp()
    p.jmp_abs("poll")
    return p


def test_stdio():
    """stdin, stdout and stderr on pipes, then TTY: on a pipe."""
    cmd = rp6502.Emu.command("--headless", "--phi2", "0", rom("stdio"))
    r = subprocess.run(cmd, input=INPUT, capture_output=True, text=True,
                       timeout=60)
    for name, got, want in (("stdout", r.stdout, OUTPUT),
                            ("stderr", r.stderr, ERR),
                            ("exit code", r.returncode, EXIT_CODE)):
        assert got == want, f"{name} {got!r}, expected {want!r}"

    cmd = rp6502.Emu.command("--headless", "--phi2", "0", rom("tty_pipe"))
    r = subprocess.run(cmd, input=TTY_INPUT, capture_output=True, text=True,
                       timeout=60)
    for name, got, want in (("TTY: stdout", r.stdout, TTY_INPUT),
                            ("TTY: exit code", r.returncode, TTY_EXIT_CODE)):
        assert got == want, f"{name} {got!r}, expected {want!r}"


def prog_close():
    """Closes stdout, then shows it closed: a write to 1 fails, 3 and 4 were
    never open, and an open of CON:1 lands on 1, the lowest free descriptor,
    where it writes "ok". Exits with the OR of what each step got wrong."""
    p = Asm()
    p.store(EXIT, 0)

    def wrong_unless(want):
        # A is the low byte of the result; anything but want is an error.
        p.cmp_imm(want)
        with p.branch("beq"):
            p.inc_abs(EXIT)

    p.call_a(OP_CLOSE, 1)
    wrong_unless(0)
    write_str(p, 1, "lost\n")
    wrong_unless(0xFF)
    for fd in (3, 4):
        p.call_a(OP_CLOSE, fd)
        wrong_unless(0xFF)
    p.push_str("CON:1")
    p.call_a(OP_OPEN, O_RDWR)
    wrong_unless(1)
    write_str(p, 1, "ok\n")
    p.lda_abs(EXIT)
    p.sta_abs(API_A)
    p.store(API_X, 0)
    p.call(OP_EXIT)
    p.stp()
    return p


CLOSE_SCRIPT = r"""
# close() of a console descriptor really closes it, and the console opens
# again on the lowest free descriptor.

wait exit
expect exit 0
expect-not "lost"
expect "ok\n"
"""


def test_close_console():
    script(CLOSE_SCRIPT, rom("close"))


ROMS = {"stdio": prog, "close": prog_close, "tty_pipe": prog_tty_pipe}
TESTS = {"stdio": test_stdio,
         "close_console": test_close_console}
main(globals())
