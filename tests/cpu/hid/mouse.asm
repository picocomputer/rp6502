; Maps the mouse block. An interrupt of the 6522's timer 1 copies the block's
; five bytes to mirror and adds one to ticks. tests/host/libretro/test_pointer.c
; and test_input.c run it too, and test_pointer.c knows where the block is.

.include "test.inc"

.xram
        .segment MOUSE, at=$FF00, type=bss
mouse:                          ; its five bytes
buttons: .bss 1
x_moves: .bss 1
y_moves: .bss 1
wheel:  .bss 1
pan:    .bss 1
mouse_end:

        .segment MIRROR, at=$FF50, type=bss
mirror: .bss size(mouse, mouse_end)
        .segment TICKS, after=MIRROR
ticks:  .byte 0
.end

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
        ldx     #size(mouse, mouse_end)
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
        expect uint8(buttons, 5) == [0, 0, 0, 0, 0]

        # Timer 1 free-runs from $FFFF, so it interrupts about every 8 ms at the
        # default 8 MHz clock and ten 60 Hz frames hold twenty interrupts.
        expect uint8(ticks) == 20

        mouse.left = 1
        wait uint8(mirror) == 1
        expect uint8(buttons, 5) == [1, 0, 0, 0, 0]

        mouse.x += 60
        mouse.y += 40
        wait uint8(mirror+1) == 60
        expect uint8(buttons, 3) == [1, 60, 40]
        expect uint8(mirror, 3) == [1, 60, 40]

        mouse.x += 60
        mouse.y += 40
        wait uint8(mirror+1) == 120
        expect uint8(mirror, 3) == [1, 120, 80]

        mouse.wheel += 3
        wait uint8(mirror+3) == 3
        expect uint8(buttons, 5) == [1, 120, 80, 3, 0]

        mouse.left = 0
        wait uint8(mirror) == 0
        expect uint8(mirror, 5) == [0, 120, 80, 3, 0]
        """)
