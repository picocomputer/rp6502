#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""storage.rp6502: the storage ROM of the FPGA machines, the Pocket and the
MiSTer, whose only drive is SAVE:, a volume in the ROM's .sav on the card.
filetest holds the file API's rules, on emu; this ROM is what only the
fabric and the host's file path can fail. It makes each file call once on
SAVE:, from the 6502 through the firmware to the card; it writes a file of
BIG bytes and reads it back, which on the MiSTer is reads of many blocks
through the SD buffer and on the Pocket many chunks through pocket_file's
window; and it asks for an EXEC, which a machine without one refuses while
the program goes on.

Its first call, a MKDIR, is the first write to SAVE:, which makes the
.sav. On a Pocket card without the /Saves folder that cannot be made, so
the call fails. The first failure prints

    STORAGE save.refused <errno> frames=<n>

with the frames the call took, and the ROM tries again until the test puts
the folder on the card; 255 failures fail the check. A machine whose first
write makes the .sav prints no such line.

Every other line is a check's, as tests/lib's Checks prints them, and the
last is

    STORAGE DONE pass=<n> fail=<n> skip=<n>

after which the ROM exits with 0. It removes what it made, which cuts the
.sav back.
"""

from rp6502_asm import (
    AM_RDO, API_A, API_ERRNO, API_X, ERR, ERRNO_OPT_LLVM, LLVM_SEEK_SET, OK,
    OP_CHDIR, OP_CHMOD, OP_CLOSE, OP_CLOSEDIR, OP_DROP_XSTACK, OP_ERRNO_OPT,
    OP_EXEC, OP_EXIT, OP_GETCWD, OP_GETFREE, OP_GETLABEL, OP_LSEEK,
    OP_LSEEK_LLVM, OP_MKDIR, OP_OPEN, OP_OPENDIR, OP_READ_XRAM,
    OP_READ_XSTACK, OP_READDIR, OP_REMOVE, OP_RENAME, OP_REWINDDIR,
    OP_SEEKDIR, OP_SETLABEL, OP_STAT, OP_SYNCFS, OP_TELLDIR, OP_UTIME,
    OP_WRITE_XRAM, OP_WRITE_XSTACK, O_CREAT, O_RDONLY, O_RDWR, O_TRUNC,
    RANGE, RIA_VSYNC, SEEK_SET, XSTACK, Asm, Checks, Payload, payload)
from rp6502_rom import main

PREFIX = "STORAGE"
DIR = "DIR"
NAME = "BIG.DAT"
RENAMED = "BIG2.DAT"
LABEL = "STORAGE"
ASSET = "payload"
ASSET_SIZE = 300

# The file: HEAD bytes from the xstack, BIG from xram, then a seek GAP
# past its end, which fills the gap with zeros. BIG is two of SAVE:'s 4 KiB
# clusters, each a read of 8 blocks.
HEAD = 256
BIG = 0x2000
GAP = 200
SIZE = HEAD + BIG + GAP
BIG_OUT, BIG_IN, ASSET_IN = 0x0000, 0x4000, 0x8000

# Zero page and RAM. The program starts at $0300 and ends below RAM.
ZP_CHECKS = 0x00
ZP_PAYLOAD = 0x20
FD, DD, TRIES, FRAMES = 0x30, 0x31, 0x32, 0x33
CHECK_RAM = 0xA000

STDOUT = 1


def path_call(p, op, path, a=None):
    """op on path, with a in API_A when given."""
    p.call(OP_DROP_XSTACK)
    p.push_str(path)
    if a is not None:
        p.store(API_A, a)
    p.call(op)


def call_on(p, op, var):
    p.lda_zp(var)
    p.sta_abs(API_A)
    p.call(op)


def read_xstack(p, count):
    p.call(OP_DROP_XSTACK)
    p.pushw(count)
    call_on(p, OP_READ_XSTACK, FD)


def xram_io(p, op, addr, count):
    p.pushw(addr)
    p.pushw(count)
    call_on(p, op, FD)


def expect_ax(p, k, value):
    p.cmp_imm(value & 0xFF)
    k.fail_if("bne")
    p.cpx_imm(value >> 8)
    k.fail_if("bne")


def first_write(p, c):
    with c.check("mkdir.first") as k:
        p.stz_zp(TRIES)
        p.lda_abs(RIA_VSYNC)
        p.sta_zp(FRAMES)
        again = p.symbol(p.local("again"))
        path_call(p, OP_MKDIR, DIR)
        made = p.local("made")
        p.cpx_imm(0xFF)
        p.bne(made)
        p.lda_zp(TRIES)
        with p.branch("bne"):
            p.lda_abs(RIA_VSYNC)
            p.sec()
            p.sbc_zp(FRAMES)
            p.sta_zp(FRAMES)
            c.line_begin()
            c.line_text("save.refused ")
            p.lda_abs(API_ERRNO)
            p.jsr_abs("line_err")
            c.line_text(" frames=")
            c.line_dec8(FRAMES)
            c.line_end()
        p.inc_zp(TRIES)
        p.bne(again)
        # The last failure's result: errno is still the MKDIR's.
        p.lda_imm(0xFF)
        p.tax()
        p.symbol(made)
        k.res()


def big_file(p, c, pay):
    with c.check("chdir", needs=["mkdir.first"]) as k:
        path_call(p, OP_CHDIR, DIR)
        k.res()

    with c.check("getcwd", RANGE(1, 255)) as k:
        p.call(OP_DROP_XSTACK)
        p.call(OP_GETCWD)
        k.res()
        p.call(OP_DROP_XSTACK)

    with c.check("open", RANGE(3, 15), needs=["chdir"]) as k:
        path_call(p, OP_OPEN, NAME, O_RDWR | O_CREAT | O_TRUNC)
        k.res()
        p.sta_zp(FD)

    with c.section(needs=["open"]):
        with c.check("write.xstack", OK(HEAD)) as k:
            p.call(OP_DROP_XSTACK)
            pay.push(HEAD, 0)
            call_on(p, OP_WRITE_XSTACK, FD)
            k.res()

        with c.check("write.xram", OK(BIG)) as k:
            xram_io(p, OP_WRITE_XRAM, BIG_OUT, BIG)
            k.res()

        with c.check("lseek.gap", OK(SIZE)) as k:
            p.call(OP_DROP_XSTACK)
            p.pushl(SIZE)
            p.push(LLVM_SEEK_SET)
            call_on(p, OP_LSEEK_LLVM, FD)
            k.res(wide=True)

        with c.check("syncfs") as k:
            call_on(p, OP_SYNCFS, FD)
            k.res()

        # OP_LSEEK takes cc65's whence.
        with c.check("lseek.start", OK(0)) as k:
            p.call(OP_DROP_XSTACK)
            p.pushl(0)
            p.push(SEEK_SET)
            call_on(p, OP_LSEEK, FD)
            k.res(wide=True)

        with c.check("read.xstack", OK(HEAD)) as k:
            read_xstack(p, HEAD)
            k.step()
            expect_ax(p, k, HEAD)
            pay.popcheck(HEAD, 0)

        with c.check("read.xram", OK(BIG)) as k:
            xram_io(p, OP_READ_XRAM, BIG_IN, BIG)
            k.step()
            pay.xcheck(BIG_IN, BIG, HEAD)

        with c.check("read.gap", OK(GAP)) as k:
            read_xstack(p, GAP)
            k.step()
            expect_ax(p, k, GAP)
            p.ldx_imm(GAP)
            top = p.symbol(p.local("zeros"))
            p.lda_abs(XSTACK)
            k.fail_if("bne")
            p.dex()
            p.bne(top)

        with c.check("read.eof", OK(0)) as k:
            read_xstack(p, 16)
            k.res()

        with c.check("close") as k:
            call_on(p, OP_CLOSE, FD)
            k.res()

    with c.check("stat", OK(SIZE), needs=["close"]) as k:
        path_call(p, OP_STAT, NAME)
        k.step()
        for i in range(4):
            p.lda_abs(XSTACK)
            p.sta_zp(c.RES + i)
        p.call(OP_DROP_XSTACK)


def chmod(p, attr):
    p.call(OP_DROP_XSTACK)
    p.push_str(NAME)
    p.push(attr)
    p.call_a(OP_CHMOD, AM_RDO)


def names(p, c):
    with c.section(needs=["close"]):
        with c.check("chmod") as k:
            chmod(p, AM_RDO)
            k.step()
            chmod(p, 0)
            k.res()

        # 2020-01-02 03:04:06, made 2019-05-06 07:08:10.
        with c.check("utime") as k:
            p.call(OP_DROP_XSTACK)
            p.push_str(NAME)
            p.pushw((2020 - 1980) << 9 | 1 << 5 | 2)
            p.pushw(3 << 11 | 4 << 5 | 6 // 2)
            p.pushw((2019 - 1980) << 9 | 5 << 5 | 6)
            crtime = 7 << 11 | 8 << 5 | 10 // 2
            p.store(API_X, crtime >> 8)
            p.call_a(OP_UTIME, crtime & 0xFF)
            k.res()

        with c.check("rename") as k:
            p.call(OP_DROP_XSTACK)
            p.push_str(NAME)
            p.push_str(RENAMED)
            p.call(OP_RENAME)
            k.res()

        with c.check("opendir", RANGE(0, 7)) as k:
            path_call(p, OP_OPENDIR, ".")
            k.res()
            p.sta_zp(DD)

    with c.section(needs=["opendir"]):
        with c.check("readdir") as k:
            p.call(OP_DROP_XSTACK)
            call_on(p, OP_READDIR, DD)
            k.res()
            p.call(OP_DROP_XSTACK)

        with c.check("telldir", OK(1)) as k:
            call_on(p, OP_TELLDIR, DD)
            k.res(wide=True)

        with c.check("seekdir") as k:
            p.call(OP_DROP_XSTACK)
            p.pushl(0)
            call_on(p, OP_SEEKDIR, DD)
            k.res()

        with c.check("rewinddir") as k:
            call_on(p, OP_REWINDDIR, DD)
            k.res()

        with c.check("closedir") as k:
            call_on(p, OP_CLOSEDIR, DD)
            k.res()


def drive(p, c, pay):
    # The free count is on top, then the total.
    with c.check("getfree", RANGE(1, 0xFFFFFFFF)) as k:
        path_call(p, OP_GETFREE, "SAVE:")
        k.step()
        for i in range(4):
            p.lda_abs(XSTACK)
            p.sta_zp(c.RES + i)
        p.call(OP_DROP_XSTACK)

    with c.check("setlabel") as k:
        path_call(p, OP_SETLABEL, "SAVE:" + LABEL)
        k.res()

    with c.check("getlabel", OK(len(LABEL)), needs=["setlabel"]) as k:
        path_call(p, OP_GETLABEL, "SAVE:")
        k.res()
        p.call(OP_DROP_XSTACK)

    # The ROM's asset, from the image the host staged.
    with c.check("rom.read", OK(ASSET_SIZE)) as k:
        path_call(p, OP_OPEN, "ROM:" + ASSET, O_RDONLY)
        k.step()
        p.sta_zp(FD)
        xram_io(p, OP_READ_XRAM, ASSET_IN, ASSET_SIZE)
        k.res()
        pay.xcheck(ASSET_IN, ASSET_SIZE, 0)
        with k.cleanup():
            call_on(p, OP_CLOSE, FD)

    # An EXEC with no argv, which a machine without one refuses first.
    with c.check("exec", ERR("ENOSYS")) as k:
        p.call(OP_DROP_XSTACK)
        p.call(OP_EXEC)
        k.res()


def clean(p, c):
    with c.check("remove.file", needs=["rename"]) as k:
        path_call(p, OP_REMOVE, RENAMED)
        k.res()

    with c.check("remove.dir", needs=["remove.file"]) as k:
        path_call(p, OP_CHDIR, "..")
        k.step()
        path_call(p, OP_REMOVE, DIR)
        k.res()


def storage_rom():
    p = Asm()
    c = Checks(p, PREFIX, ZP_CHECKS, CHECK_RAM, fd=STDOUT)
    pay = Payload(p, ZP_PAYLOAD, c.BAD)
    p.jmp_abs("main")
    c.install()
    pay.install()
    p.symbol("main")
    p.ldx_imm(0xFF)
    p.txs()
    p.call_a(OP_ERRNO_OPT, ERRNO_OPT_LLVM)
    c.reset()
    pay.xfill(BIG_OUT, BIG, HEAD)
    first_write(p, c)
    big_file(p, c, pay)
    names(p, c)
    drive(p, c, pay)
    clean(p, c)
    c.done()
    p.stz_abs(API_A)
    p.stz_abs(API_X)
    p.call(OP_EXIT)
    p.stp()
    p.rom.add_asset(ASSET, payload(ASSET_SIZE))
    return p


ROMS = {"storage": storage_rom}
main(globals())
