; Draws one random number, keeps it in RAM, prints a line and exits with
; EXIT_CODE. The tests are of the emulator's seeds, status, and failures.

.include "test.inc"
import os
import shutil
import subprocess
from pathlib import Path

EXIT_CODE = 3

reset:  ria_attr_get #RIA_ATTR_LRAND
        sta     got
        stx     got+1
        lda     RIA_SREG
        sta     got+2
        lda     RIA_SREG+1
        sta     got+3
        say     "drew\n"
        ria_exit #EXIT_CODE

got:    .uint32 0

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
    return emu("uint32(got)")

def quoted(path):
    """A path as a script string, where a backslash would be an escape. Windows
    takes forward slashes too."""
    return f'"{Path(path).as_posix()}"'

def reason(emu, line):
    """Why a line fails."""
    try:
        return f"{line} gives {emu(line)}"
    except rp6502.ScriptError as e:
        return e.reason

def test_seed(rom):
    """.status.seed sets the stream that the program draws from, before its
    first frame and before a load."""
    with rp6502.Emu(rom) as emu:
        emu("""
            .status.seed = 5
            expect .status.seed == 5
            wait .status.exit == EXIT_CODE
            """)
        assert drew(emu) == lrand(5), f"{drew(emu):08X} is not lrand(5)"
        # A seed can be any expression, such as one that a loop builds.
        for seed, value in ((0, 0), (4294967295, 4294967295), ("(2 + 3)", 5)):
            emu(f"""
                .stdout = ""
                .status.seed = {seed}
                load {quoted(rom)}
                wait not .status.running
                expect "drew\\n"
                """)
            assert drew(emu) == lrand(value), f"seed {seed} drew {drew(emu):08X}"

def test_seed_option(rom):
    """--seed sets the stream from the start, .status shows it, a load goes on
    with it, and the script's seed replaces it."""
    # catches: an option that the first draw's own seed replaces, or that seeds
    # memory too
    with rp6502.Emu("--seed", "5", "--memseed", "7", rom) as emu:
        emu("""
            expect .status.seed == 5
            expect .status.memseed == 7
            wait not .status.running
            """)
        assert drew(emu) == lrand(5), f"{drew(emu):08X} is not lrand(5)"
        emu(f"load {quoted(rom)}\nwait not .status.running")
        second = (5 * 1664525 + 1013904223) & 0xFFFFFFFF
        assert drew(emu) == lrand(second), f"{drew(emu):08X} is not the second draw"
        emu("""
            .status.seed = 9
            expect .status.seed == 9
            """)

def test_seed_range(emu):
    """A seed is 0 to 4294967295 on every system."""
    for seed in ("4294967296", "-1"):
        assert reason(emu, f".status.seed = {seed}") == f"status.seed must be in range(0, 4294967296), not {seed}"
    assert reason(emu, ".status.seed =") == "expected a value after '='"

def test_leftover(emu):
    """Words after the last argument fail, and an expression with spaces is
    not cut short."""
    assert reason(emu, "run 1 1") == "invalid syntax: '1'"
    assert reason(emu, ".status.seed = 2 3") == "invalid syntax: '3'"
    assert emu(".status.seed = 2 + 3\n.status.seed") == 5

def test_failure_line(rom):
    """A failure ends with the cpu, the exit code and both seeds."""
    Path("game.txt").write_text(".status.seed = 5\nwait not .status.running\nexpect .status.exit == 0\n")
    r = subprocess.run(rp6502.Emu.command("--script", "game.txt", "--memseed", "7", rom),
                       capture_output=True, text=True)
    failure, line = r.stderr.splitlines()
    assert r.returncode == 1
    assert failure == f"game.txt:3: expected .status.exit == 0, got {EXIT_CODE} == 0", failure
    assert line.startswith("PC=")
    want = f" RESB=0 EXIT={EXIT_CODE} SEED=5 MEMSEED=7 ROM="
    assert want in line and line.endswith("/seed.rp6502"), line
    # Emu gives the same line with the error.
    with rp6502.Emu("--memseed", "7", "--seed", "5", rom) as emu:
        try:
            emu("wait not .status.running\nexpect .status.exit == 0")
        except rp6502.ScriptError as e:
            assert want in str(e).splitlines()[1], e
        else:
            raise AssertionError("the exit code is 0")

def test_exit_checks(rom):
    """.status.exit is None while the program runs. A stop that the script asks
    for is not an exit, even after another program exited, and it leaves the
    exit of a program that ended before it."""
    with rp6502.Emu(rom) as emu:
        assert reason(emu, "expect .status.exit == 0") == "expected .status.exit == 0, got None == 0"
        emu("""
            stop
            expect .status.exit == None
            """)
        assert reason(emu, "wait .status.exit != None within 5") == \
            "wait .status.exit != None timed out after 5 frames, got None != None"
    with rp6502.Emu(rom) as emu:
        emu(f"""
            wait .status.exit == EXIT_CODE
            stop
            expect .status.exit == EXIT_CODE
            load {quoted(rom)}
            stop
            expect .status.exit == None
            """)

def test_discard(rom):
    """An empty text drops the output that no check took, of one stream."""
    with rp6502.Emu(rom) as emu:
        emu("""
            wait not .status.running
            .stdout = ""
            expect .stdout == ""
            expect "drew" in .console
            """)

def test_memfill(rom):
    """.status tells the fill that took effect: memfill for one byte, else
    memseed."""
    with rp6502.Emu("--memfill", "$55", rom) as emu:
        emu("""
            expect .status.memfill == $55
            expect .status.memseed == None
            """)

def test_status(rom):
    """.status.running and .status.rom, the program that runs."""
    spaced = Path.cwd() / "a b" / "my rom.rp6502"
    spaced.parent.mkdir(exist_ok=True)
    shutil.copy(rom, spaced)
    with rp6502.Emu(rom) as emu:
        emu("""
            expect .status.running
            expect .status.rom[-12:] == "/seed.rp6502"
            wait .status.exit == EXIT_CODE
            expect not .status.running
            """)
        emu(f"""
            load {quoted(spaced)}
            expect .status.rom[-18:] == "/a b/my rom.rp6502"
            """)

def test_load_errors(rom):
    """A ROM that does not start gives the same message as the monitor of an
    RP6502-PICO, on the command line and from load."""
    novec = rp6502.ROM()
    novec.add_binary_data(b"\xea", 0x0200)
    novec.write("novec.rp6502")
    assets = rp6502.ROM()
    assets.add_asset("help", b"help")
    assets.write("assets.rp6502")
    ran = rp6502.run_rom("novec.rp6502")
    assert (ran.code, ran.stderr) == (1, b"rp6502-emu: ?ROM has no reset vector\n")
    with rp6502.Emu(rom) as emu:
        emu("wait not .status.running")
        for name, want in (("novec.rp6502", "ROM has no reset vector"),
                           ("assets.rp6502", "ROM data invalid"),
                           ("missing.rp6502", "no file")):
            path = quoted(os.path.abspath(name))
            assert reason(emu, f"load {path}") == f"cannot load '{path[1:-1]}': {want}"
