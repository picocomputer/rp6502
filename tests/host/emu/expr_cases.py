#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""This script writes the cases for test_expr.c, one line per case: `<want>`, a
tab and the expression. Each `<want>` is the answer Python gives, as JSON or the
name of its exception, when every whole number must be from -2**63 to 2**64-1.
Floats are not allowed, so a float literal, a / or a negative power is an error.
The operators of numbers are only for numbers, where Python has some for texts
and lists too.

addr(), size(), type(), val() and overlay() take a name, not an
expression. Before Python reads a case, each of them becomes a name with the
value that test_expr.c gives it. keys and pads are the machine's, but for keys
in the parentheses of uint8(), its like and xram(): there it is the program's,
which has a keys too. What follows a name of the program belongs to it, so
t[1] is a name of its own. len() of such a name alone is a number that test_expr.c
knows, and any other len() is Python's.

A text has double quotes and Python's escapes, and becomes a name too. A character in
single quotes is its number, so it becomes that number."""

import argparse
import ast
import io
import json
import operator
import random
import re
import tokenize
import types
import warnings
import zlib

# test_expr.c has the same names.
NAMES = {
    "a": 7,
    "b": -3,
    "p.q": 0x1234,
    "INT64_MAX": 2**63 - 1,
    "INT64_MIN": -2**63,
    "keys": 0x20,
    "screenshot": 0x21,
    "t": 0x40,
    "t[1]": 0x42,
    "t[7]": 0x4E,
    "t[-1]": 0x4A,
    "p.r[1].s": 0x1250,
    "addr(a)": 7,
    "addr(keys)": 0x20,
    "addr(t[1])": 0x42,
    "size(t)": 12,
    "size(t[1])": 2,
    "size(p.q)": 2,
    "len(t)": 6,
    "len(t[1])": 3,
    "len(gone)": 2,
    "val(a)": 99,
    "val(t[1])": 5,
    "type(t)": "uint16[6]",
    "overlay(t)": None,
}

# The lookups that test_expr.c refuses, as for a constant's size.
REFUSED = {"val(b)"}

class Mem(int):
    """A number that comes from memory, with its size in bytes for crc()."""


def cut(bits, signed):
    """What test_expr.c has in memory at an address: the address itself, cut
    to the size of the number. With a count it is a list."""
    def number(addr):
        v = addr % (1 << bits)
        v = Mem(v - (1 << bits) if signed and v >> (bits - 1) else v)
        v.size = bits // 8
        return v

    def read(addr, count=None):
        return number(addr) if count is None else [number(addr + i * (bits // 8)) for i in range(count)]
    return read


MEMORY = {f"{sign}int{bits}": cut(bits, not sign) for sign in ("u", "") for bits in range(8, 65, 8)}


def crc(v):
    """CRC-32 of a text, a number or a list."""
    if isinstance(v, str):
        return zlib.crc32(v.encode())
    data = b""
    for n in v if isinstance(v, list) else [v]:
        if not isinstance(n, int):
            raise TypeError
        size = getattr(n, "size", 0)
        if not size and not 0 <= n <= 255:
            raise ValueError
        data += (n % (1 << 8 * (size or 1))).to_bytes(size or 1, "little")
    return zlib.crc32(data)


class Hash:
    """What the machine has under a name: an entry has a key, and one has a number
    too."""
    def __init__(self, entries, codes):
        self.entries, self.codes = entries, codes

    def __getitem__(self, key):
        if isinstance(key, int) and key in self.codes:
            key = self.codes[key]
        if not isinstance(key, str) or key not in self.entries:
            raise KeyError(key)
        return self.entries[key]

    def __getattr__(self, key):
        return self[key]

    def __bool__(self):
        return any(self.entries.values())


KEYS = Hash({"a": True, "b": False, "1": 7, "word": "caf\u00e9", "at": [[1, 2], [3, 4]], "none": None}, {4: "a", 5: "b"})
WORDS = {"keys": KEYS, "pads": [KEYS, Hash({"a": 0, "b": 0}, {})]}

# A lookup, with spaces allowed before the ( and around the name.
FORM = re.compile(r"(?<![\w.$])(addr|size|type|val|overlay)[ \t]*\([ \t]*([A-Za-z_](?:[\w.]|\[-?\d\])*)[ \t]*\)")

# A character, with what rp6asm.py takes for one, and what else is in quotes.
CHARACTER = re.compile(r"'(?:\\.[^']*|[^'\\]*)'")

TEXT = re.compile(r'"(?:\\.|[^"\\])*"')
ESCAPE = re.compile(r"\\(?:x[0-9a-fA-F]{2}|u[0-9a-fA-F]{4}|U[0-9a-fA-F]{8}|[0-7]{1,3}|(.))")
ESCAPES = dict(zip("abfnrtv\\'\"", "\a\b\f\n\r\t\v\\'\""))

EDGES = [
    "INT64_MIN // -1", "INT64_MIN % -1", "-INT64_MIN", "INT64_MIN * -1",
    "INT64_MAX + 1", "INT64_MIN - 1", "9223372036854775807",
    "9223372036854775808", "-1 << 63", "1 << 63", "0 << -1", "0 << 1000",
    "1 << 64", "-1 >> 100", "5 >> 64", "1 >> -1", "010", "00", "0_0",
    "0_1", "1 // 0 + nope", "nope + 1 // 0", "-2 ** 2", "2 ** -1",
    "0 ** -1", "(-8) ** -1", "1 ** -1", "2 ** 3 ** 2", "0 ** 0",
    "(-2) ** 63", "2 ** 62", "2 ** 63", "(-2) ** 64", "(-1) ** INT64_MAX",
    "2 ** INT64_MAX", "INT64_MIN ** 1", "1 < 2 < 3", "1 < 3 < 2",
    "1 < 0 < 1 // 0", "0 and 1 // 0", "1 or nope", "nope or 1", "not 0",
    "not 5", "2 or 3 and 0", "0 or 0", "0x_FF", "$FF_FF", "$_FF", "0b_101",
    "0o17", "0B1", "0X1f", "0x1e3", "$1E3", "1_000", "1__000", "1_", "0x",
    "$", "5 % -3", "-5 // 3", "-7 // 2", "-7 % 2", "p.q + 1", "a + b * a",
    "6 / 2", "1 / 0", "nope / 2", "1 // 0 + 1 / 2", "1 or 1 / 2",
    "1.5 * 2", "2 * 1.5", "1 / 2 + 1.5", "1.5 + 1 / 2", ".5e1", "1.e5",
    "1.", ".5", "2.5e-3", "1E3", "1e+", "010.5", "01e1", "0_9.5", "1e309",
    "1 and.5", "0 or.5", "not.5", "1e3 / (1", "(1", "1)", "()", "", "1 1",
    "a +", "not", "- not 1", "1 < not 1", "f(1)", "1 if 1 else 2", "1 = 1",
    "\"a\"", "1j",
    "18446744073709551615", "18446744073709551616", "-9223372036854775808", "-9223372036854775809",
    "INT64_MAX * 2 + 1", "INT64_MAX * 2 + 2", "18446744073709551615 - 18446744073709551615",
    "-18446744073709551615 + 18446744073709551615", "~18446744073709551615", "~INT64_MAX",
    "18446744073709551615 ^ -1", "18446744073709551615 | -1", "18446744073709551615 & -1", "INT64_MIN & -2",
    "18446744073709551615 // -1", "18446744073709551615 // -2", "18446744073709551615 % -2", "2 ** 64 - 1",
    "2 ** 63 * 2 - 1", "18446744073709551615 >> 63", "1 << 63 << 1", "-1 < 18446744073709551615",
    "INT64_MIN < INT64_MAX * 2", "INT64_MIN // 1", "INT64_MIN * 1", "0 * INT64_MIN", "INT64_MIN >> 63",
    "True", "False", "None", "True + True", "True == 1", "not None", "None == 0", "None == None", "~True", "-True",
    "True & False", "True | 0", "True ^ True", "+True", "True < 2", "true", "None + 1", "None < 1", "not \"\"",
    "\"\" or 5", "[] or \"x\"", "0 or None", "\"a\" == \"a\"", "\"a\" == 'a'", "\"a\" != \"b\"", "\"a\" + \"b\"",
    "\"a\" * 2", "\"a\" < \"b\"", "[1] + [2]", "[1] < [2]", "[1, 2] == [1, 2]", "[1, 2] == [1, 3]", "[1] == [1, 2]",
    "[1, True, None, \"x\", [2]]", "[1, 2,]", "[,]", "[1 2]", "[1, 2", "[", "]", "[]", "[1](0)", "1, 2",
    "\"b\" in \"abc\"", "\"\" in \"\"", "\"d\" in \"abc\"", "\"d\" not in \"abc\"", "1 in \"abc\"", "1 in [1, 2]",
    "True in [1, 2]", "3 not in [1, 2]", "[1] in [[1], 2]", "1 in 1", "\"a\" in None", "not 1 in [1]", "1 not 2", "1 not",
    "1 in [1] in [[1]]", "1 in [2] in 3 // 0", "\"a\" in keys", "in", "1 is 1", "None is None",
    "\"caf\u00e9\"[3]", "\"caf\u00e9\"[-1]", "\"caf\u00e9\"[4]", "\"caf\u00e9\"[-5]", "\"abc\"[1:]", "\"abc\"[:-1]",
    "\"abc\"[::-1]", "\"caf\u00e9!\"[::-2]", "\"abc\"[5:]", "\"abc\"[-9:2]", "\"abc\"[::0]", "\"abc\"[2:0:-1]",
    "\"abc\"[None:2]", "\"abc\"[:]", "\"abc\"[::]", "\"abc\"[]", "\"abc\"[:::]", "\"abc\"[\"a\"]", "\"abc\"[None]",
    "\"abc\"[True]", "\"abc\"[1:\"a\"]", "\"abc\"[0:3:18446744073709551615]", "\"abc\"[INT64_MIN:18446744073709551615]",
    "\"abc\"[::INT64_MIN]", "[1, 2, 3][1:][0]", "[1, 2, 3][-1]", "[1, 2, 3][3]", "[1, 2, 3][::2]", "[1, 2, 3][::-1]", "[[1, 2], 3][0][1]",
    "[1, 2][0", "1[0]", "None[0]", "1 [0]", "[1] [0]", "a[0]", "18446744073709551615 in [18446744073709551615]",
    r'"\t\"\\\x41\101\0\x7f\e"', r'"\t\"\\\x41\101\0\x7f\x1b"', r'"\?"', r'"\x4"', r'"\x4g"', r'"\xe9\u20ac\U0001F600"', r'"\ud800"', r'"\x"', r'"\400"',
    "\"abc", "\"", "\"a\" \"b\"", "\"a\"1", "\"'\" == \"\\'\"", "\"# (\"", "\"uint8(1)\"",
    "keys.a", "keys[\"a\"]", "keys[4]", "keys[5]", "keys[\"1\"]", "keys.1", "keys[1]", "keys.nope", "keys[\"nope\"]", "keys[None]",
    "keys.word[-1]", "keys.at[1][0]", "keys.a.b", "keys[\"at\"] == [[1, 2], [3, 4]]", "pads[0].word", "pads[1].a", "pads[2]", "pads[-1].b",
    "pads[0][\"a\"] + 1", "keys . a", "keys and 1", "pads[1] and 1", "not pads[1]", "keys == keys", "keys + 1", "keys[0:1]", "len(keys)",
    "keys", "keys + 1", "1 + keys.a", "1 keys", "(keys).a", ".nope", "1 or .nope", ".", ". keys", "..keys", "-keys.a",
    "[keys.a, pads[0][\"1\"]]", "\"f\" in.keys.word", "not.keys.a", "0 or keys.b", "\"abc\"[keys.a]",
    "\"a\".b", "[1].b", "keys.", "keys[", "keys.a(1)",
    "uint8(300, 2)", "uint16(300, 1)", "int8(127, 3)", "uint8(1, 0)", "uint8(1, -1)", "uint8(1, 2)[1]", "uint8(1, 2, 3)", "uint8(1,)", "uint8(1, 2,)", "crc(1,)", "(1,)", "uint8(,)", "uint8(1,,)",
    "uint8(\"a\")", "uint8(1, \"a\")", "uint24(-1)", "int24(-1)", "int40(1 << 39)", "uint48(-2)", "int56(-3)", "uint64(-1)", "int64(-1)",
    "uint12(1)", "uint72(1)", "uint(1)", "int0(1)", "uint08(1)", "uint24(xram(-1), 2) == [16777215, 2]", "300 in uint16(298, 3)",
    "crc(\"\")", "crc(\"caf\u00e9\")", "crc([1, 2, 255])", "crc([1, 256])", "crc(5)", "crc(-1)", "crc(None)", "crc([\"a\"])", "crc(uint16(300))",
    "crc(uint16(300, 3)[1:])", "crc([uint16(300), 5])", "crc(uint16(5) + 1)", "crc(int8(200))", "crc(int64(-5))", "crc()", "crc(1", "crc", "crc(screenshot)",
    "len((t))", "len( t[1] )", "len((t)[1])", "len(gone)", "gone", "len(gone) + len(t) * 2", "len(t[keys.a])", "len(t[len(t) - 5])", "len([t])", "len([gone])",
    "len(a)", "len(t + 1)", "len(0 or t)", "len(t or 0)", "len(t == t)", "len(-t)", "len((t) + 1)", "len((t + 1))", "len(nope)", "len(nope[0])", "len(t[2])", "len(t,)", "len(t, 1)",
    "len(5)", "len(None)", "len(True)", "len(\"caf\u00e9\")", "len(\"\")", "len([])", "len([1, [2, 3]])", "len(uint8(300, 3))", "len(uint8(300))", "len(uint16(1, 0))",
    "len(keys)", "len(pads)", "len(keys.word)", "len(keys.at[0])", "len(keys.none)", "uint8(len(keys.word))", "uint8(len(keys))", "len(\"abc\"[1:])", "len(hex(255))", "len(val(a))",
    "len(type(t))", "0 and len(nope)", "1 or len(5)", "len()", "len(", "len(t", "len", "len(t)[0]", "len(t) in [6]", "p.len(t)", "len.x(t)", "[len(t), len(gone), len(t)]",
    "count(t)", "count", "hex(255)", "hex(-5)", "hex(0)", "hex(True)", "hex(2 ** 64 - 1)", "hex(-2 ** 63)", "hex(2 ** 64)", "hex(a)", "hex(uint16(300))", "hex(\"5\")", "hex([1])",
    "hex(None)", "hex(keys)", "hex(1.5)", "hex()", "hex(1, 2)", "hex", "hex(nope)", "hex(255)[2:]", "hex(255) == \"0xff\"", "\"ff\" in hex(255)", "0 and hex(None)", "hex(hex(1))",
    "None is None", "5 is None", "5 is not None", "None is not None", "keys.none is None", "keys is None", "[] is None", "\"\" is None", "overlay(t) is None", "a is not None and a",
    "1 is None is None", "None is None is None", "None is None == None", "1 == 1 is not None", "1 in [1] is not None", "not None is None", "0 and nope is None", "nope is None",
    "uint8(a) + 1 is None", "1 is None + 1", "1 is None or 2", "1 is 1", "1 is not 1", "None is 1", "1 is", "1 is not", "is None", "is", "1 is not not None", "1 is not in [1]", "1 is is None",
    "1 is None None", "1 is None[0]", "None is a", "1 not is None", "1 isnot None", "t[2 ** 63 - 1]",
    "screenshot", "screenshot", "crc(screenshot)", "crc( screenshot ) == 1234", "crc(screenshot + 1)", "crc(. screenshot)", "crc(1, 2)", "crc(True)", "crc([])", "crc([[1]])", "size(t) + 1", "len(t) * 2",
    "size( t ) - len (t)", "size(p.q)", "1 or size(b)", "size(nope)", "size(src/m.c/t)", "size(t + 1)", "size(keys)", "size(5)",
    "address(a)", "define(b)", "src/m.c/t",
    "addr(a) + size(t[1])", "addr(keys)", "val(a) * 2", "val( t[1] ) == 5", "val(b)", "val(nope)", "type(t)[:4]", "type(t) == \"uint16[6]\"",
    "overlay(t) == None", "not overlay(t)", "type(nope)", "addr(t) == t", "size(t)[0]", "val", "addr", "len(a)", "0 and val(nope)",
    "t", "t[1]", "t[0]", "t[a]", "t [ 1 ] + 1", "(t)[1]", "t[True]", "t[\"a\"]", "t[None]", "t[1:2]", "t[:]", "t[]", "t[1", "t[1,2]", "t[2 ** 63]",
    "t[-1]", "t[1][0]", "t[nope]", "t[1 // 0]", "t[1.5]", "p.r[1].s", "p.r[1]", "p . r [ 0 + 1 ] . s", "p.r[uint8(1)].s", "uint16(t[1])", "[t[1]][0]",
    "uint16(t, 3)[1]", "uint8(keys)", "uint8(keys + 1)", "uint8(keys.a)", "uint8(keys[0:1])", "keys[0:1]", "uint8(pads[0].a)",
    "uint8(crc(screenshot)) == uint8(crc(0x21))", "uint8(1)and keys.a", "uint8(t[keys - 31])", "t[keys.a]", "uint8(1, keys)[1:2]",
    "size()", "size( )", "size(t", "(size(t)", "size(t))",
    "size((t)", "size(t)(1)", "size", "size + 1", "p.size(t)",
    "size.x(t)", "notsize(t)", "not size(t)", "f(t)",
    "size(t)/2", "2 ** len(t)", "-size(b)", "len(t)",
    "size(t)and 1", "size(t)or 0", "size(t)1", "size(t)size(t)",
    "$size(t)", "1size(t)", "size(t)if 1 else 2",
    "uint8(300)", "int8(200)", "int16(-1) + uint16(-1)", "int32(1 << 31)",
    "uint16(xram(1) + 7) == 8", "xram.uint16(1)", "uint8(uint16(70000) + 1)", "uint8 (a)",
    "-int8(a)**2", "uint8(a) < 8 < uint16(p.q)", "0 and uint8(nope)",
    "uint8(nope)", "rom.uint8(1)", "x.y.uint8(1)", "uint8()", "uint8(1, 2)",
    "uint8(1", "uint8", "uint8 + 1", "uint8(1 / 2)", "uint8(1.5)",
    "uint8(1 // 0)", "uint8(size(t))", "uint64(1)", "uint8(1)(2)",
    "uint8(1)and uint8(256)", "uint8.x(1)",
    "xram(5)", "xram(uint16(300)) + 1", "uint8(xram(uint16(300) + 1), 2)", "xram ($10) - 1", "-xram(3) ** 2",
    "xram()", "xram(1, 2)", "xram(1,)", "xram(1", "xram", "xram + 1", "xram(None)", "xram([1])", "xram(1 // 0)",
    "0 and xram(nope)", "xram(nope)", "xram(1)(2)", "p.xram(1)", "xram.x(1)", "crc(uint8(xram(0), 4))",
    "'h'", "' '", "'('", "')' + 1", "'\"'", "'#'", "uint8('A' + 256) == 'A'",
    "('a'|32)-'a'", "'0'<='7'<='9'", "'a'or 1", "'a'and'b'",
    r"'\''", r"'\\'", r"'\"'", r"'\a'", r"'\b'", r"'\f'", r"'\n'", r"'\r'",
    r"'\t'", r"'\v'", r"'\0'", r"'\33'", r"'\101'", r"'\377'", r"'\400'",
    r"'\x41'", r"'\xb3'", r"'\xFF' == 255", "''", "'ab'", "'\u00e9'", r"'\q'",
    r"'\8'", r"'\x4'", r"'\?'", r"'\x414'", r"'\1011'", r"'\nn'", "1 + 'ab'", "1 'ab'",
    "'a''b'", "'a' 'b'", "'a'(1)", "b'a'", "1'a'", "'a'1", "'a", "'",
]

UNARY = {ast.USub: operator.neg, ast.UAdd: operator.pos,
         ast.Invert: operator.invert}
BINARY = {ast.Add: operator.add, ast.Sub: operator.sub,
          ast.Mult: operator.mul, ast.Div: operator.truediv,
          ast.FloorDiv: operator.floordiv, ast.Mod: operator.mod,
          ast.Pow: operator.pow, ast.LShift: operator.lshift,
          ast.RShift: operator.rshift, ast.BitAnd: operator.and_,
          ast.BitOr: operator.or_, ast.BitXor: operator.xor}
COMPARE = {ast.Lt: operator.lt, ast.LtE: operator.le, ast.Gt: operator.gt,
           ast.GtE: operator.ge, ast.Eq: operator.eq, ast.NotEq: operator.ne}

ERRORS = {NameError: "name", ZeroDivisionError: "zero", IndexError: "index", KeyError: "key",
          OverflowError: "overflow", ValueError: "range", TypeError: "type"}


class Big(Exception):
    """A whole number that does not fit in 64 bits."""


class Power(Exception):
    """A negative power, which gives a float in Python."""


class Refused(Exception):
    """A lookup that test_expr.c refuses."""


def forms(text, found):
    """The text with each lookup as a name (_f<n>), whose value goes in found. The
    parentheses keep the name one atom, apart from what is next to it. A lookup
    of anything but a name stays, as a call that is bad."""
    def name(m):
        found[f"_f{len(found)}"] = f"{m.group(1)}({m.group(2)})"
        return f"(_f{len(found) - 1})"

    return FORM.sub(name, text)


def quoted(text, found):
    """The text with each character as its number and each text as a name (_t<n>),
    whose value goes in found, or None for quotes that hold neither. The
    parentheses keep each one atom."""
    bad = False

    def escape(m):
        nonlocal bad
        if m[1]:
            bad = bad or m[1] not in ESCAPES
            return ESCAPES.get(m[1], "")
        code = int(m[0][2:], 16) if m[0][1] in "xuU" else int(m[0][1:], 8)
        bad = bad or 0xD800 <= code < 0xE000
        return chr(code)

    def replace(m):
        nonlocal bad
        if m[0][0] == '"':
            found[f"_t{len(found)}"] = ESCAPE.sub(escape, m[0][1:-1])
            return f"(_t{len(found) - 1})"
        inside = m[0][1:-1]
        value = ESCAPE.sub(escape, inside)
        bad = bad or len(value) != 1 or inside in ("\\", "'") or not inside.isascii()
        return f"({ord(value)})" if not bad else "0"

    text = re.sub(f"{TEXT.pattern}|{CHARACTER.pattern}", replace, text)
    return None if bad or "'" in text or '"' in text else text


def dotted(n):
    if isinstance(n, ast.Name):
        return n.id
    if isinstance(n, ast.Attribute) and dotted(n.value):
        return dotted(n.value) + "." + n.attr
    return None


def rooted(n, ours):
    """Whether n is a name of the program, with what follows it. ours is for what is in
    the parentheses of uint8(), its like and xram()."""
    while isinstance(n, (ast.Attribute, ast.Subscript)):
        n = n.value
    return isinstance(n, ast.Name) and n.id[0] != "_" and (n.id not in WORDS or ours and n.id in NAMES)


def supported(n, ours=False):
    if isinstance(n, ast.Constant):
        return type(n.value) in (int, float, bool, type(None))
    if isinstance(n, ast.Name):
        return True
    if isinstance(n, ast.Attribute):
        return supported(n.value, ours)
    if isinstance(n, ast.List):
        return all(supported(v, ours) for v in n.elts)
    if isinstance(n, ast.Subscript):
        index = n.slice
        if isinstance(index, ast.Slice):
            if rooted(n, ours):
                return False
            index = [v for v in (index.lower, index.upper, index.step) if v]
        else:
            index = [index]
        return supported(n.value, ours) and all(supported(v, ours) for v in index)
    if isinstance(n, ast.UnaryOp):
        return supported(n.operand, ours)
    if isinstance(n, ast.BinOp):
        return type(n.op) in BINARY and supported(n.left, ours) and supported(n.right, ours)
    if isinstance(n, ast.BoolOp):
        return all(supported(v, ours) for v in n.values)
    if isinstance(n, ast.Call):
        name = dotted(n.func)
        ours = ours or name not in ("crc", "len", "hex")
        if name is None or n.keywords or not all(supported(v, ours) for v in n.args):
            return False
        return name in ("crc", "len", "hex", "xram") and len(n.args) == 1 or name in MEMORY and len(n.args) in (1, 2)
    if isinstance(n, ast.Compare):
        return (all(type(op) in COMPARE or type(op) in (ast.In, ast.NotIn)
                    or type(op) in (ast.Is, ast.IsNot) and isinstance(v, ast.Constant) and v.value is None
                    for op, v in zip(n.ops, n.comparators))
                and all(supported(v, ours) for v in [n.left] + n.comparators))
    return False


def fit(v):
    if type(v) is not bool and not -2**63 <= v < 2**64:
        raise Big
    return v


def numbers(*values):
    if not all(isinstance(v, int) for v in values):
        raise TypeError


# Whether a case has what Python's own eval() does not know.
unsure = False


def program_name(n, lookups, ours):
    """A name of the program as test_expr.c has it, with the number of each index."""
    global unsure
    if isinstance(n, ast.Name):
        unsure = unsure or n.id in WORDS
        return n.id
    name = program_name(n.value, lookups, ours)
    if isinstance(n, ast.Attribute):
        return f"{name}.{n.attr}"
    unsure = True
    index = walk(n.slice, lookups, ours)
    numbers(index)
    return f"{name}[{min(int(index), 2**63 - 1)}]"


def walk(n, lookups, ours=False):
    """Works n out in Python's order, stopping at the first error."""
    global unsure
    if isinstance(n, ast.Constant):
        return n.value if n.value is None else fit(n.value)
    if isinstance(n, ast.Name) and n.id.startswith("_t"):
        return lookups[n.id]
    if rooted(n, ours) or isinstance(n, ast.Name) and n.id.startswith("_f"):
        name = program_name(n, lookups, ours) if rooted(n, ours) else lookups[n.id]
        if name in REFUSED:
            raise Refused
        if name not in NAMES:
            raise NameError(name)
        return NAMES[name]
    if isinstance(n, ast.Name):
        return WORDS[n.id]
    if isinstance(n, ast.List):
        return [walk(v, lookups, ours) for v in n.elts]
    if isinstance(n, ast.Subscript):
        v = walk(n.value, lookups, ours)
        if isinstance(n.slice, ast.Slice):
            parts = [walk(p, lookups, ours) if p else None for p in (n.slice.lower, n.slice.upper, n.slice.step)]
            if not isinstance(v, (str, list)):
                raise TypeError
            return v[slice(*parts)]
        return v[walk(n.slice, lookups, ours)]
    if isinstance(n, ast.Attribute):
        v = walk(n.value, lookups, ours)
        if not isinstance(v, Hash):
            raise TypeError
        return v[n.attr]
    if isinstance(n, ast.Call):
        if dotted(n.func) == "crc":
            if dotted(n.args[0]) == "screenshot" and not ours:
                unsure = True
                return 1234
            return crc(walk(n.args[0], lookups, ours))
        if dotted(n.func) == "len" and rooted(n.args[0], ours):
            name = program_name(n.args[0], lookups, ours)
            unsure = True
            if f"len({name})" not in NAMES:
                raise TypeError if name in NAMES else NameError(name)
            return NAMES[f"len({name})"]
        if dotted(n.func) in ("len", "hex"):
            return {"len": len, "hex": hex}[dotted(n.func)](walk(n.args[0], lookups, ours))
        args = [walk(v, lookups, True) for v in n.args]
        numbers(*args)
        if dotted(n.func) == "xram":
            return args[0]
        if len(args) == 2 and args[1] < 0:
            raise ValueError
        if not args[0] < 2**63:
            raise ValueError
        return MEMORY[dotted(n.func)](*args)
    if isinstance(n, ast.UnaryOp):
        v = walk(n.operand, lookups, ours)
        if isinstance(n.op, ast.Not):
            return not v
        numbers(v)
        return fit(UNARY[type(n.op)](v))
    if isinstance(n, ast.BinOp):
        a, b = walk(n.left, lookups, ours), walk(n.right, lookups, ours)
        op = type(n.op)
        numbers(a, b)
        # Python would build a huge number before the check.
        if op is ast.Pow and b >= 65 and abs(a) >= 2:
            raise Big
        if op is ast.LShift and b >= 64 and a:
            raise Big
        if op is ast.Pow and b < 0 and a:
            raise Power
        if op is ast.RShift and b >= 2**63:
            return -1 if a < 0 else 0
        if op is ast.LShift and b >= 2**63:
            return 0
        return fit(BINARY[op](a, b))
    if isinstance(n, ast.BoolOp):
        v = walk(n.values[0], lookups, ours)
        for x in n.values[1:]:
            if bool(v) == isinstance(n.op, ast.Or):
                break
            v = walk(x, lookups, ours)
        return v
    a = walk(n.left, lookups, ours)
    for op, x in zip(n.ops, n.comparators):
        b = walk(x, lookups, ours)
        if isinstance(op, (ast.In, ast.NotIn)):
            if isinstance(b, Hash):
                raise TypeError
            holds = (a in b) == isinstance(op, ast.In)
        elif isinstance(op, (ast.Eq, ast.NotEq)):
            holds = (a == b) == isinstance(op, ast.Eq)
        elif isinstance(op, (ast.Is, ast.IsNot)):
            holds = (a is None) == isinstance(op, ast.Is)
        else:
            numbers(a, b)
            holds = COMPARE[type(op)](a, b)
        if not holds:
            return False
        a = b
    return True


