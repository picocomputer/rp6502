; Prints what ARGV returns, the offsets of the arguments and then their texts,
; with a | for each 0. The tests of the Pocket and the MiSTer run it too, and the
; one of the MiSTer needs a ROM of an odd number of bytes.

.include "test.inc"
import os, shutil
from contextlib import chdir

        * = $0200
start:  say     "argv["
        call    RIA_OP_ARGV
        tax                     ; how many bytes there are
        beq     done
next:   lda     RIA_XSTACK
        bne     show
        lda     #'|'
show:   jsr     putc
        dex
        bne     next
done:   say     "]\r\n"
        stp

def test_argv(rom):
    # Empty arguments keep their places. CMake cannot pass them, because it
    # drops an empty string from a list.
    with chdir(os.path.dirname(rom)), rp6502.Emu(rom, "--", "", "Foo", "") as emu:
        shutil.copy(rom, "x.rp6502")
        cwd = os.getcwd().replace("\\", "/")
        drive = "" if os.name == "nt" else "FS:"
        emu(rf"""
            wait ".rp6502||Foo||]\r\n"

            # Loaded by a relative path, argv[0] is the absolute one, with
            # its drive.
            sys stop
            load "x.rp6502"
            wait "|||{drive}{cwd}/x.rp6502|]\r\n"
            """)
