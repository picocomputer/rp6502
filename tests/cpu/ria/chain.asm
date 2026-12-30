; A launcher. The first time, it makes itself the launcher and EXECs
; child.rp6502. When that ends, the launcher is started again, and prints the
; exit code. Each time, it prints its argv[0] first.

.include "test.inc"
import contextlib, os, shutil
from rp6asm import Program

CHILD = "child.rp6502"

        * = $0200
start:  say     "launcher "
        argv                    ; a table of four bytes and argv[0]
        ldx     #4
table:  lda     RIA_XSTACK
        dex
        bne     table
name:   lda     RIA_XSTACK
        beq     named
        jsr     putc
        bra     name
named:  say     "\n"

        ria_attr_get #RIA_ATTR_LAUNCHER
        tax
        beq     first
        say     "back "
        ria_attr_get #RIA_ATTR_EXIT_CODE
        pha
        txa                     ; both bytes, high first
        jsr     puthex
        pla
        jsr     puthex
        say     "\n"
        ria_exit #0

first:  ria_attr_set #1, #RIA_ATTR_LAUNCHER
        xstack_push child_argv, #size(child_argv, child_argv_end)
        ria_exec
        ria_exit #1

; The child's argv: where its two texts are, a 0, and the texts.
child_argv:
        .word   @path - child_argv, @arg - child_argv, 0
@path:  .byte   CHILD, 0
@arg:   .byte   "exec", 0
child_argv_end:

def child(path):
    """With an argv[1], it EXECs itself without one. Then it exits with 7."""
    p = Program()
    p.asm("""
        .include "../../lib/test.inc"

        start:  argv
                lda     RIA_XSTACK      ; where argv[0] is
                lda     RIA_XSTACK
                lda     RIA_XSTACK      ; where argv[1] is, 0 if there is none
                ora     RIA_XSTACK
                bne     again
                say     "child\\n"
                ria_exit #7

        again:  xstack_drop
                say     "child exec\\n"
                xstack_push own_argv, #size(own_argv, own_argv_end)
                ria_exec
                ria_exit #1

        own_argv:
                .word   4, 0
                .byte   "child.rp6502", 0
        own_argv_end:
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
    with contextlib.chdir(folder):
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
    with contextlib.chdir(folder), rp6502.Emu("exits7.rp6502") as emu:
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
    with contextlib.chdir(folder), rp6502.Emu(rom) as emu:
        emu(r"""
            # A break ends the launcher chain: the launcher does not come back.
            wait "waiting\n"
            sys break
            run 10
            expect-not "back"
            """)
