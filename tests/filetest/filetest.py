#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""filetest.rp6502: one ROM that calls every file and directory op of the
API on a drive and prints a line for each check. run.py starts it on a
machine and judges what it prints against expect.py; README.md tells how.

    filetest.rp6502 [<target>]

The target is a directory: SAVE:, FS:/abs/work, MSC0:/ and so on. With one,
the ROM runs its checks there and exits with 0 when none failed, else 1.
Without one, it runs them in the working directory, then on SAVE: when the
working directory is elsewhere, then prints FILETEST AGAIN? and reads a
line: an empty one runs the same again, a target runs that one, and q or the
end of input exits.

Every line it prints starts with FILETEST:

    FILETEST BEGIN 1 target=<t> drive=<d> cwd=<cwd> base=<tree|flat>
    FILETEST <check> PASS
    FILETEST <check> FAIL got=<token> want=<token>
    FILETEST <check> SKIP <reason>
    FILETEST DONE pass=<n> fail=<n> skip=<n>
    FILETEST AGAIN?

Everything it makes on a drive is named as a deletable temp: a folder
TEMPTEST holding TEMP1.TMP to TEMP3.TMP and a folder TEMPDIR with TEMP4.TMP
in it. It deletes any it finds before it starts and all of them at the end.
A drive without folders (base=flat) gets TEMPTEST1.TMP to TEMPTEST3.TMP
beside the target instead, and every check of a drive op says SKIP flat.

