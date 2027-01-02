; Makes a folder on SAVE: and moves into it. test_load reads in XRAM what the
; two calls returned, 0 when they worked.

.include "test.inc"

        .segment MADE, at=$0100, in=XRAM
made:   uint8
moved:  uint8

        .segment CODE
reset:  store   RIA_STEP0, 1
        store   RIA_ADDR0, <made
        store   RIA_ADDR0+1, >made
        f_mkdir "SAVE:sub"
        sta     RIA_RW0
        chdir   "SAVE:sub"
        sta     RIA_RW0
        stp
