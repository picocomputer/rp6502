# What FPGA hosts share

The machine itself is in `src/core`: `src/core/sys/wiring.sv` joins its
parts, and `src/core/rtl.cmake` lists its sources and its SDC. An FPGA
host such as `src/host/pocket` puts a board around it. This folder holds
what every FPGA host needs and no board decides:

- `gen/`: the Quartus gates, and `version.py`, the machine's half of the
  register layout version and the soft CPU's memory, which it writes
  for `sw/mmio.h` (`fpga_mem.h`), `sw/link.ld` (`fpga_mem.ld`) and the
  cache (`mem_pkg.sv`). The gates fail the build on an SDC filter that matches
  no RTL, before a fit, and on a timing, resource, design-rule or
  dropped-constraint problem in a fit's reports, on a net longer than its
  `set_net_delay`, on a synchronizer of `src/core/sys/sync.sv`'s that the
  timing analyzer did not find as a chain, on an assignment that reaches
  nothing, and on a source file read from outside a project that must
  build from its own folder. Every FPGA host is fit with Quartus 17.0.2
  Lite, locally and in CI.
- `quartus/sta_names.tcl`: writes the names report, between synthesis
  and the fit: how many registers each collection in the SDC files the
  host names matches in the synthesis netlist, and how many nodes each
  instance assignment's target does. The fitted netlist would not do,
  since physical synthesis copies and retimes registers as each placement
  asks, and 17.0.2 gives no other once the fitter has run.
- `quartus/sta_paths.tcl`: writes, beside the fit's reports, the worst
  paths of every corner, the net delays `set_net_delay` bounds, the
  synchronizer chains the timing analyzer found, and the first flops of
  `sync.sv`'s chains.
- `quartus.cmake`: two functions. `rp6502_quartus_tools()` finds one
  Quartus's tools, from a folder a host hints at or the PATH, and can
  insist on a version. `rp6502_quartus_gates()` compiles a host's project
  with the commands it gives, its synthesis and then the rest, and runs
  every gate on the reports. Its comment lists them; a host gives the
  device's limits and its baselines: the design-rule findings it accepts,
  the size of each SDC collection, and the assignments it cannot avoid
  leaving unapplied.
- `sw/`: the soft CPU's firmware, all but the host's own units. `mmio.h`
  is the machine's map as the soft CPU sees it, and `link.ld` places the
  image.
- `sw.cmake`: `rp6502_fpga_sw()`, which builds the firmware from `sw/`,
  core and the units a host names.

A part moves here when it talks only to the machine, to the soft CPU or
to a seam every FPGA host provides, or when it is a generic Quartus or
build tool. A part that talks to a board resource moves when a second
host needs it. The memory path is such a part: each host puts the soft
CPU's memory and its staging store in its own memory, the Pocket in its
SDRAM through `src/host/pocket/core/pocket_stage.sv` and
`pocket_sdram.sv`, the MiSTer in its DDR3 through
`src/host/mister/core/mister_mem.sv`.

## The host seam

A host's `sw.cmake` calls `rp6502_fpga_sw()` with its name as `HOST`,
its folder as `DIR`, its own units as `SOURCES`, its own macros as `DEFS`
and its generated headers as `DEPENDS`. The debug console is the usual
case of a host's own units and macros: `rp6502_console_debug_parts()` in
`src/core/dcon.cmake` gives its macros, which each host passes as `DEFS`,
with its own transport among its `SOURCES`, `sw/link.c` and
`core/com/dcon_link.c` on the Pocket and `sw/ddrcon.c` on the MiSTer.
`SAVE:` is every FPGA host's only drive, so `rp6502_fpga_sw()` itself
adds osal/fat's `SAVE:` units and FatFs settings,
`RP6502_OSAL_FAT_SAVE_SOURCES` and `RP6502_OSAL_FAT_SAVE_DEFINITIONS`
from `src/osal/fat/fat.cmake`, which the emulators share; the host
gives the volume's backing, the `sav_back_` calls of `osal/fat/sav.h`,
in its own `sw/sav.c`. Each host's firmware is built into
`assets/<host>/` as `sw.elf` and `sw.bin`, by the target
`sw_bin_<host>`, and its path is `SW_BIN_<HOST>`. The link takes the
start loop, `sw/fpga_main.c`, then the host's units, then osal/fat's,
then `sw/proc.c` and the rest of the shared ones: the order steers LTO's
inlining, and this one makes the smaller image. `DIR` is the first
`-I`, so three headers are found there by bare name:

- `machine.h`, which gives `HID_MAX_SLOTS` and includes
  `sw/fpga_machine.h`, the soft CPU's settings every FPGA host shares;
- `drivers.h`, as on every host;
- `fpga_host.h`, what the shared firmware asks of the host.

`crt0.S` takes one thing from `fpga_host.h`: `FPGA_REG_VERSION`, the
register layout version it carries. For C the header gives `static
inline` functions, so the seam costs nothing:

