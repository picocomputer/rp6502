; Shows how a card's files open on a Pocket. A person copies the ROM to a card
; that has the file t2.bin (src/host/pocket/README.md). L0, L1 and L2 are the
; file number and the length of t2.bin, of n2.bin, which it makes, and of
; t2.bin once more, after an open cut it to nothing. FF is a failure.

.include "test.inc"

; The file number and the length of a file: L0=03/0100
.macro show_length tag, name
        push    name, 0
        call    RIA_OP_OPEN, O_RDONLY
        sta     fd
        say     tag
        lda     fd
        jsr     puthex
        say     "/"
        push    SEEK_END, 0, 0, 0, 0
        call_on fd, RIA_OP_LSEEK
        pha
        txa
        jsr     puthex
        pla
        jsr     puthex
        say     "\r\n"
        jsr     close
.end

; Opens a file and shows its number: N=03
.macro show_open tag, name, flags
        push    name, 0
        call    RIA_OP_OPEN, flags
        sta     fd
        say     tag
        lda     fd
        jsr     puthex
        say     "\r\n"
        jsr     close
.end

        * = $0200
start:  show_length "L0=", "t2.bin"
        show_open   "N=", "n2.bin", O_WRONLY | O_CREAT
        show_length "L1=", "n2.bin"
        show_open   "T=", "t2.bin", O_WRONLY | O_TRUNC
        show_length "L2=", "t2.bin"
        say         "DONE\r\n"
        stp

close:  lda     fd
        cmp     #$FF
        beq     @done
        call_on fd, RIA_OP_CLOSE
@done:  rts

fd:     .res 1
