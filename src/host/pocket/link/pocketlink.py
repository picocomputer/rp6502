#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
#
# The computer's end of the Pocket's debug link: the console of a firmware
# built with RP6502_LINK_CONSOLE, over the Analogue Pocket nanoloop USB
# cable. README.md beside this file says how to use it.
#
# The cable is a USB-MIDI device. In its binary mode it is the clock
# master of the Game Boy link port: each SysEx message sent to it makes it
# exchange 1 or 4 bytes with the Pocket, both ways at once, and it answers
# with the bytes it received. It drops a message sent while one is in
# flight, so exactly one is kept in flight. The framing of those bytes is
# src/host/pocket/sw/link_frame.h's.
#
# Linux only: it opens the ALSA raw MIDI device, /dev/snd/midiC<n>D0.

import argparse
import codecs
import os
import re
import select
import socket
import sys
import time

CARD_NAME = "Analogue Pocket nanoloop USB"

# Binary mode, as nanoloop's own page sends it: "NAN" 'b' and 26. The
# cable acknowledges it with an exchange-shaped message of seq 0.
BINARY_MODE = bytes.fromhex("F07E4E0701004E414E621A00F7")
EXCHANGE = bytes.fromhex("F07E000702")

# link_frame.h
FILL = (0x00, 0xFF)
CHAN = 0xF0
ESC = 0xFE
ESC_XOR = 0x20
CHANNELS = 8
RENAME = 64
CH_CONSOLE = 0
CH_DEBUG = 1
CH_APF = 2  # the APF file monitor, sw/link_apf.h; apfmon.py talks to it

# An exchange takes about 2 ms. One not answered in this long is taken as
# dropped by the cable and sent again; a late answer still counts.
REPLY_TIMEOUT = 1.0


class LinkError(Exception):
    pass


def find_device():
    """The raw MIDI device of the first card named CARD_NAME."""
    try:
        with open("/proc/asound/cards") as f:
            lines = f.read().splitlines()
    except OSError as e:
        raise LinkError(f"no ALSA here ({e}); is snd-usb-audio loaded?")
    for line in lines:
        m = re.match(r"\s*(\d+)\s+\[", line)
        if m and CARD_NAME in line:
            return f"/dev/snd/midiC{m.group(1)}D0"
    raise LinkError(f'no "{CARD_NAME}" in /proc/asound/cards; '
                    "is the cable attached (usbipd attach under WSL)?")


def default_socket():
    """Where pocketlink.py serve listens and run and term look for it."""
    run = os.environ.get("XDG_RUNTIME_DIR")
    if run and os.path.isdir(run):
        return os.path.join(run, "pocketlink.sock")
    return os.path.expanduser("~/.cache/pocketlink.sock")


def apf_socket(path):
    """Where a serve at path passes channel 2, the APF file monitor."""
    base = path[:-5] if path.endswith(".sock") else path
    return base + "-apf.sock"


class Encoder:
    """link_frame.c's encoder: names its channel on a change and again
    after every RENAME data bytes."""

    def __init__(self):
        self.chan = None
        self.since = 0

    def put(self, chan, data):
        out = bytearray()
        for b in data:
            if chan != self.chan or self.since >= RENAME:
                out.append(CHAN + chan)
                self.chan = chan
                self.since = 0
            self.since += 1
            if b == 0x00 or b >= CHAN:
                out += bytes((ESC, b ^ ESC_XOR))
            else:
                out.append(b)
        return bytes(out)


class Decoder:
    def __init__(self):
        self.chan = CH_CONSOLE
        self.esc = False

    def take(self, wire):
        """Yields (channel, byte) for each data byte in wire."""
        for w in wire:
            if w in FILL:
                continue
            if w >= CHAN:
                self.esc = w == ESC
                if w < CHAN + CHANNELS:
                    self.chan = w - CHAN
                continue
            yield self.chan, (w ^ ESC_XOR) if self.esc else w
            self.esc = False


