; Puts the console's stderr on 1 and then EXECs fds_child.rp6502, which writes
; to 1. The exit code counts what came out wrong.

.include "test.inc"
from rp6asm import Program

; The low byte of a result, in A, that must be value.
.macro want value
        cmp     #value
        beq     @ok
        inc     wrong
@ok:
.end

.macro exec_child
        xstack_push child_argv, #size(child_argv, child_argv_end)
        ria_exec
.end

        .org $0200
reset:  isatty  #1
        want    1

; An open file on SAVE: refuses an EXEC.
        open_file "SAVE:held.dat", #O_WRONLY | O_CREAT
        sta     fd
        exec_child
        want    $FF
        close_file fd
        want    0

        open_file "CON:2", #O_RDWR
        sta     fd
        dup2    uint8(fd), #1
        want    1
        close_file fd
        isatty  #1
        want    1

        lda     wrong
        bne     failed
        exec_child
        inc     wrong           ; EXEC does not come back
failed: ria_exit uint8(wrong)

; A table, with argv[0] at 4 and then the end, and the text of argv[0].
child_argv:
        .word   4, 0
        .byte   "fds_child.rp6502", 0
child_argv_end:

wrong:  .res 1
fd:     .res 1

def fds_child(path):
    p = Program()
    p.asm("""
        .include "test.inc"

        ; Exits with 0 when all six bytes were written.
        reset:  xstack_push "child\\n"
                write_xstack #1
                sec
                sbc     #6
                sta     missing
                ria_exit uint8(missing)

        missing: .res 1
        """)
    p.write(path)

def test_exec_passes_descriptors(rom):
    # The descriptors pass through an EXEC: what the child writes to 1 is
    # stderr, because the parent put CON:2 there.
    fds_child("fds_child.rp6502")
    assert rp6502.run_rom(rom) == (b"", b"child\n", 0)
