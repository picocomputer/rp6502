; 300 writes to register $40 of the OPL2, 445 cycles apart, which takes about
; one frame at 8 MHz. For tests/host/emu/test_mix.c.

.include "sound.inc"

        .xram
        .segment OPL, at=$F000, bss
opl:    .bss    256
        .end

        * = $00
blocks: .byte   2

        * = $0300
reset:  xreg    0, 1, 1, opl
        store   RIA_STEP0, 0    ; stays on the register
        store   RIA_ADDR0, <(opl+$40)
        store   RIA_ADDR0+1, >(opl+$40)
block:  ldx     #150
write:  stx     RIA_RW0
        ldy     #87
wait:   dey
        bne     wait
        dex
        bne     write
        dec     blocks
        bne     block
        halt
