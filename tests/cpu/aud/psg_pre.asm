; Writes a note of the PSG, gate and all, before xreg says where the PSG is.
; The gate comes again about five frames later, and the frequency and the duty
; about five frames after that.

.include "sound.inc"

        .xram
        .segment PSG, at=$8000, type=bss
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

        .org $0300
reset:  tone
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

def test_psg_pre(emu):
    """xreg starts the PSG's registers at zero, whatever XRAM holds. So the
    gate that comes after it plays no tone, and the tone starts only with the
    frequency and the duty."""
    before = record(emu, 9)
    assert not any(before.peaks()[1:4]), f"sound in frames 1-3: {before.peaks()}"
    # A tone swings to both sides of zero.
    for side in before.left, before.right:
        assert max(side) <= 512 or min(side) >= -512, "a tone in frames 0-8"
    emu("run 6")
    tone = record(emu, 5)
    assert min(tone.peaks()) > LOUD and 396 < tone.hertz() < 484, \
        f"no tone in frames 15-19: {tone.hertz():.1f} Hz, {tone.peaks()}"