def show(v):
    if type(v) is float:
        return "float"
    plain = lambda h: {k: x for k, x in h.entries.items() if x}
    return json.dumps(v, ensure_ascii=False, default=plain).replace("\x7f", "\\u007f")


def refused(text):
    """Whether there is a / or a float, which is an error before anything is worked
    out."""
    lines = io.StringIO(text.replace("$", "0x")).readline
    for tok in tokenize.generate_tokens(lines):
        if tok.type == tokenize.OP and tok.string == "/":
            return True
        number = tok.string.lower()
        if (tok.type == tokenize.NUMBER and number[:2] not in ("0x", "0o", "0b")
                and ("." in number or "e" in number)):
            return True
    return False


def answer(text):
    """The want text, and whether eval() should give it too."""
    global unsure
    unsure = False
    lookups = {}
    text = quoted(text, lookups)
    if text is None:
        return "syntax", False
    text = forms(text, lookups)
    try:
        tree = ast.parse(text.strip().replace("$", "0x"), mode="eval")
    except SyntaxError:
        return "syntax", True
    if not supported(tree.body):
        return "syntax", False
    if refused(text):
        return "float", False
    try:
        return show(walk(tree.body, lookups)), not unsure
    except Big:
        return "overflow", False
    except Power:
        return "float", False
    except Refused:
        return "refused", False
    except TypeError:
        return "type", False
    except tuple(ERRORS) as e:
        # To eval() a size without its parentheses is a function, not unknown, and
        # so is a list for what test_expr.c has at an address.
        return ERRORS[type(e)], not unsure and not any(f in text for f in ("int", "crc", "len", "hex", "xram"))


