# Porting to the Analogue Pocket

These notes are for working on this core. Nothing here is needed to use
it — the distribution tree is described in
`src/host/pocket/dist/rp6502.txt`.

## Sources

What this core knows of the Pocket comes from these, and the files that
model the Pocket tag each behaviour with one of them:

- Analogue's developer docs,
  <https://www.analogue.co/developer/docs/overview>, above all the
  host/target commands,
  <https://www.analogue.co/developer/docs/openfpga/host-target-commands>.
- Analogue's template, `vendor/openfpga`,
  <https://github.com/open-fpga/core-template>.
- The Spacewar core, <https://github.com/spacemen3/PDP-1>, Analogue's own
  example with Sleep and Memories. Where the docs are silent it is the
  reference.
- Other community cores, named where used.
- Measurements on a Pocket. Anything else is marked as our guess.

Measured on the owner's Pocket:

- A load writes the savestate at `savestate_addr` with nothing in front.
  The Memories file on the card has a 596-byte header and a thumbnail
  around it, and neither comes to the core. This agrees with Spacewar.
- While a load request is unanswered, the Pocket serves no file command.
  One sent then gets no reply until the bridge's deadline.
- Flush, `0x0188`, gets no reply and ends at the bridge's deadline with
  result 7. Open File, Slot Write, Slot Read and Get File all reply.
- With the ROM slot at 0x00200000 and the savestate window at
  0x00091000, a Memories save and load works, and the restored program's
  `SAVE:` runs the whole of filetest. A hot reload of the ROM was
  measured working with the window at 0x000C1000, where it was before
  the File slots went from eight to two.

## The board's memory

Analogue names the board's memory parts. This core uses only the SDRAM.
The SRAM's pins and the PSRAM's (`cram0_*`, `cram1_*`) are tied off as
Analogue's template ties off an unused part.

| | part | size | organisation | interface |
| --- | --- | --- | --- | --- |
| SDRAM | `AS4C32M16MSA-6BIN` | 64 MB | 32M×16 | 1.8 V, synchronous |

- <https://www.analogue.co/developer/docs/external-hardware>
- <https://www.alliancememory.com/datasheets/as4c32m16msa/>

**Block memory holds the 6502's 64 KB**, in 64 M10K blocks, as on the
other machines. It answers a clock after its address, well inside the
6502's shortest cycle at 8 MHz, which is six clocks of clk_sys, the
50.4 MHz system clock, so the 6502 runs at exactly the clock that was
requested.

**The SDRAM holds the soft CPU's memory**, in two blocks as on a
microcontroller. The ROM block is 384 KB of code and constants, which
the Pocket loads from `boot.bin` and nothing writes afterwards: a
store to it is dropped. The RAM block is 64 KB of data, heap and stack.
The startup code copies the data's first values from the ROM block and
clears the rest. In front of both is one 8 KB cache in block memory,
in `cache.sv`: eight ways of 64 sets, with lines of 16 bytes, the least
recently used way replaced first. A hit answers in one clock, as block
memory would. A miss holds the soft CPU
while the SDRAM controller reads the line, eight words back to back,
after writing out the line it replaces if the soft CPU stored to that
one. The rest of the block memory is XRAM, the video and the audio.

Measured in the simulation of `tests/host/pocket/test_psleep.cpp`, the
share of the soft CPU's clocks spent with the cache busy on a miss:

| Work | 8 KB 8-way, least recently used | 8 KB 4-way, a pointer round the ways |
|---|---|---|
| Reset to the 6502 starting | 10.6% | 11.6% |
| A program calling the API in a loop | 10.0% | 14.4% |
| A program playing the audio engines | 4.8% | 11.6% |
| A program reading a file | 33.3% | 44.3% |

Least recently used keeps a set's order steady, so a savestate leaves
the API loop no slower than it was. Some sets of the API loop need more
than four ways, and eight ways meet timing. A smaller cache, 4 KB, or
two ways, waits more on every work and cannot hold the idle main loop.

**The rest of the SDRAM**, the ROM image, the savestate window, the file
windows and the Get File scratch, the soft CPU reads and writes past the
cache, through the staging store, which `core/pocket_stage.sv` keeps.
Its reads come through a look-ahead in the SDRAM controller, which holds
one line of 16 bytes. One trip to the SDRAM fetches the line, and the
reads that follow in it are answered at once, a word at a time. Its
writes go to the controller's write client a halfword at a time, with
DQM masking a byte it does not write, after any write the host has
queued. Any write, the Pocket's or the soft CPU's, throws the line away,
and a read waits for the soft CPU's last write to land, so the firmware
has no rule to remember.

**The SDRAM's map.** Everything but the ROM is packed into the bottom
2 MB, with the soft CPU's memory at 0 and the savestate window last. The
ROM slot is everything above the 2 MB block, 62 MB, because a whole ROM
has to load into it.

