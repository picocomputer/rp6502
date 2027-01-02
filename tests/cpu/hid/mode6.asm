; Draws its own pointers with mode 6, to try with a mouse. No test runs it:
; tests/cpu/vga checks how mode 6 draws. To run it:
;
;   python3 tools/rp6asm.py tests/cpu/hid/mode6.asm -I tests/lib
;   rp6502-emu tests/cpu/hid/mode6.rp6502
;
; A left click steps the shape through 1 to 4 and then 0, no pointer. A right
; click swaps the 320x240 and 640x480 canvases.

.include "test.inc"

def pixels(row):
    """4 bits a pixel, the leftmost in the high nibble; a dot is clear."""
    return bytes.fromhex(row.replace(".", "0"))

SHAPES  = 4

        .segment TARGET, at=$E000, in=XRAM
target: .byte pixels(".....111111.....")
        .byte pixels("...1133333311...")
        .byte pixels("..133......331..")
        .byte pixels(".13..........31.")
        .byte pixels(".13..........31.")
        .byte pixels("13............31")
        .byte pixels("13.....44.....31")
        .byte pixels("13....4224....31")
        .byte pixels("13....4224....31")
        .byte pixels("13.....44.....31")
        .byte pixels("13............31")
        .byte pixels(".13..........31.")
        .byte pixels(".13..........31.")
        .byte pixels("..133......331..")
        .byte pixels("...1133333311...")
        .byte pixels(".....111111.....")
        .segment ARROW, at=$E100, in=XRAM
arrow:  .byte pixels("2...............")
        .byte pixels("22..............")
        .byte pixels("212.............")
        .byte pixels("2112............")
        .byte pixels("21112...........")
        .byte pixels("211112..........")
        .byte pixels("2111112.........")
        .byte pixels("21111112........")
        .byte pixels("211111112.......")
        .byte pixels("2111112222......")
        .byte pixels("2112112.........")
        .byte pixels("212.2112........")
        .byte pixels("22..2112........")
        .byte pixels("2....2112.......")
        .byte pixels(".....2112.......")
        .byte pixels("......22........")

; Clear, then white, black, red, green, blue and yellow, each with the alpha
; bit, bit 5, set.
        .segment PALETTE, at=$F000, in=XRAM
palette: uint16([$0000, $FFFF, $0020, $003F, $07E0, $F820, $07FF])

        .segment TABLET, at=$FF10, in=XRAM
tablet: uint8 * 4               ; its first byte is the shape
buttons: uint8 * 32             ; the contacts, four bytes each, with the flags first

; Each shape is where its hot spot is, its image, its palette, its size, 16x16
; at 4 bits a pixel, and its options. The array ends two bytes short of the end
; of XRAM, so shape 4 runs past it and draws nothing.
class Shape(Struct):
    x: int16
    y: int16
    image: uint16
    palette: uint16
    size: uint8
    options: uint8

        .segment POINTERS, at=$FFE0, in=XRAM
shapes: Shape([
            (8, 8, target, palette, $33, $02),      ; the hot spot in the middle
            (0, 0, arrow, palette, $33, $C2),       ; doubled to 32x32, the tip at 0,0
            (15, 0, arrow, palette, $33, $12)       ; flipped, the tip at the top right
        ])

        .org $00
shape:  uint8(1)
before: uint8(0)                ; the buttons, the last time
now:    uint8(0)
pressed: uint8(0)
canvas: uint8(1)                ; 320x240

        .org $0200
reset:  xreg    0, 0, 3, tablet
        xreg    1, 0, 0, 1
        xreg    1, 0, 1, 6, shapes
        stz     RIA_STEP0
        store   RIA_ADDR0, <buttons
        store   RIA_ADDR0+1, >buttons
        stz     RIA_STEP1
        store   RIA_ADDR1, <tablet
        store   RIA_ADDR1+1, >tablet
        store   RIA_RW1, 1

loop:   lda     RIA_RW0
        sta     now
        eor     before
        and     now
        sta     pressed
        lda     now
        sta     before

        bbr0    pressed, right
        inc     shape
        lda     shape
        cmp     #SHAPES + 1
        bne     put
        lda     #0
        sta     shape
put:    sta     RIA_RW1

right:  bbr1    pressed, loop
        lda     canvas
        eor     #1 ^ 3          ; 320x240 and 640x480
        sta     canvas
        store   RIA_XSTACK, 1   ; xreg 1, 0, 0, canvas
        stz     RIA_XSTACK
        stz     RIA_XSTACK
        stz     RIA_XSTACK
        lda     canvas
        sta     RIA_XSTACK
        store   RIA_OP, $01     ; the number of xreg
        jsr     RIA_SPIN
        jmp     loop
