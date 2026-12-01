#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

"""SAVE: in the shipped emulator, from its command line: Game.RP6502's
volume is Game.sav beside it, and what one run writes the next reads.
--save-file puts the volume in the file it names instead. A .sav that holds
no volume stops the start: the reason on stderr and exit code 1. What SAVE:
does as a drive is tests/cpu/fs/test_save.c's. ctest gives savedrive no
--save-file (NO_SAVE_FILE). savecp takes a savestate with a file open on
SAVE: that is named in code page 850. savetwo runs two emulators at once,
each with a SAVE: of its own."""

import shutil
import subprocess

import rp6502
from rp6502_asm import (API_A, API_ERRNO, API_X, OP_ATTR_SET, OP_CLOSE,
                        OP_EXIT, OP_OPEN, OP_READ_XSTACK, OP_WRITE_XSTACK,
                        O_CREAT, O_RDONLY, O_TRUNC, O_WRONLY, XSTACK, Asm, putc,
                        puthex, putnib)
from rp6502_rom import main, rom, script, work_dir

TMP = 0x0200
FD = 0x0201
GO = 0x0202

ATTR_CODE_PAGE = 0x02
# 0x9B is o-slash in 850 and the cent sign in 437, the page the machine
# starts in, so the name is another name in either page.
CP_PATH = b"SAVE:/\x9b.dat"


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
    write_x(p)
    exit0(p)
    return p


def fresh():
    """Opens SAVE:/x to read, which an empty SAVE: refuses, then writes
    it."""
    p = Asm()
    common(p)
    p.push_str("SAVE:/x")
    p.store(API_A, O_RDONLY)
    p.say("open ")
    p.call(OP_OPEN)
    p.jsr_abs("result")
    write_x(p)
    exit0(p)
    return p


def write_x(p):
    """Writes "hi" to SAVE:/x."""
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


def cp_reader():
    """In code page 850, writes "hi" to CP_PATH, opens it to read and says
    ready. GO poked to 1 puts 437 in force, and to 2 reads what it opened."""
    p = Asm()
    common(p)
    p.store(GO, 0)
    p.pushw(850)
    p.call_a(OP_ATTR_SET, ATTR_CODE_PAGE)
    p.push_str(CP_PATH)
    p.store(API_A, O_WRONLY | O_CREAT | O_TRUNC)
    p.call(OP_OPEN)
    p.sta_abs(FD)
    p.push(ord("i"))
    p.push(ord("h"))
    p.lda_abs(FD)
    p.sta_abs(API_A)
    p.call(OP_WRITE_XSTACK)
    p.lda_abs(FD)
    p.sta_abs(API_A)
    p.call(OP_CLOSE)
    p.push_str(CP_PATH)
    p.store(API_A, O_RDONLY)
    p.say("open ")
    p.call(OP_OPEN)
    p.sta_abs(FD)
    p.jsr_abs("result")
    p.say("ready\r\n")
    p.symbol("spin")
    p.lda_abs(GO)
    p.beq("spin")
    p.cmp_imm(1)
    with p.branch("bne"):
        p.store(GO, 0)
        p.pushw(437)
        p.call_a(OP_ATTR_SET, ATTR_CODE_PAGE)
        p.say("in 437\r\n")
        p.jmp_abs("spin")
    p.push(0)
    p.push(8)
    p.lda_abs(FD)
    p.sta_abs(API_A)
    p.say("read ")
    p.call(OP_READ_XSTACK)
    p.jsr_abs("result")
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


def fresh_wrote(e):
    """savefresh found no SAVE:/x, then wrote it. errno keeps the open's
    error."""
    e.cmd('wait "open FFFF "')
    e.cmd('wait "write 0002 "')
    e.cmd('wait "close 0000 "')
    e.cmd('wait exit')
    e.cmd('expect exit 0')


def test_savetwo():
    """A Python test's first emulator keeps SAVE: in the test's save.sav.
    A second one started while the first runs gets save_1.sav beside it,
    deleted first: a .sav left there that is no volume would stop its
    start. Each SAVE: starts empty."""
    save = work_dir() / "save.sav"
    save1 = work_dir() / "save_1.sav"
    save1.write_bytes(b"high score 1000\n")
    with rp6502.Emu(rom("savefresh")) as first:
        fresh_wrote(first)
        with rp6502.Emu(rom("savefresh")) as second:
            fresh_wrote(second)
    for sav in (save, save1):
        if b"hi" not in sav.read_bytes():
            raise AssertionError(f"{sav.name} holds no save")


SAVECP_SCRIPT = r"""
# A savestate taken with a file open on SAVE: whose name is in code page 850
# reopens it on load, though 437 is in force when it loads: FatFs has the
# saved page back before the file's name is taken in it.

wait "ready\r\n"
state save "cp.sst"
poke $0202 $01
wait "in 437\r\n"
state load "cp.sst"
poke $0202 $02
wait "read 0002 00\r\nhi\r\n"
wait exit
expect exit 0
"""


def test_savecp():
    script(SAVECP_SCRIPT, rom("savecp"))


ROMS = {"savequiet": quiet, "savewrite": writer, "saveread": reader,
        "savecp": cp_reader, "savefresh": fresh}
TESTS = {"savedrive": test_savedrive, "savecp": test_savecp,
         "savetwo": test_savetwo}
main(globals())
