; Reads 0 bytes from stdin, and keeps what the read returned. A read that
; waited for a line would never get to done.

.include "test.inc"

        * = $0200
done:   .res 1
ret:    .res 2

        * = $0300
start:  stz     RIA_XSTACK
        stz     RIA_XSTACK
        call    RIA_OP_READ_XSTACK, 0
        sta     ret
        stx     ret+1
        store   done, 1
        halt
