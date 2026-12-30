; Every sound engine at once, for tput.asm and audio.asm: the eight voices of
; the PSG, two of them noise, the nine channels of the OPL2 with both operators
; at full volume, and PCM. The program says where in XRAM the registers are, at
; psg (64 bytes) and opl (256 bytes, at a multiple of 256).

.once
.include "test.inc"

; Starts the PSG and the OPL2 and opens PCM. A and X are what open returned.
.optional
.in CODE
sounds_start:
        store   RIA_STEP0, 1
        xreg    0, 1, 0, psg
        store   RIA_ADDR0, <psg
        store   RIA_ADDR0+1, >psg
        ldx     #0
:       lda     psg_voices,x
        sta     RIA_RW0
        inx
        cpx     #size(psg_voices, psg_voices_end)
        bne     :-

        xreg    0, 1, 1, opl
        store   RIA_ADDR0+1, >opl
        ldx     #0
:       lda     opl_registers,x
        sta     RIA_ADDR0
        lda     opl_registers+1,x
        sta     RIA_RW0
        inx
        inx
        cpx     #size(opl_registers, opl_registers_end)
        bne     :-

        open_file "PCM:48000,16,2", #O_WRONLY
        rts

WAVES = (0, 1, 2, 4, 0, 1, 4, 3)        ; of the PSG's voices; 4 is noise

psg_voices:
.for voice in range(8)
        .word   600 + 350 * voice       ; the frequency, in hertz times 3
        .byte   $80                     ; the duty, half of each cycle
        .byte   $00, $00                ; attack and decay to full volume
        .byte   WAVES[voice] << 4       ; the wave, the fastest release
        .byte   (60 * voice - 210) & $FE | 1    ; from left to right, the gate
        .byte   0
.end
psg_voices_end:

; Pairs: a register and its value.
OPERATORS = (0, 1, 2, 8, 9, 10, 16, 17, 18)     ; the first of each channel

opl_registers:
        .byte   $01, $20                ; lets operators select a wave
        .byte   $BD, $C0                ; deep tremolo and vibrato
.for channel in range(9)
.for op in (OPERATORS[channel], OPERATORS[channel] + 3)
        .byte   $20+op, $E1             ; tremolo, vibrato, sustained
        .byte   $40+op, $00             ; full volume
        .byte   $60+op, $F0             ; the fastest attack, no decay
        .byte   $80+op, $0F             ; the loudest sustain
        .byte   $E0+op, (channel + op) % 4      ; the wave
.end
        .byte   $C0+channel, $0F        ; feedback 7, both operators heard
        .byte   $A0+channel, <($150 + $18 * channel)    ; the frequency, low
        .byte   $B0+channel, $30 | >($150 + $18 * channel)      ; key on, block 4
.end
opl_registers_end:
.end
.end
