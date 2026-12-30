; Runs exec with a name that is too long, and then one relative to the working
; directory, y.rp6502, with an argument of each kind.

.include "test.inc"

LONG    = "z" * 255             ; the offset of what follows needs its high byte

        * = $0200
start:  ria_attr_set #2, #RIA_ATTR_ERRNO_OPT

; argv[0] of 256 bytes is one more than a path may hold, so exec fails and the
; program carries on.
        xstack_push b"\4\0\0\0" + b"y" * 256 + b"\0"
        ria_exec
        sta     result
        stx     result+1
        lda     RIA_ERRNO
        sta     errno
        xstack_drop

        ria_exec "y.rp6502", (pointer), arg, "", LONG, "end"
        ria_exit #1             ; it came back, so it failed

pointer: .word  arg
arg:    .byte   "one", 0

        * = $0400
result: .res 2
errno:  .res 1

import os
from folder import inside
from rp6asm import Program

def test_execrel(rom):
    folder = os.path.dirname(rom)
    y = Program(os.path.join(os.path.dirname(rp6502.__file__), "../tests/lib"))
    y.asm("""
        .include "test.inc"
        start:  argv
                sta     $1000
                stx     $1001
                xstack_pop $1002
                say     "y"
                stp
        """)
    y.write(os.path.join(folder, "y.rp6502"))
    with inside(folder), rp6502.Emu(rom) as emu:
        emu("""
            wait "y"
            # y.rp6502 is not loaded there, so what the long name gave is
            # still in RAM.
            expect int16(result) == -1
            expect uint8(errno) == EINVAL
            """)
        cwd = os.getcwd().replace("\\", "/")
        drive = "" if os.name == "nt" else "FS:"
        # argv[0] comes back absolute.
        texts = [f"{drive}{cwd}/y.rp6502".encode(), b"one", b"one", b"", b"z" * 255, b"end"]
        size = emu.uint16(0x1000)
        got = emu.bytes(0x1002, size)
        table = [int.from_bytes(got[i : i + 2], "little") for i in range(0, 2 * len(texts) + 2, 2)]
        assert table[-1] == 0 and got[table[0]:] == b"\0".join(texts) + b"\0", got
        assert [got[start:].split(b"\0")[0] for start in table[:-1]] == texts, table
