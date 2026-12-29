; Draws a bitmap on a 320x240 canvas. The canvas of the console is 640x480.

.include "test.inc"
import os, struct
from contextlib import chdir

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

def png_size(name):
    with open(name, "rb") as f:
        return struct.unpack(">II", f.read(24)[16:24])

def test_canvas(rom):
    # A stopped program's canvas goes back to the console on the next frame.
    # shot writes a PNG of the size of the canvas.
    with chdir(os.path.dirname(rom)):
        with rp6502.Emu(rom) as emu:
            emu("""
                run 20
                shot "drawn.png"
                sys stop
                run 1
                shot "stopped.png"
                """)
        for png, want in (("drawn.png", (320, 240)), ("stopped.png", (640, 480))):
            got = png_size(png)
            assert got == want, \
                f"{png} is {got[0]}x{got[1]}, expected {want[0]}x{want[1]}"
