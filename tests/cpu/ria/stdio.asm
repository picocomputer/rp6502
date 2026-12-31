; Writes "err" to stderr and copies stdin to stdout. At the end of stdin it
; writes "eof" and exits with EXIT_CODE. Tests in tests/host/emu run it too.

.include "test.inc"

EXIT_CODE = 3

start:  xstack_push "err\n"
        write_xstack #2

more:   read_xstack #1, #0      ; one byte
        tax
        beq     ended
        write_xstack #1         ; the byte that the read left on XSTACK
        bra     more

ended:  xstack_push "eof\n"
        write_xstack #1
        ria_exit #EXIT_CODE

def test_stdio(rom):
    """stdin, stdout and stderr on pipes."""
    # src/core/com/console.c ends each line of stdin with a newline, whether a
    # carriage return or a line feed ended it in the input.
    assert rp6502.run_rom(rom, input=b"a\rbb\r") == (b"a\nbb\neof\n", b"err\n", EXIT_CODE)
