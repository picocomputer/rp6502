; Starts another program, which a game player refuses whatever it names, and
; goes on. Two bytes in XRAM show test_load how far it got.

.include "test.inc"

        .xram
        .segment BEFORE, at=$0100, type=bss
before: .bss 1
after:  .bss 1
        .end

reset:  store   RIA_STEP0, 1
        store   RIA_ADDR0, <before
        store   RIA_ADDR0+1, >before
        store   RIA_RW0, $EE
        xstack_push args, #size(args, args_end)
        ria_exec
        store   RIA_RW0, $77    ; only after a refusal
        stp

args:   .word   4, 0            ; argv[0] is at 4, and it is the last
        .byte   "exec_target.rp6502", 0
args_end:
