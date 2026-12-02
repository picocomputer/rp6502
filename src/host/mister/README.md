# Porting to MiSTer

Notes for working on the MiSTer core. Users read the branch README,
`release/branch/README.md`, and the manual.

The core is `core/mister_core.sv` with its firmware, `boot.rom`, which
Main loads at core start. It runs on stock Main_MiSTer and a bare
DE10-Nano. The firmware is the shared one in `src/host/fpga/sw` with the
MiSTer's side behind its host seam (`src/host/fpga/README.md`).

| path | holds |
| --- | --- |
| `core/` | `mister_core` and its parts: `mister_mem` and `mister_ddr` (the soft CPU's memory in the DDR3), `mister_video`, `mister_uart` |
| `sw/` | the firmware's MiSTer side: `bridge.h` is the host window's map, `hps.c` Main's input, `sav.c` the `SAVE:` drive, `ss.c` savestates |
| `gen/version.py` | `HOST_VERSION`, the DDR3 map and the OSD's generated entries, for the firmware and the RTL alike; raise `HOST_VERSION` when the host window or `fpga_host.h` changes in a way the firmware sees |
| `gen/*_gate.py` | build-time checks of the OSD, the SDC and the tree |
| `tree/` | the Template-shaped project, `RP6502.sv` (`emu`, with `CONF_STR`), and the PLL |
| `quartus/` | the fit gates' baselines |
| `release/` | the branch's files, the Downloader database writer, the license list |
| `sys.pin` | the git tree id of the `sys/` we build with |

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

## Decisions

- **DDR3, no SDRAM.** The soft CPU's memory, the ROM slot and the
  savestates are all in the DDR3, so the core needs no SDRAM board.
  The Pocket keeps its SDRAM; the firmware's staging store
  (`host/fpga/sw/stage.h`) hides the difference.
- **Win+F12 opens the OSD** (`F12KEYMOD`, as ao486 does), so F12 alone
  is a program's. Main reads the setting only at core start.
- **boot.rom lives in `games/RP6502/`.** Main loads `boot.rom` from the
  core's games folder; a firmware beside the rbf would break `.mgl`
  launches, which find files by the core's name and the `.mgl`'s
  folder.
- **The Template's effort settings stay.** `RP6502.qsf` is Template.qsf
  but for `TIMEQUEST_MULTICORNER_ANALYSIS ON`: `sys/`'s scaler needs
  that effort to close timing, and MiSTer's maintainers rebuild with it.
  The fit's 17 minutes on CI is the floor we accept.
- **`sys/` is never edited and keeps every feature** (HDMI scaler, Y/C,
  adaptive scanlines, ALSA for MidiLink), so users get every video
  option.
- **Video is the canvas as it is.** Each canvas goes out at its own
  width and height with square pixels, `VIDEO_ARX:ARY` its own shape,
  and every frame is the machine's 60 Hz (840000 clk_sys) so
  `vsync_adjust` locks. Selecting the same canvas again changes nothing
  Main measures, since programs do that to clear the scanline table
  between scenes, and an HDMI resync there would blank the screen. A
  320-wide canvas is 15 kHz, so `VGA_SCALER` follows `forced_scandoubler`
  unless `direct_video`.
- **ROMs come from the OSD's Load ROM.** Main sends only the file's
  extension, so argv[0] is always `:MiSTer.rp6502`, and savestates tell
  ROMs apart by their length (the `ASET` row). A file name with no dot,
  which an `.mgl` could give, crashes Main as it names the savestate
  files; Load ROM's `RP*` always has one.
- **Savestate keys are the firmware's**: Win+F1 to F4 load a slot and
  Win+Alt+F1 to F4 save one, so plain F1 to F4 stay the program's.
- **The UART plan.** Today the console's wire is on the UART at a fixed
  115200 8N1 and the OSD has no UART mode; the bench uses the debug
  console instead. Later, one OSD UART option picks None, PPP, Console,
  MIDI or Modem, all on stock Main, which tells the core the mode and
  baud (`UIO_SET_UART`): PPP to Main's `pppd` for the network, with
  lwIP and the RIA-W's net code on top (up to 4 Mbaud, which needs
  RTS/CTS), and MIDI to MidiLink. None leaves `/dev/ttyS1` to Linux and
  keeps the console on it at 115200.
- **Credits live in the branch README**, `release/branch/README.md`,
  written by hand: who made each part of the rbf and `boot.rom`, one
  line each with its SPDX id. MiSTer users read a core's README on its
  branch, so nothing else carries them.
- **Main's behaviour is modelled, not assumed.** How Main serves the
  `.sav` slot and the savestate slots was read from Main_MiSTer master
  on 2026-11-29; `tests/host/mister/tb_mainsav.h` and `tb_mainss.h`
  model it, and `sw/sav.c` and `sw/ss.c` keep to it. Read Main again
  before changing either.

