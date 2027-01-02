; Prints LINES lines of a BEL, copies stdin to stdout, writes "err" to stderr and exits
; with EXIT_CODE. The tests are of the class Emu and of run_rom of rp6502.py.

.include "test.inc"
import errno, os, sys
from unittest import mock

LINES, EXIT_CODE = 30, 3

        .org $0300
reset:  ldx     #LINES
line:   lda     #7
        jsr     putc
        lda     #13
        jsr     putc
        lda     #10
        jsr     putc
        dex
        bne     line

more:   read_xstack #1, #0      ; one byte
        tax
        beq     ended
        write_xstack #1         ; the byte that the read left on XSTACK
        bra     more
ended:  xstack_push "err\n"
        write_xstack #2
        ria_exit #EXIT_CODE

def error_of(call):
    """The ScriptError that a call raises."""
    try:
        call()
    except rp6502.ScriptError as e:
        return e
    raise AssertionError("this did not fail")

def test_run_rom(rom):
    """The bytes of the program, and the end of one that takes too long."""
    ran = rp6502.run_rom(rom, input=b"a\nb\n")
    assert ran == (b"\a\r\n" * LINES + b"a\nb\n", b"err\n", EXIT_CODE), ran
    # catches: an option that is both in run_rom and in the arguments of the test
    with mock.patch.object(sys, "argv", [*sys.argv, "--phi2", "8000"]):
        assert rp6502.run_rom(rom).code == EXIT_CODE
    error = error_of(lambda: rp6502.run_rom(rom, timeout=0))
    assert str(error) == "the program timed out after 0 seconds" and error.reason == "", error

def test_emu_answers(emu):
    """The answer is a Python value, and that of the last line."""
    for line, want in (
        ("run 20", None), ("1 == 1", True), ("0xFFFFFFFFFFFFFFFF", 2**64 - 1), ("[1, -2]", [1, -2]),
        (r'"\"é\\\n"', '"é\\\n'), ("val(reset, uint8 * 2)", [0xA2, LINES]), ("status.exit", None),
        ("", None), ("  # 5", None), ("5\n\n    # 6\n", 5), ("5\n6", 6),
    ):
        got = emu(line)
        assert got == want and type(got) is type(want), line
    status = emu("status")
    assert status["running"] is True and status["rom"].endswith("emu_class.rp6502"), status
    assert emu.sym["reset"] == emu("reset + 0") == reset

def test_emu_fails(emu):
    """What the error of a line holds. The emulator goes on after it."""
    emu("run 20")
    error = error_of(lambda: emu("""
        # catches: the place of the call, or of the line after it
        expect val(reset, uint8) == 7
        expect 1
        """))
    assert error.reason == "expected val(reset, uint8) == 7, got 162 == 7", error.reason
    first, status, *last = str(error).split("\n")
    where, _, message = first.partition(": error: ")
    path, _, line = where.rpartition(":")
    source = file("emu_class.asm").decode().splitlines()
    assert path.endswith("emu_class.asm") and source[int(line) - 1].strip() == "expect val(reset, uint8) == 7", first
    assert message == error.reason, first
    s = emu("status")
    assert status.startswith(f"PC=${s['pc']:04X} A=${s['a']:02X} ") and status.endswith(f" ROM={s['rom']}"), status
    # catches: a message with all that the program printed, one that uses it up,
    # or one with control characters, which can clear the terminal that shows it
    assert last == [r"\x07"] * 20, last
    assert emu("stdout") == "\a\r\n" * LINES

def test_emu_ends(rom):
    """An emulator that is gone is an error of one line."""
    emu = rp6502.Emu(rom)
    emu._proc.kill()
    emu._proc.wait()
    error = error_of(lambda: emu("run 1"))
    assert str(error).endswith(": error: the emulator has exited") and error.reason == "", error
    assert str(error_of(emu.close)).startswith("the emulator exited with code "), error

def test_emu_unset(rom):
    """No emulator, or one that is not there, is a ScriptError of one line."""
    for path, want in ((None, "environment variable 'RP6502_EMU' is not set"),
                       ("no/emu", f"{os.strerror(errno.ENOENT)}: 'no/emu'")):
        with mock.patch.dict(os.environ):
            del os.environ["RP6502_EMU"]
            if path:
                os.environ["RP6502_EMU"] = path
            for begin in rp6502.Emu, rp6502.run_rom:
                error = error_of(lambda: begin(rom))
                assert str(error).startswith(want) and "\n" not in str(error), error