| function | gives |
| --- | --- |
| `bool fpga_rtc_valid(void)` | whether the host has given a time |
| `uint32_t fpga_rtc_epoch(void)` | that time: local, in seconds since 1970 |
| `bool fpga_rtc_utc(uint32_t *utc)` | that time in UTC, when the host has it too; false otherwise |
| `uint32_t fpga_tz_setting(void)` | the zone's setting, a number that changes when it does |
| `void fpga_tz(uint32_t setting, char tz[CFG_TZ_MAX])` | the zone of a setting, a POSIX TZ string |
| `const char *fpga_kb_layout(void)` | the keyboard's layout by its name in `def/keyboard.def`, from a string that never moves; NULL for none yet |
| `bool fpga_waking(void)` | a savestate's load is on its way or under way, so nothing else may start the machine |
| `bool fpga_wake_task(void)` | answers the host's save and load requests, after `sys_commit`; true when a load is ready |
| `void fpga_wake_load(void)` | makes or refuses the load `fpga_wake_task` found ready |
| `int fpga_rom_adopt(api_errno *err)` | the staged ROM, open for `rom_load_fd` even when empty, or -1: ENOENT for none, ENOMEM for one past `ROM_MAX` |
| `bool fpga_argv0(char *out, size_t cap)` | argv[0] for a start of the staged ROM; false for none |

`sw/time.c` makes the wall time from the first five, converting the
local time to UTC by the zone with core's `tim_tz_utc` when the host has
no UTC, and `sw/cfg.c` follows the zone and the layout as the host's
settings change. The zone gives the local time its rules and names, as
SET TZ does on the Pico: the MiSTer's OSD picks one of
`core/def/tz.def`'s zones, and the Pocket's menu gives an offset alone,
a side, hours and minutes, which `cfg_utc_offset` and `cfg_offset_tz`
in `sw/cfg.h` make a TZ string of.
`sw/fpga_main.c` starts the staged ROM when the host has landed one,
loading it with core's `core/rom/rom.c`, whose records `sw/rom.c` lands,
and runs the wakes, whose steps around `core/sys/sst.c`, the hold, the
save and the end of a load, are `sw/state.h`'s, and the blob's journey
the host's own. A start that is refused says why in one `?` line on
the console, as on every machine. `sw/proc.c` names the ROM it starts.
An FPGA host plays the one ROM its host staged, so there is no exec
(`sw/fpga_machine.h` sets `RP6502_HAS_EXEC` 0) and nothing for a
launcher to come back to. The ROM slot, the image at the host's
`ROM_IMG` in the staging store, is read as a file through `sw/stage.h`,
which owns its descriptor, `STAGE_DESC_ROM`, and the rule for a length
past `ROM_MAX`; the host says whether a ROM is staged at all and gives
its length, 0 for an empty file, and its filesystem passes that
descriptor's calls on. Each host's only drive is `SAVE:`, the FatFs
volume of `src/osal/fat` in the ROM's `.sav`, whose backing is the
host's own `sw/sav.c`, over its host's file commands on the Pocket and
over hps_io's SD slot on the MiSTer, and its staged ROM is on the null
drive, `core/rom/nodrive.c`. Every FPGA host makes savestates, so
`sw/fpga_machine.h` defines `RP6502_SST`; a host with none would give
`false` for `fpga_waking` and `fpga_wake_task`, and a host with no
staged ROM -1 and `false`. A host that leaves one out fails to compile.
The host's own units implement the rest of what core asks of a host that
`sw/` does not: its files and its input driver's `hid_set_leds`,
`hid_boot_enumerating` and `hid_remapped`. `src/host/pocket` is the
example, and `src/host/mister` the smallest.

## The clocks

`src/core/sys/wiring.sdc` and `sync.sdc` constrain the machine but
create no clock. The host's PLL and SDC do that, and the machine needs
three clocks from one PLL:

- `clk_sys`, 50.4 MHz, period 19.841 ns.
- `clk_a2`, 100.8 MHz, period 9.921 ns, with waveform {8.990 13.951}
  against clk_sys. It clocks XRAM's render port, and its edges fall
  clear of the clk_sys edges the machine's registers change on.
- `clk_ph`, 50.4 MHz, period 19.841 ns, with waveform {12.400 22.321}.
  `xram.sv` samples it as data to tell the two clk_a2 edges apart.

A phase shift is a whole number of eighths of the VCO's period. Both
shifts are whole eighths of 2480 ps, the period of 403.2 MHz, 8 times
clk_sys: 8990 ps is 29 and 12400 ps is 40. So the VCO runs at a whole
multiple of 403.2 MHz. `src/host/pocket/core/pocket_pll.v` is an
example: from the Pocket's 74.25 MHz it runs at 806.4 MHz, where a step
is 155 ps.

## A bitstream runs only the firmware built for it

The register layout version covers the registers and the memory map that
a bitstream and its firmware share. It has three fields, which
`reg_version()` in `gen/version.py` puts together:

| bits | field | written in |
| --- | --- | --- |
| 31-24 | the host's id, the initial of its name | `gen/version.py` here |
| 23-12 | `MACHINE_VERSION`: wiring's decode, soc's 0xF map, the soft CPU's memory and `sw/mmio.h` | `gen/version.py` here |
| 11-0 | the host's own: its host window, its bridge registers and its staging layout | the host's `gen/version.py` |

The host's `gen/version.py` composes the value and makes a package for
the RTL and a header for the firmware. The bitstream shows it at
0x80030000, and the firmware image carries its own in the word after its
reset jump. `ver_check` compares them before the firmware uses any other
register, so that address never moves. When they differ the firmware
stops there and touches nothing more. The 6502 stays in reset and the
screen stays black.

Raise `MACHINE_VERSION` when a machine register the firmware uses moves,
changes meaning or is added, or when the memory map changes. Every host's
version changes with it. Raise a host's own version for the same changes
in what only that host has. A firmware built for one host stops on
another's bitstream on the id alone.
