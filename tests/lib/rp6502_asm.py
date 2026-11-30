#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

import argparse
import os
import re
import sys
from contextlib import contextmanager

import build
import rp6502

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
CODEGEN = os.path.join(ROOT, "vendor", "chips", "codegen")

ORG = 0x0300

RIA_READY = 0xFFE0
RIA_TX = 0xFFE1
RIA_RX = 0xFFE2
RW0_DATA = 0xFFE4
RW0_STEP = 0xFFE5
RW0_ADDR = 0xFFE6
RW1_DATA = 0xFFE8
RW1_STEP = 0xFFE9
RW1_ADDR = 0xFFEA
XSTACK = 0xFFEC
API_ERRNO = 0xFFED
API_OP = 0xFFEF
API_CALL = 0xFFF1
API_A = 0xFFF4
API_X = 0xFFF6
API_SREG = 0xFFF8

VIA_T1_LO = 0xFFD4
VIA_T1_HI = 0xFFD5
VIA_T1L_LO = 0xFFD6
VIA_T1L_HI = 0xFFD7
VIA_ACR = 0xFFDB
VIA_IFR = 0xFFDD
VIA_IER = 0xFFDE

OP_DROP_XSTACK = 0x00
OP_XREG = 0x01
OP_ERRNO_OPT = 0x06
OP_ARGV = 0x08
OP_EXEC = 0x09
OP_ATTR_GET = 0x0A
OP_ATTR_SET = 0x0B
OP_ISATTY = 0x11
OP_DUP = 0x12
OP_DUP2 = 0x13
OP_OPEN = 0x14
OP_CLOSE = 0x15
OP_READ_XSTACK = 0x16
OP_READ_XRAM = 0x17
OP_WRITE_XSTACK = 0x18
OP_WRITE_XRAM = 0x19
OP_LSEEK = 0x1A
OP_REMOVE = 0x1B
OP_RENAME = 0x1C
OP_LSEEK_LLVM = 0x1D
OP_SYNCFS = 0x1E
OP_STAT = 0x1F
OP_OPENDIR = 0x20
OP_READDIR = 0x21
OP_CLOSEDIR = 0x22
OP_TELLDIR = 0x23
OP_SEEKDIR = 0x24
OP_REWINDDIR = 0x25
OP_CHMOD = 0x26
OP_UTIME = 0x27
OP_MKDIR = 0x28
OP_CHDIR = 0x29
OP_CHDRIVE = 0x2A
OP_GETCWD = 0x2B
OP_SETLABEL = 0x2C
OP_GETLABEL = 0x2D
OP_GETFREE = 0x2E
OP_GMTIME = 0x3A
OP_LOCALTIME = 0x3B
OP_STRFTIME = 0x3D
OP_TIME_SET = 0x3E
OP_TIME_GET = 0x3F
OP_EXIT = 0xFF

O_RDONLY = 0x01
O_WRONLY = 0x02
O_RDWR = 0x03
O_CREAT = 0x10
O_TRUNC = 0x20
O_APPEND = 0x40
O_EXCL = 0x80

# These are cc65's whence values, which differ from POSIX's.
SEEK_CUR, SEEK_END, SEEK_SET = 0, 1, 2
# LSEEK_LLVM takes the POSIX ones.
LLVM_SEEK_SET, LLVM_SEEK_CUR, LLVM_SEEK_END = 0, 1, 2

# The attribute bits of a STAT or a READDIR, and of CHMOD.
AM_RDO, AM_HID, AM_SYS, AM_DIR, AM_ARC = 0x01, 0x02, 0x04, 0x10, 0x20

# The layout of the entry STAT and READDIR leave on the xstack, which pops in
# this order (osal/dir.h's f_stat_t): the offset of each field.
STAT_FSIZE, STAT_FDATE, STAT_FTIME = 0, 4, 6
STAT_CRDATE, STAT_CRTIME, STAT_FATTRIB = 8, 10, 12
STAT_ALTNAME, STAT_FNAME = 13, 26
STAT_SIZE = STAT_FNAME + 256

# ERRNO_OPT 2 selects llvm-mos's errno numbers.
ERRNO_OPT_LLVM = 2


def _errnos():
    """The llvm-mos errno of each name, as src/core/api/api.c defines it, so
    a test's names never drift from the firmware's."""
    path = os.path.join(ROOT, "src", "core", "api", "api.c")
    with open(path, encoding="utf-8") as f:
        text = f.read()
    return {m[1]: int(m[2]) for m in
            re.finditer(r"#define API_LLVM_(E[A-Z0-9]+) (\d+)\b", text)}


ERRNO = _errnos()


class AsmError(Exception):
    """AsmError is raised when a program cannot be assembled, and when
    vendor/chips/codegen/w65c02_gen.py, the source of the instruction
    table, is missing."""


def _dasm():
    path = os.path.join(CODEGEN, "w65c02_gen.py")
    if not os.path.exists(path):
        raise AsmError(
            "vendor/chips is empty; the instruction set is read from it.\n"
            "  git submodule update --init vendor/chips")
    return build.load_module(path, "w65c02_gen_vendored").DASM


_WIDTH = {
    "IMP": 0, "ACC": 0,
    "IMM": 1, "ZP": 1, "ZPX": 1, "ZPY": 1, "IZX": 1, "IZY": 1, "IZP": 1,
    "REL": 1,
    "ABS": 2, "ABX": 2, "ABY": 2, "IND": 2, "IAX": 2,
}

_SPELL = {
    "ASLA": "asl_a", "LSRA": "lsr_a", "ROLA": "rol_a", "RORA": "ror_a",
    "INCA": "inc_a", "DECA": "dec_a",
    "JMPI": "jmp_ind", "JMPX": "jmp_iax", "BITIMM": "bit_imm",
}


