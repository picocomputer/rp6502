; 768 writes to register $40 of the OPL2, 9 cycles apart, far past what its
; queue holds. For tests/host/emu/test_mix.c.

.include "sound.inc"

        .xram
        * = $F000
opl:    .bss    256
        .end

        * = $0300
start:  xreg    0, 1, 1, opl
        store   RIA_STEP0, 0    ; stays on the register
        store   RIA_ADDR0, <(opl+$40)
        store   RIA_ADDR0+1, >(opl+$40)
        ldx     #0
        ldy     #3
write:  stx     RIA_RW0
        inx
        bne     write
        dey
        bne     write
        halt