| Address | Size | Use |
|---|---|---|
| 0x00000000 | 384 KB | The soft CPU's ROM block, `boot.bin` |
| 0x00060000 | 64 KB | The soft CPU's RAM block |
| 0x00070000 | 64 KB | Free, for the two blocks to grow |
| 0x00080000 | 32 KB | File slot 1's window, the `.sav` |
| 0x00088000 | 32 KB | File slot 2's window, the debug link's |
| 0x00090000 | 4 KB | Get File scratch |
| 0x00091000 | 1468 KB | The savestate window, to 0x00200000 |
| 0x00200000 | 62 MB | The ROM slot, to 0x04000000 |

The two blocks are the soft CPU's addresses 0 to 0x6FFFF, which are
also their SDRAM addresses. The 512 KB from 0 is the soft CPU's alone
and the cache's window, a power of two, so the blocks can grow in it.
The bridge drops a host write into the two blocks while the machine
runs. The map is written once, in `gen/version.py`, which builds it in
this order and generates every place that states it: `data.json`, the
firmware's `pocket_version.h`, the core's `pocket_version_pkg` and the
benches' constants. The ROM slot is the first `data.json` record.

**The data slots.** `data.json` has four: 0 the ROM, 1 `Save`, 2 `Debug`
and 3 `Firmware`, `boot.bin`. Slots 1 and 2 are plain deferload
slots, bound to no file until the firmware opens one with Open File;
`sw/bridge.h` names them `SLOT_SAV`, which holds the running ROM's
`.sav`, and `SLOT_DEBUG`, which only the debug link's file monitor
uses. A Slot Read fills the slot's window, `SLOT_WIN(slot)`.

The controller, `core/pocket_sdram.sv`, decodes the SDRAM as 4 banks ×
8192 rows × 1024 columns × 16 bits, so a row is **2 KB**. The datasheet
requires 8192 auto refreshes every 64 ms, one every 7.8 µs, and
`REFRESH_EVERY` is 390 clocks at 50.4 MHz, which is 7.74 µs.

The SDRAM's AC timings, from the `-6` mobile datasheet, at 50.4 MHz
where a clock is 19.841 ns:

| | ns | clocks | | ns | clocks |
| --- | ---: | ---: | --- | ---: | ---: |
| tRCD | 18 | 1 | tRAS min | 48 | 3 |
| tRP | 18 | 1 | tRAS max | 100 µs | 5040 |
| tRC | 60 | **4** | tRFC | 80 | **5** |
| tDPL | 2 tCK | 2 | tXSR | 80 | 5 |

Two of those limits and the refresh interval sit close to a whole
number of clocks. tRC at 3 clocks is 59.5 ns and misses 60 by half a
nanosecond, and tRFC at 4 clocks is 79.4 ns and misses 80 by 0.6 ns, so
each takes one clock more. The refresh interval is a **ceiling that
rounds down**: 393 clocks fits inside 7812.5 ns and 394 does not.

The extended mode register holds Partial Array Self Refresh (PASR) and
driver strength, and it powers up in a state the datasheet does not
name. PASR sets which banks are refreshed during self refresh, while an
auto refresh covers the whole array regardless of it. The controller
puts the SDRAM into self refresh when it is idle, so it writes the
register during initialization with PASR selecting all four banks.

## Suspend

Sleeping on openFPGA means producing a savestate, because wake
reconfigures the FPGA and the core starts again from its bitstream. At
sleep the host sends command 0x00A0 to create a savestate, powers down,
and writes the savestate back into the core on wake. A load has the blob
written into the core as ordinary bridge writes and is asked for with
0x00A4. Analogue documents no order for a wake's blob, its 0x00A4 and
Reset Exit, so the core takes them in any order. On the owner's Pocket a
wake's load was still unanswered while the firmware ran, so that 0x00A4
came after Reset Exit.

The savestate is core's, made by `core/sys/sst.c` as on the emulators.
The firmware builds it, and its driver list carries the rows. Two rows
are the FPGA machine's own: `FAB_`, in `src/host/fpga/sw/fab.c`, holds
what only the bitstream keeps, and `AUD_`, in `src/host/fpga/sw/aud.c`,
holds the audio engines. The blob is about 230 KB. The size the host is
given is `SST_BYTES` in `gen/version.py`. A blob that outgrows it is
refused by `sst_save`, so the sleep tests fail in CI before it can ship.
A load writes the blob at the start of the window.

**A bitstream runs only the firmware built for it.** The register
layout version and the check that stops a firmware of another version
are described in `src/host/fpga/README.md`. The Pocket's id is 0x50,
`P`, and its own field is `HOST_VERSION` in `gen/version.py`, which
covers `pocket_core`'s host window at 0x80000000, the bridge registers
and staging layout in `sw/bridge.h`, and `fpga_host.h`.

A blob from a firmware whose rows differ is refused by core's manifest,
a sum over every row's id, version and size.

### The host's commands

