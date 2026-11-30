#!/usr/bin/env python3
#
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

"""The tool's end of the debug console of a firmware built with
RP6502_CONSOLE_DEBUG: the console in a block of the machine's memory, which
src/core/com/dcon.h lays out. It reads the output ring, types into the input
ring, asks for breaks and starts, and sets the pace word.

    python3 src/core/dcon.py -d probe:SERIAL term
    python3 src/core/dcon.py -d probe:SERIAL --paced run --reset --expect ']'
    python3 src/core/dcon.py -d pocket --paced serve --log console.txt
    SSHPASS=1 python3 src/core/dcon.py -d mister:192.168.1.80 term

A device names the transport that reaches the block:

    probe[:SERIAL]   a CMSIS-DAP debug probe on the SWD port of a Pico, RIA
                     or VGA, through OpenOCD
    pocket[:MIDI]    an Analogue Pocket's link port, through the nanoloop USB
                     cable at the raw MIDI device MIDI, found by name when
                     left out; the firmware's proxy, core/com/dcon_link.h,
                     streams the block
    mister[:HOST]    a MiSTer, whose block is in its DDR3, over ssh to HOST,
                     root@MiSTer when left out, as root when it names no
                     user; src/core/dcon_remote.py runs there and streams
                     the block. With SSHPASS set, sshpass -e gives ssh the
                     password. --core names the .rbf or .mgl on the MiSTer
                     that a reset loads.

Unpaced, the default, the tool only watches: the firmware drops and counts
what the ring has no room for, and a tool that is slow, or stops, never
holds the machine up. Paced (--paced), the machine waits for the tool, so
a capture has no gaps; a tool that stops reading for a second is let go,
which the tool reports and asks again. A paced --reset starts the machine
again with the pace word set, so the capture starts at its first byte.

serve holds the device for a session, and run and term then go through it,
at a Unix socket of the device's own or --socket; on a Pocket it also
serves the APF file monitor that src/host/pocket/link/apfmon.py talks to.

A paced --reset on a MiSTer loads the core again, which keeps the DDR3,
so the capture starts at the firmware's first byte too.

It is also the console device of build.Board, for the bench's tests:
build.Board("probe:SERIAL", None, paced=True).
"""

import argparse
import codecs
import os
import re
import select
import shlex
import socket
import struct
import subprocess
import sys
import threading
import time

import build
import rp6502
from dcon_remote import (CH_CONSOLE, CH_CONTROL, CHANNELS, FILL, Decoder,
                         Encoder)

# dcon.h's block, version 1.
ID = b"RP6502 DCON\0\0\0\0\0"
ID_WORDS = struct.unpack("<4I", ID)
VERSION = 1
HEADER = 76
OUT_RD, IN_WR, PACE, BRK = 44, 48, 60, 68
# The firmware lets a paced tool go after this long without a read.
RELEASE_S = 1.0


class Status:
    """The words of the block's header that a tool watches."""

    def __init__(self, boot, dropped, pace, released, out_size, in_size,
                 in_room=None, in_got=None):
        self.boot = boot
        self.dropped = dropped
        self.pace = pace
        self.released = released
        self.out_size = out_size
        self.in_size = in_size
        # A stream's credit, dcon_link.h's status line.
        self.in_room = in_room
        self.in_got = in_got

    def paced(self):
        """Pacing is in force."""
        return bool(self.pace & 1) and self.pace != self.released


class Lost(Exception):
    """The block is not where it was: the chip runs other firmware, or
    none yet."""


