#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

import os
import shutil
from pathlib import Path

from rp6502_asm import (API_A, API_X, OP_ARGV, OP_ATTR_GET, OP_ATTR_SET,
                        OP_DROP_XSTACK, OP_EXEC, OP_EXIT, XSTACK, Asm, putc,
                        putnib, puthex)
from rp6502_rom import main, rom, script, work_dir

ATTR_LAUNCHER = 0x06
ATTR_EXIT_CODE = 0x07
# The ROMs EXEC each other by drive paths relative to their own folder,
# which each test makes the working directory.
CHILD = "child.rp6502"
CHILD_EXIT = 7
WAITER = "waiter.rp6502"


def in_roms():
    """Moves to the folder of the ROMs, where CHILD and WAITER are."""
    os.chdir(Path(rom("launcher")).parent)


def exit_with(p, code):
    p.store(API_A, code)
    p.store(API_X, 0)
    p.call(OP_EXIT)
    p.stp()


def launcher_prog(child=CHILD):
    p = Asm()
    p.jmp_abs("main")
    p.use(putc, putnib, puthex)
    p.symbol("main")

    # The launcher is never given arguments, so ARGV returns a table of four
    # bytes and then argv[0] alone.
    p.say("launcher ")
    p.call(OP_ARGV)
    p.ldx_imm(4)
    p.symbol("table")
    p.lda_abs(XSTACK)
    p.dex()
    p.bne("table")
    p.symbol("argv0")
    p.lda_abs(XSTACK)
    with p.branch("beq"):
        p.jsr_abs("putc")
        p.bra("argv0")
    p.say("\n")

    p.call_a(OP_ATTR_GET, ATTR_LAUNCHER)
    p.tax()
    p.beq("first")
    # Both bytes of the exit code, high first.
    p.say("back ")
    p.call_a(OP_ATTR_GET, ATTR_EXIT_CODE)
    p.pha()
    p.txa()
    p.jsr_abs("puthex")
    p.pla()
    p.jsr_abs("puthex")
    p.say("\n")
    exit_with(p, 0)

    p.symbol("first")
    p.pushl(1)
    p.call_a(OP_ATTR_SET, ATTR_LAUNCHER)
    # The child's argv is CHILD and "exec": two offsets and a zero, then the
    # strings.
    p.push_str("exec")
    p.push_str(child)
    p.pushw(0)
    p.pushw(6 + len(child) + 1)
    p.pushw(6)
    p.call(OP_EXEC)
    exit_with(p, 1)
    return p


def waiter_prog():
    p = Asm()
    p.jmp_abs("main")
    p.use(putc)
    p.symbol("main")
    p.say("waiting\n")
    p.symbol("forever")
    p.bra("forever")
    return p


def child_prog():
    p = Asm()
    p.jmp_abs("main")
    p.use(putc)
    p.symbol("main")

    # The second offset in ARGV's table is 0 when there is no argv[1].
    p.call(OP_ARGV)
    p.lda_abs(XSTACK)
    p.lda_abs(XSTACK)
    p.lda_abs(XSTACK)
    p.ora_abs(XSTACK)
    p.bne("again")
    p.say("child\n")
    exit_with(p, CHILD_EXIT)

    p.symbol("again")
    p.call(OP_DROP_XSTACK)
    p.say("child exec\n")
    p.push_str(CHILD)
    p.pushw(0)
    p.pushw(4)
    p.call(OP_EXEC)
    exit_with(p, 1)
    return p


CHAIN_SCRIPT = r"""
# The launcher prints its argv[0] each time it starts. The first time, it runs
# the child, which runs itself once more and exits 7; then the launcher is back.

wait "launcher "
wait "/launcher.rp6502\nchild exec\nchild\nlauncher "
wait "/launcher.rp6502\nback 0007\n"
wait exit
expect exit 0
run 10
expect-not "launcher"

# Loaded by a relative path, it has its absolute one when it comes back.
load "launcher.rp6502"
wait "launcher "
wait "/launcher.rp6502\nchild exec\nchild\nlauncher "
wait "/launcher.rp6502\nback 0007\n"
wait exit
expect exit 0
"""

NODRIVE_SCRIPT = r"""
# Started from a folder no drive path can name, the code page holding none
# of its characters, the launcher is the null drive's ROM, and it comes back
# by its ":name".

wait "launcher :launcher.rp6502\nchild exec\nchild\nlauncher :launcher.rp6502\nback 0007\n"
wait exit
expect exit 0

# A ROM loaded from a drive leaves the machine with no ROM on no drive, so
# its savestate names none.
load "waiter.rp6502"
wait "waiting\n"
state save "nodrive.state"
"""

DRIVE_STATE_SCRIPT = r"""
# That savestate loads where the ROM started from its drive and no ROM on
# no drive ever was.

wait "waiting\n"
state load "nodrive.state"
run 10
"""


def test_chain():
    here = work_dir()
    unnamed = here / "日本"
    in_roms()
    script(CHAIN_SCRIPT, rom("launcher"))
    # The folder is POSIX only, as in the libretro core's test. The test's
    # own folder holds the ROMs the launcher EXECs and loads, so the
    # savestate is written there and not among the shared ROMs.
    if os.name != "nt":
        unnamed.mkdir(exist_ok=True)
        shutil.copy(rom("launcher"), unnamed / "launcher.rp6502")
        for name in (CHILD, WAITER):
            shutil.copy(Path(rom("launcher")).parent / name, here / name)
        os.chdir(here)
        script(NODRIVE_SCRIPT, str(unnamed / "launcher.rp6502"))
        script(DRIVE_STATE_SCRIPT, WAITER)


QUIT_SCRIPT = r"""
# Alt-F4 in a launcher's child exits it as exit(-1), and the launcher is back
# with the code, 65535, not the 7 of the ROM that exited before. In the
# launcher itself, Alt-F4 is an ordinary key.

wait exit
expect exit 7
load "waitlaunch.rp6502"
wait "waiting\n"
key f4+alt
wait "back FFFF\n"
wait exit
expect exit 0
"""


def test_quit():
    in_roms()
    script(QUIT_SCRIPT, rom("child"))


BREAK_SCRIPT = r"""
# A break ends the launcher chain: the launcher does not come back.

wait "waiting\n"
sys break
run 10
expect-not "back"
"""


def test_break():
    in_roms()
    script(BREAK_SCRIPT, rom("waitlaunch"))


ROMS = {"launcher": launcher_prog, "child": child_prog, "waiter": waiter_prog,
        "waitlaunch": lambda: launcher_prog(WAITER)}
TESTS = {"chain": test_chain, "chain_quit": test_quit, "chain_break": test_break}
main(globals())
