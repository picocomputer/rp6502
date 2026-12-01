#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""Hardware tests of a MiSTer's debug console, run on a real MiSTer over
ssh, with a boot.rom built with RP6502_CONSOLE_DEBUG. README.md describes
the rig and each test.

  hil.py [-d mister:HOST] install RBF   puts hil-dcon.rp6502 and
                                        hil-dcon.mgl, which loads RBF and
                                        it, on the MiSTer's card
  hil.py [-d mister:HOST] [test...]

The tests start the program themselves: a reset loads hil-dcon.mgl, the
core again and hil-dcon with it. With SSHPASS set, sshpass gives ssh the
password, as dcon.py does."""

import argparse
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "src" / "core"))
sys.path.insert(0, str(HERE.parent / "pico"))
sys.dont_write_bytecode = True

import build  # noqa: E402
import dcon_remote  # noqa: E402
import roms  # noqa: E402

dcon = build.dcon
DONE = b"done\r\n"
ROM = "/media/fat/games/RP6502/hil-dcon.rp6502"
MGL = "/media/fat/hil-dcon.mgl"
# A reload of the core and its boot.rom, then the MGL's delay before the
# ROM, take a few seconds.
START_S = 20


class Fail(Exception):
    pass


def ssh_put(host, path, data):
    """Writes data to path on the MiSTer."""
    subprocess.run(dcon.ssh_command(host) + [f"cat > {path}"], input=data,
                   check=True)


def take(dev, until, timeout=30):
    """The output up to and with `until`."""
    got, end = b"", time.monotonic() + timeout
    while until not in got:
        if time.monotonic() > end:
            raise Fail(f"no {until!r} after {timeout} s; {len(got)} bytes, "
                       f"the last {got[-60:]!r}")
        got += dev.read(4096, timeout=0.05)
    return got


def quiet(dev, seconds=0.5):
    """Reads until the console has been quiet for `seconds`."""
    while dev.read(4096, timeout=seconds):
        pass


def set_paced(dev, paced):
    dev.set_paced(paced)
    end = time.monotonic() + 3
    while bool(dev.status.paced()) != paced:
        if time.monotonic() > end:
            raise Fail(f"pacing {paced} did not take")
        time.sleep(0.02)


def restart(dev, paced):
    """The core loaded again, and hil-dcon with it, the console as asked.
    Returns the dropped count and the releases before it, and the output
    since."""
    set_paced(dev, paced)
    quiet(dev)
    boot, dropped, releases = dev.status.boot, dev.dropped(), dev.releases
    dev.reset()
    got, end = b"", time.monotonic() + START_S
    while dev.status.boot == boot:
        if time.monotonic() > end:
            raise Fail("the core did not start again")
        got += dev.read(4096, timeout=0.05)
    return dropped, releases, got


def test_link(dev):
    """The proxy on the MiSTer answers: a status line with the rings' sizes,
    pacing asked for and given up again, and typed bytes, which the
    firmware takes from the input ring as the console has room: the
    status line's credit comes back whole."""
    s = dev.status
    print(f"boot {s.boot}, rings {s.out_size} and {s.in_size}, {s.dropped} dropped",
          flush=True)
    for paced in (True, False):
        set_paced(dev, paced)
    got = dev.status.in_got
    dev.write(b"0123456789abcdef")
    end = time.monotonic() + 5
    while (dev.status.in_got - got) & 0xFFFFFFFF < 16 or \
            dev.status.in_room != dev.status.in_size - 1:
        if time.monotonic() > end:
            raise Fail(f"typed bytes not taken: in_got {dev.status.in_got - got}, "
                       f"in_room {dev.status.in_room}")
        time.sleep(0.02)
    print(f"typed: {(dev.status.in_got - got) & 0xFFFFFFFF} bytes taken", flush=True)