def _name(mnemonic, mode):
    if mnemonic in _SPELL:
        return _SPELL[mnemonic]
    lower = mnemonic.lower()
    if mode in ("IMP", "REL"):
        return lower
    return f"{lower}_{mode.lower()}"


def _table():
    out = {}
    for opcode, (mnemonic, mode) in enumerate(_dasm()):
        if mode not in _WIDTH or mnemonic.startswith("NOP") and mnemonic != "NOP":
            continue
        if mnemonic == "NOP" and mode != "IMP":
            continue
        name = _name(mnemonic, mode)
        if name not in out:
            out[name] = (opcode, _WIDTH[mode], mode == "REL")
    return out


OPCODES = _table()

BRANCHES = {n: op for n, (op, _, rel) in OPCODES.items() if rel}


class _Half:
    """The low or the high byte of a symbol's address, as an immediate
    operand: lda_imm(lo("name"))."""

    def __init__(self, name, high):
        self.name = name
        self.high = high


def lo(name):
    """The low byte of the address of the symbol <name>, for an immediate."""
    return _Half(name, False)


def hi(name):
    """The high byte of the address of the symbol <name>, for an immediate."""
    return _Half(name, True)


class Asm:
    def __init__(self, org=ORG):
        self.org = org
        self._b = bytearray()
        self._sym = {}
        self._fix = []
        self._n = 0
        self._strings = {}
        self._pool = []
        self._tail = []
        self.rom = rp6502.ROM()

    def symbol(self, name):
        if name in self._sym:
            raise AsmError(f"symbol already defined: {name} "
                           f"at ${self._sym[name]:04X}")
        self._sym[name] = self.org + len(self._b)
        return name

    def address(self, name):
        """The address of a symbol defined so far."""
        return self._sym[name]

    def local(self, hint="L"):
        self._n += 1
        return f"{hint}.{self._n}"

    def data(self, by):
        self._b += bytes(by)

    def byte(self, v):
        """A byte: a number, or lo() or hi() of a symbol, fixed up."""
        self._b += bytes((self._byte("byte", v),))

    def word(self, v):
        """A little-endian address: a number, or a symbol's, fixed up."""
        self._b += bytes(self._addr("word", v))

    def string(self, text):
        """The symbol of a NUL-terminated copy of <text>, kept in a pool that
        code() puts after the program. Equal texts share one copy."""
        if isinstance(text, str):
            text = text.encode("latin-1")
        if text not in self._strings:
            name = f"str.{len(self._strings) + 1}"
            self._strings[text] = name
            self._pool.append((name, text + b"\0"))
        return self._strings[text]

    def here(self):
        return self.org + len(self._b)

    def _byte(self, name, v):
        if isinstance(v, _Half):
            self._fix.append((len(self._b), v.name, "hi" if v.high else "lo"))
            return 0
        if not isinstance(v, int) or not 0 <= v <= 0xFF:
            raise AsmError(f"{name}: {v!r} is not a byte")
        return v

    def _addr(self, name, v):
        if isinstance(v, str):
            self._fix.append((len(self._b), v, "abs"))
            return 0, 0
        if not isinstance(v, int) or not 0 <= v <= 0xFFFF:
            raise AsmError(f"{name}: {v!r} is not an address")
        return v & 0xFF, v >> 8

    def _rel(self, name, v):
        if isinstance(v, str):
            self._fix.append((len(self._b), v, "rel"))
            return 0
        raise AsmError(f"{name}: a branch goes to a symbol, not {v!r}")

    @contextmanager
    def branch(self, mnemonic):
        if mnemonic not in BRANCHES:
            raise AsmError(f"{mnemonic} is not a branch")
        self._b += bytes((BRANCHES[mnemonic], 0))
        at = len(self._b) - 1
        yield
        d = len(self._b) - at - 1
        if d > 127:
            raise AsmError(f"{mnemonic} over {d} bytes, out of reach")
        self._b[at] = d

    def at_end(self, fn):
        """Runs fn(self) in code(), after the program and before the string
        pool, for tables that are only complete once the program is."""
        self._tail.append(fn)

    def code(self):
        tail, self._tail = self._tail, []
        for fn in tail:
            fn(self)
        for name, text in self._pool:
            self.symbol(name)
            self.data(text)
        self._pool = []
        end = self.org + len(self._b)
        if end > 0x10000:
            raise AsmError(f"program runs past $FFFF: "
                           f"{len(self._b)} bytes at ${self.org:04X}")
        missing = sorted({n for _, n, _ in self._fix if n not in self._sym})
        if missing:
            raise AsmError("undefined symbol: " + ", ".join(missing))
        for at, name, kind in self._fix:
            target = self._sym[name]
            if kind == "lo":
                self._b[at] = target & 0xFF
            elif kind == "hi":
                self._b[at] = target >> 8
            elif kind == "rel":
                d = target - (self.org + at + 1)
                if not -128 <= d <= 127:
                    raise AsmError(
                        f"branch to {name} at ${target:04X} is {d} bytes "
                        f"from ${self.org + at + 1:04X}, out of reach")
                self._b[at] = d & 0xFF
            else:
                self._b[at] = target & 0xFF
                self._b[at + 1] = target >> 8
        return bytes(self._b)

    def write(self, path, names=None):
        """Adds the program and its reset vector to self.rom and writes the
        ROM. Beside it, the method writes the .sym file: the labels and the
        whole numbers of this module and of names. Returns the ROM's size."""
        self.rom.add_binary_data(self.code(), self.org)
        self.rom.add_reset_vector(self.org)
        size = self.rom.write(path)
        Line = rp6502.Symbols.Line
        lines = [Line(k, "address", v, None, None, None) for k, v in self._sym.items()]
        for table in (globals(), names or {}):
            lines += [Line(k, "define", v, None, None, None)
                      for k, v in table.items() if type(v) is int]
        rp6502.Symbols.write(os.path.splitext(str(path))[0] + ".sym", lines)
        return size

    def far(self, mnemonic, target):
        """A branch that reaches anywhere: the opposite branch over a JMP."""
        opposite = {"beq": "bne", "bne": "beq", "bcc": "bcs", "bcs": "bcc",
                    "bmi": "bpl", "bpl": "bmi", "bvc": "bvs", "bvs": "bvc"}
        if mnemonic not in opposite:
            raise AsmError(f"{mnemonic} has no opposite")
        with self.branch(opposite[mnemonic]):
            self.jmp_abs(target)

    def __len__(self):
        return len(self._b)

    def __getattr__(self, name):
        raise AsmError(f"no such instruction: {name}")

    def store(self, a, v):
        self.lda_imm(v)
        self.sta_abs(a)

    def inc16(self, lo, hi):
        self.inc_abs(lo)
        with self.branch("bne"):
            self.inc_abs(hi)

    def push(self, v):
        """The xstack grows down, so the last byte pushed is at the lowest
        address, and the API reads a value upward from that address. A word
        is therefore pushed high byte first, and a string is pushed
        backwards."""
        self.store(XSTACK, v)

    def pushw(self, w):
        self.push((w >> 8) & 0xFF)
        self.push(w & 0xFF)

    def pushl(self, v):
        self.push((v >> 24) & 0xFF)
        self.push((v >> 16) & 0xFF)
        self.push((v >> 8) & 0xFF)
        self.push(v & 0xFF)

    def push_str(self, s):
        if isinstance(s, str):
            s = s.encode("latin-1")
        for c in reversed(s + b"\0"):
            self.push(c)

    def call(self, op):
        self.store(API_OP, op)
        self.jsr_abs(API_CALL)

    def call_a(self, op, a):
        self.store(API_A, a)
        self.call(op)

    def xreg(self, dev, ch, index, *words):
        self.push(dev)
        self.push(ch)
        self.push(index)
        for w in words:
            self.pushw(w)
        self.call(OP_XREG)

    def poke(self, addr, val):
        self.store(RW0_ADDR, addr & 0xFF)
        self.store(RW0_ADDR + 1, addr >> 8)
        self.store(RW0_DATA, val)

    def putc_a(self):
        wait = self.local("putc_a")
        self.pha()
        self.symbol(wait)
        self.bit_abs(RIA_READY)
        self.bpl(wait)
        self.pla()
        self.sta_abs(RIA_TX)

    def use(self, *subs):
        for sub in subs:
            name = sub.__name__
            if name in self._sym:
                continue
            self.symbol(name)
            sub(self)

    def say(self, s):
        for c in s.encode("latin-1"):
            self.lda_imm(c)
            self.jsr_abs("putc")


