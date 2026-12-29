; A launcher. The first time, it makes itself the launcher and EXECs
; child.rp6502. When that ends, the launcher is started again, and prints the
; exit code. Each time, it prints its argv[0] first.

.include "test.inc"
import os, shutil
from contextlib import chdir
from rp6asm import Program

CHILD = "child.rp6502"

        * = $0200
start:  say     "launcher "
        call    RIA_OP_ARGV     ; a table of four bytes and argv[0]
        ldx     #4
table:  lda     RIA_XSTACK
        dex
        bne     table
name:   lda     RIA_XSTACK
        beq     named
        jsr     putc
        bra     name
named:  say     "\n"

        call    RIA_OP_ATTR_GET, RIA_ATTR_LAUNCHER
        tax
        beq     first
        say     "back "
        call    RIA_OP_ATTR_GET, RIA_ATTR_EXIT_CODE
        pha
        txa                     ; both bytes, high first
        jsr     puthex
        pla
        jsr     puthex
        say     "\n"
        exit    0

first:  push    word(1), word(0)
        call    RIA_OP_ATTR_SET, RIA_ATTR_LAUNCHER
; The child's argv: where its two texts are, a 0, and the texts.
        push    word(6), word(6 + len(CHILD) + 1), word(0), CHILD, 0, "exec", 0
        call    RIA_OP_EXEC
        exit    1

def child(path):
    """With an argv[1], it EXECs itself without one. Then it exits with 7."""
    p = Program()
    p.asm("""
        .include "../../lib/test.inc"

        start:  call    RIA_OP_ARGV
                lda     RIA_XSTACK      ; where argv[0] is
                lda     RIA_XSTACK
                lda     RIA_XSTACK      ; where argv[1] is, 0 if there is none
                ora     RIA_XSTACK
                bne     again
                say     "child\\n"
                exit    7

        again:  call    RIA_OP_DROP_XSTACK
                say     "child exec\\n"
                push    word(4), word(0), "child.rp6502", 0
                call    RIA_OP_EXEC
                exit    1
        """)
    p.write(path)

def waiter(path):
    p = Program()
    p.asm("""
        .include "../../lib/test.inc"

        start:  say     "waiting\\n"
                halt
        """)
    p.write(path)

def test_chain(rom):
    folder = os.path.dirname(rom)
    child(os.path.join(folder, "child.rp6502"))
    waiter(os.path.join(folder, "waiter.rp6502"))
    with chdir(folder):
        with rp6502.Emu(rom) as emu:
            emu(r"""
                # The child runs itself once more and exits with 7. Then the
                # launcher is back.
                wait "launcher "
                wait "/chain.rp6502\nchild exec\nchild\nlauncher "
                wait "/chain.rp6502\nback 0007\n"
                wait exit
                expect exit 0
                run 10
                expect-not "launcher"

                # Loaded by a relative path, it has its absolute one when it
                # comes back.
                load "chain.rp6502"
                wait "launcher "
                wait "/chain.rp6502\nchild exec\nchild\nlauncher "
                wait "/chain.rp6502\nback 0007\n"
                wait exit
                expect exit 0
                """)

        # A folder with such a name is for POSIX only, as in the libretro
        # core's test.
        if os.name == "nt":
            return
        os.mkdir("日本")
        shutil.copy(rom, "日本/launcher.rp6502")
        with rp6502.Emu(os.path.join(folder, "日本/launcher.rp6502")) as emu:
            emu(r"""
                # No drive path can name the folder, because the code page has
                # none of its characters. So the launcher is the null drive's
                # ROM, and it comes back by its ":name".
                wait "launcher :launcher.rp6502\nchild exec\nchild\nlauncher :launcher.rp6502\nback 0007\n"
                wait exit
                expect exit 0

                # A ROM loaded from a drive leaves the machine with no ROM on
                # no drive, so its savestate names none.
                load "waiter.rp6502"
                wait "waiting\n"
                state save "nodrive.state"
                """)
        with rp6502.Emu("waiter.rp6502") as emu:
            emu(r"""
                # That savestate loads where the ROM started from its drive and
                # no ROM on no drive ever was.
                wait "waiting\n"
                state load "nodrive.state"
                run 10
                """)

def test_chain_quit(rom):
    folder = os.path.dirname(rom)
    child(os.path.join(folder, "exits7.rp6502"))
    # Here the launcher's child is the waiter.
    waiter(os.path.join(folder, "child.rp6502"))
    with chdir(folder), rp6502.Emu("exits7.rp6502") as emu:
        emu(r"""
            # Alt-F4 in a launcher's child exits it as exit(-1), and the
            # launcher is back with the code, 65535, not the 7 of the ROM that
            # exited before. In the launcher itself, Alt-F4 is an ordinary key.
            wait exit
            expect exit 7
            load "chain.rp6502"
            wait "waiting\n"
            key f4+alt
            wait "back FFFF\n"
            wait exit
            expect exit 0
            """)

def test_chain_break(rom):
    folder = os.path.dirname(rom)
    # Here the launcher's child is the waiter.
    waiter(os.path.join(folder, "child.rp6502"))
    with chdir(folder), rp6502.Emu(rom) as emu:
        emu(r"""
            # A break ends the launcher chain: the launcher does not come back.
            wait "waiting\n"
            sys break
            run 10
            expect-not "back"
            """)
