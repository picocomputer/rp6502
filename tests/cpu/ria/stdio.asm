; Writes "err" to stderr and copies stdin to stdout. At the end of stdin it
; writes "eof" and exits with EXIT_CODE. Tests in tests/host/emu run it too.

.include "test.inc"
import subprocess

EXIT_CODE = 3

start:  push    "err\n"
        call    RIA_OP_WRITE_XSTACK, 2

next:   push    word(1)                 ; one byte
        call    RIA_OP_READ_XSTACK, 0
        tax
        beq     ended
        lda     RIA_XSTACK
        sta     RIA_XSTACK
        call    RIA_OP_WRITE_XSTACK, 1
        bra     next

ended:  push    "eof\n"
        call    RIA_OP_WRITE_XSTACK, 1
        exit    EXIT_CODE

def test_stdio(rom):
    """stdin, stdout and stderr on pipes."""
    r = subprocess.run(rp6502.Emu.command("--headless", "--phi2", "0", rom),
                       input="a\rbb\r", capture_output=True, text=True, timeout=60)
    # src/core/com/console.c ends each line of stdin with a newline, whether a
    # carriage return or a line feed ended it in the input.
    assert r.stdout == "a\nbb\neof\n", f"stdout was {r.stdout!r}"
    assert r.stderr == "err\n", f"stderr was {r.stderr!r}"
    assert r.returncode == EXIT_CODE, f"the exit code was {r.returncode}"
