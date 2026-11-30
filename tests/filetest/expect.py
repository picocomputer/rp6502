# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""What filetest.rp6502 prints on each machine and drive where that differs
from the reference, a FatFs volume such as SAVE:.

An entry is name: (token, why). The token is what the check prints after
got= when it fails, SKIP for a check that may skip, or ok=* for a success
with any value. Every entry says why; run.py -v prints it. An entry whose
check passes is stale, and fails the run, so the table never outlives the
difference it records.

A FAIL on a "fat" drive is a bug in the tree: fix it there, never here. A
Windows entry is only for a documented Win32 difference.
"""

# Differences from the reference, by the kind of drive.
KINDS = {
    "fat": {},
    "posix": {  # src/osal/posix
        "chmod.hid": ("ok=21", "only RDO maps to POSIX; a leading dot hides a file"),
        "utime.crtime": ("ok=*", "POSIX cannot set a creation time"),
        "open.writers": ("ok", "POSIX has no share locks"),
        "open.readers": ("ok", "POSIX has no share locks"),
        "getlabel.ok": ("ENOSYS", "the host's own drive has no label"),
    },
    "windows": {  # src/osal/windows
        "open.writers": ("ok", "opened FILE_SHARE_READ|WRITE|DELETE"),
        "open.readers": ("ok", "opened FILE_SHARE_READ|WRITE|DELETE"),
        "getlabel.ok": ("ENOSYS", "the host's own drive has no label"),
    },
    # Until the Pocket's save move and the MiSTer's SAVE: fit; deleted with
    # them, and flat mode with them.
    # Recorded from the pocket-rtl run, to be confirmed on the bench.
    "pocket-card": {  # host/pocket/sw/fs.c and fpga/sw/drive.c
        "flat": True,
        "open.writers": ("ok", "the Pocket's host has no share locks"),
        "open.readers": ("ok", "the Pocket's host has no share locks"),
    },
    "pocket-save": {  # core/api/save.c: no drive
        "flat": True,
        "open.writers": ("ok", "the Pocket's host has no share locks"),
        "open.readers": ("ok", "the Pocket's host has no share locks"),
    },
    "mister-fs": {
        "flat": True,
        "open.creat": ("ENOENT", "the MiSTer's FS: has no files yet"),
    },
    "mister-save": {
        "flat": True,
        "open.creat": ("ENODEV", "the MiSTer's SAVE: has no volume yet"),
    },
}

# A machine built without RP6502_HAS_EXEC.
NO_EXEC = {name: ("ENOSYS", "built with RP6502_HAS_EXEC 0")
           for name in ("exec.busy", "exec.save", "exec.relsave")}

# Each machine's drives and their kinds, and its own entries. A drive
# named <letter>: is any one letter, as Windows names its drives.
MACHINES = {
    "sokol-linux": {"exec": True, "drives": {"FS:": "posix", "SAVE:": "fat"}},
    "sokol-macos": {"exec": True, "drives": {"FS:": "posix", "SAVE:": "fat"}},
    "sokol-windows": {"exec": True, "drives": {"<letter>:": "windows", "SAVE:": "fat"}},
    "libretro": {"exec": False, "drives": {"SAVE:": "fat"}},
    "pico": {"exec": True, "drives": {"MSC<n>:": "fat", "SAVE:": "fat"}},
    "pocket": {
        "exec": False,
        "drives": {"FS:": "pocket-card", "SAVE:": "pocket-save"},
        "checks": {"chdir.save": ("ENODEV", "SAVE: is not a drive yet")},
    },
    "mister": {
        "exec": False,
        "drives": {"FS:": "mister-fs", "SAVE:": "mister-save"},
        "checks": {"chdir.save": ("ENODEV", "SAVE: is not a drive yet")},
    },
}
MACHINES["pocket-rtl"] = MACHINES["pocket"]


def kind_of(machine, drive):
    """The kind of <drive>, such as SAVE: or MSC0:, on <machine>, or None
    when the machine has no such drive."""
    drives = MACHINES[machine]["drives"]
    name = drive.upper()
    for pattern, kind in drives.items():
        if pattern == name:
            return kind
        if pattern == "<letter>:" and len(name) == 2 and name[0].isalpha() and name[1] == ":":
            return kind
        if pattern == "MSC<n>:" and name.startswith("MSC") and name.endswith(":") \
                and name[3:-1].isdigit():
            return kind
    return None


def table(machine, kind):
    """The entries of <kind> on <machine>, and whether the drive is flat:
    the kind's, then NO_EXEC where the machine has no exec, then the
    machine's own; a later one wins."""
    out = {k: v for k, v in KINDS[kind].items() if k != "flat"}
    if not MACHINES[machine]["exec"]:
        out.update(NO_EXEC)
    out.update(MACHINES[machine].get("checks", {}))
    return out, bool(KINDS[kind].get("flat"))
