; The sources of one dialect, and its assets.
.once
.segment ZEROPAGE
g_mode: .res uint8
ov_on:  .res uint8
snd_in: .res uint8
.in CHRGETZP.CHRCODE
chrget: inc chrget + 5
        rts
.end
.segment LINEBUFS
linbuf: .res 80
.segment HEADER
        .byte "BASIC", DIALECT
.segment CODE
LINNUM: lda g_mode
        jsr sound_on
.if DIALECT == 5
        jsr five
five:   nop
.end
        rts
.segment GVARS
gvars:  .res 4
.for m in "ABC"
.in mode{m}.DRAW
draw{m}: .byte [DIALECT] * (300 + 100 * "ABC".index(m))
.end
.end
.in startup.INIT
init:   lda #DIALECT
        sta dialect
        stz snd_in
.in startup.INITFD
        .byte CHRGETZP
.end
        rts
.end
.in sound.SSZ
sound_on: inc snd_in
        .byte [0] * 700
.end
.in sound.SVZ
voices: .res 40
.end
.in music.MSZ
tune:   .byte [$60 + DIALECT] * 600
.end
.in tables.TABLE
words:  .byte [$40 + DIALECT] * 200
.end
.overlay groupA
.segment OV
ov_own:                         ; a name that only the group has
.end
.for g in "AB"
.in group{g}.OV
ov{g}:  .byte [DIALECT] * (520 + 30 * "AB".index(g))
.end
.end
.asset f"dialect-{DIALECT}", word(dialect{DIALECT}.start), dialect{DIALECT}
.for m in "ABC"
.asset f"mode-{DIALECT}{m.lower()}", mode{m}
.end
.asset f"sound-{DIALECT}", sound
.asset f"music-{DIALECT}", music
.asset f"groups-{DIALECT}", groupA, groupB
.asset f"tables-{DIALECT}", tables