class ProbeTransport:
    """The block in the RAM of a Pico, through a CMSIS-DAP probe on its SWD
    port. OpenOCD reaches the RP2350 through the memory access port of its
    cores alone (build.OpenOCD), so no core is examined or halted, and the
    firmware never knows. Each poll is one Tcl command, which reads the
    header, takes the output, and gives the input the ring has room for."""

    RAM = (0x20000000, 0x20082000)
    # A reboot is the SDK's watchdog_reboot(0, 0, 0), made through the
    # registers' atomic set and clear aliases: the watchdog stopped, no boot
    # vector in scratch 4, everything but the oscillators chosen for the
    # watchdog to reset, and the watchdog triggered. A SYSRESETREQ resets
    # the cores and leaves the rest as it was, which a RIA does not boot
    # from.
    REBOOT = (
        (0x400D8000 + 0x3000, 0x40000000),    # WATCHDOG CTRL clear ENABLE
        (0x400D801C, 0),                      # WATCHDOG SCRATCH4
        (0x40018008 + 0x2000, 0x01FFFFF3),    # PSM WDSEL set, not ROSC, XOSC
        (0x400D8000 + 0x2000, 0x80000000),    # WATCHDOG CTRL set TRIGGER
    )

    TCL = r"""
proc rp6502_dcon_find {lo hi id0 id1 id2} {
    for {set a $lo} {$a < $hi} {incr a 4096} {
        set i 0
        foreach v [rp2350.ahb0 read_memory $a 32 1024] {
            if {$v == $id0} {
                set at [expr {$a + $i * 4}]
                lassign [rp2350.ahb0 read_memory $at 32 5] w0 w1 w2 w3 ver
                if {$w1 == $id1 && $w2 == $id2 && $w3 == 0 && $ver == 1} { return $at }
            }
            incr i
        }
    }
    return 0
}
proc rp6502_dcon_ring {buf size from to} {
    if {$to > $from} {
        return [rp2350.ahb0 read_memory [expr {$buf + $from}] 8 [expr {$to - $from}]]
    }
    set out [rp2350.ahb0 read_memory [expr {$buf + $from}] 8 [expr {$size - $from}]]
    if {$to > 0} { set out [concat $out [rp2350.ahb0 read_memory $buf 8 $to]] }
    return $out
}
proc rp6502_dcon_io {cb id0 id1 id2 take tx} {
    lassign [rp2350.ahb0 read_memory $cb 32 19] \
        w0 w1 w2 w3 ver boot oo os io is ow or iw ir drop pace rel brk seen
    if {$w0 != $id0 || $w1 != $id1 || $w2 != $id2 || $w3 != 0 || $ver != 1} {
        return lost
    }
    set out {}
    if {$take && $ow < $os && $ow != $or} {
        if {$or >= $os} { set or 0 }
        set out [rp6502_dcon_ring [expr {$cb + $oo}] $os $or $ow]
        rp2350.ahb0 write_memory [expr {$cb + 44}] 32 $ow
    }
    set sent 0
    set want [llength $tx]
    if {$want && $iw < $is && $ir < $is} {
        set sent [expr {($ir + $is - 1 - $iw) % $is}]
        if {$sent > $want} { set sent $want }
        set first [expr {$is - $iw}]
        if {$first > $sent} { set first $sent }
        set ib [expr {$cb + $io}]
        if {$first > 0} {
            rp2350.ahb0 write_memory [expr {$ib + $iw}] 8 [lrange $tx 0 [expr {$first - 1}]]
        }
        if {$sent > $first} {
            rp2350.ahb0 write_memory $ib 8 [lrange $tx $first [expr {$sent - 1}]]
        }
        if {$sent > 0} {
            rp2350.ahb0 write_memory [expr {$cb + 48}] 32 [expr {($iw + $sent) % $is}]
        }
    }
    return "$sent $boot $drop $pace $rel $os $is $out"
}
proc rp6502_dcon_word {addr value} {
    rp2350.ahb0 write_memory $addr 32 [expr {$value & 0xFFFFFFFF}]
}
"""

    def __init__(self, serial=None):
        self.serial = serial
        self.ocd = None
        self.cb = 0

    def __str__(self):
        return f"probe:{self.serial}" if self.serial else "probe"

    def open(self):
        """Starts OpenOCD on the probe and finds the block."""
        self.ocd = build.OpenOCD(self.serial, self.TCL)
        try:
            self.find()
        except Exception:
            self.close()
            raise

    def find(self):
        """Searches the RAM for the block's id."""
        text = self.ocd.command("rp6502_dcon_find %d %d %d %d %d" % (
            *self.RAM, *ID_WORDS[:3])).strip()
        self.cb = int(text) if text.isdigit() else 0
        if not self.cb:
            raise Lost("no debug console in the chip on this probe; "
                       "build its firmware with RP6502_CONSOLE_DEBUG")

    def poll(self, tx, take=True):
        """One poll: what of tx the input ring took, the output, when `take`,
        and the Status. Lost when the block has gone; None when the probe
        could not read, as while the chip resets."""
        text = self.ocd.command("rp6502_dcon_io %d %d %d %d %d {%s}" % (
            self.cb, *ID_WORDS[:3], take, " ".join(str(b) for b in tx)))
        reply = text.split()
        if reply == ["lost"]:
            raise Lost("the debug console is gone from where it was")
        try:
            words = [int(w, 0) for w in reply]
        except ValueError:
            return None
        if len(words) < 7:
            return None
        sent, boot, dropped, pace, released, out_size, in_size = words[:7]
        out = bytes(words[7:])
        return sent, out, Status(boot, dropped, pace, released, out_size, in_size)

    def skip(self):
        """Leaves the output the ring holds unread: out_rd = out_wr."""
        self.ocd.command("rp6502_dcon_word %d [rp2350.ahb0 read_memory %d 32 1]" % (
            self.cb + OUT_RD, self.cb + OUT_RD - 4))

    def set_pace(self, pace):
        self.ocd.command("rp6502_dcon_word %d %d" % (self.cb + PACE, pace))

    def brk(self):
        """One more break asked for."""
        self.ocd.command("rp6502_dcon_word %d [expr {[rp2350.ahb0 read_memory %d 32 1] + 1}]" % (
            self.cb + BRK, self.cb + BRK))

    def reset(self):
        """Reboots the chip as its firmware does, keeping the RAM, and with it
        the block."""
        # The last write resets the chip, which may not answer it.
        for addr, value in self.REBOOT[:-1]:
            self.ocd.write_memory(addr, 32, [value])
        addr, value = self.REBOOT[-1]
        self.ocd.command("catch {rp2350.ahb0 write_memory %d 32 %d}" % (addr, value))

    def read_memory(self, addr, width, count):
        return self.ocd.read_memory(addr, width, count)

    def write_memory(self, addr, width, values):
        self.ocd.write_memory(addr, width, values)

    def close(self):
        if self.ocd:
            self.ocd.close()
            self.ocd = None


# ---- the Pocket's link ----------------------------------------------------
#
# The Pocket's memory cannot be reached, so its firmware runs a proxy of the
# block, src/core/com/dcon_link.h, on the link port, and the Analogue Pocket
# nanoloop USB cable clocks the port. The cable is a USB-MIDI device. In its
# binary mode it is the clock master of the Game Boy link port: each SysEx
# message sent to it makes it exchange 1 or 4 bytes with the Pocket, both
# ways at once, and it answers with the bytes it received. It drops a
# message sent while one is in flight, so exactly one is kept in flight. The
# framing of those bytes is src/core/com/link_frame.h's. Linux only: it opens
# the ALSA raw MIDI device, /dev/snd/midiC<n>D0.

CARD_NAME = "Analogue Pocket nanoloop USB"

# Binary mode, as nanoloop's own page sends it: "NAN" 'b' and 26. The
# cable acknowledges it with an exchange-shaped message of seq 0.
BINARY_MODE = bytes.fromhex("F07E4E0701004E414E621A00F7")
EXCHANGE = bytes.fromhex("F07E000702")