def test_dcon(dev):
    """hil-dcon's output, started again by a reset each time, which loads
    the core again. Unpaced, a tool that stops reading never holds the
    MiSTer up: the output is dropped and counted. Paced, a tool that stops
    for half a second at a time holds the program, and the capture is
    whole, the firmware's start with it; one that stops for longer is let
    go after a second, once. A break ends the program."""
    want = roms.dcon_output().encode("ascii")

    # Unpaced, the tool away from before the reset, so from the firmware's
    # start, for longer than the MGL's delay and the program take. Held
    # only after the reset, the output the proxy sent before the hold
    # reached it would count as taken.
    dev.hold()
    dropped, _, _ = restart(dev, False)
    time.sleep(5.0)
    dev.hold(False)
    quiet(dev)
    lost = dev.dropped() - dropped
    room = dev.status.out_size - 1 + dcon_remote.WINDOW
    print(f"unpaced: {lost} of {len(want)} bytes dropped while the tool was away",
          flush=True)
    if lost < len(want) - room - 64:
        raise Fail("unpaced, the program waited for the tool")

    # Paced, away 0.5 s at a time, from the firmware's start.
    dropped, releases, got = restart(dev, True)
    t0 = time.monotonic()
    end = t0 + 60
    while DONE not in got and time.monotonic() < end:
        dev.hold()
        time.sleep(0.5)
        dev.hold(False)
        got += dev.read(4096, timeout=0.3)
    if DONE not in got:
        got += take(dev, DONE, 10)
    lost, let_go = dev.dropped() - dropped, dev.releases - releases
    at = got.find(want[:16])
    print(f"paced: {len(got)} bytes in {time.monotonic() - t0:.2f} s, {lost} dropped, "
          f"{let_go} releases; the start: {got[:40]!r}", flush=True)
    if lost or let_go:
        raise Fail(f"paced, {lost} bytes dropped and {let_go} releases")
    if at < 0 or got[at:at + len(want)] != want:
        raise Fail("paced, the capture is not the program's output")
    if b"Picocomputer 6502" not in got[:at]:
        raise Fail("paced, the capture does not have the firmware's start")

    # Paced, away 1.5 s: let go once, and paced again after.
    _, releases, got = restart(dev, True)
    if want[:16] not in got:
        take(dev, want[:16], START_S)
    dev.hold()
    time.sleep(1.5)
    dev.hold(False)
    quiet(dev, 1.0)
    let_go = dev.releases - releases
    print(f"paced, away 1.5 s: {let_go} releases", flush=True)
    if let_go != 1:
        raise Fail(f"a paced tool away for 1.5 s was let go {let_go} times, not once")
    if not dev.status.paced():
        raise Fail("not paced again after the release")

    # A break part way through ends the program.
    _, _, got = restart(dev, True)
    if want[:200] not in got:
        take(dev, want[:200], START_S)
    dev.send_break()
    got = b""
    end = time.monotonic() + 5
    while time.monotonic() < end:
        got += dev.read(4096, timeout=0.2)
    print(f"break: {len(got)} bytes after it", flush=True)
    if DONE in got:
        raise Fail("the program ran on to the end after a break")


TESTS = {name[5:]: fn for name, fn in globals().items() if name.startswith("test_")}


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="tests:\n" + "\n".join(
            f"  {name:6} " + " ".join(fn.__doc__.split()) for name, fn in TESTS.items()))
    ap.add_argument("tests", nargs="*", metavar="test",
                    help="the tests to run, in order (default all), or install RBF")
    ap.add_argument("-d", "--device", default="mister", metavar="dev",
                    help="mister or mister:HOST, as dcon.py takes it")
    args = ap.parse_args()
    host = args.device.partition(":")[2] or "MiSTer"
    if args.tests[:1] == ["install"]:
        if len(args.tests) != 2:
            ap.error("install takes the core's .rbf as an MGL names it, from "
                     "/media/fat, less its extension, such as "
                     "_RP6502dev/RP6502_m9_17")
        with tempfile.TemporaryDirectory() as tmp:
            rom = Path(tmp) / "hil-dcon.rp6502"
            roms.ROMS["hil-dcon"]().write(rom)
            try:
                ssh_put(host, ROM, rom.read_bytes())
                ssh_put(host, MGL, (
                    "<mistergamedescription>\n"
                    f"  <rbf>{args.tests[1]}</rbf>\n"
                    f'  <file delay="1" type="f" index="1" path="{ROM}"/>\n'
                    "</mistergamedescription>\n").encode("ascii"))
            except (OSError, subprocess.CalledProcessError) as e:
                print(f"hil: {e}")
                return 2
        print(f"{ROM} and {MGL}")
        return 0
    names = args.tests or list(TESTS)
    for name in names:
        if name not in TESTS:
            ap.error(f"no test {name}; there are {', '.join(TESTS)}")
    t = dcon.transport(args.device, core=MGL)
    if not isinstance(t, dcon.MisterTransport):
        print(f"hil: {args.device} is not a MiSTer")
        return 2
    dev = dcon.Device(t, notice=lambda m: print(f"  dcon: {m}", flush=True))
    try:
        dev.open()
    except (dcon.LinkError, RuntimeError, OSError) as e:
        print(f"hil: {e}")
        return 2
    failed = 0
    try:
        for name in names:
            print(f"== {name}", flush=True)
            try:
                TESTS[name](dev)
                print("PASS", flush=True)
            except Fail as e:
                failed += 1
                print(f"FAIL: {e}", flush=True)
    finally:
        dev.close()
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
