# RP6502 Picocomputer for MiSTer

This branch publishes the MiSTer core of the
[RP6502 Picocomputer](https://picocomputer.github.io/). It holds the
core's Quartus project in the layout of
[Template_MiSTer](https://github.com/MiSTer-devel/Template_MiSTer), its
releases, and a database for the MiSTer Downloader. The core is developed
on this repository's
[main branch](https://github.com/picocomputer/rp6502), in
`src/host/mister/`, which exports everything here; changes go there, not
to this branch.

## Installing

1. Download
   [downloader_rp6502.zip](https://raw.githubusercontent.com/picocomputer/rp6502/mister/downloader_rp6502.zip)
   and copy the `downloader_rp6502.ini` inside it to the root of the
   MiSTer's SD card, next to `downloader.ini`.
2. Run *update* or *update_all*.

The core installs as `_Computer/RP6502_<date>.rbf`, its firmware as
`games/RP6502/boot.rom`, which the MiSTer loads when the core starts,
and its credits as `docs/RP6502/credits.txt`, which the core's *Help*
shows. Each update replaces them with the newest release and removes the
old rbf.

Instead of the drop-in file, the same two lines can go at the end of
`downloader.ini`:

```ini
[rp6502]
db_url = https://raw.githubusercontent.com/picocomputer/rp6502/mister/db.json.zip
```

To install by hand, copy `releases/RP6502_<date>.rbf` to `_Computer/`,
`releases/boot.rom` to `games/RP6502/` and `releases/credits.txt` to
`docs/RP6502/`.

## Contents

| | |
| --- | --- |
| `sys/` | Template_MiSTer's framework, unedited |
| `rtl/` | the machine, its soft CPU and the MiSTer glue |
| `RP6502.qpf`, `.qsf`, `.sdc`, `.sv`, `files.qip` | the Quartus project |
| `clean.bat`, `.gitignore` | Template_MiSTer's, for a build in Quartus |
| `releases/` | the latest release: its dated rbf, the `boot.rom` it runs with and `credits.txt`; older releases are in the branch's history |
| `LICENSE.BSD-3`, `LICENSE.GPL-2.0`, `LICENSE.Apache-2.0` | the licenses, each named by its license |
| `db.json.zip` | the Downloader database |
| `downloader_rp6502.ini`, `.zip` | the drop-in for the database |

The project builds with Quartus 17.0.2 Lite, as other MiSTer cores do.
`boot.rom` is built from the main branch.

## Licenses

Each license is in a file named by it:

- `LICENSE.BSD-3`, the BSD 3-Clause License: the RP6502's own files,
  everything outside `sys/` but Hazard3 and the PLLs.
- `LICENSE.GPL-2.0`, the GNU GPL version 2: `sys/`, Template_MiSTer's
  framework; some of its files say version 2 or any later version.
- `LICENSE.Apache-2.0`, the Apache License 2.0: the `hazard3_*` files in
  `rtl/`, Hazard3, the soft CPU, by Luke Wren.

`rtl/pll.v` and `rtl/pll/` are written by Quartus's PLL wizard.
`releases/credits.txt` names who made each part of the rbf and of
`boot.rom`, with the license of each, the libraries `boot.rom` is built
with among them.

The rbf is built from all of these, and this branch is its complete
source.
