; The sources of one dialect, and its assets.
.once
.segment ZEROPAGE
g_mode: .bss 1
ov_on:  .bss 1
snd_in: .bss 1
.in CHRGETZP.CHRCODE
chrget: inc chrget + 5
        rts
.end
.segment LINEBUFS
linbuf: .bss 80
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
gvars:  .bss 4
.for m in "ABC"
.in mode{m}.DRAW
draw{m}: .res 300 + 100 * "ABC".index(m), DIALECT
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
        .res 700
.end
.in sound.SVZ
voices: .bss 40
.end
.in music.MSZ
tune:   .res 600, $60 + DIALECT
.end
.in tables.TABLE
words:  .res 200, $40 + DIALECT
.end
.overlay groupA
.segment OV
ov_own:                         ; a name that only the group has
.end
.for g in "AB"
.in group{g}.OV
ov{g}:  .res 520 + 30 * "AB".index(g), DIALECT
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