# link_frame.h's channels, the console's and control's from
# dcon_remote.py, which also has its Encoder and Decoder.
CH_APF = 2  # the APF file monitor, src/host/pocket/sw/link_apf.h

# An exchange takes about 2 ms. One not answered in this long is taken as
# dropped by the cable and sent again; a late answer still counts.
REPLY_TIMEOUT = 1.0


class LinkError(Exception):
    pass


def find_midi():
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


class Adaptor:
    """The cable in binary mode."""

    def __init__(self, path, width=4, reverse=False):
        try:
            self.fd = os.open(path, os.O_RDWR | os.O_NONBLOCK)
        except OSError as e:
            raise LinkError(f"cannot open {path}: {e.strerror}"
                            " (is the user in the audio group, and is no"
                            " other tool using the cable?)")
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

    def close(self):
        self.adaptor.close()


def open_link(midi=None, one=False, reverse=False):
    """The link on the cable at the raw MIDI device `midi`, found by name
    when None."""
    return Link(Adaptor(midi or find_midi(), 1 if one else 4, reverse))


class StreamTransport:
    """The block of a machine whose memory the tool cannot reach, through a
    proxy that plays the tool's part of the block there and streams it:
    dcon_link.h's protocol, framed as link_frame.h has it. The tool's words
    go as control lines, and the header comes back in the status lines.
    Typed bytes go no faster than the status lines' credit. A kind of
    stream gives connect, which makes its link: an object with write(chan,
    data), pump(), busy(), close(), sinks and enc, as Link has."""

    serial = None

    def __init__(self):
        self.link = None
        self.lock = threading.Lock()
        self.control = bytearray()
        self.out = bytearray()
        self.line = bytearray()
        self.status = None
        self.sent = 0
        self.credit_asked = False
        self.held = False

    def connect(self):
        raise NotImplementedError

    def sinks(self):
        return {CH_CONSOLE: self.out.extend, CH_CONTROL: self.take_control}

    def open(self):
        """Makes the link and asks for a status line."""
        self.link = self.connect()
        self.link.sinks = self.sinks()
        self.say("credit")

    def find(self):
        """The proxy is always where the link is."""

    def say(self, line):
        """A control line, sent with the next exchange."""
        with self.lock:
            self.control += line.encode("ascii") + b"\n"

    def take_control(self, b):
        if b != b"\n":
            self.line += b
            return
        words = bytes(self.line).split()
        self.line.clear()
        if len(words) != 9 or words[0] != b"st":
            return
        try:
            boot, dropped, pace, released, in_room, in_got, out_size, in_size = \
                (int(w) for w in words[1:])
        except ValueError:
            return
        last = self.status
        if last is None or boot != last.boot:
            # A start of the firmware, or the first line: what was typed
            # before it is gone, and its decoder waits for a switch.
            self.sent = in_got
            self.link.enc = Encoder()
            if last is not None and self.held:
                # A start of the firmware holds nothing.
                self.say("hold 1")
        self.status = Status(boot, dropped, pace, released, out_size, in_size,
                             in_room, in_got)
        self.credit_asked = False

    def flush_queues(self):
        with self.lock:
            control, self.control = bytes(self.control), bytearray()
        if control:
            self.link.write(CH_CONTROL, control)

    def took(self, n):
        """The tool has taken n more bytes of the console's output."""

    def poll(self, tx, take=True):
        """One exchange: what of tx the credit took, the output, and the
        Status of the last status line; None before the first. Not taking,
        the proxy holds the console's output in the ring, as a tool that
        hangs leaves it there, and typed bytes and control go on. Output
        already on its way when the hold arrives is returned all the
        same."""
        if self.held == take:
            self.held = not take
            self.say(f"hold {int(self.held)}")
        self.flush_queues()
        sent = 0
        s = self.status
        if tx and s is not None:
            credit = s.in_room - ((self.sent - s.in_got) & 0xFFFFFFFF)
            sent = max(0, min(len(tx), credit))
            if sent:
                self.link.write(CH_CONSOLE, tx[:sent])
                self.sent = (self.sent + sent) & 0xFFFFFFFF
            elif not self.credit_asked:
                self.link.write(CH_CONTROL, b"credit\n")
                self.credit_asked = True
        self.link.pump()
        if self.status is None:
            return None
        out = bytes(self.out)
        self.out.clear()
        if out:
            self.took(len(out))
        return sent, out, self.status

    def skip(self):
        """Leaves the output the ring holds unsent."""
        self.say("skip")

    def set_pace(self, pace):
        self.say(f"pace {pace & 1} {(pace >> 1) & 0x7FFFFFFF}")

    def brk(self):
        self.say("brk")

    def reset(self):
        """Starts the firmware again, keeping the block."""
        self.say("reset")

    def close(self):
        """Sends what waits, such as a last pace line, and lets the link
        go."""
        if not self.link:
            return
        try:
            self.flush_queues()
            end = time.monotonic() + 2
            while self.link.busy() and time.monotonic() < end:
                self.link.pump()
        except (LinkError, OSError):
            pass
        self.link.close()
        self.link = None