class Adaptor:
    """The cable in binary mode."""

    def __init__(self, path, width=4, reverse=False):
        try:
            self.fd = os.open(path, os.O_RDWR | os.O_NONBLOCK)
        except OSError as e:
            raise LinkError(f"cannot open {path}: {e.strerror}"
                            " (is the user in the audio group, and is no"
                            " other pocketlink.py using the cable?)")
        self.width = width
        self.reverse = reverse
        self.seq = 0
        self.bad_chk = 0
        self.inbuf = bytearray()
        self.replies = []
        self.binary_mode()

    def close(self):
        os.close(self.fd)

    def _write(self, msg):
        try:
            os.write(self.fd, msg)
        except OSError as e:
            raise LinkError(f"the cable went away ({e.strerror})")

    def _read(self, timeout):
        try:
            r, _, _ = select.select([self.fd], [], [], max(timeout, 0))
            if r:
                self.inbuf += os.read(self.fd, 256)
        except BlockingIOError:
            pass
        except OSError as e:
            raise LinkError(f"the cable went away ({e.strerror})")

    def _parse(self):
        """Moves every whole message read so far: exchange replies to
        self.replies; returns whether the binary mode ack was among them.
        """
        ack = False
        while True:
            start = self.inbuf.find(0xF0)
            if start < 0:
                self.inbuf.clear()
                return ack
            end = self.inbuf.find(0xF7, start)
            if end < 0:
                del self.inbuf[:start]
                return ack
            msg = bytes(self.inbuf[start:end + 1])
            del self.inbuf[:end + 1]
            # F0 7E 00 07 02 seq n msb data... chk F7. The ack is seq 0,
            # n 3; a reply has our seq, 1 to 127, and n 4 for four bytes
            # but 2 for one, so the data is what lies between msb and chk.
            # chk measured as the XOR of every byte before it, low 7 bits;
            # it is counted, not trusted.
            if not msg.startswith(EXCHANGE) or len(msg) < 11:
                continue
            if msg[5] == 0:
                ack = True
                continue
            if msg[6] not in (2, 4):
                continue
            msb = msg[7]
            raw = msg[8:-2]
            x = 0
            for b in msg[:-2]:
                x ^= b
            if x & 0x7F != msg[-2]:
                self.bad_chk += 1
            data = bytes(raw[i] | ((msb << (1 + i)) & 0x80)
                         for i in range(len(raw)))
            if self.reverse:
                data = data[::-1]
            self.replies.append((msg[5], data))

    def binary_mode(self):
        """Puts the cable in binary mode. Exchange replies read meanwhile
        are kept for poll."""
        self._write(BINARY_MODE)
        deadline = time.monotonic() + 0.5
        while True:
            if self._parse():
                return
            left = deadline - time.monotonic()
            if left <= 0:
                raise LinkError("the cable did not answer the binary mode "
                                "command")
            self._read(left)

    def send(self, data):
        """Starts an exchange of data, self.width bytes; returns its seq."""
        if self.reverse:
            data = data[::-1]
        self.seq = self.seq % 127 + 1
        msb = 0
        for i, b in enumerate(data):
            msb |= (b & 0x80) >> (1 + i)
        self._write(EXCHANGE + bytes([self.seq, len(data), msb]
                                     + [b & 0x7F for b in data]
                                     + [0x00, 0xF7]))
        return self.seq

    def poll(self, timeout):
        """The exchange replies, (seq, bytes received), waiting up to
        timeout for one."""
        deadline = time.monotonic() + timeout
        while True:
            self._parse()
            if self.replies:
                got, self.replies = self.replies, []
                return got
            left = deadline - time.monotonic()
            if left <= 0:
                return []
            self._read(left)