def python(text):
    lookups = {}
    text = forms(quoted(text, lookups), lookups)
    names = {k: v for k, v in NAMES.items() if "." not in k}
    names.update(MEMORY, xram=lambda v: numbers(v) or v, crc=crc, len=len, hex=hex, **WORDS)
    names["p"] = types.SimpleNamespace(q=NAMES["p.q"])
    names.update({k: v if k[1] == "t" else NAMES[v] for k, v in lookups.items() if k[1] == "t" or v in NAMES})
    try:
        return show(eval(text.strip().replace("$", "0x"), {"__builtins__": {}}, names))
    except SyntaxError:
        return "syntax"
    except tuple(ERRORS) as e:
        return ERRORS[type(e)]


def underscores(r, digits):
    if len(digits) < 2 or r.random() < 0.7:
        return digits
    cut = sorted(r.sample(range(1, len(digits)), r.randint(1, len(digits) - 1)))
    return "_".join(digits[i:j] for i, j in zip([0] + cut, cut + [None]))


WHOLES = [0, 1, 2, 3, 5, 7, 10, 31, 32, 53, 62, 63, 64, 65, 100, 255, 256,
          2**31, 2**32, 2**53, 2**53 + 1, 2**62, 2**63 - 1, 2**63, 2**64 - 1,
          2**64, 10**20]