class PocketTransport(StreamTransport):
    """The block of an Analogue Pocket, through the proxy its firmware runs
    on the link port, dcon_link.h, over the nanoloop cable. Each poll is one
    exchange of the link. The APF file monitor's channel rides along for a
    serve's APF socket."""

    def __init__(self, midi=None, one=False, reverse=False):
        super().__init__()
        self.midi = midi
        self.one = one
        self.reverse = reverse
        self.apf_tx = bytearray()
        self.apf_rx = bytearray()

    def __str__(self):
        return f"pocket:{self.midi}" if self.midi else "pocket"

    def connect(self):
        """Puts the cable in binary mode."""
        return open_link(self.midi, self.one, self.reverse)

    def sinks(self):
        return {**super().sinks(), CH_APF: self.take_apf}

    def take_apf(self, b):
        with self.lock:
            self.apf_rx += b

    def apf_send(self, data):
        """Bytes for the APF file monitor, on channel 2."""
        with self.lock:
            self.apf_tx += data

    def apf_take(self):
        """What the APF file monitor sent since the last call."""
        with self.lock:
            got, self.apf_rx = bytes(self.apf_rx), bytearray()
        return got

    def flush_queues(self):
        super().flush_queues()
        with self.lock:
            apf, self.apf_tx = bytes(self.apf_tx), bytearray()
        if apf:
            self.link.write(CH_APF, apf)


# ---- MiSTer, over ssh -----------------------------------------------------
#
# The MiSTer's block is in its DDR3, at src/host/mister/gen/version.py's
# DCON_BASE, which its Linux maps through /dev/mem. dcon_remote.py runs
# there as the block's proxy, sent on ssh's stdin to a bootstrap that reads
# it and runs it, and its stdin and stdout then carry dcon_link.h's stream.

REMOTE = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                      "dcon_remote.py")
# Reads the script, its length the first argument, and runs it with the
# rest. It reads stdin unbuffered, so nothing after the script is lost.
BOOTSTRAP = """import os, sys
n = int(sys.argv[1])
b = b""
while len(b) < n:
    c = os.read(0, n - len(b))
    if not c:
        sys.exit(1)
    b += c
sys.argv = ["dcon_remote.py"] + sys.argv[2:]
exec(compile(b, "dcon_remote.py", "exec"))
"""
# A got line once this much more is taken, or once this long has passed.
GOT_BYTES = 512
GOT_S = 0.05


def ssh_command(host):
    """The ssh command to the MiSTer at host, as root when it names no
    user, through sshpass -e when SSHPASS is set."""
    if "@" not in host:
        host = f"root@{host}"
    cmd = ["ssh", "-T", "-o", "ConnectTimeout=10",
           "-o", "ServerAliveInterval=5", "-o", "ServerAliveCountMax=3"]
    if os.environ.get("SSHPASS"):
        return ["sshpass", "-e"] + cmd + [host]
    return cmd + ["-o", "BatchMode=yes", host]


def mister_layout():
    """version.py's DCON_BASE and DCON_MAX."""
    v = build.load_module(build.ROOT / "src/host/mister/gen/version.py",
                          "mister_version")
    return v.DCON_BASE, v.DCON_MAX


class RemoteLink:
    """The stream over ssh, with Link's interface: queue bytes on a
    channel, pump."""

    def __init__(self, host, core=None):
        base, size = mister_layout()
        with open(REMOTE, "rb") as f:
            script = f.read()
        remote = " ".join(shlex.quote(a) for a in (
            "python3", "-u", "-c", BOOTSTRAP, str(len(script)), hex(base),
            hex(size)) + ((core,) if core else ()))
        cmd = ssh_command(host) + [remote]
        try:
            self.proc = subprocess.Popen(cmd, stdin=subprocess.PIPE,
                                         stdout=subprocess.PIPE, bufsize=0)
        except OSError as e:
            raise LinkError(f"cannot run {cmd[0]}: {e.strerror}")
        self.host = host
        self.enc = Encoder()
        self.dec = Decoder()
        self.txq = bytearray(script)
        self.sinks = {}
        os.set_blocking(self.proc.stdin.fileno(), False)
        os.set_blocking(self.proc.stdout.fileno(), False)

    def write(self, chan, data):
        self.txq += self.enc.put(chan, data)

    def busy(self):
        return bool(self.txq)

    def pump(self, timeout=0.01):
        """Sends what it can of what waits, and takes what came, waiting
        up to timeout for it."""
        out, inp = self.proc.stdout.fileno(), self.proc.stdin.fileno()
        r, w, _ = select.select([out], [inp] if self.txq else [], [], timeout)
        if w:
            try:
                del self.txq[:os.write(inp, self.txq)]
            except BlockingIOError:
                pass
            except OSError as e:
                raise LinkError(f"ssh to {self.host} went away ({e.strerror})")
        if r:
            try:
                got = os.read(out, 65536)
            except BlockingIOError:
                got = None
            if got == b"":
                raise LinkError(f"ssh to {self.host} ended "
                                f"(status {self.proc.wait()})")
            if got:
                for chan, b in self.dec.take(got):
                    sink = self.sinks.get(chan)
                    if sink:
                        sink(bytes((b,)))

    def close(self):
        try:
            self.proc.stdin.close()
        except OSError:
            pass
        try:
            self.proc.wait(2)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()


class MisterTransport(StreamTransport):
    """The block of a MiSTer, through dcon_remote.py on its Linux over ssh.
    The tool says what it has taken, so the proxy reads the ring no faster
    than the tool takes it. A reset loads `core`, an .rbf or .mgl on the
    MiSTer, again."""

    def __init__(self, host=None, core=None):
        super().__init__()
        self.host = host
        self.core = core
        self.got = 0
        self.got_said = 0
        self.got_at = 0.0

    def __str__(self):
        return f"mister:{self.host}" if self.host else "mister"

    def connect(self):
        return RemoteLink(self.host or "MiSTer", self.core)

    def took(self, n):
        self.got = (self.got + n) & 0xFFFFFFFF
        now = time.monotonic()
        if (self.got - self.got_said) & 0xFFFFFFFF >= GOT_BYTES or \
                now - self.got_at >= GOT_S:
            self.say(f"got {self.got}")
            self.got_said = self.got
            self.got_at = now


