#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
#
# python -X utf8 -B src/core/build.py src/host/mister/release/db.py BRANCH
#
# Writes the Downloader database of the core into BRANCH, a checkout of
# this repository's branch mister, from the release committed at its HEAD:
#
# - db.json.zip, the database, one db.json in a zip, which installs the
#   one releases/RP6502_<date>.rbf as _Computer/RP6502_<date>.rbf,
#   releases/boot.rom as games/RP6502/boot.rom, where Main loads it from
#   at core start, and releases/credits.txt as docs/RP6502/credits.txt,
#   where the core's Help lists it;
# - downloader_rp6502.ini, the drop-in a user copies to the root of the
#   SD card, next to downloader.ini, and downloader_rp6502.zip holding it.
#
# Each file is fetched by the raw URL of the commit that holds it, which
# never changes: raw.githubusercontent.com caches a branch's files for
# minutes, and a db.json.zip fresh from the branch beside a boot.rom
# still cached from the release before would install the new rbf with
# the old firmware. So the release is committed first, and the database
# after it, in a commit of its own; the files must be at HEAD as they are
# on disk. When a new release takes the place of the old, the old rbf
# leaves the database and Downloader removes it from the SD card. Both
# files are tangled as rp6502: when either fails to download, the old rbf
# stays (a boot.rom that fails keeps its old copy), and the next update
# finishes. The credits are not tangled: either rbf runs beside either
# copy. The files in games/ and docs/ may be on a USB drive, where Main
# looks first, so they and their folders are pext. The rbf, boot.rom and
# their folders have the tags the official distribution gives a computer
# core's rbf, its BIOS in games/ and their folders, so that a user's
# download filter, which applies to every database, treats them as it
# treats any computer core's. The credits and their folders have the
# rbf's tags, not docs or readme: they are small and go wherever the core
# goes, even for a filter that leaves out documentation. The database has
# no tag_dictionary, so its tags are plain strings, and computer, the
# distribution's alias of computercores, is written out. The format is
# Downloader_MiSTer's docs/custom-databases.md, version 1. db_id never
# changes once users have the database.
#
# timestamp is when the database last changed: a database whose files
# and folders are what db.json.zip already holds, by path, hash, size and
# everything but the commit in the URLs, is left alone, so running this
# again, after the database is committed too, changes nothing.

import argparse
import hashlib
import io
import json
import re
import subprocess
import sys
import time
import zipfile
from pathlib import Path

DB_ID = "rp6502"
RAW_URL = "https://raw.githubusercontent.com/picocomputer/rp6502/"
BRANCH_URL = f"{RAW_URL}mister/"
DB = "db.json.zip"
DESCRIPTION = "RP6502"
INI = f"downloader_{DB_ID}.ini"
RBF = re.compile(r"RP6502_(\d{8})\.rbf")
ROM = "boot.rom"
CREDITS = "credits.txt"
CORE_DIR = "_Computer"
GAMES_DIR = "games/RP6502"
DOCS_DIR = "docs/RP6502"
PEXT = {"path": "pext"}
TANGLE = [DB_ID]
# As the distribution tags a computer core's files and folders.
KIND = ["computer", "computercores"]
CORE_TAGS = [DB_ID, *KIND, "cores"]
BIOS_TAGS = [DB_ID, *KIND, "games", "bios"]


def git(branch: Path, *args: str) -> str:
    # What git prints, or "" when it fails.
    r = subprocess.run(["git", "-C", str(branch), *args],
                       capture_output=True, text=True)
    return r.stdout.strip() if r.returncode == 0 else ""


def file_entry(branch: Path, commit: str, src: Path, tags: list,
               extra: dict) -> dict:
    rel = src.relative_to(branch).as_posix()
    blob = git(branch, "rev-parse", "--verify", "--quiet",
               f"{commit}:{rel}")
    if not blob or blob != git(branch, "hash-object", "--", rel):
        raise SystemExit(f"db: {rel} is not at HEAD as it is on disk;"
                         " commit the release first")
    data = src.read_bytes()
    return {
        "hash": hashlib.md5(data).hexdigest(),
        "size": len(data),
        "url": f"{RAW_URL}{commit}/{rel}",
        "tags": tags,
        **extra,
    }


