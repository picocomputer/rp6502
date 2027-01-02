; Reads its asset over and over through ROM:, while a machine sleeps and wakes,
; or is reset (test_mister.cpp). Each line of the asset has the letter A on
; it, and a pass that finds another letter at the start says so. There is a dot
; for every 256 passes, and a line for every 4096.

.include "test.inc"

MARK    = 4                     ; the letters at the start of a line
CHUNK   = 64

.asset "song"
        .byte   [f"AAAA asset line {i:02d} AAAA\r\n" for i in range(24)]
.end

        .org $0200
reset:  open_file "ROM:song", #O_RDONLY
        sta     fd
        cmp     #$FF
        bne     opened
        say     "ASSET OPEN FAILED e="
        jsr     show_errno
        stp
opened: say     "probe A reading ROM:song\r\n"

more:   f_lseek #0, #SEEK_SET, fd
        read_xstack #MARK, fd
        cpx     #$FF
        bne     read
        say     "\r\nREAD FAILED e="
        jsr     show_errno
        jmp     more
read:   cmp     #MARK
        beq     whole
        xstack_drop
        say     "\r\nSHORT HEAD\r\n"
        jmp     more

whole:  lda     RIA_XSTACK
        sta     letter
        xstack_drop
        lda     letter
        cmp     last
        beq     rest
        sta     last
        say     "\r\n*** ASSET NOW READS "
        lda     letter
        jsr     putc
        say     " (built A) ***\r\n"

rest:   read_xstack #CHUNK, fd
        cpx     #$FF
        beq     tick
        tax
        beq     tick            ; the end of the asset
:       lda     RIA_XSTACK
        dex
        bne     :-
        bra     rest

tick:   inc     passes
        jne     more
        lda     #'.'
        jsr     putc
        inc     passes+1
        lda     passes+1
        and     #$0F
        jne     more
        say     "\r\n"
        lda     letter
        jsr     putc
        say     " ok\r\n"
        jmp     more

show_errno:
        lda     RIA_ERRNO
        jsr     puthex
        say     "\r\n"
        rts

fd:     uint8(0)
letter: .byte 0                 ; what this pass read
last:   .byte 'A'
passes: uint16(0)
