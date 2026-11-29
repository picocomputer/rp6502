#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

"""SAVE: in the shipped emulator: a FatFs volume in the ROM's .sav, which
sits beside the ROM file and is made by the program's first use of SAVE:.
Folders and the working directory work on it, the next run finds what was
written, and no program runs from it, not even by a relative name that the
host's own folder also has: EXEC refuses it with EACCES, and the program
goes on.
--save-file puts the volume in the file it names instead. A .sav that holds
no volume stops the ROM's start, with the reason on stderr."""

import os
import shutil
import subprocess
import sys

import rp6502
from rp6502_asm import (API_A, API_ERRNO, API_X, OP_CHDIR, OP_CLOSE,
                        OP_DROP_XSTACK, OP_ERRNO_OPT, OP_EXEC, OP_EXIT,
                        OP_GETCWD, OP_MKDIR, OP_OPEN, OP_READ_XSTACK,
                        OP_WRITE_XSTACK, O_CREAT, O_RDONLY, O_TRUNC,
                        O_WRONLY, XSTACK, Asm, putc, puthex, putnib)
from rp6502_rom import main, rom, work_dir

TMP = 0x0200
FD = 0x0201

# llvm-mos numbers, which the ROM selects before its first call.
ERRNO_OPT_LLVM = 2
EACCES_LLVM = 13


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

    # The working directory, as the xstack holds it after GETCWD.
    p.symbol("cwd")
    p.call(OP_GETCWD)
    p.say("cwd ")
    p.symbol("cwd.next")
    p.lda_abs(XSTACK)
    p.beq("cwd.end")
    p.jsr_abs("putc")
    p.bra("cwd.next")
    p.symbol("cwd.end")
    p.say("\r\n")
    p.rts()

    p.symbol("main")
    p.call_a(OP_ERRNO_OPT, ERRNO_OPT_LLVM)


def say_call(p, name, op):
    p.say(name + " ")
    p.call(op)
    p.jsr_abs("result")


def exit0(p):
    p.store(API_A, 0)
    p.store(API_X, 0)
    p.call(OP_EXIT)
    p.stp()


def quiet():
    p = Asm()
    common(p)
    p.jsr_abs("cwd")
    exit0(p)
    return p


def writer():
    p = Asm()
    common(p)
    p.push_str("SAVE:/a")
    say_call(p, "mkdir", OP_MKDIR)
    p.push_str("SAVE:/a")
    say_call(p, "chdir", OP_CHDIR)
    p.jsr_abs("cwd")

    p.push_str("x")
    p.store(API_A, O_WRONLY | O_CREAT | O_TRUNC)
    p.call(OP_OPEN)
    p.sta_abs(FD)
    p.push(ord("i"))
    p.push(ord("h"))
    p.lda_abs(FD)
    p.sta_abs(API_A)
    say_call(p, "write", OP_WRITE_XSTACK)
    p.lda_abs(FD)
    p.sta_abs(API_A)
    say_call(p, "close", OP_CLOSE)

    for _ in range(2):
        p.push_str("..")
        p.call(OP_CHDIR)
        p.jsr_abs("cwd")

    # next.rp6502 is in the host's folder, FS:'s working directory, and not
    # on SAVE:. EXEC refuses it, and the program goes on to exit.
    p.push_str("SAVE:a")
    p.call(OP_CHDIR)
    p.push_str("next.rp6502")
    p.pushw(0)
    p.pushw(4)
    say_call(p, "exec", OP_EXEC)
    exit0(p)
    return p


def reader():
    p = Asm()
    common(p)
    p.push_str("SAVE:/a/x")
    p.store(API_A, O_RDONLY)
    p.call(OP_OPEN)
    p.sta_abs(FD)
    p.push(0)
    p.push(8)
    p.lda_abs(FD)
    p.sta_abs(API_A)
    p.call(OP_READ_XSTACK)
    p.say("read ")
    p.lda_abs(XSTACK)
    p.jsr_abs("putc")
    p.lda_abs(XSTACK)
    p.jsr_abs("putc")
    p.say("\r\n")
    p.call(OP_DROP_XSTACK)
    exit0(p)
    return p


def without_save_file():
    """The emulator's words of the test without the --save-file that ctest
    gives, so each .sav goes beside its ROM."""
    if "--save-file" in sys.argv:
        i = sys.argv.index("--save-file")
        del sys.argv[i:i + 2]


def test_savedrive():
    here = work_dir() / "sav"
    shutil.rmtree(here, ignore_errors=True)
    here.mkdir(parents=True)
    os.chdir(here)
    named = here / "named" / "Other.sav"
    named.parent.mkdir()
    without_save_file()
    game = here / "Game.RP6502"

    shutil.copy(rom("savequiet"), here / "quiet.rp6502")
    with rp6502.Emu(str(here / "quiet.rp6502")) as e:
        e.cmd('wait exit')
        e.cmd('expect exit 0')
    if (here / "quiet.sav").exists():
        raise AssertionError("a program that never wrote left quiet.sav")

    shutil.copy(rom("savewrite"), game)
    shutil.copy(rom("savequiet"), here / "next.rp6502")
    with rp6502.Emu(str(game)) as e:
        e.cmd('wait "mkdir 0000 00\\r\\n"')
        e.cmd('wait "chdir 0000 00\\r\\ncwd SAVE:/a\\r\\n"')
        e.cmd('wait "write 0002 00\\r\\nclose 0000 00\\r\\n"')
        e.cmd('wait "cwd SAVE:/\\r\\ncwd SAVE:/\\r\\n"')
        e.cmd(f'wait "exec FFFF {EACCES_LLVM:02X}\\r\\n"')
        e.cmd('wait exit')
        e.cmd('expect exit 0')
    sav = (here / "Game.sav").read_bytes()
    if not sav or len(sav) % 512 or b"hi" not in sav:
        raise AssertionError(f"Game.sav holds {len(sav)} bytes")

    shutil.copy(rom("saveread"), game)
    with rp6502.Emu(str(game)) as e:
        e.cmd('wait "read hi\\r\\n"')
        e.cmd('wait exit')
        e.cmd('expect exit 0')

    # --save-file names the volume, beside the ROM or not, and Game.sav is
    # left as it was.
    shutil.copy(rom("savewrite"), game)
    before = (here / "Game.sav").read_bytes()
    with rp6502.Emu("--save-file", str(named), str(game)) as e:
        e.cmd('wait "write 0002 00\\r\\nclose 0000 00\\r\\n"')
        e.cmd('wait exit')
        e.cmd('expect exit 0')
    if (here / "Game.sav").read_bytes() != before:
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
