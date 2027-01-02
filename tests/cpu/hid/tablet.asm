; Maps the tablet block and waits. tests/host/libretro/test_pointer.c and
; test_input.c run it too, and test_pointer.c knows where the block is.

.include "test.inc"

class Contact(Struct):
    flags: uint8
    y_lo: uint8
    x_lo: uint8
    yx_hi: uint8

        .segment CONTROL, at=$FF10, in=XRAM
control: uint8                  ; the pointer that the system draws
status: uint8
        uint8 * 2               ; the wheel and the pan
contact: Contact * 8

        .org $0200
reset:  xreg    0, 0, 3, control
        halt

def test_tablet(emu):
    emu("""
        # Until something moves it, the pointer is across the middle of the boot
        # canvas and three quarters of the way down, 320,360 of 640x480.
        run 10
        expect val(contact[0]) == ($00, $68, $40, $11)

        # Bit 0 of status is the program's. Mapping sets it to share the tablet,
        # and the tablet never writes it after.
        expect val(status) == 1
        val(status) = 0
        tablet.x = 120
        tablet.y = 80
        wait val(contact[0].flags) == $80
        expect val(status) == 0

        # A single touch is contact 0 with its flags set to $01, TABLET_FLAG_LEFT.
        tablet.touch = [[60, 60]]
        wait val(contact[0].flags) == $01
        expect val(contact[0]) == ($01, 60, 60, $00)

        # X 300 is $12C and Y 200 is $0C8.
        tablet.touch = [[300, 200]]
        wait val(contact[0].x_lo) == $2C
        expect val(contact[0]) == ($01, $C8, $2C, $01)

        # X 100 is $064 and Y 300 is $12C.
        tablet.touch = [[100, 300]]
        wait val(contact[0].yx_hi) == $10
        expect val(contact[0]) == ($01, $2C, $64, $10)

        # A hovering pointer is also contact 0, and its flags are its button bitmap
        # with TABLET_FLAG_HOVER, $80, set.
        tablet.x = 100
        tablet.y = 100
        tablet.left = 1
        wait val(contact[0].flags) == $81
        expect val(contact[0]) == ($81, 100, 100, $00)

        # A released contact has flags of 0 and keeps its last position.
        tablet.hover = 0
        wait val(contact[0].flags) == 0
        expect val(contact[0]) == ($00, 100, 100, $00)

        tablet.touch = [[10, 10], [20, 20], [30, 30]]
        wait val(contact[0].flags) == $01
        expect val(contact, Contact * 3) == [($01, 10, 10, $00), ($01, 20, 20, $00), ($01, 30, 30, $00)]
        """)
