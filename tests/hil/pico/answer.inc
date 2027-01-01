; Reads what the terminal answers to a query, for term.asm and sizes.asm.

.once
.include "test.inc"

ANSWER_MAX = 15

.in ZEROPAGE
answer: .res    ANSWER_MAX
length: .res    uint8           ; how many bytes of it came
waited: .res    uint16
.end

; An answer to its final byte, or what came of it before about a second with
; nothing. A, X and Y are lost.
.in CODE
read_answer:
        ldy     #0
@next:  stz     waited
        stz     waited+1
        ldx     #0
@wait:  bit     RIA_READY       ; bit 6: a byte came
        bvs     @got
        dex
        bne     @wait
        inc     waited
        bne     @wait
        inc     waited+1
        lda     waited+1
        cmp     #8
        bne     @wait
        bra     @end

@got:   lda     RIA_RX
        sta     answer,y
        iny
        cpy     #3              ; ESC and [ come first
        bcc     @next
        cmp     #'@'            ; the final byte is the first from @ on
        bcs     @end
        cpy     #ANSWER_MAX
        bne     @next
@end:   sty     length
        rts
.end