def whole(r):
    n = r.choice(WHOLES)
    if r.random() < 0.4:
        n = r.randrange(2**r.randint(1, 64))
    form = r.randrange(5)
    if form == 0:
        text = underscores(r, str(n))
        return "0" + text if r.random() < 0.05 else text
    prefix, digits = [("0x", f"{n:x}"), ("$", f"{n:X}"), ("0b", f"{n:b}"),
                      ("0o", f"{n:o}")][form - 1]
    if prefix != "$" and r.random() < 0.2:
        prefix = prefix.upper()
    lead = "_" if r.random() < 0.1 else ""
    return prefix + lead + underscores(r, digits)


def digits(r, least, most):
    return underscores(r, "".join(r.choice("0123456789")
                                  for _ in range(r.randint(least, most))))


def float_text(r):
    form = r.randrange(4)
    if form == 0:
        return repr(r.choice([r.random(), r.uniform(0, 1e6),
                              10 ** r.uniform(-330, 308)]))
    if form == 1:
        return r.choice(["1.", ".5", "1e3", "1E+3", "1.e-3", "2.5e-3",
                         "010.5", "01e1", "00.0", "1e309", "5e-324",
                         "1e-400", "0.1", "1.5", "2.5", "0.5", "3.0"])
    lead, tail = digits(r, 0, 20), digits(r, 0, 20)
    text = lead + "." + tail if lead or tail else "1."
    if form == 3:
        text += r.choice("eE") + r.choice(["", "+", "-"]) + digits(r, 1, 3)
    return text


