; The slowest things that the console's terminal does, each followed at once
; by a probe: the cursor homed to row 2, 200 x's, and a query for the cursor's
; position. The UART keeps sending while the terminal works, so the bytes of
; the probe arrive then, and one that the VGA's UART lost puts the cursor
; somewhere else than row 4, column 41.
;
; A probe that gets another answer, or none, prints "?op" and the number of
; the op in hex. The last line is "done".
;
; With LOAD, the VGA is as busy as a program can make it under the terminal.

.include "test.inc"
from terminal import TERM_OPS

.weak
LOAD = 0
.end

TERM_LOOPS = 4

.segment ZEROPAGE, at=$00
text:   uint16                  ; the next byte for the terminal
number: uint8                   ; of the op
loops:  uint8                   ; left to do

.segment CODE
reset:
.if LOAD
        jsr     load
.end
        lda     #TERM_LOOPS
        sta     loops
again:  lda     #<ops
        sta     text
        lda     #>ops
        sta     text+1
        stz     number

more:   jsr     send
        jsr     probe
        jsr     read_answer
        jsr     check
        inc     number
        lda     (text)          ; a 0 here is the end of the ops
        bne     more
        dec     loops
        bne     again

        say     "\33c\r\ndone\r\n"
        ria_exit #0

; The text to its 0, and on after it.
send:   lda     (text)
        beq     @end
        jsr     putc
        jsr     @step
        bra     send
@end:
@step:  inc     text
        bne     :+
        inc     text+1
:       rts

probe:  say     "\33[2;1H" + "x" * 200 + "\33[6n"
        rts

; Prints the op if the answer is not the right one.
check:  ldy     length
        cpy     #sizeof(right)
        bne     @wrong
@loop:  lda     answer-1,y
        cmp     right-1,y
        bne     @wrong
        dey
        bne     @loop
        rts
@wrong: say     "\r\n?op "
        lda     number
        jsr     puthex
        say     "\r\n"
        rts

right:  .byte   "\33[4;41R"

.include "answer.inc"

.if LOAD
; The most that the VGA has to draw under the terminal: a 640x480 canvas with
; mode 3 in 8-bit color, the slowest bitmap, on planes 0 and 1, and mode 0 on
; plane 2. Both planes show one bitmap of 640x100, repeated down the canvas.

WIDTH, HEIGHT = 640, 100

        .segment BITMAP, at=$0000, in=XRAM
bitmap: uint8 * (WIDTH * HEIGHT)
        .segment PALETTE, at=$FC00, in=XRAM
palette:                        ; no blue, so that a late scanline shows
        uint16([(i & $07) << 8 | i | $20 for i in range(256)])      ; opaque, with the red and green of i
        .segment CONFIG, at=$FF00, in=XRAM
config: .byte   1, 1            ; repeats across and down
        int16([0, 0])           ; its place
        int16([WIDTH, HEIGHT])
        .word   bitmap, palette

.segment CODE
load:   xreg    1, 0, 0, 3

        ; Each byte of the bitmap is the low byte of its address, so every
        ; color shows.
        store   RIA_STEP0, 1
        store   RIA_ADDR0, <bitmap
        store   RIA_ADDR0+1, >bitmap
        ldx     #0
        ldy     #WIDTH * HEIGHT // 256
@fill:  stx     RIA_RW0
        inx
        bne     @fill
        dey
        bne     @fill

        xreg    1, 0, 1, 3, 3, config, 0
        xreg    1, 0, 1, 3, 3, config, 1
        xreg    1, 0, 1, 0, 2
        rts
.end

; Each op ends with a 0, and all of them with one more.
.segment OPS
ops:    .byte   [(op, 0) for op in TERM_OPS], 0