Each line is also kept in xram from $8000, with a NUL after it, for a
machine whose console a test cannot read; xram $FF00 is 0 while it runs, 1
after the DONE of a run with a target, and 2 while it waits at AGAIN.
"""

import sys

from rp6502_asm import (
    AM_ARC, AM_DIR, AM_HID, AM_RDO, AM_SYS, API_A, API_ERRNO, API_X, ERR,
    ERRNO, ERRNO_OPT_LLVM, LLVM_SEEK_CUR, LLVM_SEEK_END, LLVM_SEEK_SET, OK,
    OP_ARGV, OP_CHDIR, OP_CHDRIVE, OP_CHMOD, OP_CLOSE, OP_CLOSEDIR, OP_DROP_XSTACK,
    OP_DUP, OP_DUP2, OP_ERRNO_OPT, OP_EXEC, OP_EXIT, OP_GETCWD, OP_GETFREE,
    OP_GETLABEL, OP_ISATTY, OP_LSEEK, OP_LSEEK_LLVM, OP_MKDIR, OP_OPEN,
    OP_OPENDIR, OP_READ_XRAM, OP_READ_XSTACK, OP_READDIR, OP_REMOVE,
    OP_RENAME, OP_REWINDDIR, OP_SEEKDIR, OP_SETLABEL, OP_STAT, OP_SYNCFS,
    OP_TELLDIR, OP_UTIME, OP_WRITE_XRAM, OP_WRITE_XSTACK, O_APPEND, O_CREAT,
    O_EXCL, O_RDONLY, O_RDWR, O_TRUNC, O_WRONLY, RANGE, RW0_ADDR, RW0_DATA,
    RW0_STEP, RW1_ADDR, RW1_DATA, RW1_STEP, SEEK_SET, STAT_CRDATE,
    STAT_CRTIME, STAT_FATTRIB, STAT_FDATE, STAT_FNAME, STAT_FSIZE,
    STAT_FTIME, SEEK_CUR, SEEK_END, XSTACK, Asm, AsmError, Checks, Payload, lo, hi, payload)

PREFIX = "FILETEST"
# The version of the line format, the 1 of BEGIN 1.
FORMAT = 1

# The names it makes, under BASE in a folder, or beside the target as
# BASE1.TMP to BASE3.TMP on a drive without folders.
BASE = "TEMPTEST"
FILES = {"A": "TEMP1.TMP", "B": "TEMP2.TMP", "C": "TEMP3.TMP"}
SUBDIR = "TEMPDIR"
SUBFILE = "TEMP4.TMP"
# An EXEC of this name on SAVE: is refused; it is never made.
EXEC_NAME = BASE + ".RP6502"
LABEL = "TEMPTEST"

ASSET = "payload"
ASSET_SIZE = 384

# Zero page and RAM. The program starts at $0300 and must end below RAM.
ZP_CHECKS = 0x00
ZP_PAYLOAD = 0x20
PATHN = 0x30
FLAT = 0x31
ISSAVE = 0x32
FAILED = 0x33
PTR2, PTR3 = 0x34, 0x36
COUNT = 0x38       # two bytes
POS = 0x3A         # two bytes
ROUNDS = 0x3C
T = 0x3D
FD_A, FD_B, FD_X, FD_R = 0x40, 0x41, 0x42, 0x43
DD = 0x44
FIRST, SECOND = 0x45, 0x46
SEEN = 0x47
LABELN = 0x48
LAST = 0x49
GOT = 0x4A         # two bytes
CLEANERR = 0x4C    # the first errno of clean.files but ENOENT

RAM = 0xA000
CHECK_RAM = RAM            # 512 bytes
PATH = RAM + 0x200         # 256
TARGET = RAM + 0x300       # 256
CWD0 = RAM + 0x400         # 256, the working directory at the start
CWDT = RAM + 0x500         # 256
TCWD = RAM + 0xD00         # 256, the target drive's folder at the start
DRIVE = RAM + 0x600        # 64
LABEL_OLD = RAM + 0x640    # 16
LABEL_NEW = RAM + 0x650    # 16
INLINE = RAM + 0x700       # 256
ARGBUF = RAM + 0x800       # 512
STATBUF = RAM + 0xA00      # 282
FDS = RAM + 0xC00          # 16

# Xram: the checks' transfers stay below LOG.
LOG, LOG_END, STATUS = 0x8000, 0xFF00, 0xFF00

# What the ROM writes to file A and reads back.
A_XSTACK = 256
A_XRAM = 4096
A_SIZE = A_XSTACK + A_XRAM
GAP = 1000
COPY = 8192
COPY_BLOCK = 512
RDWR = 64

# 2020-01-02 03:04:06 and 2019-05-06 07:08:10 as DOS words.
MDATE = (2020 - 1980) << 9 | 1 << 5 | 2
MTIME = 3 << 11 | 4 << 5 | 6 // 2
CRDATE = (2019 - 1980) << 9 | 5 << 5 | 6
CRTIME = 7 << 11 | 8 << 5 | 10 // 2

STDOUT = 1
CHECKS = []


def build():
    p = Asm()
    c = Checks(p, PREFIX, ZP_CHECKS, CHECK_RAM, fd=STDOUT,
               log=(LOG, LOG_END, STATUS), skip_flag=FLAT)
    pay = Payload(p, ZP_PAYLOAD, c.BAD)
    p.jmp_abs("main")
    c.install()
    pay.install()
    routines(p, c)

    p.symbol("main")
    p.ldx_imm(0xFF)
    p.txs()
    c.log_start()
    p.call_a(OP_ERRNO_OPT, ERRNO_OPT_LLVM)
    p.jsr_abs("args")
    getcwd(p, CWD0)
    p.lda_abs(TARGET)
    with p.branch("beq"):
        p.jsr_abs("run_target")
        c.log_status(1)
        p.lda_zp(FAILED)
        p.jmp_abs("exit")

    p.symbol("defaults")
    copy(p, CWD0, TARGET)
    p.jsr_abs("run_target")
    copy(p, CWD0, TARGET)
    p.jsr_abs("set_drive")
    p.lda_zp(ISSAVE)
    with p.branch("bne"):
        set_text(p, TARGET, "SAVE:")
        p.jsr_abs("run_target")
    p.symbol("again")
    c.log_status(2)
    c.line_begin()
    c.line_text("AGAIN?")
    c.line_end()
    p.call(OP_DROP_XSTACK)
    p.pushw(255)
    p.call_a(OP_READ_XSTACK, 0)
    p.cpx_imm(0)
    p.bne("quit")
    p.tay()
    p.beq("quit")
    p.ldx_imm(0)
    p.symbol("again.pop")
    p.lda_abs(XSTACK)
    p.sta_abx(INLINE)
    p.inx()
    p.dey()
    p.bne("again.pop")
    # The line ends at its first control byte, its newline.
    p.ldx_imm(0xFF)
    p.symbol("again.end")
    p.inx()
    p.lda_abx(INLINE)
    p.cmp_imm(0x20)
    p.bcs("again.end")
    p.stz_abx(INLINE)
    c.log_status(0)
    p.lda_abs(INLINE)
    p.far("beq", "defaults")
    p.cmp_imm(ord("q"))
    with p.branch("bne"):
        p.lda_abs(INLINE + 1)
        p.beq("quit")
    copy(p, INLINE, TARGET)
    p.jsr_abs("run_target")
    p.jmp_abs("again")
    p.symbol("quit")
    p.lda_imm(0)
    p.symbol("exit")
    p.sta_abs(API_A)
    p.stz_abs(API_X)
    p.call(OP_EXIT)
    p.stp()

    p.symbol("run_target")
    run_target(p, c, pay)
    p.rts()

    CHECKS[:] = c.names
    return p


# ---- small routines -------------------------------------------------------

def routines(p, c):
    # PTR2 to PTR3, with its NUL.
    p.symbol("strcpy")
    p.ldy_imm(0)
    p.symbol("strcpy.top")
    p.lda_izy(PTR2)
    p.sta_izy(PTR3)
    p.beq("strcpy.end")
    p.iny()
    p.bne("strcpy.top")
    p.lda_imm(0)
    p.dey()
    p.sta_izy(PTR3)
    p.symbol("strcpy.end")
    p.rts()

    # Z set when PTR2 and PTR3 hold the same text.
    p.symbol("streq")
    p.ldy_imm(0)
    p.symbol("streq.top")
    p.lda_izy(PTR2)
    p.cmp_izy(PTR3)
    p.bne("streq.end")
    p.cmp_imm(0)
    p.beq("streq.end")
    p.iny()
    p.bne("streq.top")
    p.symbol("streq.end")
    p.rts()

    # PATH, then its NUL, on the xstack, last byte first.
    p.symbol("push_path")
    p.stz_abs(XSTACK)
    p.ldx_zp(PATHN)
    p.beq("push_path.end")
    p.symbol("push_path.top")
    p.dex()
    p.lda_abx(PATH)
    p.sta_abs(XSTACK)
    p.txa()
    p.bne("push_path.top")
    p.symbol("push_path.end")
    p.rts()

    # PATH is the target.
    p.symbol("path_target")
    p.stz_zp(PATHN)
    p.lda_imm(TARGET & 0xFF)
    p.sta_zp(PTR2)
    p.lda_imm(TARGET >> 8)
    p.sta_zp(PTR2 + 1)
    p.jmp_abs("path_raw")

    # PTR2's text after PATH, with a / between them unless PATH is empty or
    # ends in a separator or a drive name's colon.
    p.symbol("path_add")
    p.ldx_zp(PATHN)
    p.beq("path_raw")
    p.lda_abx(PATH - 1)
    p.cmp_imm(ord(":"))
    p.beq("path_raw")
    p.cmp_imm(ord("/"))
    p.beq("path_raw")
    p.cmp_imm(ord("\\"))
    p.beq("path_raw")
    p.lda_imm(ord("/"))
    p.sta_abx(PATH)
    p.inc_zp(PATHN)
    # PTR2's text after PATH as it is.
    p.symbol("path_raw")
    p.ldy_imm(0)
    p.ldx_zp(PATHN)
    p.symbol("path_raw.top")
    p.lda_izy(PTR2)
    p.beq("path_raw.end")
    p.sta_abx(PATH)
    p.inx()
    p.beq("path_raw.full")
    p.iny()
    p.bne("path_raw.top")
    p.symbol("path_raw.full")
    p.dex()
    p.symbol("path_raw.end")
    p.stx_zp(PATHN)
    p.rts()

    # The entry that STAT or READDIR left on the xstack, into STATBUF.
    p.symbol("stat_pop")
    p.ldx_imm(0)
    p.symbol("stat_pop.head")
    p.lda_abs(XSTACK)
    p.sta_abx(STATBUF)
    p.inx()
    p.cpx_imm(STAT_FNAME)
    p.bne("stat_pop.head")
    p.ldx_imm(0)
    p.symbol("stat_pop.name")
    p.lda_abs(XSTACK)
    p.sta_abx(STATBUF + STAT_FNAME)
    p.inx()
    p.bne("stat_pop.name")
    p.rts()

    # The text after the GETCWD that returned A bytes, to PTR3, with a NUL.
    p.symbol("cwd_pop")
    p.tax()
    p.ldy_imm(0)
    p.txa()
    p.beq("cwd_pop.end")
    p.symbol("cwd_pop.top")
    p.lda_abs(XSTACK)
    p.sta_izy(PTR3)
    p.iny()
    p.dex()
    p.bne("cwd_pop.top")
    p.symbol("cwd_pop.end")
    p.lda_imm(0)
    p.sta_izy(PTR3)
    p.rts()

    # DRIVE is the drive name of the target, up to its colon, or of the
    # working directory for a target without one. ISSAVE is set when that
    # is SAVE:, in any case.
    def drive_of(src, fail):
        p.ldx_imm(0)
        top = p.local("drive_of")
        p.symbol(top)
        p.lda_abx(src)
        p.sta_abx(DRIVE)
        p.beq(fail)
        p.cmp_imm(ord("/"))
        p.beq(fail)
        p.cmp_imm(ord("\\"))
        p.beq(fail)
        p.inx()
        p.cmp_imm(ord(":"))
        p.bne(top)
        p.stz_abx(DRIVE)

    p.symbol("set_drive")
    drive_of(TARGET, "set_drive.cwd")
    p.bra("set_drive.save")
    p.symbol("set_drive.cwd")
    drive_of(CWD0, "set_drive.none")
    p.bra("set_drive.save")
    p.symbol("set_drive.none")
    p.stz_abs(DRIVE)
    p.symbol("set_drive.save")
    p.stz_zp(ISSAVE)
    for i, ch in enumerate("SAVE"):
        p.lda_abs(DRIVE + i)
        p.and_imm(0xDF)
        p.cmp_imm(ord(ch))
        p.bne("set_drive.end")
    p.lda_abs(DRIVE + 4)
    p.cmp_imm(ord(":"))
    p.bne("set_drive.end")
    p.lda_abs(DRIVE + 5)
    p.bne("set_drive.end")
    p.inc_zp(ISSAVE)
    p.symbol("set_drive.end")
    p.rts()

    # The argv table is offsets from its own start, so it is popped whole
    # into ARGBUF; argv[1], when there is one, goes to TARGET.
    path_len_routine(p)

    # Z set when STATBUF's name is PTR2's text.
    p.symbol("fname_eq")
    p.ldy_imm(0)
    p.symbol("fname_eq.top")
    p.lda_izy(PTR2)
    p.cmp_aby(STATBUF + STAT_FNAME)
    p.bne("fname_eq.end")
    p.cmp_imm(0)
    p.beq("fname_eq.end")
    p.iny()
    p.bne("fname_eq.top")
    p.symbol("fname_eq.end")
    p.rts()

    p.symbol("args")
    p.stz_abs(TARGET)
    p.call(OP_DROP_XSTACK)
    p.call(OP_ARGV)
    p.cpx_imm(0xFF)
    with p.branch("bne"):
        p.rts()
    p.sta_zp(COUNT)
    p.stx_zp(COUNT + 1)
    p.lda_imm(ARGBUF & 0xFF)
    p.sta_zp(PTR3)
    p.lda_imm(ARGBUF >> 8)
    p.sta_zp(PTR3 + 1)
    p.symbol("args.pop")
    p.lda_zp(COUNT)
    p.ora_zp(COUNT + 1)
    p.beq("args.popped")
    p.lda_abs(XSTACK)
    p.sta_izp(PTR3)
    p.inc_zp(PTR3)
    with p.branch("bne"):
        p.inc_zp(PTR3 + 1)
    p.lda_zp(COUNT)
    with p.branch("bne"):
        p.dec_zp(COUNT + 1)
    p.dec_zp(COUNT)
    p.bra("args.pop")
    p.symbol("args.popped")
    # With no argv[0], the table is its NUL alone and nothing follows it.
    p.lda_abs(ARGBUF)
    p.ora_abs(ARGBUF + 1)
    with p.branch("bne"):
        p.rts()
    p.lda_abs(ARGBUF + 2)
    p.ora_abs(ARGBUF + 3)
    with p.branch("bne"):
        p.rts()
    p.lda_abs(ARGBUF + 2)
    p.clc()
    p.adc_imm(ARGBUF & 0xFF)
    p.sta_zp(PTR2)
    p.lda_abs(ARGBUF + 3)
    p.adc_imm(ARGBUF >> 8)
    p.sta_zp(PTR2 + 1)
    p.lda_imm(TARGET & 0xFF)
    p.sta_zp(PTR3)
    p.lda_imm(TARGET >> 8)
    p.sta_zp(PTR3 + 1)
    p.jmp_abs("strcpy")

    # GETLABEL of DRIVE; its text, up to 16 bytes, into LABEL_NEW with a
    # NUL. A and X are what the call returned.
    p.symbol("label_get")
    p.call(OP_DROP_XSTACK)
    copy(p, DRIVE, PATH)
    p.jsr_abs("path_len")
    p.jsr_abs("push_path")
    p.call(OP_GETLABEL)
    p.sta_zp(GOT)
    p.stx_zp(GOT + 1)
    p.ldx_imm(0)
    p.cpx_zp(GOT + 1)
    p.bne("label_get.end")
    p.symbol("label_get.pop")
    p.cpx_zp(GOT)
    p.beq("label_get.end")
    p.cpx_imm(15)
    p.beq("label_get.end")
    p.lda_abs(XSTACK)
    p.sta_abx(LABEL_NEW)
    p.inx()
    p.bra("label_get.pop")
    p.symbol("label_get.end")
    p.stz_abx(LABEL_NEW)
    p.call(OP_DROP_XSTACK)
    p.lda_zp(GOT)
    p.ldx_zp(GOT + 1)
    p.rts()

    # Every descriptor but the console's 0, 1 and 2 closed, and every
    # directory, so a check that failed half way leaves nothing open for
    # the next section.
    p.symbol("close_all")
    p.ldx_imm(3)
    p.symbol("close_all.fd")
    p.phx()
    p.stx_abs(API_A)
    p.call(OP_CLOSE)
    p.plx()
    p.inx()
    p.cpx_imm(16)
    p.bne("close_all.fd")
    p.ldx_imm(0)
    p.symbol("close_all.dir")
    p.phx()
    p.stx_abs(API_A)
    p.call(OP_CLOSEDIR)
    p.plx()
    p.inx()
    p.cpx_imm(8)
    p.bne("close_all.dir")
    for v in (FD_A, FD_B, FD_X, FD_R, DD):
        p.store(v, 0xFF)
    p.rts()


def ptr(p, zp, addr):
    if isinstance(addr, str):
        p.lda_imm(lo(addr))
        p.sta_zp(zp)
        p.lda_imm(hi(addr))
    else:
        p.lda_imm(addr & 0xFF)
        p.sta_zp(zp)
        p.lda_imm(addr >> 8)
    p.sta_zp(zp + 1)


def copy(p, src, dst):
    ptr(p, PTR2, src)
    ptr(p, PTR3, dst)
    p.jsr_abs("strcpy")


def set_text(p, dst, text):
    copy(p, p.string(text), dst)


def getcwd(p, dst):
    """GETCWD into dst; on an error dst is left empty. A and X are what the
    call returned."""
    p.call(OP_DROP_XSTACK)
    p.call(OP_GETCWD)
    p.sta_zp(GOT)
    p.stx_zp(GOT + 1)
    ptr(p, PTR3, dst)
    p.lda_zp(GOT)
    p.ldx_zp(GOT + 1)
    p.cpx_imm(0xFF)
    with p.branch("beq"):
        p.jsr_abs("cwd_pop")
    p.ldx_zp(GOT + 1)
    p.cpx_imm(0xFF)
    with p.branch("bne"):
        p.stz_abs(dst)
    p.lda_zp(GOT)


# ---- paths ----------------------------------------------------------------

def path(p, *parts, flat=None):
    """PATH is the target, then each part with a / before it. With <flat>,
    a drive without folders gets the target and <flat> instead."""
    p.jsr_abs("path_target")
    tree = p.local("tree")
    done = p.local("path")
    if flat:
        p.lda_zp(FLAT)
        p.beq(tree)
        ptr(p, PTR2, p.string(flat))
        p.jsr_abs("path_add")
        p.bra(done)
    p.symbol(tree)
    for part in parts:
        ptr(p, PTR2, p.string(part))
        p.jsr_abs("path_add")
    p.symbol(done)


def path_text(p, text):
    """PATH is <text>, not under the target."""
    p.stz_zp(PATHN)
    ptr(p, PTR2, p.string(text))
    p.jsr_abs("path_raw")


def named(p, name):
    """PATH of one of the names the ROM makes: P (the folder), A, B, C, D
    (the subfolder) or D4 (the file in it)."""
    if name == "P":
        path(p, BASE)
    elif name in FILES:
        n = FILES[name][len("TEMP"):]
        path(p, BASE, FILES[name], flat=BASE + n)
    elif name == "D":
        path(p, BASE, SUBDIR)
    elif name == "D4":
        path(p, BASE, SUBDIR, SUBFILE)
    else:
        raise AsmError(name)


def under(p, *parts):
    """PATH is <parts> under the folder P."""
    path(p, BASE, *parts)


# ---- calls ----------------------------------------------------------------

def a_from(p, var):
    p.lda_zp(var)
    p.sta_abs(API_A)


def call_on(p, op, var):
    a_from(p, var)
    p.call(op)


def open_path(p, flags):
    p.jsr_abs("push_path")
    p.call_a(OP_OPEN, flags)


def close(p, var):
    """CLOSE of the descriptor in var, quietly, which then holds none."""
    call_on(p, OP_CLOSE, var)
    p.store(var, 0xFF)


def closedir(p, var):
    call_on(p, OP_CLOSEDIR, var)
    p.store(var, 0xFF)


def path_op(p, op):
    p.jsr_abs("push_path")
    p.call(op)


def stat(p):
    p.call(OP_DROP_XSTACK)
    path_op(p, OP_STAT)


def lseek(p, var, offset, whence):
    p.call(OP_DROP_XSTACK)
    p.pushl(offset & 0xFFFFFFFF)
    p.push(whence)
    call_on(p, OP_LSEEK_LLVM, var)


def read_xstack(p, var, count):
    p.call(OP_DROP_XSTACK)
    p.pushw(count)
    call_on(p, OP_READ_XSTACK, var)


def xram_io(p, op, var, addr, count):
    p.pushw(addr)
    p.pushw(count)
    call_on(p, op, var)


def res_from(p, c, addr, size):
    """The check's value is the <size> bytes at <addr>."""
    for i in range(4):
        if i < size:
            p.lda_abs(addr + i)
            p.sta_zp(c.RES + i)
        else:
            p.stz_zp(c.RES + i)