def atom(r):
    k = r.random()
    if k < 0.7:
        return whole(r)
    if k < 0.73:
        return float_text(r)
    if k < 0.78:
        return r.choice(sorted(NAMES.keys() - {"a", "b", "p.q", "keys", "screenshot", "INT64_MAX", "INT64_MIN"})
                        + sorted(REFUSED) + ["size(nope)", "len (t)", "len((t))", "len(nope)"])
    if k < 0.81:
        return repr(chr(r.randrange(128))).replace('"\'"', r"'\''")
    return r.choice(["a", "b", "p.q", "INT64_MAX", "INT64_MIN", "nope"])


# / is rare, because any / makes the whole case an error.
BINOPS = ["or", "and", "<", "<=", ">", ">=", "==", "!=", "|", "^", "&",
          "<<", ">>", "+", "-", "*", "//", "%", "**"]


LETTERS = list("abc 01'#()[]") + ["\u00e9", "\u20ac", r"\n", r"\0", r"\"", r"\x41", r"\\"]


def text(r, depth):
    if depth and r.random() < 0.3:
        return text(r, depth - 1) + index(r, depth - 1)
    return r.choice(['keys.word', '"' + "".join(r.choice(LETTERS) for _ in range(r.randint(0, 6))) + '"'])


def items(r, depth):
    k = r.random()
    if depth and k < 0.3:
        return items(r, depth - 1) + index(r, depth - 1)
    if k < 0.4:
        return r.choice(["keys.at", "keys.at[0]"])
    if k < 0.6:
        kind = r.choice(sorted(MEMORY))
        return f"{kind}({r.randrange(-9, 70000)}, {r.randrange(5)})"
    return "[" + ", ".join(any_value(r, depth - 1) for _ in range(r.randint(0, 4))) + "]"


