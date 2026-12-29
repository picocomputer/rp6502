; Plays a tone of 1050 Hz at 22050 Hz, 16 bits. Once a frame it writes from a
; table in XRAM, over and over, each time from where the buffer last stopped
; taking.

.include "sound.inc"

from math import pi, sin

PEAK = 16000

def tone(samples):
    """A sine of 21 samples a cycle."""
    return [round(PEAK * sin(2 * pi * i / 21)) & 0xFFFF for i in range(samples)]

        .xram
        * = $1000
table:  .word   tone(97 * 21)   ; whole cycles, so it repeats without a click
table_end:
        .end
LENGTH = size(table, table_end)

        * = $00
place:  .res 2                  ; how far into the table
fd:     .res 1
frame:  .res 1

        * = $0300
start:  open_pcm "22050,16,1"
        sta     fd
next:   lda     RIA_VSYNC
        sta     frame
:       lda     RIA_VSYNC
        cmp     frame
        beq     :-

fill:   clc                     ; from table + place
        lda     place
        adc     #<table
        tay
        lda     place+1
        adc     #>table
        sta     RIA_XSTACK
        sty     RIA_XSTACK
        sec                     ; the rest of the table
        lda     #<LENGTH
        sbc     place
        tay
        lda     #>LENGTH
        sbc     place+1
        sta     RIA_XSTACK
        sty     RIA_XSTACK
        call_on fd, RIA_OP_WRITE_XRAM

        clc                     ; the buffer took A and X
        adc     place
        sta     place
        txa
        adc     place+1
        sta     place+1
        cmp     #>LENGTH
        bne     next
        lda     place
        cmp     #<LENGTH
        bne     next
        stz     place           ; at the end, so on from the start
        stz     place+1
        bra     fill

from sound import *

def test_pcm(emu):
    """Ten frames of the tone, after it has had two to start, are 1050 Hz
    within a tenth and as loud as the table."""
    emu("""
        run 2
        wav "pcm.wav" 10
        """)
    m = mono("pcm.wav")
    assert abs(hertz(m) - 1050) < 105, f"{crossings(m)} crossings, {hertz(m):.1f} Hz"
    peak = max(peaks(m))
    assert abs(peak - PEAK) < PEAK * 0.02, f"peak {peak}"
