#!/usr/bin/env python3
"""Tests of tools/rp6asm.py.

    python3 tests/rp6asm/test_rp6asm.py
"""

import argparse
import contextlib
import io
import os
import random
import re
import struct
import subprocess
import sys
import tempfile
import unittest
import unittest.mock
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.join(HERE, "..", "..", "tools")
sys.path.insert(0, TOOLS)

import rp6asm  # noqa: E402
from rp6502 import Dwarf, Elf, Symbols  # noqa: E402

EMU = os.environ.get("RP6502_EMU") or os.path.join(HERE, "../../build/sokol/linux/release/rp6502-emu")

# The W65C02S, 16 opcodes a row from $00, "-" where there is none. Checked
# against ca65 --cpu W65C02, which accepts and refuses the same operands.
MATRIX = """
brk | ora ($12,x) | - | - | tsb $12 | ora $12 | asl $12 | rmb0 $12 | php | ora #$12 | asl | - | tsb $1234 | ora $1234 | asl $1234 | bbr0 $12,*
bpl * | ora ($12),y | ora ($12) | - | trb $12 | ora $12,x | asl $12,x | rmb1 $12 | clc | ora $1234,y | inc | - | trb $1234 | ora $1234,x | asl $1234,x | bbr1 $12,*
jsr $1234 | and ($12,x) | - | - | bit $12 | and $12 | rol $12 | rmb2 $12 | plp | and #$12 | rol | - | bit $1234 | and $1234 | rol $1234 | bbr2 $12,*
bmi * | and ($12),y | and ($12) | - | bit $12,x | and $12,x | rol $12,x | rmb3 $12 | sec | and $1234,y | dec | - | bit $1234,x | and $1234,x | rol $1234,x | bbr3 $12,*
rti | eor ($12,x) | - | - | - | eor $12 | lsr $12 | rmb4 $12 | pha | eor #$12 | lsr | - | jmp $1234 | eor $1234 | lsr $1234 | bbr4 $12,*
bvc * | eor ($12),y | eor ($12) | - | - | eor $12,x | lsr $12,x | rmb5 $12 | cli | eor $1234,y | phy | - | - | eor $1234,x | lsr $1234,x | bbr5 $12,*
rts | adc ($12,x) | - | - | stz $12 | adc $12 | ror $12 | rmb6 $12 | pla | adc #$12 | ror | - | jmp ($1234) | adc $1234 | ror $1234 | bbr6 $12,*
bvs * | adc ($12),y | adc ($12) | - | stz $12,x | adc $12,x | ror $12,x | rmb7 $12 | sei | adc $1234,y | ply | - | jmp ($1234,x) | adc $1234,x | ror $1234,x | bbr7 $12,*
bra * | sta ($12,x) | - | - | sty $12 | sta $12 | stx $12 | smb0 $12 | dey | bit #$12 | txa | - | sty $1234 | sta $1234 | stx $1234 | bbs0 $12,*
bcc * | sta ($12),y | sta ($12) | - | sty $12,x | sta $12,x | stx $12,y | smb1 $12 | tya | sta $1234,y | txs | - | stz $1234 | sta $1234,x | stz $1234,x | bbs1 $12,*
ldy #$12 | lda ($12,x) | ldx #$12 | - | ldy $12 | lda $12 | ldx $12 | smb2 $12 | tay | lda #$12 | tax | - | ldy $1234 | lda $1234 | ldx $1234 | bbs2 $12,*
bcs * | lda ($12),y | lda ($12) | - | ldy $12,x | lda $12,x | ldx $12,y | smb3 $12 | clv | lda $1234,y | tsx | - | ldy $1234,x | lda $1234,x | ldx $1234,y | bbs3 $12,*
cpy #$12 | cmp ($12,x) | - | - | cpy $12 | cmp $12 | dec $12 | smb4 $12 | iny | cmp #$12 | dex | wai | cpy $1234 | cmp $1234 | dec $1234 | bbs4 $12,*
bne * | cmp ($12),y | cmp ($12) | - | - | cmp $12,x | dec $12,x | smb5 $12 | cld | cmp $1234,y | phx | stp | - | cmp $1234,x | dec $1234,x | bbs5 $12,*
cpx #$12 | sbc ($12,x) | - | - | cpx $12 | sbc $12 | inc $12 | smb6 $12 | inx | sbc #$12 | nop | - | cpx $1234 | sbc $1234 | inc $1234 | bbs6 $12,*
beq * | sbc ($12),y | sbc ($12) | - | - | sbc $12,x | inc $12,x | smb7 $12 | sed | sbc $1234,y | plx | - | - | sbc $1234,x | inc $1234,x | bbs7 $12,*
"""

# The cycles of the same opcodes, with a + for each that can come on top.
# Checked on the emulator's CPU core, but for wai and stp, which stop it: the
# 3 is the datasheet's.
TIMES = """
7   6   -   -   5   3   5   5   3   2   2   -   6   4   6   5++
2++ 5+  5   -   5   4   6   5   2   4+  2   -   6   4+  6+  5++
6   6   -   -   3   3   5   5   4   2   2   -   4   4   6   5++
2++ 5+  5   -   4   4   6   5   2   4+  2   -   4+  4+  6+  5++
6   6   -   -   -   3   5   5   3   2   2   -   3   4   6   5++
2++ 5+  5   -   -   4   6   5   2   4+  3   -   -   4+  6+  5++
6   6   -   -   3   3   5   5   4   2   2   -   6   4   6   5++
2++ 5+  5   -   4   4   6   5   2   4+  4   -   6   4+  6+  5++
3+  6   -   -   3   3   3   5   2   2   2   -   4   4   4   5++
2++ 6   5   -   4   4   4   5   2   5   2   -   4   5   5   5++
2   6   2   -   3   3   3   5   2   2   2   -   4   4   4   5++
2++ 5+  5   -   4   4   4   5   2   4+  2   -   4+  4+  4+  5++
2   6   -   -   3   3   5   5   2   2   2   3   4   4   6   5++
2++ 5+  5   -   -   4   6   5   2   4+  3   3   -   4+  7   5++
2   6   -   -   3   3   5   5   2   2   2   -   4   4   6   5++
2++ 5+  5   -   -   4   6   5   2   4+  4   -   -   4+  7   5++
"""


def build(text, **defines):
    program = rp6asm.Program(**defines)
    program.source(text, "t.asm")
    return program.build()


def code(text, **defines):
    """The bytes of a program that is one piece."""
    ((_, data),) = build(text, **defines).pieces
    return data


def size_of(program, name):
    """What size() gives for a name of a finished Program."""
    return program._length(program._symbol(name, program._outermost))


def lines(program):
    """The Lines of a Program that a test or a script can ask for."""
    return [line for each in names(program).lines.values() for line in each]


def names(program):
    return Symbols(Elf(program.elf()))


def runs(text):
    """How often a source has to run, and the bytes of its one piece."""
    with unittest.mock.patch.object(rp6asm.Program, "_begin", autospec=True, side_effect=rp6asm.Program._begin) as begin:
        data = code(text)
    return begin.call_count, data


def errors(text):
    """The mistakes in a text, each as "line:column: message"."""
    try:
        build(text)
    except rp6asm.BuildError as e:
        return ["%d:%d: %s" % error[1:4] for error in e.errors]
    return []


def full_errors(text):
    """The same as the command prints them, with the notes."""
    try:
        build(text)
    except rp6asm.BuildError as e:
        return str(e).splitlines()
    return []



# Python's own words for it, which changed with 3.14.
try:
    1 // 0
except ZeroDivisionError as error:
    ZERO_DIVISION = str(error)

class Instructions(unittest.TestCase):
    def test_every_opcode(self):
        cells = [c.strip() for row in MATRIX.strip().splitlines() for c in row.split(" | ")]
        self.assertEqual(len(cells), 256)
        for opcode, cell in enumerate(cells):
            if cell == "-":
                continue
            with self.subTest(cell):
                op, _, operand = cell.partition(" ")
                if operand == "*":
                    want = bytes([opcode, 0xFE])
                elif operand == "$12,*":
                    want = bytes([opcode, 0x12, 0xFD])
                elif "$1234" in operand:
                    want = bytes([opcode, 0x34, 0x12])
                else:
                    want = bytes([opcode, 0x12] if operand else [opcode])
                self.assertEqual(code(" " + cell), want)
        # And rp6asm has nothing that is not in the matrix.
        want = {}
        for opcode, cell in enumerate(cells):
            op, _, operand = cell.partition(" ")
            form = operand.replace("$1234", "n").replace("$12", "n").replace("*", "n").replace("#n", "#")
            if cell != "-":
                want[op, form, "$1234" in operand] = opcode
        want["brk", "#", False] = 0x00
        have = {
            (op, form, long): opcode
            for op, forms in rp6asm.OPCODES.items() if op not in rp6asm.JUMPS
            for form, codes in forms.items() if form != "a"
            for long, opcode in zip((False, True), codes) if opcode is not None
        }
        self.assertEqual(have, want)

    def test_every_time(self):
        for opcode, cell in enumerate(TIMES.split()):
            want = None if cell == "-" else (int(cell[0]), int(cell[0]) + len(cell) - 1)
            self.assertEqual(rp6asm.CYCLES.get(opcode), want, f"${opcode:02X}")

    def test_the_disassemblers_table(self):
        # catches: the emulator's Disassembler writes an instruction, or counts its
        # cycles, as the assembler does not
        written = {
            "IMP": "", "IMM": " #$12", "ZP": " $12", "ZPX": " $12,x", "ZPY": " $12,y", "ABS": " $1234",
            "ABSX": " $1234,x", "ABSY": " $1234,y", "INDX": " ($12,x)", "INDY": " ($12),y", "IND": " ($12)",
            "JIND": " ($1234)", "JINDX": " ($1234,x)", "REL": " *", "ZPREL": " $12,*",
        }  # fmt: skip
        with open(os.path.join(HERE, "..", "..", "src", "host", "sokol", "dbg", "ops.h")) as f:
            rows = re.findall(r'\{"(\w*)", OP_(\w+), (\d), (true|false)\},', f.read())
        self.assertEqual(len(rows), 256)
        cells = [c.strip() for row in MATRIX.strip().splitlines() for c in row.split(" | ")]
        for opcode, (name, mode, cycles, more) in enumerate(rows):
            with self.subTest(f"${opcode:02X}"):
                self.assertEqual(name + written[mode] if name else "-", cells[opcode])
                times = rp6asm.CYCLES.get(opcode)
                self.assertEqual((int(cycles), more == "true"), (times.min, times.max > times.min) if times else (0, False))

    def test_spellings(self):
        self.assertEqual(code(" LDA #1\n ASL A\n asl\n Inc a"), bytes.fromhex("A901 0A 0A 1A"))
        self.assertEqual(code(" brk\n brk #7"), bytes.fromhex("00 0007"))

    def test_zero_page_by_value(self):
        self.assertEqual(code(" lda v\n sta v,x\n lda v,y\nv = $FF"), bytes.fromhex("A5FF 95FF B9FF00"))
        self.assertEqual(code(" lda v\nv = $100"), bytes.fromhex("AD0001"))
        self.assertEqual(code(" lda v-1\nv = $1234"), bytes.fromhex("AD3312"))
        self.assertEqual(code(" lda a:5\n lda z:v\nv = 9"), bytes.fromhex("AD0500 A509"))

    def test_brackets_that_only_group(self):
        self.assertEqual(code(" lda (v+1)*2,x\nv = $20"), bytes.fromhex("B542"))
        self.assertEqual(code(" bbr0 (v+1),*\nv = 4"), bytes.fromhex("0F05FD"))


class Branches(unittest.TestCase):
    def test_a_bit_of_address_zero(self):
        self.assertEqual(code("v = 0\n bbr0 v,*"), bytes.fromhex("0F 00 FD"))

    def test_reach(self):
        self.assertEqual(code(" beq far\n .byte [0] * 127\nfar: nop")[:2], bytes.fromhex("F07F"))
        self.assertEqual(code("back: .byte [0] * 126\n bne back")[-2:], bytes.fromhex("D080"))
        self.assertEqual(errors(" beq far\n .byte [0] * 128\nfar: nop"), ["1:6: branch target out of range: 128 bytes, limit 127"])
        self.assertEqual(errors("back: .byte [0] * 127\n bne back"), ["2:6: branch target out of range: -129 bytes, limit -128"])

    def test_long_form_only_when_needed(self):
        self.assertEqual(code(" jeq far\n .byte [0] * 127\nfar: nop")[:2], bytes.fromhex("F07F"))
        self.assertEqual(code(" jeq far\n .byte [0] * 128\nfar: nop")[:5], bytes.fromhex("D003 4C8502"))
        self.assertEqual(code(" jcs a:l\nl: nop")[:5], bytes.fromhex("9003 4C0502"))

    def test_a_short_form_is_not_given_up_too_early(self):
        # The jump reaches only when all of the lda are in zero page.
        self.assertEqual(code(" jeq far\n" + " lda v\n" * 50 + "far: nop\nv = 5")[:4], bytes.fromhex("F064 A505"))

    def test_random_layouts_settle_with_nothing_too_long(self):
        rng = random.Random(1)
        lines = [" jeq l%d", " jcs l%d", " lda l%d", " lda l%d,x", " .byte [0] * k%d", " jne a:l%d", " .byte [0] * 20 ; %d"]
        for _ in range(20):
            text = [f".segment S, at={rng.choice((0x20, 0xC0, 0x200))}, max=$2000"]
            for i in range(60):
                text += [f"l{i}:", rng.choice(lines) % rng.randrange(60)]
            text += [f"k{i} = {i % 7}" for i in range(60)]
            for item in build("\n".join(text)).instructions():
                if isinstance(item, rp6asm.Jump) and item.size == 5 and not item.always:
                    self.assertFalse(-125 <= item.target.value - item.addr - 2 <= 124)
                if isinstance(item, rp6asm.Op) and item.size == 3:
                    self.assertGreater(item.operand.value, 0xFF)


class Cycles(unittest.TestCase):
    def test_what_the_addresses_decide(self):
        for text, want in {
            " lda $1201,x": (4, 5), " lda $1200,x": (4, 4), " sta $1201,x": (5, 5), " lda ($10),y": (5, 6),
            " .org $2FD\n beq *+2": (2, 3), " .org $2FD\n beq *+3": (2, 4), " .org $2FE\n beq *": (2, 4),
            " bra *": (3, 3), " .org $2F0\n bra $300": (4, 4), " bbr0 $12,*": (5, 6), " .org $2F0\n bbs7 $12,$300": (5, 7),
            " jeq *": (2, 3), " jeq $900": (3, 5), " .org $2FB\n jeq $900": (4, 5),
        }.items():
            with self.subTest(text):
                (instruction,) = build(text).instructions()
                self.assertEqual(instruction.cycles, want)

    def test_between_labels(self):
        text = "a1: lda t+1,x\n sta $20\n.byte 1, 2\nb1: rts\n .org $400\nt:"
        self.assertEqual(build(text + "\nc1 = cycles(a1, b1)\n .byte c1.min, c1.max").pieces[1][1], b"\7\x08")
        self.assertEqual(errors(text + '\n.assert cycles(a1, b1).max < 8, f"{cycles(a1, b1)}"'), ["7:1: 7+"])
        self.assertEqual(errors(text + "\n.assert cycles(a1, b1).max == 8 and cycles(a1, a1) == (0, 0)"), [])
        self.assertEqual(errors(text + "\n.assert cycles(b1, a1).min"),
                         ["7:9: cycles() end $0200 is before start $0207"])
        self.assertEqual(code(" .byte cycles(5, 9).max, 1"), b"\0\1")
        program = build(text)
        self.assertEqual(program.cycles(program.value("a1"), program.value("t")), (13, 14))

    def test_size(self):
        """A label without a type has the bytes up to the next one, a .segment or an .org, or the end of the file. An .in, an .xram and an
        .overlay put lines elsewhere, and the label goes on after them."""
        text = "a1: lda t\n jeq t\nb1: .byte size(a1), b1 - a1\n"
        self.assertEqual(code(text + "t:")[-2:], b"\5\5")
        self.assertEqual(code(text + " .byte [0] * 200\nt:")[8:10], b"\x08\x08")
        self.assertEqual(code(".if size(s) == 3\n nop\n.end\ns: .byte [0] * 3\ne: .byte 1"), b"\xEA\0\0\0\1")
        macro = ".macro m\nin_m: .byte 9\n.end\n"
        for text, want in (
            # What does not end it: an @name, a label with no name, one in an operand, and one of a macro, a turn or a function, but for what
            # a macro makes with { } for the lines around. One in any other block does.
            ("s: .byte 1\n@a: .byte 2\n: lda v: $1234\nn: .byte 5", 5), ("s: .byte 1\n .byte 2\n m\nn: .byte 5", 3),
            ("s: .byte 1\n.for i in range(3)\nl: .byte i\n.end\nn: .byte 5", 4), ("s: .byte 1\ndef f(): asm('l: nop')\n f\n .byte 2\nn:", 3),
            ("s: .byte 1\n.macro mk n\n .byte 2\n{n}: .byte 3\nl: .byte 4\n.end\n mk q\n.assert size(q) == 2", 2),
            ("s: .byte 1\n.for i in range(2)\nl{i}: .byte 2\n.end\n.assert size(l1) == 1", 1),
            ("s: .byte 1\n.for i in range(2)\n.namespace o\nl: .byte 2\n.end\n.end\nn:", 3), ("s: .byte 1\n.for i in range(2)\n m\n m\n.end\n .byte 2\nn:", 6), ("s: .byte 1\n.if 1\nn: .byte 5\n.end", 1),
            ("s: .byte 1\n.namespace o\nn: .byte 5\n.end\n .byte 2", 1),
            # With none that does, up to the end of the file, or where another segment begins.
            ("s: .byte 1, 2", 2), ("s: .byte 1\n.segment D, at=$1000\n .byte 2, 3", 1),
            (".segment D, at=$1000, size=9\ns: .byte 1\n.in D\nn: .byte 2\n.end", 1),
            (".segment D, at=$1000\ns: .byte 1\n.in D\n .byte 2\n.end\n.in D\nn: .byte 3\n.end", 2),
            (".segment D, at=$1000\ns: .byte 1\n.in D\n .byte 1\n.end", 2), ("s: .byte 1\n.in D\nn: .byte 5\n.end\n .byte 2\n.segment D, at=$1000", 2),
            (".segment D, at=$1000\ns: .byte 1\n.segment E, at=$1100\nn: .byte 5\n.segment D\n .byte 2", 1),
            (".segment D, at=$1000\ns: .byte 1\n.segment E, at=$1100\n.segment D\n .byte 2", 1), (".segment D, at=$1000\ns: .byte 1\n.segment D\n .byte 2", 1),
            ("s: .byte 1\n.xram\n.end\n .byte 2", 2), (".xram\ns: .byte 1\n .org 9\n .byte 2\n.end", 1), (".xram\ns: .byte 1\n .byte 2\n.end\n.xram\n .byte 3\n.end", 2),
            (".segment D, at=$1000\ns: .byte 1\n.overlay o, in=r\n.segment W\n .res 1\n.end\n .byte 2\n.region r, at=$2000", 2), ("s: .byte 1\n.region r, at=$2000\n .byte 2", 2),
            ("s: .byte 1\n.optional\nn:\n.segment D, at=$1000\n .byte 5\n.end\n .byte 2", 2), ("s: .byte 1\n.macro there\n.segment D, at=$1000\n.end\n there\n.segment org_0300, at=$300", 1),
            # What a macro, or a turn puts elsewhere ends none outside.
            ("s: .byte 1\n.macro e\n.in D\n .byte 5\n.end\nl: .byte 2\n.in D\n.end\n .byte size(l)\n.end\n e\n .byte 3\n.segment D, at=$1000", 4),
            ("s: .byte 1\n.for i in [1]\n.xram\n .byte 5\n.end\n.end\n .byte 3\nn:", 2), ("s: .byte \"ab\"\n .byte 3\nn:", 3),
            (".segment D, at=$1000\n.macro e n\n.in D\n{n}: .byte 1\n.end\n.end\n e s\n.in D\n .byte 2\n.end", 1),
            # A macro, a turn and a function end theirs, and an .if, a .namespace and an .optional none.
            ("s: .byte 1\n.for i in range(3)\n@l: .byte i\n.end\n .byte 2", 5), ("s:\n.for i in range(3)\n .word i\n.end", 6),
            (".namespace o\ns: .byte 1\n.end\ns = o.s\n .byte 2", 2), (".if 1\ns: .byte 1\n.end\n .byte 2\nn:", 2),
            (".optional\ns: .byte 1\n.end\n .byte 2\nn:", 2), (".segment D, at=$1000\n.in D\ns: .byte 1\n.end\n .byte 2", 1),
            # catches: of two in a row before another segment, the first with the type of what comes much later.
            ("s:\nn:\n.segment D, at=$1000\n .byte 9\n.segment org2, at=$1100\n.in D\n uint16 5\n.end", 0),
            (".segment D, at=$1000\ns:\nn:\n.segment E, at=$1100\n .byte 9\n.segment D\n uint16 5", 0),
            (".segment D, at=$1000\n.in D\ns:\nn:\n.end\n uint16 5", 0), (".segment D, at=$1000\n.in D\ns:\n.end\n.in D\nn:\n.end\n uint16 5", 0),
            ("s:\nn: uint16 5", 2),
            # A variable beside its subroutine is not the end of that.
            ("s: lda v\n.in D\nv: .byte 1\n.end\n rts\nn: rts\n.segment D, at=$10", 3),
            # A type after a block is still that of the label before it.
            ("s:\n.in D\nv: .byte 1\n.end\n uint16 1, 2\n .byte 3\n.segment D, at=$1000", 4), ("s:\n.xram\nv: .byte 1\n.end\n uint16 1, 2\n .byte 3", 4),
            # A .segment or an .org in a block ends the labels of that block, and none around it.
            (".segment D, at=$1000\ns: .byte 1\n.in D\n.segment E, at=$1100\n .byte 5\n.segment D\n .byte 2\n.end\n .byte 3", 3),
            (".segment D, at=$1000\ns: .byte 1\n.in D\n .org $1100\n .byte 5\n.end\n .byte 2", 2),
            *((f".segment D, at=$1000\ns: .byte 1\n.optional\n.segment E, at=$1100\nq: .byte 5\n.end\n .byte 3{use}", 2) for use in ("", "\nn: .word q")),
            (".segment D, at=$1000\nn: .byte 1\n.in D\ns: .byte 2\n.segment E, at=$1100\n .byte 5\n.segment D\n .byte 3\n.end", 1),
            # Room, what an .align adds, two names for one place, and what starts in an operand.
            (".segment D, at=$10\ns: .res int16\nn: .res 1", 2), ("s: .byte 1\n .align 4\nn: .byte 1", 4), ("s:\nn: .byte 1", 0),
            (" lda s: $1234\n nop\nn: nop", 3),
        ):
            with self.subTest(text):
                self.assertEqual(errors(macro + text + f"\n.assert size(s) == {want}, str(size(s))"), [])
        # The one of each turn or use is its own, and ends with it.
        self.assertEqual(code(".for i in range(1, 4)\ns: .byte size(s), [i] * i\n.end\n .byte 9"), bytes.fromhex("0201 030202 04030303 09"))
        self.assertEqual(code(".macro m v\ns: .byte v\n .byte size(s)\n.end\n m [1, 2]\n m 3\n .byte 9"), bytes.fromhex("010203 0302 09"))

    def test_the_size_of_a_local_label(self):
        """One with @ or only a : ends at the next of those, or where the named label around it ends."""
        macro = ".macro m\nin_m: .byte 9\n@a: .byte 8\n: .byte 7\n.end\n"
        for text, label, want in (
            ("@s: .byte 1\n@t: .byte 2\nn:", "@s", 1), ("@s: .byte 1\n: .byte 2\nn:", "@s", 1), ("@s: .byte 1, 2\nn: .byte 3", "@s", 2),
            ("@s: .byte 1\n m\n .byte 2\n@t:", "@s", 5), ("@s: .byte 1, *-*\n .byte 2\n@t:", "@s", 3), ("@s: lda v: $1234\n nop\nn:", "@s", 4),
            ("@s: uint8 1, 2\n .byte 3", "@s", 2), ("@s: .byte 1\n.in D\n .byte 5\n.end\n .byte 2", "@s", 2), ("@s:\n.in D\n .byte 5\n.end\n uint16 2", "@s", 2),
            (": .byte 1, 2\n: .byte 3", ":--", 2), (" lda @s: $1234\n nop\n@t: nop", "@s", 3), ("@s: .byte 1\n.if 1\n@t: .byte 2\n.end", "@s", 1),
        ):
            with self.subTest(text):
                before, n, after = text.partition("\nn:")
                text = f"{macro}f: nop\n{before}\n.assert size({label}) == {want}, str(size({label})){n}{after}\n.segment D, at=$1000"
                self.assertEqual(errors(text), [])
        self.assertEqual(code(" ldx #size(:+)\n ldx #size(@m)\n rts\n: .byte 1, 2\n@m: .byte 3"), bytes.fromhex("A202 A201 60 010203"))
        # The labels inside do not end the one around them.
        self.assertEqual(code("f: bne @l\n@l: nop\n: nop\nn: .byte size(f)"), bytes.fromhex("D000 EA EA 04"))

    def test_what_has_a_size(self):
        rest = ("\n.namespace n\nq: .byte 3\n.end\ns: .byte 1, 2\n.struct Ball\np: .res 1\nspeed: .res int16\nsize: .res uint16 * 2\n.end\n"
                ".segment D, at=$10\nb: .res Ball\n .res 4\n.region r, at=$1000, size=$10\n.overlay o, in=r\n.segment O\nb: .byte 1, 2, 3, 4\n.segment V, init=res\n .res 5\n.end\n"
                ".segment E, at=$40\n.asset \"o\", o.data\n")
        for line, want in (
            ("c = s\n .byte size(c)", "02"), (".byte size(n.q)", "01"), (".byte size(label=s)", "02"), (".byte [size(v) for v in [s, n.q]]", "0201"),
            (".macro m v\n .byte size(v)\n.end\n m s\n m n.q", "0201"), (".for v in s, n.q\n .byte size(v)\n.end", "0201"),
            ("def f(v: raw):\n    w = v.value\n    asm(f' .byte size(w), {size(w)}')\n f s", "0202"), (".byte size(unsafe(s))", "02"),
            (".byte size(Ball), size(Ball.speed), size(Ball.size), size(int24)", "0702 0403"), (".byte size(b), size(b.speed), size(b.size[1]), size(b.p)", "0702 0201"),
            (".byte size(D), size(r), size(o), size(o.O), size(o.b)", "0B10 0904 04"), (".byte size(E)", "00"),
            ("kind = Ball\nplace = o\n .byte size(kind), size(place), size(kind * 3)", "0709 15"), ("def f(t): return size(t), size(D), size(Ball)\n .byte f(o.O)", "040B 07"),
            (".byte [0] * size(Ball)", "00" * 7), (".if size(D) == 11\n .byte size(D)\n.end", "0B"), (".byte size(@l), size(:+)\n@l: .byte 5\n: .byte 6, 7", "0102 05 0607"),
            ("limit = $20 - size(o)\n .byte limit", "17"),
        ):
            with self.subTest(line):
                self.assertEqual(code(" " * (line[0] == ".") + line + rest)[: len(bytes.fromhex(want))], bytes.fromhex(want))
        for value, what in (
            ("5", "'int'"), ("s + 1", "'int'"), ("t - s", "'int'"), ("*", "'int'"), ('"a"', "'str'"), ("b.p + 1", "'int'"), ("n", "namespace 'n'"),
        ):
            with self.subTest(value):
                text = (".struct Ball\np: .res 1\n.end\n.namespace n\n.end\n.segment D, at=$10\nb: .res Ball\n.segment E\nt:\ns: lda @v: $1234\n"
                        f"@l: nop\n: nop\n .byte size({value})\n: nop")
                self.assertEqual(errors(text), [f"13:8: {what} has no size"])
        self.assertEqual(errors(" .byte size(1, 2)\n .byte size()\n .byte size(zz)\n .byte cycles(1).max"), [
            "1:8: size() takes 1 argument but 2 were given", "2:8: size() missing 1 required positional argument: 'label'",
            "3:13: symbol 'zz' is not defined", "4:8: cycles() missing 1 required positional argument: 'end'"])
        self.assertEqual(errors("five = 5\n .byte size(c)\nc = five"), ["2:8: 'int' has no size"])
        # catches: a place that depends on itself because its address needs its size.
        text = ".segment S, at=$1000 - size(S)\n nop\n nop\n.segment T, at=top\n nop\ntop = S - size(T)"
        self.assertEqual(dict(build(text).pieces), {0xFFE: b"\xEA\xEA", 0xFFD: b"\xEA"})
        # An .optional goes in for the size of what is in it.
        self.assertEqual(code(" .byte size(l)\n.optional\nl: .byte 5, 6\n.end\n.optional\nm: .byte 7\n.end"), b"\2\5\6")
        self.assertEqual(errors(" .byte t.size\n .byte T.size\n .byte S.size\n.struct T\nx: .res 1\n.end\nt: .byte 1\n.segment S, at=5"), [
            "1:8: symbol 't' has no attribute 'size'", "2:8: struct 'T' has no attribute 'size'", "3:8: segment 'S' has no attribute 'size'"])

    def test_the_end_of_a_size_is_in_no_list(self):
        # catches: the mark after the lines of a macro, as a line of the listing, or between a label and its .res.
        program = build("s: nop\n.segment D, at=$10\n.macro m n\n{n}:\n.end\n m v\n .res int16\n.in E\nw:\n.end\n.for i in [1]\nq:\n.end\n.segment E, at=$20")
        self.assertEqual(program.listing("t.asm").splitlines()[10:-1], ["                              .for i in [1]",
                         "0012                          q:", "                              .end"])
        self.assertEqual(size_of(program, "v"), 2)

    def test_python_can_decide_by_them(self):
        text = "if cycles(a1, b1).max > 3: asm(' nop')\na1: lda {}\nb1:"
        self.assertEqual(code(text.format("$1234")), bytes.fromhex("EA AD3412"))
        self.assertEqual(code(text.format("$12")), bytes.fromhex("A512"))

    def test_a_script_sees_every_instruction(self):
        program = build(".macro m\n sta ($10),y\n.end\n lda #1\n m\n.byte 5\nl: bbr1 $10,l\n jmp (l,x)\n asl")
        self.assertEqual(
            [(i.addr, i.size, i.op, i.mode, str(i.cycles), i.segment, i.where.line) for i in program.instructions()], [
                (0x200, 2, "lda", "#", "2", "org_0200", 4), (0x202, 2, "sta", "(zp),y", "6", "org_0200", 2),
                (0x205, 3, "bbr1", "zp,rel", "5+", "org_0200", 7), (0x208, 3, "jmp", "(abs,x)", "6", "org_0200", 8),
                (0x20B, 1, "asl", "", "2", "org_0200", 9)])


class Warnings(unittest.TestCase):
    def warnings(self, text):
        program = build(text + "\nt = $1234")
        return ["%d:%d: %s" % m[1:4] for m in program._in_order(program.warnings)]

    def test_a_character_as_an_address(self):
        self.assertEqual(self.warnings(" nop\n lda 'A'"), [
            "2:6: 'A' is the address $41, not a character"])
        self.assertEqual(self.warnings(" lda z:'A'\n lda a:'A'\n lda 'A'+$0500\n lda #'A'\n sta 'A'\n ldx 40"), [])

    def test_a_prefix_is_first(self):
        self.assertEqual(self.warnings(" lda #<t+1\n lda  # >t - 1 ; hm\n .byte <t+1, >t+1"), [])

    def test_once_for_each_place(self):
        self.assertEqual(len(self.warnings(".for i in range(3)\n lda 'A'\n.end")), 1)

    def test_in_the_order_of_the_source(self):
        found = full_errors(" lda 'A'\n ldq #1\n lda 'B'")
        self.assertEqual([line.split(": ")[1] for line in found], ["warning", "error", "warning"])
        found = full_errors(" lda 'A'\n" + " ldq #1\n" * 21 + " lda 'B'")
        self.assertEqual((len(found), found[-1]), (22, "and 1 more errors"))


class Names(unittest.TestCase):
    def test_locals_are_private(self):
        text = "one: bra @on\n@on: nop\ntwo: bra @on\n nop\n@on: nop"
        self.assertEqual(code(text), bytes.fromhex("8000 EA 8001 EA EA"))

    def test_a_constant_does_not_end_locals(self):
        self.assertEqual(code("@on: nop\nv = 1\n bra @on"), bytes.fromhex("EA 80FD"))

    def test_anonymous(self):
        self.assertEqual(
            code(": bra :-\n bra :++\n: nop\n: bra :--"), bytes.fromhex("80FE 8001 EA 80FD"))

    def test_an_anonymous_label_stays_in_its_block(self):
        for block in ".for i in [1]", ".namespace s", ".optional\nused:", ".in C":
            with self.subTest(block):
                text = (f".segment C, at=$300\n bne used\n: nop\n{block}\n .word :-, :+, :++\n: .word :-, :--, :+\n.end\n: .word :-, :--\n" +
                        ("" if "used" in block else "used:"))
                self.assertEqual(code(text)[3:], bytes.fromhex("0203 0903 0F03  0903 0203 0F03  0F03 0203"))
        self.assertEqual(build(": nop\n.overlay o\n.segment S, at=$300\n: .word :-, :--\n.end\n .word :-\n.asset \"o\", o.data").assets()["o"], b"\0\3\0\2")
        # An .if is no block of its own, and a macro sees none of those around it.
        self.assertEqual(code(": nop\n.if 1\n: nop\n.end\n bne :-"), bytes.fromhex("EA EA D0FD"))
        self.assertEqual(errors(": nop\n.macro m\n bne :-\n.end\n m"), ["3:6: label ':-' is not defined"])
        self.assertEqual(errors(".for i in range(2)\n: dex\n.end\n bne :-"), ["4:6: label ':-' is not defined"])
        self.assertEqual(code(": nop\n.for i in range(2)\n: nop\n.end\n bne :-"), bytes.fromhex("EA EA EA D0FB"))

    def test_forward_sizes(self):
        self.assertEqual(code(" .byte [1] * n\n .byte [i * m for i in range(n)]\nn = m + 1\nm = 2"),
                         bytes.fromhex("010101 000204"))

    def test_long_chains(self):
        # Each constant needs the one before, and each size the next one.
        text = " lda #k999\nk0 = 5\n" + "".join(f"k{i} = k{i - 1}\n" for i in range(1, 1000))
        self.assertEqual(code(text), bytes.fromhex("A905"))
        text = "".join(f"a{i}: .byte [0] * (e{i + 1} - a{i + 1} + 1)\ne{i}:\n" for i in range(99))
        self.assertEqual(build(text + "a99: nop\ne99:").value("e0"), 0x200 + 100)

    def test_a_constant_follows_what_moves(self):
        self.assertEqual(code(" lda n\n jeq far\n .byte [0] * 200\nfar: nop\nn = far")[:3], bytes.fromhex("ADD002"))

    def test_address_in_a_constant(self):
        self.assertEqual(code(' lda #n\nmsg: .byte "Hi"\nn = * - msg\nv = *\n .word v'), bytes.fromhex("A902 4869 0402"))

    def test_address(self):
        program = build(" .org $0300\n nop\n .org * + 4\nhere: .word here, *")
        self.assertEqual(program.pieces, [(0x300, b"\xEA"), (0x305, bytes.fromhex("0503 0503"))])
        self.assertEqual(program.value("here"), 0x305)

    def test_defines(self):
        """-D is a line at the top of the source, or of the namespace or overlay that it names."""
        self.assertEqual(code(" lda #SPEED", SPEED=3), bytes.fromhex("A903"))
        weak = ".weak\nV = 1\n.end\n"
        text = (weak + f" .byte V\n.namespace n\n{weak} .byte V\n.namespace in1\n{weak} .byte V\n.end\n.end\n.namespace n\n .byte V\n.end\n"
                f".overlay o, init=rom\n{weak}.segment S, at=org_0200.end\n .byte V\n.namespace in2\n{weak} .byte V\n.end\n.end").replace(", at=org_0200.end", ", at=$204")
        for given, want in (({}, "010101010101"), ({"V": 7}, "070101010101"), ({"n.V": 7}, "010701070101"), ({"n.in1.V": 7, "o.V": 8}, "010107010801"), ({"o.in2.V": 7}, "010101010107")):
            with self.subTest(given):
                self.assertEqual(b"".join(data for _, data in build(text, **given).pieces).hex(), want)
        # One that a macro or a turn has for itself is another.
        self.assertEqual(code(".namespace n\n.end\n.for i in [1]\n.namespace n\n.weak\nV = 2\n.end\n .byte V\n.end\n.end", **{"n.V": 7}), b"\2")
        for text, name, want in (
            (".namespace n\nV = 1\n.end", "n.V", "t.asm:2:1: error: symbol 'V' is already defined by -D"),
            (" nop", "n.V", "t.asm:1:1: error: namespace or overlay 'n' of -D n.V is not defined"),
            ("n: nop", "n.in1.V", "t.asm:1:1: error: namespace or overlay 'n.in1' of -D n.in1.V is not defined"),
        ):
            with self.subTest(text), self.assertRaises(rp6asm.BuildError) as raised:
                build(text, **{name: 7})
            self.assertEqual(str(raised.exception), want)
        for part in "end", "data", "res":
            with self.subTest(part), self.assertRaises(rp6asm.BuildError) as raised:
                build(".overlay o, at=$4000\n .byte 1\n.end\n.asset \"o\", o.data", **{f"o.{part}": 1})
            self.assertEqual(str(raised.exception), f"t.asm:1:1: error: cannot use attribute '{part}' of overlay 'o' as a symbol")


class Expressions(unittest.TestCase):
    def test_values(self):
        for text, want in {
            "$FF, %101, 0x10, 0b11, 1_0, 007": "FF 05 10 03 0A 07",
            "'A', ';', '\\''": "41 3B 27",
            "<v, >v, <v+1, >v*2, v ^ 1 == $1235, -<v, <-v": "34 12 35 24 01 CC CC",
            "5 % 3, 5 %%11, 6 * 2, 2 ** 3": "02 02 0C 08",
            "1 if v > 5 else 2, v == $1234 and 7": "01 07",
            "-1, -128": "FF 80",
            '"a;b", "it\'s", b"\\xFF"': "613B62 69742773 FF",
            'len("abc"), max(1, 2), sum([1, 2])': "03 02 03",
            "[1, [2, 3]], (4, 5), range(2), [*range(2)]": "0102030405 0001 0001",
            "<*, >*": "00 02",
            'f"{v:X}"': "31323334",
            "[1,   ; one\n  2]": "01 02",
            "<(* if v else 9)": "00",
            "[v for v in range(2)] + [<v]": "00 01 34",
            'sorted(["bb", "a"], key=len)': "61 6262",
        }.items():
            with self.subTest(text):
                self.assertEqual(code(f" .byte {text}\nv = $1234"), bytes.fromhex(want))

    def test_words(self):
        self.assertEqual(code(" .word $1234, -1\n uint32 $12345678"), bytes.fromhex("3412 FFFF 78563412"))

    def test_a_value_can_be_read_twice(self):
        for text in ("map(lambda q: q + 1, [0, w])", "[reversed([w, 1])]", "(i for i in (1, w))"):
            with self.subTest(text):
                self.assertEqual(code(f"t = {text}\n .byte t, t, 9\nw = 2")[-1:], b"\x09")
                self.assertEqual(len(code(f"t = {text}\n .byte t, t, 9\nw = 2")), 5)
        program = rp6asm.Program()
        program.byte(i for i in range(3))
        self.assertEqual(program.build().pieces, [(0x200, bytes(range(3)))])

    def test_several_constants(self):
        text = "pair = (7, 8)\ndef f(n):\n    calls.append(n)\n    return n, [n + 1, n + 2]\ncalls = []\n"
        for line, want in (
            ("g, h = $10, <l\n .byte g, h", "1002"), (" .byte g, h, k\ng, h, k = 1, k + 1, 5", "01 0605"), ("g, h = pair\n .byte h, g", "0807"),
            ("g, h = f(3)\n .byte g, h, len(calls)", "03 0405 01"), ("g, h, k = 6, *pair\n .byte g, h, k", "060708"), ("@g, @h = pair\n .byte @g, @h", "0708"),
            ("g, h = l, t\n .byte size(g), size(h), h[1] - h", "01 0402"), ("g, h = *, 5\n .byte <g, h", "0005"), ("g, h = [1,\n  2] ; two lines\n .byte g + h", "03"),
            ("g, h = later\n .byte g, h\nlater = (b2 - b1, 9)\nb1: .byte 1\nb2:", "01 09 01"), (".for i in range(2)\ng, h = f(i)\n .byte g, h\n.end", "00 0102 01 0203"),
            (".weak\ng, h = 1, 2\n.end\nh = 3\n .byte g, h", "0103"), (".weak\ng, h = pair\n.end\nh = 3\n .byte g, h", "0703"),
            ("g, h = 1, 2\ndef fn(): return g + h\n .byte fn()", "03"), (".macro m g\n{g}1, {g}2 = pair\n.end\n m x\n .byte x1, x2", "0708"),
        ):
            with self.subTest(line):
                self.assertEqual(code(f"{text}{line}\nl: .byte 0\nt: uint16 1, 2\n")[: len(bytes.fromhex(want))].hex(), bytes.fromhex(want).hex())
        for line, *want in (
            ("g, h = 1, 2\ng, h = 1, 2", "2:1: symbol 'g' is already defined on line 1", "2:1: symbol 'h' is already defined on line 1"),
            ("g, h = 1, 2, 3", "1:8: too many values to unpack (expected 2)"), ("g, h = [1]", "1:8: not enough values to unpack (expected 2, got 1)"),
            ("g, h = 5", "1:8: cannot unpack non-iterable int object"), ("g, h =", "1:7: expected a value after '='"), ("g, h = 1, 2 3", "1:13: invalid syntax: '3'"), ("g, len = 1, 2", "1:1: cannot use built-in 'len' as a symbol"),
            ("g, h = 1, zz", "1:11: symbol 'zz' is not defined"), ("g, h = 1,", "1:8: not enough values to unpack (expected 2, got 1)"),
        ):
            with self.subTest(line):
                self.assertEqual(errors(line), [*want])
        # A * is for all that the others leave, as in Python.
        for line, want in (
            ("first, *rest = 1, 2, 3\n .byte first, rest", "010203"), ("*rest, last = f(3)\n .byte rest, last", "03 0405"), ("g, *@m, h = [*pair, 9, 10]\n .byte h, @m, g", "0A 0809 07"),
            ("g, *rest = [5]\n .byte g, len(rest)", "0500"),
        ):
            with self.subTest(line):
                self.assertEqual(code(f"{text}{line}").hex(), bytes.fromhex(want).hex())
        self.assertEqual(errors("g, h, *k = [1]\n*m, *n = 1, 2"), [
            "1:12: not enough values to unpack (expected 3, got 1)", "2:1: multiple starred expressions in assignment"])
        # catches: the name that the whole value has for itself in a message.
        self.assertEqual(errors("g, h = [h, 1]"), ["1:8: symbol 'h' depends on itself"])
        self.assertEqual(errors("g, h = [k, 1]\nk = g"), ["1:8: symbol 'g' depends on itself through 'k'"])
        self.assertEqual(names(build("g, h = (1, 2)"))["h"], 2)
        self.assertEqual({line.name for line in lines(build("g, h = (1, 2)"))}, {"g", "h"})

    def test_braces_with_one_value(self):
        text = "name = \"abcd\"\ntable = {1: 2}\nf = lambda n: n + 1\n"
        for line, want in (
            ("{name[:2]}1 = 5\n .byte ab1", "05"), ("{name[1:3]}: .byte 7\n .byte bc == {name[1:3]}", "07 01"), ("{\"x\"}y = 6\n .byte xy", "06"),
            (" .byte {max(1, 2)}, {f(3)}, {(lambda n: n)(4)}, {[n for n in (8, 9)][1]}", "02040409"),
            # With a comma, a colon or a for they are a set or a dictionary.
            (" .byte {1: 5, 2: 6}[2], {1: 5}[1], len({1, 2}), 3 in {3, 4}, len({n: 0 for n in name})", "0605020104"), (" .byte len({**table, 5: 6}), len({})", "0200"),
            ("evens = {n for n in range(8) if n % 2 == 0}\n .byte len(evens), len({n for n in name})", "0404"),
        ):
            with self.subTest(line):
                self.assertEqual(code(text + line), bytes.fromhex(want))

    def test_functions_are_values(self):
        self.assertEqual(code("def one(f): return f(3, 4)\n .byte one(max), [f(5, 6) for f in [min, max]], [*map(abs, [-1, 2])], (len if 1 else max)(\"abc\")"),
                         bytes.fromhex("04 0506 0102 03"))
        self.assertEqual(errors(" lda max\n .byte [abs]\n lda #len"), [
            "1:6: expected an integer, not 'function'", "2:8: expected an integer, not 'function'", "3:7: expected an integer, not 'function'"])

    def test_names_of_the_prompt(self):
        self.assertEqual(code("credits = 0\nhelp: nop\n.macro m license, copyright\n .byte license, copyright\n.end\nexit: nop\nquit: nop\n m 1, 2\n"
                              "if credits:\n    asm(' .byte 9')\ndef f(): return credits, exit - help\n .byte f()"), bytes.fromhex("EAEAEA 0102 0001"))

    def test_a_name_means_one_thing(self):
        for text, *want in (
            ("next: nop\nmap = 3\nEOFError: nop\nsize: nop\nclass: nop", "1:1: cannot use built-in 'next' as a symbol",
             "2:1: cannot use built-in 'map' as a symbol", "3:1: cannot use built-in 'EOFError' as a symbol", "4:1: cannot use function 'size' as a symbol",
             "5:1: cannot use keyword 'class' as a symbol"),
            (".macro m len\n.end\n.for id in [1]\n.end\n.namespace max\n.end\n.segment min", "1:10: cannot use built-in 'len' as a parameter", "3:6: cannot use built-in 'id' as a symbol",
             "5:1: cannot use built-in 'max' as a symbol", "7:1: cannot use built-in 'min' as a symbol"),
            ("k = 1\nl: nop\n.macro m\n.end\n.namespace n\n.end\nif True:\n    k = 2\nl, m = 3, 4\nimport os as n",
             "8:5: symbol 'k' is already defined on line 1", "9:1: macro 'm' is already defined on line 3",
             "9:1: symbol 'l' is already defined on line 2", "10:1: namespace 'n' is already defined on line 5"),
            ("if True:\n    k = 2\nimport os\nclass c: pass\ndef d(): pass\nk = 1\nos: nop\n.macro c\n.end\nd = 5",
             "6:1: symbol 'k' is already defined on line 2", "7:1: symbol 'os' is already defined on line 3",
             "8:1: symbol 'c' is already defined on line 4", "10:1: symbol 'd' is already defined on line 5"),
            ("from math import *\npi: nop", "2:1: symbol 'pi' is already defined on line 1"),
            (".macro m n\n.end\n m(5)", "3:2: macro 'm' is not callable"),
            ("foo: nop\ndef foo(): return 1\n .byte foo()\n foo", "2:1: symbol 'foo' is already defined on line 1"),
            (".macro m p\np: nop\n.end\n m 1\n.for i in [1]\ni: nop\n.end", "2:1: symbol 'p' is already a parameter of the macro",
             "6:1: symbol 'i' is already the variable of the '.for'"),
            ("def q(): return 1\nasm('q: nop')", "2:6: symbol 'q' is already defined on line 1"),
            ("foo: nop\n foo", "2:2: unknown instruction 'foo'"),
            (" lda len\n next 5", "1:6: expected an integer, not 'function'", "2:2: unknown instruction 'next'"),
        ):
            with self.subTest(text):
                found = errors(text)
                self.assertEqual(len(found), len(want), found)
                self.assertTrue(all(map(str.startswith, found, want)), found)
        # A function's own variables, an @name, a field and Python's own names are no conflict.
        self.assertEqual(code("""k = 7
from math import *
def f(k):
    size = k + 1
    return size
def g(): return k
.struct s
next: .res 2
.end
@len: .byte f(2), g(), s.next, max(1, 2), len("abc"), @len - @len"""), bytes.fromhex("0307 0002 0300"))


class InsideNames(unittest.TestCase):
    """The names with a space that a program's names have in the syntax tree."""

    def test_python_takes_them(self):
        def refs(text):
            return [ref[:2] for ref in rp6asm.read_value(text).refs]

        self.assertEqual(refs("1 + score * sound.play"), [("name", "score"), ("name", "sound.play")])
        self.assertEqual(refs("@next - :-- + 2"), [("local", "next"), ("back", "2")])
        self.assertEqual(refs("(:++) - *"), [("ahead", "2"), ("current", "address")])
        self.assertEqual(refs("wave(draw, unsafe(mix))"), [("function", "wave"), ("name", "draw"), ("unsafe", "mix")])
        self.assertEqual(refs("1 if draw is None else 2"), [("given", "draw")])
        self.assertEqual(rp6asm.read_value("1 + score * sound.play").function.__code__.co_varnames,
                         ("name score", "name sound.play"))

    def test_no_conflicts(self):
        # One word as a constant, an @name and a name inside a comprehension.
        self.assertEqual(code("""
_ = 2
total = 3
.org $0200
after: nop
@_: nop
@total: .byte <@_ + _, <@total + total, [<@_ + _ for _ in range(2)], * - after
"""), bytes([0xEA, 0xEA, 3, 5, 1, 2, 2]))


class Errors(unittest.TestCase):
    """Each wrong text with its line, column and a part of its message."""

    def test_messages(self):
        for text, *wanted in (
            (" ldq #5", "1:2: unknown instruction 'ldq'"),
            (" lad #5", "1:2: unknown instruction 'lad'"),
            (" sta RIA_TX", "1:6: symbol 'RIA_TX' is not defined"),
            (" xreg 1", "1:2: unknown instruction 'xreg'"),
            (" ldx (5)", "1:6: invalid addressing mode 'ldx (address)'"),
            (" lda (5),x", "1:6: invalid addressing mode 'lda (address),x'"),
            (" lda (5,y)", "1:6: invalid addressing mode 'lda (address,y)'"),
            (" stx $1234,y", "1:6: $1234 is not in zero page"),
            (" inx 5", "1:6: inx takes 0 operands but 1 was given"),
            (" sta", "1:2: sta missing required operand"),
            (" lda 5,z", "1:6: invalid addressing mode 'lda address,address'"),
            (" lda #300", "1:7: byte must be in range(0, 256), not 300"),
            (" .byte 1, -200", "1:11: byte must be in range(-128, 256), not -200"),
            (" .word 70000", "1:8: word must be in range(0, 65536), not 70000"),
            (" lda mesage\nmessage: rts", "1:6: symbol 'mesage' is not defined"),
            (" lda Message\nmessage: rts", "1:6: symbol 'Message' is not defined"),
            ("@a: nop\nb: jmp @a", "2:8: symbol '@a' is out of scope: defined on line 1"),
            (" jmp :-", "1:6: label ':-' is not defined"),
            ("reset ldx #0\n bra reset", "1:1: expected ':' after 'reset'"),
            ("loop\n bra loop", "1:1: unknown instruction 'loop'"),
            ("a1: nop\na1: nop", "2:1: symbol 'a1' is already defined on line 1"),
            ("v = 1\nv = 2", "2:1: symbol 'v' is already defined on line 1"),
            ("x = 1", "1:1: cannot use register 'x' as a symbol"),
            ("v = w\nw = v", "1:5: symbol 'v' depends on itself through 'w'"),
            ("v = v + 1\n lda #v", "1:5: symbol 'v' depends on itself"),
            ("v = 1 +\n lda v", "1:7: expected a value after '+'"),
            (' .byte "hi', "1:8: unterminated string literal"),
            (" .byte 'hi'", "1:8: expected a character, but string of length 2 found"),
            (" lda (5,x", "1:6: '(' was never closed"),
            (" .byte [1, 2\nv: ldq", "1:8: '[' was never closed", "2:4: unknown instruction 'ldq'"),
            (" lda #5 6", "1:9: invalid syntax: '6'"),
            (" lda #", "1:7: expected a value after '#'"),
            (" .byte 1,", "1:10: expected a value after ','"),
            (" .align", "1:8: expected a value after '.align'"),
            (" .byte ''", "1:8: expected a character, but string of length 0 found"),
            (" .byte 1 +", "1:10: expected a value after '+'"),
            (" .byte 5/2", "1:8: expected an integer, not 'float'"),
            (" .byte 0x1G", "1:8: invalid hexadecimal literal '0x1G'"),
            (" .byte 1//0", f"1:8: ZeroDivisionError: {ZERO_DIVISION}"),
            (" .byte table(3)", "1:8: symbol 'table' is not defined"),
            (" .byt 5", "1:2: unknown directive '.byt'"),
            (" .orig $200", "1:2: unknown directive '.orig'"),
            (' .incbin "x"', "1:2: unknown directive '.incbin'"),
            (".ifdef K", "1:1: unknown directive '.ifdef'"),
            (" .setcpu 5", "1:2: unknown directive '.setcpu'"),
            (" byte 5", "1:2: unknown instruction 'byte'"),
            ("!text 5", "1:1: invalid syntax: '!'"),
            ("// hi", "1:1: invalid syntax: '/'"),
            ("- dex", "1:1: invalid syntax: '-'"),
            ("v equ 5", "1:1: unknown instruction 'v'"),
            ("v += 5\n lda v", "1:1: invalid syntax: '+='"),
            ("v = 1\nv += 5\n lda v", "2:1: cannot assign to constant 'v'"),
            ("jmp return\nreturn: rts\n sta in", "1:5: cannot use keyword 'return' as a symbol", "2:1: cannot use keyword 'return' as a symbol", "3:6: cannot use keyword 'in' as a symbol"),
            (" bbr0 $1234,*", "1:7: $1234 is not in zero page"),
            (" jsr s::v", "1:7: invalid syntax: ':'"),
            (" lda #.lobyte(5)", "1:7: invalid syntax: '.'"),
            (" .byte 1 .and 2, 1 <> 2", "1:11: cannot use keyword 'and' as a symbol"),
            (" .byte 1 <> 2", "1:10: invalid syntax: '<>'"),
            (" lda #<(1000 / 10)", "1:7: expected an integer, not 'float'"),
            (r" cmp #'\'", "1:7: unterminated string literal"),
            ('t = """', "1:5: unterminated triple-quoted string literal"),
            (' .byte 5 # five', "1:10: invalid syntax: '#'"),
            (" .byte open(1)", "1:8: cannot call 'open' in an expression"),
            ("v: = 5", "1:4: invalid syntax: '='"),
            ("my-label: dex\n jmp my-label", "1:1: invalid symbol 'my-label'"),
            ("caf\u00e9: dex", "1:1: invalid symbol 'café'"),
            # catches: an element as a label, which Python takes for a note of its type: the instruction is lost without a word.
            ("s: uint16 1, 2\ns[1]: nop\ns.a[0]: rts\ns[1] = 5",
             "2:1: invalid symbol 's[1]'", "3:1: invalid symbol 's.a[0]'", "4:1: TypeError: 'int' object does not support item assignment"),
            ("t = [1]\nt[0]: int = 5\n .byte t[0]",),
            ("v : dex\n jmp v", "1:1: unexpected space before ':'"),
            ("my label: dex\n jmp label", "1:1: invalid syntax: 'my label: dex'"),
            ("\u00a0dex", "1:1: invalid non-printable character U+00A0"),
            (" lda \u200b5", "1:6: invalid non-printable character U+200B"),
            (" lda v #1\nv = 5", "1:8: invalid syntax: '#'"),
            (" .byte #1", "1:8: invalid syntax: '#'"),
            (" lda #1 : ldx #2", "1:11: invalid syntax: 'ldx'"),
            (" dex : dex", "1:8: invalid syntax: 'dex'"),
            (" asl a ldx #2", "1:8: invalid syntax: 'ldx'"),
            (" .byte 1 : .byte 2", "1:12: invalid syntax: '.byte'"),
            (" bne -", "1:6: expected a value after '-'"), (" lda |5", "1:6: invalid syntax: '|'"), (" lda #^v", "1:7: invalid syntax: '^'"),
            ("v: bne v:", "1:9: invalid syntax: ':'"),
            (" lda.w 5", "1:2: unknown instruction 'lda.w'"),
            (" lda !5", "1:6: invalid syntax: '!'"),
            (' lda "A"', "1:6: expected an integer, not 'str'"),
            (" lda #'A ; it's", "1:7: unterminated string literal"),
            (" .byte '\u00e9'", "1:8: invalid character '\u00e9' (U+00E9)"),
            (' .byte "\u00e9"', "1:8: string argument without an encoding: '\u00e9' is not ASCII"),
            (r' .byte "C:\xyz"', "1:8: invalid syntax: '\"C:\\xyz\"'"),
            (" .byte (await v)", "1:9: 'await' outside function"),
            (" .byte " + "-" * 20000 + "1", "1:8: maximum recursion depth exceeded during compilation"),
            (" .byte high(5)", "1:8: symbol 'high' is not defined"),
            (" .byte 1 && 2", "1:10: invalid syntax: '&&'"),
            (" .byte (1]", "1:8: closing parenthesis ']' does not match opening parenthesis '('"),
            (" lda [5],y", "1:6: expected an integer, not 'list'"),
            (" lda (5,x),y", "1:6: invalid addressing mode 'lda (address,x),y'"),
            (" bne a:*", "1:6: invalid syntax: 'a:'"),
            (" sta a:($12),y", "1:6: 'sta (address),y' has no absolute form"),
            (" lda z:v\nv = $1234", "1:8: $1234 is not in zero page"),
            (" .org 4\n beq -4", "2:6: address must be in range(0, 65536), not -4"),
            (" lda #1 << 99", "1:7: byte must be in range(0, 256), not an integer of 100 bits"),
            (" .res -1", "1:7: size must be in range(0, 65537), not -1"),
            (" .res 1, 2, v\nv = 1", "1:10: .res takes 1 argument but 3 were given"),
            (" .org $0200\n .byte [0] * 9\n .org $0204\n nop", "3:2: segment 'org_0204' overlaps 'org_0200' by 1 byte at $0204"),
            (" .org $FFFF\n lda #5", "2:2: segment 'org_FFFF' is too large by 1 byte: ends at $10000, limit $FFFF"),
            ("s: .byte [0] * (10 - (e - s))\ne:", "1:10: layout never settles: this depends on an address that it moves"),
            (".if 1\n ldq\n.end\n ldx", "2:2: unknown instruction 'ldq'", "4:2: ldx missing required operand"),
            (".data", "1:1: unknown directive '.data'"),
            (" .byte (1,\n  300", "1:8: '(' was never closed", "2:3: invalid syntax: '300'"),
            (" .byte [1,\n  2, w]", "2:6: symbol 'w' is not defined"),
        ):
            with self.subTest(text):
                found = errors(text)
                self.assertEqual(len(found), len(wanted), found)
                for f, w in zip(found, wanted):
                    self.assertTrue(f.startswith(w), f"{f!r}\nis not {w!r}")

    def test_a_missing_hash_is_not_one(self):
        self.assertEqual(code(" lda 5"), bytes.fromhex("A505"))

    def test_a_call_from_python_names_its_line(self):
        program = rp6asm.Program()
        program.byte(300)
        program.asm(" .byte 300")
        program.asm(" nop\n .byte 300")
        with self.assertRaises(rp6asm.BuildError) as raised:
            program.build()
        (file, first, *_), *others = raised.exception.errors
        self.assertEqual(file, __file__)
        self.assertEqual([line - first for _, line, *_ in others], [1, 3])


class Python(unittest.TestCase):
    def test_statements_are_methods(self):
        program = rp6asm.Program()
        program.org(0x300)
        program.label("reset")
        program.op("lda", "text,x")
        program.op("rts")
        program.label("text")
        program.byte("hi", [1, 2])
        program.asm(" .word reset")
        self.assertEqual(program.build().pieces, [(0x300, bytes.fromhex("BD0403 60 6869 0102 0003"))])


SOUND = """
.namespace sound, public=(play, stop)
play:   jsr mix
stop:   rts
mix:    rts
.end
"""


class Blocks(unittest.TestCase):
    def test_if(self):
        text = ".if D == 5\n nop\n.elif D == 4\n inx\n.else\n .if D\n dex\n .end\n.end"
        self.assertEqual([code(text + "\n iny", D=d) for d in (5, 4, 3, 0)], [b"\xEA\xC8", b"\xE8\xC8", b"\xCA\xC8", b"\xC8"])

    def test_conditions(self):
        self.assertEqual(code(".if D != 5\n nop\n.else\n inx\n.end", D=5), b"\xE8")

    def test_if_asks_about_later_code(self):
        text = ".if e - s > 256\n nop\n.end\ns: .byte [0] * n\ne:"
        self.assertEqual(code(text + "\nn = 256"), bytes(256))
        self.assertEqual(code(text + "\nn = 257"), b"\xEA" + bytes(257))
        self.assertEqual(code(' .if s == "a"\n nop\n .end\ns = "a"'), b"\xEA")

    def test_for(self):
        self.assertEqual(code(".for i in range(3)\n lsr a\n.end"), b"\x4A" * 3)
        self.assertEqual(code('.for i, (n, v) in enumerate([("p", 5), ("q", 6)])\n{n}_{i} = v\n.end\n .byte p_0, q_1'), b"\5\6")
        self.assertEqual(code(".for i in range(n)\n .byte i\n.end\nn = m + 1\nm = 1"), b"\0\1")

    # catches: words after an .end refused, or taken without a look; an .end that names another block
    # than the one it closes; a name compared by its value and not as it is written.
    def test_an_end_can_repeat_its_line(self):
        text = """\
.macro put value, times=1
.for i in range(times)
        .byte value
.end for i in range(times)
.end macro put
.namespace n, public=(v)
v = 7
.end namespace n,
.for D in (5, 4)
.if D == 5
        put D, 2
.elif D == 4
        put D
.end if D
.end FOR  D in (5,4)
.struct point
x: .res 1
.end struct
.optional
unused: put 9
.end optional
.weak
w = n.v
.end weak
.xram
        .byte 3
.end xram
.in LATER
        .byte size(point)
.end in LATER
.for D in (5, 4)
.overlay o{D}, in=r
.segment S
        .byte D
.end overlay o{D}, in=r
.end for D
.region r, at=$300
.asset "o", o5.data, o4.data
.segment LATER
"""
        program = build(text)
        self.assertEqual((program.pieces, program.assets()), ([(0x200, b"\5\5\4\1"), (0x10000, b"\3")], {"o": b"\5\4"}))
        for words, wanted, column, opened in (
                ("for i in range(times)", "for i in range(n)", 15, 2), ("macro put", "macro pat", 12, 1),
                ("namespace n,", "namespace n, public=v", 19, 6), ("if D", "elif D", 6, 10), ("FOR  D in (5,4)", "for D in (5, 4) too", 22, 9),
                ("struct", "union", 6, 16), ("optional", "weak", 6, 19), ("xram", "in", 6, 25), ("in LATER", "in LATE", 9, 28),
                ("overlay o{D}, in=r", "overlay o5", 14, 32), ("for D\n", "for\tE\n", 10, 31)):
            with self.subTest(wanted):
                n = text[: text.index(f".end {words}")].count("\n") + 1
                first = " ".join(text.split("\n")[opened - 1].split())
                self.assertEqual(errors(text.replace(f".end {words}", f".end {wanted}")), [
                    f"{n}:{column}: '.end {' '.join(wanted.split())}' does not match '{first}' on line {opened}"])
        # catches: spacing inside a bracket or an expression taken for another word; a word cut short.
        self.assertEqual(code(".for i in range( 1, 3 )\n .byte i\n.end for i in range(1,3)\n.if 1+2 == 3\n nop\n.end if 1 + 2"), b"\1\2\xEA")
        self.assertEqual(errors(".for D in (5, 4)\n.end for D i"), ["2:12: '.end for D i' does not match '.for D in (5, 4)' on line 1"])
        # catches: an .end with words that takes in the lines below it while a bracket of them is open.
        self.assertEqual(errors(".for D in (5, 4)\n .byte D\n.end for D in (5\n .byte 6)\n"), ["4:9: unmatched ')'"])

    def test_a_turn_has_its_own_names(self):
        text = "@out: nop\n.for i in range(2)\nk: .byte i, <k\n@l: bne @l\n bne @out\n.end\n .byte k\nk = 9"
        self.assertEqual(code(text), bytes.fromhex("EA 0001 D0FE D0F9 0107 D0FE D0F3 09"))

    def test_macro(self):
        addw = """
.macro addw ptr, n = 1          ; ptr = ptr + n
        clc
        lda     ptr
        adc     #<n
        sta     ptr
.if n < 256
        bcc     done
        inc     ptr+1
.else
        lda     ptr+1
        adc     #>n
        sta     ptr+1
.end
done:
.end
"""
        self.assertEqual(code(addw + " addw $20, 320\n addw $20\n addw n=2, ptr=$22"), bytes.fromhex(
            "18 A520 6940 8520 A521 6901 8521 18 A520 6901 8520 9002 E621 18 A522 6902 8522 9002 E623"))

    def test_macro_and_the_names_around_it(self):
        # n of the caller, k of the source, and @l of each.
        text = ".macro m v\n@l: .byte v, k\n bne @l\n.end\n.namespace s\nk = 1\n@l: m k\n m <@l\n bne @l\n.end\nk = 7"
        self.assertEqual(code(text), bytes.fromhex("0107 D0FC 0007 D0FC D0F6"))
        self.assertEqual(code(".macro m n\n.if n\n .byte n\n m n - 1\n.end\n.end\n m 3"), b"\3\2\1")

    def test_braces(self):
        text = ".macro var op, name\n {op} {name}: #0\nin_{name}: inc {name}\n.end\n var ldx, count\n .word count, in_count"
        self.assertEqual(code(text), bytes.fromhex("A200 EE0102 0102 0202"))
        self.assertEqual(code(".macro ld v\n lda {v}\n.end\n ld #5\n ld <k\nk = 1"), bytes.fromhex("A905 A501"))
        self.assertEqual(code("i = 1\n .byte {1: 2, 3: 4}[i], len({i, 2}), t{i+1}\nt2 = 7"), b"\2\2\7")
        self.assertEqual(code(".macro m n\n .word {n}, n\n.end\n m printer\nprinter:"), bytes.fromhex("0402 0402"))
        self.assertEqual(code("k = 1\n .word (\n  t{k},\n  2)\nt1 = 7"), b"\7\0\2\0")

    def test_braces_put_in_the_name_that_was_given(self):
        # Wherever the name is defined. A variable gives its value.
        text = ".macro var n\nz_{n}: .byte 0\n.end\n.macro twice q\n var q\n.end\n twice k\n .word z_k"
        self.assertEqual(code("k = 5\n" + text), bytes.fromhex("00 0002"))
        self.assertEqual(code(text + "\nk = 5"), bytes.fromhex("00 0002"))
        self.assertEqual(code("k = 5\ndef var(n): asm('z_{n}: .byte n')\n var k\n .word z_k"), bytes.fromhex("05 0002"))
        self.assertEqual(code(".macro var n\nz_{n}: .byte 0\n.end\n.for i in range(2)\n var i\n.end\n .word z_1"),
                         bytes.fromhex("00 00 0102"))

    def test_a_macro_with_a_name_made_up(self):
        self.assertEqual(code(".for i in range(2)\n.macro set{i}\n lda #i\n.end\n.end\n set1"), b"\xA9\1")

    def test_arguments(self):
        self.assertEqual(code(".macro m p, q\n .byte p, q\n.end\n m max(1, 2), [3,\n 4]"), b"\2\3\4")
        self.assertEqual(code(".macro m\n .byte 1\n.end\n nop\n" + " m\n" * 99), b"\xEA" + b"\1" * 99)
        # What follows the dot of an argument that is defined further down.
        self.assertEqual(code('.macro m t\n .byte t.upper()\n.end\n m n\nn = "b"'), b"B")
        self.assertEqual(code(".macro m t\n .byte t.max\n.end\n m c1\na1: nop\nb1:\nc1 = cycles(a1, b1)"), b"\2\xEA")

    def test_whether_an_argument_was_given(self):
        text = ".macro m n=None, op=None\n.if n is not None\n{n}:\n.end\n.if op is None\n nop\n.else\n {op} #5\n.end\n.end\n"
        self.assertEqual(runs(text + " m\n m first\n m op=lda\n lda first"), (1, bytes.fromhex("EA EA A905 AD0102")))
        self.assertEqual(errors(".macro m n=None\n.if n is not None\n lda n\n.end\n.end\n m\n m zork"), ["7:4: symbol 'zork' is not defined"])

    def test_any_number_of_arguments(self):
        text = ".macro m p, *rest\n .byte p, len(rest), rest\n.for v in rest\n .byte <v\n.end\n.end\n m 1\n m 2, 3, k\nk = 4"
        self.assertEqual(code(text), bytes.fromhex("0100 0202 0304 0304"))
        self.assertEqual(errors(text + "\n m"), ["10:2: m missing required argument: 'p'"])
        self.assertEqual(errors(text + "\n m 1, q=2"), ["10:9: m got an unexpected keyword argument 'q'"])
        self.assertEqual(code(".macro zeros *names\n.for n in names\n{n}: .byte 0\n.end\n.end\n zeros p, q\n .word q"),
                         bytes.fromhex("0000 0102"))
        # A list that holds a value from further down, in an expression that waits for another.
        self.assertEqual(code(".macro m p, *rest\n .byte [p] + [<v for v in rest]\n.end\n m k, l\nk = 5\nl:"), b"\5\2")
        for text, want in (
            ("*r, q", "1:14: arguments cannot follow var-positional argument"), ("*r = 1", "1:10: var-positional argument cannot have default value"),
            ("r, *r", "1:13: duplicate argument 'r' in macro definition"),
        ):
            with self.subTest(text):
                self.assertEqual(errors(f".macro m {text}\n.end"), [want])

    def test_a_list_as_arguments(self):
        text = ".macro m p, q=9, *r\n .byte p, q, [<v for v in r]\n.end\n.macro n1 *r\n m *r\n.end\n"
        for use, want in (
            (" n1 1", b"\1\x09"), (" n1 1, 2, 3, k", b"\1\2\3\5"), (" m 0, *[1, 2], *(3, 4)", b"\0\1\2\3\4"),
            (" m *range(3), *[]", b"\0\1\2"), (" m *l", b"\7\x08"),
            # Any other * is the address.
            (" m <*, * - $1FF, * // $200", b"\0\1\1"), (" m * if 0 else 1", b"\1\x09"),
        ):
            with self.subTest(use):
                self.assertEqual(code(text + use + "\nk = 5\nl = [7, 8]"), want)
        self.assertEqual(code('def f(p, *v): asm(" .byte p, v")\n f *[1, 2], 3'), b"\1\2\3")
        self.assertEqual(code(".macro m *r\n.for op in r\n {op}\n.end\n.end\n.macro n1 *r\n m *r\n.end\n n1 inx, iny"), b"\xE8\xC8")
        self.assertEqual(errors(text + " m *5"), ["7:5: 'int' object is not iterable"])

    def test_a_mistake_in_an_argument_is_shown_where_it_was_given(self):
        text = ".macro m p, *r\n.for v in r\n lda #v\n.end\n lda #<p\n.assert p != 5, \"not 5\"\n.end\n"
        self.assertEqual(full_errors(text + ' m "ab"')[:2], [
            "t.asm:8:4: error: '==' not supported between instances of 'str' and 'int'", "t.asm:6:1: note: used here"])
        self.assertEqual(full_errors(text + " m k\nk = 5"), ["t.asm:8:4: error: not 5", "t.asm:6:1: note: used here"])
        self.assertEqual(errors(text + " m 1, 300")[0], "8:7: byte must be in range(0, 256), not 300")
        # One of several, which has no column.
        self.assertEqual(errors(text + " m 1, 2, 300")[0], "8:2: byte must be in range(0, 256), not 300")

    def test_a_namespace_as_an_argument(self):
        scopes = ".namespace s\nk = 3\n.end\n.namespace r\nk = 4\n.end\n"
        for text, want in (
            (".macro m t\n .byte t.k, {t}.k\n.end\n m s\n m r", "03030404"), ("def m(t): asm(' .byte t.k')\n m r", "04"),
            (".for t in (s, r)\n .byte t.k\n.end", "0304"), (" .byte [t.k for t in (s, r)]", "0304"),
            ("t = r\n .byte t.k", "04"),
        ):
            with self.subTest(text):
                self.assertEqual(code(scopes + text), bytes.fromhex(want))
        self.assertEqual(code(".macro m t\n .byte t.k\n.end\n m r\n" + scopes), b"\4")

    def test_operand_labels(self):
        self.assertEqual(code("@a: sta p: ($10),y\n lda @t: a:5\n bne @a\n .word p, @t"),
                         bytes.fromhex("9110 AD0500 D0F9 0102 0302"))

    def test_namespace(self):
        self.assertEqual(code(" jsr sound.play\n jsr unsafe(sound.mix)" + SOUND), bytes.fromhex("200602 200A02 200A02 60 60"))
        self.assertEqual(code(".namespace p\n.namespace q\nk = 3\n.end\nl: .byte q.k\n.end\n .byte p.q.k, <p.l"), b"\3\3\0")
        self.assertEqual(code("@a: nop\n: nop\n.namespace s\n bne @a\n bne :-\n.end"), bytes.fromhex("EA EA D0FC D0FB"))

    def test_a_list_of_namespaces(self):
        text = ".namespace s1\nN = 2\n.end\n.namespace s2\nN = l1\n.end\nboth = (s1, s2)\n.for s in both\n .word s.N\n.end\n .word [s.N for s in both]\nl1: nop"
        self.assertEqual(runs(text), (1, bytes.fromhex("0200 0802 0200 0802 EA")))
        self.assertEqual(errors(text + "\n lda s1+1\n .byte both"), [
            "13:6: TypeError: unsupported operand type(s) for +: 'namespace' and 'int'", "14:8: expected an integer, not namespace 's1'"])

    def test_python_in_a_namespace(self):
        text = ".namespace o, public=(f, g)\ndef f(): asm(' nop')\ndef g(): return 7\nh = [1]\n.end\n o.f\n .byte o.g()"
        self.assertEqual(code(text), b"\xEA\7")
        self.assertEqual(errors(text + ", o.h"), ["7:15: symbol 'h' is private to 'o'"])

    def test_scoped_names_in_the_symbols(self):
        names = [(line.name, line.value) for line in lines(build(SOUND + "k = 5"))]
        self.assertEqual(sorted(names), [("k", 5), ("sound.mix", 0x204), ("sound.play", 0x200), ("sound.stop", 0x203)])

    def test_assert(self):
        self.assertEqual(code(".assert e - s == 1\ns: nop\ne:"), b"\xEA")
        self.assertEqual(errors('.assert e - s > 1, f"only {e - s}"\ns: nop\ne:'), ["1:1: only 1"])


# BASIC's layout as it was with ld65: the places are its config's, the sizes and addresses those of
# its map.
BASIC = """
.segment ZEROPAGE, at=0, max=$E7, init=res
.region zpcode, at=$E7, max=$100
.overlay chrget, in=zpcode
.segment CHRGET
.end
.segment LOWBSS, at=$0580, size=$80, init=res
.region image, end=$FE34                ; loaded by a program in another ROM file
.overlay IMAGE, in=image
.segment HEADER
.segment VECTORS
.segment CODE
.segment EXTRA
.segment KEYWORDS
.segment BUFFERS, init=res
.end
.region below, end=IMAGE          ; the start-up code, and after it the sound
.overlay STARTUP, in=below, end=below.end, min=$0300
.segment INIT
.segment INITFD
.segment INITCHR
chrget_copy: .byte chrget.data
.end
.overlay SOUND, in=below, end=below.end
.segment SSZ
.segment SVZ, init=res
.end
.region ovwin, end=SOUND, max=$8000
.overlay TABLES, in=image, public=()    ; a file that the start-up code reads into extended RAM
.segment XMSG
.segment XERR
.segment FPX
.segment XOV
.end
.asset "tables", word(tables), TABLES.data
.xram
.segment XTABLES, at=$C400, init=res
tables: .res size(TABLES)
.end
def in_xram(label): return tables + (label - TABLES)
xerr = in_xram(TABLES.XERR)
fpx = in_xram(TABLES.FPX)
.for c in "ABCDE"
.overlay o{c}, in=ovwin, public=()
.segment OV{c}
.end
.in TABLES.XOV
o{c}_copy: .byte o{c}.data
.end
.end
.region gvars, at=$0900, holds=GVARS     ; the first variables of every mode
.segment GVARS, init=res
.region modes, at=gvars.end
.for c in "ABCDEFGHIJKL"
.overlay MODE{c}, in=modes
.segment GS{c}
.end
.asset "mode{c}".format(c=c), MODE{c}.data
.end
.asset "image", STARTUP.data, IMAGE.data
.asset "sound", SOUND.data
.for name, length in SIZES
.in {where(name)}
.if name in ("ZEROPAGE", "LOWBSS", "BUFFERS", "SVZ", "GVARS")
        .res length
.else
        .byte [0] * length
.end
.end
.end
"""
# The overlay of each segment that is in one.
BLOCKS = dict(CHRGET="chrget", HEADER="IMAGE", VECTORS="IMAGE", CODE="IMAGE", EXTRA="IMAGE", KEYWORDS="IMAGE", BUFFERS="IMAGE",
              INIT="STARTUP", INITFD="STARTUP", SSZ="SOUND", SVZ="SOUND", XMSG="TABLES", XERR="TABLES", FPX="TABLES",
              **{"OV" + c: "o" + c for c in "ABCDE"}, **{"GS" + c: "MODE" + c for c in "ABCDEFGHIJKL"})


def where(name):
    """A segment of BASIC as the source names it from outside of its overlay."""
    return f"{BLOCKS[name]}.{name}" if name in BLOCKS else name


SIZES = dict(ZEROPAGE=0xE7, CHRGET=0x19, LOWBSS=0x80, HEADER=0x988, VECTORS=0x13D, EXTRA=0x2FA, KEYWORDS=0x291, SVZ=0x268,
             FPX=0x322, OVD=0x330, OVE=0x338, GVARS=0x9F)
DIALECTS = {
    4: (dict(INIT=0x37C, INITFD=0x1C, CODE=0x7028, BUFFERS=0xC8, SSZ=0x11F6, XMSG=0x11C, XERR=0x2C7, OVA=0x33E, OVB=0x28D,
             OVC=0x310),
        "1A50 1A73 1A4E 1A77 1A9A 1A75 1A83 1AA4 1A7F 1A26 1A4D 1A57", "24F4",
        dict(INIT=0x7943, INITFD=0x7CBF, SSZ=0x6896, SVZ=0x7A8C, HEADER=0x7CF4, VECTORS=0x867C, CODE=0x87B9, EXTRA=0xF7E1,
             KEYWORDS=0xFADB, BUFFERS=0xFD6C, OVA=0x6558, OVE=0x6558, GSL=0x99F, CHRGET=0xE7)),
    5: (dict(INIT=0x379, INITFD=0x1F, CODE=0x74B1, BUFFERS=0xF0, SSZ=0x122B, XMSG=0x10B, XERR=0x2E5, OVA=0x33F, OVB=0x29A,
             OVC=0x305),
        "1A88 1AAB 1A86 1AAF 1AD2 1AAD 1ABB 1ADC 1AB7 1A5E 1A85 1A8F", "252C",
        dict(INIT=0x7492, INITFD=0x780B, SSZ=0x63B0, SVZ=0x75DB, HEADER=0x7843, VECTORS=0x81CB, CODE=0x8308, EXTRA=0xF7B9,
             KEYWORDS=0xFAB3, BUFFERS=0xFD44, OVA=0x6071, OVE=0x6071, GSL=0x99F, CHRGET=0xE7)),
}

PRIVATE = """
.segment Z, at=$10, init=res
.region w, at=$1000
.overlay m, in=w, public=(go, sc)
.segment M
go: jmp mm
K = mm + 1
.namespace sc, public=(in1)
in1: nop
in2: nop
.end
mm: jsr sc.in1
mn: nop
.in Z
v: .res 2
.end
.end
.asset "o", m.data
.segment CODE
"""


class Placement(unittest.TestCase):
    def test_no_address(self):
        """What says no place goes in the first free room from $0200 on, one
        after the other, and room last."""
        for text, want in (
            ("reset: nop", {0x200: "ea"}), (".segment CODE\n nop", {0x200: "ea"}),
            (" nop\n.segment B\n inx\n.segment V, init=res\nv: .res 2\n.segment C\n lda v", {0x200: "eae8ad0502"}),
            # A program at an address of its own keeps it, before or after.
            (".org $200\n nop\n.segment B\n inx", {0x200: "ea", 0x201: "e8"}), (" inx\n.org $200\n nop", {0x201: "e8", 0x200: "ea"}),
            (" inx\n inx\n.org $201\n nop", {0x202: "e8e8", 0x201: "ea"}), (" inx\n.org $201\n nop", {0x200: "e8", 0x201: "ea"}),
            (".segment B\n inx\n.region r, at=$200, size=$100", {0x300: "e8"}), (".xram\n .byte 1\n.end\n nop", {0x10000: "01", 0x200: "ea"}),
            # What is at the end of one of them moves with it.
            (".segment B\n inx\n.segment C\n iny\n.segment D, at=C.end\n nop", {0x200: "e8c8", 0x202: "ea"}),
            (".segment B\n inx\n.org (* + 255) & $FF00\n nop\n.segment C, at=l + 1\nm: iny\n.segment B\nl: dex", {0x200: "e8ca", 0x202: "c8", 0x300: "ea"}),
            # A region without an address goes there too, in the order of the lines.
            (".segment B\n inx\n.region r, holds=(D, E)\n.segment C\n nop\n.segment E\n .byte 5\n.segment D\n .byte 4", {0x200: "e80405ea"}),
            # The first room has to be large enough for all.
            (".segment B\n inx\n.segment T, align=16\n nop\n.org $208\n iny", {0x209: "e8", 0x210: "ea", 0x208: "c8"}),
            (".segment B\n inx\n.segment H, at=B.end, init=res\n .res 5\n.segment B\n inx", {0x200: "e8e8"}),
            # The order is that of the .segment lines. An .in before them does not count for it,
            # and the assembler's own segment comes after the program's.
            (".in L\n iny\n.end\n.segment B\n inx\n.segment L", {0x200: "e8c8"}),
            (".in RP6ASM\n iny\n.end\n.segment B\n inx", {0x200: "e8c8"}),
            (".in L\n iny\n.end\n.segment B\n inx\n.segment L\n.segment C\n nop", {0x200: "e8c8ea"}),
            (".region r, at=$400\n.in L\n iny\n.end\n.segment B, in=r\n inx\n.segment L, in=r", {0x400: "e8c8"}),
        ):
            with self.subTest(text):
                self.assertEqual(self.pieces(text), want)
        self.assertEqual(build(" nop\n.segment B\n inx\n.org $300\n iny").memory(), """RAM            data     res    left
$0000-$00FF                     256  (free)
$0100-$01FF                          (the stack)
$0200-$0200       1                  org_0200, rom
$0201-$0201       1                  B, rom
$0202-$02FF                     254  (free)
$0300-$0300       1                  org_0300, rom
$0301-$FEFF                   64511  (free)
""")

    def pieces(self, text):
        return {addr: data.hex() for addr, data in build(text).pieces}

    def test_segments(self):
        text = (".segment zp, at=$10\nv: .byte 3\n.segment MAIN, at=$0300\n lda v\n sta w\n"
                ".in zp\nw: .byte [0] * 2\n.end\n rts\n.segment zp\n .byte 4")
        self.assertEqual(self.pieces(text), {0x300: "a510851160", 0x10: "03000004"})
        # The place can come last.
        text = (".segment D, at=$8C\n.segment E, at=D.end\n .org $200\n.in D\n .byte 1\n.end\n.in D\n .byte 2, 3\n.end\n"
                ".in E\n .byte 4\n.end\n .byte D, E, size(E)\n")
        self.assertEqual(self.pieces(text), {0x200: "8c8f01", 0x8C: "010203", 0x8F: "04"})
        # catches: an .end of an .in inside another that goes back to the lines before both, or stays in the inner one.
        text = (".in A1\n .byte 1\n.in B1\n .byte 2\n.in A1\n .byte 3\n.end\n .byte 4\n.end\n .byte 5\n.end\n .byte 6\n"
                ".segment A1, at=$300\n.segment B1, at=$400")
        self.assertEqual(self.pieces(text), {0x200: "06", 0x300: "010305", 0x400: "0204"})

    # catches: a .region in an .xram that is one of RAM, or that takes room in the lines of the .xram; an
    # overlay in it whose bytes the ROM loads, or whose labels are addresses of RAM.
    def test_overlay_in_extended_ram(self):
        text = (".xram\n.segment XV, at=$1000, init=res\nfirst: .res 1\n.region room, at=$1010, {}\nafter: .res 1\n.end\n.overlay o, in=room\n.segment T\n .byte 1, 2\n"
                "hello: {}\n.end\n.asset \"o\", word(room), o.data, <after\n.segment CODE, at=$0200\nreset: lda #<o.hello\n ldy #>o.hello\n {}\n")
        program = build(text.format("max=$1100", ".byte 3", "rts"))
        self.assertEqual(program.pieces, [(0x200, bytes.fromhex("A912 A010 60"))])
        self.assertEqual(program.assets(), {"o": bytes.fromhex("1010 010203 01")})
        self.assertEqual(size_of(program, "room"), 3)
        self.assertIn("$1010-$1012                     237  room, a region\n$1010-$1012       3             237    o, an overlay", program.memory())
        for words, wanted in (
                (("size=2", ".byte 3", "rts"), "4:30: region 'room' is too large by 1 byte (largest overlay 'o'): 3 bytes, limit 2"),
                (("max=$1100", "nop", "rts"), "10:8: instruction in segment 'o.T', which is in extended RAM"),
                (("max=$1100", ".byte 3", "lda o.hello"), "16:6: 'o.hello' is in XRAM")):
            with self.subTest(words):
                found = errors(text.format(*words))
                self.assertEqual([f[: len(wanted)] for f in found], [wanted])

    def test_its_line_twice(self):
        text = ".segment A1, at=$0300, init=rom\nl1: nop\n .org $1000\n.segment {}\nl2: rts"
        for again in ("A1", "A1,at = $0300 , init = rom"):
            with self.subTest(again):
                self.assertEqual(self.pieces(text.format(again)), {0x300: "ea60"})
        self.assertEqual(errors(".region r, at=5, holds=(D, E)\n.region r,at=5,holds=(D, E)\n.segment D\n.segment E"), [])
        overlay = ".region w, at=$400\n.overlay o{}\n.segment O\n nop\n.end\n.overlay o{}\n iny\n.end\n.overlay o, public=(x1)\n.segment O\nx1: inx\n.end\n.asset \"o\", o.data"
        for first, again in (", in=w", ""), ("", ", in=w"), (", in=w", ", in=w"), (", in=w, align=2", ", align=2, in=w"):
            with self.subTest(again):
                self.assertEqual(build(overlay.format(first, again)).assets(), {"o": b"\xC8\xEA\xE8"})
        self.assertEqual(errors(overlay.format(", in=w", ", in=w, align=2")), ["6:1: overlay 'o' is already defined with other arguments on line 2"])
        # catches: the same words that mean something else, in the next turn of a loop or in another namespace.
        self.assertEqual(errors(".for i in range(2)\n.segment S, at=$300 + i\n.end"), ["2:1: segment 'S' is already defined with other arguments on line 2"])
        self.assertEqual(errors(".for i in range(2)\n.segment S, at=K\n.end\nK = $300"), [])
        self.assertEqual(errors(".namespace a1\n.segment S, at=K\nK = 5\n.end\n.namespace b1\n.segment S, at=K\nK = 6\n.end"),
                         ["6:1: segment 'S' is already defined with other arguments on line 2"])
        # catches: a name with a dot, a size() or a function that is not the same the second time.
        for line in (
            ".segment S, at=A1.end", ".segment S, at=$500 - size(A1)", ".segment S, at=f(l1)", ".region S, at=w.end, max=w.end + K", ".segment S, in=w, end=w.end", ".segment S, size=K",
        ):
            with self.subTest(line):
                self.assertEqual(errors("def f(v): return v + 256\n.segment A1, at=$300\nl1: nop\n.region w, at=$600, size=16\nK = 9\n" + f"{line}\n" * 2), [])
        self.assertEqual(errors(".region w, at=$400, size=9\n" + ".overlay o, in=w, end=w.end, loaded=o.flag, is=1\n .byte 1\n.end\n" * 2 + ".in o.S\nflag: .byte 1\n.end\n".replace(".in o.S\n", ".overlay o\n")
                                + ".asset \"o\", o.data"), [])
        self.assertEqual(errors(".segment A1, at=$300\n nop\n.segment A2, at=$400\n nop\n.for a1 in [A1, A2]\n.segment S, at=a1.end\n.end"),
                         ["6:1: segment 'S' is already defined with other arguments on line 6"])
        self.assertEqual(len(errors(".region r, at=5, holds=(D, E)\n.region r, at=5, holds=(E, D)\n.segment D\n.segment E")), 1)
        for again in ("A1, at=$0300", "A1, at=$0301, init=rom", "A1, at=768, init=rom", "A1, init=res", "A1, at=l1, init=rom"):
            with self.subTest(again):
                self.assertEqual(errors(text.format(again)), [
                    "4:1: segment 'A1' is already defined with other arguments on line 1"])
        self.assertEqual(errors(".region r, at=5\n.region r, at=5\n.region r, at=6"), ["3:1: region 'r' is already defined with other arguments on line 1"])

    def test_a_region_in_free_memory(self):
        """What is in it can have an align= or an address, and the free rooms can be two or more.
        catches: a region measured with its parts where they were for another room."""
        region = ".region level\n.overlay castle, in=level, align=4\nc: .byte 1, 2, 3\n.end\n.asset \"castle\", castle.data\n"
        for fixed in "", ".segment X1, at=$FFFE\n .byte 9\n", ".segment X1, at=$8000\n .byte 9\n.segment X2, at=$9000\n .byte 9\n":
            with self.subTest(fixed):
                program = build(".segment CODE\n nop\n" + region + fixed + ".segment LAST\n .word level, castle, level.end")
                self.assertEqual(dict(program.pieces)[0x200], bytes.fromhex("EA"))
                self.assertEqual(dict(program.pieces)[0x207], struct.pack("<3H", 0x201, 0x204, 0x207))
        # In the first room that is large enough with the gap.
        for at, want in (0x207, 0x201), (0x206, 0x208):
            self.assertEqual(build(f".segment CODE\n nop\n{region}.segment X1, at={at}\n .byte 9\n.segment X2, at=$8000\n .byte 9").value("level"), want)
        for fixed in "", ".segment X1, at=$8000\n .byte 1\n", ".segment X1, at=$1100\n .byte 1\n.segment X2, at=$8000\n .byte 1\n":
            with self.subTest(fixed):
                program = build(" nop\n.region r\n.segment S1, in=r\n .byte 1\n.segment S2, in=r, at=$1000\n .byte 2\n" + fixed)
                self.assertEqual((program.value("r"), program.value("r.end"), program.value("S1")), (0x201, 0x1001, 0x201))

    def test_a_part_with_an_end(self):
        """A region reaches as far as what is in it, with an at= or an end=, unless that is the end of the region."""
        for options, want in (
            (", end=$1030", (0x1000, 0x1030, 0x101C)), (", at=$101C", (0x1000, 0x1030, 0x101C)), (", end=LIMIT", (0x1000, 0x1030, 0x101C)),
            (", end=r.end", (0x1000, 0x1014, 0x1000)), (", end=LAST", (0x1000, 0x1014, 0x1000)),
        ):
            with self.subTest(options):
                program = build(f" nop\n.region r, at=$1000\n.segment S, in=r{options}\n .byte [1] * 20\nLIMIT = $1030\nLAST = r.end")
                self.assertEqual(tuple(program.value(name) for name in ("r", "r.end", "S")), want)

    def test_an_overlay_without_an_address(self):
        """It is where its bytes are, and with size= it has that size there. Its room can lie before them."""
        for options, want in ("", (0x4000, 0x4002, 2)), (", size=32", (0x4000, 0x4020, 32)):
            with self.subTest(options):
                text = f".overlay o{options}\n.segment S2, at=$3F00\n .res 2\n.segment S1, at=$4000\n .byte 1, 2\n.end\n.asset \"o\", o.data\n .word o, o.end, size(o)"
                program = build(text)
                self.assertEqual((code(text), program.assets()["o"]), (struct.pack("<3H", *want), b"\1\2"))
                self.assertIn(f"$4000-${want[1] - 1:04X}       2       2{'30' if options else '':>8}  o, an overlay", program.memory())
                self.assertIn("$0206-$3EFF                   15610  (free)\n$4000", program.memory())
        # min= and max= are for all of it.
        self.assertEqual(errors(".overlay o, max=$4100\n.segment S1, at=$4000\n .byte 1\n.segment S2, at=$4200\n .res 2\n.end\n.asset \"o\", o.data"),
                         ["1:17: overlay 'o' is too large by 258 bytes (S1 1, S2 2): ends at $4201, limit $40FF"])

    def test_what_is_left(self):
        """How many bytes still fit, also with a gap that an align= makes.
        catches: a number below 0 for what fits."""
        text = " nop\n.segment S1, end=$380, size=32, align=$100\n .byte 1\n.region r, at=$4010, size=$200\n.region level, in=r\n.overlay castle, in=level, align=$100\n.byte [1] * {}\n.end\n.asset \"c\", castle.data"
        for count, left in (200, 72), (3, 269):
            with self.subTest(count):
                table = build(text.format(count)).memory()
                self.assertRegex(table, r"\$0300-\$031F +1 +31  S1, rom")
                self.assertRegex(table, rf"\n\$4010-\$420F +{left}  r, a region\n.* +{left}      castle, an overlay".replace("\\n.*", "\\n.*\\n.*"))
                self.assertEqual(errors(text.format(count + left)), [])
                self.assertEqual(len(errors(text.format(count + left + 1))), 1)

    def test_sizes_of_each_other(self):
        for text, *want in (
            (".region r, at=$300, size=size(t)\n.region t, at=$400, size=size(r)", "1:1: size of region 'r' depends on itself through 't'"),
            (".region r, at=$300, size=size(r) + 1", "1:1: size of region 'r' depends on itself"), (".segment S, at=$300, size=size(S)\n nop", "1:1: size of segment 'S' depends on itself"),
            (".region r, at=$300, size=size(t)\n.region t, at=$400\n.segment S, in=t, size=size(r)", "1:1: size of region 'r' depends on itself through 't'"),
            (".segment S, at=$300, end=$300 + size(S)\n nop", "1:1: size of segment 'S' depends on itself"), (".region r, at=$300, size=N\nN = size(r)", "1:1: size of region 'r' depends on itself through 'N'"),
            (".region r, at=$300, size=size(t)\n.region t, at=$400, size=8",), (".segment S, at=$1000 - size(S)\n nop",),
        ):
            with self.subTest(text):
                self.assertEqual(errors(text), want)

    def test_one_after_the_other(self):
        text = (".segment A1, at=$0300\n nop\n.segment B, at=A1.end, init=res\nb: .res 5\n.segment D, at=r.end\n .byte 1\n"
                ".region r, at=B.end\n.overlay e, in=r\n.segment E\n .byte [0] * 7\n.end\n.overlay f, in=r\n.segment F\n .byte [0] * 3\n.end\n"
                ".asset \"e\", e.data, f.data\n.segment A1\n lda b\n")
        self.assertEqual(self.pieces(text), {0x300: "eaad0403", 0x310: "01"})

    def test_org(self):
        """.org begins a segment with no name, which moves no other."""
        text = " .org $10\np1: .org * + 2\np2: .byte [0] * 1\n.segment A1, at=$0300\n nop\n .org $C000\n jmp p2\n.segment A1\n rts\n .org (* + 255) & $FF00\n .byte 7"
        p = build(text)
        self.assertEqual(dict(p.pieces), {0x12: b"\0", 0x300: b"\xEA\x60", 0xC000: b"\x4C\x12\0", 0x400: b"\7"})
        star = build(text.replace(".org", "* ="))  # as other assemblers write it, in an .xram too
        self.assertEqual((star.pieces, star.memory()), (p.pieces, p.memory()))
        xram = ".xram\n .org $8000\nv1: .byte 1\n.end\n nop"
        self.assertEqual(build(xram.replace(".org", "* =")).memory(), build(xram).memory())
        self.assertEqual([(s.name, s.addr, s.size) for s in Elf(p.elf()).sections if s.name[:4] == "org_"], [
            ("org_0012", 0x12, 1), ("org_C000", 0xC000, 3), ("org_0400", 0x400, 1)])
        self.assertIn("$C000-$C002       3                  org_C000, rom\n", p.memory())
        self.assertEqual(errors(".segment A1, at=9\n .org $300\nl: nop\n .org $400\nl: nop"), [
            "5:1: symbol 'l' is already defined on line 3"])
        many = " .org 0\n" + "".join(f"v{i}: .org * + 1\n" for i in range(200)) + " .org $200\n lda v199"
        self.assertEqual(runs(many), (1, b"\xA5\xC7"))

    def test_a_region(self):
        """Segments one after the other. Either end can say which. A holds= gives the order, and without one what only reserves room is last."""
        lines = ".segment B{}\n .byte 2\n.segment A1{}\n .byte 1\n.segment V, init=res{}\n .res 3\n.segment C{}\n .byte 3\n .byte size(w), V"
        for region, holder, want in (
            (", holds=(A1, V, B, C)", "", "01 000000 02 03 0811"), (", holds=(A1, V, B, C)", ", in=w", "01 000000 02 03 0811"),
            ("", ", in=w", "0201 03 0815 000000"),
        ):
            with self.subTest(region + holder):
                p = build(f".region w, at=$10{region}\n" + lines.format(*[holder] * 4))
                self.assertEqual((p.value("w"), p.value("w.end"), size_of(p, "w")), (0x10, 0x18, 8))
                memory = bytearray(8)
                for addr, data in p.pieces:
                    memory[addr - 0x10:addr - 0x10 + len(data)] = data
                self.assertEqual(memory.hex(), want.replace(" ", ""))
                self.assertEqual(len(p.pieces), 2 if region else 1)  # what is room is not loaded
        p = build(".region w, end=$4000, size=$100, holds=A1\n.segment A1\n nop\n.segment B, at=w.end\n nop")
        self.assertEqual(p.pieces, [(0x3F00, b"\xEA"), (0x4000, b"\xEA")])
        self.assertEqual(errors(".region w, at=5, holds=(cave, cage)\n.overlay cage\n.segment C\n.end"), ["1:25: segment, region or overlay 'cave' is not defined"])

    def test_overlays(self):
        """An overlay is the segments of its block, in a region by the overlay's line or by the region's holds=. Code
        for it can be in the block, in a block of the same name further down, or in an .in from outside."""
        text = (".region level, at=$4000, max=$6000{}\n.overlay castle{}\n.segment CASTLE\n.segment CVARS, init=res\nplan: .res 10\n{}.end\n"
                ".overlay cave{}\n.segment CAVE\n nop\n.end\n{} .org $200\nreset: jsr castle.castle_run\n.word cave, size(level)\n"
                '.asset "all", castle.data, cave.data\n')
        run = "castle_run: sta plan\n rts\n"
        for words in (
            ("", ", in=level", ".segment CASTLE\n" + run, ", in=level", ""),
            (", holds=(castle, cave)", "", "", "", ".overlay castle\n.segment CASTLE\n" + run + ".end\n"),
            ("", ", in=level", ".in CASTLE\n" + run + ".end\n", ", in=level", ""),
        ):
            with self.subTest(words):
                p = build(text.format(*words))
                self.assertEqual(p.rom().data.keys(), {*range(0x200, 0x207), 0xFFFC, 0xFFFD})
                self.assertEqual(p.pieces, [(0x200, bytes.fromhex("200040 0040 0E00"))])
                self.assertEqual(p.assets()["all"].hex(), "8d044060ea")  # nothing of what is room
        self.assertEqual((size_of(p, "castle"), p.value("castle.end"), p.value("castle.CVARS")), (14, 0x400E, 0x4004))
        self.assertEqual((p.bytes("castle"), p.bytes("castle.CASTLE"), p.bytes("castle.CVARS")), (bytes.fromhex("8D044060"), bytes.fromhex("8D044060"), b""))
        with self.assertRaisesRegex(rp6asm.AsmError, "region 'level' has no bytes of its own: they are in overlay 'castle'"):
            p.bytes("level")

    def test_data_and_res(self):
        """The two parts of the size of an overlay: what .byte and .asset give, and the rest."""
        text = (".struct ball\nx1: .res 1\ny1: .res 2\n.end\n.word len(o.data), o.res, size(o), O_DATA\nO_DATA = len(o.data)\n.region r, at=$1001{size}\n.overlay o, in=r{size}\n"
                ".segment C1\n nop\n{c1}.segment C2\n .byte 7\n{c2}.segment V1, init=res\nv1: .res 3\n .align 8\n.segment V2, init=res\nv2: .res ball * 2\n .align 16\n"
                ".end\n.segment COPY, at=$3000\n.byte o.data\n.asset \"o\", o.data")
        for c1, c2, size, data, room, v1 in (
            ("", "", "", 2, 13, 0x1003), ("", " .align 4\n", "", 3, 12, 0x1004), (" .align 8\n", " .align 8\n", ", size=$50", 15, 16, 0x1010),
        ):
            with self.subTest((c1, c2)):
                p = build(text.format(c1=c1, c2=c2, size=size))
                self.assertEqual((len(p.value("o.data")), p.value("o.res"), size_of(p, "o"), p.value("o.v1")), (data, room, 0x50 if size else data + room, v1))
                self.assertEqual(p.value("o.v2.y1"), p.value("o.v2") + 1)
                self.assertEqual(p.assets()["o"], p.bytes("o"))
                self.assertEqual(dict(p.pieces), {
                    0x200: b"".join(n.to_bytes(2, "little") for n in (data, room, 0x50 if size else data + room, data)), 0x3000: p.assets()["o"]})
                self.assertEqual(len(p.assets()["o"]), data)
                self.assertEqual([(s.kind, s.value) for s in lines(p) if s.name in ("o.data", "o.res")], [("define", room)])
        # An overlay can have none of one of them.
        p = build(".region r, at=9\n.overlay o, in=r\n.segment V, init=res\n .res 5\n.end\n .org $200\n.byte len(o.data), o.res, o.data")
        self.assertEqual(p.pieces, [(0x200, b"\0\5")])

    def test_a_res_segment(self):
        """It holds room, labels, .align and constants, and in a region it is a hole anywhere."""
        text = (".region r, at=$300, holds=(V, C, W, D)\n.segment V, init=res\nv: .res 2\nn = 5\n .align 4\n.assert v == $300\nw: .res n - 4\n"
                ".segment C\n .byte 1, 2\n.segment W, init=res\n .res 0\nx1: .res 3\n.segment D\n .byte <w, <x1")
        self.assertEqual(self.pieces(text), {0x305: "0102", 0x30A: "0407"})

    def test_bytes_of_a_segment(self):
        """They can go in any data, also in what comes first or is copied itself."""
        text = (".byte outer.data, size(outer.c)\n.region w, at=$1000\n.overlay outer, in=w\n.segment O\nc: .byte [inner.data, 5], T.data\nd:\n.end\n"
                ".overlay inner, in=w\n.segment I\nb: .byte 1, <b, >b, size(b)\ne:\n.end\n.segment T, at=$3000\n .byte 7\n")
        self.assertEqual(self.pieces(text), {0x200: "0100100405" "07" "06", 0x3000: "07"})
        # The size of a copy moves what follows, and that can change what is copied.
        text = (".segment S, at=$F0, max=$200\n.byte o.data\nv: .byte 1\n.region w, at=$1000\n.overlay o, in=w\n.segment O\n lda v\n .byte [0] * 14\n.end\n")
        self.assertEqual(self.pieces(text), {0xF0: "ad0101" + "00" * 14 + "01"})
        for text, want in (
            (".segment A1, at=9\n nop\n .byte A1.data", "3:8: segment 'A1' contains its own bytes"),
            (".region w, at=9\n.overlay o, in=w\n.segment A1\n .byte o.data\n.end", "4:8: overlay 'o' contains its own bytes"),
            (".segment A1, at=9\n.byte B.data\n.segment B, at=$300\n.byte A1.data", "4:7: segment 'A1' contains its own bytes through 'B'"),
        ):
            with self.subTest(text):
                self.assertIn(want, "\n".join(errors(text)))
                self.assertEqual(len(errors(text)), 1)

    def test_an_include_gives_the_segment_back(self):
        with tempfile.TemporaryDirectory() as folder:
            with open(os.path.join(folder, "a.asm"), "w") as f:
                f.write(".segment Z, at=$10\nz: .byte 1\n .org $3000\n .byte 2\n")
            p = rp6asm.Program(folder)
            p.source(' nop\n.include "a.asm"\n lda z', "t.asm")
            self.assertEqual(dict(p.build().pieces), {0x200: b"\xEA\xA5\x10", 0x10: b"\1", 0x3000: b"\2"})

    def test_xram(self):
        """The lines in no segment are one space, which goes on in each .xram. An .align
        fills as in RAM."""
        text = (".xram\na1: .byte 1, 2, 3\n .align 4\nb1: .byte [0] * 2\nc1: .word b1, d1, *\n.end\n .org $300\n.byte >d1, c1 - a1\n"
                ".xram\n .align 4\n .org $1000\nd1: .byte [7] * 2\n.end\n.byte 9\n.xram\n .byte 5\n.end\n.if d1 > b1\n nop\n.end")
        p = build(text)
        self.assertEqual(p.pieces, [
            (0x10000, b"\1\2\3\0\0\0\4\0\0\x10\x06\0\5"), (0x300, b"\x10\6\x09\xEA"), (0x11000, b"\7\7")])
        self.assertEqual([s.name for s in lines(p)], ["a1", "b1", "c1", "d1"])
        # The names around it go on, as in an .in, and a .struct gives its fields.
        text = (".struct ball\np: .res 2\nq: .res 1\n.end\n.macro pic n\n lda #data\n.xram\ndata: .byte n\n.end\n.end\nf:\n@l: pic 5\n pic 6\n"
                ".xram\n.segment BALLS\nballs: .res ball * 3\nv: .res ball\n.end\n bra @l\n lda #v.q\n")
        p = build(text)
        self.assertEqual({addr: data.hex() for addr, data in p.pieces}, {0x200: "a900a90180faa90d", 0x10000: "0506"})
        self.assertIn(("v", "address", 11, 3, None, None, "xram"), [s[:7] for s in lines(p)])

        # An .org in it counts up to the .end.
        text = (".xram\n .byte 1\n.in D\n.xram\n .org $100\n .byte 2\n.end\n.end\n .byte 3\n.end\n.segment D, at=$300")
        self.assertEqual(self.pieces(text), {0x10000: "0103", 0x10100: "02"})

    def test_xram_that_nothing_uses(self):
        block = ".optional\n.xram\nl: .byte 1\n .org $100\nm: .byte 2\n.end\n.end\n.xram\nn: .byte 3\n.end\n .org $300\n.byte <n{}"
        self.assertEqual(self.pieces(block.format("")), {0x10000: "03", 0x300: "00"})
        self.assertEqual(self.pieces(block.format(", <l")), {0x10000: "0103", 0x10100: "02", 0x300: "0100"})

    def test_align(self):
        self.assertEqual(self.pieces(" .org $301\n nop\n.align 4\na1: nop\n.align n\n nop\nn = 3"), {0x301: "ea0000ea00ea"})
        self.assertEqual(self.pieces(".segment A1, end=$1000\n .byte 1, 2, 3\n .align 4\n .byte 4, 5, 6, 7"), {0xFF8: "0102030004050607"})
        # One after another costs no more passes over the program, also when a source says it in its own words.
        for init, *others in ("rom", ".byte [0] * (-* % 2)", "uint8 [0] * (-* % 2)"), ("res", ".res -* % 2"):
            for line in ".align 2", *others:
                with self.subTest(init=init, line=line):
                    what = ".res 1" if init == "res" else ".byte 1"
                    many = f".segment S, at=$1000, init={init}\n" + "".join(f"l{i}: {what}\n {line}\n" for i in range(300)) + ".segment C, at=$300\n.word l299"
                    with unittest.mock.patch.object(rp6asm.Program, "_place", autospec=True, side_effect=rp6asm.Program._place) as place:
                        self.assertEqual(build(many).value("l299"), 0x1000 + 598)
                    self.assertLess(place.call_count, 9)
        text = ".segment C, at=$1003\n" + "".join(f"l{i}: jne l{min(i + i % 13, 99)}\n .byte [7] * {i % 5 + 1}\n {{0}}\n" for i in range(100))
        self.assertEqual(code(text.replace("{0}", ".byte [0] * (-* % 16)")), code(text.replace("{0}", ".align 16")))

    def test_an_address_in_xram(self):
        def found(line):
            return errors(f".xram\nl1: .byte [0] * 4\nl2:\n .org $2000\nl3: .byte 1\n.end\nk = l1 + 1\nr1: nop\n {line}\n")
        for line, name, col in (("lda l1", "l1", 6), ("sta l1+1,x", "l1", 6), ("jsr l2", "l2", 6), ("lda k", "k", 6), ("lda (l1),y", "l1", 7),
                                ("jeq l1", "l1", 6), ("bne l1", "l1", 6), ("jmp (l1)", "l1", 7), ("inc l3", "l3", 6), ("bbr0 l1, r1", "l1", 7)):
            with self.subTest(line):
                self.assertEqual(found(line), [f"9:{col}: '{name}' is in XRAM"])
        for line in ("lda #<l1", "lda unsafe(l1)", "jsr unsafe(l1)", "lda r1 + l2 - l1", "lda r1 + l3 - l1", ".word l1", "ldx #size(l1)", "ldx #size(l2)"):
            with self.subTest(line):
                self.assertEqual(found(line), [])
        place = "'l1' is in XRAM"
        self.assertEqual(found(".org l1"), ["9:7: " + place])
        self.assertEqual(found(".segment D, at=$300, max=l1\n nop"), ["9:27: " + place])
        for line in (".org unsafe(l1)", ".segment D, at=$300 + l2 - l1\n nop", ".xram\n .org l1 + $100\n .byte 1\n.end"):
            with self.subTest(line):
                self.assertEqual(found(line), [])

    def test_a_segment_for_a_moment(self):
        # The labels around it go on: the @names, and the ones with no name.
        text = ("f: ldx #1\n@l: lda @m,x\n bne :+\n.in D\n@m: .byte 5\ng: rts\n: nop\n.end\n bne @l\n: rts\n"
                ".segment D, at=$1000")
        self.assertEqual(self.pieces(text), {0x200: "a201bd0010d002d0f960", 0x1000: "0560ea"})
        # tty_fd: the operand is the variable, and one routine sets all of them.
        text = (".macro fd op\n {op} v: #0\n.in SET\n sta v\n.end\n.end\n"
                " fd lda\n fd cpy\n.segment SET, at=$1000\n.segment SET_END, at=SET.end\n rts")
        self.assertEqual(self.pieces(text), {0x200: "a900c000", 0x1000: "8d01028d0302", 0x1006: "60"})

    def test_the_layout_of_basic(self):
        for dialect, (sizes, modes, ovb, starts) in DIALECTS.items():
            tables = {4: (0xC51C, 0xC7E3), 5: (0xC50B, 0xC7F0)}[dialect]
            sizes = {**SIZES, **sizes, **{"GS" + c: int(s, 16) for c, s in zip("ABCDEFGHIJKL", modes.split())}}
            with unittest.mock.patch.object(rp6asm.Program, "_begin", autospec=True, side_effect=rp6asm.Program._begin) as begin:
                p = build(BASIC, SIZES=list(sizes.items()), where=where)
            self.assertEqual(begin.call_count, 1)
            self.assertEqual({n: p.value(where(n)) for n in starts}, starts)
            self.assertEqual({n: size_of(p, where(n)) for n in sizes}, sizes)
            self.assertEqual(p.value("ovwin.end"), p.value("SOUND"))
            self.assertEqual(p.value("STARTUP.chrget_copy"), p.value("IMAGE") - 0x19)
            self.assertEqual((p.value("xerr"), p.value("fpx")), tables)
            self.assertEqual(p.value("oE_copy") - p.value("oA_copy"), sum(sizes["OV" + c] for c in "ABCD"))
            files = {name: len(data) for name, data in p.assets().items()}
            self.assertEqual(files["image"], size_of(p, "STARTUP") + size_of(p, "IMAGE") - sizes["BUFFERS"])
            self.assertEqual((files["sound"], files["modeB"]), (sizes["SSZ"], sizes["GSB"]))
            self.assertEqual(p.assets()["tables"][:2], b"\0\xC4")
            self.assertEqual(files["tables"], 2 + sum(sizes[n] for n in ("XMSG", "XERR", "FPX", *("OV" + c for c in "ABCDE"))))
            self.assertEqual(p.pieces, [])  # nothing is loaded at the start

    def test_banks(self):
        text = """
.region bank, at=$8000, size=$2000
.overlay art, in=bank, public=(draw)
.segment ART
 .byte [0] * 300
draw: bra *
.end
.overlay music, in=bank, public=(play)
.segment MUSIC
play: jmp play
.end
.xram
art_copy: .byte art.data
music_copy: .byte music.data
.end
.macro farcall copy, routine
 lda #<copy
 ldx #>copy
 jsr load
 jsr routine
.end
.org $0200
reset: farcall art_copy, art.draw
 farcall music_copy, music.play
load: rts
"""
        p = build(text)
        self.assertEqual(p.bytes("music").hex(), "4c0080")
        rom = p.rom().data
        self.assertEqual(bytes(rom[i] for i in range(0x200, 0x215)).hex(), "a900a200201402202c81" "a92ea201201402200080" "60")
        self.assertEqual(bytes(rom[0x1012C + i] for i in range(5)).hex(), "80fe4c0080")
        self.assertEqual(size_of(p, "bank"), 0x2000)
        self.assertNotIn(0x8000, rom)

    def test_one_run_with_segments(self):
        text = ".region a1, end=$1000, holds=(A1)\n.region b1, end=a1, holds=(B)\n.segment A1\n.segment B\n .org $200\n lda b1\n"
        text += ".in A1\nl1: jeq l2\n .byte [0] * 100\n.end\n.in B\n lda size(b1)\n lda size(a1)\nl2: jmp l1\n.end"
        with unittest.mock.patch.object(rp6asm.Program, "_begin", autospec=True, side_effect=rp6asm.Program._begin) as begin:
            p = build(text)
        self.assertEqual(begin.call_count, 1)
        self.assertEqual((p.value("a1"), p.value("b1")), (0x1000 - 102, 0x1000 - 102 - 7))
        self.assertEqual(self.pieces(".if size(z1) > 1\n nop\n.end\n.segment z1, at=$10\n .byte [0] * 2")[0x200], "ea")

    def test_private_names(self):
        """public= lists the names of an overlay that the rest can use, as of a namespace."""
        for line, *want in (
            ("jmp m.go",), ("jmp m.sc.in1",), ("jmp unsafe(m.mm)",), ("lda #size(unsafe(m.mm))",), (".word m, m.end, m.M, size(m.M), size(m)",),
            ("jmp m.mm", "jmp m.|symbol 'mm' is private to 'm'"), ("jmp m.sc.in2", "jmp m.sc.in2|symbol 'in2' is private to 'm.sc'"), ("lda m.v", "lda m.|symbol 'v' is private to 'm'"),
            ("lda #m.K", "lda #m.|symbol 'K' is private to 'm'"), ("ldx #size(m.mm)", "ldx #size(m.|symbol 'mm' is private to 'm'"),
            (".word m.mm - m.go", ".word m.|symbol 'mm' is private to 'm'"), ("nop\nfoo = m.mm\n jmp foo", "symbol 'mm' is private to 'm'"),
            ('nop\n.asset "a", word(m.mm)', "symbol 'mm' is private to 'm'"), ("jmp m.no", "overlay 'm' has no attribute 'no'"),
            # Its own lines, wherever they are, can use all of them, and what others put there is not its own.
            ("nop\n.overlay m\n.segment M\n jmp mm\n.end",), ("jmp more\n.in m.M\nmore: nop\n.end",),
            # A later part adds to the list.
            ("jmp m.mn\n.overlay m, public=(mn)\n.end\n jmp m.go",),
            ("nop\n.namespace q\np: nop\n.end\n jmp q.p\n.namespace q, public=()\n.end", "symbol 'p' is private to 'q'"),
            ("nop\n.overlay m, public=(zz)\n.end", "symbol 'zz' is not defined in overlay 'm'"),
            # A macro means what its names mean where it is written.
            ("nop\n.macro j\n jmp m.mm\n.end\n.overlay m\n.segment M\n j\n.end", "symbol 'mm' is private to 'm'"),
        ):
            with self.subTest(line):
                found = errors(PRIVATE + " " + line)
                self.assertEqual([e.split(": ", 1)[1] for e in found], [w.split("|")[-1] for w in want])
                for e, w in zip(found, want):
                    if "|" in w:
                        self.assertTrue(e.startswith(f"20:{2 + w.index('m.')}: "), e)
        self.assertEqual(errors(".segment S, at=5, public=(p)\np: nop"), ["1:19: .segment got an unexpected keyword argument 'public': it takes at=, end=, min=, max=, size=, align=, in=, init="])

    def test_a_chain_of_places(self):
        """Each begins at a label in the one before. No jump is long that need not be."""
        text = " nop\n" + "".join(f".segment r{i}, end={f'l{i - 1}' if i else '$F000'}\nl{i}: nop\n jeq l{i * 7 % 20}\n rts\n"
                                for i in range(20))
        self.assertEqual({len(data) for _, data in build(text).pieces}, {1, 4})

    def test_messages(self):
        for text, *wanted in (
            (".segment v, at=$1000",),
            (".segment v, at=0\n .byte [0] * 300", "1:1: segment 'v' is too large by 44 bytes: ends at $012B, limit $00FF"),
            (".segment v, at=0, max=$180\n .byte [0] * 300",), (".segment v, at=0, size=300\n .byte [0] * 300",),
            (" .org 0\n .byte [0] * 300", "1:2: segment 'org_0000' is too large by 44 bytes: ends at $012B, limit $00FF"),
            (".segment v, at=$FF00\n nop", "2:2: cannot load at $FF00: the registers are at $FF00 to $FFF9"),
            (" .org $FEFF\n nop\nl1: nop", "1:2: segment 'org_FEFF' is too large by 1 byte: ends at $FF00, limit $FEFF"),
            (".segment v, at=$FFE0, init=res\n .res 3",),
            # The advice is only for a segment or a region that can follow the ones before it.
            ("l1: nop\n.overlay o\n.segment S, at=l1 + 1\n .byte 1\n.end\n.asset \"o\", o.data\n.segment T\n nop", "3:1: segment 'o.S' overlaps 'T' by 1 byte at $0201: what has no address goes on there"),
            (".segment CODE\n nop\n .org CODE.end - 1\n .byte 1", "3:2: segment 'org_0200' overlaps 'CODE' by 1 byte at $0200: what has no address goes on there"),
            (".segment v, at=-5, min=0\n nop", "1:16: address must be in range(0, 65536), not -5"),
            # Lines before any .segment have no name in a message.
            (".region r, at=$300\n.overlay o, in=r\n .byte 1\n.xram\n .byte 5\n.end\n.end\n.asset \"a\", o.data", "5:2: segment without a name cannot be in overlay 'o', which is in RAM"),
            (".overlay o, at=$4000\nrun: stz doors\ndoors: .res uint8\n.end\n.asset \"c\", o.data",),
            (".segment v, at=$10000\n nop", "1:16: address must be in range(0, 65536), not 65536"),
            # Every address fits a place that a label inside it gives.
            (".segment v, at=s1\ns1: rts", "1:16: address of segment 'v' depends on itself through 's1'"),
            (".segment v, end=s1\n nop\ns1:\n.segment w, at=v.end\n nop", "1:17: address of segment 'v' depends on itself through 's1'"),
            (".segment w, at=s1 + 9\n nop\n.region r, at=(s1 + 255) & $FF00, holds=v\n.segment v\ns1: rts",
             "3:15: address of region 'r' depends on itself through 's1'"),
            ("k = s1\n .org k\ns1: jmp s1", "2:7: address of segment 'org_0000' depends on itself through 's1'"),
            (".xram\n .org s1\ns1: .byte 1\n.end", "2:7: address of segment 'org_0000' depends on itself through 's1'"),
            (".segment v, at=s2\ns1: nop\n.segment w, at=s1 + $100\ns2: nop\n .byte [0] * 9", "1:1: address of segment 'v' never settles: it depends on itself", "3:1: address of segment 'w' never settles: it depends on itself"),
            (".segment v, at=$300 + s2 - s1, max=s1 + 9\ns1: nop\ns2: nop",),
            (".segment v, at=$200\n nop\n .byte [0] * 1\n.byte o.data\n.region w, at=v.end\n.overlay o, in=w\n.segment O\n .byte 1\n .align 4\n .byte 2\n.end",
             "4:7: size of overlay 'o' never settles: this copy moves it"),
            (".segment v, at=$200\n nop\n .byte [0] * 1\n.byte o.data\n.region w, at=v.end\n.overlay o, in=w\n.segment O\n .byte 1, [0] * (-* % 4)\n .byte 2\n.end",
             "4:7: size of overlay 'o' never settles: this copy moves it"),
            (".region zp, at=0, holds=ZEROPAGE\n.segment ZEROPAGE\n.segment B, init=rom\n .res 1",),
            (" .org $10000\n nop", "1:2: address must be in range(0, 65536), not 65536"),
            (".region w, at=9\n.segment v, in=w, at=5\n nop", "2:22: segment 'v' is not inside region 'w', $0009 to $0009"),
            (".xram\n nop\n rts\n .byte 1\n.end", "2:2: instruction in segment without a name, which is in extended RAM"),
            (".segment v, at=9, init=res\n .align 4\nl: .res 5\n .align 4\n .byte 1\n nop", "5:2: value in res segment 'v'", "6:2: instruction in res segment 'v'"),
            (".xram\n .res 4, 5\n.end", "2:10: .res takes 1 argument but 2 were given"),
            (".struct b\nx1: .res 2\n.end\n.xram\n .res b, 5\n.end", "5:10: .res takes 1 argument but 2 were given"),
            (".xram 5\n.end", "1:7: invalid syntax: '5'"),
            (".xram\n.segment v\n nop\n.end", "3:2: instruction in segment 'v', which is in extended RAM"),
            (".xram\nq1: .byte [0] * 40\n .org $20\n .byte [0] * 10\n.end",
             ),
            (".xram\n .org 0\n .byte [0] * 40\n .org $20\n .byte [0] * 10\n.end",
             "4:2: segment 'org_0020' overlaps 'org_0000' by 8 bytes at $0020"),
            (".xram\n .org $FFF0\n .byte [0] * 10\n .byte [0] * 20\n .byte 1\n.end", "4:2: segment 'org_FFF0' is too large by 15 bytes: ends at $1000E, limit $FFFF"),
            (".align 0", "1:8: alignment must be in range(1, 65537), not 0"), (".align 3, 4", "1:11: .align takes 1 argument but 2 were given"),
            (".segment v, end=$1000\n .byte 1\n .align 4\n .byte 1",
             "3:9: size never settles: it depends on its address, and its address on its size, because segment 'v' is placed by its end"),
            (".region w, at=9, size=-5", "1:23: negative size -5"),
            (".segment v, at=9\ngo: nop\n .org $300\n jsr v.go\n .byte v.load\n .byte f'{v.name}'",
             "4:6: segment 'v' has no attribute 'go'",
             "5:8: segment 'v' has no attribute 'load'", "6:8: segment 'v' has no attribute 'name'"),
            (".segment v, at=9\ngo: nop\n .org $300\ngo: nop",
             "4:1: symbol 'go' is already defined on line 2"),
            (".region z1, at=$F0, max=$100, holds=(D, E)\n.segment D\n .byte [0] * 20\n.segment E\n .byte 5\n",
             "1:25: region 'z1' is too large by 5 bytes (D 20, E 1): ends at $0104, limit $00FF"),
            (".region z1, at=$F0, size=20, holds=(D, E)\n.segment D\n .byte [0] * 20\n.segment E\n .byte 5\n",
             "1:26: region 'z1' is too large by 1 byte (D 20, E 1): 21 bytes, limit 20"),
            (".region v, at=9, holds=(D)\n.segment D, size=4\n .byte [0] * 5", "2:18: segment 'D' is too large by 1 byte: 5 bytes, limit 4"),
            (".segment v, at=9, size=4\n .byte [0] * 5", "1:24: segment 'v' is too large by 1 byte: 5 bytes, limit 4"),
            (".segment v, end=$300, min=$2FF\n .byte [0] * 5",
             "1:27: segment 'v' is too large by 4 bytes: starts at $02FB, limit $02FF"),
            (".segment v, end=3\n .byte [0] * 5", "1:1: segment 'v' is too large by 2 bytes: starts at -2, limit $0000"),
            (".region w, at=9, size=4\n.overlay v, in=w\n.segment V\n .byte [0] * 5\n.end\n.asset \"v\", v.data",
             "1:23: region 'w' is too large by 1 byte (largest overlay 'v'): 5 bytes, limit 4"),
            (".segment v\n .byte [0] * $FD01", "1:1: program is too large by 1 byte: 64769 bytes, limit 64768"),
            (".segment v\n .byte [0] * 60000\n.segment w\n .byte [0] * 5000\n.segment x1, at=$300\n nop",
             "3:1: segments without an address are too large by 489 bytes (v 60000, w 5000): 65000 bytes, limit 64511"),
            (".region v, at=5, holds=(CDOE)\n.segment CODE, at=9", "1:25: segment, region or overlay 'CDOE' is not defined"),
            (".region v, at=5, holds=(A1)\n.region w, at=9, holds=(A1)\n.in A1\n nop\n.end", "2:25: segment 'A1' is already in region 'v'"),
            (".region v, at=5, holds=(A1)\n.segment A1, at=9\n nop",
             ),
            (".region v, at=5, holds=(A1)\n.region w, at=9\n.segment A1, in=w\n nop",
             "3:17: segment 'A1' is already in region 'v' by the 'holds=' on line 1"),
            (".region v, at=5, holds=(A1)\n.segment A1\n nop\n.segment B, in=v\n nop",
             "4:16: segment 'B' is not in the 'holds=' of region 'v' on line 1"),
            (".region v, at=5, holds=(A1, store(B))", "1:24: invalid syntax: '(A1, store(B))'"),
            (".region v, at=5, holds=(A1, A1)\n.segment A1", "1:29: duplicate 'A1' in 'holds='"),
            (".segment v, at=5, holds=(A1)", "1:19: .segment got an unexpected keyword argument 'holds': it takes at=, end=, min=, max=, size=, align=, in=, init="),
            (".overlay o", "1:1: '.overlay' was never closed"),
            (".overlay o\n.segment O\n nop\n.end", "2:1: segment 'o.O' has no address in overlay 'o'"),
            (".region w, at=5\n.overlay o, in=w\n.end\n nop", ),
            (".overlay o, at=5\n.segment O, at=9\n nop\n.end", "1:1: overlay 'o' has bytes that are kept nowhere"),
            # catches: an overlay on one line with a holds=, or a segment that names its overlay with in=, taken for a place.
            (".region w, at=5\n.overlay o, in=w, holds=O\n.segment O\n nop", "2:19: .overlay got an unexpected keyword argument 'holds': it takes at=, end=, min=, max=, size=, align=, in=, init=, public=, loaded=, is="),
            (".region w, at=5\n.overlay o, in=w\n.segment P\n.end\n.segment O, in=o\n nop", "5:16: overlay 'o' is not a region"),
            # catches: lines of a free overlay before a .segment put somewhere.
            (".segment C, at=5\n.region w, at=9\n.overlay o, in=w\n nop\nl:\nK = 1\n.segment O\n nop\n.end\n.asset \"o\", o.data",
             ),
            (".overlay o\nK = 1\nl: nop\n nop\n.segment O, at=9\n nop\n.end\n.asset \"o\", o.data", "3:1: segment without a name has no address in overlay 'o'"),
            (".segment C, at=5\n.region w, at=9\n.overlay o, in=w\n.segment O\n nop\n.segment C\n nop\n.end\n.asset \"o\", o.data",
             ),
            # catches: bytes of an .org in an overlay that are put where they do not belong; a place named as an
            # attribute of its overlay; a segment of an overlay in a region outside it.
            (".region w, at=9\n.overlay o, in=w\n.segment O\n nop\n.org $300\n nop\n.end\n.asset \"o\", o.data",
             "1:1: region 'w' is too large by 513 bytes (largest overlay 'o'): ends at $0300, limit $00FF", "8:13: overlay 'o' is not one run of bytes: gap at $000A"),
            (".region w, at=$300\n.overlay o, in=w\n nop\n.org $200\n nop\n.end\n.asset \"o\", o.data",
             "4:1: segment 'o.org_0200' is not inside overlay 'o', $0300 to $0300", "7:13: overlay 'o' is not one run of bytes: overlap at $0200"),
            (".segment v, at=5\n.in v\n.org 9\n nop\n.end",),
            (" .org 1, 2", "1:10: .org takes 1 argument but 2 were given"),
            (".region w, at=9\n.overlay o, in=w\n.xram\n.org $200\n .byte 1\n.end\n.segment O\n nop\n.end\n.asset \"o\", o.data",
             "4:1: segment 'o.org_0200' cannot be in overlay 'o', which is in RAM"),
            (".overlay o\n.segment start, at=$400\n nop\n.end\n.asset \"o\", o.data\n.assert o.start == $400",),
            (".overlay o\n.segment S, at=$400\n nop\n.region end, at=$500\n.end\n.asset \"o\", o.data",
             "4:1: cannot use attribute 'end' of overlay 'o' as a symbol"),
            (".region w, at=9\n.region v, at=$20\n.overlay o, in=w\n.segment T\n nop\n.segment S, in=v\n nop\n.end\n.asset \"o\", o.data",
             "6:16: region 'v' is not in overlay 'o'"),
            (".region v, at=$20\n.overlay o\n.segment T, at=$400\n nop\n.segment S, in=v\n nop\n.end\n.asset \"o\", o.data",
             "5:16: region 'v' is not in overlay 'o'"),
            # catches: a wrong name in the middle of a path, reported as the first one out of scope.
            (".overlay o\n.segment S1, at=$400\n nop\n.end\n.namespace n\nk: rts\n.end\n jsr o.x.y\n jsr n.x.y\n jsr n.k.y\n.asset \"o\", o.data",
             "8:6: overlay 'o' has no attribute 'x'", "9:6: namespace 'n' has no attribute 'x'", "10:6: symbol 'n.k' has no attribute 'y'"),
            (".segment C, at=5\n.region w, at=9\n.overlay o, in=w\n.in C\n nop\n.end\n.segment O\n.in C\n nop\n.end\n nop\n.end\n.asset \"o\", o.data\n.assert size(C) == 2",),
            # catches: a second line that gives an overlay its place, of which one is ignored.
            (".region w, at=9\n.overlay o\n.segment O\n nop\n.end\n.overlay o, in=w\n.end\n.overlay o\n.end\n.asset \"o\", o.data",),
            (".region w, at=9\n.overlay o, in=w\n.segment O\n nop\n.end\n.overlay o, in=w, align=2\n.end\n.asset \"o\", o.data",
             "6:1: overlay 'o' is already defined with other arguments on line 2"),
            (".overlay o, order=1", "1:13: .overlay got an unexpected keyword argument 'order': it takes at=, end=, min=, max=, size=, align=, in=, init=, public=, loaded=, is="),
            (".overlay o, in=w, bss", "1:19: invalid syntax: 'bss'"),
            (".overlay o, in=w, init=bss", "1:24: 'init=' must be 'rom', 'data' or 'res', not 'bss'"),
            (".overlay o in=w", "1:10: invalid syntax: 'o in=w'"), (".overlay 5", "1:10: invalid syntax: '5'"),
            (".xram\n.region room, at=0, size=4\n.end\n.overlay o, in=room\n.segment O\n .byte 1\n.end",
             "4:1: overlay 'o' has bytes that are kept nowhere"),
            # catches: a label of an .xram taken for a region.
            (".xram\nroom: .byte [0] * 4\n.end\n.overlay o, in=room\n.segment O\n .byte 1\n.end", "4:16: symbol 'room' is not a region"),
            # catches: a segment or a region that cannot be in a region of XRAM from outside of an .xram.
            (".xram\n.region room, at=0, size=4\n.end\n.segment S, in=room\n .byte 1",),
            (".xram\n.region room, at=0, size=4\n.end\n.region w, in=room\n.overlay o, in=w\n.segment O\n .byte 1\n.end\n.asset \"o\", o.data",),
            (".xram\n.region room, at=0, size=4\n.region w, in=room, at=2\n.end\n.overlay o, in=w\n.segment O\nl: .byte 1\n.end\n.asset \"o\", o.data\n"
             ".assert o.l == 2",),
            (".region w, at=5\n.overlay o, in=w\n.segment O\n nop\n.segment P\n nop\n.end\n.asset \"o\", o.O.data",
             "5:1: segment 'o.P' has bytes that are kept nowhere"),
            (".region w, at=5\n.segment S, in=w\n nop\n.region x1, at=9, holds=w", "1:15: region 'w' is not inside region 'x1', $0009 to $0009"),
            (".region w, holds=x1\n.region x1, holds=w", "2:19: region 'w' cannot be in region 'x1'"),
            (".segment B, at=5\n.segment A1, in=B\n", "2:17: segment 'B' is not a region"),
            (".region w, at=5\n.overlay o, in=w\n.overlay p\n.segment O\n.byte 1\n.end\n.end\n.asset \"p\", o.p.data",
             ),
            (".region w, at=5\n.overlay o, in=w\n.segment O\n nop\n.overlay p\n .byte 1\n.end\n.end\n.asset \"p\", o.p.data, o.data",
             "5:1: overlay 'o.p' overlaps segment 'o.O' by 1 byte at $0005"),
            (".region w, at=5, holds=A1\n.overlay o, in=w\n.segment O\n nop\n.end\n.segment A1\n nop\n.asset \"o\", o.data",
             "6:1: segment 'A1' overlaps overlay 'o' by 1 byte at $0005"),
            (".region w, at=5, holds=\"CODE\"", "1:24: invalid syntax: '\"CODE\"'"),
            (".region w, at=$200, holds=(C, D)\n.segment C\n nop\n.segment D\n nop\n.segment v, at=C.end\n nop",
             "6:1: segment 'v' overlaps region 'w' by 1 byte at $0201"),
            (".segment v, at=o.end\n nop\n.region w, at=5\n.overlay o, in=w\n.segment O\n nop\n.end\n"
             ".overlay p, in=w\n.segment P\n .byte [0] * 2\n.end\n.asset \"o\", o.data, p.data",
             "3:1: region 'w' overlaps segment 'v' by 1 byte at $0006"),
            (".segment v, at=5, end=9, size=4\n nop", "1:31: 'size=' not allowed with 'at=' and 'end='"),
            (".segment v, at=5, end=9\n .byte [0] * 5", "1:23: segment 'v' is too large by 1 byte: 5 bytes, limit 4"), (".segment v, at=5, end=4\n", "1:23: negative size -1"),
            (".segment v, in=ww\n.region w, at=5", "1:16: region 'ww' is not defined"),
            (".region w, at=5\n.overlay o, in=ww\n.segment O\n.end", "2:16: region 'ww' is not defined"),
            (".segment v, at=ww.end\n.segment w, at=5", "1:16: symbol 'ww' is not defined"),
            (".region w\n",), (".overlay o\n.region w\n.segment S, in=w\n nop\n.end\n.asset \"o\", o.data", "2:1: region 'o.w' has no address in overlay 'o'"),
            (".region w, at=5\n.segment w\n nop", "2:1: region 'w' is already defined on line 1"),
            (".region w, in=v", "1:15: region 'v' is not defined"),
            # catches: regions that are in each other, which no layout ends; one in an overlay's own region.
            (".region w, at=5, in=v\n.region v, at=5, in=w", "2:21: region 'v' cannot be in region 'w'"),
            (".region w, in=w", "1:15: region 'w' cannot be in region 'w'"),
            (".region w, at=5\n.overlay o, in=w\n.segment O\n nop\n.end\n.region v, in=o\n.asset \"o\", o.data", "6:15: overlay 'o' is not a region"),
            (".region w, at=5, bss", "1:18: invalid syntax: 'bss'"),
            (".segment v, at=5\nv: nop", "2:1: segment 'v' is already defined on line 1"),
            (".segment v, at=5, foo=3", "1:19: .segment got an unexpected keyword argument 'foo': it takes at=, end=, min=, max=, size=, align=, in=, init="),
            (".segment v at=5", "1:10: invalid syntax: 'v at=5'"),
            (".segment v, at=5, init=res, init=res", "1:29: keyword argument repeated: init"),
            (".segment v, at=5, bss", "1:19: invalid syntax: 'bss'"),
            (".segment v, at=v.end", "1:1: address of segment 'v' depends on itself"),
            (".segment v, at=K\nK = w.end\n.segment w, end=v", "1:1: address of segment 'v' depends on itself through 'K', 'w'"),
            (".segment v, at=$1FF\n .byte [0] * 5\n .org $200\n nop",
             "3:2: segment 'org_0200' overlaps 'v' by 1 byte at $0200"),
            (".segment v, at=5\n .byte [0] * 5\n.segment w, at=5\n nop",
             "3:1: segment 'w' overlaps 'v' by 1 byte at $0005"),
            (".segment v, at=5, init=res\n .byte 5\n .word 1\nl: .byte \"\"", "2:2: value in res segment 'v'"),
            (".segment v, at=5, init=res\n lda #1\nl: rts\n .res 1\n rts", "2:2: instruction in res segment 'v'", "5:2: "),
            (".segment v, at=5, init=res\n .byte [0] * 5\n .byte [1] * 5\n .byte [0] * 0", "2:2: value in res segment 'v'"),
            (".segment v, at=5, init=res\n .res 5, 1", "2:10: .res takes 1 argument but 2 were given"),
            # What is loaded as one has no room between its bytes, and the segments with only room are behind the others.
            (".region w, at=5\n.overlay o, in=w\n.segment A1\n nop\n .res 1\n.segment W1, init=res\n.segment B\n nop\n.end\n.asset \"o\", o.data",
             "10:13: overlay 'o' is not one run of bytes: segment 'o.A1' is res at $0006"),
            (".region w, at=5\n.overlay o, in=w\n.segment V, init=res\n .res 1\n.segment A1\n nop\n.segment B\n nop\n.end\n.asset \"o\", o.data\n.assert o.A1 == 5 and o.V == 7",),
            (".segment v, at=5\n .byte v.start\n .byte w.res\n .byte w.data\n .byte v.res\n.region w, at=90", "2:8: segment 'v' has no attribute 'start'"),
            # What has no place is not also at a wrong one.
            (".region w, at=5, holds=(A1)\n.segment A1\n nop\n.segment B, in=w, init=res\n .res 944",
             "4:16: segment 'B' is not in the 'holds=' of region 'w' on line 1"),
            (".segment v, at=ww.end\n .byte [0] * 944", "1:16: symbol 'ww' is not defined"),
            (".overlay o\n.segment O\n .byte [0] * 944\n.end", "2:1: segment 'o.O' has no address in overlay 'o'"),
            (".segment v, end=$300\n nop\n .byte [0] * (-* % 256)\n rts",
             "3:8: size never settles: it depends on its address, and its address on its size, because segment 'v' is placed by its end"),
            (".segment v, at=$FFFE\n .byte [0] * 5", "2:2: segment 'v' is too large by 3 bytes: ends at $10002, limit $FFFF"),
            (".region w, at=5\n.overlay o, in=w\n.segment O\n .byte [0] * 5\n.end\n.segment v, at=$FFFC\n .byte o.data", "7:2: segment 'v' is too large by 1 byte: ends at $10000, limit $FFFF"),
            (".region w, at=$E000, size=$2000", "1:1: region 'w' is too large by 256 bytes: ends at $FFFF, limit $FEFF"),
            (".segment v, at=$FE00, max=$FFFF, init=res\n .res $180", "1:27: segment 'v' is too large by 128 bytes: ends at $FF7F, limit $FEFF"),
            (".segment v, at=$4000, max=$2000\n nop",
             "1:27: segment 'v' starts at $4000, and 'max=' is $2000"),
            (" nop\n.segment S1, at=$300, init=res\nv: .res 1\n.asset \"x\", S1.data",),
            (".segment A, at=$300\n nop\n.asset \"x\", A.data", "1:1: cannot use register 'A' as a symbol"),
            (".org $200\n nop\n.segment BSS, at=CODE.end, init=res",
             "3:18: symbol 'CODE' is not defined"),
            (" nop\n.segment BSS, at=org_0200.end", "2:18: symbol 'org_0200' is not defined"),
            (".segment v, at=9\n nop\n.segment w, at=v.end\n nop\n.segment x1, at=v.end\n nop",
             "5:1: segment 'x1' overlaps 'w' by 1 byte at $000A"),
            (".segment v, at=$300\n .byte [0] * 40\n.segment w, at=$304\n nop\n.segment x1, at=$308\n nop",
             "3:1: segment 'w' overlaps 'v' by 1 byte at $0304", "5:1: segment 'x1' overlaps 'v' by 1 byte at $0308"),
            (".region w, at=$400, size=4\n.overlay v, in=w, end=$500\n.segment V\n nop\n.end\n.asset \"v\", v.data",
             "2:23: overlay 'v' is not inside region 'w', $0400 to $0403"),
            (".segment v, at=5, space=xram", "1:19: .segment got an unexpected keyword argument 'space': it takes at=, end=, min=, max=, size=, align=, in=, init="), (".segment v, in=5", "1:16: invalid syntax: '5'"),
            (".region v, at=5, holds=(5)", "1:24: invalid syntax: '(5)'"),
            (".overlay v, public=(p q)\n.end", "1:20: invalid syntax: '(p q)'"),
            (".segment v, at=5\n lda v\n lda v+1\n lda v.stat", "4:6: segment 'v' has no attribute 'stat'"),
            (".segment v, at=5\np: nop\n.segment w, at=9\nq: nop\n .byte cycles(p, q).max",
             "5:8: cycles() arguments are in different segments: segment 'v' and segment 'w'"),
            ('.segment "v"', "1:10: invalid syntax: '\"v\"'"),
            (".in v, order=last\n nop\n.end\n.segment v, at=5", "1:5: invalid syntax: 'v, order=last'"),
            # catches: a .segment in an .in refused; and a segment that only an .in names, which a slip of the pen makes.
            (".segment v, at=5\n.segment w, at=9\n.in v\n nop\n.segment w\n nop\n.end",),
            (".segment v, at=5\n.region r, at=9\n.in v\n.overlay o, in=r\n.segment O\n nop\n.end\n.end\n.asset \"o\", o.data",),
            (".segment CODE, at=5\n.in CDOE\n nop\n.end", "2:1: segment 'CDOE' is not defined"),
            # catches: an .in of what is no segment, reported as defined twice.
            (".region w, at=5\n.in w\n nop\n.end", "2:1: region 'w' is not a segment"),
            (".namespace n\n.end\n.in n\n nop\n.end", "3:1: namespace 'n' is not a segment"),
            ("l: nop\n.in l\n nop\n.end", "2:1: symbol 'l' is not a segment"),
            (".region w, at=9\n.overlay o, in=w\n.segment O\n nop\n.end\n.in o\n nop\n.end\n.asset \"o\", o.data", "6:1: overlay 'o' is not a segment"),
            (".in RP6ASM\n nop\n.end",),
            (".region r, at=5, holds=C\n.in C\n nop\n.end", "2:1: segment 'C' is not defined"),
            (".window w, at=5\n.segment v, in=w", "1:1: unknown directive '.window'"),
            (".segment v, at=5\n.byte store(v)", "2:7: symbol 'store' is not defined"),
            (".segment v, at=5\n.byte foo(v)", "2:7: symbol 'foo' is not defined"),
            (".segment v, at=5\n.byte foo(v)\ndef foo(a): return 1", "2:7: symbol 'foo' is used before its definition"),
            (".segment v, at=5\n.byte 2 | v * 2\n.byte v > 5\n.byte <v",),
            (".byte *[1, 2]", "1:7: invalid syntax: '*'"),
            (".struct b\n.align 2\n.end", "2:1: expected a field in '.struct'"),
            (".vector irq=5", "1:1: unknown directive '.vector'"),
        ):
            with self.subTest(text):
                found = errors(text)
                self.assertEqual(len(found), len(wanted), found)
                for f, w in zip(found, wanted):
                    self.assertTrue(f.startswith(w), f"{f!r}\nis not {w!r}")

    # catches: a size= that is only a limit, or unused room that the ROM loads or that .data takes for bytes.
    def test_size(self):
        for line, want in (("at=$300, size=8", 0x308), ("at=$300, end=$308", 0x308), ("end=$308, size=8", 0x308), ("at=$300, max=$308", 0x302), ("at=$2F9, align=8, end=$308", 0x308)):
            for text in (f".segment S, {line}\n .byte 1, 2\n.segment T, at=S.end\n .byte 3", f".region r, {line}\n.segment S, in=r\n .byte 1, 2\n.segment T, at=r.end\n .byte 3",
                         f".overlay o, init=rom, {line}\n .byte 1, 2\n.end\n.segment T, at=o.end\n .byte 3"):
                with self.subTest(text):
                    self.assertEqual(self.pieces(text), {0x300: "0102", want: "03"})
        self.assertEqual(self.pieces(".segment S, size=4\n .byte 1\n.segment T\n .byte 2, size(S), S.res"), {0x200: "01", 0x204: "020400"})
        self.assertEqual(errors(".segment S, at=$300, size=8\n nop\n.segment T, at=$307\n nop"), ["3:1: segment 'T' overlaps 'S' by 1 byte at $0307"])
        # An .in fills it, and what is over is behind all of them.
        text = ".region r, at=$300, holds=(S, T)\n.segment S, size=4\n .byte 1\n.in S\n .byte 2\n.end\n.segment T\n .byte 3\n.org $200\n .byte r.data"
        self.assertEqual(errors(text), ["10:8: region 'r' is not one run of bytes: segment 'S' is not full at $0302"])
        self.assertEqual(self.pieces(text.replace("r.data", "S.data, len(T.data)")), {0x300: "0102", 0x304: "03", 0x200: "010201"})
        castle = ".overlay o, at=$400\n.segment A1, size=4{}\n .byte 1\n.segment B1\n .byte 2\n.end\n.asset \"o\", {}"
        self.assertEqual(errors(castle.format("", "o.data")), ["7:13: overlay 'o' is not one run of bytes: segment 'o.A1' is not full at $0401"])
        self.assertEqual(build(castle.format("", "o.A1.data, o.B1.data, size(o), o.res, <o.B1")).assets(), {"o": b"\1\2\5\0\4"})
        self.assertEqual(build(castle.replace(".segment B1\n .byte 2\n", "").format("", "o.data, size(o)")).assets(), {"o": b"\1\4"})
        # That of an overlay in parts is from the lowest of them on.
        free = ".overlay o, size={}\n.segment A1, at=$400\n .byte 1\n.segment B1, at=$401\n .byte 2\n.end\n.asset \"o\", o.data"
        self.assertEqual((errors(free.format(2)), errors(free.format(1))), ([], ["1:18: overlay 'o' is too large by 1 byte (A1 1, B1 1): 2 bytes, limit 1"]))

    # catches: an align= that is taken and does nothing, in any place where a segment can lie.
    def test_align_of_a_place(self):
        for text, want in (
            (".segment S, align=256\n .byte 1", {0x200: "01"}), (" nop\n.segment S, align=16\n .byte 1\n.segment T\n .byte 2", {0x200: "ea", 0x210: "0102"}),
            (".segment S, at=$301, align=16\n .byte 1", {0x310: "01"}), (".segment S, end=$320, align=16\n .byte 1, 2", {0x310: "0102"}),
            (".region r, at=$301, holds=(S, T)\n.segment S\n .byte 1\n.segment T, align=4\n .byte 2", {0x301: "01", 0x304: "02"}),
            # Held by its end, it begins where all of that fits.
            (".region r, end=$320, holds=(S, T, U)\n.segment S\n .byte 1\n.segment T, align=8\n .byte 2, 3\n.segment U\n .byte 4", {0x317: "01020304"}),
            (".region r, end=$320, holds=(S, T, U)\n.segment S\n .byte 1\n.segment T, align=8\n .byte 2, 3\n.segment U, align=8\n .byte 4", {0x30F: "010203", 0x318: "04"}),
            (".region r, end=$320\n.region q, in=r, align=8\n.segment S, in=q\n .byte 1\n.segment T, in=q, align=4\n .byte 2\n.segment U, in=r\n .byte 3", {0x318: "01", 0x31C: "0203"}),
            (".overlay o, init=rom, at=$301\n .byte 1\n.segment T, align=4\n .byte 2\n.end", {0x301: "01", 0x304: "02"}),
            (".overlay o, init=rom\n.segment T, at=$301, align=4\n .byte 2\n.end", {0x304: "02"}),
            (".xram\n .byte 1\n.segment T, align=256\n .byte 2\n.end", {0x10000: "01", 0x10100: "02"}),
        ):
            with self.subTest(text):
                self.assertEqual(self.pieces(text), want)
        self.assertEqual(errors(".segment S, align=0\n nop"), ["1:19: alignment must be in range(1, 65537), not 0"])
        self.assertEqual(errors(".overlay o, at=$300\n .byte 1\n.segment T, align=4\n .byte 2\n.end\n.asset \"o\", o.data"),
                         ["6:13: overlay 'o' is not one run of bytes: gap at $0301"])

    # catches: a segment in a region or an overlay that lies behind the others whatever its line says.
    def test_a_place_in_a_place(self):
        for holder, end in (".region r, {}", ""), (".overlay r, init=rom, {}", ".end\n"):
            within = ", in=r" * (not end)
            for place, text, want in (
                ("at=$300", ".segment S{}\n .byte 1\n.segment T{}, at=$308\n .byte 2\n.segment U{}\n .byte 3\n", {0x300: "0103", 0x308: "02"}),
                ("at=$300, size=32", ".segment S{}\n .byte 1\n.segment T{}, end=r.end\n .byte 2, 3\n.segment U{}, end=T\n .byte 4", {0x300: "01", 0x31D: "04", 0x31E: "0203"}),
                ("end=$320, size=32", ".segment S{}, at=r + 2\n .byte 1", {0x302: "01"}),
            ):
                with self.subTest((holder, text)):
                    self.assertEqual(self.pieces(holder.format(place) + "\n" + text.format(*[within] * 3) + "\n" + end), want)
            text = holder.format("at=$300, size=8") + "\n.segment S{}\n .byte 1, 2\n.segment T{}, at={}\n .byte 3\n" + end
            at = 14 + len(within)
            self.assertEqual(errors(text.format(within, within, "$301")), [f"4:1: segment '{'r.' * bool(end)}T' overlaps segment '{'r.' * bool(end)}S' by 1 byte at $0301"])
            self.assertEqual([e[:60] for e in errors(text.format(within, within, "$308"))], [f"4:{at + 2}: segment '{'r.' * bool(end)}T' is not inside {'overlay' if end else 'region'} 'r', $0300 to $0307"[:60]])

    # catches: an overlay that needs a region for its address, or two at one address that do not take turns.
    def test_an_overlay_with_an_address(self):
        text = ".overlay o, {}\nl: .byte 1, 2\n.end\n.overlay p, {}\nl: .byte 3\n.end\n.asset \"o\", o.data, p.data\n.org $200\n.word o.l, p.l"
        for o, p, want in (("at=$400", "at=$400", "00040004"), ("end=$400", "end=$400", "fe03ff03"), ("at=$400", "at=o.end", "00040204"), ("end=$3FE", "end=$400, align=2", "fc03fe03")):
            with self.subTest((o, p)):
                program = build(text.format(o, p))
                self.assertEqual((program.pieces, program.assets()), ([(0x200, bytes.fromhex(want))], {"o": b"\1\2\3"}))
        self.assertEqual(errors(text.format("at=$400", "at=$401")), ["4:1: overlay 'p' overlaps 'o' by 1 byte at $0401"])
        self.assertEqual(errors(text.format("at=$1FF", "at=$400")), ["8:1: segment 'org_0200' overlaps overlay 'o' by 1 byte at $0200"])
        self.assertEqual(errors(text.format("at=$400, init=rom", "at=$400, init=rom")), ["5:1: segment without a name in overlay 'p' overlaps segment without a name in overlay 'o' by 1 byte at $0400: both are loaded at the start"])
        self.assertEqual(errors(text.format("at=$FF", "at=$400")), ["1:1: overlay 'o' is too large by 1 byte: ends at $0100, limit $00FF"])
        # It can hold regions and overlays as a region can, and an empty one is nothing.
        text = ".overlay o, at=$400, size=$20\n .byte 1\n.region r, end=o.end, size=8\n.overlay a1, in=r\n .byte 2\n.end\n.overlay b1, in=r\n .byte 3\n.end\n.end\n.asset \"o\", o.data, o.a1.data, o.b1.data, <o.b1"
        self.assertEqual(build(text).assets(), {"o": b"\1\2\3\x18"})
        program = build(".region w, at=$400\n.overlay o, in=w\n.end\n.overlay p, at=$500\n.end\n.overlay q\n.end\n.asset \"o\", o.data, size(o), size(w), size(p), word(o), word(p), word(q)")
        self.assertEqual(program.assets(), {"o": b"\0\0\0\0\4\0\5\0\0"})
        Elf(program.elf())

    # catches: a name of the program that an overlay cannot have for a segment of its own, or lines that go to the other one.
    def test_segments_of_one_name(self):
        text = (".segment CODE, at=$300\n .byte 1\n.overlay o, at=$400\n.segment CODE\n .byte 2\n.in CODE\n .byte 3\n.end\n.in DATA\n .byte 4\n.end\n.overlay p\n.in CODE\n .byte 5\n.end\n.end\n.end\n"
                ".segment CODE\n .byte 6\n.segment DATA, at=$500\n.asset \"o\", o.data, word(o.CODE), word(CODE)\n")
        program = build(text)
        self.assertEqual((program.pieces, program.assets()), ([(0x300, b"\1\6"), (0x500, b"\4")], {"o": b"\2\3\5\0\4\0\3"}))
        # The .segment line of the block can come after the .in, also where there is one outside.
        for outside in ("", ".segment C, at=$300\n .byte 9\n"):
            program = build(outside + ".overlay o, at=$400\n.in C\n .byte 1\n.end\n.segment C\n .byte 2\n.end\n.asset \"o\", o.data")
            self.assertEqual(program.assets(), {"o": b"\1\2"})

    # catches: lines before any .segment that are an error, or a new segment each time an overlay is opened.
    def test_lines_before_any_segment(self):
        text = (".region w, at=$400\n.overlay o, in=w\nK = 7\n .byte 1\n.segment S\n .byte 2\n.end\n.overlay o\n .byte K\n.in S\n .byte 3\n.end\n .byte 4\n.end\n"
                ".xram\n .byte 5\n.end\n .byte 6\n.xram\n .byte 7\n.end\n .byte 8\n.asset \"o\", o.data")
        program = build(text)
        self.assertEqual((dict(program.pieces), program.assets()), ({0x200: b"\6\x08", 0x10000: b"\5\7"}, {"o": b"\1\7\4\2\3"}))
        self.assertIn("$0400-$0402       3                      org_0400, data\n", program.memory())
        self.assertIn("o.org_0400", [s.name for s in Elf(program.elf()).sections])
        # Also when it is opened again outside of the .xram that it is in, and each of these finds out for itself whether it is room.
        text = ".xram\n.overlay o, at=$400\n .byte 1\n.segment S\n .byte 2\n.end\n.end\n.overlay o\n .byte 3\n.segment T\n .byte 4\n.end\n.asset \"o\", o.data"
        self.assertEqual(build(text).assets(), {"o": b"\1\3\2\4"})
        self.assertEqual(self.pieces(" .res k\n .byte 1\n.org $300\n .res k\n .byte 2\n.org $400\n .res 1\nk = 0"), {0x200: "01", 0x300: "02"})
        # A constant needs no place, in an overlay whose parts have theirs.
        self.assertEqual(build(".overlay o\nK = 1\n.assert K == 1\n.if K\n.segment S, at=$400\n .byte K\n.end\n.end\n.asset \"o\", o.data").assets(), {"o": b"\1"})

    # catches: a region without its .data and .res, or with those of the overlays in it; bytes that are in an asset through
    # the region, told to be kept nowhere.
    def test_what_a_region_has(self):
        text = (".region w, at=$400, init=data\n.segment S, in=w\n .byte 1, 2\n.region v, in=w\n.segment T, in=v\n .byte 3\n.segment V, in=w\n .res 5\n.overlay o, in=w, at=V.end\n .byte 4\n.end\n"
                ".asset \"w\", w.data, w.res, v.data, S.data, size(S)\n.asset \"o\", o.data")
        program = build(text)
        self.assertEqual(program.assets(), {"w": b"\1\2\3\5\3\1\2\2", "o": b"\4"})
        self.assertIn('  w, a region, in the asset "w"\n', program.memory())
        found = {row["name"]: row.get("waits") for row in Elf(program.elf()).overlays()}
        self.assertEqual(found, {"w": ("w", None, 0, 3), "v": ("w", None, 4, 1), "o": ("o", None, 0, 1)})
        for holder in ".region w, at=$400\n.overlay o, in=w\n .byte 4\n.end\n", ".overlay w\n.overlay o, at=$400\n .byte 4\n.end\n.end\n":
            title = "region 'w' has no bytes of its own: they are in overlay 'o'" if "region" in holder else "overlay 'w' has no bytes of its own: they are in overlay 'w.o'"
            for use in "w.data", "len(w.data)":
                self.assertEqual([e.split(": ", 1)[1] for e in errors(holder + ".asset \"w\", " + use)], [title])

    # catches: a region in a holds= refused, or over what is before it there.
    def test_a_region_in_holds(self):
        text = ".region w, at=$400, holds=(S, v, T)\n.segment T\n .byte 3\n.segment S\n .byte 1\n.region v\n.segment V, in=v\n .byte 2"
        self.assertEqual(self.pieces(text), {0x400: "010203"})
        self.assertEqual(self.pieces(".region w, at=$400\n.segment S, in=w\n .byte 1\n.region v, in=w\n.segment V, in=v\n .byte 2\n.segment T, in=w\n .byte 3"), {0x400: "010203"})
        self.assertEqual(errors(".region w, at=$400, holds=S\n.segment S\n.region v, in=w"), ["3:15: region 'v' is not in the 'holds=' of region 'w' on line 1"])

    # catches: an at= at the end of something without an address, which the free memory goes on behind too, never ending or silent.
    def test_at_the_end_of_free_memory(self):
        for place in "at=C1.end", "at=l":
            self.assertEqual(errors(f".segment C1\n .byte 1\nl:\n.segment S, {place}\n .byte 2\n.segment T\n .byte 3"), [
                "4:1: segment 'S' overlaps 'T' by 1 byte at $0201: what has no address goes on there. Leave out the 'at=', and segment 'S' comes after the segments of the lines before it"])
        self.assertEqual(errors(".segment C1\n .byte 1\n.overlay o, at=C1.end, init=rom\n .byte 2\n.end\n.segment T\n .byte 3"), [
            "3:1: overlay 'o' overlaps segment 'T' by 1 byte at $0201: what has no address goes on there"])
        self.assertEqual(self.pieces(".segment C1\n .byte 1\n.segment S, at=C1.end\n .byte 2\n.in C1\n .byte 4\n.end"), {0x200: "0104", 0x202: "02"})

    def test_cycles_in_a_region(self):
        text = (" .byte cycles(a1.b, a1.e).max, cycles(a2, a2.end).max, size(a1.b)\n.region w, at=$1000\n.asset \"x\", a1.data, a2.data\n"
                ".overlay a1, in=w\n.segment A1\nb: nop\n nop\ne:\n.end\n.overlay a2, in=w\n.segment A2\n lda $1234\n.end\n")
        self.assertEqual(self.pieces(text)[0x200], "040402")

    def test_where_it_begins(self):
        def level(body):
            return ".region w, at=$1000\n.asset \"x\", o.data\n.overlay o, in=w\n.segment O\n" + body + ".end\n"

        for text, want in (
            ("reset: nop\n.xram\n .byte 1\n.end", None), (".region w, at=5, holds=C\n.segment C\n nop\nreset: nop", None),
            (".region w, at=5, holds=C\n.segment C\n nop\nreset = w", None),
            ("reset = r1\nr1 = o.l1\n" + level("l1: nop\n"),
             "1:9: error: program starts in overlay 'o', which is not loaded at the start"),
            (level("l: nop\n") + "reset = o.l", "7:9: error: program starts in overlay 'o', which is not loaded at the start"),
            (level(" nop\n") + " .org $200\nreset = o.O", "8:9: error: program starts in overlay 'o', which is not loaded at the start"),
            (level(" nop\n") + " .org $200\nreset = w", "8:9: error: program starts in region 'w', which is not loaded at the start"),
            (" rts\nreset:", "2:1: error: program starts at $0201, where nothing is loaded"),
            (".segment CODE, at=$FFF\n rts\nreset:\n" + level(" nop\n"), "3:1: error: program starts at $1000, where nothing is loaded"),
            (" rts\nreset:\n.segment V, at=$201, init=res\n .res 1", "2:1: error: program starts at $0201, where nothing is loaded"),
            (" rts\nreset = $5000", None),
            ("st: .res 2\n rts\nreset = st", "3:9: error: program starts at $0200, where nothing is loaded"), ("st: .res 2\n rts\nreset = st + 2", None),
            ("st: .res 2\n rts\n.org $FFFC\n .word st", "4:2: error: program starts at $0200, where nothing is loaded"),
            (".segment S1\n .res 2\n rts\nreset = S1", "4:9: error: program starts at $0200, where nothing is loaded"),
            (" nop\n.segment x1, at=5, init=res\nreset: .res 1",
             "3:1: error: program starts in segment 'x1', which is res"),
            (level("reset: nop\n"), None), (level("l: nop\n") + ".org $200\nreset: nop\n.org $FFFC\n .word o.l", "10:2: error: program starts in overlay 'o', which is not loaded at the start"),
            (".xram\nreset: .byte 1\n.end", "2:1: error: program starts in segment without a name, which is not in RAM"),
            (level("g: nop\n") + " .org $FFFA\n .word 0, o.g, o.g", "8:2: error: program starts in overlay 'o', which is not loaded at the start"),
            (level("g: nop\n") + " .org $FFFC\n .byte <o.g, >o.g", "8:2: error: program starts in overlay 'o', which is not loaded at the start"),
            # An interrupt can come after the program has loaded what it leads to.
            ("g: nop\n" + level("i: nop\n") + " .org $FFFC\n .word g, o.i", None),
            *((f"g: nop\n.struct V1\na1: .res uint16\nb1: .res uint16\nc1: .res uint16\n.end\n{level('i: nop' + chr(10))}.org $FFFA\n {line}", want) for line, want in (
                ("V1 (o.i, g, o.i)", None), (".word [o.i, g, g]", None), ("uint16 [o.i, g, g]", None),
                ("V1 (g, o.i, g)", "14:2: error: program starts in overlay 'o', which is not loaded at the start"))),
        ):
            with self.subTest(text):
                if want:
                    with self.assertRaises(rp6asm.BuildError) as raised:
                        build(text).rom()
                    self.assertIn(want, str(raised.exception))
                else:
                    build(text).rom()


class ExtendedRam(unittest.TestCase):
    """An .xram says that what its lines define is in extended RAM. Segments and regions are there what
    they are in RAM."""

    PLACED = (".xram\n.segment TILES, at=$8000\ntiles: .byte 1, 2\n.segment SPRITES, at=TILES.end, init=res\nsprites: .res 4\n"
              ".segment FONT, end=$9000\nfont: .byte 3, 4\n.segment PAL, at=$A000, size=16\npal: .byte 5\n.end\n"
              "reset: lda #<tiles\n.word sprites, font, pal, size(PAL), SPRITES.end")

    def pieces(self, text):
        return {addr: data.hex() for addr, data in build(text).pieces}

    # catches: a .segment in an .xram that is refused, that is one of RAM, or whose at=, end=,
    # size= or res counts for nothing.
    def test_a_segment_with_a_place(self):
        self.assertEqual(self.pieces(self.PLACED), {
            0x200: "a900" "0280" "fe8f" "00a0" "1000" "0680", 0x18000: "0102", 0x18FFE: "0304", 0x1A000: "05"})
        program = build(self.PLACED)
        self.assertEqual([program.value(name) for name in ("TILES", "FONT.end", "PAL.end")] + [size_of(program, "SPRITES")], [0x8000, 0x9000, 0xA010, 4])
        # What begins below $0100 can grow past it, where RAM has the stack.
        text = ".segment ZP, at=$F0\n .byte [0] * 32"
        self.assertEqual(errors(text), ["1:1: segment 'ZP' is too large by 16 bytes: ends at $010F, limit $00FF"])
        self.assertEqual(self.pieces(f".xram\n{text}\n.end"), {0x100F0: "00" * 32})
        # It ends where the memory does, over the addresses that the registers have in RAM.
        self.assertEqual(self.pieces(".xram\n.segment TOP, end=$10000\n .byte [1] * 300\n.end"), {0x1FED4: "01" * 300})

    # catches: segments of XRAM with no place that lie in RAM, over what is in XRAM, or with the room
    # between those with bytes.
    def test_a_segment_with_no_place(self):
        text = (".xram\n .byte 1\n.segment XBSS, init=res\nxbss: .res 2\n.segment LOOSE\nloose: .byte 6\n.segment MORE\nmore: .byte 7\n"
                " .org $0003\n .byte [9] * 5\n.end\n.segment CODE\n.word xbss, loose, more")
        self.assertEqual(self.pieces(text), {0x10008: "010607", 0x10003: "0909090909", 0x200: "0b00" "0900" "0a00"})
        # The first free room is the first where they all fit.
        self.assertEqual(build(text.replace("$0003", "$0005")).value("loose"), 1)
        self.assertEqual(build(text.replace(".xram\n .byte 1\n", ".xram\n").replace("$0003", "$0004")).value("loose"), 0)

    # catches: a segment that cannot be in a region of XRAM, or that stays in RAM there, by holds= or by
    # in=; one whose lines have to be in an .xram.
    def test_a_region_holds_segments(self):
        text = (".xram\n.region video, at=$1000, max=$2000, holds=(PICTURE, CONFIG)\n.region sound, at=video.end\n.end\n"
                ".segment CONFIG\nconfig: .byte 2\n.segment PICTURE\npicture: .byte [1] * 3\n.segment WAVE, in=sound\nwave: .byte 4\n"
                ".segment CODE\n.word picture, config, wave, size(video)")
        self.assertEqual(self.pieces(text), {0x11000: "01010102", 0x11004: "04", 0x200: "0010" "0310" "0410" "0400"})
        self.assertEqual(errors(text + "\n.in WAVE\n nop\n.end"), ["14:2: instruction in segment 'WAVE', which is in extended RAM"])
        # A region in one of XRAM is there too.
        text = ".xram\n.region video, at=$1000\n.end\n.region top, in=video\n.segment S1, in=top\nl: .byte 1\n.segment CODE\n lda #>l"
        self.assertEqual(self.pieces(text), {0x11000: "01", 0x200: "a910"})

    # catches: a segment of XRAM that lines outside of an .xram cannot add to, or that they move to RAM.
    def test_its_name_works_everywhere(self):
        text = (".xram\n.segment TILES, at=$8000\n .byte 1\n.end\n.in TILES\n .byte 2\n.end\n nop\n.segment TILES\n .byte 3\n"
                ".xram\n .byte 9\n.segment TILES\n .byte 4\n.end\n .byte 5")
        self.assertEqual(self.pieces(text), {0x200: "ea", 0x18000: "0102030405", 0x10000: "09"})
        # An .in before its .segment, and an .optional around that one.
        text = ".in S1\n .byte 2\n.end\n.xram\n.optional\n.segment S1\nl: .byte 1\n.end\n.end\n lda #<l"
        self.assertEqual(self.pieces(text), {0x10000: "0201", 0x200: "a901"})
        # After an .xram the lines go on where they were.
        text = ".segment S1, at=$300\n .byte 1\n.xram\n.segment S2\n .byte 2\n.end\n .byte 3"
        self.assertEqual(self.pieces(text), {0x300: "0103", 0x10000: "02"})

    # catches: an .org in an .xram that begins a segment of RAM, or that the next .xram goes on behind; the lines
    # of an .xram after a .segment that go to the segment with no name.
    def test_org(self):
        text = (".xram\n .byte 1\n.segment S1\n .byte 2\n.org $8000\n .byte 3\n.end\n.xram\n .byte 4\n.segment S1\n.end\n.xram\n .byte 5\n"
                " .org $9000\n.end\n nop")
        self.assertEqual(self.pieces(text), {0x10000: "01040502", 0x18000: "03", 0x200: "ea"})
        rows = build(text).memory().split("\n")
        self.assertEqual([row[37:] for row in rows[rows.index("XRAM           data     res    left") + 1 :] if "free" not in row], [
            "org_0000, rom", "S1, rom", "org_8000, rom", ""])
        # In an .in too, and the lines after that go on where they were.
        self.assertEqual(self.pieces(".xram\n.segment S1\n .byte 1\n.in S1\n .org $500\n .byte 2\n.end\n .byte 3\n.end"), {0x10000: "0103", 0x10500: "02"})

    def test_messages(self):
        for text, *wanted in (
            (".xram\n.segment S1\n nop\n rts\n.end\n.segment S1\n .byte 1\n inx", "3:2: instruction in segment 'S1', which is in extended RAM",
             "8:2: instruction in segment 'S1', which is in extended RAM"),
            (".xram\n nop\n .org $100\n nop\n.end", "2:2: instruction in segment without a name, which is in extended RAM",
             "4:2: instruction in segment 'org_0100', which is in extended RAM"),
            # catches: bytes in a res segment of XRAM.
            (".xram\n.segment S1, init=res\n .byte 1\n .res 2\n .byte [0] * 2\n .align 4\n.end", "3:2: value in res segment 'S1'", "5:2: value in res segment 'S1'"),
            # catches: a place in RAM with an address of extended RAM.
            # An address of extended RAM can have the number of one in RAM, as for a copy of what is there.
            (".segment S1, at=$300\n nop\n.xram\n.segment S2, at=S1.end\n .byte 1\n.end",),
            (".xram\n.segment S1, at=$300\n .byte 1\n.end\n.segment S2, at=S1.end\n nop",
             "5:17: 'S1.end' is in XRAM"),
            (".xram\n.region r, at=$300, holds=S1\n.end\n.segment S1\n .byte 1\n.region w, at=r.end\n.segment S2, at=S1.end",
             "6:15: 'r.end' is in XRAM", "7:17: 'S1.end' is in XRAM"),
            (".xram\n.segment S1, at=$300\n .byte 1\n.segment S2, at=S1.end\n .byte 2\n.end\n.segment S3, at=$300\n nop\n.segment S4, at=S3.end\n nop",),
            # catches: what an .xram says is in XRAM put in RAM by a region, or by a .segment before it.
            (".region low, at=$300\n.xram\n.segment S1, in=low\n .byte 1\n.region r, in=low\n.end",
             "3:17: segment 'S1' cannot be in region 'low', which is in RAM", "5:15: region 'r' cannot be in region 'low', which is in RAM"),
            (".region low, at=$300, holds=S1\n.xram\n.segment S1\n .byte 1\n.end", "1:29: segment 'S1' cannot be in region 'low', which is in RAM"),
            (".segment S1, at=$300\n nop\n.xram\n.segment S1\n .byte 1\n.end", "4:1: segment 'S1' is in RAM by its '.segment' on line 1"),
            (".xram\n.region r, at=$300, holds=S1\n.end\n.segment S1\n .byte 1\n.xram\n.segment S1\n .byte 2\n.end",),
            # catches: what lies over something else in XRAM, or past its end, under another name than in RAM.
            (".xram\n.segment S1, at=$10\n .byte [0] * 4\n.segment S2, at=$12\n .byte [0] * 4\n.region r, at=$15\n.end\n.segment S3, in=r\n .byte 1",
             "4:1: segment 'S2' overlaps 'S1' by 2 bytes at $0012", "6:1: region 'r' overlaps segment 'S2' by 1 byte at $0015"),
            (".xram\n .byte [0] * 8\n.segment S1, at=4\n .byte 1\n.end\n.segment S2, at=4\n .byte 1", ),
            (".xram\n .org 0\n .byte [0] * 8\n.segment S1, at=4\n .byte 1\n.end\n.segment S2, at=4\n .byte 1", "4:1: segment 'S1' overlaps 'org_0000' by 1 byte at $0004"),
            (".xram\n.segment S1, at=$10, size=4\n .byte [0] * 6\n.end", "2:27: segment 'S1' is too large by 2 bytes: 6 bytes, limit 4"),
            (".xram\n.segment S1, at=$10, max=$20\n .byte [0] * 17\n.end", "2:26: segment 'S1' is too large by 1 byte: ends at $0020, limit $001F"),
            (".xram\n.segment S1, at=$FFF0\n .byte [0] * 17\n.end", "3:2: segment 'S1' is too large by 1 byte: ends at $10000, limit $FFFF"),
            (".xram\n.region r, at=$100, size=4, holds=(S1, S2)\n.end\n.segment S1\n .byte [0] * 3\n.segment S2\n .byte [0] * 3",
             "2:26: region 'r' is too large by 2 bytes (S1 3, S2 3): 6 bytes, limit 4"),
            (".xram\n .org $10\n .byte [0] * $FFF0\n.segment S1\n .byte [0] * 17\n.end", "4:1: segment 'S1' is too large by 1 byte: 17 bytes, limit 16"),
            (".xram\n .org $FFF0\n .byte 1\n.segment S1\n .byte [0] * $FFF0\n.segment S2\n .byte 2\n.end",
             "6:1: segments without an address are too large by 1 byte (S1 65520, S2 1): 65521 bytes, limit 65520"),
            # catches: a .region or an .overlay in an .xram that moves one of RAM there, with no word about it.
            (".region r, at=$300\n.segment S1, in=r\n nop\n.xram\n.region r, at=$300\n.end", "5:1: region 'r' is in RAM by its '.region' on line 1"),
            (".overlay o\n.segment S1, at=$300\n nop\n.end\n.xram\n.overlay o\n.segment S2, at=$10\n .byte 1\n.end\n.end\n.asset \"o\", o.S1.data, o.S2.data",
             "6:1: overlay 'o' is in RAM by its '.overlay' on line 1"),
            # catches: an overlay in an .xram with a region of RAM that stops the assembler.
            (".region w, at=$400\n.xram\n.overlay o, in=w\n.segment O1\n .byte 1\n.end\n.end\n.asset \"o\", o.data",
             "3:16: overlay 'o' cannot be in region 'w', which is in RAM"),
            (".region w, at=$400\n.overlay o, in=w\n.xram\n.segment O1\n .byte 1\n.end\n.end\n.asset \"o\", o.data",
             "4:1: segment 'o.O1' cannot be in overlay 'o', which is in RAM"),
            # catches: a segment in a region at the end of RAM that can go past the end of memory.
            (".region hi, at=$FFFA\n.segment V, in=hi\n .byte [0] * 8", "1:1: region 'hi' is too large by 2 bytes: ends at $10001, limit $FFFF",
             "3:2: segment 'V' is too large by 2 bytes: ends at $10001, limit $FFFF"),
            # catches: the .data of an overlay without what its block has in extended RAM, which no copy puts there.
            (".overlay o\n.segment S1, at=$300\n nop\n.xram\n.segment S2, at=$10\n .byte 1\n.end\n.end\n.asset \"o\", o.data",
             "9:13: overlay 'o' is not one run of bytes: segment 'o.S1' is in RAM and segment 'o.S2' in extended RAM"),
            (".overlay o\n.segment S1, at=$300\n nop\n.xram\n.segment S2, at=$10\n .byte 1\n.end\n.end\n.asset \"o\", o.S1.data",
             "5:1: segment 'o.S2' has bytes that are kept nowhere"),
            (".overlay o\n.segment S1, at=$300\n nop\n.xram\n.segment S2, at=$10\n .byte 1\n.end\n.end\n.asset \"o\", o.S1.data\n.asset \"p\", o.S2.data",),
        ):
            with self.subTest(text):
                self.assertEqual(errors(text), wanted)
        with self.assertRaisesRegex(rp6asm.BuildError, "3:1: error: program starts in segment 'S1', which is not in RAM"):
            build(".xram\n.segment S1\nreset: .byte 1\n.end").rom()

    # catches: a segment of an overlay in an .xram that is not among its parts, in a region or in
    # none; an overlay in an .xram that has to be in a region; a repeated .region outside of every
    # .xram that moves its region to RAM.
    def test_an_overlay(self):
        for text in (".xram\n.region words, at=$C000, size=$0400\n.overlay english, in=words\n.segment TEXT\n .byte 1\n.end\n.end",
                     ".xram\n.region words, at=$C000, size=$0400\n.end\n.overlay english, in=words\n.xram\n.segment TEXT\n .byte 1\n.end\n.end"):
            program = build(text + "\n.asset \"english\", english.data\n.word english.TEXT")
            self.assertEqual((program.pieces, program.assets()), ([(0x200, b"\x00\xC0")], {"english": b"\1"}))
            self.assertIn("$C000-$C000       1                      TEXT, data\n", program.memory())
        program = build(".xram\n.overlay o\n.segment OX, at=$200\n .byte 1, 2\n.segment OB, at=$300, init=res\n .res 2\n.end\n.end\n nop\n.asset \"o\", o.data")
        self.assertEqual((program.pieces, program.assets()), ([(0x200, b"\xEA")], {"o": b"\1\2"}))
        (row,) = Elf(program.elf()).overlays()
        self.assertEqual((row["start"], row["end"], row["xram"]), (0x200, 0x302, True))
        rows = program.memory().split("\n")
        self.assertEqual(rows[rows.index("XRAM           data     res    left") + 2 : -5], [
            '$0200-$0201       2       2          o, an overlay, init=data, in the asset "o"', "$0200-$0201       2                    OX, data",
            "$0300-$0301               2            OB, res"])
        text = ".xram\n.region r, at=$1000\n.end\n.region r, at=$1000\n.segment S1, in=r\n .byte 1"
        self.assertEqual(self.pieces(text), {0x11000: "01"})

    # catches: XRAM listed label by label, without the names of its segments, or without what is left.
    def test_an_empty_place(self):
        """Its address is in extended RAM too."""
        for place in ".region r, at=$1000, size=4", ".overlay r, at=$1000, size=4\n.end", ".segment r, at=$1000, size=4":
            with self.subTest(place):
                self.assertEqual(errors(f" lda r + 1\n sta r.end\n lda #<r\n.segment T, at=r.end\n nop\n.xram\n{place}\n.end"), [
                    "1:6: 'r' is in XRAM", "2:6: 'r.end' is in XRAM", "4:16: 'r.end' is in XRAM"])

    def test_memory(self):
        text = (".xram\n.region video, at=$1000, max=$2000, holds=PICTURE\n pointer: .word picture\n.segment CONFIG, size=16\n .byte 5\n"
                ".segment XBSS, init=res\n .res 2\n.end\n.segment PICTURE\npicture: .byte [0] * 3840\n.segment CODE\n" + self.PLACED)
        rows = build(text).memory().split("\n")
        self.assertEqual(rows[rows.index("XRAM           data     res    left") :], """\
XRAM           data     res    left
$0000-$0001       2                  org_0000, rom
$0002-$0011       1              15  CONFIG, rom
$0012-$0013               2          XBSS, res
$0014-$0FFF                    4076  (free)
$1000-$1EFF                     256  video, a region
$1000-$1EFF    3840                    PICTURE, rom
$1F00-$7FFF                   24832  (free)
$8000-$8001       2                  TILES, rom
$8002-$8005               4          SPRITES, res
$8006-$8FFD                    4088  (free)
$8FFE-$8FFF       2                  FONT, rom
$9000-$9FFF                    4096  (free)
$A000-$A00F       1              15  PAL, rom
$A010-$FFFF                   24560  (free)
""".split("\n"))

    # catches: a segment of XRAM whose section has another name than one of RAM would, or is one of
    # RAM; a label in it that is an address of RAM; a name of a segment with no bytes that is a number.
    def test_the_elf_file(self):
        program = build(self.PLACED + "\n.xram\nloose: .byte 9\n.segment EMPTY, at=$B000\n .org $C000\nhigh: .byte 8\n.end")
        elf = Elf(program.elf())
        memory = {elf.sections[row[0]].name: row[1] for row in elf.memory()}
        self.assertEqual(memory, {"org_0000": 1, "TILES": 1, "SPRITES": 1, "FONT": 1, "PAL": 1, "org_C000": 1, "org_0200": 0})
        self.assertEqual([elf.section(name).addr for name in ("org_0000", "TILES", "SPRITES", "FONT", "PAL", "org_C000")],
                         [0, 0x8000, 0x8002, 0x8FFE, 0xA000, 0xC000])
        self.assertEqual((elf.section("TILES").data, elf.section("SPRITES").kind, elf.section("SPRITES").size), (b"\1\2", Elf.NOBITS, 4))
        self.assertFalse(any(elf.section(name).flags & Elf.ALLOC for name in memory if name != "org_0200"))
        homes = {s.name: elf.sections[s.section].name for s in elf.symbols() if s.section < len(elf.sections)}
        self.assertEqual([homes[name] for name in ("tiles", "sprites", "font", "pal", "loose", "high", "TILES", "SPRITES.end")],
                         ["TILES", "SPRITES", "FONT", "PAL", "org_0000", "org_C000", "TILES", "SPRITES"])
        self.assertEqual(memory[homes["EMPTY"]], 1)
        found = {s.name: s[6] for s in lines(program)}
        self.assertEqual([found[name] for name in ("tiles", "sprites", "font", "pal", "loose", "high", "reset")], ["xram"] * 6 + ["ram"])

    # catches: bytes of a segment of XRAM that the ROM loads in RAM or leaves out, and a res one loaded.
    def test_the_rom(self):
        rom = build(self.PLACED).rom().data
        self.assertEqual({addr for addr in rom if addr >= 0x10000}, {0x18000, 0x18001, 0x18FFE, 0x18FFF, 0x1A000})
        self.assertEqual([rom[addr] for addr in (0x18000, 0x18001, 0x18FFE, 0x18FFF, 0x1A000)], [1, 2, 3, 4, 5])
        self.assertEqual({addr for addr in rom if addr < 0x10000}, {*range(0x200, 0x20C), 0xFFFC, 0xFFFD})


class Overlays(unittest.TestCase):
    """An overlay with a block, overlays that say their own place in a
    region, a region in a region and one in XRAM, and loaded=. MAP is a small BASIC: a loader that stays, boot code
    that the ROM loads, and two dialects that take turns in the memory below.
    Both include SOURCES."""

    MAP = """\
.segment LOADER, end=$FF00
dialect: .byte 0
reset:  jmp boot.boot_run
.overlay boot, init=rom
.segment BOOT, end=LOADER
boot_run: lda #5
        sta dialect
        rts
.end
.xram
.region xr_tab, at=$C400, max=$DB00
.end xram
.for D in (5, 4)
.overlay dialect{D}, loaded=dialect, is=D
DIALECT = D
.segment ZEROPAGE, at=$0000, max=$E7, init=res
.region  zpcode, at=$E7, max=$0100
.segment LINEBUFS, at=$0200, size=$0200, init=res
.region  frames, at=$0900, end=main
.region  groups, in=frames, end=sound, align=256
.region  main, end=LOADER, holds=(HEADER, CODE)
.overlay CHRGETZP, in=zpcode
.segment CHRCODE
.end
.overlay startup, in=frames, end=main
.segment INIT
.segment INITFD
.end
.overlay sound, in=frames, end=main, loaded=snd_in
.segment SSZ
.segment SVZ, init=res
.end
.for n, g in enumerate("AB", 1)
.overlay group{g}, in=groups, public=(), loaded=ov_on, is=n
.segment OV
.end overlay group{g}
.end for n, g
.segment GVARS, in=frames, init=res
.for n, m in enumerate("ABC", 1)
.overlay mode{m}, in=frames, at=GVARS.end, loaded=g_mode, is=n
.segment DRAW
.end
.end
.overlay tables, in=xr_tab
.segment XMSG
.end
.include "basic.asm"
.end overlay dialect{D}, loaded=dialect
.end for
"""
    SOURCES = """\
.once
.segment ZEROPAGE
g_mode: .res 1
ov_on:  .res 1
snd_in: .res 1
.in CHRGETZP.CHRCODE
chrget: inc chrget + 5
        rts
.end
.segment LINEBUFS
linbuf: .res 80
.segment HEADER
        .byte "BASIC", DIALECT
.segment CODE
LINNUM: lda g_mode
        jsr sound_on
.if DIALECT == 5
        jsr five
five:   nop
.end
        rts
.segment GVARS
gvars:  .res 4
.for m in "ABC"
.in mode{m}.DRAW
draw{m}: .byte [DIALECT] * (300 + 100 * "ABC".index(m))
.end
.end
.in startup.INIT
init:   lda #DIALECT
        sta dialect
        stz snd_in
.in startup.INITFD
        .byte CHRGETZP.data
.end
        rts
.end
.in sound.SSZ
sound_on: inc snd_in
        .byte [0] * 700
.end
.in sound.SVZ
voices: .res 40
.end
.for g in "AB"
.in group{g}.OV
ov{g}:  .byte [DIALECT] * (520 + 30 * "AB".index(g))
.end
.end
.asset f"dialect-{DIALECT}", word(startup), startup.data, dialect{DIALECT}.data
.for m in "ABC"
.asset f"mode-{DIALECT}{m.lower()}", mode{m}.data
.end
.in tables.XMSG
msg:    .byte "dialect", DIALECT
.end in tables.XMSG
.asset f"sound-{DIALECT}", sound.data
.asset f"groups-{DIALECT}", groupA.data, groupB.data
.asset f"tables-{DIALECT}", tables.data
"""

    @classmethod
    def setUpClass(cls):
        with tempfile.TemporaryDirectory() as folder:
            with open(os.path.join(folder, "basic.asm"), "w") as f:
                f.write(cls.SOURCES)
            cls.program = rp6asm.Program(folder)
            cls.program.source(cls.MAP, "t.asm")
            cls.program.build()
            cls.elf = Elf(cls.program.elf())

    def at(self, name):
        return self.program.value(name)

    # catches: the two blocks in one segment, as with names that all of the program sees; a constant of
    # the first block in the second; a file with .once left out of the second block.
    def test_each_block_has_its_own(self):
        self.assertEqual((self.program.bytes("dialect5.HEADER"), self.program.bytes("dialect4.HEADER")), (b"BASIC\5", b"BASIC\4"))
        self.assertEqual(size_of(self.program, "dialect5.CODE") - size_of(self.program, "dialect4.CODE"), 4)  # the jsr and the nop
        self.assertEqual(self.at("dialect5.LINNUM"), self.at("dialect5.CODE"))
        self.assertEqual(self.at("dialect4.LINNUM"), self.at("dialect4.CODE"))
        self.assertEqual(self.at("dialect5.DIALECT") + self.at("dialect4.DIALECT"), 9)
        # A label from outside of the blocks is one for both, and what an .in adds is in the block's own segment,
        # with its labels names of the block that the .in is written in.
        self.assertEqual(self.program.bytes("dialect4.startup.INIT")[:5], bytes([0xA9, 4, 0x8D]) + self.at("dialect").to_bytes(2, "little"))
        self.assertEqual(self.program.bytes("dialect4.startup.INITFD"), self.program.bytes("dialect4.CHRGETZP"))

    # catches: an overlay at the start of its region whatever its line says; one that an end= puts at the
    # end of the region; a region between at= and end= that is as large as what is in it; a region in a
    # region that lies at the start of the outer one, or that is not at the start of a page with align=256, or that
    # is smaller than its largest overlay.
    def test_every_part_lies_where_its_line_says(self):
        for d in "dialect5.", "dialect4.":
            with self.subTest(d):
                frames, main, sound = (self.at(d + name) for name in ("frames", "main", "sound"))
                self.assertEqual((frames, frames.end, main.end), (0x0900, main, self.at("LOADER")))
                self.assertEqual({self.at(f"{d}mode{m}") for m in "ABC"}, {frames + size_of(self.program, d + "GVARS")})
                self.assertEqual({self.at(f"{d}draw{m}") for m in "ABC"}, {self.at(d + "GVARS.end")})
                self.assertEqual((self.at(d + "gvars"), self.at(d + "startup.end"), sound.end), (frames, main, main))
                groups = self.at(d + "groups")
                self.assertEqual((groups, groups % 256), (sound - size_of(self.program, d + "groups") & 0xFF00, 0))
                self.assertEqual({self.at(f"{d}group{g}") for g in "AB"}, {groups})
                self.assertLess(size_of(self.program, d + "groupA"), size_of(self.program, d + "groupB"))
                self.assertEqual(size_of(self.program, d + "groupB"), size_of(self.program, d + "groups"))
                self.assertEqual((self.at(d + "CHRGETZP"), self.at(d + "chrget")), (0xE7, 0xE7))
                # The block is where its bytes go: the room below them does not count.
                block = self.at(d[:-1])
                self.assertEqual((block, block.end, size_of(self.program, d[:-1])), (main, main.end, main.end - main))
        self.assertNotEqual(self.at("dialect5.main"), self.at("dialect4.main"))
        self.assertEqual(self.at("boot.end"), self.at("LOADER"))

    # catches: an overlay with init=rom left out of the ROM; a block whose .data or .res has those of the
    # overlays in it.
    def test_what_the_rom_loads(self):
        boot, loader = self.at("boot"), self.at("LOADER")
        self.assertEqual(self.program.rom().data.keys(), {*range(boot, loader.end), 0xFFFC, 0xFFFD})
        for d in "dialect5", "dialect4":
            asset = self.program.assets()[f"dialect-{d[-1]}"]
            start = self.at(d + ".startup")
            own = b"".join(self.program.bytes(f"{d}.{name}") for name in ("HEADER", "CODE"))
            self.assertEqual(self.program.bytes(d), own)
            self.assertEqual(asset, start.to_bytes(2, "little") + self.program.bytes(d + ".startup") + own)
            self.assertEqual(len(asset) - 2, self.at(d + ".main.end") - start)
            self.assertEqual(self.program.assets()[f"mode-{d[-1]}b"], self.program.bytes(d + ".modeB.DRAW"))
            room = 80 + sum(size_of(self.program, f"{d}.{name}") for name in ("ZEROPAGE", "GVARS"))
            self.assertEqual((self.at(d + ".data"), self.at(d + ".res")), (own, room))
            self.assertIn(f"{len(own):8}{room:8}{'':8}  {d}, an overlay, there while dialect = {d[-1]}", self.program.memory())
        self.assertIn("boot, an overlay, init=rom\n", self.program.memory())

    # catches: a block's parts listed beside it, or in the order of the source, and a loaded= that the
    # table does not show; a region in a region beside it, with its overlays under the outer one; a
    # region of XRAM that the table leaves out, or whose overlays of two blocks have one name.
    def test_the_memory_table_is_a_tree(self):
        rows = self.program.memory().split("\n")
        first = next(i for i, row in enumerate(rows) if "dialect4, an overlay" in row)
        tree = [re.sub(r"\S.*", lambda m: m[0].split(",")[0], row[37:]) for row in rows[first:]]
        self.assertEqual(tree[:14], [
            "dialect4", "  ZEROPAGE", "  zpcode", "    CHRGETZP", "      CHRCODE", "  LINEBUFS", "  frames", "    GVARS", "    modeA",
            "      DRAW", "    modeB", "      DRAW", "    modeC", "      DRAW"])
        self.assertEqual(tree[14:28], [
            "    groups", "      groupA", "        OV", "      groupB", "        OV", "    sound", "      SSZ", "      SVZ", "    startup",
            "      INIT", "      INITFD", "  main", "    HEADER", "    CODE"])
        self.assertEqual(tree[28:30], ["boot", "  BOOT"])
        xram = rows.index("XRAM           data     res    left")
        self.assertEqual([row[37:].split(",")[0] for row in rows[xram + 1 : xram + 8]], [
            "(free)", "xr_tab", "  dialect5.tables", "    XMSG", "  dialect4.tables", "    XMSG", "(free)"])
        self.assertEqual(rows[xram + 2][:35], "$C400-$C407" + " " * 20 + "5880")
        self.assertTrue(any("sound, an overlay, there while snd_in, init=data, in the asset" in row for row in rows))

    # catches: two overlays of one name taken for one; an overlay without its parent, its test or the
    # place where its bytes wait; a segment beside the modes of its region taken for a part of one; a
    # block whose names after a dot are other numbers in the ELF file than in the source.
    def test_the_elf_file(self):
        found = self.elf.overlays()
        index = {row["name"]: i for i, row in enumerate(found)}
        self.assertEqual(len(index), len(found))
        for i, row in enumerate(found):  # what holds it comes first
            self.assertTrue(all(row[word] is None or row[word] < i for word in ("overlay", "holder")), row)
        dialect, frames, sound = (found[index[name]] for name in ("dialect4", "dialect4.frames", "dialect4.sound"))
        # A region in a region names the outer one, and the overlay around both; its overlays name it.
        groups, group = found[index["dialect4.groups"]], found[index["dialect4.groupB"]]
        self.assertEqual((groups["region"], groups["overlay"], groups["holder"]), (True, index["dialect4"], index["dialect4.frames"]))
        self.assertEqual((groups["start"], groups["end"]), (self.at("dialect4.groups"), self.at("dialect4.groups.end")))
        self.assertEqual((group["overlay"], group["holder"], group["loaded"]), (index["dialect4"], index["dialect4.groups"], (self.at("dialect4.ov_on"), 2)))
        # A region of XRAM is a record as any other, and the overlays of both blocks are in the one.
        table, tables = found[index["xr_tab"]], found[index["dialect4.tables"]]
        self.assertEqual((table["region"], table["xram"], table["overlay"], table["holder"], table["start"], table["end"]),
                         (True, True, None, None, 0xC400, 0xC408))
        self.assertEqual((tables["xram"], tables["holder"], tables["start"], tables["waits"]), (True, index["xr_tab"], 0xC400, ("tables-4", None, 0, 8)))
        self.assertEqual((found[index["dialect5.tables"]]["holder"], found[index["dialect5.tables"]]["overlay"]), (index["xr_tab"], index["dialect5"]))
        self.assertEqual(tables["overlay"], index["dialect4"])
        self.assertEqual((dialect["overlay"], dialect["loaded"], dialect["at_start"]), (None, (self.at("dialect"), 4), False))
        self.assertEqual((dialect["start"], dialect["end"]), (0, self.at("LOADER")))
        self.assertEqual((frames["region"], frames["overlay"], frames["start"]), (True, index["dialect4"], 0x0900))
        self.assertEqual((sound["overlay"], sound["holder"]), (index["dialect4"], index["dialect4.frames"]))
        self.assertEqual(sound["loaded"], (self.at("dialect4.snd_in"), None))
        self.assertEqual(found[index["dialect5.modeC"]]["loaded"], (self.at("dialect5.g_mode"), 3))
        self.assertEqual([row["name"] for row in found if row.get("at_start")], ["boot"])
        # Where the bytes wait: in an asset, after what comes before them there, or in a section.
        sizes = {name: len(self.program.bytes("dialect4." + name)) for name in ("startup", "groupA", "groupB", "modeA")}
        sizes["main"] = sum(size_of(self.program, f"dialect4.{name}") for name in ("HEADER", "CODE"))
        self.assertEqual(found[index["dialect4.startup"]]["waits"], ("dialect-4", None, 2, sizes["startup"]))
        self.assertEqual(dialect["waits"], ("dialect-4", None, 2 + sizes["startup"], sizes["main"]))
        self.assertEqual(found[index["dialect4.main"]]["waits"], ("dialect-4", None, 2 + sizes["startup"], sizes["main"]))
        self.assertEqual(found[index["dialect4.groupB"]]["waits"], ("groups-4", None, sizes["groupA"], sizes["groupB"]))
        self.assertEqual(found[index["dialect4.modeA"]]["waits"], ("mode-4a", None, 0, sizes["modeA"]))
        section, xram, offset, count = found[index["dialect4.CHRGETZP"]]["waits"]
        kept = self.elf.sections[section]
        self.assertEqual((kept.name, xram), ("dialect4.startup.INITFD", False))
        self.assertEqual(kept.data[offset : offset + count], self.program.bytes("dialect4.CHRGETZP"))
        self.assertNotIn("waits", found[index["boot"]])
        # The rows of the sections name the same overlays and regions, and each overlay has a unit.
        rows = {self.elf.sections[row[0]].name: row[2:5] for row in self.elf.memory()}
        self.assertEqual(rows["dialect5.CODE"][:2], ("dialect5", "dialect5.main"))
        self.assertEqual(rows["dialect4.sound.SSZ"][:2], ("dialect4.sound", "dialect4.frames"))
        self.assertEqual(rows["dialect4.modeB.DRAW"][:2], ("dialect4.modeB", "dialect4.frames"))
        self.assertEqual(rows["dialect4.GVARS"][:2], ("dialect4", "dialect4.frames"))
        self.assertEqual(rows["dialect4.groupB.OV"][:2], ("dialect4.groupB", "dialect4.groups"))
        self.assertEqual(rows["dialect4.tables.XMSG"][:2], ("dialect4.tables", "xr_tab"))
        self.assertEqual({self.elf.sections[row[0]].name: row[1] for row in self.elf.memory()}["dialect4.tables.XMSG"], 1)
        self.assertEqual((rows["LOADER"][:2], rows["boot.BOOT"][:2]), ((None, None), ("boot", None)))
        units = {row[0]: row[2] for row in rows.values() if row[0]}
        self.assertEqual(len({*units.values()}), len(units))
        self.assertLessEqual(units.keys(), index.keys())
        symbols = {s.name: s for s in self.elf.symbols()}
        self.assertEqual((symbols["dialect5.LINNUM"].value, symbols["dialect4.LINNUM"].value),
                         (self.at("dialect5.LINNUM"), self.at("dialect4.LINNUM")))
        self.assertEqual(self.elf.sections[symbols["dialect4.sound_on"].section].name, "dialect4.sound.SSZ")
        # What a debugger reads after a dot is what the source gets there.
        names = Symbols(self.elf)
        self.assertEqual([names["dialect4" + word] for word in ("", ".end", ".res")],
                         [self.at("dialect4" + word) for word in ("", ".end", ".res")])
        self.assertFalse({"dialect4.start", "dialect4.data", "LOADER.start", "LOADER.data"} & {symbol.name for symbol in self.elf.symbols()})

    # catches: rows of .rp6.memory that are not 24 bytes each, which the emulator reads so, and a table of
    # overlays for a program that has none.
    def test_the_elf_file_without_a_block(self):
        elf = Elf(build(ElfFile.LEVELS).elf())
        self.assertEqual((elf.section(".rp6.memory").entry, len(elf.section(".rp6.memory").data) % 24), (24, 0))
        self.assertEqual([(row["name"], row["region"], row["holder"]) for row in elf.overlays()], [
            ("level", True, None), ("castle", False, 0), ("cave", False, 0)])
        self.assertIsNone(Elf(build("reset: nop").elf()).section(".rp6.overlays"))
        # catches: a sentinel in XRAM written as an address of RAM, or left out of the table of memory.
        program = build(".xram\n .org $400\nflag: .byte 0\n.end\n.region w, at=$400\n.overlay o, in=w, loaded=flag, is=2\n.segment O1\n nop\n.end\n"
                        ".overlay p, in=w, loaded=here\n.segment P1\n nop\n.end\n.asset \"o\", o.data, p.data\n.segment S1, at=$300\nhere: .byte 0")
        self.assertEqual([row["loaded"] for row in Elf(program.elf()).overlays()[1:]], [(0x10400, 2), (0x300, None)])
        self.assertIn("there while flag = 2", program.memory())

    def test_turns_and_overlaps(self):
        def region(o, p, size="$100"):
            """Two overlays of a region, with what their lines say after in=."""
            return (f".region w, at=$400, size={size}\n.overlay o, in=w{o}\n.segment O1\n .byte [0] * 40\n.end\n"
                    f".overlay p, in=w{p}\n.segment P1\n .byte [0] * 220\n.end\n.asset \"x\", o.data, p.data\n")

        def nested(g, q, more=""):
            """A region g in the region w, beside the overlay o, with overlays p and q that take turns in g."""
            return (f".region w, at=$400, size=$100\n.region g, in=w{g}{more}\n.overlay o, in=w\n.segment O1\n .byte [0] * 40\n.end\n"
                    f".overlay p, in=g\n.segment P1\n .byte [0] * 20\n.end\n.overlay q, in=g{q}\n.segment Q1\n .byte [0] * 9\n.end\n.asset \"x\", o.data, p.data, q.data\n")

        for text, wanted in (
            # catches: overlays that begin or end together refused, or their starts compared; one rounded to the wrong side.
            (region("", ""), None), (region(", end=w.end", ", end=w.end"), None),
            (region(", at=$410", ", at=o.end, align=16", "$200") + " .org $200\n .byte <p", None),
            # catches: overlays that cannot be in memory together, with no word about it: also two whose
            # lines say at most an end=, which one end of the region holds and the other end of it.
            (region(", at=w", ", end=w.end"), "6:1: overlay 'p' overlaps overlay 'o' by 4 bytes at $0424"),
            (region("", ", end=w.end"), "6:1: overlay 'p' overlaps overlay 'o' by 4 bytes at $0424"),
            (region(", end=$4FF", ", end=w.end"), "6:1: overlay 'p' overlaps overlay 'o' by 40 bytes at $04D7"),
            (region("", ", end=w.end", "$200"), None),
            (region(", at=p.end", ", at=$420"), "2:22: overlay 'o' is not inside region 'w', $0400 to $04FF"),
            # catches: an overlay over a segment of its region.
            (".region w, at=$400\n.segment S1, in=w\n .byte [0] * 5\n.overlay o, in=w\n.segment O1\n nop\n.end\n.asset \"o\", o.data",
             "4:1: overlay 'o' overlaps segment 'S1' by 1 byte at $0400"),
            (".region w, at=$400\n.segment S1, in=w\n .byte [0] * 5\n.overlay o, in=w, at=S1.end, align=8\n.segment O1\n nop\n.end\n.asset \"o\", o.data\n"
             " .org $200\n .byte <o, size(w)", None),
            # catches: overlays after the variables that all of them use, refused or put over those.
            (".region w, at=$400\n.segment V1, in=w, init=res\n .res 4\n.overlay o, in=w, at=V1.end\n.segment O1\n nop\n.end\n"
             ".overlay p, in=w, at=V1.end\n.segment P1\n .byte [0] * 3\n.end\n.asset \"o\", o.data, p.data\n.assert o == $404 and p == $404 and size(w) == 7", None),
            # catches: an overlay of the machine over what is always there; two that the ROM loads at one address.
            (".segment MAIN, at=$400\n .byte [0] * 16\n.overlay o\n.segment S1, at=$408\n nop\n.end\n.asset \"o\", o.data",
             "4:1: segment 'o.S1' overlaps 'MAIN' by 1 byte at $0408"),
            (".overlay o\n.segment S1, at=$400\n nop\n.end\n.overlay p\n.segment S1, at=$400\n nop\n.end\n.asset \"o\", o.data, p.data", None),
            (".segment MAIN, at=$300\n nop\n.overlay o, init=rom\n.segment O1, at=$400\n nop\n.end\n"
             ".overlay p, init=rom\n.segment P1, at=$400\n nop\n.end", "8:1: segment 'p.P1' overlaps 'o.O1' by 1 byte at $0400: both are loaded at the start"),
            # catches: a block's parts over each other, as if they took turns too.
            (".overlay o\n.segment S1, at=$400\n nop\n.overlay p\n.segment P1, at=$400\n nop\n.end\n.end\n.asset \"o\", o.S1.data, o.p.data",
             "5:1: segment 'o.p.P1' overlaps 'o.S1' by 1 byte at $0400"),
            # catches: overlays in a region of XRAM that lie over each other, or past its end; such a region
            # over what the .xram lines have there, or kept below $0100 as one of RAM is.
            (".xram\n.region words, at=0, size=300\n.end\n.overlay o, in=words\n.segment O1\n .byte [0] * 40\n.end\n.overlay p, in=words, at=39\n"
             ".segment P1\n .byte [0] * 220\n.end\n.asset \"x\", o.data, p.data", "8:1: overlay 'p' overlaps overlay 'o' by 1 byte at $0027"),
            (".xram\n.region words, at=0, size=41\n.end\n.overlay o, in=words, at=2\n.segment O1\n .byte [0] * 40\n.end\n.asset \"x\", o.data",
             "4:26: overlay 'o' is not inside region 'words', $0000 to $0028"),
            (".xram\n .org 0\nfirst: .byte [0] * 32\n.region words, at=$10, size=64\n.end\n.overlay o, in=words\n.segment O1\n .byte 1\n.end\n.asset \"x\", o.data",
             "4:1: region 'words' overlaps segment 'org_0000' by 16 bytes at $0010"),
            (".xram\n.region words, at=$80\n.end\n.overlay o, in=words\n.segment O1\n .byte [0] * 300\n.end\n.asset \"x\", o.data", None),
            (".xram\n.region words, at=$80, max=$100\n.end\n.overlay o, in=words\n.segment O1\n .byte [0] * 300\n.end\n.asset \"x\", o.data",
             "2:28: region 'words' is too large by 172 bytes (largest overlay 'o'): ends at $01AB, limit $00FF"),
            # catches: a region in a region that lies over what is beside it, or outside of the outer one, or
            # whose overlays lie over each other, with no word about it.
            (nested(", at=o.end", ""), None),
            (nested(", at=o.end, size=32", ", end=g.end", "\n.region h, in=w, end=w.end, size=8"), None),
            (nested("", ""), "3:1: overlay 'o' overlaps region 'g' by 20 bytes at $0400"),
            (nested(", at=o.end", ", end=g.end"), "11:1: overlay 'q' overlaps overlay 'p' by 9 bytes at $0433"),
            (nested(", at=$420", ""), "3:1: overlay 'o' overlaps region 'g' by 8 bytes at $0420"),
            (nested(", at=$4F8", ""), "2:21: region 'g' is not inside region 'w', $0400 to $04FF"),
            (nested(", at=o.end", ", at=g + 16"), "11:1: overlay 'q' overlaps overlay 'p' by 4 bytes at $0438"),
            (nested(", at=o.end", "", "\n.region h, in=w, at=$430, size=8"), "3:1: region 'h' overlaps region 'g' by 8 bytes at $0430"),
        ):
            with self.subTest(text):
                self.assertEqual(errors(text), [wanted] if wanted else [])
        self.assertEqual(build(region(", at=$410", ", at=o.end, align=16", "$200") + " .org $200\n .byte <p").pieces, [(0x200, b"\x40")])
        text = ".region w, at=$400\n.segment S1, in=w\n .byte [0] * 5\n.overlay o, in=w{}\n.segment O1\n nop\n.end\n.asset \"o\", o.data\n .org $200\n .byte <o, size(w)"
        self.assertEqual(build(text.format(", at=S1.end, align=8")).pieces[1], (0x200, b"\x08\x09"))
        self.assertEqual(build(text.replace("at=$400", "at=$400, size=$40").format(", end=w.end, align=16")).pieces[1], (0x200, b"\x30\x40"))
        # catches: a region with no size that is not as large as its largest overlay; an align= with an
        # end= that does not begin at a multiple, or as near to the end as it can; an overlay of the inner region placed by the outer one.
        ends = " .org $200\n .byte <g, size(g), <p, <q"
        self.assertEqual(build(nested(", at=o.end", "") + ends).pieces, [(0x200, b"\x28\x14\x28\x28")])
        self.assertEqual(build(nested(", end=w.end - 3, align=16", "") + ends).pieces, [(0x200, b"\xE0\x14\xE0\xE0")])
        self.assertEqual(build(nested(", at=o.end, align=16", "") + ends).pieces, [(0x200, b"\x30\x14\x30\x30")])

    def test_block_messages(self):
        for text, *wanted in (
            # catches: an .in that makes a segment of a misspelled name, which then lies nowhere.
            (".overlay o\n.segment S1, at=$400\n nop\n.in S2\n nop\n.end\n.end\n.asset \"o\", o.data", "4:1: segment 'S2' is not defined"),
            (".overlay o\n.in S1\n nop\n.end\n.segment S1, at=$400\n.end\n.asset \"o\", o.data",),  # its line can come later
            (".segment S1, at=$400\n.overlay o\n.in S1\n nop\n.end\n.segment S2, at=$500\n nop\n.end\n.asset \"o\", o.data",),  # or be outside
            # catches: an .in outside of every overlay that makes a segment, which a block of that name then meets.
            (".overlay o\n.segment C, at=$400\n nop\n.end\n.asset \"o\", o.data\n.in C\n nop\n.end", "6:1: segment 'C' is not defined"),
            # catches: a segment of an inner block and one around it under one name, of which an .in further in means one.
            (".overlay o\n.segment S1, at=$400\n nop\n.overlay p\n.in C\n iny\n.end\n.segment P1, at=$500\n nop\n.end\n.segment C, at=$300\n.end\n"
             ".asset \"o\", o.data, o.p.data\n.segment C, at=$200\n rts", "13:13: overlay 'o' is not one run of bytes: gap at $0301"),
            # catches: the bytes of parts that do not follow each other, joined as if they did.
            (".overlay o\n.segment S1, at=$400\n nop\n.segment S2, at=$410\n nop\n.end\n.asset \"o\", o.data",
             "7:13: overlay 'o' is not one run of bytes: gap at $0401"),
            (".region w, at=$400\n.overlay o, in=w\n.segment O1\n nop\n.end\n.overlay p, in=w\n.segment P1\n nop\n.end\n .org $200\n .byte w.data\n.asset \"x\", o.data, p.data",
             "11:8: region 'w' has no bytes of its own: they are in overlay 'o'"),
            # A sentinel can be any byte, also one that comes with the overlay or that goes when it comes.
            (".region w, at=$400\n.overlay o, in=w, loaded=o.flag\n.segment O1\nflag: .byte 1\n.end\n.asset \"o\", o.data",
             ),
            (".region w, at=$400\n.overlay o, in=w, loaded=flag, is=3\n.segment O1\n nop\n.end\n.asset \"o\", o.data",
             "2:26: symbol 'flag' is not defined"),
            (".region w, at=$400\n.overlay o, in=w, loaded=flag, is=300\n.segment O1\n nop\n.end\n.asset \"o\", o.data\n .org $200\nflag: .byte 0",
             "2:35: byte must be in range(0, 256), not 300"),
            # catches: a value with no byte to compare it with, and the pair of both, which is no form of it.
            (".overlay o, is=3\n.end", "1:16: 'is=' not allowed without 'loaded='"),
            (".overlay o, loaded=(flag, 3)\n.end", "1:20: invalid syntax: '(flag, 3)'"),
            (".overlay o, loaded=flag, is=\n.end", "1:29: expected a value after 'is='"),
            # catches: a sentinel in XRAM refused.
            (".xram\n .org $400\nflag: .byte 0\n.end\n.region w, at=$400\n.overlay o, in=w, loaded=flag\n.segment O1\n nop\n.end\n.asset \"o\", o.data",),
            (".xram\n.region w, at=$400\n.end\n.overlay o, in=w, loaded=p.flag\n.segment O1\n .byte 0\n.end\n.overlay p, in=w\n.segment P1\n"
             "flag: .byte 1\n.end\n.asset \"o\", o.data, p.data", ),
            (".overlay o, loaded=5\n.end", "1:20: invalid syntax: '5'"), (".overlay o, loaded=(f)\n.end", "1:20: invalid syntax: '(f)'"),
            # catches: a block that takes in the rest of the file.
            (".overlay o, loaded=flag\n.segment S1, at=$400\nflag: nop", "1:1: '.overlay' was never closed"),
            (".overlay 5\n.end", "1:10: invalid syntax: '5'"), (".overlay 5", "1:10: invalid syntax: '5'"),
            # catches: a part with no place of its own put somewhere.
            (".overlay o\n.segment S1\n nop\n.end\n.asset \"o\", o.data", "2:1: segment 'o.S1' has no address in overlay 'o'"),
            (".overlay o, end=$400, align=4\n.segment S1, at=$400\n nop\n.end\n.asset \"o\", o.data",
             "2:17: segment 'o.S1' is not inside overlay 'o', $03FC to $03FC", "5:13: overlay 'o' is not one run of bytes: gap at $03FC"),
            (".overlay o, align=4\n.segment S1, at=$400\n nop\n.end\n.asset \"o\", o.data", "1:19: 'align=' not allowed for overlay 'o', which has no address"),
            (".region w, at=$400\n.overlay o, in=w, align=0\n.segment O1\n nop\n.end", "2:25: alignment must be in range(1, 65537), not 0"),
            (".overlay o, in=w\n.region w, at=$400\n.segment S1\n nop\n.end", "1:16: region 'w' is not defined"),
            (".overlay o\n.region w, at=$400\n.segment S2, at=$500\n.end\n.segment S1, in=w\n nop", "5:17: region 'w' is not defined"),
            (".overlay o\n.segment S1, at=$400\nv: .byte 1\n.end\n .byte o.w, v\n.asset \"o\", o.data",
             "5:8: overlay 'o' has no attribute 'w'", "5:13: symbol 'v' is out of scope: defined on line 3 in overlay 'o'"),
            # catches: bytes that are in no ROM, in a block of which others are, or in one inside it.
            (".overlay o\n.segment S1, at=$400\n nop\n.segment S2, at=$410\n nop\n.end\n.asset \"o\", o.S1.data", "4:1: segment 'o.S2' has bytes that are kept nowhere"),
            (".overlay o\n.segment S1, at=$400\n nop\n.overlay p\n.segment P1, at=$410\n nop\n.end\n.end\n.asset \"o\", o.S1.data",
             "4:1: overlay 'o.p' has bytes that are kept nowhere"),
            (".region w, at=$400, end=$410\n.segment S1, in=w\n .byte [0] * 17", "1:25: region 'w' is too large by 1 byte: 17 bytes, limit 16"),
            (".region w, at=$400, end=$410, size=8\n.segment S1, in=w\n nop", "1:36: 'size=' not allowed with 'at=' and 'end='"),
            #
            (".region w, at=$400\n.overlay o, in=w, loaded=p.flag\n.segment O1\n nop\n.end\n.overlay p, in=w\n.segment P1\n"
             "flag: .byte 1\n.end\n.asset \"o\", o.data, p.data", ),
            # catches: a label of a block that its name and a dot never reach, because the overlay has that word.
            (".overlay o\n.segment S1, at=$400\nstart: nop\ndata = 7\n.namespace n\nend: nop\n.end\n.end\n.asset \"o\", o.data",
             "4:1: cannot use attribute 'data' of overlay 'o' as a symbol"),
            # catches: a place of a block that the lines outside of it cannot name, or that they make; a label
            # of such lines that becomes a name of the block.
            (".overlay o\n.region w, at=$400\n.segment S1, at=$500\n nop\n.end\n.overlay p, in=o.w\n.segment P1\n nop\n.end\n"
             ".segment S2, at=o.S1.end\n nop\n.in o.S1\nmore: nop\n.end\n.asset \"o\", o.data, p.data\n.assert p == $400 and S2 == $502 and more == $501",),
            (".overlay o\n.segment S1, at=$400\n nop\n.end\n.in o.S1\nmore: nop\n.end\n.asset \"o\", o.data\n.assert o.more", "9:9: overlay 'o' has no attribute 'more'"),
            (".overlay o\n.segment S1, at=$400\n nop\n.end\n.in o.S2\n nop\n.end\n.asset \"o\", o.data", "5:5: segment 'o.S2' is not defined"),
        ):
            with self.subTest(text):
                self.assertEqual(errors(text), [*wanted])
        # catches: an .in of a block that makes a segment of its own, or finds none, when the .segment line
        # is outside of the block and further down: in the next block, the one of the first; lines of two
        # blocks in the order of the blocks and not of the source.
        later = (".for D in (5, 4)\n.overlay o{D}\n.segment S1, at=$400\n nop\n.in C\n .byte D\n.end\n.end\n.asset f\"o{D}\", o{D}.data\n.end\n"
                 "LATER\nlast: inx\n")
        program = build(later.replace("LATER", ".segment C, at=$300"))
        self.assertEqual((program.pieces, program.assets(), size_of(program, "C")), ([(0x300, b"\5\4\xE8")], {"o5": b"\xEA", "o4": b"\xEA"}, 3))
        # catches: the texts of a block in a segment that the block does not have, or put in the block.
        program = build(TEXTS + ".overlay o\n.segment S1, at=$400\n texts \"hi\"\n.end\n.asset \"o\", o.data\n texts \"yo\"\n.segment TEXTS")
        self.assertEqual((program.pieces, program.assets()), ([(0x200, b"\5\2hi\0yo\0")], {"o": b"\2\2"}))
        # catches: a constant of -D that is not the one of the block of the same name.
        block = ".overlay o\n{}\n.segment S1, at=$400\n .byte V\n.end\n.asset \"o\", o.data"
        with self.assertRaises(rp6asm.BuildError) as raised:
            build(block.format("V = 5"), **{"o.V": 4})
        self.assertEqual(str(raised.exception), "t.asm:2:1: error: symbol 'V' is already defined by -D")
        self.assertEqual(build(block.format(""), V=4).assets(), {"o": b"\4"})
        self.assertEqual(build(block.format("W = 5"), V=4).assets(), {"o": b"\4"})
        self.assertEqual(build(block.format("V = 5"), V=4).assets(), {"o": b"\5"})
        self.assertEqual(build(block.format(".weak\nV = 5\n.end"), **{"o.V": 4}).assets(), {"o": b"\4"})
        self.assertEqual(build(block.format(".weak\nV = 5\n.end")).assets(), {"o": b"\5"})

    # catches: a file with .once that the program has already, in a block too; a block whose own line cannot name its label; a region of XRAM in a block that
    # is the same one in every block, or that the block reaches down to in RAM.
    def test_a_block_has_its_own(self):
        with tempfile.TemporaryDirectory() as folder:
            with open(os.path.join(folder, "lib.asm"), "w") as f:
                f.write(".once\n.in LIB\n .byte V\n.end\n")
            program = rp6asm.Program(folder)
            program.source("V = 1\n.segment S1, at=$300\n.segment LIB, at=$380\n.include \"lib.asm\"\n.include \"lib.asm\"\n.for D in (5, 4)\n"
                           ".overlay o{D}, loaded=o{D}.flag, is=D\nV = D\n.in S1\nflag: .byte 0\n.end\n.segment S2, at=$400\n .byte V\n"
                           ".include \"lib.asm\"\n.include \"lib.asm\"\n.xram\n.region words, at=6 - D, size=1\n.end\n.overlay xo, in=words\n"
                           ".segment X1\n .byte V\n.end\n.asset f\"o{D}\", o{D}.data, xo.data\n.end\n.end\n", "t.asm")
            self.assertEqual((program.build().pieces, program.assets()), ([(0x300, b"\0\0"), (0x380, b"\1")], {"o5": b"\5\5", "o4": b"\4\4"}))
        found = {row["name"]: row for row in Elf(program.elf()).overlays()}
        self.assertEqual([found[name]["loaded"] for name in ("o5", "o4")], [(0x300, 5), (0x301, 4)])
        index = [*found]
        self.assertEqual([(found[name]["overlay"], found[name]["holder"], found[name]["start"]) for name in ("o5.words", "o5.xo", "o4.xo")], [
            (index.index("o5"), None, 1), (index.index("o5"), index.index("o5.words"), 1), (index.index("o4"), index.index("o4.words"), 2)])
        self.assertEqual(found["o4.words"]["xram"], True)
        self.assertEqual((found["o5"]["start"], found["o5"]["end"]), (0x400, 0x401))  # the block is its parts in RAM
        self.assertIn("o5.words, a region\n", program.memory())
        self.assertIn("$0001-$0001       1               0    xo, an overlay, init=data", program.memory())

    # catches: an overlay that only its own .end closes, taken for one of the machine; names of its
    # block that the rest of the program sees.
    def test_a_block_in_a_region(self):
        program = build(".region w, at=$400\n.overlay o, in=w\nV = 3\n.segment S1\nl: .byte V\n.segment S2\n .byte 2\n.end\n"
                        ".overlay p, in=w\n.segment P1\n .byte 9\n.end\n.asset \"o\", o.data, p.data\n .org $200\nreset: lda o.l\n .byte o.V, size(o)")
        self.assertEqual((program.assets(), program.pieces), ({"o": b"\3\2\x09"}, [(0x200, b"\xAD\0\4\3\2")]))

    # catches: where the bytes of an overlay wait, told wrong behind other bytes of the asset.
    def test_where_the_bytes_wait(self):
        text = ".overlay o\n.segment S1, at=$400\n .byte 1, 2\n.overlay p\n.segment P1, at=S1.end\n .byte 3\n.end\n.end\n{}"
        for uses, o, p in (
                (".asset \"o\", 7, o.data, o.p.data", ("o", None, 1, 2), ("o", None, 3, 1)),
                (".asset \"o\", o.p.data, o.data, o.data", ("o", None, 1, 2), ("o", None, 0, 1)),
                # What a function made of them is no place to find them in, and then another one can be.
                (".asset \"o\", o.data[1:], o.data[:1]\n.asset \"p\", o.p.data", None, ("p", None, 0, 1)),
                (".asset \"o\", o.data[:1]\n.asset \"p\", o.p.data, o.data", ("p", None, 1, 2), ("p", None, 0, 1))):
            with self.subTest(uses):
                self.assertEqual({row["name"]: row.get("waits") for row in Elf(build(text.format(uses)).elf()).overlays()}, {"o": o, "o.p": p})
        # The regions of a block have theirs among those of the block.
        text = (".overlay o\n.region w, at=$400, size=$100\n.segment S1, in=w\n .byte 1\n.region g, in=w, at=S1.end\n.segment G1, in=g\n .byte 2\n"
                ".overlay p, in=g, at=G1.end\n.segment P1\n .byte 3\n.end\n.end\n.asset \"p\", o.p.data\n.asset \"o\", o.data")
        program = build(text)
        self.assertEqual(program.assets(), {"p": b"\3", "o": b"\1\2"})
        self.assertEqual({row["name"]: row["waits"] for row in Elf(program.elf()).overlays()}, {
            "o": ("o", None, 0, 2), "o.w": ("o", None, 0, 2), "o.g": ("o", None, 1, 1), "o.p": ("p", None, 0, 1)})

    def test_what_is_kept_nowhere(self):
        region = ".region w, at=$400, size=16\n.segment M1, in=w\n .byte 1, 2\n"
        for text, *wanted in (
            # catches: an overlay that no .asset has, loaded with the program without a word.
            (region + ".overlay o, in=w, end=w.end\n.segment O1\n nop\n.end", "4:1: overlay 'o' has bytes that are kept nowhere"),
            (".overlay o\n.segment O1, at=$400\nreset: nop\n.end", "1:1: overlay 'o' has bytes that are kept nowhere"),
            (".overlay o\n.segment S1, at=$400\n nop\n.overlay p\n.segment P1, at=S1.end\n nop\n.end\n.end\n.asset \"o\", o.data",
             "4:1: overlay 'o.p' has bytes that are kept nowhere"),
            # catches: a with=, which there is not.
            (region + ".overlay o, in=w, end=w.end, with=M1\n.segment O1\n nop\n.end", "4:30: .overlay got an unexpected keyword argument 'with': it takes at=, end=, min=, max=, size=, align=, in=, init=, public=, loaded=, is="),
        ):
            with self.subTest(text):
                self.assertEqual(errors(text), [*wanted])
        with self.assertRaisesRegex(rp6asm.BuildError, "6:9: error: program starts in overlay 'o', which is not loaded at the start"):
            build(".overlay o\n.segment O1, at=$400\nreset: nop\n.end\n.asset \"o\", o.data\nreset = o.reset").rom()
        # catches: overlays with no bytes that take turns, taken for two that the ROM loads at one address.
        program = build(region + ".overlay o, in=w, at=$408\n.segment O1, init=res\n .res 1\n.end\n.overlay p, in=w, at=$408\n.segment P1, init=res\n .res 2\n.end")
        self.assertEqual((program.value("o"), program.value("p")), (0x408, 0x408))


class PlaceValues(unittest.TestCase):
    """The name of a segment, an overlay or a region is its address, and after a dot are .end, .res and .data."""

    CASTLE = (".region level, at=$4000, size=$400\n.overlay castle, in=level\n.segment ROOM\nrun: jmp far\n .byte 9, 9, 9\n.end\n")
    PYTHON = ("import zlib\n"
              "def zipped(data): return zlib.compress(data)\n"
              "def runs(data):\n    out = []\n    for b in data:\n        if out and out[-1][1] == b: out[-1][0] += 1\n        else: out.append([1, b])\n"
              "    return [n for run in out for n in run]\n"
              "def kind(data): return str(type(data) is bytes)\n")

    def bytes_at(self, text, addr=0x300):
        return dict(build(text).pieces)[addr]

    # catches: a name that is no number in one of the places where a label is one.
    def test_the_name_is_the_address(self):
        head = " .org $300\nreset:\n" + self.CASTLE
        for line, want in (
                (" lda castle", "AD0040"), (" lda #<castle", "A900"), (" lda #>castle", "A940"), (" jsr castle", "200040"), (" lda castle+1,x", "BD0140"),
                (".word castle, castle+1, level, castle.ROOM", "0040 0140 0040 0040"), (".byte castle == $4000, castle < 5", "0100"), ("uint16 castle", "0040"),
                (".byte castle - level, castle // 256, castle & 7, -castle + $4001, ~castle & 1", "00 40 00 01 01"), (".if castle == $4000\n nop\n.end", "EA"),
                (".byte >castle.end, size(castle), castle.res, len(castle.data)", "40 06 00 06"), (".byte word(castle)", "0040"), ('.byte f"{castle:X}"', "34303030"),
                ("k = castle\n.word k, k.end", "0040 0640"), ("def f(a): return [a // 256, size(a), len(a.data), a == $4000]\n.byte f(castle)".replace("$", "0x"), "40 06 06 01"),
                (".for p in (castle, level)\n.word p, p.end\n.end", "0040 0640 0040 0044"), (".macro m p\n.word p\n.in {p}.ROOM\n.end\n.end\n m castle", "0040")):
            with self.subTest(line):
                self.assertEqual(self.bytes_at(head + line + "\nfar:\n.asset \"c\", castle.data").hex().upper(), want.replace(" ", ""))
        # Above the overlay and below it.
        for line, want in (
                (".byte isinstance(castle, int), isinstance(level, int), isinstance(castle.ROOM, int)", "01 01 01"), (".byte repr(castle), f'{castle!r}', str([level])", "3136333834 3136333834 5B31363338345D"),
                (".byte {castle: 5}[level], {1: 5}.get(castle, 9), len({castle, level})", "05 09 01"), (".word [p.run for p in [castle]], (castle if castle else level).run", "0040 0040"),
                ("every = [castle]\ndef f(all): return [p.run for p in all]\n.word f(every), [p.ROOM.end for p in every]", "0040 0640")):
            for text in self.CASTLE + line, line + "\n" + self.CASTLE:
                with self.subTest(text):
                    self.assertEqual(self.bytes_at(".org $300\n" + text + "\nfar = 5\n.asset \"c\", castle.data").hex().upper(), want.replace(" ", ""))
        program = build(" .org $300\n.segment M, at=$1000\n nop\n.segment B, end=M\n rts\n.region r, at=$900, max=M\n.segment D, in=r\n .byte 1\n.segment E, at=M + $100\n .byte 2")
        self.assertEqual(program.pieces, [(0x1000, b"\xEA"), (0xFFF, b"\x60"), (0x900, b"\1"), (0x1100, b"\2")])
        self.assertEqual((program.value("M"), program.value("r").end), (0x1000, 0x901))

    # catches: a name that is still its bytes; an attribute that there is not; the place of XRAM read as one of RAM.
    def test_messages_of_a_name(self):
        xram = ".xram\n.segment TILES, at=$50\n .byte 1\n.end\n"
        for text, *wanted in (
                (self.CASTLE + "far:\n.byte castle\n.asset \"c\", castle.data", "8:7: byte must be in range(0, 256), not 16384"),
                (self.CASTLE + "far:\n.asset \"c\", castle\n.asset \"d\", castle.data, level", "8:13: byte must be in range(0, 256), not 16384",
                 "9:26: byte must be in range(0, 256), not 16384"),
                (self.CASTLE + "far:\n.word castle.start\n .word castle.ROOM.start\n .word level.start\n.asset \"c\", castle.data", "8:7: overlay 'castle' has no attribute 'start'",
                 "9:8: segment 'castle.ROOM' has no attribute 'start'", "10:8: region 'level' has no attribute 'start'"),
                (self.CASTLE + "far:\n.byte level.data\n.asset \"c\", castle.data", "8:7: region 'level' has no bytes of its own: they are in overlay 'castle'"),
                (".segment A1, at=B\n nop\n.segment B, at=A1\n rts", "1:1: address of segment 'A1' depends on itself through 'B'"),
                (xram + " lda TILES\n lda TILES.end\n lda #<TILES\n ldx #size(TILES)\n .word TILES", "5:6: 'TILES' is in XRAM", "6:6: 'TILES.end' is in XRAM"),
        ):
            with self.subTest(text):
                self.assertEqual(errors(text), [*wanted])

    # catches: the error of a function that got a name that means nothing, or bytes that are a mistake, told in its place.
    def test_functions_of_what_is_wrong(self):
        parts = ".overlay o\n.segment W, at=$500\n .byte 1\n.segment V, at=$501\n .res 1\n.segment Z1, at=$502\n .byte 2\n.end\n.region r, at=$900\n.asset \"o\", o.W.data, o.Z1.data\n"
        for use, why in (
                ("zipped(nope.data)", "symbol 'nope' is not defined"), ("zipped(nope)", "symbol 'nope' is not defined"), ("zlib.compress(nope.data)", "symbol 'nope' is not defined"),
                ("zipped(o.dat)", "overlay 'o' has no attribute 'dat'"), ("zipped(r.dat)", "region 'r' has no attribute 'dat'"),
                ("zipped(o.data)", "overlay 'o' is not one run of bytes: segment 'o.V' is res at $0501")):
            for text in "c = " + use + "\n" + parts, parts + "c = " + use:
                with self.subTest(text):
                    found, = errors(self.PYTHON + text)
                    self.assertEqual(found.split(": ", 1)[1], why)
                    self.assertEqual(int(found.split(":")[0]), (self.PYTHON + text).split("\n").index("c = " + use) + 1)
        found, = errors(self.PYTHON + "c = zipped(far)\nfar: nop")
        self.assertEqual(found, "2:1: TypeError: a bytes-like object is required, not 'int'")

    # catches: a .data that is not bytes as Python has them, in an expression or in a function; one that is so
    # only below the overlay, or below a constant for it.
    def test_the_bytes(self):
        for uses, want in (
                (".byte castle.data", "4C0603090909"), ("uint8 [*castle.data]", "4C0603090909"), (".byte len(castle.data)", "06"),
                (".byte castle.data[0], castle.data[-1], castle.data[4:], castle.data[1:1]", "4C 09 0909"),
                (".byte [b ^ 1 for b in castle.data]", "4D0702080808"), (".byte bytes(castle.data), sum(castle.data[1:]), 9 in castle.data", "4C0603090909 24 01"),
                (".byte castle.data + b'!', castle.data.hex()[:2], max(castle.data)", "4C0603090909 21 3463 4C"), (".for b in castle.data\n .byte b\n.end", "4C0603090909"),
                (".if castle.data[3] == 9\n nop\n.end\n.byte castle.data == b''", "EA00"), (".byte zlib.compress(castle.data)[:2]", "789C"),
                ("c = castle.data\nd = castle.data[3]\n .byte c, d, len(c)", "4C0603090909 09 06"), (".macro m d\n .byte d, d[3], len(d), runs(d)[:2]\n.end\n m castle.data", "4C0603090909 09 06 014C"),
                (".byte kind(castle.data), runs(castle.data)", "54727565 014C 0106 0103 0309"), (".byte kind(castle.ROOM.data)", "54727565"),
                ("def turned(): return castle.data[::-1]\n .byte turned()", "090909 03064C"), (".byte zipped(castle.data)[:2], zipped(c)[:1]\nc = castle.data", "789C 78"),
                ("texts castle.data, castle.data", "0002 0702"), ("texts castle.data[:2], castle.data + b'!'\nc = castle.data[1:]\n texts c", "0002 0302 0B02"),
                (".for p in castle, castle.ROOM\n texts p.data\n .word p\n.end\n.for d in [castle.data]\n texts d\n.end", "0002 0040 0702 0040 0E02"),
                (".macro m d\n texts d, d[1:]\n.end\n m castle.data", "0002 0702"), ("texts *[p.data for p in (castle, castle)]", "0002 0702"),
                ("def g(p): asm(' texts p.data, 7')\n g castle", "0002 0702"), (".word castle.data[3]", "0900"),
                (".byte sum(len(p.data) for p in every)\nevery = [castle, castle.ROOM]", "0C"), ("every = [castle]\n.byte [len(p.data) for p in every], [size(p) for p in every]", "06 06"),
                ("def g(all): return b''.join(p.data[4:] for p in all)\nevery = [castle]\n.byte g(every), g([castle])", "0909 0909"),
                (".byte {6: 1}.get(len(castle.data), 9), isinstance(len(castle.data), int)", "01 01"),
                ("def g(d):\n    d = bytearray(d)\n    d[0] = 5\n    return d\n.byte g(castle.data[3:]), [g(b'ab')]", "050909 0562")):
            for text in uses + "\n" + self.CASTLE, self.CASTLE + uses + "\n":
                with self.subTest(text):
                    program = build(self.PYTHON + TEXTS + ".segment TEXTS\n .org $300\n" + text + "far = $306\n.asset \"c\", castle.data")
                    self.assertEqual(dict(program.pieces)[0x300].hex().upper(), want.replace(" ", ""))
                    self.assertEqual(program.assets(), {"c": bytes.fromhex("4C0603090909")})

    # catches: bytes of an earlier run or of an earlier layout, where what they are packed to moves what they are about.
    def test_bytes_that_move_what_they_name(self):
        for packing in "castle.data", "runs(castle.data)", "zipped(castle.data)", "[b for b in castle.data]", "zlib.compress(castle.data)":
            for text in (" .org $300\npacked: .byte {}\nfar: rts\n" + self.CASTLE, self.CASTLE + " .org $300\npacked: .byte {}\nfar: rts\n"):
                with self.subTest(packing, text=text[:9]):
                    program = build(self.PYTHON + text.format(packing))
                    plain = program.value("castle.data")
                    self.assertEqual(plain, b"\x4C" + program.value("far").to_bytes(2, "little") + b"\x09\x09\x09")
                    packed = program.pieces[0][1][:-1]
                    if "zl" in packing or "zipped" in packing:
                        packed = zlib.decompress(packed)
                    elif "runs" in packing:
                        packed = b"".join(packed[i + 1 : i + 2] * packed[i] for i in range(0, len(packed), 2))
                    self.assertEqual(packed, plain)
        # catches: a constant that waits for another one in the bytes, kept as it was a round before.
        chain = "".join(f"c{i} = o{i}.data[0]\n" for i in range(4)) + "".join(
            f".overlay o{i}\n.segment S, at=${i + 4}00\n .byte {f'c{i + 1}' if i < 3 else '<last'}\n.end\n" for i in range(4))
        program = build(" .org $300\n" + chain + " .byte c0, c1, c2, c3\nlast: .byte o0.data, o1.data, o2.data, o3.data")
        self.assertEqual(program.pieces, [(0x300, b"\4" * 8)])
        # catches: an .assert or a branch that only the guess of a run is against, told as a mistake.
        text = (".segment N, at=$500, init=data\n nop\n.assert size(packed) > 8\n bne :+\n .byte [0] * (200 - 190 * (size(packed) > 8))\n: rts\n"
                " .org $600\npacked: .byte zipped(N.data)\nrest: nop")
        self.assertEqual(zlib.decompress(build(self.PYTHON + text).pieces[0][1][:-1]), b"\xEA\xD0\x0A" + bytes(10) + b"\x60")

    # catches: the bytes made again for each round of the layout, or the source run again for what needs none of it.
    def test_what_the_bytes_cost(self):
        for uses, want in ((".asset \"c\", castle.data, word(castle), castle.data", (1, 1)), (".byte castle.data, len(castle.data), size(castle)", (1, 1)),
                           (".macro m d\n .byte d\n.end\n m castle.data", (1, 1)), ("c = castle.data\n .byte c", (1, 1)),
                           (".asset \"c\", zipped(castle.data)", (2, 2))):
            with self.subTest(uses), unittest.mock.patch.object(rp6asm.Program, "_begin", autospec=True, side_effect=rp6asm.Program._begin) as begin, \
                    unittest.mock.patch.object(rp6asm.Op, "encode", autospec=True, side_effect=rp6asm.Op.encode) as encode:
                build(self.PYTHON + " .org $300\n" + uses + "\nfar: .byte 1\n" + self.CASTLE.replace("jmp", "lda"))
                self.assertEqual((begin.call_count, encode.call_count), want)

    # catches: bytes that a copy to the address of the overlay does not put where they belong; an error
    # about them where nothing asks for them, or for room behind them.
    def test_one_run_from_the_address_on(self):
        region = ".region w, at=$400\n.overlay o, in=w\n"
        uses = "\n .org $300\n .byte {}"
        for text, want in (
                # Room in front or between, in a region.
                (region + ".segment X1, init=rom\n .res 2\n .byte 1\n.end", "is not one run of bytes: segment 'o.X1' is res at $0400"),
                (region + ".segment X1, init=rom\n .byte 1\n .res 2\n .byte 1\n.end", "is not one run of bytes: segment 'o.X1' is res at $0401"),
                (region + ".segment A1\n .byte 1\n .res 2\n.segment B\n .byte 1\n.end", "is not one run of bytes: segment 'o.A1' is res at $0401"),
                # Behind the bytes it is left out.
                (region + ".segment V\n .res 2\n.segment A1\n .byte 1\n.segment B\n .byte 2\n .res 2\n.end", b"\1\2"),
                (region + ".segment A1\n .byte 1\n.segment B\n .byte 2\n.segment V\n .res 2\n.end", b"\1\2"),
                (region + ".segment V\n .res 2\n.end", b""),
                # One in parts has its address where its bytes begin.
                (".overlay o\n.segment X1, at=$400, init=rom\n .res 2\n .byte 1\n .res 1\n.end", b"\1"),
                (".overlay o\n.segment V, at=$400\n .res 2\n.segment B, at=V.end\n .byte 1\n.end", b"\1"),
                (".overlay o\n.segment A1, at=$400\n .byte 1\n.segment B, at=$402\n .byte 2\n.end", "is not one run of bytes: gap at $0401"),
                (".overlay o\n.segment B, at=$401\n .byte 2\n.segment A1, at=$400\n .byte 1\n.end", b"\1\2"),
                (".overlay o\n.segment A1, at=$400\n .byte 1\n.region r, at=$401\n.segment B, in=r\n .byte 2\n.overlay p, in=r, at=B.end, init=rom\n.segment P1\n .byte 3\n.end\n.end", b"\1\2"),
                (".overlay o\n.segment A1, at=$400\n .byte 1\n.xram\n.segment B, at=$401\n .byte 2\n.end\n.end",
                 "is not one run of bytes: segment 'o.A1' is in RAM and segment 'o.B' in extended RAM"),
                (".overlay o\n.segment V, at=$500\n .res 1\n.xram\n.segment B, at=$401\n .byte 2\n.end\n.end", b"\2"),
        ):
            kept = "".join(f", o.{name}.data" for name in ("A1", "B") if f".segment {name}" in text)
            with self.subTest(text):
                build(text + uses.format("5" + kept))  # its segments have theirs
                for use in "o.data", "len(o.data)", "[b for b in o.data]", "zipped(o.data)", "o.data[:1]":
                    if isinstance(want, str):
                        self.assertEqual([e.split(": ", 1)[1] for e in errors(self.PYTHON + text + uses.format(use + kept))], ["overlay 'o' " + want])
                    else:
                        program = build(self.PYTHON + text + uses.format("o.data" + kept))
                        self.assertEqual(program.value("o.data"), want)
                        self.assertEqual(dict(program.pieces).get(0x300, b"")[: len(want)], want)
        # catches: the address of an overlay in the other memory than its bytes.
        program = build(".overlay o\n.segment V, at=$500\n .res 1\n.xram\n.segment B, at=$401\n .byte 2\n.end\n.end\n.asset \"o\", word(o), o.data, size(o), o.res")
        self.assertEqual(program.assets(), {"o": b"\1\4\2\1\1"})
        elf = Elf(program.elf())
        home, = (elf.sections[s.section].name for s in elf.symbols() if s[:3] == ("o", 0x401, 1))
        self.assertEqual(home, "o.B")
        self.assertEqual(build(".overlay o\n.segment S1, at=$500\n nop\n.xram\n.segment B, at=$401\n .byte 2\n.end\n.end\n.asset \"o\", o.S1.data, o.B.data").value("o"), 0x500)

    # catches: bytes that a function packs, told to be kept nowhere; bytes that only an .assert or len() looks at, not told.
    def test_kept_by_their_data(self):
        for uses, kept in (
                (".asset \"a\", zipped(castle.data)", True), (".byte runs(castle.ROOM.data)", True), ("packed = zipped(castle.data)\n.byte packed", True),
                ("packed = zlib.compress(castle.data)\n.byte packed", True), (".byte [b + 1 for b in castle.data]", True), (".for b in castle.data\n .byte b\n.end", True),
                ("all_of = [castle]\n.asset \"a\", all_of[0].data", True), (".asset \"a\", all_of[0].data\nall_of = [castle]", True), (".byte all_of[0].data\nall_of = [castle]", True), (".word [*castle.data]", True),
                (".byte len(castle.data), size(castle)", False), (".assert castle.data[3] == 9", False), (" lda castle", False), (".word castle", False)):
            with self.subTest(uses):
                text = self.PYTHON + " .org $300\n nop\n" + uses + "\nfar:\n" + self.CASTLE
                self.assertEqual([e.split(": ", 1)[1] for e in errors(text)], [] if kept else ["overlay 'castle' has bytes that are kept nowhere"])
        memory = build(self.PYTHON + self.CASTLE + "far = 5\n.asset \"small\", runs(castle.data)").memory()
        self.assertIn("castle, an overlay, init=data, in the asset \"small\"\n", memory)
        # catches: bytes inside others told to be in what has those.
        memory = build(" .org $300\n .byte castle.data\n" + self.CASTLE.replace("9, 9, 9", "D.data") + "far = 5\n.segment D, at=$500, init=data\n .byte 1").memory()
        self.assertIn("castle, an overlay, init=data, in org_0300\n", memory)
        self.assertIn("D, data, in ROOM\n", memory)

    # catches: an endless loop, or bytes that are not its own, for what has itself in it.
    def test_its_own_bytes(self):
        castle = ".region level, at=$4000\n.overlay castle, in=level\n.segment ROOM\n{}\n.end\n.asset \"c\", castle.data"
        for line, want in ((" .byte castle.data", 8), (" .byte 1, castle.data[0]", 11)):
            self.assertEqual(errors(castle.format(line)), [f"4:{want}: overlay 'castle' contains its own bytes"])
        self.assertEqual(errors(castle.format("c = castle.data\n .byte c")), ["5:8: overlay 'castle' contains its own bytes"])
        self.assertEqual(errors(castle.format(" lda #castle.data[1]")), ["4:7: overlay 'castle' contains its own bytes"])
        self.assertEqual(errors(castle.format(" .byte [p.data for p in [castle]]")), ["4:8: overlay 'castle' contains its own bytes"])
        self.assertEqual(build(castle.format(" .byte [len(p.data) for p in [castle]], len(castle.data)")).assets(), {"c": b"\2\2"})
        self.assertEqual(build(castle.format(" .word len(castle.data), size(castle)\n.assert castle.data[0] == 4")).assets(), {"c": b"\4\0\4\0"})
        for line in " .byte sum(each(castle.data)) + 1 & $FF", " .byte [0] * (1 + len(each(castle.data)) % 7)":
            with self.subTest(line):
                text = "def each(data): return [b + 1 for b in data]\n" + castle.format(line)
                self.assertEqual(errors(text), [f"5:2: value still changes after 5 runs of the source: '{line.strip()}'"])

    # catches: a mistake in the lines of the overlay told where its bytes are used, or not at all.
    def test_mistakes_in_the_bytes(self):
        text = self.PYTHON + ".segment N, at=$500, init=data\n lda #nope\n lda #300\n bra $4000\n .org $600\n .byte {}"
        for use in "N.data", "zipped(N.data)", "N.data[2:]":
            with self.subTest(use):
                self.assertEqual(errors(text.format(use)), ["11:7: symbol 'nope' is not defined", "12:7: byte must be in range(0, 256), not 300",
                                                            "13:6: branch target out of range: 15098 bytes, limit 127"])


class Rom(unittest.TestCase):
    """init=rom on a segment and on an overlay."""

    REGION = ".region w, at=$400, size=16\n.segment M1, in=w\n .byte 1, 2\n"

    def rows(self, program):
        return {row["name"]: row["at_start"] for row in Elf(program.elf()).overlays() if not row["region"]}

    # catches: an init=rom on a segment that changes what is loaded, or that is refused where its overlay waits.
    def test_rom_on_a_segment(self):
        self.assertEqual(build(".segment S1, at=$300, init=rom\n .byte 1").pieces, build(".segment S1, at=$300\n .byte 1").pieces)
        self.assertEqual(build(".overlay o, init=rom\n.segment S1, at=$300, init=rom\n .byte 1\n.end").pieces, [(0x300, b"\1")])
        self.assertEqual(build(self.REGION + ".overlay o, in=w, at=M1.end\n.segment S1, init=rom\n .byte 3\n.end").pieces, [(0x400, b"\1\2"), (0x402, b"\3")])
        program = build(".overlay o\n.segment S1, at=$300, init=rom\n .byte 1\n.end\n.asset \"o\", o.data")
        self.assertEqual((program.pieces, program.assets()), ([(0x300, b"\1")], {"o": b"\1"}))
        for text, *wanted in (
            (".segment S1, at=$300, init=rom, init=res", "1:33: keyword argument repeated: init"),
            (".segment S1, at=$300, init=ram\n .byte 1", "1:28: 'init=' must be 'rom', 'data' or 'res', not 'ram'"),
            (".segment S1, at=$300, init=\n .byte 1", "1:28: 'init=' must be 'rom', 'data' or 'res', not ''"),
            (".segment S1, at=$300, rom\n .byte 1", "1:23: invalid syntax: 'rom'"),
            (".segment S1, at=$300, rom=1\n .byte 1", "1:23: .segment got an unexpected keyword argument 'rom': it takes at=, end=, min=, max=, size=, align=, in=, init="),
            (".segment S1, at=$300, init=rom, init=rom\n .byte 1", "1:33: keyword argument repeated: init"),
            (".region w, at=$300, rom", "1:21: invalid syntax: 'rom'"),
        ):
            with self.subTest(text):
                self.assertEqual(errors(text), [*wanted])

    # catches: an init=rom overlay that is not in memory at reset, in RAM or in XRAM; one inside it that
    # does not follow it.
    def test_rom_on_an_overlay(self):
        program = build(self.REGION + ".overlay o, in=w, at=M1.end, init=rom\n.segment O1\n nop\n.end\n"
                        ".overlay p, in=w, at=M1.end\n.segment P1\n rts\n.end\n.asset \"p\", p.data")
        self.assertEqual((program.pieces, program.assets()), ([(0x400, b"\1\2"), (0x402, b"\xEA")], {"p": b"\x60"}))
        self.assertEqual(self.rows(program), {"o": True, "p": False})
        xram = ".xram\n.region xr, at=$100, size=16\n.end\n.overlay o, in=xr, init=rom\n.segment O1\n .byte 7\n.end\n"
        self.assertEqual(build(xram + " nop").pieces, [(0x200, b"\xEA"), (0x10100, b"\7")])
        self.assertEqual(build(".overlay o, init=rom\n.segment O1, at=$300\n nop\n.xram\n.segment X1, at=$20\n .byte 7\n.end\n.end").pieces,
                         [(0x300, b"\xEA"), (0x10020, b"\7")])
        # catches: a block of RAM with nothing but a segment of extended RAM, refused.
        self.assertEqual(build(".overlay o, init=rom\n.xram\n.segment X1, at=$20\n .byte 7\n.end\n.end").pieces, [(0x10020, b"\7")])
        nested = ".overlay o{}\n.segment S1, at=$300\n .byte 1\n.overlay p{}\n.segment P1, at=$310\n .byte 2\n.end\n{}.end\n"
        inner = ".overlay q\n.segment Q1, at=$320\n .byte 3\n.end\n"
        for word in "", ", init=rom":
            program = build(nested.format(", init=rom", word, inner))
            self.assertEqual(program.pieces, [(0x300, b"\1"), (0x310, b"\2"), (0x320, b"\3")])
            self.assertEqual(self.rows(program), {"o": True, "o.p": True, "o.q": True})
        # Only the one inside says it: the other is as it is, and is there in part.
        program = build(nested.format("", ", init=rom", "") + ".asset \"o\", o.data")
        self.assertEqual((program.pieces, program.assets()), ([(0x310, b"\2")], {"o": b"\1"}))
        self.assertEqual(self.rows(program), {"o": True, "o.p": True})
        for text, *wanted in (
            (nested.format("", "", "") + ".asset \"o\", o.data", "4:1: overlay 'o.p' has bytes that are kept nowhere"),
            (".overlay o, rom=1\n.end", "1:13: .overlay got an unexpected keyword argument 'rom': it takes at=, end=, min=, max=, size=, align=, in=, init=, public=, loaded=, is="),
            (".overlay o, rom\n.end", "1:13: invalid syntax: 'rom'"),
            (".overlay o, init=ram\n.end", "1:18: 'init=' must be 'rom', 'data' or 'res', not 'ram'"),
            (".overlay o, init=rom, init=rom\n.end", "1:23: keyword argument repeated: init"),
            # Two that are in memory at reset cannot take turns; one of them can with one that waits.
            (self.REGION + ".overlay o, in=w, at=M1.end, init=rom\n.segment O1\n nop\n.end\n.overlay p, in=w, at=M1.end, init=rom\n.segment P1\n rts\n.end",
             "9:1: segment 'p.P1' overlaps 'o.O1' by 1 byte at $0402: both are loaded at the start"),
            (".overlay o, init=rom\n.segment O1, at=$400\n nop\n.end\n.overlay p, init=rom\n.segment P1, at=$400\n nop\n.end",
             "6:1: segment 'p.P1' overlaps 'o.O1' by 1 byte at $0400: both are loaded at the start"),
            (self.REGION + ".overlay o, in=w, at=M1.end, init=rom\n.segment O1\n nop\n.end\n.overlay p, in=w, at=$408, init=rom\n.segment P1\n rts\n.end",),
        ):
            with self.subTest(text):
                self.assertEqual(errors(text), [*wanted])

    # catches: an overlay that is in memory at reset, refused in an .asset or after .byte, or left out
    # of one of the three.
    def test_rom_and_stored(self):
        program = build(self.REGION + ".overlay o, in=w, end=w.end, init=rom\n.segment O1\n nop\n.end\n.asset \"o\", 5, o.data\n .org $200\n .byte o.data")
        self.assertEqual((program.pieces, program.assets()), ([(0x400, b"\1\2"), (0x40F, b"\xEA"), (0x200, b"\xEA")], {"o": b"\5\xEA"}))

    # catches: a program that is all in an overlay, which the ROM does not load or does not start.
    def test_a_program_in_a_rom_overlay(self):
        program = build(".overlay boot, init=rom\n.segment B1, at=$400\n nop\nreset: rts\n.xram\n.segment X1, at=$30\n .byte 9\n.end\n.end\nreset = boot.reset")
        self.assertEqual(program.pieces, [(0x400, b"\xEA\x60"), (0x10030, b"\x09")])
        rom = program.rom()
        self.assertEqual(rom.data, {0x400: 0xEA, 0x401: 0x60, 0x10030: 9, 0xFFFC: 0x01, 0xFFFD: 0x04})
        self.assertTrue(rom.has_reset_vector())
        self.assertEqual(Elf(program.elf()).entry, 0x401)
        with self.assertRaisesRegex(rp6asm.BuildError, "1:1: error: overlay 'boot' has bytes that are kept nowhere"):
            build(".overlay boot\n.segment B1, at=$400\nreset: rts\n.end")

    # catches: a table of the memory that does not say which overlays are in memory at reset.
    def test_memory(self):
        memory = build(self.REGION + ".overlay o, in=w, at=M1.end, init=rom\n.segment O1\n nop\n.end\n"
                       ".overlay p, in=w, at=$408, init=rom\n.segment P1\n rts\n.end").memory()
        self.assertIn("$0402-$0402       1               5    o, an overlay, init=rom\n", memory)
        self.assertIn("$0408-$0408       1               7    p, an overlay, init=rom\n", memory)


class Assets(unittest.TestCase):
    SEGMENT = "\n.segment r1, at=$3000\nin1: .byte 7, 8\n .org $200\n nop\n"

    def test_parts(self):
        text = """
.region w, end=$4000
.overlay b1, in=w
.segment B
 .byte size(b1)
.segment V, init=res
 .res 3
.end
.overlay b2, in=w
.segment C
 .byte size(b2)
.end
.xram
 .org $20
 .byte b2.data
.end
.for n in range(2)
.asset f"level{n}", n, word(later), [b1.B.data, b1.B.data]
.end
.asset "whole", word(b1.B, ), b1.data, b2.data, "text", b"\\xFF", <later
.org $0200
reset:
later: nop
"""
        p = build(text)
        self.assertEqual(p.assets(), {
            "level0": b"\0\0\2\4\4", "level1": b"\1\0\2\4\4", "whole": b"\xFC\x3F\4\1text\xFF\0"})
        rom = p.rom()
        self.assertEqual(rom.assets, [*p.assets().items()])
        # Neither overlay is loaded in the region.
        self.assertEqual(rom.data, {0x200: 0xEA, 0x10020: 1, 0xFFFC: 0, 0xFFFD: 2})

    def test_a_segment_in_an_asset_is_loaded_too(self):
        p = build('reset: nop\n.segment D, at=$300\n .byte 7\n.asset "d", D.data')
        self.assertEqual((p.assets(), p.rom().data[0x300]), ({"d": b"\7"}, 7))

    def test_a_loop_over_segments(self):
        places = ".segment b1, at=$3000\n.segment b2, at=$4000\n .org $0200\n"
        for loop in (
            ".for r in [b1, b2]\n.in {r}\n .byte [0] * 5\n.end\n .byte size(r)\n.end",
            "rs = [b1, b2]\ndef sizes(): return [size(r) for r in rs]\n .byte sizes()\n.in b1\n .byte [0] * 5\n.end\n.in b2\n .byte [0] * 5\n.end",
        ):
            with self.subTest(loop):
                self.assertEqual(dict(build(places + loop).pieces)[0x200], b"\5\5")
        text = "rs = [b1, b2]\n.for r in rs\n .byte size(r)\n.end\n.in b1\n .byte [0] * 5\n.end\n.in b2\n .byte [0] * 6\n.end\n" + places
        self.assertEqual(dict(build(text).pieces)[0x200], b"\5\6")
        self.assertEqual(dict(build(text.split("\n", 1)[1] + text.split("\n")[0]).pieces)[0x200], b"\5\6")

    def test_a_segment_in_a_string(self):
        text = ('.macro m r\n .byte f"ROM:{r}"\n.end\n.for r in [b1]\n.asset f"{r:X}", r.data\n.end\nreset: m b1\n'
                ".segment b1, at=$3000\n nop")
        p = build(text)
        self.assertEqual((p.assets(), dict(p.pieces)[0x200]), ({"3000": b"\xEA"}, b"ROM:12288"))  # as for a label

    def test_a_long_asset(self):
        p = build('.asset "music", bytes(70000)\n nop')
        self.assertEqual(len(p.assets()["music"]), 70000)

    def test_vectors(self):
        def vectors(text):
            rom = build(text).rom().data
            return bytes(rom.get(a, 0xEE) for a in range(0xFFFA, 0x10000)).hex()
        text = "a1: nop\nreset: nop\nb1: nop\n"
        mine = text.replace("reset", "main")  # for a program that writes the reset vector itself
        self.assertEqual(vectors(text), "eeee0102eeee")
        self.assertEqual(vectors(mine + " .org $FFFA\n .word b1, a1, b1"), "020200020202")
        with open(os.path.join(TOOLS, "rp6asm.inc")) as f:
            library = f.read().replace(".once", "")
        self.assertEqual(vectors(library + text + " .org IRQ_VECTOR\n .word b1"), "eeee01020202")
        self.assertEqual(vectors(library + mine + " .org NMI_VECTOR\n .word b1\n .org RESET_VECTOR\n .word a1"), "02020002eeee")

    def test_in_the_symbols(self):
        text = ".region w, at=$3000\n.segment v, in=w\n .byte [0] * 5\n.struct P\nx: .res 2\ny: .res 1\n.end\n .org $200\np: .res P"
        self.assertEqual({s.name: s[1:4] for s in lines(build(text))}, {
            "w": ("address", 0x3000, 5), "w.end": ("address", 0x3005, None), "w.res": ("define", 0, None),
            "v": ("address", 0x3000, 5), "v.end": ("address", 0x3005, None), "v.res": ("define", 0, None),
            "p": ("address", 0x200, 3)})
        found = names(build(text))
        self.assertEqual([found[n] for n in ("P.x", "P.y", "p.x", "p.y")], [0, 2, 0x200, 0x202])
        self.assertEqual([found.size(n) for n in ("w", "v", "P", "P.x", "p", "p.x")], [5, 5, 3, 2, 3, 2])
        self.assertEqual(names(build(".segment v, at=5")).size("v"), 0)

    def test_memory(self):
        text = """
.segment zp, at=$10, max=$20
 .byte [0] * 4
.region w, end=$4000, min=$3000
.overlay b1, in=w
.segment B1
 .byte [0] * 5
.segment V1, init=res
 .res 2
.end
.overlay b2, in=w
.segment B2
 .byte [0] * 9
.end
.xram
keys: .byte [0] * 32
one: .align 4
 .byte 1
 .align 4
 .byte 2
.namespace n
pic: .byte b2.data
pic_end: .byte 1
.end
.end
.region scr, at=$5001
.region main, at=$5000, holds=(main_code, V)
.segment main_code
 nop
.segment V, init=res
 .res 7
.asset "one", b1.data, main_code.data
 .org $FFFE
 .word 0
 .org $0200
 nop
"""
        self.assertEqual(build(text).memory(), """\
RAM            data     res    left
$0000-$000F                      16  (free)
$0010-$0013       4              12  zp, rom
$0014-$00FF                     236  (free)
$0100-$01FF                          (the stack)
$0200-$0200       1                  org_0200, rom
$0201-$3FF6                   15862  (free)
$3FF7-$3FFF                    4087  w, a region
$3FF7-$3FFD       5       2    4089    b1, an overlay, init=data, in the asset "one"
$3FF7-$3FFB       5                      B1, data
$3FFC-$3FFD               2              V1, res
$3FF7-$3FFF       9            4087    b2, an overlay, init=data, in org_0000
$3FF7-$3FFF       9                      B2, data
$4000-$4FFF                    4096  (free)
$5000-$5007                          main, a region
$5000-$5000       1                    main_code, rom, also in the asset "one"
$5001-$5007               7            V, res
$5001                                scr, a region
$5008-$FEFF                   44792  (free)
$FFFE-$FFFF       2                  org_FFFE, rom

XRAM           data     res    left
$0000-$002E      47                  org_0000, rom
$002F-$FFFF                   65489  (free)

Assets         data
                  6                  one
""")
        # What is left of a region with size= is what each overlay can grow, and without a limit nothing says it.
        text = (".region w, at=$4000{}\n.overlay b1, in=w\n.segment B1\n .byte [0] * 32\n.end\n.overlay b2, in=w\n.segment B2\n .byte [0] * 16\n.end\n"
                ".asset \"a\", b1.data, b2.data")
        for limit, left in ((", size=$100", ["224", "224", "240"]), (", max=$4100", ["224", "224", "240"]), ("", ["", "", ""])):
            rows = [row for row in build(text.format(limit)).memory().splitlines() if ", a" in row]
            self.assertEqual([row[27:35].strip() for row in rows], left)

    def test_what_is_left_of_a_region(self):
        """The bytes of its room that hold nothing: what lies beside another counts with it, what takes turns once, and a region in it with all its bytes."""
        def overlay(name, size, place):
            return f".overlay {name}, {place}\n.segment S{name}\n .byte [0] * {size}\n.end\n.asset \"{name}\", {name}.data\n"

        beside = ".region one, in=w\n.segment T1, in=one\n .byte [0] * 10\n.region two, in=w, at=one.end\n"
        for text, left in (
            (beside + ".segment T2, in=two\n .res 20", ["70", "70", "70"]),
            (overlay("o1", 30, "in=w") + overlay("o2", 50, "in=w"), ["50", "70", "50"]),
            (".region one, in=w, size=50\n.segment T1, in=one\n .byte 1\n", ["50", "49"]),
            (beside + overlay("o1", 30, "in=two") + overlay("o2", 50, "in=two"), ["40", "40", "40", "60", "40"]),
            (".segment T1, in=w\n .byte [0] * 10\n" + overlay("o1", 30, "in=w, at=T1.end") + overlay("o2", 50, "in=w, at=T1.end")
             + overlay("o3", 20, "in=w, end=w.end"), ["20", "40", "20", "20"]),
        ):
            with self.subTest(text):
                rows = [row for row in build(".region w, at=$4000, size=100\n" + text).memory().splitlines() if ", a" in row]
                self.assertEqual([row[27:35].strip() for row in rows], left)

    def test_several_programs(self):
        first = build(".asset \"help\", 1\nreset: nop")
        second = build(" .org $5000\n rts\nreset: rts\n.asset \"b\", 2")
        rom = first.rom(second)
        self.assertEqual(rom.data, {0x200: 0xEA, 0x5000: 0x60, 0x5001: 0x60, 0xFFFC: 0, 0xFFFD: 2})
        self.assertEqual(rom.assets, [("help", b"\1"), ("b", b"\2")])
        for text, want in (
            (" nop", "t.asm:1:2: error: segment without a name overlaps another program in the ROM at $0200"),
            (".segment b, at=$1FF\n nop\n rts\n .org $5002\nreset: nop",
             "t.asm:3:2: error: segment 'b' overlaps another program in the ROM at $0200"),
            ('.asset "HELP", 1', "t.asm:1:8: error: asset 'HELP' is already defined in another program in the ROM"),
            (" .org $FFFC\n .word 5", "t.asm:2:2: error: segment 'org_FFFC' overlaps another program in the ROM at $FFFC"),
        ):
            with self.subTest(text):
                other = build(text)
                for _ in range(2):  # the mistake does not stay in the program
                    with self.assertRaises(rp6asm.BuildError) as raised:
                        first.rom(other)
                    self.assertEqual(str(raised.exception), want)
                other.assets()
        with self.assertRaisesRegex(TypeError, "expected a Program, not 'list'"):
            first.rom([second])

    def test_messages(self):
        for text, want in (
            ('.asset "a"', "1:1: .asset missing required argument: 'content'"),
            (".asset r1, 1" + self.SEGMENT, "1:8: expected a string, not segment 'r1'"),
            ('.asset " a", 1', "1:8: asset name must be 1 to 255 ASCII characters without a space at either end, not ' a'"),
            ('.asset "h", 1\n.asset "H", 2', "2:8: asset 'H' is already defined on line 1"),
            ('.asset "a", b', "1:13: symbol 'b' is not defined"),
            ('.asset "a", file("no.bin")', "1:13: No such file or directory: 'no.bin'"),
            ('.asset "a", file(5)', "1:13: file() expected a string, not 'int'"),
            ('.asset "a", word(70000)', "1:13: word must be in range(0, 65536), not 70000"),
            ('.asset "a", go\n.xram\n .byte [0] * 256\ngo: .byte 1\n.end', "1:13: byte must be in range(0, 256), not 256"),
            ('.asset "a", r1\n.xram\n.segment r1, init=data\n .byte 1\n.end', "3:1: segment 'r1' has bytes that are kept nowhere"),
            ('.asset "a", w.dat\n.region w, at=5', "1:13: region 'w' has no attribute 'dat'"),
            ('.asset "a", r1' + self.SEGMENT, "1:13: byte must be in range(0, 256), not 12288"),
        ):
            with self.subTest(text):
                found = errors(text)
                self.assertEqual(len(found), 1, found)
                self.assertTrue(found[0].startswith(want), f"{found[0]!r}\nis not {want!r}")


class Structs(unittest.TestCase):
    TEXT = """
.struct Point
x: .res 1
y: .res 1
.end
.struct Enemy
pos: .res Point
name: .res 8
.union
.struct
hp: .res 2
 .res 1
mp: .res 1
.end
raw: .res 8
.end
.struct inner
a: .res 3
b: .res 2
.end
.end
"""

    def test_fields(self):
        text = self.TEXT + (
            " .byte Point.y, size(Point), Enemy.pos.y, Enemy.name, Enemy.hp, Enemy.mp, Enemy.raw, Enemy.inner.b, size(Enemy)\n"
            "def f(e): asm(' .word e.mp')\n f boss\n lda boss.pos.x,x\n ldy #size(Enemy.name)\n .byte size(boss)\n"
            "def g(): return Enemy.name + Enemy.inner.b\n .byte g()\n.segment V, at=$212\nboss:\nother: .res Enemy")
        data = code(text)
        self.assertEqual(data[:9].hex(), "0102" "01020a0d0a1517")
        self.assertEqual(data[9:18].hex(), "1f02" "bd1202" "a008" "1717")
        self.assertEqual(len(data), 18)

    def test_several(self):
        text = ".struct Ball\nx: .res 1\ny: .res 2\n.end\n.struct Game\ntwo: .res 2 * Ball\nk: .res 1\n.end\nN = 4\n"
        self.assertEqual(code(text + " .byte Ball * N == 12, Game.k, b1.y - b1, size(b1), b2 - b1\n.segment V\nb1: .res Ball * N\nb2:")[1:5], b"\6\1\x0C\x0C")

    def test_names_that_python_has(self):
        text = ".struct Q\npad: .res 1\nreal: .res 1\nto_bytes: .res 2\n.end\n.struct R\nz: .res 2\nq: .res Q\n.end\n"
        self.assertEqual(code(text + "def f(e): return e.q.real, e.q.to_bytes\n .byte f(R), R.q.real"), b"\3\4\3")

    def test_a_struct_in_the_symbols(self):
        found = names(build(self.TEXT + "v: .res Point\nw: .res Enemy * 2"))
        self.assertEqual((found["Point.y"], found["v.y"], found["Enemy.inner.b"]), (1, 0x201, 21))
        self.assertEqual((found["w.pos.y"] - found["w"], found.len("w")), (1, 2))

    def test_messages(self):
        for text, *wanted in (
            (".struct P\nq: .byte 1\n .org 5\n.end", "2:4: expected a field in '.struct'", "3:2: expected a field in '.struct'"),
            (".struct P\nq: .res 1\nq: .res 1\n.end", "3:1: field 'q' is already defined"),
            (".struct P\n.region w, at=5\n.segment v, at=5\n.asset 'a', 1\n.in v\n.end\n.end", *(f"{n}:1: expected a field in '.struct'" for n in (2, 3, 4, 5))),
            (".struct P\nq: .res 1\n.end\n .res P+3", "4:7: TypeError: unsupported operand type(s) for +: 'struct' and 'int'"),
            (".struct P\nq: .res 1\n.end\n .res P, 3\n .byte P*3", "4:10: .res takes 1 argument but 2 were given",
             "5:8: expected an integer, not struct '(P * 3)'"),
            (".struct P\nq: .res L\n.end\nL = l1\nl1:", "2:9: symbol 'L' is used before its definition"),
            (".struct\n.end", "1:8: expected a struct after '.struct'"),
            (".struct P\nq: .res 1\n.end\n.in V\nv: .res P\n.end\n lda v.w\n lda P\n lda P.w\nw: lda w.q\n.segment V",
             "7:6: struct 'P' has no attribute 'w'", "8:6: expected an integer, not struct 'P'", "9:6: struct 'P' has no attribute 'w'", "10:8: symbol 'w' has no attribute 'q'"),
            (".struct Q\nq: .res P\n.end\n.struct P\n.end", "2:9: symbol 'P' is used before its definition"),
        ):
            with self.subTest(text):
                found = errors(text)
                self.assertEqual(len(found), len(wanted), found)
                for f, w in zip(found, wanted):
                    self.assertTrue(f.startswith(w), f"{f!r}\nis not {w!r}")


class Types(unittest.TestCase):
    """int8 to uint64, and the types as names."""

    def test_values(self):
        for bits in range(8, 65, 8):
            for name, low, high in (f"int{bits}", -(1 << bits - 1), (1 << bits - 1) - 1), (f"uint{bits}", 0, (1 << bits) - 1):
                with self.subTest(name):
                    want = b"".join((v & (1 << bits) - 1).to_bytes(bits // 8, "little") for v in (low, high, 5))
                    self.assertEqual(code(f" {name} {low}, [{high}, [5]]\n .byte size({name})"), want + bytes([bits // 8]))
                    self.assertEqual(errors(f" {name} {low - 1}")[0].split(": ")[1].split(",")[0], f"{name} must be in range({low}")
                    self.assertEqual(errors(f" {name} 1, {high + 1}")[0].split(": ")[1].split(", not")[0], f"{name} must be in range({low}, {high + 1})")
        self.assertEqual(code(" uint16 l, range(2)\nl: uint8 1, [2, [3]]"), b"\6\2\0\0\1\0\1\2\3")
        # catches: a value that Python gives, or one whose size is asked before it is known.
        program = rp6asm.Program()
        program.asm("uint16 five, [6]", five=5)
        self.assertEqual(program.build().pieces, [(0x200, b"\5\0\6\0")])
        self.assertEqual(runs(".if 0\n int32 1, 2\n.end\n .byte e - s\ns: int24 [-1] * n\ne:\nn = 2"), (1, b"\6" + b"\xFF" * 6))

    def test_room(self):
        text = (".struct Ball\nx: .res int16\nname: .res uint8 * 3\nspeed: .res Small\n.end\n.byte size(Ball), size(Ball.x), size(Ball.name), size(a1), size(b1), "
                "b1.speed.v - b1, c1 - a1, d1 - c1\n.segment V\na1: .res int16\nb1: .res Ball\nc1: .res 2 * (int24 * 3)\nd1: .res Small")
        self.assertEqual(code(".struct Small\nv: .res int8\n.end\n" + text), bytes((6, 2, 3, 2, 6, 5, 8, 18)))
        # catches: room without its type, where that is further down.
        for before, after in ("", ""), (" .align 8\n", " .align 8\n"), ("a0: .res 3\n.align n\n", "a2: .res kind * (n - 1)\n"):
            text = (f".segment V, at=$13\n{before}a1: .res B\n{after}b1: .res B * n\nc1: .res kind\n.segment C, at=$300\n .word a1.y, b1[2].y, len(b1), size(b1), size(a1), len(b1[1].z), c1 - b1, size(c1)\n"
                    ".if size(b1[0]) > 2\n nop\n.end\nk = b1[1].y - b1\n .byte k\n{}kind = uint32\nn = e - s\ns: .byte 1, 2, 3\ne:\n")
            defined = ".struct B\nx: .res 1\ny: .res int16\nz: .res uint8 * 2\n.end\nkind = uint32\n"
            below = build(text.format(defined).replace("kind = uint32\nkind", "kind", 1))
            above = build(defined + text.format(""). replace("kind = uint32\n", ""))
            self.assertEqual(below.pieces, above.pieces)
            self.assertEqual(below.pieces[0][1][4:16], bytes.fromhex("0300 0F00 0500 0200 0F00 0400"))
            self.assertEqual({n: names(below).size(n) for n in ("a1", "b1", "c1", "a1.z")}, {"a1": 5, "b1": 15, "c1": 4, "a1.z": 2})
        # The name of a type is a value as others are.
        self.assertEqual(code("kind = uint32\n.macro room t\nl: .res t\n .align 4\n.end\n .byte size(V), str(kind) == \"uint32\"\n.in V\n room kind * 2\n.end\n.segment V"), b"\x0A\1")

    # catches: an array without its type, or an error, where only the layout has the number.
    def test_an_array_as_long_as_a_table(self):
        text = (".struct P\nx: .res 1\ny: .res int16\n.end\n.segment V, at=$10\na1: b1: .res uint8 * {n}\nc1: .res P * {n}\nd1:\n"
                ".segment C, at=$300\nt: .byte 5, 6\nu: .byte size(a1), size(b1), size(c1), c1.y, d1\nk = 2\n")
        for n in "2", "k", "size(t)", "(u - t)":
            with self.subTest(n):
                program = build(text.format(n=n))
                self.assertEqual(program.pieces, [(0x300, bytes((5, 6, 2, 2, 6, 0x13, 0x18)))])
                (unit,) = Dwarf.read(Elf(program.elf()))
                arrays = {die.attributes["name"]: die.attributes["type"] for die in unit.children if die.tag == "variable"}
                self.assertEqual([(arrays[v].attributes["type"].attributes["name"], arrays[v].children[0].attributes["count"]) for v in ("a1", "b1", "c1")],
                                 [("uint8", 2), ("uint8", 2), ("P", 2)])

    # catches: a value of a type in the file as one of which only the size is known, or the other way.
    def test_the_symbols(self):
        program = build(".struct P\nx: .res int16\ny: .res 2\nz: .res int8 * 4\nw: .res uint8 * 1\n.end\na1: int16 -5\nb1: int16 1, 2\n int16 3\nc1: .word 1\nd1: .byte 1, 2, 3\n"
                        "e1: uint8 1\n int16 2\nf1: uint64 1\ng1: uint32 1, 2\nh1: int8 1\n nop\n"
                        ".segment V\ni1: .res uint24\nj1: .res P * 2\nk1: .res 3\nq1: .res P * 0\nl1: .res 2\nm1: .res int8 * 3\nn1: .res int8 * 1\no1: .res P * 1\np1: .res int8 * 0\n")

        def shown(die):
            about = die.attributes
            if die.tag == "array_type":
                return f"{shown(about['type'])}[{die.children[0].attributes['count']}]"
            if die.tag == "base_type":
                self.assertEqual(about["encoding"], 5 if about["name"][:3] == "int" else 7)
                self.assertEqual(about["byte_size"], {"byte": 1, "word": 2}.get(about["name"]) or int(re.sub(r"\D", "", about["name"])) // 8)
            return about["name"]
        (unit,) = Dwarf.read(Elf(program.elf()))
        found = {die.attributes["name"]: shown(die.attributes["type"]) for die in unit.children if die.tag == "variable"}
        self.assertEqual(found, {
            "a1": "int16", "b1": "int16[2]", "c1": "word", "d1": "byte[3]", "e1": "uint8", "f1": "uint64", "g1": "uint32[2]", "h1": "int8",
            "i1": "uint24", "j1": "P[2]", "k1": "byte[3]", "l1": "word", "m1": "int8[3]",
            # catches: an array of one element that is that element.
            "n1": "int8[1]", "o1": "P[1]",
            # catches: one of none that is what comes after it, or nothing at the end of a segment.
            "q1": "P[0]", "p1": "int8[0]"})
        (struct_,) = (die for die in unit.children if die.tag == "structure_type")
        self.assertEqual([shown(die.attributes["type"]) for die in struct_.children], ["int16", "word", "int8[4]", "uint8[1]"])

    def test_messages(self):
        for text, *wanted in (
            (" int8", "1:6: expected a value after 'int8'"), (" int8 int16 5", "1:13: invalid syntax: '5'"),
            (' uint8 "a"', "1:8: expected an integer, not 'str'"), (" int16 b\"ab\"", "1:8: expected an integer, not 'bytes'"),
            (" int8 b\"ab\"", "1:7: expected an integer, not 'bytes'"), (" uint8 b\"ab\"", "1:8: expected an integer, not 'bytes'"), (" .dword 5", "1:2: unknown directive '.dword'"), (" uint8 1.5", "1:8: expected an integer, not 'float'"),
            (" uint8 l\nl:", "1:8: uint8 must be in range(0, 256), not 513"), (" uint8 int8", "1:8: expected an integer, not type 'int8'"),
            (" uint8 S\n.segment S\n nop", "1:8: uint8 must be in range(0, 256), not 513"),
            (" uint64 1 << 70", "1:9: uint64 must be in range(0, 18446744073709551616), not an integer of 71 bits"),
            (".struct P\nq: int8 5\n.end", "2:4: expected a field in '.struct'"),
            # The names mean nothing else.
            ("uint8 = 5", "1:1: cannot use built-in 'uint8' as a symbol"), ("int64:", "1:1: cannot use built-in 'int64' as a symbol"),
            (".macro int8\n.end", "1:8: cannot use built-in 'int8' as a macro"), ("l int8 5", "1:1: expected ':' after 'l'"),
            (".region uint16, at=5", "1:1: cannot use built-in 'uint16' as a symbol"),
            (" .res int16, 5", "1:14: .res takes 1 argument but 2 were given"), (" .res int16.foo", "1:7: type 'int16' has no attribute 'foo'"),
            (".segment V\na1: .res int16\n.segment C\n lda a1.y", "4:6: type 'int16' has no attribute 'y'"),
            (" .byte int8 + 1", "1:8: TypeError: unsupported operand type(s) for +: 'type' and 'int'"),
            # What a function gets as the place of a variable is no number.
            (" lda uint8(5)", "1:6: expected an integer, not 'variable'"), (" .byte int8()", "1:8: int8() takes 1 argument but 0 were given"),
        ):
            with self.subTest(text):
                self.assertEqual(errors(text), wanted)


class StructValues(unittest.TestCase):
    """Ball (160, 90, 2): a value of a struct, which has one for each field."""

    BALL = ".struct Ball\nx1: .res int16\ny1: .res uint8\nv1: .res int8\n.end\n"
    PLAYER = BALL + ".struct Player\nball: .res Ball\ntrail: .res uint8 * 3\nname: .res 5\n .res 1\nhp: .res uint8\n.end\n"

    def test_a_type_needs_no_space(self):
        self.assertEqual(code("n: uint8(3) ; three\np: uint16(1), (2)\n.assert len(p) == 2 and size(n) == 1"), bytes.fromhex("03 0100 0200"))
        self.assertEqual(errors("def f(n):\n    uint8(n)\n f 1")[0], "2:5: 'uint8' in Python code")

    def test_values(self):
        for line, want, count in (
                ("Ball (160, 90, -2)", "A0005AFE", None), ("Ball (1, 2, 3), (4, 5, 6)", "01000203 04000506", 2), ("Ball [(1, 2, 3)]", "01000203", 1),
                ("Ball [(i, i, i) for i in range(1, 4)]", "01000101 02000202 03000303", 3), ("Ball []", "", 0), ("Ball (1, 2, 3), [(4, 5, 6)]", "01000203 04000506", 2),
                ("Ball (s, later, size(s))\nlater = 9", "00020904", None), ("Ball later\nlater = 1, 2, 3", "01000203", None), ("Ball later\nlater = [(s, 2, len(s))] * 2", "00020202 00020202", 2),
                ("T (1, 2, 3)", "01000203", None), ("n.Ball (1, 2)", "0102", None), ("n.Ball (1, 2), (3, 4)", "01020304", 2), ("m2", "01000203", None),
                ("put Ball, (1, 2, 3), (4, 5, 6)", "01000203 04000506", 2), ("put uint16, 5", "0500", 1), ("{kind} (1, 2, 3)", "01000203", None),
                ("pair [1, 2]", "01000200", 2), ("pair 1, 2", "01000200", 2)):
            with self.subTest(line):
                text = (f"{self.BALL}.namespace n\n.struct Ball\na1: .res uint8\nb1: .res uint8\n.end\n.end\nT = Ball\nkind = \"Ball\"\npair = uint16 * 2\n"
                        f".macro put type1, *v\n type1 v\n.end\ndef m2(): asm(' Ball (1, 2, 3)')\n.org $200\ns: {line}\nend1: rts\n")
                program = build(text)
                self.assertEqual(program.pieces, [(0x200, bytes.fromhex(want) + b"\x60")])
                self.assertEqual(size_of(program, "s"), len(bytes.fromhex(want)))
                if count is None:
                    self.assertEqual(len(errors(text + " .byte len(s)")), 1)
                else:
                    self.assertEqual(build(text + "k1 = len(s)").value("k1"), count)
        self.assertEqual(code(self.BALL + " lda s[1].v1\n rts\ns: Ball (1, 2, 3), (4, 5, 6)")[:3], b"\xAD\x0B\2")

    def test_what_is_in_a_struct(self):
        """A struct in parentheses, an array as a list, and for what has no type all that .byte takes, if it fills it."""
        want = "01000203 070809 426F620000 00 64"
        for name in '"Bob\\0\\0"', '["Bob", 0, 0]', 'b"Bob" + bytes(2)', '["Bob", later, later]\nlater = 0':
            with self.subTest(name):
                name, _, more = name.partition("\n")
                self.assertEqual(code(f"{self.PLAYER} Player ((1, 2, 3), [7, 8, 9], {name}, 100)\n{more}"), bytes.fromhex(want))
        # Python has no parentheses around one value.
        one = self.BALL + ".struct One\na1: .res uint8\n.end\n.struct Two\nb1: .res One\n.end\n.struct Box\nc1: .res Ball\n.end\n.struct Row\nd1: .res uint8 * 2\n.end\n.struct None1\n.end\n"
        for line, want in (("One (5)", "05"), ("One (5,)", "05"), ("One (5), (6)", "0506"), ("Two (5)", "05"), ("Two ((5,),)", "05"), ("Box ((1, 2, 3))", "01000203"),
                           ("Box ((1, 2, 3)), ((4, 5, 6))", "01000203 04000506"), ("Row ([1, 2],)", "0102"), ("Row [([1, 2],)]", "0102"), ("None1 ()\n .byte 1", "01")):
            with self.subTest(line):
                self.assertEqual(code(one + line), bytes.fromhex(want))
        # A label without bytes has no value, and only fields that share bytes cannot have one each.
        self.assertEqual(code(".struct S1\na1: .res 1\nb1: .res 1\nend1:\n.end\n S1 (1, 2)"), b"\1\2")
        self.assertEqual(code(".struct S1\na1: .res 1\nend1:\n.end\n S1 (1)"), b"\1")
        self.assertEqual(code(".union U1\n.struct\na1: .res 1\n .res 2\nb1: .res 1\n.end\n.struct\n .res 1\nc1: .res 1\n.end\n.end\n U1 (1, 2, 3)"), b"\1\3\0\2")
        # A struct without a name in another gives its fields to that.
        self.assertEqual(code(".struct S1\na1: .res 1\n.struct\nb1: .res 1\nc1: .res uint16\n.end\n.end\n S1 (1, 2, 3)"), b"\1\2\3\0")

    def test_in_places(self):
        # catches: a struct of an overlay, or of an .optional that only such a line uses.
        program = build(".overlay o\n" + self.BALL + ".segment S, at=$400\nb1: Ball (1, 2, 3)\n.end\n.asset \"o\", o.data\n.org $300\n o.Ball (4, 5, 6), (o.b1.y1, 0, 0)")
        self.assertEqual((program.pieces, program.assets()), ([(0x300, b"\4\0\5\6\2\4\0\0")], {"o": b"\1\0\2\3"}))
        self.assertEqual(code(".optional\n" + self.BALL + "k1 = 5\n.end\n Ball (1, 2, 3)\n.optional\nl1: uint8 5\n.end"), b"\1\0\2\3")
        # catches: another run of the source for what an .if leaves out.
        self.assertEqual(runs(self.BALL + ".if 0\n Ball (1, 2, 3)\n.end\n .byte e - s\ns: Ball [(1, 2, 3)] * n\ne:\nn = 2")[0], 1)

    def test_the_symbols(self):
        (unit,) = Dwarf.read(Elf(build(self.BALL + "a1: Ball (1, 2, 3)\nb1: Ball (1, 2, 3), (4, 5, 6)\n.macro m\n Ball [(1, 2, 3)]\n.end\nc1: m\n nop").elf()))
        found = {die.attributes["name"]: die.attributes["type"] for die in unit.children if die.tag == "variable"}
        self.assertEqual((found["a1"].tag, found["a1"].attributes["name"]), ("structure_type", "Ball"))
        for name, count in ("b1", 2), ("c1", 1):
            self.assertEqual((found[name].attributes["type"].attributes["name"], found[name].children[0].attributes["count"]), ("Ball", count))

    def test_messages(self):
        union = ".union U1\na1: .res uint16\nb1: .res uint8\n.end\n.struct S1\nc1: .res 1\n.union\nd1: .res 1\ne1: .res 1\n.end\n.end\n.struct One\nf1: .res uint8\n.end\n.struct Row\ng1: .res uint8 * 2\n.end\n"
        for line, want in (
                ("Ball (1, 2)", "7: struct 'Ball' takes 3 values but 2 were given"), ("Ball (1, 2, 3), (1, 2, 3, 4)", "18: struct 'Ball' takes 3 values but 4 were given"),
                ("Ball 5", "7: struct 'Ball' takes 3 values but 1 was given"), ("Ball [1, 2, 3]", "7: struct 'Ball' takes 3 values but 1 was given"),
                ("Ball \"abc\"", "7: struct 'Ball' takes 3 values but 1 was given"), ("Ball", "6: expected a value after 'Ball'"),
                ("Ball (1, 300, 3)", "7: uint8 must be in range(0, 256), not 300"), ("Ball (1, \"a\", 3)", "7: expected an integer, not 'str'"), ("Ball (1, nope, 3)", "11: symbol 'nope' is not defined"),
                ("Player ((1, 2), [7, 8, 9], \"Bobby\", 0)", "9: struct 'Ball' takes 3 values but 2 were given"),
                ("Player ((1, 2, 3), [7, 8], \"Bobby\", 0)", "9: field 'Player.trail' takes 3 values but 2 were given"),
                ("Player ((1, 2, 3), [7, 8, 9], \"Bob\", 0)", "9: field 'Player.name' takes 5 bytes but 3 were given"),
                ("One (1, 2)", "6: struct 'One' takes 1 value but 2 were given"), ("Ball (5)", "7: struct 'Ball' takes 3 values but 1 was given"),
                ("Row ([1, 2])", "6: field 'Row.g1' takes 2 values but 1 was given"), ("pair 1, 70000", "10: uint16 must be in range(0, 65536), not 70000"),
                ("pair 1, 2, 3", "2: type '(uint16 * 2)' takes 2 values but 3 were given"),
                # No two fields at one place can both have their value there.
                ("U1 (1, 2)", "5: struct 'U1' has no value: 'U1.b1' is at the same place as 'U1.a1'"), ("S1 (1, 2, 3)", "5: struct 'S1' has no value: 'S1.e1' is at the same place as 'S1.d1'"),
                ("Later (1)\n.struct Later\n.end", "2: symbol 'Later' is used before its definition"), (".struct P1\na1: Ball (1, 2, 3)\n.end", None), (".struct P1\na1: uint8\n.end", None)):
            with self.subTest(line):
                text = self.PLAYER + union + "pair = uint16 * 2\n"
                n = text.count("\n") + 1
                self.assertEqual(errors(f"{text} {line}"), [f"{n}:{want}"] if want else [f"{n + 1}:5: expected a field in '.struct'"])


class Indexes(unittest.TestCase):
    """scores[1], scores[-1] and len(scores)."""

    HEAD = """
.struct Ball
x: .res uint8
speed: .res int16
trail: .res uint16 * 3
pad: .res 5
.end
.struct Player
hp: .res uint8
items: .res uint8 * 4
balls: .res Ball * 2
.end
.segment ZP, at=$10
pointers: .res uint16 * 4
.segment V, at=$1000
scores: .res uint16 * 8
balls: .res Ball * 8
player: .res Player
one: .res Ball
plain: .res 16
.segment C, at=$300
"""
    TAIL = """
vectors: uint16 [1000, 500,
                 250]
bytes: .byte 1, 2, 3
last: uint8 1
five = 5
table = [1, 2, 3]
i = 3
"""

    def first(self, text, size):
        """The first bytes of some lines, with HEAD before and TAIL after."""
        return dict(build(self.HEAD + text + self.TAIL.replace("bytes:", "text:")).pieces)[0x300][:size]

    def same(self, text, other):
        """That two ways to write some lines are the same program."""
        tail = self.TAIL.replace("bytes:", "text:")
        self.assertEqual(build(self.HEAD + text + tail).pieces, build(self.HEAD + other + tail).pieces)

    # catches: an operand with an index that is read as another form, or as another address.
    def test_operands(self):
        for text, other in (
            ("lda scores[1]", "lda scores + 2"), ("lda scores[0]", "lda scores"), ("lda scores[7],x", "lda scores + 14,x"),
            ("lda balls[2].speed", "lda balls.speed + 28"), ("lda balls[2].speed,x", "lda balls.speed + 28,x"), ("sta balls[2].speed,y", "sta balls.speed + 28,y"),
            ("lda balls[2].trail[1]", "lda balls.trail + 30"), ("lda player.items[3]", "lda player.items + 3"),
            ("lda player.balls[1].trail[2]", "lda player.balls.trail + 18"), ("lda (pointers[1]),y", "lda ($12),y"), ("lda (pointers[1],x)", "lda ($12,x)"),
            ("lda (pointers[1])", "lda ($12)"), ("lda pointers[1]", "lda z:$12"), ("lda a:pointers[1]", "lda a:$12"), ("lda z:pointers[3],x", "lda z:$16,x"),
            ("jmp (vectors[1])", "jmp (vectors + 2)"), ("jmp (vectors[1],x)", "jmp (vectors + 2,x)"), ("bbr1 pointers[1], *", "bbr1 $12, *"),
            ("lda #<scores[1]", "lda #<(scores + 2)"), ("lda #>balls[2].speed", "lda #>(balls.speed + 28)"), ("lda scores[1]+1", "lda scores + 3"),
            ("lda scores[-1]", "lda scores + 14"), ("lda scores[-8]", "lda scores"), ("lda balls[-i].trail[-1]", "lda balls.trail + 74"),
            ("lda vectors[-1]", "lda vectors + 4"), ("lda scores[i - 1]", "lda scores + 4"), ("lda vectors[2]", "lda vectors + 4"), ("lda scores[table[1]]", "lda scores + 4"),
            ("lda #size(balls[1])", "lda #14"), ("lda #size(vectors) + size(last)", "lda #7"), ("lda #len(scores) * 2 - 1", "lda #15"), ("lda label: scores[1]", "lda label: scores + 2"),
            (".byte <scores[1], >scores[1], len(vectors), len(balls), len(player.items), len(balls[1].trail)", ".byte 2, $10, 3, 8, 4, 3"),
            (".word scores[1], [balls[1], vectors[1]], Player.balls[1].speed", ".word scores + 2, [balls + 14, vectors + 2], 20"),
            (".byte len(Player.items), Player.items[i], table[1], len(table)", ".byte 4, 4, 2, 3"),
        ):
            with self.subTest(text):
                self.same(text + "\n nop", other + "\n nop")

    def test_where_a_label_works(self):
        for text, other in (
            ("second = balls[1]\nwhole = scores\n lda second.speed\n lda whole[i]\n .byte len(whole)", "lda balls.speed + 14\n lda scores + 6\n .byte 8"),
            (".macro m p\n lda p\n lda p[1],x\n .byte len(p)\n.end\n m scores\n m balls[1].trail", "lda scores\n lda scores+2,x\n .byte 8\n lda balls+17\n lda balls+19,x\n .byte 3"),
            (".macro m p, q=scores[2]\n lda p.speed\n lda q\n.end\n m balls[1]", "lda balls.speed + 14\n lda scores + 4"),
            (".macro m p\n lda {p}\n.end\n m scores[1]", "lda scores + 2"),
            ("def f(p): asm(f' lda p[1].speed\\n lda {p[2].speed}\\n .byte len(p)'); return p[1].trail[i - 1]\nq = f(balls)\n .word q, f(balls)",
             "lda balls+15\n lda balls+29\n .byte 8\n lda balls+15\n lda balls+29\n .byte 8\n .word balls+21, balls+21"),
            ("def f(p: raw): asm(' lda p.value[1]')\n f scores", "lda scores + 2"),
            ("def f(): return scores[1] + len(vectors)\n .word f()", ".word scores + 5"),
            ("both = [scores, balls]\n .word both[1][2].speed", ".word balls + 29"),
            (" .word [scores[n] for n in range(len(scores))]", ".word [scores + 2 * n for n in range(8)]"),
            (".for n in range(len(vectors))\n lda vectors[n]\n.end", "lda vectors\n lda vectors + 2\n lda vectors + 4"),
            (".if len(vectors) == 3 and vectors[1] > vectors\n nop\n.end", "nop"),
            (".assert scores[1] == scores + 2 and len(vectors) == 3\n.if scores[1] is None\n nop\n.end", ""),
            (".namespace n\nt: uint8 1, 2\n.end\n lda n.t[1]\n .byte len(n.t)", "t: uint8 1, 2\n lda t + 1\n .byte 2"),
            (".for n in range(2)\nt: uint8 n, 2, 3\n lda t[2]\n.end", "t: uint8 0, 2, 3\n lda t+2\nu: uint8 1, 2, 3\n lda u+2"),
            ("a1:\n@t: uint8 1, 2\n lda @t[1]\n .byte len(@t)\n: uint8 1, 2\n lda (:-)[1]", "t: uint8 1, 2\n lda t + 1\n .byte 2\nu: uint8 1, 2\n lda u+1"),
            (".res 0\n.in V\nmore: .res uint8 * len(vectors)\nend:\n.end\n .byte len(more), end - more", ".in V\nmore: .res 3\n.end\n .byte 3, 3"),
        ):
            with self.subTest(text):
                self.same(text, other)

    # catches: a field that gives what the assembler keeps under its name.
    def test_a_field_of_any_name(self):
        """In Python lines and functions, for an element and for a label."""
        names = "value pos args settled watched known stand symbols function program answer name scope item index member size_ count".split()
        struct = ".struct Q\nfirst: .res 1\n" + "".join(f"{name}: .res uint8 * 2\n" for name in names) + ".end\n"
        for i, name in enumerate(names):
            with self.subTest(name):
                text = (f"def f(p): return p.{name}, p[1].{name}, p[2].{name}[1] + 1, len(p[1].{name})\n"
                        f"def g(p): asm(f' .word {{p.{name}}}')\n .word f(q)\n g q[1]\n .word [e.{name} for e in (q[0], q[1])]\n"
                        f"class K: b = q[1]\n .word K.b.{name}\none = f(q)\n .word one[1]\n")
                at, size = 0x1001 + 2 * i, 1 + 2 * len(names)
                want = [at, at + size, at + 2 * size + 2, 2, at + size, at, at + size, at + size, at + size]
                for before in (struct + ".segment V, at=$1000\nq: .res Q * 3\n.segment C\n", struct):
                    after = "" if "q:" in before else ".segment V, at=$1000\nq: .res Q * 3\n"
                    self.assertEqual(code(before + text + after), b"".join(w.to_bytes(2, "little") for w in want))
        self.assertEqual(errors("def f(p): return p.x\n f #5"), ["2:4: invalid syntax: '#'"])

    # catches: an index that only Python's own int can be.
    def test_an_index_from_numpy(self):
        try:
            import numpy  # noqa: F401
        except ImportError:
            self.skipTest("needs NumPy")
        text = "import numpy as np\nw = np.arange(3)\n"
        self.same(text + " lda scores[w[1]]\n .word [scores[n] for n in w], scores[w.sum()]", "lda scores + 2\n .word scores, scores + 2, scores + 4, scores + 6")
        self.assertEqual(errors(text + "t: uint8 1, 2\n lda t[w[2]]\n lda t[w / 2]"),
                         ["4:6: IndexError: list index out of range", "5:6: array indices must be integers, not 'ndarray'"])

    def test_an_overlay_and_xram(self):
        text = (".xram\n.segment FAR, at=$100\nxs: .res uint16 * 4\n.end\n.region r, at=$800, size=$100\n.overlay o, in=r\n.segment S\n"
                "t: uint16 1, 2\n lda t[1]\n.end\n.segment D, at=$300\n lda o.t[1]\n .word xs[3], len(xs), len(o.t)\n.asset \"o\", o.data\n")
        program = build(text)
        self.assertEqual(dict(program.pieces)[0x300], bytes.fromhex("AD0208 0601 0400 0200"))
        self.assertEqual(program.bytes("o"), bytes.fromhex("0100 0200 AD0208"))
        self.assertEqual(errors(text + " lda xs[1]"), ["15:6: 'xs' is in XRAM"])
        self.assertEqual(errors(text + " lda o.t[2]"), ["15:6: IndexError: list index out of range"])
        self.assertEqual(errors(text + " lda scores + len(xs)\nscores:"), [])

    def shapes(self, program):
        """What the debugger gets for each variable: its type, the count of an array or None, and the size."""
        (unit,) = Dwarf.read(Elf(program.elf()))
        sizes = {s.name: s.size for s in Elf(program.elf()).symbols()}
        found = {}
        for die in unit.children:
            if die.tag == "variable":
                name, of = die.attributes["name"], die.attributes["type"]
                count = of.children[0].attributes["count"] if of.tag == "array_type" else None
                found[name] = (of if count is None else of.attributes["type"]).attributes["name"], count, sizes[name]
        return found

    # catches: a label that takes in the lines after its own, or that is another thing for len(), size(), an index or the debugger.
    def test_one_statement(self):
        """A label with a type right after it is that one statement, whatever follows."""
        for text, kind, count, size in (
            ("uint16 5", "uint16", None, 2), ("uint16 1, 2, 3", "uint16", 3, 6), ("uint16 [5]", "uint16", 1, 2), ("uint16 []", "uint16", 0, 0),
            ("uint16 table", "uint16", 3, 6), ("uint16 one", "uint16", 1, 2), ("uint16 five", "uint16", None, 2), ("uint16 [1,\n 2, [3,\n 4]]", "uint16", 4, 8),
            ("uint16 [i * i for i in range(30)]", "uint16", 30, 60), ("uint16 range(0)", "uint16", 0, 0), ("uint8 [7]", "uint8", 1, 1), ("uint8 [], 5", "uint8", 1, 1),
            ("int24 -5", "int24", None, 3), ("uint16 t", "uint16", None, 2), ("uint16 [t]", "uint16", 1, 2),
            (".for i in range(30)\n uint16 i\n.end", "uint16", None, 2), (".if later\n uint16 1, 2\n.end", "uint16", 2, 4),
            ("other: uint16 1, 2", "uint16", 2, 4), ("@l: k = 5\n: .assert later\n uint16 1, 2", "uint16", 2, 4),
        ):
            for after in "", " uint16 7\n", " uint16 [8]\n", "@l2: uint16 7\n", " .byte 7\n", " nop\n", "more: uint16 7\n":
                with self.subTest(text, after=after):
                    program = (f"t: {text}\n{after}.byte 9\n.assert size(t) == {size}, str(size(t))\ntable = [1, 2, 3]\none = [1]\nfive = 5\nlater = 1\n")
                    if count is not None:
                        program += f".assert len(t) == {count}, str(len(t))\n"
                    self.assertEqual(self.shapes(build(program))["t"], (kind, count, size))
                    if count:
                        self.assertEqual(errors(program + f".assert t[{count - 1}] == t[-1] == t + {size - size // count}"), [])
                        self.assertEqual([e.split(": ", 1)[1] for e in errors(program + f" .word t[{count}]")], ["IndexError: list index out of range"])
                    elif count is None:
                        self.assertEqual([e.split(": ", 1)[1] for e in errors(program + " .word t[0]\n .word len(t)")],
                                         ["symbol 't' is not subscriptable", "TypeError: object of type 'int' has no len()"])

    def test_one_statement_of_room(self):
        for text, kind, count, size in (
            ("uint8", "uint8", None, 1), ("uint8 * 1", "uint8", 1, 1), ("uint8 * 0", "uint8", 0, 0), ("P * n", "P", 2, 6), ("P", "P", None, 3), ("3", "byte", 3, 4), ("2", "byte", 3, 3),
        ):
            with self.subTest(text):
                program = build(f".struct P\nx: .res uint8 * 3\n.end\nn = 2\n.segment V, at=$10\na1: b1: .res {text}\n .res 1\nc: .res uint8")
                typed = not text.isdigit()
                size = size if typed else int(text) + 1
                self.assertEqual(self.shapes(program)["b1"][2], size)
                self.assertEqual(self.shapes(program).get("a1"), (kind, count, size) if typed else None)  # no size of its own
                if typed:
                    self.assertEqual((int(program.value("a1")), size_of(program, "a1")), (int(program.value("b1")), size))

    # catches: a type for what is not right after the label.
    def test_what_has_no_type(self):
        for text in (".byte 1\n uint8 2", ".align 2\n uint8 2", ".byte []\n uint8 2", ".segment D\n uint8 1\n.segment C\n uint8 2", "nop\n uint8 2"):
            with self.subTest(text):
                found = errors(f".segment D, at=$10\n.segment C, at=$300\nt: {text}\n .word len(t)")
                self.assertEqual([e.split(": ", 1)[1] for e in found], ["TypeError: object of type 'int' has no len()"])

    def test_the_debugger_has_the_same_size(self):
        text = (".segment D, at=$1000\na1: .byte 1\n uint8 2\na2: .word 1, 2\n.byte 3\na3: .byte 1\n .align 16\na4: .word 1\n.org $2000\na5: .byte 1\n.for i in range(3)\n"
                "in_loop: .byte i\n.end\n .byte 2\na6: .byte 1, 2\n nop\na7:\na8: uint32 1\n.in D\n .byte 5\n.end\n.segment R, at=$10\na9: .res 5\n .res uint8\n.segment D\n .byte 1\n")
        program = build(text + "".join(f".assert size(a{i}) == {n}, f'a{i} {{size(a{i})}}'\n" for i, n in enumerate((2, 5, 9, 2, 5, 3, 4, 4, 6), 1)))
        self.assertEqual(self.shapes(program), {
            "a1": ("byte", 2, 2), "a2": ("byte", 5, 5), "a3": ("byte", 9, 9), "a4": ("word", None, 2), "a5": ("byte", 5, 5), "a6": ("byte", 3, 3),
            "a7": ("uint32", None, 4), "a8": ("uint32", None, 4), "a9": ("byte", 6, 6)})
        # catches: a routine, a label in the code, or room that is only an .align without the size that it has.
        text = (".segment D, at=$11, init=res\nbuf: .align 16\n.segment C, at=$300\nreset: jsr draw\ndraw: lda #1\nagain: dec\n bne again\n rts\nnone:\nlast: nop\n"
                "rec: .word 500\n .byte 2, 3\npair: uint16 1, 2")
        sizes = {"buf": 15, "reset": 3, "draw": 2, "again": 4, "none": 0, "last": 1, "rec": 4, "pair": 4}
        program = build(text + "".join(f"\n.assert size({name}) == {size}" for name, size in sizes.items()))
        self.assertEqual({name: names(program).size(name) for name in sizes}, sizes)
        self.assertEqual(names(program).len("pair"), 2)
        for name in "rec", "buf", "draw":
            with self.assertRaisesRegex(KeyError, r"object of type 'int' has no len\(\)"):
                names(program).len(name)

    # catches: a file that ends a label of the file that includes it, or does not end its own.
    def test_files(self):
        with tempfile.TemporaryDirectory() as folder:
            for name, text in (("a.inc", " .byte 1, 2\n"), ("b.inc", " .byte 1\nlast: .byte 2\n"), ("c.inc", " .byte 1\n.segment D\n .byte 2\n"),
                               ("d.inc", ".include \"a.inc\"\nlast: .byte 1\n.include \"a.inc\"\n")):
                with open(os.path.join(folder, name), "w") as f:
                    f.write(text)
            for name, before, last in ("a", 5, None), ("b", 2, 1), ("c", 2, None), ("d", 3, 3):
                with self.subTest(name):
                    program = rp6asm.Program(folder)
                    checks = f".assert size(s) == {before}, str(size(s))\n" + (f".assert size(last) == {last}, str(size(last))\n" if last else "")
                    program.source(f".segment D, at=$1000\n.segment C, at=$300\ns: .byte 0\n.include \"{name}.inc\"\n .byte 3, 4\n{checks}", "t.asm")
                    program.build()
            # One source after another.
            program = rp6asm.Program()
            program.source("s: .byte 1\n", "a.asm")
            program.source(" .byte 2\n.assert size(s) == 1", "b.asm")
            self.assertEqual(program.build().pieces, [(0x200, b"\1\2")])

    def test_an_array_as_long_as_a_table(self):
        for n in "2", "k", "size(t)", "len(t)":
            with self.subTest(n):
                text = f".segment V, at=$10\na1: .res uint16 * {n}\n.segment C, at=$300\n lda a1[1]\n .byte len(a1)\nt: uint8 5, 6\nend:\nk = 2\n"
                self.assertEqual(code(text), bytes.fromhex("A512 02 0506"))
                self.assertEqual(errors(text + " lda a1[2]"), ["9:6: IndexError: list index out of range"])

    # catches: a mistake about an array that has only one element before the layout is done.
    def test_arrays_as_long_as_each_other(self):
        text = ".segment V, at=$10\nv: .res uint8 * (len(w) + 1)\nw: .res uint8 * {}\n.segment C\n .byte len(v), len(w)"
        self.assertEqual(code(text.format("min(5, len(v) + 1)")), b"\6\5")
        settles = "layout never settles: this depends on an address that it moves"
        self.assertEqual(errors(text.format("len(v)")), [f"2:9: {settles}", f"3:9: {settles}"])
        self.assertEqual(errors("t: uint8 1, [0] * len(t)"), ["1:10: layout never settles: this depends on an address that it moves"])
        self.assertEqual(errors("t: uint8 5\n uint8 len(t)"), ["2:8: TypeError: object of type 'int' has no len()"])
        self.assertEqual(errors(".segment V\none: .res uint8\nv: .res uint8 * len(one)"), ["3:9: TypeError: object of type 'int' has no len()"])

    # catches: an array that is never sized, or a second mistake about one whose length has a mistake.
    def test_an_array_that_needs_itself(self):
        self.assertEqual(code("t: uint16 5, t[1], t[3], len(t)"), bytes.fromhex("0500 0202 0602 0400"))
        self.assertEqual(errors("t: uint16 5, t[2]"), ["1:14: IndexError: list index out of range"])
        for text in "v: uint16 nope, 1", ".segment V\nv: .res uint16 * nope\n.segment C, at=$300":
            self.assertEqual([e.split(": ", 1)[1] for e in errors(text + "\n nop\n lda v[1]\n lda #len(v)")], ["symbol 'nope' is not defined"])

    def test_messages(self):
        for value, message in (
            ("scores[8]", "IndexError: list index out of range"), ("scores[-9]", "IndexError: list index out of range"),
            ("vectors[i]", "IndexError: list index out of range"), ("balls[9].speed", "IndexError: list index out of range"),
            ("player.items[-5]", "IndexError: list index out of range"), ("player.balls[1].trail[3]", "IndexError: list index out of range"),
            ("Player.items[4]", "IndexError: list index out of range"),
            ("scores[1.5]", "array indices must be integers, not 'float'"), ('scores["a"]', "array indices must be integers, not 'str'"),
            ("scores[1:2]", "array indices must be integers, not 'slice'"),
            ("one[0]", "symbol 'one' is not subscriptable"), ("plain[0]", "symbol 'plain' is not subscriptable"), ("text[0]", "symbol 'text' is not subscriptable"),
            ("last[0]", "symbol 'last' is not subscriptable"), ("five[0]", "symbol 'five' is not subscriptable"), ("scores[1][0]", "symbol 'scores[1]' is not subscriptable"),
            ("one.speed[0]", "symbol 'one.speed' is not subscriptable"), ("one.pad[0]", "symbol 'one.pad' is not subscriptable"),
            ("Ball[0]", "struct 'Ball' is not subscriptable"), ("uint8[0]", "type 'uint8' is not subscriptable"), ("C[0]", "symbol 'C' is not subscriptable"),
            ("balls[1].foo", "struct 'Ball' has no attribute 'foo'"), ("vectors.foo", "type '(uint16 * 3)' has no attribute 'foo'"),
            ("table[3]", "IndexError: list index out of range"),
            ("len(one)", "TypeError: object of type 'int' has no len()"), ("len(plain)", "TypeError: object of type 'int' has no len()"),
            ("len(text)", "TypeError: object of type 'int' has no len()"), ("len(one.speed)", "TypeError: object of type 'int' has no len()"),
            ("len(balls[1])", "TypeError: object of type 'int' has no len()"), ("len(5)", "TypeError: object of type 'int' has no len()"),
            ("len(Ball)", "TypeError: object of type 'struct' has no len()"),
            ("len(uint8)", "TypeError: object of type 'type' has no len()"),
            ("len()", "TypeError: len() takes exactly one argument (0 given)"), ("len(scores, 1)", "TypeError: len() takes exactly one argument (2 given)"),
        ):
            with self.subTest(value):
                text = self.HEAD + f" lda {value}\n" + self.TAIL.replace("bytes:", "text:")
                self.assertEqual(errors(text), [f"{self.HEAD.count(chr(10)) + 1}:6: {message}"])
        # The mistake is the other index, and the name is the one in the source.
        self.assertEqual(errors("table = [1, 2]\ns: uint16 1, 2\nend: .word s[1] + table[0][1]"), ["3:12: TypeError: 'int' object is not subscriptable"])
        text = (".namespace n\nt: uint8 1, 2\none: uint8 1\ncode: nop\n.end\nsame = n.t\ndef f(p): return p[9]\n.macro m p\n lda p[9]\n.end\n")
        for line, message in (
            (" lda n.t[5]", "12:6: IndexError: list index out of range"), (" lda n.one[5]", "12:6: symbol 'n.one' is not subscriptable"),
            (" lda n.code[5]", "12:6: symbol 'n.code' is not subscriptable"), (" lda same[9]", "12:6: IndexError: list index out of range"),
            (" lda #len(n.one)", "12:7: TypeError: object of type 'int' has no len()"), (" .word f(n.t)", "12:8: IndexError: list index out of range"),
            (" m n.t", "12:4: IndexError: list index out of range"), (" m n.code", "12:4: symbol 'n.code' is not subscriptable"),
        ):
            with self.subTest(line):
                self.assertEqual(errors(text + "\n" + line), [message])
        self.assertEqual(errors(".segment V\nt: .res uint8 * 2\n.segment C\n.for n in t\n nop\n.end")[0].split(": ")[-1], "'int' object is not iterable")
        self.assertEqual(errors(".macro m p\n lda p[2]\n.end\nt: uint8 1, 2\n m t"), ["5:4: IndexError: list index out of range"])

    def test_len_of_the_rest(self):
        """Python's own, and for a list from further down too."""
        text = ("def f(p): return {3: 7}[len(p)]\nn = len(below)\n uint8 f(below), n, len(list(below)), len([t, t, t]), len(range(4)), len(b'ab'), len((t, 2))\n"
                " uint8 list(map(len, [t, \"a\"])), len({1, 2, 3})\nt: uint8 1, 2\nbelow = [1, 2, 3]")
        self.assertEqual(code(text), b"\7\3\3\3\4\2\2\2\1\3\1\2")
        self.assertEqual(code("count: uint8 1, 2\n lda #len(count)"), b"\1\2\xA9\2")

    # catches: an array whose length each run of the source only brings one line further.
    def test_a_chain_of_arrays(self):
        text = "n = len(a0)\n.segment V, at=$10\n" + "".join(f"a{i}: .res uint8 * len(a{i + 1})\n" for i in range(9)) + "a9: .res uint8 * 3\n"
        self.assertEqual(code(text + ".segment C, at=$300\n .byte n, len(a0)"), b"\3\3")


class SegmentTypes(unittest.TestCase):
    """rom, data and res: what a segment has, and how it gets to memory."""

    def types(self, program):
        """The type of each segment in the table of memory, and by the sections of the ELF file."""
        table = {}
        for row in program.memory().split("\n"):
            m = re.match(r"\$.{26}\s+([\w.]+), (rom|data|res)\b", row)
            if m:
                table[m[1]] = m[2]
        found = {s.name.split(".")[-1]: "res" if s.kind == Elf.NOBITS else "data" if s.flags & Elf.LATER else "rom"
                 for s in Elf(program.elf()).sections if s.name.split(".")[-1] in table}
        self.assertEqual(found, table)
        return table

    OVERLAYS = ".region w, at=$1000\n.overlay o, in=w{}\n.segment O1\n .byte 1\n.segment O2\nv: .res 4\n .align 8\n.end\n"

    def test_worked_out(self):
        text = self.OVERLAYS + ".segment V\na1: .res 3\n.segment C\n.byte o.data, o.res, V - C.end\n.xram\n.segment XV\n .res 1\n.segment XC\n .byte 5\n.end\n"
        program = build(text.format("") + ".asset \"o\", o.data")
        self.assertEqual(self.types(program), {"O1": "data", "O2": "res", "V": "res", "C": "rom", "XV": "res", "XC": "rom"})
        # What is room goes after the rest, in extended RAM too.
        self.assertEqual(program.pieces, [(0x200, b"\1\7\0"), (0x10000, b"\5")])
        self.assertIn("       1       7            o, an overlay,", program.memory())
        program = build(text.replace("O1", "O1, init=rom").format(""))
        self.assertEqual(self.types(program)["O1"], "rom")
        self.assertIn((0x1000, b"\1"), program.pieces)
        # Each type can be written where it would be found.
        written = text.replace("O1", "O1, init=data").replace("O2", "O2, init=res").replace("segment C\n", "segment C, init=rom\n")
        self.assertEqual(build(written.format("") + ".asset \"o\", o.data").pieces, build(text.format("") + ".asset \"o\", o.data").pieces)

    # catches: lines before any .segment that are room, in front of the bytes.
    def test_lines_without_a_segment(self):
        self.assertEqual(build("v: .res 2\n.segment C\n .word v").pieces, [(0x200, b"\2\2")])

    # catches: a .res that is zeros, or that makes the rest of its segment room too; code after a .res at the address of the .res.
    def test_room_among_bytes(self):
        text = "reset: lda count\n rts\ncount: .res 2\nmsg: .byte \"hi\"\nbuffer: .res 4\n"
        for start, at in ("", 0x200), (".segment CODE, at=$300\n", 0x300), (".xram\n.segment X1, at=$10\n", 0x10010):
            text = text if at < 0x10000 else text.replace("reset: lda count\n rts", " .byte 1, 2, 3, 4") + ".end\n"
            with self.subTest(start):
                program = build(start + text)
                (first, code), last = program.pieces
                self.assertEqual((first, len(code), last), (at, 4, (at + 6, b"hi")))
                self.assertEqual((program.value("count"), program.value("buffer")), (at + 4 & 0xFFFF, at + 8 & 0xFFFF))
                self.assertEqual(set(program.rom().data) - {0xFFFC, 0xFFFD}, {*range(at, at + 4), at + 6, at + 7})
                self.assertEqual(self.words(program), {"org_0200" if not start else start.split()[-2].strip(","): "rom"})
                self.assertIn("       6       6", program.memory())
        for text, *wanted in (
            (".segment S\n .res size(m)\n .byte 1\n.segment C\nl:\nm: nop",), (".segment S\nl: .byte [0] * (l > m)\n .res 1\n.segment C\nm: nop",),
            (".segment S, init=rom\n .res 1",), (".segment S, init=data\n .res 1",), (self.OVERLAYS.format("") + ".in o.O1\n .res 1\n.end\n.asset \"o\", o.data",),
            (".segment S, init=res\n .byte 1", "2:2: value in res segment 'S'"), (".segment S, init=res\n .res 1\n.in S\n nop\n.end", "4:2: instruction in res segment 'S'"),
            (".segment S, init=bss\n .res 1", "1:18: 'init=' must be 'rom', 'data' or 'res', not 'bss'"),
        ):
            with self.subTest(text):
                self.assertEqual(errors(text), wanted)
        # An init= is what -m says, also of a segment that has none of it.
        for word in "rom", "data", "res":
            self.assertEqual(self.words(build(f".segment S, init={word}\n .res 1")), {"S": word})
        self.assertEqual(errors(" .byte S.data\n.segment S, at=$400, init=data\n .byte 1\n .res 3\n .byte 2\n .res 1"),
                         ["1:8: segment 'S' is not one run of bytes: segment 'S' is res at $0401"])
        self.assertEqual(build(" .byte S.data, size(S), S.res\n.segment S, at=$400, init=data\n .byte 1, 2\n .res 1").pieces, [(0x200, b"\1\2\3\1")])

    # catches: room, or an .align beside it, that shifts or cuts off the values after it, or a type that is lost between them.
    def test_values_of_types_between_room(self):
        text = (".struct Ball\nx: .res uint8\ny: .res uint8\nv: .res int16\n.end\n{}reset: inc trail[1].x\n rts\nball: Ball (160, 90, -2)\n .align 16\n"
                "trail: .res Ball * 3\nafter: Ball (1, 2, 3), (4, 5, later)\nmix: .byte 1\n .res 2\n Ball (7, 8, 9)\n .word ball\n .align 8\n"
                "scores: uint16 [5, 6]\nlast: .res int16\nlater = 6\n")
        want = {0: "ee140460a05afeff", 0x1C: "010203000405060001", 0x27: "07080900040400000005000600"}
        program = build(text.format(".org $400\n") + ".assert trail == reset + 16 and after[1].v == reset + 34")
        self.assertEqual({addr - 0x400: data.hex() for addr, data in program.pieces}, want)
        ball = names(program)
        self.assertEqual([ball.size(name) for name in ("reset", "ball", "trail", "after", "mix", "scores", "last")], [4, 4, 12, 8, 12, 4, 2])
        self.assertEqual([ball.len(name) for name in ("trail", "after", "scores")], [3, 2, 2])
        self.assertEqual([(s.addr, s.size, s.data is None) for s in Elf(program.elf()).sections if s.name == "org_0400"],
                         [(0x400, 8, False), (0x408, 20, True), (0x41C, 9, False), (0x425, 2, True), (0x427, 13, False), (0x434, 2, True)])
        # In an overlay, the room at the end is no part of what is kept.
        part = "b: Ball (1, 2, 3)\n .align 8\nn: uint8 4\nroom: .res Ball\n"
        ball = text.split("{}")[0]
        program = build(f"{ball}.asset \"o\", o.data\n.byte size(o), o.res\n.overlay o, at=$800\n{part}.end")
        self.assertEqual((program.assets(), program.pieces), ({"o": bytes([1, 2, 3, 0, 0, 0, 0, 0, 4])}, [(0x200, b"\x0d\4")]))
        self.assertEqual(errors(f"{ball}.segment S, init=res\nv: .res Ball\nb: Ball (1, 2, 3)"), ["8:4: value in res segment 'S'"])

    # catches: an .align that takes the kind of the lines on one side only, or the zeros of one that nothing needs loaded.
    def test_an_align_is_room_beside_room(self):
        for lines, want in (
            (" .byte 1\n .align 4\n .byte 2", {0x300: "0100000002"}), (" .byte 1\n .align 4", {0x300: "01000000"}), (" .org $301\n .align 4\n .byte 2", {0x301: "00000002"}),
            (" .byte 1\n .align 4\n .res 1", {0x300: "01"}), (" .res 1\n .align 4\nl:\n .align 8\n .byte 2", {0x308: "02"}),
            (" .byte 1\n .align 2\nn = 5\n .align 4\n .res 4\n .align 16\n .byte 2\n .align 2\n .byte 3", {0x300: "01", 0x310: "020003"}),
            (" .res 1\n .align 4", {}), (" .align 4", {}), (" .align 4\n .res 1", {}),
        ):
            with self.subTest(lines):
                self.assertEqual({addr: data.hex() for addr, data in build(" .org $300\n" + lines).pieces}, want)

    # catches: room that moves where a holds= gives the order, or that stays in front of bytes where nothing gives one.
    def test_the_order_of_segments(self):
        lines = (".segment V{0}\nv: .res 2\n.segment A1{0}\n .byte 1\n.segment M1{0}\n .res 1\n .byte 2\n.segment E{0}\n.segment W1{0}\nw: .res 1\n"
                 ".segment B{0}\n .byte 3\n{1}.in RP6ASM\n .byte 4\n.end\n")

        def order(text):
            program = build(text)
            return sorted(("A1", "M1", "B", "V", "W1", "RP6ASM"), key=program.value)

        for text in (lines.format("", ""), ".region r, at=$300\n" + lines.format(", in=r", ".segment RP6ASM, in=r\n"), ".region r, end=$400\n.segment RP6ASM, in=r\n" + lines.format(", in=r", ""),
                     ".segment RP6ASM\n" + lines.format("", "")):
            with self.subTest(text):
                self.assertEqual(order(text), ["A1", "M1", "B", "RP6ASM", "V", "W1"])
        text = ".region r, at=$300, holds=(V, A1, RP6ASM, M1, E, W1, B)\n.segment RP6ASM\n" + lines.format("", "")
        self.assertEqual(order(text), ["V", "A1", "RP6ASM", "M1", "W1", "B"])
        # An empty one stays where it is, as the mark at the end of a table.
        program = build(" .word V, END\n.in T\n .byte 1\n.end\n.in T\n .byte 2\n.end\n.segment V\n .res 1\n.segment T\n.segment END\n.segment C\n .byte <T, 3")
        self.assertEqual(program.pieces, [(0x200, b"\x08\2\6\2\1\2\4\3")])
        # In an overlay with a place too.
        program = build(".overlay o, at=$400\n.segment V\n .res 2\n.segment A1\n .byte 1\n.segment M1\n .byte 2\n .res 1\n.end\n.asset \"o\", o.data, o.res, <o.V")
        self.assertEqual(program.assets(), {"o": b"\1\2\3\3"})

    # catches: a debugger that looks for the bytes of room, or finds a variable in the section of the code before it.
    def test_the_sections_of_both(self):
        text = (".region w, at=$1000\n.overlay o, in=w\n.segment C\nrun: inc n\n rts\nn: .res uint8\nmsg: .byte \"hi\"\nbuffer: .res 3\n.end\n"
                ".overlay p, in=w\nkey: nop\nlast: .res 2\n.end\n.segment KEPT, at=$400\n .res 1\n .byte 9, p.data\n.asset \"o\", o.C.run, \"\", p.data\n")
        elf = Elf(build(text.replace("o.C.run, \"\", p.data", "p.data").replace(".segment C\n", ".segment C, init=rom\n")).elf())
        found = [(s.name, s.addr, s.size, s.data) for s in elf.sections if s.addr >= 0x400]
        self.assertEqual(found, [("o.C", 0x1000, 4, b"\xEE\x04\x10\x60"), ("o.C", 0x1004, 1, None), ("o.C", 0x1005, 2, b"hi"), ("o.C", 0x1007, 3, None),
                                 ("p.org_1000", 0x1000, 1, b"\xEA"), ("p.org_1000", 0x1001, 2, None), ("KEPT", 0x400, 1, None), ("KEPT", 0x401, 2, b"\x09\xEA")])
        homes = {s.name: (elf.sections[s.section].addr, s.size) for s in elf.symbols() if s.section != Elf.ABSOLUTE}
        self.assertEqual([homes[n] for n in ("o.run", "o.n", "o.msg", "o.buffer", "p.last")], [(0x1000, 10), (0x1004, 1), (0x1005, 2), (0x1007, 3), (0x1001, 2)])
        self.assertEqual([bool(s.flags & Elf.EXEC) for s in elf.sections if s.name == "o.C"], [True, False, False, False])
        self.assertEqual(len([row for row in elf.memory() if row[2] == "o"]), 4)
        waits = {row["name"]: row.get("waits") for row in elf.overlays()}
        kept = [i for i, s in enumerate(elf.sections) if s.name == "KEPT"][1]  # the one with the bytes
        self.assertEqual(waits, {"w": None, "o": None, "p": (kept, False, 1, 1)})

    # catches: bytes of init=data that the ROM loads, or that are nowhere without a word.
    def test_data(self):
        text = ".segment D, at=$300, init=data\nl: .byte 1, 2\n.segment C\n .byte {}\n"
        program = build(text.format("D.data"))
        self.assertEqual(program.pieces, [(0x200, b"\1\2")])
        self.assertEqual(self.types(program), {"D": "data", "C": "rom"})
        self.assertIn("D, data, in C\n", program.memory())
        program = build(text.format("3") + ".asset \"d\", D.data")
        self.assertEqual((program.pieces, program.assets()), ([(0x200, b"\3")], {"d": b"\1\2"}))
        self.assertEqual(build(text.format("D.data").replace("at=$300", "in=w") + ".region w, at=$300").pieces, [(0x200, b"\1\2")])
        self.assertEqual(errors(text.format("3")), ["1:1: segment 'D' has bytes that are kept nowhere"])
        self.assertEqual(errors(".xram\n" + text.format("3") + ".end"), ["2:1: segment 'D' has bytes that are kept nowhere"])
        # catches: one in an overlay that the ROM loads in part.
        self.assertEqual(errors(".overlay o\n" + text.format("3").replace("C", "C, at=$400, init=rom") + ".end"), ["2:1: segment 'o.D' has bytes that are kept nowhere"])
        with self.assertRaisesRegex(rp6asm.BuildError, "2:1: error: program starts in segment 'D', which is not loaded at the start"):
            build(text.format("D.data").replace("l:", "reset:")).rom()

    def words(self, program):
        """The word of each segment and overlay, None for a mix, as -m has them."""
        found = {}
        for name, note, more in re.findall(r"^\$.{36}\s*([\w.]+), (rom|data|res|an overlay)\b(.*)", program.memory(), re.M):
            found[name.split(".")[-1]] = note if note != "an overlay" else (*re.findall(r", init=(\w+)", more), None)[0]
        return found

    TITLE = ".region level, at=$1000, size=16\n.overlay title, in=level{}\n.segment ROOM{}\n .byte 1, 2\n.segment V{}\nv: .res 4\n.end\n"

    # catches: an overlay of room and of a segment that the ROM loads, refused or not at its place.
    def test_rom_segment_in_an_overlay_of_any_kind(self):
        for words in (", init=rom", "", ""), ("", ", init=rom", ""), (", init=rom", ", init=rom", ", init=res"):
            program = build(self.TITLE.format(*words))
            self.assertEqual((program.pieces, self.types(program)), ([(0x1000, b"\1\2")], {"ROOM": "rom", "V": "res"}))
            self.assertIn("  title, an overlay, init=rom\n", program.memory())
        # The rest of the overlay is what it is: the program loads the values of another segment.
        mixed = self.TITLE.format("", ", init=rom", "").replace(".segment V", ".segment MORE\n .byte 3\n.segment V")
        program = build(mixed + ".asset \"more\", title.MORE.data")
        self.assertEqual((program.pieces, program.assets()), ([(0x1000, b"\1\2")], {"more": b"\3"}))
        self.assertEqual(self.words(program), {"title": None, "ROOM": "rom", "MORE": "data", "V": "res"})
        self.assertIn("  title, an overlay\n", program.memory())
        row = next(row for row in Elf(program.elf()).overlays() if row["name"] == "title")
        self.assertTrue(row["at_start"])
        self.assertEqual(errors(mixed), ["5:1: segment 'title.MORE' has bytes that are kept nowhere"])
        # What takes turns with it can come from the ROM too, where the bytes of the two do not meet.
        other = ".overlay other, in=level\n.segment C, init=rom\n .res {}\n .byte 9\n.end\n"
        text = self.TITLE.format("", ", init=rom", "")
        self.assertEqual(build(text + other.format(2)).pieces, [(0x1000, b"\1\2"), (0x1002, b"\x09")])
        self.assertEqual(errors(text + other.format(1)), ["9:1: segment 'other.C' overlaps 'title.ROOM' by 1 byte at $1001: both are loaded at the start"])
        # catches: the start of the program in the part that is not there, or refused in the part that is.
        code = ".overlay o\n.segment AA, at=$300{}\n{} rts\n.segment B, at=$310{}\n{} rts\n.end\n.asset \"o\", o.{}.data\nreset = o.reset\n"
        self.assertEqual(build(code.format(", init=rom", "reset:", "", "", "B")).rom().data[0x300], 0x60)
        with self.assertRaisesRegex(rp6asm.BuildError, "program starts in segment 'o.B', which is not loaded at the start"):
            build(code.format(", init=rom", "", "", "reset:", "B")).rom()

    # catches: a segment, an overlay or a region in an overlay that does not follow its init=.
    def test_init_of_an_overlay(self):
        nested = (".overlay o{}\n.segment AA, at=$300\n {}\n.region r, at=$400\n.overlay p, in=r, at=$410\n.segment B\n {}\n.end\n"
                  ".segment C, in=r\n {}\n.xram\n.segment XX, at=$10\n {}\n.end\n.end\n")
        values, room = [".byte 1"] * 4, [".res 1"] * 4
        program = build(nested.format(", init=rom", *values))
        self.assertEqual(set(self.words(program).values()), {"rom"})
        self.assertEqual(program.pieces, [(0x300, b"\1"), (0x400, b"\1"), (0x410, b"\1"), (0x10010, b"\1")])
        kept = "".join(f".asset \"{n}\", o.{n}.data\n" for n in ("AA", "C", "XX")) + ".asset \"p\", o.p.data\n"
        for word in "", ", init=data":
            program = build(nested.format(word, *values) + kept)
            self.assertEqual((program.pieces, self.words(program)), ([], {"o": "data", "p": "data", "AA": "data", "B": "data", "C": "data", "XX": "data"}))
        for word in "", ", init=res":
            self.assertEqual(set(self.words(build(nested.format(word, *room))).values()), {"res"})
        # catches: room that is refused further in, or that the ROM loads, or that the word of an overlay is about.
        mixed = ".byte 1", ".res 1", ".res 1", ".byte 1"
        for word, pieces in (", init=rom", [(0x300, b"\1"), (0x10010, b"\1")]), (", init=data", []):
            program = build(nested.format(word, *mixed) + (kept if not pieces else "").replace(".asset \"C\", o.C.data\n.", ".").replace(".asset \"p\", o.p.data\n", ""))
            kind = word[-4:].strip("=")
            self.assertEqual((program.pieces, self.words(program)), (pieces, {"o": kind, "p": "res", "AA": kind, "B": "res", "C": "res", "XX": kind}))
        # An overlay in the block that a region outside of it has is in it too.
        program = build(".region far, at=$800\n.overlay o, init=rom\n.segment AA, at=$300\n .byte 1\n.overlay p, in=far\n.segment B\n .byte 2\n.end\n.end")
        self.assertEqual(program.pieces, [(0x300, b"\1"), (0x800, b"\2")])

    def test_what_an_overlay_cannot_hold(self):
        text = ".overlay o, init={}\n.segment AA, at=$300{}\n {}\n.end\n"
        for word, other, line, *wanted in (
            ("rom", "", ".res 1"), ("data", "", ".res 1"), ("rom", ", init=res", ".res 1"), ("data", ", init=res", ".res 1"),
            ("rom", "", ".byte 1\n .res 1"), ("rom", "", ".res 1\n .byte 1"),
            ("res", ", init=rom", ".byte 1", "2:28: 'init=rom' not allowed for segment 'o.AA' in overlay 'o' with 'init=res'"),
            ("res", "", ".byte 1", "3:2: value in res segment 'o.AA'"),
            ("res", "", "nop", "3:2: instruction in res segment 'o.AA'"),
            ("data", "", ".byte 1", "1:1: overlay 'o' has bytes that are kept nowhere"),
            ("rom", ", init=data", ".byte 1", "2:28: 'init=data' not allowed for segment 'o.AA' in overlay 'o' with 'init=rom'"),
            ("data", ", init=rom", ".byte 1", "2:28: 'init=rom' not allowed for segment 'o.AA' in overlay 'o' with 'init=data'"),
            ("rom", ", init=rom", ".byte 1"), ("res", ", init=res", ".res 1"),
        ):
            with self.subTest((word, other, line)):
                self.assertEqual(errors(text.format(word, other, line)), wanted)
        # The one that says it can be further out.
        self.assertEqual(errors(".overlay o, init=rom\n.overlay p\n.overlay q, init=data\n.segment AA, at=$300\n .byte 1\n.end\n.end\n.end"),
                         ["3:18: 'init=data' not allowed for overlay 'o.p.q' in overlay 'o' with 'init=rom'"])
        # A region can promise it too, of all that is in it.
        text = ".region r, at=$300, init={}\n.segment S, in=r{}\n {}\n"
        for word, other, line, *wanted in (
            ("rom", "", ".byte 1"), ("rom", "", ".res 1"), ("res", "", ".res 1"), ("data", "", ".byte 1", "2:1: segment 'S' has bytes that are kept nowhere"),
            ("res", "", ".byte 1", "3:2: value in res segment 'S'"),
            ("rom", ", init=data", ".byte 1", "2:24: 'init=data' not allowed for segment 'S' in region 'r' with 'init=rom'"),
        ):
            with self.subTest((word, other, line)):
                self.assertEqual(errors(text.format(word, other, line)), wanted)
        region = ".region r, at=$300, init=rom\n.overlay o, in=r{}\n.segment S\n .byte 1\n.end\n"
        self.assertEqual(build(region.format("")).pieces, [(0x300, b"\1")])
        self.assertEqual(errors(region.format(", init=data")), ["2:24: 'init=data' not allowed for overlay 'o' in region 'r' with 'init=rom'"])
        # An overlay in a region outside of the one around it has the promises of both.
        self.assertEqual(errors(".region r, at=$300, init=rom\n.overlay o, init=data\n.overlay p, in=r\n.segment S\n .byte 1\n.end\n.end"),
                         ["3:16: 'init=rom' not allowed for overlay 'o.p' in overlay 'o' with 'init=data'"])

    # catches: room between values refused where nothing is loaded as one, or a segment that turns out empty taken for values.
    def test_room_between_values(self):
        text = ".region w, at=$800\n.overlay o, in=w{}\n.segment AA{}\n .byte 1\n.segment V\n .res 4\n.segment E\n{}\n.end\n"
        text = text.replace(".segment V\n", "")
        self.assertEqual(build(text.format(", init=rom", "", " .byte 2")).pieces, [(0x800, b"\1"), (0x805, b"\2")])
        program = build(text.format("", ", init=rom", " .byte 2") + ".asset \"e\", o.E.data\n")
        self.assertEqual((program.pieces, program.assets()), ([(0x800, b"\1")], {"e": b"\2"}))
        for last in "", " .byte []", ".optional\nz: .byte 4\n.end":
            self.assertEqual(build(text.format("", "", last) + ".asset \"o\", o.data\n").assets(), {"o": b"\1"})
        self.assertEqual(errors(text.format("", "", " .byte 2") + ".asset \"o\", o.data"), ["9:13: overlay 'o' is not one run of bytes: segment 'o.AA' is res at $0801"])

    # catches: the bytes of an .align that nobody wrote taken for values.
    def test_a_segment_of_an_align(self):
        program = build(".region w, at=$800\n.overlay o, in=w\n.segment V\n .res 1\n.segment E\n .align 4\n.end\n.region far, at=$901\n.segment F, in=far\n .align 8\n")
        self.assertEqual((program.pieces, self.words(program)), ([], {"o": "res", "V": "res", "E": "res", "F": "res"}))
        self.assertEqual(build(".segment F, at=$901\n .align 4\n .byte 1\n").pieces, [(0x901, b"\0\0\0\1")])


class PythonLines(unittest.TestCase):
    COPY = '''
def copy(src, dst, count):
    """Copy count bytes, unrolled if that is worth it."""
    if count <= 4:
        for i in range(count):
            asm("""
        lda     src+i
        sta     dst+i
            """)
    else:
        asm("""
        ldx     #count          ; 256 at most
@next:  lda     src-1,x
        sta     dst-1,x
        dex
        bne     @next
        """)

        copy    $20, dest, 2
        copy    $20, dest, count=5
dest = $30
'''

    def test_a_def_as_an_opcode(self):
        self.assertEqual(code(self.COPY), bytes.fromhex("A520 8530 A521 8531 A205 B51F 952F CA D0F9"))

    def test_a_def_as_a_value(self):
        self.assertEqual(code("from math import sin, pi\ndef wave(n):\n    return [round(9 + 9 * sin(2 * pi * i / n)) for i in range(n)]\n"
                              " .byte wave(4), max(wave(4))"), bytes([9, 18, 9, 0, 18]))
        self.assertEqual(code("def twice(v):\n    return v * 2\nt: .word twice(u), [twice(z) for z in (t, 1)]\nu:"),
                         bytes.fromhex("0C04 0004 0200"))

    def test_names_come_from_the_functions_around(self):
        text = "def outer(n):\n    k = n + 1\n    def inner(m):\n        asm(' .byte n, k, m, g, p')\n    inner(7)\ng = 9\n outer 3\np = 1"
        self.assertEqual(code(text), bytes([3, 4, 7, 9, 1]))
        self.assertEqual(code(".for i in range(2)\ndef f(): asm(' .byte i')\n f\n.end"), b"\0\1")

    def test_values_are_those_of_the_moment(self):
        text = "q = []\nq.append(1)\n .byte len(q), q, e - s + len(q)\nq.append(2)\ns: .byte q, [e - s, *q]\ne:"
        self.assertEqual(code(text), bytes([1, 1, 6, 1, 2, 5, 1, 2]))

    def test_python_sees_the_program(self):
        self.assertEqual(code("k = 2\nif k == 2:\n    asm(' .byte k')\nfor i in range(e - s): asm(' .byte i')\ns: .word s\ne:"),
                         bytes.fromhex("02 0001 0302"))
        self.assertEqual(code("n = 0\ndef f():\n    return sound.play + 1, print\n .word f()[0]\nprint(end='')" + SOUND)[:2], b"\3\2")

    def test_a_table_collected_on_the_way(self):
        self.assertEqual(code(
            "rows = []\ndef row(name, vec, tok=None):\n    rows.append((name, vec))\n"
            "    if tok is not None:\n        asm('{tok} = $7F + len(rows)')\n"
            ' row "A", END, T_A\n row "B", FOR-1\n row "C", 3, T_C\n'
            " .word [vec for name, vec in rows]\n .byte [name for name, vec in rows], T_A, T_C\nEND: nop\nFOR: nop"),
            bytes.fromhex("0B02 0B02 0300 414243 80 82 EAEA"))

    def test_a_second_run_starts_afresh(self):
        text = "q = []\n q.append(1)\n.if e > s\n .byte len(q)\n.end\ns: nop\ne:"
        self.assertEqual(code(text), b"\1\xEA")

    def test_where_python_ends(self):
        self.assertEqual(code("def f():\n    return 1\n    l: uint8 [f()]\n    n: uint8 f()"), b"\1\1")
        self.assertEqual(code('def f(n):\n        return n\n\n        lda #f(1)'), b"\xA9\1")
        self.assertEqual(code('if 1: T = """a\nlda ("""\nimport math\n        ldx #len(T)'), b"\xA2\7")
        self.assertEqual(code("def f():\n    return 1\n  FOR: .byte f()"), b"\1")
        self.assertEqual(code('def f():\n    asm(" nop")\n        f()\n        rts'), b"\xEA\x60")
        self.assertEqual(code("def f():\n  # a comment\n\n  return [1,\n 2]\n        .byte f()"), b"\1\2")
        self.assertEqual(code("class C:\n    k = e - s\nif C.k: asm(' .byte C.k')\ns: nop\ne:"), b"\1\xEA")

    def test_a_text_of_several_lines(self):
        for text, want in (
            ('t = """a;b\n  "c" # d"""\n .byte t', b'a;b\n  "c" # d'),
            (' .byte len("""\n#\n;"""), 7 ; seven', b"\4\7"),
            (' .byte """a""", "", """"b" \\"""", r"""\\n"""', b'a"b" "\\n'),
            ('def f(t): return t.split()\n .byte f("""\n  ab (\n  c {}\n  """), 1', b"ab(c{}\1"),
            ('.macro m t\n .byte t\n.end\n m """a\nb"""\n nop', b"a\nb\xEA"),
            # catches: a # inside a text of Python that hides the end of that text
            ('def f(t):\n    """A # here."""\n    return t.split()\n .byte f("""\n  ab\n  """), 1', b"ab\1"),
        ):
            with self.subTest(text):
                self.assertEqual(code(text), want)
        self.assertIn("3:2: unknown instruction 'ldq'", errors(' .byte """a\nb"""\n ldq')[0])

    def test_a_comment_of_python(self):
        text = "# one ; two\n  # three\n.macro m\n # four\n nop\n.end\n m\n .byte [1, ; five\n # six ]\n 2]\n# seven"
        self.assertEqual(code(text), b"\xEA\1\2")
        self.assertEqual(code("def f():\n return 1\n# between\n .byte f()\n#lda #5"), b"\1")

    def test_every_assignment(self):
        # catches: v ^= 1 and v <<= 1 read as a macro and its argument
        for op in "+ - * // % & | ^ << >> **".split():
            with self.subTest(op):
                self.assertEqual(code(f"def f(v):\n v {op}= 2\n return v\n.byte f(5)"), bytes([eval(f"5 {op} 2")]))
            self.assertEqual(errors(f"v = 1\nv {op}= 2"), ["2:1: cannot assign to constant 'v'"])
        self.assertEqual(errors("def f(v):\n v >x\n"), ["2:2: 'v' in Python code"])

    def test_an_assert_of_the_source(self):
        # catches: a label that is not known yet, shown as an object; a number that is not as in the source
        self.assertIn("2:1: expected [end, 1] == 0xFF, got [513, 1] == 255", "\n".join(
            errors(".org $200\nassert [end, 1] == 0xFF\nnop\nend:")))

    # catches: an assert that is not true for a guess, and then keeps out what would make it true.
    def test_an_assert_about_what_is_not_known_yet(self):
        source = ".segment CODE\nreset: lda colors\n{}\nback: bra reset\ncolors: .byte 1, 2, 3"
        for python, size in (
            ("assert size(CODE) == 8", 8), ("assert CODE.end == 0x208", 8), ("assert size(CODE) == 8, f'{size(CODE)} bytes'", 8), ("assert size(CODE) in (7, 8)", 8),
            ("assert 7 < size(CODE) < 9 and not size(back) == 3 and CODE.data[0] == 0xAD", 8), ("def f():\n    assert size(CODE) == 9\n    asm('nop')\nf", 9),
            ("def f(n):\n    assert n == 9\n    return n\n .byte f(size(CODE))", 9),
            (".optional\nno: nop\nassert size(CODE) == 100\n.end", 8), ("def f():\n    assert colors == 0x206\n    asm('nop')\n.if f() is None\n.end", 9),
        ):
            with self.subTest(python):
                self.assertEqual(len(code(source.format(python))), size)
        for python, *want in (
            ("assert size(CODE) == 9", "3:1: expected size(CODE) == 9, got 8 == 9"), ("assert size(CODE) == 9, f'{size(CODE)} bytes'", "3:1: 8 bytes"),
            ("def f():\n    assert size(CODE) == 8\n    asm('nop')\nf", "4:5: expected size(CODE) == 8, got 9 == 8"),
            ("assert size(nope) == 9", "3:1: symbol 'nope' is not defined"), ("assert nope == colors", "3:1: symbol 'nope' is not defined"),
            ("n = 3\nassert n == 4", "4:1: expected n == 4, got 3 == 4"),
            (".optional\nno: nop\nassert size(CODE) == 100\n.end\n jmp no", "5:1: expected size(CODE) == 100, got 12 == 100"),
        ):
            with self.subTest(python):
                self.assertEqual(errors(source.format(python)), want)
        # One about values that are known is Python's own, also after a question about one that is not.
        pick = "def pick(k):\n    if size(n) == 99: pass\n    try:\n        assert k > 5{}\n        return 1\n    except AssertionError:\n        return 2\nn: .byte pick(3)"
        self.assertEqual([code(pick.format(message)) for message in ("", ", 'small'")], [b"\2"] * 2)
        for check, more in ("assert n < 5, 'too many'", "10 // (5 - n)"), ("assert n in table, 'too many'", "table[n]"):
            check = f"table = {{}}\ndef check(n):\n    if size(CODE) > 100: error('big')\n    {check}\n    asm(f'.byte {{{more}}}')\n.segment CODE\n check 5"
            self.assertEqual(errors(check), ["4:5: too many"])
        # A mistake in Python is none about the segments that it asks about.
        self.assertEqual(code(source.format("for i in range([0, 1][size(CODE) > 7]): asm('nop')"))[3:4], b"\xEA")
        self.assertEqual(code(source.format("n = [1, 2][-int(size(CODE) == 0) * 9]\n .byte n"))[3:4], b"\1")

    def test_a_loop_that_waits_for_a_later_value(self):
        text = "if 1:\n    i = 0\n    while i < n: i += 1\n .word i\nn = "
        self.assertEqual([runs(text + n) for n in ("0", "1", "700")], [(1, b"\0\0"), (2, b"\1\0"), (2, b"\xBC\2")])

    def test_most_sources_run_twice(self):
        half = "def bits(v):\n    n = 0\n    while v > 0:\n        v //= 2\n        n += 1\n    return n\n"
        self.assertEqual(runs(half + " lda #bits(e - s)\ns: .byte [0] * 40000\ne:"), (2, b"\xA9\x10" + bytes(40000)))
        down = "def f(v):\n    n = 0\n    while not v <= 0:\n        v -= 1\n        n += 1\n    return n\n"
        self.assertEqual(runs(down + " .word f(e - s)\ns: .byte [0] * 5000\ne:")[1][:2], b"\x88\x13")
        # A name that is private to each turn or use, @names, :, * and cycles().
        self.assertEqual(runs(".for i in range(3)\nt:\n.if u - t > 4\n nop\n.end\n .byte [0] * (i + 3)\nu:\n.end")[0], 2)
        self.assertEqual(runs(".macro m n\n.if @u - * > n\n nop\n.end\n .byte [0] * 4\n@u:\n.end\n m 3\n m 9"), (2, b"\xEA" + bytes(8)))
        self.assertEqual(runs("l:\n.if :+ - @u > 1\n nop\n.end\n@u: .word 0\n:"), (2, b"\xEA\0\0"))
        self.assertEqual(runs(".if cycles(s, e).max > 3\n nop\n.end\ns: inc $12\ne:"), (2, b"\xEA\xE6\x12"))
        self.assertEqual(runs(".if s.e - s.b > 1\n nop\n.end\n.namespace s\nb: .word k\ne:\nk = 1\n.end"), (2, b"\xEA\1\0"))
        # Turns that the first run did not have are taken to be like the last one.
        self.assertEqual(runs(".for i in range(e - s)\nt: .byte i\n.if u - t > 1\n nop\n.end\nu:\n.end\ns: .byte [0] * 3\ne:"),
                         (2, bytes([0, 1, 2, 0, 0, 0])))

    def test_conditions_that_wait_for_each_other(self):
        def chain(n, last):
            return "".join(f"a{i}:\n.if size(a{i + 1}) > 1\n jsr a{i + 1}\n.end\n rts\nb{i}:\n" for i in range(n)) + (
                f"a{n}:{last}\nb{n}:")
        self.assertEqual(runs(chain(30, " rts"))[0], 1)
        times, data = runs(chain(30, " .word 0"))
        self.assertEqual((times, len(data)), (2, 30 * 4 + 2))
        near = ".macro jz t\n.if t < * + 130\n beq t\n.else\n bne n\n jmp t\nn:\n.end\n.end\n"
        times, data = runs(near + "".join(f" jz l{i + 8}\n .byte [0] * 11\nl{i}: nop\n" for i in range(38)) + "".join(
            f"l{i}: nop\n" for i in range(38, 46)))
        self.assertEqual((times, len(data)), (2, 38 * 14 + 8))

    def test_clauses_that_did_not_run_yet(self):
        # What a clause will put in is told from its lines.
        before = ".macro three\n .byte [0] * N\n.end\nN = 3\n"
        for body in (" .byte [0] * 3", " .byte 1, 2, 3", " .byte 1\n .word 2", " three", ".if N > 2\n .byte [0] * N\n.else\n nop\n.end",
                     ".for i in range(3)\n nop\n.end", " jeq a0\n nop"):
            text = before + "".join(f"a{i}:\n.if size(a{i + 1}) > 2\n{body}\n.end\nb{i}:\n" for i in range(12))
            times, data = runs(text + "a12: .byte [0] * 3\nb12:")
            self.assertEqual((times, len(data)), (2, 13 * 3), body)
        turns = "".join(f"a{i}:\n.for i in range(size(a{i + 1}))\n nop\n.end\nb{i}:\n" for i in range(12))
        self.assertEqual(runs(turns + "a12: .byte [0] * 3\nb12:"), (2, b"\xEA" * 36 + bytes(3)))

    def test_alignment_with_conditions(self):
        rest = "".join(f" .byte [0] * {i % 7 + 1}\n align *, 4\n .word e\n" for i in range(20)) + "e: rts"
        best = runs(".macro align at, n\n .byte [$EA] * (-* % n)\n.end\n" + rest)
        self.assertEqual(best[0], 1)
        for body in (".if * % n\n .byte [$EA] * (n - * % n)\n.end", ".for i in range(-* % n)\n nop\n.end"):
            self.assertEqual(runs(f".macro align at, n\n{body}\n.end\n" + rest), (2, best[1]))
        # From Python it takes some runs to see what each answer puts in.
        times, data = runs("def align(v, n):\n    for i in range(-v % n): asm(' nop')\n" + rest)
        self.assertEqual(data, best[1])
        self.assertLessEqual(times, 4)

    def test_a_branch_from_python(self):
        text = ("def jz(t, p):\n    if -126 <= t - p <= 129: asm(' beq t')\n"
                "    else: asm('''\n bne n\n jmp t\nn:\n    ''')\n")
        for count in (8, 40):
            uses = "".join(f"l{i}:\n jz l{min(count, i + 5)}, *\n .byte [0] * 23\n" for i in range(count))
            self.assertLessEqual(runs(text + uses + f"l{count}: rts")[0], 3)

    def test_a_wrong_guess_twice_is_no_contradiction(self):
        self.assertEqual(code(".if e & 1\n .byte [$EA] * 3\n.else\n nop\n nop\n nop\n.end\n.if * & 1\n nop\n.end\ne: rts"),
                         b"\xEA" * 4 + b"\x60")
        self.assertIn("contradicts itself", errors("s:\n.if e - s < 3\n .byte [0] * 5\n.end\ne:")[0])

    def test_guesses_leave_no_trace_in_the_listing(self):
        listing = build(".if e - s > 0\n nop\n.end\ns: nop\ne:").listing("t.asm").splitlines()
        self.assertEqual([listing[0].strip(), listing[2].strip()], [".if e - s > 0", ".end"])

    def test_the_source_runs_five_times_at_most(self):
        def chain(n):  # nobody can tell what a Python if would have put in
            return "".join(f"a{i}:\nif b{i + 1} - a{i + 1} > 0: asm(' nop') ; more\nb{i}:\n" for i in range(n)) + f"a{n}: nop\nb{n}:"
        self.assertEqual(runs(chain(4)), (5, b"\xEA" * 5))
        self.assertIn("condition still changes after 5 runs of the source: 'if b1 - a1 > 0",
                      errors(chain(5))[0])

    def test_loops_without_end(self):
        with unittest.mock.patch.object(rp6asm, "MAX_QUESTIONS", 500):
            self.assertIn("too many values that depend on the program: limit 500", errors("if 1:\n    while e > s: pass\ns: nop\ne:")[0])
            self.assertIn("contradicts itself", errors("s:\nif 1:\n    while e - s < 10: asm(' nop')\ne:")[0])

    def test_no_guess_is_left_in_the_rom(self):
        # With few runs or many, each .if agrees with the addresses in the end.
        r = random.Random(1)
        built = 0
        for _ in range(60):
            n = r.randint(3, 8)
            text = conditions = ""
            for i in range(n):
                a, b = r.randrange(n), r.randrange(n)
                op, k = r.choice("<>"), r.randint(1, 9)
                question = r.choice([f"size(q{a}) {op} {k}", f"b{a} - * {op} {k}", f"cycles(b{a}, e{a}).max {op} {k}"])
                text += f"b{i}:\nq{i}:\n.if {question}\n .byte [0] * {r.randint(1, 9)}\nt{i} = 1\n.else\n lda b{b}\nt{i} = 0\n.end\ne{i}:\n"
                conditions += f".assert ({question.replace('*', f'q{i}')}) == (t{i} == 1)\n"
            found = errors(text + conditions)
            built += not found
            self.assertFalse([e for e in found if "this is not true" in e], text)
        self.assertGreater(built, 20)

    def test_numbers_that_are_not_known_yet(self):
        text = "def f(v): return int(v / 2), round(v / 2), divmod(v, 2), divmod(7, v)\n .byte f(e - s)\ns: .byte [0] * 3\ne:"
        self.assertEqual(code(text)[:6], bytes([1, 2, 1, 1, 2, 1]))

    def test_decorators_and_unsafe(self):
        text = "def same(f): return f\n@same\ndef g(): asm(f' lda #{unsafe(s.q)}')\n g\n.namespace s, public=(p)\np = 1\nq = 2\n.end"
        self.assertEqual(code(text), b"\xA9\2")

    def test_labels_in_a_def_are_private(self):
        self.assertEqual(code('def d():\n    asm("""\nl: dex\n bne l\n    """)\nl: d\n d\n bra l'), bytes.fromhex("CAD0FD CAD0FD 80F8"))


# The macro of the manual for texts that words point to.
TEXTS = ".macro texts *values\n.for value in values\n .word text\n.in TEXTS\ntext: .byte value, 0\n.end\n.end\n.end\n"


class Arrays(unittest.TestCase):
    """What has a tolist(), as the arrays of NumPy, goes in .byte as it is."""

    def test_words_are_numbers(self):
        for args, kind in (('"AB"', "str"), ('5, [6, b"C"]', "bytes"), ("t", "str"), ('{"a": 1}["a"], [["A"]]', "str")):
            with self.subTest(args):
                self.assertEqual([e.split(": ", 1)[1] for e in errors(f' .word {args}\nt = "A"')], [f"expected an integer, not '{kind}'"])

    def test_a_macro_for_texts(self):
        """The one in the manual: a word for each text, which goes in a segment of its own."""
        want = bytes.fromhex("0702 0902 0B02") + b"\x60" + b"A\0B\0CC\0"
        for text in (' texts "A", "B", b"CC"', ' texts *names\nnames = ["A", "B", "CC"]', ".macro m *v\n texts *v\n.end\n m \"A\", \"B\", \"CC\"",
                     'def f(*all): asm(" texts *all")\n f "A", "B", "CC"', '.for n in ["A", "B", "CC"]\n texts n\n.end'):
            with self.subTest(text):
                self.assertEqual(code(f"{TEXTS}{text}\n rts\n.segment TEXTS"), want)
        # In an overlay with a segment for them, and in two without.
        room = ".overlay o{0}\n.segment S, at=$400\n texts \"{0}\", \"x\"\n{1}.end\n.asset \"o{0}\", o{0}.data\n"
        program = build(TEXTS + room.format(1, ".segment TEXTS, at=S.end\n") + room.format(2, ".segment TEXTS, at=S.end\n"))
        self.assertEqual((program.pieces, program.assets()), ([], {f"o{i}": b"\4\4\6\4%d\0x\0" % i for i in (1, 2)}))
        program = build(TEXTS + room.format(1, "") + room.format(2, "") + ".segment TEXTS, at=$300")
        self.assertEqual((program.pieces, program.assets()), ([(0x300, b"1\0x\x002\0x\0")], {"o1": b"\0\3\2\3", "o2": b"\4\3\6\3"}))

    def test_an_array(self):
        self.assertEqual(code("from array import array\n .byte array(\"B\", [1, 2]), 3\n .word array(\"H\", [1, 0x1234])"), bytes.fromhex("010203 0100 3412"))
        self.assertEqual(errors("from array import array\n .byte 5, array(\"H\", [1, 256])"), [
            "2:11: byte must be in range(0, 256), not 256"])

    def test_numpy(self):
        try:
            import numpy  # noqa: F401
        except ImportError:
            self.skipTest("no NumPy")
        head = "import numpy as np\nwave = np.arange(4)\ngrid = wave.reshape(2, 2)\n"
        for text, want in (
            (".byte wave", "00010203"), (".byte wave * 2 + 1", "01030507"), (".byte grid.T", "00020103"), (".byte grid[1], -wave", "0203 00FFFEFD"),
            (".word wave[1:3]", "01000200"), (".byte len(wave), wave.sum(), wave[3]", "040603"), ("lda #wave[2]\n ldx #<(wave[3] * 1000)", "A902 A2B8"),
            (".for n in wave[1:]\n .byte n\n.end", "010203"), (".if wave[1] == 1\n nop\n.end", "EA"), (".byte [0] * wave[2]\n.byte (wave * 1.0).astype(int)", "0000 00010203"),
            (".byte wave + e - e\ne:", "00010203"), (".if e > 0\n.byte wave\n.end\ne:", "00010203"), ('.asset "x", wave\n nop', "EA"),
        ):
            with self.subTest(text):
                self.assertEqual(code(head + text), bytes.fromhex(want))
        self.assertEqual(errors(head + ".byte wave / 2"), ["4:7: expected an integer, not 'float'"])
        self.assertEqual(errors(head + "lda #wave"), ["4:6: expected an integer, not 'ndarray'"])
        self.assertEqual(errors(head + ".byte wave + 300")[0], "4:7: byte must be in range(0, 256), not 300")


class Namespaces(unittest.TestCase):
    def test_reopened(self):
        text = ".namespace s, public=(p, q)\nk = 1\np: jsr r\n.end\n nop\n.namespace s\nq: jsr p\nr: lda #k\n jsr s.r\n.end\n jsr s.q"
        self.assertEqual(code(text), bytes.fromhex("200702 EA 200002 A901 200702 200402"))
        self.assertEqual(errors(text + "\n jsr s.r"), ["12:6: symbol 'r' is private to 's'"])
        text = ".namespace s\n.namespace t\np: nop\n.end\n.end\n.namespace s\n.namespace t\n jsr p\n.end\n.end\n jsr s.t.p"
        self.assertEqual(code(text), bytes.fromhex("EA 200002 200002"))
        text = ".namespace s\nk = [1]\ndef f(): return k[0]\n.end\n.namespace s\n .byte f(), k[0]\n@l: bne @l\n.end\n@l: bne @l"
        self.assertEqual(code(text), bytes.fromhex("0101 D0FE D0FE"))

    def test_a_later_public_adds(self):
        text = ".namespace s\np: nop\n.end\n.namespace s, public=(p)\nq: nop\nr: nop\n.end\n.namespace s, public=(p, q)\n.end\n"
        self.assertEqual(code(text + " jsr s.p\n jsr s.q"), bytes.fromhex("EA EA EA 200002 200102"))
        self.assertEqual(errors(text + " lda s.r"), ["10:6: symbol 'r' is private to 's'"])
        self.assertEqual(errors(text + ".namespace s, public=(q, no)\n.end\n.namespace s, public=(nope)\n.end"), [
            "10:26: symbol 'no' is not defined in namespace 's'", "12:23: symbol 'nope' is not defined in namespace 's'"])

    def test_messages(self):
        for text, *want in (
            (".namespace s\np: nop\n.end\n.namespace s\np: nop\n.end", "5:1: symbol 'p' is already defined on line 2"),
            ("s: nop\n.namespace s\n.end", "2:1: symbol 's' is already defined on line 1"),
            (".namespace s, public=(p+3)\np: nop\n.end", "1:22: invalid syntax: '(p+3)'"),
            (".proc p\nq: nop\n.end\n jsr p", "1:1: unknown directive '.proc'", "3:1: unmatched '.end'"),
            (".scope s\np: nop\n.end\n nop", "1:1: unknown directive '.scope'", "3:1: unmatched '.end'"),
            (".namespace\n.end", "1:11: expected a namespace after '.namespace'"),
        ):
            with self.subTest(text):
                self.assertEqual(errors(text), want)


class Optional(unittest.TestCase):
    F = "\n.optional\nf: inx\n rts\n.end"

    def test_only_what_is_used(self):
        library = "\n.optional\nshow: jsr put\n rts\n.end\n.optional\nput: sta $FFE1\n rts\n.end\n.optional\nclear: jmp clear\n.end"
        self.assertEqual(code("reset: jsr show" + library), bytes.fromhex("200302 200702 60 8DE1FF 60"))
        self.assertEqual(code("reset: jsr put" + library), bytes.fromhex("200302 8DE1FF 60"))
        self.assertEqual(code("reset: rts" + library), b"\x60")
        self.assertEqual(code("reset: rts\n.optional\np: jsr q\n.end\n.optional\nq: jsr p\n.end"), b"\x60")

    def test_what_is_a_use(self):
        for text, used in (
            ("jmp f+1", 1), (".byte <f", 1), (".word [f, 1]", 1), (".if f > 0\n.end", 1), (".if 0\n jsr f\n.end", 0),
            ("k = f", 1), (".assert f > 0", 1), ("if 1: asm(' jsr f')", 1), ("def g(): asm(' jsr f')", 0),
            ("def g(): asm(' jsr f')\n g", 1), ("def g(n): return n\n .word g(f)", 1), ("if f: pass", 1),
            (".macro m p\n jsr p\n.end\n m f", 1), (".macro m p\n nop\n.end\n m f", 0), (".macro m p\n jsr {p}\n.end\n m f", 1),
            ('.for n in ["f"]\n jsr {n}\n.end', 1), (".org $FFFE\n .word f\n.org $300", 1), ('.asset "x", word(f)', 1),
            ("lda #cycles(f, f + 1).max", 1),
        ):
            with self.subTest(text):
                program = build("reset: nop\n" + text + self.F)
                self.assertEqual("f" in names(program), used)
                self.assertEqual(any(b"\xE8\x60" in data for _, data in program.pieces), used)

    def test_a_size_decides_what_is_used(self):
        text = " .if e - s > 3\n jsr f\n .else\n jsr g\n .end\ns: .byte [0] * {}\ne:" + self.F + "\n.optional\ng: iny\n rts\n.end"
        self.assertEqual(code(text.format(2)), bytes.fromhex("200502 0000 C860"))
        self.assertEqual(code(text.format(4)), bytes.fromhex("200702 00000000 E860"))
        self.assertEqual(runs("reset: jsr f" + self.F + "\n.optional\ng: jsr f\n.end")[0], 1)

    def test_a_condition_decides_what_it_defines(self):
        """The first guess leaves the name out, and then nothing uses the block."""
        for body, end, want in (
            (".if Q\nf: rts\n.end", "Q = 1", "200402 60 60"), ('.for i in range(Q)\n{"fg"[i]}: rts\n.end', "Q = 2", "200402 60 60 60"),
            (".if e - reset > 2\nf: rts\n.end", "e: nop", "200402 60 60 EA"), (".if Q\nf: rts\n.end", ".optional\nQ = 1\n.end", "200402 60 60"),
            ("M = Q + 1\n.if M > 1\nf: rts\n.end", "Q = 1", "200402 60 60"),
            ("t: .byte [0] * 3\nu: .byte 1\n.if u - t > 2\nf: rts\n.end", "", "200802 60 000000 01 60"),
        ):
            with self.subTest(body):
                self.assertEqual(runs(f"reset: jsr f\n rts\n.optional\n{body}\n.end\n{end}"), (2, bytes.fromhex(want)))
        text = "f: iny\nreset: jsr n.g\n.namespace n\ng: jsr f\n.optional\n.if Q\nf: rts\n.end\n.end\n.end\nQ = 1"
        self.assertEqual(code(text), bytes.fromhex("C8 200402 200702 60"))
        # What makes no name, or no difference, is not worth a run, and its mistakes are nobody's.
        self.assertEqual(runs("reset: rts\n.optional\nf: rts\n.if Q\n nop\n.end\n.end\nQ = 1"), (1, b"\x60"))
        self.assertEqual(runs("reset: rts\n.optional\n.if nothing\nf: rts\n.end\n.end"), (1, b"\x60"))
        self.assertEqual(errors("reset: jsr no\n.optional\n.if Q\nf: jsr nothing\n .byte 999\n.end\n.end\nQ = 1"), ["1:12: symbol 'no' is not defined"])

    def test_in_other_blocks(self):
        inner = ".optional\nf: jsr g\n.optional\ng: rts\n.end\n.end"
        self.assertEqual(code(" jsr f\n" + inner), bytes.fromhex("200302 200602 60"))
        self.assertEqual(code(" jsr g\n" + inner), bytes.fromhex("200302 60"))
        text = ".macro r n\n.optional\n{n}_f: .byte {n}\n.end\n.end\na1 = 1\na2 = 2\n r a1\n r a2\n jsr a2_f"
        self.assertEqual(code(text), bytes.fromhex("02 200002"))
        text = ".macro m\n jsr f\n.optional\nf: rts\n.end\n.end\n m\n m"  # one for each use
        self.assertEqual(code(text), bytes.fromhex("200302 60 200702 60"))
        text = ".namespace s, public=(p)\np: jsr f\n.optional\nf: nop\n.end\n.end\n jsr s.p"
        self.assertEqual(code(text), bytes.fromhex("200302 EA 200002"))
        # The outer one says where the inner one goes.
        text = " lda #<g\n.optional\n{}f: .byte 5\n{}.optional\n{}g: .byte 1\n{}.end\n.end"
        self.assertEqual(build(text.format(" .org $3000\n", "", "", "")).pieces, [(0x200, b"\xA9\0"), (0x3000, b"\1")])
        self.assertEqual(build(text.format(".xram\n .org $30\n", ".end\n", ".xram\n", ".end\n")).pieces, [(0x200, b"\xA9\0"), (0x10000, b"\1")])
        self.assertEqual(code(".optional\n.namespace s\np: nop\n.end\n.end\n rts"), b"\x60")
        self.assertEqual(code("@l: nop\n.optional\nf: nop\n@l: bne @l\n: bne :-\n.end\n bne @l\n jsr f"),
                         bytes.fromhex("EA EA D0FE D0FE D0F8 200102"))

    def test_segments(self):
        text = ".segment CODE, at=$200\n {}\n.optional\n.segment D, at=CODE.end\nd: rts\n.segment B, at=D.end, init=res\nb: .res 2\n.asset \"x\", 5\n.end\n iny"
        program = build(text.format("nop"))
        self.assertEqual((program.pieces, program.assets()), ([(0x200, b"\xEA\xC8")], {}))
        self.assertNotIn(" D", program.memory())
        for use in ("jsr d", "lda D"):
            program = build(text.format(use))
            self.assertEqual((program.bytes("D"), program.assets()), (b"\x60", {"x": b"\5"}))
        self.assertEqual(build(text.format("nop") + "\n.segment D\n inx").bytes("D"), b"\x60\xE8")
        self.assertNotIn("D", names(build(text.format("nop"))))
        text = " nop\n.optional\n.segment V, at=$80\nv: .byte 1\n.end\n.optional\n.segment W, {}\nw: .byte 2\n.end\n.byte w - w"
        self.assertEqual(build(text.format("at=V.end")).pieces[-1][0], 0x81)
        self.assertEqual(len(build(text.format("at=V.end").replace("w - w", "0")).pieces), 1)
        text = " jsr o1.f1\n" + "".join(
            f".optional\n.region r, at=$1000\n.overlay o{i}, in=r\n.segment S{i}\nf{i}: rts\n.end\n.asset \"a{i}\", o{i}.data\n.end\n" for i in (1, 2))
        program = build(text)
        self.assertEqual((program.pieces, program.assets()), ([(0x200, b"\x20\0\x10")], {"a1": b"\x60"}))
        # Only the lines that are in the program have to agree.
        block = ".optional\n.segment V, at=$80, init=res\nv: .res 1\n.end\n"
        self.assertEqual(code(block + ".segment V, at=$90, init=res\nw: .res 1\n.org $200\n lda w"), b"\xA5\x90")
        self.assertEqual(code(block + block.replace("$80", "$90").replace("v:", "w:") + ".org $200\n lda w"), b"\xA5\x90")
        self.assertEqual(errors(block + ".segment V, at=$90, init=res\n.org $200\n lda v"), [
            "5:1: segment 'V' is already defined with other arguments on line 2"])
        text = ".optional\n.segment V, at=W.end, init=res\n.end\n.optional\n.segment W, at=$300\n .byte 9\n.end\n.segment V, at=$90, init=res\n.org $200\n nop"
        self.assertEqual(code(text), b"\xEA")
        # Its public names need not all be used.
        text = " jsr s.f\n.namespace s, public=(f, g)\n.optional\nf: rts\n.end\n.optional\ng: rts\n.end\n.end"
        self.assertEqual(code(text), b"\x20\3\2\x60")
        # Two blocks can both say where a segment goes, and each is in for its own use.
        text = " jsr f2\n" + "".join(f".optional\n.segment V, at=$80, init=res\nv{i}: .res 1\n.org $30{i}\nf{i}: stz v{i}\n.end\n" for i in (1, 2))
        self.assertEqual(build(text).pieces, [(0x200, bytes.fromhex("200203")), (0x302, b"\x64\x80")])

    def test_error_only_when_used(self):
        text = "{}\n.optional\nN = 1\n.if N < 2\nerror('N is too small')\n.end\nf: jsr nothing\n.end"
        self.assertEqual(code(text.format(" rts")), b"\x60")
        self.assertEqual(errors(text.format(" jsr f")), ["5:1: N is too small", "7:8: symbol 'nothing' is not defined"])

    def test_macros_and_functions(self):
        self.assertEqual(code(".optional\n.macro m\n nop\n.end\ndef g(): return 1\n.end\n m\n .byte g()"), b"\xEA\1")

    def test_messages(self):
        none = "'.optional' defines no symbols"
        block = ".optional\nf: rts\n.end\n"
        for text, *want in (
            # Its names are the program's, whether something uses them or not.
            (block + "f: nop", "4:1: symbol 'f' is already defined on line 2"), ("f: nop\n" + block, "3:1: symbol 'f' is already defined on line 1"),
            (block + block, "5:1: symbol 'f' is already defined on line 2"), (block + "f = 3\n jsr f", "4:1: symbol 'f' is already defined on line 2"),
            (".optional\n .byte 1\n@a: nop\n.if 1\n nop\n.end\n.end", "1:1: " + none), (".optional\n.end", "1:1: " + none),
            (".optional k = 1\n lda #k", "1:1: '.optional' was never closed"),
            (".optional k = 1\n.end", "1:11: invalid syntax: 'k = 1'"),
            (".struct s\n.optional\n.end\n.end", "2:1: expected a field in '.struct'"),
        ):
            with self.subTest(text):
                self.assertEqual(errors(text), want)


class Weak(unittest.TestCase):
    def test_a_subroutine(self):
        """A weak name for one that is left out when the program has its own."""
        text = ".weak\nput = library_put\n.end\n.optional\nlibrary_put: sta $FFE1\n rts\n.end\nreset: jsr put\n rts"
        self.assertEqual(code(text), bytes.fromhex("8DE1FF 60 200002 60"))
        self.assertEqual(code(text + "\nput: iny"), bytes.fromhex("200402 60 C8"))
        self.assertEqual(code("put: iny\n" + text), bytes.fromhex("C8 200002 60"))
        self.assertEqual(code(text, put=0xF000), bytes.fromhex("2000F0 60"))
        self.assertEqual(code(text.replace("jsr put", "ldx #size(put)")), bytes.fromhex("8DE1FF 60 A204 60"))
        self.assertEqual(code(text.replace("jsr put", "ldx #size(put)") + "\nput: iny"), bytes.fromhex("A201 60 C8"))

    def test_with_optional(self):
        """The one can be in the other."""
        text = ".optional\nf: lda #N\n rts\n.weak\nN = 1\n.end\n.end\n"
        self.assertEqual(code(text + " iny"), b"\xC8")
        self.assertEqual(code(text + " jsr f"), bytes.fromhex("A901 60 200002"))
        self.assertEqual(code(text + " jsr f\nN = 2"), bytes.fromhex("A902 60 200002"))
        # catches: what an .optional has in the place of a weak constant left out, since only that was used.
        self.assertEqual(code(".weak\nN = 1\n.end\n lda #N\n.optional\nN = 2\nM: nop\n.end"), bytes.fromhex("A902 EA"))

    def test_constants(self):
        text = ".weak\nN = 1\nM = N + 1\n.end\n lda #N\n ldx #M"
        self.assertEqual(code(text), bytes.fromhex("A901 A202"))
        self.assertEqual(code(text, N=4), bytes.fromhex("A904 A205"))
        self.assertEqual(code("N = 4\n" + text), bytes.fromhex("A904 A205"))
        self.assertEqual(runs(text + "\nN = 4"), (1, bytes.fromhex("A904 A205")))
        self.assertEqual(runs(text + "\n.if 1\nN = 4\n.end"), (2, bytes.fromhex("A904 A205")))
        # Each gives way by itself, to a label too.
        self.assertEqual(code(" jsr f\n lda #K\n.weak\nf = $300\nK = 5\n.end\nf: rts"), bytes.fromhex("200502 A905 60"))
        # catches: a weak constant that a function of the source was given, after what replaces it is known.
        for value, want in (("size(f)", "03"), ("cycles(f, e).max", "06"), ("size(c)", "03")):
            self.assertEqual(code(f".weak\nf = e\n.end\nc = f\n .byte {value}\nf: inx\n inx\n inx\ne:"), bytes.fromhex(want + "E8E8E8"))
        self.assertEqual(code(" lda #N\n.weak\nN = K + 1\nK = 2\n.end"), bytes.fromhex("A903"))
        self.assertEqual(code("N = 3\n lda #N\n.weak\nN = nowhere\n.end"), b"\xA9\3")
        self.assertEqual(code(".weak\nN = 4\n.end\n.struct B\nb: .res N\n.end\n lda #size(B)"), b"\xA9\4")
        # In a macro, with a name that it is given.
        text = ".macro m n\n.weak\n{n}_x = 1\n.end\n.end\n m a1\n m a2\n .byte a1_x, a2_x\n"
        self.assertEqual(code(text + "a2_x = 2"), b"\1\2")
        self.assertEqual(code(".namespace s\n.weak\nN = 1\n.end\n .byte N\n.end\nN = 2\n.namespace s\nN = 3\n.end"), b"\3")
        # What a replaced value uses is not used.
        self.assertEqual(code(".weak\nN = f\n.end\n.if 1\nN = 2\n.end\n .byte N\n.optional\nf: nop\n.end"), b"\2")

    def test_messages(self):
        only = "expected a constant in '.weak'"
        for text, *want in (
            (".weak\nf: nop\n rts\n.end\n jsr f", "2:1: " + only, "3:2: " + only), (".weak\n .byte 1\n@a: nop\n.if 1\n nop\n.end\n.end", "2:2: " + only, "3:1: " + only, "4:1: " + only),
            (".weak\n.macro m\n nop\n.end\ndef g(): return 1\n.end\n m", "2:1: " + only, "5:1: " + only), (".weak\n.segment S\nk = 1\n.end\n .byte k", "2:1: " + only),
            (".macro m n\n.weak\n{n}: nop\n.end\n.end\n m f", "3:1: " + only), (".weak\n.end",),
            (".weak k = 1\n lda #k", "1:1: '.weak' was never closed"),
            (".weak\nk = 1\n.end\n.weak\nk = 2\n.end\nk = 3", "5:1: symbol 'k' is already defined on line 2"),
            (".weak\nk = 1\nk = 2\n.end", "3:1: symbol 'k' is already defined on line 2"),
            (".weak\nk = 1\n.end\n.if k == 1\nk = 2\n.end", "2:1: value never settles: what the source makes of it changes it"),
            (".weak k = 1\n.end", "1:7: invalid syntax: 'k = 1'"),
            (".weak\nk = (3\n.end\n nop", "2:5: '(' was never closed"),
            (".struct s\n.weak\n.end\n.end", "2:1: expected a field in '.struct'"),
        ):
            with self.subTest(text):
                self.assertEqual(errors(text), want)
        with self.assertRaises(rp6asm.BuildError) as raised:
            build("k = 1", k=2)
        self.assertEqual([e.text for e in raised.exception.errors], ["symbol 'k' is already defined by -D"])


class ScriptErrors(unittest.TestCase):
    def test_messages(self):
        for text, *wanted in (
            (".if sped > 2\n.end\nspeed = 3", "1:5: symbol 'sped' is not defined"),
            ("if sped > 2: pass\nspeed = 3", "1:1: symbol 'sped' is not defined"),
            ('.if v == "on"\n.end\nv: nop', "1:5: '==' not supported between instances of 'int' and 'str'"),
            ('if v == "on": pass\nv: nop', "1:1: '==' not supported between instances of 'int' and 'str'"),
            (".for 3 in [1]\n.end", "1:6: cannot assign to literal"),
            (".if v = 5\n.end", "1:7: invalid syntax: '='"),
            ("s: .if e - s > 3\n nop\n.else\n .byte [0] * 5\n.end\ne:", "1:4: condition contradicts itself: taken as true it is false, and as false it is true"),
            (".for i in range(5 - (e - s))\n .byte i\n.end\ns: .byte [0] * (e2 - s2)\ne:\ns2: .if e - s < 1\n nop\n .end\ne2:", "1:1: value never settles: what the source makes of it changes it"),
            ("v = 3\nif True:\n    v = 4\n lda #v", "3:5: symbol 'v' is already defined on line 1"),
            ("n = 0\ndef f():\n    global n\n    n += 1\n f\n lda #n", "1:1: symbol 'n' is ambiguous: constant and Python variable"),
            ("if True: v = 4\nv: lda v\n bne v", "2:1: symbol 'v' is already defined on line 1"),
            (".if 0\n.elsif 1\n nop\n.endif", "1:1: '.if' was never closed", "2:1: unknown directive '.elsif'", "4:1: unknown directive '.endif'"),
            (".if 0\n nop\n.else if 1\n nop\n.end if", "3:1: invalid syntax: 'if 1'"),
            (".macro m\n.if 0\n.esle\n.end\n.end", "3:1: unknown directive '.esle'"),
            (".if 1:\n.else:\n.end\n.for i in [1]:\n.end", "1:1: invalid syntax: ':'", "2:1: invalid syntax: ':'", "4:1: invalid syntax: ':'"),
            (".macro m(p, q)\n.end\n m 1, 2", "1:9: invalid syntax: '(p, q)'"),
            (".macro m p\n lda p\n.end\ndef f():\n    v = 3\n    m 3\n f", "6:5: 'm' in Python code"),
            ("def f():\n    .byte 3\n f", "2:5: '.byte' in Python code"),
            (".macro use bank\n jsr bank.play\n.end\n use sond\n.namespace sound\nplay: rts\n.end", "2:6: symbol 'sond' is not defined"),
            (".macro m\n .byte i\n.end\n.for i in [1]\n m\n.end", "2:8: symbol 'i' is out of scope: defined where the macro is used"),
            (".macro bump\n inc total\n.end\n.namespace shop\ntotal: .byte 1\n.end\n.macro twice n\ntotal = n * 2\n bump\n lda #total\n.end\n twice 5",
             "2:6: symbol 'total' is out of scope: defined on line 5 in namespace 'shop'"),
            (".macro m\n jsr play\n.end\n.namespace s\nplay: rts\n m\n.end", "2:6: symbol 'play' is out of scope: defined on line 5 in namespace 's'"),
            (".macro m op\n {opp} #1\n {op #1\n.end\n m lda", "2:3: symbol 'opp' is not defined", "3:2: '{' was never closed"),
            (" .word [t{i} for i in range(3)]", "1:11: symbol 'i' is used in { } before its definition"),
            (".macro f\n.end\ndef f(): pass", "3:1: macro 'f' is already defined on line 1"),
            (" lda #f(1)\ndef f(n): return n", "1:7: symbol 'f' is used before its definition"),
            ("if 1: total += 1\n .byte total", "1:1: symbol 'total' is not defined"),
            ("import nowhere\nfrom nowhere import f\n f 3\n lda #f(3)\n ldq", "1:1: ModuleNotFoundError: No module named 'nowhere'", "2:1: ModuleNotFoundError: No module named 'nowhere'", "5:2: unknown instruction 'ldq'"),
            (" nop\nexit()", "2:1: symbol 'exit' is not defined"), (" nop\nimport sys\nsys.exit()", "3:1: SystemExit"),
            ("s: nop\ne: .assert cycles(s, e) < 9", "2:12: TypeError: '<' not supported between instances of 'cycles' and 'int'"),
            ("def f(): return 1//0\n" + " f\n" * 70, f"1:1: ZeroDivisionError: {ZERO_DIVISION}"),
            (".for i in [1, 2]\nl{3}: nop\n.end", "2:1: symbol 'l3' is already defined on this line"),
            (".for n in [1]\n.end\n lda n", "3:6: symbol 'n' is not defined"),
            ("v = 1\n.namespace s\n .byte v\nv = 2\n.end", "3:8: symbol 'v' is used before its definition on line 4"),
            (".if 1\n nop", "1:1: '.if' was never closed"),
            (" nop\n.end", "2:1: unmatched '.end'"),
            (".if 1\n.endif\n ldq", "1:1: '.if' was never closed", "2:1: unknown directive '.endif'"),
            (".if 1\n.else\n.elif 1\n.end", "3:1: '.elif' after '.else'"),
            (".for i\n.end", "1:6: invalid syntax: 'i'"),
            (".for i in 5\n.end", "1:6: 'int' object is not iterable"),
            (".for i, j in [1]\n.end", "1:6: cannot unpack non-iterable int object"),
            (".macro lda\n.end", "1:8: cannot use instruction 'lda' as a macro"),
            (".macro m p, 3\n.end", "1:13: invalid syntax: '3'"),
            (".macro m p\n.end\n m\n m 1, 2\n m q=1", "3:2: m missing required argument: 'p'", "4:7: m takes 1 argument but 2 were given", "5:6: m got an unexpected keyword argument 'q'"),
            (" m 5\n.macro m p\n.end", "1:2: macro 'm' is used before its definition"),
            (" m\n.macro m\n.end", "1:2: macro 'm' is used before its definition"),
            (".macro m\nl: nop\n.end\n m\n jmp l", "5:6: symbol 'l' is out of scope: defined on line 2"),
            (".macro m\n m\n.end\n m", "2:2: maximum recursion depth exceeded in 'm'"),
            (SOUND + " jsr sound.mix\n jsr sound.ply\n jsr sound",
             "7:6: symbol 'mix' is private to 'sound'",
             "8:6: namespace 'sound' has no attribute 'ply'", "9:6: expected an integer, not namespace 'sound'"),
            (".namespace s, public=(p, q)\np:\n.end", "1:26: symbol 'q' is not defined in namespace 's'"),
            ("def f(p): pass\n f\n lda f", "2:2: f() missing 1 required positional argument: 'p'", "3:6: expected an integer, not 'function'"),
            ("def f():\n    lda #5\n    return 3\n ldq", "2:5: 'lda' in Python code"), ("def f():\n    uint8 [5]\n    return 3", "2:5: 'uint8' in Python code"),
            ("if 1:\n        nop", "2:9: 'nop' in Python code"),
            ("import os ; the files", "1:17: SyntaxError: invalid syntax"),
            ("def f(:\n    pass\n ldq", "1:7: SyntaxError: invalid syntax", "3:2: unknown instruction 'ldq'"),
            ("prnt(5)", "1:1: symbol 'prnt' is not defined"),
            ('error("no " + "good")\ndef f(): error("bad")\n f', "1:1: no good", "3:2: bad"),
            ('.include "nothing.inc"', "1:10: No such file or directory: 'nothing.inc'"),
            ('.include "a", "b"', "1:15: .include takes 1 argument but 2 were given"),
            ("a1: lda t + cycles(a1, t).max,x\nt:", "1:9: maximum recursion depth exceeded"),
            ('if 1: n = {k: 1}\nk:', "1:1: unhashable value: it is not known yet"),
        ):
            with self.subTest(text):
                found = errors(text)
                self.assertEqual(len(found), len(wanted), found)
                for f, w in zip(found, wanted):
                    self.assertTrue(f.startswith(w), f"{f!r}\nis not {w!r}")

    def test_braces_in_python(self):
        found, = errors('.for m in "A"\nn1.append(gs{m}.x)\n.end\n nop')  # the rest is not the same in every Python
        self.assertRegex(found, r"^2:\d+: SyntaxError: invalid syntax")

    def test_a_def_that_cannot_be_read(self):
        # Each Python has its own words and place for this. The uses of f are no news.
        (error,) = errors("def f(n:\n    return n\n f 3\n lda #f(3)")
        self.assertRegex(error, r"^[12]:\d+: SyntaxError: ")

    def test_print_shows_in_the_last_run(self):
        text = ("print('at', end1, f'{size(reset)}', sep='|')\nreset: nop\n.if end1 - reset > 2\n nop\n.end\n nop\n nop\nend1:")
        with contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(runs(text)[0], 2)
            errors("print(zz, 5)")
            self.assertEqual(errors("t: uint8 5\nprint(len(t))"), ["2:1: TypeError: object of type 'int' has no len()"])
            zero, = errors("def f(a): print(a // (b - b))\nb: nop\n f(b)")
            self.assertRegex(zero, "^1:1: ZeroDivisionError: (integer division or modulo|division) by zero$")  # by the version of Python
        self.assertEqual(out.getvalue(), "at|516|4\n? 5\n?\n?\n")
        self.assertIn("print() got an unexpected keyword argument 'sepp'", errors("print(1, sepp=2)")[0])

    def test_what_has_no_end(self):
        with unittest.mock.patch.object(rp6asm, "MAX_ITEMS", 1000):
            goes_on = "too many statements: limit 1000"
            for text in ("while True: asm(' nop')", "while True: asm('')", ".for i in range(99)\n.for j in range(99)\n.end\n.end"):
                self.assertRegex(" ".join(errors(text)), rf"^\d:\d+: {goes_on}$")
            many = "too many values: limit 1000"
            self.assertEqual(errors("import itertools\n.for i in itertools.count()\n.end"), ["2:11: " + many])
            self.assertEqual(errors(" .byte range(9999)"), ["1:8: " + many])
            self.assertEqual(errors("t = [0] * 9999\n .byte t"), ["1:5: " + many])
            self.assertEqual(errors(".for i in range(n)\n.end\nn = 9999"), ["1:11: " + many])

    def check_lines(self, text, *wanted):
        found = full_errors(text)
        self.assertEqual(len(found), len(wanted), found)
        for f, w in zip(found, wanted):
            self.assertTrue(f.startswith("t.asm:" + w), f"{f!r}\nis not {w!r}")

    def test_the_body_of_a_macro_is_wrong(self):
        self.check_lines(".macro m\n ldq #1\n.end\n nop\n m\n m", "2:2: error: unknown instruction 'ldq'", "5:2: note: used here")

    def test_the_argument_is_wrong(self):
        self.check_lines(".macro m q\n lda #q\n.end\n.macro n z\n m z+1\n.end\n n 300",
                         "7:4: error: byte must be in range(0, 256), not 301", "2:2: note", "5:2: note")
        self.check_lines(".macro m op\n {op} #1\n.end\n m ldq", "4:4: error: unknown instruction 'ldq'", "2:2: note")
        self.check_lines('def m(n):\n    asm("""\n  lda #n\n  lda #zz\n    """)\n m 300',
                         "4:8: error: symbol 'zz' is not defined", "6:2: note", "6:4: error: byte must be in range(0, 256), not 300", "3:3: note")

    def test_python_fails(self):
        self.check_lines("def f(n):\n    return [1][n]\ndef g(n):\n    return f(n)\n nop\n .byte g(3)",
                         "2:5: error: IndexError: list index out of range", "4:5: note", "6:2: note")
        self.check_lines("x1 = 1\nif 1:\n    y1 = 1//0", "3:5: error: ZeroDivisionError")

    def test_columns_after_braces(self):
        self.check_lines(".for i in [1000]\n .byte {i}-999, zz\n.end", "2:17: error: symbol 'zz' is not defined")

    def test_a_warning(self):
        program = build("def f(): warning('hm')\n f\n nop")
        self.assertEqual(rp6asm.report(program.warnings), ["t.asm:2:2: warning: hm"])


TARGET = 0x50


def draw(program, n, *more):
    program.asm(" .byte n, len(more), TARGET")


class FromPython(unittest.TestCase):
    def test_names(self):
        p = rp6asm.Program()
        local = 5
        p.asm("reset: .byte local, TARGET, K", K=7)
        draw(p, 1)
        draw(p, 2, 3)
        p.asm(".if end - reset > 3\n .byte 9\n.end\nend:")
        self.assertEqual(p.build().pieces, [(0x200, bytes([5, 0x50, 7, 1, 0, 0x50, 2, 1, 0x50, 9]))])

    def test_a_function_of_the_script_is_a_macro(self):
        def put(n):
            p.asm("l: .byte n, <l")
        p = rp6asm.Program()
        p.asm(" put 1\n put k\nk = 2")
        self.assertEqual(p.build().pieces, [(0x200, bytes([1, 0, 2, 2]))])

    def test_more_after_a_question(self):
        p = rp6asm.Program()
        p.asm("s: jmp later")
        with self.assertRaises(rp6asm.BuildError):
            p.value("s")
        p.asm("later: nop")
        n = p.value("later") - p.value("s")
        p.asm(" lda #n")
        self.assertEqual(p.build().pieces, [(0x200, bytes.fromhex("4C0302 EA A903"))])

    def test_a_subclass_can_use_any_name(self):
        class Mine(rp6asm.Program):
            def call(self, op):
                self.asm(" lda #op")

            def label(self):
                self.call(1)
            text = run = find = where = scope = data = None
        p = Mine()
        p.label()
        p.asm(".macro two n\nl: lda #n\n.end\n two 2")
        self.assertEqual(p.build().pieces, [(0x200, bytes.fromhex("A901 A902"))])

    def test_a_mistake_names_the_calls(self):
        p = rp6asm.Program()

        def store(v):
            p.asm(" lda #v")

        def poke():
            store(300)
        poke()
        with self.assertRaises(rp6asm.BuildError) as raised:
            p.build()
        (error,) = raised.exception.errors
        first = store.__code__.co_firstlineno
        self.assertEqual((error.line - first, error.notes[0][1] - first, error.notes[1][1] - first), (1, 4, 5))

    def test_a_line_break_in_a_text(self):
        p = rp6asm.Program()
        p.asm(""" .byte "a\n" """)
        with self.assertRaisesRegex(rp6asm.BuildError, "unterminated string literal"):
            p.build()


class Operations(unittest.TestCase):
    """The macros of rp6asm.inc for the operations of the RIA."""

    HEAD = '.include "rp6asm.inc"\n.segment RP6ASM, at=$1000\nv = $20\n .org $0200\nreset: '

    def test_numbers(self):
        """What goes on XSTACK and in the registers, with 0 for an stz."""
        def pushed(data):
            """The operands of the lda and stz up to the sta RIA_OP."""
            out, i = [], 0
            while data[i : i + 5] != b"\xA9" + data[i + 1 : i + 2] + b"\x8D\xEF\xFF":
                op, to = data[i], data[i + 1 : i + 3] if data[i] == 0x9C else data[i + 3 : i + 5]
                value = 0 if op == 0x9C else data[i + 1] if op == 0xA9 else f"v+{data[i + 1] - 0x20}"
                out.append((value, {0xEC: "", 0xF4: "A=", 0xF6: "X="}[to[0]]))
                i += 3 if op == 0x9C else 5
            return " ".join(f"{to}{value:02X}" if isinstance(value, int) else to + value for value, to in out)

        for line, want in (
            # The first value is as short as its sign allows.
            *((f"f_lseek #{value}, #0, #3", short + " 00 A=03") for value, short in (
                ("0", "00"), ("127", "7F"), ("128", "00 80"), ("-128", "80"), ("-129", "FF 7F"), ("32767", "7F FF"),
                ("32768", "00 80 00"), ("8388607", "7F FF FF"), ("8388608", "00 80 00 00"), ("-1", "FF"))),
            ("read_xstack #255, #3", "FF A=03"), ("read_xstack #256, #3", "01 00 A=03"),
            ("f_lseek v, #SEEK_END, v", "v+3 v+2 v+1 v+0 02 A=v+0"),
            ("f_lseek uint16(v), #0, #3", "00 v+1 v+0 00 A=03"), ("f_lseek int16(v), #0, #3", "v+1 v+0 00 A=03"),
            ("read_xstack uint8(v), #3", "v+0 A=03"),
            # Those after it are whole.
            ("read_xram #1, #2, #3", "01 00 02 A=03"), ("read_xram v, uint8(v), v", "v+1 v+0 00 v+0 A=v+0"),
            ("ria_exit #5", "A=05 X=00"), ("ria_exit uint8(v)", "A=v+0 X=00"),
            # 64 bits are pushed, also when they are the last.
            ("localtime #200", "00 C8"), ("localtime v", " ".join(f"v+{i}" for i in reversed(range(8)))), ("localtime", ""),
        ):
            with self.subTest(line):
                self.assertEqual(pushed(code(self.HEAD + line)), want)

    def test_names(self):
        """An operation's own names mean something in its values, and others
        are free for the program."""
        self.assertEqual(code(self.HEAD + "lda #open_file.O_CREAT\n lda #f_lseek.op"), bytes.fromhex("A910 A91D"))
        self.assertEqual(errors(self.HEAD + "lda #SEEK_END"), ["5:13: symbol 'SEEK_END' is not defined"])
        for name in ("path", "string", "push", "SEEK_END"):
            with self.subTest(name):
                self.assertEqual(errors(self.HEAD + f"f_lseek #0, #SEEK_END, #1\n xstack_pop {name}\n{name}: nop"), [])

    def test_python_keeps_its_own(self):
        """No operation is in the way of a function of Python."""
        self.assertEqual(code("""import time as clock
.include "rp6asm.inc"
.segment RP6ASM, at=$1000
def mode():
    clock.time()
    with open(rp6502.__file__) as f:
        return f.mode
import rp6502
 .org $0200
reset: time
 .byte time.op, mode()"""), bytes.fromhex("A93F 8DEFFF 20F1FF 3F") + b"r")
        for text in ("import time", "from os import remove"):
            self.assertRegex(errors('.include "rp6asm.inc"\n' + text)[0], r"^2:1: macro '(time|remove)' is already defined at ")

    def test_value(self):
        program = build('.include "rp6asm.inc"\nreset: nop\ndef five(): return 5')
        self.assertEqual(program.value("close_file").op, 0x15)
        self.assertEqual(program.value("five")(), 5)

    def test_registers(self):
        """a and ax are what is in the registers, for the last value."""
        call = "8DEFFF 20F1FF"
        for line, want in (
            ("close_file a", "8DF4FF A915" + call), ("f_lseek #0, #1, A", "8DF4FF 9CECFF A9018DECFF A91D" + call),
            ("ria_exit a", "8DF4FF 9CF6FF A9FF 8DEFFF"), ("ria_exit ax", "8DF4FF 8EF6FF A9FF 8DEFFF"),
        ):
            with self.subTest(line):
                self.assertEqual(code(self.HEAD + line), bytes.fromhex(want))
        self.assertEqual(build(self.HEAD + "xstack_pop v, ax").pieces, build(self.HEAD + "xstack_pop v").pieces)
        last = "8: register '{}' is not the last argument".format
        for line, want in (
            ("close_file ax", "8: expected 'uint8', not register 'ax'"), ("read_xstack a, #1", last("a")),
            ("remove ax", last("ax")), ('ria_exec "x", a', last("a")), ("localtime a", last("a")),
            ("xstack_push a, #1", "8: expected an address, not register 'a'"),
            ("lda ax", "12: cannot use register 'ax' as a value"),
        ):
            with self.subTest(line):
                self.assertEqual(errors(self.HEAD + line), ["5:" + want])
        self.assertEqual(errors("AX: nop"), ["1:1: cannot use register 'AX' as a symbol"])

    def test_lists(self):
        """A list is the same as its items with commas."""
        def same(listed, written):
            self.assertEqual(build(self.HEAD + listed).pieces, build(self.HEAD + written).pieces)
        same('xstack_push ["AB", [$CC, 1]]', 'xstack_push b"AB\\xCC\\1"')
        same("xstack_push range(3)", 'xstack_push b"\\0\\1\\2"')
        same("xreg 1, 0, 1, [3, [2, v]], 0", "xreg 1, 0, 1, 3, 2, v, 0")
        same("xreg 1, 0, 1, [v]", "xreg 1, 0, 1, v")
        same('ria_exec ["x", "3"], (v)', 'ria_exec "x", "3", (v)')
        self.assertEqual(errors(self.HEAD + "xstack_push range(256), #2"), [])
        self.assertEqual(errors(self.HEAD + 'remove ["a", "b"]'), ["5:8: expected a string, not 'list'"])
        self.assertIn("too many bytes for XSTACK: limit 512", errors(self.HEAD + 'xstack_push "x" * 513')[0])

    def test_data_in_the_call(self):
        """A text or a list for the data of a call is put on XSTACK by the call, and so
        is a struct at a label.
        catches: the data pushed after the values that follow it, or a struct
        pushed at another size than its own."""
        def same(call, written):
            self.assertEqual(build(self.HEAD + call).pieces, build(self.HEAD + written).pieces)
        same('write_xstack "Hi", #1', 'xstack_push "Hi"\n write_xstack #1')
        same('write_xstack ["Hi", $0D], #1', 'xstack_push ["Hi", $0D]\n write_xstack #1')
        same("mktime v", "xstack_push v, #size(tm)\n mktime")
        same('strftime v, "%Y"', 'xstack_push v, #size(tm)\n strftime "%Y"')
        self.assertEqual(errors(self.HEAD + 'write_xstack "Hi"'), ["5:8: expected 'uint8', not 'str'"])

    DECLARED = """
 rts
keys: .byte "Fire", 1
 .byte 2
.struct pair
low: .res uint8
high: .res uint16
.end
.segment VARS
untyped: .res 2
byte: .res uint8
wide: .res uint16
small: .res int8
four: .res uint8 * 4
both: .res pair
when: .res tm
times: .res tm * 2
long: .res 513
full: .res 512
K = $4000
"""

    def test_types_of_variables(self):
        """A variable has the type of its declaration, which a call need not repeat.
        catches: the variable after it read as its high byte."""
        for line, same in (
            ("ria_exit byte", "ria_exit uint8(byte)"), ("ria_exit four[1]", "ria_exit uint8(byte+5)"),
            ("ria_exit both.low", "ria_exit uint8(byte+8)"), ("read_xstack byte, byte", "read_xstack uint8(byte), uint8(byte)"),
            ("xstack_push four, byte", "xstack_push four, uint8(byte)"), ("xstack_pop four, wide", "xstack_pop four, uint16(wide)"),
            ("xstack_pop four, both.high", "xstack_pop four, uint16(both+1)"),
            # Without one, it is as long as the call wants.
            ("ria_exit untyped", "ria_exit int16(untyped)"), ("ria_exit four+1", "ria_exit int16(four+1)"),
        ):
            with self.subTest(line):
                self.assertEqual(build(self.HEAD + line + self.DECLARED).pieces, build(self.HEAD + same + self.DECLARED).pieces)
        for line, want in (
            ("close_file wide", "expected 'uint8', not 'uint16'"), ("ria_exit small", "expected 'int16', not 'int8'"),
            ("close_file four", "expected 'uint8', not '(uint8 * 4)'"), ("xstack_push keys, four", "expected 'uint16', not '(uint8 * 4)'"),
            ("close_file both", "expected 'uint8', not 'pair'"), ("localtime when", "expected 'int64', not 'tm'"),
            ("xstack_push keys, untyped", "the count needs a size: uint8() or uint16()"),
            ("xstack_push keys, untyped+1", "the count needs a size: uint8() or uint16()"),
        ):
            with self.subTest(line):
                self.assertEqual(errors(self.HEAD + line + self.DECLARED), ["5:8: " + want])

    def test_labels_of_data(self):
        """A label where a call takes data stands for all its bytes, and a struct has the
        size of its type also where no label is.
        catches: a size that nobody knows, such as that of keys+1, taken from the label."""
        for line, same in (
            ("write_xstack keys, #1", "xstack_push keys, #6\n write_xstack #1"), ("write_xstack four, byte", "xstack_push four, #4\n write_xstack byte"),
            ("write_xstack four[1], #1", "xstack_push four+1, #1\n write_xstack #1"), ("write_xstack full, #1", "xstack_push full, #512\n write_xstack #1"),
            ("mktime when", "xstack_push when, #18\n mktime"), ("mktime times[1]", "xstack_push times+18, #18\n mktime"),
            ("mktime times+18", "xstack_push times+18, #18\n mktime"), ("mktime full", "xstack_push full, #18\n mktime"),
            ("mktime (wide)", "xstack_push (wide), #18\n mktime"),
        ):
            with self.subTest(line):
                self.assertEqual(build(self.HEAD + line + self.DECLARED).pieces, build(self.HEAD + same + self.DECLARED).pieces)
        for place in ("keys+1", "$4000", "K", "(wide)", "uint8(keys)", "#5"):
            with self.subTest(place):
                self.assertEqual(errors(self.HEAD + f"write_xstack {place}, #1" + self.DECLARED), [
                    "5:8: not a label: use xstack_push with a count"])
        self.assertEqual(errors(self.HEAD + "mktime times" + self.DECLARED), ["5:8: expected 'tm', not '(tm * 2)'"])
        # In xstack_push too, where a place that is no label needs a count. A # makes a number of it.
        self.assertEqual(build(self.HEAD + "xstack_push keys" + self.DECLARED).pieces, build(self.HEAD + "xstack_push keys, #6" + self.DECLARED).pieces)
        for line, want in (
            ("xstack_push keys+1", "not a label: use xstack_push with a count"), ("mktime #5", "expected an address, not a number"), ("mktime #when", "expected an address, not a number"),
            ("xstack_push #keys, #2", "expected an address, not a number"), ("xstack_pop #keys", "expected an address, not a number"), ("remove #keys", "expected a string, not a number"),
        ):
            with self.subTest(line):
                self.assertEqual(errors(self.HEAD + line + self.DECLARED), [f"5:8: {want}"])
        for line in ("write_xstack long, #1", "xstack_push long, #513", "xstack_pop long, #513"):
            with self.subTest(line):
                self.assertEqual(errors(self.HEAD + line + self.DECLARED), ["5:8: too many bytes for XSTACK: limit 512"])
        # catches: of several only the first.
        self.assertEqual(errors(self.HEAD + "xstack_push keys, #600\n xstack_pop keys, #700\n xstack_push [1] * 513" + self.DECLARED), [
            f"{line}: too many bytes for XSTACK: limit 512" for line in ("5:8", "6:2", "7:2")])

    def test_data_in_extended_ram(self):
        """The 6502 takes data from RAM, so a label of extended RAM is the mistake that it is after an lda.
        catches: a call that sends what RAM has at the same address."""
        text = self.HEAD + "{}\n.xram\nxs: .byte \"abc\", 0\nend1:\n.end\n.segment ZP, at=0\nptr: .res uint16\nbuf: .res 8"
        for line, column in (
            ("write_xstack xs, #STDOUT", 21), ("xstack_push xs", 20), ("xstack_push xs, #3", 20), ("xstack_push xs+1, #3", 20), ("xstack_pop xs, #3", 19), ("mktime xs", 15),
            ("open_file xs, #O_RDONLY", 18), ("close_file xs", 19), ("close_file uint8(xs)", 25), ("xstack_push (xs), #3", 21), ("ria_exec xs", 17),
        ):
            with self.subTest(line):
                self.assertEqual(errors(text.format(line)), [f"5:{column}: 'xs' is in XRAM"])
        for line in "read_xram #xs, #4, #0", "xstack_push buf, #end1-xs", "xstack_push (ptr), #3", "xstack_push buf+(end1-xs), #1", "xreg 0, 0, 0, xs":
            with self.subTest(line):
                self.assertEqual(errors(text.format(line)), [])

    def test_definitions(self):
        program = build('.include "rp6asm.inc"\nreset: nop')
        f_stat, mktime, uint8 = map(program.value, ("f_stat", "mktime", "uint8"))
        self.assertEqual((f_stat.params, f_stat.pop), ({"path": "string"}, program.value("f_stat_t")))
        self.assertEqual((mktime.params, mktime.pop), ({"tm": program.value("tm")}, program.value("int64")))
        self.assertIs(program.value("getcwd").returns, uint8)

    def test_mistakes(self):
        for line, want in (
            ('open_file "x"', "8: open_file takes 2 arguments but 1 was given"), ("strftime", "8: strftime takes 1 argument but 0 were given"),
            ("close_file #300", "8: uint8 must be in range(0, 256), not 300"), ("f_lseek #0, #128, #1", "8: int8 must be in range(-128, 128), not 128"),
            ("close_file uint16(v)", "8: expected 'uint8', not 'uint16'"), ("xstack_push v, int32(v)", "8: expected 'uint16', not 'int32'"),
            ("write_xstack v, v", "8: not a label: use xstack_push with a count"),
            ("xstack_push v, #512", None),
            ("xstack_push v, v", "8: the count needs a size: uint8() or uint16()"), ("xstack_pop v, v", "8: the count needs a size: uint8() or uint16()"),
            ("xstack_pop v, (v)", "8: the count needs a size: uint8() or uint16()"), ("xstack_pop v, int8(v)", "8: expected 'uint16', not 'int8'"),
            ("xstack_push v, \"a\"", "8: expected 'uint16', not 'str'"), ("xstack_push v, [1]", "8: expected 'uint16', not 'list'"),
            ("xstack_pop v, uint8(v)", None), ("xstack_pop v, uint16(v)", None), ("xstack_pop v, #100", None), ("xstack_pop v, a", None),
            ("xstack_pop v, ax", None), ("xstack_pop v", None),
            ("close_file nothing", "19: symbol 'nothing' is not defined"), ("close_file #", "20: expected a value after '#'"),
            (f'remove "{"x" * 256}"', "8: string is too long: 256 characters, limit 255"), (f'remove "{"x" * 255}"', None),
        ):
            with self.subTest(line[:40]):
                self.assertEqual(errors(self.HEAD + line), [f"5:{want}"] if want else [])
        with open(os.path.join(TOOLS, "rp6asm.inc")) as f:
            line = 1 + f.read().split("\nclose_file ")[0].count("\n") + 1
        self.assertEqual(errors(self.HEAD + "nop\nclose_file: nop\n close_file #1"), [
            f"6:1: macro 'close_file' is already defined at {os.path.normpath(os.path.join(TOOLS, 'rp6asm.inc'))}:{line}"])
        self.assertEqual(build('.include "rp6asm.inc"\nreset: close_file #1').memory().count("RP6ASM"), 0)

    def test_raw(self):
        """A function gets what it marks as raw as it was written."""
        program = build("""
def show(one: raw, *rest: raw, last: raw = None):
    for r in (one, *rest, last):
        asm(".byte r.form, r.value")
FIVE = 6
reset: show (FIVE), #FIVE+1, (1)+2, "a", last=#1
""")
        self.assertEqual(program.pieces[0][1], b"(\6#\7\3a#\1")


def line_files(data, at):
    """The files of the program at a place of a .debug_line, and where its
    code is. It knows only what rp6asm.py writes."""
    code = at + 12 + int.from_bytes(data[at + 8 : at + 12], "little")
    *_, files = data[at + 12 : code].partition(b"\2\1\x08\2\x0b")
    return [name.decode() for name in files[1:-2].split(b"\0\0")], code


def line_folders(data, at):
    """The directories of the program at a place of a .debug_line."""
    code = at + 12 + int.from_bytes(data[at + 8 : at + 12], "little")
    folders, *_ = data[at + 12 : code].partition(b"\2\1\x08\2\x0b")
    count = folders.index(b"\1\1\x08") + 3
    return [name.decode() for name in folders[count + 1 : -1].split(b"\0")][: folders[count]]


def line_rows(data):
    """The (address, file, line) of each row of a .debug_line, with None for
    the file where a run ends. It knows only what rp6asm.py writes."""
    def uleb():
        nonlocal at
        value = shift = 0
        while True:
            byte = data[at]
            at += 1
            value |= (byte & 0x7F) << shift
            shift += 7
            if byte < 0x80:
                return value, shift, byte
    at, rows = 0, []
    while at < len(data):
        end = at + 4 + int.from_bytes(data[at : at + 4], "little")
        files, code = line_files(data, at)
        at, addr, file, line = code, 0, 1, 1
        while at < end:
            op = data[at]
            at += 1
            if op >= 13:
                addr, line = addr + (op - 13) // 14, line + (op - 13) % 14 - 5
                rows.append((addr, files[file], line))
            elif op == 0 and data[at + 1] == 2:
                addr = int.from_bytes(data[at + 2 : at + 6], "little")
                at += 6
            elif op == 0:
                rows.append((addr, None, 0))
                addr, file, line = 0, 1, 1
                at += 2
            else:
                value, shift, last = uleb()
                if op == 3:
                    line += value - (1 << shift if last & 0x40 else 0)
                elif op == 2:
                    addr += value
                else:
                    file = value
    return rows


class ElfFile(unittest.TestCase):
    LEVELS = """
.xram
ball: .byte [0] * 2
tiles: .byte [0] * 256
.end
.region level, at=$4000, max=$6000
.segment CODE, at=$0200
.struct Point
x: .res 1
y: .res 2
.end
.macro twice
        nop
        nop
.end
reset:  jsr go
        twice
        .for i in range(60)
        lda words+i
        .end
        jsr castle.C1
        rts
go:     rts
words:   .word 1, 2, 3
.segment VARS
points: .res Point * 2
.segment CODE
SPEED = -3
.overlay castle, in=level
.segment C1
.end
.overlay cave, in=level
.segment C2
.end
.asset "castle", castle.data
.asset "cave", cave.data
.in castle.C1
door:   inc keys
        rts
keys:   .byte 0
.end
.in cave.C2
bats:   rts
.end
"""

    def setUp(self):
        self.program = build(self.LEVELS)
        self.elf = Elf(self.program.elf())
        self.symbols = {s.name: s for s in self.elf.symbols()}

    def home(self, name):
        return self.elf.sections[self.symbols[name].section].name

    def test_sections_hold_the_bytes(self):
        for name in "CODE", "castle.C1", "cave.C2":
            self.assertEqual(self.elf.section(name).data, self.program.bytes(name))

    # catches: a label of one overlay, or of XRAM, taken for another at its address.
    def test_each_symbol_is_in_its_section(self):
        self.assertEqual((self.home("door"), self.home("bats"), self.home("ball")), ("castle.C1", "cave.C2", "org_0000"))
        self.assertFalse(self.elf.section("org_0000").flags & Elf.ALLOC)
        kinds = {n: self.symbols[n][1:4] for n in ("reset", "go", "words", "points", "tiles", "keys")}
        go = self.program.value("go")
        self.assertEqual(kinds, {
            "reset": (0x200, go - 0x200, "function"), "go": (go, self.program.value("words") - go + 6, "function"),
            "words": (go + 1, 6, "object"), "points": (self.program.value("VARS"), 6, "object"), "tiles": (2, 256, "object"), "keys": (0x4004, 1, "object")})
        # catches: a name of a region of XRAM that is a number, as one of RAM is, or that is in an overlay of the region.
        for label in "first: .byte [0] * 1\n", "":
            elf = Elf(build(f".xram\n{label}.region room, at=$1010, max=$1100\n.end\n.region low, at=$4000, max=$5000\n"
                            ".overlay o, in=room\n.segment T\n .byte 1, 2\n.end\n.asset \"o\", o.data\n nop").elf())
            homes = {s.name: s.section for s in elf.symbols()}
            memory = {row[0]: tuple(row[1:3]) for row in elf.memory()}
            self.assertEqual([memory[homes[name]] for name in ("room", "room", "room.end")], [(1, None)] * 3)
            self.assertEqual((memory[homes["o"]], homes["low"]), ((1, "o"), Elf.ABSOLUTE))

    def test_the_memory_table(self):
        memory = self.elf.section(".rp6.memory")
        strings = self.elf.sections[memory.link].data
        rows = {}
        for home, xram, overlay, region, unit, _ in struct.iter_unpack("<6I", memory.data):
            names = [Elf._string(strings, n) if n else None for n in (overlay, region)]
            rows[self.elf.sections[home].name] = (xram, *names, unit)
        self.assertEqual(rows["CODE"], (0, None, None, 0xFFFFFFFF))
        self.assertEqual(rows["org_0000"], (1, None, None, 0xFFFFFFFF))
        self.assertEqual((rows["castle.C1"][:3], rows["cave.C2"][:3]), ((0, "castle", "level"), (0, "cave", "level")))
        elf = Elf(build(".region main, at=$0200, holds=CODE\n.segment CODE\nreset: rts\n.segment T, at=$4000\n nop").elf())
        self.assertEqual({elf.sections[row[0]].name: row[2:4] for row in elf.memory()}, {"CODE": (None, "main"), "T": (None, None)})
        info = self.elf.section(".debug_info").data
        for name, label in ("castle.C1", b"door\0"), ("cave.C2", b"bats\0"):
            unit = rows[name][3]
            size = 4 + int.from_bytes(info[unit : unit + 4], "little")
            self.assertIn(label, info[unit : unit + size])

    # catches: a name that is lost, as no byte follows it in its segment.
    def test_a_label_in_an_empty_segment(self):
        program = build("reset: jsr heap\n rts\n.segment HEAP, at=$5000\nheap:")
        found = names(program)
        self.assertEqual((found["heap"], found["HEAP"]), (0x5000, 0x5000))
        # A function without a size would have all the addresses after it.
        self.assertEqual([s.name for s in Elf(program.elf()).symbols() if s.kind == "function"], ["reset"])

    # The oracle is the program itself. A line of a macro is the line that uses it.
    def test_every_instruction_has_its_line(self):
        rows = line_rows(self.elf.section(".debug_line").data)
        use = self.LEVELS.split("\n").index("        twice") + 1
        expected = []
        for item in self.program.instructions():
            line = use if item.op == "nop" else item.where.line
            if not expected or expected[-1] != line:
                expected.append(line)
        self.assertEqual([line for _, file, line in rows if file], expected)

    # The oracle is the source: the line that a name is said to be defined on begins with it.
    # catches: a name without the line that defines it (also in a file that makes no instruction), with that of
    # another, or in the wrong file.
    # catches: a file in the directory of the units that is named with its whole path, which a reader then joins
    # to that directory again, and one outside of it that is named from it.
    def test_every_name_has_the_line_that_defines_it(self):
        before = os.getcwd()
        with tempfile.TemporaryDirectory() as folder:
            folder = os.path.realpath(folder)
            texts = {"t.asm": self.LEVELS + '.include "in/sub/a.asm"\n.include "b.asm"\n',
                     "a.asm": "SIZE = 4\nmore: nop\nlast: .byte SIZE\n",
                     "b.asm": "ROOM = 2\nspare: .byte [0] * ROOM\n"}  # fmt: skip
            os.makedirs(os.path.join(folder, "in", "sub"))
            for name in os.path.join("in", "sub", "a.asm"), "b.asm":
                with open(os.path.join(folder, name), "w") as f:
                    f.write(texts[os.path.basename(name)])
            os.chdir(os.path.join(folder, "in"))
            try:
                program = rp6asm.Program(folder)
                program.source(texts["t.asm"], "t.asm")
                elf = Elf(program.build().elf())
            finally:
                os.chdir(before)
        found, named = {}, set()
        for unit in Dwarf.read(elf):
            lines = elf.section(".debug_line").data
            files, _ = line_files(lines, unit.attributes["stmt_list"])
            self.assertEqual((unit.attributes["comp_dir"], unit.attributes["name"]), (os.path.join(folder, "in"), "t.asm"))
            self.assertEqual((line_folders(lines, unit.attributes["stmt_list"]), files[0]), ([os.path.join(folder, "in")], "t.asm"))
            named.update(files)
            for die in unit.children:
                if "decl_line" in die.attributes:
                    found[die.attributes["name"]] = files[die.attributes["decl_file"]], die.attributes["decl_line"]
        self.assertEqual(named, {"t.asm", "sub/a.asm", os.path.join(folder, "b.asm")})
        for name in "reset", "go", "words", "points", "SPEED", "ball", "tiles", "door", "keys", "bats", "more", "last", "ROOM", "spare":
            file, line = found[name]
            self.assertRegex(texts[os.path.basename(file)].split("\n")[line - 1], rf"^{name}\s*[:=]")


class CallFrames(unittest.TestCase):
    """What a debugger is told of the stack. A line says it as call+1, where
    a jsr led to the routine and it has pushed one byte since."""

    def check(self, text):
        program = build(".org $0200\n" + text)
        walk = rp6asm.StackWalk(rp6asm.ElfWriter(program))
        expected, found = [], []
        for (_, addr), item in walk.items.items():
            note = program._sources["t.asm"].split("\n")[item.where.line - 1].partition(";")[2].strip()
            if note:
                kind, pushed = walk.states.get((_, addr), walk.UNKNOWN)
                expected.append((item.where.line, note))
                found.append((item.where.line, f"{kind}+{pushed}" if pushed else kind))
        self.assertTrue(expected)
        self.assertEqual(found, expected)

    def test_pushes_and_branches(self):
        self.check("""reset: ldx #$FF
        txs             ; start
        jsr one         ; start
        rts
one:    pha             ; call
        phx             ; call+1
        beq :+          ; call+2
        plx             ; call+2
        pla             ; call+1
        rts             ; call
:       ply             ; call+2
        pla             ; call+1
        jmp two         ; call
two:    php             ; call
        jsr one         ; call+1
        plp             ; call+1
        rts             ; call
""")

    # catches: a stack that is made up where the program does not tell.
    def test_what_is_not_certain(self):
        self.check("""reset: jsr one
        jsr two
        jsr three
        jsr four
        jmp (table)
table:  .word other
other:  nop             ; unknown
        rts
one:    beq :+          ; call
        pha             ; call
:       nop             ; unknown
        rts
two:    pla             ; call
        nop             ; unknown
        pla
        rts
three:  jsr save        ; call
        nop             ; unknown
        rts
save:   ply             ; call
        plx
        pha
        phx
        phy
        rts
four:   jsr two         ; call
        nop             ; call
        rts
""")

    def test_an_interrupt_ends_in_rti(self):
        self.check("""reset: rts
irq:    pha             ; interrupt
        jsr ack         ; interrupt+1
        pla             ; interrupt+1
        rti             ; interrupt
ack:    rts             ; call
""")

    # catches: a routine taken for code that ria_exit goes on to.
    def test_nothing_follows_an_exit(self):
        self.check("""reset: jsr ack
        lda #$FF        ; start
        sta $FFEF       ; start
irq:    pha             ; interrupt
        lda #$14        ; interrupt+1
        sta $FFEF       ; interrupt+1
        pla             ; interrupt+1
        rti             ; interrupt
ack:    ldx #$FF        ; call
        stx $FFEF       ; call
two:    nop             ; unknown
        rts
""")

    # catches: the store that all calls share taken for one that only exits.
    def test_a_store_that_exits_and_calls(self):
        self.check("""reset: lda #$14
        jsr call        ; start
        lda #-1         ; start
        sta $FFEF       ; start
leave:  lda #$FF        ; unknown
call:   sta $FFEF       ; call
        jmp $FFF1       ; call
""")

    # catches: a return by jmp (ret) taken for one that leaves S as it was,
    # or for one that moves it.
    def test_a_return_by_an_address_in_memory(self):
        self.check("""reset: jsr one
        jsr two
        rts
one:    jsr save        ; call
        nop             ; unknown
        rts
two:    jsr inline      ; call
        nop             ; call
        rts
save:   ply             ; call
        plx
        pha
        phx
        jmp ($10)
inline: ply             ; call
        plx
        jmp ($10)
""")

    # catches: a rule that is not what llvm-mos writes for the same stack.
    def test_the_rules_are_those_of_llvm_mos(self):
        path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "host", "emu", "dwtest.elf")
        frames = Elf.read(path).section(".debug_frame").data
        for pushed in 0, 1, 2, 3, 4:
            self.assertIn(Dwarf.stack_rules(pushed), frames)
        for pushed in 0, 1, 4:
            self.assertIn(Dwarf.stack_rules(pushed, True), frames)


class Start(unittest.TestCase):
    def reset(self, text):
        rom = build(text).rom()
        return rom.data.get(0xFFFC, 0) | rom.data.get(0xFFFD, 0) << 8

    def test_reset_vector(self):
        self.assertEqual(self.reset(" nop\nreset: nop"), 0x201)
        self.assertEqual(self.reset(" nop\n .org $FFFC\n .word $1234"), 0x1234)
        # catches: a label named start taken for where the program begins.
        self.assertEqual(self.reset("start: nop\nmain: nop\n .org $FFFC\n .word main"), 0x201)
        self.assertFalse(build("start: nop").rom().has_reset_vector())
        # One in a namespace or in an overlay is another name.
        self.assertFalse(build(" nop\n.namespace boot\nreset: nop\n.end").rom().has_reset_vector())
        self.assertEqual(self.reset(" nop\n.namespace boot\nreset: nop\n.end\nreset = boot.reset"), 0x201)
        overlay = ".segment L, at=$300\n nop\n.overlay o, init=rom\n.segment B, at=$400\n nop\nreset: nop\n.end\n"
        self.assertEqual(self.reset(overlay + "reset = o.reset"), 0x401)
        self.assertEqual(self.reset(overlay + "reset: jmp o.reset"), 0x301)

    # catches: bytes at $FFFC that do not count because there is a reset too, or an ELF file that does not say where the program starts.
    def test_what_says_where_it_starts(self):
        for text, want in (
            ("reset: nop\n .org $FFFA\n .word 0, reset, 0", 0x200), (" nop\nreset: nop\n .org $FFFC\n .word $200", 0x200), (" nop\nstart: nop\n .org $FFFC\n .byte <start, >start", 0x201),
            (" nop\nreset: nop", 0x201), (" nop\nreset = * - 1", 0x200), (".macro m\nreset: nop\n.end\n m\n m\nreset: nop", 0x202), (" nop", 0),
        ):
            with self.subTest(text):
                self.assertEqual((self.reset(text), Elf(build(text).elf()).entry), (want, want))

    def test_one_reset(self):
        for text, want in (
            ("reset: nop\nreset: nop", "t.asm:2:1: error: symbol 'reset' is already defined on line 1"),
            ("reset: nop\n .org $FFFD\n .byte 2", "t.asm:3:2: error: reset vector must be 2 bytes, not 1"),
        ):
            with self.subTest(text), self.assertRaises(rp6asm.BuildError) as raised:
                build(text).rom()
            self.assertEqual(str(raised.exception).split("\n")[0], want)
        self.assertEqual(self.reset(".weak\nreset = l\n.end\nl: nop\nreset: nop"), 0x201)

    def test_nothing_to_start(self):
        for text, want in (
            (" nop\nreset = 70000", "t.asm:2:9: error: invalid 'reset': address must be in range(0, 65536), not 70000"),
            (" nop\nreset = 'A' * 1.0", "t.asm:2:9: error: invalid 'reset': expected an integer, not 'float'"),
            (" nop\n .org $FFFD\n .byte 7", "t.asm:3:2: error: reset vector must be 2 bytes, not 1"),
        ):
            with self.subTest(text), self.assertRaises(rp6asm.BuildError) as raised:
                build(text).rom()
            self.assertTrue(str(raised.exception).startswith(want), raised.exception)
        with self.assertRaises(rp6asm.BuildError):
            build(" nop", reset="x").rom()
        self.assertFalse(build("main: nop").rom().has_reset_vector())


class Command(unittest.TestCase):
    START = "-D", "reset=$0200"  # for a source where the label would be in the way

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)

    def listing(self, name="p.lst"):
        """The lines of a listing, without what it says about the memory."""
        with open(os.path.join(self.dir.name, name)) as f:
            return f.read().split("\n\nRAM  ")[0].splitlines()

    def run_command(self, source, *args):
        path = os.path.join(self.dir.name, "p.asm")
        with open(path, "w", encoding="utf-8") as f:
            f.write(source)
        run = subprocess.run(
            [sys.executable, os.path.join(TOOLS, "rp6asm.py"), "p.asm", *args],
            cwd=self.dir.name, capture_output=True, text=True)
        return run.returncode, run.stdout, run.stderr

    def test_files(self):
        status, out, err = self.run_command("\ufeffreset: lda #N\n", "-D", "N=$10", "-l", "-o", "q.rp6502")
        self.assertEqual((status, out, err), (0, "", ""))
        symbols = Symbols(os.path.join(self.dir.name, "q.elf"))
        self.assertEqual((symbols["reset"], symbols["N"]), (0x200, 16))
        self.assertEqual("".join(self.listing("q.lst")).split(), ["0200", "A9", "10", "2", "reset:", "lda", "#N"])

    def test_depfile(self):
        self.write("a #b.inc", " .byte file(\"d$.bin\")\n")
        self.write("d$.bin", "x")
        self.run_command('.include "a #b.inc"', "--depfile", "p.d")
        folder = os.path.realpath(self.dir.name).replace("\\", "/")
        with open(os.path.join(self.dir.name, "p.d")) as f:
            made, *sources = f.read().split(" \\\n  ")
        self.assertEqual(os.path.realpath(made[:-1]).replace("\\", "/"), folder + "/p.rp6502")
        self.assertEqual([s.strip().rsplit("/", 1)[1] for s in sources], [r"a\ \#b.inc", "d$$.bin", "p.asm"])

    def test_errors(self):
        status, _, err = self.run_command(" ldq\n lda w\n")
        self.assertEqual(status, 1)
        first, second = err.splitlines()
        self.assertTrue(first.startswith("p.asm:1:2: error: unknown instruction 'ldq'"))
        self.assertEqual(second, "p.asm:2:6: error: symbol 'w' is not defined")
        self.assertFalse(os.path.exists(os.path.join(self.dir.name, "p.rp6502")))

    def test_a_warning_still_writes_the_rom(self):
        self.assertEqual(self.run_command(" lda 'A'", *self.START), (
            0, "", "p.asm:1:6: warning: 'A' is the address $41, not a character\n"))
        self.assertTrue(os.path.exists(os.path.join(self.dir.name, "p.rp6502")))

    # catches: a ROM that does nothing when it is loaded, with no word why.
    def test_a_rom_with_no_reset(self):
        status, out, err = self.run_command(" nop\n")
        warning = "asm:1:1: warning: ROM cannot start: symbol 'reset' is not defined\n"
        self.assertEqual((status, out, err), (0, "", "p." + warning))
        self.assertEqual(self.run_command(" nop\ndef test_it(rom): pass\n", "--test"), (0, "", "p." + warning))
        self.assertTrue(os.path.isfile(os.path.join(self.dir.name, "p.rp6502")))
        for source, args in ((" nop\n .org $FFFC\n .word $200\n", ()), ("reset: nop\n", ()), (" nop\n", self.START)):
            with self.subTest(source):
                self.assertEqual(self.run_command(source, *args), (0, "", ""))
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            build("reset: nop").write(os.path.join(self.dir.name, "q.rp6502"), build(" .org $300\n nop"))  # which is a part of the other's
            self.assertEqual(err.getvalue(), "")
            build(" nop").write(os.path.join(self.dir.name, "q.rp6502"))
        self.assertEqual(err.getvalue(), "t." + warning)

    def test_the_cycles_in_the_listing(self):
        self.run_command(".macro m\n lda $1201,x\n pha\n sta $20\n.end\nl: beq l\n m\n .byte 1, 2, 3, 4, 5", "-l", *self.START)
        self.assertEqual(self.listing()[5:], [
            "0200  F0 FE        2+         l: beq l",
            "0202  BD 01 12 48  10+         m", "0206  85 20",
            "0208  01 02 03 04 05           .byte 1, 2, 3, 4, 5"])

    def write(self, name, text):
        path = os.path.join(self.dir.name, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)

    def test_several_files(self):
        self.write("inc/a.asm", '.include "b.asm"\n')
        self.write("inc/b.asm", " .byte k, double(k)\n")
        self.write("helper.py", "def double(n):\n    return n * 2\n")
        source = 'from helper import double\nreset: nop\nk = 1\n.include "inc/a.asm"\nwarning("hm")\n'
        self.assertEqual(self.run_command(source, "-l"), (0, "", "p.asm:5:1: warning: hm\n"))
        self.assertEqual(self.listing()[3:], [
            ' ' * 30 + '.include "inc/a.asm"', ' ' * 30 + '.include "b.asm"',
            "0201  01 02                    .byte k, double(k)", ' ' * 30 + 'warning("hm")'])
        self.write("inc/b.asm", " ldq\n")
        status, _, err = self.run_command(source)
        lines = [line.replace(os.sep, "/") for line in err.splitlines()]
        self.assertTrue(lines[0].startswith("inc/b.asm:1:2: error: unknown instruction 'ldq'"), err)
        self.assertEqual(lines[1:], [
            "inc/a.asm:1:1: note: used here", "p.asm:4:1: note: used here", "p.asm:5:1: warning: hm"])

    SHAPES = '''
import rp6asm
from rp6asm import asm, warning
rows = []
def copy(src, dst, count):
    def one(i): rp6asm.asm(" lda src+i\\n sta dst+i")
    for i in range(count):
        one(i)
    rows.append(count)
    if count > 9: warning("long")
def fail():
    asm("""
        ldq
    """)
def wave(a, b): return [b, a]
'''

    def test_python_in_its_own_file(self):
        self.write("shapes.py", self.SHAPES)
        # The .if makes the source run again, which must not collect rows twice.
        source = "from shapes import copy, wave, rows\n copy $20, $30, 2\n.byte wave(1, 2), rows\n.if n\n nop\n.end\nn = 1"
        self.assertEqual(self.run_command(source, "-l", *self.START), (0, "", ""))
        with open(os.path.join(self.dir.name, "p.lst")) as f:
            self.assertIn("0208  02 01 02 ", f.read())
        self.assertEqual(self.run_command("from shapes import *\n copy 1, 2, 10", *self.START)[2], "p.asm:2:2: warning: long\n")
        status, _, err = self.run_command("import shapes\n shapes.fail")
        self.assertEqual(err.splitlines()[1:], ["p.asm:2:2: note: used here"])
        self.assertTrue(err.startswith("shapes.py:13:9: error: unknown instruction 'ldq'"), err)
        self.write("shapes.py", "x = 1\ndef f(n)\n    pass\n")
        status, _, err = self.run_command("from shapes import f\n f 5")
        self.assertRegex(err, r"^shapes.py:2:\d+: error: SyntaxError: .*\np.asm:1:1: note: used here\n$")

    def test_python_in_its_own_file_from_a_script(self):
        self.write("shapes.py", self.SHAPES)
        for _ in range(2):  # each Program has a module of its own
            p = rp6asm.Program(self.dir.name)
            p.asm("from shapes import copy, rows\n copy 1, 2, 1\n .byte rows")
            self.assertEqual(p.build().pieces, [(0x200, bytes.fromhex("A501 8502 01"))])
        self.assertNotIn("shapes", sys.modules)
        with self.assertRaisesRegex(RuntimeError, "no program is being assembled"):
            rp6asm.asm(" nop")

    def test_where_files_are_found(self):
        self.write("lib/one.asm", "from two import two\n .byte two\n")
        self.write("lib/two.py", "from three import two\n")
        self.write("lib/three.py", "two = 2\n")
        self.write("more/five.inc", "five = 5\n")
        self.write("more/six.py", "six = 6\n")
        self.write("pack/seven.py", "seven = 7\n")
        source = '.include "lib/one.asm"\n.include "five.inc"\nimport six, pack.seven\n .byte five, six.six, pack.seven.seven\n nop'
        self.assertEqual(self.run_command(source, "-l", "-I", "more", *self.START), (0, "", ""))
        with open(os.path.join(self.dir.name, "p.lst")) as f:
            self.assertIn("0201  05 06 07 ", f.read())
        self.write("lib/one.asm", '.include "../more/five.inc"\n')
        status, _, err = self.run_command(source, "-I", "more")
        self.assertEqual(err.replace(os.sep, "/"), "p.asm:2:1: error: 'more/five.inc' is already included at lib/one.asm:1\n")

    def test_python_in_the_listing(self):
        # The bytes stand beside the line outside all functions that led to them.
        self.write("early.py", "from rp6asm import asm\nasm(' iny')\n")
        self.run_command("def f(n):\n    asm(' lda #n')\nfor i in range(2):\n    f(i)\nf(7)\nimport early", "-l", *self.START)
        self.assertEqual([line[:21].rstrip() for line in self.listing()], [
            "", "", "", "0200  A9 00 A9 01  4", "0204  A9 07        2", "0206  C8           2"])

    def test_loops_in_the_listing(self):
        # catches: the bytes and cycles of all turns on the lines of one
        self.write("a.inc", " nop\n")
        self.run_command(
            ".for i in range(2)\n lda #i\n .if i\n nop\n .end\n .include \"a.inc\"\n.end\n"
            ".for i in range(2)\n inx\n.end\n.for i in range(9)\n .byte i\n.end\n"
            "for i in range(2):\n asm('dex')\n asm('dey')", "-l", *self.START)
        blank = " " * 30
        self.assertEqual(self.listing(), [
            blank + ".for i in range(2)",
            "0200  A9 00        2           lda #i", blank + " .if i", blank + " nop", blank + " .end",
            blank + ' .include "a.inc"', "0202  EA           2           nop",
            "0203  A9 01        2           lda #i", "0205  EA           2           nop",
            blank + ' .include "a.inc"', "0206  EA           2           nop",
            blank + ".end", blank + ".for i in range(2)",
            "0207  E8           2           inx", "0208  E8           2           inx",
            blank + ".end", blank + ".for i in range(9)",
            "0209  00 01 02 03 04 05 06 07  .byte i", "0211  08", blank + ".end", blank + "for i in range(2):",
            "0212  CA           2           asm('dex')", "0213  88           2           asm('dey')",
            "0214  CA           2           asm('dex')", "0215  88           2           asm('dey')"])

    def test_space_in_the_listing(self):
        self.run_command(" nop\nv: .align 100\n rts", "-l", *self.START)
        self.assertEqual(self.listing()[1:], [
            "0201  00 00 00 00 00 00 00 00 v: .align 100", "      ...", "0258  60           6           rts"])
        # Only the address of what is not loaded.
        self.run_command(".segment V, at=9, init=res\nv: .res 99\n .align 16\nw: .res 1\n.xram\n.byte 5\n.segment XV, init=res\nx1: .res 30\n"
                         " .align 32\n.end\n .org $200\n nop", "-l", *self.START)
        self.assertEqual([line[:30].rstrip() for line in self.listing()], [
            "", "0009", "006C", "0070", "", "0000  05", "", "0001", "001F", "", "", "0200  EA           2"])

    def test_the_source_is_not_overwritten(self):
        source = os.path.join(self.dir.name, "p.asm")
        with open(source, "w") as f:
            f.write(" nop")
        for outputs in ([source, "q.elf"], ["q.rp6502", os.path.join(self.dir.name, ".", "p.asm")]):
            self.assertIn("error: output file is also a source file", rp6asm.clash(["none.inc", source], outputs))
        self.assertIn("error: duplicate output file", rp6asm.clash([source], ["q.elf", "q.elf"]))
        self.assertIsNone(rp6asm.clash([source], ["q.rp6502", "q.elf"]))
        for name, line in ("p.rp6502", ' .byte file("p.rp6502")'), ("p.elf", '.byte file("p.elf")'):
            self.write(name, "; 1")
            status, _, err = self.run_command(line)
            self.assertEqual((status, err), (1, f"{name}: error: output file is also a source file\n"))
            with open(os.path.join(self.dir.name, name)) as f:
                self.assertEqual(f.read(), "; 1")

    def test_define_arguments(self):
        self.assertEqual(rp6asm.define_argument("N"), ("N", 1))
        self.assertEqual(rp6asm.define_argument('N=len("abc")'), ("N", 3))
        for text in ("a=5", "if=3", "N=", "N=v", "N=1//0"):
            with self.subTest(text), self.assertRaises(argparse.ArgumentTypeError):
                rp6asm.define_argument(text)

    @unittest.skipUnless(os.path.exists(EMU), "no emulator; set RP6502_EMU")
    def test_the_include(self):
        """Our own file is found last, and what xreg sends."""
        source = '.include "rp6asm.inc"\nreset: xreg {}\n .org $300\nl:\nk = $1000'
        for args, pushed in (
            ("0, 0, 0, $1000", "0000001000"), ("1, 2, 3", "010203"), ("1, 0, 1, 3, 3, $FF00, -1, 0, 160", "0100010003 0003FF00 FFFF0000 00A0"),
            ("0, 0, 0, k, l", "0000001000 0300"),
        ):
            with self.subTest(args):
                table = bytes.fromhex(pushed)[::-1]
                want = bytes.fromhex(f"A2{len(table):02x} BD0C02 8DECFF CA D0F7 80{len(table):02x}") + table + bytes.fromhex("A901 8DEFFF 20F1FF")
                self.assertEqual(build(source.format(args)).pieces, [(0x200, want)])
        # The names in it are its own: a subroutine goes on after one.
        self.assertEqual(errors(source.format("1, 0, 0, 1\n rts\nn: nop\n.assert size(reset) == n - reset")), [])
        # What a value has to be is said at the line with the xreg.
        for value, want in (
            ("$12345", "word must be in range(0, 65536), not 74565"), ("1.5", "expected an integer, not 'float'"),
            ('"ab"', "expected an integer, not 'str'"),
        ):
            for args, col in ((value, 22), ("k", 22), ("1, 2, 3, 4, 5, " + value, 8)):
                with self.subTest(args=args):
                    text = source.format("0, 0, 0, " + args).replace("$1000", value)
                    found = errors(text)
                    self.assertEqual(len(found), 1, found)
                    self.assertTrue(found[0].startswith(f"2:{col}: {want}"), found)
        self.write("rp6asm.inc", "k = 5\n")
        self.assertEqual(self.run_command('.include "rp6asm.inc"\nreset: lda #k'), (0, "", ""))

    def test_once(self):
        """A file with a .once goes in only where its names cannot be seen."""
        self.write("k.inc", "; five\n.once\nk = 5\n nop\n")
        self.write("lib/sound.asm", '.include "../k.inc"\n .byte k\n')
        self.write("lib/k.inc", '.include "../k.inc"\n')
        two = '.include "k.inc"\n.include "lib/sound.asm"\n.include "lib/k.inc"\n'
        for text, want in (
            (two, "EA05"), ('.include "lib/sound.asm"\n.include "k.inc"\n .byte k', "EA0505"),
            ('.include "k.inc"\n.namespace s\n.include "k.inc"\n .byte k\n.end', "EA05"),
            ('.namespace s\n.include "k.inc"\n.include "k.inc"\n.end\n.namespace r\n.include "k.inc"\n.end\n.include "k.inc"', "EAEAEA"),
            ('.include "k.inc"\n.overlay o, init=res\n.include "k.inc"\n.segment S, at=$10\n .res k\n.end', "EA"),
            ('.once\n.include "p.asm"\n nop', "EA"),
        ):
            with self.subTest(text):
                self.assertEqual(self.run_command(text + "\n", *self.START), (0, "", ""))
                with open(os.path.join(self.dir.name, "p.rp6502"), "rb") as f:
                    self.assertIn(bytes.fromhex(want), f.read())
                program = rp6asm.Program(self.dir.name)
                program.source(text, os.path.join(self.dir.name, "p.asm"))
                self.assertEqual(program.build().pieces[0][1].hex().upper(), want)
        self.assertEqual(errors(".if 1\n.once\n.end\n.once 3"), [
            "2:1: '.once' must occur at the top level of a file", "4:7: invalid syntax: '3'"])

    def test_a_library(self):
        """Blocks in a file that is included, and what -D replaces."""
        self.write("lib.inc", ".once\n.weak\nRATE = 5\n.end\n.optional\nshow: lda #RATE\n rts\n.end\n.optional\ndec1: rts\n.end\n")
        text = '.include "lib.inc"\n.include "lib.inc"\nreset: jsr show\n'
        for more, want in ("", "A905 60 200002"), ("RATE = 7", "A907 60 200002"):
            program = rp6asm.Program(self.dir.name)
            program.source(text + more, os.path.join(self.dir.name, "p.asm"))
            self.assertEqual(program.build().pieces[0][1], bytes.fromhex(want))
        self.write("weak.inc", ".weak\nRATE = 5\n.end\n")
        for given, want in ((), b"\5\5"), (("-D", "game.RATE=7"), b"\7\5"), (("-D", "RATE=7"), b"\5\7"):
            text = '.namespace game\n.include "weak.inc"\nreset: .byte RATE\n.end\n.include "weak.inc"\n .byte RATE\n'
            self.assertEqual(self.run_command(text, *self.START, *given), (0, "", ""))
            with open(os.path.join(self.dir.name, "p.rp6502"), "rb") as f:
                self.assertIn(b"\n" + want, f.read())
        self.assertIn("error: argument -D: invalid symbol 'game.'", self.run_command("reset: nop", "-D", "game.=7")[2])

    def test_file(self):
        """Beside the source with the line, or the one that uses its function."""
        self.write("one.bin", "1")
        self.write("lib/two.bin", "2")
        self.write("more/three.bin", "3")
        self.write("lib/a.asm", ' .byte file("two.bin")\n.macro m n\n .byte file(n)\n.end\n')
        self.write("lib/h.py", "from rp6asm import asm, file\ndef f(name): return file(name)[::-1]\ndef g(): asm('.byte file(\"two.bin\")')\n")
        source = ('.include "lib/a.asm"\n m "one.bin"\nfrom lib.h import f, g\n .byte f("one.bin"), f("two.bin")\n g\n'
                  '.asset "a", file("three.bin")\n nop\n')
        self.assertEqual(self.run_command(source, "-I", "more", *self.START), (0, "", ""))
        rom = rp6asm.ROM()
        rom.add_rom_file(os.path.join(self.dir.name, "p.rp6502"))
        self.assertEqual(bytes(rom.data[0x200 + i] for i in range(6)), b"21122\xEA")
        self.assertEqual(rom.assets, [("a", b"3")])

    def test_a_silent_include_in_the_listing(self):
        self.write("a.inc", "K = 5\n.macro m\n nop\n.end\n")
        self.assertEqual(self.run_command('.include "a.inc"\n m\n', "-l", *self.START), (0, "", ""))
        self.assertEqual(self.listing(), [" " * 30 + '.include "a.inc"', "0200  EA           2           m"])

    def test_the_memory_option(self):
        status, out, err = self.run_command("reset: nop\n", "-m", "-l")
        self.assertEqual((status, err, out.split()[:3]), (0, "", ["RAM", "data", "res"]))
        with open(os.path.join(self.dir.name, "p.lst")) as f:
            self.assertTrue(f.read().endswith("nop\n\n" + out))

    def run_script(self, script):
        """Runs p.rp6502 with a script that is to pass."""
        self.write("p.txt", script)
        run = subprocess.run([EMU, "--phi2", "0", "--script", "p.txt", "p.rp6502"], cwd=self.dir.name,
                             stdin=subprocess.DEVNULL, capture_output=True, text=True)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)

    @unittest.skipUnless(os.path.exists(EMU), "no emulator; set RP6502_EMU")
    def test_levels(self):
        """Two programs in one ROM. The first loads its levels from assets."""
        self.write("picture.bin", "0123456789")
        self.write("driver.asm", '.segment driver, at=$7000\n nop\n.asset "credits", "two"\n')
        with open(os.path.join(HERE, "levels.asm")) as f:
            self.write("levels.asm", f.read())
        first, second = rp6asm.Program(self.dir.name), rp6asm.Program(self.dir.name)
        first.asm('.include "levels.asm"')
        second.asm('.include "driver.asm"')
        first.write(os.path.join(self.dir.name, "p.rp6502"), second)
        self.run_script("""
            wait "castle"
            wait "cave"
            wait status.exit != None within 60
            expect status.exit == 0
            expect uint8(picture, 2) == [$30, $31]
            expect uint8(picture_end - 1) == $39
            expect uint8(cave + size(CAVE) - 1) == 0
            expect uint8($7000) == $EA
            """)

    @unittest.skipUnless(os.path.exists(EMU), "no emulator; set RP6502_EMU")
    def test_keyboard(self):
        with open(os.path.join(HERE, "keyboard.asm")) as f:
            self.assertEqual(self.run_command(f.read()), (0, "", ""))
        self.run_script("""
            wait "Press A"
            keyboard.b = 1
            run 5
            keyboard.b = 0
            keyboard.a = 1
            wait status.exit != None within 60
            expect status.exit == 0
            """)

    @unittest.skipUnless(os.path.exists(EMU), "no emulator; set RP6502_EMU")
    def test_hello(self):
        with open(os.path.join(HERE, "hello.asm")) as f:
            text = f.read()
        # The bytes in zero page must not disturb the start.
        for source in (text, text.replace(".org $0200", ".org $20\nv: .byte [0] * 2\n .org $0200")):
            self.assertEqual(self.run_command(source), (0, "", ""))
            run = subprocess.run(
                [EMU, "--headless", "--phi2", "0", "--frames", "600", "p.rp6502"],
                cwd=self.dir.name, stdin=subprocess.DEVNULL, capture_output=True)
            self.assertEqual((run.returncode, run.stdout), (0, b"Hello, world!\r\n"))

    # -- With --test. A test that takes rom needs no emulator.

    def run_test(self, source, *args, emu=EMU):
        with unittest.mock.patch.dict(os.environ, {"RP6502_EMU": emu}):
            return self.run_command("reset: nop\nstop: bra stop\n" + source, "--test", *args)

    def test_asserts(self):
        source = """
calls = []
def f(v): calls.append(v); return v
def fails(check):
    try: check()
    except AssertionError as e: print(e)
def checks():
"""
        cases = (
            ("f(2) == 3", "2 == 3"), ("f(3) in [1, 2]", "3 in [1, 2]"), ("f('a') not in 'cat'", "'a' not in 'cat'"),
            ("f(0) is None", "0 is None"), ("f(3) < 3", "3 < 3"), ("1 < f(3) <= 2", "1 < 3 <= 2"),
            ("1 < f(1) <= f(2)", "1 < 1"), ("f(0)", "0"), ("not f([5])", "not [5]"), ("reset == 1", "512 == 1"),
            ("{'{}': 1} == 1", "{'{}': 1} == 1"))
        for i, (check, _) in enumerate(cases):
            source += f"    def c{i}(): assert {check}\n    yield c{i}\n"
        source += """
    def both(): assert f(1) == 1 and f(4) == 5 and f(6)
    yield both
    def long(): assert f("x" * 9999) == "line\\n" * 9
    yield long
    def own(): assert f(0), f"mine {f(7)}"
    yield own
def test_all(rom):
    for check in checks(): fails(check)
    assert 1 == 1 and f(8) < 9 and not f(0), f(9)
    print(calls)
"""
        status, out, err = self.run_test(source)
        self.assertEqual((status, err), (0, ""))
        *shown, both, long, own, calls = out.splitlines()
        self.assertEqual(shown, [f"expected {check}, got {values}" for check, values in cases])
        self.assertEqual(both, "expected f(4) == 5, got 4 == 5")
        self.assertLess(len(long), 500)
        self.assertEqual(own, "mine 7")
        # catches: a side worked out twice, or one that Python leaves out
        self.assertEqual(calls, str(
            [2, 3, "a", 0, 3, 3, 1, 0, [5], 1, 4, "x" * 9999, 0, 7, 8, 0]))

    def test_where_an_assert_is(self):
        # In a function of the source, or of a module beside it.
        self.write("helper.py", "def check(v):\n    assert v == 1\n")
        source = "from helper import check\ndef same(v):\n    assert v == 1\ndef test_a(rom):\n    same(2)\n" \
            "def test_b(rom):\n    check(2)\ndef test_c(rom):\n    file('no')\n"
        for name, line in ("a", "p.asm:5"), ("b", "helper.py:2"):
            status, out, err = self.run_test(source, name)
            self.assertEqual((status, out), (1, ""))
            self.assertTrue(err.endswith(line + ": error: expected v == 1, got 2 == 1\n"), err)
            self.assertEqual(len(err.splitlines()), 1)
        self.assertRegex(self.run_test(source, "c")[2], r"^p\.asm:11: error: No such file or directory: '.*'\n$")

    def test_another_exception(self):
        status, _, err = self.run_test("def test_a(rom):\n    1 + ''\n")
        self.assertEqual(status, 1)
        self.assertEqual([line for line in err.splitlines() if "File" in line], ['  File "p.asm", line 4, in test_a'])
        self.assertIn("    1 + ''", err)
        self.assertIn("TypeError", err.splitlines()[-1])

    def test_no_emulator(self):
        source = "def test_a(emu): pass\n"
        self.write("not_a_program", "")
        for emu in "", os.path.join(self.dir.name, "missing"), os.path.join(self.dir.name, "not_a_program"):
            for words in (), ("--seed", "1"):
                status, _, err = self.run_test(source, "a", *words, emu=emu)
                self.assertEqual((status, len(err.splitlines())), (1, 1), err)
        self.assertEqual(self.run_test(source, "b")[2], "p.asm: error: 'test_b' is not defined\n")
        self.assertIn("p.asm:3:", self.run_test(" foo <\n", "b")[2])
        self.assertEqual(self.run_test("def test_a(): pass\n")[2], "p.asm:3: error: test_a() missing required argument: 'emu' or 'rom'\n")

    def test_the_folder(self):
        # What a test finds beside its source and in the -I folders, and where its own files go.
        self.write("near.inc", ".byte 1\nreset = $200\n")
        self.write("inc/far.inc", ".byte 2\n")
        self.write("lib.py", "found = 3\n")
        self.assertEqual(self.run_test("""
import os
from rp6asm import Program
def test_a(rom):
    open("made.txt", "w").close()
    os.mkdir("sub")
    os.chdir("sub")
def test_b(rom):
    assert os.path.realpath("") == os.path.realpath(os.path.dirname(rom))
    import lib
    p = Program()
    p.asm('.org $200\\n.include "near.inc"\\n.include "far.inc"')
    p.write("other.rp6502")
    assert p.pieces[0][1] == b"\\1\\2" and file("near.inc")[:5] == b".byte" and lib.found == 3
""", "", "-I", "inc"), (0, "", ""))
        self.assertEqual({*os.listdir(self.dir.name)} - {"__pycache__"}, {"p.asm", "near.inc", "inc", "lib.py"})

    @unittest.skipUnless(os.path.exists(EMU), "no emulator; set RP6502_EMU")
    def test_with_the_emulator(self):
        # The status is that of the emulator, also in a function that does not have it.
        source = """
from rp6502 import Emu
def one(v): assert v == 1
def test_a(emu):
    emu("uint8($400) = 2")
    one(emu("uint8($400)"))
def test_b(rom):
    with Emu(rom) as other: one(other("uint8(reset)"))
def test_c(emu):
    emu("uint8(nope)")
def test_d(emu):
    emu(\"\"\"
        run 1
        nope\"\"\")
"""
        for name, value in ("a", 2), ("b", 0xEA):
            first, second = self.run_test(source, name)[2].splitlines()
            self.assertEqual(first, f"p.asm:5: error: expected v == 1, got {value} == 1")
            self.assertRegex(second, r"^PC=\$.* ROM=.*p\.rp6502$")
        # catches: a failed line with no place, or with two
        for name, line in ("c", 12), ("d", 16):
            first, second = self.run_test(source, name)[2].splitlines()
            self.assertEqual(first, f"p.asm:{line}: error: symbol 'nope' is not defined")
            self.assertRegex(second, r"^PC=\$.* ROM=.*p\.rp6502$")
        for words, want in (("--save-file", "x.sav"), "--save-file "), (("--save-file=x.sav",), "--save-file="), (
                ("--screenshot", "x.sav"), "--screenshot "):
            out = self.run_test("import sys\ndef test_a(rom): print(*sys.argv[1:])\n", "a", *words)[1]
            self.assertEqual(out[:len(want)], want)
            path = out[len(want):-1]
            self.assertTrue(os.path.isabs(path), out)
            # Windows has two names for the folder.
            self.assertEqual(os.path.realpath(path), os.path.join(os.path.realpath(self.dir.name), "x.sav"))


if __name__ == "__main__":
    unittest.main()
