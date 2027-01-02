; Sets one canvas and stops, for test_pocket's canvas case. It is built with
; canvases 4 and 6, whose codes are 100 and 110, so between them every bit of
; the code changes.

.include "rp6asm.inc"

.weak
CANVAS = 4
.end

        .org $0200
reset:  xreg    1, 0, 0, CANVAS
        stp
