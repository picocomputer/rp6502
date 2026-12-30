; Fills a small canvas, plays a note on the left, prints LINES lines, copies
; stdin to stdout, writes "err" to stderr and exits with EXIT_CODE. The tests
; are of the class Emu of rp6502.py.

.include "test.inc"
import os, sys
from unittest import mock

LINES, EXIT_CODE = 30, 3

.xram
pixels: .res 40 * 240, $55      ; stripes, 1 bit for each pixel
        .align 2
config: .byte 0, 0              ; does not repeat across or down
        .word 0, 0              ; its place on the canvas
        .word 320, 240          ; its size
        .word pixels, $FFFF     ; the built-in palette
        .align 2
psg:    .res 64
.end

        * = $0300
start:  xreg    1, 0, 0, 1              ; the 320x240 canvas
        xreg    1, 0, 1, 3, 0, config   ; mode 3 with 2 colors
        xreg    0, 1, 0, psg
        store   RIA_ADDR0, <psg         ; it takes what is written after xreg
        store   RIA_ADDR0+1, >psg
        store   RIA_STEP0, 1
        ldx     #0
:       lda     note,x
        sta     RIA_RW0
        inx
        cpx     #7
        bne     :-
        ldx     #LINES
line:   lda     #'l'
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

note:   .word   440 * 3         ; the frequency, in hertz times 3
        .byte   $80, $00, $00   ; the duty, and the loudest volume
        .byte   $00, $83        ; a sine; the gate, with the pan at the left

def test_emu_run(rom):
    """Emu.run gives the bytes of the program, and ends one that takes too long."""
    ran = rp6502.Emu.run(rom, input=b"a\nb\n")
    assert ran == (b"l\r\n" * LINES + b"a\nb\n", b"err\n", EXIT_CODE), ran
    # catches: an option that is both in Emu.run and in the arguments of the test
    with mock.patch.object(sys, "argv", [*sys.argv, "--phi2", "8000"]):
        assert rp6502.Emu.run(rom).code == EXIT_CODE
    try:
        rp6502.Emu.run(rom, timeout=0)
    except rp6502.ScriptError as e:
        assert str(e) == "the program did not exit in 0 seconds", e
    else:
        raise AssertionError("no time was enough")

def test_emu_fails(rom):
    """A line that is to fail, and what its error holds."""
    with rp6502.Emu(rom) as emu:
        emu("run 20")
        error = emu.fails("seed 2 + 3")
        assert error.reason == "unexpected '+'; spaces separate arguments", error.reason
        assert error.status["RESB"] == 1, error.status
        # catches: a message with all that the program printed
        assert error.output.count("l\n") == LINES, error.output
        first, status, more, *last = str(error).split("\n")
        assert first == "seed 2 + 3: " + error.reason and status.startswith("PC="), first
        assert more.startswith("[") and set(last) <= {"l", ""} and len(last) == 20, str(error)
        # catches: a broken pipe in place of an error
        try:
            emu("run 1")
        except rp6502.ScriptError as e:
            assert str(e).endswith("run 1: the emulator has exited"), e
        else:
            raise AssertionError("a line ran after the end")
    try:
        with rp6502.Emu(rom) as emu:
            emu.fails("run 1")
    except AssertionError as e:
        assert str(e) == "run 1: this did not fail", e
    else:
        raise AssertionError("run 1 failed")

def test_emu_unset(rom):
    """No emulator, or one that is not there, is a ScriptError of one line."""
    for path, want in ((None, "RP6502_EMU, the path of the emulator, is not set"),
                       ("no/emu", "RP6502_EMU is no/emu: ")):
        with mock.patch.dict(os.environ):
            del os.environ["RP6502_EMU"]
            if path:
                os.environ["RP6502_EMU"] = path
            for start in lambda: rp6502.Emu(rom), lambda: rp6502.Emu.run(rom):
                try:
                    start()
                except rp6502.ScriptError as e:
                    assert str(e).startswith(want) and "\n" not in str(e), e
                else:
                    raise AssertionError("it started")

def test_emu_shot(emu):
    """The picture is the canvas, a stripe to each pixel."""
    emu("run 20")
    picture = emu.shot()
    assert (picture.width, picture.height) == (320, 240)
    black, white = picture[0, 0], picture[1, 0]
    assert black == (0, 0, 0) and min(white) > 128, (black, white)
    assert picture[318, 239] == black and picture[319, 239] == white
    assert picture.pixels == (bytes(black) + bytes(white)) * (160 * 240)
    assert picture == emu.shot()
    try:
        picture[320, 0]
    except IndexError:
        pass
    else:
        raise AssertionError("a pixel beside the picture")
    emu("""
        sys stop
        run 1
        """)
    stopped = emu.shot()
    assert (stopped.width, stopped.height) == (640, 480) and stopped != picture

def test_emu_wav(emu):
    """The sound is the note, on the left only."""
    emu("run 5")
    sound = emu.wav(12)
    assert sound.rate == 48000 and len(sound.left) == len(sound.right), sound.rate
    assert abs(len(sound.left) - 12 * 800) < 2, len(sound.left)
    assert not any(sound.right), "a note at the left is on the right"
    assert len(sound.peaks()) == 12 and min(sound.peaks()) > 2048, sound.peaks()
    assert 439 < sound.hertz() < 441, sound.hertz()
    emu("""
        poke xbus.uint8(psg+6) 0
        run 2
        """)
    silence = emu.wav()
    assert silence.peaks() == [0] and silence.hertz() == 0
