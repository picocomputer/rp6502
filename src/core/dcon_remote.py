#!/usr/bin/env python3
#
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

"""The debug console's proxy on MiSTer's Linux, and the framing of its
stream, which src/core/dcon.py shares.

The MiSTer core's firmware keeps the debug console's block,
src/core/com/dcon.h, in the DDR3, which MiSTer's Linux reaches through
/dev/mem. A tool on another computer cannot, and an ssh round trip for each
word would be far too slow, so dcon.py's mister transport runs this script
on the MiSTer, over ssh, with nothing on the MiSTer's card: it sends the
script on ssh's stdin, and a few lines of bootstrap there read it and run
it. The script plays the tool's part of the block, polling it in a tight
loop, and streams it on stdin and stdout as the Pocket's firmware streams
its block on the link port, src/core/com/dcon_link.h: the framing of
src/core/com/link_frame.h, the console on channel 0 both ways, and control
lines on channel 3, the same lines both ways, the status line among them.
So dcon.py speaks to both alike.

The console's output goes no further ahead of the tool than WINDOW bytes:
the tool says what it has taken with one more control line, which the
Pocket's firmware has no use for,

    got N        the console bytes the tool has taken, modulo 2^32

so a tool that stops reading stops the reads of the ring, as one that
stops clocking the Pocket's link does, rather than filling the pipes of ssh
first, and a paced console lets it go after a second. The tool's words of
the block are written only while the block is whole: until the RP6502
core has run, the DDR3 there may be another core's. No status line goes
while it is not, so a tool finds no debug console; a release firmware
clears the block's id at its start, so one an earlier boot left is not
taken for the console. A reset loads the core again through Main's
/dev/MiSTer_cmd, the .rbf or .mgl named on the command line, or else the
one Main wrote to /tmp/STARTPATH, which it does with MiSTer.ini's
log_file_entry=1. The DDR3 keeps the block through it, so a tool that
asked for pacing captures the start.

    python3 dcon_remote.py BASE MAX [CORE]

BASE and MAX are the block's place in the DDR3 and the most it may hold,
src/host/mister/gen/version.py's DCON_BASE and DCON_MAX, which dcon.py
passes. It ends when stdin does.
"""

import mmap
import os
import select
import struct
import sys
import time

# link_frame.h
FILL = (0x00, 0xFF)
CHAN = 0xF0
ESC = 0xFE
ESC_XOR = 0x20
CHANNELS = 8
RENAME = 64
CH_CONSOLE = 0
CH_CONTROL = 3

# dcon.h's block, version 1: the header's words by their offsets.
ID = b"RP6502 DCON\0\0\0\0\0"
ID_WORDS = struct.unpack("<4I", ID)
VERSION = 1
HEADER = 76
(W_VERSION, W_BOOT, W_OUT_OFF, W_OUT_SIZE, W_IN_OFF, W_IN_SIZE, W_OUT_WR,
 W_OUT_RD, W_IN_WR, W_IN_RD, W_DROPPED, W_PACE, W_RELEASED, W_BRK,
 W_BRK_SEEN) = range(4, 19)

# dcon_link.h's status line's pace, and its longest control line.
ST_MIN_S = 0.1
ST_MAX_S = 0.25
LINE_MAX = 32
# The console's output the tool has not said it took, at most.
WINDOW = 2048
# The poll's pace while nothing happens.
POLL_S = 0.001

CMD = "/dev/MiSTer_cmd"
STARTPATH = "/tmp/STARTPATH"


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
    """link_frame.c's decoder, on no channel until a switch names one."""

    def __init__(self):
        self.chan = None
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
            esc, self.esc = self.esc, False
            if self.chan is not None:
                yield self.chan, (w ^ ESC_XOR) if esc else w


