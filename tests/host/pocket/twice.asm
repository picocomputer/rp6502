; Writes old! at the start of a file and new! further on. Then it reads and
; shows four bytes at the start, four further on, and the first four again.
; test_pfile runs it.

.include "test.inc"

FURTHER = $2000

        .org $0200
reset:  open_file "twice.dat", #O_WRONLY | O_CREAT | O_TRUNC
        sta     fd
        xstack_push "old!"
        write_xstack fd
        f_lseek #FURTHER, #SEEK_SET, fd
        xstack_push "new!"
        write_xstack fd
        close_file fd

        open_file "twice.dat", #O_RDONLY
        sta     fd
        jsr     show
        f_lseek #FURTHER, #SEEK_SET, fd
        jsr     show
        f_lseek #0, #SEEK_SET, fd
        jsr     show
        say     "\r\n"
        stp

; The next four bytes of the file to the console
show:   read_xstack #4, fd
        ldx     #4
:       lda     RIA_XSTACK
        jsr     putc
        dex
        bne     :-
        rts

fd:     uint8(0)
