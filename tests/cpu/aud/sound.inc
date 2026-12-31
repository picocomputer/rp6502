; What the sound programs share.

.once
.include "test.inc"
from sound import Sound, record

; In a recording, one PSG voice at full volume peaks near 9,200, and one OPL2
; voice near 5,000 with its feedback, both over LOUD.
LOUD = 2048

; A byte to XRAM: poke opl+$20, $01
.macro poke address, value
        store   RIA_ADDR0, <address
        store   RIA_ADDR0+1, >address
        store   RIA_RW0, value
.end

; A note of the OPL2 on channel 0. Its modulator is operator 0 and its carrier
; is operator 3.
.macro opl_note
        poke    opl+$20, $01    ; the modulator's multiple, 1
        poke    opl+$23, $01    ; the carrier's
        poke    opl+$40, $10    ; the modulator's total level, 16
        poke    opl+$43, $00    ; the carrier at full volume
        poke    opl+$60, $F0    ; fast attack
        poke    opl+$63, $F0
        poke    opl+$80, $77    ; sustain level 7, release rate 7
        poke    opl+$83, $77
        poke    opl+$C0, $0E    ; feedback 7, the modulator into the carrier
        poke    opl+$A0, $98    ; the frequency, low
        poke    opl+$B0, $31    ; key on, block 4, the frequency, high
.end

; Waits Y * 1,286 cycles. The loop is where no branch crosses a page, which
; would make it slower.
.in RP6ASM
.optional
delay:  ldx     #0
:       dex
        bne     :-
        dey
        bne     delay
        rts
.end
.end
