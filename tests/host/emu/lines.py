#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""The two ways to give the emulator the lines of a script, and what they say of the
devices."""

import ast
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
        ("5 + 5", 10), ("None", None), ("[True, \"a\\\"\\n\\x01é\"]", [True, "a\"\n\x01é"]), ("val(XRAM+5, uint8) = 1", None),
        ("  1  # one", 1), ("18446744073709551615", 2**64 - 1), ("[]", []),
        ("expect val(5, uint8) = 3", "invalid syntax: '='"), ("foo", "symbol 'foo' is not defined"), ("expect \"é\"", "expected \"é\""),
        ("val(XRAM+5, uint8)", 1), ("(1, [2], (3,), ())", (1, [2], (3,), ())), ("XRAM+5", 5), ("uint8 * 2", "uint8 * 2"), ("status.exit is None", True), ("wait 0 within 1", "wait 0 timed out after 1 frame, got 0"), ("Expect 1", "invalid syntax: '1'"),
        ("print 1", "invalid syntax: '1'"), ("wait exit", "symbol 'exit' is not defined"), ("run -1", "frames must be in range(1, 4294967296), not -1"),
        ("run", "missing required argument"), ("run 0", "frames must be in range(1, 4294967296), not 0"),
        ("run 1 within 5", "invalid syntax: 'within'"), ("run to", "missing required argument"), ("run to 5 5", "invalid syntax: '5'"),
        ("wait 1 within", "missing required argument"), ("wait 1 within 2 3", "invalid syntax: '3'"),
        ("call 5 1 2 3 4", "invalid syntax: '4'"), ("call 5 256", "register a must be in range(0, 256), not 256"),
        ("input", "missing required argument"), ("input within 5", "invalid syntax: 'within'"), ("input zz", "unknown key 'zz'"), ("input A", "unknown key 'A'"),
        ("input a+foo", "unknown modifier 'foo'"), ("input lshift", "key 'lshift' sends nothing"),
        ("input \"a\\0\"", "embedded null character"), ("input a zz", "unknown key 'zz'"),
        ("load \"nope\"", "the program is already running"), ("load 5", "expected a string, not 'int'"), ("load", "missing required argument"),
        ("state", "missing required argument"), ("state copy", "invalid syntax: 'copy'"), ("state save", "missing required argument"),
        ("state load \"nope\"", None), ("profile", "missing required argument"), ("profile stop", "missing required argument"),
        ("profile start 5", "invalid syntax: '5'"), ("start 5", "invalid syntax: '5'"), ("stop 5", "invalid syntax: '5'"),
        ("screenshot \"/no/such/folder\"", "cannot write '/no/such/folder'"),
        ("wav \"/no/such/folder\" 1", "cannot write '/no/such/folder'"), ("wav \"a\" -1", None),
        ("wav \"a\"", "missing required argument"),
        ("screenshot", "missing required argument"), ("peek", "missing required argument"), ("peek 5 5", "invalid syntax: '5'"), ("peek 5, uint8, 1", "invalid syntax: ','"),
        ("peek 5, 1", "expected a class, not 'int'"), ("peek stdout", "expected an integer, not 'str'"), ("peek XRAM+5", 1), ("peek XRAM+5, uint8 * 1", [1]),
        ("poke 5", "missing required argument"), ("poke 5 1 2", "invalid syntax: '2'"), ("poke XRAM+5 [1, 2, 3]", None), ("peek XRAM+5, uint24", 0x30201),
        ("poke XRAM+5 -1", "uint8 must be in range(0, 256), not -1"), ("poke XRAM+5 %101", None), ("poke XRAM+6 [7, 256]", "uint8 must be in range(0, 256), not 256"),
        ("val(XRAM+5, uint8 * 3)", [5, 2, 3]),
        ("status.exit = 1", "cannot assign to 'status.exit'"), ("status.foo", "'status' has no attribute 'foo'"),
        ("status.foo = 1", "'status' has no attribute 'foo'"), ("status = 1", "cannot assign to 'status'"),
        ("status.a = 256", "status.a must be in range(0, 256), not 256"), ("status.pc = 65536", "status.pc must be in range(0, 65536), not 65536"),
        ("status.seed = 2 ** 32", "status.seed must be in range(0, 4294967296), not 4294967296"), ("status.seed = 7", None), ("status.seed", 7),
        ("stdout = \"x\"", "stdout must be \"\", not \"x\""), ("stdout = 5", "expected a string, not 'int'"),
        ("stdout.x = 5", "cannot assign to part of 'stdout'"), ("clipboard = 5", "expected a string, not 'int'"),
        ("clipboard = \"a\\né\"", None), ("clipboard = \"b\\0\"", "embedded null character"), ("clipboard", "a\né"),
        ("expect \"b\" in clipboard", "expected \"b\" in clipboard, got \"b\" in \"a\\n\u00e9\""),
        ("expect not 1", "expected not 1, got False"), ("expect 1 == 1 and 0", "expected 1 == 1 and 0, got 0"),
        ("expect 1 == 2 or 1 < 1 and 1 // 0", "expected 1 == 2 or 1 < 1 and 1 // 0, got 1 < 1"),
        ("\"a\0\rb\"", "a\0\rb"), ("1\r", 1), ("crc(screenshot) == crc(screenshot)", True),
        ("stop", None), ("status.running", False), ("status.exit", None), ("status.a = 5", "the program is not running"),
        ("call 5", "the program is not running"), ("load \"nope\"", "cannot load 'nope': no file"), ("start", None), ("status.running", True),
    ]
    ran = script("-", "\n# nothing\n\n".join(line for line, _ in cases) + "\n")
    assert ran.returncode == 0 and not [e for e in ran.stderr.splitlines() if "PNG" not in e], ran.stderr
    answers = ran.stdout.splitlines()
    assert len(answers) == len(cases), ran.stdout
    errors = []
    for (line, want), answer in zip(cases, answers):
        word, _, value = answer.partition(" ")
        value = ast.literal_eval(value)
        # A reason that is not told here is one of the operating system's.
        told = word == "fail" if want is None and value is not None else type(value) is type(want) and value == want
        if not told:
            errors.append(f"{line}: {answer}, not {want!r}")
    assert not errors, "\n".join(errors)


def test_file():
    """A file prints values, and its first failure ends it."""
    with open("game.txt", "w", encoding="utf-8") as f:
        f.write("run 10\n1 + 1\nstatus.exit is None\n[None, (1,)]\nstderr\ninput \"bb\\r\"\nwait \"b\"\n\"é\" # é\nrun 1\nexpect val(5, uint8) = 3\n5\n")
    ran = script("game.txt", None)
    assert ran.returncode == 1 and ran.stdout == '2\nTrue\n[None, (1,)]\n"err\\n"\n"é"\nb\n', ran.stdout
    assert re.fullmatch(r"err\ngame.txt:10: invalid syntax: '='\nPC=\$\w{4} A=\$\w\w .* RESB=1 SEED=.* ROM=.*\n", ran.stderr), ran.stderr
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
        assert fails("keyboard.foo") == fails("keyboard.foo = 1") == "'keyboard' has no attribute 'foo'"
        assert fails("keyboard[3] = 1") == "'keyboard' has no key 3" and fails("keyboard = 1") == "cannot assign to 'keyboard'"
        assert fails("keyboard.a = \"x\"") == "expected an integer, not 'str'"

        # The gamepads, which the program shows.
        assert emu("gamepad") == [{}, {}, {}, {}] and emu("gamepad[3]") == {} and emu("gamepad[0].lx") == 0
        assert fails("gamepad[0].a = 1") == "gamepad[0] is not connected"
        emu('gamepad[0].connected = 1\ngamepad[0].type = "eastern"\ngamepad[0].sticks = 1\ngamepad[0].start = 1\ngamepad[0].up = 1')
        emu("gamepad[0].lx = -128\ngamepad[0].ry = 127\ngamepad[0].rt = 255\ngamepad[2].connected = 1\ngamepad[2].a = 1\ngamepad[2].a ^= 1")
        want = {"connected": True, "type": "eastern", "sticks": True, "up": True, "r2": True, "start": True,
                "lx": -128, "ry": 127, "rt": 255}  # fmt: skip
        assert emu("gamepad[0]") == want and emu("gamepad[2]") == {"connected": True}, emu("gamepad")
        assert emu('gamepad[0]["start"] and gamepad[0].type == "eastern" and gamepad[2].type == None') is True
        emu("run 5")
        assert emu("val(gamepad, uint8 * 4)") == [0xE1, 0x24, 0, 0x0A] and emu("gamepad[0]") == want
        assert fails("gamepad[0].lx = 128") == "lx must be in range(-128, 128), not 128" and fails("gamepad[0].lt = -1") == "lt must be in range(0, 256), not -1"
        assert fails("gamepad[0].type = \"sega\"") == "unknown gamepad type \"sega\"" and fails("gamepad[0].foo = 1") == "'gamepad' has no attribute 'foo'"
        assert fails("gamepad[4]") == "list index out of range" and fails("gamepad[4].a = 1") == "gamepad index must be in range(0, 4), not 4"
        assert fails("gamepad[0] = 1") == fails("gamepad = 1") == fails("gamepad[0].a.b = 1") == "cannot assign to 'gamepad'"
        emu("gamepad[0].connected = 1")
        assert emu("gamepad[0]") == {"connected": True}
        emu("gamepad[0].connected = 0\ngamepad[2].connected = 0\nrun 2")
        assert emu("gamepad") == [{}, {}, {}, {}] and emu("val(gamepad, uint8)") == 0

        # The mouse moves the pointer of the tablet too.
        assert emu("mouse") == {}
        x, y = emu("[tablet.x, tablet.y]")
        emu("mouse.x += 10\nmouse.y = -4\nmouse.wheel = 300\nmouse.pan -= 2\nmouse.left = 1\nmouse.forward = 1")
        assert emu("mouse") == {"x": 10, "y": -4, "wheel": 300, "pan": -2, "left": True, "forward": True}
        assert emu("tablet") == {"x": x + 10, "y": y - 4, "wheel": 300, "pan": -2, "hover": True, "left": True, "forward": True}
        emu("mouse.x = 100000\nmouse.x = 5\nmouse.left = 0\nmouse.forward = 0")
        assert emu("mouse") == {"x": 5, "y": -4, "wheel": 300, "pan": -2}
        assert fails("mouse.foo = 1") == "'mouse' has no attribute 'foo'" and fails("mouse = 1") == "cannot assign to 'mouse'"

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
        assert all(fails(f"tablet.touch = {t}") == f"touch must be a list of [x, y], not {t}" for t in ("5", "[5]", "[[1]]"))
        assert fails("tablet.touch = " + str([[1, 2]] * 9)) == "expected at most 8 touches, got 9" and fails("tablet.foo = 1") == "'tablet' has no attribute 'foo'"


# What help has to know.
HELP = """
help commands expressions
expect wait run call pause continue input peek poke load start stop state screenshot wav profile
name uint8 XRAM stdout stderr console clipboard status keyboard gamepad mouse tablet crc
val sizeof class len hex
""".split()
COMMANDS = HELP[3 : HELP.index("name")]


def test_help():
    with rp6502.Emu() as emu:
        lists = emu("help commands") + emu("help expressions")
        assert emu("?") == emu("help") == emu("  help  ") and "help commands" in emu("help")
        for word in HELP[3:]:
            assert word in lists and emu(f"help {word}") == emu(f"? {word}") != emu("help"), word
        for line in lists.split("\n"):
            assert not re.match(r".{32}- ", line) or len(line) < 80, line
        for word in HELP[3:]:
            text = emu(f"help {word}")
            assert text.startswith("Usage:\n  ") == (word in COMMANDS) and "\nExamples:\n  " in text, word
            assert all(len(line) < 80 for line in text.split("\n") if line[:1] == " "), word
        for bits in range(8, 65, 8):
            assert emu(f"? uint{bits}") == emu(f"help int{bits}") == emu("help class")
        assert emu("help gamepad[0].a") == emu("help gamepad") and emu("help run to main") == emu("help run")
        assert "pause" in emu("help continue") and emu("help within") == emu("help wait")
        for line, about in ("help nosuch", "nosuch"), ("help pad", "pad"), ("help addr", "addr"), ("help count", "count"), ("help .mouse", ".mouse"), ("help +", "+"), ("? 5", "5"), ("help wai # 5", "wai"):
            try:
                emu(line)
            except rp6502.ScriptError as e:
                assert e.reason == f"no help found for '{about}'", line
            else:
                assert False, line


TESTS = {"answers": test_answers, "help": test_help, "file": test_file, "devices": test_devices}
TESTS[sys.argv.pop(1)]()
