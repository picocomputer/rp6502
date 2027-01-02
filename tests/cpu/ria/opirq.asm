; The interrupt of a finished call, for test_opirq.cpp and the hardware tests
; (tests/lib/irq_rom.py).
;
; The handler makes every call. Each interrupt checks the call that finished
; and starts the next, after a DROP_XSTACK, which is no call and must not
; interrupt. VSYNC interrupts too, and the main program writes XRAM all the
; while. At the end it prints "irq" and the counts, in hex: the calls that
; interrupted, the bad interrupts and the VSYNCs taken twice.

.include "test.inc"

.weak
CALLS  = 300                    ; 1 to 65535
FRAMES = 0                      ; not 0: no calls, only VSYNC for so many frames
.end

SOURCES   = RIA_IRQ_VSYNC if FRAMES else RIA_IRQ_VSYNC | RIA_IRQ_OP
STALL     = 60                  ; frames without a finished call, to give up
CODE_PAGE = 437

.segment zeropage, at=$10
calls:  uint16  CALLS           ; still to finish
frames: uint16  FRAMES          ; still to run
taken:  uint16  0               ; interrupts of finished calls
bad:    uint8  0                ; $FF at most, as is same
same:   uint8  0                ; VSYNCs taken twice
last:   uint8  0                ; RIA_VSYNC at the last one
flags:  uint8  0                ; the handler's RIA_IRQ
stall:  uint8  0                ; frames since the last finished call

.macro count address            ; stops at $FF
        inc     address
        bne     @end
        dec     address
@end:
.end

.macro decrement address        ; two bytes; Z is set at 0
        lda     address
        bne     @low
        dec     address+1
@low:   dec     address
        lda     address
        ora     address+1
.end

.macro start_call
        stz     RIA_OP          ; DROP_XSTACK
        store   RIA_A, RIA_ATTR_CODE_PAGE
        store   RIA_OP, ria_attr_get.op
.end

.segment code, at=$0300
irq:    pha
        lda     RIA_IRQ
        sta     flags
        and     #SOURCES
        bne     :+
        count   bad             ; an interrupt with nothing behind it
:       lda     flags
        and     #RIA_IRQ_OP
        beq     vsync

        inc     taken
        bne     :+
        inc     taken+1
:       bit     RIA_BUSY
        bpl     :+
        count   bad             ; the call is still running
:       lda     RIA_A
        cmp     #<CODE_PAGE
        beq     :+
        count   bad
:       stz     stall
        decrement calls
        beq     vsync
        start_call

vsync:  bit     flags
        bpl     done
        lda     RIA_VSYNC
        cmp     last
        bne     :+
        count   same
:       sta     last
done:   pla
        rti

reset:  lda     RIA_VSYNC
        sta     last
        ; The write clears what is pending, so the calls start after it.
        store   RIA_IRQ, SOURCES
        cli
.if not FRAMES
        start_call
.end

; To the last call, or until none has finished for STALL frames.
        ldx     RIA_VSYNC
work:   sta     RIA_RW0
.if not FRAMES
        lda     calls
        ora     calls+1
        beq     over
.end
        cpx     RIA_VSYNC
        beq     work
        ldx     RIA_VSYNC
.if FRAMES
        decrement frames
        bne     work
.else
        inc     stall
        lda     stall
        cmp     #STALL
        bcc     work
.end

; Three frames more, for an interrupt that should not come.
over:   ldy     #3
tail:   lda     RIA_VSYNC
:       cmp     RIA_VSYNC
        beq     :-
        dey
        bne     tail

        sei
        stz     RIA_IRQ
        say     "irq"
.for byte in (taken+1, taken, bad, same)
        lda     byte
        jsr     puthex
.end
        say     "\r\n"
        stp

        .org IRQ_VECTOR
        .word   irq
