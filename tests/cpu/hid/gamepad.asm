; Shows the first four bytes of each player's gamepad, over and over.

.include "test.inc"

PLAYERS = 4
RECORD  = 10
        .xram
        .segment GAMEPAD, at=$FF00
gamepad: .res PLAYERS * RECORD
        .end

        .org $0300
reset:  xreg    0, 0, 2, gamepad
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

pad:    .byte [0] * RECORD
player: .uint8 0

def test_gamepad(rom):
    with rp6502.Emu("--memfill", "$55", rom) as emu:
        emu("""
            run 40
            expect "Disconnected"
            expect "Select" not in stdout
            # The memory was all $55, so these read zero only because the
            # program's xreg cleared all four records.
            expect uint8(gamepad, RECORD) == [0, 0, 0, 0, 0, 0, 0, 0, 0, 0]
            expect uint8(gamepad+3*RECORD, RECORD) == [0, 0, 0, 0, 0, 0, 0, 0, 0, 0]

            gamepad[0].connected = 1
            gamepad[0].start = 1
            run 20
            expect "Select"
            expect uint8(gamepad, 4) == [$80, $00, $00, $08]

            gamepad[0].start = 0
            gamepad[0].up = 1
            gamepad[0].a = 1
            run 10
            expect uint8(gamepad, 4) == [$81, $00, $01, $00]

            # Each player's record is ten bytes, so player 1's starts at gamepad+RECORD.
            expect uint8(gamepad+RECORD) == 0

            # The sticks byte holds the left stick's direction in its low nibble and the
            # right stick's in its high nibble, and up is bit 0 of each nibble, so the byte
            # reads $01 when the left stick is pushed fully up and the right stick is
            # centered.
            gamepad[0].ly = -127
            run 10
            expect uint8(gamepad, 2) == [$81, $01]

            # Left is 4 in the dpad nibble, and letting it go keeps the connected bit.
            gamepad[0].up = 0
            gamepad[0].left = 1
            expect uint8(gamepad) == $84
            gamepad[0].left = 0
            expect uint8(gamepad) == $80

            gamepad[0].connected = 0
            run 20
            expect "Disconnected"
            expect uint8(gamepad, RECORD) == [0, 0, 0, 0, 0, 0, 0, 0, 0, 0]

            gamepad[1].connected = 1
            gamepad[1].type = "playstation"
            gamepad[1].sticks = 1
            run 10
            expect uint8(gamepad+RECORD) == $F0
            gamepad[1].connected = 1
            gamepad[1].type = "eastern"
            run 10
            expect uint8(gamepad+RECORD) == $A0
            gamepad[1].connected = 1
            run 10
            expect uint8(gamepad+RECORD) == $80

            # A stop leaves XRAM alone and drops the block, so a pad writes nothing there.
            uint8(gamepad) = $AB
            stop
            gamepad[0].connected = 1
            expect uint8(gamepad) == $AB
            """)

def test_gamepad_held(emu):
    emu("""
        # A pad connected and held before the program maps the gamepad block is still
        # there after it does.

        gamepad[0].connected = 1
        gamepad[0].start = 1
        run 40
        expect "Select"
        expect uint8(gamepad, 4) == [$80, $00, $00, $08]
        """)