`pocket_sst.sv` latches 0x00A0 and 0x00A4 and answers busy until the
firmware writes its answer to `SST_CTL`. `core_bridge_cmd` holds a
request until it is acknowledged and gives the host the status lines of
that clock as the result, so the acknowledge comes one clock after the
request, when the lines already describe it.

| Request | Result |
|---|---|
| A save | busy until the firmware has made the blob, then ok; err for a refused save or a word not served in time |
| A load, the machine running | busy until the firmware has checked the blob, then ok, or err for a refused blob |
| A load, the core in reset | ok at once, and ok from then on |

**A wake's load can arrive while the Pocket holds the core in reset.**
Such a load is answered ok at once and its request is kept, so the
firmware finds it when it boots. If the firmware then refuses the blob
the answer stays ok: the host has had it.

### Saving

`sleep_task` answers the requests. The shared start loop,
`src/host/fpga/sw/fpga_main.c`, calls it as `fpga_wake_task` right after
`sys_commit`, where the machine is settled as stopped or running and no
driver is partway through a pass. A save waits there until no
`pocket_file` command is in flight. A save while a file is open for
writing is answered err, because a write in progress cannot be caught
whole; `std_sst_refused` in `core/api/std.c` says so on every machine.

Otherwise the firmware writes `MACH_HOLD`. The machine stops on the
first clock its audio engines are quiet with no 6502 clock due in the
next four: the 6502, the VIA and the bus stand still, and so do the
audio engines' sample counters, the RIA's vsync and mtime, so the hold
costs the machine no time. The clock keeps
running, so the firmware can read every register of the machine. It runs
`sst_save` into `SST_BLOB`, the blob window in the staging store, past
the cache, lets the machine go and answers ok, or err if the save
failed. The host reads the window from the SDRAM at its own pace, with the
machine already running again.

### Loading

A load stops a running machine first, so the stop closes its files as
any stop does, and waits for the host's write queue to empty. Then the
firmware checks the blob in `SST_BLOB` with `sst_check` and answers the
request. It answers first because the rows reopen files, and the host
serves no file command until the load is answered. Then it holds the
machine and runs `sst_load`, and `apf_refresh` has the controllers sent
again, because the load put back what was held at the save.

- `FAB_` puts back mtime and the frame count, the 6502's RAM and XRAM,
  the scanline table and the RIA's registers, then RESB, and with `JAM`
  loads the 6502, the VIA, the PHI2 count and the open bus on one clock.
  mtime comes back because every deadline the firmware keeps is an
  absolute mtime reading. The time of day is the RTC reading plus
  `UPTIME`, a microsecond count that nothing stops or writes, so it
  follows real time through the hold and the load.
- Before the rows run, `fs_rom_record` names the ROM in slot 0 again
  with Get File, since a wake's firmware has recorded none. `NODR`
  refuses a state of another ROM, `CHAN` and `ASET` bring back the
  running program's name and its image, which the host has loaded into
  slot 0 again, and `SAVE` mounts the ROM's `.sav`.
- `STD_` reopens the program's files by name on `SAVE:`, through
  `fat_std_reopen`.
- `AUD_` loads after `STD_`, because the reopen of PCM: empties the FIFO
  it then puts back.
- `VID_` writes the canvas and the vsync line again, builds the font
  memories for the saved code page, since none of them can be read back,
  and publishes mode 0's words for the canvas it puts back.

The firmware then lets the machine go and marks the host's slot updates
as handled so they start no program.

**A refused load stops there.** Nothing starts while a load is on its
way, because the load replaces the machine. A load with no undo leaves a
half loaded machine when a row refuses, and a fresh boot has nothing to
undo to, so a refused load says `?Savestate refused:` and the reason on
the console and stops the machine, which tears down whatever part of it
was loaded. A launcher that came with that part is dropped, so the
machine stays stopped, as it does after a program ends, until the user
picks a ROM. A row that refuses does so after the host has been
answered ok.

### What does not survive a sleep

- The video beam is not in the blob, so a write paced by vsync can land
  up to a frame off.
- A program's clock is mtime, which stands still with the machine while
  a save or a load is made. The time of day does not, so the two drift
  apart by the hold. In simulation a save holds the machine for about
  0.44 s, and a load for about 0.11 s after it puts mtime back.
- The blob does not contain the `.sav`, which is on the card, as on
  every machine: a wake finds it as the card has it then.

## The Core Settings menu

**The keyboard entry selects one layout.** Its value is the layout's
position in `def/keyboard.def` plus one, so zero means that the menu has
not set a layout, and the firmware then keeps the US default. The
`layout_json` ctest checks `interact.json` against the manifest, so a
layout added to the manifest and not to the menu fails a test. New
layouts go at the end of the manifest, because the setting is persisted
and a layout inserted in the middle would renumber the layouts users
have already chosen.

