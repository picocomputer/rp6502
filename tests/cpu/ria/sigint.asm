; Reads Ctrl-C both ways, from the attribute and by interrupt. What it saw
; stays in RAM, where sigint.txt looks at it while it types each Ctrl-C.

.include "test.inc"

        * = $0200
stage:  .res 1                  ; how far it has got
latch:  .res 2                  ; the attribute, read twice
early:  .res 1                  ; interrupts before the second Ctrl-C
flags:  .res 1                  ; the handler's RIA_IRQ
taken:  .res 1                  ; interrupts taken, $FF at most
go:     .res 1                  ; the script sets it

        * = $0300
; Read the latch until a Ctrl-C sets it, then once more.
start:  call    RIA_OP_ATTR_GET, RIA_ATTR_SIGINT
        cmp     #0
        beq     start
        sta     latch
        call    RIA_OP_ATTR_GET, RIA_ATTR_SIGINT
        sta     latch+1
        store   stage, 1

; Interrupts are on while a Ctrl-C comes with SIGINT off, and the write that
; turns SIGINT on clears that Ctrl-C, so a count here is a mistake.
        cli
wait:   lda     go
        beq     wait
        store   RIA_IRQ, RIA_IRQ_SIGINT
        lda     RIA_VSYNC
        clc
        adc     #2
frames: cmp     RIA_VSYNC
        bne     frames
        lda     taken
        sta     early
        store   stage, 2
        halt

irq:    pha
        lda     RIA_IRQ
        and     #RIA_IRQ_SIGINT
        sta     flags
        inc     taken           ; stops at $FF, so an interrupt that keeps
        bne     :+              ; coming back cannot wrap around to 1
        dec     taken
:       pla
        rti

        * = IRQ_VECTOR
        .word   irq