def _bind():
    def make(opcode, width, rel):
        if width == 0:
            def op(self):
                self._b += bytes((opcode,))
        elif rel:
            def op(self, target):
                self._b += bytes((opcode,))
                self._b += bytes((self._rel(op.__name__, target),))
        elif width == 1:
            def op(self, v):
                # The opcode goes first, so a fixup of the operand is at
                # its byte.
                self._b += bytes((opcode,))
                self._b += bytes((self._byte(op.__name__, v),))
        else:
            def op(self, a):
                self._b += bytes((opcode,))
                self._b += bytes(self._addr(op.__name__, a))
        return op

    for name, (opcode, width, rel) in OPCODES.items():
        fn = make(opcode, width, rel)
        fn.__name__ = name
        fn.__qualname__ = f"Asm.{name}"
        setattr(Asm, name, fn)


_bind()


def putc(p):
    p.pha()
    p.symbol("putc.wait")
    p.bit_abs(RIA_READY)
    p.bpl("putc.wait")
    p.pla()
    p.sta_abs(RIA_TX)
    p.rts()


def putnib(p):
    p.cmp_imm(0x0A)
    with p.branch("bcs"):
        p.clc()
        p.adc_imm(ord("0"))
        p.jmp_abs("putc")
    p.clc()
    p.adc_imm(ord("A") - 10)
    p.jmp_abs("putc")


def puthex(p):
    p.pha()
    p.lsr_a()
    p.lsr_a()
    p.lsr_a()
    p.lsr_a()
    p.jsr_abs("putnib")
    p.pla()
    p.and_imm(0x0F)
    p.jmp_abs("putnib")


def puthex16(tmp):
    def puthex16(p):
        p.stx_abs(tmp)
        p.jsr_abs("puthex")
        p.lda_abs(tmp)
        p.jmp_abs("puthex")
    return puthex16



# ---- the test payload -----------------------------------------------------
#
# A byte of the payload is 7 past the one before it, and each chunk of 128
# bytes starts a further 37 on. With 7 alone the bytes would repeat every 256
# bytes, so chunk n + 2 would equal chunk n and a read that returned an
# earlier chunk's bytes could pass. With the 37 added, each chunk starts 165
# past the one before, and 165 is odd, so no chunk of the first 256 (32 KiB)
# repeats another.

PAYLOAD_SEED = 13
PAYLOAD_CHUNK = 128


def payload_state(offset):
    """The byte at <offset> of the payload, and its place in its chunk."""
    chunks, place = divmod(offset, PAYLOAD_CHUNK)
    step = 7 * PAYLOAD_CHUNK + 37
    return (PAYLOAD_SEED + chunks * step + 7 * place) & 0xFF, place


def payload(count, start=0):
    """<count> bytes of the payload from <start>."""
    return bytes(payload_state(start + i)[0] for i in range(count))


