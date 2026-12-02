#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""The ROMs of test_vidregs's fontstore cases. Each asks for code pages
with the code page call, whose answer is the page in force, then sets
others through the attribute, then reads the page back. Every answer is
printed, A then X."""

from rp6502_asm import API_A, API_X, OP_ATTR_GET, OP_ATTR_SET, Asm
from rp6502_rom import main

OP_CODE_PAGE = 0x03
ATTR_CODE_PAGE = 0x02


def code_pages(calls, sets):
    def build():
        p = Asm()

        def put_ax():
            p.putc_a()
            p.txa()
            p.putc_a()

        for page in calls:
            p.store(API_A, page & 0xFF)
            p.store(API_X, page >> 8)
            p.call(OP_CODE_PAGE)
            put_ax()
        for page in sets:
            p.pushl(page)
            p.call_a(OP_ATTR_SET, ATTR_CODE_PAGE)
            put_ax()
        p.call_a(OP_ATTR_GET, ATTR_CODE_PAGE)
        put_ax()
        p.stp()
        return p
    return build


ROMS = {
    # The page read back, untouched.
    "codepage_boot": code_pages((), ()),
    # 866 with the call and through the attribute, then pages the fonts do
    # not have: 999 with the call and 1252 through the attribute.
    "codepage_kept": code_pages((866, 999), (866, 1252)),
}
main(globals())