class Link:
    """The framing over the adaptor: queue bytes on a channel, pump.

    Exactly one exchange is in flight. Its bytes leave the queue when the
    cable answers it. One not answered in REPLY_TIMEOUT is taken as
    dropped: the binary mode command goes again and so do the same bytes,
    under a new seq, and a late answer to either counts. Every answer's
    received bytes are decoded, late or not, as each was a real exchange.
    """

    def __init__(self, adaptor):
        self.adaptor = adaptor
        self.enc = Encoder()
        self.dec = Decoder()
        self.txq = bytearray()
        self.sinks = {}
        self.exchanges = 0
        self.timeouts = 0
        self.raw = 0
        self.pending = set()
        self.head = 0
        self.sent_at = 0.0

    def write(self, chan, data):
        self.txq += self.enc.put(chan, data)

    def busy(self):
        return bool(self.txq or self.pending)

    def _send(self):
        w = self.adaptor.width
        self.pending.add(self.adaptor.send(
            bytes(self.txq[:self.head]).ljust(w, b"\x00")))
        self.sent_at = time.monotonic()

    def pump(self):
        """Keeps an exchange in flight and takes what is answered, waiting
        up to one reply."""
        if not self.pending:
            self.head = min(len(self.txq), self.adaptor.width)
            self._send()
        left = self.sent_at + REPLY_TIMEOUT - time.monotonic()
        for seq, got in self.adaptor.poll(left):
            if seq in self.pending:
                del self.txq[:self.head]
                self.pending.clear()
                self.exchanges += 1
            self.receive(got)
        if self.pending and \
                time.monotonic() - self.sent_at >= REPLY_TIMEOUT:
            self.timeouts += 1
            self.adaptor.binary_mode()
            self._send()

    def receive(self, got):
        self.raw += sum(1 for b in got if b not in FILL)
        for chan, b in self.dec.take(got):
            sink = self.sinks.get(chan)
            if sink:
                sink(bytes((b,)))


def open_link(args):
    path = args.device or find_device()
    return Link(Adaptor(path, 1 if args.one else 4, args.reverse))


def debug_sink(args):
    if not args.debug:
        return None
    f = open(args.debug, "ab", buffering=0)
    return f.write


class Direct:
    """The console straight on the cable."""

    def __init__(self, args):
        self.link = open_link(args)
        self.got = bytearray()
        self.link.sinks[CH_CONSOLE] = self.got.extend
        self.link.sinks[CH_DEBUG] = debug_sink(args)

    def write(self, data):
        self.link.write(CH_CONSOLE, data)

    def pump(self):
        """What the console printed since the last pump."""
        self.link.pump()
        got = bytes(self.got)
        self.got.clear()
        return got

    def finish(self):
        """Pumps until what was written has gone; returns what came."""
        got = bytearray()
        while self.link.busy():
            got += self.pump()
        return bytes(got)


class Served:
    """The console through a pocketlink.py serve, which keeps the link
    clocked between commands."""

    def __init__(self, sock):
        self.sock = sock

    def write(self, data):
        try:
            self.sock.sendall(data)
        except OSError as e:
            raise LinkError(f"the serve process went away ({e.strerror})")

    def pump(self):
        try:
            if not select.select([self.sock], [], [], 0.01)[0]:
                return b""
            got = self.sock.recv(4096)
        except OSError as e:
            raise LinkError(f"the serve process went away ({e.strerror})")
        if not got:
            raise LinkError("the serve process went away")
        return got

    def finish(self):
        return b""


def open_console(args):
    """The console through a serve listening on --socket, or else straight
    on the cable."""
    path = args.socket or default_socket()
    if os.path.exists(path):
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            s.connect(path)
            return Served(s)
        except OSError:
            s.close()
            if args.socket:
                raise LinkError(f"no pocketlink.py serve at {path}")
    return Direct(args)


def cmd_term(args):
    import termios
    import tty
    fd = sys.stdin.fileno()
    if not os.isatty(fd):
        raise LinkError("term needs a terminal on stdin; a script uses run")
    con = open_console(args)
    out = sys.stdout.buffer
    old = termios.tcgetattr(fd)
    sys.stderr.write("pocketlink: Ctrl-] quits\r\n")
    tty.setraw(fd)
    try:
        while True:
            if select.select([fd], [], [], 0)[0]:
                keys = os.read(fd, 64)
                if b"\x1d" in keys:
                    con.write(keys[:keys.index(b"\x1d")])
                    out.write(con.finish())
                    out.flush()
                    break
                con.write(keys)
            got = con.pump()
            if got:
                out.write(got)
                out.flush()
    finally:
        termios.tcsetattr(fd, termios.TCSADRAIN, old)
        sys.stderr.write("\n")
    return 0


