; Draws a bitmap on a 320x240 canvas. The canvas of the console is 640x480.

.include "test.inc"

        .segment PICTURE, in=XRAM
pixels: uint8([$55] * (40 * 240))   ; stripes, 1 bit for each pixel
        .align  2
config: .byte   0, 0                ; does not repeat across or down
        int16([0, 0])               ; its place on the canvas
        int16([320, 240])           ; its size
        .word   pixels, $FFFF       ; the built-in palette

        .org $0200
reset:  xreg    1, 0, 0, 1              ; the 320x240 canvas
        xreg    1, 0, 1, 3, 0, config   ; mode 3 with 2 colors
        halt

import struct, zlib
from pathlib import Path

def png(emu):
    """The size of the canvas and its rows, from a screenshot. The emulator
    writes one IDAT."""
    emu('screenshot "canvas.png"')
    data = Path("canvas.png").read_bytes()
    size, = struct.unpack_from(">I", data, 33)
    return struct.unpack_from(">II", data, 16), zlib.decompress(data[41 : 41 + size])

def test_canvas(emu):
    emu("run 20")
    row = b"\x00\x00\x00\xFF\xE7\xE7\xE7\xFF" * 160  # a black pixel and a light gray one
    size, rows = png(emu)
    assert size == (320, 240) and rows == (b"\0" + row) * 240, (size, rows[:20])
    assert emu("crc(screenshot)") == zlib.crc32(row * 240)
    # A stopped program's canvas goes back to the console on the next frame.
    emu("""
        stop
        run 1
        """)
    size, _ = png(emu)
    assert size == (640, 480), size
