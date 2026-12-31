; The 640x360 canvas with the terminal over all of it, which a 16:9 display
; shows at 1280x720: a line on each of its rows, then nothing until a break.

.include "test.inc"
from texts import WIDE_ROWS, wide_line

start:  xreg    1, 0, 0, 4      ; the 640x360 canvas
        xreg    1, 0, 1, 0      ; mode 0, the terminal
        ; No new line after the last row, which would scroll.
        say     "\r\n".join([wide_line(row) for row in range(1, WIDE_ROWS + 1)])
        halt
