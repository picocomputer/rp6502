#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""Hardware tests of an Analogue Pocket's debug console, run on a real
Pocket through its link port and the nanoloop cable, with a firmware built
with RP6502_CONSOLE_DEBUG. README.md describes the rig and each test.

  hil.py rom DIR          writes hil-dcon.rp6502 into DIR, for the card
  hil.py [-d pocket[:MIDI]] [test...]

The person starts hil-dcon from the core once. The tests start it again
themselves, with the link's reset, which starts the firmware again and the
staged ROM with it."""

import argparse
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "src" / "core"))
sys.path.insert(0, str(HERE.parent / "pico"))
sys.dont_write_bytecode = True

import build  # noqa: E402
import roms  # noqa: E402

dcon = build.dcon
DONE = b"done\r\n"


class Fail(Exception):
    pass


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


def restart(dev, paced):
    """The firmware started again, and hil-dcon with it, the console as
    asked. Returns the dropped count and the releases before it, and the
    output since."""
    dev.set_paced(paced)
    end = time.monotonic() + 3
    while bool(dev.status.paced()) != paced:
        if time.monotonic() > end:
            raise Fail("the pace word did not take")
        time.sleep(0.02)
    quiet(dev)
    boot, dropped, releases = dev.status.boot, dev.dropped(), dev.releases
    dev.reset()
    got, end = b"", time.monotonic() + 5
    while dev.status.boot == boot:
        if time.monotonic() > end:
            raise Fail("the firmware did not start again")
        got += dev.read(4096, timeout=0.05)
    return dropped, releases, got


def test_link(dev):
    """The proxy answers: a status line with the rings' sizes, pacing asked
    for and given up, and the APF file monitor's ping on channel 2."""
    s = dev.status
    print(f"boot {s.boot}, rings {s.out_size} and {s.in_size}, {s.dropped} dropped",
          flush=True)
    for paced in (True, False):
        dev.set_paced(paced)
        end = time.monotonic() + 3
        while bool(dev.status.paced()) != paced:
            if time.monotonic() > end:
                raise Fail(f"pacing {paced} did not take")
            time.sleep(0.02)
    t = dev.transport
    t.apf_take()
    t.apf_send(b"#hil ping\n")
    got, end = b"", time.monotonic() + 5
    while b"\n" not in got:
        if time.monotonic() > end:
            raise Fail(f"no answer to the APF ping: {got!r}")
        time.sleep(0.02)
        got += t.apf_take()
    print(f"APF: {got.decode('latin-1').strip()}", flush=True)
    if not got.startswith(b"#hil ok ping"):
        raise Fail(f"the APF ping answered {got!r}")


def test_dcon(dev):
    """hil-dcon's output, started again by the link's reset each time.
    Unpaced, a tool that stops reading never holds the Pocket up: the output
    is dropped and counted. Paced, a tool that stops for half a second at a
    time holds the program, and the capture is whole, the firmware's start
    with it; one that stops for longer is let go after a second, once. A
    break ends the program."""
    want = roms.dcon_output().encode("ascii")

    # Unpaced, the tool away from before the reset, so from the firmware's
    # start, for longer than the card's load of the ROM and the program
    # take. Held only after the reset, the output the proxy sent before the
    # hold reached it would count as taken.
    dev.hold()
    dropped, _, _ = restart(dev, False)
    time.sleep(5.0)
    dev.hold(False)
    quiet(dev)
    lost = dev.dropped() - dropped
    room = dev.status.out_size - 1
    print(f"unpaced: {lost} of {len(want)} bytes dropped while the tool was away",
          flush=True)
    if lost < len(want) - room:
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

    # Paced, away 1.5 s: let go once, and paced again after.
    _, releases, _ = restart(dev, True)
    time.sleep(0.3)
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
        take(dev, want[:200])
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
                    help="the tests to run, in order (default all), or rom DIR")
    ap.add_argument("-d", "--device", default="pocket", metavar="dev",
                    help="pocket or pocket:MIDI, the cable's raw MIDI device")
    args = ap.parse_args()
    if args.tests[:1] == ["rom"]:
        if len(args.tests) != 2:
            ap.error("rom takes the folder to write hil-dcon.rp6502 into")
        path = Path(args.tests[1]) / "hil-dcon.rp6502"
        path.parent.mkdir(parents=True, exist_ok=True)
        roms.ROMS["hil-dcon"]().write(path)
        print(path)
        return 0
    names = args.tests or list(TESTS)
    for name in names:
        if name not in TESTS:
            ap.error(f"no test {name}; there are {', '.join(TESTS)}")
    try:
        dev = dcon.open_device(args.device, notice=lambda t: print(f"  dcon: {t}", flush=True))
    except (dcon.LinkError, RuntimeError, OSError) as e:
        print(f"hil: {e}")
        return 2
    if dev is None or not isinstance(dev.transport, dcon.PocketTransport):
        print(f"hil: {args.device} is not a Pocket")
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
