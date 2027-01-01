; Reads Ctrl-C both ways, from the attribute and by interrupt. What it saw
; stays in RAM, where the test looks at it.

.include "test.inc"

        .org $0200
stage:  .res 1                  ; how far it has got
latch:  .res 2                  ; the attribute, read twice
early:  .res 1                  ; interrupts before the second Ctrl-C
flags:  .res 1                  ; the handler's RIA_IRQ
taken:  .res 1                  ; interrupts taken, $FF at most
go:     .res 1                  ; the script sets it

        .org $0300
; Read the latch until a Ctrl-C sets it, then once more.
reset:  ria_attr_get #RIA_ATTR_SIGINT
        cmp     #0
        beq     reset
        sta     latch
        ria_attr_get #RIA_ATTR_SIGINT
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

        .org IRQ_VECTOR
        .word   irq

def test_sigint(emu):
    emu("""
        run 2
        input c+ctrl
        wait uint8(stage) == 1 within 2
        # The attribute read 1 for the Ctrl-C, then 0: reading it cleared it.
        expect uint8(latch, 2) == [1, 0]

        # This Ctrl-C comes while interrupts are on and SIGINT is off, so it
        # does not interrupt.
        input c+ctrl
        run 3
        expect uint8(taken) == 0
        # It still waits when the program turns SIGINT on, and the write that
        # turns it on clears it, so no interrupt is taken for it.
        uint8(go) = 1
        wait uint8(stage) == 2 within 10
        expect uint8(early) == 0

        # Now a Ctrl-C interrupts. The handler's read of RIA_IRQ clears it, so
        # the count stays at 1.
        input c+ctrl
        wait uint8(taken) == 1 within 2
        run 2
        expect uint8(flags) == RIA_IRQ_SIGINT
        expect uint8(taken) == 1
        """)
