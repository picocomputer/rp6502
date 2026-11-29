#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

"""SAVE: in the shipped emulator, from its command line: Game.RP6502's
volume is Game.sav beside it, and what one run writes the next reads.
--save-file puts the volume in the file it names instead. A .sav that holds
no volume stops the start: the reason on stderr and exit code 1. What SAVE:
does as a drive is tests/cpu/fs/test_save.c's. ctest gives this test no
--save-file (NO_SAVE_FILE)."""

import shutil
import subprocess

import rp6502
from rp6502_asm import (API_A, API_ERRNO, API_X, OP_CLOSE, OP_EXIT, OP_OPEN,
                        OP_READ_XSTACK, OP_WRITE_XSTACK, O_CREAT, O_RDONLY,
                        O_TRUNC, O_WRONLY, XSTACK, Asm, putc, puthex, putnib)
from rp6502_rom import main, rom, work_dir

TMP = 0x0200
FD = 0x0201


def common(p):
    p.jmp_abs("main")
    p.use(putc, putnib, puthex)

    # A call's result as X then A in hex, then errno.
    p.symbol("result")
    p.sta_abs(TMP)
    p.txa()
    p.jsr_abs("puthex")
    p.lda_abs(TMP)
    p.jsr_abs("puthex")
    p.say(" ")
    p.lda_abs(API_ERRNO)
    p.jsr_abs("puthex")
    p.say("\r\n")
    p.rts()

    p.symbol("main")


def exit0(p):
    p.store(API_A, 0)
    p.store(API_X, 0)
    p.call(OP_EXIT)
    p.stp()


def quiet():
    p = Asm()
    common(p)
    exit0(p)
    return p


def writer():
    p = Asm()
    common(p)
    p.push_str("SAVE:/x")
    p.store(API_A, O_WRONLY | O_CREAT | O_TRUNC)
    p.call(OP_OPEN)
    p.sta_abs(FD)
    p.push(ord("i"))
    p.push(ord("h"))
    p.lda_abs(FD)
    p.sta_abs(API_A)
    p.say("write ")
    p.call(OP_WRITE_XSTACK)
    p.jsr_abs("result")
    p.lda_abs(FD)
    p.sta_abs(API_A)
    p.say("close ")
    p.call(OP_CLOSE)
    p.jsr_abs("result")
    exit0(p)
    return p


def reader():
    p = Asm()
    common(p)
    p.push_str("SAVE:/x")
    p.store(API_A, O_RDONLY)
    p.call(OP_OPEN)
    p.sta_abs(FD)
    p.push(0)
    p.push(8)
    p.lda_abs(FD)
    p.sta_abs(API_A)
    p.call(OP_READ_XSTACK)
    # Each read of XSTACK takes the next byte off the xstack.
    p.say("read ")
    p.lda_abs(XSTACK)
    p.jsr_abs("putc")
    p.lda_abs(XSTACK)
    p.jsr_abs("putc")
    p.say("\r\n")
    exit0(p)
    return p


def wrote(e):
    e.cmd('wait "write 0002 00\\r\\nclose 0000 00\\r\\n"')
    e.cmd('wait exit')
    e.cmd('expect exit 0')


def test_savedrive():
    here = work_dir() / "sav"
    shutil.rmtree(here, ignore_errors=True)
    here.mkdir(parents=True)
    game = here / "Game.RP6502"

    shutil.copy(rom("savewrite"), game)
    with rp6502.Emu(str(game)) as e:
        wrote(e)
    sav = (here / "Game.sav").read_bytes()
    if not sav or len(sav) % 512 or b"hi" not in sav:
        raise AssertionError(f"Game.sav holds {len(sav)} bytes")

    shutil.copy(rom("saveread"), game)
    with rp6502.Emu(str(game)) as e:
        e.cmd('wait "read hi\\r\\n"')
        e.cmd('wait exit')
        e.cmd('expect exit 0')

    # --save-file names the volume, away from the ROM, and Game.sav is left
    # as it was.
    named = here / "named" / "Other.sav"
    named.parent.mkdir()
    shutil.copy(rom("savewrite"), game)
    with rp6502.Emu("--save-file", str(named), str(game)) as e:
        wrote(e)
    if (here / "Game.sav").read_bytes() != sav:
        raise AssertionError("--save-file wrote Game.sav")
    if b"hi" not in named.read_bytes():
        raise AssertionError(f"{named.name} holds no save")

    # A .sav that is no volume stops the start, and is left as it was.
    bad = here / "Bad.sav"
    bad.write_bytes(b"high score 1000\n")
    shutil.copy(rom("savequiet"), here / "Bad.rp6502")
    r = subprocess.run(rp6502.Emu.command("--headless", str(here / "Bad.rp6502")),
                       capture_output=True, text=True)
    assert (r.returncode, r.stderr) == (1, "rp6502-emu: ?Save file invalid\n"), r
    if bad.read_bytes() != b"high score 1000\n":
        raise AssertionError("Bad.sav was written")


ROMS = {"savequiet": quiet, "savewrite": writer, "saveread": reader}
TESTS = {"savedrive": test_savedrive}
main(globals())
