; Plays a note of the OPL2 for about 164,600 cycles and exits. That is longer
; than a frame at 8 MHz, so the first frame that the test records has the note.

.include "sound.inc"

        .xram
        .segment OPL, at=$F000, type=bss
opl:    .bss    256
        .end

        .org $0300
reset:  xreg    0, 1, 1, opl
        opl_note
        ldy     #128
        jsr     delay
        ria_exit #0

def test_opl_exit(emu):
    assert max(record(emu).peaks()), "no sound before the exit"
    # The second frame after the exit is silent.
    emu("""
        wait status.exit == 0 within 20
        run 1
        """)
    assert not max(record(emu).peaks()), "sound after the exit"
