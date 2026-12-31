; EXIT stops the 6502 before it runs another instruction, so the ! is never
; sent. The C runtimes count on this: neither spins after it. For
; test_exitop.cpp.

.include "test.inc"

start:  store   RIA_TX, 'A'
        store   RIA_OP, ria_exit.op
        store   RIA_TX, '!'
        stp
