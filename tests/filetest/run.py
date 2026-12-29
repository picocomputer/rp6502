#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""Runs filetest.rp6502 on a machine, reads what it prints and judges it
against expect.py. README.md has the details.

  run.py judge  --machine M LOG
  run.py emu    [--emu PATH] [--drive SAVE:|host]... [-- <emulator args>]
  run.py pico   [-c FILE | -d DEV [-k KEY] [--paced]] [--dir MSC0:/]
  run.py pocket [--socket PATH] [--again TARGET]... [--repeat N]
  run.py mister [-d mister:HOST] --rbf PATH

Run it through src/core/build.py, which gives it build, rp6502 and the
assembler to import:

  python3 src/core/build.py tests/filetest/run.py emu --emu build/.../rp6502-emu

It exits with 0 when every check passed or was known, 1 when one failed,
and 2 when the machine could not be reached or the ROM never finished.
"""

import argparse
import os
import re
import select
import socket
import subprocess
import sys
import time
from pathlib import Path

import expect
from rp6asm import Program

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
# The ROM's source has the names of its tests and files.
SOURCE = Program(ROOT / "tests/lib")
SOURCE.source((HERE / "filetest.asm").read_text(encoding="utf-8"), HERE / "filetest.asm")
TESTS = SOURCE.value("names")()
ROM_NAME = "filetest.rp6502"

LINE = re.compile(r"^FILETEST (\S+) (PASS|FAIL got=(\S+) want=(\S+)|SKIP (.*))$")
BEGIN = re.compile(r"^FILETEST BEGIN (\d+) target=(.*) drive=(\S*) cwd=(.*)$")
DONE = re.compile(r"^FILETEST DONE pass=(\d+) fail=(\d+) skip=(\d+)$")
AGAIN = "FILETEST AGAIN?"
# A control sequence (ESC [, its parameters and its final byte), any other
# escape sequence (ESC, its intermediates and its final byte), and SO and
# SI, as ECMA-48 forms them: the title screen leaves all of these before
# a ROM's first line.
ESCAPE = re.compile(r"\x1b(\[[0-?]*[ -/]*[@-~]|[ -/]*[0-~])|[\x0e\x0f]")


class Unreachable(Exception):
    """The machine could not be reached, or the ROM never finished."""


# ---- reading what the ROM printed -----------------------------------------

class Run:
    """One run of the checks on one target, BEGIN to DONE."""

    def __init__(self, match):
        self.version = int(match[1])
        self.target, self.drive, self.cwd = match[2], match[3], match[4]
        self.checks = {}   # name: (status, got, want, reason)
        self.order = []
        self.dupes = []
        self.done = None   # (pass, fail, skip)
        self.seconds = None


def clean(text):
    """The console's text as lines. A terminal reset, ESC c, starts a new
    line: what the screen showed before it, such as the title screen,
    is gone."""
    return ESCAPE.sub("", text.replace("\x1bc", "\n")).replace("\r", "")


def parse(text):
    """The runs in <text>, a capture of the console, and its FILETEST lines
    outside any run, from BEGIN to DONE, but AGAIN?: a run whose BEGIN was
    lost or garbled, or whose start the capture missed, leaves its lines
    there. A line that does not start with FILETEST is the console's own
    and is ignored."""
    runs, strays = [], []
    run = None
    for line in clean(text).split("\n"):
        line = line.rstrip()
        m = BEGIN.match(line)
        if m:
            run = Run(m)
            runs.append(run)
            continue
        if run is None or run.done is not None:
            if line.startswith("FILETEST") and line != AGAIN:
                strays.append(line)
            continue
        m = DONE.match(line)
        if m:
            run.done = tuple(int(n) for n in m.groups())
            continue
        m = LINE.match(line)
        if m:
            name = m[1]
            if m[2] == "PASS":
                entry = ("PASS", None, None, None)
            elif m[2].startswith("FAIL"):
                entry = ("FAIL", m[3], m[4], None)
            else:
                entry = ("SKIP", None, None, m[5])
            if name in run.checks:
                run.dupes.append(name)
            else:
                run.order.append(name)
            run.checks[name] = entry
    return runs, strays


def matches(token, got):
    return token == got or (token == "ok=*" and got.startswith("ok="))


def judge(machine, run, verbose=False, exit_code=None, out=print):
    """Prints a line for each check of <run> and a summary, and returns
    True when the run passed: every check passed or was known, none is
    missing, and the ROM's counts agree with its lines."""
    names = TESTS
    kind = expect.kind_of(machine, run.drive)
    problems = []
    if run.version != SOURCE.value("FORMAT"):
        problems.append(f"the ROM prints format {run.version}, the runner reads "
                        f"{SOURCE.value('FORMAT')}: rebuild the ROM")
    if kind is None:
        out(f"filetest {machine} {run.drive}: the machine has no such drive in expect.py")
        return False
    entries = expect.table(machine, kind)
    for name in entries:
        if name not in names:
            problems.append(f"expect.py names {name}, which the ROM does not have")

    verdicts = {}

    def verdict(name):
        if name in verdicts:
            return verdicts[name]
        if name not in run.checks:
            verdicts[name] = ("MISSING", "")
            return verdicts[name]
        status, got, want, reason = run.checks[name]
        entry = entries.get(name)
        why = f" ({entry[1]})" if entry and verbose else ""
        if status == "PASS":
            v = ("STALE", f"passes, but expect.py has {entry[0]}{why}") if entry \
                else ("PASS", "")
        elif status == "FAIL":
            detail = f"got={got} want={want}"
            v = ("KNOWN", detail + why) if entry and matches(entry[0], got) \
                else ("FAIL", detail)
        else:
            needs = reason[len("needs "):] if reason.startswith("needs ") else None
            if entry and entry[0] == "SKIP":
                v = ("KNOWN", "SKIP " + reason + why)
            elif needs and needs in names and verdict(needs)[0] == "KNOWN":
                v = ("KNOWN", f"SKIP needs {needs}")
            else:
                v = ("FAIL", "SKIP " + reason)
        verdicts[name] = v
        return v

    for name in run.order:
        if name not in names:
            verdicts[name] = ("FAIL", "not a check of this runner: rebuild the ROM")
    for name in names:
        verdict(name)
    for name in run.dupes:
        problems.append(f"{name} printed twice")

    count = {"PASS": 0, "KNOWN": 0, "FAIL": 0, "STALE": 0, "MISSING": 0}
    for name in names + [n for n in run.order if n not in names]:
        v, detail = verdicts[name]
        count[v] += 1
        out(f"{name} {v}" + (f" {detail}" if detail else ""))

    if run.done is None:
        problems.append("no DONE line: the ROM stopped or the capture ended")
    else:
        lines = [s for s, _, _, _ in run.checks.values()]
        said = dict(zip(("PASS", "FAIL", "SKIP"), run.done))
        for status in ("PASS", "FAIL", "SKIP"):
            if lines.count(status) != said[status]:
                problems.append(f"the ROM counts {said[status]} {status}, its lines "
                                f"{lines.count(status)}: console bytes were lost")
        if exit_code is not None and exit_code != (1 if run.done[1] else 0):
            problems.append(f"exit code {exit_code} with {run.done[1]} failed")
    for text in problems:
        out(f"problem: {text}")

    bad = count["FAIL"] + count["STALE"] + count["MISSING"]
    took = f" in {run.seconds:.1f} s" if run.seconds is not None else ""
    out(f"filetest {machine} {run.drive} {count['PASS']} pass, {count['KNOWN']} known, "
        f"{bad} fail{took}")
    return not bad and not problems


