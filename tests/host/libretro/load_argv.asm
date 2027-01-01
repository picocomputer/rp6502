; Copies what ARGV returns, the offsets of the arguments and then their texts,
; to XRAM, where test_load reads it.

.include "test.inc"

        .xram
        .segment TABLE, at=$0100, type=bss
table:  .bss 256
        .end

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
