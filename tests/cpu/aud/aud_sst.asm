; Every sound device at once, for a savestate taken in the middle of the notes:
; a PSG tone and a noise voice, the OPL2 in rhythm mode with feedback, vibrato
; and tremolo, the bell, and PCM filled three quarters full. Then W on the
; console, and a loop that makes no API call. For
; tests/host/pocket/test_psleep.cpp.

.include "sound.inc"

from math import pi, sin

def two_tones(count):
    """Stereo, 21 samples a cycle on the left and 34 on the right."""
    return [round(peak * sin(2 * pi * i / period)) & 0xFFFF
            for i in range(count) for peak, period in ((12000, 21), (9000, 34))]

        .xram
        .org $2000
samples: .word  two_tones(768)
samples_end:
        .segment PSG, at=$8000, type=bss
psg:    .bss    64
        .segment OPL, at=$F000, type=bss
opl:    .bss    256
        .end

; The registers of the OPL2 and their values.
OPL_SETUP = [
    (0x01, 0x20), (0x20, 0xE1), (0x23, 0xC1), (0x40, 0x10), (0x43, 0x00),
    (0x60, 0xF4), (0x63, 0xF4), (0x80, 0x57), (0x83, 0x57), (0xE0, 0x00),
    (0xE3, 0x02), (0xC0, 0x0E), (0xA0, 0x98), (0xB0, 0x31),
    (0x30, 0x01), (0x31, 0x02), (0x32, 0x01), (0x33, 0x01), (0x34, 0x01),
    (0x35, 0x01), (0x70, 0xF6), (0x71, 0xF6), (0x72, 0xF6), (0x73, 0xF6),
    (0x74, 0xF6), (0x75, 0xF6), (0x90, 0x46), (0x91, 0x46), (0x92, 0x46),
    (0x93, 0x46), (0x94, 0x46), (0x95, 0x46), (0xA6, 0x50), (0xB6, 0x09),
    (0xA7, 0x60), (0xB7, 0x09), (0xA8, 0x70), (0xB8, 0x09), (0xC6, 0x0B),
    (0xBD, 0xFF)]

def tune():
    """What the loop writes, one entry a period: the address and the value."""
    entries = []
    for i in range(32):
        entries += [
            (psg + 0, 0x28 + 8 * (i % 5)),          # frequencies
            (psg + 6, 0x01 if i % 3 else 0x00),     # the gate
            (opl + 0xB0, 0x31 if i % 2 else 0x11),  # the key
            (opl + 0xBD, 0xE0 | (i & 0x1F)),        # drums
            (psg + 8, 0x40 + 16 * (i % 7)),
            (opl + 0xA0, 0x80 + 4 * (i % 9))]
    return entries[:255]

TUNE = tune()

PERIOD = 2048                   ; of the loop: 256 us at 8 MHz

        .org $00
fd:     .res 1
count:  .res 1

        .org $0300
reset:  xreg    0, 1, 0, psg
        poke    psg+0, $28      ; channel 0, a square wave of 440 Hz
        poke    psg+1, $05
        poke    psg+2, $80
        poke    psg+3, $00
        poke    psg+4, $00
        poke    psg+5, $10
        poke    psg+6, $01
        poke    psg+8, $00      ; channel 1, noise
        poke    psg+9, $30
        poke    psg+10, $C0
        poke    psg+11, $20
        poke    psg+12, $20
        poke    psg+13, $43
        poke    psg+14, $41

        xreg    0, 1, 1, opl
.for register, value in OPL_SETUP
        poke    opl+register, value
.end

        lda     #'\a'
        jsr     putc
        ldy     #255            ; past the bell's release of 20 ms
        jsr     delay

        open_file "PCM:22050,16,2", #O_WRONLY
        sta     fd
        write_xram #samples, #size(samples, samples_end), fd

        lda     #'W'
        jsr     putc

        store   RIA_STEP0, 0
        store   VIA_T1LL, <PERIOD
        store   VIA_T1LH, >PERIOD
        store   VIA_T1CL, <PERIOD
        store   VIA_T1CH, >PERIOD
        store   VIA_CR, $40     ; timer 1 runs on and on
        ldx     #0

; Each period of the timer writes the next entry of the tune.
period: lda     VIA_IFR
        and     #$40
        beq     period
        lda     VIA_T1CL        ; ends the request
        lda     tune_low,x
        sta     RIA_ADDR0
        lda     tune_high,x
        sta     RIA_ADDR0+1
        lda     tune_value,x
        sta     RIA_RW0
        inx
        cpx     #len(TUNE)
        bne     :+
        ldx     #0
:       inc     count
        lda     count
        and     #$0F
        bne     period

; Every sixteenth period also writes 24 into the queue of the OPL2.
        store   RIA_ADDR0, <(opl+$A1)
        store   RIA_ADDR0+1, >(opl+$A1)
.for i in range(24)
        store   RIA_RW0, $60 + i
.end
        jmp     period

tune_low:   .byte [address & 0xFF for address, value in TUNE]
tune_high:  .byte [address >> 8 for address, value in TUNE]
tune_value: .byte [value for address, value in TUNE]