class Block:
    """The block through /dev/mem, which O_SYNC maps uncached, where an
    access that is not aligned faults. So every read is of whole aligned
    words, through a view of 32-bit words, and so is every write of a
    header word, which the firmware reads as one; a ring's bytes are
    written a byte at a time."""

    def __init__(self, base, size):
        fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
        try:
            self.mm = mmap.mmap(fd, size, mmap.MAP_SHARED,
                                mmap.PROT_READ | mmap.PROT_WRITE, offset=base)
        finally:
            os.close(fd)
        self.size = size
        self.words = memoryview(self.mm).cast("I")
        self.bytes = memoryview(self.mm).cast("B")

    def word(self, i):
        return self.words[i]

    def set(self, i, v):
        self.words[i] = v & 0xFFFFFFFF

    def read(self, at, n):
        """n bytes from at, read as the aligned words that hold them."""
        first = at // 4
        last = (at + n + 3) // 4
        words = self.words[first:last].tolist()
        raw = struct.pack(f"<{len(words)}I", *words)
        return raw[at - first * 4:at - first * 4 + n]

    def whole(self):
        """The block's id and version are there, and its rings fit."""
        if tuple(self.words[0:4].tolist()) != ID_WORDS or \
                self.word(W_VERSION) != VERSION:
            return False
        oo, os_, io, is_ = (self.word(W_OUT_OFF), self.word(W_OUT_SIZE),
                            self.word(W_IN_OFF), self.word(W_IN_SIZE))
        return (oo == HEADER and os_ >= 8 and io == oo + os_ and is_ >= 8
                and io + is_ <= self.size)


