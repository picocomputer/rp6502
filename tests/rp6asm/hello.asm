; Hello world for the Picocomputer 6502

.include "rp6asm.inc"

        .org $0200

reset:  ldx #0
loop:   lda message,x
        beq done
wait:   bit RIA_READY       ; bit 7 set: ready to send
        bpl wait
        sta RIA_TX
        inx
        bne loop
done:   stz RIA_A           ; exit code 0
        stz RIA_X
        lda #ria_exit.op
        sta RIA_OP

message:
        .byte "Hello, world!", $0D, $0A, 0
