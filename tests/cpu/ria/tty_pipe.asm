; Copies TTY: to stdout a byte at a time, up to a period. Then it exits with 7,
; or with 9 if there was a SIGINT.

.include "test.inc"
import subprocess

start:  open_file "TTY:", #O_RDONLY
        sta     fd

poll:   read_xstack #1, fd      ; one byte
        tax
        beq     poll            ; nothing has come yet
        lda     RIA_XSTACK
        sta     char
        sta     RIA_XSTACK
        write_xstack #1
        lda     char
        cmp     #'.'
        bne     poll

        close_file fd
        ria_attr_get #RIA_ATTR_SIGINT
        tax
        bne     sigint
        ria_exit #7
sigint: ria_exit #9

fd:     .res 1
char:   .res 1

def test_tty_pipe(rom):
    # stdin on a pipe is a stream, where $03 is an ordinary byte and no Ctrl-C.
    text = "raw \x03 bytes."
    r = subprocess.run(rp6502.Emu.command("--headless", "--phi2", "0", rom),
                       input=text, capture_output=True, text=True, timeout=60)
    assert r.stdout == text, f"stdout was {r.stdout!r}"
    assert r.returncode == 7, f"the exit code was {r.returncode}"
