# Porting to MiSTer

These notes are for working on this core. The core is the machine,
`core/mister_core.sv`, with its firmware, `boot.rom`, which Main loads
at core start. It boots to the console's terminal, on screen and on the
UART to the HPS, runs the ROMs the OSD's Load ROM sends, and takes
Main's keyboard, mouse and joysticks. Everything it keeps is in the
DDR3, so it needs no SDRAM board. Its one drive is `SAVE:`, the FatFs
volume of every machine, in the ROM's `.sav`, which Main mounts on
hps_io's SD slot 0. Its savestates are the Pocket's Memories, in four
slots picked from the OSD, which Main keeps as files.

## Changes to propose to Main

The core runs on stock Main. These small changes to Main_MiSTer would
make it better, and are small enough to be likely accepted. Add to this
list as more come up.

- **A shared folder. High priority.** A core can write only inside an
  image Main opened and named; the one file it can make and grow is its
  `.sav`. It cannot create a file in `games/RP6502/`, so the machine
  cannot keep a ROM it fetched where Load ROM finds it. Main already
  gives ao486 and the PCXT cores (`support/x86/x86_share.cpp`, switched
  on by `is_x86()`) and Minimig (`support/minimig/minimig_share.cpp`) a
  shared folder: the core asks through a mailbox in DDR3, and Main
  opens, creates, writes, renames and lists real files under
  `SHARED_FOLDER`. The same service for RP6502 would let the firmware
  give programs the MiSTer's own files, as the Pocket's bridge does.
  The proposal is x86_share's own code, polled for RP6502 too, with
  two extensions:
  - **Long names.** x86_share is DOS's network redirector, so every
    name is 8.3 and upper case (`name83()`). The machine's FAT has long
    names everywhere else, so the requests need long-name forms.
  - **A root per core.** `SHARED_FOLDER` is one MiSTer.ini setting,
    shared with ao486. RP6502's root is `games/RP6502/`.

  The mailbox is at 0x300CE000 (`SHMEM_ADDR`), inside the soft CPU's
  block, so that 8 KB page moves out of the way (The DDR3, below).
  Pretending to be an x86 core is not an option: `is_x86()` turns on all
  of Main's PC support.
- **Ethernet. High priority.** The machine's only link off the MiSTer is
  the UART, so it cannot fetch a ROM, set its clock over NTP, or reach
  what the RIA-W reaches over Wi-Fi. Main already bridges Ethernet
  frames through DDR3 for about ten cores. Sun, HP 9000, DEC Alpha and
  IBM RS/6000 share one mailbox protocol in which Main is the wire: the
  core writes frames into TX slots and Main sends them on a raw socket,
  and Main writes received frames into RX slots, with a write and read
  index each way, a generation word for core resets and a MAC word.
  `support/decalpha/decalpha_enet.cpp` is the cleanest copy, switched on
  by `is_decalpha()`, over the host layer every bridge uses
  (`support/minimig/minimig_a2065_ethernet.cpp`): eth0 or eth1
  promiscuous with a filter on the guest's MAC, a macvlan child of eth0,
  or tap0. The proposal is decalpha_enet.cpp's own code, polled for
  RP6502 too, with two changes:
  - **Our own base.** Every bridge maps 0x1FF00000, outside the part of
    the DDR3 a core keeps to. Ours is 64 KB at 0x30410000, just past the
    debug console's block (The DDR3, below). Better still, one module
    could serve all five cores, given each one's base, magic, status
    field and MAC prefix, instead of a fifth copy.
  - **Our own MAC.** A locally administered one, 02 then eth0's low
    bytes, in place of a vendor OUI.

  No NIC is emulated: the firmware runs lwIP over the slots, as the
  RIA-W runs it over Wi-Fi, and does its own DHCP. The core needs only
  the block, reached uncached as the debug console's is, and a Network
  option in the OSD. On a wired MiSTer the default, eth0, needs no setup:
  the machine gets its own lease from the LAN. A Wi-Fi station cannot
  send a second MAC, so over Wi-Fi only tap0 works, and Main has no NAT:
  today the user routes it by hand. The ask includes that: with no wired
  link, Main forwards and NATs tap0 out through Wi-Fi and gives the
  machine an address on it, so outbound connections work with no setup.
  Inbound ones through the NAT are nice to have, not needed.
- **UTC.** `user_io.cpp`'s `rtc_is_utc()` names the cores (NeXT, HP
  9000, XL1200) whose timestamp, hps_io's `TIMESTAMP`, is UTC; every
  other core gets the MiSTer's local time on the RTC and its local
  standard time on the timestamp (`mktime` of a `gmtime`, which has
  `tm_isdst` 0, so in summer time it is an hour behind the RTC). Adding
  RP6502 there, a core-name check like the others, turns on that
  existing feature for us. The core already takes the timestamp
  (`TIMESTAMP` in `sw/bridge.h`) and uses it as UTC when it is neither
  the RTC's local time nor an hour behind it, by more than two seconds
  (`fpga_rtc_utc` in `fpga_host.h`), so with such a Main the clock is
  right whatever the OSD's time zone, which then only names the local
  time and gives its rules. A MiSTer at UTC or UTC+1 just then sends a
  timestamp that looks like a stock Main's, and the core uses the RTC
  through the OSD's zone, the same time when that zone is the MiSTer's.
  On a stock Main the OSD's time zone must be the MiSTer's own
  (`/media/fat/linux/timezone`).
- **The ROM's name.** Main tells the core a loaded file's extension and
  never its name, so argv[0] is always `:MiSTer.rp6502` and the core
  tells ROMs apart by their length. Sending the name would give programs
  their real argv[0].
- **Settings that save themselves.** The core's options, Keyboard,
  Region, City and the savestate slot, are kept only when the user picks
  Save settings, which trips people up on every core. Main could save
  the status for RP6502 as the OSD closes (`user_io_status_save`, which
  Save settings calls in `menu.cpp`), a core-name check like the
  others, and then leave out Save settings for it, as it already leaves
  them out for Minimig and ST (`if (!is_minimig() && !is_st())`).
- **The F12 modifier at run time.** Main reads `F12KEYMOD`
  (`UIO_GET_F12_MOD`) once at core start (`user_io.cpp:1689`). Reading
  it again would let a core switch between F12 and Win+F12. Low
  priority: the core keeps Win+F12 for the OSD.

## Video

`core/mister_video.sv` hands `sys/` each canvas as it is, and MiSTer's
scaler, shaders and scanline filters do the rest. The rules:

- **Native pixels.** A canvas goes out at its own width and height, with
  no letterbox, no pillarbox, and no pixel or line doubling. A 320x240
  canvas is 320 pixels on 240 lines.
- **True aspect.** Pixels are square, so `VIDEO_ARX:ARY` is the canvas's
  own shape: 4:3 for 640x480, 320x240 and the console, 16:10 for
  640x400 and 320x200, 16:9 for 640x360 and 320x180.
- **The machine's 60 Hz.** Every frame is 840000 clk_sys, the machine's
  800x525 frame at 25.2 MHz, so `vsync_adjust` can lock to it.
  Progressive; `VGA_F1` and `VGA_SL` are 0.
- **A new canvas may resync HDMI.** Main re-programs HDMI when what it
  measures changes and `vsync_adjust` is 1 or 2.
- **The same canvas never does.** Programs select the canvas they have
  to clear the scanline table between scenes. Nothing Main measures may
  change then, not for one frame.

