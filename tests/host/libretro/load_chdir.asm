; Makes a folder on SAVE: and moves into it. test_load reads in XRAM what the
; two calls returned, 0 when they worked.

.include "test.inc"

        .xram
        * = $0100
made:   .bss 1
moved:  .bss 1
        .end

start:  store   RIA_STEP0, 1
        store   RIA_ADDR0, <made
        store   RIA_ADDR0+1, >made
        push    "SAVE:sub", 0
        call    RIA_OP_MKDIR
        sta     RIA_RW0
        push    "SAVE:sub", 0
        call    RIA_OP_CHDIR
        sta     RIA_RW0
        stp
