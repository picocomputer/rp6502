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

more:   ldx     #0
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
show:   lda     pad,x
        jsr     puthex
        inx
        cpx     #4
        bne     show

drawn:  say     "\x1b[K\n"
        inc     player
        lda     player
        cmp     #PLAYERS
        jne     more
        jmp     again

pad:    .res RECORD
player: .res 1

def test_gamepad(rom):
    with rp6502.Emu("--memfill", "$55", rom) as emu:
        emu("""
        run 40
        expect "Disconnected"
        expect-not "Select"
        # The test runs with --memfill $55, so these read zero only because the
        # program's xreg cleared all four records.
        peek xram.uint8(gamepad) $00 $00 $00 $00 $00 $00 $00 $00 $00 $00
        peek xram.uint8(gamepad+3*RECORD) $00 $00 $00 $00 $00 $00 $00 $00 $00 $00

        pad 0 connect
        pad 0 press start
        run 20
        expect "Select"
        peek xram.uint8(gamepad) $80 $00 $00 $08

        pad 0 release start
        pad 0 press up a
        run 10
        peek xram.uint8(gamepad) $81 $00 $01 $00

        # Each player's record is ten bytes, so player 1's starts at gamepad+RECORD.
        expect xram.uint8(gamepad+RECORD) == $00

        # The sticks byte holds the left stick's direction in its low nibble and the
        # right stick's in its high nibble, and up is bit 0 of each nibble, so the byte
        # reads $01 when the left stick is pushed fully up and the right stick is
        # centered.
        pad 0 stick 0 -127 0 0
        run 10
        peek xram.uint8(gamepad) $81 $01

        # Left is 4 in the dpad nibble, and letting it go keeps the connected bit.
        pad 0 release up
        pad 0 press left
        expect xram.uint8(gamepad) == $84
        pad 0 release left
        expect xram.uint8(gamepad) == $80

        pad 0 disconnect
        run 20
        expect "Disconnected"
        peek xram.uint8(gamepad) $00 $00 $00 $00 $00 $00 $00 $00 $00 $00

        pad 1 connect playstation sticks
        run 10
        expect xram.uint8(gamepad+RECORD) == $F0
        pad 1 connect eastern
        run 10
        expect xram.uint8(gamepad+RECORD) == $A0
        pad 1 connect
        run 10
        expect xram.uint8(gamepad+RECORD) == $80

        # A stop leaves XRAM alone and drops the block, so a pad writes nothing there.
        poke xram.uint8(gamepad) $AB
        sys stop
        pad 0 connect
        expect xram.uint8(gamepad) == $AB
        """)

def test_gamepad_held(emu):
    emu("""
        # A pad connected and held before the program maps the gamepad block is still
        # there after it does.

        pad 0 connect
        pad 0 press start
        run 40
        expect "Select"
        peek xram.uint8(gamepad) $80 $00 $00 $08
        """)
