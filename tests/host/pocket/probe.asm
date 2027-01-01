; Shows how a card's files open on a Pocket. A person copies the ROM to a card
; that has the file t2.bin (src/host/pocket/README.md). L0, L1 and L2 are the
; file number and the length of t2.bin, of n2.bin, which it makes, and of
; t2.bin once more, after an open cut it to nothing. FF is a failure.

.include "test.inc"

; The file number and the length of a file: L0=03/0100
.macro show_length tag, name
        open_file name, #O_RDONLY
        sta     fd
        say     tag
        lda     fd
        jsr     puthex
        say     "/"
        f_lseek #0, #SEEK_END, fd
        pha
        txa
        jsr     puthex
        pla
        jsr     puthex
        say     "\r\n"
        jsr     close_fd
.end

; The file number that an open before it returned: N=03
.macro show_number tag
        sta     fd
        say     tag
        lda     fd
        jsr     puthex
        say     "\r\n"
        jsr     close_fd
.end

        .org $0200
reset:  show_length "L0=", "t2.bin"
        open_file   "n2.bin", #O_WRONLY | O_CREAT
        show_number "N="
        show_length "L1=", "n2.bin"
        open_file   "t2.bin", #O_WRONLY | O_TRUNC
        show_number "T="
        show_length "L2=", "t2.bin"
        say         "DONE\r\n"
        stp

close_fd:
        lda     fd
        cmp     #$FF
        beq     @done
        close_file fd
@done:  rts

fd:     .uint8 0
