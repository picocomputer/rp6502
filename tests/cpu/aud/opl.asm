; Plays a note of the OPL2, and rings the bell over it when the test asks.

.include "sound.inc"

        .xram
        * = $F000
opl:    .bss    256
        .end

        * = $0200
bell:   .res 1                  ; the test sets it before the program starts

        * = $0300
start:  xreg    0, 1, 1, opl
        opl_note
        lda     bell
        beq     quiet
        store   RIA_TX, '\a'
quiet:  halt

from sound import *

def test_opl_bel(rom):
    """The OPL2 alone is far louder than the bell. So it is recorded with the
    bell and without, and the difference is the bell."""
    with rp6502.Emu(rom) as emu:
        emu('wav "opl.wav" 4')
    with rp6502.Emu(rom) as emu:
        emu("""
            poke uint8(bell) 1
            wav "both.wav" 4
            """)
    p = peaks([x - y for x, y in zip(mono("both.wav"), mono("opl.wav"))])
    at = onset(p)
    # No silence reaches 32.
    assert at >= 0 and p[at] > 32, f"no bell over the OPL in frames 0-3: peaks {p}"