def judge_all(machine, runs, verbose, exit_codes=None, strays=(), lost=(),
              faults=(), loads=()):
    """Judges each run. <strays> are the capture's lines outside any run,
    and <lost> what else says that a run is missing from it; either makes
    the capture incomplete, which is 2, as a run with no DONE is. <faults>
    are failures the runner found itself, which are 1. <loads> are the
    load_line()s of a machine whose one load holds several runs."""
    ok = not faults
    for i, run in enumerate(runs):
        code = exit_codes[i] if exit_codes else None
        ok = judge(machine, run, verbose, code) and ok
    for line in loads:
        print(line)
    problems = list(lost)
    if strays:
        problems.append(f"{len(strays)} FILETEST lines outside any run, the first "
                        f"{strays[0]!r}: a BEGIN was lost or the capture started late")
    if not runs:
        problems.append("no run in the capture")
    for text in list(faults) + problems:
        print(f"filetest: problem: {text}")
    if problems or any(r.done is None for r in runs):
        return 2
    return 0 if ok else 1


def block_problems(runs, target=None):
    """What is missing from the runs between two AGAIN? lines: one run on
    <target>, or for a default load or an empty line, one in the working
    directory and, when that is not on SAVE:, one on SAVE:."""
    if target is not None:
        if len(runs) != 1:
            return [f"missing run: {len(runs)} runs for {target}, not 1"]
        return []
    if not runs:
        return ["missing run: none before AGAIN?"]
    home = runs[0].cwd.split(":")[0].upper() + ":"
    want = [home] + ([] if home == "SAVE:" else ["SAVE:"])
    got = [r.drive.upper() for r in runs]
    if got != want:
        return [f"missing run: runs on {' '.join(got)}, not {' '.join(want)}"]
    return []