class Payload:
    """6502 routines that make and check the payload a byte at a time. Its
    place is two bytes of zero page at <zp>, the byte there and its place in
    its chunk, and a 16-bit count follows them. A check that finds a byte
    that differs stores 1 at <bad>."""

    def __init__(self, p, zp, bad):
        self.p = p
        self.VAL, self.PLACE, self.CNT = zp, zp + 1, zp + 2
        self.bad = bad

    def install(self):
        p, VAL, PLACE, CNT = self.p, self.VAL, self.PLACE, self.CNT

        # A is the byte at the place, which then moves on one.
        p.symbol("pay_next")
        p.lda_zp(VAL)
        p.pha()
        p.clc()
        p.adc_imm(7)
        p.sta_zp(VAL)
        p.inc_zp(PLACE)
        p.lda_zp(PLACE)
        p.cmp_imm(PAYLOAD_CHUNK)
        with p.branch("bne"):
            p.stz_zp(PLACE)
            p.lda_zp(VAL)
            p.clc()
            p.adc_imm(37)
            p.sta_zp(VAL)
        p.pla()
        p.rts()

        # A is the byte at the place, which then moves back one.
        p.symbol("pay_back")
        p.lda_zp(VAL)
        p.pha()
        p.sec()
        p.sbc_imm(7)
        p.sta_zp(VAL)
        p.lda_zp(PLACE)
        with p.branch("bne"):
            p.lda_imm(PAYLOAD_CHUNK)
            p.sta_zp(PLACE)
            p.lda_zp(VAL)
            p.sec()
            p.sbc_imm(37)
            p.sta_zp(VAL)
        p.dec_zp(PLACE)
        p.pla()
        p.rts()

        # Z is set when the count is zero; otherwise it counts one down.
        p.symbol("pay_count")
        p.lda_zp(CNT)
        p.ora_zp(CNT + 1)
        with p.branch("beq"):
            p.lda_zp(CNT)
            with p.branch("bne"):
                p.dec_zp(CNT + 1)
            p.dec_zp(CNT)
            p.lda_imm(1)
        p.rts()

        def loop(name, body):
            p.symbol(name)
            top = p.local(name)
            p.symbol(top)
            p.jsr_abs("pay_count")
            with p.branch("bne"):
                p.rts()
            body()
            p.bra(top)

        def fill():
            p.jsr_abs("pay_next")
            p.sta_abs(RW0_DATA)

        def check(port):
            def body():
                p.jsr_abs("pay_next")
                p.cmp_abs(port)
                with p.branch("beq"):
                    p.store(self.bad, 1)
            return body

        def push():
            p.jsr_abs("pay_back")
            p.sta_abs(XSTACK)

        loop("pay_xfill", fill)
        loop("pay_xcheck", check(RW0_DATA))
        loop("pay_popcheck", check(XSTACK))
        loop("pay_push", push)

    def seek(self, offset):
        val, place = payload_state(offset)
        self.p.store(self.VAL, val)
        self.p.store(self.PLACE, place)

    def count(self, n):
        self.p.store(self.CNT, n & 0xFF)
        self.p.store(self.CNT + 1, n >> 8)

    def rw0(self, addr):
        self.p.store(RW0_STEP, 1)
        self.p.store(RW0_ADDR, addr & 0xFF)
        self.p.store(RW0_ADDR + 1, addr >> 8)

    def xfill(self, addr, count, start=0):
        """Writes <count> bytes of the payload from <start> into xram at
        <addr>."""
        self.rw0(addr)
        self.seek(start)
        self.count(count)
        self.p.jsr_abs("pay_xfill")

    def xcheck(self, addr, count, start=0):
        """Compares <count> bytes of xram at <addr> with the payload from
        <start>."""
        self.rw0(addr)
        self.seek(start)
        self.count(count)
        self.p.jsr_abs("pay_xcheck")

    def popcheck(self, count, start=0):
        """Pops <count> bytes off the xstack and compares them with the
        payload from <start>."""
        self.seek(start)
        self.count(count)
        self.p.jsr_abs("pay_popcheck")

    def push(self, count, start=0):
        """Pushes <count> bytes of the payload from <start>, last byte
        first, so a write of the xstack writes them in order."""
        self.seek(start + count - 1)
        self.count(count)
        self.p.jsr_abs("pay_push")


# ---- checks ---------------------------------------------------------------
#
# A test ROM that runs many checks and prints one line for each:
#
#   <PREFIX> <name> PASS
#   <PREFIX> <name> FAIL got=<token> want=<token>
#   <PREFIX> <name> SKIP <reason>
#
# A token is ok, ok=<value>, an errno name of ERRNO, e<number> for an errno
# with no name, or mismatch when the check found data that differs. A check
# is a block of code between check() and the end of its with statement; it
# makes its calls and ends with the result of the last one, as Check.res()
# or Check.step() takes it, compared with the check's Want.


class Want:
    """What a check wants: OK, OK(value), RANGE(lo, hi) or ERR("ENAME")."""

    ANY, VALUE, RANGE, ERR = 0, 1, 2, 3

    def __init__(self, kind, lo=0, hi=0):
        self.kind, self.lo, self.hi = kind, lo, hi

    def __call__(self, value):
        return Want(Want.VALUE, value)


OK = Want(Want.ANY)


def RANGE(lo, hi):
    return Want(Want.RANGE, lo, hi)


def ERR(name):
    return Want(Want.ERR, ERRNO[name])


# How a value prints.
FMT = {"dec": 0, "hex2": 1, "hex4": 2, "hex8": 3}

# The powers of ten that the decimal printing subtracts.
_POW10 = [10 ** n for n in range(9, 0, -1)]