Main reads the video through `UIO_GET_VRES` and `UIO_GET_FB_PAR`
(`Main_MiSTer/video.cpp`, `get_video_info`), and resyncs on a new
`nres` or a new aspect. `sys/hps_io.sv`'s `video_calc` measures the
core's CE_PIXEL, DE, HS and VS after `sys_top.v`'s `sync_fix` and
`scanlines`, which change none of their timing. At each fall of VS it
compares the DE pixels of the first line and the DE lines of the frame,
and `new_vmode`, with the last frame's, and any change bumps `nres`
about 15 frames later. It also keeps the clocks from HS to DE (de_h),
the lines from VS to DE (de_v), the clocks between strobes (pixrep),
the DE clocks of a line, and the frame's clocks; the clk_100 timers
keep the HS and VS periods.

| canvas | line clocks | lines | CE | DE lines | VS lines | de_h | de_v | ARX:ARY |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 640x480, console | 1600 | 525 | every 2nd | 0-479 | 490-491 | 96 | 33 | 4:3 |
| 640x400 | 1600 | 525 | every 2nd | 0-399 | 450-451 | 96 | 73 | 16:10 |
| 640x360 | 1600 | 525 | every 2nd | 0-359 | 430-431 | 96 | 93 | 16:9 |
| 320x240 | 3206, line 261 3234 | 262 | every 8th | 1-240 | 244-246 | 326 | 16 | 4:3 |
| 320x200 | 3206, line 261 3234 | 262 | every 8th | 1-200 | 224-226 | 326 | 36 | 16:10 |
| 320x180 | 3206, line 261 3234 | 262 | every 8th | 1-180 | 214-216 | 326 | 46 | 16:9 |

A line is active, front porch, HS, back porch; HS is pixels 656-751 of
the 640 raster and 330-359 of the 320 one. The 320 raster is 240p at
15.7 kHz with its picture 80% of a line, as the 640 one has. No 262
equal lines make 840000 clocks, so one line in the back porch is 28
clocks longer. VS sits in the middle of the lines below the picture, so
a CRT centres it.

How the same canvas keeps all of it:

- Everything but the colour is a function of the raster's counters and
  of the canvas's width and height, and the canvas is taken only at the
  end of a frame from the machine's, which changes only when a program
  writes a different one. The console and 640x480 decode alike, so a
  program's exit back to the console changes nothing.
- The raster never stops. vid_frame only sets its phase, and both
  rasters are as long as the machine's frame, so after the first frame
  it finds the raster already there. A new canvas starts a whole frame.
- A cleared table, a frame with no rows, a held or reset machine: these
  reach only the colour. Black is the colour, never DE dropped.
- `new_vmode` is tied low.

The firmware's `vga_canvas_select` clears the table even for the same
canvas; that is what the call is for, so it has no same-canvas check.

A 320 wide canvas is 15 kHz, so `VGA_SCALER` follows MiSTer.ini's
`forced_scandoubler`, unless `direct_video`: a 31 kHz-only analog
monitor gets the scaler's picture and a 15 kHz CRT the core's own.

## The tree

MiSTer's maintainers rebuild a core from its repository with Quartus
17.0.2 and a fresh `sys/`, so the build exports a tree in the shape of
Template_MiSTer, <https://github.com/MiSTer-devel/Template_MiSTer>, to
`build/mister/RP6502_MiSTer/`:

| | from |
| --- | --- |
| `sys/` | upstream, the tree pinned in `sys.pin`, never edited |
| `RP6502.qpf`, `.qsf`, `.sdc`, `.sv` | `tree/`, written by hand |
| `rtl/pll.v`, `pll.qip`, `pll/` | `tree/rtl/`, the PLL wizard's output |
| `rtl/*` | the machine's RTL, the soft CPU's hazard3 modules and the MiSTer glue, in one folder, and `mister_stamp_pkg.sv`, the OSD's version line (The top, below) |
| `rtl/wiring.sdc`, `rtl/sync.sdc` | `src/core/sys/`, the machine's multicycles and its synchronizer's cut |
| `files.qip` | generated: the RTL and includes in `rtl/`, then `rtl/wiring.sdc`, `rtl/sync.sdc`, `RP6502.sdc` and `RP6502.sv`; the PLL comes in through `sys.qip` |
| `releases/RP6502_<date>.rbf`, `releases/boot.rom` | the package step |
| `credits.txt` | the package step, from this folder |
| `README.md`, `clean.bat`, `.gitignore`, `LICENSE.GPL-3.0-or-later`, `LICENSE.GCC-exception-3.1`, `COPYING.picolibc` | the package step, from `release/branch/`, for the branch `mister` |
| `LICENSE.BSD-3-Clause`, `LICENSE.Apache-2.0`, `LICENSE.LicenseRef-FatFs` | the package step, from the vendored sources `release/licenses.cmake` names |

`RP6502.qsf` is Template.qsf with `TIMEQUEST_MULTICORNER_ANALYSIS ON`
and no assignments of our own. Its `LAST_QUARTUS_VERSION` stays "17.0.2
Standard Edition", the line Template has, although Quartus rewrites it
in any project it opens; the build only ever opens copies.

`sys/` comes, when CMake configures, from the branch `mister` of this
repository, which publishes the core, or else from a Template_MiSTer
clone at the pinned commit:

    cmake --preset release \
        -DRP6502_MISTER_SYS_REPO=<a Template_MiSTer clone>

Either way its git tree id must be the one in `sys.pin`. Without it there
are no MiSTer targets, and tests/rtl skips `sys_sdc_names`.

## Building

| target | does |
| --- | --- |
| `mister_export` | writes the tree; `sdc_gate.py` checks its SDC |
| `mister_elab` | analysis and elaboration of a copy of the tree, in `build/mister/elab`; seconds, worth running after every RTL edit |
| `rbf` | the stock flow's steps, as `quartus_sh --flow compile RP6502` runs them, one by one in `build/mister/bitstream`, with the gates every FPGA host's fit passes (`src/host/fpga/README.md`) |
| `package` | `build/mister/package/_Computer/RP6502_<date>.rbf`, `games/RP6502/boot.rom` and `games/RP6502/credits.txt`, zipped in `RP6502_MiSTer.zip`; the rbf and `boot.rom` copied into the tree's `releases/`, and `credits.txt`, the branch's files and license files into the tree |
| `mister` (all) | the elaboration, `rbf` and `package` |

The core is built with Quartus 17.0.2 Lite, as MiSTer's maintainers build
it and as the Pocket is, from `~/intelFPGA_lite/17.0/quartus/bin` or the
PATH. CMake leaves out any other version. `rbf` runs `sys/build_id.tcl`,
`quartus_map`, `quartus_fit`, `quartus_asm` and `quartus_sta` with the
flow's own options, rather than the flow, so the gates can count the
synthesis netlist before the fit, as they do the Pocket's; what it builds
is what the flow builds from the same tree. `bitstream` keeps its `db/`
between builds, and every file of the export is copied over it before
each one, the qsf Quartus rewrote among them.

CI's `mister` job builds the same preset with the same Quartus, the
`raetro/quartus:mister` image, and takes `sys/` from Template_MiSTer at
the commit `sys.pin` names. A release carries its zip as
`rp6502-<version>-mister.zip`.

The `<date>` of a release is the `BUILD_DATE` that `sys/build_id.tcl`
wrote for the fit, the date the OSD's V line shows.

