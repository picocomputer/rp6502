#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""The two ways to give the emulator the lines of a script, and what they say of the
devices."""

import json
import re
import subprocess
import sys

import rp6502


def script(path, lines, *args):
    return subprocess.run(rp6502.Emu.command("--script", path, *args), input=lines, capture_output=True,
                          encoding="utf-8", timeout=60)  # fmt: skip


def test_answers():
    """Each line of stdin has one answer, and a failure ends nothing."""
    cases = [
        ("5 + 5", 10), ("None", None), ("[True, \"a\\\"\\n\\x01é\"]", [True, "a\"\n\x01é"]), ("xram.uint8(5) = 1", None),
        ("  1  # one", 1), ("18446744073709551615", 2**64 - 1), ("[]", []),
        ("expect uint8(5) = 3", "Unexpected '='"), ("foo", "Unknown name 'foo'"), ("expect \"é\"", "Expected \"é\""),
        ("xram.uint8(5)", 1), ("wait 0 within 1", "Timeout waiting for 0, got 0"), ("Expect 1", "Unexpected '1'"),
        ("print 1", "Unexpected '1'"), ("wait exit", "Unknown name 'exit'"), ("run -1", "-1 out of range, 1 to 4294967295"),
        ("run", "Missing argument"), ("run 0", "0 out of range, 1 to 4294967295"),
        ("run 1 within 5", "Unexpected 'within'"), ("run to", "Missing argument"), ("run to 5 5", "Unexpected '5'"),
        ("wait 1 within", "Missing argument"), ("wait 1 within 2 3", "Unexpected '3'"),
        ("call 5 1 2 3 4", "Unexpected '4'"), ("call 5 256", "256 out of range, 0 to 255"),
        ("input", "Missing argument"), ("input within 5", "Unexpected 'within'"), ("input zz", "Unknown key 'zz'"), ("input A", "Unknown key 'A'"),
        ("input a+foo", "Unknown modifier 'foo'"), ("input lshift", "Key lshift sends nothing"),
        ("input \"a\\0\"", "Invalid character \\0"), ("input a zz", "Unknown key 'zz'"),
        ("load \"nope\"", "Program already running"), ("load 5", "Invalid path 5"), ("load", "Missing argument"),
        ("state", "Missing argument"), ("state copy", "Unexpected 'copy'"), ("state save", "Missing argument"),
        ("state load \"nope\"", None), ("profile", "Missing argument"), ("profile stop", "Missing argument"),
        ("profile start 5", "Unexpected '5'"), ("start 5", "Unexpected '5'"), ("stop 5", "Unexpected '5'"),
        ("screenshot \"/no/such/folder\"", "Cannot write '/no/such/folder'"),
        ("wav \"/no/such/folder\" 1", "Cannot write '/no/such/folder'"), ("wav \"a\" -1", None),
        ("wav \"a\"", "Missing argument"),
        ("screenshot", "Missing argument"), ("peek 5", "Unexpected '5'"), ("peek uint8(5) 5", "Unexpected '5'"),
        ("peek xram.uint8(5)", 1), ("peek xram.uint8(5, 1)", [1]),
        ("status.exit = 1", "status.exit is read-only"), ("status.foo", "status has no 'foo'"),
        ("status.foo = 1", "status has no 'foo'"), ("status = 1", "Cannot assign to status"),
        ("status.a = 256", "256 out of range, 0 to 255"), ("status.pc = 65536", "65536 out of range, 0 to 65535"),
        ("status.seed = 2 ** 32", "4294967296 out of range, 0 to 4294967295"), ("status.seed = 7", None), ("status.seed", 7),
        ("stdout = \"x\"", "stdout can only be set to \"\""), ("stdout = 5", "stdout expects text"),
        ("stdout.x = 5", "Cannot assign to part of stdout"), ("clipboard = 5", "clipboard expects text"),
        ("clipboard = \"a\\né\"", None), ("clipboard", "a\né"),
        ("expect \"b\" in clipboard", "Expected \"b\" in clipboard, got \"b\" in \"a\\n\u00e9\""),
        ("expect not 1", "Expected not 1, got False"), ("expect 1 == 1 and 0", "Expected 1 == 1 and 0, got 0"),
        ("expect 1 == 2 or 1 < 1 and 1 // 0", "Expected 1 == 2 or 1 < 1 and 1 // 0, got 1 < 1"),
        ("\"a\0\rb\"", "a\0\rb"), ("1\r", 1), ("crc(screenshot) == crc(screenshot)", True),
        ("stop", None), ("status.running", False), ("status.exit", None), ("status.a = 5", "Program not running"),
        ("call 5", "Program not running"), ("load \"nope\"", "?No file"), ("start", None), ("status.running", True),
    ]
    ran = script("-", "\n# nothing\n\n".join(line for line, _ in cases) + "\n")
    assert ran.returncode == 0 and not [e for e in ran.stderr.splitlines() if "PNG" not in e], ran.stderr
    answers = ran.stdout.splitlines()
    assert len(answers) == len(cases), ran.stdout
    errors = []
    for (line, want), answer in zip(cases, answers):
        word, _, value = answer.partition(" ")
        value = json.loads(value)
        # A reason that is not told here is one of the operating system's.
        told = word == "fail" if want is None and value is not None else type(value) is type(want) and value == want
        if not told:
            errors.append(f"{line}: {answer}, not {want!r}")
    assert not errors, "\n".join(errors)


def test_file():
    """A file prints values, and its first failure ends it."""
    with open("game.txt", "w", encoding="utf-8") as f:
        f.write("run 10\n1 + 1\nstderr\ninput \"bb\\r\"\nwait \"b\"\n\"é\" # é\nrun 1\nexpect uint8(5) = 3\n5\n")
    ran = script("game.txt", None)
    assert ran.returncode == 1 and ran.stdout == '2\n"err\\n"\n"é"\nb\n', ran.stdout
    assert re.fullmatch(r"err\ngame.txt:8: Unexpected '='\nPC=\$\w{4} A=\$\w\w .* RESB=1 SEED=.* ROM=.*\n", ran.stderr), ran.stderr
    with open("game.txt", "w", encoding="utf-8") as f:
        f.write("run 10\nexpect status.running")
    ran = script("game.txt", None)
    assert (ran.returncode, ran.stdout, ran.stderr) == (0, "", "err\n"), ran


def test_devices():
    with rp6502.Emu() as emu:
        def fails(line):
            try:
                return f"{line} gives {emu(line)}"
            except rp6502.ScriptError as e:
                return e.reason

        emu("run 40")
        # The keyboard.
        assert emu("keyboard") == {} and emu("keyboard.space") is False and not emu("not not keyboard")
        emu('keyboard.space = 1\nkeyboard["1"] = 1\nkeyboard[0x64] = 1\nkeyboard.rshift = 2\nkeyboard.f12 = True\nkeyboard.kp0 = 1')
        assert emu("keyboard") == dict.fromkeys(["1", "space", "f12", "kp0", "0x64", "rshift"], True)
        assert emu("[keyboard[0x2C], keyboard[0x1E], keyboard[1 == 1 and 0xE5]]") == [True] * 3
        emu("keyboard.space = 0\nkeyboard[0x1E] = False\nkeyboard[0x64] = 0\nkeyboard.rshift = 0\nkeyboard.f12 = 0\nkeyboard.kp0 = 0")
        assert emu("keyboard") == {}
        assert fails("keyboard.foo") == fails("keyboard.foo = 1") == "keyboard has no 'foo'"
        assert fails("keyboard[3] = 1") == "keyboard has no 3" and fails("keyboard = 1") == "Cannot assign to keyboard"
        assert fails("keyboard.a = \"x\"") == "Number expected, got text"

        # The gamepads, which the program shows.
        assert emu("pad") == [{}, {}, {}, {}] and emu("pad[3]") == {} and emu("pad[0].lx") == 0
        assert fails("pad[0].a = 1") == "pad[0] not connected"
        emu('pad[0].connected = 1\npad[0].type = "eastern"\npad[0].sticks = 1\npad[0].start = 1\npad[0].up = 1')
        emu("pad[0].lx = -128\npad[0].ry = 127\npad[0].rt = 255\npad[2].connected = 1\npad[2].a = 1\npad[2].a ^= 1")
        want = {"connected": True, "type": "eastern", "sticks": True, "up": True, "r2": True, "start": True,
                "lx": -128, "ry": 127, "rt": 255}  # fmt: skip
        assert emu("pad[0]") == want and emu("pad[2]") == {"connected": True}, emu("pad")
        assert emu('pad[0]["start"] and pad[0].type == "eastern" and pad[2].type == None') is True
        emu("run 5")
        assert emu("xram.uint8(gamepad, 4)") == [0xE1, 0x24, 0, 0x0A] and emu("pad[0]") == want
        assert fails("pad[0].lx = 128") == "128 out of range, -128 to 127" and fails("pad[0].lt = -1") == "-1 out of range, 0 to 255"
        assert fails("pad[0].type = \"sega\"") == "Unknown gamepad type \"sega\"" and fails("pad[0].foo = 1") == "pad has no 'foo'"
        assert fails("pad[4]") == "Index 4 out of range" and fails("pad[4].a = 1") == "4 out of range, 0 to 3"
        assert fails("pad[0] = 1") == fails("pad = 1") == fails("pad[0].a.b = 1") == "Cannot assign to pad"
        emu("pad[0].connected = 1")
        assert emu("pad[0]") == {"connected": True}
        emu("pad[0].connected = 0\npad[2].connected = 0\nrun 2")
        assert emu("pad") == [{}, {}, {}, {}] and emu("xram.uint8(gamepad)") == 0

        # The mouse moves the pointer of the tablet too.
        assert emu("mouse") == {}
        x, y = emu("[tablet.x, tablet.y]")
        emu("mouse.x += 10\nmouse.y = -4\nmouse.wheel = 300\nmouse.pan -= 2\nmouse.left = 1\nmouse.forward = 1")
        assert emu("mouse") == {"x": 10, "y": -4, "wheel": 300, "pan": -2, "left": True, "forward": True}
        assert emu("tablet") == {"x": x + 10, "y": y - 4, "wheel": 300, "pan": -2, "hover": True, "left": True, "forward": True}
        emu("mouse.x = 100000\nmouse.x = 5\nmouse.left = 0\nmouse.forward = 0")
        assert emu("mouse") == {"x": 5, "y": -4, "wheel": 300, "pan": -2}
        assert fails("mouse.foo = 1") == "mouse has no 'foo'" and fails("mouse = 1") == "Cannot assign to mouse"

        # The tablet: a pointer, or fingers.
        emu("tablet.wheel = 0\ntablet.pan = 0\ntablet.hover = 0")
        assert set(emu("tablet")) == {"y"} and emu("tablet.x") == 0 and emu("tablet.touch") == []
        emu("tablet.x = 20\ntablet.y = 30")
        assert emu("tablet") == {"x": 20, "y": 30, "hover": True}
        emu("tablet.right = 1\ntablet.x += 1")
        assert emu("tablet") == {"x": 21, "y": 30, "hover": True, "right": True}
        emu("tablet.touch = [[10, 20], [30, 40]]")
        assert emu("tablet") == {"x": 10, "y": 20, "left": True, "touch": [[10, 20], [30, 40]]}
        emu("tablet.y = 25")
        assert emu("tablet") == {"x": 10, "y": 25, "hover": True}
        emu("tablet.touch = [[1, 2]]\ntablet.touch = []")
        assert emu("tablet") == {"x": 1, "y": 2}
        emu("tablet.x = 5000")
        assert emu("tablet.x") == 639
        assert fails("tablet.touch = 5") == fails("tablet.touch = [5]") == fails("tablet.touch = [[1]]") == "List of [x, y] expected"
        assert fails("tablet.touch = " + str([[1, 2]] * 9)) == "More than 8 touches" and fails("tablet.foo = 1") == "tablet has no 'foo'"


# What help has to know.
HELP = """
help commands expressions
expect wait run call pause continue input peek poke load start stop state screenshot wav profile
name uint8 xram stdout stderr console clipboard status keyboard pad mouse tablet crc
""".split()


def test_help():
    with rp6502.Emu() as emu:
        lists = emu("help commands") + emu("help expressions")
        assert emu("?") == emu("help") == emu("  help  ") and "help commands" in emu("help")
        for word in HELP[3:]:
            assert word in lists and emu(f"help {word}") == emu(f"? {word}") != emu("help"), word
        for line in lists.split("\n"):
            assert not re.match(r".{32}- ", line) or len(line) < 80, line
        for bits in range(8, 65, 8):
            assert emu(f"? uint{bits}") == emu(f"help int{bits}") == emu("help xram")
        assert emu("help pad[0].a") == emu("help pad") and emu("help run to main") == emu("help run")
        assert "pause" in emu("help continue") and emu("help within") == emu("help wait")
        for line in "help nosuch", "help +", "? 5", "help wai":
            try:
                emu(line)
            except rp6502.ScriptError as e:
                assert e.reason == "No help found", line
            else:
                assert False, line


TESTS = {"answers": test_answers, "help": test_help, "file": test_file, "devices": test_devices}
TESTS[sys.argv.pop(1)]()
