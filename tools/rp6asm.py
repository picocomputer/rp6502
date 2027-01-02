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

# Python that is imported writes opcodes with the function asm() below, which
# adds to the program that is being assembled, and has the same classes:
#
#     from rp6asm import asm, Struct, uint16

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
MAX_VALUES = 1 << 24  # of a range() or an iterator, which can have no end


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


class NoField(AsmError, AttributeError):
    """What Python has to take for an attribute that is not there."""


class NotYet(AsmError):
    """Python needs a value that is not known yet, and no guess will do."""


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
    "Cycles": "cycles", "Scope": "namespace", "Type": "type", "Later": "int", "Spot": "int", "Symbol": "int",
    "Segment": "int", "Copy": "bytes", "builtin_function_or_method": "function"}  # fmt: skip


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


# ---- Instructions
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
#     unsafe(mix)     unsafe mix
#     draw is None    given draw

NAME, LOCAL, BACK, AHEAD, HERE = "name", "local", "back", "ahead", "current"
CALLED, UNSAFE, GIVEN = "function", "unsafe", "given"


def prefix(function):
    """A < or >, which says what is wrong with a value that is no number."""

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


PREFIXES = {"<": _low, ">": _high}


# The kind and the name for each token that Python cannot read.
TYPED = {
    "local": lambda text: (LOCAL, text[1:]),
    "anonymous": lambda text: (AHEAD if text[1] == "+" else BACK, str(len(text) - 1)),
    "here": lambda text: (HERE, "address"),
}


class Formula:
    """An expression with program names in it. refs has a (kind, name, pos)
    for each. With no function it is the first name plus a number, which is
    most operands. copies is whether it is a bytes() and no more than that,
    copied has the indexes of the refs that a bytes() in it is of, and
    counted those of the ones that only a len() has."""

    __slots__ = ("refs", "function", "plus", "pos", "copies", "copied", "counted")

    def __init__(self, refs, function, plus, pos, tree=None):
        self.refs = refs
        self.function = function
        self.plus = plus
        self.pos = pos
        names = [" ".join(ref[:2]) for ref in refs] if tree else ()
        self.copies = is_call(tree, copied.__name__)
        self.copied = copied_names(tree, names) if tree else ()
        self.counted = only_counted(tree, names) if tree else ()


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
            return self.generic_visit(node)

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
            name = node.func.id if called and len(node.args) == 1 and not node.keywords else None
            if name == "unsafe":
                self.kind = UNSAFE
                inside = self.visit(node.args[0])
                self.kind = NAME
                return inside
            if name != "bytes":  # which is no name of the program: see uncopied()
                node.func = self.visit_Name(node.func, CALLED) if called else self.visit(node.func)
            node.args = [self.visit(a) for a in node.args]
            for k in node.keywords:
                k.value = self.visit(k.value)
            return node if name != "len" else ast.copy_location(ast.Call(node.func, [uncopied(node.args[0])], []), node)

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
            body = uncopied(Names().visit(ast.parse(source, "<expression>", "eval").body))
            params = [ast.arg(name, None) for name in refs]
            tree = ast.Expression(ast.Lambda(ast.arguments([], params, None, [], [], None, []), body))
            ast.copy_location(tree.body, body)
            function = eval(compile(ast.fix_missing_locations(tree), "<expression>", "eval"), dict(GLOBALS))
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
    return Formula(tuple(refs.values()), function, 0, pos, body)


def is_call(tree, name):
    """Whether a tree calls this function, with one argument."""
    return isinstance(tree, ast.Call) and isinstance(tree.func, ast.Name) and tree.func.id == name and len(tree.args) == 1


def uncopied(tree):
    """A tree that is only a bytes(), which need not make the bytes of a
    place yet: to count them, or to keep them, they are not read."""
    if is_call(tree, "bytes") and not tree.keywords:
        tree.func.id = copied.__name__
    return tree


def copied_names(tree, refs):
    """The places in refs of the names that a bytes() in a tree is of, but
    for those that are only counted."""
    counted = [n.args[0] for n in ast.walk(tree) if is_call(n, f"{CALLED} len")]
    calls = [n for n in ast.walk(tree) if (is_call(n, "bytes") or is_call(n, copied.__name__)) and n not in counted]
    names = {n.id for call in calls for n in ast.walk(call.args[0]) if isinstance(n, ast.Name)}
    # A variable of Python in it has its value from the others.
    return {i for i, name in enumerate(refs) if name in names or not names <= {*refs}}


def only_counted(tree, refs):
    """The places in refs of the names that only len() has in a tree, or a
    bytes() in that."""
    if f"{CALLED} len" not in refs:
        return ()
    names = collections.Counter(n.id for n in ast.walk(tree) if isinstance(n, ast.Name))
    for call in (n for n in ast.walk(tree) if is_call(n, f"{CALLED} len")):
        counted = call.args[0].args[0] if is_call(call.args[0], copied.__name__) else call.args[0]
        names.subtract([counted.id] if isinstance(counted, ast.Name) else ())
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
    can ask for more than the computer's memory holds, so there is a limit
    for what is not in it yet."""
    if is_object(value):
        return value
    made = not isinstance(value, (Iterator, range))
    if isinstance(value, Iterator):
        value = list(itertools.islice(value, MAX_VALUES + 1))
    if isinstance(value, bytearray):
        return bytes(value)
    if hasattr(type(value), "ndim") and hasattr(type(value), "tolist") and value.ndim == 0:
        return value.tolist()  # one number from an array of NumPy is no int
    if not made and len(value) > MAX_VALUES:
        raise AsmError(f"too many values: limit {MAX_VALUES}")
    return value


def plain(value):
    """The value, but a list, or lists in a list, for an array of NumPy, and
    for all else that can make a list of itself."""
    return value.tolist() if not is_object(value) and hasattr(type(value), "tolist") else value


def kept(value):
    """The value as something that can be read again and again."""
    value = listed(value)
    if isinstance(value, (list, tuple)) and not is_object(value):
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
    if is_object(value):
        return value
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
        raise AsmError(words_of(f"'==' not supported between instances of '{type(a).__name__}' and '{type(b).__name__}'"))
    return a == b


def _among(a, group):
    """a in group"""
    if isinstance(group, (list, tuple, set)):
        return any([_equal(a, b) for b in group])
    return a in group


# Everything that has a value has it in .value. .settled is whether it is the
# same wherever the program's items lie. .symbols are those that it needs.
# .answer is the value as Python sees it while the source runs, if it is
# known then. .guess is the same, but for a class or an object of one that is
# not known yet it is made of the Laters for what is missing.

UNKNOWN = object()


class Node:
    __slots__ = ()
    symbols = ()
    settled = False
    answer = UNKNOWN

    @property
    def guess(self):
        return self.answer


class Known(Node):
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
    bytes() of a place. Python takes only an int from a __len__, so
    Later.__len__ has to guess."""
    if len(args) == 1 and isinstance(args[0], Later) and args[0].__decide__(has_late_length, True):
        return calculated(len, *args)
    return len(*args)


def has_late_length(value):
    """What length() asks about a value."""
    return isinstance(value, (int, Copy))


def is_instance(value, of):
    """Python's isinstance(), but what matters of a Later is its value."""
    return value.__decide__(lambda found: isinstance(found, of), False) if isinstance(value, Later) else isinstance(value, of)


def as_bytes(value):
    """What Python asks about a value that can be the bytes() of a place."""
    return value if isinstance(value, bytes) else None


def all_of(value):
    """What Python asks to go through a value."""
    return listed(iter(value))


def copied(value):
    """bytes(value) where nothing reads them yet."""
    if isinstance(value, Later):
        return calculated(copied, value)
    return Copy(value.__place__) if isinstance(value, Segment) else bytes(value)


TAKEN = as_bytes, all_of, bytes  # the questions with all that a bytes() has for an answer


# Python's functions that an expression can use.
FUNCTIONS = {
    f.__name__: Known(f)
    for f in (
        abs, all, any, bin, bool, bytes, chr, dict, divmod, enumerate, filter,
        float, hex, int, isinstance, list, map, max, min, oct, ord, pow,
        range, repr, reversed, round, set, sorted, str, sum, tuple, zip,
    )
}  # fmt: skip
ASKING = {"len": length, "isinstance": is_instance}  # what Python has in the place of its own
FUNCTIONS.update({name: Known(f) for name, f in ASKING.items()})

COMPARED = {ast.Eq: _equal, ast.NotEq: _equal, ast.In: _among, ast.NotIn: _among}
# NumPy imports parts of itself as it is used, which asks the caller's built-ins.
GLOBALS = {"__builtins__": {"__import__": __import__}, **{f.__name__: f for f in (*PREFIXES.values(), _equal, _among, copied, bytes)}}


class Pending(Node):
    """A Node whose value is not known while the source runs. Python gets
    a Later for it."""

    __slots__ = ("program",)
    name = None  # the name of the program that it is, if it is only that

    def member(self, name):
        """What its value has under a name, for Python."""
        return calculated(attribute, Later(self), name)

    def called(self):
        raise AsmError("value is not callable")


class Later:
    """What Python has for a Pending. Python can calculate with it, which
    gives another Later. Where Python must know, as in an if, it gets a
    guess: Program._settle() has the rest. All that is its own begins with
    __, since Python can ask for any field of a structure."""

    __slots__ = ("__symbol__",)

    def __init__(self, symbol):
        self.__symbol__ = symbol

    def __decide__(self, question, first):
        return self.__symbol__.program._decide(self.__symbol__, question, first)

    def __bool__(self):
        return self.__decide__(bool, False)

    def __index__(self):
        return self.__decide__(operator.index, 0)

    def __int__(self):
        return self.__decide__(int, 0)

    def __float__(self):
        return self.__decide__(float, 0.0)

    def __bytes__(self):
        return self.__decide__(bytes, b"")

    def __round__(self, digits=None):
        return calculated(round, self, digits)

    def __divmod__(self, other):
        return self // other, self % other

    def __rdivmod__(self, other):
        return other // self, other % self

    def __len__(self):
        return self.__decide__(len, 0)

    def __iter__(self):
        values = self.__decide__(all_of, [])
        named = [*named_in(values)]
        if any(isinstance(value, Scope) for value in named):
            # It is that of the last run, of which nothing holds any more.
            raise AsmError("namespace is used before its definition")
        return iter([calculated(nth, self, i) for i in range(len(values))] if named else values)

    def __format__(self, spec):
        return self.__decide__(lambda value: format(value, spec), "0")

    def __str__(self):
        return format(self, "")

    def __repr__(self):
        return self.__decide__(repr, "0")

    def __hash__(self):
        raise NotYet("unhashable value: it is not known yet")

    def __call__(self, *args, **kwargs):
        self.__symbol__.called()

    def __getattr__(self, member):
        if member[:2] == "__":
            raise AttributeError(f"value that is not known yet has no attribute '{member}'")
        return self.__symbol__.member(member)

    def __getitem__(self, key):
        return calculated(operator.getitem, self, key)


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
        return [value.__symbol__]
    if is_object(value):  # all that it has is known
        return []
    if isinstance(value, dict):
        value = value.values()
    if isinstance(value, (list, tuple, set, type({}.values()))):
        return [later for v in value for later in laters(v)]
    return []


def named_in(value):
    """Every symbol and namespace in a value."""
    if isinstance(value, (Symbol, Scope)):
        yield value
    elif isinstance(value, (list, tuple)):
        for v in value:
            yield from named_in(v)


def unmade(value):
    """The value, but the bytes of a Copy."""
    return bytes(value) if isinstance(value, Copy) else value


def solid(value):
    """A value from Python with every Later in it replaced by its value."""
    if isinstance(value, Later):
        return unmade(value.__symbol__.value)
    if is_object(value):
        return value
    if isinstance(value, (list, tuple, set)):
        return rebuilt(value, map(solid, value))
    if isinstance(value, dict):
        return {k: solid(v) for k, v in value.items()}
    return value


class Result(Pending):
    """What Python calculated with a Later."""

    __slots__ = ("function", "args", "symbols", "watched", "known", "stand")
    pos = found = None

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
        args = (later.__symbol__.value for later in self.args) if self.function is len else map(solid, self.args)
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


def attribute(value, name):
    """value.name"""
    try:
        return getattr(value, name)
    except AsmError:
        raise
    except AttributeError:
        raise AsmError(f"{described(value)} object has no attribute '{name}'") from None


def nth(value, index):
    """What Python gets at an index when it goes through a value."""
    return all_of(value)[index]


def as_symbol(value):
    """The Node for a value from Python as it is now."""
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
    """What sizeof() says, which is known when the program is laid out."""

    __slots__ = ("of", "symbols")
    pos = None

    def __init__(self, program, of):
        self.program = program
        self.of = of.__symbol__
        self.symbols = [self.of]

    @property
    def value(self):
        return self.program._length(self.of)


class Use(Pending):
    """A Formula where it stands in the program: its names mean what they
    mean there. Program._resolve() finds them."""

    __slots__ = (
        "formula", "item", "scope", "range", "anonymous", "where",
        "found", "levels", "symbols", "answer", "guess", "watched")  # fmt: skip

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
        self.answer = self.guess = UNKNOWN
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
            values = [value if i in f.counted else unmade(value) for i, value in enumerate(values)]
            if f.function is None:
                return values[0] + f.plus if f.plus else values[0]
            for value in values:
                if isinstance(value, (Scope, list, tuple)) and any(isinstance(v, Scope) for v in named_in(value)):
                    # In time it would have been a Use, which finds the names in it.
                    raise AsmError("namespace is used before its definition")
            value = kept(f.function(*values))
        except Broken:
            raise
        except Exception as e:
            raise self.placed(self.program._python_error(e, self.where)) from None
        return value if self.program._running else solid(value)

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
        if f.function is None and not f.plus and f.refs[0][0] == NAME:
            return f.refs[0][1]

    def member(self, name):
        return self.program._seen(f"{self.name}.{name}", self.scope) if self.name else super().member(name)

    def called(self):
        refs = self.formula.refs if self.formula.function is None else ()
        if refs and isinstance(self.scope.find(refs[0][1])[0], Macro):
            raise AsmError(f"macro '{refs[0][1]}' is not callable")
        raise AsmError(f"symbol '{refs[0][1]}' is not defined" if refs else "value is not callable")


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


class Member(Node):
    """What comes after the dot of a name, when that has no names in it."""

    __slots__ = ("symbol", "member", "pos")

    def __init__(self, symbol, member, pos):
        self.symbol = symbol
        self.member = member
        self.pos = pos

    @property
    def symbols(self):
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
        try:
            return attribute(unmade(value), self.member)
        except AsmError as e:
            raise AsmError(e.text, self.pos) from None


class Missing(Node):
    """Stands for a value that a mistake, reported already, left out."""

    __slots__ = ()
    pos = 0

    @property
    def value(self):
        raise Broken


MISSING = Missing()


class Here(Node):
    """* in an expression: the address of the item that it is in."""

    __slots__ = ("item",)

    def __init__(self, item):
        self.item = item

    @property
    def place(self):
        return self.item.place

    @property
    def value(self):
        return Symbol(self.item.addr, self.place, None, "*")


# The functions that follow take, as the last thing to know about a value,
# what to blame if it is wrong: its position in the text, or what holds it.


def described(value):
    """What a message calls a value that is of the wrong type."""
    if isinstance(value, Segment):
        return value.__place__.title
    if isinstance(value, Symbol):
        return f"symbol '{value.__title__}'"
    if isinstance(value, Scope):
        return value.title
    if isinstance(value, Type):
        return f"class '{value}'"
    if isinstance(value, Later):
        return "a value that is not known yet"
    name = type(value).__name__
    return f"'{KINDS.get(name, name)}'"


def number(value, pos):
    """The value, which must be a whole number, with nothing else that a
    symbol has."""
    if type(value) is int:
        return value
    if isinstance(value, int):
        return int(value)
    raise AsmError(f"expected an integer, not {described(value)}", pos)


def address(value, pos):
    """The value, which must be an address in RAM."""
    near(value, pos)
    value = number(value, pos)
    if not 0 <= value <= 0xFFFF:
        raise AsmError(f"address must be in range(0, 65536), not {brief(value)}", pos)
    return value


def near(value, pos):
    """An AsmError for an address in extended RAM, which the 6502 cannot
    reach."""
    if isinstance(value, Symbol) and value.__place__.xram:
        inside = [pos] if isinstance(pos, Use) else []
        while len(inside) == 1:  # through names of Python and the arguments of macros to where the address is written
            pos = inside[0] if isinstance(inside[0], Use) else pos
            inside = [s for s in inside[0].found or inside[0].symbols if isinstance(s, (Use, Result))]
        refs = pos.formula.refs if isinstance(pos, Use) else ()
        name = refs[0][1] if len(refs) == 1 and refs[0][0] == NAME else value.__title__
        raise AsmError(f"${int(value):04X} is in XRAM" if isinstance(value.__place__, Memory) else f"'{name}' is in XRAM", pos)


def fit(value, size, pos):
    """The value as bytes, low byte first."""
    value = number(value, pos)
    bits = 8 * size
    if -(1 << bits - 1) <= value < 1 << bits:
        return (value & (1 << bits) - 1).to_bytes(size, "little")
    unit = {1: "byte", 2: "word"}[size]
    low = 0 if value > 0 else -(1 << bits - 1)
    raise AsmError(f"{unit} must be in range({low}, {1 << bits}), not {brief(value)}", pos)


# ---- Items: what a program is made of


class Item:
    """Something with a place in the program: the Section or the Asset that
    its line adds to. reserved is whether its size is room and no bytes."""

    __slots__ = ("addr", "size", "where", "place")
    reserved = False

    def __init__(self):
        self.addr = None  # until it is laid out
        self.size = 0
        self.where = self.place = None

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


