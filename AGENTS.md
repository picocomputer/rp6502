The manual is ~/picocomputer.github.io/docs/source. At the start of every
session, read its four central pages: sdk.rst, api.rst, ria.rst, and vga.rst.
They are always worth the tokens. Read the other pages as the work needs them.

This is a RP2350 project, not RP2040 as some legacy filenames may suggest.

A machine is everything that comes together to make a Picocomputer.
src/host brings together the core with the needed services.
src/osal connects the core with an operating system.
src/core is the bulk of what makes a Picocomputer.

We do not use the TinyUSB in the Pi Pico SDK.
We have overrides for many of our submodules. See: vendor/*_rp6502

When code is wrong, fix it properly rather than defending against it or
working around it. Prefer improving the architecture over a wrapper or other
hack.

Do not commit or push unless specifically asked to. Do not look for answers
in git history unless asked to.

Hardware on the bench is reached through CMSIS-DAP debug probes, one or two,
each on the SWD port of the RIA or the VGA. Flash only through OpenOCD with
src/host/pico/check.cfg: it reads the program name of the firmware on the chip
(RP6502-VGA, RP6502-RIA, RP6502-RIA-W) and writes nothing unless it matches the
ELF. With two probes, pick one with `adapter serial`. The VGA's own USB port is
a separate serial device: never open it. On the bench, the console is
reached only through OpenOCD on a probe (`-d probe:SERIAL`, src/core/dcon.py).
Some benches also have video and audio capture devices. Under WSL, devices
come through usbipd; if one is missing, check `usbipd.exe list` and attach it.

When a bench test or command fails, stop and find out why. Do not run it
again unchanged, and do not loop on it. After two failures in a row, stop the
whole run and report.