The entry's `defaultval` in `interact.json` is an index into the
options array, not one of the option values. The `layout_json` ctest
checks that the option `defaultval` selects is US, which is the layout
`keymap.c` falls back to, so the two defaults agree.

**The time zone is three entries, not one.** The host sends the local
time with no time zone, so the offset has to be set by hand, and it
cannot be one entry. A list holds at most sixteen options and the
offset spans twenty-seven whole hours, so it is a side (east or west),
an hour (0 to 14) and a quarter hour. Each entry writes a separate
register, and `fpga_tz_setting` in `fpga_host.h` combines the three
into minutes east of UTC with the shared `cfg_utc_offset`, of which
`fpga_tz` makes a zone of that offset alone with `cfg_offset_tz`
(`host/fpga/sw/cfg.h`), a POSIX
TZ string such as `<-0700>7:00`, which names the local time `-0700`.
The shared firmware follows it as it does the MiSTer's Time zone, which
the OSD picks from `core/def/tz.def`'s list, summer time and all; the
Pocket's menu cannot hold that list.

**`input.json` lists no controllers.** The core passes every controller
slot to the firmware as its registers, buttons and axes, so there is no
fixed button mapping to list.

**A hot reload goes through the first slot, whichever slot the request
names.** Picking a new file from this menu makes the host write the
image through the first slot record in `data.json`, so the ROM is the
first slot record. The ROM slot is not a deferload slot,
and the host sends `0x008A` only for one, so a hot reload of the ROM is
a request write, the image, its data table entry and a second `0x008F`,
access all complete. When this `0x008F` arrives while the core is
running, the new size is posted to the firmware with one more on its
count of ROMs, and the firmware stops the program and loads the new
image. The count is what tells it of an empty file, whose size of 0
it refuses as at boot.

## The dock

The core receives three registers, key, joy and trig, for each of APF's
four controller slots. The top nibble of a slot's key word gives the
device in it: none, the Pocket's own buttons, a docked controller with
or without analog sticks, the docked keyboard, or the docked mouse.

The firmware has no input drivers of its own for the dock. The docked
keyboard and mouse are mounted with connection structs written by hand,
which is the form `src/core/hid/parse.c` produces from a HID report
descriptor, and `apf.c` passes their registers to the HID drivers as the
report those structs describe. `src/host/pico/ria/usb/xin.c` does the same
for XInput, which has no report descriptor. The drivers in `src/core/hid`
then provide the layouts, dead keys, key repeat and terminal escape
sequences. The mouse is a mouse only, and moves the tablet's pointer as
every mouse does (`src/core/sys/event.h`).

A controller is no HID device. Each APF slot is its player, as each port
is on libretro: `apf.c` makes the slot's registers into a
`gamepad_host_t` and raises `event_gamepads` for all four slots as they
change. The d-pad is reported as a d-pad rather than as the left stick.

The connection structs and the controllers' bit table in `apf.c` hold the
whole mapping, so a wrong one still builds and boots, and the fault
appears only when a device is used. `tests/host/pocket/test_apf.c` feeds
register values through `apf.c` into the real drivers and checks the
XRAM records they produce.

There is no monitor (`RP6502_HAS_MONITOR` is 0 in
`src/host/fpga/sw/fpga_machine.h`) and no exec, so there is nothing for
Ctrl-Alt-Del or Alt-F4 to return to: both are passed to the program as
ordinary keystrokes. A program that registers itself as the launcher is
the program running, so `proc_quit` in `core/api/proc.c` passes Alt-F4
on for it too.

## The host's filesystem

**`SAVE:` is the only drive.** It is a FatFs volume in the running ROM's
`.sav`, as on every machine (`src/osal/fat/save.h`): folders, chdir,
stat, rename, unlink, labels and getfree all work on it. It is the boot
drive and the working directory, `SAVE:/`. The `.sav` is a flat file in
`/Saves/rp6502/common`, the folder the Pocket's OS keeps for this core,
named after the ROM's card file by the rule every machine uses: a name
ending `.rp6502` gets that replaced by `.sav`, any other gets `.sav`
added. `sw/fs.c`'s `host_save_file` names it, as a game player's
frontend does, since it is not beside the ROM. `osal/fat/sav.c` is the
volume's block device, and `sw/sav.c` its backing on the card, through
the File slot `SLOT_SAV`. The ROMs a user picks in the Pocket's menu
are in `/Assets/rp6502/common`, which no drive shows.

**The ROM is on the null drive.** The host stages the ROM image without
its name, so the firmware reads the name with Get File (`0x0190`) on the
ROM slot, once per staged image, in `fs_rom_record`, through
`fpga_argv0` in `fpga_host.h`, and records the card path as
`core/rom/nodrive.c`'s one ROM. argv[0] is its `:name`, as in
`:hopper.rp6502`, and a load by that name, the ASSET row's after a wake
included, takes the image already in the ROM slot. The host writes the
filename into memory at an address given in the command. That memory is
in the SDRAM staging store, at `GETFILE_BRIDGE`, because the host cannot
write to the window that Open File reads its parameters from. As
measured on hardware, the response holds a NUL-terminated name at
offset 0, which is where Open File's parameter struct holds its name.
The Pocket plays the one ROM its menu loaded, so EXEC fails with ENOSYS:
`host/fpga/sw/fpga_machine.h` sets `RP6502_HAS_EXEC` 0.

