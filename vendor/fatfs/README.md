# FatFs - Generic FAT Filesystem Module

From: http://elm-chan.org/fsw/ff

This copy is FatFs R0.16 with patches 1 and 2 to ff.c, and with the
ffunicode.c of August 3, 2025, from http://elm-chan.org/fsw/ff/patches.html.

## The upstream distribution

These files are the upstream release this copy is built from, kept as
downloaded, so an upgrade can be made against them even if the site
changes:

| File | From | SHA-256 |
| --- | --- | --- |
| `ff16.zip` | http://elm-chan.org/fsw/ff/arc/ff16.zip | `99f7dc1f7e095356e4a9e3dbe29959090d8b948afe2bbc5441e52fdf4b85449e` |
| `ff16p1.diff` | http://elm-chan.org/fsw/ff/patch/ff16p1.diff | `7996ddc3135f3d534a8153f7d75d587030e5c8551b003c3b7ee823ffb7fc64bf` |
| `ff16p2.diff` | http://elm-chan.org/fsw/ff/patch/ff16p2.diff | `5cd39f1fc299f0f1dec9fa1ce544dc0bc048b2f6eb3b8161476ed20f9cf1e290` |
| `ffunicode.zip` | http://elm-chan.org/fsw/ff/patch/ffunicode.zip | `94ee9c278b100abca9375436757b40abf7782cde0a8ba4c2e7189083b5b9dbc3` |

`source/` in `ff16.zip`, with CRLF line ends turned to LF, then
`ff16p1.diff` and `ff16p2.diff` applied to `ff.c` in that order, and the
`ffunicode.c` from `ffunicode.zip`, gives the base. This copy differs from
that base only by the changes below and by the blank line at the end of
ffsystem.c, diskio.c, and 00readme.txt, which this copy removes. Patch 2 fixes CVE-2026-6682,
CVE-2026-6683, and CVE-2026-6687.

When FatFs has a new release, replace these files with it and update this
table.

## Changes in this copy

Each change in ff.c, ff.h, diskio.h, and ffunicode.c has a comment that
contains "RP6502". After an upgrade of FatFs, apply each change again.

## ffconf.h

ffconf.h holds the configuration of the Picocomputer. It also has these
additions:

- `FF_NO_DBCS` 1, with `FF_CODE_PAGE` 0, removes the DBCS code pages 932,
  936, 949, and 950 from ff.c and ffunicode.c. Their tables are most of the
  size of FatFs.
- ffconf.h declares `f_getldnumber()`.
- `FF_MIN_GPT` calls `drive_min_gpt()`, which ffconf.h declares. The disk
  monitor uses this call to select MBR or GPT when it formats a drive.
  `FF_MIN_GPT` has an effect only when `FF_LBA64` is 1.
- `FF_LBA64` and `FF_FS_EXFAT` take the value of `RP6502_EXFAT`. Every
  build sets `RP6502_EXFAT` to 0.
- `FF_VOLUMES` and `FF_FS_LOCK` take the values of `RP6502_FF_VOLUMES` and
  `RP6502_FF_LOCK`, which each machine sets with `RP6502_EXFAT`. The Pico
  sets 11 volumes, MSC0: to MSC9: and SAVE:, in src/host/pico/fatfs.cmake.
  Every other machine, the desktop emulators, the web build, the libretro
  core, the Pocket and the MiSTer, has one volume, SAVE:, and takes its
  settings from `RP6502_OSAL_FAT_SAVE_DEFINITIONS` in
  src/osal/fat/fat.cmake.
- `FF_USE_MKFS` takes the value of `RP6502_FF_MKFS`, 1 unless the machine
  sets it. f_mkfs calls the Pico monitor's format hooks,
  `drive_mkfs_capture()` and `drive_min_gpt()`, which only the Pico
  defines, so `RP6502_OSAL_FAT_SAVE_DEFINITIONS` sets 0: those machines
  have no format command, and their one volume, SAVE:, is formatted from
  a template (src/osal/fat/sav.h).
- ffconf.h does not define `FF_VOLUME_STRS`, so the volume names come from
  the table `VolumeStr`: src/host/pico/ria/usb/msc.c on the Pico, whose
  eleventh is `"SAVE"`, and src/osal/fat/save_disk.c, `{"SAVE"}`, on
  every machine whose one volume is SAVE:.
