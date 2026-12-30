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

def test_psg(emu):
    # The note starts within three frames, loud, and the twelve frames after
    # them are 440 Hz within a tenth.
    start = emu.wav(3).peaks()
    assert next(filter(None, start), 0) > LOUD, f"no loud note in frames 0-2: {start}"
    note = emu.wav(12)
    assert min(note.peaks()) > LOUD and 396 < note.hertz() < 484, \
        f"{note.hertz():.1f} Hz, {note.peaks()}"

    # A plain poke of the gate byte changes XRAM only. The PSG takes its
    # registers only as the RIA writes them, so it plays on.
    emu("""
        poke xram.uint8(psg+6) $00
        run 1
        """)
    assert max(emu.wav(2).peaks()) > LOUD, "a plain poke of the gate released the note"

    # xbus writes it the way the RIA does, and the note is released.
    emu("""
        poke xbus.uint8(psg+6) $00
        run 1
        """)
    assert not max(emu.wav(2).peaks()), "the note plays on after an xbus poke of the gate"
