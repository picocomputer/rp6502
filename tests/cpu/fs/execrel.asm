; EXECs a name that is too long, and then one relative to the working
; directory, y.rp6502.

.include "test.inc"
import os
from contextlib import chdir
from rp6asm import Program

EINVAL = 22                     ; in the errno numbers of llvm-mos

        * = $0200
start:  push    word(2), word(0)        ; the errno numbers of llvm-mos
        call    RIA_OP_ATTR_SET, RIA_ATTR_ERRNO_OPT

; argv[0] of 256 bytes is one more than a path may hold, so EXEC fails and the
; program carries on.
        stz     RIA_XSTACK
        ldx     #0
        lda     #'y'
long:   sta     RIA_XSTACK
        dex
        bne     long
        push    word(4), word(0)
        call    RIA_OP_EXEC
        sta     result
        stx     result+1
        lda     RIA_ERRNO
        sta     errno
        call    RIA_OP_DROP_XSTACK

        push    word(4), word(0), "y.rp6502", 0
        call    RIA_OP_EXEC
        exit    1               ; it came back, so it failed

        * = $0400
result: .res 2
errno:  .res 1

def test_execrel(rom):
    folder = os.path.dirname(rom)
    # y.rp6502 is argv.asm, which prints its argv table.
    y = Program(os.path.join(os.path.dirname(rp6502.__file__), "../tests/lib"))
    y.asm('.include "../ria/argv.asm"')
    y.write(os.path.join(folder, "y.rp6502"))
    with chdir(folder), rp6502.Emu(rom) as emu:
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
