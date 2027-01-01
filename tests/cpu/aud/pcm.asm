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
        .org $1000
table:  .word   tone(97 * 21)   ; whole cycles, so it repeats without a click
table_end:
        .end

        .org $00
place:  .word 0                 ; the next sample, in the table
rest:   .uint16 0               ; the bytes from there to its end
fd:     .uint8 0
frame:  .uint8 0

        .org $0300
reset:  open_file "PCM:22050,16,1", #O_WRONLY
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

def test_pcm(emu):
    """Ten frames of the tone, after it has had two to start, are 1050 Hz
    within a tenth and as loud as the table, on both sides."""
    emu("run 2")
    sound = record(emu, 10)
    assert sound.left == sound.right
    assert abs(sound.hertz() - 1050) < 105
    assert all(abs(peak - PEAK) < PEAK * 0.02 for peak in sound.peaks()), sound.peaks()
