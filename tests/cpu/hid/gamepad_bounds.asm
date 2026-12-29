; Asks for the gamepads one byte too high, then at the highest place that
; leaves room for all four records, and keeps what each xreg returns.

.include "test.inc"

RECORD  = 10
LAST    = $10000 - 4 * RECORD

        * = $0200
result: .res 4
done:   .res 1

        * = $0300
start:  xreg    0, 0, 2, LAST + 1
        sta     result
        stx     result+1
        xreg    0, 0, 2, LAST
        sta     result+2
        stx     result+3
        store   done, 1
        halt
