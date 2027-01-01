; Shows words for the console's mouse to select and echoes each byte that it
; reads, so a paste shows after them. tests/host/libretro/test_pointer.c runs
; it, and writes to leave, which is at $0200, to make it leave the console.

.include "test.inc"

.weak
PACED   = 0                     ; 1: at 1200 baud, so the words take several frames
.end

        .org $0200
leave:  .uint8 0

        .org $0300
reset:
.if PACED
        say     "\x1b[;3*r"     ; DECSCS: the console's speed
.end
        say     "select these words"
wait:   bit     RIA_READY
        bvc     idle
        lda     RIA_RX
        jsr     putc
idle:   lda     leave
        beq     wait
        xreg    1, 0, 0, 1      ; the 320x240 canvas, with no mode on it
        halt
