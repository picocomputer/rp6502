; Starts another program, which a game player refuses whatever it names, and
; goes on. Two bytes in XRAM show test_load how far it got.

.include "test.inc"

        .xram
        * = $0100
before: .bss 1
after:  .bss 1
        .end

start:  store   RIA_STEP0, 1
        store   RIA_ADDR0, <before
        store   RIA_ADDR0+1, >before
        store   RIA_RW0, $EE
        push    4, 0, 0, 0, "exec_target.rp6502", 0     ; argv[0] is at 4
        call    RIA_OP_EXEC
        store   RIA_RW0, $77    ; only after a refusal
        stp