def res_and(p, c, mask):
    p.lda_zp(c.RES)
    p.and_imm(mask)
    p.sta_zp(c.RES)


def expect_bytes(p, k, data):
    """Pops len(data) bytes off the xstack; any that differs marks k bad."""
    for b in data:
        p.lda_abs(XSTACK)
        p.cmp_imm(b)
        k.fail_if("bne")


def expect_ax(p, k, value):
    """Marks k bad unless A and X are <value>."""
    p.cmp_imm(value & 0xFF)
    k.fail_if("bne")
    p.cpx_imm(value >> 8)
    k.fail_if("bne")


def expect_text(p, k, addr, text):
    """Marks k bad unless the NUL-terminated text at addr is <text>."""
    for i, ch in enumerate(text.encode("latin-1") + b"\0"):
        p.lda_abs(addr + i)
        p.cmp_imm(ch)
        k.fail_if("bne")


def stat_name_is(p, text):
    """Z set when STATBUF's name is <text>."""
    ptr(p, PTR2, p.string(text))
    p.jsr_abs("fname_eq")


# ---- the checks -----------------------------------------------------------

def run_target(p, c, pay):
    c.reset()
    p.stz_zp(FAILED)
    p.jsr_abs("set_drive")
    p.jsr_abs("close_all")

    # The folder of the target's drive, which chdir.back puts back: a drive
    # keeps its own folder when another drive is made current.
    copy(p, DRIVE, PATH)
    p.jsr_abs("path_len")
    path_op(p, OP_CHDIR)
    getcwd(p, TCWD)
    copy(p, CWD0, PATH)
    p.jsr_abs("path_len")
    path_op(p, OP_CHDIR)

    # A drive with no folders is flat: its MKDIR is ENODEV or ENOSYS.
    p.stz_zp(FLAT)
    named(p, "P")
    path_op(p, OP_MKDIR)
    p.cpx_imm(0xFF)
    with p.branch("beq"):
        named(p, "P")
        path_op(p, OP_REMOVE)
        p.bra("probe.done")
    p.lda_abs(API_ERRNO)
    p.cmp_imm(ERRNO["ENODEV"])
    p.beq("probe.flat")
    p.cmp_imm(ERRNO["ENOSYS"])
    p.bne("probe.done")
    p.symbol("probe.flat")
    p.inc_zp(FLAT)
    p.symbol("probe.done")
    # A folder left by a stopped run makes MKDIR EEXIST, so the drive is
    # known to have folders before its names are cleaned.
    clean_before(p)

    c.line_begin()
    c.line_text(f"BEGIN {FORMAT} target=")
    c.line_buf(TARGET)
    c.line_text(" drive=")
    c.line_buf(DRIVE)
    c.line_text(" cwd=")
    c.line_buf(CWD0)
    c.line_text(" base=")
    p.lda_zp(FLAT)
    with p.branch("bne"):
        c.line_text("tree")
        p.bra("begin.end")
    c.line_text("flat")
    p.symbol("begin.end")
    c.line_end()

    paths(p, c)
    files(p, c, pay)
    seeks(p, c, pay)
    flags(p, c, pay)
    descriptors(p, c, pay)
    two_files(p, c, pay)
    syncs(p, c)
    attributes(p, c)
    renames(p, c)
    directories(p, c)
    drive_info(p, c)
    devices(p, c, pay)
    execs(p, c)
    clean_after(p, c)

    c.done()
    p.lda_zp(c.FAILN)
    with p.branch("beq"):
        p.store(FAILED, 1)


def clean_before(p):
    """What a run that was stopped half way left, removed; errors are
    ignored."""
    for name in ("A", "B", "C"):
        named(p, name)
        p.jsr_abs("push_path")
        p.push(0)
        p.call_a(OP_CHMOD, AM_RDO | AM_HID | AM_SYS)
    for name in ("D4", "D", "A", "B", "C", "P"):
        named(p, name)
        path_op(p, OP_REMOVE)


