#!/usr/bin/env python3
#
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

# Keep this file working on Python 3.9 for macOS.

"""A 65C02 assembler for the Picocomputer 6502.

    python3 rp6asm.py hello.asm

writes hello.rp6502, which runs, and hello.elf, for a debugger and for tests.
From Python:

    p = Program()
    p.asm(text)
    p.rom().write("hello.rp6502")

A source runs once, top to bottom. Each statement is a call of the Program
method with its name, and most add an Item to a segment. Names get their
values afterwards, in build(), which lays the items out until nothing moves.
Python can ask for such a value while the source runs. It gets a guess, and
if that was wrong the source runs again, with the values that the names had
at the end of this run: see Program._settle()."""

# Keep this file working on Python 3.9 for macOS.
#
# Python that is imported writes opcodes with the function asm() below, which
# adds to the program that is being assembled:
#
#     from rp6asm import asm

import argparse
import ast
import bisect
import builtins
import collections
import contextlib
import copy
import functools
import gc
import graphlib
import importlib.util
import inspect
import io
import itertools
import keyword
import linecache
import operator
import os
import re
import sys
import tempfile
import traceback
import warnings
from collections.abc import Iterator

from rp6502 import ROM, Dwarf, Elf, Emu, ScriptError, Strings

DEFAULT_ADDRESS = 0x0200
RAM_END = 0xFF00  # where the registers begin
MAX_ERRORS = 20
MAX_DEPTH = 60  # of macros and files in each other; Python itself stops at 1000 calls
MAX_RUNS = 5  # of the source, until every guess in it was right
MAX_QUESTIONS = 100_000  # of Python in one run, about values that it cannot know yet
MAX_ANSWERS = 20  # of one statement, that Program._foresee() looks at
MAX_ITEMS = 300_000  # in one program; all of a large BASIC is 70,000


# ---- Errors


class AsmError(Exception):
    """A mistake in a source. pos is an offset into the text of the statement
    at where, None for its first word, or what holds the wrong value. With no
    where it is the statement that runs."""

    def __init__(self, text, pos=None, where=None):
        super().__init__(text)
        self.text = text
        self.pos = pos
        self.where = where


class Broken(Exception):
    """A value that is missing because of a mistake reported elsewhere."""


# kind is error or warning, and notes are the places that led there.
# top is the place in the main source that led there.
Message = collections.namedtuple("Message", "file line column text notes kind top")


def report(messages):
    """The lines that show the Messages."""
    lines = []
    for m in messages:
        lines.append(f"{m.file}:{m.line}:{m.column}: {m.kind}: {m.text}")
        lines += ["%s:%d:%d: note: used here" % note for note in m.notes]
    return lines


class Endless(BaseException):
    """Ends a source that would never end, past what catches an Exception."""


class BuildError(Exception):
    """Every mistake found. Its text has the warnings too."""

    def __init__(self, messages):
        self.errors = [m for m in messages if m.kind == "error"]
        more = self.errors[MAX_ERRORS:]
        lines = report(messages[: messages.index(more[0])] if more else messages)
        if more:
            lines.append(f"and {len(more)} more errors")
        super().__init__("\n".join(lines))


@functools.lru_cache(None)
def trouble(e):
    """The text for an exception from an expression or a line of Python."""
    return f"{type(e).__name__}: {words_of(e)}" if str(e) else type(e).__name__


def words_of(e):
    """What Python says, with our words for the types that are ours."""
    return re.sub(f"'({'|'.join(KINDS)})'", lambda m: f"'{KINDS[m[1]]}'", str(e))


KINDS = {  # what a message calls these types
    "Cycles": "cycles", "Field": "int", "Scope": "namespace", "Struct": "struct", "Integer": "type", "Stored": "variable",
    "Later": "int", "Spot": "int", "Copy": "bytes"}  # fmt: skip


def bytes_of(count):
    return "1 byte" if count == 1 else f"{count} bytes"


def brief(value):
    """A number for a message."""
    return f"an integer of {value.bit_length()} bits" if abs(value) >> 64 else str(value)


def takes(what, most, count, noun="argument"):
    """The message about too many arguments."""
    return f"{what} takes {most} {noun}{'s' * (most != 1)} but {count} {'was' if count == 1 else 'were'} given"


def invalid_syntax(text):
    return f"invalid syntax: '{cut(text.strip())}'"


def misread(text, after, what="a symbol"):
    """The message about a text that is not what has to follow a word."""
    return invalid_syntax(text) if text.strip() else f"expected {what} after '{after}'"


def unexpected(char):
    """The message about a character that begins nothing."""
    if not char.isprintable():
        return f"invalid non-printable character U+{ord(char):04X}"
    if not char.isascii():
        return f"invalid character '{char}' (U+{ord(char):04X})"
    return invalid_syntax(char)


#
# An instruction has forms, named by how its operand is written; n is an
# address. Each form has a zero page opcode, an absolute one after a slash,
# or both. The rows named cycles are for the instructions below them. A +
# is one cycle more if the index leads into another page.

class Cycles(collections.namedtuple("Cycles", "min max")):
    __slots__ = ()

    def __str__(self):
        """As the datasheet has it: a + is for more, if it comes to that."""
        return f"{self.min}+" if self.max > self.min else str(self.min)


OPCODES = {}
CYCLES = {}  # by opcode, the least and the most it takes, but for decimal mode


def _opcodes():
    forms = "a # n n,x n,y (n,x) (n),y (n)".split()
    table = """
        cycles .  2  3/4   4/4+  4/4+  6    5+ 5
        adc    .  69 65/6D 75/7D /79   61   71 72
        and    .  29 25/2D 35/3D /39   21   31 32
        cmp    .  C9 C5/CD D5/DD /D9   C1   D1 D2
        eor    .  49 45/4D 55/5D /59   41   51 52
        lda    .  A9 A5/AD B5/BD /B9   A1   B1 B2
        ora    .  09 05/0D 15/1D /19   01   11 12
        sbc    .  E9 E5/ED F5/FD /F9   E1   F1 F2
        bit    .  89 24/2C 34/3C .     .    .  .
        cpx    .  E0 E4/EC .     .     .    .  .
        cpy    .  C0 C4/CC .     .     .    .  .
        ldx    .  A2 A6/AE .     B6/BE .    .  .
        ldy    .  A0 A4/AC B4/BC .     .    .  .
        cycles .  .  3/4   4/5   4/5   6    6  5
        sta    .  .  85/8D 95/9D /99   81   91 92
        stx    .  .  86/8E .     96    .    .  .
        sty    .  .  84/8C 94    .     .    .  .
        stz    .  .  64/9C 74/9E .     .    .  .
        cycles 2  .  5/6   6/6+  .     .    .  .
        asl    0A .  06/0E 16/1E .     .    .  .
        lsr    4A .  46/4E 56/5E .     .    .  .
        rol    2A .  26/2E 36/3E .     .    .  .
        ror    6A .  66/6E 76/7E .     .    .  .
        cycles 2  .  5/6   6/7   .     .    .  .
        inc    1A .  E6/EE F6/FE .     .    .  .
        dec    3A .  C6/CE D6/DE .     .    .  .
        tsb    .  .  04/0C .     .     .    .  .
        trb    .  .  14/1C .     .     .    .  .
        cycles .  .  /3    .     .     /6   .  /6
        jmp    .  .  /4C   .     .     /7C  .  /6C
        cycles .  .  /6    .     .     .    .  .
        jsr    .  .  /20   .     .     .    .  ."""
    for row in table.strip().splitlines():
        op, *cells = row.split()
        if op == "cycles":
            cycles = cells
            continue
        entry = OPCODES[op] = {}
        for form, cell, times in zip(forms, cells, cycles):
            if cell != ".":
                codes = [int(code, 16) if code else None for code in cell.split("/")]
                entry[form] = (*codes, None)[:2]
                for code, time in zip(codes, times.split("/")):
                    if code is not None:
                        CYCLES[code] = Cycles(int(time[0]), int(time[0]) + len(time) - 1)
        if "a" in entry:  # "asl" alone is "asl a"
            entry[""] = entry["a"]
    alone = """
        2 clc 18 cld D8 cli 58 clv B8 sec 38 sed F8 sei 78 nop EA
        2 dex CA dey 88 inx E8 iny C8 tax AA tay A8 tsx BA txa 8A txs 9A tya 98
        3 pha 48 php 08 phx DA phy 5A stp DB wai CB
        4 pla 68 plp 28 plx FA ply 7A
        6 rti 40 rts 60
        7 brk 00"""
    for row in alone.strip().splitlines():
        time, *words = row.split()
        for op, code in zip(words[::2], words[1::2]):
            OPCODES[op] = {"": (int(code, 16), None)}
            CYCLES[int(code, 16)] = Cycles(int(time), int(time))
    OPCODES["brk"]["#"] = (0x00, None)  # a byte for the interrupt handler to read
    for bit in range(8):
        OPCODES[f"rmb{bit}"] = {"n": (0x07 + 16 * bit, None)}
        OPCODES[f"smb{bit}"] = {"n": (0x87 + 16 * bit, None)}
        OPCODES[f"bbr{bit}"] = {"n,n": (0x0F + 16 * bit, None)}
        OPCODES[f"bbs{bit}"] = {"n,n": (0x8F + 16 * bit, None)}
        for code in (0x07, 0x87):
            CYCLES[code + 16 * bit] = Cycles(5, 5)
            CYCLES[code + 8 + 16 * bit] = Cycles(5, 7)
    for op, code in BRANCHES.items():
        OPCODES[op] = {"n": (code, None)}
        CYCLES[code] = Cycles(3 if op == "bra" else 2, 4)
        if op != "bra":
            OPCODES["j" + op[1:]] = {"n": (code, None)}


BRANCHES = {
    "bcc": 0x90, "bcs": 0xB0, "beq": 0xF0, "bmi": 0x30, "bne": 0xD0,
    "bpl": 0x10, "bra": 0x80, "bvc": 0x50, "bvs": 0x70,
}  # fmt: skip
_opcodes()
JUMPS = {"j" + op[1:] for op in BRANCHES if op != "bra"}

# How a message shows a form.
SHOWN = {
    "a": "a", "#": "#value", "n": "address", "n,x": "address,x",
    "n,y": "address,y", "(n,x)": "(address,x)", "(n),y": "(address),y",
    "(n)": "(address)", "n,n": "address,address",
}  # fmt: skip

# ---- Expressions
#
# An expression is Python's, with a few spellings of its own. It is cut into
# tokens, those are written as Python, and Python compiles a function of the
# program names in it.
#
# We inject a space into each program name in the syntax tree, so that there
# is no namespace conflict with the names of Python. First comes the kind of
# name, then the space, then what was typed:
#
#     score + 1       name score
#     sound.play      name sound.play
#     @next           local next
#     :-  :++         back 1, ahead 2
#     *               current address
#     wave(5)         function wave
#     wave(draw)      argument draw
#     unsafe(mix)     unsafe mix
#     draw is None    given draw

NAME, LOCAL, BACK, AHEAD, HERE = "name", "local", "back", "ahead", "current"
CALLED, PASSED, UNSAFE, GIVEN = "function", "argument", "unsafe", "given"


def prefix(function):
    """A < > or ^, which says what is wrong with a value that is no number."""

    @functools.wraps(function)
    def call(value):
        try:
            return function(value)
        except TypeError:
            number(value, None)
            raise

    return call


@prefix
def _low(value):
    return value & 0xFF


@prefix
def _high(value):
    return value >> 8 & 0xFF


@prefix
def _bank(value):
    return value >> 16 & 0xFF


PREFIXES = {"<": _low, ">": _high, "^": _bank}


# The kind and the name for each token that Python cannot read.
TYPED = {
    "local": lambda text: (LOCAL, text[1:]),
    "anonymous": lambda text: (AHEAD if text[1] == "+" else BACK, str(len(text) - 1)),
    "here": lambda text: (HERE, "address"),
}


class Formula:
    """An expression with program names in it. refs has a (kind, name, pos)
    for each. With no function it is the first name plus a number, which is
    most operands."""

    __slots__ = ("refs", "function", "plus", "pos")

    def __init__(self, refs, function, plus, pos):
        self.refs = refs
        self.function = function
        self.plus = plus
        self.pos = pos


class Token:
    __slots__ = ("kind", "text", "pos", "depth", "python")

    def __init__(self, kind, text, pos, depth, python=None):
        self.kind = kind  # number, text, name, local, anonymous, here, word, prefix or op
        self.text = text
        self.pos = pos
        self.depth = depth  # how many brackets it is in; for a bracket, those around the pair
        self.python = python or text


TOKEN = re.compile(
    r"""\s*(?:
      (?P<text>[rRbBfFuU]{0,2}"{3}(?:\\[\s\S]|(?!"{3})[^\\])*"{3}|[rRbBfFuU]{0,2}"(?!"")(?:\\.|[^"\\\n])*"|[rRbBfFuU]{1,2}'(?:\\.|[^'\\\n])*')
    | (?P<char>'(?:\\.[^'\n]*|[^'\\\n]+)')
    | (?P<hex>\$\w*)
    | (?P<number>0[xXbBoO]\w+|\d[\d_]*(?:\.\d+)?(?:[eE][-+]?\d+)?)
    | (?P<name>[A-Za-z_]\w*)
    | (?P<local>@[A-Za-z_]\w*)
    | (?P<anonymous>:(?:\++|-+)(?!\s*[\w$%("'@\[]))
    | (?P<op>&&|\|\||\*\*|//|<<|>>|<=|>=|==|!=|[-+*/%&|^~<>()\[\]{},.:=\#])
    | (?P<end>$)
    )""",
    re.VERBOSE | re.ASCII,
)
BINARY = re.compile(r"%(\w*)", re.ASCII)
# What can begin a value: after a "*" it means that the "*" unpacks a list.
VALUE_NEXT = re.compile(r"""\s*(?!(?:if|else|and|or|in|is|not|for)\b)[\w$("'@\[]""", re.ASCII)
SPACE = re.compile(r"\s*", re.ASCII)
CLOSERS = {")": "(", "]": "[", "}": "{"}
BEGINS_VALUE = {"not", "lambda", "None", "True", "False", "await", "yield"}  # words of Python


@contextlib.contextmanager
def quiet():
    """Around what Python reads, for which it can print warnings of its own."""
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        yield


def tokenize(text, pos=0):
    """The tokens of an operand or of a dot word's arguments, from pos on."""
    out = []
    after_value = False
    opened = []
    while True:
        m = TOKEN.match(text, pos)
        if not m:
            raise unreadable(text, pos)
        kind = m.lastgroup
        word = m[kind]
        start = m.start(kind)
        pos = m.end()
        if kind == "end":
            break
        python = None
        is_value = kind != "op"
        depth = len(opened)
        if kind == "op":
            if not after_value and word in ("<<", ">>"):
                word = word[0]  # two prefixes
                pos -= 1
            if not after_value and word == "%":
                kind, is_value = "number", True
                word = "%" + BINARY.match(text, start)[1]
                pos = start + len(word)
                if not re.fullmatch("%[01_]*[01]", word):
                    raise AsmError(f"invalid binary literal '{word}'", start)
                python = "0b" + word[1:].lstrip("_")
            elif not after_value and word == "*" and not VALUE_NEXT.match(text, pos):
                kind, python, is_value = "here", "_", True
            elif not after_value and word in PREFIXES:
                kind, python = "prefix", "+"
            elif word in ("#", "&&", "||"):
                raise AsmError(invalid_syntax(word), start)
            elif word == "<" and text[pos : pos + 1] == ">":
                raise AsmError(invalid_syntax("<>"), start)
            elif word in "([{":
                opened.append((word, start))
            elif word in CLOSERS:
                if not opened:
                    raise AsmError(f"unmatched '{word}'", start)
                if opened[-1][0] != CLOSERS[word]:
                    raise AsmError(
                        f"closing parenthesis '{word}' does not match opening parenthesis '{opened[-1][0]}'", opened[-1][1])
                opened.pop()
                depth -= 1
                is_value = True
        elif kind == "hex":
            if not re.fullmatch(r"\$[0-9A-Fa-f_]*[0-9A-Fa-f]", word):
                raise AsmError(f"invalid hexadecimal literal '{word}'", start)
            kind, python = "number", "0x" + word[1:].lstrip("_")
        elif kind == "number":
            try:
                # Python itself refuses 007.
                python = repr(int(word, 10 if word.isdigit() else 0))
            except ValueError:
                try:
                    float(word)
                except ValueError:
                    base = {"0x": "hexadecimal", "0b": "binary", "0o": "octal"}.get(word[:2].lower(), "decimal")
                    raise AsmError(f"invalid {base} literal '{word}'", start) from None
        elif kind == "char":
            with quiet():
                try:
                    value = ast.literal_eval(word)
                except SyntaxError:
                    value = word
            if len(value) != 1:
                if value == word or value[0] == "\\" != word[2]:
                    raise AsmError(f"invalid escape sequence '{word[1:3]}'", start)
                raise AsmError(f"expected a character, but string of length {len(value)} found", start)
            if not word.isascii():
                raise AsmError(unexpected(value), start)
            kind, python = "number", str(ord(value))
        elif kind in ("local", "anonymous"):
            python = "_"  # for Python to read; Names puts the inside name there
        elif kind == "name" and keyword.iskeyword(word):
            if not after_value and word not in BEGINS_VALUE and not (out and out[-1].text == "not"):
                raise AsmError(cannot_name(word), start)
            kind = "word"
            is_value = word in ("None", "True", "False")
        if after_value and is_value and word not in CLOSERS:
            if not (kind == "text" and out[-1].kind == "text"):
                raise AsmError(invalid_syntax(word), start)
        out.append(Token(kind, word, start, depth, python))
        after_value = is_value
    if opened:
        raise AsmError(f"'{opened[-1][0]}' was never closed", opened[-1][1])
    return out


def unreadable(text, pos):
    """The error for text that starts no token."""
    pos = SPACE.match(text, pos).end()
    char = text[pos]
    if text.startswith("''", pos):
        return AsmError("expected a character, but string of length 0 found", pos)
    if char in "'\"":
        kind = "triple-quoted string" if text.startswith('"""', pos) else "string"
        return AsmError(f"unterminated {kind} literal", pos)
    return AsmError("expected a symbol after '@'" if char == "@" else unexpected(char), pos)


def split(tokens, end):
    """The tokens between commas that no bracket holds, each part with the
    position to blame if it is empty."""
    parts = [[]]
    ends = []
    for t in tokens:
        if t.text == "," and t.depth == tokens[0].depth:
            parts.append([])
            ends.append(t.pos)
        else:
            parts[-1].append(t)
    return list(zip(parts, ends + [end]))


def expression(tokens, end=0, after=None):
    """A Known or a Formula for these tokens. end is the position to blame
    when there are none, and after is what is in front of it."""
    if not tokens:
        raise AsmError(f"expected a value after '{after}'" if after else "expected a value", end)
    first = tokens[0]
    # These need no Python, and are four of five operands.
    if len(tokens) == 1 and first.kind == "number":
        return Known(ast.literal_eval(first.python), first.pos)
    if len(tokens) == 1 and first.kind == "name":
        return Formula(((NAME, first.text, first.pos),), None, 0, first.pos)
    if len(tokens) == 2 and first.kind == "prefix" and tokens[1].kind == "name":
        return Formula(((NAME, tokens[1].text, tokens[1].pos),), PREFIXES[first.text], 0, first.pos)
    if first.kind == "name" and all(
        t.text == "." if i % 2 else t.kind == "name" for i, t in enumerate(tokens)
    ) and len(tokens) % 2:
        name = "".join(t.text for t in tokens)
        return Formula(((NAME, name, first.pos),), None, 0, first.pos)
    if (
        len(tokens) == 3
        and first.kind == "name"
        and tokens[1].text in ("+", "-")
        and tokens[2].kind == "number"
    ):
        plus = ast.literal_eval(tokens[2].python)
        plus = -plus if tokens[1].text == "-" else plus
        return Formula(((NAME, first.text, first.pos),), None, plus, first.pos)
    return _compiled(tokens)


def _compiled(tokens):
    """An expression that Python compiles."""
    # Python's columns count the bytes of UTF-8.
    offsets = []
    size = 0
    for t in tokens:
        offsets.append(size)
        size += len(t.python.encode()) + 1
    source = " ".join(t.python for t in tokens)
    prefixes = {o: t.text for o, t in zip(offsets, tokens) if t.kind == "prefix"}

    def token_at(offset):
        return tokens[max(0, bisect.bisect_right(offsets, offset) - 1)]

    refs = {}
    indexed = {}  # the text of each name with an index after it, by its place in refs
    data = False  # whether it asks what is no name for its .data

    class Names(ast.NodeTransformer):
        """Finds the program's names. Those that a comprehension or a lambda
        makes are Python's own, inside it."""

        own = frozenset()
        kind = NAME

        def visit_Name(self, node, kind=None):
            t = token_at(node.col_offset)
            typed = node.id == "_" and TYPED.get(t.kind)
            if typed:
                kind, name = typed(t.text)
            elif node.id in self.own:
                return node
            else:
                kind, name = self.kind if self.kind == UNSAFE else kind or NAME, node.id
            node.id = f"{kind} {name}"
            refs.setdefault(node.id, (kind, name, t.pos))
            return node

        def dotted(self, node):
            """The name of the program that an attribute is, or None."""
            first = node
            while isinstance(first, ast.Attribute):
                first = first.value
            name = dotted(node)
            return name if name and first.id not in self.own and token_at(first.col_offset).kind not in TYPED else None

        def visit_Attribute(self, node):
            name = self.dotted(node)
            if name:
                return self.visit_Name(ast.copy_location(ast.Name(name, ast.Load()), node))
            nonlocal data
            data |= node.attr == "data"
            return self.generic_visit(node)

        def visit_Subscript(self, node):
            named = dotted(node.value)
            self.generic_visit(node)
            if isinstance(node.value, ast.Name) and node.value.id in refs:
                t = token_at(node.value.col_offset)
                indexed[[*refs].index(node.value.id)] = t.text if t.kind in TYPED or not named else named
            return node

        def visit_Compare(self, node):
            none = isinstance(node.comparators[0], ast.Constant) and node.comparators[0].value is None
            if none and isinstance(node.ops[0], (ast.Is, ast.IsNot)) and isinstance(node.left, ast.Name):
                node.left = self.visit_Name(node.left, GIVEN)
                return node
            self.generic_visit(node)
            test = COMPARED.get(type(node.ops[0])) if len(node.ops) == 1 else None
            if not test:
                return node
            call = ast.Call(ast.Name(test.__name__, ast.Load()), [node.left, *node.comparators], [])
            negated = isinstance(node.ops[0], (ast.NotEq, ast.NotIn))
            return ast.UnaryOp(ast.Not(), call) if negated else call

        def visit_Call(self, node):
            called = isinstance(node.func, ast.Name)
            only = node.args[0] if called and node.func.id == "len" and len(node.args) == 1 else None
            only = only if isinstance(only, ast.Attribute) and only.attr == "data" and not self.dotted(only) else None
            if called and node.func.id == "unsafe" and len(node.args) == 1:
                self.kind = UNSAFE
                inside = self.visit(node.args[0])
                self.kind = NAME
                return inside
            node.func = self.visit_Name(node.func, CALLED) if called else self.visit(node.func)
            addresses = called and node.func.id in (f"{CALLED} size", f"{CALLED} cycles")
            if only:
                node.args = [ast.Call(ast.Name(uncopied.__name__, ast.Load()), [self.visit(only.value)], [])]
            else:
                node.args = [self.visit(a) if addresses else self.passed(a) for a in node.args]
            for k in node.keywords:
                k.value = self.passed(k.value)
            return node

        def passed(self, node):
            return self.visit_Name(node, PASSED) if isinstance(node, ast.Name) else self.visit(node)

        def visit_UnaryOp(self, node):
            self.generic_visit(node)
            prefix = prefixes.get(node.col_offset) if isinstance(node.op, ast.UAdd) else None
            if not prefix:
                return node
            return ast.Call(ast.Name(PREFIXES[prefix].__name__, ast.Load()), [node.operand], [])

        def visit_ListComp(self, node):
            # Python works out the first list outside the comprehension.
            first = node.generators[0]
            outside = self.visit(first.iter)
            first.iter = ast.Constant(None)
            outer = self.own
            self.own = outer.union(*(stored(g.target) for g in node.generators))
            self.generic_visit(node)
            self.own = outer
            first.iter = outside
            return node

        visit_SetComp = visit_DictComp = visit_GeneratorExp = visit_ListComp

        def visit_Lambda(self, node):
            args = node.args
            args.defaults = [self.visit(d) for d in args.defaults]
            args.kw_defaults = [d and self.visit(d) for d in args.kw_defaults]
            outer = self.own
            self.own = outer | {n.arg for n in ast.walk(args) if isinstance(n, ast.arg)}
            node.body = self.visit(node.body)
            self.own = outer
            return node

        def visit_Await(self, node):
            t = token_at(node.col_offset)
            raise AsmError(f"'{t.text}' outside function", t.pos)

        visit_Yield = visit_YieldFrom = visit_Await

    with quiet():
        try:
            body = Names().visit(ast.parse(source, "<expression>", "eval").body)
            params = [ast.arg(name, None) for name in refs]
            tree = ast.Expression(ast.Lambda(ast.arguments([], params, None, [], [], None, []), body))
            ast.copy_location(tree.body, body)
            function = eval(compile(ast.fix_missing_locations(tree), "<expression>", "eval"), dict(GLOBALS))
            if indexed:
                function.indexed = indexed
            if data:
                function.data = True
            if f"{CALLED} len" in refs:
                function.counted = only_counted(body, refs)
        except SyntaxError as e:
            last = tokens[-1]
            if last.kind in ("op", "prefix", "word") and last.text not in CLOSERS:
                raise AsmError(f"expected a value after '{last.text}'", last.pos) from None
            t = token_at((e.offset or 1) - 1)
            raise AsmError(invalid_syntax(t.text), t.pos) from None
        except (RecursionError, MemoryError):
            raise AsmError("maximum recursion depth exceeded during compilation", tokens[0].pos) from None
    pos = tokens[0].pos
    if not refs:
        try:
            value = function()
        except AsmError as e:
            raise AsmError(e.text, pos) from None
        except Exception as e:
            raise AsmError(trouble(e), pos) from None
        if isinstance(value, (int, float, str, bytes)):
            return Known(value, pos)
    return Formula(tuple(refs.values()), function, 0, pos)


def only_counted(tree, refs):
    """The places in refs of the names that only len() has in a tree. To
    count the bytes of a place they need not be made."""
    names = collections.Counter(n.id for n in ast.walk(tree) if isinstance(n, ast.Name))
    names.subtract(
        n.args[0].id for n in ast.walk(tree) if isinstance(n, ast.Call) and len(n.args) == 1
        and isinstance(n.args[0], ast.Name) and isinstance(n.func, ast.Name) and n.func.id == f"{CALLED} len")
    return {i for i, name in enumerate(refs) if not names[name]}


def dotted(node):
    """The text of a tree that is only names with dots between, or None."""
    if isinstance(node, ast.Name):
        return node.id
    if isinstance(node, ast.Attribute):
        before = dotted(node.value)
        return before and f"{before}.{node.attr}"


def stored(tree):
    """The names that a part of an expression gives a value."""
    return {n.id for n in ast.walk(tree) if isinstance(n, ast.Name)}


def read_value(text, after=None):
    """The Known or Formula for a text that is one expression."""
    return expression(tokenize(text), len(text), after)


def listed(value):
    """The value, but a list for an iterator: Python's map, zip and the like
    are empty after the first time. A bytearray is bytes. A few characters
    can ask for more than the computer's memory holds, so there is a limit."""
    if isinstance(value, Iterator):
        value = list(itertools.islice(value, MAX_ITEMS + 1))
    if isinstance(value, bytearray):
        return bytes(value)
    if hasattr(type(value), "ndim") and hasattr(type(value), "tolist") and value.ndim == 0:
        return value.tolist()  # one number from an array of NumPy is no int
    if isinstance(value, (list, tuple, range)) and len(value) > MAX_ITEMS:
        raise AsmError(f"too many values: limit {MAX_ITEMS}")
    return value


def plain(value):
    """The value, but a list, or lists in a list, for an array of NumPy, and
    for all else that can make a list of itself."""
    return value.tolist() if hasattr(type(value), "tolist") else value


def kept(value):
    """The value as something that can be read again and again."""
    value = listed(value)
    if isinstance(value, (list, tuple)):
        inside = [kept(v) for v in value]
        if any(new is not old for new, old in zip(inside, value)):
            return rebuilt(value, inside)
    return value


def rebuilt(value, items):
    """A list, tuple or set like this one, with these items."""
    return value._make(items) if hasattr(value, "_make") else type(value)(items)


def frozen(value):
    """The value as it is now: Python can go on to change a list."""
    value = listed(value)
    if isinstance(value, (list, tuple, set)):
        return rebuilt(value, map(frozen, value))
    if isinstance(value, dict):
        return {k: frozen(v) for k, v in value.items()}
    if hasattr(type(value), "tolist") and hasattr(type(value), "copy"):
        return value.copy()
    return value


def _equal(a, b):
    """a == b, but a text is never the same as a number, so asking that is a
    mistake."""
    if isinstance(a, str) and isinstance(b, int) or isinstance(a, int) and isinstance(b, str):
        raise AsmError(f"'==' not supported between instances of '{type(a).__name__}' and '{type(b).__name__}'")
    return a == b


def _among(a, group):
    """a in group"""
    if isinstance(group, (list, tuple, set)):
        return any([_equal(a, b) for b in group])
    return a in group


# Everything that has a value has it in .value. .settled is whether it is the
# same wherever the program's items lie. .symbols are those that it needs.
# .answer is the value as Python sees it while the source runs, if it is
# known then.

UNKNOWN = object()


class Symbol:
    __slots__ = ()
    symbols = ()
    settled = False
    answer = UNKNOWN


class Known(Symbol):
    """A value that does not depend on the program."""

    __slots__ = ("value", "pos")
    settled = True

    def __init__(self, value, pos=0):
        self.value = value
        self.pos = pos

    @property
    def answer(self):
        return self.value


def length(*args):
    """Python's len(), but a Later for an array that is one, and for the
    .data of a place. Python takes only an int from a __len__, so
    Later.__len__ has to guess."""
    if len(args) == 1 and isinstance(args[0], Later) and args[0]._decide(has_late_length, True):
        return calculated(len, *args)
    return len(*args)


def has_late_length(value):
    """What length() asks about a value."""
    return isinstance(value, (int, Copy))


def as_bytes(value):
    """What Python asks about a value that can be the .data of a place."""
    return value if isinstance(value, bytes) else None


def texts_in(value):
    """What .word asks about a value: whether it is a text or bytes, or that
    of each in a list, which is False for a list without any."""
    if isinstance(value, (list, tuple)):
        texts = [texts_in(v) for v in value]
        return any(texts) and texts
    return isinstance(value, (str, bytes))


def all_of(value):
    """What Python asks to go through a value."""
    return listed(iter(value))


def uncopied(value):
    """value.data for len(), which has no need of the bytes of a place."""
    return value._place._attribute("data") if isinstance(value, Spot) else value.data


TAKEN = as_bytes, all_of, bytes  # the questions with all that a .data has for an answer


# Python's functions that an expression can use.
FUNCTIONS = {
    f.__name__: Known(f)
    for f in (
        abs, all, any, bin, bool, bytes, chr, dict, divmod, enumerate, filter,
        float, hex, int, isinstance, list, map, max, min, oct, ord, pow,
        range, repr, reversed, round, set, sorted, str, sum, tuple, zip,
    )
}  # fmt: skip
FUNCTIONS["len"] = Known(length)

COMPARED = {ast.Eq: _equal, ast.NotEq: _equal, ast.In: _among, ast.NotIn: _among}
# NumPy imports parts of itself as it is used, which asks the caller's built-ins.
GLOBALS = {"__builtins__": {"__import__": __import__}, **{f.__name__: f for f in (*PREFIXES.values(), _equal, _among, uncopied)}}


class Pending(Symbol):
    """A Symbol whose value is not known while the source runs. Python gets
    a Later for it."""

    __slots__ = ("program",)
    name = None  # the name of the program that it is, if it is only that

    def member(self, name):
        """What its value has under a name, for Python."""
        return self.program._for_python(calculated(attribute, Later(self), name))

    def called(self):
        raise AsmError("value is not callable")


class Later:
    """What Python has for a Pending. Python can calculate with it, which
    gives another Later. Where Python must know, as in an if, it gets a
    guess: Program._settle() has the rest. All that is its own has a _,
    since Python can ask for any field of a struct."""

    __slots__ = ("_symbol",)

    def __init__(self, symbol):
        self._symbol = symbol

    def _decide(self, question, first):
        return self._symbol.program._decide(self._symbol, question, first)

    def __bool__(self):
        return self._decide(bool, False)

    def __index__(self):
        return self._decide(operator.index, 0)

    def __int__(self):
        return self._decide(int, 0)

    def __float__(self):
        return self._decide(float, 0.0)

    def __bytes__(self):
        return self._decide(bytes, b"")

    def __round__(self, digits=None):
        return calculated(round, self, digits)

    def __divmod__(self, other):
        return self // other, self % other

    def __rdivmod__(self, other):
        return other // self, other % self

    def __len__(self):
        return self._decide(len, 0)

    def __iter__(self):
        values = self._decide(all_of, [])
        places = [*places_in(values)]
        if any(isinstance(place, Scope) for place in places):
            # It is that of the last run, of which nothing holds any more.
            raise AsmError("namespace is used before its definition")
        return iter([calculated(nth, self, i) for i in range(len(values))] if places else values)

    def __format__(self, spec):
        return self._decide(lambda value: format(value, spec), "0")

    def __str__(self):
        return format(self, "")

    def __hash__(self):
        raise AsmError("unhashable value: it is not known yet")

    def __call__(self, *args, **kwargs):
        self._symbol.called()

    def __getattr__(self, member):
        if member[:2] == "__":
            raise AttributeError(f"value that is not known yet has no attribute '{member}'")
        return self._symbol.member(member)

    def __getitem__(self, key):
        return calculated(element, self, key, self._symbol.name)


def calculated(function, *args):
    """The Later for what Python calculates with one."""
    return Later(Result(function, *args))


def _operators():
    def forward(function):
        return lambda a, b: calculated(function, a, b)

    def backward(function):
        return lambda a, b: calculated(function, b, a)

    for name in "add sub mul floordiv truediv mod pow and_ or_ xor lshift rshift".split():
        function = getattr(operator, name)
        setattr(Later, f"__{name.rstrip('_')}__", forward(function))
        setattr(Later, f"__r{name.rstrip('_')}__", backward(function))
    for name in "lt le gt ge".split():
        setattr(Later, f"__{name}__", forward(getattr(operator, name)))
    Later.__eq__ = forward(_equal)
    Later.__ne__ = forward(lambda a, b: not _equal(a, b))
    for name in "neg pos invert abs".split():
        setattr(Later, f"__{name}__", lambda a, f=getattr(operator, name): calculated(f, a))


_operators()


def laters(value):
    """The Pending of every Later in a value from Python."""
    if isinstance(value, Later):
        return [value._symbol]
    if isinstance(value, dict):
        value = value.values()
    if isinstance(value, (list, tuple, set, type({}.values()))):
        return [later for v in value for later in laters(v)]
    return []


def places_in(value):
    """Every segment, overlay, region and namespace in a value."""
    if isinstance(value, (Spot, Scope)):
        yield value
    elif isinstance(value, (list, tuple)):
        for v in value:
            yield from places_in(v)


def unmade(value):
    """The value, but the bytes of a Copy."""
    return bytes(value) if isinstance(value, Copy) else value


def solid(value):
    """A value from Python with every Later in it replaced by its value."""
    if isinstance(value, Later):
        return unmade(value._symbol.value)
    if isinstance(value, (list, tuple, set)):
        return rebuilt(value, map(solid, value))
    if isinstance(value, dict):
        return {k: solid(v) for k, v in value.items()}
    return value


class Result(Pending):
    """What Python calculated with a Later."""

    __slots__ = ("function", "args", "symbols", "watched", "known", "stand")
    pos = None

    def __init__(self, function, *args):
        self.function = function
        self.args = args
        self.symbols = laters(args)
        self.program = self.symbols[0].program
        self.watched = False
        self.stand = None  # the Program._stand for which the value is known

    @property
    def settled(self):
        return all(s.settled for s in self.symbols)

    @property
    def value(self):
        # Kept, since each turn of a loop can calculate with that of the last.
        stand = self.program._stand
        # To count them, a Copy need not make its bytes.
        args = (later._symbol.value for later in self.args) if self.function is len else map(solid, self.args)
        if stand is None:
            return self.function(*args)
        if self.stand is not stand:
            self.known = UNKNOWN
            try:
                self.known = self.function(*args)
            finally:
                self.stand = stand
        if self.known is UNKNOWN:
            raise Broken  # it was a mistake the first time
        return self.known


def element(value, index, name):
    """value[index]. name is what the source calls the value, or None."""
    value = value._called(name) if name and isinstance(value, Field) else value
    try:
        return value[index]
    except TypeError:
        if no_index(value, name):
            raise AsmError(no_index(value, name)) from None
        raise


def attribute(value, name):
    """value.name"""
    return unmade(Member(Known(value), name, None).value)


def nth(value, index):
    """What Python gets at an index when it goes through a value."""
    return all_of(value)[index]


def no_index(value, name):
    """The message about an index on what has none, or None if Python's own
    says it. A Field has its own."""
    if isinstance(value, int) and not isinstance(value, Field) and name:
        return f"symbol '{name}' is not subscriptable"
    if isinstance(value, (Struct, Scope)):
        return f"{described(value)} is not subscriptable"


def as_symbol(value):
    """The Symbol for a value from Python as it is now."""
    value = frozen(value)
    return Result(solid, value) if laters(value) else Known(value)


class Stretch(Pending):
    """The least or the most cycles, what is 0 or 1, from one address up to
    another. They depend on the whole program, so they are only known when
    it is laid out."""

    __slots__ = ("args", "symbols", "what")
    pos = None

    def __init__(self, program, args, what):
        self.program = program
        self.args = args
        self.symbols = laters(args)
        self.what = what

    @property
    def value(self):
        return self.program._stretch(self.args, self.what)


class Length(Pending):
    """The bytes that size() says, which are known when the program is laid
    out."""

    __slots__ = ("label", "symbols")
    pos = None

    def __init__(self, program, label):
        self.program = program
        self.label = label._symbol
        self.symbols = [self.label]

    @property
    def value(self):
        return self.program._length(self.label)


