; Plays a note of the OPL2, and rings the bell over it when the test asks.

.include "sound.inc"

        .xram
        .segment OPL, at=$F000, type=bss
opl:    .bss    256
        .end

        .org $0200
bell:   .res 1                  ; the test sets it before the program starts

        .org $0300
reset:  xreg    0, 1, 1, opl
        opl_note
        lda     bell
        beq     quiet
        store   RIA_TX, '\a'
quiet:  halt

def test_opl_bel(rom):
    """The OPL2 alone is far louder than the bell. So it is recorded with the
    bell and without, and the difference is the bell."""
    with rp6502.Emu(rom) as emu:
        alone = record(emu, 4)
    with rp6502.Emu(rom) as emu:
        emu("uint8(bell) = 1")
        both = record(emu, 4)
    bell = Sound([x - y for x, y in zip(both.left, alone.left)],
                 [x - y for x, y in zip(both.right, alone.right)])
    # The first frame that is not silent. No silence reaches 32.
    assert next(filter(None, bell.peaks()), 0) > 32, f"no bell over the OPL: {bell.peaks()}"
