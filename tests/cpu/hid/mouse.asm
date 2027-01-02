; Maps the mouse block. An interrupt of the 6522's timer 1 copies the block's
; five bytes to mirror and adds one to ticks. tests/host/libretro/test_pointer.c
; and test_input.c run it too, and test_pointer.c knows where the block is.

.include "test.inc"

class Mouse(Struct):
    buttons: uint8
    x: uint8                    # these four count the moves
    y: uint8
    wheel: uint8
    pan: uint8

        .segment MOUSE, at=$FF00, in=XRAM
mouse:  Mouse
        .segment MIRROR, at=$FF50, in=XRAM
mirror: Mouse
        .segment TICKS, at=MIRROR+sizeof(MIRROR), in=XRAM
ticks:  uint8(0)

PERIOD  = $FFFF                 ; about 8.2 ms at 8 MHz

        .org $0200
reset:  xreg    0, 0, 1, mouse
        store   VIA_T1LL, <PERIOD
        store   VIA_T1LH, >PERIOD
        store   VIA_T1CL, <PERIOD
        store   VIA_T1CH, >PERIOD
        store   VIA_CR, $40     ; timer 1 starts over by itself
        store   VIA_IER, $C0    ; and interrupts
        cli
        halt

irq:    pha
        phx
        store   VIA_IFR, $40    ; ends the timer's request

        store   RIA_STEP0, 1
        store   RIA_ADDR0, <mouse
        store   RIA_ADDR0+1, >mouse
        store   RIA_STEP1, 1
        store   RIA_ADDR1, <mirror
        store   RIA_ADDR1+1, >mirror
        ldx     #sizeof(mouse)
copy:   lda     RIA_RW0
        sta     RIA_RW1
        dex
        bne     copy

        stz     RIA_STEP1       ; ADDR1 is at ticks now
        lda     RIA_RW1
        inc
        sta     RIA_RW1
        plx
        pla
        rti

        .org IRQ_VECTOR
        .word   irq

def test_pointer(emu):
    emu("""
        # Each wait is on the copy at mirror, so it passes only after an interrupt
        # has read the new values.

        run 10
        expect val(mouse) == (0, 0, 0, 0, 0)

        # Timer 1 free-runs from $FFFF, so it interrupts about every 8 ms at the
        # default 8 MHz clock and ten 60 Hz frames hold twenty interrupts.
        expect val(ticks) == 20

        mouse.left = 1
        wait val(mirror.buttons) == 1
        expect val(mouse) == (1, 0, 0, 0, 0)

        mouse.x += 60
        mouse.y += 40
        wait val(mirror.x) == 60
        expect val(mouse) == (1, 60, 40, 0, 0)
        expect val(mirror) == (1, 60, 40, 0, 0)

        mouse.x += 60
        mouse.y += 40
        wait val(mirror.x) == 120
        expect val(mirror) == (1, 120, 80, 0, 0)

        mouse.wheel += 3
        wait val(mirror.wheel) == 3
        expect val(mouse) == (1, 120, 80, 3, 0)

        mouse.left = 0
        wait val(mirror.buttons) == 0
        expect val(mirror) == (0, 120, 80, 3, 0)
        """)
