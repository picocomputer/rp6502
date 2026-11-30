#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
#
# The computer's end of the Pocket's APF file monitor: channel 2 of the
# debug link, in a firmware built with RP6502_LINK_CONSOLE, which runs the
# host's target file commands as it is told and answers with their raw
# results and timing. README.md beside this file gives the protocol.
#
# As a program it is a prompt, or runs the --cmd lines given:
#
#   apfmon.py
#   apfmon.py --cmd 'open 2 /Saves/rp6502/common/x.sav 3 16384' --json
#
# As a module it answers with dicts:
#
#   import apfmon
#   m = apfmon.Monitor()
#   m.open(7, "/Saves/rp6502/common/x.sav", 3, 16384)
#   m.write(7, 0, 512, seed=1)
#   m.read(7, 0, 512, seed=1)["match"]
#
# It goes through a running "pocketlink.py serve" when there is one, at
# its APF socket, and else straight on the cable.

import argparse
import json
import os
import select
import socket
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pocketlink  # noqa: E402

# open polls a host that is still busy for up to 120 s in the firmware.
OPEN_TIMEOUT = 150.0
TIMEOUT = 15.0


def pattern(seed, pos):
    """The firmware's test pattern byte, link_apf_pattern."""
    m = 0xFFFFFFFF
    x = (pos ^ (seed * 0x9E3779B9)) & m
    x = (x * 0x85EBCA6B) & m
    x ^= x >> 13
    x = (x * 0xC2B2AE35) & m
    x ^= x >> 16
    return x & 0xFF


def pattern_bytes(seed, off, n):
    return bytes(pattern(seed, off + i) for i in range(n))


def quote(path):
    """A path as the monitor takes it: always quoted, so spaces and any
    byte pass."""
    if isinstance(path, str):
        path = path.encode("utf-8")
    out = '"'
    for b in path:
        if b in (0x22, 0x5C):
            out += "\\" + chr(b)
        elif 0x20 <= b < 0x7F:
            out += chr(b)
        else:
            out += f"\\x{b:02x}"
    return out + '"'


def unquote(text):
    """A quoted name from an answer, as bytes."""
    out = bytearray()
    i = 1
    while i < len(text) and text[i] != '"':
        c = text[i]
        if c == "\\" and text[i + 1] == "x":
            out.append(int(text[i + 2:i + 4], 16))
            i += 4
        elif c == "\\":
            out.append(ord(text[i + 1]))
            i += 2
        else:
            out.append(ord(c))
            i += 1
    return bytes(out)


def parse(line):
    """One answer line as a dict: ok, op, and its key=value fields, with
    numbers as ints, name as bytes (and name_text), pairs as a list of
    (slot, size). An err line gives ok False and error."""
    d = {"line": line}
    words = line.split(" ", 1)
    if words[0].startswith("#"):
        d["tag"] = words[0]
        line = words[1] if len(words) > 1 else ""
    if line.startswith("err "):
        d["ok"] = False
        d["error"] = line[4:]
        return d
    if not line.startswith("ok "):
        d["ok"] = False
        d["error"] = "not an answer: " + line
        return d
    d["ok"] = True
    rest = line[3:]
    op, _, rest = rest.partition(" ")
    d["op"] = op
    while rest:
        key, _, rest = rest.partition("=")
        if rest.startswith('"'):
            i = 1
            while i < len(rest) and rest[i] != '"':
                i += 2 if rest[i] == "\\" else 1
            val, rest = rest[:i + 1], rest[i + 2:]
            d[key] = unquote(val)
            d[key + "_text"] = d[key].decode("utf-8", "replace")
            continue
        val, _, rest = rest.partition(" ")
        if key == "pairs":
            d[key] = [tuple(int(x) for x in p.split(":"))
                      for p in val.split(",") if p]
        elif key == "head":
            d[key] = bytes.fromhex(val)
        else:
            try:
                d[key] = int(val, 0)
            except ValueError:
                d[key] = val
    return d


class _Args:
    def __init__(self, device, one, reverse):
        self.device = device
        self.one = one
        self.reverse = reverse


def untag(line):
    """A command line without a #TAG of its own: the monitor's answers are
    matched by the tag Monitor.raw puts in front."""
    line = line.strip()
    if line.startswith("#"):
        parts = line.split(None, 1)
        line = parts[1] if len(parts) > 1 else ""
    return line


def _serving(path):
    """True when a serve answers at its console socket."""
    if not os.path.exists(path):
        return False
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    try:
        s.connect(path)
        return True
    except OSError:
        return False
    finally:
        s.close()


