; Puts the console's stderr on 1 and then EXECs fds_child.rp6502, which writes
; to 1. The exit code counts what came out wrong.

.include "test.inc"
import os, subprocess
from rp6asm import Program

; The low byte of a result, in A, that must be value.
.macro want value
        cmp     #value
        beq     @ok
        inc     wrong
@ok:
.end

; argv is a table, with argv[0] at 4 and then the end, and the text of argv[0].
.macro exec_child
        push    word(4), word(0), "fds_child.rp6502", 0
        call    RIA_OP_EXEC
.end

        * = $0200
start:  call    RIA_OP_ISATTY, 1
        want    1

; An open file on SAVE: refuses an EXEC.
        push    "SAVE:held.dat", 0
        call    RIA_OP_OPEN, O_WRONLY | O_CREAT
        sta     fd
        exec_child
        want    $FF
        call_on fd, RIA_OP_CLOSE
        want    0

        push    "CON:2", 0
        call    RIA_OP_OPEN, O_RDWR
        sta     fd
        stz     RIA_XSTACK
        sta     RIA_XSTACK
        call    RIA_OP_DUP2, 1
        want    1
        call_on fd, RIA_OP_CLOSE
        call    RIA_OP_ISATTY, 1
        want    1

        lda     wrong
        bne     failed
        exec_child
        inc     wrong           ; EXEC does not come back
failed: stz     RIA_X
        call_on wrong, RIA_OP_EXIT

wrong:  .res 1
fd:     .res 1

def fds_child(path):
    p = Program()
    p.asm("""
        .include "../../lib/test.inc"

        ; Exits with 0 when all six bytes were written.
        start:  push    "child\\n"
                call    RIA_OP_WRITE_XSTACK, 1
                sec
                sbc     #6
                sta     RIA_A
                stz     RIA_X
                call    RIA_OP_EXIT
        """)
    p.write(path)

def test_exec_passes_descriptors(rom):
    # The descriptors pass through an EXEC: what the child writes to 1 is
    # stderr, because the parent put CON:2 there.
    folder = os.path.dirname(rom)
    fds_child(os.path.join(folder, "fds_child.rp6502"))
    r = subprocess.run(rp6502.Emu.command("--headless", "--phi2", "0", rom),
                       capture_output=True, text=True, timeout=60, cwd=folder)
    for name, got, want in (("stdout", r.stdout, ""),
                            ("stderr", r.stderr, "child\n"),
                            ("exit code", r.returncode, 0)):
        assert got == want, f"{name} {got!r}, expected {want!r}"
