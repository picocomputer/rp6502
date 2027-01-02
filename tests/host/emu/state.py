#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""A savestate brings back the machine and its picture."""

import sys

import rp6502


def test_state():
    with rp6502.Emu() as emu:
        emu("""
            run 40
            expect "Disconnected"
            state save "machine.sst"
            """)
        picture = emu("crc(screenshot)")

        # $80 in the first byte is the connected bit and $08 in the fourth is Start.
        emu("""
            val(gamepad, uint8 * 4) = [$80, $00, $00, $08]
            run 20
            expect "Select"
            expect val(gamepad, uint8 * 4) == [$80, $00, $00, $08]
            """)
        assert emu("crc(screenshot)") != picture

        emu('state load "machine.sst"\nrun 1')
        assert emu("crc(screenshot)") == picture

        # A machine saved while it is stopped loads back.
        emu("""
            expect val(gamepad, uint8 * 4) == [$00, $00, $00, $00]
            val($0200, uint8 * 4) = [$52, $50, $36, $34]
            stop
            state save "stopped.sst"
            val($0200, uint8) = 0
            state load "stopped.sst"
            expect val($0200, uint8 * 4) == [$52, $50, $36, $34]
            """)


def test_state_mode():
    """The program sets graphics mode 3 and stops on STP, so after stop clears the
    canvas, only the savestate can paint it again."""
    with rp6502.Emu() as emu:
        emu("run 10")
        picture = emu("crc(screenshot)")
        emu('state save "mode.sst"\nstop\nrun 2')
        assert emu("crc(screenshot)") != picture
        emu('state load "mode.sst"\nrun 2')
        assert emu("crc(screenshot)") == picture


TESTS = {"state": test_state, "state_mode": test_state_mode}
TESTS[sys.argv.pop(1)]()
