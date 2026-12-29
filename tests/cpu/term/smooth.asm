; Smooth scroll (DECSCLM): plays a stream of bytes to the console, over and
; over. A byte that would scroll a region still moving waits in the console's
; output, so the ready bit is all the pacing a stream needs: it is written as
; fast as the 6502 goes.
;
; The test plays full_screen of smooth_streams.py. The other streams there are
; demos. From the top of the repository, this makes a ROM of one:
;
;   python3 tools/rp6asm.py tests/cpu/term/smooth.asm -I tests/lib \
;       -D 'STREAM="snow"' -o snow.rp6502
;
; The stream "ending" plays once, and then the program ends. With -D SYNC=1 it
; syncs stdout first.

.include "test.inc"
from smooth_streams import stream

.weak
STREAM = "full_screen"
SYNC   = 0
.end

        * = $00
ptr:    .res 2

        * = $0200
start:
.if STREAM == "forty"
        xreg    1, 0, 0, 1              ; the 40-column terminal
        xreg    1, 0, 1, 0, 0, 0, 0
.end

again:  store   ptr, <text
        store   ptr+1, >text
next:   lda     (ptr)
        beq     ended
        jsr     putc
        inc     ptr
        bne     next
        inc     ptr+1
        bra     next

ended:
.if STREAM != "ending"
        bra     again
.end
.if SYNC
        call    RIA_OP_SYNCFS, 1
.end
        call    RIA_OP_EXIT, 0

text:   .byte   stream(STREAM), 0

def test_smooth_paced(emu):
    emu("""
        # A row takes 16 frames, so about 35 lines are out by frame 80: the 30
        # that fill the screen at once, then one every 16 frames. With nothing
        # holding the output, far more would be.
        run 80
        expect "  30  "
        expect-not "  40  "
        """)
