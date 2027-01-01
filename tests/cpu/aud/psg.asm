; Plays one note of the PSG, a sine of 440 Hz.

.include "sound.inc"

        .xram
        .segment PSG, at=$8000, type=bss
psg:    .bss    64
        .end

        .org $0300
reset:  xreg    0, 1, 0, psg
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
    start = record(emu, 3).peaks()
    assert next(filter(None, start), 0) > LOUD, f"no loud note in frames 0-2: {start}"
    note = record(emu, 12)
    assert min(note.peaks()) > LOUD and 396 < note.hertz() < 484, \
        f"{note.hertz():.1f} Hz, {note.peaks()}"

    # An assignment to the gate byte changes XRAM only. The PSG takes its
    # registers only as the RIA writes them, so it plays on.
    emu("""
        uint8(psg+6) = 0
        run 1
        """)
    assert max(record(emu, 2).peaks()) > LOUD, "an assignment to the gate released the note"

    # poke writes it the way the RIA does, and the note is released.
    emu("""
        poke uint8(psg+6) 0
        run 1
        """)
    assert not max(record(emu, 2).peaks()), "the note plays on after a poke of the gate"

    # catches: a recording with its sides swapped, or of the wrong length or speed
    emu("""
        poke uint8(psg+6) $83      # the gate, with the pan at the left
        run 2
        """)
    note = record(emu, 12)
    assert not any(note.right), "a note at the left is on the right"
    assert abs(len(note.left) - 12 * 800) < 2 and len(note.left) == len(note.right), len(note.left)
    assert min(note.peaks()) > LOUD and 439 < note.hertz() < 441, f"{note.hertz():.1f} Hz, {note.peaks()}"
