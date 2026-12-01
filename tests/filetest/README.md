# filetest: the file API on every machine

`filetest.rp6502` calls every file and directory op of the API on one
drive, prints a line for each check, and cleans up after itself. `run.py`
starts it on a machine, reads what it prints, and judges each line
against `expect.py`. Together they are an integration test of the whole
file path, from the 6502 to the host's filesystem.

- `filetest.py` writes the ROM with the assembler of `tests/lib`, so no
  6502 toolchain is needed. Every build tree has it in `roms/`.
- `expect.py` holds what each machine and drive does differently from
  the reference, a FatFs volume such as `SAVE:`, each with its reason.
- `run.py` is the one runner, with a mode for each way to reach a
  machine.

## What the ROM does

    filetest.rp6502 [<target>]

The target is a directory: `SAVE:`, `FS:/abs/folder`, `C:/folder`,
`MSC0:/`. With one, the ROM runs its checks there and exits with 0 when
none failed, else 1. Without one, it runs them in the working directory,
then on `SAVE:` when the working directory is elsewhere, then prints
`FILETEST AGAIN?` and reads a line: an empty line runs the same again, a
target runs that one, and `q` exits.

On the drive it makes a folder `TEMPTEST` holding `TEMP1.TMP` to
`TEMP3.TMP` and a folder `TEMPDIR` with `TEMP4.TMP` in it: six names, all
deleted at the end, and any left by a run that was stopped are deleted
at the start. A drive without folders, whose MKDIR is ENODEV or ENOSYS,
gets `TEMPTEST1.TMP` to `TEMPTEST3.TMP` beside the target instead; with
no REMOVE there, those stay. A drive label is only written on `SAVE:`,
and put back; on any other drive it is only read.

Every line it prints starts with `FILETEST`:

    FILETEST BEGIN 2 target=SAVE: drive=SAVE: cwd=FS:/home/me
    FILETEST open.creat PASS
    FILETEST open.writers FAIL got=ok want=EBUSY
    FILETEST setlabel.ok SKIP needs getlabel.ok
    FILETEST DONE pass=118 fail=3 skip=1

A token after `got=` or `want=` is `ok`, `ok=<value>` (decimal, or hex
for attribute bits and DOS dates), `ok=<lo>..<hi>`, an errno name, `e<n>`
for an errno with no name, or `mismatch` when the data read back
differs. A check skips when one it needs did not pass.

The lines are also kept in xram from `$8000`, each followed by a NUL,
for a machine whose console a test cannot read; `$FF00` is 0 while it
runs, 1 after the `DONE` of a run with a target, and 2 while it waits at
`AGAIN?`.

## Running it

Run `run.py` through `src/core/build.py`, which gives it the modules it
imports. `--rom` names the ROM, or it is `$RP6502_ROMS/filetest.rp6502`.

    python3 src/core/build.py tests/filetest/run.py emu \
        --emu build/sokol/linux/release/rp6502-emu \
        --rom build/sokol/linux/release/roms/filetest.rp6502

| mode | machine | how |
|---|---|---|
| `emu` | the desktop emulator | headless and unpaced, once on a fresh `SAVE:` and once on the host's drive in a folder that holds what a stopped run would have left, which must be gone after; `--drive` picks one, `--work` the folder for both (default `filetest/` beside the ROM's folder) |
| `pico` | RP6502-PICO | its console (`-c .rp6502`, or `-d` and `-k` as `hil.py` takes them); uploads the ROM to `--dir` (default `MSC0:/`), runs it there and on `SAVE:`, and deletes the ROM and its `.sav` however the runs ended |
| `pocket` | Analogue Pocket | the console of a running `src/core/dcon.py -d pocket --paced serve`; a person starts the ROM from the core (the bench loop of `src/host/pocket/link/README.md`), then `--repeat N` and `--again TARGET` run it again without another load |
| `mister` | MiSTer | its debug console, paced, through `src/core/dcon.py`'s `-d mister:HOST` over ssh (`SSHPASS=PASS` on the bench), with a `boot.rom` built with `RP6502_CONSOLE_DEBUG`; copies the ROM and an `.mgl` for the core `--rbf` to `games/RP6502`, loads them with a reset of the console, so the capture starts with the core, and deletes them and the `.sav` after |
| `judge` | any | a capture that a C or Verilator test wrote |

`--log FILE` keeps what the ROM printed, `-v` prints each known
difference's reason, and `--machine` judges by another machine's table.
The runner exits with 0 when every check passed or was known, 1 when one
failed, and 2 when the machine could not be reached, the ROM never got
to `DONE`, or a run is missing from the capture: `FILETEST` lines
outside any run (a lost `BEGIN`, or a capture that started late), or on
the Pocket and the MiSTer, a load or an empty line at `AGAIN?` that did
not give a run in the working directory and, when that is elsewhere,
one on `SAVE:`. The working directory of the Pocket and of the MiSTer
is `SAVE:/`, so each gives one run there.

ctest runs it in each build tree:

- sokol: `script.filetest_save` and `script.filetest_fs`.
- libretro: `filetest` writes the xram log to `filetest.log` and judges
  it by the `libretro` table.
- rtl: `pfile.the_whole_drive_conforms` writes the Pocket model's console
  to `filetest.log` and judges it by the `pocket-rtl` table, and
  `mister.the_whole_drive_conforms` does the same with the MiSTer model's,
  from its UART, by the `mister-rtl` table.

A test runs the judge itself, `run.py judge` as `FILETEST_JUDGE` in the
generated `filetest_judge.h` has it, so its result is its own.

## Reading the report

Each check gets a line, then a summary for each run:

    open.writers KNOWN got=ok want=EBUSY
    filetest sokol-linux FS: 116 pass, 6 known, 0 fail in 0.1 s

The time is the run's where one process ran it, as `emu`'s do. On a
console, where one load of the ROM holds the runs, the ROM loading with
them, the time is the load's, on a line of its own after the runs:

    filetest mister: the core's load, 2 runs, in 14.2 s

- `PASS`: as the reference.
- `KNOWN`: as `expect.py` says for this machine and drive; a `SKIP
  needs X` is known when X is.
- `FAIL`: anything else, or a check `expect.py` does not know.
- `STALE`: the check passed, but `expect.py` has an entry for it, which
  must go.
- `MISSING`: the ROM never printed the check, as when it stopped.

A `problem:` line says the ROM's counts and its lines disagree (console
bytes were lost), its exit code is wrong, the ROM is older than the
runner, a run is missing, or `emu` found names the ROM did not delete.

## Adding an entry

A FAIL on a FatFs drive is a bug in the tree: fix it there. Add an entry
to `expect.py` only for a difference the machine's filesystem cannot
avoid, with the token the check prints and the reason, under the drive's
kind in `KINDS` or the machine's own `checks`.