class Proxy:
    """The tool's part of the block, streamed on stdin and stdout."""

    def __init__(self, block, core):
        self.block = block
        self.core = core
        self.enc = Encoder()
        self.dec = Decoder()
        self.pend = bytearray()
        self.line = bytearray()
        self.line_over = False
        self.in_got = 0
        self.sent = 0
        self.acked = 0
        self.st_at = 0.0
        self.st_ask = True
        self.st_last = None
        self.typed = bytearray()
        self.hold = False

    def in_room(self):
        b = self.block
        size = b.word(W_IN_SIZE)
        return (b.word(W_IN_RD) + size - 1 - b.word(W_IN_WR)) % size

    def control(self, line):
        """A control line. The tool's words of the block are written only
        while the block is whole: the DDR3 there may be another core's."""
        b = self.block
        words = line.split()
        if len(words) == 3 and words[0] == "pace" and \
                words[1].isdigit() and words[2].isdigit():
            if b.whole():
                b.set(W_PACE, int(words[2]) << 1 | (int(words[1]) & 1))
        elif words == ["brk"]:
            if b.whole():
                b.set(W_BRK, b.word(W_BRK) + 1)
        elif len(words) == 2 and words[0] == "hold" and words[1].isdigit():
            self.hold = int(words[1]) != 0
        elif words == ["skip"]:
            if b.whole():
                b.set(W_OUT_RD, b.word(W_OUT_WR))
        elif words == ["credit"]:
            self.st_ask = True
        elif words == ["reset"]:
            self.reset()
        elif len(words) == 2 and words[0] == "got" and words[1].isdigit():
            self.acked = int(words[1]) & 0xFFFFFFFF

    def reset(self):
        """Main loads the core again."""
        core = self.core
        if not core:
            try:
                with open(STARTPATH) as f:
                    core = f.read().strip()
            except OSError:
                pass
        if not core:
            sys.stderr.write("dcon_remote: a reset needs the core's .rbf or "
                             ".mgl on the MiSTer (dcon.py --core PATH)\n")
            return
        try:
            with open(CMD, "w") as f:
                f.write(f"load_core {core}\n")
        except OSError as e:
            sys.stderr.write(f"dcon_remote: {CMD}: {e.strerror}\n")

    def control_byte(self, b):
        if b == 0x0D:
            return
        if b != 0x0A:
            if len(self.line) + 1 < LINE_MAX:
                self.line.append(b)
            else:
                self.line_over = True
            return
        if not self.line_over:
            self.control(self.line.decode("latin-1"))
        self.line.clear()
        self.line_over = False

    def rx(self, data):
        """What the tool sent: console bytes to the input ring, as it has
        room, and control lines."""
        for ch, b in self.dec.take(data):
            if ch == CH_CONSOLE:
                self.in_got = (self.in_got + 1) & 0xFFFFFFFF
                self.typed.append(b)
            elif ch == CH_CONTROL:
                self.control_byte(b)

    def type_in(self):
        """Typed bytes into the input ring. The tool sends no more than
        the status line's room, so a byte with none is dropped, as the
        Pocket's firmware drops it."""
        b = self.block
        if not self.typed:
            return
        size, base = b.word(W_IN_SIZE), b.word(W_IN_OFF)
        rd, wr = b.word(W_IN_RD), b.word(W_IN_WR)
        if rd >= size or wr >= size:
            self.typed.clear()
            return
        for c in self.typed:
            if (wr + 1) % size == rd:
                break
            b.bytes[base + wr] = c
            wr = (wr + 1) % size
        self.typed.clear()
        b.set(W_IN_WR, wr)

    def status(self, now):
        """The status line, when it is due."""
        b = self.block
        boot, pace, released = b.word(W_BOOT), b.word(W_PACE), b.word(W_RELEASED)
        room = self.in_room()
        changed = (boot, pace, released, room) != self.st_last
        since = now - self.st_at
        if not self.st_ask and not (changed and since >= ST_MIN_S) and \
                since < ST_MAX_S:
            return
        line = "st %d %d %d %d %d %d %d %d\n" % (
            boot, b.word(W_DROPPED), pace, released, room, self.in_got,
            b.word(W_OUT_SIZE), b.word(W_IN_SIZE))
        self.pend += self.enc.put(CH_CONTROL, line.encode("ascii"))
        self.st_at = now
        self.st_ask = False
        self.st_last = (boot, pace, released, room)

    def tx(self):
        """The output the ring holds, as far as the window lets it go, and
        out_rd moved past it."""
        b = self.block
        size, base = b.word(W_OUT_SIZE), b.word(W_OUT_OFF)
        rd, wr = b.word(W_OUT_RD), b.word(W_OUT_WR)
        if rd >= size:
            rd = 0
        if self.hold or wr >= size or rd == wr:
            return
        room = WINDOW - ((self.sent - self.acked) & 0xFFFFFFFF)
        n = min((wr - rd) % size, max(room, 0))
        if n <= 0:
            return
        first = min(n, size - rd)
        out = b.read(base + rd, first)
        if n > first:
            out += b.read(base, n - first)
        b.set(W_OUT_RD, (rd + n) % size)
        self.sent = (self.sent + n) & 0xFFFFFFFF
        self.pend += self.enc.put(CH_CONSOLE, out)

    def run(self):
        os.set_blocking(0, False)
        os.set_blocking(1, False)
        whole = False
        while True:
            wait = POLL_S
            r, w, _ = select.select([0], [1] if self.pend else [], [], wait)
            if 0 in r:
                try:
                    data = os.read(0, 4096)
                except BlockingIOError:
                    data = None
                if data == b"":
                    return
                if data:
                    self.rx(data)
            if self.block.whole():
                if not whole:
                    self.st_ask = True
                whole = True
                self.type_in()
                self.status(time.monotonic())
                # Nothing more is taken from the ring while stdout holds
                # what came before.
                if len(self.pend) < 4096:
                    self.tx()
            else:
                whole = False
                self.typed.clear()
            if self.pend:
                try:
                    n = os.write(1, self.pend)
                    del self.pend[:n]
                except BlockingIOError:
                    pass


def main(argv):
    if len(argv) not in (3, 4):
        sys.stderr.write("usage: dcon_remote.py BASE MAX [CORE]\n")
        return 2
    base, size = int(argv[1], 0), int(argv[2], 0)
    core = argv[3] if len(argv) > 3 else ""
    try:
        block = Block(base, size)
    except OSError as e:
        sys.stderr.write(f"dcon_remote: /dev/mem at {base:#x}: {e.strerror}\n")
        return 2
    try:
        Proxy(block, core).run()
    except (BrokenPipeError, KeyboardInterrupt):
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