class Use(Pending):
    """A Formula where it stands in the program: its names mean what they
    mean there. Program._resolve() finds them."""

    __slots__ = (
        "formula", "item", "scope", "range", "anonymous", "where",
        "found", "levels", "symbols", "answer", "watched")  # fmt: skip

    def __init__(self, program, formula, item, scope, where):
        self.program = program
        self.formula = formula
        self.item = item
        self.scope = scope
        self.range = scope.range
        self.anonymous = len(scope.anonymous)  # how many came before
        self.where = where
        self.found = None  # what the refs stand for, in their order
        self.levels = None  # and the Scopes that have them
        self.symbols = ()
        self.answer = UNKNOWN
        self.watched = False

    @property
    def pos(self):
        return self.formula.pos

    @property
    def settled(self):
        return all(s.settled for s in self.symbols)

    @property
    def value(self):
        if self.answer is not UNKNOWN and not self.symbols:
            return self.answer
        f = self.formula
        symbols = self.program._before(self) if self.program._running and self.answer is UNKNOWN else self.symbols
        try:
            if self.answer is not UNKNOWN:
                return solid(self.answer)
            if f.function is None and not f.plus:
                return symbols[0].value
            return self.calculate([s.value for s in symbols])
        except AsmError as e:
            raise self.placed(e)

    def calculate(self, values):
        f = self.formula
        try:
            counted = getattr(f.function, "counted", ())
            values = [value if i in counted else unmade(value) for i, value in enumerate(values)]
            if f.function is None:
                return values[0] + f.plus if f.plus else values[0]
            for value in values:
                if isinstance(value, (Scope, list, tuple)) and any(isinstance(p, Scope) for p in places_in(value)):
                    # In time it would have been a Use, which finds the names in it.
                    raise AsmError("namespace is used before its definition")
            values = [
                value._called(self.written(i) or value._name) if isinstance(value, Field) else value
                for i, value in enumerate(values)]
            value = kept(f.function(*values))
        except Broken:
            raise
        except Exception as e:
            if isinstance(e, TypeError) and "not subscriptable" in str(e):
                why = [no_index(values[i], self.written(i) or name) for i, name in getattr(f.function, "indexed", {}).items()]
                e = next((AsmError(text) for text in why if text), e)
            raise self.placed(self.program._python_error(e, self.where)) from None
        return value if self.program._running else solid(value)

    def written(self, i):
        """What the source calls a value that it has: the name here, or that
        of the argument that the name stands for. None if it is no name."""
        kind, name, _ = self.formula.refs[i]
        symbol = self.found[i]
        while isinstance(symbol, Member):
            symbol = symbol.symbol
        if isinstance(symbol, Pending):
            return self.found[i].name if symbol is self.found[i] else None
        return name if kind in (NAME, PASSED, UNSAFE) else None

    def placed(self, error):
        """The AsmError, which is about this if nothing nearer is known."""
        if error.where is None:
            error.where = self.where
            error.pos = self if error.pos is None else error.pos
        return error

    @property
    def name(self):
        """The name that this is, if it is only one name of the program."""
        f = self.formula
        if f.function is None and not f.plus and f.refs[0][0] in (NAME, PASSED):
            return f.refs[0][1]

    def member(self, name):
        return self.program._seen(f"{self.name}.{name}", self.scope) if self.name else super().member(name)

    def called(self):
        refs = self.formula.refs if self.formula.function is None else ()
        if refs and isinstance(self.scope.find(refs[0][1])[0], Macro):
            raise AsmError(NO_CALL.format(refs[0][1]))
        raise AsmError(f"symbol '{refs[0][1]}' is not defined" if refs else "value is not callable")


def holds_text(value):
    """Whether a text or bytes are written in a Pending, or a name in it has
    or may have one, as castle.data."""
    todo = [value]
    seen = set()
    while todo:
        value = todo.pop()
        value = value._symbol if isinstance(value, Later) else value
        if isinstance(value, (str, bytes)):
            return True
        if id(value) in seen:
            continue
        seen.add(id(value))
        if isinstance(value, Constant) and value.answer is UNKNOWN:
            todo.append(value.source)
        elif isinstance(value, Use) and value.answer is UNKNOWN:
            function = value.formula.function
            if hasattr(function, "data") or any(name[-5:] == ".data" for _, name, _ in value.formula.refs if isinstance(name, str)):
                return True
            todo += function.__code__.co_consts if function else ()
            todo += value.symbols
        elif isinstance(value, Result):
            if value.function is attribute and value.args[1] == "data":
                return True
            todo += value.args[:1] if value.function is element else value.args  # not its name
        elif isinstance(value, Symbol):
            todo.append(value.answer)
        else:
            value = plain(value)
            todo += value.values() if isinstance(value, dict) else value if isinstance(value, (list, tuple)) else ()
    return False


NO_CALL = "macro '{}' is not callable"


class Text(Pending):
    """An argument that is no value, such as #5. It can only be put in with
    { }."""

    __slots__ = ("text", "error", "where")
    pos = 0

    def __init__(self, program, text, error, where):
        self.program = program
        self.text = text
        self.error = error
        self.where = where

    @property
    def value(self):
        raise AsmError(*self.error, self.where)

    def member(self, name):
        return self.value


class Member(Symbol):
    """What comes after the dot of a symbol, when that is no namespace."""

    __slots__ = ("symbol", "member", "pos", "name")

    def __init__(self, symbol, member, pos, name=None):
        self.symbol = symbol
        self.member = member
        self.pos = pos
        self.name = name  # as the source wrote the symbol, if it is a label

    @property
    def symbols(self):
        if isinstance(self.symbol, Place):
            return self.symbol.needed_for(self.member)
        return (self.symbol,)

    @property
    def settled(self):
        return self.symbol.settled

    @property
    def answer(self):
        answer = self.symbol.answer
        return UNKNOWN if answer is UNKNOWN else self.of(answer)

    @property
    def value(self):
        return self.of(self.symbol.value)

    def of(self, value):
        value = unmade(value)
        try:
            if isinstance(value, (Struct, Field)):
                return value._member(self.member)
            if isinstance(value, Spot):
                return value._place._attribute(self.member)
            return getattr(value, self.member)
        except AsmError as e:
            raise AsmError(e.text, self.pos) from None
        except AttributeError:
            what = f"symbol '{self.name}'" if self.name else f"{described(value)} object"
            raise AsmError(f"{what} has no attribute '{self.member}'", self.pos) from None


class Missing(Symbol):
    """Stands for a value that a mistake, reported already, left out."""

    __slots__ = ()
    pos = 0

    @property
    def value(self):
        raise Broken


MISSING = Missing()


class Here(Symbol):
    """* in an expression: the address of the item that it is in. stream is
    the one of the item, if that is known."""

    __slots__ = ("item", "stream")

    def __init__(self, item, stream=None):
        self.item = item
        self.stream = stream

    @property
    def value(self):
        return self.item.addr


# The functions that follow take, as the last thing to know about a value,
# what to blame if it is wrong: its position in the text, or what holds it.


def described(value):
    """What a message calls a value that is of the wrong type."""
    if isinstance(value, Spot):
        return value._place.title
    if isinstance(value, Scope):
        return f"namespace '{value.name}'"
    if isinstance(value, Struct):
        return f"{KINDS[type(value).__name__]} '{value._name}'"
    if isinstance(value, Later):
        return "a value that is not known yet"
    name = type(value).__name__
    return f"'{KINDS.get(name, name)}'"


def number(value, pos):
    """The value, which must be a whole number."""
    if isinstance(value, int):
        return value
    raise AsmError(f"expected an integer, not {described(value)}", pos)


def address(value, pos):
    """The value, which must be an address."""
    value = number(value, pos)
    if not 0 <= value <= 0xFFFF:
        raise AsmError(f"address must be in range(0, 65536), not {brief(value)}", pos)
    return value


def fit(value, size, pos):
    """The value as bytes, low byte first."""
    value = number(value, pos)
    bits = 8 * size
    if -(1 << bits - 1) <= value < 1 << bits:
        return (value & (1 << bits) - 1).to_bytes(size, "little")
    unit = {1: "byte", 2: "word", 4: "dword"}[size]
    low = 0 if value > 0 else -(1 << bits - 1)
    raise AsmError(f"{unit} must be in range({low}, {1 << bits}), not {brief(value)}", pos)


# ---- Items: what a program is made of


class Item:
    """Something with a place in the program. shape is the Struct that a
    statement with a type has there: one, or an array."""

    __slots__ = ("addr", "size", "where")
    shape = None

    def __init__(self):
        self.addr = None  # until it is laid out
        self.size = 0
        self.where = None

    @property
    def loose(self):
        """Whether the size can change with the addresses."""
        return False

    def measure(self, growing):
        """The size with the addresses of the moment. When growing, an
        instruction may no longer shrink, so that the layout ends."""
        return self.size

    def encode(self):
        """The bytes, or b"" for an item that has none."""
        return b""

    def uses(self):
        """The values that its bytes are made of."""
        return ()


class Label(Symbol, Item):
    """A name for an address: where it stands, or offset bytes on. typed is
    the Item with a type right after it, which is then all that it names, and
    end the Item where size() ends without one. Program._find_ends() finds
    both."""

    __slots__ = ("name", "stream", "offset", "typed", "end")

    def __init__(self, name, stream, offset=0):
        super().__init__()
        self.name = name
        self.stream = stream
        self.offset = offset
        self.typed = self.end = None

    @property
    def value(self):
        at = self.addr + self.offset
        shape = self.typed and self.typed.shape
        return Field(at, shape, shape._size, self.name or ":") if shape else at

    @property
    def local(self):
        return not self.name or self.name[0] == "@"


class Mark(Item):
    """Where the Labels before it end that came after began, the order of a
    Where: those of a block or a file that ends here. A line that begins
    another segment ends all of them: began is EDGE."""

    __slots__ = ("began",)

    def __init__(self, began):
        super().__init__()
        self.began = began


EDGE = -1


class Constant(Symbol, Item):
    """name = value. Program._order() says when each is worked out, so that
    one constant never has to ask another to do it."""

    __slots__ = ("name", "source", "settled", "answer", "result")

    def __init__(self, name, source=MISSING):
        super().__init__()
        self.name = name
        self.source = source  # stays MISSING when its line has a mistake
        self.settled = False
        self.answer = UNKNOWN
        self.result = MISSING

    @property
    def symbols(self):
        return self.source.symbols

    @property
    def value(self):
        return self.result.value

    def look(self):
        """Takes the value that is known while the source runs."""
        self.answer = self.source.answer
        if self.answer is not UNKNOWN and self.source.settled:
            self.settled = True
            self.result = Known(self.answer)

    def work_out(self):
        self.settled = self.source.settled
        try:
            self.result = Known(self.source.value)
        except Exception:
            self.result = MISSING  # encode() reports it

    def encode(self):
        self.source.value
        return b""


class Instruction(Item):
    """What Program.instructions() gives. addr, size, op, mode, cycles and
    encode() say what it is; segment, where.file and where.line whose."""

    __slots__ = ("op", "stream")

    @property
    def segment(self):
        """The name of the segment that it is in."""
        return self.stream.segment.name

    def leaves_page(self, target, size):
        """Whether a branch of this size, here, leads to another page."""
        return self.addr + size >> 8 != target >> 8


class Op(Instruction):
    """An instruction that is no branch. short and long are its zero page
    and absolute opcodes, None where it has none."""

    __slots__ = ("form", "short", "long", "operand")

    def __init__(self, op, form, force):
        super().__init__()
        self.op = op
        self.form = form
        self.short, self.long = OPCODES[op][form]
        self.operand = None
        if force == "z":
            self.long = None
        elif force == "a":
            self.short = None
        if form in ("", "a"):
            self.size = 1
        else:
            self.size = 2 if self.long is None else 3

    @property
    def loose(self):
        return self.short is not None and self.long is not None and not self.operand.settled

    def measure(self, growing):
        if self.short is None or self.long is None or growing and self.size == 3:
            return self.size
        return 2 if 0 <= self.operand.value < 0x100 else 3

    @property
    def mode(self):
        return self.form.replace("n", "zp" if self.size == 2 else "abs")

    @property
    def cycles(self):
        cycles = CYCLES[self.long if self.size == 3 else self.short]
        if self.size == 3 and cycles.max > cycles.min and not number(self.operand.value, self.operand) & 0xFF:
            return Cycles(cycles.min, cycles.min)  # no index leads out of this page
        return cycles

    def uses(self):
        return (self.operand,) if self.operand is not None else ()

    def encode(self):
        if self.size == 1:
            return bytes([self.short])
        value, pos = self.operand.value, self.operand
        if self.form == "#":
            return bytes([self.short]) + fit(value, 1, pos)
        value = address(value, pos)
        if self.size == 3:
            return bytes([self.long]) + value.to_bytes(2, "little")
        if value > 0xFF:
            raise AsmError(f"${value:04X} is not in zero page", pos)
        return bytes([self.short, value])


class Branch(Instruction):
    """beq and its like, and bbr and bbs, which also have a zero page
    operand."""

    __slots__ = ("operand", "target")

    def __init__(self, op, bit_test):
        super().__init__()
        self.op = op
        self.size = 3 if bit_test else 2
        self.operand = None

    @property
    def mode(self):
        return "zp,rel" if self.operand is not None else "rel"

    @property
    def cycles(self):
        least, most = CYCLES[OPCODES[self.op]["n,n" if self.operand is not None else "n"][0]]
        most -= not self.leaves_page(number(self.target.value, self.target), self.size)
        return Cycles(most if self.op == "bra" else least, most)

    def uses(self):
        return (self.operand, self.target) if self.operand is not None else (self.target,)

    def encode(self):
        out = [OPCODES[self.op]["n,n" if self.operand is not None else "n"][0]]
        if self.operand is not None:
            value = number(self.operand.value, self.operand)
            if not 0 <= value <= 0xFF:
                raise AsmError(f"{f'${value:04X}' if value > 0 else value} is not in zero page", self.operand)
            out.append(value)
        distance = address(self.target.value, self.target) - self.addr - self.size
        if not -128 <= distance <= 127:
            limit = 127 if distance > 0 else -128
            raise AsmError(f"branch target out of range: {distance} bytes, limit {limit}", self.target)
        return bytes(out + [distance & 0xFF])


class Jump(Instruction):
    """jeq and its like: a branch, or the opposite branch over a jmp. It never
    shrinks again, so in rare layouts it stays long where a branch would
    reach."""

    __slots__ = ("target", "always")
    mode = "rel"

    def __init__(self, op, force):
        super().__init__()
        self.op = op
        self.always = force == "a"
        self.size = 5 if self.always else 2

    @property
    def loose(self):
        return not self.always

    def measure(self, growing):
        # Until the rest has settled a distance means nothing, and a jump
        # that grew for nothing would stay long.
        if not growing or self.size == 5:
            return self.size
        return 2 if -128 <= self.target.value - self.addr - 2 <= 127 else 5

    @property
    def cycles(self):
        if self.size == 2:
            return Cycles(2, 3 + self.leaves_page(self.target.value, 2))
        return Cycles(3 + self.leaves_page(self.addr + 5, 2), 5)  # over the jmp, or through it

    def uses(self):
        return (self.target,)

    def encode(self):
        target = address(self.target.value, self.target)
        code = OPCODES[self.op]["n"][0]
        if self.size == 2:
            return bytes([code, target - self.addr - 2 & 0xFF])
        # Bit 5 of a branch opcode is the flag value that takes it.
        return bytes([code ^ 0x20, 3, OPCODES["jmp"]["n"][1]]) + target.to_bytes(2, "little")




class Data(Item):
    """.byte, .word and .dword."""

    __slots__ = ("unit", "values")

    def __init__(self, unit):
        super().__init__()
        self.unit = unit

    @property
    def loose(self):
        return not all(v.settled for v in self.values)

    def measure(self, growing):
        return self.checked(sum(self.count(v.value) for v in self.values))

    @staticmethod
    def checked(size):
        # A list whose length depends on where it ends can double each time.
        if size > 0x10000:
            raise AsmError(f"too many bytes: {brief(size)}, limit 65536")
        return size

    def count(self, value):
        value = plain(value)
        if isinstance(value, int):
            return self.unit
        if isinstance(value, (str, bytes, Copy)):
            return len(value)
        return sum(map(self.count, value))

    def uses(self):
        return self.values

    def encode(self):
        out = bytearray()
        for v in self.values:
            self.put(out, v.value, v)
        self.checked(len(out))
        return bytes(out)

    def put(self, out, value, pos):
        value = unmade(plain(value))
        if self.unit == 1 and isinstance(value, bytes):
            out += value
        elif self.unit == 1 and isinstance(value, str):
            try:
                out += value.encode("ascii")
            except UnicodeEncodeError as e:
                raise AsmError(f"string argument without an encoding: '{value[e.start]}' is not ASCII", pos) from None
        elif isinstance(value, (list, tuple, range)):
            for v in value:
                self.put(out, v, pos)
        elif self.unit == 2 and isinstance(value, (str, bytes)):
            raise AsmError("'.word' uses a string before its definition", pos)
        else:
            out += fit(value, self.unit, pos)


