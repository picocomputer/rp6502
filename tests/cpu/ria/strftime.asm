; Formats a time with gmtime() and strftime(). The length that strftime()
; returned goes to XRAM $0000, and the text after it, for test_time.cpp.

.include "test.inc"

NEW_YEAR = 1735732800                       ; 2025-01-01 12:00:00 UTC

        .segment RESULT, at=$0000, in=XRAM
result: uint8 * 64

        .segment CODE
reset:  gmtime  #NEW_YEAR
        strftime "%Y-%m-%d %H:%M:%S"    ; of the tm that gmtime left on XSTACK

        tax
        store   RIA_ADDR0, <result
        store   RIA_ADDR0+1, >result
        store   RIA_STEP0, 1
        stx     RIA_RW0
        cpx     #0
        beq     done
copy:   lda     RIA_XSTACK
        sta     RIA_RW0
        dex
        bne     copy
done:   stp