The gates read these, in `quartus/`:

- `drc_baseline.txt`: the Design Assistant's findings the fit may
  report, seeded from this core's own fit. Its `core emu:emu|` line
  counts only the findings that name a node of `emu`. Those of `sys/`
  alone move between fits of the same design, so the gate prints their
  count as `vendor` and does not fail on them. `rbf` waits for it; the
  target `bitstream/fit.stamp` runs the fit and the Design Assistant
  without the gates, and leaves `output_files/RP6502.drc.rpt` to seed it
  from.
- `sdc_counts.txt`: the registers each collection in
  `src/core/sys/wiring.sdc` and `sync.sdc` matches in the synthesis
  netlist, counted after `quartus_map` and before `quartus_fit`, so they
  are the same on every fit. Those of `wiring.sdc` are the Pocket's.
- `sys_ignored.txt`: the assignments of `sys/` Quartus leaves unapplied.
- `sys_corners.txt`: the clocks of `sys/` judged at one corner, as
  MiSTer's own builds judge every clock.
- `sys_filters.txt`: the filters of `sys/`'s SDC that match nothing in
  this core, because they belong to a `sys/` feature it does not use.

## Releasing

The branch `mister`, which has no history in common with the others,
publishes the core: the exported tree, the latest release, and a MiSTer
Downloader database that installs it, `picocomputer/rp6502`. Users copy
its drop-in, `downloader_rp6502.ini`, to their SD card.
`release/db.py` writes the database; its header says what it holds.

`package` makes the export the branch's tree but for the database: it
adds the files in `release/branch/`, the branch's `README.md`,
Template_MiSTer's `clean.bat` and `.gitignore` (as `gitignore`, so it
ignores nothing here), copied from the commit in `sys.pin`, GCC
13.2.0's `COPYING3` and `COPYING.RUNTIME` (as `LICENSE.GPL-3.0-or-later`,
which is also the license of `sys/` as a whole, and
`LICENSE.GCC-exception-3.1`), and picolibc 1.8.6's `COPYING.picolibc`,
the toolchain's; and, from the vendored sources, the license files
`release/licenses.cmake` names. The branch root has one
`LICENSE.<SPDX id>` for each license of the rbf and of `boot.rom`, and
picolibc's notices, and the branch's README lists each part with its
SPDX id and its file.

`credits.txt` is the core's credits: who made each part of the rbf and
of `boot.rom`, and the SPDX id of its license. Each host keeps its own,
as it lists its own drivers; this one is written by hand and changes with
what the rbf and `boot.rom` are built from. The package step ships it as
a plain file, as the Pocket ships its own: in the zip beside `boot.rom`,
as `games/RP6502/credits.txt`, and at the root of the branch's tree.

A release is two commits: the tree, then the database, whose files are
fetched from the commit before it, by URLs that never change. CI makes
them on a release tag: its job `mister-branch`, after `release`, takes
the tree the `mister` job exported and runs the steps below as the
github-actions bot, with `MiSTer: release <version>` and `MiSTer: the
Downloader database of release <version>` for messages, checks `sys/`,
and pushes. The first release starts the branch, as an orphan. By hand,
after `package`, in a worktree of the branch (`git worktree add <dir>
mister` makes one, once):

    git rm -rq .
    cp -a <repo>/build/mister/RP6502_MiSTer/. .
    git add -A
    git commit
    python -X utf8 -B <repo>/src/core/build.py \
        <repo>/src/host/mister/release/db.py .
    git add -A
    git commit

The first commit is the export alone; `git rm` takes out whatever an
older export had that this one does not. `releases/` holds only the
latest release: its dated rbf and the `boot.rom` it runs with. An
older rbf would not run with that `boot.rom`,
so the older pairs live in the branch's history, one commit each, and
`db.py` refuses a `releases/` with more than one dated rbf. `git
rev-parse HEAD:sys` must then be the tree in `sys.pin`. Push the branch,
never forced; the database's files are fetched from it, so they go up
together.

## The firmware

`boot.rom` is the soft CPU's firmware, `sw_bin_mister`'s
`build/mister/assets/mister/sw.bin`. It is the shared one in
`src/host/fpga/sw`, with what the MiSTer decides behind its host seam
(`src/host/fpga/README.md`):

- `gen/version.py`: `HOST_VERSION`, 9, which with the machine's half
  makes the register layout version, 0x4D002009, host id 'M'; the
  DDR3's map (The DDR3, below); and the OSD's entries that are made at
  build time, `SS_CONF`, `SLOT_CONF`, `TZ_CONF`, `TITLE_CONF` and
  `DOCS_CONF` (The top, below). It writes `mister_version.h` for the
  firmware and `mister_version_pkg.sv` for the RTL. Raise `HOST_VERSION`
  when the host window or `fpga_host.h` changes in a way the firmware
  sees.
- `gen/stamp.py`: the OSD's version line, `VERSION_CONF`, in
  `mister_stamp_pkg.sv`, from the version CMake gives it (The top,
  below).
- `machine.h`, `drivers.h`: the Pocket's driver list with `hps.c` in
  place of its APF. The one drive is `FAT_SAVE_DRIVER`, `SAVE:`
  (`src/osal/fat/save.h`), the last STD row, so the boot drive, with
  `OEM_FS_DRIVER` before it as on the Pocket, and FatFs with the
  settings of every machine whose only volume is `SAVE:`
  (`src/osal/fat/fat.cmake`). `host/fpga/sw/fpga_machine.h` defines
  `RP6502_SST` for every FPGA host, so the stdio rows keep their
  savestate parts, and sets `RP6502_HAS_EXEC` 0, so EXEC fails with
  ENOSYS, as on every game player.
- `fpga_host.h`: the RTC, the ROM slot, the savestates of `sw/ss.c`
  behind the wake seam, and the seams of what the core does not have
  yet. The clock is the local time Main sends as BCD before it lets the
  core out of reset, which `fpga_rtc_epoch` turns into seconds, and the
  time zone is the OSD's Region and City, one of `core/def/tz.def`'s
  zones, which should be the MiSTer's own, since Main's RTC is its
  Linux's local time. The shared `host/fpga/sw/time.c` takes the local
  time to UTC by the zone's rules with core's `tim_tz_utc`, as the
  Pico's SET TZ zones are read: an hour that comes twice as summer time
  ends is taken as the second, in standard time, and an hour summer
  time skips, which Main never sends, as standard time. `fpga_rtc_utc`
  gives the timestamp instead when it is UTC (Changes to propose to
  Main). `fpga_tz_setting` and `fpga_kb_layout` read the OSD's Settings
  from its status, `sw/bridge.h`'s `OSD_KB`, `OSD_REGION` and
  `OSD_CITY`: the zone is the region's first zone plus the City, its
  first for a City past its list and Etc/UTC for a Region past the
  list, and the shared `host/fpga/sw/cfg.c` follows them as on the
  Pocket, a change at once.
- The start. The shared start loop, `host/fpga/sw/fpga_main.c`, runs
  the ROM in the slot once a Load ROM has come. `sw/welcome.c`, a
  driver, draws the title screen on a first boot, when the main loop's
  first pass finds no program run and no ROM in the slot: the machine's
  name in double size, its version, the docs' address and the keys for
  the OSD and the savestates in a box, centered, the cursor hidden. The
  first program then starts on a terminal reset with RIS. A start that
  is refused says why in one line on the console, worded from
  `core/def/str_en.def`: `?ROM too large` for one too large for the
  slot, the loader's own reason for one that does not load, such as
  `?ROM data invalid` for an empty file or `?ROM has no reset vector`,
  and the errno's line, such as `?Disk error`, for one the slot could
  not give.
