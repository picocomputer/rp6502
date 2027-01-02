; Writes a file on SAVE:, then reads it back and shows what it read.
; tests/host/pocket/test_psleep.cpp runs it. Its first call must be the open
; for writing, because the test saves the machine as that call comes.

.include "test.inc"

        .org $0200
reset:  open_file "SAVE:T.DAT", #O_WRONLY | O_CREAT | O_TRUNC
        sta     fd
        xstack_push "pocket file ok\r\n"
        write_xstack fd
        close_file fd

        open_file "SAVE:T.DAT", #O_RDONLY
        sta     fd
        read_xstack #100, fd    ; more than the file has
        tax                     ; how many bytes it read
        beq     done
show:   lda     RIA_XSTACK
        jsr     putc
        dex
        bne     show
done:   close_file fd
        halt

fd:     uint8  0