- `FF_FS_LOCK` is the sum of the objects that can be open at once.
  src/osal/fat/fs.c checks the sum on every machine.

## diskio.h

- `GET_ALLOC_LOWEST` (9) asks the block device for the allocation policy
  of a volume, at each mount. A device that writes the BYTE at `buff` as 1
  gets lowest-first; one that writes 0, or does not know the command, gets
  round-robin. src/host/pico/ria/usb/msc.c answers 1 for a drive on CBI, a
  floppy, and 0 for a drive on BOT. src/osal/fat/sav.c, the block device of
  SAVE:, answers 1, and cuts its .sav at the clusters freed at its end
  (`CTRL_TRIM`), so the .sav stays as short as its files allow.

## ff.h

- `FRESULT` has two more results, `FR_NO_SPACE` (20) and `FR_NOT_EMPTY`
  (21). Upstream FatFs gives `FR_DENIED` for both conditions, and for a
  refused access too. src/osal/fat/errmap.c maps `FR_NO_SPACE` to ENOSPC
  and `FR_NOT_EMPTY` to EEXIST, as POSIX does, and `FR_DENIED` stays
  EACCES. src/host/pico/ria/mon/mon.c has a message for each.

## ff.c

- `FF_VOLUMES` may be 11, one more than upstream allows, for the Pico's
  SAVE: beside MSC0-MSC9. An eleventh volume is reached only by its name,
  since a digit names only volumes 0 to 9.
- With `FF_USE_LFN` 1, each volume has a working buffer for names of its
  own, `LfnBuf[vol]` (and `DirBuf[vol]` with exFAT), where upstream FatFs
  has one for all. On the Pico, the block device of SAVE: opens, makes or
  removes its `.sav` on a USB drive from inside a FatFs call on SAVE:, which
  may be part way through a name of its own in its buffer
  (src/osal/pico/sav.c).
- With `FF_STR_VOLUME_ID`, `f_getcwd()` puts the volume name before the
  path even when `FF_VOLUMES` is 1. Upstream FatFs leaves the name out when
  there is only one volume, so the path would not name its drive.
- `f_getcwd()` reads a drive name from `buff` and gives the current
  directory of that volume, or of the current volume when `buff` is an
  empty string, so a caller must set `buff[0]` first. Upstream FatFs gives
  only the current volume's, so the folder of another volume could be had
  only by making it current. src/osal/fat/save.c relies on this to keep
  SAVE: off FatFs's current volume.
- A volume that the block device answers `GET_ALLOC_LOWEST` for with 1
  allocates its lowest free cluster first, as DOS and Windows fastfat do.
  Upstream FatFs allocates round-robin: each new chain starts after the
  last cluster allocated, and the hole a deleted file leaves is filled only
  after the allocation wraps around the end of the volume. Bit 6 of
  `fsi_flag`, `FSI_LOWEST`, marks such a volume, and `sync_fs()` masks it.
  On it, `last_clst` means that every cluster from 2 to `last_clst` is in
  use:
  - `mount_volume()` sets `last_clst` to 1, so the first allocation after a
    mount is the lowest free cluster, and the hint in a FAT32 FSInfo
    sector is passed over. exFAT keeps round-robin.
  - `remove_chain()` pulls `last_clst` below each cluster it frees.
  - `create_chain()` still stretches a chain into the cluster after its
    end when that one is free, as fastfat does. That moves `last_clst` up
    only when the chain ended at `last_clst`, since a free cluster can lie
    between. When the next cluster is taken, the search starts after
    `last_clst`, 1 included.
  - `f_open()` with `FA_CREATE_ALWAYS` leaves `last_clst` as
    `remove_chain()` left it, where upstream FatFs sets it below the
    removed chain.
- A full drive gives `FR_NO_SPACE`, not `FR_DENIED`: `dir_next()` when no
  cluster is free to stretch a directory, `dir_alloc()` when no directory
  entry is free, and `f_mkdir()` when no cluster is free for the new
  directory. `f_open()` with a create, `f_mkdir()`, `f_rename()`, and
  `f_setlabel()` get the result from these functions.
