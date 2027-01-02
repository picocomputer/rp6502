; Writes ok to the file fe.sav on SAVE:, for test_load.

.include "test.inc"

reset:  open_file "SAVE:fe.sav", #O_WRONLY | O_CREAT | O_TRUNC
        sta     fd
        xstack_push "ok"
        write_xstack fd
        close_file fd
        stp

fd:     uint8(0)
