; Draws a bitmap on a 320x240 canvas. The canvas of the console is 640x480.

.include "test.inc"

.xram
pixels: .res 40 * 240, $55      ; stripes, 1 bit for each pixel
        .align 2
config: .byte 0, 0              ; does not repeat across or down
        .word 0, 0              ; its place on the canvas
        .word 320, 240          ; its size
        .word pixels, $FFFF     ; the built-in palette
.end

        * = $0200
start:  xreg    1, 0, 0, 1              ; the 320x240 canvas
        xreg    1, 0, 1, 3, 0, config   ; mode 3 with 2 colors
        halt

def test_canvas(emu):
    # A stopped program's canvas goes back to the console on the next frame.
    emu("run 20")
    drawn = emu.shot()
    assert (drawn.width, drawn.height) == (320, 240)
    emu("""
        sys stop
        run 1
        """)
    stopped = emu.shot()
    assert (stopped.width, stopped.height) == (640, 480)
