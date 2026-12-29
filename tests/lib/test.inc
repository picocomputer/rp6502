; What the test programs share.

.once
.include "rp6asm.inc"
import rp6502

; How to open a file: call RIA_OP_OPEN, O_WRONLY | O_CREAT | O_TRUNC
O_RDONLY    = $01
O_WRONLY    = $02
O_RDWR      = $03
O_CREAT     = $10
O_TRUNC     = $20

; Where RIA_OP_LSEEK counts from: push SEEK_SET, 0, 0, 0, 0
SEEK_CUR    = 0
SEEK_END    = 1
SEEK_SET    = 2

; A byte to an address: store STAGE, 1
.macro store address, value
        lda     #value
        sta     address
.end

; An OS call, with A when it takes one: call RIA_OP_ATTR_GET, RIA_ATTR_SIGINT
.macro call op, *given
.if given
        store   RIA_A, given[0]
.end
        store   RIA_OP, op
        jsr     RIA_SPIN
.end

; An OS call on an open file, whose number is in memory: call_on fd, RIA_OP_CLOSE
.macro call_on file, op
        lda     file
        sta     RIA_A
        call    op
.end

; Bytes and text to XSTACK, the last one first, so that a call reads them in
; the order they have here: push "TTY:"
.macro push *values
        ldx     #size(data, data_end)
@next:  lda     data-1,x
        sta     RIA_XSTACK
        dex
        bne     @next
        bra     data_end
data:   .byte   values
data_end:
.end

; The end of the program: exit EXIT_CODE
.macro exit code
        stz     RIA_X
        call    RIA_OP_EXIT, code
.end

; The end of a test: the results stay in RAM, for the script to read.
.macro halt
@halt:  bra     @halt
.end

; The routines below, out of the way of the program. Unused ones are left out.
.segment test_code, at=$FE00, max=$FF00
.in test_code
.weak

; A to the console. X and Y are kept.
putc:   bit     RIA_READY
        bpl     putc
        sta     RIA_TX
        rts

; A to the console, as two hex digits. X and Y are kept.
puthex: pha
        lsr
        lsr
        lsr
        lsr
        jsr     @digit
        pla
        and     #$0F
@digit: ora     #'0'
        cmp     #'9'+1
        bcc     putc
        adc     #'A'-'9'-2      ; (C=1)
        bra     putc

; The text after the call to the console, to a 0, and on after it. A, X and Y
; are lost.
say_next:
        pla
        sta     @load
        pla
        sta     @load+1
        ldy     #0
@next:  inc     @load
        bne     :+
        inc     @load+1
:       lda     @load: $FFFF
        beq     @end
        jsr     putc
        bra     @next
@end:   lda     @load+1
        pha
        lda     @load
        pha
        rts

.end
.end

; A text to the console: say "Hello\n"
.macro say text
        jsr     say_next
        .byte   text, 0
.end