def transport(device, one=False, reverse=False, core=None):
    """The transport a device string names, or None for one that is not
    the debug console's. `one` and `reverse` are a Pocket link's, and
    `core` a MiSTer's."""
    kind, _, arg = device.partition(":")
    if kind == "probe":
        return ProbeTransport(arg or None)
    if kind == "pocket":
        return PocketTransport(arg or None, one, reverse)
    if kind == "mister":
        return MisterTransport(arg or None, core)
    return None


class Device:
    """The debug console as a device of rp6502.Console, as the serial port
    and telnet are. A thread polls the block all the time, since an unpaced
    ring holds little and the firmware drops what does not fit. Output goes
    through a socket pair, so the device has a fileno for select.

    `paced` sets the pace word on open and keeps it set: a release by the
    firmware is reported and asked again. `notice`, when given, is called
    from the thread with a line about the block: a reboot, bytes dropped,
    a release."""

    # Console output kept for a reader that is behind. Unpaced, the oldest
    # goes first; paced, the tool stops taking output, and the firmware
    # waits, or lets the tool go.
    HELD_MAX = 1 << 20

    def __init__(self, transport, paced=False, notice=None, skip=True):
        self.transport = transport
        self.paced = paced
        self.notice = notice
        self.skip = skip
        self.tx = b""
        self.tx_lock = threading.Lock()
        self.thread = None
        self.near = self.far = None
        self.stopping = False
        self.holding = False
        self.error = None
        self.status = None
        self.asked = None
        self.asked_at = 0.0
        self.refused = False
        self.releases = 0

    @property
    def serial(self):
        """The probe's serial number, for build.Probe."""
        return getattr(self.transport, "serial", None)

    def open(self):
        """Opens the transport, sets the pace word, leaves the output
        already in the ring unless `skip` is False, and starts the thread."""
        self.transport.open()
        try:
            self.apply_pace(self.wait_status())
            if self.skip:
                self.transport.skip()
        except Exception:
            self.transport.close()
            raise
        self.near, self.far = socket.socketpair()
        self.near.setblocking(False)
        self.far.setblocking(False)
        self.stopping = False
        self.error = None
        self.thread = threading.Thread(target=self.pump, daemon=True)
        self.thread.start()

    def wait_status(self):
        for _ in range(200):
            got = self.transport.poll(b"", take=False)
            if got:
                self.status = got[2]
                return got[2]
            time.sleep(0.01)
        raise RuntimeError(f"{self.transport}: the block cannot be read")

    def say(self, text):
        if self.notice:
            self.notice(text)

    def apply_pace(self, status):
        """Asks once more, with bit 0 of the pace word on when paced."""
        want = self.paced and not self.refused
        self.asked = ((((status.pace >> 1) + 1) << 1) | want) & 0xFFFFFFFF
        self.transport.set_pace(self.asked)
        self.asked_at = time.monotonic()

    def watch(self, status):
        """What changed in the header since the last poll."""
        last, self.status = self.status, status
        if last and status.boot != last.boot:
            self.say(f"boot {status.boot}")
        if last and status.dropped != last.dropped:
            self.say(f"{(status.dropped - last.dropped) & 0xFFFFFFFF} bytes dropped")
        if status.pace != self.asked and time.monotonic() - self.asked_at < RELEASE_S:
            # The last ask is on its way: a stream's status lines come
            # after it.
            return
        released = status.pace & 1 and status.pace == status.released
        if self.paced and not self.refused and released:
            if time.monotonic() - self.asked_at < RELEASE_S / 2:
                # Let go sooner than any tool could be: this firmware has
                # no pace, as the Pico VGA's has not.
                self.refused = True
                self.say("pacing refused: this console cannot be held")
            else:
                self.releases += 1
                self.say("released after a second unread; pacing again")
        want = self.paced and not self.refused
        if want != bool(status.pace & 1) or want and released:
            self.apply_pace(status)

    def pump(self):
        """Polls the block: console output to the socket pair, and the bytes
        waiting in tx to the input ring as it has room."""
        failures = 0
        held = bytearray()
        try:
            while not self.stopping:
                with self.tx_lock:
                    tx = self.tx[:48]
                take = not self.holding and not (self.paced and len(held) >= self.HELD_MAX)
                try:
                    got = self.transport.poll(tx, take)
                except Lost:
                    # A reboot into other firmware: its block is found again
                    # once it has one.
                    got = None
                    try:
                        self.transport.find()
                        self.say("found again")
                        failures = 0
                        continue
                    except Lost:
                        pass
                if not got:
                    # A read the probe could not make, as while the chip
                    # resets. The poll is made again.
                    failures += 1
                    if failures > 1000:
                        raise RuntimeError(f"{self.transport}: the block cannot be read")
                    time.sleep(0.01)
                    continue
                failures = 0
                sent, out, status = got
                if sent:
                    with self.tx_lock:
                        self.tx = self.tx[sent:]
                held += out
                self.watch(status)
                # The socket pair takes what the reader has room for. The
                # rest is held here, so a reader that is slow, or is not
                # reading at all, never stops the polls.
                if held:
                    try:
                        del held[:self.far.send(held)]
                    except BlockingIOError:
                        pass
                    if not self.paced:
                        del held[:-self.HELD_MAX]
        except Exception as e:
            # The reader is on another thread: it sees the output end, and
            # write raises this.
            self.error = e
            self.far.close()

    def hold(self, on=True):
        """Stops taking console output from the machine, as a tool that hangs
        does, or takes it again. The input and the header are polled on."""
        self.holding = on

    def set_paced(self, paced):
        """Asks for pacing, or gives it up, from the next poll."""
        self.paced = paced
        self.refused = False

    def dropped(self):
        """The bytes of console output the firmware has had no room for."""
        return self.status.dropped if self.status else 0

    def reset(self):
        """Reboots the machine. Paced, the pace word is already set, so the
        boot waits for this tool from its first byte."""
        self.transport.reset()

    def send(self, data):
        """Queues data for the machine."""
        with self.tx_lock:
            self.tx += data

    def write(self, data):
        """Queues data for the machine and returns once all of it is there."""
        self.send(data)
        end = time.monotonic() + 30
        while True:
            with self.tx_lock:
                if not self.tx:
                    return
            if self.error:
                raise RuntimeError(f"{self.transport} stopped: {self.error}")
            if time.monotonic() > end:
                raise TimeoutError("the machine did not take the console input")
            time.sleep(0.001)

    def read(self, size=1, timeout=None):
        """Up to `size` bytes, or fewer after `timeout`, by default
        RESPONSE_TIMEOUT, of silence."""
        silence = rp6502.RESPONSE_TIMEOUT if timeout is None else timeout
        data = b""
        deadline = time.monotonic() + silence
        while len(data) < size:
            remaining = deadline - time.monotonic()
            try:
                chunk = self.near.recv(size - len(data))
                if not chunk:
                    break
                data += chunk
                deadline = time.monotonic() + silence
            except BlockingIOError:
                if remaining <= 0 or not select.select([self.near], [], [], remaining)[0]:
                    break
        return data

    def read_until(self, delimiter=b"\n"):
        start = time.monotonic()
        buffer = b""
        while delimiter not in buffer and time.monotonic() - start <= rp6502.RESPONSE_TIMEOUT:
            buffer += self.read(1)
        return buffer

    def flush_read_bufs(self):
        while True:
            try:
                if not self.near.recv(4096):
                    break
            except (BlockingIOError, OSError):
                break

    def send_break(self):
        """Asks the firmware for a break."""
        self.transport.brk()

    def read_memory(self, addr, width, count):
        """`count` values of `width` bits from the chip's memory at `addr`,
        for build.Probe, which shares the probe this device holds."""
        return self.transport.read_memory(addr, width, count)

    def write_memory(self, addr, width, values):
        self.transport.write_memory(addr, width, values)

    def fileno(self):
        return self.near.fileno()

    def close(self):
        """Gives up pacing, so the machine never waits for a tool that has
        gone, and stops the thread and the transport."""
        self.stopping = True
        if self.thread:
            self.thread.join(5)
            self.thread = None
        try:
            if self.status and self.status.pace & 1:
                self.paced = False
                self.apply_pace(self.status)
        except (OSError, RuntimeError):
            pass
        self.transport.close()
        for s in (self.near, self.far):
            if s:
                s.close()
        self.near = self.far = None


