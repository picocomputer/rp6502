; What the test programs share.

.once
.include "rp6asm.inc"
import rp6502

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
