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

        * = $00
place:  .res 2                  ; the next sample, in the table
rest:   .res 2                  ; the bytes from there to its end
fd:     .res 1
frame:  .res 1

        * = $0300
start:  open_file "PCM:22050,16,1", #O_WRONLY
        sta     fd
        store   place, <table
        store   place+1, >table
more:   lda     RIA_VSYNC
        sta     frame
:       lda     RIA_VSYNC
        cmp     frame
        beq     :-

fill:   sec
        lda     #<table_end
        sbc     place
        sta     rest
        lda     #>table_end
        sbc     place+1
        sta     rest+1
        write_xram place, rest, fd

        clc                     ; the buffer took A and X
        adc     place
        sta     place
        txa
        adc     place+1
        sta     place+1
        cmp     #>table_end
        bne     more
        lda     place
        cmp     #<table_end
        bne     more
        store   place, <table   ; at the end, so on from the start
        store   place+1, >table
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