def load_line(machine, what, runs, seconds):
    """The time of one load, <what>, which ran <runs>. The ROM's lines carry
    no time, so a load that holds several runs, or that loads the ROM first,
    has its time once, not on each run."""
    n = len(runs)
    return (f"filetest {machine}: {what}, {n} run{'' if n == 1 else 's'}, "
            f"in {seconds:.1f} s")


def save_log(path, text):
    if path:
        Path(path).parent.mkdir(parents=True, exist_ok=True)
        Path(path).write_text(text, encoding="utf-8")


def default_rom(args):
    if args.rom:
        return Path(args.rom)
    roms = os.environ.get("RP6502_ROMS")
    if not roms:
        raise SystemExit("run.py: name the ROM with --rom or set $RP6502_ROMS")
    return Path(roms) / ROM_NAME


# ---- judge ----------------------------------------------------------------

def cmd_judge(args):
    if not args.machine:
        raise SystemExit("run.py judge: --machine is required")
    text = Path(args.log_in).read_text(encoding="utf-8", errors="replace")
    runs, strays = parse(text)
    return judge_all(args.machine, runs, args.verbose, strays=strays)


# ---- emu: the desktop emulator --------------------------------------------

def host_machine():
    if sys.platform == "win32":
        return "sokol-windows"
    if sys.platform == "darwin":
        return "sokol-macos"
    return "sokol-linux"


def emu_target(drive, work):
    """The ROM's argument for <drive>, as the emulator names it, and the
    host folder it runs in, or None. For host it is the folder work/host,
    emptied, then given what a run stopped half way would have left, a
    read-only file among it, which the ROM must delete before it starts."""
    if drive.upper() == "SAVE:":
        return "SAVE:", None
    if drive != "host":
        return drive, None
    folder = work / "host"
    if folder.exists():
        for path in sorted(folder.rglob("*"), reverse=True):
            os.chmod(path, 0o700)
            path.rmdir() if path.is_dir() else path.unlink()
    base = folder / SOURCE.value("BASE")
    sub = base / SOURCE.value("SUBDIR")
    sub.mkdir(parents=True)
    file_a = base / SOURCE.value("FILE_A")
    for path in (file_a, base / SOURCE.value("FILE_C"), sub / SOURCE.value("SUBFILE")):
        path.write_bytes(b"left by a stopped run\n")
    os.chmod(file_a, 0o400)
    folder = folder.resolve()
    if os.name == "nt":
        return folder.as_posix(), folder
    return "FS:" + folder.as_posix(), folder