def open_device(device, paced=False, notice=None, skip=True):
    """An open Device for a device string, or None when the string names a
    serial port or a telnet console instead."""
    t = transport(device)
    if t is None:
        return None
    d = Device(t, paced, notice, skip)
    d.open()
    return d


# ---- the command line -----------------------------------------------------

def default_socket(device):
    """Where a serve of `device` listens, and run and term look for it."""
    run = os.environ.get("XDG_RUNTIME_DIR")
    base = run if run and os.path.isdir(run) else os.path.expanduser("~/.cache")
    name = re.sub(r"[^A-Za-z0-9_.-]+", "-", device).strip("-")
    return os.path.join(base, f"dcon-{name}.sock")


def side_socket(path, side):
    """A serve's socket beside its console's: -ctl, the control lines, and,
    on a Pocket, -apf, the APF file monitor."""
    base = path[:-5] if path.endswith(".sock") else path
    return f"{base}-{side}.sock"


def stderr_notice(text):
    sys.stderr.write(f"\r\ndcon: {text}\r\n")
    sys.stderr.flush()


class Served:
    """The console through a serve, with read, write and the controls of a
    Device. Its pacing is the serve's: a client asks, and the serve keeps
    what was asked after the client goes."""

    def __init__(self, path):
        self.sock = self.ctl = None
        self.error = None
        self.paced = False
        try:
            self.sock = self.connect(path)
            self.ctl = self.connect(side_socket(path, "ctl"))
        except OSError:
            self.close()
            raise

    @staticmethod
    def connect(path):
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            s.connect(path)
        except OSError:
            s.close()
            raise
        return s

    def control(self, line):
        try:
            self.ctl.sendall(line.encode("ascii") + b"\n")
        except OSError as e:
            raise RuntimeError(f"the serve went away ({e.strerror})")

    def write(self, data):
        try:
            self.sock.sendall(data)
        except OSError as e:
            raise RuntimeError(f"the serve went away ({e.strerror})")

    def read(self, size=1, timeout=None):
        silence = rp6502.RESPONSE_TIMEOUT if timeout is None else timeout
        if not select.select([self.sock], [], [], silence)[0]:
            return b""
        try:
            got = self.sock.recv(size)
        except OSError as e:
            got = b""
            self.error = e.strerror
        if not got:
            self.error = self.error or "the serve went away"
        return got

    def set_paced(self, paced):
        self.paced = paced
        self.control(f"pace {int(paced)}")

    def send_break(self):
        self.control("brk")

    def reset(self):
        self.control("reset")

    def fileno(self):
        return self.sock.fileno()

    def close(self):
        for s in (self.sock, self.ctl):
            if s:
                s.close()
        self.sock = self.ctl = None


def open_console(args):
    """The console through a serve of the device when one answers at
    --socket or the device's own socket, and else straight on the device."""
    path = args.socket or default_socket(args.device)
    if os.path.exists(path):
        try:
            c = Served(path)
        except OSError:
            if args.socket:
                raise RuntimeError(f"no dcon.py serve at {path}")
        else:
            if args.paced:
                c.set_paced(True)
            return c
    t = transport(args.device, args.one, args.reverse, args.core)
    if t is None:
        raise RuntimeError(f"{args.device} is not a debug console device")
    d = Device(t, args.paced, stderr_notice)
    d.open()
    return d


