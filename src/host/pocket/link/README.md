# The Pocket's debug link

The computer's end of the Pocket's debug link: the debug console of a
firmware built with `RP6502_CONSOLE_DEBUG`, over the Analogue Pocket
nanoloop USB cable, is `src/core/dcon.py -d pocket`, the same tool that
reaches a Pico's through a probe. This folder has the rest of the bench:
`apfmon.py`, the APF file monitor's end, and `pocketcard.py`, which writes
the card. The Pocket's README, `src/host/pocket/README.md`, says how to
build the firmware and plug the cable in.

It needs Linux, Python 3 and nothing else. It opens the cable's ALSA raw
MIDI device, `/dev/snd/midiC<n>D0`, which it finds by the card name
`Analogue Pocket nanoloop USB` in `/proc/asound/cards`; `-d pocket:PATH`
names another. The user needs to be in the `audio` group, and the kernel
needs `snd-usb-audio`. Under WSL the cable comes through `usbipd attach`.

## Commands

From the top of the tree:

```
python3 src/core/dcon.py -d pocket measure
```

Runs 400 exchanges and reports the rate and what came back on each
channel. With the cable on the computer alone, or on a Pocket whose
firmware has no debug console, only fill bytes come back. With one, the
status lines on channel 3 do at once.

```
python3 src/core/dcon.py -d pocket            # or: ... term
```

An interactive terminal: keystrokes go to the console as the UART's, and
the console's output is printed as it comes, escape sequences and all.
Ctrl-] then `q` quits, `p` paces or unpaces, `b` breaks and `r` starts the
firmware again.

```
python3 src/core/dcon.py -d pocket --paced run --reset --expect 'done' --log console.txt
```

A script for an agent or a test: the steps run in the order given.

| step | does |
| --- | --- |
| `--send LINE` | types LINE and Enter |
| `--type TEXT` | types TEXT, with Python escapes: `\x03` is Ctrl-C |
| `--break` | asks for a break, which ends the program |
| `--reset` | starts the firmware again; with `--paced`, the start is captured whole |
| `--expect REGEX` | waits for the console to print a match after the last match, up to `--timeout` seconds (10) |
| `--wait SECONDS` | reads the console that long |

The console is echoed to stdout unless `--quiet`, and appended to
`--log FILE`. It exits 0 when every step is done, 1 when an `--expect`
timed out, and 2 when the cable could not be used or went away.

**Paced or not.** Unpaced, the default, the firmware never waits for the
link: what the console prints faster than the link takes it, about 2 KB/s,
is dropped and counted once the output ring is full, 256 bytes unless
the build says otherwise, and the tool says
how many bytes it lost. With `--paced` the firmware's output waits for the
link instead, so a capture has no gaps and the Pocket runs at the link's
speed while it prints. A paced tool that stops clocking the link for a
second is let go, as `src/core/com/dcon.h` says, so a tool that dies holds
the Pocket up once, for a second; a tool that comes back hears it was let
go and asks again.

**The start.** `--reset`, and `r` in a terminal, start the firmware again
from its first instruction, and the staged ROM with it. The block is kept
through the start, so a paced tool captures it from its first byte. The
fabric is not reset: the firmware's start sets it up again as it does at
power-on. The Pocket's own reset, from its menu, keeps the block too.

```
python3 src/core/dcon.py -d pocket --paced serve --log console.txt &
```

Holds the cable until it is stopped (Ctrl-C or SIGINT), keeps the link
clocked, appends everything the console prints to `--log`, and echoes it
to stdout unless `--quiet`. While it runs, `run` and `term` go through it
instead of the cable, at the Unix socket `--socket PATH` (default
`$XDG_RUNTIME_DIR/dcon-pocket.sock`): what they type is typed, and they
see what the console prints while they are connected. Their `--break`,
`--reset` and pacing go through a second socket beside it,
`dcon-pocket-ctl.sock`, and pacing asked for there stays the serve's after
the client goes. Nothing the console prints is lost between commands
while the serve is paced; what came while no `run` was connected is in the
log. An agent starts one `serve` for a session and uses `run` for each
step. `measure` needs the cable to itself, so it is run without a `serve`.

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
byte before it, low seven bits; `measure` counts replies where it is not.
The cable's acknowledgement of the binary mode command has the shape of
a reply with seq 0 and n' 3, and is not taken for one. The bytes of an
exchange leave the tool's queue when the cable answers it. A reply that
has not come in a second is taken as a message the cable dropped: the
binary mode command goes again and so do the same bytes, under a new
seq, and an answer to either, late or not, counts. Each reply's bytes
are real bytes from the Pocket, late or not, and are all decoded. Only
when the first reply was lost rather than late do the computer's bytes
reach the Pocket twice.