def cmd_emu(args):
    emu = args.emu or os.environ.get("RP6502_EMU")
    if not emu:
        raise SystemExit("run.py emu: name the emulator with --emu or set $RP6502_EMU")
    rom = default_rom(args)
    machine = args.machine or host_machine()
    extra = list(args.rest)
    if extra[:1] == ["--"]:
        extra = extra[1:]
    work = Path(args.work) if args.work else rom.parent.parent / "filetest"
    work.mkdir(parents=True, exist_ok=True)
    if "--save-file" not in extra:
        # A fresh SAVE: each time; ctest gives each test its own.
        sav = work / "save.sav"
        if sav.exists():
            sav.unlink()
        extra += ["--save-file", str(sav)]
    runs, codes, strays, lost, faults, text = [], [], [], [], [], ""
    for drive in args.drive or ["SAVE:", "host"]:
        target, folder = emu_target(drive, work)
        cmd = [emu, str(rom), "--headless", "--phi2", "0"] + extra + ["--", target]
        start = time.monotonic()
        try:
            result = subprocess.run(cmd, stdin=subprocess.DEVNULL, capture_output=True,
                                    timeout=args.timeout or 30)
            out, code = result.stdout, result.returncode
            if result.stderr:
                sys.stderr.write(result.stderr.decode("utf-8", "replace"))
        except subprocess.TimeoutExpired as e:
            out, code = e.stdout or b"", None
            lost.append(f"{' '.join(cmd)}: no exit in {args.timeout or 30} s")
        seconds = time.monotonic() - start
        out = out.decode("utf-8", "replace")
        text += out
        got, stray = parse(out)
        strays += stray
        if not got and code is not None:
            lost.append(f"{' '.join(cmd)} exited {code} and printed no run")
        for run in got:
            run.seconds = seconds
        runs += got
        codes += [code] * len(got)
        if folder and code is not None:
            left = sorted(p.relative_to(folder).as_posix() for p in folder.rglob("*"))
            if left:
                faults.append(f"{target} still holds {' '.join(left)}")
    save_log(args.log, text)
    return judge_all(machine, runs, args.verbose, codes, strays, lost, faults)


# ---- reading a console ----------------------------------------------------

class Reader:
    """Collects a console's lines. <pump> returns what arrived, b"" for
    nothing yet; it raises Unreachable when the console has gone."""

    def __init__(self, pump, echo=False):
        self.pump = pump
        self.text = ""
        self.buf = b""
        self.echo = echo

    def until(self, want, timeout, start=None):
        """Reads until a line equal to <want> arrives after <start> (the end
        of what was read before), or raises Unreachable after <timeout>
        seconds without it."""
        start = len(self.text) if start is None else start
        end = time.monotonic() + timeout
        while True:
            tail = clean(self.text[start:])
            if any(line.rstrip() == want for line in tail.split("\n")[:-1]):
                return
            if time.monotonic() > end:
                raise Unreachable(f"no {want!r} within {timeout:.0f} s")
            got = self.pump()
            if got:
                self.buf += got
                text = self.buf.decode("utf-8", "replace")
                self.buf = b""
                self.text += text
                if self.echo:
                    sys.stdout.write(text)
                    sys.stdout.flush()


# ---- pico: an RP6502-PICO through its console -----------------------------

