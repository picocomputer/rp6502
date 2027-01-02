; Grows, cuts and grows again the .sav that SAVE: is a volume in, for
; test_mister.cpp, which holds the .sav to the rules of Main. It removes A.TMP,
; which frees the last clusters of the volume, so the .sav is cut back to the
; first of them. Then it writes B.TMP over the same clusters, which grows the
; .sav again. It stops at the first call that fails.

.include "test.inc"

CHUNK   = 256                   ; what one call writes
A_BYTE  = $C3
A_BYTES = 48 * 1024
B_BYTE  = $3C
B_BYTES = 20 * 1024

; Makes a file of count bytes that are all the same
.macro fill name, byte, count
        open_file name, #O_WRONLY | O_CREAT | O_TRUNC
        sta     fd
        jsr     check
        store   chunks, count // CHUNK
@chunk: ldx     #<CHUNK
        lda     #byte
@push:  sta     RIA_XSTACK
        dex
        bne     @push
        write_xstack fd
        jsr     check
        dec     chunks
        bne     @chunk
        close_file fd
        jsr     check
.end

        .org $0200
reset:  fill    "A.TMP", A_BYTE, A_BYTES
        remove  "A.TMP"
        jsr     check
        fill    "B.TMP", B_BYTE, B_BYTES
        say     "SAVGROW DONE\r\n"
        stp

check:  cpx     #$FF
        beq     :+
        rts
:       say     "\r\nSAVGROW FAILED e="
        lda     RIA_ERRNO
        jsr     puthex
        say     "\r\n"
        stp

fd:     uint8(0)
chunks: uint8(0)