- `f_unlink()` of a directory that is not empty gives `FR_NOT_EMPTY`, and
  `f_unlink()` of the current directory gives `FR_LOCKED`, which maps to
  EBUSY. Upstream FatFs gives `FR_DENIED` for both. A read-only entry still
  gives `FR_DENIED`.
- `f_open()` with `FA_OPEN_ALWAYS` refuses a read-only file only when the
  open writes, with `FA_WRITE` or `FA_CREATE_ALWAYS`. Upstream FatFs
  refuses every such open of a read-only file, so open(2) with
  O_RDONLY|O_CREAT of a read-only file failed. A directory is still always
  refused.

- `f_rename()` refuses to move a directory into itself, and returns
  `FR_INVALID_NAME`. rename(2) refuses the same move with EINVAL. Upstream
  FatFs moves the directory. After that move, no path reaches the
  directory or its contents, and their clusters stay allocated. The new
  function `chk_ancestor()` does the check before `f_rename()` tests
  whether the new name exists, so a refused rename changes nothing. On
  FAT12, FAT16, and FAT32, `chk_ancestor()` reads the ".." entries from the
  new parent directory up to the root. exFAT has no ".." entries, so on
  exFAT, `chk_ancestor()` searches the path that `follow_path()` records in
  `fs->xcwds2`. The exFAT check requires `FF_FS_RPATH` 1 or 2.
- On exFAT, `f_rename()` renames a directory in the path of the current
  directory, as on FAT. Upstream FatFs refuses this rename with
  `FR_DENIED`. On exFAT, FatFs keeps the path of the current directory in
  `fs->xcwds`, as a list of the directories from the root. A rename makes
  this list incorrect. After the rename, `f_rename()` builds the list again
  from two parts: the path that `follow_path()` records for the new name,
  and the part of the old list from the renamed directory to the current
  directory. The update reads nothing from the disk. A rename that puts the
  current directory deeper than `FF_PATH_DEPTH` fails with
  `FR_NOT_ENOUGH_CORE` and changes nothing. The new function
  `xcwds2_parent()` finds the new parent directory in the recorded path.
  This change and `chk_ancestor()` use it.
- `f_close()` releases the file and its lock even when the flush in
  `f_sync()` fails, and then returns the error of the flush. Upstream FatFs
  keeps the file open on that error. src/osal/fat/fs.c gives up the file
  object after a close whatever the result, so the lock stayed behind: the
  file gave `FR_LOCKED` until the volume was mounted again, and each such
  close used up one of the `FF_FS_LOCK` locks.
- Before a direct read whose range holds the file's dirty cached sector,
  `f_read()` writes that sector back, as it already does before it reloads
  the cache. Upstream FatFs reads the range and then copies the cached
  sector over it. On the RIA, a read into xram forwards data to the VGA as
  it lands, so a copy made after the read would never reach the VGA.
- `f_read()` reads a run of contiguous clusters with one `disk_read()`.
  Upstream FatFs stops each direct read at the end of the cluster. A
  1.44 MB floppy has one sector per cluster, so every sector was its own
  command, and a floppy drive without read-ahead waits about one turn of
  the disk for each. `fp->clust` ends on the cluster of the last sector
  read.
- `f_getldnumber()` makes the static `get_ldnumber()` available to callers.
  It returns the logical drive number of a path. For a path without a
  drive, it returns the number of the current drive. For a drive that does
  not exist, it returns -1. src/host/pico/ria/sys/path.c and
  src/osal/fat/dir.c use it.
- `f_mkfs()` calls `drive_mkfs_capture()` after it selects the FAT type and
  the cluster size, and before it writes or trims. A nonzero return ends
  `f_mkfs()` with `FR_OK` before any write. The disk monitor uses this call
  to preview a format. In the exFAT branch, the TRIM is after the call, so
  a preview does not trim. src/host/pico/ria/mon/drive.c defines
  `drive_mkfs_capture()`.
- The range check of `FF_MIN_GPT` is a comment, because the preprocessor
  cannot evaluate a function call.
- `FF_NO_DBCS` removes the DBCS range tables, and the DBCS entries of the
  code page table of `f_setcp()`.

## ffunicode.c

- `FF_NO_DBCS` removes the DBCS conversion tables, and the conversion
  functions use only the SBCS tables. A DBCS `FF_CODE_PAGE` with
  `FF_NO_DBCS` stops the compile with an error.