def cmd_serve(args):
    """Keeps the link clocked, appends the console to --log, and serves
    run and term through a Unix socket: what a client writes is typed,
    and every client gets what the console prints while it is connected.
    A second socket, apf_socket(path), does the same for channel 2, the
    APF file monitor that apfmon.py talks to.
    """
    path = args.socket or default_socket()
    if os.path.exists(path):
        probe = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            probe.connect(path)
            probe.close()
            raise LinkError(f"a pocketlink.py serve is already at {path}")
        except OSError:
            probe.close()
            os.unlink(path)
    apath = apf_socket(path)
    if os.path.exists(apath):
        os.unlink(apath)
    link = open_link(args)
    log = open(args.log, "ab", buffering=0) if args.log else None
    echo = sys.stdout.buffer
    clients = []
    apf_clients = []
    # Each monitor client's bytes go to channel 2 a whole line at a time,
    # so two clients' lines do not mix.
    apf_pending = {}

    def send_all(group, b):
        for c in list(group):
            try:
                c.sendall(b)
            except OSError:
                group.remove(c)
                c.close()

    def take(b):
        if log:
            log.write(b)
        if not args.quiet:
            echo.write(b)
            echo.flush()
        send_all(clients, b)

    link.sinks[CH_CONSOLE] = take
    link.sinks[CH_DEBUG] = debug_sink(args)
    link.sinks[CH_APF] = lambda b: send_all(apf_clients, b)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    lsock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    lsock.bind(path)
    lsock.listen()
    asock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    asock.bind(apath)
    asock.listen()
    groups = {lsock: (clients, CH_CONSOLE), asock: (apf_clients, CH_APF)}
    sys.stderr.write(f"pocketlink: serving at {path}, the APF monitor at "
                     f"{apath}; Ctrl-C quits\n")
    try:
        while True:
            r = select.select([lsock, asock] + clients + apf_clients,
                              [], [], 0)[0]
            for s in r:
                if s in groups:
                    c, _ = s.accept()
                    # A client that stops reading is dropped, not waited
                    # for, so the link stays clocked.
                    c.setblocking(False)
                    groups[s][0].append(c)
                    if s is asock:
                        apf_pending[c] = bytearray()
                    continue
                group, chan = (clients, CH_CONSOLE) if s in clients \
                    else (apf_clients, CH_APF)
                try:
                    data = s.recv(4096)
                except OSError:
                    data = b""
                if data and chan == CH_APF:
                    pend = apf_pending[s]
                    pend += data
                    end = pend.rfind(b"\n") + 1
                    if end:
                        link.write(chan, bytes(pend[:end]))
                        del pend[:end]
                elif data:
                    link.write(chan, data)
                else:
                    group.remove(s)
                    apf_pending.pop(s, None)
                    s.close()
            link.pump()
    finally:
        lsock.close()
        asock.close()
        for p in (path, apath):
            try:
                os.unlink(p)
            except OSError:
                pass


class Steps(argparse.Action):
    """Keeps --send, --type, --expect and --wait in the order given."""

    def __call__(self, parser, ns, value, option=None):
        steps = getattr(ns, "steps", None) or []
        steps.append((self.dest, value))
        ns.steps = steps


