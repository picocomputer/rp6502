; Copies what ARGV returns, the offsets of the arguments and then their texts,
; to XRAM, where test_load reads it.

.include "test.inc"

        .xram
        * = $0100
argv:   .bss 256
        .end

start:  call    RIA_OP_ARGV
        store   RIA_STEP0, 1
        store   RIA_ADDR0, <argv
        store   RIA_ADDR0+1, >argv
        ldx     #0
:       lda     RIA_XSTACK
        sta     RIA_RW0
        inx
        bne     :-
        stp
