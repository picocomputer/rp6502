; Writes old! at the start of a file and new! further on. Then it reads and
; shows four bytes at the start, four further on, and the first four again.
; test_pfile runs it.

.include "test.inc"

FURTHER = $2000

        * = $0200
start:  push    "twice.dat", 0
        call    RIA_OP_OPEN, O_WRONLY | O_CREAT | O_TRUNC
        sta     fd
        push    "old!"
        call_on fd, RIA_OP_WRITE_XSTACK
        push    SEEK_SET, <FURTHER, >FURTHER, 0, 0
        call_on fd, RIA_OP_LSEEK
        push    "new!"
        call_on fd, RIA_OP_WRITE_XSTACK
        call_on fd, RIA_OP_CLOSE

        push    "twice.dat", 0
        call    RIA_OP_OPEN, O_RDONLY
        sta     fd
        jsr     show
        push    SEEK_SET, <FURTHER, >FURTHER, 0, 0
        call_on fd, RIA_OP_LSEEK
        jsr     show
        push    SEEK_SET, 0, 0, 0, 0
        call_on fd, RIA_OP_LSEEK
        jsr     show
        say     "\r\n"
        stp

; The next four bytes of the file to the console
show:   push    4, 0
        call_on fd, RIA_OP_READ_XSTACK
        ldx     #4
:       lda     RIA_XSTACK
        jsr     putc
        dex
        bne     :-
        rts

fd:     .res 1