def cmd_pico(args):
    import build
    device, key = args.device, args.key
    if args.config:
        d, k = build.settings(args.config)
        device, key = device or d, key or k
    rom = default_rom(args)
    machine = args.machine or "pico"
    try:
        board = build.Board(device, key, args.paced)
    except (OSError, RuntimeError, TimeoutError) as e:
        print(f"filetest: no console on {device or 'the default device'}: {e}")
        return 2
    drive = args.dir.split(":")[0].upper()
    drive = "MSC" + drive if drive.isdigit() else drive
    text, loads, uploaded = "", [], False
    try:
        board.wait_for_drive(drive)
        board.command(f"CD {args.dir}")
        uploaded = True
        board.upload(rom, ROM_NAME)
        unlink(board, "filetest.sav")
        for target in (args.dir, "SAVE:"):
            start = time.monotonic()
            board.load(ROM_NAME, [target])
            lines = []
            for line in board.lines(args.timeout or 15):
                if line is None:
                    break
                lines.append(line)
                if DONE.match(line):
                    break
            text += "\n".join(lines) + "\n"
            loads.append(load_line(machine, f"the load on {target}",
                                   parse("\n".join(lines))[0],
                                   time.monotonic() - start))
            if not lines or not DONE.match(lines[-1]):
                board.stop()
                raise Unreachable(f"no DONE on {target}")
            # The program exits; the monitor's prompt comes back.
            board.command("STATUS")
    except (OSError, RuntimeError, TimeoutError, Unreachable) as e:
        save_log(args.log, text)
        print(f"filetest: {e}")
        return 2
    finally:
        # The ROM and its .sav go however the runs ended.
        if uploaded:
            unlink(board, ROM_NAME)
            unlink(board, "filetest.sav")
        board.close()
    save_log(args.log, text)
    runs, strays = parse(text)
    return judge_all(machine, runs, args.verbose, strays=strays, loads=loads)


def unlink(board, name):
    """UNLINK of <name>; a console that has gone or a file that is not
    there is left as it is, so it never hides why a run ended."""
    try:
        board.command(f"UNLINK {name}")
    except (OSError, RuntimeError, TimeoutError):
        pass


# ---- pocket: an Analogue Pocket through its link-port console -------------

def cmd_pocket(args):
    import build
    path = args.socket or build.dcon.default_socket("pocket")
    machine = args.machine or "pocket"
    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    try:
        sock.connect(path)
    except OSError as e:
        print(f"filetest: no dcon.py serve at {path} ({e.strerror}).\n"
              "  Start it: python3 src/core/dcon.py -d pocket --paced serve")
        return 2

    def pump():
        if not select.select([sock], [], [], 0.05)[0]:
            return b""
        got = sock.recv(4096)
        if not got:
            raise Unreachable("the dcon.py serve went away")
        return got

    reader = Reader(pump, echo=args.verbose)
    runs, strays, lost, loads = [], [], [], []

    def block(text, target=None, seconds=None):
        got, stray = parse(text)
        if seconds is not None:
            loads.append(load_line(machine, f"the line {target or ''!r}", got, seconds))
        runs.extend(got)
        strays.extend(stray)
        lost.extend(block_problems(got, target))

    try:
        print("filetest: waiting for the ROM; write it with pocketcard.py and start it "
              "from the core (src/host/pocket/link/README.md)", flush=True)
        reader.until(AGAIN, args.wait)
        # The person's load has no time of its own; each line sent does.
        block(reader.text)
        for target in list(args.again) + [None] * args.repeat:
            begin = len(reader.text)
            start = time.monotonic()
            sock.sendall((target or "").encode("ascii") + b"\r")
            reader.until(AGAIN, args.timeout or 60, begin)
            block(reader.text[begin:], target, time.monotonic() - start)
    except Unreachable as e:
        save_log(args.log, reader.text)
        print(f"filetest: {e}")
        return 2
    finally:
        sock.close()
    save_log(args.log, reader.text)
    return judge_all(machine, runs, args.verbose, strays=strays, lost=lost,
                     loads=loads)


# ---- mister: a MiSTer through its debug console, over ssh -----------------