**Nothing is made until the first write.** A launch opens the ROM's
`.sav` if it is there, and refuses the ROM, as on every machine, with
`?Save file invalid` when it holds no volume, a file of no bytes
included, or `?Save file unreadable` when the host fails to open it.
With no `.sav` the ROM starts, `SAVE:` reads as an empty volume, and
the first write makes the file. Nothing is written to find out at launch
whether it can be made (`sav_back_creatable`): a create that fails is an
error to the program, as every failure after the launch is, through the
usual errno mapping, and nothing is printed. A program that wants to
know its save landed checks its error codes, at least on its last write
and on close. The host has no delete, so a first write cut short, which
on every machine leaves no file, here leaves the file cut to no bytes,
which the next launch refuses until the user deletes it.

**What the host's file commands do**, measured over the link monitor on
the owner's Pocket (OS 2.6, 2026-11-29). The bench's model,
`tests/host/pocket/tb_apfcard.h`, takes in every one of these.

- The host resolves no relative name and no `.` or `..`. Open File of a
  path without a leading `/` is 4, malformed path.
- Open File with no flags of a missing file is 3, not found, in about
  9 ms.
- Create and resize together (flags 3) make a missing file in a folder
  that is there, as long as the size asked, and answer 1, created and
  opened, in about 27 ms, the first one about 127 ms. With bit 0,
  create, on its own, Open File returns 1 and makes no file. Flags 3 on
  a file that is there resize it; flags 1 on one is 0.
- **A create into a missing folder fails without an error.** No data
  slot command creates a directory, and the host does not create the
  folders in a path. It answers 1 and makes nothing: the size table says
  0, which is the tell, a reopen is 3, and a Slot Write or Slot Read on
  the slot is 2. The package ships the folder for that reason.
- The resize bit alone (flags 2) on a missing file is 3.
- A resize is fast and takes about the same time at any size, so it
  writes nothing into the bytes it adds: +16 KiB in 15 to 20 ms, 1 MiB
  in 27 ms, 4 MiB in 57 ms, 16 MiB in 50 ms, 64 MiB in 132 ms, and a
  shrink from 64 MiB to 64 KiB in 77 ms. A file shrunk and grown back
  holds what it held before, and a new file made over freed space holds
  the card's old bytes, neither zeros nor the pattern written.
- The size table follows every open and resize exactly. A Slot Write
  does not change it; the next open does.
- **A Slot Write past the end of the file does not land at its offset**:
  the host puts it at the current end, answering 0. 512 bytes written at
  8192 into a 1024-byte file make it 1536, with the bytes at 1024.
- A Slot Read wholly past the end of the file is 2; one that straddles
  the end is 0.
- A Slot Write of 512 bytes takes 8 to 20 ms, a Slot Read of 512 bytes
  4 to 16 ms, and one of 16 KiB 23 ms. A read after a write, on the same
  slot or another, gives what was written.
- No command answered 7. Firmware treats a 7 as EIO.
- Get File after an Open File gives the path opened.
- Open File's parameter struct holds its integers as words and its path
  as bytes. With `bridge_endian_little` clear, byte zero of the path is
  in bits 31:24 of its word, but the host reads the flags at 0x100 and
  the size at 0x104 as whole bridge words. Flags of 3 packed like the
  path, low byte first, arrive as `0x03000000`, which clears both
  documented bits and sets two reserved ones.
- Flush, `0x0188`, gets no reply, so the core never sends it, and the
  bitstream has no command for it. A Slot Write returns once the host
  has taken the bytes. No other Pocket core uses Flush; the PlayStation
  core keeps its memory cards with plain Slot Write.

**How the `.sav` grows.** `sw/sav.c` keeps the file's size itself, which
is never below the end the volume has written: the size table's at the
open, any size at all, and after that what a confirmed resize set. A
write within it goes out as it is, so a `.sav` padded to 64 MiB is never
resized. A write past it first resizes the file once, with the resize
bit alone, straight to the next 16 KiB boundary at or above the end of
the write, counted from the start of the file, so a file of any size is
on a boundary after its first growth, and 64 MiB, the volume, is one.
The size table must then say that size, or the write fails and the size
stays as it was. The bytes the resize added are written with zeros
before the write, but for the write's own sectors, since a resize
leaves the card's old bytes there and the volume grows into FAT sectors
that must read as free. A create is a growth from nothing to 16 KiB,
confirmed the same way, and the first write zeros it. A trim, when files
at the end of the volume are deleted, resizes the file down to the
cluster sav.c cuts it at. Reads are only of the bytes below the size.
Every Slot Write goes through the 512-byte write window, `FILE_WIN`, and
every Slot Read through the `.sav`'s window in the staging store,
`SLOT_WIN(SLOT_SAV)`, 32 KB at a time.

