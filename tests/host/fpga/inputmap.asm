; Maps the keyboard, the mouse and the gamepads into XRAM and stops. The tests
; of the Pocket's and the MiSTer's input read them there.

.include "rp6asm.inc"

        .xram
        .segment KEYBOARD, at=$FE00, type=bss
keyboard: .bss 32
        .segment MOUSE, at=$FE40, type=bss
mouse:  .bss 5
        .segment GAMEPADS, at=$FF00, type=bss
gamepads: .bss 4 * 10           ; ten bytes for each player
        .end

reset:  xreg    0, 0, 0, keyboard, mouse, gamepads
        stp
