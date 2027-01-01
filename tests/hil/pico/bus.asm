; The 6502's accesses of the RIA registers, checked. Each loop
;
; - writes 256 bytes through RW0 and reads them back through RW1. They are
;   0 to 255 with the bits of seed flipped, and seed is new in each loop.
; - reads 256 bytes that never change through RW1, as fast as it can check
;   them.
; - pushes 16 bytes on XSTACK and pulls them.
;
; After each loop, XRAM at BUS_COUNTERS has the loops so far, in 3 bytes, and
; the errors, in 2.

.include "test.inc"

; In XRAM
SEEDED       = $1000
FIXED        = $2000
BUS_COUNTERS = $FF00

.segment ZEROPAGE, at=$00, type=bss
counters:                       ; as they go to BUS_COUNTERS
loops:  .bss    3
errors: .bss    2
counters_end:
seed:   .bss    1
wrong:  .bss    1               ; every bit that a fixed byte had wrong

; Points RIA_ADDR0 or RIA_ADDR1 at a place in XRAM. A is lost.
.macro point register, place
        lda     #<place
        sta     register
        lda     #>place
        sta     register+1
.end

; Counts an error, unless Z is set. A, X and Y are kept.
.macro count_error
        beq     equal
        inc     errors
        bne     equal
        inc     errors+1
equal:
.end

.segment CODE
reset:  lda     #1
        sta     RIA_STEP0
        sta     RIA_STEP1
        ldx     #size(counters, counters_end)-1
@clear: stz     counters,x
        dex
        bpl     @clear
        stz     seed

        point   RIA_ADDR0, FIXED
        ldx     #0
@fill:  stx     RIA_RW0         ; 0 to 255
        inx
        bne     @fill

main:   point   RIA_ADDR0, SEEDED
        ldx     #0
@write: txa
        eor     seed
        sta     RIA_RW0
        inx
        bne     @write

        point   RIA_ADDR1, SEEDED
        ldx     #0
@read:  txa
        eor     seed
        cmp     RIA_RW1
        count_error
        inx
        bne     @read

        ; Without a loop, and with one count for all, to read back to back.
        point   RIA_ADDR1, FIXED
        stz     wrong
.for byte in range(256)
        lda     RIA_RW1
        eor     #byte
        ora     wrong
        sta     wrong
.end
        lda     wrong
        count_error

        ldx     #0
@push:  txa
        eor     seed
        sta     RIA_XSTACK
        inx
        cpx     #16
        bne     @push
        ldx     #15             ; the last one pushed comes first
@pull:  txa
        eor     seed
        cmp     RIA_XSTACK
        count_error
        dex
        bpl     @pull

        inc     seed
        inc     loops
        bne     @report
        inc     loops+1
        bne     @report
        inc     loops+2
@report:
        point   RIA_ADDR0, BUS_COUNTERS
.for i in range(size(counters, counters_end))
        lda     counters+i
        sta     RIA_RW0
.end
        jmp     main