`dcon.py --one` exchanges one byte a message, and `--reverse` puts the
four bytes of a message on the wire last first, for a cable that turns out
to send them that way.

The bytes are framed as `src/core/com/link_frame.h` says: fill
bytes, an escape, and channels, 0 the console, 2 the APF file monitor and
3 the debug console's control lines, which `src/core/com/dcon_link.h`
gives. Typed bytes go no faster than the status lines' credit, the room
in the firmware's input ring, so the firmware takes every byte
the port brings at once, and a flood of typing never holds the file
monitor's lines up.

## The APF file monitor

`apfmon.py` asks the Pocket's file system questions live. A link
firmware answers text commands on channel 2 by running Analogue's target
file commands (Open File, Read, Write, Get File and the size table)
through the bitstream's `pocket_file`, and says what came back and how
long it took. The firmware's side is `src/host/pocket/sw/link_apf.c`.

```
dcon.py -d pocket serve --log console.txt &  # optional, but keeps the link clocked
apfmon.py                                    # a prompt: apf> open 2 /Saves/rp6502/common/x.sav 3 16384
apfmon.py --cmd 'getfile 2' --cmd 'table' --json
```

```python
import apfmon
m = apfmon.Monitor()
m.open(2, "/Saves/rp6502/common/x.sav", 3, 16384)   # {'ok': True, 'rc': 0, 'size': 16384, 'us': ...}
m.write(2, 0, 512, seed=1)
m.read(2, 0, 512, seed=1)["match"]                  # 1
```

With a `serve` running, `apfmon.py` goes through its APF socket,
`dcon-pocket-apf.sock` beside `dcon-pocket.sock` (`--socket` names the
latter); without one it takes the cable itself. `Monitor` methods return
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
| `ping` | `proto=1 slots=2-2 write_max=512 read_max=32768` |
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
1099 bytes (with the line's tag), an open, read or write on a slot other
than 2, and a command whose status a program's stop dropped. Lines are taken one command at a time; the firmware holds two,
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
  at most one pass of the main loop (longer while paced console output
  waits on the link). `wait_us` is how long it waited first for a running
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

**Which slots.** `data.json` has four: 0 the ROM, 1 the `.sav`, 2 the
debug slot and 3 the firmware. Open, read and write (POLLSLOT included)
take only slot 2, which nothing but the monitor uses, so they never
disturb a running program's files; getfile, dt and table only look, and
take any slot. The monitor shares the bridge with the program's files a
command at a time, never inside one of theirs. That
does not keep the host's own state apart: after an open answered 7 the
host is still working, and the poll that follows keeps it busy for up to
120 s, so a running program's SAVE: calls in that time can reach a busy
host and fail with EIO. Run open and poll experiments with a
program that is not using its files.

**What the link needs.** The firmware takes the monitor's lines as they
come, whatever the console does, and its answers go ahead of the
console's output. A line is taken only once the last answer has gone, so
a tool that stops clocking the link holds the monitor's next command.

## The bench loop

Who does what, so nobody waits on a signal that never comes. The agent
is whoever drives the computer; the person holds the Pocket.

1. The agent builds a folder laid out as the card's root (only the files
   that change) and starts
   `pocketcard.py write FOLDER --then 'start the core and load X'`
   in the background, with `--remove PATH` for each file on the card
   to delete first. It waits for the card.
2. The person puts the Pocket in USB mode and says nothing.
3. `pocketcard.py` attaches the Pocket (under WSL, with `usbipd.exe`),
   mounts the card, copies and checks every file, and unmounts it. Its
   last lines are the cue:
   `CARD WRITTEN: ...` and `NEXT: leave USB mode on the Pocket, then ...`.
   The agent passes the NEXT line on to the person at once. Nothing on
   the Pocket's screen shows that the card was written.
4. The person leaves USB mode, plugs the cable in after the core is
   running, and starts the ROM. Again they need not say so.
5. The agent already has `dcon.py -d pocket --paced serve --log FILE`
   (or a `run --expect` with a long `--timeout`) clocking the link, so the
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
