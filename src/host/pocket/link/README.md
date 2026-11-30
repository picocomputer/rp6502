# pocketlink

The computer's end of the Pocket's debug link: the console of a firmware
built with `RP6502_LINK_CONSOLE`, over the Analogue Pocket nanoloop USB
cable. The Pocket's README, `src/host/pocket/README.md`, says how to build
that firmware and plug the cable in.

It needs Linux, Python 3 and nothing else. It opens the cable's ALSA raw
MIDI device, `/dev/snd/midiC<n>D0`, which it finds by the card name
`Analogue Pocket nanoloop USB` in `/proc/asound/cards`; `--device` names
another. The user needs to be in the `audio` group, and the kernel needs
`snd-usb-audio`. Under WSL the cable comes through `usbipd attach`.

## Commands

```
pocketlink.py probe
```

Runs 400 exchanges of nothing and reports the rate and what came back.
With the cable on the computer alone, or on a Pocket that is not running a
link firmware, only fill bytes come back. With a link firmware running,
the console's bytes do once it prints something.

```
pocketlink.py            # or: pocketlink.py term
```

An interactive terminal: keystrokes go to the console as the UART's, and
the console's output is printed as it comes, escape sequences and all.
Ctrl-] quits.

```
pocketlink.py run --send 'help' --expect 'ok' --wait 2 --log console.txt
```

A script for an agent or a test: the steps run in the order given.

| step | does |
| --- | --- |
| `--send LINE` | types LINE and Enter |
| `--type TEXT` | types TEXT, with Python escapes: `\x03` is Ctrl-C |
| `--expect REGEX` | waits for the console to print a match after the last match, up to `--timeout` seconds (10) |
| `--wait SECONDS` | keeps the link going that long |

The console is echoed to stdout unless `--quiet`, and appended to
`--log FILE`. It exits 0 when every step is done, 1 when an `--expect`
timed out, and 2 when the cable could not be used or went away.

The link is clocked only while a `pocketlink.py` runs. The firmware
drops what the console prints while nothing clocks the link, so on its
own a `run` sees only what is printed during its steps: a `--send` with
no `--expect` or `--wait` after it loses the command's output, and so
does a second `run` for it.

```
pocketlink.py serve --log console.txt &
```

Keeps the link clocked until it is stopped (Ctrl-C or SIGINT), appends
everything the console prints to `--log`, and echoes it to stdout unless
`--quiet`. While it runs, `run` and `term` go through it instead of the
cable, at the Unix socket `--socket PATH` (default
`$XDG_RUNTIME_DIR/pocketlink.sock`): what they type is typed, and they
see what the console prints while they are connected. Nothing the
console prints is lost between commands; what came while no `run` was
connected is in the log. An agent starts one `serve` for a session and
uses `run` for each step. `--debug FILE` belongs to `serve` then, and
`probe` needs the cable to itself, so it is run without a `serve`.

Every command takes `--debug FILE`, given before the command, which
appends channel 1, the developer's own debug output (`LINK_DEBUG` and
`LINK_DEBUGF` in `src/host/pocket/sw/link.h`). Without it channel 1 is
dropped.

## How it talks to the cable

In its binary mode the cable is the clock master of the link port: each
SysEx message sent to it makes it exchange 1 or 4 bytes with the Pocket,
both ways at once, and it answers with the bytes it received. It drops a
message sent while one is in flight, so the tool keeps exactly one in
flight, always, sending the keys typed or fill bytes. Measured with the
cable on a computer alone, that is about 500 exchanges a second, 2 KB/s
each way with four bytes a message.

| message | bytes |
| --- | --- |
| binary mode | `F0 7E 4E 07 01 00 4E 41 4E 62 1A 00 F7`, as nanoloop's page sends it |
| exchange | `F0 7E 00 07 02 seq n msb d0 .. 00 F7`, n 1 or 4 |
| reply | `F0 7E 00 07 02 seq n' msb d0 .. chk F7` |

A data byte goes as its low seven bits, and bit `6 - i` of msb holds bit 7
of byte i. A reply's n' is 4 for four bytes but 2 for one, so the tool
takes the bytes between msb and chk. chk has always been the XOR of every
byte before it, low seven bits; `probe` counts replies where it is not.
The cable's acknowledgement of the binary mode command has the shape of
a reply with seq 0 and n' 3, and is not taken for one. The bytes of an
exchange leave the tool's queue when the cable answers it. A reply that
has not come in a second is taken as a message the cable dropped: the
binary mode command goes again and so do the same bytes, under a new
seq, and an answer to either, late or not, counts. Each reply's bytes
are real bytes from the Pocket, late or not, and are all decoded. Only
when the first reply was lost rather than late do the computer's bytes
reach the Pocket twice.