**The bridge's deadline is the shorter of the two.** The bridge and
`pocket_file` both time out a data slot command, the bridge after 2^26
cycles of clk_74a, about 0.9 s, and `pocket_file` after 2^27, about
1.8 s. The bridge is the side left waiting on a silent host, and only
its own timeout returns it to idle. If `pocket_file` gave up first, the
bridge would still be waiting when the next command started.
`pocket_file` takes a command as accepted when `target_dataslot_done`
falls, so the next command would find `done` already low, take the
abandoned command's late result as its own, and then run at the host
with nothing waiting for its result. With the bridge's deadline the
shorter, a command the host ignores comes back as result 7 and not as a
`pocket_file` timeout.

**A sleep never lands in a command.** Every file command the firmware
makes is waited out before its call returns, so a save is made between
them, and is refused while a file is open for writing. A wake mounts the
`.sav` again and opens each file again by name, at the position it had.

**The package ships both folders.** The host creates no directories, so
`src/host/pocket/dist/` has `Saves/rp6502/common/` with a `.keep` file
in it, which keeps the folder in the zip, and the build puts
`boot.bin` in `Assets/rp6502/common/`. The card has both folders
once the core is installed.

**Much of the host behaviour in this section was measured on
hardware.** A Pocket firmware update can change it without notice. When
this section and `filetest.rp6502` disagree, the ROM is right.

## The host interface

APF packs the bytes of a controller register most significant first, so
the keyboard's first scan code is in `joy[31:24]`. The keyboard's
modifier field and the mouse's sixteen-bit fields are little endian
within that packing, so each field arrives with its low byte in its high
half, and `apf.c` reads them that way.

`filetest.rp6502` (tests/filetest) calls every file and directory op on
`SAVE:` and prints a line for each check, in the simulator as well as on
the card; `tests/filetest/run.py pocket` reads it through the link port
and judges it against the FatFs reference.

### Get File on an unbound slot

Get File returns 0 for a bound slot and also for a slot that is defined
and bound to nothing, which is each File slot until it is opened. The
host writes the whole 256-byte response struct on every Get File, and
the struct holds the path for a bound slot and starts with a NUL for an
unbound one, so `fs_getfile` treats an empty name as an unbound slot.

`pocket_file` sets the status bit `FILE_ST_WROTE` when the host writes
into the staging store while a Get File is outstanding. Since the host
writes the struct for a bound slot and for an unbound one, the bit is set
in both cases and does not distinguish them.

### One file command at a time

`pocket_file` runs one file command at a time and reports its status in
one register. `fs.c` waits out each of its commands before the call
returns, but the debug link's file monitor leaves its own in flight
across passes of the main loop. So `fs.c` issues each command under a
worker id, its own or the monitor's, records the worker whose command is
in flight, and keeps a finished command's status for that worker rather
than dropping it, so a command of its own waits for the monitor's to
finish and the monitor still gets its status.

## Reading the console

What the console prints goes to the screen, and in a firmware built for
the bench to the debug link below too. A start that is refused, such as
a ROM that does not load, says why there in one `?` line, as on every
machine.

The firmware's own log lines, `RP6502_LOG` in `core/sys/debug_log.h`,
go to the machine's debug port, `MMIO_CONSOLE` in
`src/host/fpga/sw/log.h`, at the level the tree is configured with,
`RP6502_LOG_LEVEL`: none in a release, ERROR in a Debug build. Only the
simulation reads that port. On a Pocket the debug link is the
way to see the firmware: its console.

## The debug link

A firmware built with `RP6502_CONSOLE_DEBUG` puts the debug console of
`src/core/com/dcon.h` on the link port, the Game Boy link socket, as the
same option does on the Pico: one more end of the console's UART. What
the console prints goes there, and what is typed there arrives as the
UART's, a Ctrl-C raising the SIGINT. The screen and the docked keyboard
work as before. A release has none of it.

**The cable.** The Analogue Pocket nanoloop USB cable plugs into the link
socket and shows up on a computer as a USB-MIDI device. In its binary
mode it is the link's clock master, and the computer has it exchange four
bytes at a time with the Pocket, about 2 KB/s each way.
`src/core/dcon.py -d pocket` is the computer's end, and
`link/README.md` says how to run it. With the cable on the computer alone
it reports only fill bytes, so the computer side can be checked first.

**The link port needs cartridge power.** `core.json` sets `link_port`
and a `cartridge_adapter` of `0x40000000`, cartridge power always on.
With cartridge power off the Pocket's link socket passes nothing: on the
bench the cable clocked away and the core saw not one edge, until
cartridge power came on. Analogue's documents say neither.