def unpinned(db: dict) -> dict:
    # The database without what a later run may change and still mean the
    # same: the timestamp, and the commit each file is fetched from.
    files = {path: {k: v for k, v in desc.items() if k != "url"}
             for path, desc in db.get("files", {}).items()}
    return {**db, "timestamp": 0, "files": files}


def zip_one(name: str, data: bytes) -> bytes:
    # The same bytes for the same contents: a fixed time and mode.
    info = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
    info.compress_type = zipfile.ZIP_DEFLATED
    info.external_attr = 0o644 << 16
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as z:
        z.writestr(info, data)
    return buf.getvalue()


def read_db(path: Path) -> dict | None:
    try:
        with zipfile.ZipFile(path) as z:
            names = z.namelist()
            if len(names) != 1:
                return None
            return json.loads(z.read(names[0]))
    except (OSError, zipfile.BadZipFile, ValueError):
        return None


def write(path: Path, data: bytes) -> None:
    try:
        if path.read_bytes() == data:
            return
    except OSError:
        pass
    path.write_bytes(data)
    print(f"db: wrote {path}")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("branch", type=Path,
                    help="a checkout of the branch mister")
    ap.add_argument("--timestamp", type=int,
                    help="the database's UNIX time, written even when"
                    " nothing else changed; by default now, when"
                    " something did")
    a = ap.parse_args()

    branch = a.branch
    releases = branch / "releases"
    rbfs = sorted(p for p in releases.glob("RP6502_*.rbf")
                  if RBF.fullmatch(p.name))
    rom = releases / ROM
    credits = releases / CREDITS
    if not rbfs:
        print(f"db: {releases} has no RP6502_<yyyymmdd>.rbf",
              file=sys.stderr)
        return 1
    for need in (rom, credits):
        if not need.is_file():
            print(f"db: {releases} has no {need.name}", file=sys.stderr)
            return 1
    if len(rbfs) > 1:
        print(f"db: {releases} holds {len(rbfs)} dated rbfs; a release"
              " keeps only its own, beside the boot.rom it runs with"
              " (git history has the older pairs)", file=sys.stderr)
        return 1
    rbf = rbfs[0]
    commit = git(branch, "rev-parse", "--verify", "HEAD")
    if not commit:
        print(f"db: {branch} is not a checkout with a commit",
              file=sys.stderr)
        return 1

    db = {
        "v": 1,
        "db_id": DB_ID,
        "timestamp": 0,
        "files": {
            f"{CORE_DIR}/{rbf.name}":
                file_entry(branch, commit, rbf, CORE_TAGS,
                           {"tangle": TANGLE}),
            f"{GAMES_DIR}/{ROM}":
                file_entry(branch, commit, rom, BIOS_TAGS,
                           {"tangle": TANGLE, **PEXT}),
            f"{DOCS_DIR}/{CREDITS}":
                file_entry(branch, commit, credits, CORE_TAGS, PEXT),
        },
        "folders": {
            CORE_DIR: {"tags": [*KIND, "cores"]},
            "games": {"tags": ["games"], **PEXT},
            GAMES_DIR: {"tags": [DB_ID, *KIND, "games"], **PEXT},
            "docs": {"tags": CORE_TAGS, **PEXT},
            DOCS_DIR: {"tags": CORE_TAGS, **PEXT},
        },
    }
    old = read_db(branch / DB)
    if old and a.timestamp is None and unpinned(old) == unpinned(db):
        db = old
    else:
        db["timestamp"] = (int(time.time()) if a.timestamp is None
                           else a.timestamp)

    text = json.dumps(db, indent=2) + "\n"
    write(branch / DB, zip_one("db.json", text.encode()))
    ini = (f"[{DB_ID}]\ndb_url = {BRANCH_URL}{DB}\n"
           f"description = {DESCRIPTION}\n")
    write(branch / INI, ini.encode())
    write(branch / INI.replace(".ini", ".zip"), zip_one(INI, ini.encode()))
    print(f"db: {DB_ID} installs {CORE_DIR}/{rbf.name},"
          f" {GAMES_DIR}/{ROM} and {DOCS_DIR}/{CREDITS} from"
          f" {commit[:12]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
