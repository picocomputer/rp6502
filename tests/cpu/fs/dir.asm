; Lists the current folder: the name, the attributes and the size of each
; entry. Then it asks for the label and for the free space, and names no drive.
; The high byte of what each call returned stays in RAM.

.include "test.inc"

.struct Entry                   ; what READDIR leaves on XSTACK, before the name
size_low: .res 2
size_high: .res 2
times:  .res 8
attributes: .res 1
altname: .res 13
.end

        * = $0200
opendir: .res 1
readdir: .res 1
closedir: .res 1
getlabel: .res 1
getfree: .res 1
dir:    .res 1
entry:  .res Entry

        * = $0300
start:  push    0
        call    RIA_OP_OPENDIR
        sta     dir
        stx     opendir

; READDIR needs an empty XSTACK.
next:   call    RIA_OP_DROP_XSTACK
        call_on dir, RIA_OP_READDIR
        stx     readdir
        cpx     #0
        bne     close
        ldx     #0
fetch:  lda     RIA_XSTACK
        sta     entry,x
        inx
        cpx     #Entry.size
        bne     fetch
        lda     RIA_XSTACK
        beq     close           ; no name: the one before was the last
name:   jsr     putc
        lda     RIA_XSTACK
        bne     name
        say     " "
        lda     entry.attributes
        jsr     puthex
        say     " "
        lda     entry.size_low+1
        jsr     puthex
        lda     entry.size_low
        jsr     puthex
        say     "\r\n"
        jmp     next

close:  call_on dir, RIA_OP_CLOSEDIR
        stx     closedir

        call    RIA_OP_DROP_XSTACK      ; the rest of the last entry
        push    0
        call    RIA_OP_GETLABEL
        stx     getlabel
        push    0
        call    RIA_OP_GETFREE
        stx     getfree
        exit    0

import os
from pathlib import Path

def test_dir(rom):
    here = Path("listed").resolve()
    here.mkdir(exist_ok=True)
    (here / "alpha.txt").write_bytes(b"hello")
    (here / "beta.dat").write_bytes(b"wider content here")
    (here / "subdir").mkdir(exist_ok=True)
    os.chdir(here)

    with rp6502.Emu(rom) as emu:
        emu("""
            wait exit 20
            expect exit 0
            peek opendir 0
            peek readdir 0
            peek closedir 0
            # GETLABEL needs the name of a drive.
            peek getlabel $FF
            peek getfree 0
            """)
        # The listing comes in the host's order, which is the order that
        # os.scandir gives for the same folder.
        for found in os.scandir():
            shown = "10 0000" if found.is_dir() else f"20 {found.stat().st_size:04X}"
            emu.cmd(f'expect "{found.name} {shown}\\r\\n"')
