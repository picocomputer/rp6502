; Shows the first four bytes of each player's gamepad, over and over.

.include "test.inc"

PLAYERS = 4
RECORD  = 10
        .xram
        * = $FF00
gamepad: .bss PLAYERS * RECORD
        .end

        * = $0300
start:  xreg    0, 0, 2, gamepad
        say     "\x18\x1bc\nPicocomputer 6502 Gamepad Tester\n"

again:  say     "\x1b[H\x1b[3B"
        store   RIA_STEP0, 1
        store   RIA_ADDR0, <gamepad
        store   RIA_ADDR0+1, >gamepad
        stz     player

next:   ldx     #0
fetch:  lda     RIA_RW0
        sta     pad,x
        inx
        cpx     #RECORD
        bne     fetch

        say     "P"
        lda     player
        ora     #'0'
        jsr     putc
        bit     pad             ; bit 7: connected
        bmi     shown
        say     " Disconnected"
        bra     drawn
shown:  say     " Select "
        ldx     #0
hex:    lda     pad,x
        jsr     puthex
        inx
        cpx     #4
        bne     hex

drawn:  say     "\x1b[K\n"
        inc     player
        lda     player
        cmp     #PLAYERS
        jne     next
        jmp     again

pad:    .res RECORD
player: .res 1
