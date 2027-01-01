; Waits until a key has been pressed and let go, then exits with code 2. The
; machine itself sets code 1, when a program does not start.
; tests/host/emu/symbols_keys.txt, tests/host/emu/locks.txt and
; tests/host/libretro/test_input.c run it.

.include "test.inc"

.xram
        .segment KEYBOARD, at=$FF10, type=bss
keyboard: .bss 32
.end

        .org $0200
reset:  xreg    0, 0, 0, keyboard
        stz     RIA_STEP0
        store   RIA_ADDR0, <keyboard
        store   RIA_ADDR0+1, >keyboard

; Bit 0 of the first byte is 1 while no key is down.
idle:   lda     RIA_RW0
        lsr
        bcs     idle
held:   lda     RIA_RW0
        lsr
        bcc     held

        ria_exit #2