class Label(Node, Item):
    """A name for an address: where it stands, or offset bytes on. next is
    the first Item after it with bytes or room, end the one where sizeof()
    ends if that is no Content, and unit of how many bytes the numbers up to
    there are, None for one number alone. Program._find_ends() finds them.
    depth is that of the Scope that has the name."""

    __slots__ = ("name", "offset", "depth", "next", "end", "unit", "made")

    def __init__(self, name, offset=0, depth=0):
        super().__init__()
        self.depth = depth
        self.name = name
        self.offset = offset
        self.next = self.end = self.unit = None
        self.made = None  # the last value

    @property
    def content(self):
        """The Content right after it, which is then all that it names, or
        None."""
        return self.next if isinstance(self.next, Content) and not self.unit else None

    @property
    def type(self):
        """The class of what it names, or None for code and for what is not
        there."""
        if self.content:
            return self.next.type
        if not isinstance(self.next, Data):
            return None
        if not self.unit:
            value = self.next.only()
            if value is not None:
                return UNITS[self.next.unit]
        unit = self.unit or self.next.unit
        return UNITS[unit] * (self.length // unit)

    @property
    def length(self):
        """What sizeof() says."""
        return self.content.size if self.content else self.end.addr + self.end.size - self.addr - self.offset

    @property
    def value(self):
        at = self.addr + self.offset
        if self.made is None or self.made != at:
            self.made = Symbol(at, self.place, None, self)
        return self.made

    @property
    def local(self):
        return not self.name or self.name[0] == "@"

    def ends(self, label):
        """Whether a Label before this one ends here."""
        return not self.offset and self.depth <= label.depth and (label.local or not self.local)


class Mark(Item):
    """Where the Labels before it end that have its depth or more, if they
    came after began, the order of a Where."""

    __slots__ = ("began", "depth")

    def __init__(self, began, depth=0):
        super().__init__()
        self.began = began
        self.depth = depth

    def ends(self, label):
        return self.began < label.where.order and self.depth <= label.depth


class Constant(Node, Item):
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

    @property
    def guess(self):
        return self.source.guess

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

    __slots__ = ("op",)

    @property
    def segment(self):
        """The name of the segment that it is in."""
        return self.place.name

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
            near(self.operand.value, self.operand)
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
        return 2 if -128 <= number(self.target.value, None) - self.addr - 2 <= 127 else 5

    @property
    def cycles(self):
        if self.size == 2:
            return Cycles(2, 3 + self.leaves_page(number(self.target.value, None), 2))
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
    """.byte and .word. unit is how many bytes a number has."""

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

    def only(self):
        """The number that it is, if it is no more than that, or None. An
        object of a class is as many bytes as that has in a .byte."""
        value = plain(self.values[0].value) if len(self.values) == 1 else None
        return value if isinstance(value, int) and (self.unit == 2 or not is_object(value)) else None

    def count(self, value):
        value = plain(value)
        if self.unit == 1 and is_object(value):
            return type(value).__size__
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
        return bytes(out)

    def put(self, out, value, pos):
        value = unmade(plain(value))
        if self.unit == 1 and is_object(value):
            out += bytes(value)
        elif isinstance(value, (list, tuple, range)) and not isinstance(value, (Struct, Union)):
            for v in value:
                self.put(out, v, pos)
        else:
            out += self.one(value, pos)

    def one(self, value, pos):
        """The bytes of a value that is no list."""
        if self.unit == 2:
            return fit(value, 2, pos)
        try:
            value = value.encode("ascii") if isinstance(value, str) else value
        except UnicodeEncodeError as e:
            raise AsmError(f"string argument without an encoding: '{value[e.start]}' is not ASCII", pos) from None
        return value if isinstance(value, bytes) else fit(value, 1, pos)


class Content(Data):
    """A line that begins with a class: room for one, or an object. type is
    that class, which is a guess until it is measured: that can need an
    address in the array that it is."""

    __slots__ = ("type", "reserved", "guessed")

    def __init__(self):
        super().__init__(1)
        self.guessed = True

    def take(self, value):
        self.values = [value]
        self.reserved, self.type = is_room(value.guess), expected_class(value.guess)
        if value.guess is UNKNOWN:
            self.reserved = Later(value).__decide__(is_room, False)
        size = self.type.__size__ if self.type else 0
        self.size = size if size <= 0x10000 else 0  # which it keeps if its value is a mistake

    def object(self):
        """The class or the object that it is now."""
        value = self.values[0].value
        cls = value if self.reserved else type(value)
        if not isinstance(cls, Type):
            raise AsmError(f"expected a class or an object of one, not {described(value)}", self.values[0])
        self.type, self.guessed = cls.__own__(), False
        return value

    def measure(self, growing):
        size = size_of(self.object())
        if self.reserved and size > 0x10000:
            raise AsmError(f"size must be in range(0, 65537), not {brief(size)}", self.values[0])
        return self.checked(size)

    def encode(self):
        return bytes(self.measure(True)) if self.reserved else bytes(self.object())


def is_room(value):
    """Whether a value is a class and no object, also one whose count is not
    known yet."""
    if isinstance(value, Later):
        symbol = value.__symbol__
        if symbol.guess is not UNKNOWN:
            return is_room(symbol.guess)
        return isinstance(symbol, Result) and symbol.function is operator.mul and any(map(is_room, symbol.args))
    return isinstance(value, Type)


ONLY_DATA = "expected data in '.asset'"


def expected_class(value):
    """The class that the value of a line has, as far as that is known while
    the source runs, or None. Each value that is not known yet is one."""
    if isinstance(value, Later):
        symbol = value.__symbol__
        if symbol.guess is not UNKNOWN:
            return expected_class(symbol.guess)
        if isinstance(symbol, Result) and symbol.function is operator.mul and is_room(value):
            return next(filter(None, map(expected_class, symbol.args))) * 0
        if isinstance(symbol, Result) and symbol.function is made:
            cls, args, _ = symbol.args
            several = len(args) == 1 and not cls.__of__ and cls.__several__(plain(args[0]))
            return cls * len(cls.__all__(args[0])) if several else cls
        return None
    return value if isinstance(value, Type) else type(value) if is_object(value) else None


class Asset:
    """.asset: a file in the ROM, which has no place in memory. Its items
    have the addresses that they have in the file."""

    __slots__ = ("name", "where", "items")

    def __init__(self, name, where):
        self.name = name
        self.where = where
        self.items = []

    def file_name(self):
        name = self.name.value
        if not isinstance(name, str):
            raise AsmError(f"expected a string, not {described(name)}", self.name)
        if not re.fullmatch(r"[!-~]([ -~]{0,253}[!-~])?", name):
            raise AsmError(
                f"asset name must be 1 to 255 ASCII characters without a space at either end, not {cut(repr(name))}", self.name)
        return name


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


class Align(Item):
    """.align: what is missing to a multiple of count. Section.sort() finds
    out whether that is room or zeros."""

    __slots__ = ("count", "reserved")
    loose = True

    def uses(self):
        return (self.count,)

    def encode(self):
        return bytes(self.measure(True))

    def measure(self, growing):
        count = number(self.count.value, self.count)
        if not 1 <= count <= 0x10000:
            raise AsmError(f"alignment must be in range(1, 65537), not {brief(count)}", self.count)
        return -self.addr % count


# ---- Classes: what a place can hold
#
# A class holds the place, and an object fills it. The fields of a structure
# can have any name, so all that these have of their own begins with __.


class Type(type):
    """The class of the classes for numbers, for structures and for arrays.
    __size__ is how many bytes an object has, and __fields__ has the offset
    and the class of each field by its name. An array has the class of its
    elements in __of__, and how many they are in __count__."""

    def __init__(cls, name, bases, body):
        super().__init__(name, bases, body)
        if "__size__" in body:
            return
        if bases not in ((Struct,), (Union,)):
            raise AsmError(f"'{name}' must be a class of Struct or of Union alone")
        lines = body.get("__lines__", ())
        here = current and current._here()

        def mistake(field, text):
            """The AsmError, at the last line that defines the field."""
            line = dict(lines).get(field)
            return AsmError(text, None, Where(Statement("", (), here.file, line, None), here.up) if here and line else None)

        for other in body:
            if other[:2] != "__":
                raise mistake(other, f"expected a field in '{name}', as '{other}: uint8'")
        fields, size = {}, 0
        for i, (field, _) in enumerate(lines):
            if field in dict(lines[:i]):
                raise mistake(field, f"field '{field}' is already defined")
        for field, kind in getattr(cls, "__annotations__", {}).items():
            if field.startswith((f"_{name.lstrip('_')}__", "__")):
                field = field[field.index("__") :]
                raise mistake(field, f"invalid field '{field}'")

            def held(kind):
                if not isinstance(kind, Type):
                    raise mistake(field, f"expected a class for field '{field}', not {described(kind)}")
                try:
                    return kind.__own__()
                except AsmError as e:
                    raise mistake(field, e.text) from None

            kind = kind.__decide__(held, UNITS[1] * 0) if isinstance(kind, Later) else held(kind)
            fields[field] = 0 if bases == (Union,) else size, kind
            size = max(size, kind.__size__) if bases == (Union,) else size + kind.__size__
        cls.__fields__, cls.__size__ = fields, size

    def __getattribute__(cls, name):
        return type.__getattribute__(cls, name) if name[:2] == "__" else getattr(Spot(0, cls, cls), name)

    def __key__(cls):
        """What it is equal by: each run of the source makes its own."""
        return cls.__name__, cls.__size__, cls.__of__, [*cls.__fields__.items()]

    def __eq__(cls, other):
        return cls is other or isinstance(other, Type) and cls.__key__() == other.__key__()

    def __hash__(cls):
        return hash(cls.__name__)

    def __bool__(cls):
        return True

    def __len__(cls):
        if not cls.__of__:
            raise AsmError(f"'{cls}' has no len()")
        return cls.__count__

    def __own__(cls):
        """The class, which has to be one that can be in memory."""
        if cls in (Struct, Union):
            raise AsmError(f"expected a class of '{cls}', not '{cls}' itself")
        return cls

    def __getitem__(cls, index):
        raise AsmError(f"class '{cls}' is not subscriptable")

    def __mul__(cls, count):
        """An array, which an array is a part of."""
        if isinstance(count, Later):
            return NotImplemented
        try:
            count = int(operator.index(count))
        except TypeError:
            return NotImplemented
        if count < 0:
            raise AsmError(f"negative count {brief(count)}")
        cls.__own__()
        of, count = cls.__of__ or cls, count * (cls.__count__ if cls.__of__ else 1)
        if (id(of), count) not in ARRAYS:
            ARRAYS[id(of), count] = Type(f"{of} * {count}", (Array,), {
                "__size__": of.__size__ * count, "__fields__": of.__fields__, "__of__": of, "__count__": count})
        return ARRAYS[id(of), count]

    __rmul__ = __mul__

    def __str__(cls):
        return cls.__name__

    __repr__ = __str__

    def __call__(cls, /, *args, **named):
        """An object. A list makes an array of them."""
        args, named = frozen(args), frozen(named)
        if laters((args, named)):
            return calculated(made, cls, args, named)
        cls.__own__()
        if named and (cls.__of__ or issubclass(cls, int)):
            raise AsmError(f"{cls} got an unexpected keyword argument '{next(iter(named))}'")
        if cls.__of__:
            if len(args) != 1:
                raise AsmError(takes(f"{cls}", 1, len(args), "list"))
            items = cls.__of__.__all__(args[0])
            if len(items) != cls.__count__:
                raise AsmError(takes(f"{cls}", cls.__count__, len(items), "value"))
            return tuple.__new__(cls, map(cls.__of__.__one__, items))
        if len(args) == 1 and not named and cls.__several__(plain(args[0])):
            items = cls.__all__(args[0])
            return tuple.__new__(cls * len(items), map(cls.__one__, items))
        return cls.__filled__(args, named)

    def __several__(cls, value):
        """Whether a value is a list of values. For a structure, a tuple is
        one value."""
        if is_object(value):
            return isinstance(value, Array)
        return isinstance(value, (list, range)) or issubclass(cls, int) and isinstance(value, (tuple, bytes))

    def __all__(cls, value):
        """The values in a list, and in the lists in it."""
        value = plain(listed(value))
        return [one for v in value for one in cls.__all__(v)] if cls.__several__(value) else [value]

    def __one__(cls, value):
        """The object for one value in an array or in a structure."""
        if is_object(value) and not issubclass(cls, int):
            if type(value) == cls:
                return value
            if not cls.__of__:
                raise AsmError(f"expected '{cls}', not '{type(value)}'")
        if cls.__of__:
            return cls(value)
        return cls.__filled__(value if isinstance(value, tuple) and not issubclass(cls, int) else (value,), {})

    def __filled__(cls, args, named):
        """The object with these values."""
        if issubclass(cls, int):
            if len(args) != 1:
                raise AsmError(takes(f"{cls}", 1, len(args), "value"))
            value, bits = number(plain(args[0]), None), 8 * cls.__size__
            low = -(1 << bits - 1) if cls.__signed__ else 0
            if not low <= value < low + (1 << bits):
                raise AsmError(f"{cls} must be in range({low}, {low + (1 << bits)}), not {brief(value)}")
            return int.__new__(cls, value)
        fields, union = cls.__fields__, issubclass(cls, Union)
        given = dict(zip(fields, args))
        for name, value in named.items():
            if name not in fields:
                raise AsmError(f"{cls} got an unexpected keyword argument '{name}'")
            if name in given:
                raise AsmError(f"{cls} got multiple values for argument '{name}'")
            given[name] = value
        missing = [name for name in fields if name not in given]
        most = min(1, len(fields)) if union else len(fields)
        if len(args) > most or len(given) > most or missing and not named and len(given) < most:
            raise AsmError(takes(f"{cls}", most, max(len(args), len(given)), "value"))
        if missing and not union:
            raise AsmError(f"{cls} missing required argument: '{missing[0]}'")
        found = {}
        for name, value in given.items():
            try:
                found[name] = fields[name][1].__one__(value)
            except AsmError as e:
                raise AsmError(e.text if e.text.startswith("field '") else f"field '{cls}.{name}': {e.text}") from None
        if union:
            return cls.__read__(b"".join(map(bytes, found.values())).ljust(cls.__size__, b"\0"))
        return tuple.__new__(cls, [found[name] for name in fields])

    def __read__(cls, data):
        """The object that these bytes are."""
        if issubclass(cls, int):
            return int.__new__(cls, int.from_bytes(data, "little", signed=cls.__signed__))
        parts = cls.__fields__.values()
        if cls.__of__:
            parts = [(i * cls.__of__.__size__, cls.__of__) for i in range(cls.__count__)]
        return tuple.__new__(cls, [kind.__read__(data[at : at + kind.__size__]) for at, kind in parts])


ARRAYS = {}  # each class of arrays, by the id of that of the elements, since two can be equal, and how many they are


def made(cls, args, named):
    """What a class makes of values that are known now."""
    return cls(*args, **named)


def is_object(value):
    """Whether a value is an object of one of these classes."""
    return isinstance(type(value), Type)


class Number(int, metaclass=Type):
    """An object of uint8 and its like: an int that knows how many bytes it
    has."""

    __slots__ = ()
    __size__, __fields__, __of__, __signed__ = 0, {}, None, False

    def __bytes__(self):
        return int.to_bytes(self, type(self).__size__, "little", signed=type(self).__signed__)


class Group(tuple, metaclass=Type):
    """An object of a structure or an array. It is equal to a tuple of the
    same values."""

    __slots__ = ()
    __size__, __fields__, __of__ = 0, {}, None

    def __getattribute__(self, name):
        if name[:2] == "__":
            return tuple.__getattribute__(self, name)
        fields = [*type(self).__fields__] if not type(self).__of__ else []
        if name not in fields:
            raise NoField(f"'{type(self)}' has no field '{name}'")
        return self[fields.index(name)]

    def __setattr__(self, name, value):
        raise AsmError(f"cannot change '{name}' of '{type(self)}'")

    def __bytes__(self):
        return b"".join(map(bytes, self))

    def __values__(self):
        """Its values as the source has them in the parentheses of a class."""
        return f"({self.__text__()}{',' * (len(self) == 1)})"

    def __text__(self):
        return ", ".join(v.__values__() if isinstance(v, Group) else str(v) for v in self)

    def __repr__(self):
        return f"{type(self)}({self.__text__()})"


class Struct(Group):
    """A structure is a class of this: class Enemy(Struct), with a line such
    as x: uint8 for each field."""

    __size__ = 0


class Union(Group):
    """The same with all fields at one place. Its object has what each of
    them makes of the same bytes."""

    __size__ = 0

    def __bytes__(self):
        return max(map(bytes, self), key=len, default=b"")

    def __values__(self):
        return repr(self)

    def __repr__(self):
        size, name, value = max(((size_of(v), name, v) for name, v in zip(type(self).__fields__, self)), key=operator.itemgetter(0))
        return f"{type(self)}({name}={value!r})"


class Array(Group):
    """Several objects of a class, one after the other."""

    __size__ = 0

    def __eq__(self, other):
        return tuple.__eq__(self, tuple(other) if isinstance(other, list) else other)

    def __ne__(self, other):
        return not self == other

    __hash__ = tuple.__hash__

    def __values__(self):
        return f"[{self.__text__()}]"

    def __repr__(self):
        return f"{type(self).__of__}({self.__values__()})"


NUMBERS = {name: Type(name, (Number,), {"__slots__": (), "__size__": bits // 8, "__signed__": name[0] == "i"})
           for bits in range(8, 65, 8) for name in (f"int{bits}", f"uint{bits}")}
globals().update(NUMBERS)
UNITS = {1: NUMBERS["uint8"], 2: NUMBERS["uint16"]}  # the class of the numbers in a .byte and in a .word


# ---- Symbols: addresses that know what is there


class Spot(int):
    """A number that leads to what is at a place. Enemy.size is one: the
    offset of a field. of and step say what it was made from: a Label, a
    class, another Spot or a text, and what was added to that."""

    __iter__ = None  # or Python would try one index after the other
    __guessed__ = False  # whether how many there are is not known yet

    def __new__(cls, value, held=None, of=None, step=""):
        self = super().__new__(cls, value)
        self.__held__, self.__of__, self.__step__ = held, of, step
        return self

    @property
    def __type__(self):
        """The class of what is there, or None."""
        return self.__held__

    @property
    def __title__(self):
        """How the source can write it."""
        of, step = self.__of__, self.__step__
        name = of.__title__ if isinstance(of, Spot) else of.name or ":" if isinstance(of, Label) else str(of)
        return f"{name}{step:+d}" if isinstance(step, int) else name + step

    def __part__(self, offset, held, step):
        """What is some bytes further on."""
        return Spot(int(self) + offset, held, self, step)

    def __getattribute__(self, name):
        if name[:2] == "__":
            return int.__getattribute__(self, name)
        fields = self.__type__.__fields__ if self.__type__ else ()
        if name not in fields:
            raise NoField(f"'{self.__title__}' has no field '{name}'")
        return self.__part__(*fields[name], f".{name}")

    def __getitem__(self, index):
        if isinstance(index, Later):
            return calculated(operator.getitem, self, index)
        held = self.__type__
        if not held or not held.__of__:
            raise AsmError(f"symbol '{self.__title__}' is not subscriptable")
        try:
            index = operator.index(index)
        except TypeError:
            raise AsmError(f"array indices must be integers, not {described(index)}") from None
        if not -held.__count__ <= index < held.__count__ and not self.__guessed__:
            raise IndexError("list index out of range")
        at = index if index >= 0 else index + held.__count__
        return self.__part__(at * held.__of__.__size__, held.__of__, f"[{index}]")

    def __len__(self):
        held = self.__type__
        if not held or not held.__of__:
            raise AsmError(f"symbol '{self.__title__}' has no len()")
        return held.__count__


class Symbol(Spot):
    """An address that knows what is there, and the segment that it is in.
    To Python it is a number."""

    def __new__(cls, value=None, place=None, held=None, of=None, step=""):
        if place is None:
            raise AsmError("cannot make a 'Symbol': only the names of the source are")
        self = super().__new__(cls, value, held, of, step)
        self.__place__ = place
        return self

    @property
    def __type__(self):
        label = self.__label__
        return label.type if label else self.__held__

    @property
    def __label__(self):
        """The Label that it is the address of, or None."""
        return self.__of__ if isinstance(self.__of__, Label) else None

    @property
    def __guessed__(self):
        content = self.__label__ and self.__label__.content
        return content is not None and content.guessed

    def __part__(self, offset, held, step):
        return Symbol(int(self) + offset, self.__place__, held, self, step)

    def __add__(self, other):
        if isinstance(other, Symbol):
            raise AsmError("cannot add two addresses")
        return self.__part__(int(other), None, int(other)) if isinstance(other, int) else NotImplemented

    __radd__ = __add__

    def __sub__(self, other):
        if isinstance(other, Symbol):
            if self.__place__.xram != other.__place__.xram:
                raise AsmError(f"cannot subtract '{other.__title__}' from '{self.__title__}': they are in different memories")
            return int(self) - int(other)
        return self.__part__(-int(other), None, -int(other)) if isinstance(other, int) else NotImplemented

    def __bytes__(self):
        """What was assembled there."""
        if not isinstance(self.__place__, Section):
            raise AsmError(f"symbol '{self.__title__}' has no bytes")
        return self.__place__.assembled(int(self), size_of(self), self.__title__)


class Segment(Symbol):
    """The address of a .segment, a .region or an .overlay, and RAM and XRAM.
    After a dot is what is in it."""

    def __new__(cls, place):
        return super().__new__(cls, place.start, place)

    @property
    def __title__(self):
        return self.__place__.path

    def __getattribute__(self, name):
        if name[:2] == "__":
            return int.__getattribute__(self, name)
        found = self.__place__.member(name)
        if found is None:
            raise NoField(f"{self.__place__.title} has no attribute '{name}'")
        return found.value

    def __bytes__(self):
        return bytes(Copy(self.__place__))


def size_of(value):
    """What sizeof() says of a value."""
    if isinstance(value, Segment):
        return value.__place__.size
    if isinstance(value, Type):
        return value.__size__
    if is_object(value):
        return type(value).__size__
    if isinstance(value, Symbol) and value.__label__:
        return value.__label__.length
    if isinstance(value, Spot) and value.__type__:
        return value.__type__.__size__
    raise AsmError(f"{described(value)} has no size")


def class_of(value):
    """What raw.type asks about a value. Plain bytes, which a .byte has or
    a uint8 * n has room for, can be anything."""
    held = value.__type__ if isinstance(value, Spot) else None
    label = value.__label__ if isinstance(value, Symbol) else None
    line = label and label.content
    if label and held == UNITS[1]:
        return held if line else None
    return held if not held or held.__of__ != UNITS[1] or line and not line.reserved else None


def has_size(value):
    """What raw.sized asks about a value."""
    try:
        return size_of(value) is not None
    except AsmError:
        return False


def placed(place, held):
    """What val() says to a function: the address, with this class."""
    if isinstance(place, Symbol):
        return place.__part__(0, held, "")
    return Symbol(number(place, None), MEMORIES["RAM"].__place__, held, MEMORIES["RAM"], number(place, None))


def val(*_):
    """What a source has for the val() of the emulator, but in the arguments
    of a function that takes a raw: see placed()."""
    raise AsmError("val() is for the emulator: no program runs here")


CLASSES = {**NUMBERS, "Struct": Struct, "Union": Union, "Symbol": Symbol}  # those that a source has


# ---- Places


class Memory:
    """RAM or XRAM, which all places are in."""

    kind = "segment"
    start, size = 0, 0x10000
    within = None

    def __init__(self, name):
        self.path = self.title = name
        self.xram = name == "XRAM"

    def member(self, name):
        return None

    def run(self):
        raise AsmError(f"{self.title} has no bytes of its own")


MEMORIES = {name: Segment(Memory(name)) for name in ("RAM", "XRAM")}


class Copy:
    """bytes(castle): the bytes of a Place. The layout asks again and again
    how many they are, so they are only made for what needs them. An AsmError
    if they are not one run from the address of it on."""

    __slots__ = ("place", "segments")

    def __init__(self, place):
        self.place = place
        self.segments = place.run()

    def __len__(self):
        return sum(segment.data for segment in self.segments)

    def __bytes__(self):
        for segment in self.segments:
            segment.program._note_copy(self.place, segment.program._keeper)
            if segment.busy:
                raise AsmError(f"{self.place.title} contains its own bytes")
        return b"".join(segment.content for segment in self.segments)


DEFINED_OTHERWISE = "{} is already defined with other arguments {}"


class PlaceLine:
    """A .segment, .overlay or .region with arguments. given has, by each
    word, the value as read, its position and its text; options the values of
    those that are expressions."""

    __slots__ = ("block", "where", "scope", "given", "options")

    def __init__(self, block, where, scope, given):
        self.block = block  # the Optional that it is in, or None
        self.where = where
        self.scope = scope
        self.given = given
        self.options = {}

    @property
    def counts(self):
        """Whether it is in the program."""
        return not self.block or self.block.used

    def names(self):
        """The places that it names."""
        return [*([self.given["in"][0]] if "in" in self.given else ()), *self.given.get("holds", ((),))[0]]

    def words(self):
        """What it says, as written."""
        return {word: text for word, (_, _, text) in self.given.items()}


class Place(Node):
    """A .segment, an .overlay or a .region. Its value is a Segment.

    With an at= or end= it lies where that says. In a Region, or in an
    Overlay that has a place itself, a Section or a Region without one lies
    behind the one before it, and an Overlay at the start. An Overlay that is
    in neither and has neither is free: its parts lie where they say, or it
    is one of the whole machine, and it is where the bytes of them are."""

    free = False
    is_room = False  # whether it only reserves room

    def __init__(self, name, where, scope, block=None):
        self.given_name = name  # None for the lines after an .org, and for those before any .segment
        self.block = block  # the Overlay whose block its line is in, or None
        self.where = where
        self.scope = scope
        self.opened = False  # whether a line defines it, and not only an .in names it
        self.lines = []  # each PlaceLine about it
        self.given = {}  # from the one that counts, as options
        self.options = {}
        self.holder = None  # the Overlay or Region that it is in
        self.parts = []  # what is in it
        self.flow = self.apart = ()  # of those, the ones that follow one another, and the others
        self.reaching = ()  # of the others, those that it has to reach: their end does not come from its own
        self.chain = ()  # the Sections that lie with it, one after the other, also those of Regions in the flow
        self.start = 0
        self.size = 0
        self.needs = 0  # the size without what size= adds
        self.bulk = 0  # of a Section, how many bytes its lines have
        self.values = []  # the Sections whose bytes its bytes() are
        self.users = []  # each .byte with those bytes, and the Section or the Asset it is in; or a Where of Python that had them, and None

    @property
    def name(self):
        return self.given_name or f"org_{self.option('at', self.start):04X}"

    @property
    def path(self):
        """Its name from outside of every block."""
        return f"{self.block.path}.{self.name}" if self.block else self.name

    @property
    def memory(self):
        """RAM or XRAM, if its line has that in an in=, or None."""
        name = self.given["in"][0] if "in" in self.given else None
        return name if name in MEMORIES else None

    @property
    def xram(self):
        """Whether it is in extended RAM, as its line says or what it is in."""
        if self.memory:
            return self.memory == "XRAM"
        return self.holder is not None and self.holder.xram

    def member(self, name):
        """What the source calls by a name after its own and a dot, or None."""
        return None

    def counting(self):
        """The PlaceLines in the program, without those that say nothing if
        another says something."""
        lines = [line for line in self.lines if line.counts]
        return [line for line in lines if line.given] or lines[:1]

    def take(self, line):
        """Makes a PlaceLine the one that counts."""
        self.where, self.scope, self.given, self.options = line.where, line.scope, line.given, line.options

    @property
    def title(self):
        """What a message calls it."""
        return f"{self.kind} '{self.path}'" if self.named else "segment without a name"

    @property
    def named(self):
        """Whether the source gives it a name, or an address with an .org."""
        return bool(self.given_name or self.options)

    @property
    def value(self):
        return Segment(self)

    @property
    def end(self):
        return self.start + self.size

    @property
    def reach(self):
        """From where to where there is something of it. What is free is where its bytes are, and can have room elsewhere."""
        spans = [(self.start, self.end), *(part.reach for part in self.parts if part.size and self.free)]
        return min(start for start, _ in spans), max(end for _, end in spans)

    @property
    def vacant(self):
        """How many bytes of room there are in its segments."""
        return sum(s.needs - s.data for s in self.values)

    def sized(self):
        """The values that its size comes from: its size=, or an at= and an end=, or else what those of its parts are made of."""
        words = ["size"] if "size" in self.options else self.own if len(self.own) == 2 else []
        return [self.options[word] for word in words] or [value for part in self.parts for value in part.sized()]

    @property
    def own(self):
        """The words of its line that say where it lies."""
        return [word for word in ("at", "end") if word in self.options]

    @property
    def alone(self):
        """Whether it lies in nothing that has a place."""
        return self.holder is None or self.holder.free

    @property
    def flows(self):
        """Whether it lies behind the one before it in what holds it."""
        return not self.alone and not self.own and not isinstance(self, Overlay)

    @property
    def turns(self):
        """Whether its parts do not just follow one another."""
        return any(not part.flows for part in self.parts)

    @property
    def root(self):
        """What it lies in one piece with."""
        return self.holder.root if self.flows else self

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
        """Every Section in it."""
        for part in self.parts:
            yield from part.segments()

    def keepers(self):
        """The places whose bytes() have its bytes: itself and what it is in,
        up to an Overlay, which keeps its own."""
        for place in self.around():
            yield place
            if isinstance(place, Overlay):
                return

    @property
    def symbols(self):
        """What its place depends on."""
        return [self.options[word] for word in self.own] + ([] if self.alone else [self.holder])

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
        """This or the nearest place around it whose line has an init=, or
        None."""
        if "init" in self.given:
            return self
        return next(filter(None, (outer and outer.says() for outer in (self.holder, self.block))), None)

    @property
    def said(self):
        """What that init= says: rom, bytes, none, or None without one."""
        place = self.says()
        return place.given["init"][0] if place else None

    def option(self, name, default=None):
        """The number that it was given for a word. Program._check_place()
        reports one that is none."""
        with contextlib.suppress(Exception):
            return number(self.options[name].value, None)
        return default

    @property
    def align(self):
        return max(self.option("align", 1), 1)

    def up(self, start):
        """The first address from one on that its align= allows."""
        return -(-start // self.align) * self.align

    def leads_to(self):
        """Where it begins with the sizes and addresses of the moment."""
        if "at" in self.options:
            return self.up(self.option("at", self.start))
        end = self.option("end")
        if end is not None:
            return self.begins(end)
        return self.start if self.own or self.alone else self.up(self.holder.start)

    def begins(self, end):
        """Where it begins to end at an address, or as little before that as
        each align= in it asks for."""
        start = end - (self.option("size") or 0)
        if "size" not in self.options:
            start = min([end - self.bulk, *(end - part.size if part.own else part.begins(end) for part in self.apart)])
            for part in reversed(self.flow):
                end = part.begins(end)
                start = min(start, end)
        return start // self.align * self.align

    def fixed(self):
        """The size that it was given: size=, or what lies between at= and
        end=."""
        if len(self.own) == 2:
            return self.option("end", 0) - self.up(self.option("at", 0))
        return self.option("size")

    def put(self, start):
        """Lays it from an address on, and what is in it. It reaches as far as that, if no end= holds it."""
        self.start = start
        for part in self.flow:
            part.put(part.up(start))
            start = part.end
        for part in self.apart:
            part.put(part.leads_to())
        self.needs = max([start - self.start, self.bulk, *(part.size for part in self.apart)])
        size = self.fixed()
        self.size = max([self.needs, *(part.end - self.start for part in self.reaching if part.size)]) if size is None else size

    def run(self):
        """The Sections with its bytes, as they lie in memory. An AsmError
        if those are not one run that begins at its address."""
        if not self.placed:
            raise Broken
        found = self.spans()
        other = next((p for p in self.overlays() if any(s.data for s in p.segments())), None)
        if not found and other:
            raise AsmError(f"{self.title} has no bytes of its own: they are in {other.title}")
        if found and found[0][0] != found[-1][0]:
            other = next(segment for xram, _, _, segment in found if xram)
            raise AsmError(f"{self.title} is not one run of bytes: {found[0][3].title} is in RAM and {other.title} in extended RAM")
        at = self.start
        for xram, start, end, _ in found:
            if start != at:
                low = min(start, at)
                room = next((s for s in self.values if s.xram == xram and s.start <= low < s.end), None)
                what = "gap" if start > at else "overlap"
                if room and start > at:
                    what = f"{room.title} {'is room' if low < room.start + room.bulk else 'is not full'}"
                raise AsmError(f"{self.title} is not one run of bytes: {what} at ${low:04X}")
            at = end
        return [*dict.fromkeys(segment for *_, segment in found)]

    def spans(self):
        """The runs of its bytes as they lie in memory, each with whether it
        is in extended RAM, its first address, the one after its last and its
        Section."""
        found = ((s.xram, s.start + at, s.start + at + size, s) for s in self.values for at, size in s.runs)
        return sorted(found, key=operator.itemgetter(0, 1))

    def overlays(self):
        """The Overlays in it, without those in them."""
        for part in self.parts:
            yield from [part] if isinstance(part, Overlay) else part.overlays()

    @property
    def placed(self):
        """Whether the source says where it goes. If not, that is reported,
        and its address means nothing."""
        return bool(self.own) or not self.alone and self.holder.placed

    def limit(self):
        """The address that it has to end at, or None. What begins in zero
        page stays there, unless it was given a size= or max=: the stack
        comes after it."""
        low = self.alone and not (self.free or self.by_end or self.xram) and self.fixed() is None and 0 <= self.start < 0x100
        return self.option("max", 0x100 if low else None)

    def room(self):
        """The addresses that it can fill as it grows, each None without a
        limit."""
        size, high, low = self.fixed(), [self.limit()], [self.start]
        if size is not None:
            high.append(self.start + size)
        elif self.own == ["end"]:
            high, low = [self.option("end")], [self.option("min")]
        if self.flows:
            left = self.holder.left() if isinstance(self, Region) else None
            high.append(None if left is None else self.end + left)
        elif not self.alone:
            first, last = self.holder.room()
            others = [p for p in self.holder.parts if p.size and p is not self and not self.shares_with(p)]
            if self.own == ["end"]:
                low += [first, *(p.end for p in others if p.end <= self.start)]
            else:
                high += [last, *(p.start for p in others if p.start >= self.end)]
                if self.by_end:  # what holds it grows down with it
                    low = [first]
        low = max((n for n in low if n is not None), default=None)
        return None if low is None else self.up(low), min((n for n in high if n is not None), default=None)

    def used(self):
        """How many bytes of that room it has."""
        return self.needs

    def left(self):
        """How many bytes it can still grow, or None if it has no limit but
        what lies next to it."""
        low, high = self.room()
        return None if low is None or high is None else high - low - self.used()

    @property
    def by_end(self):
        """Whether an end= holds it, its own or that of what it is in, so that it grows down."""
        return self.own == ["end"] and "size" not in self.options or not self.own and not self.alone and self.holder.by_end

    def shares_with(self, other):
        """Whether two Overlays take turns: both begin, or end, at one
        address."""
        def anchor(place):
            return ("end", place.option("end")) if "end" in place.options else ("start", place.start)

        return isinstance(self, Overlay) and isinstance(other, Overlay) and anchor(self) == anchor(other)

    def contents(self):
        """The end of a message: what fills it."""
        parts = [part for part in self.parts if part.size]
        if any(isinstance(part, Overlay) for part in parts):
            largest = max(parts, key=lambda p: p.size)
            return f" (largest {largest.kind} '{largest.name}')"
        return f" ({', '.join(f'{p.name} {p.size}' for p in parts)})" if len(parts) > 1 else ""


class Region(Place):
    """An area of memory, in RAM or in extended RAM."""

    kind = "region"

    def used(self):
        """What takes turns counts once, and a region in it has all of its
        bytes."""
        used = last = 0
        for start, end in sorted((part.start, part.end) for part in self.parts):
            used += max(end - max(start, last), 0)
            last = max(last, end)
        return used


class Rest(Region):
    """RAM, from $0200 to $FEFF, or extended RAM, from $0000 to $FFFF, for
    the segments and regions that say no place. They lie one after the other
    in the first free room that is large enough for all."""

    placed = True

    def __init__(self, places, memory):
        super().__init__(None, None, None)
        self.places = places  # all of the program
        self.given = {"in": (memory, None, memory)}
        self.behind = ()  # the ones with an at= or end= that leads to an address in this one, which move with it

    @property
    def name(self):
        return self.memory

    title = name

    def room(self):
        return None, None

    def rooms(self):
        """The start and the end of each free room, and how much too large
        what is in this is for it."""
        start, last = (0, 0x10000) if self.xram else (DEFAULT_ADDRESS, RAM_END)
        others = [p for p in self.places if p.alone and p.size and p.xram == self.xram and not p.free and p is not self
                  and p not in self.behind]
        for place in [*sorted(others, key=lambda p: p.start), None]:
            end = max(start, min(place.start, last) if place else last)
            self.put(start)
            yield start, end, self.end - end
            start = max(start, place.end) if place else last

    def leads_to(self):
        *_, last = rooms = [*self.rooms()]
        return next((start for start, _, over in rooms if over <= 0), last[0])


class Overlay(Place):
    """What the program loads together. The names of its block are in inner."""

    kind = "overlay"

    def __init__(self, *args, **more):
        super().__init__(*args, **more)
        self.inner = None  # the Scope of its block
        self.places = {}  # the Places of its block, by name
        self.every = []  # the Sections in it, also those of the regions and overlays in it

    def member(self, name):
        return self.inner.member(name) if self.inner else None

    @property
    def free(self):
        return self.alone and not self.own

    @property
    def init(self):
        """What is true of all the contents in it: rom or bytes, None for
        some of each, and none without any."""
        words = {s.init for s in self.every if s.data} or {"none"}
        return words.pop() if len(words) == 1 else None

    @property
    def at_start(self):
        """Whether the ROM loads bytes of it, or of what is in it."""
        return any(s.loaded and s.data for s in self.every)

    def put(self, start):
        if not self.free:
            super().put(start)
            return
        # It is where the program loads its bytes, if it has some.
        found = self.spans()
        found = [run for run in found if run[0] == self.xram] or found
        spans = [run[1:3] for run in found] or [(part.start, part.end) for part in [part for part in self.parts if part.size] or self.parts]
        self.start = min((start for start, _ in spans), default=0)
        self.needs = max((end for _, end in spans), default=0) - self.start
        self.size = self.option("size", self.needs)

    @property
    def placed(self):
        return all(part.placed for part in self.parts) if self.free else super().placed

    @property
    def symbols(self):
        return self.parts if self.free else super().symbols


class Section(Place):
    """Lines that lie one after the other."""

    kind = "segment"

    def __init__(self, *args, **more):
        super().__init__(*args, **more)
        self.values = [self]
        self.chain = (self,)
        self.program = self.scope.program
        self.program._segments.append(self)
        self.outermost = self.program._outermost  # of the run of the source that made it
        self.items = []
        self.loose = self.items  # those whose size can change
        self.changed = True  # whether a size did, since they were laid out
        self.laid = None  # from which address on that was
        self.made = None  # its content, once it is made for this layout
        self.mistakes = []  # the items that have none there, and why, if that is not reported already
        self.busy = False  # while they are made
        self.runs = []  # where it has bytes, each with how far that is behind its start and how many they are
        self.data = 0  # how many bytes it has; the rest of its size is room

    def sort(self):
        """Finds out whether it only reserves room, because an init= says so
        or no line has bytes, and what each .align is: room there and beside
        other room, and zeros anywhere else."""
        lines = [item for item in self.items if isinstance(item, (Instruction, Data, Align))]
        self.is_room = self.said == "none" or bool(lines) and all(isinstance(item, Align) or item.reserved for item in lines)
        for item in lines:
            if isinstance(item, Align):
                item.reserved = self.is_room
        for way in lines, reversed(lines):
            beside = False
            for item in way:
                if isinstance(item, Align):
                    item.reserved |= beside
                else:
                    beside = item.reserved

    @property
    def init(self):
        """What the init= of its line says, or else what is true of its
        contents. rom: the ROM loads the bytes before the program starts.
        bytes: the program loads them. none: there are none."""
        if self.is_room and "init" not in self.given:
            return "none"
        return self.said or ("bytes" if self.within else "rom")

    @property
    def there(self):
        """Whether the program has it: an .in only looks for it, but for
        the assembler's own."""
        return self.opened or self.path == OWN_SEGMENT

    @property
    def loaded(self):
        """Whether its bytes are there before the program starts."""
        return self.init == "rom"

    def segments(self):
        yield self

    def member(self, name):
        """A label in it."""
        home = self.block.inner if self.block else self.outermost
        found = home.names.get(name)
        return found if isinstance(found, Label) and found.place is self else None

    def assembled(self, start, size, name):
        """The bytes from one address on. name is what a message calls them."""
        out = bytearray()
        for item in self.items:
            low, high = max(item.addr, start), min(item.addr + item.size, start + size)
            if low < high:
                if item.reserved:
                    raise AsmError(f"symbol '{name}' is not one run of bytes: it is room at ${low:04X}")
                out += self.program._encode_item(item, self)[low - item.addr : high - item.addr]
        return bytes(out)

    def measure(self):
        if not self.changed:
            return
        self.runs, self.bulk = [], 0
        for reserved, items in itertools.groupby(filter(ITEM_SIZE, self.items), operator.attrgetter("reserved")):
            size = sum(map(ITEM_SIZE, items))
            if not reserved:
                self.runs.append((self.bulk, size))
            self.bulk += size
        self.data = sum(size for _, size in self.runs)

    @property
    def content(self):
        """Its bytes, without the room between them."""
        return self.program._bytes_of(self)

    def pieces(self):
        """The address and the bytes of each run."""
        content, at = self.content, 0
        for start, size in self.runs:
            yield self.start + start, content[at : at + size]
            at += size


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


DIRECTIVES = {}  # a dot word: its method and what reads its arguments
BLOCKS = {}  # a dot word that goes on to its .end: its method


@functools.lru_cache(None)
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
BRACKETS = re.compile(rf"{QUOTED}|[()\[\]{{}},:]|\bfor\b", re.ASCII)
SEVERAL = re.compile(r"\s*(\*?@?[A-Za-z_]\w*(?:\s*,\s*\*?@?[A-Za-z_]\w*)+)\s*=(?!=)\s*", re.ASCII)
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
      | (?<=[\w.])(?<!^)\s*(?:[-+*/%&|^]|//|\*\*|<<|>>)?=(?!=)
    )""", re.VERBOSE | re.ASCII)
ASSIGNS = r"(?:[-+*/%&|^@]|//|\*\*|<<|>>)?="
COMPOUND = re.compile(r"\s*(?:@|(?:def|class|for|if|while|with|try|async)\b)")
GOES_ON = re.compile(r"\s*(?:elif|else|except|finally)\b")
# An element and a colon, which Python takes for a note of its type and passes over.
BAD_ELEMENT = re.compile(rf"\s*(?!{KEYWORDS})([A-Za-z_]\w*(?:\.\w+|\[[^\[\]]*\])*\[[^\[\]]*\])(\s*):(?!.*(?<![=!<>])=(?!=))", re.ASCII)
CALL = re.compile(r"[A-Za-z_]\w*(?:\.[A-Za-z_]\w*)*(?=\()", re.ASCII)  # of a function, or an object of a class
# A label with a class after it looks as a field does, so it is none of these: see LABELLED.
NOT_PYTHON = re.compile(
    rf"""\s*(?:
        ; | @?: | @\w+: | (?!{KEYWORDS})\w+:\s*(?:$|;|\.\w|{OP})
      | (?P<op>\.\w+ | {OP}(?!\s*{ASSIGNS}|[(:]) | (?:{'|'.join(NUMBERS)})(?=\s*(?:[(*;]|$))
          | (?!{KEYWORDS})[A-Za-z_][\w.]*(?!\s*{ASSIGNS})(?=\s*(?:$|;)|\s+(?!{KEYWORDS})(?:[\w$\#"'@<>{{]|-\w|\*[\w(\[]|%[01])))
    )""", re.VERBOSE | re.ASCII)
# After the fields of a structure, a line that is an object or the room for one.
STRUCTURE = re.compile(r"\s*class\s+\w+\s*\(\s*(?:\w+\.)?(?:Struct|Union)\s*\)")
CONTENT = re.compile(rf"\s*(?!{KEYWORDS})[A-Za-z_][\w.]*\s*(?:[(*;]|$)", re.ASCII)
LABELLED = re.compile(rf"\s*(?!{KEYWORDS})\w+:{CONTENT.pattern}", re.ASCII)
PYTHON_PARTS = re.compile(
    r'''\#.*|"""|\'\'\'|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'|[()\[\]{}]''')


REGISTERS = ("a", "x", "y", "ax")
OWN = ("asm", "cycles", "error", "file", "print", "raw", "sizeof", "unsafe", "val", "warning")  # functions that a source has


def cannot_name(name, what="symbol"):
    """Why the program cannot have this name, or None. A name means one
    thing, and these mean something already."""
    kind = taken(name)
    return kind and f"cannot use {kind} '{name}' as a {what}"


# Python adds a few names for who types at its prompt, such as credits and help.
BUILTINS = {name: value for name, value in vars(builtins).items() if type(value).__module__ != "_sitebuiltins"}


def taken(name):
    """What a name is before the source defines anything, or None."""
    if keyword.iskeyword(name):
        return "keyword"
    if name.lower() in REGISTERS:
        return "register"
    if name in MEMORIES:
        return "segment"
    return "function" if name in OWN else "built-in" if name in BUILTINS or name in CLASSES else None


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
    with their values, or nothing."""
    holes = []
    opened = []
    for m in BRACKETS.finditer(text):
        if m[0] in (",", ":", "for"):
            if opened:
                opened[-1][1] = True
        elif m[0] in "([{":
            opened.append([m.start(), False, m[0]])
        elif m[0] in CLOSERS and opened:
            start, several, _ = opened.pop()
            if m[0] != "}" or several or not text[start + 1 : m.start()].strip():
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
                    read_place(".overlay", statement.text)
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
        m = SEVERAL.match(code, pos)
        if m:
            self.assign_several(n, code, m)
            return
        if self.is_python(n, code, pos):
            m = CALL.match(code, pos)
            if m and not keyword.iskeyword(m[0]):
                self.call(n, pos, code, m[0])
            else:
                self.python(n, pos)
            return
        if code[pos] == "(":
            text = self.whole(code, pos)
            self.add("_content", (text,), n, pos, pos, text)
            return
        m = WORD.match(code, pos)
        if not m:
            self.add("_fault", (self.bad_start(code[pos:]),), n, pos)
            return
        word = m[1]
        start, col = m.start(1), m.end()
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
            text = self.whole(code, start)
            self.add("_call", (word, text, col - start), n, start, start, text)

    def call(self, n, start, code, word):
        """A line that is an object of a class, or calls a function of
        Python: what the word before the ( is, only the Program knows. They
        end at the same line, but for brackets in comments and the like."""
        following = self.next
        text = self.whole(code, start)
        end, _ = self.python_end(n)
        if end == self.next:
            python = "\n".join(self.lines[n:end])[start:]
        elif is_expression(text):
            python = None
        else:
            self.next = following
            self.python(n, start)
            return
        self.add("_call", (word, text, len(word), python), n, start, start, text)

    def is_python(self, n, code, pos):
        """Whether a line without its comment is Python from pos on, or can
        be: see call()."""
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

    def assign_several(self, n, code, m):
        """a, b = value: a constant for each element of the value. With as
        many values after the = it is a line for each. Any other value is a
        constant without a name of its own, and the elements are taken from
        that."""
        names, start, col = WORDS.findall(m[1]), m.start(1), m.end()
        text = self.whole(code, col)
        rest = m[1].count(",", 0, m[1].find("*")) if "*" in m[1] else None
        try:
            if m[1].count("*") > 1:
                raise AsmError("multiple starred expressions in assignment")
            tokens = tokenize(text)
            parts = split(tokens, len(text))
            if rest is None and len(parts) == len(names) and all(part and part[0].text != "*" for part, _ in parts):
                found = [expression(*part) for part in parts]
            else:
                whole = f"{self.line + n * self.step} {m[1]}"  # which no name in a source is
                if tokens:
                    tokens = [Token("op", "(", 0, 0), *tokens, Token("op", ")", len(text), 0)]
                self.add("equ", ("@" + whole, expression(tokens, len(text), "=")), n, start, col, text)
                found = [Formula(((LOCAL, whole, 0),), lambda value, i=i: unpacked(value, len(names), rest)[i], 0, 0) for i in range(len(names))]
        except AsmError as e:
            self.add("_fault", (e.text, e.pos), n, start, col, text)
            found = [None] * len(names)
        for name, value in zip(names, found):
            self.add("equ", (name, value), n, start, col, text)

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
                lost = text if word in MORE_OPTIONS else ""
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
        # A label there is a field in a class.
        content = CONTENT if STRUCTURE.match(lines[n]) else None if re.match(r"\s*(?:@|class\b)", lines[n]) else LABELLED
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
            if content and content.match(lines[j]):
                return i, None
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
ASKED, FAILED = "asked before", "failed assert"  # what asked() and failed() are to the Python of a source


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

    def visit_ClassDef(self, node):
        """Tells Type the line of each field, also of one that is there twice."""
        lines = tuple(given_names(node))
        self.generic_visit(node)
        if node.bases:
            node.body.append(ast.fix_missing_locations(ast.copy_location(
                ast.Assign([ast.Name("__lines__", ast.Store())], ast.Constant(lines)), node)))
        return node

    def written(self, node):
        """The text of an expression, and of a longer one than a line as
        Python writes it."""
        if node.end_lineno > node.lineno:
            return ast.unparse(node)
        return self.lines[node.lineno - self.first].encode()[node.col_offset : node.end_col_offset].decode()

    def visit_Assert(self, node):
        test, checks = node.test, [ast.Assign([ast.Name("_asked before", ast.Store())], ast.Call(ast.Name(ASKED, ast.Load()), [], []))]

        def check(wrong, text, *values):
            call = ast.Call(ast.Name(FAILED, ast.Load()), [ast.Name("_asked before", ast.Load()), ast.Constant(text), *values], [])
            checks.append(ast.If(wrong, [ast.Expr(call)], []))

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
        return cut(calculated(repr, value).__decide__(str, "?"))
    return cut(repr(value))


def asked():
    """How many values the program was asked for so far."""
    return len(current._decisions) if current else 0


def failed(before, text, *values):
    """What an assert does that is not true. text has a {} for each value,
    and None is for an assert with a message of its own. If it asked for a
    value, which are all after the first ones, that can be a wrong guess, and
    the Python goes on, as with an error(). status is the status line of the
    emulator that a function around it has."""
    error = AssertionError(text.format(*map(shown, values)) if text else values[0])
    guesses = current and current._decisions[before:]
    if guesses:
        message = current._message("error", str(error), None, current._here())
        (current._optional or current).errors.append(message)
        current._excused += [(decision[0], message) for decision in guesses]
        return
    error.status = ""
    frame = sys._getframe(1)
    while frame and not error.status:
        for emu in reversed([v for v in frame.f_locals.values() if isinstance(v, Emu)]):
            with contextlib.suppress(ScriptError, OSError, ValueError):  # it may have ended
                error.status = error.status or emu._status()
        frame = frame.f_back
    raise error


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


def is_expression(text):
    try:
        return bool(read_value(text))
    except AsmError:
        return False


# -- What the Program reads when it comes to it, since { } can be in it


read_condition = functools.lru_cache(None)(read_value)


@functools.lru_cache(None)
def read_content(text):
    """The expression of a line that begins with a class."""
    parts = split(tokenize(text), len(text))
    if len(parts) > 1:
        raise AsmError(invalid_syntax(","), parts[0][1])
    return expression(*parts[0])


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
        raise AsmError(misread(text[pos:], f"{what}=", "a segment, a region or an overlay" if what == "holds" else "a symbol"), SPACE.match(text, pos).end())
    found = {}
    group = 1 if m[1] is not None else 2
    for n in NAMES.finditer(m[group]):
        at = m.start(group) + n.start()
        if n[0] in found:
            raise AsmError(f"duplicate '{n[0]}' in '{what}='", at)
        found[n[0]] = at
    return found


NUMBERS = "at", "end", "min", "max", "size", "align"
INITS = "rom", "bytes", "none"  # what an init= can say
# What the line of each kind of place can say, and what only one of them has: what lies in it in which order, and
# who can use and find what is loaded as one.
OPTIONS = *NUMBERS, "in", "init"
MORE_OPTIONS = {".segment": (), ".region": ("holds",), ".overlay": ("public", "sentinel", "is")}


def read_sentinel(text, pos):
    """What a sentinel= says: the name of the byte that tells whether the
    overlay is there, and the expression for its address."""
    name = text[pos:].strip()
    if not PATH.fullmatch(name):
        raise AsmError(misread(text[pos:], "sentinel=", "a symbol"), SPACE.match(text, pos).end())
    return name, expression(tokenize(text, pos), len(text), "sentinel=")


def read_place(word, text):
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
        if name not in (*OPTIONS, *MORE_OPTIONS[word]):
            raise AsmError(f"{word} got an unexpected keyword argument '{name}': it takes {', '.join(f'{o}=' for o in (*OPTIONS, *MORE_OPTIONS[word]))}"
                           if k else misread(part, ",", "an argument"), start)
        if name in given:
            raise AsmError(f"keyword argument repeated: {name}", start)
        start = SPACE.match(text, k.end()).end() if k else start
        shown = text[start:end].strip()
        value = True
        if name in ("holds", "public"):
            value = read_names(text[:end], k.end(), name)
        elif name == "in":
            value = shown
            if not PATH.fullmatch(value):
                raise AsmError(misread(value, "in=", "a region"), start)
        elif name in NUMBERS or name == "is":
            value = expression(tokenize(text[:end], k.end()), end, f"{name}=")
        elif name == "sentinel":
            value = read_sentinel(text[:end], k.end())
        elif name == "init":
            value = shown
            if value not in INITS:
                raise AsmError(f"'init=' must be 'rom', 'bytes' or 'none', not '{value}'", start)
        given[name] = value, start, shown
    if "is" in given and "sentinel" not in given:
        raise AsmError("'is=' not allowed without 'sentinel='", given["is"][1])
    return [m[1], given]


OWN_SEGMENT = "RP6ASM"  # the segment for the texts and the code of rp6asm.inc, which is there without a .segment


@functools.lru_cache(None)
def read_in(text):
    """The name of the segment of an .in."""
    if not PATH.fullmatch(text):
        raise AsmError(misread(text, ".in", "a segment"), 0)
    return text


class Argument:
    """An argument of a macro as written: its value, or the error of a text
    that is none, such as #5. name is for name=value, spread is whether it
    is a *list, and whole is the line up to its end."""

    __slots__ = ("name", "text", "pos", "value", "error", "spread", "whole")

    def __init__(self, text, pos, end, first):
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
            self.value = expression(tokenize(text[:end], self.pos), self.pos, f"{m[1]}=" if m else None if first else ",")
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
def read_arguments(text, at):
    """The Arguments from a position on."""
    return [Argument(text, pos, pos + len(part), pos == at) for pos, part in split_text(text, at)] if text[at:] else []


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
    if text[start] == "#":
        parts = split(tokenize(text, start + 1), len(text))
        if len(parts) > 1:
            raise AsmError(invalid_syntax(","), parts[0][1])
        return Operand("#", None, [expression(*parts[0], "#")])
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
        "segment")  # fmt: skip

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
        self.segment = self.program._segment
        self.start = len(self.segment.items)
        return self

    def __exit__(self, mistake, *_):
        self.program._fork = self.outer
        if not mistake and self.keep:
            self.items = self.segment.items[self.start :]
            self.room = Room()
            self.room.where = self.program._where
            self.segment.items.append(self.room)
            if self.program._optional:
                self.program._optional.items.append(self.room)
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
        elif s.method in ("_for_block", "_in_block"):
            found = defines(s.args[1])
        else:
            found = s.method not in ("byte", "word", "org", "align", "_asset_block", "_content", "assert_")
        if found:
            return True
    return False


# What a Program has a list of for the lines of an .optional block alone, until it is known whether they go in.
APART = "_uses", "_open", "_entered", "_unknown", "_touched", "_decisions", "_forks", "_assets", "_addressed", "_printed", "warnings"


class Optional:
    """An .optional block, which goes in only if it is used. made has a list
    for each of APART."""

    __slots__ = ("made", "items", "names", "errors", "used")

    def __init__(self):
        self.made = {name: [] for name in APART}
        self.items = []
        self.names = []  # what it defines: the dict that has the name, the name and the Node
        self.errors = []  # from error()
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


class Scope(Node):
    """What names mean in a part of the program: a .namespace, one turn of a
    .for, one use of a macro. env has Python's variables, names the program's
    names. One that is in neither is looked for in the parent. user is the
    Scope where a macro or a function is used."""

    __slots__ = (
        "program", "parent", "env", "names", "range", "ranges", "anonymous",
        "user", "outside", "depth", "prefix", "around", "before", "given", "turns", "in_string", "title", "public", "where")  # fmt: skip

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
        self.depth = user.depth + 1 if user else parent.depth if parent else 0  # in how many macros, functions and turns it is
        self.prefix = parent.prefix if parent and names is parent.names else "?"  # of its names in a -D, or ? where they are private
        self.around, self.before = None, 0  # the Scope whose : labels it sees too, and how many came before it
        self.given = None  # a macro's Given
        self.turns = (), None  # the names of a .for, and its list
        self.in_string = False  # whether its lines are from an asm()
        self.title = self.where = None  # of a .namespace or an .overlay, what a message calls it
        self.public = None  # the names that its public= have, each with its position and its Where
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
        return value.__symbol__ if isinstance(value, Later) else None if value is None else Known(value)

    def inner(self, env=None, names=None, around=None):
        """A Scope for a part of this one, which sees the @ and : labels of
        the Scope around it too, which is this one if none is given."""
        scope = Scope(self.program, self, env, names, None, self.outside)
        around = around or self
        scope.range.outer = around.range
        scope.around, scope.before = around, len(around.anonymous)
        return scope

    def end_locals(self, label):
        """Begins the Range of a Label."""
        self.range = self.ranges[label.name] = Range(self, label.name, self.ranges[None].outer)

    def levels(self):
        """The Scopes to look in, in order."""
        scope = self
        while scope:
            yield scope
            scope = scope.parent

    def find(self, name):
        """What a name stands for, and the Scope that has it."""
        scope = self
        while scope:
            if name in scope.env:
                value = scope.env[name]
                return value.__symbol__ if isinstance(value, Later) else Known(value), scope
            if name in scope.names:
                return scope.names[name], scope
            scope = scope.parent
        return None, None


class Macro(Node):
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
        super().__init__({**BUILTINS, **ASKING, ASKED: asked, FAILED: failed})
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


def unpacked(value, count, rest=None):
    """The elements of a value, for as many names. The one at rest has a *, and gets a list of all that the others leave."""
    try:
        values = list(value)
    except TypeError:
        raise AsmError(f"cannot unpack non-iterable {type(value).__name__} object", 0) from None
    if rest is not None and len(values) >= count - 1:
        end = len(values) - count + 1 + rest
        values[rest:end] = [values[rest:end]]
    if len(values) > count:
        raise AsmError(f"too many values to unpack (expected {count})", 0)
    if len(values) < count:
        raise AsmError(f"not enough values to unpack (expected {count}, got {len(values)})", 0)
    return values


def assign(target, value, env):
    """Gives the names of a .for their values, as Python's for does."""
    if isinstance(target, ast.Name):
        env[target.id] = value
        return
    for part, v in zip(target.elts, unpacked(value, len(target.elts))):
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


def sizeof(x):
    """Program.sizeof(), also where no program is being assembled."""
    return Later(Length(x.__symbol__.program, x)) if isinstance(x, Later) else size_of(x)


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

    @property
    def address(self):
        """The value as an address in RAM. One in extended RAM is an error."""
        running()._add_address(self.value)
        return self.value

    @property
    def type(self):
        """The class of what is at the address, which val() can say too, or
        None, also for plain bytes."""
        return self.value.__decide__(class_of, None) if isinstance(self.value, Later) else class_of(self.value)

    @property
    def sized(self):
        """Whether sizeof() tells how many bytes are at the address."""
        return self.value.__decide__(has_size, True) if isinstance(self.value, Later) else has_size(self.value)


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
            vars(module)["__builtins__"] = {**vars(builtins), **ASKING, "print": current._print, ASKED: asked, FAILED: failed}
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
        self._made_segments = []  # the Sections that have bytes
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
        self._last_segments = self._segments if again else []
        self._last_made = self._made if again else {}
        self._made = {}  # by the Scope and the lines that led there, the Scopes and Items made there
        self._twins = {}  # for each of those, the same one of the last run
        self._stand = object()  # another one when values change, None while they do
        self._where = None
        self._optional = None  # the .optional block that runs
        self._optionals = []  # all of them
        self._optional_of = {}  # by id, what is only in one: itself and its Optional
        self._weak = False  # whether the lines of a .weak run
        self._weak_names = {}  # by the id of the dict and the name, the first weak constant of it
        self._coming = set()  # the constants that a file defines further down, by the same as _weak_names
        self._waiting = []  # the weak ones that gave way to those: the dict, the name, itself and its Where
        self._gave_way_before = self._gave_way if again else {}
        self._gave_way = {}  # by id, each weak constant that came first, and the definition that replaces it
        self._late = []  # the Wheres of those that had a use by then, for which the source runs again
        for names, name, item in self._left if again else ():  # where Python asks for the last value
            names.setdefault(name, item)
        self._left = []  # the names of the blocks that are left out: the dict, the name and itself
        self._doubtful = []  # the Forks in those blocks that may give the program other names
        self._touched = []  # the macros and the Places that lines of the source name
        self._places = []  # every Section, Overlay and Region
        self._named = {}  # and those that have a name and are in no block, by it
        self._block = None  # the Overlay whose block runs
        self._loose = {}  # the Section for the lines before any .segment, by the Overlay of the block or None
        self._ins = []  # each .in of a block for a segment with no .segment in it yet: the name, the block, the Where, the Section
        self._segments = []  # every Section, also one with no more than constants, which has no place
        self._labelled = {}  # each that has labels, the one with the newest last, and the order of its Where
        self._began = -1  # the order of the Where of the .in, .asset, .overlay or .optional that runs, the innermost
        self._scopes = []
        self._collided = []  # each name with two meanings, or with one that is taken, and the Message
        self._python_names = {}  # by the id of an env and the name, the Where of the Python that made it
        self._scope = self._outermost = Scope(self)
        self._twins[self._outermost] = last
        self._segment = self._loose_segment()
        self._outermost.env.update(
            asm=self.asm, raw=raw, error=self._complain, warning=self._warn, unsafe=self._unsafe,
            cycles=self.cycles, sizeof=self.sizeof, print=self._print, file=self._contents, val=val, **CLASSES, **MEMORIES)
        self._assets = []
        self._addressed = []  # each value that Python got as a raw.address, after an Item with the Where
        self._uses = []
        self._open = []  # the Uses whose names are not all final
        self._entered = []  # each name of a Scope used outside of it: that Scope, the name, the path to it, the position, the Use and the Where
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
        self._answered = 0  # how many of them there were before the statement that runs
        self._running = True
        self.pieces = None  # (address, bytes) after build()
        self._files = {}  # and then the bytes of each asset, by its name
        self._clock = {}  # what cycles() needs, by Section, for the addresses of the moment
        self._making = set()  # the id of each Item whose bytes are made now
        self._keeper = None  # the Data that is made, with its Section or Asset, or the Where of Python that gets bytes: see Place.users
        self._printed = []  # what each print() got, and its Where
        self._outermost.prefix = ""
        self._given = set()  # each -D that is defined
        self._define_given(self._outermost)

    def _define_given(self, scope):
        """Defines what -D has for a Scope, before its first line."""
        for path, value in self._defines.items():
            name = path.rpartition(".")[2]
            if cannot_name(name):
                raise TypeError(cannot_name(name))
            if path == scope.prefix + name:
                constant = Constant(name, Known(kept(value)))
                self._given.add(path)
                constant.look()
                scope.names[name] = constant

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
            pos = pos.pos if isinstance(pos, (Node, Formula)) else pos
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
        (self._optional or self).errors.append(self._message("error", str(text), None, self._asked()))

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

    def _warn(self, text, where=None):
        """warning() in the Python of a source, and what else gives one."""
        self.warnings.append(self._message("warning", str(text), None, where or self._asked()))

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

    def _unnamed(self):
        """A new Section with no name."""
        segment = Section(None, self._where, self._scope, self._block)
        self._places.append(segment)
        self._limit(self._places)
        return segment

    def _loose_segment(self):
        """The Section for the lines before any .segment, here: in the
        program and in each overlay they are one Section."""
        if self._block not in self._loose:
            self._loose[self._block] = self._unnamed()
            self._loose[self._block].where = None  # that of its first line
        return self._loose[self._block]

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

    def _place_of(self, name, kind=Section, own=False):
        """The Place of a name. Outside of a block all of the program sees
        it. In a block it is the one of the nearest block that has the name,
        or with own, for a line that defines it, the one of this block. A new
        one belongs to this block. For an .in it is the one that the last run
        found to be the nearest, which can be further down."""
        block = self._block
        found = block and not own and (block.path, name) in self._in_levels
        level = self._in_levels[block.path, name] if found else None
        while found and block and block.path != level:
            block = block.block
        here = own or found
        place = (block.places if block else self._named).get(name) if here else self._place_named(name, block)
        if place is None and "." in name:  # only the block itself makes its places
            raise AsmError(f"segment '{name}' is not defined", 0)
        if place is None:
            other = None if here else self._scope.find(name)[0]
            if other is not None:
                raise AsmError(f"{self._titled(name, other)} is not a segment")
            if name == OWN_SEGMENT and not here:
                block = None
            place = kind(name, self._where, self._scope, block)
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

    def _add(self, item):
        return self._add_to(self._segment, item)

    def _add_to(self, segment, item):
        item.where, item.place = self._where, segment
        if isinstance(segment, Asset) and (not isinstance(item, Data) or item.reserved):
            self._lost.update([item.name] if isinstance(item, (Label, Constant)) and item.name else ())
            raise AsmError(ONLY_DATA)
        segment.items.append(item)
        if self._optional:
            self._optional.items.append(item)
        self._limit(segment.items)
        return item

    def _end_labels(self, depth=0):
        """Marks where the labels end that came since the statement that
        runs, and have this depth or more."""
        began = self._where.order
        for segment, last in reversed(self._labelled.items()):
            if last <= began:
                break
            self._add_to(segment, Mark(began, depth))

    def _leave(self):
        """Marks where the labels of this block end because a line begins
        another segment."""
        if self._labelled.get(self._segment, -1) > self._began:
            self._add_to(self._segment, Mark(self._began))

    def _new_label(self, name, offset=0):
        label = self._add(Label(name, offset, self._home(name).depth))
        self._labelled.pop(self._segment, None)
        self._labelled[self._segment] = self._where.order
        return label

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
        value = value.__symbol__ if isinstance(value, Later) else value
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
        if any(a is UNKNOWN or formula.function and isinstance(a, Later) for a in answers):
            if formula.function is None:
                use.guess = UNKNOWN if formula.plus else use.symbols[0].guess
                return use
            if any(s is MISSING and ref[0] == CALLED for s, ref in zip(use.symbols, formula.refs)):
                return use
            functions = [a for a in answers if hasattr(a, "__code__") and a not in ASKING.values()]
            named = any(isinstance(s, Scope) for s in use.symbols)
            if functions or named:
                # A function of the source runs once, now. What is done with a namespace is to
                # ask it for names, which a Use of it can answer.
                views = [self._view(s, ref, use) if a is UNKNOWN else a for s, a, ref in zip(use.symbols, answers, formula.refs)]
                try:
                    use.answer = use.guess = use.calculate([self._for_python(a) for a in views] if functions else views)
                    return use
                except NotYet:  # those of the assembler itself can also run later
                    if named or any(getattr(f, "__self__", None) is not self for f in functions):
                        raise
            # It is worked out later, but with what Python has now.
            guesses = [s.guess for s in use.symbols]
            if any(isinstance(g, Type) or isinstance(g, Later) and expected_class(g) for g in guesses):
                with contextlib.suppress(Exception):
                    use.guess = use.calculate([
                        self._view(s, ref, use) if g is UNKNOWN else g for s, g, ref in zip(use.symbols, guesses, formula.refs)])
            use.symbols = [
                s if a is UNKNOWN else a.__symbol__ if isinstance(a, Later) else as_symbol(a) for s, a in zip(use.symbols, answers)]
            return use
        use.answer = use.guess = use.calculate(answers)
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
        """The value, but for the bytes() of a place its bytes: zlib takes
        nothing else. What a name from further down is only the end of this run
        shows."""
        if not isinstance(value, Later):
            return value
        symbol = value.__symbol__
        if self._is_copy(symbol):
            return self._decide(symbol, as_bytes, b"")
        key = id(self._where), getattr(symbol, "name", None)
        if isinstance(symbol, Use) and key not in self._not_yet and any(s is MISSING for s in symbol.symbols):
            self._not_yet.add(key)
            self._decisions.append((symbol, as_bytes, None, self._here()))
        return value

    def _is_copy(self, symbol):
        """Whether a value is a bytes() and no more than that."""
        symbol = self._meant(symbol)
        if isinstance(symbol, Use):
            return symbol.formula.copies
        return isinstance(symbol, Result) and symbol.function is copied

    def _meant(self, symbol):
        """What a Node is another name for, or itself."""
        while True:
            if isinstance(symbol, Constant):
                symbol = symbol.source
            elif isinstance(symbol, Use) and isinstance(symbol.answer, Later):
                symbol = symbol.answer.__symbol__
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
        use = value.__symbol__ if isinstance(value, Later) else value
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

    def _seen(self, name, scope, kind=NAME):
        """What a name of the program is to Python."""
        value = self._evaluate(Formula(((kind, name, None),), None, 0, None), scope)
        if isinstance(value, Later) and isinstance(value.__symbol__, Use):
            value.__symbol__.where = self._here()
        if self.pieces is not None and isinstance(value, Later):  # a test, which comes after all
            use = value.__symbol__
            if any(s is MISSING for s in use.symbols):
                raise AsmError(self._not_found(kind, name, use))
            found = use.value
            return value if isinstance(found, Scope) else unmade(found)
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
            if self._optional:
                self._optional_of[id(later)] = later, self._optional  # Python can carry it outside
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
            return item and Here(item)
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
                    symbol = symbol.member(member) if isinstance(symbol, (Scope, Place)) else symbol and Member(symbol, member, pos)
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
        if self._optional and name[0] != "@" and not isinstance(item, (Scope, Place)):
            self._optional_of[id(item)] = item, self._optional
            self._optional.names.append((names, name, item))
        first = names.get(name)
        if first is not None and not self._weak and self._weak_names.get((id(names), name)) is first:
            self._gave_way[id(first)] = first, item
            first = None
        if first is None:
            names[name] = item
        else:
            self._defined_twice(name, first)

    def _collision(self, name, text, where=None):
        self._error(text, None, where)
        self._collided.append((name, self.errors[-1]))

    def _check_python(self, name):
        """Reports a name that is one of Python's already where it is
        defined now."""
        scope = self._home(name)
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
            self._collision(name, f"symbol '{name}' is already defined {first.seen_from(self._where)}")
            del scope.env[name]  # one report is enough

    def _names_for(self, name):
        """The dict that a definition of a name goes in, here."""
        if name[0] == "@":
            return self._scope.range.names
        return self._home(name).names

    def _home(self, name):
        """The Scope that a definition of a name belongs to, here."""
        return self._scope.outside if name in self._where.built and name[0] != "@" else self._scope

    def _gives_way(self, name, item):
        """Whether a constant in a .weak block has no effect, since there is
        another definition, or was in the last run."""
        names = self._names_for(name)
        item.where = self._where
        same = self._weak_names.setdefault((id(names), name), item)
        first = names.get(name)
        if same is not item or isinstance(first, (Scope, Place)):
            self._defined_twice(name, first if same is item else same)
            return True
        if first is not None:
            return True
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
        outer, scope = (self._where, self._answered), self._scope
        for s in statements:
            self._where, self._answered = Where(s, up, filled, built), len(self._decisions)
            try:
                getattr(Program, s.method)(self, *s.args)  # not what a subclass has under the name
            except AsmError as e:
                self._error(e.text, e.pos, e.where)
                self._excused += [(d[0], self.errors[-1]) for d in self._decisions[self._answered :] if d[1] is as_bytes and d[2] is None]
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
                if outer[0]:
                    raise
                self._scope = scope
                self._incomplete = True
        self._where, self._answered = outer

    def _inside(self, scope, statements, up):
        """Runs Statements where names mean what they mean in a Scope."""
        outer = self._scope
        self._scope = scope
        self._run(statements, up)
        if scope.depth > outer.depth:
            self._end_labels(scope.depth)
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
        its names can be seen already."""
        statements = parse(self._sources[file], file)
        body = [s for s in statements if s.method != "_once"]
        if len(body) < len(statements):
            path = os.path.realpath(file)
            if any((path, id(scope.names)) in self._once_in for scope in self._scope.levels()):
                return
            self._once_in.add((path, id(self._scope.names)))
        if not self._optional:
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
        segment = self._segment
        with self._deeper(name):
            self._file(file, self._where)
        self._segment = segment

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

    def _python(self, code, stored):
        """Lines of Python. stored has the names that they give a value, and
        where."""
        env, names = self._scope.env, self._scope.names
        before = set(env) if "*" in stored else ()
        if "__builtins__" not in env:
            env["__builtins__"] = Outside(self._scope)
        try:
            with Fork(self, (self._where.file, self._where.line)):
                exec(code, env)
                if "*" in stored:
                    stored = {**dict.fromkeys(env.keys() - before, stored["*"]), **stored}
                for name, line in stored.items():
                    if name in env:
                        where = Where(Statement("", (), self._where.file, line, None), self._where.up)
                        self._python_names[id(env), name] = where
                        self._no_label(name)
                        if taken(name) and isinstance(env[name], Type) and env[name] is not CLASSES.get(name):
                            del env[name]
                            self._collision(name, cannot_name(name, "class"), where)
                        elif name in names:
                            del env[name]
                            self._collision(name, f"{self._titled(name, names[name])} is already defined "
                                            f"{self._seen_from(names[name], where)}", where)
        except Exception as e:
            self._lost.update(stored)
            raise self._python_error(e) from None

    @staticmethod
    def _kind(symbol):
        """What a name of the program is."""
        if isinstance(symbol.answer, Type):
            return "class"
        if callable(symbol.answer):
            return "macro" if hasattr(symbol.answer, "names") else "function"  # those of ria_op() have names
        if isinstance(symbol, Place):
            return symbol.kind
        kinds = (Macro, "macro"), (Label, "label"), (Scope, "namespace")
        return next((text for kind, text in kinds if isinstance(symbol, kind)), "constant")

    def _titled(self, name, symbol):
        """What a message calls a name that stands for this Node."""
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
        symbol = value.__symbol__ if isinstance(value, Later) else None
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
        statements = parse(new, s.file, s.line, s.col, 1, holes)
        self._run(self._constants_in(statements) if self._weak else statements, self._where.up, (template(text), self._scope), built)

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
                scope.depth += 1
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
        self._no_label(name)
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
            scope, home = self._scope.inner(), self._home(name)
            scope.depth = home.depth
            self._open_names(scope, f"namespace '{name}'", f"{home.prefix}{name}.")
            self._define(name, scope)
        self._make_public(scope, public)
        self._inside(scope.inner(scope.env, scope.names, self._scope), body, self._where.up)

    def _open_names(self, scope, title, prefix):
        """Makes a new Scope that of a .namespace or an .overlay, with what
        -D defines in it."""
        scope.outside, scope.title, scope.prefix, scope.where = scope, title, prefix, self._where
        self._define_given(scope)

    def _make_public(self, scope, names):
        """Adds the names of a public= to the public ones of a Scope."""
        if names is not None:
            scope.public = {**(scope.public or {}), **{name: (pos, self._where) for name, pos in names.items()}}

    @block(".weak")
    def _weak_block(self, text, body):
        """Constants that give way to what the program or -D defines."""
        self._in_memory()
        if text:
            raise AsmError(invalid_syntax(text), 0)
        self._weak = True
        self._run(self._constants_in(body), self._where.up)
        self._weak = False

    def _constants_in(self, statements):
        """The Statements that can be in a .weak block, which are constants,
        and what is wrong itself. Reports the lines with any other."""
        fits = "equ", "_filled", "_fault", "_no_assign"
        for s in {s.line: s for s in reversed(statements) if s.method not in fits}.values():
            where = Where(s, self._where.up)
            self._lost.update(WORDS.findall(self._line(where)))
            self._error("expected a constant in '.weak'", None, where)
        return [s for s in statements if s.method in fits]

    @block(".optional")
    def _optional_block(self, text, body):
        """Lines that go in only if something outside of them uses a name in
        them."""
        self._in_memory()
        if text:
            raise AsmError(invalid_syntax(text), 0)
        if not defines(body):
            raise AsmError("'.optional' defines no symbols")
        around = self._optional, self._fork, self._segment, self._began
        outer = {name: getattr(self, name) for name in APART}
        self._optional = block = Optional()
        self._optionals.append(block)
        self._fork, self._began = None, self._where.order
        vars(self).update(block.made)
        self._touched.append(self._segment)
        try:
            self._inside(self._alike(), body, self._where.up)
        finally:
            self._optional, self._fork, self._segment, self._began = around
            vars(self).update(outer)

    def _alike(self):
        """A Scope in which names mean what they mean here, but with @ and :
        labels of its own."""
        around = self._scope
        scope = around.inner(around.env, around.names)
        scope.given, scope.turns, scope.in_string = around.given, around.turns, around.in_string
        return scope

    # -- Macros

    def _call(self, word, text, at, python=None):
        """A line whose first word is no instruction: a class, a macro or a
        function, or a mistake. What follows the word is at a position in the
        text. With python, which is the text as Python has it, the word is a
        class or the line is that."""
        cls, macro = self._class_for(word, self._scope), None
        if cls and python and has_holes(text):
            self._filled(text)
        elif cls:
            self._touched.append(cls)
            self._content(text)
        elif python:
            if self._symbol(word, self._scope) is None and "." not in word and word not in BUILTINS:
                self._unknown.append((word, self._scope, self._where))
            else:
                self._python_line(python)
        else:
            macro = self._macro_for(word, self._scope)
            if macro is None:
                self._no_macro(word, text, at)
            elif isinstance(macro, Macro):
                self._use_macro(macro, read_arguments(text, at))
            else:
                self._use_function(macro, read_arguments(text, at))

    def _content(self, text):
        """A line that begins with a class."""
        item = Content()
        item.take(self._later(read_content(text), item))
        self._add(item)

    def _python_line(self, text):
        """A line that calls a function of Python."""
        s = self._where.statement
        try:
            code, stored = compile_python(" " * s.start + text, s.file, s.line)
        except SyntaxError as e:
            self._incomplete = True
            self._lost.update(WORDS.findall(text))
            where = Where(Statement("", (), s.file, e.lineno or s.line, max((e.offset or 1) - 1, 0)), self._where.up)
            raise AsmError(f"{type(e).__name__}: {e.msg}", None, where) from None
        self._python(code, stored)

    def _macro_for(self, word, scope):
        """The Macro or the function of Python that a word stands for, or
        None."""
        symbol = self._find((NAME, word, None), scope)[0]
        if isinstance(symbol, Macro):
            return symbol
        if symbol is not None and symbol.answer is not UNKNOWN and not (
                symbol is FUNCTIONS.get(word) or is_room(symbol.guess)):
            return symbol.answer if callable(symbol.answer) else None

    def _class_for(self, word, scope):
        """The Node of the class that a word stands for, or None."""
        symbol = self._find((NAME, word, None), scope)[0]
        return symbol if symbol is not None and is_room(symbol.guess) else None

    def _argument(self, arg, function=None):
        """The value of an argument, for Python. With a function it is a raw."""
        if function:
            form, value = read_raw(arg.whole, arg.pos)
            names = {**getattr(function, "names", {}), "val": self._placed}
            return raw(form, self._evaluate(value, self._scope.inner(names)))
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

    @staticmethod
    def _placed(*args):
        """val() in the argument of a function that takes a raw."""
        if len(args) != 2:
            raise AsmError(takes("val()", 2, len(args)))
        place, held = args
        if not isinstance(held, Type):
            raise AsmError(f"expected a class, not {described(held)}")
        held.__own__()
        return calculated(placed, place, held) if isinstance(place, Later) else placed(place, held)

    def _was_unknown(self, name):
        """Whether a line before had this name for its first word."""
        return any(word == name for word, *_ in self._unknown)

    def _no_label(self, name):
        """Forgets a label that is none: what is defined now is what the
        word alone on a line before was meant for."""
        if self._was_unknown(name):
            self._scope.names.pop(name, None)

    def _no_macro(self, word, text, at):
        label = self._find((NAME, word, None), self._scope)[0]
        if isinstance(label, (Label, Constant)) and not self._was_unknown(word):
            self._error(f"unknown instruction '{word}'")
            return
        rest = text[at:]
        following = re.match(r"\.?\w*", rest)[0]
        if following.lower() in OPCODES or is_ours(following.lower()) or following and self._class_for(following, self._scope):
            self._error(f"expected ':' after '{word}'")
            Program.label(self, word)
            # The rest of the line, still in its columns.
            s = self._where.statement
            self._run(parse(" " * (s.col + at) + rest, s.file, s.line), self._where.up)
            return
        m = re.match(r"(?![azAZ]:)([A-Za-z_]\w*)\s*:(?![-+=])", rest, re.ASCII)
        if m:
            self._fault(invalid_syntax(f"{word} {rest}"), None, True)
        if not rest and label is None:
            Program.label(self, word)
        self._unknown.append((word, self._scope, self._where))

    # -- Statements that add an item

    @statement
    def label(self, name=None):
        """name: or, with no name, an anonymous label."""
        item = self._new_label(name)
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
        if isinstance(value, Formula) and not value.function and not value.plus and value.refs[0][0] in (NAME, UNSAFE):
            scope = self._find(value.refs[0], self._scope)[0]
            if isinstance(scope, Scope):  # another name for it
                self._define(name, scope)
                return
        item = Constant(name)
        self._no_label(name)
        if self._weak and name[0] != "@" and self._gives_way(name, item):
            return
        self._add(item)
        try:
            if value is not None:
                item.source = self._later(value, item)
                item.look()
                if "<locals>" in getattr(item.answer, "__qualname__", "") and not isinstance(item.answer, Type):  # a function that another made
                    item.answer.__name__ = name
        finally:
            self._define(name, item)

    @directive(".org")
    @statement
    def org(self, address, *more):
        """.org address or * = address: a .segment with that at= and no name."""
        if more:
            raise AsmError(takes(".org", 1, 1 + len(more)), more[0])
        self._in_memory()
        self._leave()
        segment = self._unnamed()
        segment.options["at"] = self._later(address, None)
        self._touched.append(segment)
        self._segment = segment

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
            self._define(operand.label, self._new_label(operand.label, 1))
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
        """Numbers, texts, bytes, objects of classes, and lists of them."""
        self._data(Data(1), args)

    @directive(".word")
    @statement
    def word(self, *args):
        """Two bytes for each number or address, low byte first."""
        self._data(Data(2), args)

    def _add_address(self, value):
        """Takes a value from Python that has to be an address in RAM."""
        item = Item()
        item.where = self._where
        self._addressed.append((item, self._later(value, item)))

    @directive(".align")
    @statement
    def align(self, count, *more):
        """Goes on at the next multiple of count."""
        if more:
            raise AsmError(takes(".align", 1, 1 + len(more)), more[0])
        item = Align()
        item.count = self._later(count, item)
        self._add(item)

    @directive(".segment", functools.partial(read_place, ".segment"))
    @statement
    def segment(self, name, given=None):
        """What follows goes to the segment of this name. given, from
        read_place(), says where that is."""
        self._in_memory()
        self._leave()
        self._segment = self._open_place(Section, name, given)

    def _open_place(self, kind, name, given):
        """The Place that a line is about, with what the line says of it."""
        place = self._place_of(name, kind, True)
        if not place.opened:  # an .in before it, in a library say, does not count for the order
            place.opened = True
            self._places.remove(place)
            self._places.append(place)
        if given or kind is not Section and not place.lines:
            line = PlaceLine(self._optional, self._where, self._scope, given)
            for word in (*NUMBERS, "is", "sentinel"):
                if word in given:
                    value = given[word][0]
                    line.options[word] = self._later(value[1] if word == "sentinel" else value, None)
            if {"at", "end", "size"} <= given.keys():
                self._error("'size=' not allowed with 'at=' and 'end='", given["size"][1])
                del line.options["size"]
            place.lines.append(line)
            if len(place.lines) == 1:
                place.take(line)
        return place

    def _in_memory(self):
        """For a statement that has no place in an .asset."""
        if isinstance(self._segment, Asset):
            raise AsmError(ONLY_DATA)

    @block(".in")
    def _in_block(self, text, body):
        """Lines for another segment."""
        self._in_memory()
        name = read_in(self._fill(text)[0])
        segment = self._place_of(name)
        if self._block and "." not in name and not (segment.there and segment.block is self._block):
            self._ins.append((name, self._block, self._where, segment))
        self._elsewhere(segment, body)

    def _elsewhere(self, segment, body, scope=None):
        """Runs Statements for another Section or an Asset, in a Scope. Without one the
        @names around them are theirs too, and a label in them ends none of
        those."""
        if not scope:
            scope = self._alike()
            scope.range = self._scope.range
        outer = self._segment, self._began
        self._segment, self._began = segment, self._where.order
        try:
            self._inside(scope, body, self._where.up)
            self._end_labels()
        finally:
            self._segment, self._began = outer

    @directive(".region", functools.partial(read_place, ".region"))
    @statement
    def region(self, name, given):
        """An area of memory, for segments, for overlays or for other
        regions."""
        self._in_memory()
        self._open_place(Region, name, given)

    @block(".overlay")
    def _overlay_block(self, text, body):
        """What the program loads together. Its lines, up to the .end, say
        what is in it. The segments, regions, overlays, labels and constants
        of those lines are its own: from outside, each is a name after the
        overlay's and a dot. One that is there already goes on."""
        self._in_memory()
        text, _, built = self._fill(text)
        try:
            name, given = read_place(".overlay", text)
        except AsmError:
            self._lost.update(WORDS.findall(text))
            self._incomplete = True  # its lines did not run
            raise
        self._where = Where(self._where.statement, self._where.up, None, built)
        public = given.pop("public", (None,))[0]
        overlay = self._open_place(Overlay, name, given)
        if not overlay.inner:
            overlay.inner = self._scope.inner()
            self._open_names(overlay.inner, overlay.title, f"{overlay.path}.")
        self._make_public(overlay.inner, public)
        part = overlay.inner.inner(overlay.inner.env, overlay.inner.names, self._scope)
        outer, self._block = self._block, overlay
        try:
            self._elsewhere(self._loose_segment(), body, part)
        finally:
            self._block = outer

    @block(".asset")
    def _asset_block(self, text, body):
        """A file in the ROM that the program can open: its name, and lines
        with what is in it."""
        self._in_memory()
        names = values(".asset", self._fill(text)[0])
        if len(names) > 1:
            raise AsmError(takes(".asset", 1, len(names)), names[1].pos)
        asset = Asset(self._later(names[0], None), self._where)
        self._assets.append(asset)
        self._limit(self._assets)
        self._elsewhere(asset, body)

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
        of the last run. Sections can share an address, so it matters which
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
            segments = self._last_segments if self._running else self._segments
            items = (i for segment in segments if not home or segment.root is home for i in segment.items)
            found = sorted(
                ((i.addr, i.cycles) for i in items if isinstance(i, Instruction)), key=operator.itemgetter(0))
            self._clock[home] = [addr for addr, _ in found], [
                [0, *itertools.accumulate(cycles[i] for _, cycles in found)] for i in (0, 1)]
        addrs, totals = self._clock[home]
        total = totals[what]
        return total[bisect.bisect_left(addrs, end)] - total[bisect.bisect_left(addrs, start)]

    def _homes(self, value):
        """The Places that a value has an address in, each the root."""
        if isinstance(value, Symbol):
            return {value.__place__.root} if isinstance(value.__place__, Place) else set()
        return {s.root if isinstance(s, Place) else s.place.root for s in self._addresses(value)}

    def _addresses(self, value):
        """The Labels, the Heres and the Places that a value is made of."""
        found = []
        seen = set()
        todo = [value] if isinstance(value, Node) else laters(value)
        while todo:
            symbol = todo.pop()
            if id(symbol) in seen:
                continue
            seen.add(id(symbol))
            if isinstance(symbol, Place) or isinstance(symbol, (Label, Here)) and symbol.place:
                found.append(symbol)
            elif isinstance(symbol, Use) and self._running and symbol.answer is UNKNOWN:
                todo += self._before(symbol)
            elif not isinstance(symbol, (Label, Here, Length)):  # a sizeof() is no address
                todo += symbol.symbols
        return found

    @addresses
    def sizeof(self, x):
        """The number of bytes of a class or an object, of a field or an
        element, of a segment, a region or an overlay, or of a label: those
        of the line with a class right after it, or else all up to the
        next label, a line that changes the segment, or the end of the file.
        An @ or : label ends only other ones of those. What a macro, a turn
        of a loop or a function has for itself ends no label outside, and
        ends with it."""
        return sizeof(x)

    def _length(self, symbol):
        """What sizeof() says of a Node. That of a label or a place does not
        wait for its address."""
        meant = self._meant(symbol)
        if isinstance(meant, Label):
            return meant.length
        return meant.size if isinstance(meant, Place) else size_of(symbol.value)

    # What Python calls them in the message for a wrong argument.
    for method, name in (
        (_complain, "error"), (_warn, "warning"), (_unsafe, "unsafe"), (_print, "print"), (_contents, "file"),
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
        if kind in (NAME, UNSAFE, CALLED, GIVEN):
            base, *members = name.split(".")
            symbol, level = scope.find(base)
            # (is: to ask a Later for its truth is a question to the program.)
            if symbol is None and base in FUNCTIONS:
                symbol, level = FUNCTIONS[base], scope
            if members and symbol is not None:
                symbol = self._member(symbol, base, members, ref, scope, use)
            return symbol, None if symbol is None else level
        if kind == LOCAL:
            name = "@" + name
            return use.range.find(name), name in use.range.names and scope
        if kind == HERE:
            self._in_memory()
            use.item = use.item or self._add(Label("*"))
            if self._running:
                self._pair(use.item, scope)
            return Here(use.item), scope
        symbol = self._nameless(kind, name, use, scope)
        return symbol, symbol and scope

    @staticmethod
    def _nameless(kind, name, use, scope):
        """The anonymous label that a :+ or :- in a Use in a Scope means, or
        None. Behind those of the Scope come those of the one around it."""
        count, here = int(name), use.anonymous
        while scope:
            there = len(scope.anonymous) - here if kind == AHEAD else here
            if count <= there:
                return scope.anonymous[here + count - 1 if kind == AHEAD else here - count]
            count, here, scope = count - there, scope.before, scope.around

    def _member(self, symbol, base, members, ref, scope, use=None):
        """What symbol.member stands for, or None."""
        for member in members:
            if isinstance(symbol, (Scope, Place)):
                found = symbol.member(member)
                if found is None:
                    return None
                home = symbol if isinstance(symbol, Scope) else symbol.inner if isinstance(symbol, Overlay) else symbol.block and symbol.block.inner
                if home and ref[0] != UNSAFE and not isinstance(found, Place) and home not in scope.levels():
                    path = base.rpartition(".")[0] or symbol.block.path if isinstance(symbol, Section) else base
                    self._entered.append((home, member, path, ref[2], use, self._where))
                symbol = found
            elif isinstance(symbol, Use) and symbol.name:
                # The argument of a macro, say: the name is found where that was written.
                formula = Formula(((ref[0], f"{symbol.name}.{member}", ref[2]),), None, 0, ref[2])
                symbol = self._use(formula, None, symbol.scope)
            else:
                symbol = Member(symbol, member, ref[2])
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
            if found is not segment and isinstance(found, Section) and found.there:
                self._in_levels[block.path, name] = level.path if level else None
                self._late.append(where)  # the source runs again, and the .in finds that one
        for segment in self._loose.values():
            items = segment.items
            first = next((item for item in items if isinstance(item, (Label, Instruction, Data, Align))), None)
            if first:
                segment.where = first.where
                continue
            self._places.remove(segment)  # a constant needs no place
            for item in items:
                item.addr = 0
        for holder in self._places:
            for name, pos in holder.given.get("holds", ({},))[0].items():
                part = self._place_named(name, holder.block)
                if part:
                    self._put(part, holder, pos, holder)
                elif not self._incomplete and name not in self._lost:
                    self._error(f"segment, region or overlay '{name}' is not defined", pos, holder.where)
        for place in self._places:
            name, pos, _ = place.given.get("in", (None, 0, ""))
            if not name or place.memory:
                continue
            holder = self._place_named(name, place.block)
            if not isinstance(holder, Region):
                self._lost.add(place.name)
                other = holder or place.scope.find(name)[0]
                if other is not None:
                    self._error(f"{self._titled(name, other)} is not a region", pos, place.where)
                elif name not in self._lost:
                    self._error(f"region '{name}' is not defined", pos, place.where)
            elif place.block and holder.block is not place.block and not isinstance(place, Overlay):
                # In a region outside the block it would be the overlay's, and never loaded with it.
                self._lost.add(place.name)
                self._error(f"{holder.title} is not in {place.block.title}", pos, place.where)
            elif place.holder and holder is not place.holder:
                self._error(f"{place.title} is already in {place.holder.title} by the 'holds=' "
                            f"{place.holder.where.seen_from(place.where)}", pos, place.where)
            elif place.holder or place.name in self._lost:
                pass
            elif "holds" in holder.given and not isinstance(place, Overlay):
                self._lost.add(place.name)
                self._error(f"{place.title} is not in the 'holds=' of {holder.title} "
                            f"{holder.where.seen_from(place.where)}", pos, place.where)
            else:
                self._put(place, holder, pos, place)
        for place in self._places:  # what else is in a block belongs to its overlay
            if isinstance(place, Section) and place.given_name and not place.there and (
                    place.name not in self._lost):
                self._lost.add(place.name)
                if not self._incomplete:
                    self._error(f"segment '{place.name}' is not defined", None, place.where)
            if place.block and not place.holder and ("in" not in place.given or place.memory) and place.name not in self._lost:
                if place.block.free and place.xram != place.block.xram:
                    place.holder = place.block  # which reaches over its parts in its own memory only
                else:
                    self._put(place, place.block, None, place)
        for segment in self._segments:
            segment.sort()
        self._check_memories()
        self._put_rest()
        for place in self._places:
            if "holds" not in place.given:  # which gives an order
                place.parts.sort(key=lambda part: (part.is_room, part.given_name == OWN_SEGMENT))
        self._find_init()
        self._check_places()
        for place in self._places:
            place.flow = [part for part in place.parts if part.flows]
            place.apart = [part for part in place.parts if not part.flows]
            place.reaching = [part for part in place.apart if not part.own or not place.by_end and not (
                part.own == ["end"] and any(other in self._addresses(part.options["end"]) for other in place.around()))]
        for place in self._places:
            if not isinstance(place, Section):
                place.chain = [s for s in place.segments() if s.root is place]

    def _find_ends(self):
        """Finds what each Label names: the Item right after it, and where
        it ends. Bytes of more than one kind are so many uint8."""
        for segment in self._segments:
            going = []  # the Labels that nothing has ended yet
            last = None
            waiting = []  # of those, the ones with no statement after them
            several = []  # and the ones with a .byte or .word after them
            for item in segment.items:
                last = item
                if isinstance(item, (Data, Instruction, Align)):
                    plain = isinstance(item, Data) and not isinstance(item, Content)
                    for label in several:
                        label.unit = item.unit if plain and item.unit == label.next.unit and label.unit != 1 else 1
                    if isinstance(item, Align):
                        for label in waiting:
                            label.unit = 1
                        continue
                    if plain:  # not of a label that has another one behind it
                        waiting = [label for label in waiting if not label.end]
                    for label in waiting:
                        label.next = item
                    if isinstance(item, Data):
                        several += [label for label in waiting if plain or label.unit]
                    waiting = []
                elif isinstance(item, Mark) or isinstance(item, Label) and item.name != "*":
                    for label in going:
                        if item.ends(label):
                            label.end = item
                    going = [label for label in going if not label.end]
                    several = [label for label in several if not label.end]
                    if isinstance(item, Label):
                        going.append(item)
                        waiting.append(item)
                    else:
                        waiting = [label for label in waiting if not item.ends(label)]
            for label in going:
                label.end = last

    def _check_memories(self):
        """Reports what is in one memory by its own line and in the other by
        what holds it."""
        for place in self._places:
            holder = place.holder
            if place.memory and not place.alone and place.xram != holder.xram and place.name not in self._lost:
                self._lost.add(place.name)
                held = holder.given.get("holds", ({},))[0]
                pos, by = (held[place.name], holder) if place.name in held else (place.position("in"), place)
                self._error(f"{place.title} cannot be in {holder.title}, which is in {'XRAM' if holder.xram else 'RAM'}", pos, by.where)
                holder.parts.remove(place)
                place.holder = None

    def _put_rest(self):
        """Puts the segments and regions that say no place in a Rest, those
        of RAM in one and those of extended RAM in another."""
        loose = [p for p in self._places if not (isinstance(p, Overlay) or p.holder or p.own or p.name in self._lost)]
        for memory in MEMORIES:
            rest = Rest(self._places, memory)
            rest.parts = [p for p in loose if p.xram == (memory == "XRAM")]
            for part in rest.parts:
                part.holder = rest
            if rest.parts:
                self._places.insert(min(map(self._places.index, rest.parts)), rest)
        moves = {}  # by id, whether a place moves with a Rest

        def follows(place):
            if id(place) not in moves:
                moves[id(place)] = isinstance(place, Rest)  # also while it is asked
                homes = (home for word in place.own for home in self._homes(place.options[word]))
                moves[id(place)] = isinstance(place, Rest) or any([follows(home) for home in homes])
            return moves[id(place)]

        behind = {place for place in self._places if place.own and follows(place)}
        for place in self._places:
            if isinstance(place, Rest):
                place.behind = behind

    def _put(self, part, holder, pos, by):
        """Puts a place in what holds it. by is the one of the two whose line
        says so."""
        if part.holder:
            text = f"{part.title} is already in {part.holder.title}"
        elif part in holder.around():
            text = f"{part.title} cannot be in {holder.title}"
        else:
            part.holder = holder
            holder.parts.append(part)
            return
        self._lost |= {part.name, holder.name}
        self._error(text, pos, by.where)

    def _find_init(self):
        """Finds what the bytes() of each place has. Reports an init= in a place
        with one that says something else. What says none has no values, so it
        can be in any."""
        for place in self._places:
            init = place.says()
            for outer in place.holder, place.block:
                by = outer and outer.says()
                if by and init.said not in (by.said, "none") and place.name not in self._lost:
                    self._error(f"'init={init.said}' not allowed for {place.title} in {by.title} with 'init={by.said}'",
                                place.position("init" if init is place else "in"), place.where)
                    break
            if isinstance(place, Section):
                for outer in place.keepers():
                    if outer is not place:
                        outer.values.append(place)
                outer = place.inside
                while outer:
                    outer.every.append(place)
                    outer = outer.inside

    def _check_places(self):
        """Reports what has no place."""
        for place in self._places:
            if isinstance(place, Rest):
                place.where = place.parts[-1].where
            elif self._incomplete or place.name in self._lost:
                continue
            elif place.free and "align" in place.given:
                self._error(f"'align=' not allowed for {place.title}, which has no address", place.position("align"), place.where)
            elif place.holder and place.holder.free and not place.own and not isinstance(place, Overlay) and place.holder.name not in self._lost:
                self._error(f"{place.title} has no address in {place.holder.title}", None, place.where)

    def _items(self):
        for segment in self._segments:
            yield from segment.items

    def _all_data(self):
        """Each Data, with the Section or the Asset that it is in."""
        for home in (*self._segments, *self._assets):
            yield from ((item, home) for item in home.items if isinstance(item, Data))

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
            laid_out = self._layout()
            self._stand = object()
            wrong = [(where, None) for where in self._late]
            changes.update((where.file, where.line) for where in self._late)
            items = {id(item.where): (item, segment) for item, segment in self._all_data()} if any(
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
                    self._error(e.text, later if e.pos is None and not e.where else e.pos, e.where or where)
                except Exception as e:
                    self._error(trouble(e), later, where)
            self._keeper = None
            misled = [] if wrong else self._misled()
            answers = [answer for _, _, answer, _ in self._decisions] + [(w.file, w.line) for w in self._late + misled]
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
        for block in self._optionals if self._doubtful else ():
            for _ in range(2):  # sizes and constants can need what is further down
                addr = DEFAULT_ADDRESS
                for item in block.items if not block.used else ():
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
            for segment in self._segments:
                segment.changed = True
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
                elif s.method in ("byte", "word"):
                    data = Data(1 if s.method == "byte" else 2)
                    for v in s.args:
                        value = 0
                        with contextlib.suppress(Exception):  # a number, if nothing is known of it
                            value = self._worth(v, scope, here)
                        here += data.count(value)
                elif s.method == "_content":
                    here += size_of(self._worth(read_content(*s.args), scope, here))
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
                    elif macro is None:
                        here += size_of(self._worth(read_content(s.args[1]), scope, here))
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
        and takes in the .optional blocks that belong in it."""
        for scope in self._scopes:
            for name, (pos, where) in (scope.public or {}).items():
                if scope.member(name) is None and name not in self._lost:
                    self._error(f"symbol '{name}' is not defined in {scope.title}", pos, where)
        for path in self._defines:
            if path not in self._given and not self._incomplete:
                self._error(f"namespace or overlay '{path.rpartition('.')[0]}' of -D {path} is not defined", None, self._top())
        reported = set()
        if self._gave_way:  # what a replaced value uses does not count
            self._uses, self._open = ([use for use in uses if id(use.item) not in self._gave_way] for uses in (self._uses, self._open))
        self._bind(self._unknown, self._open, reported)
        if self._optionals or self._weak_names:
            self._take_in(reported)
            self._leave_out()
        for scope, name, path, pos, use, where in self._entered:  # now that each public= has run
            if scope.public is not None and name not in scope.public:
                self._error(f"symbol '{name}' is private to '{path}'", pos, use.where if use else where)
                if use:  # what it leads to is no news
                    use.answer, use.symbols = UNKNOWN, [MISSING] * len(use.formula.refs)
        for place in self._places:
            line, *others = place.counting() or (None,)
            if line and line.given is not place.given:
                place.take(line)
            for other in others:
                if line.words() != other.words():
                    self._lost.update(other.given.get("holds", ((),))[0])
                    self._error(DEFINED_OTHERWISE.format(place.title, line.where.seen_from(other.where)), None, other.where)
        self._check_clashes()

    def _take_in(self, reported):
        """Takes in each .optional block with a name that is used by what is
        in the program already, and puts what replaces a weak constant in the
        place of that."""
        for names, name, item in self._waiting:
            if name in names:
                self._gave_way[id(item)] = item, names[name]
            else:
                self._late.append(item.where)
        todo = [([*self._uses], [*self._touched, self._names.get("reset")])]
        places = {}  # those that have a use, by id

        def take(block):
            block.used = True
            made = block.made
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
            _, other = self._gave_way.get(id(symbol), (None, None))
            if other:
                if use.answer is not UNKNOWN:
                    if symbol.answer is not UNKNOWN:
                        self._late.append(symbol.where)  # Python had its value; any other it got as a Use of its own
                elif member:
                    member.symbol = other
                else:
                    use.symbols[i] = other
                symbol = other
            _, block = self._optional_of.get(id(symbol), (None, None))
            if block and not block.used:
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
                if place.lines and not any(line.counts for line in place.lines):
                    take(place.lines[0].block)
                for line in place.counting():
                    for name in line.names():
                        follow(self._place_named(name, place.block))
                if place.block:
                    follow(place.block)
        self._places = [p for p in self._places if id(p) in places or p.where is None]

    def _leave_out(self):
        """Forgets what is in a block that did not go in, and the weak
        constants that were replaced."""
        errors, self.errors = self.errors, []  # what these blocks get wrong is no matter
        for block in self._optionals:
            doubtful = [f for f in block.made["_forks"] if f.asked and f.defines()] if not block.used else ()
            if doubtful:
                self._doubtful += doubtful
                self._bind((), block.made["_open"], set())
        self.errors = errors
        out = {*self._gave_way}
        for block in self._optionals:
            if not block.used:
                out.update(map(id, block.items))
                for names, name, item in block.names:
                    if names.get(name) is item:
                        del names[name]
                        self._left.append((names, name, item))
        for has in (*self._segments, *self._forks) if out else ():
            has.items = [item for item in has.items if id(item) not in out]
        there = {id(place) for place in self._places}
        self._segments = [s for s in self._segments if id(s) in there]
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
                macro = self._macro_for(word, scope) or self._class_for(word, scope)
                if macro is not None:
                    what = "macro" if isinstance(macro, Macro) else "symbol"
                    self._error(f"{what} '{word}' is used before its definition", None, where)
                    continue
            called = len(where.statement.args) == 4  # from a _call() with Python
            self._error(f"symbol '{word}' is not defined" if called else f"unknown instruction '{word}'", None, where)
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
                return self._member(scope.names[base], base, members, ref, use.scope, use) or MISSING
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
                place = isinstance(symbol, Length) and self._meant(symbol.of)
                for needed in place.sized() if isinstance(place, Place) else symbol.symbols:  # a place has its size wherever it is
                    if id(needed) not in done:
                        path.append(needed)
                    elif not done[id(needed)]:
                        start = next(i for i, s in enumerate(doing) if s is needed)
                        ring = [(self._meant(s.of), "size") if isinstance(s, Length) else (s, "address") for s in doing[start:]]
                        rings.append([(s, what) for s, what in ring if isinstance(s, (Constant, Place))])
        return out, rings

    def _constants(self):
        """The constants that the source left open, in the order to work them
        out."""
        found = [*self._places]
        found += (i for i in self._items() if isinstance(i, Constant) and not i.settled)
        out, rings = self._order([*found, *(place.options["size"] for place in self._places if "size" in place.options)])
        for ring in rings:
            named = [pair for pair in ring if " " not in pair[0].name]  # without what an a, b = value has for the whole value
            first, what = pair = min(named, key=lambda pair: found.index(pair[0]))
            i = named.index(pair)
            others = [symbol.name for symbol, _ in named[i + 1 :] + named[:i]]
            through = f" through {', '.join(map(repr, others))}" if others else ""
            if isinstance(first, Place):
                self._error(f"{what} of {first.title} depends on itself{through}", None, first.where)
            else:
                self._error(f"symbol '{first.name}' depends on itself{through}", first.source.pos, first.where)
            for symbol, _ in ring:
                if isinstance(symbol, Place):
                    symbol.options = {}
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
            if name in BUILTINS:
                return f"cannot call '{name}' in an expression"
            return f"symbol '{name}' is {'not defined' if found is None else 'not callable'}"
        base, *members = name.split(".")
        for member in members:  # the first name of the path that its namespace or overlay has not
            holder = self._symbol(base, use.scope)
            if isinstance(holder, (Scope, Place)) and self._symbol(f"{base}.{member}", use.scope) is None:
                return f"{'namespace' if isinstance(holder, Scope) else holder.kind} '{base}' has no attribute '{member}'"
            base += "." + member
        name = name.split(".")[0]
        if taken(name):
            return f"cannot use {taken(name)} '{name}' as a value"
        found = use.scope.find(name)[0]
        if found is not None and not members and is_room(found.guess):  # a class that came too late
            return f"symbol '{name}' is used before its definition"
        scope = use.scope if found is None else None
        while scope:
            if name in scope.env:
                return f"symbol '{name}' is out of scope: defined where the macro is used"
            scope = scope.user or scope.parent
        if re.search(rf"\bfor\b.*\b{name}\b.*\bin\b", use.where.statement.text):
            return f"symbol '{name}' is used in {{ }} before its definition"
        for other in self._scopes:
            if name in other.names:
                place = other.names[name].where.seen_from(use.where)
                return f"symbol '{name}' is out of scope: defined {place}{f' in {other.title}' if other.title else ''}"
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
        for segment in self._segments:
            segment.loose, segment.changed = segment.items, True
        while rounds <= 50 + len(others):
            moved, changed = self._place()
            changed += self._measure(growing)
            if not rounds and not growing:
                for segment in self._segments:
                    segment.loose = [i for i in segment.loose if i.loose]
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
        by_end = {id(i): s.root for s in self._segments if s.root.by_end
                  for i in s.items if isinstance(i, Align) or any(s.root in self._homes(v) for v in i.uses())}
        items = sorted((i for i in others if id(i) in copies), key=lambda i: i.where.order) or (
            [i for i in culprits if not isinstance(i, Place)])
        for item in (items or [i for i in culprits if not isinstance(i, Rest)])[:3]:
            copied = next((p for p in copies.get(id(item), ()) if any(
                i in others for s in p.values for i in s.items)), None)
            if copied:
                self._error(f"size of {copied.title} never settles: this copy moves it", item.values[0], item.where)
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
        """The places whose bytes() each Data in the program has in it, by its
        id. Reports it if some have themselves in them, and returns None."""
        copies = {}
        graph = {segment: {} for segment in self._segments}  # for each, the others in it, with the Data, its value and the Place
        for item, segment in self._all_data():
            found = [(value, place) for value in item.values if not value.settled for place in self._copies_in(value)]
            if found:
                copies[id(item)] = [place for _, place in found]
            for value, place in found:
                self._note_copy(place, (item, segment))
                if segment in graph:
                    graph[segment].update((copied, (item, value, place)) for copied in place.values)
        try:
            graphlib.TopologicalSorter(graph).prepare()
        except graphlib.CycleError as e:
            inner, outer, *others = e.args[1]  # each is in the next, and the last is the first
            item, value, place = graph[outer][inner]
            through = f" through {', '.join(repr(s.name) for s in [outer, *others][:-1])}" if others else ""
            self._error(f"{place.title} contains its own bytes{through}", value, item.where)
            return None
        return copies

    def _copies_in(self, value):
        """The places whose bytes() a value is made of. How many bytes those
        are is no part of them."""
        found, seen = [], set()
        todo = [(value, False)]  # with whether a bytes() is made of it
        while todo:
            symbol, asked = todo.pop()
            if (id(symbol), asked) in seen or isinstance(symbol, Length) or isinstance(symbol, Result) and symbol.function is len:
                continue
            seen.add((id(symbol), asked))
            if isinstance(symbol, Place):
                found += [symbol] * asked
            elif isinstance(symbol, Constant):
                todo.append((symbol.source, asked))
            elif isinstance(symbol, Use) and symbol.answer is UNKNOWN:
                f = symbol.formula
                todo += ((s, asked or i in f.copied) for i, s in enumerate(symbol.symbols) if i not in f.counted)
            elif not isinstance(symbol, Label):
                asked |= isinstance(symbol, Result) and symbol.function is copied
                todo += ((s, asked) for s in symbol.symbols)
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
        for segment in self._made_segments:  # what follows makes bytes for other addresses
            segment.made = None
        self._made_segments = []
        self._turned = []  # the constants made of bytes that are others now, for which there is another round
        for segment in self._segments:
            segment.measure()
        changed = []
        moved = False
        for _ in range(len(self._places) + 1):  # each can wait for another
            before = [(place.start, place.size) for place in self._places]
            for place in self._places:
                if not place.flows:
                    place.put(place.leads_to())
                    moved |= any([self._place_items(segment) for segment in place.chain])
            now = [place for place, old in zip(self._places, before) if (place.start, place.size) != old]
            changed += now
            if not now:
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
    def _place_items(segment):
        """The same for the items of a Section."""
        moved = False
        addr = segment.start
        if segment.laid == addr and not segment.changed:
            return False
        segment.laid, segment.changed = addr, False
        for item in segment.items:
            if item.addr != addr:
                item.addr = addr
                moved = True
            addr += item.size
        return moved

    def _measure(self, growing):
        """Sizes the items with these addresses. Returns those that
        changed."""
        resized = []
        for segment in self._segments:
            moved = 0  # by the new sizes before it, which is all that one "* % 16" after another waits for
            for item in segment.loose:
                try:
                    if isinstance(item, (Data, Align)):
                        item.addr += moved
                    size = item.measure(growing)
                except Exception:
                    continue  # encode() reports it, if it lasts
                if size != item.size:
                    moved += size - item.size
                    item.size = size
                    resized.append(item)
                    segment.changed = True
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
            value = place.options[place.own[0]] if place.own else None
            labels = [s for s in self._addresses(value) if not isinstance(s, Place)] if place.own else ()
            if labels:
                found.append((place, value, labels, place.start, place.title))
        if not found:
            return True
        self._stand = None
        for place in self._places:
            place.start += 0x100
            if isinstance(place, Section):
                self._place_items(place)
        for constant in self._moving:
            constant.work_out()
        self._repeats = 8 * len(self._places)
        self._place()
        self._stand = object()
        # Others can follow the one whose own label it is, which goes first.
        lost = sorted((
            (place not in label.place.around(), i, label) for i, (place, _, labels, start, _) in enumerate(found)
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
        for line, word, value in [(line, word, line.options[word]) for line in (place, *place.counting()) for word in place.options if word in line.options]:
            try:
                if number(value.value, value) != place.options[word].value:  # the same words, but they mean something else here
                    self._error(DEFINED_OTHERWISE.format(place.title, place.where.seen_from(line.where)), None, line.where)
                    return False
            except Broken:
                return True
            except AsmError as e:
                self._error(e.text, e.pos, e.where or place.where)
                return False
            except Exception as e:
                self._error(trouble(e), value, place.where)
                return False
        (start, end), needs, holder = place.reach, place.needs, place.holder
        if isinstance(place, Rest):
            over, needs = min((over, place.needs) for _, _, over in place.rooms())
            if over > 0:
                what = "segments without an address are" if len(place.parts) > 1 else (
                    f"{place.parts[0].title} is" if place.xram else "program is")
                self._error(f"{what} too large by {bytes_of(over)}{place.contents()}: {bytes_of(needs)}, limit {needs - over}", None, place.where)
            place.put(start)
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
        if isinstance(place, Section) and not isinstance(place.root, Rest) and (place.xram or start >= 0xFFFA) and start < 0x10000 < end:
            item = next((i for i in place.items if i.addr + i.size > 0x10000), place)
            self._error(f"{place.title} is too large by {bytes_of(end - 0x10000)}: ends at ${end - 1:04X}, limit $FFFF",
                        None, item.where)
            return False
        own = place.own + ["align"] * ("align" in place.options and not place.flows)
        text = None
        over = 0
        if most is not None and needs > most:
            word, over = sized, needs - most
            text = f"{bytes_of(needs)}, limit {most}"
        elif "at" in place.options and (start < 0 or start > 0xFFFF and end > 0x10000):
            self._error(f"address must be in range(0, 65536), not {brief(start)}", place.position("at"), place.where)
            return False
        elif own and place.size and not place.alone and holder.size >= needs and not holder.start <= start <= end <= holder.end:
            word = own[0]
            text = f"is not inside {holder.title}, ${holder.start:04X} to ${holder.end - 1:04X}"
        elif low is not None and start < low:
            word, over = "min", low - start if place.by_end else 0
            text = f"starts at {f'${start:04X}' if start >= 0 else start}, limit ${low:04X}"
        elif high is not None and end > high:
            word, over = "max", 0 if place.own == ["end"] else end - high
            text = f"ends at ${end - 1:04X}, limit ${high - 1:04X}"
            if "max" in place.options and place.option("max") <= start:
                over = 0
                text = f"starts at ${start:04X}, and 'max=' is ${high:04X}"
        if text:
            if over:
                text = f"is too large by {bytes_of(over)}{place.contents()}: {text}"
            self._error(f"{place.title} {text}", place.position(word), place.where)
        return 0 <= start and end <= 0x10000

    def _bytes_of(self, segment):
        """The bytes of a Section as it is laid out now, without its room.
        What has a mistake is zeros, since _encode() reports that, and another
        run may have none."""
        if segment.made is None:
            out = bytearray()
            segment.mistakes = []
            segment.busy = True
            last = None
            for item in segment.items:
                if not item.size:
                    continue
                data, mistake = b"", None
                why = self._misplaced(item, segment)
                try:
                    if why:
                        raise AsmError(why) if why != last else Broken  # once for lines that follow each other
                    data = self._encode_item(item, segment)
                except Exception as e:
                    mistake = e
                last = why
                if len(data) != item.size:
                    segment.mistakes.append((item, mistake))
                    data = bytes(item.size)
                if not item.reserved:
                    out += data
            segment.busy = False
            segment.made = bytes(out)
            self._made_segments.append(segment)
        return segment.made

    def _encode_item(self, item, segment):
        """The bytes of an Item in a Section or an Asset, which alone can be larger than the memory."""
        if id(item) in self._making:
            raise AsmError("this contains its own bytes")
        around, self._keeper = self._keeper, (item, segment) if isinstance(item, Data) else None
        self._making.add(id(item))
        try:
            data = item.encode()
            if not isinstance(segment, Asset):
                Data.checked(len(data))
            return data
        finally:
            self._making.discard(id(item))
            self._keeper = around

    @staticmethod
    def _note_copy(place, keeper):
        """Notes who has the bytes of a place."""
        if keeper and all(keeper[0] is not item for item, _ in place.users):
            place.users.append(keeper)

    def _encode(self):
        """Makes the pieces: the runs of bytes that are loaded."""
        sound = all([self._encode_segment(segment) for segment in self._segments])
        assert sound or self.errors, "bytes are missing and no mistake was reported"
        loaded = []  # (address, bytes) for the ROM
        for place in self._places:
            at = None  # where the last piece ends
            for segment in place.chain if not place.flows else ():
                for start, data in segment.pieces() if segment.loaded else ():
                    if start != at:
                        loaded.append((start + 0x10000 * segment.xram, bytearray()))
                    loaded[-1][1].extend(data)
                    at = start + len(data)
        self.pieces = [(addr, bytes(data)) for addr, data in loaded]
        for addr, data in self.pieces:
            if 0xFF00 <= addr < 0xFFFA:  # _check_place() has those that begin before
                self._error(f"cannot load at ${addr:04X}: the registers are at $FF00 to $FFF9",
                            None, self._loaded_from(addr)[0].where)
        self._files = self._encode_assets()
        # The byte that tells whether an overlay is there may be in XRAM.
        places = ((place, value) for place in self._places if not place.xram for word, value in place.options.items() if word != "sentinel")
        for item, value in itertools.chain(self._addressed, places):
            with self._reported(item):
                try:
                    near(value.value, value)
                except AsmError as e:  # that it does not fit there, say, is no news
                    place = self._message("error", e.text, e.pos, e.where or item.where)[:3]
                    self.errors = [error for error in self.errors if error[:3] != place]
                    raise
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
            elif isinstance(place, Section) and not place.within and place.data:
                parts = [place]
            else:
                continue
            lost = [part for part in parts if not part.loaded and not any(p.users for p in part.keepers())]
            if lost:
                place = place if lost == parts else lost[0]
                self._error(f"{place.title} has bytes that are kept nowhere", None, place.where)

    def _check_loaded(self):
        """Reports a sentinel= or an is= that is no byte."""
        for overlay in self._places:
            if "sentinel" not in overlay.options or overlay.name in self._lost:
                continue
            with self._reported(overlay):
                address(number(overlay.options["sentinel"].value, overlay.position("sentinel")), overlay.position("sentinel"))
                value = overlay.option("is", 0)
                if not 0 <= value <= 0xFF:
                    raise AsmError(f"byte must be in range(0, 256), not {brief(value)}", overlay.options["is"])

    def _loaded_from(self, addr):
        """The Item that is loaded at an address, which is $10000 up in
        XRAM, and its Section."""
        for segment in self._segments:
            if segment.loaded:
                at = addr - 0x10000 * segment.xram
                for item in segment.items:
                    if item.addr <= at < item.addr + item.size and not item.reserved:
                        return item, segment

    def _check_start(self, value, addr):
        """An AsmError if the program cannot begin at this address, which is
        that of a value or of one of those in it."""
        symbols = self._addresses(value)
        if isinstance(plain(value.value), (list, tuple)):
            symbols = [s for s in symbols if s.value == addr]
        for symbol in symbols:
            place = symbol if isinstance(symbol, Place) else symbol.place
            loaded = place.loaded if isinstance(place, Section) else any(s.loaded and s.data for s in place.segments())
            waits = None if loaded else next((p for p in place.around() if isinstance(p, Overlay) and not p.at_start), None)
            if waits or place.turns and not all(part.at_start for part in place.parts if isinstance(part, Overlay)):
                place, why = waits or place, "is not loaded at the start"
            elif place.xram:
                why = "is not in RAM"
            elif isinstance(place, Section) and place.is_room:
                why = "is room"
            elif not loaded:
                why = "is not loaded at the start"
            else:
                continue
            raise AsmError(f"program starts in {place.title}, which {why}")
        if symbols and not self._loaded_from(addr):
            raise AsmError(f"program starts at ${addr:04X}, where nothing is loaded")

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
                out = bytearray()
                for item in asset.items:
                    with self._reported(item):
                        item.addr = len(out)
                        out += self._encode_item(item, asset)
                files[name] = bytes(out)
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

    def _encode_segment(self, segment):
        """Gives a Section its bytes. Returns whether every item has them."""
        self._bytes_of(segment)
        mistakes = [*segment.mistakes]
        for item in segment.items:
            if not item.size:  # an .assert, or a constant
                try:
                    self._encode_item(item, segment)
                except Exception as e:
                    mistakes.append((item, e))
        for item, mistake in mistakes:
            with self._reported(item):
                if mistake:
                    raise mistake
        return not mistakes

    @staticmethod
    def _misplaced(item, segment):
        """Why an Item cannot be in a segment, or None."""
        if isinstance(item, Instruction):
            if segment.xram:
                return f"instruction in {segment.title}, which is in extended RAM"
            if segment.is_room:
                return f"instruction in {segment.title} with 'init=none'"
        elif item.size and isinstance(item, Data) and not item.reserved and segment.is_room:
            return f"value in {segment.title} with 'init=none'"

    def _check_overlap(self):
        """Reports what lies where something else is. Overlays that begin or
        end together take turns, and so does what is in two overlays of the
        whole machine. Bytes that the ROM loads never can share memory with
        others that it loads."""
        index = {id(place): i for i, place in enumerate(self._places)}

        def together(a, b):
            """Whether two that lie in nothing with a place are in memory at one time."""
            a, b = (None if isinstance(p.holder, Rest) else p.holder for p in (a, b))
            return not a or not b or a in b.around() or b in a.around()

        def report(last, place, whole=False, rom=None):
            """rom is where their bytes meet and by how many, for two that
            would take turns, but for both being loaded by the ROM."""
            # Blame the one that comes later in the source.
            first, second = sorted((last, place), key=lambda p: index[id(p)])
            at = max(place.start, last.start)
            at, by = rom or (at, min(place.end, last.end) - at)
            why = ": both are loaded at the start" * bool(rom)
            for moving, rest in (first, second), (second, first):
                if isinstance(rest.root, Rest) and moving in rest.root.behind:
                    first, second = rest, moving
                    why = ": what has no address goes on there" + ("" if isinstance(moving, Overlay) or moving.block or not moving.given_name else (
                        f". Leave out the '{moving.own[0]}=', and {moving.title} comes after the segments of the lines before it"))
            names = [p.title if p.named or not p.block else f"{p.title} in {p.block.title}" for p in (first, second)]
            if first.kind == second.kind and not whole and first.named and second.named:
                names[0] = f"'{first.path}'"
            self._error(f"{names[1]} overlaps {names[0]} by {bytes_of(by)} at ${at:04X}{why}", None, second.where)

        lasting = []  # those that reach past the start of the next
        found = [p for p in self._places if p.size and not p.free and (p.alone or isinstance(p.holder, Rest)) and not isinstance(p, Rest)]
        for place in sorted(found, key=lambda p: (p.xram, p.start)):
            lasting = [p for p in lasting if p.xram == place.xram and p.end > place.start]
            other = next((p for p in lasting if not p.shares_with(place) and together(p, place)), None)
            if other:
                report(other, place)
            lasting.append(place)
        for holder in self._places:
            parts = sorted((p for p in holder.parts if p.size), key=lambda p: p.start) if holder.turns and not holder.free else ()
            for i, place in enumerate(parts):
                for other in parts[:i]:
                    if other.end > place.start and not place.shares_with(other) and not (place.flows and other.flows):
                        report(other, place, True)
                        break
        clean = not self.errors
        last = None  # of the runs of bytes that the ROM loads, the one that reaches furthest
        runs = (run for segment in self._segments if segment.loaded for run in segment.spans())
        for run in sorted(runs, key=operator.itemgetter(0, 1)) if clean else ():
            xram, start, end, place = run
            if last and last[0] == xram and last[2] > start:
                report(last[3], place, rom=(start, min(end, last[2]) - start))
            last = run if not last or (xram, end) > (last[0], last[2]) else last

    # -- Results

    def value(self, name):
        """The value of a name in the finished program, which for a label is a
        Symbol, or a def of its source."""
        self.build()
        return unmade(self._symbol(name, self._outermost).value)

    def bytes(self, name):
        """The bytes() of a segment, an overlay or a label."""
        value = self.value(name)
        if not isinstance(value, Symbol):
            raise KeyError(name)
        return bytes(value)

    def assets(self):
        """The assets, in the order of the source: the bytes by the name."""
        self.build()
        return dict(self._files)

    def rom(self, *others):
        """The program as a ROM. What other Programs load, and their assets,
        go in too."""
        for other in others:
            if not isinstance(other, Program):
                raise TypeError(f"expected a Program, not {described(other)}")
        rom = ROM()
        self._join(rom)
        start = self._reset_vector()
        if start is not None and 0xFFFC not in rom.data:
            rom.add_reset_vector(start)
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

    def _reset_vector(self):
        """The address at $FFFC, where the 6502 starts: what the source puts
        there, or else the address of reset. None if there is neither."""
        own = {a: data[a - addr] for addr, data in self.pieces for a in (0xFFFC, 0xFFFD) if addr <= a < addr + len(data)}
        if own:
            item = self._loaded_from(min(own))[0]
            if len(own) == 1:
                self._error("reset vector must be 2 bytes, not 1", None, item.where)
            start = own.get(0xFFFC, 0) | own.get(0xFFFD, 0) << 8
            at = item.addr if isinstance(item, Data) else 0x10000
            for value in item.values if at <= 0xFFFC else ():
                after = at + item.count(value.value)
                if at <= 0xFFFC < after:
                    with self._reported(item):
                        self._check_start(value, start)
                at = after
            self._check()
            return start
        start = self._names.get("reset")
        if start is None:
            return None
        pos = start.source.pos if isinstance(start, Constant) and start.where else None
        try:
            addr = address(number(start.value, pos), pos)
            try:
                self._check_start(start, addr)
                return addr
            except AsmError as e:
                self._error(e.text, pos, start.where)
        except AsmError as e:
            self._error(f"invalid 'reset': {e.text}", pos, start.where or self._top())
        self._check()

    def write(self, path, *others):
        """Writes the ROM, with other Programs in it, and beside it the
        ELF file of this one, with its names and lines. The warnings go to
        stderr."""
        rom = self.rom(*others)
        if 0xFFFC not in rom.data:
            self._warn("ROM cannot start: symbol 'reset' is not defined", self._top())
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
        """What is where in memory, and the assets, as a text. After the
        addresses come the bytes of values and of room, and what is left: by
        how much something can grow until its limit, and how many bytes of a
        region or of free memory hold nothing. What is in a region or an overlay
        follows it, further in. Extended RAM follows RAM in the same form."""
        self.build()
        rows = []

        def add(start, end, name, left=None, data=0, room=0):
            last = f"-${end - 1:04X}" if start < end else ""
            rows.append(f"${start:04X}{last:6}{data or '':>8}{room or '':>8}{'' if left is None else left:>8}  {name}")

        def add_gap(start, end, xram):
            # The page of the stack is not free.
            for low, high in ((0, 0x10000),) if xram else ((0, 0x100), (0x100, 0x200), (0x200, 0xFF00)):
                low, high = max(start, low), min(end, high)
                if low < high:
                    stack = not xram and 0x100 <= low < 0x200
                    add(low, high, "(the stack)" if stack else "(free)", None if stack else high - low)

        def add_place(place, before="", block=None):
            """A place and what is in it. block is the Overlay whose block
            the place above it is or is in: a place of another block has
            its whole name."""
            notes = [place.init] if isinstance(place, Section) else [f"{'an' if isinstance(place, Overlay) else 'a'} {place.kind}"]
            if "sentinel" in place.options:
                value = place.option("is")
                notes.append(f"there while {place.given['sentinel'][0][0]}{'' if value is None else f' = {value}'}")
            if isinstance(place, Overlay) and place.init:
                notes.append(f"init={place.init}")
            also = "also " * (isinstance(place, Section) and place.loaded)
            for home in dict.fromkeys(home for _, home in place.users if home):
                where = f'the asset "{home.name.value}"' if isinstance(home, Asset) else home.name
                notes.append(f"{also}in {where}")
            counts = () if isinstance(place, Region) else (sum(s.data for s in place.values), place.vacant)
            add(place.start, place.end, before + ", ".join([place.name if place.block is block else place.path, *notes]), place.left(), *counts)
            parts = [part for part in place.parts if part.size or isinstance(part, Region)]
            if place.free or place.turns:  # as they lie in memory, and not as the source has them
                parts.sort(key=lambda part: part.reach[0])
            for part in parts:
                add_place(part, before + "  ", place if isinstance(place, Overlay) else place.block)

        for xram, title in (False, "RAM"), (True, "XRAM"):
            spans = [part for p in self._places if p.xram == xram and (not p.holder or p.holder.xram != xram)
                     for part in (p.parts if isinstance(p, Rest) else [p]) if part.size or isinstance(part, Region)]
            if xram and not spans:
                continue
            rows += [""] * bool(rows) + [f"{title:<11}{'bytes':>8}{'room':>8}{'left':>8}"]
            last = 0
            for place in sorted(spans, key=lambda p: p.reach[0]):
                add_gap(last, place.reach[0], xram)
                add_place(place)
                last = max(last, place.reach[1])
            add_gap(last, 0x10000, xram)
        if self._files:
            rows += ["", f"{'Assets':<11}{'bytes':>8}"] + [f"{len(data):19}{name:>{len(name) + 18}}" for name, data in self._files.items()]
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
            if not item.reserved:
                runs[-1][1].extend(item.encode())
        runs = [run for run in runs if run[1]] or runs  # a label says nothing more
        times = [i.cycles for i in items if isinstance(i, Instruction)]
        width = 4 if times else 8  # leaves room for the cycles
        rows = [
            f"{addr + i:04X}  {data[i : i + width].hex(' ').upper()}"
            for addr, data in runs for i in range(0, len(data) or 1, width)]
        if times:
            rows[0] = f"{rows[0]:<19}{Cycles(*map(sum, zip(*times)))}"
        elif len(rows) > 2 and all(isinstance(i, (Align, Label)) or i.reserved for i in items):
            rows[1:] = ["      ..."]
        return rows


# ---- The ELF file


class ElfWriter:
    """Puts a finished Program in an Elf."""

    def __init__(self, program):
        self.program = program
        self.elf = Elf(entry=program._reset_vector() or 0)
        self.dwarf = Dwarf()
        self.folder = os.getcwd()  # the one that the units name their files from
        self.units = {}  # by the Overlay, or None
        self.strings = Strings()
        self.symbols = []
        self.declared = []  # a unit, a Die of it and the Item or the Place that it describes
        self.homes = {}  # of each Section, its sections: where each begins, and its index
        self.segments = [p for p in program._places if isinstance(p, Section) and p.size]
        for segment in self.segments:
            self.homes[segment] = [(fields["addr"], self.elf.add(segment.path, **fields)) for fields in self.sections(segment)]
        self.xram = self.xram_home()
        self.empty = {}  # the index of a section with nothing, of each Overlay that has no Section of its own
        self.names = {}  # of each Label, by its id
        self.classes = {}  # the name of each structure, by its id
        scopes = [*self.scopes(program._outermost, "")]
        for scope, before in scopes:
            self.add_classes(scope, before)
        for scope, before in scopes:
            self.add_names(scope, before)
        self.walk = StackWalk(self)
        self.routines = self.called()
        for segment in program._places:
            if isinstance(segment, Section):
                self.add_labels(segment)
        for segment in self.segments:
            if not segment.xram:
                self.add_lines(segment)
        self.add_declarations()
        frames = self.walk.add_frames()
        self.dwarf.add_to(self.elf)
        rows = []
        for segment, homes in self.homes.items():
            overlay = segment.within
            places = [0xFFFFFFFF] * 2
            if overlay in self.units and overlay:
                places = self.units[overlay].at, frames.get(overlay, 0xFFFFFFFF)
            region = self.region(segment)
            names = overlay and overlay.path, region and region.path
            rows += [(home, int(segment.xram), names, places) for _, home in homes]
        if self.xram is not None and all(self.xram != row[0] for row in rows):
            rows.append((self.xram, 1, (None, None), [0xFFFFFFFF] * 2))
        for overlay, home in self.empty.items():
            region = self.region(overlay)
            rows.append((home, int(overlay.xram), (overlay.path, region and region.path), [0xFFFFFFFF] * 2))
        self.add_overlays()
        self.elf.add_memory(rows, self.strings)
        self.elf.add_symbols(self.symbols, self.strings)

    def xram_home(self):
        """The index of the section that the names of a Region of XRAM, and
        of a Section there with no bytes, are in, which tells that they are
        addresses there: the first of XRAM that is in no Overlay, or an empty
        one when the program has none. None without such a name."""
        if not any(isinstance(p, (Region, Section)) and p.given_name and p.xram for p in self.program._places):
            return None
        for segment in self.segments:
            if segment.xram and not segment.within:
                return self.home(segment, segment.start)
        return self.elf.add(".xram", data=None, size=0, kind=Elf.NOBITS, flags=Elf.WRITE, addr=0)

    def overlay_home(self, overlay):
        """The index of the section that the names of an Overlay are in,
        which tells that they are there with it: one of its own, and not of
        an Overlay in it, or else an empty one."""
        found = [segment for segment in overlay.values if segment in self.homes]
        if found:  # the one where its address is
            return self.home(min(found, key=lambda s: (not s.data, s.xram != overlay.xram)), overlay.start)
        if overlay not in self.empty:
            flags = Elf.WRITE | (0 if overlay.xram else Elf.ALLOC)
            self.empty[overlay] = self.elf.add(overlay.path, data=None, size=0, kind=Elf.NOBITS, flags=flags, addr=overlay.start)
        return self.empty[overlay]

    def home(self, segment, addr):
        """The index of the section of a Section that an address is in."""
        found = self.homes[segment]
        return max((h for h in found if h[0] <= addr), default=found[0])[1]

    @staticmethod
    def sections(segment):
        """The fields of the sections of a Section: one for each run of
        bytes, and one for each room between them."""
        flags = 0 if segment.xram else Elf.ALLOC
        if segment.end <= 0x100 and not segment.xram:
            flags |= Elf.ZEROPAGE
        code = {i.addr for i in segment.items if isinstance(i, Instruction)}
        last = segment.start
        for start, data in [*segment.pieces(), (segment.end, b"")]:
            if start > last:
                yield {"data": None, "size": start - last, "kind": Elf.NOBITS, "flags": flags | Elf.WRITE, "addr": last}
            last = start + len(data)
            if data:
                kind = Elf.WRITE if code.isdisjoint(range(start, last)) else Elf.EXEC
                yield {"data": data, "flags": flags | kind | Elf.LATER * (segment.init == "bytes"), "addr": start}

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
                start=place.reach[0], end=place.reach[1], xram=place.xram)
            if isinstance(place, Overlay):
                row["at_start"] = place.at_start
                if "sentinel" in place.options:
                    at = place.options["sentinel"].value
                    row["sentinel"] = int(at) + 0x10000 * (isinstance(at, Symbol) and at.__place__.xram), place.option("is")
            row["waits"] = self.waits(place)
            rows.append(row)
        if rows:
            self.elf.add_overlays(rows, self.strings)

    def waits(self, place):
        """Where the program keeps the bytes of a place until it loads
        them, if one .byte or .asset has all of them: the name of the asset
        or the index of the section, with whether that is in XRAM or None for
        an asset, where they begin in it, and how many they are. Else None."""
        found = place.spans()
        if not found or any((a[0], a[2]) != b[:2] for a, b in zip(found, found[1:])):
            return None
        start, end = found[0][1], found[-1][2]
        for kept in place.keepers():
            before = sum(run[2] - run[1] for run in kept.spans() if run[1] < start)
            for item, segment in kept.users:
                at = self.offset(item, kept)
                if at is None:
                    continue
                if isinstance(segment, Asset):
                    return segment.name.value, None, item.addr + at + before, end - start
                if segment in self.homes:
                    home = self.home(segment, item.addr)
                    return home, segment.xram, item.addr - self.elf.sections[home].addr + at + before, end - start
        return None

    @staticmethod
    def offset(item, place):
        """Where the bytes of a place begin in a Data, or None if that has
        them in no other form than what a function made of them."""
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
        found = set()
        for segment in self.segments:
            for item in [i for i in segment.items if isinstance(i, Label)]:
                place = segment, item.addr
                if id(item) in self.names and not item.type and not item.offset and place in self.walk.items and (
                        place == self.walk.first or place not in self.walk.after):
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
        """The runs of instructions of a Section. Data ends a run."""
        runs = self.unit(segment.within).lines
        end = None
        for item in filter(ITEM_SIZE, segment.items):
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
        variable. Each has the bytes or the room that sizeof() says. A Section
        without bytes is no section, and in no Overlay."""
        unit = self.unit(segment.within if segment.size else None)
        labels = []  # each with the Item that follows it, if that is not only to align
        after = None
        for item in reversed(segment.items):
            if isinstance(item, Label) and id(item) in self.names:
                labels.append((item, after))
            elif item.size and not isinstance(item, Align):
                after = item
        labels.reverse()
        routines = [int(label.value) for label, _ in labels if id(label) in self.routines]
        for label, after in labels:
            name, start = self.names[id(label)], int(label.value)
            size, kind = length, _ = label.length, "object"
            if id(label) in self.routines and after:
                size, kind = min((r for r in routines if r > start), default=segment.start + segment.needs) - start, "function"
                die = unit.add("subprogram", name=name, external=True, low_pc=(Dwarf.ADDR, start), high_pc=(Dwarf.DATA4, size), byte_size=length)
            else:
                size, kind = (size, kind) if label.type else (0, None)
                die = self.add_symbol(unit, name, label.value)
            self.declared.append((unit, die, label))
            self.symbols.append(Elf.Symbol(name, start, size, kind, self.home(segment, start) if segment in self.homes else Elf.ABSOLUTE))

    def add_symbol(self, unit, name, symbol, **more):
        """The Die for a Symbol: a variable, or a label for one that has no
        class."""
        more["address_class"] = 1 if symbol.__place__.xram else None
        if not symbol.__type__:
            size = None
            with contextlib.suppress(AsmError):  # of a subroutine, and of a place
                size = size_of(symbol)
            return unit.add("label", name=name, low_pc=(Dwarf.ADDR, int(symbol)), byte_size=size, **more)
        return unit.add("variable", name=name, external=True, type=self.type(unit, symbol.__type__),
                        location=b"\x03" + int(symbol).to_bytes(4, "little"), **more)  # fmt: skip

    def type(self, unit, cls):
        """The Die for a class. Two structures can differ in no more than the
        namespace or the overlay that they are in."""
        of = cls.__of__ or cls
        name = self.classes.get(id(of), str(of))
        if (name, of) not in unit.types and issubclass(of, int):
            unit.types[name, of] = unit.add("base_type", name=name, encoding=Dwarf.SIGNED if of.__signed__ else Dwarf.UNSIGNED, byte_size=of.__size__)
        elif (name, of) not in unit.types:
            unit.types[name, of] = die = unit.add("union_type" if issubclass(of, Union) else "structure_type", name=name, byte_size=of.__size__)
            for field, (offset, kind) in of.__fields__.items():
                die.add("member", name=field, data_member_location=offset, type=self.type(unit, kind))
        return unit.array(unit.types[name, of], cls.__count__) if cls.__of__ else unit.types[name, of]

    def scopes(self, scope, before):
        """A Scope and all that can be named through it, each with what comes
        before its names. Another name for a namespace is left out."""
        yield scope, before
        for name, item in scope.names.items():
            inner = item if isinstance(item, Scope) and item.title == f"namespace '{name}'" else item.inner if isinstance(item, Overlay) else None
            if inner:
                yield from self.scopes(inner, f"{before}{name}.")

    def add_classes(self, scope, before):
        """The structures of a Scope, also those that no label has."""
        for name, value in scope.env.items():
            if isinstance(value, Type) and value.__mro__[1] in (Struct, Union):
                self.classes.setdefault(id(value), before + name)

    def add_names(self, scope, before):
        """The names of a Scope: those of the Labels are kept for
        add_labels(), and the rest is written. Another name for a symbol is
        artificial, so that a debugger shows that of the label."""
        unit = self.unit(None)
        for value in scope.env.values():
            if id(value) in self.classes:
                self.type(unit, value)
        for name, item in scope.names.items():
            if isinstance(item, Place):
                if isinstance(item, Overlay):
                    home = self.overlay_home(item)
                elif item in self.homes:
                    home = self.home(item, item.start)
                else:
                    home = self.xram if item.xram else Elf.ABSOLUTE
                self.symbols.append(Elf.Symbol(before + name, item.start, item.size, None, home))
            elif isinstance(item, Label):
                self.names[id(item)] = before + name
            elif not isinstance(item, (Macro, Scope)):
                value = item.value
                if isinstance(value, Symbol):
                    place = value.__place__
                    home = self.unit(place.within if place.size else None)
                    self.declared.append((home, self.add_symbol(home, before + name, value, artificial=True), item))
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
        self.items = {}  # each Instruction, by its Section and address
        for segment in writer.segments:
            if not segment.xram:
                self.items.update(((segment, i.addr), i) for i in segment.items if isinstance(i, Instruction))
        self.named = {(segment, i.addr) for segment in writer.segments for i in segment.items if isinstance(i, Label)}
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
                segments = [label.place]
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
        start = self.program._reset_vector()
        at = None if start is None else self.program._loaded_from(start)
        first = self.first = at and (at[1], start)  # where the program starts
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
                runs.append([segment.within, addr, addr, []])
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
    if not PATH.fullmatch(name):
        raise argparse.ArgumentTypeError(f"invalid symbol '{name}'")
    reserved = cannot_name(name.rpartition(".")[2])
    if reserved:
        raise argparse.ArgumentTypeError(reserved)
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
        program.write(out)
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
