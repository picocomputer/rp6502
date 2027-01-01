; Makes a folder on SAVE: and moves into it. test_load reads in XRAM what the
; two calls returned, 0 when they worked.

.include "test.inc"

        .xram
        .segment MADE, at=$0100, type=bss
made:   .bss 1
moved:  .bss 1
        .end

reset:  store   RIA_STEP0, 1
        store   RIA_ADDR0, <made
        store   RIA_ADDR0+1, >made
        f_mkdir "SAVE:sub"
        sta     RIA_RW0
        chdir   "SAVE:sub"
        sta     RIA_RW0
        stp