class Check:
    """One check while its code is emitted."""

    def __init__(self, checks, out):
        self.c = checks
        self.p = checks.p
        self.out = out
        self.placed = False

    def res(self, wide=False):
        """Takes A and X, and with <wide> SREG, as the check's result: an
        error when all of them are $FF, with the errno of the call."""
        self.p.jsr_abs("chk_res32" if wide else "chk_res")

    def step(self, wide=False):
        """Takes the result as res() does, and on an error ends the check
        there with that error."""
        self.res(wide)
        go = self.p.local("step")
        self.p.bcc(go)
        self.p.jmp_abs(self.out)
        self.p.symbol(go)

    def bad(self):
        """Marks the check as having found data that differs."""
        self.p.store(self.c.BAD, 1)

    def fail_if(self, branch):
        """Emits <branch>, a branch mnemonic, to code that marks the check
        bad: p.cmp_imm(5); k.fail_if("bne")."""
        skip = {"bne": "beq", "beq": "bne", "bcc": "bcs", "bcs": "bcc",
                "bmi": "bpl", "bpl": "bmi"}[branch]
        with self.p.branch(skip):
            self.bad()

    def err_is(self, name):
        """Marks the check bad unless the call that just returned failed
        with errno <name>. The result stays as it was."""
        p = self.p
        bad, good = p.local("err_is"), p.local("err_is")
        p.cpx_imm(0xFF)
        p.bne(bad)
        p.cmp_imm(0xFF)
        p.bne(bad)
        p.lda_abs(API_ERRNO)
        p.cmp_imm(ERRNO[name])
        p.beq(good)
        p.symbol(bad)
        self.bad()
        p.symbol(good)

    @contextmanager
    def cleanup(self):
        """Code that runs after the check's calls whether or not one failed,
        such as the closes of what it opened. It must not take a result."""
        self.p.symbol(self.out)
        self.placed = True
        yield


