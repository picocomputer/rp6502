; What the sound programs share.

.once
.include "test.inc"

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

; Opens the PCM device for writing: open_pcm "48000,16,2". The file
; descriptor, or -1, is in A and X.
.macro open_pcm format
        push    "PCM:", format
        call    RIA_OP_OPEN, O_WRONLY
.end

; Writes to fd from XRAM: write_xram samples, 4096. How many bytes it took is
; in A and X.
.macro write_xram address, count
        push    word(count), word(address)
        call_on fd, RIA_OP_WRITE_XRAM
.end

; Waits Y * 1,286 cycles. The loop is where no branch crosses a page, which
; would make it slower.
.in test_code
.weak
delay:  ldx     #0
:       dex
        bne     :-
        dey
        bne     delay
        rts
.end
.end
