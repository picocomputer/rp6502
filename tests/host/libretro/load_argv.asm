; Copies what ARGV returns, the offsets of the arguments and then their texts,
; to XRAM, where test_load reads it.

.include "test.inc"

        .segment TABLE, at=$0100, in=XRAM
table:  uint8 * 256

        .segment CODE
reset:  argv
        store   RIA_STEP0, 1
        store   RIA_ADDR0, <table
        store   RIA_ADDR0+1, >table
        ldx     #0
:       lda     RIA_XSTACK
        sta     RIA_RW0
        inx
        bne     :-
        stp
