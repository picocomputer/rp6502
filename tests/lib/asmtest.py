#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""asmtest runs the tests of an RP6ASM program, which are at the end of its
source:

    def test_hello(emu):
        emu('''
            wait "Hello"
            press a
            peek count 1
        ''')

  python3 asmtest.py hello.asm hello [<word>...]

assembles hello.asm and runs its function test_hello. emu(text) gives an
emulator that runs the program the lines of a script, which can use the
program's names. A test is Python, so it can also use emu.cmd(line), which
returns the answer, and emu.start(<option>...), before anything else, for an
emulator with options. A test fails when a line of a script does, or when it
raises. The emulator is $RP6502_EMU, and each <word> goes to it.
"""

import os
import sys
import tempfile

import rp6502
import rp6asm


class Emu:
    def __init__(self, rom):
        self.rom = rom
        self._emu = None

    def start(self, *options):
        """Starts the emulator, with ROM arguments after a "--"."""
        at = options.index("--") if "--" in options else len(options)
        self._emu = rp6502.Emu(*options[:at], self.rom, *options[at:])

    def __getattr__(self, name):
        if not self._emu:
            self.start()
        return getattr(self._emu, name)

    def __call__(self, script):
        caller = sys._getframe(1)
        first = caller.f_lineno
        for i, line in enumerate(script.split("\n")):
            line = line.strip()
            if line and line[0] != "#":
                try:
                    self.cmd(line)
                except rp6502.ScriptError as e:
                    print(f"{caller.f_code.co_filename}:{first + i}: error: {e}", file=sys.stderr)
                    sys.exit(1)


def main():
    path, name = sys.argv[1:3]
    del sys.argv[1:3]
    program = rp6asm.Program(os.path.dirname(os.path.abspath(__file__)))
    try:
        with open(path, encoding="utf-8") as f:
            program.source(f.read(), os.path.abspath(path))
        with tempfile.TemporaryDirectory() as folder:
            rom = os.path.join(folder, os.path.splitext(os.path.basename(path))[0] + ".rp6502")
            program.write(rom)
            emu = Emu(rom)
            program.value("test_" + name)(emu)
            emu.close()
    except rp6asm.BuildError as e:
        sys.exit(str(e))


if __name__ == "__main__":
    main()