class Checks:
    """The check DSL of a test ROM. <zp> is 32 bytes of zero page, <ram> 512
    bytes of RAM. Each line goes to <fd> with WRITE_XSTACK. With <log>, a
    tuple (start, end, status) of xram addresses, each line is also kept in
    xram from start up to end, with a NUL after it, for a machine whose
    console is out of reach. With <skip_flag>, a check made with drive=True
    prints SKIP <skip_reason> when the byte there is not zero."""

    def __init__(self, p, prefix, zp, ram, fd=1, log=None,
                 skip_flag=None, skip_reason="flat"):
        self.p = p
        self.prefix = prefix
        self.fd = fd
        self.log = log
        self.skip_flag = skip_flag
        self.skip_reason = skip_reason
        self.PTR, self.DESC, self.RES = zp, zp + 2, zp + 4
        self.RESERR, self.BAD, self.NUM = zp + 8, zp + 9, zp + 10
        self.LINEN, self.PASSN, self.FAILN = zp + 14, zp + 15, zp + 16
        self.SKIPN, self.LOGPOS, self.FMT = zp + 17, zp + 18, zp + 20
        self.T0, self.T1, self.DIG = zp + 21, zp + 22, zp + 23
        self.KIND, self.TMP4 = zp + 24, zp + 25
        self.LINE, self.PASSED = ram, ram + 256
        self.names = []
        self._descs = []
        self._needs = []
        self._drive = False
        p.at_end(self._tables)

    # -- the routines, emitted once ----------------------------------------

    def install(self):
        p = self.p
        PTR, DESC, RES, NUM = self.PTR, self.DESC, self.RES, self.NUM
        LINE, LINEN = self.LINE, self.LINEN

        # A line holds 254 bytes of text, which leaves room for its newline.
        p.symbol("line_chr")
        p.ldx_zp(LINEN)
        p.cpx_imm(0xFE)
        with p.branch("beq"):
            p.sta_abx(LINE)
            p.inc_zp(LINEN)
        p.rts()

        p.symbol("line_str")
        p.ldy_imm(0)
        p.symbol("line_str.top")
        p.lda_izy(PTR)
        with p.branch("beq"):
            p.jsr_abs("line_chr")
            p.iny()
            p.bne("line_str.top")
        p.rts()

        p.symbol("line_begin")
        p.stz_zp(LINEN)
        self._text(self.prefix + " ")
        p.rts()

        # The line, the check's name and a space.
        p.symbol("line_name")
        p.jsr_abs("line_begin")
        p.ldy_imm(0)
        p.lda_izy(DESC)
        p.sta_zp(PTR)
        p.iny()
        p.lda_izy(DESC)
        p.sta_zp(PTR + 1)
        p.jsr_abs("line_str")
        p.lda_imm(ord(" "))
        p.jmp_abs("line_chr")

        p.symbol("line_hex")
        p.pha()
        p.lsr_a()
        p.lsr_a()
        p.lsr_a()
        p.lsr_a()
        p.jsr_abs("line_nib")
        p.pla()
        p.and_imm(0x0F)
        p.symbol("line_nib")
        p.cmp_imm(10)
        with p.branch("bcc"):
            p.adc_imm(6)
        p.adc_imm(ord("0"))
        p.jmp_abs("line_chr")

        # NUM as FMT has it: decimal, or hex of 2, 4 or 8 digits.
        p.symbol("line_num")
        p.lda_zp(self.FMT)
        p.beq("line_num.dec")
        p.cmp_imm(1)
        p.beq("line_num.h2")
        p.cmp_imm(2)
        p.beq("line_num.h4")
        p.lda_zp(NUM + 3)
        p.jsr_abs("line_hex")
        p.lda_zp(NUM + 2)
        p.jsr_abs("line_hex")
        p.symbol("line_num.h4")
        p.lda_zp(NUM + 1)
        p.jsr_abs("line_hex")
        p.symbol("line_num.h2")
        p.lda_zp(NUM)
        p.jmp_abs("line_hex")
        p.symbol("line_num.dec")
        p.stz_zp(self.DIG)
        p.ldy_imm(0)
        p.symbol("line_num.pow")
        p.ldx_imm(0)
        p.symbol("line_num.sub")
        p.sec()
        for i in range(4):
            p.lda_zp(NUM + i)
            p.sbc_aby(f"pow10.{i}")
            p.sta_zp(self.TMP4 + i)
        with p.branch("bcc"):
            for i in range(4):
                p.lda_zp(self.TMP4 + i)
                p.sta_zp(NUM + i)
            p.inx()
            p.bra("line_num.sub")
        p.txa()
        p.ora_zp(self.DIG)
        with p.branch("beq"):
            p.txa()
            p.ora_imm(ord("0"))
            p.sta_zp(self.DIG)
            p.jsr_abs("line_chr")
        p.iny()
        p.cpy_imm(len(_POW10))
        p.bne("line_num.pow")
        p.lda_zp(NUM)
        p.ora_imm(ord("0"))
        p.jmp_abs("line_chr")

        # The name of the errno in A, or e and its number.
        p.symbol("line_err")
        p.sta_zp(self.T0)
        p.ldy_imm(0)
        p.symbol("line_err.top")
        p.lda_aby("errtab.num")
        p.beq("line_err.none")
        p.cmp_zp(self.T0)
        p.beq("line_err.found")
        p.iny()
        p.bra("line_err.top")
        p.symbol("line_err.found")
        p.lda_aby("errtab.lo")
        p.sta_zp(PTR)
        p.lda_aby("errtab.hi")
        p.sta_zp(PTR + 1)
        p.jmp_abs("line_str")
        p.symbol("line_err.none")
        p.lda_imm(ord("e"))
        p.jsr_abs("line_chr")
        p.lda_zp(self.T0)
        p.sta_zp(NUM)
        p.stz_zp(NUM + 1)
        p.stz_zp(NUM + 2)
        p.stz_zp(NUM + 3)
        p.stz_zp(self.FMT)
        p.jmp_abs("line_num")

        # The line goes to the log, then out with a newline.
        p.symbol("line_end")
        p.ldx_zp(LINEN)
        p.lda_imm(0x0A)
        p.sta_abx(LINE)
        p.inc_zp(LINEN)
        if self.log:
            start, end, status = self.log
            last = end - 1
            p.lda_zp(self.LOGPOS)
            p.sta_abs(RW1_ADDR)
            p.lda_zp(self.LOGPOS + 1)
            p.sta_abs(RW1_ADDR + 1)
            p.store(RW1_STEP, 1)
            p.ldx_imm(0)
            p.symbol("line_end.log")
            p.cpx_zp(LINEN)
            p.beq("line_end.nul")
            p.lda_zp(self.LOGPOS + 1)
            p.cmp_imm(last >> 8)
            with p.branch("bne"):
                p.lda_zp(self.LOGPOS)
                p.cmp_imm(last & 0xFF)
                p.beq("line_end.nul")
            p.lda_abx(LINE)
            p.sta_abs(RW1_DATA)
            p.inc_zp(self.LOGPOS)
            with p.branch("bne"):
                p.inc_zp(self.LOGPOS + 1)
            p.inx()
            p.bra("line_end.log")
            p.symbol("line_end.nul")
            p.stz_abs(RW1_DATA)
        p.call(OP_DROP_XSTACK)
        p.ldx_zp(LINEN)
        p.symbol("line_end.push")
        p.dex()
        p.lda_abx(LINE)
        p.sta_abs(XSTACK)
        p.txa()
        p.bne("line_end.push")
        p.call_a(OP_WRITE_XSTACK, self.fd)
        p.rts()

        # X and Y are the check's descriptor. Carry set: it was skipped.
        p.symbol("chk_begin")
        p.stx_zp(DESC)
        p.sty_zp(DESC + 1)
        for a in (self.BAD, self.RESERR, RES, RES + 1, RES + 2, RES + 3):
            p.stz_zp(a)
        if self.skip_flag is not None:
            p.ldy_imm(3)
            p.lda_izy(DESC)
            p.and_imm(1)
            p.beq("chk_begin.needs")
            p.lda_abs(self.skip_flag)
            p.beq("chk_begin.needs")
            p.jsr_abs("line_name")
            self._text("SKIP " + self.skip_reason)
            p.bra("chk_begin.skipped")
        p.symbol("chk_begin.needs")
        p.ldy_imm(13)
        p.lda_izy(DESC)
        p.sta_zp(self.T0)
        p.symbol("chk_begin.need")
        p.iny()
        p.lda_zp(self.T0)
        with p.branch("bne"):
            p.clc()
            p.rts()
        p.lda_izy(DESC)
        p.tax()
        p.lda_abx(self.PASSED)
        p.beq("chk_begin.unmet")
        p.dec_zp(self.T0)
        p.bra("chk_begin.need")
        p.symbol("chk_begin.unmet")
        p.stx_zp(self.T1)
        p.jsr_abs("line_name")
        self._text("SKIP needs ")
        p.ldx_zp(self.T1)
        p.lda_abx("names.lo")
        p.sta_zp(PTR)
        p.lda_abx("names.hi")
        p.sta_zp(PTR + 1)
        p.jsr_abs("line_str")
        p.symbol("chk_begin.skipped")
        p.jsr_abs("line_end")
        p.inc_zp(self.SKIPN)
        p.sec()
        p.rts()

        # The result of a call in A and X, or A, X and SREG. Carry set: an
        # error, whose errno is in RESERR. A and X are left as they were.
        p.symbol("chk_res")
        p.sta_zp(RES)
        p.stx_zp(RES + 1)
        p.stz_zp(RES + 2)
        p.stz_zp(RES + 3)
        p.and_zp(RES + 1)
        p.bra("chk_res.test")
        p.symbol("chk_res32")
        p.sta_zp(RES)
        p.stx_zp(RES + 1)
        p.lda_abs(API_SREG)
        p.sta_zp(RES + 2)
        p.lda_abs(API_SREG + 1)
        p.sta_zp(RES + 3)
        p.and_zp(RES + 2)
        p.and_zp(RES + 1)
        p.and_zp(RES)
        p.symbol("chk_res.test")
        p.cmp_imm(0xFF)
        with p.branch("beq"):
            p.stz_zp(self.RESERR)
            p.lda_zp(RES)
            p.clc()
            p.rts()
        p.lda_abs(API_ERRNO)
        p.sta_zp(self.RESERR)
        p.lda_zp(RES)
        p.sec()
        p.rts()

        def desc_num(at):
            p.ldy_imm(at)
            for i in range(4):
                p.lda_izy(DESC)
                p.sta_zp(NUM + i)
                if i < 3:
                    p.iny()

        p.symbol("chk_end")
        p.ldy_imm(3)
        p.lda_izy(DESC)
        p.lsr_a()
        p.and_imm(3)
        p.sta_zp(self.FMT)
        p.ldy_imm(4)
        p.lda_izy(DESC)
        p.sta_zp(self.KIND)
        p.lda_zp(self.BAD)
        p.bne("chk_end.fail")
        p.lda_zp(self.KIND)
        p.cmp_imm(Want.ERR)
        with p.branch("bne"):
            p.lda_zp(self.RESERR)
            p.ldy_imm(5)
            p.cmp_izy(DESC)
            p.beq("chk_end.pass")
            p.bra("chk_end.fail")
        p.lda_zp(self.RESERR)
        p.bne("chk_end.fail")
        p.lda_zp(self.KIND)
        p.beq("chk_end.pass")
        p.cmp_imm(Want.VALUE)
        p.bne("chk_end.range")
        p.ldy_imm(5)
        p.ldx_imm(0)
        p.symbol("chk_end.value")
        p.lda_zpx(RES)
        p.cmp_izy(DESC)
        p.bne("chk_end.fail")
        p.iny()
        p.inx()
        p.cpx_imm(4)
        p.bne("chk_end.value")
        p.bra("chk_end.pass")
        p.symbol("chk_end.range")
        p.ldy_imm(5)
        p.sec()
        for i in range(4):
            p.lda_zp(RES + i)
            p.sbc_izy(DESC)
            if i < 3:
                p.iny()
        p.bcc("chk_end.fail")
        p.ldy_imm(9)
        p.sec()
        for i in range(4):
            p.lda_izy(DESC)
            p.sbc_zp(RES + i)
            if i < 3:
                p.iny()
        p.bcc("chk_end.fail")
        p.symbol("chk_end.pass")
        p.ldy_imm(2)
        p.lda_izy(DESC)
        p.tax()
        p.lda_imm(1)
        p.sta_abx(self.PASSED)
        p.inc_zp(self.PASSN)
        p.jsr_abs("line_name")
        self._text("PASS")
        p.jmp_abs("line_end")
        p.symbol("chk_end.fail")
        p.inc_zp(self.FAILN)
        p.jsr_abs("line_name")
        self._text("FAIL got=")
        # got
        p.lda_zp(self.BAD)
        with p.branch("beq"):
            self._text("mismatch")
            p.bra("chk_end.want")
        p.lda_zp(self.RESERR)
        with p.branch("beq"):
            p.jsr_abs("line_err")
            p.bra("chk_end.want")
        self._text("ok")
        p.lda_zp(self.KIND)
        p.beq("chk_end.want")
        p.cmp_imm(Want.ERR)
        p.beq("chk_end.want")
        p.lda_imm(ord("="))
        p.jsr_abs("line_chr")
        for i in range(4):
            p.lda_zp(RES + i)
            p.sta_zp(NUM + i)
        p.jsr_abs("line_num")
        p.symbol("chk_end.want")
        self._text(" want=")
        p.lda_zp(self.KIND)
        p.cmp_imm(Want.ERR)
        with p.branch("bne"):
            p.ldy_imm(5)
            p.lda_izy(DESC)
            p.jsr_abs("line_err")
            p.jmp_abs("line_end")
        self._text("ok")
        p.lda_zp(self.KIND)
        with p.branch("bne"):
            p.jmp_abs("line_end")
        p.lda_imm(ord("="))
        p.jsr_abs("line_chr")
        desc_num(5)
        p.jsr_abs("line_num")
        p.lda_zp(self.KIND)
        p.cmp_imm(Want.RANGE)
        with p.branch("beq"):
            p.jmp_abs("line_end")
        self._text("..")
        desc_num(9)
        p.jsr_abs("line_num")
        p.jmp_abs("line_end")

    def _text(self, s):
        p = self.p
        name = p.string(s)
        p.lda_imm(lo(name))
        p.sta_zp(self.PTR)
        p.lda_imm(hi(name))
        p.sta_zp(self.PTR + 1)
        p.jsr_abs("line_str")

    def _tables(self, p):
        # Byte i of each power of ten, so one index walks all four.
        for i in range(4):
            p.symbol(f"pow10.{i}")
            p.data([n >> (8 * i) & 0xFF for n in _POW10])
        errnos = sorted(ERRNO.items(), key=lambda kv: kv[1])
        p.symbol("errtab.num")
        p.data([num for _, num in errnos] + [0])
        for half in (lo, hi):
            p.symbol(f"errtab.{half.__name__}")
            for name, _ in errnos:
                p.byte(half(p.string(name)))
        for half in (lo, hi):
            p.symbol(f"names.{half.__name__}")
            for name in self.names:
                p.byte(half(p.string(name)))
        for desc, name, index, flags, want, needs in self._descs:
            p.symbol(desc)
            p.word(p.string(name))
            p.data([index, flags, want.kind])
            p.data((want.lo & 0xFFFFFFFF).to_bytes(4, "little"))
            p.data((want.hi & 0xFFFFFFFF).to_bytes(4, "little"))
            p.data([len(needs)] + needs)

    # -- what a test ROM emits ---------------------------------------------

    def line_begin(self):
        self.p.jsr_abs("line_begin")

    def line_text(self, s):
        self._text(s)

    def line_buf(self, addr):
        """The NUL-terminated text at <addr>."""
        p = self.p
        p.store(self.PTR, addr & 0xFF)
        p.store(self.PTR + 1, addr >> 8)
        p.jsr_abs("line_str")

    def line_dec8(self, addr):
        p = self.p
        p.lda_abs(addr)
        p.sta_zp(self.NUM)
        for i in (1, 2, 3):
            p.stz_zp(self.NUM + i)
        p.stz_zp(self.FMT)
        p.jsr_abs("line_num")

    def line_end(self):
        self.p.jsr_abs("line_end")

    def reset(self):
        """Counts nothing passed, failed or skipped, and no check passed."""
        p = self.p
        for a in (self.PASSN, self.FAILN, self.SKIPN):
            p.stz_zp(a)
        p.ldx_imm(0)
        top = p.local("reset")
        p.symbol(top)
        p.stz_abx(self.PASSED)
        p.inx()
        p.bne(top)

    def log_start(self):
        """Empties the xram log."""
        start, end, status = self.log
        p = self.p
        p.store(self.LOGPOS, start & 0xFF)
        p.store(self.LOGPOS + 1, start >> 8)
        self.log_status(0)

    def log_status(self, value):
        """Sets the byte the log's reader waits on."""
        start, end, status = self.log
        p = self.p
        p.store(RW1_ADDR, status & 0xFF)
        p.store(RW1_ADDR + 1, status >> 8)
        p.store(RW1_DATA, value)

    def done(self):
        """The line DONE pass=N fail=N skip=N."""
        self.line_begin()
        self.line_text("DONE pass=")
        self.line_dec8(self.PASSN)
        self.line_text(" fail=")
        self.line_dec8(self.FAILN)
        self.line_text(" skip=")
        self.line_dec8(self.SKIPN)
        self.line_end()

    @contextmanager
    def section(self, needs=(), drive=False):
        """Checks that each need the checks <needs> to have passed, and with
        <drive>, that SKIP when the skip flag is set."""
        saved = self._needs, self._drive
        self._needs = list(needs)
        self._drive = drive
        yield
        self._needs, self._drive = saved

    @contextmanager
    def check(self, name, want=OK, needs=(), drive=None, fmt="dec"):
        """Emits the check <name>; the body of the with statement makes its
        calls and takes the result with Check.res() or Check.step()."""
        p = self.p
        if name in self.names:
            raise AsmError(f"check {name} is there twice")
        index = len(self.names)
        if index > 0xFF:
            raise AsmError("more than 256 checks")
        self.names.append(name)
        wanted = []
        for need in self._needs + list(needs):
            if need not in self.names[:-1]:
                raise AsmError(f"{name} needs {need}, which is not before it")
            wanted.append(self.names.index(need))
        drive = self._drive if drive is None else drive
        flags = (1 if drive else 0) | FMT[fmt] << 1
        desc = f"chk.{index}"
        self._descs.append((desc, name, index, flags, want, wanted))
        p.ldx_imm(lo(desc))
        p.ldy_imm(hi(desc))
        p.jsr_abs("chk_begin")
        run, after = p.local("run"), p.local("after")
        p.bcc(run)
        p.jmp_abs(after)
        p.symbol(run)
        k = Check(self, p.local("out"))
        yield k
        if not k.placed:
            p.symbol(k.out)
        p.jsr_abs("chk_end")
        p.symbol(after)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--list", action="store_true",
                    help="every instruction this assembler carries")
    ap.add_argument("--check", action="store_true",
                    help="known opcodes, against the vendor table")
    a = ap.parse_args()
    if a.list:
        for name in sorted(OPCODES):
            opcode, width, rel = OPCODES[name]
            print(f"{opcode:02X} {name:<10} {width}{' rel' if rel else ''}")
        print(f"{len(OPCODES)} instructions")
    if a.check:
        known = {
            "lda_imm": 0xA9, "lda_abs": 0xAD, "lda_abx": 0xBD,
            "ldx_imm": 0xA2, "ldy_imm": 0xA0,
            "sta_abs": 0x8D, "sta_abx": 0x9D, "stx_abs": 0x8E,
            "cmp_imm": 0xC9, "cmp_abs": 0xCD, "cpx_imm": 0xE0,
            "cpx_abs": 0xEC, "ora_abs": 0x0D, "and_imm": 0x29,
            "adc_imm": 0x69, "adc_abs": 0x6D, "sbc_imm": 0xE9,
            "inc_abs": 0xEE, "dec_abs": 0xCE, "lsr_a": 0x4A,
            "bit_abs": 0x2C, "jsr_abs": 0x20, "jmp_abs": 0x4C,
            "clc": 0x18, "sec": 0x38, "pha": 0x48, "pla": 0x68,
            "tax": 0xAA, "txa": 0x8A, "inx": 0xE8, "dex": 0xCA,
            "iny": 0xC8, "dey": 0x88, "nop": 0xEA, "rts": 0x60,
            "stp": 0xDB, "bne": 0xD0, "beq": 0xF0, "bcs": 0xB0,
            "bcc": 0x90, "bpl": 0x10, "bra": 0x80,
        }
        bad = 0
        for name, want in sorted(known.items()):
            got = OPCODES.get(name, (None,))[0]
            if got != want:
                got = "missing" if got is None else f"${got:02X}"
                print(f"{name}: {got}, expected ${want:02X}", file=sys.stderr)
                bad += 1
        if bad:
            return 1
        print(f"{len(known)} known opcodes, {len(OPCODES)} instructions")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
