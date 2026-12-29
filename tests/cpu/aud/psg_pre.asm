; Writes a note of the PSG, gate and all, before xreg says where the PSG is.
; The gate comes again about five frames later, and the frequency and the duty
; about five frames after that.

.include "sound.inc"

        .xram
        * = $8000
psg:    .bss    64
        .end

; Sets the frequency, 440 Hz times 3, and the duty.
.macro tone
        poke    psg+0, <(440 * 3)
        poke    psg+1, >(440 * 3)
        poke    psg+2, $80
.end

; 656,000 cycles, about five frames at 8 MHz.
.macro five_frames
        ldy     #255
        jsr     delay
        ldy     #255
        jsr     delay
.end

        * = $0300
start:  tone
        poke    psg+3, $00
        poke    psg+4, $00
        poke    psg+5, $00
        poke    psg+6, $01
        xreg    0, 1, 0, psg
        five_frames
        poke    psg+6, $01
        five_frames
        tone
        halt

from sound import *

def test_psg_pre(emu):
    """xreg starts the PSG's registers at zero, whatever XRAM holds. So the
    gate that comes after it plays no tone, and the tone starts only with the
    frequency and the duty."""
    emu('wav "pre.wav" 20')
    m = mono("pre.wav")
    p = peaks(m)
    assert not any(p[1:4]), f"sound in frames 1-3: peaks {p[1:4]}"
    tone = [crossings(m[i:i + FRAME]) for i in range(0, len(m), FRAME)]
    assert not any(tone[:9]), f"a tone in frames 0-8: swings {tone[:9]}"
    at = next((i for i in range(9, len(tone)) if tone[i] > 10), -1)
    assert at >= 0 and p[at] > LOUD, \
        f"no tone in frames 9-19: swings {tone[9:]}, peaks {p[9:]}"