MISTER_GAMES = "/media/fat/games/RP6502"
MISTER_SAV = "/media/fat/saves/RP6502/filetest.sav"
MISTER_MGL = f"{MISTER_GAMES}/filetest.mgl"


def mgl(rbf):
    """The .mgl that loads the core <rbf> with the ROM in file slot 1
    (CONF_STR's FS1)."""
    rel = rbf
    if rel.startswith("/media/fat/"):
        rel = rel[len("/media/fat/"):]
    rel = re.sub(r"(_\d{8})?\.rbf$", "", rel)
    return ("<mistergamedescription>\n"
            f"\t<rbf>{rel}</rbf>\n"
            f'\t<file delay="1" type="f" index="1" path="{ROM_NAME}"/>\n'
            "</mistergamedescription>\n")


def cmd_mister(args):
    import build
    dcon = build.dcon
    rom = default_rom(args)
    machine = args.machine or "mister"
    kind, _, host = args.device.partition(":")
    if kind != "mister":
        print(f"filetest: {args.device} is not a MiSTer")
        return 2
    host = host or "MiSTer"
    ssh = dcon.ssh_command(host)

    def remote(command, data=None, timeout=30):
        result = subprocess.run(ssh + [command], input=data, capture_output=True,
                                timeout=timeout)
        if result.returncode:
            raise Unreachable(f"ssh {host} {command!r}: "
                              + result.stderr.decode("utf-8", "replace").strip())
        return result.stdout

    def notice(text):
        if args.verbose:
            print(f"filetest: dcon: {text}", flush=True)

    def console():
        """The debug console, paced, once the core's firmware has made its
        block: a MiSTer on another core, or with none since its power on,
        loads the core first."""
        end = time.monotonic() + 60
        loaded = False
        while True:
            dev = dcon.Device(dcon.MisterTransport(host, MISTER_MGL), True, notice)
            try:
                dev.open()
                return dev
            except (RuntimeError, dcon.LinkError) as e:
                if time.monotonic() > end:
                    raise Unreachable(f"no debug console on {host}: {e}; is "
                                      "boot.rom built with RP6502_CONSOLE_DEBUG?")
            if not loaded:
                remote(f"echo load_core {MISTER_MGL} > /dev/MiSTer_cmd")
                loaded = True

    dev = reader = None
    runs, strays, lost, loads, text = [], [], [], [], ""
    try:
        remote(f"mkdir -p {MISTER_GAMES} && cat > {MISTER_GAMES}/{ROM_NAME}",
               rom.read_bytes())
        remote(f"cat > {MISTER_MGL}", mgl(args.rbf).encode("ascii"))
        remote(f"rm -f {MISTER_SAV}")
        dev = console()

        def pump():
            got = dev.read(4096, timeout=0.05)
            if not got and dev.error:
                raise Unreachable(f"the debug console stopped: {dev.error}")
            return got

        reader = Reader(pump, echo=args.verbose)
        # Paced, so the load from the core's start on is captured whole.
        end = time.monotonic() + 5
        while not dev.status.paced():
            if time.monotonic() > end:
                raise Unreachable("the debug console was not paced")
            time.sleep(0.02)
        dev.flush_read_bufs()
        start = time.monotonic()
        dev.reset()
        reader.until(AGAIN, args.timeout or 36)
        seconds = time.monotonic() - start
        dev.write(b"q\r")
        text = reader.text
        runs, strays = parse(text)
        lost = block_problems(runs)
        loads = [load_line(machine, "the core's load", runs, seconds)]
    except (OSError, RuntimeError, subprocess.TimeoutExpired, Unreachable) as e:
        save_log(args.log, reader.text if reader else text)
        print(f"filetest: {e}")
        return 2
    finally:
        if dev:
            dev.close()
        try:
            remote(f"rm -f {MISTER_GAMES}/{ROM_NAME} {MISTER_MGL} {MISTER_SAV}")
        except (OSError, subprocess.TimeoutExpired, Unreachable):
            pass
    save_log(args.log, text)
    return judge_all(machine, runs, args.verbose, strays=strays, lost=lost,
                     loads=loads)


