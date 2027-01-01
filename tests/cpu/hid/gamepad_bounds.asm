; Asks for the gamepads one byte too high, then at the highest place that
; leaves room for all four records, and keeps what each xreg returns.

.include "test.inc"

RECORD  = 10
LAST    = $10000 - 4 * RECORD

        .org $0200
result: .int16 0, 0
done:   .uint8 0

        .org $0300
reset:  xreg    0, 0, 2, LAST + 1
        sta     result
        stx     result+1
        xreg    0, 0, 2, LAST
        sta     result+2
        stx     result+3
        store   done, 1
        halt

def test_gamepad_bounds(emu):
    emu("""
        # gamepad_bounds.asm keeps what its two xreg calls return at result and
        # sets done when it is done.

        wait uint8(done) == 1
        # Four ten-byte records must end by $FFFF, so $FFD9 is refused with -1 and
        # $FFD8 is taken with 0.
        expect int16(result, 2) == [-1, 0]
        # Player 3's record is the last ten bytes.
        gamepad[3].connected = 1
        expect uint8(xram(LAST+3*RECORD)) == $80
        """)
