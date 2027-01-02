; Maps the keyboard, the mouse and the gamepads into XRAM and stops. The tests
; of the Pocket's and the MiSTer's input read them there.

.include "rp6asm.inc"

        .segment KEYBOARD, at=$FE00, in=XRAM
keyboard: uint8 * 32
        .segment MOUSE, at=$FE40, in=XRAM
mouse:  uint8 * 5
        .segment GAMEPADS, at=$FF00, in=XRAM
gamepads: uint8 * (4 * 10)      ; ten bytes for each player

        .segment CODE
reset:  xreg    0, 0, 0, keyboard, mouse, gamepads
        stp
