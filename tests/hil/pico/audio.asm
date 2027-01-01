; Every sound engine at once, with the bus busy. The main loop rings the bell,
; then four times gives PCM 4 KB and writes to XRAM 2048 times, as fast as the
; bus goes. The byte of XRAM at AUDIO_LOOPS counts the loops.

.include "test.inc"
.include "sounds.inc"

AUDIO_LOOPS = $FF00

        .xram
        .segment SAMPLES, at=$0000, type=bss
samples: .bss   4 * 4096        ; nobody fills it, so PCM plays noise
flooded: .bss   64
        .segment PSG, at=$C000, type=bss
psg:    .bss    64
        .segment OPL, at=$C100, type=bss
opl:    .bss    256
        .end

.segment ZEROPAGE, at=$00, type=bss
pcm:    .bss    1

.segment CODE
reset:  jsr     sounds_start
        sta     pcm
        store   RIA_STEP0, 1
        store   RIA_STEP1, 0
        store   RIA_ADDR1, <AUDIO_LOOPS
        store   RIA_ADDR1+1, >AUDIO_LOOPS

main:   lda     RIA_RW1
        inc     a
        sta     RIA_RW1
        store   RIA_TX, $07     ; the bell
.for part in range(4)
        write_xram #samples + 4096 * part, #4096, pcm
        ldx     #32
flood:  store   RIA_ADDR0, <flooded
        store   RIA_ADDR0+1, >flooded
.for i in range(64)
        sta     RIA_RW0
.end
        dex
        jne     flood
.end
        jmp     main