- The ROM's name. Main tells the core a file's extension and never its
  name, so the ROM in the slot is always `:MiSTer.rp6502`, its argv[0]:
  the null drive's one ROM (`core/rom/nodrive.h`), recorded as the file
  `sw/fs.h`'s `FS_ROM_FILE` names. A program sees no real name, a known
  gap. Its save is its own all the same, since Main names the `.sav`
  from the file (The save, below).
- `sw/bridge.h`: mister_core's host window at 0x80000000, decoded by
  bits 18:16. 0 is the console's UART; 1 what hps_io has from Main: the
  OSD's status, the RTC, the keyboard, the mouse, the timestamp and the
  joysticks, and `OSD_MASK`, status_menumask's bits 15:1; 2 the ROM
  slot's `ROM_SIZE` and `ROM_LOADED`; 3 the version that `ver_check`
  reads at 0x80030000; 4 hps_io's SD slot 0: the mount, the `.sav`'s
  size as the core knows it, a block request's registers and its 16 KiB
  buffer; 5 the OSD's savestate requests and its popups; and 6 the
  debug console's block, read and written as memory. Everything else in
  the DDR3 the firmware reaches through the staging store, at each
  place's distance from `MEM_BASE`, as `mister_version.h` gives it: the
  ROM slot, `ROM_IMG` and `ROM_MAX`; the savestate slots, `SST_SLOT`;
  and the savestate blob, `SST_BLOB`, just past the soft CPU's memory,
  as large as a slot less its header.
- `sw/uart.c`: the console's serial line. The UART is attached as the
  console's wire (`core/com/manifold.h`), so it carries what the
  terminal shows and what is typed on it reaches the console as on the
  Pico's serial line: 115200 baud 8N1, with no flow control. The console
  already keeps that pace, so a byte that finds the core's queue full
  waits for room. It stays the console's wire until PPP and MIDI
  take the UART; the bench's console is the debug console.
- `sw/ddrcon.c`: the debug console (The debug console, below), in a
  firmware built with `RP6502_CONSOLE_DEBUG`: it gives
  `core/com/dcon.h` its block, window 6, before any driver prints.
- `sw/fs.c`: the ROM in the slot, the one descriptor it has, read
  through the shared `host/fpga/sw/stage.h`, which the start opens, and
  which `fs_rom_open` opens by its `:name`. FatFs hands out every other.
  It names the `.sav` only for `osal/fat/save.c`'s sake: Main picks the
  file, and `sw/sav.c` never looks at the name.
- `sw/sav.c`: `SAVE:`'s backing (`src/osal/fat/sav.h`), the `.sav` on
  the SD slot, by Main's rules (The save, below). It keeps the file's
  size itself, in the window's `SD_SIZE`, which the mount sets to Main's
  and only a growth it has seen land moves, so it is never past Main's,
  and it reads nothing at or past it. A write within the size goes out as
  it is, whole blocks, a block it covers in part read first, so a `.sav`
  padded to 64 MiB never grows. A write past it first grows the file to
  the next 16 KiB boundary at or above its end, by appending from the
  block that holds the old end, the first block Main takes a write of
  past the end, in requests of at most 16 KiB. The append carries zeros,
  the bytes of a partial last block, read first, and the write's own
  bytes, and its last block a marker, new at each growth, which is read
  back, since Main reports nothing: a dropped write reads as zeros, or
  0xFF before the file is made, and a stale tail in Main's buffer is not
  the new marker. A growth from nothing, the create, also reads block 0
  back. On a match the marker's block is written again with what belongs
  there and the size moves; otherwise the write is an error to the
  program, the size where it was, so the next try grows from there.
  Nothing truncates or removes a file over the slot, so a `.sav` never
  shrinks on its own, and a create that came to nothing leaves what
  landed for the next create to write over. The size lives in
  mister_core so the OSD's reset, which runs the ROM again on the same
  mount and boots the firmware afresh, finds the size the file grew to.
  At a launch, `osal/fat/save.c` refuses a `.sav` Main mounted read-only
  with `?Save file read-only`, and one with bytes that does not mount
  with `?Save file invalid`.
- `sw/ss.c`: the savestates (Savestates, below), the OSD's picks and
  the savestate keys `sw/hps.c` takes (The OSD, below), with the steps
  every FPGA host shares, `host/fpga/sw/state.h`: the hold, the save and
  the end of a load. A save is made as the Pocket makes one, with the
  machine held, into the blob, then copied into its slot, its header
  last: word 1 the blob's 32-bit words, then word 0 one past what the
  slot held, never all ones, so Main always sees a change and writes the
  file. A load copies the slot into the blob and checks it there while
  the program runs on: an empty slot, one whose state this build cannot
  load, or one read before a Load ROM, is refused with a popup and
  changes nothing. One that checks out stops the program, as the
  Pocket's load into a running machine does, so its files close the
  usual way, and is loaded with the machine held. The `.sav` is the one
  already on SD slot 0, so the `SAVE` row mounts it again and the rows
  after it reopen what was open on it. A load its rows refuse has reset
  the machine: the console says why, as on the Pocket, the popup says it
  was refused, and the machine stays stopped until the OSD's reset or a
  Load ROM. A save or a load that a Load ROM overtakes is dropped, and a
  save writes no header then, so Main writes no file of the old program
  under the new ROM's name. The Pocket's and the desktop's checks refuse
  a state of another ROM by its name, which here is every ROM's, so it is
  the `ASET` row, the ROM image's length, that refuses one.
- `sw/hps.c`: Main's input, the window's registers to core/hid, as the
  Pocket's `apf.c` has the dock's (`machine.h`'s `HID_MAX_SLOTS` is 2):
  - The keyboard is a USB keyboard to the HID driver, its connection
    written here: a report that is a bitmap of every usage, one bit
    changed by each key Main sends. `core/hid/ps2.c` turns hps_io's
    scan code set 2 into usages, every key Main's `ev2ps2` sends
    (`tests/cpu/hid/test_ps2.c` checks each), so the layouts, dead keys
    and key repeat are core/hid's, Main sending no repeats. hps_io gives
    Pause a key down and never a key up, so it comes up at once.
  - The mouse is a USB mouse, mounted by the first thing Main sends from
    it, since Main sends the mouse's input whether or not one is plugged
    in and a mounted mouse shows the console's pointer. Its report is
    what the window's sums moved since they were last read, Y and the
    wheel turned to HID's way, with the buttons as they are now.
  - Each of hps_io's four joysticks is its player, as the Pocket's ports
    are, and a player once Main has sent anything for it, since Main does
    not say which are plugged in. The d-pad is the d-pad, the sticks and
    the triggers pass straight through, and the type is unknown
    (`GAMEPAD_TYPE_UNKNOWN`): Main maps every controller to the SNES's
    positions, A east and B south, so the core cannot know what its
    buttons say. The sticks bit is set once the right stick has moved.
  - `hps_osd` sets `OSD_MASK` from the OSD's Region, bit n for region n
    and none for Etc/UTC, so Main shows that region's City (The OSD,
    below).
- `sw/hid.c`: core's input seams; `hid_remapped` has `hps.c` tell the
  players again.

