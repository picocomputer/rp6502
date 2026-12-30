; Plays a note of the OPL2 for about 164,600 cycles and exits. That is longer
; than a frame at 8 MHz, so the first frame that the test records has the note.

.include "sound.inc"

        .xram
        * = $F000
opl:    .bss    256
        .end

        * = $0300
start:  xreg    0, 1, 1, opl
        opl_note
        ldy     #128
        jsr     delay
        ria_exit #0

from sound import *

def test_opl_exit(emu):
    emu("""
        wav "on.wav" 1
        wait exit 20
        expect exit 0
        # The second frame after the exit is silent.
        run 1
        wav "off.wav" 1
        """)
    assert max(peaks(mono("on.wav"))), "no sound before the exit"
    assert not max(peaks(mono("off.wav"))), "sound after the exit"
