; Maps the keyboard, the mouse and the gamepads into XRAM and stops. The tests
; of the Pocket's and the MiSTer's input read them there.

.include "rp6asm.inc"

        .xram
        .segment KEYBOARD, at=$FE00
keyboard: .res 32
        .segment MOUSE, at=$FE40
mouse:  .res 5
        .segment GAMEPADS, at=$FF00
gamepads: .res 4 * 10           ; ten bytes for each player
        .end

reset:  xreg    0, 0, 0, keyboard, mouse, gamepads
        stp
