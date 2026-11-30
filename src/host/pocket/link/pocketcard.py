#!/usr/bin/env python3
#
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

"""Writes files to the Pocket's SD card while the Pocket is in USB mode,
for the bench loop that README.md describes.

pocketcard.py write PACKAGE waits for the card, mounts it, copies every
file under PACKAGE to the same path on the card, checks each one, and
unmounts it. --remove PATH deletes a file on the card first. Under WSL it attaches the Pocket with usbipd.exe when Windows
has it. Its last two lines, CARD WRITTEN and NEXT, are for the agent that
started it, not for the person at the Pocket, who sees nothing of them:

1. The agent starts pocketcard.py write in the background, with --then
   saying what the person does after USB mode, and watches its output.
2. The person puts the Pocket in USB mode and says nothing.
3. On CARD WRITTEN, the agent tells the person the NEXT line at once:
   nothing on the Pocket shows that the card was written, so the agent's
   message is the only way the person learns it.
4. The person leaves USB mode and does what NEXT says, and again need not
   say so. The agent watches the link (src/core/dcon.py -d pocket serve),
   not the card, to see the firmware come up.

pocketcard.py mount and pocketcard.py umount mount the card at MOUNT for
looking at it, and unmount it again.

The mount uses `mount MOUNT`, so /etc/fstab needs a line that lets the
user mount the card, such as
UUID=XXXX-XXXX /mnt/pocket vfat user,noauto,uid=1000,gid=1000,utf8 0 0
"""

import argparse
import filecmp
import os
import shutil
import subprocess
import sys
import time

POCKET_USB = "04d8:ca19"
MODEL = "Pocket SD"


def say(text):
    print(f"pocketcard: {text}", flush=True)


def fail(text):
    say(text)
    sys.exit(2)


def usbipd_attach():
    """Under WSL, attaches the Pocket's USB device when Windows has it and
    this Linux does not."""
    if not shutil.which("usbipd.exe"):
        return
    lsusb = subprocess.run(["lsusb"], capture_output=True, text=True).stdout
    if POCKET_USB in lsusb:
        return
    listing = subprocess.run(["usbipd.exe", "list"], capture_output=True,
                             text=True).stdout
    for line in listing.splitlines():
        if POCKET_USB in line:
            busid = line.split()[0]
            subprocess.run(["usbipd.exe", "attach", "--wsl", "--busid", busid],
                           capture_output=True)
            return


def card_partition():
    """The device of the card's partition, or None while the Pocket is not
    in USB mode."""
    out = subprocess.run(["lsblk", "-rno", "NAME,MODEL,FSTYPE,SIZE"],
                         capture_output=True, text=True).stdout
    disks = set()
    for line in out.splitlines():
        parts = line.split(" ")
        if len(parts) >= 2 and parts[1].replace("\\x20", " ") == MODEL:
            disks.add(parts[0])
    for line in out.splitlines():
        parts = line.split(" ")
        name = parts[0]
        for disk in disks:
            if name.startswith(disk) and name != disk and "vfat" in line:
                size = parts[-1]
                if size not in ("0B", "0"):
                    return "/dev/" + name
    return None


def wait_for_card(timeout):
    say("waiting for the card: put the Pocket in USB mode")
    end = time.time() + timeout
    while time.time() < end:
        usbipd_attach()
        if card_partition():
            return
        time.sleep(2)
    fail(f"no card after {timeout} s; is the Pocket in USB mode?")


def mount(point):
    if os.path.ismount(point):
        return
    for _ in range(10):
        r = subprocess.run(["mount", point], capture_output=True, text=True)
        if r.returncode == 0:
            return
        time.sleep(1)
    fail(f"cannot mount {point}: {r.stderr.strip()}")


def umount(point):
    subprocess.run(["sync"])
    r = subprocess.run(["umount", point], capture_output=True, text=True)
    if r.returncode != 0:
        fail(f"cannot unmount {point}: {r.stderr.strip()}")


def write(package, point, then, remove=()):
    if not os.path.isdir(package):
        fail(f"{package} is not a folder")
    files = []
    for root, _, names in os.walk(package):
        for name in names:
            files.append(os.path.relpath(os.path.join(root, name), package))
    if not files:
        fail(f"{package} holds no files")
    mount(point)
    removed = 0
    try:
        for rel in remove:
            dest = os.path.join(point, rel.lstrip("/"))
            if os.path.isfile(dest):
                os.remove(dest)
                removed += 1
        for rel in sorted(files):
            dest = os.path.join(point, rel)
            os.makedirs(os.path.dirname(dest), exist_ok=True)
            shutil.copyfile(os.path.join(package, rel), dest)
        subprocess.run(["sync"])
        bad = [rel for rel in files
               if not filecmp.cmp(os.path.join(package, rel),
                                  os.path.join(point, rel), shallow=False)]
        if bad:
            fail("these did not read back the same: " + ", ".join(bad))
    finally:
        umount(point)
    gone = f", {removed} removed" if remove else ""
    say(f"CARD WRITTEN: {len(files)} files, checked{gone}, card unmounted.")
    say("NEXT: leave USB mode on the Pocket" + (f", then {then}" if then else "") + ".")


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    p.add_argument("--mount", default="/mnt/pocket",
                   help="where /etc/fstab mounts the card (default /mnt/pocket)")
    p.add_argument("--timeout", type=int, default=1800,
                   help="seconds to wait for the card (default 1800)")
    sub = p.add_subparsers(dest="cmd", required=True)
    w = sub.add_parser("write", help="copy a folder's files onto the card")
    w.add_argument("package", help="a folder laid out as the card's root")
    w.add_argument("--then", default="",
                   help="what the person does after leaving USB mode, for the NEXT "
                        "line, which the agent passes on to the person")
    w.add_argument("--remove", action="append", default=[], metavar="PATH",
                   help="a file on the card to delete first, as a path from the "
                        "card's root; may be given more than once")
    sub.add_parser("mount", help="mount the card to look at it")
    sub.add_parser("umount", help="unmount the card")
    a = p.parse_args()
    if a.cmd == "umount":
        umount(a.mount)
        say("card unmounted")
        return
    wait_for_card(a.timeout)
    if a.cmd == "mount":
        mount(a.mount)
        say(f"card mounted at {a.mount}")
        return
    write(a.package, a.mount, a.then, a.remove)


if __name__ == "__main__":
    main()
