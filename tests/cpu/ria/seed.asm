; Draws one random number, keeps it in RAM, prints a line and exits with
; EXIT_CODE. The tests are of the emulator's seeds, status, and failures.

.include "test.inc"
import os
import shutil
import subprocess
from pathlib import Path

EXIT_CODE = 3

start:  call    RIA_OP_ATTR_GET, RIA_ATTR_LRAND
        sta     got
        stx     got+1
        lda     RIA_SREG
        sta     got+2
        lda     RIA_SREG+1
        sta     got+3
        say     "drew\n"
        exit    EXIT_CODE

got:    .res 4

def lrand(seed):
    """The draw that sys_random gives first after a seed, masked to 31 bits as
    the lrand attribute masks it."""
    m = 0xFFFFFFFF
    x = (seed * 1664525 + 1013904223) & m
    x = x ^ (x >> 16)
    x = (x * 0x7FEB352D) & m
    x = x ^ (x >> 15)
    x = (x * 0x846CA68B) & m
    x = x ^ (x >> 16)
    return x & 0x7FFFFFFF

def drew(emu):
    return int.from_bytes(emu["got", 4], "little")

def quoted(path):
    """A path as a script string, where a backslash would be an escape. Windows
    takes forward slashes too."""
    return f'"{Path(path).as_posix()}"'

def fails(rom, script, want, *options):
    """Runs a script in an emulator of its own, because a failure ends the run,
    and checks that its last line fails with want. Returns the status line that
    follows the failure."""
    r = subprocess.run(rp6502.Emu.command("--script", "-", *options, rom),
                       input=script + "\n", capture_output=True, text=True)
    out = [x for x in r.stderr.splitlines() if x.startswith("rp6502-emu: ")]
    line = script.count("\n") + 1
    assert (r.returncode == 1 and len(out) == 2 and
            out[0] == f"rp6502-emu: <stdin>:{line}: {want}" and
            out[1].startswith("rp6502-emu: PC=")), \
        f"{script!r} should fail with {want!r}, but the emulator exited " \
        f"{r.returncode} with {r.stderr!r}"
    return out[1]

def test_seed(rom):
    """seed sets the stream that the program draws from, before its first
    frame and before a load, and status shows it."""
    with rp6502.Emu(rom) as emu:
        emu("seed 5")
        assert emu.status()["SEED"] == 5, emu.status()
        emu("""
            wait exit
            expect exit EXIT_CODE
            expect-not exit 0
            """)
        assert drew(emu) == lrand(5), f"{drew(emu):08X} is not lrand(5)"
        # A seed can be any expression, such as one that a loop builds.
        for seed, value in ((0, 0), (4294967295, 4294967295), ("(2 + 3)", 5)):
            emu(f"""
                discard
                seed {seed}
                load {quoted(rom)}
                wait exit
                expect "drew\\n"
                """)
            assert drew(emu) == lrand(value), f"seed {seed} drew {drew(emu):08X}"

def test_seed_option(rom):
    """--seed sets the stream from the start, status shows it, a load goes on
    with it, and the script's seed replaces it."""
    # catches: an option that the first draw's own seed replaces, or that seeds
    # memory too
    with rp6502.Emu("--seed", "5", "--memseed", "7", rom) as emu:
        s = emu.status()
        assert (s["SEED"], s["MEMSEED"]) == (5, 7), s
        emu("wait exit")
        assert drew(emu) == lrand(5), f"{drew(emu):08X} is not lrand(5)"
        emu(f"load {quoted(rom)}")
        emu("wait exit")
        second = (5 * 1664525 + 1013904223) & 0xFFFFFFFF
        assert drew(emu) == lrand(second), f"{drew(emu):08X} is not the second draw"
        emu("seed 9")
        assert emu.status()["SEED"] == 9, emu.status()

def test_seed_range(rom):
    """A seed is 0 to 4294967295 on every system."""
    for seed in ("4294967296", "-1", ""):
        fails(rom, f"seed {seed}", "seed wants a number from 0 to 4294967295")