class Monitor:
    """The monitor through a serve's APF socket, or on the cable."""

    def __init__(self, socket_path=None, device=None, one=False,
                 reverse=False):
        self.lines = []
        self.stray = []
        self.buf = bytearray()
        self.n = 0
        self.tag = f"#{os.getpid() % 10000}"
        self.sock = None
        self.link = None
        path = pocketlink.apf_socket(socket_path
                                     or pocketlink.default_socket())
        if os.path.exists(path):
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            try:
                s.connect(path)
                self.sock = s
            except OSError:
                s.close()
                if socket_path:
                    raise pocketlink.LinkError(
                        f"no pocketlink.py serve at {path}")
        if not self.sock and _serving(socket_path
                                      or pocketlink.default_socket()):
            raise pocketlink.LinkError(
                f"a pocketlink.py serve holds the cable but has no APF "
                f"socket at {path}; restart it with this pocketlink.py")
        if not self.sock:
            self.link = pocketlink.open_link(_Args(device, one, reverse))
            self.link.sinks[pocketlink.CH_APF] = self.buf.extend

    def close(self):
        if self.sock:
            self.sock.close()
        if self.link:
            self.link.adaptor.close()

    def _pump(self):
        if self.sock:
            if select.select([self.sock], [], [], 0.05)[0]:
                got = self.sock.recv(4096)
                if not got:
                    raise pocketlink.LinkError("the serve process went away")
                self.buf += got
        else:
            self.link.pump()
        while b"\n" in self.buf:
            i = self.buf.index(b"\n")
            line = bytes(self.buf[:i]).decode("latin-1").rstrip("\r")
            del self.buf[:i + 1]
            self.lines.append(line)

    def raw(self, line, timeout=TIMEOUT):
        """Sends one command line and returns its answer line. Lines that
        answer nothing of this call, such as a dropped-lines notice, go
        to self.stray."""
        line = untag(line)
        self.n += 1
        tag = f"{self.tag}.{self.n}"
        data = f"{tag} {line}\n".encode("latin-1")
        if self.sock:
            self.sock.sendall(data)
        else:
            self.link.write(pocketlink.CH_APF, data)
        end = time.monotonic() + timeout
        while True:
            while self.lines:
                got = self.lines.pop(0)
                if got.startswith(tag + " "):
                    return got
                self.stray.append(got)
            if time.monotonic() >= end:
                raise TimeoutError(f"no answer to {line!r} in {timeout} s; "
                                   "is a link firmware running?")
            self._pump()

    def cmd(self, line, timeout=TIMEOUT):
        return parse(self.raw(line, timeout))

    def ping(self):
        return self.cmd("ping")

    def open(self, slot, path, flags, size, poll_slot=None):
        line = f"open {slot} {quote(path)} {flags} {size}"
        if poll_slot is not None:
            line += f" {poll_slot}"
        return self.cmd(line, OPEN_TIMEOUT)

    def write(self, slot, offset, length, seed):
        return self.cmd(f"write {slot} {offset} {length} {seed}")

    def read(self, slot, offset, length, seed=None):
        line = f"read {slot} {offset} {length}"
        if seed is not None:
            line += f" {seed}"
        return self.cmd(line)

    def dt(self, slot):
        return self.cmd(f"dt {slot}")

    def table(self):
        return self.cmd("table")

    def getfile(self, slot):
        return self.cmd(f"getfile {slot}")

    def flush(self, slot):
        return self.cmd(f"flush {slot}")

    def sleep(self, ms):
        return self.cmd(f"sleep {ms}", ms / 1000 + TIMEOUT)

    def busy(self):
        return self.cmd("busy")


def main():
    p = argparse.ArgumentParser(
        description="The Pocket's APF file monitor, on channel 2 of the "
        "debug link.")
    p.add_argument("--socket", metavar="PATH",
                   help="the pocketlink.py serve socket; its APF socket "
                   "is beside it")
    p.add_argument("--device", help="the raw MIDI device, without a serve")
    p.add_argument("--one", action="store_true")
    p.add_argument("--reverse", action="store_true")
    p.add_argument("--cmd", action="append", metavar="LINE",
                   help="run LINE and print its answer; may be repeated. "
                   "Without it, a prompt")
    p.add_argument("--json", action="store_true",
                   help="print each answer as JSON")
    args = p.parse_args()

    def show(line):
        if args.json:
            d = parse(line)
            for k, v in list(d.items()):
                if isinstance(v, bytes):
                    d[k] = v.hex() if k == "head" else v.decode("latin-1")
            print(json.dumps(d))
        else:
            print(line)
        sys.stdout.flush()

    try:
        m = Monitor(args.socket, args.device, args.one, args.reverse)
        lines = args.cmd
        if lines:
            for line in lines:
                line = untag(line)
                t = OPEN_TIMEOUT if line.split()[:1] == ["open"] else TIMEOUT
                show(m.raw(line, t))
                for s in m.stray:
                    show(s)
                m.stray.clear()
            return 0
        sys.stderr.write("apfmon: ping, open, write, read, dt, table, "
                         "getfile, flush, sleep, busy; Ctrl-D quits\n")
        try:
            import readline  # noqa: F401
        except ImportError:
            pass
        while True:
            try:
                line = untag(input("apf> "))
            except EOFError:
                print()
                return 0
            if not line:
                continue
            t = OPEN_TIMEOUT if line.split()[0] == "open" else TIMEOUT
            if line.split()[0] == "sleep" and len(line.split()) > 1:
                t += int(line.split()[1], 0) / 1000
            try:
                show(m.raw(line, t))
            except TimeoutError as e:
                print(f"apfmon: {e}")
            for s in m.stray:
                show(s)
            m.stray.clear()
    except pocketlink.LinkError as e:
        sys.stderr.write(f"apfmon: {e}\n")
        return 2
    except TimeoutError as e:
        sys.stderr.write(f"apfmon: {e}\n")
        return 1
    except KeyboardInterrupt:
        return 130


if __name__ == "__main__":
    sys.exit(main())
