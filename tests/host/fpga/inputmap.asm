; Maps the keyboard, the mouse and the gamepads into XRAM and stops. The tests
; of the Pocket's and the MiSTer's input read them there.

.include "rp6asm.inc"

        .xram
        * = $FE00
keyboard: .bss 32
        * = $FE40
mouse:  .bss 5
        * = $FF00
gamepads: .bss 4 * 10           ; ten bytes for each player
        .end

start:  xreg    0, 0, 0, keyboard, mouse, gamepads
        stp
