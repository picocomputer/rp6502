; The sources of one dialect, and its assets.
.once
.segment ZEROPAGE
g_mode: .bss 1
ov_on:  .bss 1
snd_in: .bss 1
.segment CHRCODE
chrget: inc chrget + 5
        rts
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
.segment GVARS, bss
gvars:  .bss 4
.for m in "ABC"
.segment DRAW{m}
draw{m}: .res 300 + 100 * "ABC".index(m), DIALECT
.end
.segment INIT
init:   lda #DIALECT
        sta dialect
        stz snd_in
.in INITFD
        .byte CHRGETZP
.end
        rts
.segment INITFD
.segment SSZ
sound_on: inc snd_in
        .res 700
.segment SVZ, bss
voices: .bss 40
.segment MSZ
tune:   .res 600, $60 + DIALECT
.for g in "AB"
.segment OV{g}
ov{g}:  .res 520 + 30 * "AB".index(g), DIALECT
.end
.asset f"dialect-{DIALECT}", word(dialect{DIALECT}.start), dialect{DIALECT}
.for m in "ABC"
.asset f"mode-{DIALECT}{m.lower()}", mode{m}
.end
.asset f"sound-{DIALECT}", sound
.asset f"music-{DIALECT}", music
.asset f"groups-{DIALECT}", groupA, groupB