class Numbers(Data):
    """.int8 to .uint64: numbers of a type, an Integer, which have to fit.
    One number is that, and several or a list are an array."""

    __slots__ = ("type", "shape")

    def __init__(self, type):
        super().__init__(type._size)
        self.type = type
        self.shape = type._unknown()  # until it is measured, which can need the array that it is

    def measure(self, growing):
        size = super().measure(growing)
        one = len(self.values) == 1 and isinstance(plain(self.values[0].value), int)
        self.shape = self.type if one else self.type * (size // self.unit)
        return size

    def put(self, out, value, pos):
        value = unmade(plain(value))
        if self.type is INTEGERS["uint8"] and isinstance(value, bytes):
            out += value
        elif isinstance(value, (list, tuple, range)):
            for v in value:
                self.put(out, v, pos)
        else:
            out += self.type.fit(value, pos)


class Asset(Data):
    """.asset: a file in the ROM, which has no place in memory."""

    __slots__ = ("name",)

    def file_name(self):
        name = self.name.value
        if not isinstance(name, str):
            raise AsmError(f"expected a string, not {described(name)}", self.name)
        if name[:4].upper() == "ROM:":
            raise AsmError(f"asset name '{name}' starts with 'ROM:'", self.name)
        if "{" in name:
            raise AsmError(f"invalid character '{{' in asset name '{name}'", self.name)
        if not re.fullmatch(r"[!-~]([ -~]{0,253}[!-~])?", name):
            raise AsmError(
                f"asset name must be 1 to 255 ASCII characters without a space at either end, not {cut(repr(name))}", self.name)
        return name

    def put(self, out, value, pos):
        symbol, name = pos, None
        while isinstance(symbol, Constant) or isinstance(symbol, Use) and not symbol.formula.function:
            name = symbol.name or name
            symbol = symbol.source if isinstance(symbol, Constant) else symbol.found[0]
        if isinstance(symbol, (Label, Place)):  # which would fit in a byte or not by where it is
            name = name or symbol.name
            raise AsmError(f"expected bytes, not the address '{name}'", pos)
        super().put(out, value, pos)

    @staticmethod
    def checked(size):
        return size  # it can be larger than the memory


class Check(Item):
    """.assert."""

    __slots__ = ("condition", "message")

    def encode(self):
        use = self.condition
        if not use.value:
            # In a macro, what it was given is wrong.
            given = isinstance(use, Use) and use.program._blame(use.formula, use.scope, use.where)[0] is not use.where
            raise AsmError(str(self.message.value), use if given else None)
        return b""


class Space(Item):
    """.res, which is room and no bytes. loaded is whether the bytes that
    encode() gives are in the program."""

    __slots__ = ("count", "shape")
    loaded = False

    def __init__(self):
        super().__init__()
        self.shape = None

    @property
    def loose(self):
        return not self.count.settled

    def measure(self, growing):
        count = self.count.value
        if isinstance(count, Struct):
            if self.shape is None:
                raise AsmError(f"{KINDS[type(count).__name__]} '{self.type_name(count)}' is used before its definition", self.count)
            self.shape = count
            count = count._size
        count = number(count, self.count)
        if not 0 <= count <= 0x10000:
            raise AsmError(f"size must be in range(0, 65537), not {brief(count)}", self.count)
        return count

    def type_name(self, struct):
        """What the source calls a Struct that the count is made of."""
        names = (ref[1] for ref, s in zip(self.count.formula.refs, self.count.symbols) if isinstance(s.value, Struct))
        return next(names, struct._name) if isinstance(self.count, Use) else struct._name

    def uses(self):
        return (self.count,)

    def encode(self):
        return bytes(self.measure(True))


class Align(Space):
    """.align: what is missing to a multiple of count. It is of the kind that
    its segment is."""

    __slots__ = ("loaded",)
    loose = True

    def measure(self, growing):
        count = number(self.count.value, self.count)
        if not 1 <= count <= 0x10000:
            raise AsmError(f"alignment must be in range(1, 65537), not {brief(count)}", self.count)
        return -self.addr % count


# ---- Structs


class Field(int):
    """An offset or an address with a name for each part of what is there:
    a field of a Struct, or a label with a type. An array can have an index.
    What is its own has a _, since Python can ask for any field."""

    __iter__ = None  # or Python would try one index after the other

    def __new__(cls, value, struct, size, name):
        self = super().__new__(cls, value)
        self._struct = struct
        self._size = size
        self._name = name  # as the source has it
        return self

    def _array(self):
        """The Struct that the array there repeats, and how often, which is
        None while that is not known, or None if no array is there."""
        struct = self._struct
        return struct._of if struct and struct is not struct._of[0] else None

    def _called(self, name):
        """The same with the name that the source has for it."""
        return Field(self, self._struct, self._size, name)

    def __getitem__(self, index):
        if isinstance(index, Later):
            return calculated(element, self, index, None)
        array = self._array()
        if not array:
            raise AsmError(f"symbol '{self._name}' is not subscriptable")
        try:
            index = operator.index(index)
        except TypeError:
            raise AsmError(f"array indices must be integers, not {described(index)}") from None
        of, count = array
        if count is not None and not -count <= index < count:
            raise IndexError("list index out of range")
        at = index if index >= 0 else count and index + count or 0
        return Field(self + at * of._size, of, of._size, f"{self._name}[{index}]")

    def __len__(self):
        array = self._array()
        if not array:
            raise TypeError("object of type 'int' has no len()")
        return array[1] or 0

    def _member(self, name):
        if name == "size":
            return self._size
        if not self._struct:
            raise AsmError(f"field has no attribute '{name}'")
        field = self._struct._field(name)
        return Field(self + field, field._struct, field._size, f"{self._name}.{name}")

    def __getattribute__(self, name):
        # Before what every int of Python has, such as real.
        struct = name[0] != "_" and self._struct
        return self._member(name) if struct and name in struct._fields else super().__getattribute__(name)

    def __getattr__(self, name):
        if name[0] == "_":
            raise AttributeError(name)
        return self._member(name)


class Struct:
    """A .struct or a .union: its names, each with the Field."""

    def __init__(self, name):
        self._name = name
        self._fields = {}
        self._size = 0
        self._of = self, 1  # the Struct that it repeats, and how often, or None if that is not known yet

    def _field(self, name):
        if name not in self._fields:
            raise AsmError(f"{described(self)} has no attribute '{name}'")
        return self._fields[name]

    def _member(self, name):
        return self._size if name == "size" else self._field(name)

    def _unknown(self):
        """An array of it, before its length is known."""
        several = copy.copy(self)
        several._of = self._of[0], None
        return several

    def __mul__(self, count):
        """Several, one after the other; the fields are those of the first."""
        if not isinstance(count, int):
            return NotImplemented
        several = copy.copy(self)
        several._name, several._size = f"({self._name} * {count})", self._size * count
        several._of = self._of[0], self._of[1] * count
        return several

    __rmul__ = __mul__
    __getattr__ = Field.__getattr__

    def __str__(self):
        return self._name


class Integer(Struct):
    """A type of number, such as int16: a Struct with no fields. Several are
    an array."""

    def __init__(self, bits, signed):
        super().__init__(f"{'int' if signed else 'uint'}{bits}")
        self._size = bits // 8
        self.signed = signed

    def fit(self, value, pos):
        """The value as bytes, low byte first."""
        value = number(value, pos)
        bits = 8 * self._size
        low = -(1 << bits - 1) if self.signed else 0
        if low <= value < low + (1 << bits):
            return (value & (1 << bits) - 1).to_bytes(self._size, "little")
        raise AsmError(f"{self} must be in range({low}, {low + (1 << bits)}), not {brief(value)}", pos)

    def __call__(self, *places):
        if len(places) != 1:
            raise AsmError(takes(f"{self}()", 1, len(places)))
        return Stored(self, *places)


class Stored:
    """uint8(count), which tells a function of Python that it gets what is in
    memory at count, and its type."""

    def __init__(self, type, place):
        self.type = type
        self.place = place


def repeated(value):
    """The Struct that a count for .res repeats, or None. The number of times
    can be a Later."""
    while isinstance(value, Later) and isinstance(value._symbol, Result) and value._symbol.function is operator.mul:
        value = next((v for v in value._symbol.args if isinstance(v, (Struct, Later))), None)
    return value if isinstance(value, Struct) else None


INTEGERS = {str(t): t for t in (Integer(bits, signed) for bits in range(8, 65, 8) for signed in (True, False))}


ONLY_FIELDS = "expected a field in '.struct'"


class FieldLines:
    """Stands in for the Stream while the lines of a .struct run. All that
    it takes is label() and room()."""

    class Items(list):
        def append(self, item):
            if not isinstance(item, Room):
                raise AsmError(ONLY_FIELDS)

    def __init__(self, struct, union):
        self.struct = struct
        self.union = union
        self.waiting = []  # the names for what comes next
        self.items = self.Items()

    def label(self, name):
        if not name or name[0] == "@":
            raise AsmError(f"invalid field '{name or ':'}'")
        if name == "size":
            raise AsmError("cannot use 'size' as a field")
        if name in self.struct._fields or name in self.waiting:
            raise AsmError(f"field '{name}' is already defined")
        self.waiting.append(name)

    def room(self, size, struct=None):
        """Bytes for the names that wait, and what lies in them. Returns
        their offset."""
        at = 0 if self.union else self.struct._size
        for name in self.waiting:
            self.struct._fields[name] = Field(at, struct, size, f"{self.struct._name}.{name}")
        self.waiting = []
        self.struct._size = max(self.struct._size, at + size)
        return at


# ---- Places


class Spot(int):
    """What the name of a .segment, an .overlay or a .region is: its address,
    and what else the program can ask of it, after a dot. What is its own has
    a _."""

    def __new__(cls, place):
        self = super().__new__(cls, place.address)
        self._place = place
        return self

    def __getattr__(self, name):
        if name[0] == "_":
            raise AttributeError(name)
        return attribute(self, name)


class Copy:
    """castle.data: the bytes of an Overlay or a Segment. The layout asks
    again and again how many they are, so they are only made for what needs
    them. An AsmError if they are not one run from the address of it on."""

    __slots__ = ("place", "segments")

    def __init__(self, place):
        self.place = place
        self.segments = place.run()

    def __len__(self):
        return sum(segment.data for segment in self.segments)

    def __bytes__(self):
        for stream in (stream for segment in self.segments for stream in segment.layout):
            stream.program._note_copy(self.place, stream.program._keeper)
            if stream.busy:
                raise AsmError(f"{self.place.title} contains its own bytes")
        return b"".join(segment.own for segment in self.segments)


class PlaceLine:
    """A .segment, .overlay or .region with arguments. given has, by each
    word, the value as read, its position and its text; options the values of
    at, end, min, max and size."""

    __slots__ = ("block", "where", "scope", "stream", "given", "options")

    def __init__(self, block, where, scope, stream, given):
        self.block = block  # the Weak that it is in, or None
        self.where = where
        self.scope = scope
        self.stream = stream
        self.given = given
        self.options = {}

    @property
    def counts(self):
        """Whether it is in the program."""
        return not self.block or self.block.used

    def names(self):
        """The places that it names."""
        return [self.given[word][0] for word in ("after", "in") if word in self.given] + [
            *self.given.get("holds", ((),))[0]]

    def same(self, other):
        def same(word):
            (old, _, text), (new, _, now) = self.given[word], other.given[word]
            if word in NUMBERS:
                old, new = (line.options[word].answer if word in line.options else UNKNOWN for line in (self, other))
                return old == new if type(old) is type(new) is int else text == now
            if word == "holds":
                return [*old] == [*new]
            if word in ("loaded", "is"):
                return text == now
            return old.keys() == new.keys() if word == "public" else old == new

        return self.given.keys() == other.given.keys() and all(map(same, self.given))


class Place(Symbol):
    """A .segment, an .overlay or a .region. Its value is a Spot, and has is
    what the program can ask of that after a dot."""

    has = "end", "size"
    turns = False  # whether overlays take turns in it
    extended = False  # whether its line is in an .xram
    free = False  # whether its parts lie where they say themselves

    def __init__(self, name, where, scope, stream, block=None):
        self.given_name = name  # None for one of a * =
        self.block = block  # the Overlay whose block its line is in, or None
        self.path = f"{block.path}.{name}" if block and name else name  # its name from outside of every block
        self.where = where
        self.scope = scope
        self.stream = stream  # the one that its line is in
        self.lines = []  # each PlaceLine about it
        self.given = {}  # from the one that counts, as options
        self.options = {}
        self.holds = None  # the names in its holds=, each with its position
        self.public = None  # the names, each with its position, or None for all
        self.after = None  # the Place that it follows
        self.holder = None  # the Overlay or Region that it is in
        self.claimed = None  # the Where of a line for it in an .xram, if its first one is in none
        self.parts = []  # the Segments or Overlays in it
        self.layout = []  # the Streams that lie in it, one after the other
        self.start = 0
        self.size = 0
        self.needs = 0  # the size without what size= adds
        self.data = 0  # how many bytes it has; the rest of its size is room
        self.values = []  # the Segments whose bytes its .data is
        self.users = []  # each .byte or .asset with that .data, and the Stream it is in or None; or a Where of Python that had it

    def __str__(self):
        return self.name

    @property
    def name(self):
        if self.given_name:
            return self.given_name
        at = self.start
        with contextlib.suppress(Exception):  # it may have no value, or none yet
            at = self.option("at", at)
        return f"org_{at:04X}"

    @property
    def xram(self):
        """Whether it is in extended RAM: its line is in an .xram, or it is
        in a region that is there."""
        holder = self.holder
        return self.extended or holder is not None and not holder.free and holder.xram

    def counting(self):
        """The PlaceLines in the program. If all are in .weak blocks that
        were replaced, the first one says where it is."""
        return [line for line in self.lines if line.counts] or self.lines[:1]

    def take(self, line):
        """Makes a PlaceLine the one that counts."""
        self.where, self.scope, self.stream = line.where, line.scope, line.stream
        self.given, self.options = line.given, line.options
        self.public, self.holds = (line.given.get(word, (None,))[0] for word in ("public", "holds"))

    @property
    def title(self):
        """What a message calls it."""
        return f"{self.kind} '{self.path or self.name}'"

    @property
    def what(self):
        """What it is, for the list of the memory."""
        return f"{'an' if self.kind == 'overlay' else 'a'} {self.kind}"

    @property
    def value(self):
        return Spot(self)

    @property
    def span(self):
        """Where the program has it: its address, and its .end."""
        return self.start, self.end

    @property
    def address(self):
        return self.span[0]

    @property
    def end(self):
        return self.start + self.size

    @property
    def root(self):
        """What it lies in one piece with: for a Segment, what holds it."""
        return self

    @property
    def alone(self):
        """Whether it lies where its own line says."""
        return self.holder is None or self.holder.free

    def around(self):
        """This and what holds it."""
        place = self
        while place:
            yield place
            place = place.holder

    @property
    def within(self):
        """The Overlay that it is in, the innermost, or None."""
        return next((p for p in self.around() if isinstance(p, Overlay)), None)

    def segments(self):
        """Every Segment in it."""
        for part in self.parts:
            yield from part.segments()

    def keepers(self):
        """The places whose .data has its bytes: itself, and the Overlay that
        it is in."""
        return [self] if isinstance(self, Overlay) or not self.within else [self, self.within]

    @property
    def symbols(self):
        """What its place depends on."""
        found = self.options.get("at"), self.options.get("end"), self.after, None if self.alone else self.holder
        return [s for s in found if s is not None]

    def needed_for(self, member):
        return (self,) if member == "end" else ()

    def _attribute(self, name):
        """What comes after a dot of its Spot."""
        return self._member(name)

    def _member(self, name):
        if name not in self.has:
            raise AsmError(f"{self.title} has no attribute '{name}'")
        if name == "data":
            return Copy(self)
        start, end = self.span
        return {"end": end, "size": end - start}[name] if name in Place.has else getattr(self, name)

    def position(self, word):
        """Where its line has a word, in the text."""
        return self.given[word][1] if word in self.given else None

    @property
    def inside(self):
        """The Overlay around it, or None: the one that what holds it is in,
        or else the one whose block its line is in, when a region outside of
        that block holds it."""
        return (self.holder.within if self.holder else None) or self.block

    def says(self):
        """This or the nearest Overlay around it whose line has an init=, or
        None."""
        place = self
        while place and "init" not in place.given:
            place = place.inside
        return place

    @property
    def said(self):
        """What that init= says: rom, data, res, or None without one."""
        place = self.says()
        return place.given["init"][0] if place else None

    def option(self, name, default=None):
        """The number that it was given for a word."""
        value = self.options.get(name)
        return default if value is None else number(value.value, value)

    def leads_to(self):
        """Where it goes with the sizes and addresses of the moment."""
        if "at" in self.options:
            return self.option("at")
        if "end" in self.options:
            return self.option("end") - self.size
        if self.after:
            return self.after.end
        return self.start if self.alone else self.holder.start

    def fixed(self):
        """The size that it was given: size=, or what lies between at= and
        end=."""
        if "at" in self.options and "end" in self.options:
            return self.option("end") - self.option("at")
        return self.option("size")

    def arrange(self):
        """Fills in the layout, once those of the parts are."""
        self.layout = [stream for part in self.parts for stream in part.layout]

    def measure(self):
        self.size = self.needs = sum(part.size for part in self.parts)
        self.data = sum(part.data for part in self.parts)

    def run(self):
        """The Segments with the bytes of its .data, as they lie in memory. An
        AsmError if those are not one run that begins at its address."""
        found = sorted((s for s in self.values if s.data), key=lambda s: (s.xram, s.start))
        if found and found[0].xram != found[-1].xram:
            other = next(s for s in found if s.xram)
            raise AsmError(f"{self.title} is not one run of bytes: {found[0].title} is in RAM and {other.title} in extended RAM")
        at = self.address
        for segment in found:
            if segment.start != at:
                low = min(segment.start, at)
                room = next((s for s in self.values if s.is_res and s.xram == segment.xram and s.start <= low < s.end), None)
                what = f"{room.title} is res" if room else "gap" if segment.start > at else "overlap"
                raise AsmError(f"{self.title} is not one run of bytes: {what} at ${low:04X}")
            at = segment.end
        return found

    @property
    def placed(self):
        """Whether the source says where it goes. If not, that is reported,
        and its address means nothing."""
        place = self
        while place and place.given_name and not place.options.keys() & {"at", "end"}:
            place = place.after or place.holder
        return place is not None

    def limit(self):
        """The address that it has to end at, or None. What begins in zero
        page stays there, unless it was given a size= or max=: the stack
        comes after it."""
        low = self.given_name and not self.by_end and self.alone and not self.free and self.fixed() is None and not self.xram
        low = low and 0 <= self.start < 0x100
        return self.option("max", 0x100 if low else None)

    def left(self):
        """How many bytes it can still grow, or None if it has no limit but
        what lies next to it."""
        limits = [self.fixed()]
        if self.by_end and "min" in self.options:
            limits.append(self.end - self.option("min"))
        if not self.by_end and self.limit() is not None:
            limits.append(self.limit() - self.start)
        return min((n - self.needs for n in limits if n is not None), default=None)

    @property
    def by_end(self):
        return "end" in self.options and "at" not in self.options

    def contents(self):
        """The end of a message: what fills it."""
        parts = [part for part in self.parts if part.size]
        if self.turns and parts:
            largest = max(parts, key=lambda p: p.size)
            return f" (largest {largest.kind} '{largest.name}')"
        return f" ({', '.join(f'{p.name} {p.size}' for p in parts)})" if len(parts) > 1 else ""


class Region(Place):
    """An area of memory, in RAM or in extended RAM. Segments lie in it one
    after the other from its start, and each overlay and each region where
    its line says. Overlays that begin at one address, or end at one, take
    turns."""

    kind = "region"

    @property
    def turns(self):
        return any(not isinstance(part, Segment) for part in self.parts)

    def others(self):
        """What lies in the region that it is in."""
        return [part for part in self.holder.parts if part.size and part is not self]

    def leads_to(self):
        return aligned(self, super().leads_to())

    def left(self):
        own = super().left()
        if self.alone:
            return own
        among = left_among(self, None)
        return min((n for n in (own, among if among is None else among + self.slack) if n is not None), default=None)

    def arrange(self):
        self.layout = [stream for part in self.parts if isinstance(part, Segment) for stream in part.layout]

    def measure(self):
        apart = [part for part in self.parts if not isinstance(part, Segment)]
        self.slack = 0  # what its align= adds to its size
        self.data = sum(part.data for part in self.parts)
        self.needs = self.size = max(
            sum(part.size for part in self.parts if isinstance(part, Segment)), max((o.size for o in apart), default=0))
        with contextlib.suppress(Exception):  # _check_place() reports it
            fixed = self.fixed()
            if fixed is not None:
                self.size = fixed
                return
            if not self.by_end:  # it reaches as far as what says its own place in it
                ends = [o.end for o in apart if o.size and (o.after or o.options.keys() & {"at", "align"})]
                self.size = max([self.needs, *(end - self.start for end in ends)])
            align = self.option("align", 1)
            if align > 0:  # whole multiples of it
                self.slack = -self.size % align
                self.size += self.slack

    def unused(self):
        """How many bytes of its room hold nothing, or None if it has no
        limit. What takes turns counts once, and a region in it has all of
        its bytes."""
        left = self.left()
        if left is None:
            return None
        used = last = 0
        for start, end in sorted((part.start, part.end) for part in self.parts):
            used += max(end - max(start, last), 0)
            last = max(last, end)
        return self.needs + left - used

    def room(self):
        """The addresses that it may fill, or None if nothing limits it."""
        left = self.left()
        if left is None:
            return None
        if self.by_end:
            return self.end - self.needs - left, self.end
        return self.start, self.start + self.needs + left


class Rest(Region):
    """RAM, from $0200 to $FEFF, or extended RAM, from $0000 to $FFFF, for
    the segments that say no place. They lie one after the other in the
    first free room that is large enough for all."""

    def __init__(self, places, extended=False):
        super().__init__(None, None, None, None)
        self.places = places  # all of the program
        self.extended = extended

    @property
    def name(self):
        return "XRAM" if self.extended else "RAM"

    title = name

    def follows(self, place):
        """Whether a place moves with this one."""
        while place.after:
            place = place.after
        return place.root is self

    def rooms(self):
        """The start and the end of each free room."""
        start, last = (0, 0x10000) if self.extended else (DEFAULT_ADDRESS, RAM_END)
        others = [p for p in self.places if p is p.root and p.size and p.xram == self.extended and not p.free and p is not self
                  and not self.follows(p)]
        for place in sorted(others, key=lambda p: p.start):
            yield start, max(start, min(place.start, last))
            start = max(start, place.end)
        yield start, max(start, last)

    def leads_to(self):
        *_, last = rooms = [*self.rooms()]
        return next((start for start, end in rooms if end - start >= self.size), last[0])


class Overlay(Place):
    """What the program loads together. One in a Region is its segments,
    one after the other. One in none is free: an overlay of the
    whole machine, or of the block that its line is in. Its parts, which can
    be regions and overlays too, lie where they say, and it reaches from the
    lowest to the highest. The names of a block are in inner."""

    kind = "overlay"
    has = *Place.has, "data", "res"

    def __init__(self, *args, **more):
        super().__init__(*args, **more)
        self.inner = None  # the Scope of its block
        self.places = {}  # the Places of its block, by name
        self.apart = []  # the places of its block that it holds and that are in the other memory
        self.every = []  # the Segments in it, also those of the regions and overlays in it

    def _attribute(self, name):
        symbol = self.inner.member(name) if self.inner and name not in self.has else None
        return symbol.value if symbol else self._member(name)

    @property
    def free(self):
        return not isinstance(self.holder, Region)

    @property
    def init(self):
        """What is true of all the contents in it: rom or data, None for
        some of each, and res without any."""
        words = {s.init for s in self.every if s.data} or {"res"}
        return words.pop() if len(words) == 1 else None

    @property
    def at_start(self):
        """Whether the ROM loads bytes of it, or of what is in it."""
        return any(s.loaded and s.data for s in self.every)

    def spans(self):
        """The parts of a free one that take up memory, or all of them."""
        return [part for part in self.parts if part.size] or self.parts

    @property
    def start(self):
        return min((part.start for part in self.spans()), default=self.lowest) if self.free else self.lowest

    @start.setter
    def start(self, value):
        self.lowest = value

    @property
    def size(self):
        return max((part.end for part in self.spans()), default=self.lowest) - self.start if self.free else self.length

    @size.setter
    def size(self, value):
        self.length = value

    @property
    def res(self):
        """How many bytes of it are in memory and are not loaded: without
        the overlays in it, which are loaded by themselves."""
        return sum(s.size - s.data for s in self.values)

    @property
    def by_end(self):
        return super().by_end or not self.free and self.holder.by_end

    @property
    def placed(self):
        return all(part.placed for part in self.parts) if self.free else super().placed

    @property
    def symbols(self):
        return self.parts if self.free else super().symbols

    @property
    def span(self):
        """Of one that lies in parts, from the first to the last of the bytes
        of its .data, if it has some: where the program loads them."""
        found = [s for s in self.values if s.data] if self.free else ()
        found = [s for s in found if s.xram == self.xram] or found
        return (min(s.start for s in found), max(s.end for s in found)) if found else super().span

    @property
    def anchor(self):
        """The end that its line holds in place, and the address of it.
        Overlays of a region with the same one take turns."""
        return ("end", self.end) if "end" in self.options else ("start", self.start)

    def shares_with(self, other):
        """Whether it takes turns with another overlay of its region."""
        return self.anchor == other.anchor

    def leads_to(self):
        return self.start if self.free else aligned(self, super().leads_to())

    def arrange(self):
        self.layout = [] if self.free else [stream for part in self.parts for stream in part.layout]

    def measure(self):
        if self.free:
            self.needs = self.size
            self.data = sum(part.data for part in self.parts)
        else:
            super().measure()

    def others(self):
        """What lies in its region that it cannot share memory with."""
        return [part for part in self.holder.parts if part.size and part is not self and not (
            isinstance(part, Overlay) and part.shares_with(self))]

    def left(self):
        return super().left() if self.free else left_among(self, super().left())


def aligned(place, start):
    """Where an overlay or a region begins that would begin at start, with
    its align=: its end is rounded down if an end= holds it, else its start
    up."""
    align = place.option("align", 1)
    if align < 1:
        return start
    if "end" in place.options and "at" not in place.options:
        return (start + place.size) // align * align - place.size
    return -(-start // align) * align


def left_among(place, own):
    """How many bytes an overlay or a region in a region can still grow:
    until the next one that it cannot share memory with, until the end of
    the room that the region has, or by own, the least of them."""
    holder, others = place.holder, place.others()
    room = holder.room()
    if "end" in place.options and "at" not in place.options:
        limits = [place.start - part.end for part in others if part.end <= place.start]
        if room:
            limits.append(place.start - room[0])
    else:
        limits = [part.start - place.end for part in others if part.start >= place.end]
        if room and holder.by_end and place.start == holder.start:  # the region grows down with it
            limits.append(room[1] - room[0] - place.size)
        elif room:
            limits.append(room[1] - place.end)
    return min((n for n in (own, *limits) if n is not None), default=None)


class Segment(Place):
    """Lines that lie one after the other. One with no name is what a * =
    begins, in an .xram too."""

    kind = "segment"
    has = *Place.has, "data"

    def __init__(self, *args, extended=False, **more):
        super().__init__(*args, **more)
        self.values = [self]
        self.extended = extended
        self.streams = {}  # its lines, by their order
        self.is_res = False  # whether it is room, and has no bytes
        self.opened = False  # whether a .segment names it, and not only an .in
        self.ordered = {}  # the Where of its .in with order=first, at -1, and of the one with order=last, at 1

    def sort(self, known):
        """Finds out whether it is room: an init= says so, or without one
        the first line that holds something. known has the answer of the last
        run by the path, for one where the sizes showed another."""
        if self.stated:
            self.is_res = self.said == "res"
        else:
            self.is_res = known[self.path] if self.path in known else isinstance(self.first(holds), Space)

    @property
    def stated(self):
        """Whether an init= says if it is room: its own, or a res around it.
        A rom or data around it is about values alone."""
        return "init" in self.given or self.said == "res"

    def first(self, holds):
        """The first Item in the source that has bytes or is room, of those
        that hold something. An .align is what the others are, so it counts
        only without one."""
        def first(kinds, holds):
            found = (next((i for i in stream.items if isinstance(i, kinds) and holds(i)), None) for stream in self.streams.values())
            return min(filter(None, found), key=lambda i: i.where.order, default=None)

        return first((Instruction, Data, Space), lambda i: not isinstance(i, Align) and holds(i)) or first(Align, bool)

    @property
    def init(self):
        """rom: values that the ROM loads before the program starts. data:
        values that the program loads. res: room."""
        if self.is_res:
            return "res"
        return self.said or ("data" if self.within else "rom")

    @property
    def there(self):
        """Whether the program has it: an .in only looks for it, but for
        the assembler's own."""
        return self.opened or self.path == OWN_SEGMENT

    @property
    def loaded(self):
        """Whether its bytes are there before the program starts."""
        return self.init == "rom"

    @property
    def root(self):
        return self if self.alone else self.holder

    def segments(self):
        yield self

    def leads_to(self):
        return super().leads_to() if self.alone else self.layout[0].start

    def arrange(self):
        self.layout = [self.streams[order] for order in sorted(self.streams)]

    def measure(self):
        for stream in self.layout:
            if stream.changed:
                stream.size = sum(map(ITEM_SIZE, stream.items))
        self.size = self.needs = sum(map(ITEM_SIZE, self.layout))
        self.data = 0 if self.is_res else self.size

    @property
    def own(self):
        """The bytes of its lines."""
        return b"".join(stream.program._bytes_of(stream) for stream in self.layout)


def holds(item):
    """Whether an Item holds something, as far as that is known before the
    layout."""
    with contextlib.suppress(Exception):  # encode() reports it
        return item.loose or isinstance(item, Instruction) or item.measure(False) > 0
    return True


class Stream:
    """The items of a Segment that have the same order=."""

    def __init__(self, program, segment):
        self.program = program
        self.segment = segment
        self.items = []
        self.loose = self.items  # those whose size can change
        self.start = None
        self.size = 0
        self.changed = True  # whether a size did, since it was laid out
        self.data = None  # its bytes, once they are made for this layout
        self.mistakes = []  # the items that have none there, and why, if that is not reported already
        self.busy = False  # while they are made

    @property
    def xram(self):
        return self.segment.xram


class Bare:
    """Where the lines of an overlay's block go before its first .segment:
    nowhere. A constant, which needs no place, is kept with the lines
    around the block, in under."""

    def __init__(self, overlay, under):
        self.overlay = overlay
        self.under = getattr(under, "under", under)

    def __getattr__(self, name):
        return getattr(self.under, name)


ITEM_SIZE = operator.attrgetter("size")


# ---- Statements
#
# parse() turns text into Statements: the name of a Program method and its
# arguments, among them the Statements inside a block. It knows nothing of
# the program, so its results are kept by text and shared.


class Statement:
    """line and start are where the first word is, col the column of text,
    which is what follows that word. Columns count from 0. holes is where
    { } was filled in: line, start and end now, and start and end before."""

    __slots__ = ("method", "args", "file", "line", "start", "col", "text", "holes")

    def __init__(self, method, args, file, line, start=0, col=0, text="", holes=()):
        self.method = method
        self.args = args
        self.file = file
        self.line = line
        self.start = start
        self.col = col
        self.text = text
        self.holes = holes

    def spot(self, pos):
        """The line and column of a position in the text, and the index of
        the hole that it is in, or None."""
        if pos is None:
            line, column = self.line, self.start
        else:
            above = self.text.count("\n", 0, pos)
            line = self.line + above
            column = pos - self.text.rfind("\n", 0, pos) - 1 if above else self.col + pos
        found, inside = column, None
        for i, (at, start, end, old_start, old_end) in enumerate(self.holes):
            if at == line and column >= start:
                inside = i if column < end else None
                found = old_start if column < end else column - end + old_end
        return line, found, inside


class Where:
    """A Statement that runs, or did. up is the Where that led to it: the use
    of a macro, or an .include. filled is what its { } hold, and the Scope
    they are in. built are the names made with them. order grows with each
    one that is made."""

    __slots__ = ("statement", "up", "filled", "built", "order")

    count = itertools.count()

    def __init__(self, statement, up=None, filled=None, built=()):
        self.statement = statement
        self.up = up
        self.filled = filled
        self.built = built
        self.order = next(Where.count)

    @property
    def file(self):
        return self.statement.file

    @property
    def line(self):
        return self.statement.line

    def place(self, pos):
        """(file, line, column) of a position in the statement's text."""
        line, column, _ = self.statement.spot(pos)
        return self.file, line, column + 1

    def chain(self):
        """This and all that led to it."""
        where = self
        while where:
            yield where
            where = where.up

    def seen_from(self, other):
        """This place in a message that is shown at another."""
        return f"on line {self.line}" if self.file == other.file else f"at {self.file}:{self.line}"


UNITS = {"byte": 1, "word": 2, "dword": 4, **{name: type._size for name, type in INTEGERS.items()}}
DIRECTIVES = {}  # a dot word: its method and what reads its arguments
BLOCKS = {}  # a dot word that goes on to its .end: its method


def values(word, text):
    """The arguments of most dot words: expressions between commas."""
    parts = split(tokenize(text), len(text))
    return [expression(part, end, "," if i else word) for i, (part, end) in enumerate(parts)]


def directive(word, read=None):
    """Makes a Program method the dot word of that name."""

    def register(method):
        DIRECTIVES[word] = (method.__name__, read or functools.partial(values, word))
        return method

    return register


def nothing(text):
    """The arguments of a dot word that has none."""
    if text:
        raise AsmError(invalid_syntax(text), 0)
    return []


def block(word):
    """The same for a dot word with an .end. Its method gets the text after
    the word and the Statements up to the .end."""

    def register(method):
        BLOCKS[word] = method.__name__
        return method

    return register


INNER = {".elif", ".else", ".end"}


# A lone ' is a slip or in a comment, so only one character goes between two.
LONG = r'''"""(?:\\[\s\S]|(?!""")[^\\])*"""'''
QUOTED = LONG + r"""|"(?!"")(?:\\.|[^"\\\n])*"|\b[rRbBfFuU]{1,2}'(?:\\.|[^'\\\n])*'|'(?:\\.[^'\n]*|[^'\\\n])'"""
COMMENT = re.compile(f';|{QUOTED}|"""', re.ASCII)
STRINGS = re.compile(QUOTED, re.ASCII)
BRACKETS = re.compile(rf"{QUOTED}|[()\[\]{{}},]", re.ASCII)
LABEL = re.compile(r"\s*(@?[A-Za-z_]\w*|):(?!=)", re.ASCII)
ASSIGN = re.compile(r"\s*(\*|@?[A-Za-z_]\w*)\s*(:=|\?=|==|(?:[-+*/%&|^]|//|\*\*|<<|>>)?=)\s*", re.ASCII)
WORD = re.compile(r"\s*([.@]?[A-Za-z_]\w*(?:\.[A-Za-z_]\w*)*)\s*", re.ASCII)
WORDS = re.compile(r"@?\w+", re.ASCII)
SEPARATED = re.compile(r"[^\s,]+")  # the words of a line, which spaces and commas are between
# A name with a character that names cannot have, or a space, and a colon.
BAD_LABEL = re.compile(r"""\s*(?=[^\W\d]|@)([^\s:;=,"'()\[\]{}#$]+)(\s*):(?![-+=])""")
# A second instruction or dot word after a whole operand, or after a colon.
SECOND = re.compile(
    rf"""(?:^\s*:|[\w)\]"]\s*:|[\w)\]"]\s)\s*((?:{'|'.join(op for op in OPCODES if op != 'and')})(?![\w:])|\.[a-z]+)""",
    re.ASCII | re.IGNORECASE)
OPERAND_LABEL = re.compile(r"(?![aAzZ]:)(@?[A-Za-z_]\w*):(?![-+:])\s*", re.ASCII)
KEYWORD_ARGUMENT = re.compile(r"\s*([A-Za-z_]\w*)\s*=(?!=)", re.ASCII)

# Lines of Python: which begin as some, and which end it although they are
# deeper. Two words in a row are Python only if one of them is a word of it.
OP = rf"(?i:{'|'.join(OPCODES)})\b"
KEYWORDS = rf"(?:{'|'.join(keyword.kwlist)}|match|case)\b"
PYTHON = re.compile(
    r"""\s*[A-Za-z_]\w*(?:\.[A-Za-z_]\w*)*(?:
        [(\[]
      | (?:\s*,\s*\*?[A-Za-z_][\w.]*)+\s*,?\s*=(?!=)
      | (?<=[\w.])(?<!^)\s*(?:[-+*/%&|^]|//|\*\*|<<|>>)?=(?!=)
    )""", re.VERBOSE | re.ASCII)
ASSIGNS = r"(?:[-+*/%&|^@]|//|\*\*|<<|>>)?="
COMPOUND = re.compile(r"\s*(?:@|(?:def|class|for|if|while|with|try|async)\b)")
GOES_ON = re.compile(r"\s*(?:elif|else|except|finally)\b")
# An element and a colon, which Python takes for a note of its type and passes over.
BAD_ELEMENT = re.compile(rf"\s*(?!{KEYWORDS})([A-Za-z_]\w*(?:\.\w+|\[[^\[\]]*\])*\[[^\[\]]*\])(\s*):(?!.*(?<![=!<>])=(?!=))", re.ASCII)
NOT_PYTHON = re.compile(
    rf"""\s*(?:
        ; | @?: | @\w+: | (?!{KEYWORDS})\w+:\s*(?:$|;|\.\w|{OP})
      | (?P<op>\.\w+ | {OP}(?!\s*{ASSIGNS}|\()
          | (?!{KEYWORDS})[A-Za-z_][\w.]*(?!\s*{ASSIGNS})(?=\s*(?:$|;)|\s+(?!{KEYWORDS})(?:[\w$\#"'@<>^{{]|-\w|\*[\w(\[]|%[01])))
    )""", re.VERBOSE | re.ASCII)
PYTHON_PARTS = re.compile(
    r'''\#.*|"""|\'\'\'|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'|[()\[\]{}]''')


REGISTERS = ("a", "x", "y", "ax")
OWN = ("asm", "cycles", "error", "file", "print", "raw", "size", "unsafe", "warning", "word")  # functions that a source has


def cannot_name(name, what="symbol"):
    """Why the program cannot have this name, or None. A name means one
    thing, and these mean something already."""
    kind = taken(name)
    return kind and f"cannot use {kind} '{name}' as a {what}"


def taken(name):
    """What a name is before the source defines anything, or None."""
    if keyword.iskeyword(name):
        return "keyword"
    if name.lower() in REGISTERS:
        return "register"
    return "function" if name in OWN else "built-in" if hasattr(builtins, name) or name in INTEGERS else None


def kind_of(value):
    """What Python calls a value that has a name."""
    if inspect.ismodule(value):
        return "Python module"
    if isinstance(value, type):
        return "Python class"
    return "Python function" if callable(value) else "Python variable"


def strip_comment(line):
    """A line without its comment. One in which a long text begins and does not
    end stays as it is."""
    if line.lstrip()[:1] == "#":
        return ""
    if ";" in line or '"""' in line:
        for m in COMMENT.finditer(line):
            if m[0] == ";":
                return line[: m.start()].rstrip()
            if m[0] == '"""':
                return line
    return line.rstrip()


def in_long_text(text):
    """Whether a long text begins in the text and does not end."""
    return '"""' in text and any(m[0] == '"""' for m in COMMENT.finditer(text))


def is_open(text):
    """Whether a bracket or a long text in the text is still open."""
    if in_long_text(text):
        return True
    if "(" not in text and "[" not in text and "{" not in text:
        return False
    text = STRINGS.sub("", text)
    return sum(map(text.count, "([{")) > sum(map(text.count, ")]}"))


def is_ours(word):
    """Whether a word with a dot has a meaning."""
    return word in DIRECTIVES or word in BLOCKS or word in INNER


def crowded(text, error):
    """The error to report for an operand or arguments that cannot be read:
    another instruction on the line explains it better than what the error
    says."""
    m = SECOND.search(STRINGS.sub(lambda m: '"' * len(m[0]), text))
    if not m or m[1][0] == "." and not is_ours(m[1]):
        return error
    return AsmError(invalid_syntax(m[1]), m.start(1))


@functools.lru_cache(None)
def template(text):
    """The { } in a text that something is put in for: the start and end of
    each, and what it holds. Python's own { } have a comma, a colon or a for
    between them, or nothing."""
    holes = []
    opened = []
    for m in BRACKETS.finditer(text):
        if m[0] == ",":
            if opened:
                opened[-1][1] = True
        elif m[0] in "([{":
            opened.append([m.start(), False, m[0]])
        elif m[0] in CLOSERS and opened:
            start, several, _ = opened.pop()
            inside = STRINGS.sub("", text[start + 1 : m.start()])
            if m[0] != "}" or several or not inside.strip() or re.search(r":|\bfor\b", inside):
                continue
            while holes and holes[-1][0] > start:
                holes.pop()
            tokens = tokenize(text[: m.start()], start + 1)
            holes.append((start, m.end(), expression(tokens, m.start())))
    for start, _, bracket in opened:
        if bracket == "{":
            raise AsmError("'{' was never closed", start)
    return holes


def has_holes(text):
    try:
        return "{" in text and bool(template(text))
    except AsmError:
        return True  # and the Program reports it


@functools.lru_cache(None)
def parse(text, file, line=1, col=0, step=1, holes=()):
    """The Statements of a text. line and col are where it begins, and step
    is how many lines of the file each of its lines is, 0 or 1."""
    return Parser(text, file, line, col, step, holes).out


class Parser:
    def __init__(self, text, file, line, col, step, holes):
        self.lines = text.split("\n")
        self.file = file
        self.line = line
        self.col = col
        self.step = step
        self.holes = holes
        self.next = 0  # the line after the ones that were read
        self.out = []
        self.blocks = []  # for each open one: its word, its Statement, what self.out was
        while self.next < len(self.lines):
            self.next += 1
            self.read(self.next - 1, strip_comment(self.lines[self.next - 1]))
        for word, statement, out in reversed(self.blocks):
            self.out = out
            problem = f"'{word}' was never closed", None, True
            if statement.method == "_overlay_block" and "{" not in statement.text:
                try:
                    read_overlay(statement.text)
                except AsmError as e:  # its line is wrong, with or without an .end
                    e = crowded(statement.text, e)
                    problem = e.text, e.pos, True, statement.text
            statement.method, statement.args = "_fault", problem

    def add(self, method, args, n, start, col=0, text=""):
        first = 0 if n else self.col
        s = Statement(
            method, args, self.file, self.line + n * self.step, start + first, col + first, text, self.holes)
        self.out.append(s)
        return s

    def read(self, n, code):
        """One line, and the ones it goes on in."""
        pos = 0
        name = None
        if ("{" in code or is_open(code)) and not self.is_python(n, code, 0) and not self.is_block(code):
            following = self.next
            text = self.whole(code, 0)
            if has_holes(text):
                self.add("_filled", (text,), n, 0, 0, text)
                return
            self.next = following
        while True:
            m = LABEL.match(code, pos)
            if m and m[1] not in ("else", "try", "finally"):
                name = m[1]
                if keyword.iskeyword(name):  # not even a field can have it
                    self.add("_fault", (cannot_name(name),), n, m.start(1))
                else:
                    self.add("label", (name or None,), n, m.start(1))
            else:
                m = ":" in code and (BAD_LABEL.match(code, pos) or BAD_ELEMENT.match(code, pos))
                if not m or keyword.iskeyword(m[1]) or m[1].lower() in OPCODES or ASSIGN.match(code, pos):
                    break
                name = m[1]
                if re.fullmatch(r"@?\w+", name, re.ASCII):
                    self.add("label", (name,), n, m.start(1))
                    self.add("_fault", ("unexpected space before ':'",), n, m.start(1))
                else:
                    self.add("_fault", (f"invalid symbol '{name}'", None, True), n, m.start(1))
            pos = m.end()
        pos = SPACE.match(code, pos).end()
        if pos == len(code):
            return
        m = ASSIGN.match(code, pos)
        if m:
            self.assign(n, code, m)
            return
        if self.is_python(n, code, pos):
            self.python(n, pos)
            return
        m = WORD.match(code, pos)
        if not m:
            self.add("_fault", (self.bad_start(code[pos:]),), n, pos)
            return
        word = m[1]
        start, col = m.start(1), m.end()
        if "." in word[1:] and word.split(".")[0].lower() in OPCODES:  # lda.w, for read_operand()
            word = word.split(".")[0]
            col = start + len(word)
        if word[0] == ".":
            self.dot_word(n, word.lower(), start, col, code)
        elif word.lower() in OPCODES:
            rest = code[col:]
            try:
                self.add("op", (word.lower(), read_operand(rest)), n, start, col, rest)
            except AsmError as e:
                e = crowded(rest, e)
                self.add("_fault", (e.text, e.pos), n, start, col, rest)
        else:
            rest = self.whole(code, col)
            self.add("_call", (word, rest), n, start, col, rest)

    def is_python(self, n, code, pos):
        """Whether a line without its comment is Python from pos on."""
        m = WORD.match(code, pos)
        if not m or m[1].lower() in OPCODES or m[1][0] == ".":
            return False
        if m[1][0] == "@":  # a decorator, or a label that lacks its colon
            below = next((s for s in self.lines[n + 1 :] if s.strip()), "")
            return code[m.end() : m.end() + 1] != ":" and bool(re.match(r"\s*(?:@|(?:def|class|async)\b)", below))
        return keyword.iskeyword(m[1]) or bool(PYTHON.match(code, pos)) and not ASSIGN.match(code, pos)

    @staticmethod
    def is_block(code):
        m = re.match(r"\s*(?:@?\w*:\s*)*(\.\w+)", code)
        return m and (m[1].lower() in BLOCKS or m[1].lower() in INNER)

    @staticmethod
    def bad_start(code):
        """The message for a line that starts with no word."""
        m = re.match(r"\w+", code, re.ASCII)
        return invalid_syntax(m[0]) if m else unexpected(code[0])

    def whole(self, code, col):
        """The text from a column on, with the next lines while a bracket or a
        long text is open. One that never closes takes no other line."""
        text = code[col:]
        following = self.next
        while is_open(text):
            if following == len(self.lines):
                return code[col:]
            line = self.lines[following]
            if in_long_text(text):
                text = strip_comment(text + "\n" + line)
            else:
                text += "\n" + strip_comment(line)
            following += 1
        self.next = following
        return text

    def assign(self, n, code, m):
        name, sign = m[1], m[2]
        start, col = m.start(1), m.end()
        text = self.whole(code, col)
        value = None
        if sign != "=":
            self.add("_no_assign", (name, sign), n, start, col, text)
            return
        try:
            value = read_value(text, "=")
        except AsmError as e:
            self.add("_fault", (e.text, e.pos), n, start, col, text)
        if name != "*":
            self.add("equ", (name, value), n, start, col, text)
        elif value:
            self.add("org", (value,), n, start, col, text)

    # -- Dot words

    def misplaced(self, text, n, start, lost=""):
        """A mistake in what the blocks are. It is reported once, whether or
        not the program comes to it, so it goes before all open ones. lost is
        as for Program._fault()."""
        out = self.blocks[0][2] if self.blocks else self.out
        out.insert(len(out) - bool(self.blocks), Statement(
            "_fault", (text, None, False, lost), self.file, self.line + n * self.step, start + (0 if n else self.col), holes=self.holes))

    def dot_word(self, n, word, start, col, code):
        text = code[col:] if word == ".end" else self.whole(code, col)
        if text[-1:] == ":" and (word in BLOCKS or word in INNER):
            self.misplaced(invalid_syntax(":"), n, start)
            text = text[:-1].rstrip()
        if word in DIRECTIVES:
            method, read = DIRECTIVES[word]
            try:
                self.add(method, read(text), n, start, col, text)
            except AsmError as e:
                e = crowded(text, e)
                lost = text if read in (read_segment, read_overlay, read_region) else ""
                self.add("_fault", (e.text, e.pos, False, lost), n, start, col, text)
        elif word in BLOCKS:
            s = self.add(None, None, n, start, col, text)
            self.blocks.append([word, s, self.out])
            self.out = []
            if word == ".if":
                clause = Statement("", (), self.file, s.line, s.start, s.col, text)
                s.method, s.args = "_if_block", ([(clause, self.out)],)
            else:
                s.method, s.args = BLOCKS[word], (text, self.out)
        elif word in INNER:
            self.inner(n, word, start, col, text)
        else:
            self.misplaced(f"unknown directive '{word}'", n, start, text)

    def inner(self, n, word, start, col, text):
        """.elif, .else and .end: what belongs to an open block."""
        problem = None
        if not self.blocks:
            problem = f"unmatched '{word}'" if word == ".end" else f"'{word}' outside '.if'"
        elif word != ".end" and self.blocks[-1][0] != ".if":
            problem = f"'{word}' outside '.if'"
        elif text and word == ".end":
            problem, start = self.other_block(text, col) or (None, start)
        elif text and word != ".elif":
            problem = invalid_syntax(text)
        elif word != ".end" and self.blocks[-1][1].args[0][-1][0].method:
            problem = f"'{word}' after '.else'"
        if problem:
            self.misplaced(problem, n, start)
        if not self.blocks:
            return
        opened, s, out = self.blocks[-1]
        if word == ".end":
            self.blocks.pop()
            self.out = out
        elif opened == ".if":
            self.out = []
            clause = Statement("", (), self.file, self.line + n * self.step, start, col, text)
            clause.method = "else" if word == ".else" else ""
            s.args[0].append((clause, self.out))

    def other_block(self, text, col):
        """What is wrong with the words after an .end, and the column of the
        first that is: they are the line that opened its block, from the dot
        word on without its dot, or the beginning of it up to the end of a
        word. Spaces and commas do not count."""
        word, s, _ = self.blocks[-1]
        opened = [word[1:], *SEPARATED.findall(s.text)]
        ends = {*itertools.accumulate(map(len, opened))}
        wanted, at = "".join(opened), 0
        words = [*SEPARATED.finditer(text)]
        for m in words:
            given = m[0] if at else m[0].lower()
            if wanted[at : at + len(given)] != given or m is words[-1] and at + len(given) not in ends:
                line = " ".join(f"{word} {s.text}".split())
                return f"'.end {' '.join(text.split())}' does not match '{line}' on line {s.line}", col + m.start()
            at += len(given)

    # -- Python

    def python(self, n, pos):
        """The lines of Python that begin on line n, at column pos."""
        word = WORD.match(self.lines[n], pos)[1]
        if word in ("else", "elif"):
            self.add("_fault", (invalid_syntax(word),), n, pos)
            return
        end, stray = self.python_end(n)
        self.next = end
        if stray:
            line, op = stray
            text = f"'{op}' in Python code"
            self.add("_fault", (text, None, True), line, SPACE.match(self.lines[line]).end())
            return
        text = " " * pos + "\n".join(self.lines[n:end])[pos:]
        try:
            self.add("_python", compile_python(text, self.file, self.line + n * self.step), n, pos)
        except SyntaxError as e:
            line = min(max((e.lineno or 0) - self.line, n), len(self.lines) - 1)
            self.add("_fault", (f"{type(e).__name__}: {e.msg}", None, True, text), line, max((e.offset or 1) - 1, 0))

    def python_end(self, n):
        """The line after the Python that begins on line n, and the line and
        word of an instruction that is in it by mistake, or None."""

        def indent(line):
            line = line.expandtabs()
            return len(line) - len(line.lstrip())

        lines = self.lines
        outer = indent(lines[n])
        compound = COMPOUND.match(lines[n])
        levels = set()  # the indents so far
        i = n
        while True:
            # One statement, over as many lines as it has.
            first = i
            quote, depth, last = None, 0, ""
            while True:
                last = lines[i]
                code = last
                at = 0
                while True:
                    # Inside a long text, only its end counts: a # there is text.
                    if quote:
                        at = last.find(quote, at)
                        if at < 0:
                            break
                        at += len(quote)
                        quote = None
                        continue
                    m = PYTHON_PARTS.search(last, at)
                    if not m:
                        break
                    part = m[0]
                    at = m.end()
                    if part in ('"""', "'''"):
                        quote = part
                    elif part[0] == "#":
                        code = last[: m.start()]
                    else:
                        depth += (part in "([{") - (part in ")]}")
                i += 1
                if not quote and depth <= 0 and code[-1:] != "\\":
                    break
                if i == len(lines):
                    end = i if quote else first + 1
                    while compound and end < i and indent(lines[end]) > outer and not NOT_PYTHON.match(lines[end]):
                        end += 1
                    return end, None
            header = code.rstrip()[-1:] == ":"
            levels.add(indent(lines[first]))
            if not compound:
                return i, None
            j = i
            while j < len(lines) and (not lines[j].strip() or lines[j].lstrip()[0] == "#"):
                j += 1
            if j == len(lines):
                return i, None
            deeper = indent(lines[j]) > outer
            m = NOT_PYTHON.match(lines[j])
            if deeper and m:
                if header or j == i and indent(lines[j]) in levels:
                    if m["op"]:
                        end = j
                        while end < len(lines) and (not lines[end].strip() or indent(lines[end]) > outer):
                            end += 1
                        return end, (j, m["op"])
                return i, None
            decorated = lines[first].lstrip()[0] == "@" and indent(lines[first]) == outer
            # Python has no line deeper than a whole statement before it.
            if deeper and not header and indent(lines[j]) > indent(lines[first]):
                return i, None
            if not deeper and not GOES_ON.match(lines[j]) and not decorated or indent(lines[j]) < outer:
                return i, None
            i = j


# An asm() in a source needs to know where its text is. The source says
#     asm("nop")
# and in the syntax tree it becomes
#     asm("nop", called from=(line, column, step, names))
# with a space in the keyword, so that no name in the source conflicts.
CALLED_FROM = "called from"
FAILED = "failed assert"  # what failed() is to the Python of a source


class AsmCalls(ast.NodeTransformer):
    """Makes each assert in the Python of a source tell the values that it
    has, and gives each asm() the place of its text. A lambda there, which
    never runs, has the names of the functions around it: Python keeps a
    function's variables for the functions inside it only if they mention
    them, and an asm() mentions them in a text."""

    def __init__(self, lines, first):
        self.lines = lines
        self.first = first  # the number of the first line
        self.names = None

    def visit_FunctionDef(self, node):
        outer = self.names
        if outer is None:
            parts = {getattr(n, part, None) for n in ast.walk(node) for part in ("id", "arg", "name", "asname")}
            self.names = sorted(p for p in parts if isinstance(p, str) and p.isidentifier() and p[:2] != "__")
        self.generic_visit(node)
        self.names = outer
        return node

    visit_AsyncFunctionDef = visit_Lambda = visit_FunctionDef

    def written(self, node):
        """The text of an expression, and of a longer one than a line as
        Python writes it."""
        if node.end_lineno > node.lineno:
            return ast.unparse(node)
        return self.lines[node.lineno - self.first].encode()[node.col_offset : node.end_col_offset].decode()

    def visit_Assert(self, node):
        test, checks = node.test, []

        def check(wrong, text, *values):
            raised = ast.Raise(ast.Call(ast.Name(FAILED, ast.Load()), [ast.Constant(text), *values], []))
            checks.append(ast.If(wrong, [raised], []))

        def wrong(value):
            return ast.UnaryOp(ast.Not(), value)

        def keep(value, name):
            return ast.NamedExpr(ast.Name(name, ast.Store()), self.visit(value))

        text = "expected " + cut(self.written(test)).replace("{", "{{").replace("}", "}}") + ", got "
        if node.msg:
            check(wrong(self.visit(test)), None, self.visit(node.msg))
        elif isinstance(test, ast.BoolOp) and isinstance(test.op, ast.And):
            checks = [c for value in test.values for c in self.visit_Assert(ast.copy_location(ast.Assert(value), node))]
        elif isinstance(test, ast.Compare):
            # One pair at a time: what follows a wrong one is not worked out.
            names = [f"_side {i}" for i in range(len(test.ops) + 1)]
            left, pairs = keep(test.left, names[0]), "{}"
            for i, (op, right) in enumerate(zip(test.ops, test.comparators), 1):
                pairs += f" {COMPARISONS[type(op)]} {{}}"
                check(wrong(ast.Compare(left, [op], [keep(right, names[i])])), text + pairs,
                      *(ast.Name(name, ast.Load()) for name in names[: i + 1]))
                left = ast.Name(names[i], ast.Load())
        elif isinstance(test, ast.UnaryOp) and isinstance(test.op, ast.Not):
            check(keep(test.operand, "_side 0"), text + "not {}", ast.Name("_side 0", ast.Load()))
        else:
            check(wrong(keep(test, "_side 0")), text + "{}", ast.Name("_side 0", ast.Load()))
        return [ast.fix_missing_locations(ast.copy_location(c, node)) for c in checks]

    def visit_Call(self, node):
        self.generic_visit(node)
        if isinstance(node.func, ast.Name) and node.func.id == "unsafe" and len(node.args) == 1:
            name = dotted(node.args[0])
            node.args = [ast.Constant(name)] if name else node.args
        if dotted(node.func) in ("asm", "rp6asm.asm") and node.args:
            text = node.args[0]
            line, col, step = text.lineno, 0, 0
            if isinstance(text, ast.Constant) and isinstance(text.value, str):
                source = self.lines[line - self.first].encode()[text.col_offset :].decode()
                col = text.col_offset + re.match(r"\w*(?:\"\"\"|'''|\"|')", source).end()
                step = int(text.end_lineno - line == text.value.count("\n"))
            names = ast.Tuple([ast.Name(name, ast.Load()) for name in self.names or ()], ast.Load())
            mention = ast.Lambda(ast.arguments([], [], None, [], [], None, []), names)
            place = ast.Tuple([ast.Constant(line), ast.Constant(col), ast.Constant(step), mention], ast.Load())
            node.keywords.append(ast.keyword(CALLED_FROM, place))
        return ast.fix_missing_locations(ast.copy_location(node, node))


COMPARISONS = {
    ast.Eq: "==", ast.NotEq: "!=", ast.Lt: "<", ast.LtE: "<=", ast.Gt: ">", ast.GtE: ">=",
    ast.Is: "is", ast.IsNot: "is not", ast.In: "in", ast.NotIn: "not in"}  # fmt: skip


def cut(text):
    """A text on one line of a reasonable length."""
    text = re.sub(r"\s*\n\s*", " ", text)
    return text if len(text) <= 200 else f"{text[:150]} ... {text[-45:]}"


def shown(value):
    """A value in the message of an assert."""
    if laters(value):
        return cut(calculated(repr, value)._decide(str, "?"))
    return cut(repr(value))


def failed(text, *values):
    """The exception for an assert that is not true. text has a {} for each
    value, and None is for an assert with a message of its own. status is the
    status line of the emulator that a function around it has."""
    error = AssertionError(text.format(*map(shown, values)) if text else values[0])
    error.status = ""
    frame = sys._getframe(1)
    while frame and not error.status:
        for emu in reversed([v for v in frame.f_locals.values() if isinstance(v, Emu)]):
            with contextlib.suppress(ScriptError, OSError, ValueError):  # it may have ended
                error.status = error.status or emu._status()
        frame = frame.f_back
    return error


def given_names(node):
    """The names that lines of Python give a value, each with its line, but
    not those inside a function. All that an import * brings is a *."""
    for n in ast.iter_child_nodes(node):
        if isinstance(n, (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)):
            yield n.name, n.lineno
        elif isinstance(n, (ast.Import, ast.ImportFrom)):
            for name in n.names:
                yield name.asname or name.name.split(".")[0], n.lineno
        elif isinstance(n, ast.Name) and isinstance(n.ctx, ast.Store):
            yield n.id, n.lineno
        elif isinstance(n, (ast.ListComp, ast.SetComp, ast.DictComp, ast.GeneratorExp)):
            for part in ast.walk(n):  # := in it is for the scope around it
                if isinstance(part, ast.NamedExpr):
                    yield part.target.id, part.lineno
        elif not isinstance(n, ast.Lambda):
            yield from given_names(n)


@functools.lru_cache(None)
def compile_python(text, file, line):
    """The code for lines of Python, the first of which has this number, and
    the line of each name that they give a value."""
    lines = text.split("\n")
    indented = text[:1] in (" ", "\t")
    if indented:
        text = "if 1:\n" + text
    above = line - 1 - indented
    with quiet():
        tree = ast.parse("\n" * above + text, file)
        if indented:
            tree.body = tree.body[0].body
        if above < 0:
            ast.increment_lineno(tree, -1)
        names = dict(given_names(tree))
        return compile(AsmCalls(lines, line).visit(tree), file, "exec"), names


# -- What the Program reads when it comes to it, since { } can be in it


read_condition = functools.lru_cache(None)(read_value)


@functools.lru_cache(None)
def read_for(text):
    """The names of a .for, as a tree, and the values for them."""
    m = re.match(r"(.+?)\s+in\b\s*", text, re.DOTALL)
    if not m:
        raise AsmError(misread(text, ".for"), 0)
    try:
        with quiet():
            target = ast.parse(f"for {m[1].strip()} in (): pass").body[0].target
    except SyntaxError as e:
        raise AsmError(e.msg if e.msg.startswith("cannot assign") else invalid_syntax(m[1]), 0) from None
    for node in ast.walk(target):
        if isinstance(node, ast.Name):
            reserved = cannot_name(node.id)
            if reserved:
                raise AsmError(reserved, 0)
        elif not isinstance(node, (ast.Tuple, ast.List, ast.expr_context)):
            raise AsmError(f"cannot assign to '{m[1]}'", 0)
    return target, expression(tokenize(text, m.end()), len(text), "in")


def split_text(text, pos=0):
    """(position, text) of the parts between the commas that no bracket
    holds."""
    parts = []
    depth = 0
    for m in BRACKETS.finditer(text, pos):
        if m[0] == "," and not depth:
            parts.append((pos, text[pos : m.start()]))
            pos = m.end()
        elif len(m[0]) == 1:
            depth += (m[0] in "([{") - (m[0] in ")]}")
    return parts + [(pos, text[pos:])]


@functools.lru_cache(None)
def read_macro(text):
    """The name of a .macro and its parameters, each with its default or
    None. The one that takes the rest of the arguments keeps its *."""
    m = re.match(r"([A-Za-z_]\w*)(?:\s+|$|(?=\())", text, re.ASCII)
    if not m:
        raise AsmError(misread(text, ".macro", "a macro"), 0)
    name = m[1]
    if text[m.end() : m.end() + 1] == "(":
        raise AsmError(invalid_syntax(text[m.end() :]), m.end())
    reserved = cannot_name(name, "macro") or name.lower() in OPCODES and f"cannot use instruction '{name}' as a macro"
    if reserved:
        raise AsmError(reserved, 0)
    params = {}
    for pos, part in split_text(text, m.end()) if m.end() < len(text) else ():
        p = re.match(r"\s*(\*?)([A-Za-z_]\w*)\s*(=(?!=)|$)", part, re.ASCII)
        start = SPACE.match(text, pos).end()
        if not p:
            raise AsmError(misread(part or text[start : start + 1], ",", "a parameter"), start)
        if p[1] and p[3]:
            raise AsmError("var-positional argument cannot have default value", start)
        reserved = cannot_name(p[2], "parameter") or p[2] in [n.lstrip("*") for n in params] and (
            f"duplicate argument '{p[2]}' in macro definition")
        if not reserved and any(n[0] == "*" for n in params):
            reserved = "arguments cannot follow var-positional argument"
        if reserved:
            raise AsmError(reserved, start)
        end = pos + len(part)
        params[p[1] + p[2]] = expression(tokenize(text[:end], pos + p.end()), end, "=") if p[3] else None
    return name, params


@functools.lru_cache(None)
def read_namespace(text):
    """The name of a .namespace and its public names, None for all, each
    with its position."""
    m = re.match(r"([A-Za-z_]\w*)\s*(,\s*public\s*=|$)", text, re.ASCII)
    if not m:
        raise AsmError(misread(text, ".namespace", "a namespace"), 0)
    return m[1], read_names(text, m.end(), "public") if m[2] else None


NAMES = re.compile(r"[A-Za-z_]\w*", re.ASCII)
PATH = re.compile(r"[A-Za-z_]\w*(?:\.[A-Za-z_]\w*)*", re.ASCII)  # a place, which can be in the block of an overlay
PLACE = re.compile(
    r"\s*(?:\(((?:\s*[A-Za-z_]\w*\s*,)*\s*(?:[A-Za-z_]\w*\s*)?)\)|([A-Za-z_]\w*))\s*", re.ASCII)


def read_names(text, pos, what):
    """The names of a name or of (first, second), each with its position."""
    m = PLACE.fullmatch(text, pos)
    if not m:
        raise AsmError(misread(text[pos:], f"{what}=", "a segment" if what == "holds" else "a symbol"), SPACE.match(text, pos).end())
    found = {}
    group = 1 if m[1] is not None else 2
    for n in NAMES.finditer(m[group]):
        at = m.start(group) + n.start()
        if n[0] in found:
            raise AsmError(f"duplicate '{n[0]}' in '{what}='", at)
        found[n[0]] = at
    return found


NUMBERS = "at", "end", "min", "max", "size", "align"
INITS = "rom", "data", "res"  # what an init= can say
FOR_SEGMENTS = "at", "after", "end", "in", "init", "min", "max", "size", "public"
FOR_OVERLAYS = "in", "init", "at", "after", "end", "align", "min", "max", "size", "public", "loaded", "is"
FOR_REGIONS = "in", "at", "after", "end", "align", "min", "max", "size", "holds"


def read_loaded(text, pos):
    """What a loaded= says: the name of the byte that tells whether the
    overlay is there, and the expression for its address."""
    name = text[pos:].strip()
    if not PATH.fullmatch(name):
        raise AsmError(misread(text[pos:], "loaded=", "a symbol"), SPACE.match(text, pos).end())
    return name, expression(tokenize(text, pos), len(text), "loaded=")


def read_place(text, word, options):
    """The name of a .segment, .overlay or .region, and what follows it: by
    its word, the value as read, its position and its text."""
    m = re.match(r"([A-Za-z_]\w*)\s*(?:,|$)", text, re.ASCII)
    if not m:
        raise AsmError(misread(text, word, f"{'an' if word == '.overlay' else 'a'} {word[1:]}"), 0)
    given = {}
    for pos, part in split_text(text, m.end()) if m.end() < len(text) else ():
        start, end = SPACE.match(text, pos).end(), pos + len(part)
        k = KEYWORD_ARGUMENT.match(text, pos, end)
        name = k[1] if k else None
        if name not in options:
            raise AsmError(f"{word} got an unexpected keyword argument '{name}'" if k else
                           misread(part, ",", "an argument"), start)
        if name in given:
            raise AsmError(f"keyword argument repeated: {name}", start)
        start = SPACE.match(text, k.end()).end() if k else start
        shown = text[start:end].strip()
        value = True
        if name in ("holds", "public"):
            value = read_names(text[:end], k.end(), name)
        elif name in ("in", "after"):
            value = shown
            if not PATH.fullmatch(value):
                what = {"in": "an overlay or region", "after": "a segment"}[name]
                raise AsmError(misread(value, f"{name}=", what), start)
        elif name in NUMBERS or name == "is":
            value = expression(tokenize(text[:end], k.end()), end, f"{name}=")
        elif name == "loaded":
            value = read_loaded(text[:end], k.end())
        elif name == "init":
            value = shown
            if value not in INITS:
                raise AsmError(f"'init=' must be 'rom', 'data' or 'res', not '{value}'", start)
        given[name] = value, start, shown
    if "is" in given and "loaded" not in given:
        raise AsmError("'is=' not allowed without 'loaded='", given["is"][1])
    return [m[1], given]


def read_segment(text):
    return read_place(text, ".segment", FOR_SEGMENTS)


def read_overlay(text):
    return read_place(text, ".overlay", FOR_OVERLAYS)


def read_region(text):
    return read_place(text, ".region", FOR_REGIONS)


ORDERS = {"first": -1, "last": 1}
OWN_SEGMENT = "RP6ASM"  # the segment for the texts of .word and the code of rp6asm.inc, which is there without a .segment


@functools.lru_cache(None)
def read_in(text):
    """The name of the segment of an .in, and its order: -1 for first, 1
    for last, and 0 with none."""
    m = re.match(r"([A-Za-z_]\w*(?:\.[A-Za-z_]\w*)*)\s*(?:,\s*order\s*=\s*(?=\S)|$)", text, re.ASCII)
    if not m:
        raise AsmError(misread(text, ".in", "a segment"), 0)
    word = text[m.end() :].strip()
    if word and word not in ORDERS:
        raise AsmError(f"'order=' must be 'first' or 'last', not '{word}'", m.end())
    return m[1], ORDERS.get(word, 0)


class Argument:
    """An argument of a macro as written: its value, or the error of a text
    that is none, such as #5. name is for name=value, spread is whether it
    is a *list, and whole is the line up to its end."""

    __slots__ = ("name", "text", "pos", "value", "error", "spread", "whole")

    def __init__(self, text, pos, end):
        m = KEYWORD_ARGUMENT.match(text, pos, end)
        self.name = m and m[1]
        self.pos = SPACE.match(text, m.end() if m else pos).end()
        # Any other * is the address.
        self.spread = not m and text[self.pos : self.pos + 1] == "*" and bool(VALUE_NEXT.match(text, self.pos + 1))
        self.pos += self.spread
        self.whole = text[:end].rstrip()
        self.text = self.whole[self.pos :]
        self.value = self.error = None
        try:
            self.value = expression(tokenize(text[:end], self.pos), self.pos, f"{m[1]}=" if m else "," if pos else None)
        except AsmError as e:
            self.error = (e.text, e.pos)
            if not self.text:
                raise


@functools.lru_cache(None)
def read_raw(text, pos):
    """The form of the argument from pos on, "#", "(", "a", "ax" or "", and the
    expression in it."""
    if text[pos:].strip().lower() in ("a", "ax"):
        return text[pos:].strip().lower(), Known(None)
    form = "#" if text[pos] == "#" else ""
    tokens, end = tokenize(text, pos + len(form)), len(text)
    if not form and len(tokens) > 2 and tokens[0].text == "(" and all(t.depth for t in tokens[1:-1]):
        form = "("
        tokens, end = tokens[1:-1], tokens[-1].pos
    return form, expression(tokens, end, form)


@functools.lru_cache(None)
def read_arguments(text):
    return [Argument(text, pos, pos + len(part)) for pos, part in split_text(text)] if text else []


def as_written(function, args):
    """The Arguments that a function of Python has a raw for."""
    code, marks = function.__code__, function.__annotations__
    if raw not in marks.values():
        return ()
    names = code.co_varnames[: code.co_argcount]
    rest = code.co_varnames[code.co_argcount + code.co_kwonlyargcount] if code.co_flags & inspect.CO_VARARGS else None
    return [arg for i, arg in enumerate(args)
            if marks.get(arg.name or (names[i] if i < len(names) else rest)) is raw]


class Operand:
    """An instruction's operand as written. force is z or a, label the name
    given to its place, and doubt a warning, with its position, for an
    instruction that has a # form."""

    __slots__ = ("form", "force", "values", "label", "doubt")

    def __init__(self, form, force=None, values=(), doubt=None):
        self.form = form
        self.force = force
        self.values = values
        self.label = None
        self.doubt = doubt


@functools.lru_cache(None)
def read_operand(text):
    if not text:
        return Operand("")
    if re.fullmatch(r"@?[A-Za-z_]\w*:", text, re.ASCII) and text.lower() not in ("a:", "z:"):
        raise AsmError(invalid_syntax(":"), len(text) - 1)
    m = OPERAND_LABEL.match(text)
    if not m:
        return _operand(text, 0)
    operand = _operand(text, m.end())
    operand.label = m[1]
    return operand


def _operand(text, start):
    """The operand from start on."""
    if text[start] in "!|":
        raise AsmError(invalid_syntax(text[start]), start)
    size = re.compile(r"\.[a-z]?(?!\w)", re.IGNORECASE).match(text, start)
    if size:
        raise AsmError(invalid_syntax(size[0]), start)
    if re.compile(r"-+|\++").fullmatch(text, start):
        raise AsmError(invalid_syntax(text[start:]), start)
    if text[start] == "#":
        parts = split(tokenize(text, start + 1), len(text))
        if len(parts) > 1:
            raise AsmError(invalid_syntax(","), parts[0][1])
        return Operand("#", None, [expression(*parts[0], "#")], doubt_prefix(text, parts[0][0]))
    tokens = tokenize(text, start)
    first = tokens[0]
    if len(tokens) == 1 and first.text in ("a", "A"):
        return Operand("a")
    force = None
    if re.compile("[azAZ]:").match(text, start) and len(tokens) > 1 and tokens[1].text == ":":
        force = first.text.lower()
        tokens = tokens[2:]
        if not tokens:
            raise AsmError(f"expected an address after '{force}:'", len(text))
    if tokens[0].text == "[":
        raise AsmError(invalid_syntax("["), tokens[0].pos)
    parts = split(tokens, len(text))
    main, _ = parts[0]
    index = [p[0].text.lower() if len(p) == 1 else "" for p, _ in parts[1:]]
    form = "n"
    if main and main[0].text == "(" and all(t.depth for t in main[1:-1]) and main[-1].text == ")":
        inner = split(main[1:-1], main[-1].pos)
        form = "(n)"
        if len(inner) == 2 and len(inner[1][0]) == 1 and inner[1][0][0].text.lower() in ("x", "y"):
            form = f"(n,{inner[1][0][0].text.lower()})"
        elif len(inner) > 1:
            raise AsmError(invalid_syntax(","), inner[0][1])
        main = inner[0][0]
    values = [expression(main, parts[0][1])]
    if not index:
        doubt = None
        if len(tokens) == 1 and first.text[0] == "'":  # so no z: and no a:
            doubt = f"{first.text} is the address ${values[0].value:02X}, not a character", first.pos
        return Operand(form, force, values, doubt)
    if len(index) == 1 and index[0] in ("x", "y"):
        return Operand(f"{form},{index[0]}", force, values)
    if len(index) == 1 and form in ("n", "(n)"):  # for bbr and bbs
        return Operand("n,n", force, values + [expression(*parts[1], ",")])
    raise AsmError(invalid_syntax(","), parts[-2][1])


def doubt_prefix(text, tokens):
    """The warning for a # value such as <table+1, which is (<table)+1."""
    if not tokens or tokens[0].text not in ("<", ">") or any(t.text in ("<", ">") for t in tokens[1:]):
        return None
    prefix = tokens[0]
    after_value = False
    for t in tokens[1:]:
        if after_value and not t.depth and (t.kind == "word" or t.kind == "op" and t.text not in "([.)]}"):
            break
        after_value = t.kind not in ("op", "prefix") or t.text in CLOSERS
    if not after_value or t.text not in ("+", "-", "*"):
        return None
    whole = text[prefix.pos + 1 :].strip()
    part = text[prefix.pos + 1 : t.pos].strip()
    return f"'{prefix.text}' applies to '{part}', not to '{whole}'", prefix.pos


# ---- The program


class Room(Item):
    """What goes after a Fork: nothing, but in Program._foresee()."""

    __slots__ = ()


class Fork:
    """A statement that asked for values that are not known yet, so that
    others of them put in other items: an .if, a .for, some Python or the use
    of a function. place is the same for all that run the same lines, asked
    has each question with its value and answer, and clauses the index in it
    of the condition of each clause of an .if. A with is around what runs."""

    __slots__ = (
        "program", "place", "body", "keep", "scope", "asked", "clauses", "items", "start", "outer", "room",
        "stream")  # fmt: skip

    def __init__(self, program, place, body=(), keep=False):
        self.program = program
        self.place = place
        self.body = body
        self.keep = keep  # in Program._forks, which one that asks always is
        self.scope = program._scope
        self.asked = []
        self.clauses = []

    def __enter__(self):
        self.outer = self.program._fork
        self.program._fork = self
        self.stream = self.program._stream
        self.start = len(self.stream.items)
        return self

    def __exit__(self, mistake, *_):
        self.program._fork = self.outer
        if not mistake and self.keep:
            self.items = self.stream.items[self.start :]
            self.room = Room()
            self.room.where = self.program._where
            self.stream.items.append(self.room)
            if self.program._weak:
                self.program._weak.items.append(self.room)
            self.program._forks.append(self)

    def defines(self):
        """Whether another answer may give the program other names."""
        if self.clauses:
            return any(defines(body) for _, body in self.body)
        return defines(self.body or [self.room.where.statement])

    def size(self):
        return sum(i.size for i in self.items)

    def keys(self):
        """What Program._sizes has its size by: the place, with none of the
        answers, the first one, the first two and so on."""
        answers = tuple(repr(answer) for _, _, answer in self.asked[:MAX_ANSWERS])
        return [(self.place, answers[:n]) for n in range(len(answers) + 1)]

    def turn(self):
        """The index of the first answer that is another one with the values
        of the moment, and that answer, or None."""
        for i, (value, question, answer) in enumerate(self.asked[:MAX_ANSWERS]):
            new = question(solid(value))
            if new != answer:
                return i, new


def defines(statements):
    """Whether Statements may define a name that can be used elsewhere."""
    for s in statements:
        if s.method in ("label", "equ"):
            found = s.args and s.args[0] and s.args[0][0] != "@"
        elif s.method == "op":
            found = len(s.args) > 1 and s.args[1].label
        elif s.method == "_if_block":
            found = any(defines(body) for _, body in s.args[0])
        elif s.method in ("_for_block", "_in_block", "_xram_block"):
            found = defines(s.args[1])
        else:
            found = s.method not in (*UNITS, "org", "res", "align", "asset", "assert_")
        if found:
            return True
    return False


# What a Program has a list of for the lines of an .optional or .weak block alone, until it
# is known whether they go in.
APART = "_uses", "_open", "_unknown", "_touched", "_decisions", "_forks", "_assets", "_printed", "warnings"


class Weak:
    """A .weak block, whose definitions give way to others, or an .optional
    one, which goes in only if it is used. inner has the .weak ones in it, and
    made a list for each of APART."""

    __slots__ = ("optional", "inner", "where", "made", "items", "names", "errors", "replaced", "kept", "used")

    def __init__(self, where, optional):
        self.optional = optional
        self.inner = []
        self.where = where
        self.made = {name: [] for name in APART}
        self.items = []
        self.names = []  # what it defines: the dict that has the name, the name and the Symbol
        self.errors = []  # from error()
        self.replaced = None  # the name of a label that is defined outside too, and that one
        self.kept = {}  # by id, the constants that are used although it is replaced
        self.used = False


class Range:
    """The @names since the last ordinary label. One that is not found is
    looked for in the Range around it."""

    __slots__ = ("names", "outer", "scope", "label")

    def __init__(self, scope, label=None, outer=None):
        self.names = {}
        self.outer = outer
        self.scope = scope
        self.label = label

    def find(self, name):
        while self:
            if name in self.names:
                return self.names[name]
            self = self.outer


class Scope(Symbol):
    """What names mean in a part of the program: a .namespace, one turn of a
    .for, one use of a macro. env has Python's variables, names the program's
    names. One that is in neither is looked for in the parent, and last where
    a macro is used, in user."""

    __slots__ = (
        "program", "parent", "env", "names", "range", "ranges", "anonymous",
        "user", "outside", "given", "turns", "in_string", "name", "public", "listed", "where")  # fmt: skip

    def __init__(self, program, parent=None, env=None, names=None, user=None, outside=None):
        self.program = program
        self.parent = parent
        self.env = {} if env is None else env
        self.names = {} if names is None else names
        self.range = Range(self)
        self.ranges = {None: self.range}  # by the label that begins each
        self.anonymous = []
        self.user = user
        self.outside = outside or self  # where a name made with { } goes
        self.given = None  # a macro's Given
        self.turns = (), None  # the names of a .for, and its list
        self.in_string = False  # whether its lines are from an asm()
        self.name = self.where = None
        self.public = self.listed = None  # the names that a public= has, and the Where of that
        program._scopes.append(self)
        program._limit(program._scopes)
        if parent:
            program._pair(self, user or parent)

    @property
    def value(self):
        return self

    def member(self, name):
        """What it has under a name, or None."""
        if name in self.names:
            return self.names[name]
        value = self.env.get(name)
        return value._symbol if isinstance(value, Later) else None if value is None else Known(value)

    def inner(self, env=None, names=None):
        """A Scope for a part of this one, which sees its @names too."""
        scope = Scope(self.program, self, env, names, None, self.outside)
        scope.range.outer = self.range
        scope.anonymous = self.anonymous
        return scope

    def end_locals(self, label):
        """Begins the Range of a Label."""
        self.range = self.ranges[label.name] = Range(self, label.name, self.ranges[None].outer)

    def levels(self):
        """The Scopes to look in, in order. Those around the use of a macro
        come last, and count only when the whole source has run: the name
        can still be defined where the macro is."""
        scope = self
        while scope:
            user = None
            while scope:
                yield scope
                user = user or scope.user
                scope = scope.parent
            scope = user

    def find(self, name):
        """What a name stands for, and the Scope that has it."""
        scope = self
        while scope:
            if name in scope.env:
                value = scope.env[name]
                return value._symbol if isinstance(value, Later) else Known(value), scope
            if name in scope.names:
                return scope.names[name], scope
            scope = scope.parent
        return None, None


class Macro(Symbol):
    __slots__ = ("name", "params", "body", "scope", "where")

    def __init__(self, name, params, body, scope, where):
        self.name = name
        self.params = params
        self.body = body
        self.scope = scope
        self.where = where

    @property
    def value(self):
        raise AsmError(f"cannot use macro '{self.name}' as a value")


class Given:
    """The arguments of one use of a macro, and their values, by the names
    it has for them. A *name has a list of them. where and scope are those of the use."""

    __slots__ = ("args", "values", "where", "scope")

    def __init__(self, args, values, where, scope):
        self.args = args
        self.values = values
        self.where = where
        self.scope = scope


class Outside(dict):
    """Python's built-in functions, and after them what a Scope's env does
    not have: the names around it and those of the program. Python looks
    here, as __builtins__, for a name that it does not find."""

    __slots__ = ("scope",)

    def __init__(self, scope):
        super().__init__({**vars(builtins), "len": length, FAILED: failed})
        self.scope = scope

    def __missing__(self, name):
        if name[:2] == "__":
            raise KeyError(name)
        return self.scope.program._seen(name, self.scope)


def statement(method):
    """Makes a method a statement that Python can call."""

    @functools.wraps(method)
    def call(self, *args):
        if self._where:
            return method(self, *args)
        self._called(method.__name__, args, outside_frame(sys._getframe(1)))

    return call


def addresses(method):
    """Makes a method a function of the source that takes addresses."""
    count = method.__code__.co_argcount - 1

    @functools.wraps(method)
    def call(self, *args, **names):
        try:
            return method(self, *args, **names)
        except TypeError as e:
            if e.__traceback__.tb_next:  # it comes from inside
                raise
            text = takes(f"{method.__name__}()", count, len(args)) if len(args) > count else str(e).replace("Program.", "")
            raise AsmError(text) from None

    return call


def assign(target, value, env):
    """Gives the names of a .for their values, as Python's for does."""
    if isinstance(target, ast.Name):
        env[target.id] = value
        return
    try:
        values = list(value)
    except TypeError:
        raise AsmError(f"cannot unpack non-iterable {type(value).__name__} object", 0) from None
    if len(values) > len(target.elts):
        raise AsmError(f"too many values to unpack (expected {len(target.elts)})", 0)
    if len(values) < len(target.elts):
        raise AsmError(f"not enough values to unpack (expected {len(target.elts)}, got {len(values)})", 0)
    for part, v in zip(target.elts, values):
        assign(part, v, env)


OURS = (cannot_name.__code__.co_filename, "<expression>")  # not lines of the user
LIBRARY = os.path.dirname(os.__file__), "<frozen"


def outside_frame(frame):
    """The frame of the script that called, or rp6asm's own command."""
    while frame.f_code.co_filename in OURS and frame.f_back:
        frame = frame.f_back
    return frame


current = None  # the Program that is running a source
beginning = ""  # the folder where the name of a file begins, if a test runs in another
test_folders = ()  # those that each Program of a test looks in too


def asm(text, /, **names):
    """Program.asm(), for the program that is being assembled."""
    running().asm(text, **names)


def error(text):
    """A mistake in the source, at the line that is running."""
    running()._complain(text)


def warning(text):
    """The same for a warning, with which there still is a ROM."""
    running()._warn(text)


def file(name):
    """The bytes of a file, which is found as one of an .include is."""
    return running()._contents(name)


class raw:
    """What a function of Python gets for an argument when it asks for it as
    written: def push(*values: raw). For #5 the form is "#" and the value 5,
    for (pointer) the form is "(", for the registers "a" or "ax" with the value
    None, and for anything else it is "".

    The names in a dict that is the function's attribute names mean
    something in such an argument, without the function's name before them."""

    def __init__(self, form, value):
        self.form = form
        self.value = value


def running():
    if not current:
        raise RuntimeError("no program is being assembled")
    return current


class Imports:
    """How the Python of a source finds the .py files that it imports:
    beside the file with the import, then in the program's folders. Such a
    module belongs to one run of the source. The next has its own, or what a
    module collects would be there twice."""

    def __init__(self, file):
        self.file = file

    @classmethod
    def find_spec(cls, name, path=None, target=None):
        frame = sys._getframe(1)
        while frame.f_code.co_filename.startswith("<frozen importlib"):
            frame = frame.f_back
        around, _, last = name.rpartition(".")
        if not current:
            return None
        ours = around in current._modules if around else (
            isinstance(frame.f_globals.get("__builtins__"), Outside)
            or frame.f_globals.get("__name__") in current._modules)
        if not ours:
            return None
        folders = path if around else [
            os.path.join(beginning, folder) for folder in (os.path.dirname(frame.f_code.co_filename), *current._folders)]
        bases = [os.path.join(folder, last) for folder in folders]
        found = [(f, inside) for base in bases for f, inside in (
            (os.path.join(base, "__init__.py"), [base]), (base + ".py", None)) if os.path.isfile(f)]
        if not found and (around or not importlib.machinery.PathFinder.find_spec(name)):
            found = [(base, [base]) for base in bases if os.path.isdir(base)]  # a package needs no __init__.py
        if found:
            file, inside = found[0]
            current._modules[name] = None  # filled in by Program._start()
            return importlib.util.spec_from_file_location(
                name, file, loader=cls(file), submodule_search_locations=inside)

    def create_module(self, spec):
        return None

    def exec_module(self, module):
        if os.path.isfile(self.file):
            with open(self.file, encoding="utf-8-sig") as f:
                text = current._sources[self.file] = f.read()
            vars(module)["__builtins__"] = {**vars(builtins), "len": length, "print": current._print, FAILED: failed}
            exec(compile_python(text, self.file, 1)[0], vars(module))


sys.meta_path.insert(0, Imports)


CHANGED = "cannot assign to constant '{}'"


class Program:
    """A program being assembled. The keyword arguments are constants for
    it, as -D gives them on the command line, and the others are folders to
    look in for .include and import, as with -I. After build(), warnings has
    the Messages for what may be a mistake; write() prints them."""

    def __init__(self, *folders, **defines):
        self._folders = (*folders, *test_folders)
        self._defines = defines
        self._sizes = {}  # that statements had, by Fork.keys()
        self._in_levels = {}  # by the path of a block and a name: the path of the block whose segment an .in there means
        self._made_streams = []  # the Streams that have bytes
        self._log = []  # the Statements that Python called, each with the Where of the call
        self._shown_prints = 0  # how many print() have shown their text
        self._begin()

    def _start(self, calls):
        """Runs Statements from the log."""
        global current
        outer, current = current, self
        sys.modules.update(self._modules)
        try:
            for s, up in calls:
                self._run([s], up)
        finally:
            current = outer
            self._modules = {name: sys.modules.pop(name) for name in self._modules if name in sys.modules}

    def _called(self, method, args, frame):
        """Python outside the source called a statement. It is kept, since
        the source may have to run again."""
        where = self._here()
        self._log.append((
            Statement(method, args, frame.f_code.co_filename, frame.f_lineno), where and where.up))
        if self._running:
            self._start(self._log[-1:])
        else:  # it was laid out in between
            self._begin(True)
            self._start(self._log)

    def _begin(self, again=False):
        """Forgets all that was assembled, so that the source can run. When
        it runs again, what the last run made has the values that Python gets
        for those it asks for."""
        last = self._outermost if again else None
        self._last_streams = self._streams if again else []
        self._last_made = self._made if again else {}
        self._made = {}  # by the Scope and the lines that led there, the Scopes and Items made there
        self._twins = {}  # for each of those, the same one of the last run
        self._stand = object()  # another one when values change, None while they do
        self._where = None
        self._weak = None  # the .weak or .optional block that runs
        self._weaks = []  # all of them
        self._weak_of = {}  # by id, what is only in one: itself and its Weak
        self._weak_defs = {}  # by the id of the env and the name, the first def in one and its Weak
        self._weak_names = {}  # by the id of the dict and the name, the first weak definition of it and its Weak
        self._coming = set()  # the constants that a file defines further down, by the same as _weak_names
        self._waiting = []  # the weak ones that gave way to those: the dict, the name, itself and its Where
        self._gave_way_before = self._gave_way if again else {}
        self._gave_way = {}  # by id, each weak definition that came first, and the one that replaces it
        self._kinds = self._kinds if again else {}  # by the path, whether a segment is room, where only the sizes show it
        self._late = []  # the Wheres of those that had a use by then, for which the source runs again
        for names, name, item in self._left if again else ():  # where Python asks for the last value
            names.setdefault(name, item)
        self._left = []  # the names of the blocks that are left out: the dict, the name and itself
        self._doubtful = []  # the Forks in those blocks that may give the program other names
        self._touched = []  # the macros and the Places that lines of the source name
        self._places = []  # every Segment, Overlay and Region
        self._named = {}  # and those that have a name and are in no block, by it
        self._block = None  # the Overlay whose block runs
        self._in = False  # whether the lines of an .in run
        self._extended = False  # whether the lines of an .xram run
        self._ins = []  # each .in of a block for a segment with no .segment yet: the name, the block, the Where, the Segment
        self._reset = None  # the Label or Constant named reset, where the program starts
        self._sizing = []  # all of them, each after those that its size needs
        self._streams = []
        self._labelled = {}  # each that has labels, the one with the newest last, and the order of its Where
        self._scopes = []
        self._collided = []  # each name with two meanings, or with one that is taken, and the Message
        self._python_names = {}  # by the id of an env and the name, the Where of the Python that made it
        self._scope = self._outermost = Scope(self)
        self._twins[self._outermost] = last
        self._stream = None
        self._begin_at(Known(0), True)
        self._begin_at(Known(DEFAULT_ADDRESS))
        self._unplaced = self._stream.segment  # for what comes before any place
        self._unplaced.start = DEFAULT_ADDRESS
        self._outermost.env.update(
            asm=self.asm, raw=raw, error=self._complain, warning=self._warn, unsafe=self._unsafe,
            cycles=self.cycles, size=self.size, print=self._print, file=self._contents, word=self._two_bytes, **INTEGERS)
        self._assets = []
        self._uses = []
        self._open = []  # the Uses whose names are not all final
        self.errors = []
        self.warnings = []
        self._incomplete = False  # something was skipped, which may hold names
        self._unknown = []  # words that were no macro when they were used
        self._depth = 0  # of macros in macros
        self._calls = []  # the functions that are used as macros now
        self._sources = {}
        self._read = set()  # the files that file() read
        self._once_in = set()  # each file with a .once, and the id of the names that it added to
        self._modules = {}  # those that the source imported from its own files
        self._lost = set()  # words on lines with a mistake, which may have made names
        self._forks = []
        self._fork = None  # the innermost that runs
        self._excused = []  # each value that is not known yet and the error of the Python that got it, which means nothing if the value is wrong
        self._not_yet = set()  # the Where and the name of each value that Python got before its definition
        self._decisions = []  # a value that Python asked for, the question, the answer, and the Where
        self._running = True
        self.pieces = None  # (address, bytes) after build()
        self._files = {}  # and then the bytes of each asset, by its name
        self._clock = {}  # what cycles() needs, by Segment, for the addresses of the moment
        self._keeper = None  # the Data that is made, with its Stream, or the Where of Python that gets bytes: see Place.users
        self._printed = []  # what each print() got, and its Where
        for name, value in self._defines.items():
            if cannot_name(name):
                raise TypeError(cannot_name(name))
            self._names[name] = constant = Constant(name, Known(kept(value)))
            constant.look()
            if name == "reset":
                self._reset = constant

    @property
    def _names(self):
        """What can be named from everywhere."""
        return self._outermost.names

    # -- Errors, and places

    def _error(self, text, pos=None, where=None):
        self.errors.append(self._message("error", text, pos, where or self._here()))

    def _message(self, kind, text, pos, where):
        for w in (*where.chain(), *(pos.where.chain() if isinstance(pos, Use) else ())):
            s = w.statement
            if s.start is None:  # a line of Python, which nobody looked at yet
                source = self._line(w)
                s.start = len(source) - len(source.lstrip())
        blamed = where
        if isinstance(pos, Use):
            blamed, pos, holder = *self._blame(pos.formula, pos.scope, pos.where), pos
            place = blamed.place(pos)
            where = holder.where
        else:
            pos = pos.pos if isinstance(pos, (Symbol, Formula)) else pos
            place = where.place(pos)
            hole = where.statement.spot(pos)[2] if where.filled else None
            if hole is not None:
                holes, scope = where.filled
                blamed, pos = self._blame(holes[hole][2], scope, where)
                place = place if blamed is where else blamed.place(pos)
        notes = dict.fromkeys(w.place(None) for w in where.chain())
        return Message(*place, text, tuple(n for n in notes if n[:2] != place[:2]), kind, [*notes][-1])

    def _line(self, where):
        """The line of the source at where."""
        file, line = where.file, where.line
        return self._sources[file].split("\n")[line - 1] if file in self._sources else linecache.getline(
            os.path.join(beginning, file), line)

    def _blame(self, formula, scope, where):
        """The Where and position to blame for a value: those of the
        argument, if it is one that a macro was given."""
        for _, name, pos in getattr(formula, "refs", ()):
            level = next((s for s in scope.levels() if name in s.env), None)
            given = level and level.given
            if level and name in level.turns[0]:  # of a .for, whose list may be an argument
                found = self._blame(level.turns[1], level.parent, where)
                if found[0] is not where:
                    return found
            if given and name in given.args:
                arg = given.args[name]
                if isinstance(arg, list):  # the rest of them, any of which it can be
                    if len(arg) != 1:
                        return given.where, None
                    arg, = arg
                if arg.value:
                    return self._blame(arg.value, given.scope, given.where)
                return given.where, arg.pos
        return where, formula.pos

    def _here(self):
        """The Where of what runs: a statement, or a line of its Python."""
        frame = sys._getframe(1)
        frames = []
        while frame and frame.f_code is not Program._run.__code__:
            frames.insert(0, (frame.f_code, frame.f_lineno))
            frame = frame.f_back
        return self._within(frames)

    def _within(self, frames, where=None):
        """The Where of the last of these lines of Python, each a call of the
        next, which the statement at where runs."""
        where = where or self._where
        for code, line in frames:
            if code.co_filename in OURS or code.co_filename.startswith(LIBRARY):
                continue
            # The statement's own lines say more than its first one.
            own = where and code.co_name == "<module>" and code.co_filename == where.file
            where = Where(Statement("", (), code.co_filename, line, None), where.up if own else where)
        return where

    def _python_error(self, e, where=None):
        """The AsmError for an exception in the user's Python, which the
        statement at where runs."""
        known = isinstance(e, AsmError)
        if known and e.where:
            return e
        frames = []
        tb = e.__traceback__
        while tb:
            frames.append((tb.tb_frame.f_code, tb.tb_lineno))
            tb = tb.tb_next
        before = where or self._where
        where = self._within(frames, where)
        if isinstance(e, SyntaxError) and e.filename in self._sources:  # in a file that is imported
            where = Where(Statement("", (), e.filename, e.lineno, max((e.offset or 1) - 1, 0)), where)
            return AsmError(f"{type(e).__name__}: {e.msg}", None, where)
        if where is before:
            return e if known else AsmError(trouble(e))
        text = e.text if known else str(e) if isinstance(e, AssertionError) and str(e) else trouble(e)
        return AsmError(text, None, where)

    def _complain(self, text):
        """error() in the Python of a source. What has to change is the line
        that used the Python."""
        errors = self._weak.errors if self._weak else self.errors
        errors.append(self._message("error", str(text), None, self._asked()))

    def _print(self, *args, sep=None, end=None, file=None, flush=False):
        """print() in the Python of a source, which shows in the last run,
        when every value is known. A file gets its text at once."""
        options = {"sep": sep, "end": end, "file": file, "flush": flush}
        print(**{**options, "file": io.StringIO()})  # which refuses a wrong sep or end
        if file in (None, sys.stdout, sys.stderr):
            if self.pieces is not None:  # in a test
                print(*solid(args), **options)
                return
            for later in laters(args):
                self._watch(later)
            self._printed.append((frozen(args), options, self._here()))
        else:
            print(*args, **options)

    def _show_prints(self):
        """What the print() of the source have to say, once."""
        for args, options, where in self._printed[self._shown_prints :]:
            shown = []
            for value in args:
                shown.append("?")
                try:
                    shown[-1] = solid(value)
                except Broken:
                    pass
                except Exception as e:
                    e = self._python_error(e, where)
                    self._error(e.text, e.pos, e.where or where)
            print(*shown, **options)
        self._shown_prints = max(self._shown_prints, len(self._printed))

    def _warn(self, text, pos=None, where=None):
        """warning() in the Python of a source, and what else gives one."""
        self.warnings.append(self._message("warning", str(text), pos, where or self._asked()))

    def _doubt(self, text, pos):
        """A warning about how the statement is written, given once however
        often it runs."""
        message = self._message("warning", text, pos, self._where)
        if all(message[:3] != m[:3] for m in self.warnings):
            self.warnings.append(message)

    def _asked(self):
        """The Where of the line outside all functions that runs."""
        where = self._here()
        while self._where and where is not self._where and where.up is not self._where.up:
            where = where.up
        return where

    # -- What statements are made with

    def _begin_at(self, address, xram=False):
        """Begins a Segment with no name at an address, a value, in RAM or
        in extended RAM."""
        segment = Segment(None, self._where, self._scope, self._lines, extended=xram)
        segment.options["at"] = address
        self._places.append(segment)
        self._touched.append(segment)
        self._limit(self._places)
        self._stream = self._stream_of(segment)
        if xram:
            self._xram = self._stream  # where the next .xram goes on

    @property
    def _lines(self):
        """The Stream that the lines go to, or went to before the block of
        an overlay began."""
        return getattr(self._stream, "under", self._stream)

    def _back_to(self, stream):
        """Goes on where the program was. In the lines of an .xram that are
        in no .segment, that is after all that came since."""
        loose = type(stream) is Stream and stream.segment.extended and not stream.segment.given_name
        self._stream = self._xram if loose else stream

    def _stream_of(self, segment, order=0):
        if order not in segment.streams:
            segment.streams[order] = stream = Stream(self, segment)
            self._streams.append(stream)
        return segment.streams[order]

    def _place_named(self, name, block):
        """The Place that a name means in the block of an Overlay, or
        outside of all with None: the one of the nearest block that has it.
        After a dot comes the name of a place in the block of that one."""
        name, *inner = name.split(".")
        while block and name not in block.places:
            block = block.block
        place = block.places[name] if block else self._named.get(name)
        for name in inner:  # a place of a block, named from outside of it
            place = place.places.get(name) if isinstance(place, Overlay) else None
        return place

    def _place_of(self, name, kind=Segment, own=False):
        """The Place of a name. Outside of a block all of the program sees
        it. In a block it is the one of the nearest block that has the name,
        or with own, for a line that defines it, the one of this block: a
        segment of that name around the block is another, which .in
        reaches. A new one belongs to this block, or for an .in to the block
        that the last run found the .segment line in, further down."""
        block = self._block
        place = block.places.get(name) if block and own else self._place_named(name, block)
        if place is None and "." in name:  # only the block itself makes its places
            raise AsmError(f"segment '{name}' is not defined", 0)
        if place is None:
            if block and name in block.has:
                self._lost.update((name, block.name))
                raise AsmError(f"cannot use attribute '{name}' of {block.title} as a symbol")
            other = None if own else self._scope.find(name)[0]
            if other is not None:
                raise AsmError(f"{self._titled(name, other)} is not a segment")
            level = self._in_levels.get((block.path, name), None if name == OWN_SEGMENT else block.path) if block and not own else None
            while block and not own and block.path != level:
                block = block.block
            place = kind(name, self._where, self._scope, self._lines, block=block)
            (block.places if block else self._named)[name] = place
            self._places.append(place)
            scope, self._scope = self._scope, block.inner if block else self._outermost
            self._define(name, place)
            self._scope = scope
        if type(place) is not kind and not own:
            raise AsmError(f"{place.title} is not a segment")
        if type(place) is not kind:
            raise AsmError(f"{place.title} is already defined {place.where.seen_from(self._where)}")
        self._touched.append(place)
        return place

    def _named_places(self):
        """Every Place that the source gave a name, in a block or not."""
        return [place for place in self._places if place.given_name]

    def _add(self, item):
        if isinstance(self._stream, Bare) and not isinstance(item, (Constant, Check)) and (
                self._stream.overlay.name not in self._lost):
            raise AsmError(f"bytes before the first '.segment' of {self._stream.overlay.title}")
        return self._add_to(self._stream, item)

    def _add_to(self, stream, item):
        item.where = self._where
        stream.items.append(item)
        if self._weak:
            self._weak.items.append(item)
        self._limit(stream.items)
        return item

    def _end_labels(self):
        """Marks where the labels of a block or of a file end, now that its
        lines ran: those since the statement that it belongs to."""
        began = self._where.order
        for stream, last in reversed(self._labelled.items()):
            if last <= began:
                break
            self._add_to(stream, Mark(began))

    def _leave(self):
        """Marks where the labels end because a line begins another
        segment."""
        if self._stream in self._labelled:
            self._add_to(self._stream, Mark(EDGE))

    def _limit(self, made):
        """Stops a source that makes things without end, before the memory
        is full."""
        if len(made) > MAX_ITEMS:
            self._error(f"too many statements: limit {MAX_ITEMS}")
            raise Endless

    def _later(self, value, item):
        """What item holds for an argument: an expression from a text, or
        any value from Python."""
        if isinstance(value, Known):
            return value
        if isinstance(value, Formula):
            use = self._use(value, item)
            if use.answer is not UNKNOWN:
                use.symbols = ()
                if type(use.answer) is not int:
                    use.symbols = laters(use.answer)
                    if not isinstance(item, Constant):
                        use.answer = frozen(use.answer)
            self._watch(use)
            return use
        value = value._symbol if isinstance(value, Later) else value
        if isinstance(value, Pending):
            self._watch(value)
            return value
        for later in laters(value):
            self._watch(later)
        return as_symbol(value)

    def _use(self, formula, item, scope=None):
        """A Formula where the program is now, worked out if that can be
        done already."""
        use = Use(self, formula, item, scope or self._scope, self._where)
        self._resolve(use)
        for i, ref in enumerate(formula.refs) if formula.function else ():
            if ref[0] == GIVEN and isinstance(use.symbols[i], Pending):
                # "name is None" asks if a macro was given something. That can be a name
                # which is only made if it was, so what it stands for plays no part.
                use.symbols = [*use.symbols]
                use.symbols[i] = Known(True)
        answers = [s.answer for s in use.symbols]
        if any(a is UNKNOWN for a in answers):
            if formula.function is None or any(s is MISSING and ref[0] == CALLED for s, ref in zip(use.symbols, formula.refs)):
                return use
            ours = not any(hasattr(a, "__code__") and a is not length for a in answers)
            if ours and not any(isinstance(a, Struct) for a in answers) and not any(isinstance(s, Scope) for s in use.symbols):
                # It is worked out later, but with what Python has now.
                use.symbols = [
                    s if a is UNKNOWN else as_symbol(a) for s, a in zip(use.symbols, answers)]
                return use
            # A function of the source runs once, now, and so does a struct or a type. What is done with a
            # namespace is to ask it for names, which a Use of it can answer.
            answers = [
                self._view(s, ref, use) if a is UNKNOWN else a
                for s, a, ref in zip(use.symbols, answers, formula.refs)]
            answers = answers if ours else [self._for_python(a) for a in answers]
        use.answer = use.calculate(answers)
        return use

    def _view(self, symbol, ref, use):
        """What Python gets for a symbol that has no value yet."""
        if isinstance(symbol, Pending):
            return Later(symbol)
        view = Use(self, Formula((ref,), None, 0, ref[2]), use.item, use.scope, use.where)
        view.range, view.anonymous = use.range, use.anonymous
        self._resolve(view)
        return Later(view)

    def _for_python(self, value):
        """The value, but for the .data of a place its bytes: zlib takes
        nothing else. What a name from further down is only the end of this run
        shows."""
        if not isinstance(value, Later):
            return value
        symbol = value._symbol
        if self._copied(symbol):
            return self._decide(symbol, as_bytes, b"")
        meant = self._meant(symbol)
        place = self._meant(meant.symbol) if isinstance(meant, Member) else None
        if isinstance(place, Place) and meant.member not in place.has:
            raise AsmError(f"{place.title} has no attribute '{meant.member}'", meant.pos)
        key = id(self._where), getattr(symbol, "name", None)
        if isinstance(symbol, Use) and key not in self._not_yet and any(s is MISSING for s in symbol.symbols):
            self._not_yet.add(key)
            self._decisions.append((symbol, as_bytes, None, self._here()))
        return value

    def _copied(self, symbol):
        """The Place whose .data a value is, and no more than that, or
        None."""
        symbol = self._meant(symbol)
        place = None
        if isinstance(symbol, Member) and symbol.member == "data":
            place = self._meant(symbol.symbol)
        elif isinstance(symbol, Result) and symbol.function is attribute and symbol.args[1] == "data":
            with contextlib.suppress(Exception):  # the last run may not have it
                place = solid(symbol.args[0])._place
        return place if isinstance(place, (Overlay, Segment)) else None

    def _meant(self, symbol):
        """What a Symbol is another name for, or itself."""
        while True:
            if isinstance(symbol, Constant):
                symbol = symbol.source
            elif isinstance(symbol, Use) and isinstance(symbol.answer, Later):
                symbol = symbol.answer._symbol
            elif isinstance(symbol, Use) and not symbol.formula.function and not symbol.formula.plus:
                found = self._before(symbol) if self._running else symbol.symbols
                if not found:  # a number that is known
                    return symbol
                symbol = found[0]
            else:
                return symbol

    def _spread(self, value):
        """A list for a .for, in which a label is still that label and no
        guess at its address."""
        use = value._symbol if isinstance(value, Later) else value
        while isinstance(use, Use) and use.answer is UNKNOWN and use.name and isinstance(use.symbols[0], Constant):
            use = use.symbols[0].source
        if isinstance(use, Use) and use.answer is UNKNOWN and use.formula.function:
            with contextlib.suppress(AsmError):  # Python must know it, as for a set
                return use.calculate([
                    self._view(s, ref, use) if s.answer is UNKNOWN else s.answer
                    for s, ref in zip(use.symbols, use.formula.refs)])
        return value

    def _evaluate(self, formula, scope=None):
        """What an expression is worth to Python now: a value, or a Later."""
        if isinstance(formula, Known):
            return formula.value
        use = self._use(formula, None, scope)
        if use.answer is not UNKNOWN:
            self._watch(use)
            return use.answer
        if formula.function is None and not formula.plus and isinstance(use.symbols[0], Pending):
            return Later(use.symbols[0])
        return Later(use)

    def _seen(self, name, scope, kind=PASSED):
        """What a name of the program is to Python."""
        value = self._evaluate(Formula(((kind, name, None),), None, 0, None), scope)
        if isinstance(value, Later) and isinstance(value._symbol, Use):
            value._symbol.where = self._here()
        return self._for_python(value)

    def _unsafe(self, name):
        """unsafe(sound.mix) in Python, which AsmCalls makes a text."""
        outside = sys._getframe(1).f_globals["__builtins__"]
        if not isinstance(outside, Outside) or not isinstance(name, str):
            raise AsmError(f"unsafe() argument must be a symbol, not {described(name)}")
        return self._seen(name, outside.scope, UNSAFE)

    def _watch(self, later):
        """Something depends on this value, so a name in it that means
        nothing is a mistake."""
        if isinstance(later, (Use, Result)):
            if later.watched:
                return
            later.watched = True
        if isinstance(later, Use):
            self._uses.append(later)
            if self._weak:
                self._weak_of[id(later)] = later, self._weak  # Python can carry it outside
            if any(level is not later.scope for level in later.levels):
                self._open.append(later)
        for s in later.symbols:
            while isinstance(s, Member):
                s = s.symbol
            if isinstance(s, Pending):
                self._watch(s)

    def _decide(self, later, question, first):
        """The answer to a question that Python has about a value. While the
        source runs it is the one that was right for the last run, or first
        if that did not have the value."""
        if not self._running:
            return self._ask(later, question)
        if len(self._decisions) >= MAX_QUESTIONS:
            # Only this statement ends: the names further down can be what the loop waits for.
            raise AsmError(f"too many values that depend on the program: limit {MAX_QUESTIONS}")
        self._watch(later)
        try:
            answer = self._ask(later, question)
        except Exception:
            answer = first
        self._decisions.append((later, question, answer, self._here()))
        if self._fork:
            self._fork.asked.append((Later(later), question, answer))
            self._fork.keep = True
        return answer

    @staticmethod
    def _ask(later, question):
        value = later.value
        return question(value if question in (len, has_late_length) else unmade(value))

    def _pair(self, made, scope):
        """Finds what the last run made where this Scope or Item is made now,
        in a Scope. A loop that goes on for longer has its last turn."""
        if made in self._twins:
            return
        path = tuple((w.file, w.line) for w in self._here().chain())
        here = self._made.setdefault((scope, path), [])
        here.append(made)
        last = self._last_made.get((self._twins.get(scope), path))
        self._twins[made] = last and last[min(len(here), len(last)) - 1]

    def _before(self, use):
        """The symbols of a Use as the last run left them, which has those
        that are only defined further down too."""
        symbols = []
        for ref, s in zip(use.formula.refs, use.symbols):
            last = None if isinstance(s, Pending) or s.settled else self._last(ref, use)
            symbols.append(s if last is None else last)
        return symbols

    def _last(self, ref, use):
        """What a ref stood for at the end of the last run, or None."""
        kind, name, pos = ref
        if kind == HERE:
            item = self._twins.get(use.item)
            return item and Here(item, item.stream if isinstance(item, Label) else None)
        if kind == LOCAL:
            around = use.range
            while around:
                scope = self._twins.get(around.scope)
                last = scope and scope.ranges.get(around.label)
                if last and "@" + name in last.names:
                    return last.names["@" + name]
                around = around.outer
            return None
        if kind in (BACK, AHEAD):
            scope = self._twins.get(use.scope)
            return scope and self._nameless(kind, name, use, scope)
        base, *members = name.split(".")
        for level in use.scope.levels():
            scope = self._twins.get(level)
            if scope and base in scope.names:
                symbol = scope.names[base]
                for member in members:
                    if isinstance(symbol, Overlay) and symbol.inner and member not in symbol.has:
                        symbol = symbol.inner
                    symbol = symbol.member(member) if isinstance(symbol, Scope) else Member(symbol, member, pos)
                return symbol
        return None

    def _define(self, name, item):
        reserved = cannot_name(name)
        if reserved:
            self._lost.add(name)
            self._collision(name, reserved)
            return
        self._check_python(name)
        names = self._names_for(name)
        block = self._block
        if block and names is block.inner.names and name in block.has and not isinstance(item, Place):
            # After the overlay's name and a dot it would mean two things.
            self._lost.add(name)
            self._collision(name, f"cannot use attribute '{name}' of {block.title} as a symbol")
            return
        if block and names is block.inner.names and name in self._defines:
            if not self._weak:
                self._collision(name, f"symbol '{name}' is already defined by -D")
            if not self._weak or not self._weak.optional:
                return  # a .weak one gives way to the -D
        if self._weak and name[0] != "@" and not isinstance(item, (Scope, Place)):
            if not self._weak.optional and self._gives_way(name, item):
                return
            self._weak_of[id(item)] = item, self._weak
            self._weak.names.append((names, name, item))
        first = names.get(name)
        if (not self._weak or self._weak.optional) and id(first) in self._weak_of and not self._weak_of[id(first)][1].optional:
            self._gave_way[id(first)] = first, item
            if isinstance(first, Label):
                self._weak_of[id(first)][1].replaced = name, item
            first = None
        if first is None:
            names[name] = item
            if name == "reset" and isinstance(item, (Label, Constant)):  # the program has one, wherever the names are
                if self._reset and id(self._reset) not in self._gave_way:
                    self._error(f"symbol 'reset' is already defined {self._seen_from(self._reset, self._where)}")
                else:
                    self._reset = item
        else:
            self._defined_twice(name, first)

    def _collision(self, name, text, where=None):
        self._error(text, None, where)
        self._collided.append((name, self.errors[-1]))

    def _check_python(self, name):
        """Reports a name that is one of Python's already where it is
        defined now."""
        scope = self._scope.outside if name in self._where.built else self._scope
        if name in scope.env and not self._scope.in_string:
            if scope.given:
                self._collision(name, f"symbol '{name}' is already a parameter of the macro")
                return
            if name in scope.turns[0]:
                self._collision(name, f"symbol '{name}' is already the variable of the '.for'")
                return
        while scope.parent and scope.parent.names is scope.names:  # the text of an asm() or a block
            scope = scope.parent
        first = self._python_names.get((id(scope.env), name))
        if first and name in scope.env:
            value = scope.env[name]
            if self._weak_defs.get((id(scope.env), name), (None,))[0] is not value:  # it gives way
                self._collision(name, f"symbol '{name}' is already defined {first.seen_from(self._where)}")
            del scope.env[name]  # one report is enough

    def _names_for(self, name):
        """The dict that a definition of a name goes in, here."""
        if name[0] == "@":
            return self._scope.range.names
        return (self._scope.outside if name in self._where.built else self._scope).names

    def _gives_way(self, name, item):
        """Whether a definition in a .weak block has no effect, since there
        is one outside, or was in the last run."""
        names = self._names_for(name)
        item.where = self._where
        same = self._weak_names.setdefault((id(names), name), item)
        first = names.get(name, item)
        if same is not item or isinstance(first, (Scope, Place)):
            self._defined_twice(name, first if same is item else same)
            return True
        if first is not item:
            if isinstance(item, Label):
                self._weak.replaced = name, first
            return True
        if isinstance(item, Label):  # which nothing asks for its value yet
            return False
        self._pair(item, self._scope)
        if (id(names), name) in self._coming or id(self._twins[item]) in self._gave_way_before:
            self._waiting.append((names, name, item))
            return True
        return False

    def _defined_twice(self, name, defined):
        first, up = defined.where, self._where.up
        if not first:
            place = "by -D"
        elif (first.file, first.line) != (self._where.file, self._where.line):
            place = first.seen_from(self._where)
        elif up and up.statement.method == "include":  # the same line, which runs a second time
            before = f" {first.up.seen_from(up)}" if first.up else ""
            self._error(f"'{first.file}' is already included{before}", None, up)
            return
        else:
            place = first.up.seen_from(up) if up and first.up.line != up.line else "on this line"
        self._error(f"{self._titled(name, defined)} is already defined {place}")

    # -- Statements

    def _run(self, statements, up=None, filled=None, built=()):
        """Runs Statements. up is the Where that led to them."""
        outer, scope = self._where, self._scope
        for s in statements:
            self._where = Where(s, up, filled, built)
            asked = len(self._decisions)
            try:
                getattr(Program, s.method)(self, *s.args)  # not what a subclass has under the name
            except AsmError as e:
                self._error(e.text, e.pos, e.where)
                self._excused += [(d[0], self.errors[-1]) for d in self._decisions[asked:] if d[1] is as_bytes and d[2] is None]
            except Broken:
                pass
            except RecursionError:
                self._scope = scope
                self._error("maximum recursion depth exceeded")
            except SystemExit as e:
                self._scope = scope
                e = self._python_error(e)
                self._error(e.text, None, e.where)
            except Endless:
                if outer:
                    raise
                self._scope = scope
                self._incomplete = True
        self._where = outer

    def _inside(self, scope, statements, up):
        """Runs Statements where names mean what they mean in a Scope."""
        outer = self._scope
        self._scope = scope
        self._run(statements, up)
        self._end_labels()
        self._scope = outer

    @contextlib.contextmanager
    def _deeper(self, name):
        """Around what a macro or a file does, which can lead to itself."""
        self._depth += 1
        if self._depth > MAX_DEPTH:
            self._error(f"maximum recursion depth exceeded in '{name}'", None, self._where)
            raise Endless
        try:
            yield
        finally:
            self._depth -= 1

    def asm(self, text, /, **names):
        """Assembles a text, in which a name means what it means in the
        Python around the call. The keyword arguments are more names."""
        frame = outside_frame(sys._getframe(1))
        code = frame.f_code
        line, col, step, _ = names.pop(CALLED_FROM, (frame.f_lineno, 0, 1, None))
        place = code.co_filename, line, col, step
        function = code.co_flags & inspect.CO_OPTIMIZED
        if function:
            names = {**frame.f_locals, **names}
        outside = frame.f_globals.get("__builtins__")
        parent = self._outermost
        if isinstance(outside, Outside):
            parent = outside.scope
        else:
            names = {**frame.f_globals, **names}
            names.pop("__builtins__", None)
        if not self._where:
            self._called("_text", (text, names, place), frame)
        elif function:
            # As a macro, it has labels of its own.
            scope = Scope(self, parent, names, None, self._scope, self._scope.outside)
            if self._calls and self._calls[-1][0] is code:
                scope.given = self._calls[-1][1]
            scope.in_string = True
            self._inside(scope, parse(text, *place), self._here().up)
        else:
            self._text(text, names, place, parent)

    def _text(self, text, names, place, parent=None):
        """Runs a text that belongs to the scope that it is in."""
        parent = parent or self._scope
        scope = parent.inner(dict(names), parent.names)
        scope.in_string = True
        self._inside(scope, parse(text, *place), self._here().up)

    @statement
    def source(self, text, file):
        """Assembles the text of a file."""
        self._sources[file] = text
        self._file(file)

    def _file(self, file, up=None):
        """Assembles a file that was read. One with a .once is skipped where
        its names can be seen already. The block of an overlay gets its own:
        there the same lines can mean something else."""
        statements = parse(self._sources[file], file)
        body = [s for s in statements if s.method != "_once"]
        if len(body) < len(statements):
            path = os.path.realpath(file)
            scope = self._scope
            edge = self._block and self._block.inner.names
            while scope:
                if (path, id(scope.names)) in self._once_in:
                    return
                scope = None if scope.names is edge else scope.parent
            self._once_in.add((path, id(self._scope.names)))
        if not self._weak:
            names = id(self._scope.names)
            self._coming.update((names, s.args[0]) for s in body if s.method == "equ")
        self._run(body, up)
        self._end_labels()

    @directive(".once", nothing)
    def _once(self):
        raise AsmError("'.once' must occur at the top level of a file")

    @directive(".include")
    @statement
    def include(self, path, *more):
        """Goes on in another file, whose name begins at this one's folder,
        one of the program's or rp6asm's own. The segment stays the one that
        it was."""
        if more:
            raise AsmError(takes(".include", 1, 1 + len(more)), more[0])
        name, pos = (path, None) if isinstance(path, str) else (self._evaluate(path), path.pos)
        if not isinstance(name, str):
            raise AsmError(f"expected a string, not {described(name)}", pos)
        file = self._path(name, self._where)
        if file not in self._sources:
            try:
                with open(file, encoding="utf-8-sig") as f:
                    self._sources[file] = f.read()
            except UnicodeDecodeError as e:
                raise AsmError(f"{e}: '{file}'", pos) from None
            except OSError as e:
                raise AsmError(f"{e.strerror}: '{file}'", pos) from None
        stream = self._stream
        with self._deeper(name):
            self._file(file, self._where)
        self._back_to(stream)

    def _path(self, name, *wheres):
        """The file of this name, looked for beside the sources of these
        lines, in the program's folders and beside rp6asm."""
        folders = (*(os.path.dirname(w.file) for w in wheres), *self._folders, os.path.dirname(os.path.abspath(__file__)))
        files = [os.path.normpath(os.path.join(beginning, folder, name)) for folder in folders]
        return next(filter(os.path.isfile, files), files[0])

    def _contents(self, name):
        """file(): the bytes of a file. In a function or a macro it can be
        beside the source that uses that."""
        if not isinstance(name, str):
            raise AsmError(f"file() expected a string, not {described(name)}")
        path = self._path(name, *self._here().chain())
        try:
            with open(path, "rb") as f:
                self._read.add(path)
                return f.read()
        except OSError as e:
            raise AsmError(f"{e.strerror}: '{path}'") from None

    def _two_bytes(self, value):
        """word(): a number as .word has it."""
        return calculated(fit, value, 2, None) if isinstance(value, Later) else fit(value, 2, None)

    def _python(self, code, stored):
        """Lines of Python. stored has the names that they give a value, and
        where."""
        env, names = self._scope.env, self._scope.names
        before = set(env) if "*" in stored else ()
        if "__builtins__" not in env:
            env["__builtins__"] = Outside(self._scope)
        try:
            with Fork(self, (self._where.file, self._where.line)):
                defs = {name: f for name, f in env.items() if hasattr(f, "__code__")} \
                    if self._weak and not self._weak.optional else {}
                exec(code, env)
                for name, f in env.items() if self._weak and not self._weak.optional else ():
                    if not hasattr(f, "__code__") or f is defs.get(name):
                        continue
                    first, block = self._weak_defs.setdefault((id(env), name), (f, self._weak))
                    if name in defs and first is defs[name] and block is not self._weak:
                        self._error(f"symbol '{name}' is already defined in another '.weak'")
                env.update(defs)  # those of a .weak block give way
                if "*" in stored:
                    stored = {**dict.fromkeys(env.keys() - before, stored["*"]), **stored}
                for name, line in stored.items():
                    if name in env:
                        where = Where(Statement("", (), self._where.file, line, None), self._where.up)
                        self._python_names[id(env), name] = where
                        if name in names:
                            del env[name]
                            if not self._weak or self._weak.optional:
                                self._collision(name, f"{self._titled(name, names[name])} is already defined "
                                                f"{self._seen_from(names[name], where)}", where)
        except Exception as e:
            self._lost.update(code.co_names)
            raise self._python_error(e) from None

    @staticmethod
    def _kind(symbol):
        """What a name of the program is."""
        if callable(symbol.answer):
            return "macro" if hasattr(symbol.answer, "names") else "function"  # those of ria_op() have names
        if isinstance(symbol.answer, Struct):
            return "struct"
        if isinstance(symbol, Place):
            return symbol.kind
        kinds = (Macro, "macro"), (Label, "label"), (Scope, "namespace")
        return next((text for kind, text in kinds if isinstance(symbol, kind)), "constant")

    def _titled(self, name, symbol):
        """What a message calls a name that stands for this Symbol."""
        kind = self._kind(symbol)
        return f"{'symbol' if kind in ('label', 'constant', 'function') else kind} '{name}'"

    @staticmethod
    def _seen_from(symbol, where):
        return symbol.where.seen_from(where) if symbol.where else "by -D"

    def _fault(self, text, pos=None, incomplete=False, lost=""):
        """A line that could not be read. lost is text with the names that
        it would have made."""
        self._incomplete |= incomplete
        self._lost.update(WORDS.findall(lost))
        raise AsmError(text, pos)

    def _fill(self, text):
        """The text with its { } filled in, their holes for a Statement, and
        the names that they made."""
        if "{" not in text:
            return text, (), ()
        out, end, spans = "", 0, []
        for start, after, formula in template(text):
            out += text[end:start]
            word = self._given_name(formula, self._scope) or self._spelled(self._evaluate(formula), formula)
            spans.append((len(out), start, after))
            out += word
            spans[-1] += (len(out),)
            end = after
        out += text[end:]
        s = self._where.statement
        holes = []
        for start, old_start, old_end, end in spans:
            line = out.count("\n", 0, start)
            new = -out.rfind("\n", 0, start) - 1 if line else s.col
            old = -text.rfind("\n", 0, old_start) - 1 if line else s.col
            holes.append((s.line + line, start + new, end + new, old_start + old, old_end + old))
        built = [m[0] for m in WORDS.finditer(out) if any(m.start() < h[3] and h[0] < m.end() for h in spans)]
        return out, tuple(holes), built

    def _given_name(self, formula, scope):
        """The name that a macro was given for a parameter, or None if that
        is no name of the program. The value of the name plays no part: it
        can be defined further down."""
        if isinstance(formula, Known) or formula.function or formula.plus:
            return None
        name = formula.refs[0][1]
        level = scope.find(name)[1]
        given = level and level.given
        if not given or name not in given.args or level.env[name] is not given.values[name]:
            return None
        arg = given.args[name]
        if isinstance(arg, list) or arg.spread:
            return None
        arg = arg.value
        if isinstance(arg, Formula) and not arg.function and not arg.plus:
            symbol, level = given.scope.find(arg.refs[0][1].split(".")[0])
            if symbol is None or level and arg.refs[0][1].split(".")[0] not in level.env:
                return arg.refs[0][1]
            return self._given_name(arg, given.scope)

    def _spelled(self, value, formula):
        """What { } puts in the text for a value."""
        symbol = value._symbol if isinstance(value, Later) else None
        if isinstance(symbol, Text):
            return symbol.text
        if isinstance(symbol, Use) and symbol.formula is not formula and symbol.name:
            return symbol.name  # an argument that is an opcode or a name to define
        if symbol:
            value = self._decide(symbol, operator.index, None)
            if value is None:
                raise Broken  # until the next run, which has the value
        if isinstance(value, (int, str)):
            return str(value)
        raise AsmError(f"expected an integer or a string, not {described(value)}", formula.pos)

    def _filled(self, text):
        """A line with { }."""
        new, holes, built = self._fill(text)
        s = self._where.statement
        self._run(parse(new, s.file, s.line, s.col, 1, holes), self._where.up, (template(text), self._scope), built)

    # -- Blocks

    @block(".if")
    def _if_block(self, clauses):
        first = clauses[0][0]
        with Fork(self, (first.file, first.line), clauses) as fork:
            for clause, body in clauses:
                self._where = Where(clause, self._where.up)
                condition = clause.method == "else" or self._evaluate(
                    read_condition(self._fill(clause.text)[0], ".if" if clause is first else ".elif"))
                chosen = bool(condition)
                if not isinstance(condition, Later):
                    fork.asked.append((condition, bool, chosen))
                fork.clauses.append(len(fork.asked) - 1)
                if chosen:
                    self._run(body, self._where.up)
                    break

    @block(".for")
    def _for_block(self, text, body):
        """Runs the body for each value. Every turn has names of its own."""
        target, formula = read_for(self._fill(text)[0])
        outer = self._scope
        turns = stored(target), formula
        with Fork(self, (self._where.file, self._where.line), body):
            values = self._spread(self._evaluate(formula))
            try:
                values = listed(iter(values))  # the body can change the list
            except TypeError as e:
                raise AsmError(words_of(e), 0) from None
            for value in values:
                scope = outer.inner()
                scope.turns = turns
                assign(target, value, scope.env)
                self._inside(scope, body, self._where.up)

    @block(".macro")
    def _macro_block(self, text, body):
        filled, _, built = self._fill(text)
        try:
            name, params = read_macro(filled)
        except AsmError:
            self._lost.update(WORDS.findall(text)[:1])
            read_macro(text)  # which has the words as they were written
            raise
        self._where = Where(self._where.statement, self._where.up, None, built)
        if any(word == name for word, *_ in self._unknown):
            self._scope.names.pop(name, None)  # the word was taken for a label
        self._define(name, Macro(name, params, body, self._scope, self._where))

    @block(".namespace")
    def _namespace_block(self, text, body):
        """Names that are used from outside as sound.play. One that is there
        already goes on."""
        text, _, built = self._fill(text)
        name, public = read_namespace(text)
        self._where = Where(self._where.statement, self._where.up, None, built)
        scope = self._names_for(name).get(name)
        if not isinstance(scope, Scope):
            scope = self._scope.inner()
            scope.outside = scope
            scope.name, scope.where = name, self._where
            self._define(name, scope)
        if public is not None:
            if scope.listed and scope.public.keys() != public.keys():
                raise AsmError(f"'public=' of namespace '{name}' is already defined {scope.listed.seen_from(self._where)}", 0)
            scope.public, scope.listed = public, scope.listed or self._where
        part = scope.inner(scope.env, scope.names)
        part.range.outer, part.anonymous = self._scope.range, self._scope.anonymous
        self._inside(part, body, self._where.up)

    @block(".weak")
    def _weak_block(self, text, body):
        """Lines that give way to what the program or -D defines."""
        self._apart(".weak", text, body)

    @block(".optional")
    def _optional_block(self, text, body):
        """Lines that go in only if something outside of them uses a name in
        them."""
        self._apart(".optional", text, body)

    def _apart(self, word, text, body):
        self._no_fields()
        if text:
            raise AsmError(invalid_syntax(text), 0)
        if not defines(body):
            raise AsmError(f"'{word}' defines no symbols")
        around = self._weak, self._fork, self._stream, self._xram, self._extended
        outer = {name: getattr(self, name) for name in APART}
        self._weak = block = Weak(self._where, word == ".optional")
        if around[0] and not block.optional:
            around[0].inner.append(block)
        self._weaks.append(block)
        self._fork = None
        vars(self).update(block.made)
        self._touched.append(self._stream.segment)
        try:
            self._inside(self._alike(), body, self._where.up)
        finally:
            self._weak, self._fork, self._stream, self._xram, self._extended = around
            vars(self).update(outer)

    def _alike(self):
        """A Scope in which names mean what they mean here, but with @ and :
        labels of its own."""
        around = self._scope
        scope = around.inner(around.env, around.names)
        scope.anonymous = []
        scope.given, scope.turns, scope.in_string = around.given, around.turns, around.in_string
        return scope

    # -- Macros

    def _call(self, word, rest):
        """A line whose first word is no instruction: a macro or a function,
        or a mistake."""
        macro = self._macro_for(word, self._scope)
        if macro is None:
            self._no_macro(word, rest)
        elif isinstance(macro, Macro):
            self._use_macro(macro, read_arguments(rest))
        else:
            self._use_function(macro, read_arguments(rest))

    def _macro_for(self, word, scope):
        """The Macro or the function of Python that a word stands for, or
        None."""
        symbol = self._find((PASSED, word, None), scope)[0]
        if isinstance(symbol, Macro):
            return symbol
        if symbol is not None and symbol.answer is not UNKNOWN and not (
                symbol is FUNCTIONS.get(word) or isinstance(symbol.answer, Integer)):
            return symbol.answer if callable(symbol.answer) else None

    def _argument(self, arg, function=None):
        """The value of an argument, for Python. With a function it is a raw."""
        if function:
            form, value = read_raw(arg.whole, arg.pos)
            return raw(form, self._evaluate(value, self._scope.inner(getattr(function, "names", {}))))
        if arg.value:
            return self._evaluate(arg.value)
        return Later(Text(self, arg.text, arg.error, self._where))

    def _arguments(self, args, function=None):
        """Each Argument with its value. A *list is one for each value."""
        written = as_written(function, args) if function else ()
        for arg in args:
            value = self._argument(arg, function if arg in written and not arg.spread else None)
            if not arg.spread:
                yield arg, value
                continue
            try:
                several = listed(iter(value))
            except TypeError as e:
                raise AsmError(words_of(e), arg.pos) from None
            for v in several:
                yield arg, raw("", v) if arg in written else v

    def _use_macro(self, macro, args):
        self._touched.append(macro)
        given, values = {}, {}
        names = list(macro.params)
        rest = names[-1][1:] if names and names[-1][0] == "*" else None
        if rest:
            given[rest], values[rest] = [], []
        for i, (arg, value) in enumerate(self._arguments(args), 1):
            name = arg.name or next((n for n in names if n not in given and n[0] != "*"), None)
            if rest and not name:
                given[rest].append(arg)
                values[rest].append(value)
                continue
            if name not in macro.params:
                raise AsmError(f"{macro.name} got an unexpected keyword argument '{name}'" if name else
                               takes(macro.name, len(names), max(i, len(args))), arg.pos)
            if name in given:
                raise AsmError(f"{macro.name} got multiple values for argument '{name}'", arg.pos)
            given[name], values[name] = arg, value
        scope = Scope(self, macro.scope, dict(values), None, self._scope, self._scope.outside)
        scope.given = Given(given, values, self._where, self._scope)
        for name, default in macro.params.items():
            if name not in given and name[0] != "*":
                if default is None:
                    raise AsmError(f"{macro.name} missing required argument: '{name}'")
                scope.env[name] = self._evaluate(default, scope)
        with self._deeper(macro.name):
            self._inside(scope, macro.body, self._where)

    def _use_function(self, function, args):
        """A function of Python in the place of an instruction."""
        code = getattr(function, "__code__", None)
        pairs = [*self._arguments(args, function if code else None)]
        values = [v for a, v in pairs if not a.name]
        named = {a.name: v for a, v in pairs if a.name}
        params = code.co_varnames[: code.co_argcount] if code else ()
        self._calls.append((code, Given(
            {**{a.name: a for a in args}, **dict(zip(params, (a for a, _ in pairs if not a.name)))},
            {**named, **dict(zip(params, values))}, self._where, self._scope)))
        try:
            # The same function in each run, and for all its uses.
            place = (code.co_filename, code.co_firstlineno) if code else (self._where.file, self._where.line)
            with self._deeper(function.__name__), Fork(self, place, keep=True):
                function(*values, **named)
        except TypeError as e:
            if e.__traceback__.tb_next:  # it comes from inside the function
                raise self._python_error(e) from None
            raise AsmError(str(e)) from None
        except Exception as e:
            raise self._python_error(e) from None
        finally:
            self._calls.pop()

    def _no_macro(self, word, rest):
        label = self._find((PASSED, word, None), self._scope)[0]
        if isinstance(label, (Label, Constant)):
            self._error(f"unknown instruction '{word}'")
            return
        following = re.match(r"\.?\w*", rest)[0].lower()
        if following in OPCODES or is_ours(following):
            self._error(f"expected ':' after '{word}'")
            Program.label(self, word)
            # The rest of the line, still in its columns.
            s = self._where.statement
            self._run(parse(" " * s.col + rest, s.file, s.line), self._where.up)
            return
        m = re.match(r"(?![azAZ]:)([A-Za-z_]\w*)\s*:(?![-+=])", rest, re.ASCII)
        if m:
            self._fault(invalid_syntax(f"{word} {rest}"), None, True)
        if not rest:
            Program.label(self, word)
        self._unknown.append((word, self._scope, self._where))

    # -- Statements that add an item

    @statement
    def label(self, name=None):
        """name: or, with no name, an anonymous label."""
        if isinstance(self._stream, FieldLines):
            self._stream.label(name)
            return
        if name and isinstance(self._stream, Bare):
            self._lost.add(name)
        item = self._add(Label(name, self._stream))
        self._labelled.pop(self._stream, None)
        self._labelled[self._stream] = self._where.order
        if name is None:
            self._scope.anonymous.append(item)
            return
        self._define(name, item)
        if name[0] != "@":
            self._scope.end_locals(item)

    def _no_assign(self, name, sign):
        """name += value and the like."""
        if name in self._scope.names and sign[0] in "-+*/%&|^<>":
            raise AsmError(CHANGED.format(name))
        self._error(invalid_syntax(sign))
        if name != "*":
            Program.equ(self, name, None)

    @statement
    def equ(self, name, value):
        """name = value. None is a value that could not be read."""
        if isinstance(value, Formula) and not value.function and not value.plus:
            scope = self._symbol(value.refs[0][1], self._scope)
            if isinstance(scope, Scope):  # another name for it
                self._define(name, scope)
                return
        item = Constant(name)
        if self._weak and not self._weak.optional and name[0] != "@" and self._gives_way(name, item):
            return
        self._add(item)
        try:
            if value is not None:
                item.source = self._later(value, item)
                item.look()
                if "<locals>" in getattr(item.answer, "__qualname__", ""):  # a function that another made
                    item.answer.__name__ = name
        finally:
            self._define(name, item)

    @directive(".org")
    @statement
    def org(self, address, *more):
        """.org address or * = address, which begins a segment with no name."""
        if more:
            raise AsmError(takes(".org", 1, 1 + len(more)), more[0])
        self._no_fields()
        if self._in or self._block and not self._extended:
            # Its bytes would be in neither the segment nor the overlay of the lines around it.
            raise AsmError("'.org' inside " + ("'.in'" if self._in else self._block.title))
        self._leave()
        self._begin_at(self._later(address, None), self._extended)

    @statement
    def op(self, op, operand=Operand("")):
        """An instruction. From Python the operand can be text."""
        if isinstance(operand, str):
            operand = read_operand(operand.strip())
        form, force = operand.form, operand.force
        if form not in OPCODES[op]:
            raise AsmError(self._no_form(op, form), None if form == "" else 0)
        if operand.label:
            if op in JUMPS or not operand.values:
                raise AsmError(invalid_syntax(f"{operand.label}:"), 0)
            label = self._add(Label(operand.label, self._stream, 1))
            self._define(operand.label, label)
        if op in BRANCHES or form == "n,n":
            if force and not (form == "n,n" and force == "z"):
                raise AsmError(invalid_syntax(f"{force}:"), 0)
            item = Branch(op, form == "n,n")
            *zero_page, target = operand.values
            item.target = self._later(target, item)
            if zero_page:
                item.operand = self._later(zero_page[0], item)
        elif op in JUMPS:
            if force == "z":
                raise AsmError(invalid_syntax("z:"), 0)
            item = Jump(op, force)
            item.target = self._later(operand.values[0], item)
        else:
            short, long = OPCODES[op][form]
            if force == "z" and short is None or force == "a" and long is None:
                kind = "zero page" if force == "z" else "absolute"
                raise AsmError(f"'{op} {SHOWN[form]}' has no {kind} form", 0)
            item = Op(op, form, force)
            if operand.values:
                item.operand = self._later(operand.values[0], item)
        item.stream = self._stream
        self._add(item)
        if operand.doubt and "#" in OPCODES[op]:
            self._doubt(*operand.doubt)

    @staticmethod
    def _no_form(op, form):
        """Why op cannot have this form."""
        if form == "":
            return f"{op} missing required operand"
        if not any(OPCODES[op]):
            return takes(op, 0, 1, "operand")
        return f"invalid addressing mode '{op} {SHOWN.get(form) or form.replace('n', 'address')}'"

    def _data(self, item, args):
        item.values = [self._later(v, item) for v in args]
        self._add(item)

    @directive(".byte")
    @statement
    def byte(self, *args):
        """Numbers, texts, bytes, and lists of them."""
        self._data(Data(1), args)

    @directive(".word")
    @statement
    def word(self, *args):
        """Two bytes for each number, low byte first. A text or bytes go in
        the segment RP6ASM, and the word is their address."""
        item = Data(2)
        item.values = values = [self._later(v, item) for v in args]
        self._add(item)  # before the texts, which can go in the same segment
        for i, value in enumerate(values):
            values[i] = self._later(self._apart_from(value), item)

    def _apart_from(self, value):
        """The value of an item of .word, with the address of each text."""
        symbol = value._symbol if isinstance(value, Later) else value
        answer = symbol.answer if isinstance(symbol, Symbol) else plain(listed(value))
        if isinstance(symbol, Pending) and self._copied(symbol):
            return self._stored(Later(symbol))
        if isinstance(symbol, Pending) and answer is UNKNOWN and holds_text(symbol):
            answer = self._spread(value)  # a list with a label from further down in it
            if answer is value:
                return self._texts(value, self._decide(symbol, texts_in, False))
        if isinstance(symbol, Symbol):
            new = answer if answer is UNKNOWN else self._apart_from(answer)
            return value if new is answer else new
        if isinstance(answer, (str, bytes)):
            return self._stored(answer)
        if isinstance(answer, (list, tuple)):
            new = [self._apart_from(v) for v in answer]
            return new if any(a is not b for a, b in zip(new, answer)) else value
        return value

    def _texts(self, value, texts):
        """A Later with the address of each text and bytes in it. texts is
        what texts_in() says about it."""
        if not texts:
            return value
        value = value if isinstance(value, Later) else Later(value)
        if texts is True:
            return self._stored(value)
        return [self._texts(calculated(nth, value, i), inside) for i, inside in enumerate(texts)]

    def _stored(self, content):
        """The address of a text or bytes, which go in the segment RP6ASM."""
        where = self._where
        scope = Scope(self, self._scope, {"content": content}, None, None, None)
        text = parse(".in RP6ASM\nstored: .byte content\n.end", where.file, where.line, 0, 0)
        self._inside(scope, text, where.up)
        return self._seen("stored", scope)

    @directive(".dword")
    @statement
    def dword(self, *args):
        """Four bytes for each number, low byte first."""
        self._data(Data(4), args)

    @directive(".res")
    @statement
    def res(self, count, *more):
        """Room for count bytes. A .struct or a type for the count, or
        several as Name * 4, is as many as it has, and the label before is a
        variable of that kind."""
        if more:
            raise AsmError(takes(".res", 1, 1 + len(more)), more[0])
        item = Space()
        item.count = self._later(count, item)
        size = item.count.answer
        struct = repeated(size)
        item.shape = struct and struct._unknown()
        if struct is size:
            item.shape = struct
            size, item.count = struct._size, Known(struct._size, item.count.pos)
        if isinstance(self._stream, FieldLines):
            if size is UNKNOWN or isinstance(size, Later):
                raise AsmError("size of a field is not known yet", item.count)
            if number(size, item.count) < 0:
                raise AsmError(f"negative size {brief(size)}", item.count)
            self._stream.room(size, struct)
            return
        self._add(item)

    @directive(".align")
    @statement
    def align(self, count, *more):
        """Goes on at the next multiple of count."""
        if more:
            raise AsmError(takes(".align", 1, 1 + len(more)), more[0])
        self._no_fields()
        item = Align()
        item.count = self._later(count, item)
        self._add(item)

    @directive(".segment", read_segment)
    @statement
    def segment(self, name, given=None):
        """What follows goes to the segment of this name. given, from
        read_place(), says where that is."""
        self._no_fields()
        if self._in:
            self._error("'.segment' inside '.in'")
            self._lost.add(name)
        self._leave()
        block = self._block
        around = self._place_named(name, block) if block and name not in block.places else None
        if isinstance(around, Segment) and around.there:
            self._error(f"segment '{name}' is already defined {around.where.seen_from(self._where)}, outside {block.title}")
            self._lost.update((name, block.name))
            self._stream = self._stream_of(around)  # one message is enough
            return
        segment = self._place_of(name, Segment, True)
        first = not segment.opened
        if not segment.opened:  # an .in before it, in a library say, does not count for the order
            segment.opened = True
            self._places.remove(segment)
            self._places.append(segment)
        self._in_memory(segment, first)
        if given:
            self._give(segment, given)
        self._stream = self._stream_of(segment)

    def _no_fields(self):
        """For a statement that has no place in a .struct."""
        if isinstance(self._stream, FieldLines):
            raise AsmError(ONLY_FIELDS)

    @block(".in")
    def _in_block(self, text, body):
        """Lines for another segment."""
        self._no_fields()
        name, order = read_in(self._fill(text)[0])
        segment = self._place_of(name)
        if not segment.there and self._block and "." not in name:
            self._ins.append((name, self._block, self._where, segment))
        if order:
            word = "first" if order < 0 else "last"
            other = segment.ordered.setdefault(order, self._where)
            if other is not self._where:
                raise AsmError(f"{segment.title} already has an 'order={word}' {other.seen_from(self._where)}")
        within, self._in = self._in, True
        try:
            self._elsewhere(self._stream_of(segment, order), body)
        finally:
            self._in = within

    @block(".xram")
    def _xram_block(self, text, body):
        """Lines whose segments and regions are in extended RAM. Those before
        a .segment go on after those of the last .xram."""
        self._no_fields()
        if text:
            raise AsmError(invalid_syntax(text), 0)
        self._touched.append(self._xram.segment)
        self._leave()
        around, self._extended, self._in = (self._extended, self._in), True, False
        try:
            self._elsewhere(self._xram, body)
        finally:
            self._extended, self._in = around

    def _elsewhere(self, stream, body):
        """Runs Statements for another Stream. The @names around them are
        theirs too, and a label in them ends none of those."""
        outer, scope = self._stream, self._alike()
        scope.range = self._scope.range
        self._stream = stream
        try:
            self._inside(scope, body, self._where.up)
        finally:
            self._back_to(outer)

    def _in_memory(self, place, first):
        """Notes which memory the line of a place says. The first one
        counts: a later one outside of every .xram goes on where that put
        it, and one in an .xram for what is in RAM is reported."""
        if first:
            place.extended = self._extended
        elif self._extended and not place.extended and not place.claimed:
            place.claimed = self._where

    def _give(self, place, given):
        """Takes the arguments of a line that defines a place."""
        line = PlaceLine(self._weak, self._where, self._scope, self._lines, given)
        for word in NUMBERS:
            if word in given:
                line.options[word] = self._later(given[word][0], None)
        if "loaded" in given:
            line.options["loaded"] = self._later(given["loaded"][0][1], None)
        if "is" in given:
            line.options["is"] = self._later(given["is"][0], None)
        places = [word for word in ("at", "after", "end") if word in given]
        if isinstance(place, Region) and places == ["at", "end"]:
            places = []  # it lies between the two
            if "size" in given:
                self._error("'size=' not allowed with 'at=' and 'end='", given["size"][1])
                line.options.pop("size")
        for word in places[1:]:
            self._error(f"'{word}=' not allowed with '{places[0]}='", given[word][1])
            line.options.pop(word, None)
        place.lines.append(line)
        if len(place.lines) == 1:
            place.take(line)

    @directive(".region", read_region)
    @statement
    def region(self, name, given):
        """An area of memory, for segments, for overlays or for other
        regions. One whose first line is in an .xram is in extended RAM."""
        self._no_fields()
        region = self._place_of(name, Region, True)
        self._in_memory(region, not region.lines)
        self._give(region, given)
        if not {"in", "at", "after", "end"} & given.keys():
            self._error(".region missing required argument: 'at', 'after', 'end' or 'in'")

    @block(".overlay")
    def _overlay_block(self, text, body):
        """What the program loads together: in a region, where it can take
        turns with other overlays, or each part where it says. Its lines, up
        to the .end, say what is in it. The segments, regions, overlays,
        labels and constants of those lines are its own: from outside, each
        is a name after the overlay's and a dot. One that is there already
        goes on."""
        self._no_fields()
        text, _, built = self._fill(text)
        try:
            name, given = read_overlay(text)
        except AsmError:
            self._lost.update(WORDS.findall(text))
            self._incomplete = True  # its lines did not run
            raise
        self._leave()
        self._where = Where(self._where.statement, self._where.up, None, built)
        overlay = self._place_of(name, Overlay, True)
        self._in_memory(overlay, not overlay.inner)
        if not overlay.inner:
            overlay.inner = self._scope.inner()
            overlay.inner.outside = overlay.inner
            overlay.inner.name, overlay.inner.where = name, self._where
        first = next((line for line in overlay.lines if line.given), None)
        if given and first:
            self._error(f"{overlay.title} is already defined with arguments {first.where.seen_from(self._where)}")
        elif given or not overlay.lines:
            overlay.lines.clear()  # one with no arguments leaves them to this one
            self._give(overlay, given)  # which can name what is in the block
        part = overlay.inner.inner(overlay.inner.env, overlay.inner.names)
        part.range.outer, part.anonymous = self._scope.range, self._scope.anonymous
        outer, stream, within, self._block, self._in = self._block, self._stream, self._in, overlay, False
        self._stream = Bare(overlay, stream)
        try:
            self._inside(part, body, self._where.up)
        finally:
            self._block, self._in = outer, within
            self._back_to(stream)

    @directive(".asset")
    @statement
    def asset(self, name=None, *parts):
        """A file in the ROM that the program can open: its name, and what
        is in it, as for .byte."""
        self._no_fields()
        if not parts:
            raise AsmError(f".asset missing required argument: '{'content' if name else 'name'}'")
        item = Asset(1)
        item.where = self._where
        item.name = self._later(name, None)
        item.values = [self._later(v, None) for v in parts]
        self._assets.append(item)
        self._limit(self._assets)

    @block(".struct")
    def _struct_block(self, text, body):
        self._fields(text, body, False)

    @block(".union")
    def _union_block(self, text, body):
        self._fields(text, body, True)

    def _fields(self, text, body, union):
        """A .struct or a .union. One inside another can do without a name,
        and then its fields belong to the outer one."""
        outer = self._stream if isinstance(self._stream, FieldLines) else None
        text, _, built = self._fill(text)
        if not re.fullmatch(r"[A-Za-z_]\w*", text, re.ASCII) and (text or not outer):
            word = "union" if union else "struct"
            raise AsmError(misread(text, f".{word}", f"a {word}"), 0)
        struct = Struct(text or outer.struct._name)
        around = self._stream
        self._stream = lines = FieldLines(struct, union)
        try:
            self._inside(self._scope.inner(), body, self._where.up)
        finally:
            self._stream = around
        lines.room(0)
        if not outer:
            item = Constant(text, Known(struct))
            item.where = self._where = Where(self._where.statement, self._where.up, None, built)
            item.look()
            self._define(text, item)
            return
        if text:
            outer.label(text)
        at = outer.room(struct._size, struct)
        for name, field in () if text else struct._fields.items():
            if name in outer.struct._fields:
                raise AsmError(f"field '{name}' is already defined")
            outer.struct._fields[name] = Field(at + field, field._struct, field._size, field._name)

    @directive(".assert")
    @statement
    def assert_(self, condition, *message):
        """A mistake unless the condition is true in the finished program."""
        if len(message) > 1:
            raise AsmError(takes(".assert", 2, 1 + len(message)), message[1])
        item = Check()
        item.condition = self._later(condition, item)
        item.message = self._later(message[0] if message else "assertion failed", item)
        self._add(item)

    def instructions(self):
        """Every Instruction of the finished program, for a script that
        looks for something in it."""
        self.build()
        return (i for i in self._items() if isinstance(i, Instruction))

    @addresses
    def cycles(self, start, end):
        """The least and the most cycles, .min and .max, of the instructions
        from start up to end, each run once. In decimal mode every adc and
        sbc takes one more."""
        if self._running:
            return Cycles(Later(Stretch(self, (start, end), 0)), Later(Stretch(self, (start, end), 1)))
        return Cycles(self._stretch((start, end), 0), self._stretch((start, end), 1))

    def _stretch(self, args, what):
        """The value of a Stretch, while the source runs with the addresses
        of the last run. Segments can share an address, so it matters which
        one the two are in."""
        homes = [self._homes(arg) for arg in args]
        if homes[0] and homes[1] and not homes[0] & homes[1]:
            first, second = (min(r.title for r in h) for h in homes)
            raise AsmError(f"cycles() arguments are in different segments: {first} and {second}")
        start, end = (number(solid(arg), None) for arg in args)
        if end < start:
            raise AsmError(f"cycles() end ${end:04X} is before start ${start:04X}")
        home = next(iter(homes[0] or homes[1]), None)
        if home not in self._clock:
            streams = self._last_streams if self._running else self._streams
            items = (i for stream in streams if not home or stream.segment.root is home for i in stream.items)
            found = sorted(
                ((i.addr, i.cycles) for i in items if isinstance(i, Instruction)), key=operator.itemgetter(0))
            self._clock[home] = [addr for addr, _ in found], [
                [0, *itertools.accumulate(cycles[i] for _, cycles in found)] for i in (0, 1)]
        addrs, totals = self._clock[home]
        total = totals[what]
        return total[bisect.bisect_left(addrs, end)] - total[bisect.bisect_left(addrs, start)]

    def _homes(self, value):
        """The Places that a value has an address in, each the root."""
        return {s.root if isinstance(s, Place) else s.stream.segment.root for s in self._addresses(value)}

    def _addresses(self, value):
        """The Labels, the Heres and the Places that a value is made of."""
        found = []
        seen = set()
        todo = [value] if isinstance(value, Symbol) else laters(value)
        while todo:
            symbol = todo.pop()
            if id(symbol) in seen:
                continue
            seen.add(id(symbol))
            if isinstance(symbol, Place) or isinstance(symbol, (Label, Here)) and symbol.stream:
                found.append(symbol)
            elif isinstance(symbol, Use) and self._running and symbol.answer is UNKNOWN:
                todo += self._before(symbol)
            elif not isinstance(symbol, (Label, Here)):
                todo += symbol.symbols
        return found

    @addresses
    def size(self, label):
        """The bytes of a label: those of the statement with a type right
        after it, or without one up to the next label in its segment that is
        no @name, or where its lines end: at a line that begins another
        segment, or the end of its block, its file or the segment."""
        return Later(Length(self, label)) if isinstance(label, Later) else self._length(label)

    def _length(self, value):
        symbol = self._meant(value)
        if not isinstance(symbol, Label):
            raise AsmError(f"size() expected a label, not {described(value.value if isinstance(value, Symbol) else value)}")
        if symbol.local:
            raise AsmError(f"size() expected a label, not local label '{symbol.name}'" if symbol.name else
                           "size() expected a label, not an anonymous label")
        return symbol.typed.size if symbol.typed else symbol.end.addr + symbol.end.size - symbol.value

    # What Python calls them in the message for a wrong argument.
    for method, name in (
        (_complain, "error"), (_warn, "warning"), (_unsafe, "unsafe"), (_print, "print"), (_contents, "file"),
        (_two_bytes, "word"),
    ):
        method.__name__ = method.__qualname__ = name
    del method, name

    # -- What names mean

    def _symbol(self, name, scope):
        """What a name stands for in a Scope, or None."""
        return self._find((NAME, name, None), scope)[0]

    def _find(self, ref, scope, use=None):
        """What a ref stands for as far as the source has run, or None, and
        the Scope that has it. With the Scope of the Use itself this is
        final; from any other, a nearer name can still take its place."""
        kind, name, _ = ref
        if kind in (NAME, UNSAFE, CALLED, PASSED, GIVEN):
            base, *members = name.split(".")
            symbol, level = scope.find(base)
            # (is: to ask a Later for its truth is a question to the program.)
            if symbol is None and base in FUNCTIONS:
                symbol, level = FUNCTIONS[base], kind == CALLED and scope
            if kind == NAME and not level and not members:
                symbol = None  # a function here is a name that the program defines later, or a mistake
            if members and symbol is not None:
                symbol = self._member(symbol, base, members, ref, scope)
            return symbol, None if symbol is None else level
        if kind == LOCAL:
            name = "@" + name
            return use.range.find(name), name in use.range.names and scope
        if kind == HERE:
            use.item = use.item or self._add(Label(None, self._stream))
            if self._running:
                self._pair(use.item, scope)
            return Here(use.item, self._stream), scope
        symbol = self._nameless(kind, name, use, scope)
        return symbol, symbol and scope

    @staticmethod
    def _nameless(kind, name, use, scope):
        """The anonymous label of a Scope that a :+ or :- in a Use means, or
        None."""
        count = int(name)
        index = use.anonymous + (count - 1 if kind == AHEAD else -count)
        return scope.anonymous[index] if 0 <= index < len(scope.anonymous) else None

    def _member(self, symbol, base, members, ref, scope):
        """What symbol.member stands for, or None."""
        for member in members:
            if isinstance(symbol, Overlay) and symbol.inner and member not in symbol.has:
                symbol = symbol.inner
            if isinstance(symbol, Scope):
                found = symbol.member(member)
                private = symbol.public is not None and member not in symbol.public
                if private and found and ref[0] != UNSAFE and symbol not in scope.levels():
                    raise AsmError(f"symbol '{member}' is private to '{base}'", ref[2])
                if found is None:
                    return None
                symbol = found
            elif isinstance(symbol, Use) and symbol.name:
                # The argument of a macro, say: the name is found where that was written.
                formula = Formula(((ref[0], f"{symbol.name}.{member}", ref[2]),), None, 0, ref[2])
                symbol = self._use(formula, None, symbol.scope)
            else:
                symbol = Member(symbol, member, ref[2], base if isinstance(symbol, Label) else None)
            base += "." + member
        return symbol

    def _resolve(self, use):
        """Finds what the names in a Use stand for, as far as the source has
        run."""
        use.symbols, use.levels = [], []
        for ref in use.formula.refs:
            symbol, level = self._find(ref, use.scope, use)
            use.symbols.append(MISSING if symbol is None else symbol)
            use.levels.append(level)
        use.found = use.symbols

    # -- From items to bytes

    def build(self):
        """Gives every name its value and every item its bytes. Raises
        BuildError with all the mistakes."""
        if self.pieces is None:
            settled = self._settle()
            self._stand = object()  # a Result tells of its mistake only once
            if settled and self._fits() and self._stays():
                self._encode()
            self._check()
        return self

    def _check(self):
        """Raises BuildError if there were mistakes."""
        if self.errors:
            raise BuildError(self._in_order(self.errors + self.warnings))

    def _text_of(self, message):
        """The line that a Message is about."""
        lines = self._sources.get(message[0], "").split("\n")
        return lines[message[1] - 1] if message[1] <= len(lines) else ""

    def _in_order(self, messages):
        """Messages, each once, by the line of the main source that led
        there."""
        files = list(self._sources)
        order = {f: i for i, f in enumerate(files)}
        reported = [message for _, message in self._collided]
        if reported:  # what else is wrong on a line with one of these names can come from that
            names = re.compile(rf"(?<![\w@])(?:{'|'.join({re.escape(name) for name, _ in self._collided})})\b")
            messages = [m for m in messages if m in reported or not names.search(self._text_of(m))]
        once = {m[:4]: m for m in reversed(messages)}
        return sorted(once.values(), key=lambda m: (order.get(m.top[0], len(files)), m.top, m))

    def _arrange(self):
        """Finds what is in each region and overlay, and what follows what,
        now that the source has run."""
        for name, block, where, segment in self._ins:
            level = block  # the nearest block with a .segment of the name
            while level and not getattr(level.places.get(name), "opened", False):
                level = level.block
            found = level.places[name] if level else self._named.get(name)
            if found is not segment and isinstance(found, Segment) and found.there:
                self._in_levels[block.path, name] = level.path if level else None
                self._late.append(where)  # the source runs again, and the .in finds that one
        for place in self._places:  # a segment of a block, opened before the one of its name around the block
            around = place.block and place.given_name and self._place_named(place.given_name, place.block.block)
            if isinstance(place, Segment) and place.opened and isinstance(around, Segment) and around.there and (
                    not {place.given_name, around.name} & self._lost):
                self._lost.update((place.given_name, place.block.name))
                self._error(f"segment '{place.given_name}' is already defined {around.where.seen_from(place.where)}, "
                            f"outside {place.block.title}", None, place.where)
        for holder in self._places:
            for name, pos in (holder.holds or {}).items():
                part = self._place_named(name, holder.block)
                if part:
                    self._put(part, holder, pos, holder)
                elif not self._incomplete and name not in self._lost:
                    self._error(f"segment or overlay '{name}' is not defined", pos, holder.where)
        for place in self._places:
            name, pos, _ = place.given.get("in", (None, 0, ""))
            holder = self._place_named(name, place.block) if name else None
            if name and not holder:
                self._lost.add(place.name)
                other = place.scope.find(name)[0]
                if other is not None:  # a name of the program that is no place
                    self._error(f"{self._titled(name, other)} is not a region", pos, place.where)
                elif name not in self._lost:
                    what = "overlay or region" if isinstance(place, Overlay) else "region"
                    self._error(f"{what} '{name}' is not defined", pos, place.where)
            elif isinstance(holder, Overlay) and not isinstance(place, Overlay):
                self._lost.add(place.name)
                self._error(f"{holder.title} is not a region", pos, place.where)
            elif holder and isinstance(place, Segment) and place.block and holder.block is not place.block:
                # In a region outside the block it would be the overlay's, and never loaded with it.
                self._lost.add(place.name)
                if "in" in place.block.given:
                    self._error(f"'in=' not allowed for {place.title} in {place.block.title}", pos, place.where)
                else:
                    self._error(f"{holder.title} is not in {place.block.title}", pos, place.where)
            elif place.holder and holder not in (place.holder, None):
                self._error(f"{place.title} is already in {place.holder.title} by the 'holds=' "
                            f"{place.holder.where.seen_from(place.where)}", pos, place.where)
            elif not holder or place.holder or place.name in self._lost:
                pass
            elif holder.holds is not None and not (isinstance(holder, Region) and isinstance(place, Overlay)):
                self._lost.add(place.name)
                self._error(f"{place.title} is not in the 'holds=' of {holder.title} "
                            f"{holder.where.seen_from(place.where)}", pos, place.where)
            else:
                self._put(place, holder, pos, place)
            self._find_after(place)
        for place in self._places:  # what else is in a block belongs to its overlay
            if isinstance(place, Segment) and place.given_name and not place.there and (
                    place.name not in self._lost):
                self._lost.add(place.name)
                if not self._incomplete:
                    self._error(f"segment '{place.name}' is not defined", None, place.where)
            if place.block and not place.holder and "in" not in place.given and place.name not in self._lost:
                block = place.block
                if block.free and place.extended != block.extended:
                    place.holder = block  # which reaches over its parts in its own memory only
                    block.apart.append(place)
                else:
                    self._put(place, block, None, place)
        for place in self._places:
            if isinstance(place, Segment):
                place.sort(self._kinds)
        self._check_memories()
        self._put_rest()
        self._find_init()
        self._check_places()
        self._sizing = []
        seen = set()

        def add(place):
            if id(place) not in seen:
                seen.add(id(place))
                for part in place.parts:
                    add(part)
                self._sizing.append(place)

        for place in self._places:
            add(place)
        for place in self._sizing:
            place.arrange()

    def _find_ends(self):
        """Finds what each Label names: the Item with a type right after it,
        or else where it ends."""
        for segment in self._places:
            if not isinstance(segment, Segment):
                continue
            ends = []  # the next Label of the segment that ends others, and the Marks before it, the nearest last
            for stream in reversed(segment.layout):
                typed = None
                for item in reversed(stream.items):
                    ends = ends or [item]
                    if isinstance(item, Label):
                        item.typed = typed
                        item.end = next((e for e in reversed(ends) if not isinstance(e, Mark) or e.began < item.where.order), ends[0])
                        if not item.local and not item.offset:
                            ends = [item]
                    elif isinstance(item, Mark):
                        ends.append(item)
                        typed = None if item.began == EDGE else typed
                    elif isinstance(item, (Data, Space, Instruction)):
                        typed = item if item.shape else None

    def _check_memories(self):
        """Reports what an .xram says is in extended RAM and a region says
        is in RAM, and an after= from one of the two to the other."""
        for place in self._places:
            holder = place.holder
            if place.name in self._lost:
                continue
            if place.claimed and not place.xram:
                self._lost.add(place.name)
                self._error(f"{place.title} is in RAM by its '.{place.kind}' {place.where.seen_from(place.claimed)}", None, place.claimed)
            elif place.extended and holder and not holder.free and not holder.xram:
                self._lost.add(place.name)
                if "in" in place.given:
                    pos, by = place.given["in"][1], place
                elif holder.holds and place.given_name in holder.holds:
                    pos, by = holder.holds[place.given_name], holder
                else:  # a segment of a block, in the overlay of it
                    pos, by = None, place
                while not isinstance(holder, Region):
                    holder = holder.holder
                self._error(f"{place.title} cannot be in {holder.title}, which is in RAM", pos, by.where)
            elif place.after and place.after.xram != place.xram and place.after.name not in self._lost:
                self._lost.add(place.name)
                where = "extended RAM" if place.after.xram else "RAM"
                self._error(f"{place.title} cannot be after {place.after.title}, which is in {where}", place.position("after"), place.where)
                place.after = None

    def _put_rest(self):
        """Puts the segments that say no place in a Rest, those of RAM in
        one and those of extended RAM in another: the lines before any
        .segment, the others as they were opened, the assembler's own, and
        at the end those that are room. One that is after= another stays behind it."""
        behind = collections.defaultdict(list)
        for place in self._places:
            if isinstance(place, Segment) and place.after:
                behind[place.after].append(place)

        def add(segment, rest):
            segment.holder = rest
            rest.parts.append(segment)
            for other in behind[segment]:
                other.after = None
                add(other, rest)

        loose = [p for p in self._places if isinstance(p, Segment) and p.given_name and not p.holder and not (
            p.given.keys() & {"at", "after", "end"} or p.name in self._lost)]
        if self._unplaced.streams[0].items:
            del self._unplaced.options["at"]
            loose.append(self._unplaced)
        for extended in False, True:
            rest = Rest(self._places, extended)
            for segment in sorted(loose, key=lambda p: (p.is_res, p is not self._unplaced, not p.opened)):
                if segment.extended == extended:
                    add(segment, rest)
            if rest.parts:
                self._places.insert(min(map(self._places.index, rest.parts)), rest)

    def _put(self, part, holder, pos, by):
        """Puts a segment, an overlay or a region in what holds it, or
        anything in the overlay of its block, if that is in no region. by is
        the one of the two whose line says so. A region is in another only
        by its own in=. What is in a region of extended RAM is there too."""
        fits = isinstance(holder, Region) and not (
            isinstance(part, Region) and by is holder) or (
            isinstance(holder, Overlay) and (isinstance(part, Segment) or holder.free) and part.block is holder)
        if part.holder:
            text = f"{part.title} is already in {part.holder.title}"
        elif not fits or part in holder.around():
            text = f"{part.title} cannot be in {holder.title}"
        else:
            part.holder = holder
            holder.parts.append(part)
            return
        self._lost |= {part.name, holder.name}
        self._error(text, pos, by.where)

    def _find_init(self):
        """Finds what is in each overlay. Reports an init= in an overlay
        that says something else. What says res has no values, so it can be
        in any."""
        for place in self._places:
            outer = place.inside
            by = outer and outer.says()
            if "init" in place.given and by and place.said not in (by.said, "res") and place.name not in self._lost:
                self._error(f"'init={place.said}' not allowed for {place.title} in {by.title} with 'init={by.said}'",
                            place.position("init"), place.where)
            if isinstance(place, Segment) and place.within:
                place.within.values.append(place)
            while outer and isinstance(place, Segment):
                outer.every.append(place)
                outer = outer.inside

    def _find_after(self, place):
        """Finds the place that an after= names."""
        name, pos, _ = place.given.get("after", (None, 0, ""))
        place.after = self._place_named(name, place.block) if name else None
        if place.after or not name:
            return
        self._error(f"segment '{name}' is not defined", pos, place.where)

    def _check_places(self):
        """Reports the segments and overlays that have no place, or two, and
        the overlays with nothing in them."""
        for place in self._places:
            if isinstance(place, Rest):
                place.where = place.parts[-1].where
                continue
            if place.where is None:  # of what comes before all else
                place.where = next((i.where for s in place.streams.values() for i in s.items), None)
            own = [word for word in ("at", "after", "end") if word in place.given]
            if self._incomplete or place.name in self._lost:
                continue
            if isinstance(place, Segment):
                if place.holder and place.holder.free:
                    if not own and place.holder.name not in self._lost:
                        self._error(f"{place.title} has no address in {place.holder.title}", None, place.where)
                elif place.holder and own and not isinstance(place.holder, Rest):
                    self._error(f"'{own[0]}=' not allowed for {place.title} in {place.holder.title}", place.position(own[0]), place.where)
            elif isinstance(place, Overlay) and not place.parts and not place.apart:
                self._error(f"{place.title} has no segments",
                            None, place.where)
            elif isinstance(place, Overlay) and place.free:
                for word in (*own, *(["align"] if "align" in place.given else [])):
                    self._error(f"'{word}=' not allowed for {place.title}, which is in no region", place.position(word), place.where)

    def _find_public(self):
        """Makes the public names of each place the ids of what they mean."""
        apart = {*self._weak_names, *((id(names), name) for names, name, _ in self._left)}
        for segment in self._named_places():
            if segment.public is None:
                continue
            found = set()

            def add(scope):
                for name in scope.names if scope.public is None else scope.public:
                    symbol = scope.names.get(name)
                    if isinstance(symbol, Scope):
                        add(symbol)
                    else:
                        found.add(id(symbol))

            scope = getattr(segment, "inner", None) or segment.scope  # of a block, its own names
            for name, pos in segment.public.items():
                try:
                    symbol = self._find((UNSAFE, name, pos), scope)[0]
                except AsmError:
                    symbol = None
                outside = isinstance(symbol, Label) and segment not in symbol.stream.segment.around()
                if (symbol is None or outside) and any(
                        (id(level.names), name) in apart for level in scope.levels()):
                    continue  # it is not used, or the program has its own
                if outside:
                    self._error(f"symbol '{name}' is in {symbol.stream.segment.title}, not in {segment.title}", pos, segment.where)
                elif isinstance(symbol, (Label, Constant)):
                    found.add(id(symbol))
                elif isinstance(symbol, Scope):
                    add(symbol)
                elif not self._incomplete and name not in self._lost and not isinstance(symbol, Macro):
                    self._error(f"symbol '{name}' is not defined", pos, segment.where)
            segment.public = found

    def _items(self):
        for stream in self._streams:
            yield from stream.items

    def _all_data(self):
        """Each Data, with the Stream that it is in, or None for an asset."""
        for stream in self._streams:
            yield from ((item, stream) for item in stream.items if isinstance(item, Data))
        yield from ((asset, None) for asset in self._assets)

    def _settle(self):
        """Lays the program out. If that shows that Python got a wrong
        answer about a value, the source runs again, and gets its answers
        from the values that are known now. Returns whether the layout has
        an end."""
        tried = []  # the answers in each run, which are all that can make it another program
        foreseen = True
        changes = collections.Counter()  # by line, the wrong ones in all the runs
        while True:
            self._running = False
            self._stand = None
            self._gather()
            self._arrange()
            self._find_ends()
            self._find_public()
            laid_out = self._layout()
            self._stand = object()
            wrong = [(where, None) for where in self._late]
            changes.update((where.file, where.line) for where in self._late)
            items = {id(item.where): (item, stream) for item, stream in self._all_data()} if any(
                question in TAKEN and answer for _, question, answer, _ in self._decisions) else {}
            for later, question, answer, where in self._decisions:
                self._keeper = items.get(id(where), (where, None)) if question in TAKEN else None
                excused = [message for symbol, message in self._excused if symbol is later]
                if question is as_bytes and answer is None and isinstance(later, Use):
                    later = copy.copy(later)
                    with contextlib.suppress(AsmError):
                        self._resolve(later)
                try:
                    if self._ask(later, question) != answer:
                        wrong.append((where, answer))
                        changes[where.file, where.line] += 1
                except Broken:
                    self._excuse(excused, later)
                except AsmError as e:
                    self._excuse(excused)
                    self._error(e.text, later if e.pos is None else e.pos, e.where or where)
                except Exception as e:
                    self._error(trouble(e), later, where)
            self._keeper = None
            for segment in self._places if laid_out else ():
                first = isinstance(segment, Segment) and not segment.stated and segment.first(ITEM_SIZE)
                if first and isinstance(first, Space) != segment.is_res:
                    self._kinds[segment.path] = not segment.is_res
                    wrong.append((first.where, None))
                    changes[first.where.file, first.where.line] += 1
            misled = [] if wrong else self._misled()
            answers = [answer for _, _, answer, _ in self._decisions] + [(w.file, w.line) for w in self._late + misled]
            answers.append({**self._kinds})
            if not wrong and (not misled or answers in tried or len(tried) + 1 == MAX_RUNS):
                self._show_prints()
                return laid_out
            again = answers in tried
            if again and not foreseen or len(tried) + 1 == MAX_RUNS:
                where, answer = wrong[0]
                self.errors = []
                text = "value never settles: what the source makes of it changes it"
                if isinstance(answer, bool) and len({(w.file, w.line) for w, _ in wrong}) == 1:
                    text = "condition contradicts itself: taken as true it is false, and as false it is true"
                if not again:
                    where, answer = max(wrong, key=lambda w: changes[w[0].file, w[0].line])
                    what = "condition" if isinstance(answer, bool) else "value"
                    line = strip_comment(self._line(where)).strip()
                    text = f"{what} still changes after {MAX_RUNS} runs of the source: '{line}'"
                self._error(text, None, where)
                self._show_prints()
                return False
            tried.append(answers)
            # What _foresee() expects can be wrong each time. Without it the
            # same answers twice show that the source has no end.
            foreseen = not again
            if foreseen:
                self._foresee()
            self._begin(True)
            self._start(self._log)

    def _excuse(self, messages, use=None):
        """Forgets the errors of Python that got a value that is a mistake
        itself. With a Use it is one because a name in it means nothing."""
        self.errors = [message for message in self.errors if message not in messages]
        for ref, symbol in zip(use.formula.refs, use.symbols) if messages and isinstance(use, Use) else ():
            if symbol is MISSING:
                self._error(self._not_found(ref[0], ref[1], use), ref[2], use.where)

    def _misled(self):
        """The Wheres in the blocks that are left out where a wrong
        answer may have left out a name too. The program has no place for
        such a block, so only the sizes in it count."""
        for block in self._weaks if self._doubtful else ():
            for _ in range(2):  # sizes and constants can need what is further down
                addr = DEFAULT_ADDRESS
                for item in block.items if not block.used else ():
                    if id(item) in block.kept:
                        continue
                    item.addr = addr
                    with contextlib.suppress(Exception):
                        item.size = item.measure(False)
                    if isinstance(item, Constant) and not item.settled:
                        item.work_out()
                    addr += item.size
        found = []
        for fork in self._doubtful:
            with contextlib.suppress(Exception):
                if fork.turn():
                    found.append(fork.room.where)
        return found

    def _foresee(self):
        """Moves everything to about where it will be when each Fork goes the
        way that it should. It is only for the guesses of the next run.
        Without it an .if that depends on the size of another waits a run
        for it, and a chain of them as many runs."""
        now = {}
        for fork in self._forks:
            size = fork.size()
            for key in fork.keys():
                self._sizes[key] = size if now.setdefault(key, size) == size else None  # it varies
        for _ in range(50 if self._forks else 0):
            for fork in self._forks:
                with contextlib.suppress(Exception):
                    fork.room.size = 0
                    turn = fork.turn()
                    if turn:
                        fork.room.size = self._size_after(fork, *turn) - fork.size()
            for stream in self._streams:
                stream.changed = True
            self._stand = None
            moved, _ = self._place()
            self._stand = object()
            if not self._measure(False) and not moved:
                break

    def _size_after(self, fork, i, answer):
        """About the bytes of a Fork whose answer i is this one: as many as
        when that was last so, or else what its statements look like."""
        place, answers = fork.keys()[i]
        size = self._sizes.get((place, (*answers, repr(answer))))
        if size is not None:
            return size
        here = (fork.items or [fork.room])[0].addr
        if i in fork.clauses:
            way = fork.clauses.index(i) + (not answer)
            return self._expected(fork.body[way][1], fork.scope, here) if way < len(fork.body) else 0
        if fork.body:  # of a .for, which asks for its list or for the number in a range()
            before, turns = (a if isinstance(a, int) else len(a) for a in (fork.asked[i][2], answer))
            return fork.size() * turns // before if before else turns * self._expected(fork.body, fork.scope, here)
        return fork.size()

    def _expected(self, statements, scope, here, depth=0):
        """About the bytes of Statements that did not run, at an address."""
        start = here
        for s in statements if depth < 9 else ():
            with contextlib.suppress(Exception):
                if s.method == "op":
                    op, form = s.args[0], s.args[1].form if len(s.args) > 1 else ""
                    here += 1 if form in ("", "a") else 2 if op in JUMPS or OPCODES[op][form][1] is None else 3
                elif s.method in UNITS:
                    data = Data(UNITS[s.method])
                    for v in s.args:
                        value = 0
                        with contextlib.suppress(Exception):  # a number, if nothing is known of it
                            value = self._worth(v, scope, here)
                        here += data.count(value)
                elif s.method == "res":
                    here += self._worth(s.args[0], scope, here)
                elif s.method == "_if_block":
                    for clause, body in s.args[0]:
                        chosen = True
                        with contextlib.suppress(Exception):
                            chosen = clause.method == "else" or self._worth(read_condition(clause.text), scope, here)
                        if chosen:
                            here += self._expected(body, scope, here, depth + 1)
                            break
                elif s.method == "_for_block":
                    turns = len(self._worth(read_for(s.args[0])[1], scope, here))
                    here += turns * self._expected(s.args[1], scope, here, depth + 1)
                elif s.method == "_call":
                    macro = self._macro_for(s.args[0], scope)
                    if isinstance(macro, Macro):
                        here += self._expected(macro.body, macro.scope, here, depth + 1)
                    else:
                        place = macro.__code__.co_filename, macro.__code__.co_firstlineno
                        here += self._sizes.get((place, ())) or 0
        return here - start

    def _worth(self, formula, scope, here):
        """The value of an expression in a line that did not run."""
        if isinstance(formula, Known):
            return formula.value
        values = [here if ref[0] == HERE else solid(self._find(ref, scope)[0].value) for ref in formula.refs]
        return formula.function(*values) if formula.function else values[0] + formula.plus

    def _gather(self):
        """Finds what the names mean now that the program has all of them,
        and takes in the .weak and .optional blocks that belong in it."""
        for scope in self._scopes:
            for name in scope.public or ():
                if scope.member(name) is None:
                    self._error(f"symbol '{name}' is not defined in namespace '{scope.name}'",
                                scope.public[name], scope.listed)
        reported = set()
        self._bind(self._unknown, self._open, reported)
        if self._weaks:
            self._take_in(reported)
            self._leave_out()
        for place in self._places:
            line, *others = place.counting() or (None,)
            if line and line.given is not place.given:
                place.take(line)
            for other in others:
                if not line.same(other):
                    self._lost.update(other.given.get("holds", ((),))[0])
                    self._error(f"{place.title} is already defined with other arguments {line.where.seen_from(other.where)}",
                                None, other.where)
        self._check_clashes()

    def _take_in(self, reported):
        """Takes in each .weak block that is not replaced, and each .optional
        one with a name that is used by what is in the program already."""
        for names, name, item in self._waiting:
            if name in names:
                self._gave_way[id(item)] = item, names[name]
            else:
                self._late.append(item.where)
        todo = [([*self._uses], [*self._touched, self._reset])]
        places = {}  # those that have a use, by id

        def take(block):
            block.used = True
            made = block.made
            for other in block.inner:
                if not other.replaced:
                    take(other)
            for name in "_uses", "_open":  # not for a value that is replaced
                made[name] = [use for use in made[name] if id(use.item) not in self._gave_way]
            for name in APART:
                getattr(self, name).extend(made[name])
            self.errors += block.errors
            self._bind(made["_unknown"], made["_open"], reported)
            todo.append((made["_uses"], made["_touched"]))

        def follow(symbol, use=None, i=0):
            """Does what the use of a symbol leads to."""
            member = None
            while isinstance(symbol, Member):
                member, symbol = symbol, symbol.symbol
            if isinstance(symbol, Known):
                symbol = symbol.value
            if isinstance(symbol, Place):
                places[id(symbol)] = symbol
                return
            _, block = self._weak_of.get(id(symbol), (None, None))
            if not block:
                return
            _, other = self._gave_way.get(id(symbol), (None, None))
            open_ = use is not None and use.answer is UNKNOWN
            if other and not open_:
                if use is None or symbol.answer is not UNKNOWN:
                    self._late.append(symbol.where)  # Python had its value; any other it got as a Use of its own
            elif member and other:
                member.symbol = other
            elif other:
                use.symbols[i] = other
            elif block.used:
                pass
            elif not block.replaced:
                take(block)
            elif isinstance(symbol, Constant) and id(symbol) not in block.kept:
                block.kept[id(symbol)] = symbol
                uses, opened = ([u for u in block.made[name] if u.item is symbol] for name in ("_uses", "_open"))
                self._uses += uses
                self._bind((), opened, reported)
                todo.append((uses, ()))
            elif isinstance(symbol, Label) and open_:
                self._missing_part(block, use, i, reported)

        inner = {id(other) for block in self._weaks for other in block.inner}
        for block in self._weaks:
            if not block.optional and not block.replaced and id(block) not in inner:
                take(block)
        count = 0
        while todo or count < len(places):
            while todo:
                uses, touched = todo.pop()
                for symbol in touched:
                    follow(symbol)
                for use in uses:
                    for i, symbol in enumerate(use.found):
                        follow(symbol, use, i)
            count = len(places)
            for place in [*places.values()]:
                if place.lines and not any(line.counts or line.block.replaced for line in place.lines):
                    take(place.lines[0].block)
                for line in place.counting():
                    for name in line.names():
                        follow(self._place_named(name, place.block))
                if place.block:
                    follow(place.block)
        self._places = [p for p in self._places if id(p) in places or p.where is None]

    def _missing_part(self, block, use, i, reported):
        """Reports the use of a label in a .weak block that is replaced."""
        name, pos = use.formula.refs[i][1:]
        use.symbols[i] = MISSING
        if name not in reported:
            reported.add(name)
            own, other = block.replaced
            file, line = block.where.file, block.where.line
            line = f"line {line}" if file == use.where.file else f"{file}:{line}"
            by = f"'{own}'" if other.where else f"-D {own}"
            self._error(f"symbol '{name}' is not defined: its '.weak' on {line} is replaced by {by}",
                        pos, use.where)

    def _leave_out(self):
        """Forgets what is in a block that did not go in, and the constants
        that were replaced."""
        errors, self.errors = self.errors, []  # what these blocks get wrong is no matter
        for block in self._weaks:
            doubtful = [f for f in block.made["_forks"] if f.asked and f.defines()] if not block.used else ()
            if doubtful:
                self._doubtful += doubtful
                self._bind((), block.made["_open"], set())
        self.errors = errors
        out = {i for i, (item, _) in self._gave_way.items() if isinstance(item, Constant)}
        for block in self._weaks:
            if not block.used:
                out.update(id(item) for item in block.items if id(item) not in block.kept)
                for names, name, item in block.names:
                    if names.get(name) is item and id(item) not in block.kept:
                        del names[name]
                        self._left.append((names, name, item))
        for has in (*self._streams, *self._forks) if out else ():
            has.items = [item for item in has.items if id(item) not in out]
        there = {id(place) for place in self._places}
        self._streams = [s for s in self._streams if id(s.segment) in there]
        for name in [name for name, place in self._named.items() if id(place) not in there]:
            del self._named[name]
            self._names.pop(name, None)
        for block in self._places:
            for name in [name for name, place in getattr(block, "places", {}).items() if id(place) not in there]:
                del block.places[name]
                block.inner.names.pop(name, None)

    def _bind(self, unknown, opened, reported):
        """Finds what the names in Uses mean in the end. reported has the
        names that there is an error about."""
        for word, scope, where in unknown:
            if word in self._lost:
                continue
            with contextlib.suppress(AsmError):
                macro = self._macro_for(word, scope)
                if macro is not None:
                    what = "macro" if isinstance(macro, Macro) else "symbol"
                    self._error(f"{what} '{word}' is used before its definition", None, where)
                    continue
            self._error(f"unknown instruction '{word}'", None, where)
        for use in opened:
            for i, ref in enumerate(use.formula.refs):
                old, level = use.found[i], use.levels[i]
                if level is use.scope:
                    continue
                kind, name, pos = ref
                try:
                    symbol = self._find_again(ref, use, old, level)
                except AsmError as e:
                    self._error(e.text, e.pos, use.where)
                    continue
                if use.answer is UNKNOWN:
                    if symbol is not old:
                        use.symbols[i] = use.found[i] = symbol
                    # One report for each name, at its first use, and for each place in the source.
                    keys = {(kind, name, id(use.range if kind == LOCAL else use.scope)), (id(use.where.statement), pos)}
                    if symbol is MISSING and not self._incomplete and not keys & reported:
                        reported |= keys
                        if name.split(".")[0] not in self._lost:
                            self._error(self._not_found(kind, name, use), pos, use.where)
                elif symbol is not old and old is not MISSING:
                    while isinstance(symbol, Member):
                        symbol = symbol.symbol
                    self._error(f"symbol '{name}' is used before its definition {symbol.where.seen_from(use.where)}", pos, use.where)

    def _check_clashes(self):
        """Reports the names in the text of an asm() that the function
        around it has too, and those that a global gave to Python."""
        for scope in self._scopes:
            for name in scope.env.keys() & scope.names.keys():
                if scope.in_string:
                    self._check_clash(name, scope)
                elif not any(name == other for other, _ in self._collided):  # a global in a def made it
                    symbol = scope.names[name]
                    self._collision(name, f"symbol '{name}' is ambiguous: {self._kind(symbol)} and {kind_of(scope.env[name])}",
                                    symbol.where)

    def _find_again(self, ref, use, old, level):
        """What a ref stands for in the end: what it did, unless a nearer
        Scope has the name now."""
        kind, name, _ = ref
        if kind in (LOCAL, BACK, AHEAD):
            return self._find(ref, use.scope, use)[0] or MISSING
        if kind == CALLED and old is not MISSING:
            return old
        base, *members = name.split(".")
        for scope in use.scope.levels():
            if scope is level:
                break
            if base in scope.names:
                return self._member(scope.names[base], base, members, ref, use.scope) or MISSING
        return old

    def _check_clash(self, name, scope):
        """A name of the program that is a variable of Python too: nobody
        can know which one a use of it means."""
        clashes = [
            (use, ref[2]) for use in self._uses for ref, level in zip(use.formula.refs, use.levels)
            if level is scope and ref[1].split(".")[0] == name]
        if not clashes:
            return
        use, pos = clashes[0]
        place = self._seen_from(scope.names[name], use.where)
        self._error(f"symbol '{name}' is ambiguous: {self._kind(scope.names[name])} defined {place} "
                    f"and {kind_of(scope.env[name])}", pos, use.where)
        for use, _ in clashes:  # what they lead to is no news
            use.answer = UNKNOWN
            use.symbols = [MISSING] * len(use.formula.refs)

    def _order(self, symbols):
        """The Constants among the symbols and all that those need, each
        after the ones it needs itself, and the rings of those that need
        each other."""
        out = []
        rings = []
        doing = []  # each needs the one after it
        done = {}  # by id, since a Later is equal to nothing: False for those in doing
        for root in symbols:
            path = [root]
            while path:
                symbol = path[-1]
                if id(symbol) in done:
                    path.pop()
                    if not done[id(symbol)]:
                        done[id(symbol)] = True
                        doing.pop()
                        if isinstance(symbol, Constant):
                            out.append(symbol)
                    continue
                done[id(symbol)] = False
                doing.append(symbol)
                for needed in symbol.symbols:
                    if id(needed) not in done:
                        path.append(needed)
                    elif not done[id(needed)]:
                        start = next(i for i, s in enumerate(doing) if s is needed)
                        rings.append([s for s in doing[start:] if isinstance(s, (Constant, Place))])
        return out, rings

    def _constants(self):
        """The constants that the source left open, in the order to work them
        out."""
        found = [*self._places]
        found += (i for i in self._items() if isinstance(i, Constant) and not i.settled)
        out, rings = self._order(found)
        for ring in rings:
            first = min(ring, key=found.index)
            i = ring.index(first)
            others = [c.name for c in ring[i + 1 :] + ring[:i]]
            through = f" through {', '.join(map(repr, others))}" if others else ""
            if isinstance(first, Place):
                self._error(f"address of {first.title} depends on itself{through}", None, first.where)
            else:
                self._error(f"symbol '{first.name}' depends on itself{through}", first.source.pos, first.where)
            for symbol in ring:
                if isinstance(symbol, Place):
                    symbol.options, symbol.after = {}, None
                else:
                    symbol.source = MISSING
        return out

    def _not_found(self, kind, name, use):
        """Why a name means nothing."""
        if kind in (BACK, AHEAD):
            return f"label ':{('+' if kind == AHEAD else '-') * int(name)}' is not defined"
        if kind == LOCAL:
            name = "@" + name
            for r in use.scope.ranges.values():
                if name in r.names:
                    return f"symbol '{name}' is out of scope: defined on line {r.names[name].where.line}"
            return f"symbol '{name}' is not defined"
        found = use.scope.find(name)[0]
        if kind == CALLED:
            if name in [n for s in use.scope.levels() for n in s.env if callable(s.env[n])]:
                return f"symbol '{name}' is used before its definition"
            if hasattr(builtins, name):
                return f"cannot call '{name}' in an expression"
            if isinstance(found, Macro):
                return NO_CALL.format(name)
            return f"symbol '{name}' is {'not defined' if found is None else 'not callable'}"
        base, *members = name.split(".")
        for member in members:  # the first name of the path that its namespace or overlay has not
            holder = self._symbol(base, use.scope)
            if isinstance(holder, (Scope, Overlay)) and self._symbol(f"{base}.{member}", use.scope) is None:
                return f"{'namespace' if isinstance(holder, Scope) else 'overlay'} '{base}' has no attribute '{member}'"
            base += "." + member
        name = name.split(".")[0]
        if taken(name):
            return f"cannot use {taken(name)} '{name}' as a value"
        if use.scope.find(name)[0] is None and any(name in s.env for s in use.scope.levels()):
            return f"symbol '{name}' is out of scope: defined where the macro is used"
        if re.search(rf"\bfor\b.*\b{name}\b.*\bin\b", use.where.statement.text):
            return f"symbol '{name}' is used in {{ }} before its definition"
        for other in self._scopes:
            if name in other.names:
                place = other.names[name].where.seen_from(use.where)
                block = next((p for p in self._places if isinstance(p, Overlay) and p.inner is other), None)
                inside = f" in {block.title}" if block else f" in namespace '{other.name}'" if other.name else ""
                return f"symbol '{name}' is out of scope: defined {place}{inside}"
        return f"symbol '{name}' is not defined"

    def _layout(self):
        """Sizes the items, again and again until nothing changes. Sizes can
        first go both ways; then instructions only grow, which has an end.
        Returns whether it reached one, with every size right."""
        moving = self._moving = []
        for constant in self._constants():
            constant.work_out()
            if not constant.settled:
                moving.append(constant)
        copies = self._find_copies()
        if copies is None:
            return False
        self._from_copies = {id(constant) for constant in moving if self._copies_in(constant)}
        self._repeats = 8 * len(self._places)
        growing = False
        rounds = 0  # since an instruction last grew
        culprits = []
        others = set()  # the other items that changed, each of which may wait for the next
        for stream in self._streams:
            stream.loose, stream.changed = stream.items, True
        while rounds <= 50 + len(others):
            moved, changed = self._place()
            changed += self._measure(growing)
            if not rounds and not growing:
                for stream in self._streams:
                    stream.loose = [i for i in stream.loose if i.loose]
            if not moved and not changed and growing:
                return True
            culprits = changed or culprits
            rounds += 1
            if not growing and (rounds > 8 or not moved and not changed):
                growing, rounds = True, 0
            elif growing:
                grown = [i for i in changed if isinstance(i, (Op, Jump))]
                if grown:
                    rounds = 0
                others.update(i for i in changed if i not in grown)
        by_end = {id(i): s.segment.root for s in self._streams if s.segment.root.by_end
                  for i in s.items if isinstance(i, Align) or any(s.segment.root in self._homes(v) for v in i.uses())}
        items = [i for i in culprits if not isinstance(i, Place)]
        for item in (items or culprits)[:3]:
            copied = next((p for p in copies.get(id(item), ()) if any(
                isinstance(i, Align) for s in p.values for stream in s.layout for i in stream.items)), None)
            if copied:
                self._error(
                    f"'.align' in {copied.title} never settles: this copy moves it", item.values[0], item.where)
            elif isinstance(item, Place):
                self._error(f"address of {item.title} never settles: it depends on itself", None, item.where)
            elif id(item) in by_end:
                self._error(
                    "size never settles: it depends on its address, and its address on its size, because "
                    f"{by_end[id(item)].title} is placed by its end", 0, item.where)
            else:
                self._error(
                    "layout never settles: this depends on an address that it moves", 0, item.where)
        return False

    def _find_copies(self):
        """The places whose .data each Data in the program has in it, by its
        id. Reports it if some have themselves in them, and returns None."""
        copies = {}
        graph = {stream: {} for stream in self._streams}  # for each, the others in it, with the Data, its value and the Place
        for item, stream in self._all_data():
            found = [(value, place) for value in item.values if not value.settled for place in self._copies_in(value)]
            if found:
                copies[id(item)] = [place for _, place in found]
            for value, place in found:
                self._note_copy(place, (item, stream))
                if stream:
                    graph[stream].update((part, (item, value, place)) for segment in place.values for part in segment.layout)
        try:
            graphlib.TopologicalSorter(graph).prepare()
        except graphlib.CycleError as e:
            inner, outer, *others = e.args[1]  # each is in the next, and the last is the first
            item, value, place = graph[outer][inner]
            through = f" through {', '.join(repr(s.segment.name) for s in [outer, *others][:-1])}" if others else ""
            self._error(f"{place.title} contains its own bytes{through}", value, item.where)
            return None
        return copies

    def _copies_in(self, value):
        """The places whose .data a value is made of. How many bytes those
        are is no part of them."""
        found, seen = [], set()
        todo = [(value, False)]  # with whether it is asked for its .data
        while todo:
            symbol, asked = todo.pop()
            if (id(symbol), asked) in seen or isinstance(symbol, Result) and symbol.function is len:
                continue
            seen.add((id(symbol), asked))
            place = symbol if asked and isinstance(symbol, (Overlay, Segment)) else None
            place = place or (self._copied(symbol) if isinstance(symbol, (Member, Result)) else None)
            if place:
                found.append(place)
            elif isinstance(symbol, Member):
                todo.append((symbol.symbol, asked))
            elif not isinstance(symbol, (Label, Place)):
                function = symbol.formula.function if isinstance(symbol, Use) else None
                asked |= hasattr(function, "data")
                counted = getattr(function, "counted", ())
                todo += ((s, asked) for i, s in enumerate(symbol.symbols) if i not in counted)
        return found

    def _place(self):
        """Gives the segments their places, the items their addresses, one
        after the other, and the constants their values. Returns whether an
        item moved, and the segments that did. A label can be the place of
        the next segment, so while those move it goes on: an instruction
        measured before that could stay long. Those that never rest use up
        self._repeats."""
        moved, changed = self._place_once()
        latest = changed
        while self._repeats and latest:
            self._repeats -= 1
            again, latest = self._place_once()
            moved |= again
            changed = changed + latest
        return moved, changed + self._turned

    def _place_once(self):
        self._clock = {}
        self._forget_bytes()
        self._turned = []  # the constants made of bytes that are others now, for which there is another round
        for place in self._sizing:
            place.measure()
        changed = []
        moved = False
        for _ in range(len(self._places) + 1):  # each can wait for another
            still = True
            for place in self._places:
                try:
                    start = place.leads_to()
                except Exception:
                    start = place.start  # _check_place() reports it
                if start != place.start:
                    place.start = start
                    changed.append(place)
                    still = False
                if place is place.root:
                    moved |= self._place_items(place)
            if still:
                break
        for constant in self._moving:
            before = constant.result
            constant.work_out()
            if id(constant) in self._from_copies and not self._alike_bytes(before, constant.result):
                self._turned.append(constant)
        return moved, changed

    @staticmethod
    def _alike_bytes(before, now):
        """Whether two results of a constant are the same. A Copy is always as
        its place is."""
        if MISSING in (before, now):
            return before is now
        with contextlib.suppress(Exception):
            return isinstance(now.value, Copy) or bool(before.value == now.value)
        return True

    @staticmethod
    def _place_items(place):
        """The same for the items in one place."""
        moved = False
        addr = place.start
        for stream in place.layout:
            if stream.start == addr and not stream.changed:
                addr += stream.size
                continue
            stream.start, stream.changed = addr, False
            for item in stream.items:
                if item.addr != addr:
                    item.addr = addr
                    moved = True
                addr += item.size
        return moved

    def _measure(self, growing):
        """Sizes the items with these addresses. Returns those that
        changed."""
        resized = []
        for stream in self._streams:
            moved = 0  # by the new sizes before it, which is all that one .align after another waits for
            for item in stream.loose:
                try:
                    if type(item) is Align:
                        item.addr += moved
                    size = item.measure(growing)
                except Exception:
                    continue  # encode() reports it, if it lasts
                if size != item.size:
                    moved += size - item.size
                    item.size = size
                    resized.append(item)
                    stream.changed = True
        return resized

    def _fits(self):
        """Whether everything lies below $10000. If not, only that is worth
        a message: each name up there would give one more."""
        return all([self._check_place(place) for place in self._places])

    def _stays(self):
        """Whether no place depends on itself through its own labels. Such a
        one fits at any address, so after everything has moved it alone does
        not go back."""
        found = []
        for place in self._places:
            value = place.options.get("at", place.options.get("end"))
            labels = [s for s in self._addresses(value) if not isinstance(s, Place)]
            if labels:
                found.append((place, value, labels, place.start, place.title))
        if not found:
            return True
        self._stand = None
        for place in self._places:
            place.start += 0x100
            if place is place.root:
                self._place_items(place)
        for constant in self._moving:
            constant.work_out()
        self._repeats = 8 * len(self._places)
        self._place()
        self._stand = object()
        # Others can follow the one whose own label it is, which goes first.
        lost = sorted((
            (place not in label.stream.segment.around(), i, label) for i, (place, _, labels, start, _) in enumerate(found)
            if place.start != start for label in labels), key=lambda x: x[:2])
        for _, i, label in lost[:1]:
            place, value, *_, name = found[i]
            through = f" through '{label.name}'" if isinstance(label, Label) else ""
            self._error(f"address of {name} depends on itself{through}", value, place.where)
        return not lost

    def _check_place(self, place):
        """Whether a place lies in memory. Reports that, and what goes past
        a limit that it was given."""
        if not place.placed:
            return True
        for value in place.options.values():
            try:
                number(value.value, value)
            except Broken:
                return True
            except AsmError as e:
                self._error(e.text, e.pos, e.where or place.where)
                return False
            except Exception as e:
                self._error(trouble(e), value, place.where)
                return False
        start, end, needs, holder = place.start, place.end, place.needs, place.holder
        if isinstance(place, Rest):
            room = max(end - start for start, end in place.rooms())
            if needs > room:
                what = "segments without an address are" if len(place.parts) > 1 else (
                    f"{place.parts[0].title} is" if place.extended else "program is")
                self._error(f"{what} too large by {bytes_of(needs - room)}{place.contents()}: {bytes_of(needs)}, limit {room}",
                            None, place.where)
            return end <= 0x10000
        low, high, most = place.option("min"), place.limit(), place.fixed()
        sized = "size" if "size" in place.options else "end"  # the word that gives most
        top = 0x10000 if place.xram or start >= 0xFF00 else 0xFF00  # where the registers begin
        if place.alone and not place.free:
            low = low or 0
            high = top if high is None else min(high, top)
        if most is not None and most < 0:
            self._error(f"negative size {brief(most)}", place.position(sized), place.where)
            return False
        if place.option("align", 1) < 1:
            self._error(f"alignment must be in range(1, 65537), not {brief(place.option('align'))}", place.position("align"), place.where)
            return False
        own = [word for word in ("at", "after", "end", "align") if word in place.given]
        room = holder.size if type(holder) is Region else None
        outside = not isinstance(place, Segment) and own and room is not None and not holder.start <= start <= end <= holder.start + room
        if isinstance(place, Segment) and not isinstance(holder, Rest) and (place.xram or start >= 0xFFFA) and start < 0x10000 < end:
            items = (i for s in place.layout for i in s.items)
            item = next((i for i in items if i.addr + i.size > 0x10000), place)
            self._error(f"{place.title} is too large by {bytes_of(end - 0x10000)}: ends at ${end - 1:04X}, limit $FFFF",
                        None, item.where)
            return False
        text = None
        over = 0
        if most is not None and needs > most:
            word, over = sized, needs - most
            text = f"{bytes_of(needs)}, limit {most}"
        elif "at" in place.options and (start < 0 or start > 0xFFFF and end > 0x10000):
            self._error(f"address must be in range(0, 65536), not {brief(start)}",
                        place.position("min" if start < 0 else "max"), place.where)
            return False
        elif "end" in place.options and holder and not place.alone and holder.size >= needs and not holder.start <= start <= end <= holder.end or (
                outside and room >= needs):
            word = "end" if "end" in place.options else own[0]
            text = f"is not inside {holder.title}, ${holder.start:04X} to ${holder.start + (room or holder.size) - 1:04X}"
        elif low is not None and start < low:
            word, over = "min", low - start if place.by_end else 0
            text = f"starts at {f'${start:04X}' if start >= 0 else start}, limit ${low:04X}"
        elif high is not None and end > high:
            word, over = "max", 0 if "end" in place.options else end - high
            text = f"ends at ${end - 1:04X}, limit ${high - 1:04X}"
            if "max" in place.options and place.option("max") <= start:
                over = 0
                text = f"starts at ${start:04X}, and 'max=' is ${high:04X}"
        if text:
            if over:
                text = f"is too large by {bytes_of(over)}{place.contents()}: {text}"
            self._error(f"{place.title} {text}", place.position(word), place.where)
        return 0 <= start and end <= 0x10000

    def _forget_bytes(self):
        """What follows makes bytes for other addresses."""
        for stream in self._made_streams:
            stream.data = None
        self._made_streams = []

    def _bytes_of(self, stream):
        """The bytes of a Stream as it is laid out now. What has a mistake is
        zeros, since _encode() reports that, and another run may have none."""
        if stream.data is None:
            out = bytearray()
            stream.mistakes = []
            stream.busy = True
            last = None
            for item in stream.items:
                if not item.size:
                    continue
                data, mistake = b"", None
                why = self._misplaced(item, stream.segment)
                try:
                    if why:
                        raise AsmError(why) if why != last else Broken  # once for lines that follow each other
                    data = self._encode_item(item, stream)
                except Exception as e:
                    mistake = e
                last = why
                if len(data) != item.size:
                    stream.mistakes.append((item, mistake))
                    data = bytes(item.size)
                out += data
            stream.busy = False
            stream.data = bytes(out)
            self._made_streams.append(stream)
        return stream.data

    def _encode_item(self, item, stream):
        """The bytes of an Item."""
        if isinstance(item, Align):
            item.loaded = not stream.segment.is_res
        around, self._keeper = self._keeper, (item, stream) if isinstance(item, Data) else None
        try:
            return item.encode()
        finally:
            self._keeper = around

    @staticmethod
    def _note_copy(place, keeper):
        """Notes who has the bytes of a place."""
        if keeper and all(keeper[0] is not item for item, _ in place.users):
            place.users.append(keeper)

    def _encode(self):
        """Makes the pieces: the runs of bytes that are loaded."""
        sound = all([self._encode_stream(stream) for stream in self._streams])
        assert sound or self.errors, "bytes are missing and no mistake was reported"
        loaded = []  # (address, bytes) for the ROM
        for place in self._places:
            at = None  # where the last piece ends
            for stream in place.layout if place is place.root else ():
                if stream.segment.loaded and stream.data:
                    if stream.start != at:
                        loaded.append((stream.start + 0x10000 * stream.xram, bytearray()))
                    loaded[-1][1].extend(stream.data)
                    at = stream.start + len(stream.data)
        self.pieces = [(addr, bytes(data)) for addr, data in loaded]
        for addr, data in self.pieces:
            if 0xFF00 <= addr < 0xFFFA:  # _check_place() has those that begin before
                self._error(f"cannot load at ${addr:04X}: the registers are at $FF00 to $FFF9",
                            None, self._loaded_from(addr)[0].where)
        self._files = self._encode_assets()
        self._check_walls()
        self._check_loaded()
        if not self.errors:
            self._check_used()
            self._check_overlap()
        if self.errors:
            self.pieces = None

    def _check_used(self):
        """Reports the bytes that the program loads and that are in nothing:
        an overlay with no others, or a segment."""
        for place in self._places:
            if isinstance(place, Overlay):
                parts = [s for s in place.values if s.data]
            elif isinstance(place, Segment) and not place.within and place.data:
                parts = [place]
            else:
                continue
            lost = [part for part in parts if not part.loaded and not any(p.users for p in part.keepers())]
            if lost:
                place = place if lost == parts else lost[0]
                self._error(f"{place.title} has bytes that are kept nowhere", None, place.where)

    def _check_loaded(self):
        """Reports a loaded= that cannot tell whether its overlay is there."""
        for overlay in self._places:
            if "loaded" not in overlay.options or overlay.name in self._lost:
                continue
            name, pos = overlay.given["loaded"][0][0], overlay.position("loaded")
            with self._reported(overlay):
                value = overlay.options["loaded"]
                for label in self._addresses(value):
                    if isinstance(label, Label) and overlay in label.stream.segment.around():
                        raise AsmError(f"symbol '{name}' is inside {overlay.title}", pos)
                at = address(value.value, pos)
                parts = [*overlay.segments()] if overlay.free else [overlay]
                # Its bytes go over that one.
                if overlay.xram == self._in_xram(value) and any(part.start <= at < part.end for part in parts):
                    raise AsmError(f"symbol '{name}' is inside {overlay.title}", pos)
                value = overlay.option("is", 0)
                if not 0 <= value <= 0xFF:
                    raise AsmError(f"byte must be in range(0, 256), not {brief(value)}", overlay.options["is"])

    def _in_xram(self, value):
        """Whether the address that a value has is one of XRAM."""
        return any(s.xram if isinstance(s, Place) else s.stream.xram for s in self._addresses(value))

    def _loaded_from(self, addr):
        """The Item that is loaded at an address, which is $10000 up in
        XRAM, and its Segment."""
        for stream in self._streams:
            if stream.segment.loaded:
                at = addr - 0x10000 * stream.xram
                for item in stream.items:
                    if item.addr <= at < item.addr + item.size:
                        return item, stream.segment

    def _check_start(self, value):
        """An AsmError if the program cannot begin at the address that a
        value has."""
        for symbol in self._addresses(value):
            place = symbol if isinstance(symbol, Place) else symbol.stream.segment
            loaded = place.loaded if isinstance(place, Segment) else any(s.loaded and s.data for s in place.segments())
            waits = None if loaded else next((p for p in place.around() if isinstance(p, Overlay) and not p.at_start), None)
            if waits or place.turns and not all(part.at_start for part in place.parts if isinstance(part, Overlay)):
                place, why = waits or place, "is not loaded at the start"
            elif place.xram:
                why = "is not in RAM"
            elif isinstance(place, Segment) and place.is_res:
                why = "is res"
            elif not loaded:
                why = "is not loaded at the start"
            else:
                continue
            raise AsmError(f"program starts in {place.title}, which {why}")

    def _encode_assets(self):
        """The bytes of each asset by its name."""
        files = {}
        first = {}  # by the name in small letters, since the RIA takes HELP for help
        for asset in self._assets:
            with self._reported(asset):
                name = asset.file_name()
                before = first.setdefault(name.lower(), asset)
                if before is not asset:
                    raise AsmError(f"asset '{name}' is already defined {before.where.seen_from(asset.where)}", asset.name)
                self._keeper = asset, None
                files[name] = asset.encode()
        self._keeper = None
        assert len(files) == len(self._assets) or self.errors, "an asset is missing and no mistake was reported"
        return files

    @contextlib.contextmanager
    def _reported(self, item):
        """Around the work for an item, of which a mistake is reported."""
        try:
            yield
        except Broken:
            pass
        except AsmError as e:
            self._error(e.text, e.pos, e.where or item.where)
        except RecursionError:
            self._error("maximum recursion depth exceeded", 0, item.where)
        except Exception as e:
            self._error(trouble(e), 0, item.where)

    def _encode_stream(self, stream):
        """Gives a Stream its bytes. Returns whether every item has them."""
        self._bytes_of(stream)
        mistakes = [*stream.mistakes]
        for item in stream.items:
            if not item.size:  # an .assert, or a constant
                try:
                    self._encode_item(item, stream)
                except Exception as e:
                    mistakes.append((item, e))
        for item, mistake in mistakes:
            with self._reported(item):
                if mistake:
                    raise mistake
        if stream.segment.is_res:
            stream.data = b""
        return not mistakes

    @staticmethod
    def _misplaced(item, segment):
        """Why an Item cannot be in a segment, or None."""
        if isinstance(item, Instruction):
            if segment.xram:
                return f"instruction in {segment.title}, which is in extended RAM"
            if segment.is_res:
                return f"instruction in res {segment.title}"
        elif not item.size or isinstance(item, Align):
            return None
        elif segment.is_res and isinstance(item, Data):
            return f"value in res {segment.title}"
        elif isinstance(item, Space) and not segment.is_res and segment.placed:
            return f"'.res' in {segment.init} {segment.title}"

    def _check_overlap(self):
        """Reports what lies where something else is. What lies where its
        own line says can share memory only with what is in another free
        overlay, since those take turns; and in a region, overlays that do
        not begin or end together cannot share any, nor can an overlay or a
        region in it with anything else. Bytes that the ROM loads never can
        with others that it loads."""
        index = {id(place): i for i, place in enumerate(self._places)}

        def together(a, b):
            """Whether two that lie where they say are in memory at one time."""
            a, b = a.holder, b.holder
            return not a or not b or a in b.around() or b in a.around()

        def report(last, place, whole=False, rom=False):
            """rom is whether they would take turns, but for both being
            loaded by the ROM."""
            # Blame the one that comes later in the source.
            first, second = sorted((last, place), key=lambda p: index[id(p)])
            at = max(place.start, last.start)
            by = min(place.end, last.end) - at
            if first.after and first.after is not second and second in first.after.around():
                first, second = second, first
            names = [first.title, second.title]
            if first.kind == second.kind and not whole:
                names[0] = f"'{first.path or first.name}'"
            why = ": both are loaded at the start" * rom
            self._error(f"{names[1]} overlaps {names[0]} by {bytes_of(by)} at ${at:04X}{why}", None, second.where)

        lasting = []  # those that reach past the start of the next
        for place in sorted((p for p in self._places if p.size and p.alone and not p.free), key=lambda p: (p.xram, p.start)):
            lasting = [p for p in lasting if p.xram == place.xram and p.end > place.start]
            other = next((p for p in lasting if together(p, place)), None)
            if other:
                report(other, place)
            lasting.append(place)
        for region in self._places:
            if type(region) is not Region or not region.turns:
                continue
            parts = sorted((p for p in region.parts if p.size), key=lambda p: p.start)
            for i, place in enumerate(parts):
                for other in parts[:i]:
                    turns = isinstance(place, Overlay) and isinstance(other, Overlay) and place.shares_with(other)
                    if other.end > place.start and not turns and not (isinstance(place, Segment) and isinstance(other, Segment)):
                        report(other, place, True)
                        break
        clean = not self.errors
        last = None  # of those that the ROM loads, the one that reaches furthest
        for place in sorted((p for p in self._places if isinstance(p, Segment) and p.loaded and p.data), key=lambda p: (p.xram, p.start)):
            if last and last.xram == place.xram and last.end > place.start and clean:
                report(last, place, rom=True)
            last = place if not last or (place.xram, place.end) > (last.xram, last.end) else last

    # -- What a segment keeps private

    def _check_walls(self):
        """Reports each use, outside of a segment, of the address of a label
        that its public= leaves out, and each instruction with the address of a
        label or a place in extended RAM. A wall is the Place and the ids of
        what is public, or two times None for extended RAM."""
        homes = {id(item): [(None, None)] for stream in self._streams if stream.xram for item in stream.items}
        homes.update((id(place), [(None, None)]) for place in self._places if place.xram)
        for place in self._named_places():
            if place.public is not None:
                wall = place, frozenset(place.public)
                for item in (i for segment in place.values for stream in segment.layout for i in stream.items):
                    homes.setdefault(id(item), []).append(wall)
        # The items, and what has no place in a segment: only an .assert can use anything.
        users = itertools.chain(
            ((i.uses(), i, stream) for stream in self._streams for i in stream.items),
            ((p.options.values(), p, p.stream) for p in self._places),
            ((a.values, a, None) for a in self._assets))
        for (place, public), value, item, reached in self._moved_uses(homes, users) if homes else ():
            name, label = self._private_name(value, (place, public), reached)
            if public is None:
                if isinstance(item, Overlay) and value is item.options.get("loaded"):
                    continue  # the byte that tells whether it is there may be in XRAM
                found = self._message("error", f"'{name}' is in XRAM", value, item.where)
                # That a branch cannot reach it, say, is no news.
                self.errors = [e for e in self.errors if e[:3] != found[:3]] + [found]
                continue
            other = getattr(label, "name", None)
            text = f"symbol '{name}' is private to '{place.name}'"
            if other not in (None, name.split(".")[-1]):
                text += f": it comes from '{other}'"
            if isinstance(label, Label) and label.where.file != place.where.file:
                text += f": '{label.where.file}' is included there"
            self._error(text, value, item.where)

    def _moved_uses(self, homes, users):
        """The uses of the address of a label, by users outside of its place:
        the wall, the value, its Item and what _reaches() found. homes has
        the walls by the id of the label. Not every formula with such a label
        uses its address: the distance of two is only a size. So the labels
        are moved to see whether the value moves too."""
        reached = {}
        found = collections.defaultdict(list)
        for values, item, stream in users:
            for value in values:
                if all(s.settled or type(s) is Label and id(s) not in homes for s in value.symbols):
                    continue  # as nearly all of them
                for wall in self._reaches(value, homes, reached):
                    place, public = wall
                    if public is None:
                        if (item.xram if isinstance(item, Place) else
                                not isinstance(item, Instruction) or isinstance(item, Op) and item.form == "#"):
                            continue
                    elif stream and place in stream.segment.around():
                        continue
                    found[wall].append((value, item))
        for (place, public), uses in found.items():
            before = [self._tried(value) for value, _ in uses]
            all_moved = self._with_moved(place, frozenset(), uses)
            private_moved = self._with_moved(place, public, uses) if public else all_moved
            for (value, item), *values in zip(uses, before, all_moved, private_moved):
                if values[0] not in values[1:]:
                    yield (place, public), value, item, reached

    @staticmethod
    def _tried(value):
        try:
            return value.value
        except Exception:
            return None

    def _with_moved(self, place, stay, uses):
        """The values with the labels of a place moved, but not those whose
        id is in stay. $1111 changes both bytes, and each half of them. With
        none in stay the place itself moves."""
        streams = [s for s in self._streams if (place in s.segment.around() if place else s.xram)]
        places = {id(p): p for s in streams for p in s.segment.around()} if not stay else {}

        def move(by):
            self._clock = {}
            for stream in streams:
                for item in stream.items:
                    if id(item) not in stay:
                        item.addr += by
            for p in places.values():
                p.start += by
            self._stand = object()
            for constant in self._moving:
                if id(constant) not in stay:
                    constant.work_out()

        move(0x1111)
        values = [self._tried(value) for value, _ in uses]
        move(-0x1111)
        return values

    @staticmethod
    def _needed(symbol):
        """What a value is made of, without what is in an unsafe(). A place
        is no way to a label: its own line has the mistake. A size() is no
        address."""
        if isinstance(symbol, (Place, Length)):
            return ()
        if isinstance(symbol, Constant):
            symbol = symbol.source
        if isinstance(symbol, Use) and symbol.answer is UNKNOWN:
            return [s for ref, s in zip(symbol.formula.refs, symbol.symbols) if ref[0] != UNSAFE]
        return symbol.symbols

    def _reaches(self, value, homes, reached):
        """The walls with a private label that the value is made of."""
        todo = [value]
        while todo:
            symbol = todo[-1]
            if id(symbol) in reached:
                todo.pop()
                continue
            needed = self._needed(symbol)
            waits = [s for s in needed if id(s) not in reached]
            if waits:
                todo += waits
                continue
            todo.pop()
            found = {wall for s in needed for wall in reached[id(s)]}
            if isinstance(symbol, (Here, Label, Place)):
                found.update(homes.get(id(symbol.item if isinstance(symbol, Here) else symbol), ()))
            reached[id(symbol)] = {wall for wall in found if id(symbol) not in (wall[1] or ())}
        return reached[id(value)]

    def _private_name(self, value, wall, reached):
        """The name in a value that leads to a private label or a place, and
        that."""
        names = []
        symbol = value
        while not isinstance(symbol, (Here, Label, Place)):
            needed = self._needed(symbol)
            i = next(i for i, s in enumerate(needed) if wall in reached[id(s)])
            if isinstance(symbol, Use) and symbol.answer is UNKNOWN and not isinstance(needed[i], Use):
                names.append([ref[1] for ref in symbol.formula.refs if ref[0] != UNSAFE][i])
            symbol = needed[i]
        return names[0], symbol

    # -- Results

    def value(self, name):
        """The value of a name in the finished program, or a def of its source."""
        self.build()
        return unmade(self._symbol(name, self._outermost).value)

    def bytes(self, name):
        """The bytes of a segment or an overlay: its .data."""
        self.build()
        place = self._symbol(name, self._outermost)
        if not isinstance(place, Place):
            raise KeyError(name)
        return unmade(place._member("data"))

    def assets(self):
        """The assets, in the order of the source: the bytes by the name."""
        self.build()
        return dict(self._files)

    def rom(self, *others):
        """The program as a ROM. It starts at the name reset, if there is
        one, or where its own bytes at $FFFC say. What other Programs load,
        and their assets, go in too."""
        for other in others:
            if not isinstance(other, Program):
                raise TypeError(f"expected a Program, not {described(other)}")
        rom = ROM()
        self._join(rom)
        vector = [a for a in (0xFFFC, 0xFFFD) if a in rom.data]
        if self._reset and vector:
            where = self._loaded_from(vector[0])[0].where
            self._error(f"reset vector is already given by symbol 'reset' {self._seen_from(self._reset, where)}", None, where)
            self._check()
        elif self._reset:
            rom.add_reset_vector(self._entry())
        elif not vector:
            pass
        elif len(vector) == 2:
            item = self._loaded_from(0xFFFC)[0]
            at = item.addr if isinstance(item, Data) else 0x10000
            for value in item.values if at <= 0xFFFC else ():
                after = at + item.count(value.value)
                if at <= 0xFFFC < after:
                    with self._reported(item):
                        self._check_start(value)
                at = after
            self._check()
        else:
            self._error("reset vector must be 2 bytes, not 1", None,
                        self._loaded_from(vector[0])[0].where)
            self._check()
        for other in others:
            other._join(rom)
        return rom

    def _join(self, rom):
        """Adds this program to a ROM, which can have others in it. If those
        are in the way it is no mistake of its own, so that is raised and
        not kept."""
        self.build()
        problems = []
        taken = [a for addr, data in self.pieces for a in range(addr, addr + len(data)) if a in rom.data]
        if taken:
            item, segment = self._loaded_from(taken[0])
            place = f"${taken[0] & 0xFFFF:04X}{' in XRAM' if taken[0] > 0xFFFF else ''}"
            text = f"{segment.title} overlaps another program in the ROM at {place}"
            problems.append(self._message("error", text, None, item.where))
        names = {name.lower() for name, _ in rom.assets}
        for asset, name in zip(self._assets, self._files):
            if name.lower() in names:
                text = f"asset '{name}' is already defined in another program in the ROM"
                problems.append(self._message("error", text, asset.name, asset.where))
        if problems:
            raise BuildError(problems)
        for addr, data in self.pieces:
            rom.add_binary_data(data, addr)
        for name, data in self._files.items():
            rom.add_asset(name, data)

    def _top(self):
        """The first line, for a mistake of the whole program."""
        return next((Where(Statement("", (), f, 1)) for f in self._sources), None)

    def _entry(self):
        """The address where the program begins."""
        start = self._reset
        pos = start.source.pos if isinstance(start, Constant) and start.where else None
        try:
            addr = address(start.value, pos)
            try:
                self._check_start(start)
                if isinstance(start, Label) and not self._loaded_from(addr):
                    raise AsmError("nothing is loaded at 'reset'")
                return addr
            except AsmError as e:
                self._error(e.text, pos, start.where)
        except AsmError as e:
            self._error(f"invalid 'reset': {e.text}", pos, start.where or self._top())
        self._check()

    def write(self, path, *others, starts=False):
        """Writes the ROM, with other Programs in it, and beside it the
        ELF file of this one, with its names and lines. The warnings go to
        stderr. With starts, the ROM is one to start by itself, and it is
        worth a warning if it has no reset vector."""
        rom = self.rom(*others)
        if starts and 0xFFFC not in rom.data:
            self._warn("ROM cannot start: symbol 'reset' is not defined", None, self._top())
        for program in (self, *others):
            for line in report(program._in_order(program.warnings)):
                print(line, file=sys.stderr)
        elf = self.elf()
        rom.write(path)
        base = os.path.splitext(path)[0]
        with open(base + ".elf", "wb") as f:
            f.write(elf)

    def elf(self):
        """The program as an ELF file for a debugger: the bytes of each
        segment, the names, and the source line of each instruction. What is
        in an overlay has a unit of its own, as its addresses are not alone."""
        self.build()
        return ElfWriter(self).elf.to_bytes()

    def memory(self):
        """What is where in memory, and the assets, as a text. After bytes
        comes left: by how much a segment can grow until a limit that it was
        given, and how many bytes of a region hold nothing. What is in a
        region or an overlay follows it, further in. Extended RAM follows RAM
        in the same form."""
        self.build()
        rows = []

        def add(start, end, name, left=None):
            last = f"-${end - 1:04X}" if start < end else ""
            rows.append(f"${start:04X}{last:6}{end - start:8}{'' if left is None else left:>8}  {name}")

        def add_gap(start, end, xram):
            # The page of the stack is not free.
            for low, high, name in ((0, 0x10000, "(free)"),) if xram else (
                    (0, 0x100, "(free)"), (0x100, 0x200, "(the stack)"), (0x200, 0xFF00, "(free)")):
                if max(start, low) < min(end, high):
                    add(max(start, low), min(end, high), name)

        def add_place(place, before="", block=None):
            """A place and what is in it. block is the Overlay whose block
            the place above it is or is in: a place of another block has
            its whole name."""
            notes = [place.init if isinstance(place, Segment) else place.what]
            if isinstance(place, Overlay):
                notes.append(f"data {sum(s.data for s in place.values)} + res {place.res}")
                if "loaded" in place.options:
                    value = place.option("is")
                    notes.append(f"there while {place.given['loaded'][0][0]}{'' if value is None else f' = {value}'}")
                if place.init:
                    notes.append(f"init={place.init}")
            also = "also " * (isinstance(place, Segment) and place.loaded)
            for item, stream in (user for user in place.users if isinstance(user[0], Data)):
                where = f'the asset "{item.name.value}"' if not stream else stream.segment.name
                notes.append(f"{also}in {where}")
            name = place.name if place.block is block or not place.given_name else place.path
            add(place.start, place.end, before + ", ".join([name, *notes]),
                place.unused() if isinstance(place, Region) else place.left())
            parts = [part for part in place.parts if part.size or isinstance(part, Region) and place.free]
            if place.free or place.turns:  # as they lie in memory, and not as the source has them
                parts.sort(key=lambda part: part.start)
            for part in parts:
                add_place(part, before + "  ", place if isinstance(place, Overlay) else place.block)

        for xram, title in (False, "RAM"), (True, "XRAM"):
            spans = [part for p in self._places if p.xram == xram and (not p.holder or p.holder.xram != xram) and (
                         p.size or isinstance(p, Region))
                     for part in (p.parts if isinstance(p, Rest) else [p]) if part.size or isinstance(part, Region)]
            if xram and not spans:
                continue
            rows += [""] * bool(rows) + [f"{title:<11}   bytes    left"]
            last = 0
            for place in sorted(spans, key=lambda p: p.start):
                add_gap(last, place.start, xram)
                add_place(place)
                last = max(last, place.end)
            add_gap(last, 0x10000, xram)
        if self._files:
            rows += ["", "Assets        bytes"] + [f"{len(data):19}          {name}" for name, data in self._files.items()]
        return "\n".join(rows) + "\n"

    def listing(self, file):
        """The source of a file with the address, the bytes and the cycles
        of each line. The lines of a loop come again for each turn, but
        those that are only data on one line stay together. The lines of an
        included file follow its .include, if it put something in the
        program."""
        self.build()
        return "\n".join(self._listed(file, [(i, [*i.where.chain()][::-1]) for i in self._items()])).rstrip("\n") + "\n"

    def _listed(self, file, items):
        """The lines for a file. items has each Item with the Wheres that
        led to it, from the outermost on."""
        found = []
        for item, path in items:
            # What a macro makes belongs to the line that uses it.
            i = next((i for i, w in enumerate(path) if w.file == file), None)
            if i is not None and not isinstance(item, (Constant, Check, Room, Mark)):
                found.append((path[i], item, path[i + 1 :]))
        found.sort(key=lambda f: f[0].order)
        turns = []  # for each time that a line ran: its number, its Statements, whether it is only data, its Items
        where = None
        for w, item, path in found:
            if w is not where:
                where = w
                if not turns or turns[-1][0] != w.line or w.statement in turns[-1][1]:
                    turns.append([w.line, [], True, []])
                turns[-1][1].append(w.statement)
            included = w.statement.method == "include"
            turns[-1][2] &= not included and not isinstance(item, Instruction)
            turns[-1][3].append((item, path) if included else item)
        merged = []
        for turn in turns:
            last = merged[-1] if merged else (0, (), False, [])
            if turn[0] == last[0] and turn[2] and last[2]:
                last[3].extend(turn[3])
            else:
                merged.append(turn)
        out = []
        text = self._sources.get(file) or "".join(linecache.getlines(file))
        lines = text.rstrip("\n").split("\n")
        done = 0  # how many of them are there
        for n, statements, _, made in merged:
            for source in lines[done : n - 1]:
                out.append(f"{'':<30}{source}".rstrip())
            done = max(done, n)
            included = statements[0].method == "include"
            shown = [""] if included else self._shown(made)
            out.append(f"{shown[0]:<30}{lines[n - 1]}".rstrip())
            out += [s.rstrip() for s in shown[1:]]
            if included:
                out += self._listed(made[0][1][0].file, made)
        return out + [f"{'':<30}{source}".rstrip() for source in lines[done:]]

    @staticmethod
    def _shown(items):
        """The address, bytes and cycles of the Items of one line, in rows."""
        runs = []  # the bytes that lie together
        for item in items:
            if not runs or item.addr != runs[-1][0] + len(runs[-1][1]):
                runs.append((item.addr, bytearray()))
            if not isinstance(item, Space) or item.loaded:
                runs[-1][1].extend(item.encode())
        runs = [run for run in runs if run[1]] or runs  # a label says nothing more
        times = [i.cycles for i in items if isinstance(i, Instruction)]
        width = 4 if times else 8  # leaves room for the cycles
        rows = [
            f"{addr + i:04X}  {data[i : i + width].hex(' ').upper()}"
            for addr, data in runs for i in range(0, len(data) or 1, width)]
        if times:
            rows[0] = f"{rows[0]:<19}{Cycles(*map(sum, zip(*times)))}"
        elif len(rows) > 2 and all(isinstance(i, (Space, Label)) for i in items):
            rows[1:] = ["      ..."]
        return rows


def _typed(type):
    """The statement for a type, as .int16."""

    def method(self, *args):
        """Numbers of the type, low byte first, and lists of them."""
        self._data(Numbers(type), args)

    method.__name__ = method.__qualname__ = str(type)
    return directive(f".{type}")(statement(method))


for name, integer in INTEGERS.items():
    setattr(Program, name, _typed(integer))
del name, integer


# ---- The ELF file


class ElfWriter:
    """Puts a finished Program in an Elf."""

    def __init__(self, program):
        self.program = program
        self.elf = Elf(entry=self.entry())
        self.dwarf = Dwarf()
        self.folder = os.getcwd()  # the one that the units name their files from
        self.units = {}  # by the Overlay, or None
        self.strings = Strings()
        self.symbols = []
        self.declared = []  # a unit, a Die of it and the Item or the Place that it describes
        self.homes = {}  # the index of the section of each Segment
        self.segments = [p for p in program._places if isinstance(p, Segment) and p.size]
        for segment in self.segments:
            self.homes[segment] = self.elf.add(segment.path or segment.name, **self.section(segment))
        self.xram = self.xram_home()
        self.empty = {}  # the index of a section with nothing, of each Overlay that has no Segment of its own
        self.names = {}  # of each Label, by its id
        self.add_names(program._names, "")
        self.walk = StackWalk(self)
        self.routines = self.called()
        for segment in program._places:
            if isinstance(segment, Segment):
                self.add_labels(segment)
        for segment in self.segments:
            if not segment.xram:
                self.add_lines(segment)
        self.add_declarations()
        frames = self.walk.add_frames()
        self.dwarf.add_to(self.elf)
        rows = []
        for segment, home in self.homes.items():
            overlay = self.overlay(segment)
            places = [0xFFFFFFFF] * 2
            if overlay in self.units and overlay:
                places = self.units[overlay].at, frames.get(overlay, 0xFFFFFFFF)
            region = self.region(segment)
            names = overlay and overlay.path, region and region.path
            rows.append((home, int(segment.xram), names, places))
        if self.xram is not None and self.xram not in self.homes.values():
            rows.append((self.xram, 1, (None, None), [0xFFFFFFFF] * 2))
        for overlay, home in self.empty.items():
            region = self.region(overlay)
            rows.append((home, int(overlay.xram), (overlay.path, region and region.path), [0xFFFFFFFF] * 2))
        self.add_overlays()
        self.elf.add_memory(rows, self.strings)
        self.elf.add_symbols(self.symbols, self.strings)

    def xram_home(self):
        """The index of the section that the names of a Region of XRAM, and
        of a Segment there with no bytes, are in, which tells that they are
        addresses there: the first of XRAM that is in no Overlay, or an empty
        one when the program has none. None without such a name."""
        if not any(isinstance(p, (Region, Segment)) and p.given_name and p.xram for p in self.program._places):
            return None
        for segment in self.segments:
            if segment.xram and not self.overlay(segment):
                return self.homes[segment]
        return self.elf.add(".xram", data=None, size=0, kind=Elf.NOBITS, flags=Elf.WRITE, addr=0)

    def overlay_home(self, overlay):
        """The index of the section that the names of an Overlay are in,
        which tells that they are there with it: one of its own, and not of
        an Overlay in it, or else an empty one."""
        found = [segment for segment in overlay.values if segment in self.homes]
        if found:  # the one where its address is
            return self.homes[min(found, key=lambda s: (not s.data, s.xram != overlay.xram))]
        if overlay not in self.empty:
            flags = Elf.WRITE | (0 if overlay.xram else Elf.ALLOC)
            self.empty[overlay] = self.elf.add(overlay.path, data=None, size=0, kind=Elf.NOBITS, flags=flags, addr=overlay.start)
        return self.empty[overlay]

    def entry(self):
        start = self.program._reset
        return start.value if isinstance(start, Label) else 0

    @staticmethod
    def section(segment):
        """The fields of the section of a Segment."""
        flags = 0 if segment.xram else Elf.ALLOC
        code = any(isinstance(i, Instruction) for stream in segment.layout for i in stream.items)
        flags |= Elf.EXEC if code else Elf.WRITE
        if segment.end <= 0x100 and not segment.xram:
            flags |= Elf.ZEROPAGE
        if segment.init == "data":
            flags |= Elf.LATER
        fields = {"flags": flags, "addr": segment.start}
        if segment.data:
            return {"data": segment.own, **fields}
        return {"data": None, "size": segment.size, "kind": Elf.NOBITS, **fields}

    @staticmethod
    def overlay(place):
        """The Overlay that a place is in, or None."""
        return place.within

    @staticmethod
    def region(place):
        """The Region that a place is in, or None."""
        return next((p for p in place.around() if isinstance(p, Region) and not isinstance(p, Rest)), None)

    def add_overlays(self):
        """Tells Elf.add_overlays() of each overlay and each region, those
        that are in another after it."""
        program = self.program
        found = [p for p in program._places if isinstance(p, (Overlay, Region)) and not isinstance(p, Rest)]

        def depth(place):
            return 1 + max((depth(p) for p in (place.holder, place.inside) if p), default=0)

        found.sort(key=depth)
        index = {id(place): i for i, place in enumerate(found)}
        rows = []
        for place in found:
            outer = place.inside
            region = place.holder if isinstance(place.holder, Region) else None
            row = dict(
                name=place.path, region=isinstance(place, Region), overlay=index.get(id(outer)), holder=index.get(id(region)),
                start=place.start, end=place.end, xram=place.xram)
            if isinstance(place, Overlay):
                row["at_start"] = place.at_start
                if "loaded" in place.options:
                    row["loaded"] = place.option("loaded") + 0x10000 * program._in_xram(place.options["loaded"]), place.option("is")
            row["waits"] = self.waits(place)
            rows.append(row)
        if rows:
            self.elf.add_overlays(rows, self.strings)

    def waits(self, place):
        """Where the program keeps the bytes of a place until it loads
        them, if one .byte or .asset has all of them: the name of the asset
        or the index of the section, with whether that is in XRAM or None for
        an asset, where they begin in it, and how many they are. Else None."""
        # A region's are those of the segments that lie in it.
        found = place.values if isinstance(place, Overlay) else [s for s in place.segments() if s.within is place.within]
        found = sorted((s for s in found if s.data), key=lambda s: (s.xram, s.start))
        if not found or any((a.xram, a.end) != (b.xram, b.start) for a, b in zip(found, found[1:])):
            return None
        size = sum(s.data for s in found)
        for kept in place.keepers():
            before = sum(s.data for s in kept.values if s.start < found[0].start)
            for item, stream in kept.users:
                at = self.offset(item, kept)
                if at is None:
                    continue
                if stream is None:
                    return item.name.value, None, at + before, size
                if stream.segment in self.homes:
                    return self.homes[stream.segment], stream.xram, item.addr - stream.segment.start + at + before, size
        return None

    @staticmethod
    def offset(item, place):
        """Where the .data of a place begins in a Data, or None if that has
        it in no other form than what a function made of it."""
        at = 0
        for value in (v.value for v in item.values) if isinstance(item, Data) else ():
            if isinstance(value, Copy) and value.place is place:
                return at
            at += item.count(value)
        return None

    def unit(self, overlay):
        """The unit for an Overlay, or for all that is in none."""
        if overlay not in self.units:
            source = Dwarf.file_name(next(iter(self.program._sources), ""), self.folder)
            self.units[overlay] = self.dwarf.unit(source, self.folder, "rp6asm.py")
        return self.units[overlay]

    def called(self):
        """The Labels that begin a routine: what a jsr goes to, start, and one
        with a name that no other code leads to."""
        found = {id(self.program._reset)}
        for segment in self.segments:
            for item in (i for stream in segment.layout for i in stream.items if isinstance(i, Label)):
                place = segment, item.addr
                if id(item) in self.names and not item.typed and not item.offset and place in self.walk.items and place not in self.walk.after:
                    found.add(id(item))
        for item in self.program._items():
            if isinstance(item, Op) and item.op == "jsr":
                for label in self.program._addresses(item.operand):
                    if isinstance(label, Label) and label.value == item.operand.value:
                        found.add(id(label))
        return found

    def line(self, item):
        """The file and the line that a debugger shows for an Item: what a
        macro or a function makes belongs to the line that uses it. The file
        is as the units name it."""
        where = item.where
        for up in item.where.chain():
            if up.statement.method != "include":
                where = up
        return Dwarf.file_name(where.file, self.folder), where.line

    def add_lines(self, segment):
        """The runs of instructions of a Segment. Data ends a run."""
        runs = self.unit(self.overlay(segment)).lines
        end = None
        for item in (i for stream in segment.layout for i in stream.items if i.size):
            if not isinstance(item, Instruction):
                end = None
                continue
            row = (item.addr, *self.line(item))
            if item.addr != end:
                runs.append([[row], None])
            elif row[1:] != runs[-1][0][-1][1:]:
                runs[-1][0].append(row)
            end = runs[-1][1] = item.addr + item.size

    def add_declarations(self):
        """Tells of each Die the file and the line that define it. The file
        is a number in the files of the lines of its unit: 0 is the source of
        the unit, the others follow as the lines come to them, and one that
        has no instruction in the unit gets its number after those."""
        names = {}  # the files of each unit, once one is added to them
        for unit, die, item in self.declared:
            if item.where:
                file, line = self.line(item)
                if file not in unit.files:
                    unit.files.append(file)
                    names[id(unit)] = unit.file_names()
                die.attributes.update(decl_file=names[id(unit)].index(file), decl_line=line)

    def add_labels(self, segment):
        """The Labels with a name: a routine, a place in the code, or a
        variable. Each has the bytes or the room that size() says. A Segment
        without bytes is no section, and in no Overlay."""
        unit = self.unit(self.overlay(segment) if segment.size else None)
        labels = []  # each with the Item that follows it, if that is not only to align
        after = None
        for item in reversed([i for stream in segment.layout for i in stream.items]):
            if isinstance(item, Label) and id(item) in self.names:
                labels.append((item, after))
            elif item.size and not isinstance(item, Align):
                after = item
        labels.reverse()
        routines = [int(label.value) for label, _ in labels if id(label) in self.routines]
        for label, after in labels:
            name, start = self.names[id(label)], int(label.value)
            struct = label.typed and label.typed.shape
            size, kind = length, _ = self.program._length(label), "object"
            first = after if after and after.addr < start + size else None
            if id(label) in self.routines and after:
                size, kind = min((r for r in routines if r > start), default=segment.end) - start, "function"
                die = unit.add("subprogram", name=name, external=True, low_pc=(Dwarf.ADDR, start), high_pc=(Dwarf.DATA4, size), byte_size=length)
            elif label.offset or not struct and (not size or isinstance(first, Instruction)):
                size, kind = 0, None
                die = unit.add("label", name=name, low_pc=(Dwarf.ADDR, start), byte_size=length, address_class=1 if segment.xram else None)
            else:
                each = first.unit if isinstance(first, Data) else None
                die = unit.add("variable", name=name, external=True, type=self.type(unit, struct, size, each),
                               location=b"\x03" + start.to_bytes(4, "little"),
                               address_class=1 if segment.xram else None)  # fmt: skip
            self.declared.append((unit, die, label))
            self.symbols.append(Elf.Symbol(name, start, size, kind, self.homes.get(segment, Elf.ABSOLUTE)))

    def type(self, unit, struct, size, each=None):
        """The Die for a Struct or an Integer, or for bytes of which the
        source says no more than how many they are."""
        if not struct:
            return unit.number(size, each)
        of, count = struct._of
        if of not in unit.types and isinstance(of, Integer):
            unit.types[of] = unit.add("base_type", name=of._name, encoding=Dwarf.SIGNED if of.signed else Dwarf.UNSIGNED, byte_size=of._size)
        elif of not in unit.types:
            unit.types[of] = die = unit.add("structure_type", name=of._name, byte_size=of._size)
            for name, field in of._fields.items():
                die.add("member", name=name, data_member_location=int(field),
                        type=self.type(unit, field._struct, field._size))  # fmt: skip
        return unit.types[of] if struct is of else unit.array(unit.types[of], count)

    def add_names(self, names, before):
        """The names of a Scope: those of the Labels are kept for
        add_labels(), and the rest is written."""
        unit = self.unit(None)
        for name, item in names.items():
            if isinstance(item, Scope):
                if item.name == name:  # not another name for one that is there
                    self.add_names(item.names, f"{before}{name}.")
            elif isinstance(item, Place):
                if isinstance(item, Overlay) and item.inner:
                    self.add_names(item.inner.names, f"{before}{name}.")
                if isinstance(item, Overlay):
                    home = self.overlay_home(item)
                else:
                    home = self.homes.get(item, self.xram if item.xram else Elf.ABSOLUTE)
                self.symbols.append(Elf.Symbol(before + name, item.address, item._member("size"), None, home))
                for part in item.has:
                    if part == "data":  # its bytes, which the sections have
                        continue
                    if part == "end":
                        self.symbols.append(Elf.Symbol(f"{before}{name}.{part}", item._member(part), 0, None, home))
                    else:
                        die = unit.add("constant", name=f"{before}{name}.{part}", const_value=item._member(part))
                        self.declared.append((unit, die, item))
            elif isinstance(item, Label):
                self.names[id(item)] = before + name
            elif not isinstance(item, Macro):
                value = item.value
                if isinstance(value, Struct):
                    self.type(unit, value, value._size)
                elif isinstance(value, int) and -(1 << 63) <= value < 1 << 63:
                    die = unit.add("constant", name=before + name, const_value=int(value))
                    self.declared.append((unit, die, item))


class StackWalk:
    """Follows the routines of a Program to find what is on the stack at each
    instruction. A State is a kind and how many bytes were pushed: "call" for
    a routine that a jsr reaches, "interrupt" for one that ends in rti, and
    "start" for what nothing called. UNKNOWN is where that is not certain:
    two ways lead there with different stacks, or the stack was moved."""

    UNKNOWN = "unknown", 0
    PUSHES = {"pha": 1, "phx": 1, "phy": 1, "php": 1, "pla": -1, "plx": -1, "ply": -1, "plp": -1}
    ENDS = {"rts", "rti", "stp", "jmp", "bra"}
    EXITS = {b"\xA9\xFF\x8D\xEF\xFF", b"\xA2\xFF\x8E\xEF\xFF", b"\xA0\xFF\x8C\xEF\xFF"}  # as lda #$FF, sta RIA_OP

    def __init__(self, writer):
        self.writer = writer
        self.program = writer.program
        self.items = {}  # each Instruction, by its Segment and address
        for segment in writer.segments:
            if not segment.xram:
                for stream in segment.layout:
                    self.items.update(((segment, i.addr), i) for i in stream.items if isinstance(i, Instruction))
        self.named = {(segment, i.addr) for segment in writer.segments for stream in segment.layout
                      for i in stream.items if isinstance(i, Label)}  # fmt: skip
        self.goes = {}  # for each place, those that it leads to, and what a jsr calls
        for place, item in self.items.items():
            self.goes[place] = self.leads(place, item)
        self.after = {way for ways, _ in self.goes.values() for way in ways}  # what something leads to
        self.states = {}
        self.walk()

    def targets(self, value):
        """The places that an operand names. The address of a region names
        one in each overlay that is loaded there."""
        addr = int(value.value)
        found = []
        for label in self.program._addresses(value):
            if isinstance(label, Place):
                segments = [s for s in self.writer.segments if label in s.around()]
            else:
                segments = [label.stream.segment]
            found += [(segment, addr) for segment in segments if (segment, addr) in self.items]
        return found

    def exits(self, place, item):
        """Whether an instruction gives the RIA the operation that ends the
        program: $FF goes to RIA_OP, as in ria_exit. With a Label on the store,
        other code may come there with another operation."""
        before = self.items.get((place[0], item.addr - 2))
        return (item.op in ("sta", "stx", "sty") and before and place not in self.named
                and before.encode() + item.encode() in self.EXITS)  # fmt: skip

    def leads(self, place, item):
        ways = []
        after = place[0], item.addr + item.size
        if item.op not in self.ENDS and after in self.items and not self.exits(place, item):
            ways.append(after)
        if isinstance(item, (Branch, Jump)):
            ways += self.targets(item.target)
        elif item.op == "jmp" and item.form == "n":
            ways += self.targets(item.operand)
        return ways, self.targets(item.operand) if item.op == "jsr" else []

    def walk(self):
        """Finds the State of each place."""
        entries = [place for place in self.items if place in self.named or place not in self.after]
        start = self.program._reset
        first = (start.stream.segment, int(start.value)) if isinstance(start, Label) else None
        called = dict.fromkeys(place for _, called in self.goes.values() for place in called)
        self.moves = {place for place in self.suspects() if place in called and self.moves_stack(place)}
        if first in self.items:
            self.follow(first, ("start", 0))
        for place in called:
            if place != first:
                self.follow(place, ("call", 0))
        # Only an interrupt ends in rti. What ends in rts may have been
        # reached by a jump, with more on the stack, so that says nothing.
        for place in entries:
            if place not in self.states and self.ends(place) == {"rti"}:
                self.follow(place, ("interrupt", 0))

    def suspects(self):
        """The places that lead to a txs or a pull."""
        back = collections.defaultdict(list)
        for place, (ways, _) in self.goes.items():
            for way in ways:
                back[way].append(place)
        todo = [place for place, item in self.items.items() if item.op == "txs" or self.PUSHES.get(item.op, 0) < 0]
        found = set()
        while todo:
            place = todo.pop()
            if place not in found:
                found.add(place)
                todo += back[place]
        return found

    def moves_stack(self, place):
        """Whether a routine can return to the instruction after its jsr with
        another S: it takes its return address off the stack and puts it back
        with more or less below it, or it changes S with tsx and txs. One that
        takes the address off and goes elsewhere does not return there."""
        seen, todo = set(), [(place, 0, 0, None)]
        while todo:
            at = todo.pop()
            if at in seen or abs(at[1]) > 16:
                continue
            seen.add(at)
            here, pushed, lowest, s = at  # s: whether S was read, or then set
            op = self.items[here].op
            if op == "tsx":
                s = s or "read"
            elif op == "txs":
                if s == "read":
                    return True
                if not lowest:
                    continue  # back to an S of before, as after an error
                s, pushed, lowest = "set", 0, 0
            pushed += self.PUSHES.get(op, 0)
            lowest = min(lowest, pushed)
            # An rts takes two bytes: only those that were put back lead to
            # the caller, and older ones to who called that.
            # A jmp that leads to no known place may go back to the caller by
            # the address that was taken off, and then two bytes less is right.
            if op == "jmp" and not self.goes[here][0]:
                back, right = True, -2
            else:
                back, right = op == "rts" and pushed >= lowest + 2, 0
            if back and (lowest < 0 and pushed != right or s == "set"):
                return True
            todo += [(way, pushed, lowest, s) for way in self.goes[here][0]]
        return False

    def ends(self, place):
        """How the code from a place returns with nothing pushed."""
        found, seen, todo = set(), set(), [(place, 0)]
        while todo:
            at, pushed = todo.pop()
            if at in seen or pushed < 0:
                continue
            seen.add(at)
            op = self.items[at].op
            if op in ("rts", "rti") and not pushed:
                found.add(op)
            todo += [(way, pushed + self.PUSHES.get(op, 0)) for way in self.goes[at][0]]
        return found

    def follow(self, place, state):
        """Gives a State to a place and all that it leads to."""
        todo = [(place, state)]
        while todo:
            at, state = todo.pop()
            known = self.states.get(at)
            if known == state or known == self.UNKNOWN:
                continue
            if known:
                state = self.UNKNOWN
            self.states[at] = state
            kind, pushed = state
            item = self.items[at]
            ways, called = self.goes[at]
            if kind == "call" or kind == "interrupt":
                pushed += self.PUSHES.get(item.op, 0)
                known = pushed >= 0 and item.op != "txs" and self.moves.isdisjoint(called)
                state = (kind, pushed) if known else self.UNKNOWN
            todo += [(way, state) for way in ways]

    def rules(self, state):
        kind, pushed = state
        if kind == "start":
            return Dwarf.OUTERMOST
        if kind == "unknown":
            return Dwarf.UNKNOWN
        return Dwarf.stack_rules(pushed, kind == "interrupt")

    def add_frames(self):
        """Writes the frames, those of each Overlay with a CIE of its own.
        Returns where each CIE is, by the Overlay."""
        dwarf = self.writer.dwarf
        runs = []  # the Overlay, the start, the end and the rows of code that lies together
        last = None
        for (segment, addr), item in self.items.items():
            state = self.states.get((segment, addr), self.UNKNOWN)
            if not runs or last[0] is not segment or addr != runs[-1][2]:
                runs.append([self.writer.overlay(segment), addr, addr, []])
                last = None
            if not last or last[1] != state:
                runs[-1][3].append((addr, self.rules(state)))
            last = segment, state
            runs[-1][2] = addr + item.size
        common = {}
        for overlay, start, end, rows in runs:
            if overlay not in common:
                common[overlay] = dwarf.common_frame()
            dwarf.frame(common[overlay], start, end, rows)
        return common


# ---- The command


def define_argument(text):
    """NAME=value, where the value is an expression. NAME alone is 1."""
    name, sign, given = text.partition("=")
    if not re.fullmatch(r"[A-Za-z_]\w*", name, re.ASCII):
        raise argparse.ArgumentTypeError(f"invalid symbol '{name}'")
    if cannot_name(name):
        raise argparse.ArgumentTypeError(cannot_name(name))
    try:
        value = Program()._evaluate(read_value(given if sign else "1"))
    except AsmError as e:
        raise argparse.ArgumentTypeError(f"{text}: {e.text}")
    if isinstance(value, Later):
        raise argparse.ArgumentTypeError(f"invalid value: '{given}'")
    return name, value


def clash(sources, outputs):
    """What is wrong with the names of the files to write, or None. sources
    are those that were read."""
    for i, path in enumerate(outputs):
        if any(os.path.exists(f) and os.path.samefile(path, f) for f in sources if os.path.exists(path)):
            return f"{path}: error: output file is also a source file"
        if path in outputs[:i]:
            return f"{path}: error: duplicate output file"


def depfile(target, sources):
    """The files that a file is made from, as make reads them."""
    def escaped(path):
        return re.sub(r"([ #])", r"\\\1", os.path.abspath(path).replace("\\", "/")).replace("$", "$$")

    return " \\\n  ".join([escaped(target) + ":", *map(escaped, sorted(sources))]) + "\n"


def from_here(words):
    """The emulator's options, where the name of a file that is relative
    begins at this folder."""
    words, end = list(words), words.index("--") if "--" in words else len(words)
    options = Emu._options() if end else {}
    for i, word in enumerate(words[:end]):
        if Emu._option(word, options) in ("save-file", "ini", "screenshot"):
            name, sign, path = word.partition("=")
            if sign:
                words[i] = f"{name}={os.path.abspath(path)}"
            elif i + 1 < end:
                words[i + 1] = os.path.abspath(words[i + 1])
    return words


def test_failure(e):
    """What to print for an exception of a test: a line for a check that
    failed, and for any other where it comes from."""
    if isinstance(e, (AssertionError, AsmError, ScriptError)):
        inside = *OURS, Emu.__call__.__code__.co_filename
        frames = [(f.filename, f.lineno) for f in traceback.extract_tb(e.__traceback__)
                  if f.filename not in inside and not f.filename.startswith(LIBRARY)]
        file, line = frames[-1] if frames else ("", 0)
        text = str(e) or type(e).__name__
        if file and not (isinstance(e, ScriptError) and text.startswith(file + ":")):  # as a line of a script says it
            text = f"{file}:{line}: error: {text}"
        return text if isinstance(e, ScriptError) else f"{text}\n{getattr(e, 'status', '')}".rstrip("\n")
    found = shown = traceback.TracebackException.from_exception(e)
    while found:
        found.stack[:] = [f for f in found.stack if f.filename not in OURS]
        found = found.__cause__ or found.__context__
    return "".join(shown.format()).rstrip("\n")


def run_tests(program, source, name, words=()):
    """Runs a test of a program, a def test_<name> in its source, or each of
    them, in the folder of the ROM. One that takes emu gets an emulator that
    runs the program, and one that takes rom gets the path of the ROM, to
    start it itself. An emulator gets the words too."""
    global beginning, test_folders
    program.build()
    names = [name] if name else [n[5:] for n in program._scope.env if n.startswith("test_")]
    if name and "test_" + name not in program._scope.env:
        raise ScriptError(f"{source}: error: 'test_{name}' is not defined")
    sys.path.insert(0, os.path.dirname(os.path.abspath(source)))  # what a test imports can be beside it
    if os.path.isfile(os.environ.get("RP6502_EMU", "")):
        os.environ["RP6502_EMU"] = os.path.abspath(os.environ["RP6502_EMU"])
    sys.argv[1:] = from_here(words)  # where Emu finds them
    before = os.getcwd()
    with tempfile.TemporaryDirectory() as folder:
        rom = os.path.join(folder, os.path.splitext(os.path.basename(source))[0] + ".rp6502")
        program.write(rom)
        beginning, test_folders = before, program._folders
        try:
            for name in names:
                test = program.value("test_" + name)
                takes = inspect.signature(test).parameters
                if not takes:
                    raise ScriptError(f"{source}:{test.__code__.co_firstlineno}: error: test_{name}() missing required argument: 'emu' or 'rom'")
                os.chdir(folder)
                if "rom" in takes:
                    test(rom)
                else:
                    with Emu(rom) as emu:
                        test(emu)
        except BuildError:
            raise
        except Exception as e:
            os.chdir(before)  # where the names of the sources begin
            raise ScriptError(test_failure(e)) from None
        finally:
            os.chdir(before)
            beginning, test_folders = "", ()


def main(argv=None):
    parser = argparse.ArgumentParser(
        prog="rp6asm.py", description="Assembles a program for the Picocomputer 6502.")
    parser.add_argument("source", help="the program, as hello.asm")
    parser.add_argument("-o", dest="out", metavar="FILE", help="the ROM to write; hello.rp6502 if not given")
    parser.add_argument("-D", dest="defines", metavar="NAME=value", type=define_argument,
                        action="append", default=[], help="define a constant")
    parser.add_argument("-I", dest="folders", metavar="DIRECTORY", action="append", default=[],
                        help="look here too for files to .include or import")
    parser.add_argument("-l", dest="listing", action="store_true",
                        help="also write a listing, hello.lst: each line with its address and bytes, and the memory")
    parser.add_argument("-m", dest="memory", action="store_true", help="print what is where in memory")
    parser.add_argument("--depfile", metavar="FILE", help="also write which files were read, for make or Ninja")
    parser.add_argument("--test", metavar="NAME", nargs="?", const="",
                        help="run the def test_NAME of the source in the emulator, or every one, and write no files; "
                        "the emulator gets the options that are not of this list")
    args, words = parser.parse_known_args(argv)
    if words and args.test is None:
        parser.error(f"unrecognized arguments: {' '.join(words)}")
    out = args.out or os.path.splitext(args.source)[0] + ".rp6502"
    base = os.path.splitext(out)[0]
    gc.disable()  # a fifth of the time, and it finds next to nothing
    program = Program(*args.folders, **dict(args.defines))
    try:
        with open(args.source, encoding="utf-8-sig") as f:  # some editors begin a file with a mark
            text = f.read()
        program.source(text, args.source)
        if args.test is not None:
            run_tests(program, args.source, args.test, words)
            return 0
        problem = clash([*program._sources, *program._read], [out, base + ".elf"] + [base + ".lst"] * args.listing)
        if problem:
            print(problem, file=sys.stderr)
            return 1
        program.write(out, starts=True)
        if args.listing:
            with open(base + ".lst", "w", encoding="utf-8") as f:
                f.write(program.listing(args.source) + "\n" + program.memory())
        if args.memory:
            print(program.memory(), end="")
        if args.depfile:
            with open(args.depfile, "w", encoding="utf-8") as f:
                f.write(depfile(out, {args.source, *program._sources, *program._read}))
    except BuildError as e:
        print(e, file=sys.stderr)
        return 1
    except ScriptError as e:
        print(e, file=sys.stderr)
        return 1
    except UnicodeDecodeError as e:
        print(f"{args.source}: error: {e}", file=sys.stderr)
        return 1
    except OSError as e:
        print(f"{e.filename}: error: {e.strerror}", file=sys.stderr)
        return 1
    except KeyboardInterrupt as e:
        program._show_prints()
        where = program._python_error(e).where or program._where
        if where:
            print(*report([program._message("error", "KeyboardInterrupt", None, where)]), sep="\n", file=sys.stderr)
        return 130
    return 0


if __name__ == "__main__":
    sys.modules["rp6asm"] = sys.modules["__main__"]  # one copy, for a source that imports it
    sys.exit(main())