**A proxy streams the block.** A probe reads a Pico's block in its RAM,
but nothing reaches the Pocket's memory, so the link's own unit,
`sw/link.c`, runs a proxy of it, `core/com/dcon_link.c`, which plays the
tool's part in the firmware and streams the block over the link. The
console's output goes from the block's ring to the port only while the
port has room, and nothing waits on the link: unpaced, the default, what
the console prints faster than the link's 2 KB/s is dropped and counted,
so the machine runs at full speed with no cable; paced, which the tool
asks for, the output waits in the console's queue and the Pocket runs at
the link's speed while it prints, and a tool that stops clocking the link
for a second is let go. The tool sends typed bytes only up to the room
the firmware reports in its status lines, so the firmware takes every
byte the port brings at once. The block is in `.noinit`, which a start of
the firmware leaves alone, so a tool that asks for pacing and then starts
the firmware again, or the Pocket's own reset, captures the start whole.

**Channels.** The bytes each way are framed as
`src/core/com/link_frame.h` says: fill bytes, an escape, and eight
channels. Each side names its channel again after every 64 data bytes,
so a switch lost on the way misroutes no more than that. Channel 0 is the
console, channel 2 the APF file monitor, below, and channel 3 the debug
console's control and status lines, `core/com/dcon_link.h`. Channels 1
and 4 to 7 are reserved, for MIDI to a computer or a debugger one day.

**The file monitor.** A link firmware also runs Analogue's target file
commands as a computer tells it on channel 2, `sw/link_apf.c`, and
answers with their raw results and timing: Open File with any path,
flags and size, Read and Write with a seeded test pattern, Get File and
the size table, and, when an open answers 7, how long the host stays
busy. It answers the questions about the Pocket's file system that the
host models in `tests/host/pocket` rest on, without a probe ROM per
question. It takes its turn at the bridge between a program's file
commands, through `fs_ext_start` in `sw/fs.c`, and opens, reads and
writes only the debug slot, File slot 2, which nothing else uses, so
experiments run beside a running program. An open the host answers late leaves the host busy, so a
running program's own file calls can fail meanwhile.
`link/apfmon.py` is the computer's end, a prompt or a Python module, and
`link/README.md` gives the protocol.

**The port.** `core/pocket_link.sv` is in every bitstream, the option or
not, and only the firmware decides whether it is used. It follows the
cable's clock, as a Game Boy on an external clock does: SCK idles high,
SO changes after each falling edge, SI is sampled on each rising edge,
most significant bit first. Bytes to send wait in a queue of 16 and
bytes received in one of 64, so the firmware reads the port when it gets
round to it. With nothing to send the port sends 0x00, and it never
queues the fill bytes 0x00 and 0xFF it receives. A byte whose clock
stops part way for 500 µs is dropped and the one being sent starts again,
which brings the bit count back in step after the cable is plugged in
mid-byte. `tests/host/pocket/test_plink.cpp` checks the port against a
model of the clock master, and the framing through it both ways.

| address | register |
| --- | --- |
| 0x8001001C | `LINK_TX`: a write queues its low byte; a read gives bit 0, room in the queue |
| 0x80010020 | `LINK_RX`: a read gives the oldest byte received in bits 7:0, with bit 8 set, and takes it; bit 8 clear when there is none |

**Building it.** The bitstream is the same either way, so the option
rebuilds only `boot.bin`, and replacing that file on the card is the
whole change. From this directory:

```
cmake --preset release -DRP6502_CONSOLE_DEBUG=ON
cmake --build --preset release
```

Turn it off again the same way before building a release.
`RP6502_CONSOLE_DEBUG_OUT` and `RP6502_CONSOLE_DEBUG_IN` size the rings,
256 and 64 bytes unless they say otherwise; the status lines carry them,
so the tool needs no telling.

**Plugging in.** Start the core on the Pocket first, then plug the cable
into the Pocket's link socket; its other end may already be on the
computer. nanoloop warns that the cable can power a console through its
signal lines, so the Pocket should be on and running the core before the
cable touches it. Then run `dcon.py -d pocket measure`, and
`dcon.py -d pocket` for a terminal, or `dcon.py -d pocket serve` for an
agent's `run` steps. `tests/hil/pocket/README.md` has the hardware tests
of the link.

**What the link has shown.** The link has carried the file monitor's
measurements and the hardware tests on the owner's Pocket, so the clock's
idle level, its edges and the order of a message's four bytes on the
wire are as `core/pocket_link.sv` and `dcon.py` have them. The clock's
speed was read from nanoloop's page and the Game Boy's, not measured, and
how the cable draws or drives the link's lines while the Pocket runs a
core that drives SO is not measured either.

## What the card tree is made of

`src/host/pocket/dist/` holds everything the card needs except the files
that the build makes:

