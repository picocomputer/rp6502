; Lists the current folder: the name, the attributes and the size of each
; entry. Then it asks for the label and for the free space, and names no drive.
; The high byte of what each call returned stays in RAM.

.include "test.inc"

        .org $0200
opendir: .res uint8
readdir: .res uint8
closedir: .res uint8
getlabel: .res uint8
getfree: .res uint8
des:    .res uint8
entry:  .res f_stat_t

        .org $0400
reset:  f_opendir ""
        sta     des
        stx     opendir

more:   f_readdir des
        stx     readdir
        bmi     close
        xstack_pop entry, #size(f_stat_t)
        ldx     #0
        lda     entry.fname
        beq     close           ; no name: the one before was the last
name:   jsr     putc
        inx
        lda     entry.fname,x
        bne     name
        say     " "
        lda     entry.fattrib
        jsr     puthex
        say     " "
        lda     entry.fsize+1
        jsr     puthex
        lda     entry.fsize
        jsr     puthex
        say     "\r\n"
        jmp     more

close:  f_closedir des
        stx     closedir

        f_getlabel ""
        stx     getlabel
        f_getfree ""
        stx     getfree
        ria_exit #0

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
            wait status.exit == 0 within 20
            expect uint8(opendir) == 0
            expect uint8(readdir) == 0
            expect uint8(closedir) == 0
            # f_getlabel needs the name of a drive.
            expect uint8(getlabel) == $FF
            expect uint8(getfree) == 0
            """)
        # The listing comes in the host's order, which is the order that
        # os.scandir gives for the same folder.
        for found in os.scandir():
            shown = "10 0000" if found.is_dir() else f"20 {found.stat().st_size:04X}"
            emu(f'expect "{found.name} {shown}\\r\\n"')
