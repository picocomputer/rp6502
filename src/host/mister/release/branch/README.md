# RP6502 Picocomputer for MiSTer

This branch publishes the MiSTer core of the
[RP6502 Picocomputer](https://picocomputer.github.io/). It holds the
core's Quartus project in the layout of
[Template_MiSTer](https://github.com/MiSTer-devel/Template_MiSTer), its
releases, and a database for the MiSTer Downloader. The core is developed
on this repository's main branch, in `src/host/mister/`, which exports
everything here; changes go there, not to this branch.

## Installing

1. Download
   [downloader_rp6502.zip](https://raw.githubusercontent.com/picocomputer/rp6502/mister/downloader_rp6502.zip)
   and copy the `downloader_rp6502.ini` inside it to the
   root of the MiSTer's SD card, next to `downloader.ini`.
2. Run *update* or *update_all*.

The core installs as `_Computer/RP6502_<date>.rbf` and its firmware as
`games/RP6502/boot.rom`, which the MiSTer loads when the core starts.
Each update replaces them with the newest release and removes the old
rbf. The core's credits and licenses are pages of its OSD menu.

Instead of the drop-in file, the same two lines can go at the end of
`downloader.ini`:

```ini
[picocomputer/rp6502]
db_url = https://raw.githubusercontent.com/picocomputer/rp6502/mister/db.json.zip
```

To install by hand, copy `releases/RP6502_<date>.rbf` to `_Computer/`
and `releases/boot.rom` to `games/RP6502/`.

## Contents

| | |
| --- | --- |
| `sys/` | Template_MiSTer's framework, unedited |
| `rtl/` | the machine, its soft CPU and the MiSTer glue |
| `RP6502.qpf`, `.qsf`, `.sdc`, `.sv`, `files.qip` | the Quartus project |
| `clean.bat`, `.gitignore` | Template_MiSTer's, for a build in Quartus |
| `releases/` | the latest release: its dated rbf and the `boot.rom` it runs with; older releases are in the branch's history |
| `db.json.zip` | the Downloader database |
| `downloader_rp6502.ini`, `.zip` | the drop-in for the database |
| `LICENSE.*`, `COPYING.picolibc` | the licenses, below |

The project builds with Quartus 17.0.2 Lite, as other MiSTer cores do.
`boot.rom` is built from the main branch.

## Licenses

The rbf and `boot.rom` are made of these, each under the license of
the file named, by its [SPDX](https://spdx.org/licenses/) identifier:

| part | in | license | file |
| --- | --- | --- | --- |
| RP6502, by Rumbledethumps | both | BSD-3-Clause | `LICENSE.BSD-3-Clause` |
| Hazard3 RISC-V CPU, by Luke Wren | rbf | Apache-2.0 | `LICENSE.Apache-2.0` |
| MiSTer framework (`sys/`), by Sorgelig et al. | rbf | GPL-3.0-or-later, as its files are GPL-2.0-or-later or GPL-3.0-or-later | `LICENSE.GPL-3.0-or-later` |
| FatFs, by ChaN | `boot.rom` | LicenseRef-FatFs | `LICENSE.LicenseRef-FatFs` |
| picolibc, by Keith Packard and others | `boot.rom` | BSD-3-Clause, and its parts' as listed | `COPYING.picolibc` |
| libgcc, by the GNU Project | `boot.rom` | GPL-3.0-or-later WITH GCC-exception-3.1 | `LICENSE.GPL-3.0-or-later`, `LICENSE.GCC-exception-3.1` |

FatFs's license is not on the SPDX list, hence its `LicenseRef-`.
The documentation is at <https://picocomputer.github.io/>.