- `Cores/Rumbledethumps.RP6502/core.bin` comes from the Quartus build
  through `src/host/pocket/gen/rbf_r_gen.py` (byte-wise bit reversal).
  `core.json` names it; the conventional name is `bitstream.rbf_r` and
  the loader reads whichever file the manifest names.
- `Cores/Rumbledethumps.RP6502/data.json` is `src/host/pocket/gen/version.py`'s
  `pocket_data.json`, the data slots of the staging map.
- `Assets/rp6502/common/boot.bin` is the soft CPU's firmware,
  `sw.bin` from the build tree's `assets/pocket` directory. It is the
  image of the ROM block: the code, the constants and the data's first
  values.
  The host loads it at 0x00000000, which the soft CPU sees as address
  zero too, and it may be as large as the 384 KB there. It is the only file
  the build puts in `Assets/rp6502/common/`. The fonts, the code page
  tables and the keyboard layouts are constants in it. The bitstream
  holds no glyphs, so the firmware builds the fonts on the video device
  at every boot.
- `Cores/Rumbledethumps.RP6502/icon.bin` and
  `Platforms/_images/rp6502.bin` are here already, made by
  `src/host/pocket/gen/image_gen.py`. Both use one format: two bytes a
  pixel, with the brightness in the first byte and zero in the second,
  the raster stored rotated a quarter turn counter-clockwise, and no
  header. Only the size differs, 36x36 and 521x165, so each file is
  exactly width × height × 2 bytes long. The build does not run the
  script, so it is run again by hand when the artwork changes and what it
  makes is committed.

## First bring-up

The bitstream holds no firmware. The host writes `boot.bin` into
the SDRAM while the core is in reset, and the core leaves reset when
the host says so and the last of those writes has left the bridge's
queue. The soft CPU's first fetch then misses the
cache and reads the firmware's first line from the SDRAM. Once the
machine runs, the bridge drops any write the host makes to the soft
CPU's memory.

`core_top` takes one parameter. `CORE_TEST_PATTERN` replaces the
picture with colour bars while leaving the machine built, so one build
separates "is the video path alive" from "is the machine alive".

A ROM that stages but does not load prints the loader's reason on the
console, such as `?ROM data invalid` or `?ROM has no reset vector`, and
one too large for the ROM slot `?ROM too large`.

From this directory, `cmake --preset release` then
`cmake --build --preset release` assembles the card tree into
`build/pocket/package`. Zip the contents of `build/pocket/package` with
its directories at the archive root.

That tree needs Quartus 17.0.2 Lite, from
`~/intelFPGA_lite/17.0/quartus/bin` or the PATH, `gcc-riscv64-unknown-elf`
and `picolibc-riscv64-unknown-elf`, and it needs neither Verilator nor
the test suite. Another Quartus is left out, and the configure says so.

## What each change costs

The default target is the only one needed, because the three steps this
build runs differ greatly in cost and CMake reruns only the steps whose
inputs an edit changed.

Synthesis, placement and routing take about seven minutes and depend on
the RTL, the constraints and the fitter assignments. Compiling the
firmware takes seconds and depends on the firmware's sources. Copying
the card tree is instant.

The firmware is a file on the card, `boot.bin`, and no part of the
bitstream. A firmware change compiles, is copied into the package, and
runs no Quartus tool. On a card that already has the core, replacing
`Assets/rp6502/common/boot.bin` is the whole update.

The timing analyzer and the Design Assistant run with the fitter. The
gates count what the collections of the machine's SDC and `pocket.sdc`
match in the synthesis netlist, after synthesis and before the fit,
against `quartus/sdc_counts.txt`, so a count is the same on every fit.
They also fail the build on a net over its `set_net_delay`, and on a
crossing whose synchronizer the timing analyzer did not find.

Every control bit and Gray-coded value that crosses between clocks,
`clk_74a` and the PLL's, or from a pin, goes through
`src/core/sys/sync.sv`, the machine's synchronizer, and `sync.sdc` cuts
the path into its first flop. A value that a toggle guards, such as a
file's parameters or a savestate's word, crosses beside its toggle, on a
path `pocket.sdc` bounds. The pads, the host's time zone and keyboard
words and the RTC cross whole, through `core/pocket_word.sv`'s
handshake, whose data path `pocket.sdc` bounds the same way. The
machine's reset is the one exception: it is asserted at once, with no
clock, and released through two flops of its own in `core/pocket_core.sv`.

**The project file is not a dependency of the fit.** Quartus rewrites
the `.qsf` during a compile, and the next configure writes the generated
text back, so a fit that depended on the `.qsf` would rerun after every
configure that follows a compile. The fit depends instead on the CMake
code that generates the `.qsf`.

The bring-up ROMs — `filetest`, `file`, `storage`, `psg`, `opl`, `probe` —
are built into `build/rtl/roms/` and are deliberately not in the
package. Copy the ones you want into `Assets/rp6502/common/` on a card
when testing.