def paths(p, c):
    p.jsr_abs("close_all")
    with c.check("cwd.get") as k:
        getcwd(p, CWDT)
        k.step()
        # Its drive name ends at a colon before any separator.
        p.ldx_imm(0)
        p.symbol("cwd.get.scan")
        p.lda_abx(CWDT)
        p.beq("cwd.get.bad")
        p.cmp_imm(ord("/"))
        p.beq("cwd.get.bad")
        p.inx()
        p.cmp_imm(ord(":"))
        p.bne("cwd.get.scan")
        p.cpx_imm(1)
        p.bne("cwd.get.good")
        p.symbol("cwd.get.bad")
        k.bad()
        p.symbol("cwd.get.good")

    with c.section(drive=True):
        with c.check("stat.root") as k:
            copy(p, DRIVE, PATH)
            p.jsr_abs("path_len")
            ptr(p, PTR2, p.string("/"))
            p.jsr_abs("path_raw")
            stat(p)
            k.step()
            p.jsr_abs("stat_pop")
            p.lda_abs(STATBUF + STAT_FATTRIB)
            p.and_imm(AM_DIR)
            k.fail_if("beq")

        with c.check("stat.drivecase") as k:
            copy(p, DRIVE, PATH)
            p.jsr_abs("path_len")
            # Upper case letters to lower case.
            p.ldx_imm(0)
            p.symbol("drivecase.top")
            p.lda_abx(PATH)
            p.beq("drivecase.end")
            p.cmp_imm(ord("A"))
            with p.branch("bcc"):
                p.cmp_imm(ord("Z") + 1)
                with p.branch("bcs"):
                    p.ora_imm(0x20)
                    p.sta_abx(PATH)
            p.inx()
            p.bne("drivecase.top")
            p.symbol("drivecase.end")
            ptr(p, PTR2, p.string("/"))
            p.jsr_abs("path_raw")
            stat(p)
            k.res()
            p.call(OP_DROP_XSTACK)

        with c.check("stat.bare", ERR("EINVAL")) as k:
            copy(p, DRIVE, PATH)
            p.jsr_abs("path_len")
            stat(p)
            k.res()
            p.call(OP_DROP_XSTACK)

        with c.check("stat.missing", ERR("ENOENT")) as k:
            under(p, "NOPE")
            stat(p)
            k.res()
            p.call(OP_DROP_XSTACK)

    with c.check("stat.badchar", ERR("EINVAL"), drive=True) as k:
        under(p, "a?b")
        stat(p)
        k.res()
        p.call(OP_DROP_XSTACK)

    # A name FAT cannot hold is refused on every drive, by its open too.
    with c.check("open.badchar", ERR("EINVAL")) as k:
        named(p, "A")
        ptr(p, PTR2, p.string("?"))
        p.jsr_abs("path_raw")
        open_path(p, O_WRONLY | O_CREAT)
        k.res()
        p.sta_zp(FD_X)
        with k.cleanup():
            close(p, FD_X)

    with c.check("stat.toolong", ERR("EINVAL")) as k:
        p.call(OP_DROP_XSTACK)
        p.push(0)
        p.lda_imm(ord("a"))
        p.ldx_imm(300 - 256)
        p.symbol("toolong.a")
        p.sta_abs(XSTACK)
        p.dex()
        p.bne("toolong.a")
        p.symbol("toolong.b")
        p.sta_abs(XSTACK)
        p.dex()
        p.bne("toolong.b")
        p.call(OP_STAT)
        k.res()
        p.call(OP_DROP_XSTACK)

    with c.check("open.empty", ERR("ENOENT")) as k:
        path_text(p, "")
        open_path(p, O_RDONLY)
        k.res()

    with c.check("open.nodrive", ERR("ENODEV")) as k:
        path_text(p, "QQ:x")
        open_path(p, O_RDONLY)
        k.res()

    with c.section(drive=True):
        with c.check("mkdir.base") as k:
            named(p, "P")
            path_op(p, OP_MKDIR)
            k.res()

        with c.check("mkdir.exists", ERR("EEXIST"), needs=["mkdir.base"]) as k:
            named(p, "P")
            path_op(p, OP_MKDIR)
            k.res()

        with c.check("chdir.base", needs=["mkdir.base"]) as k:
            named(p, "P")
            path_op(p, OP_CHDIR)
            k.res()

        with c.check("cwd.base", needs=["chdir.base"]) as k:
            getcwd(p, CWDT)
            k.step()
            # It ends in /TEMPTEST.
            tail = "/" + BASE
            p.ldx_imm(0xFF)
            p.symbol("cwd.base.end")
            p.inx()
            p.lda_abx(CWDT)
            p.bne("cwd.base.end")
            p.cpx_imm(len(tail))
            k.fail_if("bcc")
            p.txa()
            p.sec()
            p.sbc_imm(len(tail))
            p.tax()
            for ch in tail:
                p.lda_abx(CWDT)
                p.cmp_imm(ord(ch))
                k.fail_if("bne")
                p.inx()

        with c.check("chdir.missing", ERR("ENOENT"), needs=["chdir.base"]) as k:
            path_text(p, "NOPE")
            path_op(p, OP_CHDIR)
            k.res()

    with c.check("chdir.rom", ERR("ENODEV")) as k:
        path_text(p, "ROM:")
        path_op(p, OP_CHDIR)
        k.res()

    with c.check("chdir.back") as k:
        p.lda_abs(TCWD)
        with p.branch("beq"):
            copy(p, TCWD, PATH)
            p.jsr_abs("path_len")
            path_op(p, OP_CHDIR)
            k.step()
        copy(p, CWD0, PATH)
        p.jsr_abs("path_len")
        path_op(p, OP_CHDIR)
        k.step()
        getcwd(p, CWDT)
        k.step()
        ptr(p, PTR2, CWD0)
        ptr(p, PTR3, CWDT)
        p.jsr_abs("streq")
        k.fail_if("bne")


def path_len_routine(p):
    # PATHN is the length of the text in PATH.
    p.symbol("path_len")
    p.ldx_imm(0xFF)
    p.symbol("path_len.top")
    p.inx()
    p.lda_abx(PATH)
    p.bne("path_len.top")
    p.stx_zp(PATHN)
    p.rts()


def files(p, c, pay):
    p.jsr_abs("close_all")
    # The xram that write.xram writes is filled first.
    pay.xfill(0x0000, A_XRAM, A_XSTACK)

    with c.check("open.noflags", ERR("EINVAL")) as k:
        named(p, "A")
        open_path(p, 0)
        k.res()

    with c.check("open.missing", ERR("ENOENT"), drive=True) as k:
        named(p, "A")
        open_path(p, O_RDONLY)
        k.res()
        p.sta_zp(FD_X)
        with k.cleanup():
            close(p, FD_X)

    with c.check("open.nodir", ERR("ENOENT"), drive=True) as k:
        under(p, "NOPE", "X.TMP")
        open_path(p, O_WRONLY | O_CREAT)
        k.res()
        p.sta_zp(FD_X)
        with k.cleanup():
            close(p, FD_X)

    with c.check("open.creat", RANGE(3, 15)) as k:
        named(p, "A")
        # Without folders there is no REMOVE, so the file may be there.
        p.lda_zp(FLAT)
        with p.branch("bne"):
            open_path(p, O_WRONLY | O_CREAT | O_EXCL)
            p.bra("creat.done")
        open_path(p, O_WRONLY | O_CREAT | O_TRUNC)
        p.symbol("creat.done")
        k.res()
        p.sta_zp(FD_A)

    with c.section(needs=["open.creat"]):
        with c.check("write.xstack", OK(A_XSTACK)) as k:
            p.call(OP_DROP_XSTACK)
            pay.push(A_XSTACK, 0)
            call_on(p, OP_WRITE_XSTACK, FD_A)
            k.res()

        with c.check("write.xram", OK(A_XRAM)) as k:
            xram_io(p, OP_WRITE_XRAM, FD_A, 0x0000, A_XRAM)
            k.res()

        with c.check("lseek.tell", OK(A_SIZE)) as k:
            lseek(p, FD_A, 0, LLVM_SEEK_CUR)
            k.res(wide=True)

        with c.check("sync.fd") as k:
            call_on(p, OP_SYNCFS, FD_A)
            k.res()

        with c.check("stat.synced", OK(A_SIZE), drive=True) as k:
            named(p, "A")
            stat(p)
            k.step()
            p.jsr_abs("stat_pop")
            res_from(p, c, STATBUF + STAT_FSIZE, 4)

        with c.check("close.fd") as k:
            call_on(p, OP_CLOSE, FD_A)
            k.res()

        with c.check("close.again", ERR("EBADF")) as k:
            call_on(p, OP_CLOSE, FD_A)
            k.res()
            p.store(FD_A, 0xFF)

        with c.check("open.excl", ERR("EEXIST")) as k:
            named(p, "A")
            open_path(p, O_WRONLY | O_CREAT | O_EXCL)
            k.res()
            p.sta_zp(FD_X)
            with k.cleanup():
                close(p, FD_X)

        with c.check("open.dir", ERR("EACCES"), drive=True) as k:
            named(p, "P")
            open_path(p, O_RDONLY)
            k.res()
            p.sta_zp(FD_X)
            with k.cleanup():
                close(p, FD_X)

        with c.check("open.rd", RANGE(3, 15)) as k:
            named(p, "A")
            open_path(p, O_RDONLY)
            k.res()
            p.sta_zp(FD_A)

    with c.section(needs=["open.rd"]):
        with c.check("write.rdonly", ERR("EBADF")) as k:
            p.call(OP_DROP_XSTACK)
            p.push(0x5A)
            call_on(p, OP_WRITE_XSTACK, FD_A)
            k.res()

        with c.check("read.xstack", OK(A_XSTACK)) as k:
            read_xstack(p, FD_A, A_XSTACK)
            k.step()
            expect_ax(p, k, A_XSTACK)
            pay.popcheck(A_XSTACK, 0)

        with c.check("read.xram", OK(A_XRAM)) as k:
            xram_io(p, OP_READ_XRAM, FD_A, 0x1000, A_XRAM)
            k.step()
            pay.xcheck(0x1000, A_XRAM, A_XSTACK)

        with c.check("read.eof", OK(0)) as k:
            read_xstack(p, FD_A, 16)
            k.res()

        with c.check("read.count", ERR("EINVAL")) as k:
            read_xstack(p, FD_A, 513)
            k.res()

    with c.check("read.badfd", ERR("EBADF")) as k:
        p.call(OP_DROP_XSTACK)
        p.pushw(16)
        p.call_a(OP_READ_XSTACK, 15)
        k.res()

    with c.check("isatty.file", OK(0), needs=["open.rd"]) as k:
        call_on(p, OP_ISATTY, FD_A)
        k.res()

    with c.check("isatty.stdout", OK(1)) as k:
        p.call_a(OP_ISATTY, STDOUT)
        k.res()


