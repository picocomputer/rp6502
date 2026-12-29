; Writes ok to the file fe.sav on SAVE:, for test_load.

.include "test.inc"

start:  push    "SAVE:fe.sav", 0
        call    RIA_OP_OPEN, O_WRONLY | O_CREAT | O_TRUNC
        sta     fd
        push    "ok"
        call_on fd, RIA_OP_WRITE_XSTACK
        call_on fd, RIA_OP_CLOSE
        stp

fd:     .res 1