def index(r, depth):
    def part():
        return "" if r.random() < 0.3 else str(r.randint(-6, 6)) if r.random() < 0.9 else any_value(r, 0)
    if r.random() < 0.5:
        return f"[{r.randint(-4, 4)}]"
    return "[" + ":".join(part() for _ in range(r.randint(2, 3))) + "]"


def any_value(r, depth):
    depth = max(depth, 0)
    k = r.random()
    if k < 0.3:
        return text(r, depth)
    if k < 0.5:
        return items(r, depth)
    if k < 0.6:
        return r.choice(["True", "False", "None", "keys.none", "keys[4]", "pads[1].b", "[]"])
    return expr(r, depth, False)


def values(r, depth):
    """An expression of values of all kinds."""
    k = r.random()
    if depth == 0 or k < 0.2:
        return any_value(r, depth)
    a, b = values(r, depth - 1), values(r, depth - 1)
    if k < 0.45:
        what = r.choice([text, items])
        return f"{what(r, 1)} {r.choice(['in', 'not in'])} {what(r, 1)}"
    if k < 0.6:
        return f"{a} {r.choice(['in', 'not in'])} {b}"
    if k < 0.75:
        return f"{a} {r.choice(['==', '!='])} {b}"
    if k < 0.85:
        return f"{a} {r.choice(['and', 'or'])} {b}"
    if k < 0.9:
        return f"{r.choice(['crc', 'len', 'hex'])}({a})"
    if k < 0.93:
        return f"{a} {r.choice(['is', 'is not'])} None"
    return f"({a}){index(r, 1)}" if k < 0.97 else f"not {a}"


