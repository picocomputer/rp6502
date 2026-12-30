; Plays one note of the PSG, a sine of 440 Hz.

.include "sound.inc"

        .xram
        * = $8000
psg:    .bss    64
        .end

        * = $0300
start:  xreg    0, 1, 0, psg
        poke    psg+0, <(440 * 3)       ; the frequency, in hertz times 3
        poke    psg+1, >(440 * 3)
        poke    psg+2, $80      ; the duty, half of each cycle
        poke    psg+3, $00      ; attack and decay to volume 0, the loudest:
        poke    psg+4, $00      ; 15 is silence
        poke    psg+5, $00      ; a sine, the fastest release
        poke    psg+6, $01      ; the gate, which starts the note
        halt

from sound import *

def test_psg(emu):
    emu("""
        wav "psg.wav" 15

        # A plain poke of the gate byte changes XRAM only. The PSG takes its
        # registers only as the RIA writes them, so it plays on.
        poke xram.uint8(psg+6) $00
        run 1
        wav "plain.wav" 2

        # xbus: writes it the way the RIA does, and the note is released.
        poke xbus.uint8(psg+6) $00
        run 1
        wav "released.wav" 2
        """)

    # The note starts within three frames, loud, and the twelve frames after
    # its first are 440 Hz within a tenth.
    m = mono("psg.wav")
    p = peaks(m)
    at = onset(p)
    assert 0 <= at < 3 and p[at] > LOUD, f"no loud note in frames 0-2: peaks {p[:3]}"
    tail = m[(at + 1) * FRAME:(at + 13) * FRAME]
    assert max(peaks(tail)) > LOUD and crossings(tail) > 100 \
        and 396 < hertz(tail) < 484, f"{crossings(tail)} crossings, {hertz(tail):.1f} Hz"
    assert max(peaks(mono("plain.wav"))) > LOUD, "a plain poke of the gate released the note"
    assert not max(peaks(mono("released.wav"))), \
        "the note plays on after an xbus: poke of the gate"
