; Waits for the A key

.include "rp6asm.inc"

KEY_A   = $04

class keyboard_t(Struct):
    keys: uint8 * 32            # a bit for each key

.segment KEYS, init=none, in=XRAM
keyboard: keyboard_t            ; the RIA keeps the keys here

        .org $0200

reset:  xreg 0, 0, 0, keyboard
        ldx #0
@loop:  lda message,x
        beq @done
@wait:  bit RIA_READY
        bpl @wait
        sta RIA_TX
        inx
        bne @loop

@done:  lda #<(keyboard.keys + KEY_A // 8)
        sta RIA_ADDR0
        lda #>(keyboard.keys + KEY_A // 8)
        sta RIA_ADDR0+1
        stz RIA_STEP0
@key:   lda RIA_RW0
        and #1 << KEY_A % 8
        beq @key

        stz RIA_A
        stz RIA_X
        lda #ria_exit.op
        sta RIA_OP

message:
        .byte "Press A", $0D, $0A, 0
