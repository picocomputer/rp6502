# Hardware tests of the MiSTer's debug console

`hil.py` tests a MiSTer's debug console on a real MiSTer: its block in
the DDR3, window 6 of the core's host window, through
`src/core/dcon.py -d mister:HOST`, which runs `src/core/dcon_remote.py`
on the MiSTer over ssh. The console's own behaviour is the Pico's,
`tests/hil/pico/README.md`; these tests check that the DDR3 and the ssh
stream carry it.

## The rig

- A MiSTer running the core, its `games/RP6502/boot.rom` a firmware built
  with `RP6502_CONSOLE_DEBUG` (`src/host/mister/README.md`, "The debug
  console"), such as a `src/host/mister` tree configured with
  `-DRP6502_CONSOLE_DEBUG=ON`, whose `assets/mister/sw.bin` is stamped
  with its build time like any other. The tests' `assets/mister_dcon`
  firmware is not for the bench: its version is a fixed `0.0`, so a
  simulated screen never changes with the build.
- ssh to the MiSTer as root. With `SSHPASS` set, `sshpass -e` gives ssh
  the password, as the bench's needs.
- `hil-dcon.rp6502` and `hil-dcon.mgl` on the card, which `hil.py
  install RBF` writes there: the ROM in `games/RP6502/`, and the MGL in
  `/media/fat/`, which loads the core `RBF`, named as an MGL names it:
  from `/media/fat`, without its extension, and without its date for a
  dated name, such as `_RP6502dev/RP6502_m9_17`. Then it loads the ROM.

The tests start the program themselves: the console's reset loads
`hil-dcon.mgl`, the core again, which keeps the DDR3, and `hil-dcon`
with it.

```
export SSHPASS=1
python3 tests/hil/mister/hil.py -d mister:192.168.1.80 install _RP6502dev/RP6502_m9_17
python3 tests/hil/mister/hil.py -d mister:192.168.1.80          # link, then dcon
python3 tests/hil/mister/hil.py -d mister:192.168.1.80 dcon
```

It exits 0 when every test passed, 1 when one failed, and 2 when the
MiSTer could not be reached or its firmware has no debug console.

## The tests

**link.** The proxy on the MiSTer answers: a status line with the boot
count and the rings' sizes, pacing asked for and given up again, and 16
typed bytes, which the firmware takes from the input ring as the console
has room, so the status line's credit comes back whole.

**dcon.** `hil-dcon` prints 128 numbered lines of 64 characters and
`done`, 8582 bytes, and each part starts it again with a reset:

| part | passes when |
| --- | --- |
| unpaced, the tool away 5 s from the core's start | at least all but the ring's and the stream's window's worth of the output is dropped and counted: the program never waited for the tool |
| paced, the tool away 0.5 s at a time | the capture holds the whole output, and the firmware's start before it, with nothing dropped and no release |
| paced, the tool away 1.5 s | the tool is let go exactly once, and is paced again after |
| a break part way through | the program ends before `done` |

The file API conformance ROM runs through the same console:
`tests/filetest/run.py mister -d mister:HOST --rbf PATH`.