def cmd_term(args):
    import termios
    import tty
    fd = sys.stdin.fileno()
    if not os.isatty(fd):
        sys.stderr.write("dcon: term needs a terminal on stdin; a script uses run\n")
        return 2
    d = open_console(args)
    out = sys.stdout.buffer
    old = termios.tcgetattr(fd)
    sys.stderr.write("dcon: Ctrl-] then q quits, p paces or unpaces, b breaks, "
                     "r resets\n")
    tty.setraw(fd)
    escape = False
    try:
        while True:
            r = select.select([fd, d], [], [], 0.1)[0]
            if fd in r:
                for k in os.read(fd, 64):
                    if escape:
                        escape = False
                        c = chr(k).lower()
                        if c == "q":
                            return 0
                        if c == "p":
                            d.set_paced(not d.paced)
                            stderr_notice("paced" if d.paced else "unpaced")
                        elif c == "b":
                            d.send_break()
                        elif c == "r":
                            d.reset()
                        elif k == 0x1D:
                            d.write(b"\x1d")
                    elif k == 0x1D:
                        escape = True
                    else:
                        d.write(bytes([k]))
            if d in r:
                got = d.read(4096, timeout=0)
                if not got and d.error:
                    stderr_notice(str(d.error))
                    return 2
                out.write(got)
                out.flush()
    finally:
        termios.tcsetattr(fd, termios.TCSADRAIN, old)
        sys.stderr.write("\n")
        d.close()


class Steps(argparse.Action):
    """Keeps the steps of run in the order given."""

    def __call__(self, parser, ns, value, option=None):
        steps = getattr(ns, "steps", None) or []
        steps.append((self.dest, value))
        ns.steps = steps


def cmd_run(args):
    steps = getattr(args, "steps", None) or []
    d = open_console(args)
    console = bytearray()
    log = open(args.log, "ab", buffering=0) if args.log else None
    echo = sys.stdout.buffer

    def take(silence):
        b = d.read(4096, timeout=silence)
        if not b and d.error:
            raise RuntimeError(str(d.error))
        if b:
            console.extend(b)
            if log:
                log.write(b)
            if not args.quiet:
                echo.write(b)
                echo.flush()

    seen = 0
    try:
        for kind, value in steps:
            if kind == "send":
                d.write(value.encode() + b"\r")
            elif kind == "type":
                d.write(codecs.decode(value, "unicode_escape").encode("latin-1"))
            elif kind == "brk":
                d.send_break()
            elif kind == "reset":
                d.reset()
            elif kind == "wait":
                end = time.monotonic() + float(value)
                while time.monotonic() < end:
                    take(max(0.0, min(0.1, end - time.monotonic())))
            elif kind == "expect":
                pat = re.compile(value.encode())
                end = time.monotonic() + args.timeout
                while True:
                    m = pat.search(console, seen)
                    if m:
                        seen = m.end()
                        break
                    if time.monotonic() >= end:
                        sys.stderr.write(f"\ndcon: timed out after {args.timeout} s "
                                         f"waiting for {value!r}\n")
                        return 1
                    take(0.1)
        take(0.2)
    except RuntimeError as e:
        sys.stderr.write(f"\ndcon: {e}\n")
        return 2
    finally:
        d.close()
        if log:
            log.close()
    return 0


def listen(path):
    """A Unix socket listening at path, in place of one no serve holds."""
    if os.path.exists(path):
        probe = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            probe.connect(path)
        except OSError:
            os.unlink(path)
        else:
            raise RuntimeError(f"a dcon.py serve is already at {path}")
        finally:
            probe.close()
    os.makedirs(os.path.dirname(path), exist_ok=True)
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.bind(path)
    s.listen()
    return s


def cmd_serve(args):
    """Holds the device, appends the console to --log, and serves run and
    term, and on a Pocket apfmon.py, through Unix sockets: what a console
    client writes is typed, and every console client gets what the console
    prints while it is connected; a control client's lines, pace 0 or 1,
    brk and reset, are carried out; and the APF socket does for channel 2
    what the console socket does for the console, a whole line at a time.
    """
    path = args.socket or default_socket(args.device)
    paths = [path, side_socket(path, "ctl")]
    t = transport(args.device, args.one, args.reverse, args.core)
    if t is None:
        raise RuntimeError(f"{args.device} is not a debug console device")
    apf = hasattr(t, "apf_send")
    if apf:
        paths.append(side_socket(path, "apf"))
    listeners = []
    try:
        for p in paths:
            listeners.append(listen(p))
    except Exception:
        for s in listeners:
            s.close()
        raise
    d = Device(t, args.paced, stderr_notice)
    try:
        d.open()
    except Exception:
        for s, p in zip(listeners, paths):
            s.close()
            os.unlink(p)
        raise
    log = open(args.log, "ab", buffering=0) if args.log else None
    echo = sys.stdout.buffer
    groups = {s: [] for s in listeners}
    console, ctl = listeners[0], listeners[1]
    pending = {}

    def send_all(group, b):
        for c in list(group):
            try:
                c.sendall(b)
            except OSError:
                group.remove(c)
                c.close()

    def drop(listener, c):
        groups[listener].remove(c)
        pending.pop(c, None)
        c.close()

    def control(line):
        words = line.split()
        if words == ["brk"]:
            d.send_break()
        elif words == ["reset"]:
            d.reset()
        elif len(words) == 2 and words[0] == "pace" and words[1] in ("0", "1"):
            d.set_paced(words[1] == "1")
            stderr_notice("paced" if d.paced else "unpaced")

    sys.stderr.write(f"dcon: serving {t} at {path}"
                     + (f", the APF monitor at {paths[2]}" if apf else "")
                     + "; Ctrl-C quits\n")
    try:
        while True:
            clients = [c for g in groups.values() for c in g]
            r = select.select(listeners + clients + [d], [], [], 0.02)[0]
            if d in r:
                b = d.read(4096, timeout=0)
                if not b and d.error:
                    raise RuntimeError(str(d.error))
                if log:
                    log.write(b)
                if not args.quiet:
                    echo.write(b)
                    echo.flush()
                send_all(groups[console], b)
            if apf:
                b = t.apf_take()
                if b:
                    send_all(groups[listeners[2]], b)
            for s in r:
                if s in groups:
                    c, _ = s.accept()
                    # A client that stops reading is dropped, not waited
                    # for, so the device stays polled.
                    c.setblocking(False)
                    groups[s].append(c)
                    pending[c] = bytearray()
                    continue
                if s is d:
                    continue
                listener = next(g for g in groups if s in groups[g])
                try:
                    data = s.recv(4096)
                except OSError:
                    data = b""
                if not data:
                    drop(listener, s)
                elif listener is console:
                    d.send(data)
                else:
                    # Control and APF lines go whole, so two clients' lines
                    # do not mix.
                    pend = pending[s]
                    pend += data
                    end = pend.rfind(b"\n") + 1
                    if end:
                        lines, pend[:] = bytes(pend[:end]), pend[end:]
                        if listener is ctl:
                            for line in lines.decode("latin-1").splitlines():
                                control(line)
                        else:
                            t.apf_send(lines)
    finally:
        d.close()
        if log:
            log.close()
        for s, p in zip(listeners, paths):
            s.close()
            try:
                os.unlink(p)
            except OSError:
                pass