# ---- the command line -----------------------------------------------------

def parser():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="mode", required=True)

    def common(p):
        p.add_argument("--rom", metavar="FILE",
                       help=f"the ROM (default $RP6502_ROMS/{ROM_NAME})")
        p.add_argument("--log", metavar="FILE", help="write what the ROM printed here")
        p.add_argument("--timeout", type=float, metavar="S",
                       help="seconds to wait for a run to finish")
        p.add_argument("--machine", choices=sorted(expect.MACHINES),
                       help="whose expectations to judge by (default: the mode's)")
        p.add_argument("-v", "--verbose", action="store_true",
                       help="print the reason of each known difference, and the console")

    p = sub.add_parser("judge", help="judge a capture that a C or Verilator test wrote")
    common(p)
    p.add_argument("log_in", metavar="LOG", help="the capture")

    p = sub.add_parser("emu", help="the desktop emulator, headless")
    common(p)
    p.add_argument("--emu", metavar="PATH", help="rp6502-emu (default $RP6502_EMU)")
    p.add_argument("--work", metavar="DIR",
                   help="the folder for SAVE:'s save.sav and the host drive's run "
                        "(default filetest/ beside the ROM's folder)")
    p.add_argument("--drive", action="append", metavar="D",
                   help="SAVE: or host, the emulator's own drive; repeatable "
                        "(default both)")
    p.add_argument("rest", nargs=argparse.REMAINDER,
                   help="-- and the emulator's own options, such as --save-file")

    p = sub.add_parser("pico", help="an RP6502-PICO through its console")
    common(p)
    p.add_argument("-c", "--config", metavar="FILE",
                   help="the settings file of rp6502.py, for the device and the key")
    p.add_argument("-d", "--device", metavar="DEV",
                   help="the serial port, the telnet console's address, or "
                        "probe[:SERIAL] for the debug console on a probe")
    p.add_argument("--paced", action="store_true",
                   help="hold the machine to the debug console's reads, so nothing "
                        "is dropped")
    p.add_argument("-k", "--key", metavar="KEY", help="the telnet passkey")
    p.add_argument("--dir", default="MSC0:/", metavar="DIR",
                   help="the folder for the ROM and the target (default MSC0:/)")

    p = sub.add_parser("pocket", help="an Analogue Pocket through dcon.py -d pocket serve")
    common(p)
    p.add_argument("--socket", metavar="PATH",
                   help="the serve's socket (default dcon.py's for -d pocket)")
    p.add_argument("--wait", type=float, default=600, metavar="S",
                   help="seconds to wait for the person to start the ROM (default 600)")
    p.add_argument("--again", action="append", default=[], metavar="TARGET",
                   help="then run on TARGET too; repeatable")
    p.add_argument("--repeat", type=int, default=0, metavar="N",
                   help="then run the default targets N more times")

    p = sub.add_parser("mister", help="a MiSTer through its debug console, over ssh")
    common(p)
    p.add_argument("-d", "--device", default="mister", metavar="DEV",
                   help="mister[:HOST], as src/core/dcon.py takes it; SSHPASS "
                        "set has sshpass give ssh the password")
    p.add_argument("--rbf", required=True, metavar="PATH",
                   help="the core's .rbf on the card, such as _RP6502dev/RP6502.rbf")
    return ap


def main(argv=None):
    args = parser().parse_args(argv)
    if args.mode == "judge":
        return cmd_judge(args)
    return {"emu": cmd_emu, "pico": cmd_pico, "pocket": cmd_pocket,
            "mister": cmd_mister}[args.mode](args)


if __name__ == "__main__":
    sys.exit(main())