def cmd_run(args):
    con = open_console(args)
    console = bytearray()
    log = open(args.log, "ab", buffering=0) if args.log else None
    echo = sys.stdout.buffer

    def take(b):
        if not b:
            return
        console.extend(b)
        if log:
            log.write(b)
        if not args.quiet:
            echo.write(b)
            echo.flush()

    seen = 0
    for kind, value in getattr(args, "steps", None) or []:
        if kind == "send":
            con.write(value.encode() + b"\r")
        elif kind == "type":
            con.write(codecs.decode(value, "unicode_escape")
                      .encode("latin-1"))
        elif kind == "wait":
            end = time.monotonic() + float(value)
            while time.monotonic() < end:
                take(con.pump())
        elif kind == "expect":
            pat = re.compile(value.encode())
            end = time.monotonic() + args.timeout
            while True:
                m = pat.search(console, seen)
                if m:
                    seen = m.end()
                    break
                if time.monotonic() >= end:
                    sys.stderr.write(f"\npocketlink: timed out after "
                                     f"{args.timeout} s waiting for "
                                     f"{value!r}\n")
                    return 1
                take(con.pump())
    take(con.finish())
    return 0


def cmd_probe(args):
    link = open_link(args)
    counts = {}
    link.sinks.update({c: (lambda c: lambda b: counts.__setitem__(
        c, counts.get(c, 0) + 1))(c) for c in range(CHANNELS)})
    start = time.monotonic()
    while link.exchanges < args.count:
        link.pump()
    dt = time.monotonic() - start
    w = link.adaptor.width
    print(f"{link.exchanges} exchanges of {w} in {dt:.2f} s: "
          f"{link.exchanges / dt:.0f}/s, {w * link.exchanges / dt:.0f} B/s "
          f"each way; {link.timeouts} lost replies, "
          f"{link.adaptor.bad_chk} replies whose chk differs from ours")
    print(f"{link.raw} bytes that were not fill; data by channel: "
          f"{counts or 0}")
    if not link.raw:
        print("only fill came back: the cable is on nothing, or on a core "
              "that is not running a link firmware with output waiting")
    return 0


def main():
    p = argparse.ArgumentParser(
        description="The Pocket's debug link over the nanoloop cable.")
    p.add_argument("--device", help="the raw MIDI device; found by name "
                   "in /proc/asound/cards when left out")
    p.add_argument("--debug", metavar="FILE",
                   help="append channel 1, the developer's debug output")
    p.add_argument("--socket", metavar="PATH",
                   help="where serve listens and run and term look for "
                   f"it (default {default_socket()})")
    p.add_argument("--one", action="store_true",
                   help="exchange one byte a message instead of four")
    p.add_argument("--reverse", action="store_true",
                   help="the four bytes of a message go on the wire last "
                   "first")
    sub = p.add_subparsers(dest="cmd")

    sub.add_parser("term", help="an interactive terminal (the default)")

    r = sub.add_parser("run", help="a script: steps in the order given")
    r.add_argument("--send", action=Steps, metavar="LINE",
                   help="type LINE and Enter")
    r.add_argument("--type", action=Steps, metavar="TEXT",
                   help="type TEXT, with escapes such as \\x03 for Ctrl-C")
    r.add_argument("--expect", action=Steps, metavar="REGEX",
                   help="wait until the console prints a match, after the "
                   "last one")
    r.add_argument("--wait", action=Steps, metavar="SECONDS",
                   help="keep the link going this long")
    r.add_argument("--timeout", type=float, default=10.0,
                   help="seconds an --expect waits (default 10)")
    r.add_argument("--log", metavar="FILE",
                   help="append everything the console prints")
    r.add_argument("--quiet", action="store_true",
                   help="do not echo the console to stdout")

    sv = sub.add_parser("serve", help="keep the link clocked for run and "
                        "term to use, across commands")
    sv.add_argument("--log", metavar="FILE",
                    help="append everything the console prints")
    sv.add_argument("--quiet", action="store_true",
                    help="do not echo the console to stdout")

    pr = sub.add_parser("probe", help="measure the link and say what "
                        "answers")
    pr.add_argument("--count", type=int, default=400)

    args = p.parse_args()
    try:
        if args.cmd == "run":
            return cmd_run(args)
        if args.cmd == "probe":
            return cmd_probe(args)
        if args.cmd == "serve":
            return cmd_serve(args)
        return cmd_term(args)
    except LinkError as e:
        sys.stderr.write(f"pocketlink: {e}\n")
        return 2
    except KeyboardInterrupt:
        return 130


if __name__ == "__main__":
    sys.exit(main())
