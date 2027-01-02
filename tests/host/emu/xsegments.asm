; Segments of XRAM beside those of RAM, for test_program.c: both memories have
; lines at $0200, and a segment without in= is in XRAM, as its region is.

.include "rp6asm.inc"

reset:  lda #<shade             ; org_0200 of RAM
        rts
count:  uint8([0, 0])

.region video, at=$0000, max=$0100, holds=(PICTURE), in=XRAM
.segment SPRITES, at=$8000, init=none, in=XRAM
sprites: uint8 * 16
.segment SHADES, at=$0200, in=XRAM
shade:  .byte 1, 2, 3, 4
        uint8 * 4

.segment PICTURE                ; in XRAM, as video is
picture: .byte 5, 6
.in SPRITES
more:   uint8 * 8
.end

.region near, at=$1000, max=$1100
.region far, at=$1000, max=$1100, in=XRAM
.overlay cellar, in=near
.segment CELLAR
lamp:   uint8(1)
.end
.overlay attic, in=far
.segment ATTIC
lamp:   uint8(2)
.end
.asset "cellar"
        .byte bytes(cellar)
.end
.asset "attic"
        .byte bytes(attic)
.end
