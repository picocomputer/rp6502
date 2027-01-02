#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""This script writes the cases for test_expr.c, one line per case: `<want>`, a
tab and the expression. Each `<want>` is the answer Python gives, as a literal or the
name of its exception, when every whole number must be from -2**63 to 2**64-1.
Floats are not allowed, so a float literal, a / or a negative power is an error.
The operators of numbers are only for numbers, where Python has some for texts,
lists and tuples too.

The names of the program are those of test_expr.c: a number, a Symbol, which is an
address with a class, or a class. keys and pads are the machine's, but for keys
in the parentheses of val(), sizeof() and len(): there it is the program's,
which has a keys too.

A text has double quotes and Python's escapes, and becomes a name. A character in
single quotes is its number, and becomes a name too. %1010 is a number where a value
begins, and there < and > give the low and the high byte of what follows."""

import argparse
import ast
import io
import operator
import random
import re
import tokenize
import warnings
import zlib


class Refused(Exception):
    """An address that no memory has."""


class Number(int):
    """A number with a class, which has a size in bytes."""


class Kind:
    """A class: a number of so many bits, or an array of another class."""
    def __init__(self, bits=0, signed=False, row=None, count=0):
        self.bits, self.signed, self.row, self.count = bits, signed, row, count
        self.size = row.size * count if row else bits // 8

    def __eq__(self, other):
        return isinstance(other, Kind) and str(self) == str(other)

    def __str__(self):
        return f"{self.row} * {self.count}" if self.row else f"{'' if self.signed else 'u'}int{self.bits}"

    def times(self, count):
        """An array has that many times its elements."""
        return Kind(row=self.row, count=self.count * count) if self.row else Kind(row=self, count=count)

    def at(self, address):
        """What test_expr.c has in memory: each number is its address, cut to its size."""
        if self.row:
            return [self.row.at(address + i * self.row.size) for i in range(self.count)]
        v = address % (1 << self.bits)
        return self.number(v - (1 << self.bits) if self.signed and v >> (self.bits - 1) else v)

    def number(self, v):
        v = Number(v)
        v.size = self.bits // 8
        return v

    def filled(self, v):
        if self.row:
            if not isinstance(v, list):
                raise TypeError
            if len(v) != self.count:
                raise ValueError
            return [self.row.filled(x) for x in v]
        numbers(v)
        low = -(1 << self.bits - 1) if self.signed else 0
        if not low <= v < low + (1 << self.bits):
            raise ValueError
        return self.number(v)

    def __call__(self, *args):
        if len(args) != 1:
            raise TypeError
        if not self.row and not isinstance(args[0], (list, tuple)):
            return self.filled(args[0])
        flat = list(flatten(args[0]))
        return (self if self.row else self.times(len(flat))).filled(flat)


class Symbol(int):
    """An address, which knows what is there."""
    def __new__(cls, address, kind=None, name=None, xram=False, size=None, there=True):
        self = int.__new__(cls, address)
        self.kind, self.name, self.xram, self.there = kind, name, xram, there
        self.size = kind.size if kind else size
        return self

    def moved(self, by):
        return Symbol(int(self) + by, xram=self.xram)

    def __getitem__(self, i):
        numbers(i)
        if not self.kind or not self.kind.row:
            raise TypeError
        count = self.kind.count
        if not -count <= i < count:
            raise IndexError
        at = int(self) + i % count * self.kind.row.size if self.there else 0
        return Symbol(at, self.kind.row, self.name and f"{self.name}[{i}]", self.xram, there=self.there)


def flatten(v):
    if isinstance(v, (list, tuple)):
        for x in v:
            yield from flatten(x)
    else:
        yield v


KINDS = {f"{'' if signed else 'u'}int{bits}": Kind(bits, signed) for signed in (False, True) for bits in range(8, 65, 8)}

# The constants of test_expr.c, which Python's own eval() knows too.
CONSTANTS = {"a": 7, "b": -3, "INT64_MAX": 2**63 - 1, "INT64_MIN": -(2**63)}


def array(name, *counts):
    kind = KINDS[name]
    for count in counts:
        kind = Kind(row=kind, count=count)
    return kind


NAMES = {
    **CONSTANTS,
    "p.q": Symbol(0x1234, KINDS["uint16"], "p.q"),
    "p.r": Symbol(0x1240, array("int8", 3, 2), "p.r"),
    "t": Symbol(0x40, array("uint16", 6), "t"),
    "mote": Symbol(0x300, KINDS["uint16"], "mote", xram=True),
    "keys": Symbol(0x20, KINDS["uint8"], "keys"),
    "screenshot": Symbol(0x21, KINDS["uint8"], "screenshot"),
    "code": Symbol(0x200, None, "code"),
    "block": Symbol(0x210, None, "block", size=9),
    "gone": Symbol(0, array("uint16", 2), "gone", there=False),
    "Row": array("uint8", 3),
}

# What only sizeof() finds, as two names have the same size.
SIZES = {"both": Symbol(0, None, "both", size=4, there=False)}


def crc(v):
    """CRC-32 of a text, a number, or those of a list or a tuple."""
    if isinstance(v, str):
        return zlib.crc32(v.encode())
    data = b""
    for n in flatten(v):
        numbers(n)
        size = n.size if isinstance(n, Number) else 0
        if not size and not 0 <= n <= 255:
            raise ValueError
        data += (n % (1 << 8 * (size or 1))).to_bytes(size or 1, "little")
    return zlib.crc32(data)


def sizeof(v):
    size = v.size if isinstance(v, (Symbol, Kind, Number)) else None
    if size is None:
        raise TypeError
    return size


def length(v):
    kind = v.kind if isinstance(v, Symbol) else v
    if isinstance(kind, Kind) and kind.row:
        return kind.count
    return len(v)


def val(x, kind=None):
    numbers(x)
    there = x.there if isinstance(x, Symbol) else True
    if there and not x < 2**63:
        raise ValueError
    if there and not 0 <= x <= 0xFFFF:
        raise Refused
    if kind is not None and not isinstance(kind, Kind):
        raise TypeError
    if not there:
        raise NameError
    kind = kind or isinstance(x, Symbol) and x.kind
    if not kind:
        raise TypeError
    return kind.at(int(x))


FUNCTIONS = {"val": val, "sizeof": sizeof, "len": length, "hex": hex, "crc": crc}
PLACES = ("val", "sizeof", "len")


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
    # What is at an address, by its class or by another one.
    "val(t)", "val(t[1])", "val((t)[-1])", "val(p.r)", "val(p.r[1])", "val(p.r[1])[2]", "val(p.q) + 1", "val(mote)", "val(code)", "val(code, uint8)",
    "val(t + 1)", "val(t + 1, int16)", "val(300, uint8 * 2)", "val(127, int8 * 3)", "val(1, uint8 * 0)", "val(1, uint8 * -1)", "val(1, uint8 * 2)[1]",
    "val(1, (uint8 * 2) * 3)", "val(1, uint8, 3)", "val()", "val(,)", "val(1,,uint8)", "val(1, uint8,)", "val(t,)", "val(5)", "val(1, 2)", "val(1, t)",
    "val(\"a\", uint8)", "val(None, uint8)", "val([1], uint8)", "val(-1, uint8)", "val(65535, uint24)", "val(65536, uint8)", "val(2 ** 63, uint8)", "val(t + 65536, uint8)",
    "val(300, int8)", "val(65535, int24)", "val(65535, int40)", "val(65535, uint64)", "val(200, int64) == 200", "val(t, uint8 * \"a\")", "300 in val(298, uint16 * 3)",
    "val(val(1000, uint8), uint8)", "val(uint16(700), uint8)", "val(keys)", "val(keys + 1, uint8)", "val(pads[0][\"1\"], uint8)", "val(t[pads[0].a])", "val(pads)",
    "val(t)[1]", "val(t)[1:3]", "val(t)[True]", "0 and val(nope)", "val(nope)", "val", "val (t)", "val(1 / 2, uint8)", "val(1.5, uint8)", "val(1 // 0, uint8)", "-val(300, int8) ** 2",
    "val(t)and keys.a", "val.x(1)", "p.val(t)", "val(a)(1)", "val(t[6])", "val(t[-7])", "val(val)",
    # Classes, and the values that they make.
    "uint8", "uint16 * 4", "uint16 * 4 * 2", "(uint8)", "uint8 * 2 == uint8 * 2", "uint8 * 2 == uint8 * 3", "uint8 == int8", "uint8 != 5", "4 * uint8", "uint8 * uint8", "uint8 + 1",
    "uint8 * 65536 == uint8", "uint8 * 65537", "uint8 * None", "not uint8", "uint8 < uint8", "uint8[0]", "uint8.x", "uint8 is None", "[uint8]", "Row", "Row * 2", "Row == uint8 * 3",
    "uint8(5)", "uint8 (5)", "uint8(255)", "uint8(256)", "uint8(-1)", "int8(-128)", "int8(-129)", "int8(128)", "int64(-2 ** 63)", "int64(2 ** 63)", "uint64(2 ** 64 - 1)", "uint64(-1)",
    "uint24(0xFFFFFF)", "uint24(0x1000000)", "uint8(True)", "uint8(None)", "uint8(\"a\")", "uint8()", "uint8(1, 2)", "uint8(1,)", "uint8(,)", "uint8([])", "uint8([1, 2])", "uint8([1, 256])",
    "uint8([1, [2, (3, 4)]])", "uint8((1, 2))", "uint8([None])", "uint16(t)", "uint8(p.q)", "uint16([t, p.q])", "uint8(keys)", "uint8(1) + uint8(255)", "uint8(1)(2)", "uint8(1)[0]", "uint8(1).x",
    "(uint8 * 2)([1, 2])", "(uint8 * 2)([1])", "(uint8 * 2)((1, 2))", "(uint8 * 2)(1)", "(uint8 * 2)(1, 2)", "(uint8 * 2 * 2)([[1, 2], [3, 4]])", "(uint8 * 2 * 2)([1, 2, 3, 4])", "2 * uint8 == uint8 * 2", "uint8 * 2 * 3 == uint8 * 6", "len(Row * 2)", "uint8 * 0 * 5", "True * uint8", "Row([1, 2, 3])", "Row(1)",
    "uint12(1)", "uint72(1)", "uint(1)", "int0(1)", "uint08(1)", "xram(5)", "addr(t)", "size(t)", "type(t)", "overlay(t)", "rom.uint8(1)", "uint8(nope)", "0 and uint8(nope)", "uint8(1", "uint8(1)and 1", "1(2)",
    "\"a\"(1)", "a(1)", "nope(1 // 0)", "a(1 // 0)", "f(x=1)", "val(*t)", "uint8 if 1 else 2",
    # Addresses.
    "t", "t[1]", "t[0]", "t[a]", "t [ 1 ] + 1", "(t)[1]", "t[True]", "t[\"a\"]", "t[None]", "t[]", "t[1", "t[1,2]", "t[2 ** 63]", "t[2 ** 63 - 1]", "t[-1]", "t[1][0]", "t[nope]", "t[1 // 0]", "t[1.5]",
    "p . r [ 0 + 1 ] [2]", "p.r[1][-3]", "p.r[1][3]", "[t[1]][0]", "t[keys.a]", "t[keys]", "p", "p.q.r", "t[t[0] - 63]",
    "t + 1", "1 + t", "t - 1", "1 - t", "t - t[1]", "t[1] - t", "t + t", "t + mote", "t - mote", "mote - mote", "mote + 1 - mote", "(t + 1) + (t + 1)", "t + None", "t - \"a\"", "[t] + 1",
    "t + 2 ** 64", "t + 18446744073709551615", "t - 2 ** 63", "t - 100", "-t", "+t", "~t", "not t", "t * 2", "t // 2", "t & 15", "t << 1", "t ** 2", "t == 64", "t < t[1] < p.q", "t == mote", "t in [64]", "t and 5",
    "code", "code + 1", "(t + 1)[0]", "(t + 1).x", "t.x", "t[1].x", "t[1:2]", "t[:]", "t[1].x[2]", "code[0]", "gone", "gone[1]", "gone[2]", "gone + 1", "gone == 0", "-gone", "[gone]", "gone or 1", "hex(gone)", "both",
    # The bytes of an address.
    "<t", ">p.q", "<p.q+1", ">p.q+1", "< p.q * 2", "<-1", ">-1", "<-300", ">65536", "<2 ** 9", "<<t", "< <p.q", "> >p.q", "-<p.q", "<(p.q + 1)", "<1 < 2", "1 < <p.q", "1 <<t", "2 * <p.q", "<t <= >p.q", "<None", "<[1]", "<\"a\"", "<", ">",
    "<1.5", "not <t", "<t and >t", "[<p.q, >p.q]", "(<p.q, >p.q)", "a < < b", "a<<b", "<uint8", "<18446744073709551615", ">INT64_MIN",
    # Binary numbers.
    "%1010", "%1_0", "%_1", "%2", "%12", "%", "%%1", "5 % %11", "5 %3", "5 %11", "(%11)", "[%1, %10]", "-%11", "<%111111111", "%1 %1", "%1 % %1", "1 if %1 else 2", "t[%1]", "not %0", "%1and 0", "\"a\" %1", "%1.5",
    # How many bytes and elements.
    "sizeof(t)", "sizeof(t[1])", "sizeof(p.r[0])", "sizeof(p.q)", "sizeof(block)", "sizeof(code)", "sizeof(gone)", "sizeof(both)", "sizeof(both + 1)", "sizeof(t + 1)", "sizeof(uint24)", "sizeof(uint8 * 4)", "sizeof(Row * 2)",
    "sizeof(uint16(5))", "sizeof(val(t))", "sizeof(val(p.q))", "sizeof(5)", "sizeof(\"abc\")", "sizeof(keys)", "sizeof(pads)", "sizeof(nope)", "sizeof()", "sizeof(t, 1)", "sizeof(t", "(sizeof(t)", "sizeof(t))", "sizeof", "sizeof(t)[0]",
    "sizeof(t)and 1", "sizeof(t)1", "$sizeof(t)", "1sizeof(t)", "sizeof( t ) - len (t)", "-sizeof(t)", "sizeof(t)/2", "sizeof(src/m.c/t)", "p.sizeof(t)", "1 or sizeof(nope)", "countof(t)",
    "len((t))", "len( t[1] )", "len(p.r)", "len(p.r[1])", "len(gone)", "len(gone) + len(t) * 2", "len(both)", "len([t])", "len(keys)", "len(pads)", "len([keys.a])", "len([keys + 1])", "len(t + 1)", "len(0 or t)", "len(t == t)", "len(-t)", "len(nope)", "len(nope[0])",
    "len(t[6])", "len(t,)", "len(t, 1)", "len(uint8 * 4)", "len(Row)", "len(uint8)", "len(5)", "len(None)", "len(True)", "len(\"caf\u00e9\")", "len(\"\")", "len([])", "len([1, [2, 3]])", "len((1, 2, 3))", "len(())",
    "len(val(t))", "len(val(p.r)[0])", "len(uint8([1, 2]))", "len(uint8(300))", "val(len(keys.word), uint8)", "len(\"abc\"[1:])", "len(hex(255))", "0 and len(nope)", "1 or len(5)", "len()", "len(", "len(t", "len", "len(t)[0]",
    "len(t) in [6]", "p.len(t)", "len.x(t)", "len(gone + 1)", "len(not gone)", "[len(t), len(gone), len(t)]", "2 ** len(t)",
    # Tuples.
    "(1,)", "(1, 2)", "(1, 2,)", "(1, (2, [3]))", "(,)", "(1,,)", "(1 2)", "(1, 2", "(1, 2]", "1,", "(1, 2) == (1, 2)", "(1, 2) == (2, 1)", "(1, 2) == [1, 2]", "(1, 2) != [1, 2]", "(1, True) == (1, 1)", "() == ()", "(1,) == 1",
    "(1, 2)[0]", "(1, 2)[-1]", "(1, 2)[2]", "(1, 2)[:1]", "(1, 2, 3)[::-1]", "(1, 2)[\"a\"]", "(1, 2).x", "(1, 2) + (3,)", "(1, 2) * 2", "(1, 2) < (1, 3)", "-(1, 2)", "not ()", "() or 5", "1 in (1, 2)", "(1,) in ((1,), 2)", "3 not in (1, 2)",
    "(t, 1)", "(gone, 1)", "(1, 2)(3)", "(1, 2) is None", "crc((1, 2)) == crc([1, 2])", "crc(val(t)) == crc((val(t[0]), val(t)[1:]))", "uint8((1, 2)[1])", "(\"a\", None, True)", "((1))", "(1, 1 // 0)", "0 and (1 // 0, 2)",
    "crc(\"\")", "crc(\"caf\u00e9\")", "crc([1, 2, 255])", "crc([1, 256])", "crc(5)", "crc(-1)", "crc(None)", "crc([\"a\"])", "crc(uint16(300))", "crc(val(p.q))", "crc(t)", "crc(uint8)",
    "crc(uint16([300, 302, 304])[1:])", "crc([uint16(300), 5])", "crc(uint16(5) + 1)", "crc(int8(-56))", "crc(int64(-5))", "crc()", "crc(1", "crc", "crc(screenshot)", "crc(1,)",
    "screenshot", "crc( screenshot ) == 1234", "crc(screenshot + 1)", "crc(. screenshot)", "crc(1, 2)", "crc(True)", "crc([])", "crc([[1], (2, 3)])", "val(crc(screenshot), uint8) == val(1234, uint8)", "val(crc(screen), uint8)",
    "count(t)", "count", "hex(255)", "hex(-5)", "hex(0)", "hex(True)", "hex(2 ** 64 - 1)", "hex(-2 ** 63)", "hex(2 ** 64)", "hex(a)", "hex(t)", "hex(uint16(300))", "hex(\"5\")", "hex([1])",
    "hex(None)", "hex(keys)", "hex(1.5)", "hex()", "hex(1, 2)", "hex", "hex(nope)", "hex(255)[2:]", "hex(255) == \"0xff\"", "\"ff\" in hex(255)", "0 and hex(None)", "hex(hex(1))",
    "None is None", "5 is None", "5 is not None", "None is not None", "keys.none is None", "keys is None", "[] is None", "\"\" is None", "t is None", "a is not None and a",
    "1 is None is None", "None is None is None", "None is None == None", "1 == 1 is not None", "1 in [1] is not None", "not None is None", "0 and nope is None", "nope is None",
    "uint8(a) + 1 is None", "1 is None + 1", "1 is None or 2", "1 is 1", "1 is not 1", "None is 1", "1 is", "1 is not", "is None", "is", "1 is not not None", "1 is not in [1]", "1 is is None",
    "1 is None None", "1 is None[0]", "None is a", "1 not is None", "1 isnot None", "src/m.c/t", "keys[0:1]", "val(keys[0:1], uint8)",
    "'h'", "' '", "'('", "')' + 1", "'\"'", "'#'", "val('A' + 256, uint8) == 'A'",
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


def quoted(text, found):
    """The text with each character and each text as a name (_t<n>), whose value goes in
    found, or None for quotes that hold neither. The spaces keep each one atom."""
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
            return f" _t{len(found) - 1} "
        inside = m[0][1:-1]
        value = ESCAPE.sub(escape, inside)
        bad = bad or len(value) != 1 or inside in ("\\", "'") or not inside.isascii()
        found[f"_t{len(found)}"] = 0 if bad else ord(value)
        return f" _t{len(found) - 1} "

    text = re.sub(f"{TEXT.pattern}|{CHARACTER.pattern}", replace, text)
    return None if bad or "'" in text or '"' in text else text


def assembly(text):
    """The text as Python reads it, with hex and binary numbers as Python writes them, a +
    for each < and > in front of a value, and where those are."""
    out, bytes_at, begins, at = "", {}, True, 0
    while at < len(text):
        c = text[at]
        name = re.compile(r"\d[\w.]*|\.\d[\w.]*|\w+").match(text, at)
        operator = re.compile(r"//|<<|>>|\*\*|[<>=!]=|.").match(text, at)[0]
        if c in " \t":
            word = c
        elif c == "$":
            word, begins = "$", True
            out += "0x"
            at += 1
            continue
        elif name:
            word = name[0]
            begins = word in ("or", "and", "not", "in", "is", "if", "else")
        elif begins and operator in ("<", ">", "%"):
            word = operator
            bytes_at.update({len(out): c} if c != "%" else {})
            out += "0b" if c == "%" else "+"
            at += 1
            continue
        else:
            word, begins = operator, c not in ")]"
        out += word
        at += len(word)
    return out, bytes_at


def dotted(n):
    """A name with what the dots after it lead to, or None."""
    names = []
    while isinstance(n, ast.Attribute):
        names.append(n.attr)
        n = n.value
    return ".".join([n.id] + names[::-1]) if isinstance(n, ast.Name) else None


def program_name(n, ours):
    """The name of the program that n is, or None. ours is for what is in the parentheses
    of val(), sizeof() and len()."""
    name = dotted(n)
    root = name and name.split(".")[0]
    if not name or root in KINDS or root[:2] == "_t" or root in WORDS and not (ours and root in NAMES):
        return None
    return name


def supported(n, text, bare=True):
    """Whether the script language has it. A tuple needs its parentheses."""
    if isinstance(n, ast.Constant):
        return type(n.value) in (int, float, bool, type(None))
    if isinstance(n, ast.Tuple) and bare:
        part = ast.get_source_segment(text, n)
        depth, ends = 0, 0
        for i, c in enumerate(part):
            depth += (c == "(") - (c == ")")
            if not depth:
                ends = i
                break
        if part[0] != "(" or ends != len(part) - 1:
            return False
    if isinstance(n, ast.Subscript):
        index = n.slice
        parts = [v for v in (index.lower, index.upper, index.step) if v] if isinstance(index, ast.Slice) else [index]
        return supported(n.value, text, False) and all(supported(v, text) for v in parts)
    if isinstance(n, ast.Compare):
        if not all(type(op) in COMPARE or type(op) in (ast.In, ast.NotIn)
                   or type(op) in (ast.Is, ast.IsNot) and isinstance(v, ast.Constant) and v.value is None
                   for op, v in zip(n.ops, n.comparators)):  # fmt: skip
            return False
    elif isinstance(n, ast.BinOp):
        if type(n.op) not in BINARY:
            return False
    elif isinstance(n, ast.Call):
        if n.keywords:
            return False
    elif not isinstance(n, (ast.Name, ast.Attribute, ast.List, ast.Tuple, ast.UnaryOp, ast.BoolOp)):
        return False
    return all(supported(v, text, False) for v in ast.iter_child_nodes(n) if isinstance(v, ast.expr))


def fit(v):
    if type(v) is not bool and not -2**63 <= v < 2**64:
        raise Big
    return v


def numbers(*values):
    if not all(isinstance(v, int) for v in values):
        raise TypeError


def there(*values):
    if any(isinstance(v, Symbol) and not v.there for v in values):
        raise NameError


# Whether a case has what Python's own eval() does not know.
unsure = False


class Walk:
    """Works an expression out in Python's order, stopping at the first error. A use is
    what the value is for: None for a number, or the function that it is an argument of."""
    def __init__(self, lookups, bytes_at):
        self.lookups, self.bytes_at = lookups, bytes_at

    def __call__(self, n, ours=False, use=None):
        global unsure
        name = program_name(n, ours) if isinstance(n, (ast.Name, ast.Attribute)) else None
        if name:
            found = SIZES.get(name) if use == "sizeof" else None
            unsure = unsure or name not in CONSTANTS
            if found is None:
                if name not in NAMES:
                    raise NameError(name)
                found = NAMES[name]
            v = found
        elif isinstance(n, (ast.Subscript, ast.Attribute, ast.Call, ast.Name)):
            v = self.part(n, ours, use)
        else:
            return self.operator(n, ours, use)
        if not use:
            there(v)
        return v

    def part(self, n, ours, use):
        global unsure
        if isinstance(n, ast.Name):
            if n.id in self.lookups:
                return self.lookups[n.id]
            unsure = True
            return KINDS[n.id] if n.id in KINDS else WORDS[n.id]
        if isinstance(n, ast.Call):
            return self.call(n, ours)
        # What is in parentheses begins after them, and is for what is around it.
        v = self(n.value, ours, use or n.value.col_offset == n.col_offset and "place")
        if isinstance(n, ast.Attribute):
            if isinstance(v, Symbol) and v.name:
                raise NameError
            if not isinstance(v, Hash):
                raise TypeError
            return v[n.attr]
        if isinstance(n.slice, ast.Slice):
            parts = [self(p, ours) if p else None for p in (n.slice.lower, n.slice.upper, n.slice.step)]
            if not isinstance(v, (str, list, tuple)):
                raise TypeError
            return v[slice(*parts)]
        index = self(n.slice, ours)
        if isinstance(v, int) and not isinstance(v, Symbol):
            raise TypeError
        return v[index]

    def call(self, n, ours):
        global unsure
        name = n.func.id if isinstance(n.func, ast.Name) else None
        if name == "crc" and dotted(n.args[0] if n.args else n.func) in ("screenshot", "screen") and len(n.args) == 1 and not (ours and n.args[0].id in NAMES):
            unsure = True
            return 1234
        if name not in FUNCTIONS:
            f = self(n.func, ours)
            args = [self(v, ours) for v in n.args]
            if not isinstance(f, Kind):
                raise TypeError
            return f(*args)
        places = name in PLACES
        args = [self(v, ours or places, name if places else None) for v in n.args]
        return FUNCTIONS[name](*args)

    def operator(self, n, ours, use):
        if isinstance(n, ast.Constant):
            return n.value if n.value is None else fit(n.value)
        if isinstance(n, (ast.List, ast.Tuple)):
            return (list if isinstance(n, ast.List) else tuple)([self(v, ours and isinstance(n, ast.Tuple)) for v in n.elts])
        if isinstance(n, ast.UnaryOp):
            v = self(n.operand, ours, use)
            if isinstance(n.op, ast.Not):
                return not v
            numbers(v)
            there(v)
            byte = self.bytes_at.get(n.col_offset)
            return int(v) >> (8 if byte == ">" else 0) & 255 if byte else fit(UNARY[type(n.op)](v))
        if isinstance(n, ast.BinOp):
            return self.binary(type(n.op), self(n.left, ours, use), self(n.right, ours, use))
        if isinstance(n, ast.BoolOp):
            v = self(n.values[0], ours, use)
            for x in n.values[1:]:
                if bool(v) == isinstance(n.op, ast.Or):
                    break
                v = self(x, ours, use)
            return v
        a = self(n.left, ours, use)
        for op, x in zip(n.ops, n.comparators):
            b = self(x, ours, use)
            if isinstance(op, (ast.In, ast.NotIn)):
                if isinstance(b, (Hash, Kind, Symbol)):
                    raise TypeError
                holds = (a in b) == isinstance(op, ast.In)
            elif isinstance(op, (ast.Is, ast.IsNot)):
                holds = (a is None) == isinstance(op, ast.Is)
            else:
                there(a, b)
                if not isinstance(op, (ast.Eq, ast.NotEq)):
                    numbers(a, b)
                holds = COMPARE[type(op)](a, b)
            if not holds:
                return False
            a = b
        return True

    @staticmethod
    def binary(op, a, b):
        there(a, b)
        if op is ast.Mult and isinstance(b, Kind) and isinstance(a, int):
            a, b = b, a
        if op is ast.Mult and isinstance(a, Kind) and isinstance(b, int):
            if not 0 <= b <= 65536:
                raise ValueError
            return a.times(int(b))
        numbers(a, b)
        if op in (ast.Add, ast.Sub) and isinstance(a, Symbol) and isinstance(b, Symbol):
            if op is ast.Add or a.xram != b.xram:
                raise TypeError
        elif op is ast.Add and isinstance(b, Symbol):
            return b.moved(fit(a + b) - b)
        elif op in (ast.Add, ast.Sub) and isinstance(a, Symbol):
            return a.moved(fit(BINARY[op](a, b)) - a)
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


def show(v):
    """The literal, with a class as its name."""
    if isinstance(v, str):
        escapes = {"\\": "\\\\", '"': '\\"', "\b": "\\b", "\f": "\\f", "\n": "\\n", "\r": "\\r", "\t": "\\t"}
        return '"' + "".join(escapes.get(c) or (f"\\x{ord(c):02x}" if c < " " or c == "\x7f" else c) for c in v) + '"'
    if isinstance(v, (list, tuple)):
        inside = ", ".join(show(x) for x in v)
        return f"[{inside}]" if isinstance(v, list) else f"({inside},)" if len(v) == 1 else f"({inside})"
    if isinstance(v, Hash):
        return "{" + ", ".join(f"{show(k)}: {show(x)}" for k, x in v.entries.items() if x) + "}"
    if isinstance(v, Kind):
        return f'"{v}"'
    return "float" if type(v) is float else str(v if isinstance(v, bool) or v is None else int(v))


def refused(text):
    """Whether there is a / or a float, which is an error before anything is worked
    out."""
    for tok in tokenize.generate_tokens(io.StringIO(text).readline):
        if tok.type == tokenize.OP and tok.string == "/":
            return True
        number = tok.string.lower()
        if (tok.type == tokenize.NUMBER and number[:2] not in ("0x", "0o", "0b")
                and ("." in number or "e" in number)):
            return True
    return False


def read(text):
    """The text as Python reads it, the values of its texts, and where the bytes of an
    address are in it."""
    lookups = {}
    text = quoted(text, lookups)
    return (*assembly(text.strip()), lookups) if text is not None else (None, {}, {})


def answer(text):
    """The want text, and whether eval() should give it too."""
    global unsure
    unsure = False
    text, bytes_at, lookups = read(text)
    if text is None:
        return "syntax", False
    try:
        tree = ast.parse(text, mode="eval")
    except SyntaxError:
        return "syntax", True
    if not supported(tree.body, text):
        return "syntax", False
    if refused(text):
        return "float", False
    try:
        v = Walk(lookups, bytes_at)(tree.body)
        assert unsure or ast.literal_eval(show(v)) == v, text
        return show(v), not unsure and not bytes_at
    except Big:
        return "overflow", False
    except Power:
        return "float", False
    except Refused:
        return "refused", False
    except TypeError:
        return "type", False
    except tuple(ERRORS) as e:
        return ERRORS[type(e)], not unsure and not bytes_at and not any(f in text for f in FUNCTIONS)


def python(text):
    text, _, lookups = read(text)
    try:
        return show(eval(text, {"__builtins__": {}}, {**CONSTANTS, **lookups, "crc": crc, "len": len, "hex": hex}))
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
    form = r.randrange(6)
    if form == 0:
        text = underscores(r, str(n))
        return "0" + text if r.random() < 0.05 else text
    prefix, digits = [("0x", f"{n:x}"), ("$", f"{n:X}"), ("0b", f"{n:b}"),
                      ("0o", f"{n:o}"), ("%", f"{n:b}")][form - 1]
    if prefix not in "$%" and r.random() < 0.2:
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


PROGRAM = ["t", "t[1]", "t[-1]", "p.q", "p.r", "p.r[1]", "p.r[0][2]", "mote", "code", "block", "gone", "gone[1]", "keys", "both", "Row", "nope"]


def kind(r):
    return r.choice([*KINDS, "Row"]) + "".join(f" * {r.randrange(4)}" for _ in range(r.randrange(3)))


def lookup(r):
    """What is asked about an address."""
    k = r.random()
    place = r.choice(PROGRAM)
    if k < 0.3:
        return f"val({place})"
    if k < 0.6:
        return f"val({r.choice([place, str(r.randrange(-9, 70000))])}, {kind(r)})"
    if k < 0.75:
        return f"{r.choice(['sizeof', 'len'])}({r.choice([place, kind(r)])})"
    if k < 0.9:
        return f"{place} {r.choice('+-')} {r.choice([*PROGRAM, '1', '300'])}"
    return r.choice(PROGRAM)


def atom(r):
    k = r.random()
    if k < 0.65:
        return whole(r)
    if k < 0.68:
        return float_text(r)
    if k < 0.78:
        return lookup(r)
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
    if k < 0.5:
        return f"val({r.randrange(-9, 70000)}, {r.choice([*KINDS])} * {r.randrange(5)})"
    if k < 0.6:
        return f"{r.choice([*KINDS])}({items(r, depth - 1) if depth else '[1, 2]'})"
    if k < 0.75:
        return "(" + "".join(any_value(r, depth - 1) + ", " for _ in range(r.randint(0, 3))) + ")"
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
        return r.choice(["-", "+", "~", "not ", "<", ">"]) + expr(r, depth - 1)
    if k < 0.5:
        return "(" + expr(r, depth - 1) + ")"
    op = "/" if r.random() < 0.01 else r.choice(BINOPS)
    space = " " if op in ("or", "and") or r.random() < 0.7 else ""
    return expr(r, depth - 1) + space + op + space + expr(r, depth - 1)


def case(text):
    want, check = answer(text)
    if check:
        got = python(text)
        assert got == want, f"{text}: Walk gives {want}, eval() gives {got}"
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
