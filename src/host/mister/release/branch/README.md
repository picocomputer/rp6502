# Picocomputer 6502 port for MiSTer by Rumbledethumps.

Documentation: https://picocomputer.github.io/

## Features:
* 65C02 and 65C22 at up to 8 MHz
* 64 KB RAM and 64 KB XRAM
* VGA output
* PSG, OPL2 and PCM sound
* Savestate support
* Keyboard, mouse and up to four joysticks

## How to install

* Copy RP6502_*.rbf to the _Computer folder on your SD card.
* Create the games/RP6502/ folder on your SD card and copy
  [boot.rom](https://github.com/picocomputer/rp6502/blob/mister/releases/boot.rom)
  there.

### Running software
Put your `.rp6502` ROMs in games/RP6502/. Press **WIN+F12** to open the
menu, and pick a ROM with Load ROM.

### Savestates
Four slots for each ROM, in the menu, or from the keyboard:
* **WIN+F1** to **WIN+F4** loads slot 1 to 4.
* **WIN+ALT+F1** to **WIN+ALT+F4** saves to slot 1 to 4.

### Settings
Set your keyboard layout and time zone on the Settings page of the menu,
then pick Save settings.

### Video
The output is VGA, 640x480 at 60 Hz, 31.5 kHz, with CEA-861 timing.
Programs with a 320-wide picture switch to 240p at 60 Hz, 15.7 kHz. If
your monitor can't show 15 kHz, set `forced_scandoubler=1` in
`MiSTer.ini`.

### Building core
* This branch is the core as Quartus 17.0 builds it. With the Docker image
  of Quartus Lite 17.0 from https://github.com/raetro/sdk-docker-fpga:

        docker run -it --rm -v $(pwd):/build raetro/quartus:mister quartus_sh --flow compile RP6502.qpf

* The sources, firmware and tests are in the main
  [repository](https://github.com/picocomputer/rp6502).

## Credits

```
RP6502              Rumbledethumps    BSD-3-Clause
Hazard3             Luke Wren         Apache-2.0
MiSTer sys          Sorgelig et al.   GPL-3.0-or-later
FatFs               ChaN              LicenseRef-FatFs
picolibc            Keith Packard     BSD-3-Clause
libgcc              GNU Project       GPL-3.0-or-later
                                      WITH GCC-exception-3.1
```

With thanks to nukeykt (YM3812-LLE), Klaus Dormann (6502 functional
tests) and Tom Harte (SingleStepTests).

The license texts are in this branch and at https://spdx.org/licenses/.