def test_leftover(rom):
    """Words after the last argument fail, so an expression with spaces is
    not cut short without a word."""
    fails(rom, "run 1 + 1", "unexpected '+'; spaces separate arguments")
    fails(rom, "seed 2 + 3", "unexpected '+'; spaces separate arguments")

def test_failure_line(rom):
    """A failure ends with the cpu, the exit code and both seeds."""
    line = fails(rom, "seed 5\nwait exit\nexpect exit 0",
                 f"exit code {EXIT_CODE}, expected 0", "--memseed", "7")
    want = f" RESB=0 EXIT={EXIT_CODE} SEED=5 MEMSEED=7 ROM="
    assert want in line and line.endswith("/seed.rp6502"), line
    # Emu gives the same fields with the error.
    try:
        with rp6502.Emu("--memseed", "7", rom) as emu:
            emu("wait exit")
            emu("expect exit 0")
    except rp6502.ScriptError as e:
        assert e.status["EXIT"] == EXIT_CODE, e.status
        assert e.status["ROM"].endswith("/seed.rp6502"), e.status
    else:
        raise AssertionError("expect exit 0 passed")

def test_exit_checks(rom):
    """expect exit checks without running frames, so it fails while the
    program runs. A stop that the script asks for is not an exit, even after
    another program exited."""
    fails(rom, "expect exit 0", "the program has not exited")
    fails(rom, "sys stop\nexpect exit 0", "the program has not exited")
    fails(rom, f"wait exit\nload {quoted(rom)}\nsys stop\nexpect exit 3",
          "the program has not exited")
    with rp6502.Emu(rom) as emu:
        emu("""
            wait exit
            sys stop
            expect exit EXIT_CODE
            """)
    line = fails(rom, "sys stop\nstatus\nwait exit 5",
                 "timed out waiting for the program to exit")
    assert " EXIT=" not in line, line

def test_discard(rom):
    """discard drops the output that no check took, one stream or all."""
    with rp6502.Emu(rom) as emu:
        emu("""
            wait exit
            discard stdout
            expect-not "drew"
            expect console "drew"
            """)
    fails(rom, "discard stdin", "discard wants stdout, stderr or console")

def test_memfill(rom):
    """status names the fill that took effect: MEMFILL for one byte, else
    MEMSEED."""
    with rp6502.Emu("--memfill", "$55", rom) as emu:
        s = emu.status()
        assert s["MEMFILL"] == 0x55 and "MEMSEED" not in s, s

def test_status(rom):
    """status names the running ROM last, so a path with spaces needs no
    quotes, and Emu.status gives the fields as a dict."""
    spaced = Path.cwd() / "a b" / "my rom.rp6502"
    spaced.parent.mkdir(exist_ok=True)
    shutil.copy(rom, spaced)
    with rp6502.Emu(rom) as emu:
        emu("seed 9")
        s = emu.status()
        assert s["SEED"] == 9 and s["RESB"] == 1 and "EXIT" not in s, s
        assert s["ROM"].endswith("/seed.rp6502"), s
        emu("wait exit")
        s = emu.status()
        assert s["EXIT"] == EXIT_CODE and s["RESB"] == 0, s
        emu(f"load {quoted(spaced)}")
        s = emu.status()
        assert s["ROM"].endswith("/a b/my rom.rp6502"), s
        assert emu("status").endswith(" ROM=" + s["ROM"])

def test_load_errors(rom):
    """A ROM that does not start gives the same message as the monitor of an
    RP6502-PICO, on the command line and from load."""
    novec = rp6502.ROM()
    novec.add_binary_data(b"\xea", 0x0200)
    novec.write("novec.rp6502")
    assets = rp6502.ROM()
    assets.add_asset("help", b"help")
    assets.write("assets.rp6502")
    r = subprocess.run(rp6502.Emu.command("--headless", "novec.rp6502"),
                       capture_output=True, text=True)
    assert (r.returncode, r.stderr) == \
        (1, "rp6502-emu: ?ROM has no reset vector\n"), r
    for name, want in (("novec.rp6502", "?ROM has no reset vector"),
                       ("assets.rp6502", "?ROM data invalid"),
                       ("missing.rp6502", "?No file")):
        fails(rom, f"wait exit\nload {quoted(os.path.abspath(name))}", want)