def cmd_measure(args):
    """The Pocket's link alone: exchanges of nothing, their rate, and what
    came back on each channel."""
    kind, _, arg = args.device.partition(":")
    if kind != "pocket":
        raise RuntimeError("measure is for -d pocket")
    link = open_link(arg or None, args.one, args.reverse)
    counts = {}
    link.sinks.update({c: (lambda c: lambda b: counts.__setitem__(
        c, counts.get(c, 0) + 1))(c) for c in range(CHANNELS)})
    try:
        start = time.monotonic()
        while link.exchanges < args.count:
            link.pump()
        dt = time.monotonic() - start
    finally:
        link.close()
    w = link.adaptor.width
    print(f"{link.exchanges} exchanges of {w} in {dt:.2f} s: "
          f"{link.exchanges / dt:.0f}/s, {w * link.exchanges / dt:.0f} B/s "
          f"each way; {link.timeouts} lost replies, "
          f"{link.adaptor.bad_chk} replies whose chk differs from ours")
    print(f"{link.raw} bytes that were not fill; data by channel: "
          f"{counts or 0}")
    if not link.raw:
        print("only fill came back: the cable is on nothing, or on a core "
              "whose firmware has no debug console")
    return 0


def main():
    p = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("-d", "--device", default="probe", metavar="DEV",
                   help="probe[:SERIAL], pocket[:MIDI] or mister[:HOST] "
                        "(default probe)")
    p.add_argument("--paced", action="store_true",
                   help="hold the machine to the tool's pace, so nothing is dropped")
    p.add_argument("--socket", metavar="PATH",
                   help="where serve listens and run and term look for it "
                        "(default one for each device, such as "
                        f"{default_socket('pocket')})")
    p.add_argument("--one", action="store_true",
                   help="pocket: exchange one byte a message instead of four")
    p.add_argument("--reverse", action="store_true",
                   help="pocket: the four bytes of a message go on the wire last first")
    p.add_argument("--core", metavar="PATH",
                   help="mister: the .rbf or .mgl on the MiSTer a reset loads "
                        "(default the one in /tmp/STARTPATH, which Main writes "
                        "with log_file_entry=1)")
    sub = p.add_subparsers(dest="cmd")
    sub.add_parser("term", help="an interactive terminal (the default)")
    r = sub.add_parser("run", help="a script: steps in the order given")
    r.add_argument("--send", action=Steps, metavar="LINE", help="type LINE and Enter")
    r.add_argument("--type", action=Steps, metavar="TEXT",
                   help="type TEXT, with escapes such as \\x03 for Ctrl-C")
    r.add_argument("--break", dest="brk", action=Steps, nargs=0,
                   help="ask for a break")
    r.add_argument("--reset", action=Steps, nargs=0,
                   help="start the machine again; with --paced, the start is captured whole")
    r.add_argument("--expect", action=Steps, metavar="REGEX",
                   help="wait until the console prints a match, after the last one")
    r.add_argument("--wait", action=Steps, metavar="SECONDS",
                   help="read the console this long")
    r.add_argument("--timeout", type=float, default=10.0,
                   help="seconds an --expect waits (default 10)")
    r.add_argument("--log", metavar="FILE", help="append everything the console prints")
    r.add_argument("--quiet", action="store_true", help="do not echo the console to stdout")
    sv = sub.add_parser("serve", help="hold the device for run, term and apfmon.py "
                        "to use, across commands")
    sv.add_argument("--log", metavar="FILE", help="append everything the console prints")
    sv.add_argument("--quiet", action="store_true", help="do not echo the console to stdout")
    m = sub.add_parser("measure", help="pocket: measure the link and say what answers")
    m.add_argument("--count", type=int, default=400)
    args = p.parse_args()
    try:
        if args.cmd == "run":
            return cmd_run(args)
        if args.cmd == "serve":
            return cmd_serve(args)
        if args.cmd == "measure":
            return cmd_measure(args)
        return cmd_term(args)
    except (Lost, LinkError, RuntimeError, OSError) as e:
        sys.stderr.write(f"dcon: {e}\n")
        return 2
    except KeyboardInterrupt:
        return 130


if __name__ == "__main__":
    sys.exit(main())
