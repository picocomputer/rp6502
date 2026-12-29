; A game with one save, SAVE:/x. It reads the save, or writes it when there
; is none.
;
; The tests are of SAVE: in the shipped emulator, from its command line: the
; volume is a .sav beside the ROM, or the file that --save-file names. What
; SAVE: does as a drive is tests/cpu/fs/test_save.c's.

.include "test.inc"

        * = $0200
start:  push    "SAVE:/x"
        call    RIA_OP_OPEN, O_RDONLY
        sta     fd
        cpx     #0
        bne     write           ; -1: no save yet

        push    <8, >8
        call_on fd, RIA_OP_READ_XSTACK
        say     "read "
        lda     RIA_XSTACK
        jsr     putc
        lda     RIA_XSTACK
        jsr     putc
        say     "\r\n"
        exit    0

write:  jsr     result
        say     " open\r\n"
        stz     RIA_ERRNO       ; the open left its error here
        push    "SAVE:/x"
        call    RIA_OP_OPEN, O_WRONLY | O_CREAT | O_TRUNC
        sta     fd
        push    "hi"
        call_on fd, RIA_OP_WRITE_XSTACK
        jsr     result
        say     " write\r\n"
        call_on fd, RIA_OP_CLOSE
        jsr     result
        say     " close\r\n"
        exit    0

; What a call returned, X then A, and errno, in hex.
result: pha
        txa
        jsr     puthex
        pla
        jsr     puthex
        lda     #' '
        jsr     putc
        lda     RIA_ERRNO
        jmp     puthex

fd:     .res 1

import shutil
import subprocess
from pathlib import Path

def writes(emu):
    emu(r"""
        wait "FFFF "
        wait " open\r\n"
        wait "0002 00 write\r\n0000 00 close\r\n"
        wait exit
        expect exit 0
        """)

; ctest gives this test no --save-file (NO_SAVE_FILE).
def test_savedrive(rom):
    here = Path("sav").resolve()
    shutil.rmtree(here, ignore_errors=True)
    here.mkdir()

    # Game.RP6502's volume is Game.sav beside it.
    game = str(shutil.copy(rom, here / "Game.RP6502"))
    sav = here / "Game.sav"
    with rp6502.Emu(game) as emu:
        writes(emu)
    saved = sav.read_bytes()
    assert saved and len(saved) % 512 == 0 and b"hi" in saved, f"Game.sav holds {len(saved)} bytes"

    # What one run writes the next reads.
    with rp6502.Emu(game) as emu:
        emu(r"""
            wait "read hi\r\n"
            wait exit
            expect exit 0
            """)

    # --save-file names the volume, away from the ROM, and Game.sav is left
    # as it was.
    named = here / "named" / "Other.sav"
    named.parent.mkdir()
    with rp6502.Emu("--save-file", str(named), game) as emu:
        writes(emu)
    assert sav.read_bytes() == saved, "--save-file wrote Game.sav"
    assert b"hi" in named.read_bytes(), "Other.sav holds no save"

    # A .sav that is no volume stops the start, and is left as it was.
    bad = here / "Bad.sav"
    bad.write_bytes(b"high score 1000\n")
    r = subprocess.run(
        rp6502.Emu.command("--headless", str(shutil.copy(rom, here / "Bad.rp6502"))),
        capture_output=True, text=True)
    assert (r.returncode, r.stderr) == (1, "rp6502-emu: ?Save file invalid\n"), r
    assert bad.read_bytes() == b"high score 1000\n", "Bad.sav was written"

def test_savetwo(rom):
    # A test's first emulator keeps SAVE: in the test's save.sav. A second one
    # started while the first runs gets save_1.sav beside it, deleted first: a
    # .sav left there that is no volume would stop its start. Each SAVE:
    # starts empty.
    Path("save_1.sav").write_bytes(b"high score 1000\n")
    with rp6502.Emu(rom) as first:
        writes(first)
        with rp6502.Emu(rom) as second:
            writes(second)
    for name in ("save.sav", "save_1.sav"):
        assert b"hi" in Path(name).read_bytes(), f"{name} holds no save"
