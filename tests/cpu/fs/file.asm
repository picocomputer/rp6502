; Writes a file on SAVE:, then reads it back and shows what it read.
; tests/host/pocket/test_psleep.cpp runs it. Its first call must be the open
; for writing, because the test saves the machine as that call comes.

.include "test.inc"

        * = $0200
start:  push    "SAVE:T.DAT"
        call    RIA_OP_OPEN, O_WRONLY | O_CREAT | O_TRUNC
        sta     fd
        push    "pocket file ok\r\n"
        call_on fd, RIA_OP_WRITE_XSTACK
        call_on fd, RIA_OP_CLOSE

        push    "SAVE:T.DAT"
        call    RIA_OP_OPEN, O_RDONLY
        sta     fd
        push    <64, >64        ; more than the file has
        call_on fd, RIA_OP_READ_XSTACK
        tax                     ; how many bytes it read
        beq     close
show:   lda     RIA_XSTACK
        jsr     putc
        dex
        bne     show
close:  call_on fd, RIA_OP_CLOSE
        halt

fd:     .res 1
