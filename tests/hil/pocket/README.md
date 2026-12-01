# Hardware tests of the Pocket's debug link

`hil.py` tests an Analogue Pocket's debug console on a real Pocket: the
proxy the firmware runs on the link port, `src/core/com/dcon_link.h`,
through the nanoloop USB cable and `src/core/dcon.py -d pocket`. The
console's own behaviour is the Pico's, `tests/hil/pico/README.md`; these
tests check that the link carries it.

## The rig

- A Pocket running the core, with a firmware built with
  `RP6502_CONSOLE_DEBUG` as its `boot.bin`
  (`src/host/pocket/README.md`, "The debug link").
- The nanoloop cable in the Pocket's link socket, plugged in once the
  core runs, and on the computer, under WSL through `usbipd attach`.
- `hil-dcon.rp6502` on the card, which `hil.py rom DIR` writes, in
  `Assets/rp6502/common/`, started once from the core.

The tests start the program again themselves: the link's reset starts the
firmware again, which launches the staged ROM as it does at power-on.
Nothing else may hold the cable, so a `dcon.py serve` is stopped first.

```
python3 tests/hil/pocket/hil.py rom CARD/Assets/rp6502/common
python3 tests/hil/pocket/hil.py            # link, then dcon
python3 tests/hil/pocket/hil.py dcon
```

`-d pocket:PATH` names the cable's raw MIDI device when it is not found by
name. It exits 0 when every test passed, 1 when one failed, and 2 when the
cable could not be used.

## The tests

**link.** The proxy answers at all: a status line with the boot count and
the rings' sizes, pacing asked for and given up again, and the APF file
monitor's `ping` on channel 2, beside the console.

**dcon.** `hil-dcon` prints 128 numbered lines of 64 characters and
`done`, 8582 bytes, and each part starts it again with the link's reset:

| part | passes when |
| --- | --- |
| unpaced, the tool away 5 s from before the reset | at least all but a ring's worth of the output is dropped and counted: the program never waited for the tool |
| paced, the tool away 0.5 s at a time | the capture holds the whole output and the firmware's start before it, with nothing dropped and no release |
| paced, the tool away 1.5 s | the tool is let go exactly once, and is paced again after |
| a break part way through | the program ends before `done` |

Typed input, which goes by the status lines' credit, is what the file API
conformance ROM's runs take through a serve: `tests/filetest/run.py
pocket --again TARGET` types each target.