What Main keeps from the core, in stock Main: Num Lock and Scroll Lock
switch its keyboard's joystick and mouse emulation, and F17 to F20 set
it, so none of them reach a program (a core with `PS2WE` would get them,
but also Main's key repeats). The OSD is Win+F12 (`F12KEYMOD`), so F12
alone is a program's. The core does not drive the keyboard's lights.

## The DDR3

Everything of the core's is in the DDR3, in the part from 0x30000000 to
0x40000000 that the wiki recommends a core keep to, clear of the
scaler's buffers and Main's frame buffer. `gen/version.py` maps it in
four regions on 4 KB boundaries, as Main's maps of `/dev/mem` need, and
fails the build for a map whose regions overlap or leave that part:

| region | at | bytes | written by |
| --- | --- | --- | --- |
| the soft CPU's block, `MEM_BASE` | 0x30000000 | 2 MB | the core |
| the savestate slots, `SS_BASE` | 0x30200000 | 4 x 512 KB | the core, and Main at a Load ROM |
| the debug console's block, `DCON_BASE` | 0x30400000 | 64 KB | the core and the tool on Linux |
| the ROM slot, `SLOT_BASE` | 0x38000000 | 128 MB | Main, at a Load ROM |

The soft CPU's block starts with its memory, `mmio.h`'s `MEM_MAX`
bytes, the cache's window, where `boot.rom` lands, and has the
savestate blob past it. Nothing the ARM writes shares a byte with
either, so the cache never holds a line the ARM has changed. The ROM
slot is the top 128 MB, a byte more than the largest size hps_io's
27-bit `ioctl_addr` reports, and Main copies a file into the DDR3 only
when it ends at or below the top, so a file too large for the slot never
reaches the regions below it. `mister_map` checks every place that
depends on the map (`gen/mister_map_gate.py`).

The port is `sys_top.v`'s `DDRAM`, an Avalon slave on the HPS's bridge,
clocked by clk_sys: a 64-bit word at each address, bursts, byte
enables, `DDRAM_BUSY` its waitrequest and `DDRAM_DOUT_READY` its
readdatavalid. Two modules stand in front of it:

- `core/mister_ddr.sv` is its one master. It has one request out at a
  time, so the soft CPU's accesses reach the DDR3 in its order, and
  sees a request through whatever resets meanwhile, since an Avalon
  master may not take one back. sys_top's RESET holds the port at
  sysmem's `f2sdram_safe_terminator`; mister_ddr stops issuing a clock
  before the terminator takes the port and starts again a clock after it
  lets it go. When the terminator sees RESET a clock before the core,
  a read issued on that clock is swallowed, and mister_ddr drops it
  once RESET falls, so mister_mem asks again. Besides `mister_mem`, its
  client is window 6, the debug console's block, never cached: a read
  waits for the DDR3, and a write is posted, with the next access
  waiting for it.
- `core/mister_mem.sv` is the soft CPU's memory: the cache's line port,
  the staging store and the boot loader. The cache is the MiSTer's
  shape, set in `mister_core`: 16 KB, 64 sets of 8 ways of 32-byte
  lines. A DDR3 read waits some 20 clocks for its first word and then
  takes one a clock, so a long line pays, and eight ways keep the
  firmware's main loop in the cache. A line is one burst of four words,
  and its write is posted. The staging store, `mmio.h`'s `STAGE`, is the
  DDR3 from `MEM_BASE` at its byte address, so it reaches every region.
  Its writes are posted, a word with its byte enables, and its reads are
  served from a look-ahead, the aligned line the last read missed in,
  fetched as one burst. The look-ahead is dropped wherever the DDR3 may
  have changed under it: at the soft CPU's reset, at a cache line written
  over it, and at each edge of a Load ROM, between which Main writes the
  DDR3 itself.

## The core

`core/mister_core.sv` is the machine as a MiSTer core: wiring,
`mister_mem` and `mister_ddr` (The DDR3, above), the loaders, the host
window, the console's UART (`core/mister_uart.sv`) and `mister_video`.

- **boot.rom.** Main sends it at core start with hps_io's download,
  index 0, a 16-bit word on each `ioctl_wr` (WIDE=1). A download at
  index 0 holds the soft CPU in reset from its start. Each word goes to
  its byte address in the soft CPU's memory as a halfword with its two
  byte enables, `ioctl_wait` held high until `mister_mem` takes it. The
  firmware runs once the download ends and the DDR3 has taken the last
  word, if a word came and none was past the 384 KB ROM block; hps_io's
  final address is not the file's length, since it adds 2 at the end
  even for an empty file. Other indexes, such as boot1.rom's 0x40, are
  not the loader's. What was loaded stays across the OSD's reset.
- **Load ROM.** Main loads the OSD's file into the DDR3 itself: `FS1`
  gives it the ROM slot's address, `SLOT_CONF`, so a file that ends at
  or below the DDR3's top it copies into the slot while hps_io's
  download at index 1 is high (the low six bits of `ioctl_index`; the
  high two are the extension's place in the F entry), with no
  `ioctl_wr`, and `ioctl_addr` holds the file's size meanwhile. A larger
  file Main sends through hps_io instead, a word at each `ioctl_wr`;
  such a word is written nowhere and refuses the ROM. soc hears of a ROM
  as the Pocket's bridge tells it of one: `rom_stop` from the download's
  start, which holds the 6502, so the program stops before a byte lands;
  then, at its end, `rom_set` with `rom_len`, one more `rom_upd`, and
  `rom_stop` low on the clock soc takes the size. The shared start loop
  then loads and runs it. The host window keeps `ROM_SIZE`, the file's
  size, odd or even, all ones for a ROM refused, and `ROM_LOADED`, set
  once a Load ROM has ended, so the firmware runs the ROM again after the
  OSD's reset. An empty file is a ROM of size 0, which the loader refuses
  as on every machine.
- **The host window**, `sw/bridge.h` (The firmware, above). wiring takes
  an access on the first clock its host stall is low, which only window
  6 raises, and a write carries the soft CPU's byte enables. Window 1
  holds the first RTC and the first TIMESTAMP Main sends.
- **Savestates.** The OSD's Save state and Load state are R entries,
  status bits 3 and 4, which Main raises and drops again at its next
  command, microseconds later, far too short for the firmware to see, so
  each rise is latched, with the Savestate Slot, status bits 2:1, as it
  was then, until the firmware clears it; a Load ROM drops both. Window 5
  holds these requests and the popup register, a write of which raises
  `info_req` for a clock with its number. `status_menumask` bit 0, set
  once a Load ROM has come, greys the OSD's savestate entries until
  then; bits 15:1 are `OSD_MASK`, which the firmware writes and a reset
  of the soft CPU keeps.
- **The debug console's block**, window 6: `DCON_MAX` bytes from
  `DCON_BASE`, at their offset in the window, a byte, a half or a word
  at a time, through `mister_ddr`. A read word is given only to an access
  of the address it was read for, so one a reset of the soft CPU left
  behind is never taken for the next.
- **SD slot 0.** Each rise of `img_mounted` counts a mount and takes in
  `img_readonly` and `img_size`, which is the `.sav`'s size the firmware
  reads, and writes as the file grows; it holds across the OSD's reset.
  A write of `SD_CTL` raises `sd_rd` or `sd_wr` with `sd_lba` and
  `sd_blk_cnt` until hps_io's `sd_ack` rises, and the request is done
  when it falls. One that Main has not taken when the soft CPU is reset
  or a new mount comes is taken back and marked dropped, so Main never
  serves a request meant for another run or another `.sav`. The buffer
  is 16 KiB in two halves of 4096 16-bit words, hps_io's word 2n the low
  half of the soft CPU's word n, as the ARM's little-endian buffer holds
  the file's bytes; it is hps_io's while `sd_ack` is high and the soft
  CPU's otherwise.
- **Input.** hps_io's `ps2_key`, `ps2_mouse` and `ps2_mouse_ext`, and
  `joystick_0` to `_3` with their left and right sticks and triggers,
  each taken into a register of clk_sys. A key is an event, `ps2_key`'s
  toggle, so the keys wait in a queue, 16 deep, which a read of
  `PS2_KEY` takes from; one that finds it full is lost. The mouse's
  movements are running sums that wrap, so however slowly the firmware
  reads them it loses none; its buttons, and the joysticks, are what
  hps_io holds now, so a click shorter than the firmware's loop is not
  seen.
- **The UART.** 115200 baud 8N1 with no flow control, a bit kept to
  437.5 clocks by a phase accumulator so a byte is 4375, the console's
  pace. One byte queues behind the one on the line, and 32 received
  bytes wait, the depth of the Pico's UART.

## The top

`tree/RP6502.sv` is `emu`, in Template.sv's shape: `hps_io` (WIDE=1,
F12KEYMOD), the PLL, `mister_core` and the board's pins.

- **The OSD.** `CONF_STR` is `RP6502;`, then `SS_CONF`
  (`SS30200000:80000`), then the root page's three text lines and a
  blank: `-,Picocomputer 6502;`, the version and
  `-,picocomputer.github.io;`, then `-;`. A `-,<text>;` entry is a line
  Main draws after a space and never selects. The name and the address
  are `gen/version.py`'s `TITLE_CONF` and `DOCS_CONF`. The version is
  `VERSION_CONF`, in `mister_stamp_pkg.sv`, which `gen/stamp.py` writes
  from what CMake gives it, since a generator takes nothing from CMake:
  `version.cmake`'s stamp, the version the welcome screen shows, for a
  release (`Version X.Y`), a CI build (`CI <id>`) and a build given a
  commit (`GIT <hash>`), and `Development build` for any other, whose
  stamp is only the time of its configure, a new one at each, so the
  line would bring a fit with every configure; the welcome screen gives
  its firmware's time and the V line its fit's date. The file is written
  only when it changes, and the export carries it in `rtl/`, so the
  branch `mister` holds the release's version line and a rebuild with
  Quartus alone shows it. `version.py` fails the build for a text past
  the 27 columns Main shows after its space, an empty one, or one with a
  comma, semicolon, quote, backslash or a character outside printable
  ASCII, and for generated entries, with a version of the full width,
  past Main's 10239 bytes for the whole string. The welcome screen's
  `https://picocomputer.github.io/` is 31 columns, so the OSD drops its
  scheme and slash. Then `FS1,RP*,Load ROM,` with `SLOT_CONF`
  (`38000000`), the Savestate Slot (`O[2:1]`, 1 to 4), Save state and
  Load state (`d0R[3]` and `d0R[4]`, greyed by `status_menumask` bit 0
  until a Load ROM), `P1,Settings;`, a page (Main's `P1` prefix) that
  holds the Keyboard (`P1O[7:5]`, the Pocket's list) and the time zone,
  `gen/version.py`'s `TZ_CONF`, made from `core/def/tz.def` at build
  time: a Region (`P1O[10:8]`): Etc/UTC, then the name before the first
  slash of each zone, in the order each first comes, Africa, America,
  Asia, Australia, Europe and Pacific; and a City for each region but
  Etc/UTC, its zones by what follows that slash (`h<n>P1O[15:11]`, all
  sharing status bits 15:11). Main shows an entry with an `h<n>` prefix
  only while `status_menumask` bit n is set, and reads the mask again
  while the OSD is open, redrawing it when it changes (`menu.cpp`,
  `UIO_GET_OSDMASK`); the firmware sets bit n while the Region is n, so
  the page shows the City of the Region picked, at once. Each list has
  its default first, so a status of 0 is US and Etc/UTC, which Main
  keeps with the core's settings. A hidden City is skipped whole by
  Main: it neither shows nor changes its bits. A change of Region keeps
  the bits, so the new region's City is the same place in its own list,
  or, past its end, shows as its first, which the firmware uses too, and
  steps to the first with + or to the last with -. Main shows an O
  entry's value whole on the OSD's 28-column line and cuts the label to
  fit, and `version.py` fails the build for a name past 26 columns, a
  region of more cities than `O[15:11]`'s 32, more regions than
  `O[10:8]`'s 8 or `status_menumask`'s 15 bits, a region whose zones are
  not together in `tz.def`, an entry past Main's 2047 bytes, or entries
  past its 10239 for the whole string. Then a blank, Reset (status bit
  0), and three entries Main draws nowhere on the page:
  `J,A,B,X,Y,L,R,Select,Start,L2,R2,L3,R3;`, the popups `I,Save state
  refused,Savestate slot empty,Load state refused;` and the build date.
  With blanks after the text lines, Load ROM and the savestates, and
  before Reset, the root page is 13 rows. `menu.cpp` sets
  `OsdSetSize(16)` as the menu opens and puts Exit in the last row, so
  the page holds two more entries before it scrolls. `mister_osd`
  draws the page as Main does and holds it to that. The savestate keys
  are the firmware's, not Main's (`sw/hps.c`): Win+F1 to F4, either Win
  key, loads slot 1 to 4 and Win+Alt+F1 to F4 saves to it, each naming
  its slot whatever the Savestate Slot says, which it leaves alone. The
  F key is taken, down and up, so the program never sees it; F1 to F4
  and Alt+F1 to F4 without Win are always the program's, as the stock
  cores' savestate keys are not. It has no UART field, so the OSD has no
  UART mode and Main leaves the line to MiSTer's Linux (The UART,
  below). Main raises status bit 0 while it loads `boot.rom`. Load ROM
  lists every `.rp*` file and sends the one chosen at index 1. J names
  the joysticks' buttons from bit 4, the RIA's gamepad less C, Z and
  Home, by the names Main's default mapping knows (`joymapping.cpp`,
  `map_joystick`), so a known controller maps itself. It is J, not the
  J1 console cores have, which would give the keyboard to joystick 0
  (`user_io.cpp`, `joy_force`).
- **The save.** The S of `FS1` has Main mount the ROM's save,
  `saves/RP6502/<file>.sav` (the file's last extension replaced), on
  hps_io's SD slot 0 inside each Load ROM, after the last word and
  before the download ends (user_io.cpp, `user_io_file_tx` and
  `user_io_file_mount`), so hps_io has `VDNUM` 1, with 512-byte blocks.
  Main makes the folder. How Main serves the slot, read from Main_MiSTer
  master's user_io.cpp and file_io.cpp, 2026-11-29, which `sw/sav.c`
  keeps to and `tests/host/mister/tb_mainsav.h` models:
  - The mount is pre-made, so the file may grow. An existing file opens
    read-write, synchronous, and `img_size` is its exact size in bytes,
    any value; one Main can only read is `img_readonly`. With no file,
    `img_size` is 0 and the slot is writable, and the first write of
    block 0 makes the file, holding exactly that request's bytes. A
    create that fails makes nothing, and a write of any other block is
    dropped until one of block 0 makes it.
  - A write lands only if its block is at or below floor(size / 512) of
    the file as it is. Past that it is dropped silently: the core still
    gets its ack. One that starts there and runs past the end grows the
    file by all of it. A write error, a full card's, is only printed, and
    the size follows what landed.
  - A request is at most 16 KiB, 32 blocks, `sd_blk_cnt` plus one.
  - A read past the end of the file is zeros, or 0xFF while the file is
    still to be made. A read fills a 16 KiB buffer from its block, and
    later reads within it are served from there; the tail of a fill past
    the end of the file holds stale bytes from an earlier read. Every
    write forgets the buffer.
  - Nothing over the slot truncates or removes the file.
- **Savestates.** `SS_CONF` gives Main four slots of 512 KB in the
  DDR3, back to back from `SS_BASE`. How Main treats them, read from
  Main_MiSTer master's user_io.cpp (`parse_config`, `process_ss`),
  2026-11-29, which `sw/ss.c` keeps to and
  `tests/host/mister/tb_mainss.h` models:
  - Main takes part only from a Load ROM, the `S` of `FS1` that also
    mounts the save. Before the file's data it zeroes every slot, fills
    each from `savestates/RP6502/<file>_<n>.ss` (the file's last
    extension cut, n 1 to 4; slot 1 from `<file>.ss` when there is no
    `_1`), and sets each one's word 0 to all ones, which is also what it
    takes as last seen. What a slot held before is gone. boot.rom arms
    nothing, so the OSD's entries are greyed until a Load ROM.
  - About once a second it reads each slot's word 0, a counter, and word
    1, a size in 32-bit words. A counter that differs from what it last
    saw is seen, and when the size is not 0 and the 8-byte header and
    that many words fit the slot, it writes the file with them, hides
    the OSD and says "Saving the state". It tells the core nothing.
  - It has no part in a save or a load, and no keys for them: those are
    the core's.
  - Two ROMs whose names differ only in their last extension share their
    files, as they share their `.sav`. A name with no dot at all, which
    an MGL could give, crashes Main as it names the files; the OSD's
    Load ROM, `RP*`, always has one.
- **boot.rom** is `games/RP6502/boot.rom` on the SD card. Main sends
  `boot0.rom` to `boot3.rom` from the same folder first, when there are
  any, `boot0.rom` at the same index 0. `boot.rom` comes after them, and
  each download at index 0 replaces the last, so `boot.rom` is what runs
  (user_io.cpp; Main skips it only after an `FC0` option's file, which
  this core has none of).
- **The DDR3.** `DDRAM_CLK` is clk_sys, and `mister_core` has sys_top's
  RESET as it comes and synchronizes it once, for the machine's reset
  and for the port's hold (The DDR3, above). An SDRAM board, when there
  is one, is left alone: none of its pins is driven.
- **The UART** is `UART_TXD` and `UART_RXD`. RTS and DTR, active low,
  are held at 0, ready, and CTS is not read, so the core takes whatever
  the HPS sends. `CONF_STR` has no UART field, so the OSD offers no UART
  mode. The UART is meant for the network and MIDI; until then the
  console's wire is on it, as on the Pico's serial line. The bench reads
  the console through the debug console (below). The plan, all on stock
  Main:
  - **PPP** for the network. Main runs `pppd` on its end and the machine
    gets `<lan>.254`, over wired or Wi-Fi alike; the firmware runs lwIP
    over PPP, with the RIA-W's net code on top. ao486's
    `UART115200:4000000(Turbo 115200)` shows a core may list 4 Mbaud,
    about 400 KB/s, which needs RTS/CTS here.
  - **MIDI** to MidiLink (FluidSynth, MUNT, USB MIDI or an mt32-pi).
  - The user picks the mode in the OSD, None, PPP, Console, MIDI or
    Modem, one at a time, so the network and MIDI are not on at once.
    PPP and Console share one baud, MIDI and Modem have one each, from
    the speeds `CONF_STR` lists. Main sends the core the mode and baud
    at every change (`UIO_SET_UART`), and the firmware follows, setting
    its end of the line to that baud: the network with PPP, MIDI with
    MIDI.
  - **None** means nothing on Main's end: Linux leaves `/dev/ttyS1`
    alone. The OSD shows no Baud for it, and the baud Main sends with it
    is the PPP and Console one, so the firmware ignores it and puts the
    console's wire on the line at a fixed 115200 8N1. Anyone who wants
    the console from Linux opens `/dev/ttyS1` at that speed.
- **`RP6502.sdc`** has no constraints of its own: `sys/sys_top.sdc`
  derives every clock, the PLL's among them, `rtl/wiring.sdc` holds
  the machine's multicycles, and `rtl/sync.sdc` cuts the path into the
  first flop of each synchronizer.
- The LED shows the download.

## The debug console

A firmware built with `RP6502_CONSOLE_DEBUG` (`src/core/dcon.cmake`,
`-DRP6502_CONSOLE_DEBUG=ON` on the configure line; a release has none)
puts the console in a block of the DDR3 as well, `src/core/com/dcon.h`'s,
at window 6, where MiSTer's Linux reaches it through `/dev/mem`. The
bitstream is the same either way. On the computer,
`src/core/dcon.py -d mister:HOST` is the tool: it runs
`src/core/dcon_remote.py` on the MiSTer over ssh, which needs only the
MiSTer's own Python and nothing on its card, and which plays the tool's
part of the block there and streams it as the Pocket's link does.
`SSHPASS` set has `sshpass -e` give ssh the password, as the bench's
root login needs.

```
SSHPASS=1 python3 src/core/dcon.py -d mister:192.168.1.80 term
SSHPASS=1 python3 src/core/dcon.py -d mister:192.168.1.80 --paced \
    --core /media/fat/_RP6502dev/RP6502.rbf run --reset --expect ']'
```

Unpaced, the default, the tool only watches, and the firmware drops and
counts what the ring has no room for. Paced, the console waits for the
tool, so a capture has no gaps, and a tool that stops reading for a
second is let go. The DDR3 keeps the block through the OSD's reset and a
reload of the core, so a reset that loads the core again, the `--core`
`.rbf` or `.mgl` through `/dev/MiSTer_cmd` (or the one in
`/tmp/STARTPATH`, which Main writes with `log_file_entry=1`), captures
the start from its first byte. `tests/hil/mister` tests it on a MiSTer.

## The PLL

`tree/rtl/pll.v` is the wizard's: a 50 MHz reference and three outputs,
clk_sys at 50.4 MHz, clk_a2 at 100.8 MHz shifted 8990 ps and clk_ph at
50.4 MHz shifted 12400 ps. The VCO runs at 403.2 MHz, so a phase step is
310 ps, and the shifts are 29 and 40 steps. To change it, edit the
`Retrieval info` lines of `pll.v` in a scratch copy, run
`qmegawiz -silent pll.v` there with Quartus 17.0.2, and copy back only
`pll.v`, `pll.qip` and `pll/pll_0002.v` and `.qip`, the four files
Template keeps. Run headless, the wizard records the device as "Unknown"
and adds a speed grade 2 line to `pll.qip`. Neither reaches the
hardware: the fitter sets the PLL's counters for the qsf's device.

## Tests

In tests/rtl, under the label `host.mister`. The whole-core cases and
`mddr` run against `tests/host/mister/tb_mainss.h`, the bench's model of
the DDR3: its port as sys_top's `DDRAM` has it, with the first word of a
read 14 clocks after the command, the bench's median, or in the cases
named for it at random from its p99 to its worst; Main's side of it, the
savestate slots and the copy of a Load ROM's file; and sysmem's
terminator in front of it, which holds the port while RESET is high.
Every case checks that no command leaves the DDR3's part, none is cut
short by a reset, and none is asked for while the terminator holds the
port but on the one clock the design leaves it, when the terminator
sees RESET first.

- `mvideo`: `mister_bars` into `mister_video`. Every clock against a
  model of the table above, and `hps_io.sv`'s `video_calc` copied into
  the test to measure it as `sys/` does: every canvas, a change of
  canvas, and the same canvas selected again, which may change only
  the colour.
- `mddr`, `mddr4` and `mddr16`: `mister_mem` in front of `mister_ddr`,
  as `mister_core` wires them (`tb_mddr.sv`), with the cache's line of 8
  words, as the core has it, and of 4 and 16: a line read or written is
  one burst, write high on every word and held through waitrequest
  between them; a staging write lands with its byte enables, a read
  after it is given its bytes, the look-ahead serves the rest of its
  line, a write elsewhere keeps it and a Load ROM drops it; the boot
  loader writes halfwords and holds `ioctl_wait` until each is taken; a
  posted write goes before the next read; window 6's writes land with
  their byte enables and are posted, its reads wait for the DDR3, and a
  word read for an access gone is not kept; a burst under way finishes
  through the soft CPU's reset, a line write pending at it is dropped,
  nothing issues while RESET holds the port, and a read the terminator
  swallows, seeing RESET a clock first, is dropped and asked for again,
  the next read answered at once; and the soft CPU's block is at
  `MEM_BASE`.
- `mister`: `mister_core` with the real `boot.rom`, sent through a
  model of `sys_top.v`'s handshake and `hps_io.sv`'s download and SD
  slot (`tb_hps.sv`) by an ARM at Main's `fpga_spi` pace. Each Load ROM
  has Main copy the file into the ROM slot and mount the save, and the
  ARM serves the slot's requests from `tb_mainsav.h`, Main's rules of
  The save above.
  - Boot: to the terminal, checked by frame CRC, with the ARM acting 0
    and 20 clocks after what it reads, and with random DDR3 latency; an
    OSD reset and a second download boot clean; an empty, an oversized
    and an index 0x40 file never run; the firmware runs only once the
    DDR3 has taken its last word; and a dirty cache line at the reset
    never overwrites a new `boot.rom`. The UART carries what the
    firmware prints, every edge where 115200 puts it, and what is typed
    reaches the console.
  - Load ROM: a ROM runs with `:MiSTer.rp6502` as argv[0], on the
    terminal and the UART, and again after the OSD's reset; `ROM_SIZE`
    is the file's, odd or even; a ROM loaded while another runs stops it
    before a byte lands and runs in its place; each edge of the download
    drops the look-ahead on the slot; a ROM too large for the slot, and
    one of exactly 128 MB, writes nothing in the DDR3, is refused on the
    console, and the next ROM runs; an empty file is refused by the
    loader; and RESET alone, on every clock of a read's way through the
    port and with the terminator seeing it a clock before the core, with
    it and after, resets the machine and hangs nothing.
  - Input: keys, an E0 key, keys faster than the firmware reads them,
    the mouse's motion, buttons and wheel, and two joysticks' records
    and triggers, a third left unplugged, reach a program's XRAM. The
    OSD's Settings while a ROM runs: the Keyboard picks the layout
    (`the_osd_keyboard_setting_picks_the_layout`); the Region and City
    take Main's local time to UTC by the zone's rules
    (`the_osd_time_zone_sets_the_clock`); `status_menumask` bit n
    follows Region n (`the_osd_shows_the_cities_of_the_region`); and a
    timestamp that is UTC is used over the RTC
    (`a_utc_timestamp_is_used_over_the_rtc`).
  - `SAVE:`: the first write makes the `.sav`, appends grow it to 16 KiB
    boundaries from its end, one padded to 64 MiB is written with no
    growth, a growth a full card dropped, or a marker block it cut
    partway, is caught and the program told, and a read-only `.sav` and
    one that holds no volume refuse the ROM. Main drops no write and reads
    nothing past the end of the file, but for the full card's, and no
    request is over 16 KiB. `the_whole_drive_conforms` runs
    `filetest.rp6502` (tests/filetest) on `SAVE:` and writes what the
    UART said to `filetest.log`, which `filetest.mister-rtl` judges.
  - Savestates, with the OSD's picks as Main's short pulses:
    `sleepfile.rp6502` (tests/host/pocket) is saved to a slot, which
    Main writes to its file, and a load takes it back to the save with
    its file reopened, from the slot and, after a Load ROM has Main fill
    the slot from the file, from there, also with random DDR3 latency;
    another ROM's state is refused by its rows, and the machine stays
    stopped until the OSD's reset; the four slots are each their own; a
    save while `sleepheld.rp6502` keeps a file open for writing is
    refused and leaves the slot as it was; and the savestate keys load
    and save the slot they name (`win_f2_loads_slot_2`,
    `win_alt_f3_saves_to_slot_3`), while F1 and Alt+F1 without Win reach
    the program (`plain_f1_reaches_the_program`).
  - The debug console, with `sw_bin_mister_dcon`, the same firmware
    built with it, and the test as the tool on its block in the DDR3:
    the block is made at the start, and a tool polling from power on
    reads the title screen byte for byte as the UART says it, and what
    it types the firmware takes; unpaced, the console never waits for
    the tool; paced, it keeps the tool's pace and loses nothing; a paced
    tool that stops is let go after a second; a savestate round trips
    while a paced tool reads; and a paced tool captures the start from
    its first byte across the OSD's reset and a reload of the core.
- `hps`: `sw/hps.c` fed the window's values into the real HID drivers:
  keys in the bitmap and what they type through a layout, F12 and the E0
  keys' sequences, Pause, key repeat, the mouse's motion, buttons and
  wheel, and the joysticks' records.
- `ps2` (under `cpu.hid`): every key Main sends is its usage, and
  nothing else is a key.
- `mister_map`: the DDR3's map in `gen/version.py` against every place
  that depends on it: `mmio.h`, `CONF_STR` in `RP6502.sv`, `mister_mem`
  and the firmware (`gen/mister_map_gate.py`).
- `mister_osd`: the OSD's root page, `CONF_STR` drawn as `menu.cpp`
  draws it, opens with the machine's name, the version, the docs'
  address and a blank, fits the 15 rows above Exit, and every text line
  fits its row (`gen/osd_gate.py`).
- `sdc_filters_mister`: `RP6502.sdc`, `wiring.sdc` and `sync.sdc` name
  only what the MiSTer RTL has.
- `sys_sdc_names`: none of `sys_top.sdc`'s bare name patterns can match
  this core's registers (`gen/sys_sdc_gate.py`).
- `mister_tree`: `tree/` is still what 17.0.2 and a fresh `sys/` build,
  and `sys.pin` is whole (`gen/tree_gate.py`).
- `sst_inventory_mister`: every static and global of the firmware is in
  its unit's savestate table, and every table that saves state is in
  `drivers.h`, as on the Pocket, so a savestate leaves nothing out.