`--one` exchanges one byte a message, and `--reverse` puts the four bytes
of a message on the wire last first, for a cable that turns out to send
them that way.

The bytes are framed as `src/host/pocket/sw/link_frame.h` says: fill
bytes, an escape, and channels, 0 the console, 1 the debug output and 2
the APF file monitor.

## The APF file monitor

`apfmon.py` asks the Pocket's file system questions live. A link
firmware answers text commands on channel 2 by running Analogue's target
file commands (Open File, Read, Write, Get File and the size table)
through the bitstream's `pocket_file`, and says what came back and how
long it took. The firmware's side is `src/host/pocket/sw/link_apf.c`.

```
pocketlink.py serve --log console.txt &     # optional, but keeps the link clocked
apfmon.py                                    # a prompt: apf> open 7 /Saves/rp6502/common/x.sav 3 16384
apfmon.py --cmd 'getfile 7' --cmd 'table' --json
```

```python
import apfmon
m = apfmon.Monitor()
m.open(7, "/Saves/rp6502/common/x.sav", 3, 16384)   # {'ok': True, 'rc': 0, 'size': 16384, 'us': ...}
m.write(7, 0, 512, seed=1)
m.read(7, 0, 512, seed=1)["match"]                  # 1
```

With a `serve` running, `apfmon.py` goes through its second socket,
`pocketlink-apf.sock` beside `pocketlink.sock` (`--socket` names the
first); without one it takes the cable itself. `Monitor` methods return
the answer as a dict: `ok`, `op`, every `key=value` with numbers as ints,
`name` as bytes, `head` as bytes, `pairs` as a list of (slot, size); an
`err` answer has `ok` False and `error`. `apfmon.pattern(seed, pos)` is
the firmware's test pattern.

**The protocol.** One line in, one line out, `\n` ending each. A line
may start with a tag, `#` and up to 14 more characters, which its answer
starts with too; `apfmon.py` tags every line. A number is decimal or
`0x` hex. PATH is a word, or a double-quoted string in which `\"`, `\\`
and `\xHH` are escapes, so any byte can go to the host; it is sent as
given, with no drive, no relative name resolved and no code page.

| command | answer after `ok CMD` |
| --- | --- |
| `ping` | `proto=1 slots=1-8 write_max=512 read_max=32768` |
| `open SLOT PATH FLAGS SIZE [POLLSLOT]` | `slot flags size_asked rc tmo st us wait_us size`, where `size` is the slot's size table entry right after, `none` or `failed` as for `dt` |
| `write SLOT OFFSET LEN SEED` | `slot off len seed rc tmo st us wait_us`; the bytes are the pattern of SEED at the file's offsets |
| `read SLOT OFFSET LEN [SEED]` | `slot off len rc tmo st us wait_us untouched head`, and with SEED `match=1`, or `match=0 bad_at=N` |
| `dt SLOT` | `slot size`, the size table entry, `none` when the slot is not in the table, or `failed` when a lookup did not answer |
| `table` | `pairs=slot:size,...`, the size table's 20 pairs as they are |
| `getfile SLOT` | `slot rc tmo st us wait_us wrote untouched name` |
| `flush SLOT` | always `err`: the bitstream has no flush command |
| `sleep MS` | `ms`, after that long, without blocking the bridge |
| `busy` | `running cmd state us polls fs_idle st`, answered while a command runs when it is the next line waiting (see below) |

