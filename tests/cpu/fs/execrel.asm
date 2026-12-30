; Runs exec with a name that is too long, and then one relative to the working
; directory, y.rp6502.

.include "test.inc"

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

        xstack_push "\4\0\0\0y.rp6502\0"
        ria_exec
        ria_exit #1             ; it came back, so it failed

        * = $0400
result: .res 2
errno:  .res 1

import contextlib, os
from rp6asm import Program

def test_execrel(rom):
    folder = os.path.dirname(rom)
    # y.rp6502 is argv.asm, which prints its argv table.
    y = Program(os.path.join(os.path.dirname(rp6502.__file__), "../tests/lib"))
    y.asm('.include "../ria/argv.asm"')
    y.write(os.path.join(folder, "y.rp6502"))
    with contextlib.chdir(folder), rp6502.Emu(rom) as emu:
        cwd = os.getcwd().replace("\\", "/")
        drive = "" if os.name == "nt" else "FS:"
        emu(rf"""
            # The first byte is where argv[0] is, 4, and argv[0] comes back
            # absolute.
            wait "argv[\x04|||{drive}{cwd}/y.rp6502|]\r\n"
            # y.rp6502 is not loaded there, so what the long name gave is
            # still in RAM.
            peek result $FF $FF
            peek errno EINVAL
            """)