def seeks(p, c, pay):
    with c.section(needs=["open.rd"]):
        with c.check("lseek.set", OK(100)) as k:
            lseek(p, FD_A, 100, LLVM_SEEK_SET)
            k.step(wide=True)
            read_xstack(p, FD_A, 8)
            expect_ax(p, k, 8)
            expect_bytes(p, k, payload(8, 100))

        with c.check("lseek.cur", OK(58)) as k:
            lseek(p, FD_A, -50, LLVM_SEEK_CUR)
            k.res(wide=True)

        with c.check("lseek.end", OK(A_SIZE - 4)) as k:
            lseek(p, FD_A, -4, LLVM_SEEK_END)
            k.res(wide=True)

        # cc65 numbers its whences SEEK_CUR 0, SEEK_END 1, SEEK_SET 2.
        for name, offset, whence, at in (("lseek.cc65", 10, SEEK_SET, 10),
                                         ("lseek.cc65cur", -2, SEEK_CUR, 8),
                                         ("lseek.cc65end", -4, SEEK_END, A_SIZE - 4)):
            with c.check(name, OK(at)) as k:
                p.call(OP_DROP_XSTACK)
                p.pushl(offset & 0xFFFFFFFF)
                p.push(whence)
                call_on(p, OP_LSEEK, FD_A)
                k.res(wide=True)

        with c.check("lseek.whence", ERR("EINVAL")) as k:
            lseek(p, FD_A, 0, 7)
            k.res(wide=True)

        with c.check("lseek.neg", ERR("EINVAL")) as k:
            lseek(p, FD_A, -1, LLVM_SEEK_SET)
            k.res(wide=True)

        with c.check("lseek.rdclamp", OK(A_SIZE)) as k:
            lseek(p, FD_A, 99999, LLVM_SEEK_SET)
            k.res(wide=True)
            with k.cleanup():
                close(p, FD_A)

    # A seek past the end of a writable file fills the gap with zeros. It
    # makes a file, as open.creat does.
    with c.check("lseek.gap", OK(GAP), needs=["open.creat"]) as k:
        named(p, "B")
        open_path(p, O_WRONLY | O_CREAT | O_TRUNC)
        k.step()
        p.sta_zp(FD_B)
        lseek(p, FD_B, GAP, LLVM_SEEK_SET)
        k.step(wide=True)
        p.call(OP_DROP_XSTACK)
        pay.push(16, 0)
        call_on(p, OP_WRITE_XSTACK, FD_B)
        expect_ax(p, k, 16)
        close(p, FD_B)
        named(p, "B")
        open_path(p, O_RDONLY)
        p.sta_zp(FD_B)
        for n in (GAP // 4,) * 4:
            read_xstack(p, FD_B, n)
            expect_ax(p, k, n)
            p.ldx_imm(n)
            top = p.local("zeros")
            p.symbol(top)
            p.lda_abs(XSTACK)
            k.fail_if("bne")
            p.dex()
            p.bne(top)
        read_xstack(p, FD_B, 32)
        expect_ax(p, k, 16)
        pay.popcheck(16, 0)
        with k.cleanup():
            close(p, FD_B)

    with c.check("lseek.con", ERR("ESPIPE")) as k:
        path_text(p, "CON:")
        open_path(p, O_RDWR)
        k.step()
        p.sta_zp(FD_X)
        lseek(p, FD_X, 0, LLVM_SEEK_CUR)
        k.res(wide=True)
        with k.cleanup():
            close(p, FD_X)


def flags(p, c, pay):
    p.jsr_abs("close_all")
    with c.section(needs=["open.creat"]):
        with c.check("open.append", OK(A_SIZE + 16)) as k:
            named(p, "A")
            open_path(p, O_WRONLY | O_APPEND)
            k.step()
            p.sta_zp(FD_A)
            p.call(OP_DROP_XSTACK)
            pay.push(16, 0)
            call_on(p, OP_WRITE_XSTACK, FD_A)
            k.step()
            lseek(p, FD_A, 0, LLVM_SEEK_CUR)
            k.res(wide=True)
            with k.cleanup():
                close(p, FD_A)

        with c.check("open.trunc", OK(0)) as k:
            named(p, "A")
            open_path(p, O_WRONLY | O_TRUNC)
            k.step()
            p.sta_zp(FD_A)
            lseek(p, FD_A, 0, LLVM_SEEK_END)
            k.res(wide=True)
            with k.cleanup():
                close(p, FD_A)

        with c.check("open.rdwr", OK(RDWR)) as k:
            named(p, "A")
            open_path(p, O_RDWR)
            k.step()
            p.sta_zp(FD_A)
            p.call(OP_DROP_XSTACK)
            pay.push(RDWR, 0)
            call_on(p, OP_WRITE_XSTACK, FD_A)
            k.step()
            lseek(p, FD_A, 0, LLVM_SEEK_SET)
            k.step(wide=True)
            read_xstack(p, FD_A, RDWR)
            k.res()
            pay.popcheck(RDWR, 0)
            with k.cleanup():
                close(p, FD_A)

        with c.check("open.reopen", OK(RDWR)) as k:
            named(p, "A")
            open_path(p, O_RDONLY)
            k.step()
            p.sta_zp(FD_A)
            lseek(p, FD_A, 0, LLVM_SEEK_END)
            k.step(wide=True)
            lseek(p, FD_A, 0, LLVM_SEEK_SET)
            k.step(wide=True)
            read_xstack(p, FD_A, RDWR + 1)
            k.res()
            pay.popcheck(RDWR, 0)
            with k.cleanup():
                close(p, FD_A)


def descriptors(p, c, pay):
    p.jsr_abs("close_all")
    with c.section(needs=["open.rdwr"]):
        with c.check("dup.ok") as k:
            named(p, "A")
            open_path(p, O_RDONLY)
            k.step()
            p.sta_zp(FD_A)
            call_on(p, OP_DUP, FD_A)
            k.res()
            p.sta_zp(FD_B)
            # The lowest free descriptor, the one after A's.
            p.lda_zp(FD_A)
            p.inc_a()
            p.cmp_zp(FD_B)
            k.fail_if("bne")

        with c.check("dup.shared", OK(8), needs=["dup.ok"]) as k:
            read_xstack(p, FD_A, 8)
            k.step()
            lseek(p, FD_B, 0, LLVM_SEEK_CUR)
            k.res(wide=True)

        with c.check("dup2.ok", OK(14), needs=["dup.ok"]) as k:
            p.call(OP_DROP_XSTACK)
            p.push(0)
            p.lda_zp(FD_A)
            p.sta_abs(XSTACK)
            p.call_a(OP_DUP2, 14)
            k.res()

        with c.check("dup2.same", needs=["dup.ok"]) as k:
            p.call(OP_DROP_XSTACK)
            p.push(0)
            p.lda_zp(FD_A)
            p.sta_abs(XSTACK)
            call_on(p, OP_DUP2, FD_A)
            k.res()
            p.cmp_zp(FD_A)
            k.fail_if("bne")

        with c.check("dup2.range", ERR("EBADF"), needs=["dup.ok"]) as k:
            p.call(OP_DROP_XSTACK)
            p.push(0)
            p.lda_zp(FD_A)
            p.sta_abs(XSTACK)
            p.call_a(OP_DUP2, 16)
            k.res()

        with c.check("dup.close", OK(8), needs=["dup.shared"]) as k:
            call_on(p, OP_CLOSE, FD_A)
            k.step()
            p.store(FD_A, 0xFF)
            read_xstack(p, FD_B, 8)
            k.res()
            expect_bytes(p, k, payload(8, 8))
            p.call(OP_DROP_XSTACK)
            call_on(p, OP_CLOSE, FD_B)
            k.fail_if("bne")
            p.store(FD_B, 0xFF)
            # dup2.ok's 14 shares the file and its position too.
            p.call(OP_DROP_XSTACK)
            p.pushw(8)
            p.call_a(OP_READ_XSTACK, 14)
            expect_ax(p, k, 8)
            expect_bytes(p, k, payload(8, 16))
            p.call(OP_DROP_XSTACK)
            p.call_a(OP_CLOSE, 14)
            k.fail_if("bne")

        p.jsr_abs("close_all")
        # Eight files of the filesystem may be open at once.
        with c.check("limit.files", ERR("EMFILE")) as k:
            p.stz_zp(ROUNDS)
            p.symbol("files.open")
            named(p, "A")
            open_path(p, O_RDONLY)
            p.cpx_imm(0xFF)
            p.beq("files.refused")
            p.inc_zp(ROUNDS)
            p.lda_zp(ROUNDS)
            p.cmp_imm(9)
            p.far("bne", "files.open")
            # The ninth opened.
            k.res()
            p.jmp_abs(k.out)
            p.symbol("files.refused")
            k.res()
            p.lda_zp(ROUNDS)
            p.cmp_imm(8)
            k.fail_if("bne")
            with k.cleanup():
                p.jsr_abs("close_all")

    # Sixteen descriptors at most, the console's included.
    with c.check("limit.fds", ERR("EMFILE")) as k:
        path_text(p, "CON:")
        open_path(p, O_RDWR)
        k.step()
        p.sta_zp(FD_X)
        p.stz_zp(LAST)
        p.symbol("fds.dup")
        call_on(p, OP_DUP, FD_X)
        p.cpx_imm(0xFF)
        with p.branch("beq"):
            p.sta_zp(LAST)
            p.bra("fds.dup")
        k.res()
        p.lda_zp(LAST)
        p.cmp_imm(15)
        k.fail_if("bne")
        with k.cleanup():
            p.jsr_abs("close_all")


def two_files(p, c, pay):
    with c.section(needs=["open.rdwr"]):
        with c.check("copy.open") as k:
            pay.xfill(0x0000, COPY, 0)
            named(p, "A")
            open_path(p, O_WRONLY | O_TRUNC)
            k.step()
            p.sta_zp(FD_A)
            xram_io(p, OP_WRITE_XRAM, FD_A, 0x0000, COPY)
            k.step()
            expect_ax(p, k, COPY)
            close(p, FD_A)
            named(p, "A")
            open_path(p, O_RDONLY)
            k.step()
            p.sta_zp(FD_A)
            named(p, "B")
            open_path(p, O_WRONLY | O_CREAT | O_TRUNC)
            k.res()
            p.sta_zp(FD_B)

        with c.check("copy.run", OK(COPY), needs=["copy.open"]) as k:
            p.stz_zp(POS)
            p.stz_zp(POS + 1)
            p.stz_zp(ROUNDS)
            p.symbol("copy.round")
            xram_io(p, OP_READ_XRAM, FD_A, 0x2000, COPY_BLOCK)
            k.step()
            p.sta_zp(COUNT)
            p.stx_zp(COUNT + 1)
            p.ora_zp(COUNT + 1)
            p.far("beq", "copy.end")
            p.inc_zp(ROUNDS)
            p.pushw(0x2000)
            p.lda_zp(COUNT + 1)
            p.sta_abs(XSTACK)
            p.lda_zp(COUNT)
            p.sta_abs(XSTACK)
            call_on(p, OP_WRITE_XRAM, FD_B)
            k.step()
            p.cmp_zp(COUNT)
            k.fail_if("bne")
            p.clc()
            p.lda_zp(POS)
            p.adc_zp(COUNT)
            p.sta_zp(POS)
            p.lda_zp(POS + 1)
            p.adc_zp(COUNT + 1)
            p.sta_zp(POS + 1)
            for var in (FD_A, FD_B):
                lseek(p, var, 0, LLVM_SEEK_CUR)
                k.step(wide=True)
                p.cmp_zp(POS)
                k.fail_if("bne")
                p.cpx_zp(POS + 1)
                k.fail_if("bne")
            p.lda_zp(ROUNDS)
            p.cmp_imm(COPY // COPY_BLOCK + 1)
            p.far("bcc", "copy.round")
            k.bad()
            p.symbol("copy.end")
            p.lda_zp(ROUNDS)
            p.cmp_imm(COPY // COPY_BLOCK)
            k.fail_if("bne")
            p.lda_zp(POS)
            p.sta_zp(c.RES)
            p.lda_zp(POS + 1)
            p.sta_zp(c.RES + 1)

        with c.check("copy.close", needs=["copy.open"]) as k:
            call_on(p, OP_CLOSE, FD_A)
            k.step()
            p.store(FD_A, 0xFF)
            call_on(p, OP_CLOSE, FD_B)
            k.res()
            p.store(FD_B, 0xFF)

        with c.check("copy.compare", OK(COPY), needs=["copy.close"]) as k:
            for name, var in (("A", FD_A), ("B", FD_B)):
                named(p, name)
                open_path(p, O_RDONLY)
                k.step()
                p.sta_zp(var)
            p.stz_zp(POS)
            p.stz_zp(POS + 1)
            p.symbol("compare.round")
            xram_io(p, OP_READ_XRAM, FD_A, 0x0000, COPY_BLOCK)
            k.step()
            p.sta_zp(COUNT)
            p.stx_zp(COUNT + 1)
            xram_io(p, OP_READ_XRAM, FD_B, 0x0200, COPY_BLOCK)
            k.step()
            p.cmp_zp(COUNT)
            k.fail_if("bne")
            p.cpx_zp(COUNT + 1)
            k.fail_if("bne")
            p.lda_zp(COUNT)
            p.ora_zp(COUNT + 1)
            p.far("beq", "compare.end")
            for port, addr in ((RW0_ADDR, 0x0000), (RW1_ADDR, 0x0200)):
                p.store(port, addr & 0xFF)
                p.store(port + 1, addr >> 8)
            p.store(RW0_STEP, 1)
            p.store(RW1_STEP, 1)
            p.ldy_zp(COUNT + 1)
            p.ldx_zp(COUNT)
            p.symbol("compare.byte")
            p.lda_abs(RW0_DATA)
            p.cmp_abs(RW1_DATA)
            k.fail_if("bne")
            p.cpx_imm(0)
            with p.branch("bne"):
                p.dey()
            p.dex()
            p.txa()
            with p.branch("bne"):
                p.tya()
                p.beq("compare.next")
            p.bra("compare.byte")
            p.symbol("compare.next")
            p.clc()
            p.lda_zp(POS)
            p.adc_zp(COUNT)
            p.sta_zp(POS)
            p.lda_zp(POS + 1)
            p.adc_zp(COUNT + 1)
            p.sta_zp(POS + 1)
            p.jmp_abs("compare.round")
            p.symbol("compare.end")
            p.lda_zp(POS)
            p.sta_zp(c.RES)
            p.lda_zp(POS + 1)
            p.sta_zp(c.RES + 1)
            with k.cleanup():
                close(p, FD_A)
                close(p, FD_B)

        # Two descriptors that write one file would each keep its own end.
        for name, mode in (("open.writers", O_WRONLY), ("open.readers", O_RDONLY)):
            with c.check(name, ERR("EBUSY")) as k:
                named(p, "A")
                open_path(p, O_WRONLY)
                k.step()
                p.sta_zp(FD_A)
                named(p, "A")
                open_path(p, mode)
                k.res()
                p.sta_zp(FD_X)
                with k.cleanup():
                    close(p, FD_X)
                    close(p, FD_A)


def syncs(p, c):
    with c.check("sync.badfd", ERR("EBADF")) as k:
        p.call_a(OP_SYNCFS, 15)
        k.res()

    with c.check("sync.con") as k:
        path_text(p, "CON:")
        open_path(p, O_RDWR)
        k.step()
        p.sta_zp(FD_X)
        call_on(p, OP_SYNCFS, FD_X)
        k.res()
        with k.cleanup():
            close(p, FD_X)


def chmod(p, name, attr, mask):
    named(p, name)
    p.jsr_abs("push_path")
    p.push(attr)
    p.call_a(OP_CHMOD, mask)


def stat_attr(p, c, k, name):
    """STAT of <name>; the check's value is its attribute byte."""
    named(p, name)
    stat(p)
    k.step()
    p.jsr_abs("stat_pop")
    res_from(p, c, STATBUF + STAT_FATTRIB, 1)


def utime(p, name, mdate, mtime, crdate, crtime):
    named(p, name)
    p.jsr_abs("push_path")
    p.pushw(mdate)
    p.pushw(mtime)
    p.pushw(crdate)
    p.store(API_X, crtime >> 8)
    p.call_a(OP_UTIME, crtime & 0xFF)


def attributes(p, c):
    p.jsr_abs("close_all")
    with c.section(needs=["copy.compare"], drive=True):
        with c.check("stat.file", OK(COPY)) as k:
            named(p, "A")
            stat(p)
            k.step()
            p.jsr_abs("stat_pop")
            res_from(p, c, STATBUF + STAT_FSIZE, 4)
            p.lda_abs(STATBUF + STAT_FATTRIB)
            p.and_imm(AM_ARC | AM_DIR)
            p.cmp_imm(AM_ARC)
            k.fail_if("bne")
            stat_name_is(p, FILES["A"])
            k.fail_if("bne")

        with c.check("stat.dir") as k:
            named(p, "P")
            stat(p)
            k.step()
            p.jsr_abs("stat_pop")
            p.lda_abs(STATBUF + STAT_FATTRIB)
            p.and_imm(AM_DIR)
            k.fail_if("beq")
            stat_name_is(p, BASE)
            k.fail_if("bne")

        with c.check("chmod.rdo", OK(AM_ARC | AM_RDO), fmt="hex2") as k:
            chmod(p, "A", AM_RDO, AM_RDO)
            k.step()
            stat_attr(p, c, k, "A")

        with c.check("rdo.open", ERR("EACCES"), needs=["chmod.rdo"]) as k:
            named(p, "A")
            open_path(p, O_WRONLY)
            k.res()
            p.sta_zp(FD_X)
            with k.cleanup():
                close(p, FD_X)

        with c.check("rdo.remove", ERR("EACCES"), needs=["chmod.rdo"]) as k:
            named(p, "A")
            path_op(p, OP_REMOVE)
            k.res()

        with c.check("chmod.hid", OK(AM_ARC | AM_RDO | AM_HID), fmt="hex2") as k:
            chmod(p, "A", AM_HID, AM_HID)
            k.step()
            stat_attr(p, c, k, "A")

        with c.check("chmod.dirbit", OK(AM_DIR), fmt="hex2") as k:
            named(p, "P")
            p.jsr_abs("push_path")
            p.push(0)
            p.call_a(OP_CHMOD, AM_DIR)
            k.step()
            stat_attr(p, c, k, "P")
            res_and(p, c, AM_DIR)

        with c.check("chmod.clear", OK(AM_ARC), fmt="hex2") as k:
            chmod(p, "A", 0, AM_RDO | AM_HID | AM_SYS)
            k.step()
            stat_attr(p, c, k, "A")

        def stamps(k, date, time):
            named(p, "A")
            stat(p)
            k.step()
            p.jsr_abs("stat_pop")
            res_from(p, c, STATBUF + time, 2)
            for i in (0, 1):
                p.lda_abs(STATBUF + date + i)
                p.sta_zp(c.RES + 2 + i)

        # The value is the date word, then the time word, in hex.
        with c.check("utime.mtime", OK(MDATE << 16 | MTIME), fmt="hex8") as k:
            utime(p, "A", MDATE, MTIME, 0, 0)
            k.step()
            stamps(k, STAT_FDATE, STAT_FTIME)

        with c.check("utime.crtime", OK(CRDATE << 16 | CRTIME), fmt="hex8") as k:
            utime(p, "A", 0, 0, CRDATE, CRTIME)
            k.step()
            stamps(k, STAT_CRDATE, STAT_CRTIME)

        with c.check("utime.keep", OK(MDATE << 16 | MTIME), fmt="hex8",
                     needs=["utime.mtime"]) as k:
            utime(p, "A", 0, 0, 0, 0)
            k.step()
            stamps(k, STAT_FDATE, STAT_FTIME)

        with c.check("chmod.missing", ERR("ENOENT")) as k:
            under(p, "NOPE")
            p.jsr_abs("push_path")
            p.push(AM_RDO)
            p.call_a(OP_CHMOD, AM_RDO)
            k.res()


def renames(p, c):
    with c.section(needs=["copy.compare"], drive=True):
        with c.check("mkdir.sub") as k:
            named(p, "D")
            path_op(p, OP_MKDIR)
            k.res()

        def rename(old, new):
            for name in (old, new):
                if isinstance(name, tuple):
                    path_text(p, name[0])
                else:
                    named(p, name)
                p.jsr_abs("push_path")
            p.call(OP_RENAME)

        with c.check("rename.ok") as k:
            rename("A", "C")
            k.step()
            named(p, "A")
            stat(p)
            k.err_is("ENOENT")
            named(p, "C")
            stat(p)
            k.res()
            p.call(OP_DROP_XSTACK)

        with c.check("rename.missing", ERR("ENOENT")) as k:
            under(p, "NOPE")
            p.jsr_abs("push_path")
            under(p, "X")
            p.jsr_abs("push_path")
            p.call(OP_RENAME)
            k.res()

        # C is made shorter than B, so B's size says which one it is.
        with c.check("rename.replace", OK(10), needs=["rename.ok"]) as k:
            write_ten(p, k, "C")
            rename("C", "B")
            k.step()
            named(p, "C")
            stat(p)
            k.err_is("ENOENT")
            p.call(OP_DROP_XSTACK)
            named(p, "B")
            stat(p)
            k.step()
            p.jsr_abs("stat_pop")
            res_from(p, c, STATBUF + STAT_FSIZE, 4)

        with c.check("rename.ontodir", ERR("EACCES"), needs=["mkdir.sub"]) as k:
            rename("B", "D")
            k.res()

        with c.check("rename.xdrive", ERR("ENODEV")) as k:
            rename("B", ("ROM:x",))
            k.res()

        with c.check("rename.empty", ERR("ENOENT")) as k:
            rename("B", ("",))
            k.res()

        with c.check("remove.file") as k:
            named(p, "B")
            path_op(p, OP_REMOVE)
            k.step()
            named(p, "B")
            stat(p)
            k.err_is("ENOENT")
            p.call(OP_DROP_XSTACK)

        with c.check("remove.missing", ERR("ENOENT")) as k:
            named(p, "B")
            path_op(p, OP_REMOVE)
            k.res()


def write_ten(p, k, name):
    named(p, name)
    open_path(p, O_WRONLY | O_CREAT | O_TRUNC)
    k.step()
    p.sta_zp(FD_X)
    p.call(OP_DROP_XSTACK)
    for b in b"0123456789":
        p.push(b)
    call_on(p, OP_WRITE_XSTACK, FD_X)
    k.step()
    expect_ax(p, k, 10)
    close(p, FD_X)


def directories(p, c):
    p.jsr_abs("close_all")
    with c.section(needs=["mkdir.sub"], drive=True):
        with c.check("dir.fill") as k:
            write_ten(p, k, "A")
            write_ten(p, k, "D4")
            with k.cleanup():
                close(p, FD_X)

        with c.check("opendir.ok", RANGE(0, 7)) as k:
            named(p, "P")
            p.jsr_abs("push_path")
            p.call(OP_OPENDIR)
            k.res()
            p.sta_zp(DD)

    # FIRST and SECOND are 1 for TEMP1.TMP and 2 for TEMPDIR, as READDIR
    # gave them.
    def entry(k):
        """READDIR of DD; T is 0 at the end, 1 or 2 for the two entries, or
        3 for any other."""
        p.call(OP_DROP_XSTACK)
        call_on(p, OP_READDIR, DD)
        k.step()
        p.jsr_abs("stat_pop")
        p.jsr_abs("entry_kind")

    def entry_kind_routine():
        p.symbol("entry_kind")
        p.store(T, 0)
        p.lda_abs(STATBUF + STAT_FNAME)
        p.beq("entry_kind.end")
        p.inc_zp(T)
        stat_name_is(p, FILES["A"])
        p.beq("entry_kind.file")
        p.inc_zp(T)
        stat_name_is(p, SUBDIR)
        p.beq("entry_kind.dir")
        p.inc_zp(T)
        p.rts()
        p.symbol("entry_kind.file")
        p.lda_abs(STATBUF + STAT_FATTRIB)
        p.and_imm(AM_DIR)
        p.beq("entry_kind.end")
        p.store(T, 3)
        p.rts()
        p.symbol("entry_kind.dir")
        p.lda_abs(STATBUF + STAT_FATTRIB)
        p.and_imm(AM_DIR)
        p.bne("entry_kind.end")
        p.store(T, 3)
        p.symbol("entry_kind.end")
        p.rts()

    over = p.local("over")
    p.jmp_abs(over)
    entry_kind_routine()
    p.symbol(over)

    with c.section(needs=["opendir.ok"], drive=True):
        with c.check("readdir.all", OK(2)) as k:
            p.stz_zp(FIRST)
            p.stz_zp(SECOND)
            p.stz_zp(SEEN)
            p.stz_zp(ROUNDS)
            p.symbol("readdir.next")
            entry(k)
            p.lda_zp(T)
            p.far("beq", "readdir.end")
            p.inc_zp(ROUNDS)
            p.cmp_imm(3)
            k.fail_if("beq")
            p.ora_zp(SEEN)
            p.sta_zp(SEEN)
            p.lda_zp(FIRST)
            with p.branch("bne"):
                p.lda_zp(T)
                p.sta_zp(FIRST)
                p.bra("readdir.again")
            p.lda_zp(T)
            p.sta_zp(SECOND)
            p.symbol("readdir.again")
            p.lda_zp(ROUNDS)
            p.cmp_imm(4)
            p.far("bcc", "readdir.next")
            p.symbol("readdir.end")
            p.lda_zp(SEEN)
            p.cmp_imm(3)
            k.fail_if("bne")
            p.lda_zp(ROUNDS)
            p.sta_zp(c.RES)

        with c.check("telldir.end", OK(2), needs=["readdir.all"]) as k:
            call_on(p, OP_TELLDIR, DD)
            k.res(wide=True)

        # From the end, a seek back to 1 has to rewind and read one entry.
        with c.check("seekdir.ok", needs=["readdir.all"]) as k:
            p.call(OP_DROP_XSTACK)
            p.pushl(1)
            call_on(p, OP_SEEKDIR, DD)
            k.step()
            entry(k)
            p.lda_zp(T)
            p.cmp_zp(SECOND)
            k.fail_if("bne")

        with c.check("rewinddir", needs=["readdir.all"]) as k:
            call_on(p, OP_REWINDDIR, DD)
            k.step()
            entry(k)
            p.lda_zp(T)
            p.cmp_zp(FIRST)
            k.fail_if("bne")

        with c.check("seekdir.range", ERR("EINVAL")) as k:
            p.pushl(99)
            call_on(p, OP_SEEKDIR, DD)
            k.res()

        with c.check("closedir.ok") as k:
            call_on(p, OP_CLOSEDIR, DD)
            k.res()

        with c.check("closedir.again", ERR("EBADF")) as k:
            call_on(p, OP_CLOSEDIR, DD)
            k.res()
            p.store(DD, 0xFF)

    with c.check("opendir.missing", ERR("ENOENT"), drive=True) as k:
        under(p, "NOPE")
        p.jsr_abs("push_path")
        p.call(OP_OPENDIR)
        k.res()
        p.sta_zp(DD)
        with k.cleanup():
            closedir(p, DD)

    with c.check("opendir.rom", ERR("ENODEV")) as k:
        path_text(p, "ROM:")
        p.jsr_abs("push_path")
        p.call(OP_OPENDIR)
        k.res()
        p.sta_zp(DD)
        with k.cleanup():
            closedir(p, DD)

    with c.section(needs=["opendir.ok"], drive=True):
        with c.check("limit.dirs", ERR("EMFILE")) as k:
            p.stz_zp(ROUNDS)
            p.symbol("dirs.open")
            named(p, "P")
            p.jsr_abs("push_path")
            p.call(OP_OPENDIR)
            p.cpx_imm(0xFF)
            p.beq("dirs.refused")
            p.inc_zp(ROUNDS)
            p.lda_zp(ROUNDS)
            p.cmp_imm(9)
            p.far("bne", "dirs.open")
            # The ninth opened.
            k.res()
            p.jmp_abs(k.out)
            p.symbol("dirs.refused")
            k.res()
            p.lda_zp(ROUNDS)
            p.cmp_imm(8)
            k.fail_if("bne")
            with k.cleanup():
                p.jsr_abs("close_all")

    with c.section(needs=["dir.fill"], drive=True):
        with c.check("rmdir.notempty", ERR("EEXIST")) as k:
            named(p, "D")
            path_op(p, OP_REMOVE)
            k.res()

        with c.check("rmdir.ok") as k:
            named(p, "D4")
            path_op(p, OP_REMOVE)
            k.step()
            named(p, "D")
            path_op(p, OP_REMOVE)
            k.res()


def drive_path(p, suffix=""):
    copy(p, DRIVE, PATH)
    p.jsr_abs("path_len")
    if suffix:
        ptr(p, PTR2, p.string(suffix))
        p.jsr_abs("path_raw")


def drive_info(p, c):
    with c.check("getfree.ok", RANGE(1, 0xFFFFFFFF), drive=True) as k:
        drive_path(p)
        p.call(OP_DROP_XSTACK)
        path_op(p, OP_GETFREE)
        k.step()
        # The free count is on top, then the total.
        for i in range(4):
            p.lda_abs(XSTACK)
            p.sta_abs(STATBUF + i)
        for i in range(4):
            p.lda_abs(XSTACK)
            p.sta_zp(c.RES + i)
        # free <= total
        p.sec()
        for i in range(4):
            p.lda_zp(c.RES + i)
            p.sbc_abs(STATBUF + i)
        k.fail_if("bcc")

    with c.check("getlabel.ok", RANGE(0, 11), drive=True) as k:
        drive_path(p)
        p.call(OP_DROP_XSTACK)
        path_op(p, OP_GETLABEL)
        k.step()
        p.sta_zp(LABELN)
        p.tay()
        p.ldx_imm(0)
        p.symbol("label.pop")
        p.cpy_imm(0)
        p.beq("label.popped")
        p.cpx_imm(11)
        k.fail_if("bcs")
        p.lda_abs(XSTACK)
        p.sta_abx(LABEL_OLD)
        p.inx()
        p.dey()
        p.bra("label.pop")
        p.symbol("label.popped")
        p.stz_abx(LABEL_OLD)
        p.call(OP_DROP_XSTACK)

    with c.check("getlabel.path", ERR("EINVAL")) as k:
        drive_path(p, "x")
        p.call(OP_DROP_XSTACK)
        path_op(p, OP_GETLABEL)
        k.res()
        p.call(OP_DROP_XSTACK)

    # SAVE: is the ROM's own, so its label changes and comes back. No other
    # drive is written: a user's drive is never renamed, so there the label
    # is only read again, and must not have changed.
    with c.check("setlabel.ok", needs=["getlabel.ok"], drive=True) as k:
        p.lda_zp(ISSAVE)
        p.far("beq", "setlabel.reread")
        drive_path(p, LABEL)
        path_op(p, OP_SETLABEL)
        k.step()
        p.jsr_abs("label_get")
        k.step()
        expect_ax(p, k, len(LABEL))
        expect_text(p, k, LABEL_NEW, LABEL)
        drive_path(p)
        ptr(p, PTR2, LABEL_OLD)
        p.jsr_abs("path_raw")
        path_op(p, OP_SETLABEL)
        k.res()
        p.jmp_abs(k.out)
        p.symbol("setlabel.reread")
        p.jsr_abs("label_get")
        k.res()
        p.cmp_zp(LABELN)
        k.fail_if("bne")
        ptr(p, PTR2, LABEL_OLD)
        ptr(p, PTR3, LABEL_NEW)
        p.jsr_abs("streq")
        k.fail_if("bne")

    with c.check("setlabel.nodrive", ERR("EINVAL")) as k:
        path_text(p, "NODRIVE")
        path_op(p, OP_SETLABEL)
        k.res()


def devices(p, c, pay):
    p.jsr_abs("close_all")
    with c.check("con.open", OK(1)) as k:
        path_text(p, "CON:")
        open_path(p, O_RDWR)
        k.step()
        p.sta_zp(FD_X)
        call_on(p, OP_ISATTY, FD_X)
        k.res()
        with k.cleanup():
            close(p, FD_X)

    with c.check("tty.open", RANGE(3, 15)) as k:
        path_text(p, "TTY:")
        open_path(p, O_RDWR)
        k.res()
        p.sta_zp(FD_X)
        with k.cleanup():
            close(p, FD_X)

    read = 300
    with c.check("rom.read", OK(read)) as k:
        path_text(p, "ROM:" + ASSET)
        open_path(p, O_RDONLY)
        k.step()
        p.sta_zp(FD_R)
        xram_io(p, OP_READ_XRAM, FD_R, 0x3000, read)
        k.res()
        pay.xcheck(0x3000, read, 0)

    with c.check("rom.write", ERR("EACCES")) as k:
        path_text(p, "ROM:" + ASSET)
        open_path(p, O_WRONLY)
        k.res()
        p.sta_zp(FD_X)
        with k.cleanup():
            close(p, FD_X)

    with c.check("rom.missing", ERR("ENOENT")) as k:
        path_text(p, "ROM:nope")
        open_path(p, O_RDONLY)
        k.res()
        p.sta_zp(FD_X)
        with k.cleanup():
            close(p, FD_X)

    with c.check("rom.stat", ERR("ENODEV")) as k:
        path_text(p, "ROM:")
        stat(p)
        k.res()
        p.call(OP_DROP_XSTACK)


def exec_path(p, text):
    """EXEC of <text> with no arguments."""
    path_text(p, text)
    p.call(OP_DROP_XSTACK)
    p.jsr_abs("push_path")
    p.pushw(0)
    p.pushw(4)
    p.call(OP_EXEC)


def execs(p, c):
    # No EXEC here may start anything. exec.busy is refused twice over, by
    # the open ROM: file and by its path; the others, which run with nothing
    # open because EBUSY comes before EACCES, by their path alone.
    with c.check("exec.busy", ERR("EBUSY"), needs=["rom.read"]) as k:
        exec_path(p, "ROM:" + ASSET)
        k.res()
        with k.cleanup():
            close(p, FD_R)

    with c.check("exec.save", ERR("EACCES")) as k:
        p.jsr_abs("close_all")
        exec_path(p, "SAVE:" + EXEC_NAME)
        k.res()

    # CHDRIVE, op 0x2A, is CHDIR by another number.
    with c.check("chdir.save") as k:
        path_text(p, "SAVE:")
        path_op(p, OP_CHDRIVE)
        k.res()

    with c.check("exec.relsave", ERR("EACCES"), needs=["chdir.save"]) as k:
        exec_path(p, EXEC_NAME)
        k.res()
        with k.cleanup():
            copy(p, CWD0, PATH)
            p.jsr_abs("path_len")
            path_op(p, OP_CHDIR)


def clean_after(p, c):
    p.jsr_abs("close_all")
    with c.section(drive=True):
        # Every name is tried, so one that will not go leaves no other.
        with c.check("clean.files") as k:
            for name in ("A", "B", "C"):
                chmod(p, name, 0, AM_RDO)
            p.stz_zp(CLEANERR)
            for name in ("D4", "D", "A", "B", "C"):
                named(p, name)
                path_op(p, OP_REMOVE)
                k.res()
                kept = p.local("clean")
                p.lda_zp(CLEANERR)
                p.bne(kept)
                p.lda_zp(c.RESERR)
                p.cmp_imm(ERRNO["ENOENT"])
                p.beq(kept)
                p.sta_zp(CLEANERR)
                p.symbol(kept)
            p.lda_zp(CLEANERR)
            p.sta_zp(c.RESERR)

        with c.check("clean.base") as k:
            named(p, "P")
            path_op(p, OP_REMOVE)
            k.res()

        with c.check("clean.gone", ERR("ENOENT")) as k:
            named(p, "P")
            stat(p)
            k.res()
            p.call(OP_DROP_XSTACK)

    with c.check("clean.cwd") as k:
        getcwd(p, CWDT)
        k.step()
        ptr(p, PTR2, CWD0)
        ptr(p, PTR3, CWDT)
        p.jsr_abs("streq")
        k.fail_if("bne")


def filetest_rom():
    p = build()
    p.rom.add_asset(ASSET, payload(ASSET_SIZE))
    return p


def checks():
    """The names of the checks, in the order the ROM runs them."""
    if not CHECKS:
        build()
    return list(CHECKS)


# ---- ctest ----------------------------------------------------------------

def _run(drive):
    """ctest runs it in the test's own folder, and gives the emulator's
    --save-file in the arguments."""
    import os
    import run
    sys.exit(run.main(["emu", "--drive", drive, "--work", os.getcwd(), "--"]
                      + sys.argv[1:]))


def test_filetest_save():
    """The whole file API on SAVE:, the .sav that ctest gives the run."""
    _run("SAVE:")


def test_filetest_fs():
    """The whole file API on the host's own drive, in the test's folder."""
    _run("host")


ROMS = {"filetest": filetest_rom}
TESTS = {"filetest_save": test_filetest_save, "filetest_fs": test_filetest_fs}

if __name__ == "__main__":
    from rp6502_rom import main
    main(globals())
