; Prints numbered lines and "done", for the test of the debug console. That is
; dcon_output() of texts.py.

.include "test.inc"
from texts import DCON_LINES, DCON_TEXT

start:  ldy     #0              ; the number of the line
line:   tya
        jsr     puthex
        ldx     #0
@next:  lda     text,x
        jsr     putc
        inx
        cpx     #size(text, text_end)
        bne     @next
        iny
        cpy     #DCON_LINES
        bne     line
        say     "done\r\n"
        ria_exit #0

text:   .byte   DCON_TEXT
text_end:
