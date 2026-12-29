; Formats a time with gmtime() and strftime(). The length that strftime()
; returned goes to XRAM $0000, and the text after it, for test_time.cpp.

.include "test.inc"

TIME = 1735732800                       ; 2025-01-01 12:00:00 UTC
TM_SIZE = 18                            ; struct tm

.xram
        * = $0000
result: .bss 64
.end

start:  push    word(TIME & $FFFF), word(TIME >> 16)
        call    RIA_OP_GMTIME
        ldx     #0
pull:   lda     RIA_XSTACK
        sta     tm,x
        inx
        cpx     #TM_SIZE
        bne     pull

        ; strftime() takes the struct as gmtime() gave it, with the format
        ; in front.
        ldx     #TM_SIZE
again:  lda     tm-1,x
        sta     RIA_XSTACK
        dex
        bne     again
        push    "%Y-%m-%d %H:%M:%S", 0
        call    RIA_OP_STRFTIME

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

tm:     .res TM_SIZE