`err REASON` answers a line that is not a command, a line longer than
1099 bytes (with the line's tag), an open, read or write on a slot the
running program has open, and a command whose status a program's stop
dropped. Lines are taken one command at a time; the firmware holds two,
and a third is dropped and reported by an untagged `err dropped N lines`.
A `busy` is answered mid-command only when it is the next line waiting,
so it must come from a second client while the first one's command runs:
apfmon waits for each answer before it sends the next line, so run a
second apfmon through the same serve. A `busy` queued behind another
command waits for both.

The fields:

- `st` is `pocket_file`'s status word as the firmware reads it at the
  end: bit 0 busy, bits 3:1 the host's result, bit 4 `pocket_file`'s own
  1.8 s deadline, bit 5 bridge writes still draining, bit 6 the host wrote
  the response struct. `rc` is bits 3:1 and `tmo` bit 4. The bitstream
  keeps only bits 2:0 of the host's result, so a result above 7 cannot be
  told apart from its low three bits; 7 is also what `core_bridge_cmd`
  answers when the host has not finished in about 0.9 s.
- `us` is how long the command took, from its start to the moment its
  status was collected, in microseconds of the bitstream's uptime clock.
  The status is collected by the main loop or by a program's blocking
  file call waiting for the bridge, so `us` is an upper bound, late by
  at most one pass of the main loop (longer while console output waits
  on the link). `wait_us` is how long it waited first for a running
  program's file command to finish, at main-loop resolution.
- An open answered 7 is followed at once by plain opens, flags 0 and
  size 0, of the same PATH on POLLSLOT (the same slot when left out),
  until one answers other than 7 or 120 s pass. The answer then adds
  `slot2 polls busy_us rc_after st_after`, or `still_busy=1`; `busy_us`
  runs from the first open's start to the last poll's end.
- `read` fills the slot's 32 KB window in the staging store with 0xA5
  first and reads into it, so `untouched` counts the bytes at the end
  that the host did not write (or wrote as 0xA5). `head` is the first 16
  bytes in hex. `getfile` does the same with its 256-byte struct.

**Which slots.** Slot 0 is the ROM and slot 9 the firmware; the monitor
refuses them for open, read and write. A program's files take slots 1 to
8 lowest first (`sw/fs.c`, descriptor d on slot d + 1), and every slot's
read window is the window of that descriptor. Run a trivial ROM, such as
one that only waits, and every File slot is free; with a program that
opens files, experiment on 8 and 7 down; the monitor refuses open, read
and write on a slot the program has open (POLLSLOT included), and
getfile, dt and table only look. The monitor shares the bridge with the
program's files a command at a time, never inside one of theirs. That
does not keep the host's own state apart: after an open answered 7 the
host is still working, and the poll that follows keeps it busy for up to
120 s, so a running program's SAVE: and FS: calls in that time can reach
a busy host and fail with EIO. Run open and poll experiments with a
program that is not using its files.

**What the link needs.** Channel 2 is read when the console reads its
wire, so a console whose input is full, a program not reading a flood of
typed keys, holds the monitor's lines too. Its answers wait for the link
like the console's.

## The bench loop

Who does what, so nobody waits on a signal that never comes. The agent
is whoever drives the computer; the person holds the Pocket.

1. The agent builds a folder laid out as the card's root (only the files
   that change) and starts
   `pocketcard.py write FOLDER --then 'start the core and load X'`
   in the background. It waits for the card.
2. The person puts the Pocket in USB mode and says nothing.
3. `pocketcard.py` attaches the Pocket (under WSL, with `usbipd.exe`),
   mounts the card, copies and checks every file, and unmounts it. Its
   last lines are the cue:
   `CARD WRITTEN: ...` and `NEXT: leave USB mode on the Pocket, then ...`.
   The agent passes the NEXT line on to the person at once. Nothing on
   the Pocket's screen shows that the card was written.
4. The person leaves USB mode, plugs the cable in after the core is
   running, and starts the ROM. Again they need not say so.
5. The agent already has `pocketlink.py serve --log FILE` (or a
   `run --expect` with a long `--timeout`) clocking the link, so the
   console turns up as soon as the firmware runs. Whether the card is
   still mounted says nothing about whether the Pocket left USB mode, so
   the agent watches the link, not the card.

The card needs a line in `/etc/fstab` that lets the user mount it, once:

```
UUID=XXXX-XXXX /mnt/pocket vfat user,noauto,uid=1000,gid=1000,utf8 0 0
```

`pocketcard.py mount` and `pocketcard.py umount` mount it to look at it.

The file API conformance ROM runs the same way. Put `filetest.rp6502`
from `build/rtl/roms/` in `Assets/rp6502/common/` of the folder, start
`tests/filetest/run.py pocket` (through `src/core/build.py`) beside the
serve before step 4, and the person starts `filetest` from the core.
The runner waits for the ROM, reads its lines through the serve's
socket, and with `--repeat N` or `--again TARGET` runs it again without
another load. `tests/filetest/README.md` tells how to read the report.