## The DDR3

Everything is in the part from 0x30000000 to 0x40000000 the wiki keeps
for cores. `gen/version.py` owns the map and fails the build for one
that overlaps or leaves that part:

| region | at | bytes | written by |
| --- | --- | --- | --- |
| the soft CPU's block, `MEM_BASE` | 0x30000000 | 2 MB | the core |
| the savestate slots, `SS_BASE` | 0x30200000 | 4 x 512 KB | the core, and Main at a Load ROM |
| the debug console's block, `DCON_BASE` | 0x30400000 | 64 KB | the core and the tool on Linux |
| the ROM slot, `SLOT_BASE` | 0x38000000 | 128 MB | Main, at a Load ROM |

The ROM slot is the top 128 MB, so a file too large for it never
reaches the regions below.

## Building

Configure `cmake --preset release` in this folder; outputs land in
`build/mister/`. `sys/` comes from the branch `mister` of this
repository, or else from a Template_MiSTer clone at the commit in
`sys.pin`:

    cmake --preset release -DRP6502_MISTER_SYS_REPO=<a Template_MiSTer clone>

Without it there are no MiSTer targets. Quartus is 17.0.2 Lite, from
`~/intelFPGA_lite/17.0/quartus/bin` or the PATH, as MiSTer's maintainers
and CI (`raetro/quartus:mister`) use; CMake ignores any other version.

| target | does |
| --- | --- |
| `mister_export` | writes the Template-shaped tree to `build/mister/RP6502_MiSTer/` |
| `mister_elab` | elaborates a copy of the tree, a quick check after an RTL edit |
| `rbf` | the stock flow's steps one by one in `build/mister/bitstream`, with the fit gates every FPGA host passes |
| `package` | `build/mister/RP6502_MiSTer.zip`, of `build/mister/package/`: `_Computer/RP6502_<date>.rbf` and `games/RP6502/boot.rom`; also fills the tree's `releases/` and the branch's files |
| `mister` (all) | all of it |

The core's tests carry the CTest label `host.mister` (`tests/rtl`,
`tests/host/mister`); the hardware tests are `tests/hil/mister`.

The fit gates' baselines are in `quartus/`. `drc_baseline.txt` is
seeded from `bitstream/output_files/RP6502.drc.rpt`, which the target
`bitstream/fit.stamp` leaves without running the gates. The rest
(`sdc_counts`, `sys_ignored`, `sys_corners`, `sys_filters`) are what
the fit is held to; update them only for a change that explains them.

To change the PLL, edit the `Retrieval info` lines of `tree/rtl/pll.v`
in a scratch copy, run `qmegawiz -silent pll.v` there with Quartus
17.0.2, and copy back only `pll.v`, `pll.qip` and `pll/pll_0002.v` and
`.qip`. The "Unknown" device the wizard records headless does not reach
the hardware.

## Releasing

The orphan branch `mister` publishes the core: the exported tree, the
latest release in `releases/`, and the Downloader database that
`release/db.py` writes. CI does it on a release tag (job
`mister-branch`). By hand, after `package`, in a worktree of the branch
(`git worktree add <dir> mister`, once):

    git rm -rq .
    cp -a <repo>/build/mister/RP6502_MiSTer/. .
    git add -A
    git commit
    python -X utf8 -B <repo>/src/core/build.py \
        <repo>/src/host/mister/release/db.py .
    git add -A
    git commit

Two commits, since the database fetches its files from the commit
before it. `releases/` holds one dated rbf and the `boot.rom` it runs
with; older pairs live in the branch's history. `git rev-parse
HEAD:sys` must match `sys.pin`. Push without force.

## The bench

Cores go in `/media/fat/_RP6502dev` on the MiSTer and load through
`/dev/MiSTer_cmd` (`load_core <path>`), or from the tools' `--core`.
The firmware under test is `/media/fat/games/RP6502/boot.rom`. Root
over ssh; `SSHPASS` set has `sshpass -e` give the password.

## The debug console

A firmware configured with `-DRP6502_CONSOLE_DEBUG=ON` (a release has
none) also puts the console in the DDR3's debug block, where Linux
reaches it through `/dev/mem`. The bitstream is the same either way.
Bench firmware comes from such a tree, never from the tests'
`mister_dcon`, whose version is a fixed 0.0. `src/core/dcon.py -d
mister:HOST` runs `src/core/dcon_remote.py` on the MiSTer over ssh:

```
SSHPASS=1 python3 src/core/dcon.py -d mister:192.168.1.80 term
SSHPASS=1 python3 src/core/dcon.py -d mister:192.168.1.80 --paced \
    --core /media/fat/_RP6502dev/RP6502.rbf run --reset --expect ']'
```

Paced, the console waits for the tool, so a capture has no gaps; the
block survives a core reload, so `--reset` with `--core` captures the
start from its first byte. The hardware tests are `tests/hil/mister`.