def expr(r, depth, mixed=True):
    k = r.random()
    if mixed and r.random() < 0.3:
        return values(r, min(depth, 3))
    if depth == 0 or k < 0.25:
        return atom(r)
    if k < 0.4:
        return r.choice(["-", "+", "~", "not "]) + expr(r, depth - 1)
    if k < 0.5:
        return "(" + expr(r, depth - 1) + ")"
    op = "/" if r.random() < 0.01 else r.choice(BINOPS)
    space = " " if op in ("or", "and") or r.random() < 0.7 else ""
    return expr(r, depth - 1) + space + op + space + expr(r, depth - 1)


def case(text):
    want, check = answer(text)
    if check:
        got = python(text)
        assert got == want, f"{text}: walk() gives {want}, eval() gives {got}"
    return f"{want}\t{text}\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--emit", required=True)
    ap.add_argument("--seed", type=int, default=6502)
    a = ap.parse_args()
    # Python warns about ~ on True, and about calls and indexes that cannot work.
    warnings.simplefilter("ignore")
    lines = [case(text) for text in EDGES]
    seen = set(EDGES)
    r = random.Random(a.seed)
    while len(lines) < len(EDGES) + 20000:
        text = expr(r, r.randint(1, 4))
        if text not in seen:
            seen.add(text)
            lines.append(case(text))
    with open(a.emit, "w", encoding="utf-8", newline="\n") as f:
        f.writelines(lines)
    print(f"expr_cases.txt {len(lines)} cases")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
