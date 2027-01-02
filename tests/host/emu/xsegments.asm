; Segments of XRAM beside those of RAM, for test_program.c: each memory has
; lines with no .segment at $0200, and a named segment of XRAM gets bytes from
; outside .xram.

.include "rp6asm.inc"

reset:  lda #<shade             ; org_0200 of RAM
        rts
count:  uint8  0, 0

.xram
.region  video, at=$0000, max=$0100, holds=(PICTURE)
.segment SPRITES, at=$8000, init=res
sprites: .res 16
.org $0200                      ; org_0200 of XRAM
shade:  .byte 1, 2, 3, 4
        .res 4
.end

.segment PICTURE                ; in XRAM, as its region is
picture: .byte 5, 6
.in SPRITES
more:   .res 8
.end
