; Two overlays at one address, for test_program.c: each routine is on a line of its own.

.include "rp6asm.inc"

.region level, at=$4000, max=$5000
.overlay castle, in=level
.segment CASTLE
.end
.overlay cave, in=level
.segment CAVE
.end
.asset "castle"
        .byte   bytes(castle)
.end
.asset "cave"
        .byte   bytes(cave)
.end

.segment CODE, at=$0200
reset:  jsr level
        jsr level
        rts

.in castle.CASTLE
door:   lda @keys+1             ; this one changes the next
        inc @keys+1
@keys:  ldx #0
        jsr open_door
        rts
open_door:
        pha
        lda #1
        sta knock
        pla
        rts
knock:  .byte 0
        .byte "the castle has a long hall with a door at the end"
.end

.in cave.CAVE
bats:   ldy #20
@fly:   dey
        bne @fly
        rts
        .byte "it is dark in the cave, and the bats do not like it"
.end
