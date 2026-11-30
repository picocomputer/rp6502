/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _OSAL_FAT_SAVE_H_
#define _OSAL_FAT_SAVE_H_

/* SAVE:, the FatFs volume in the running program's .sav (osal/fat/sav.h).
 * This is its life and its row, which reach the volume only by its name,
 * SAVE, so they work beside any other FatFs volumes. The machine's diskio
 * sends the SAVE volume to sav.h's device: save_disk.c does that on a
 * machine whose only FatFs volume it is, and the Pico's usb/msc.c for its
 * eleventh volume, after its USB drives.
 *
 * SAVE: is there only while a program runs. A program's launch mounts its
 * .sav (LAUNCH below): a boot by name, the program of an exec once the one
 * that asked has stopped, or a savestate's load. The STOP walk unmounts it,
 * closing whatever the program left open on it first, so its data is
 * written, as a failed savestate load does too, since it leaves no program.
 * A break unmounts it as well, since one in the pass of a start stops a
 * program that never ran, which no STOP walk follows. With no program
 * running, SAVE: is a drive the machine does not have, and every call on it
 * fails with ENODEV, as a drive name no row claims does.
 *
 * The row is a drive of its own, never the current drive by FatFs's
 * reckoning: every path it hands FatFs names SAVE:, so which drive is
 * current is only core's std_cur, and a FatFs volume beside it keeps its
 * own. An exec keeps the current drive, and SAVE:'s folder is / again on the
 * new .sav. */

#include "osal/fat/fat.h"
#include "osal/fat/sav.h"
#include <stdbool.h>
#include <stddef.h>

/* The longest .sav path SAVE: keeps, and argv[0] of the program it is
 * mounted for, with the terminator: PATH_MAX on Linux, the longest of the
 * hosts. A longer one is SAVE_UNREADABLE. */
#define SAVE_FILE_MAX 4096

/* Why a .sav is not mounted. */
typedef enum
{
    SAVE_MOUNTED,
    SAVE_READ_ONLY,  /* it, or the folder it would be made in, refuses writing */
    SAVE_IN_USE,     /* another emulator has it */
    SAVE_INVALID,    /* it holds no volume, an empty file included */
    SAVE_UNREADABLE, /* the host fails to open it, or to name it */
} save_why_t;

/* SAVE: on the .sav of rom, argv[0] of the program: a drive path or a
 * ":name". Whatever was mounted before is unmounted first. A .sav that is
 * there must open to read and write, be no other emulator's, and hold a
 * volume. With no .sav, SAVE: reads as an empty volume and nothing is made
 * until the program first writes to it; where SAVE: is the machine's only
 * drive (std_only_portable), the place the .sav would be made is checked
 * first, without making it, as far as the backing can tell that way
 * (sav_back_creatable). A .sav with nowhere to go, an installed ROM's with
 * no working directory on a Pico with no USB drive, or any on a web page
 * without its db setting (SAV_BACK_NOWHERE), still starts: SAVE: is the
 * empty volume, write-protected, and every write to it fails with EACCES.
 * Anything but SAVE_MOUNTED leaves SAVE: unmounted. */
save_why_t save_mount(const char *rom);
void save_unmount(void);

/* The LAUNCH of the row: save_mount, with a refusal as the console's
 * line. */
const char *save_launch(const char *argv0);

/* The .sav of the ROM file rom_file, a host path in UTF-8, in folder, into
 * buf of size bytes: rom_file's name with a .rp6502 at its end, in any case,
 * made .sav, or with .sav added. This and the .sav beside a ROM file that
 * save_mount finds are the one rule each machine names it by, the
 * host_save_file of host/host.h aside. False for an empty name, or a path
 * that does not fit. */
bool save_file_in(char *buf, size_t size, const char *folder, const char *rom_file);

extern const sst_table_t save_sst;

/* SAVE: alone, and its directory calls. */
bool fat_save_handles(const char *path);
int fat_save_open(const char *path, uint8_t flags, api_errno *err);
std_rw_result fat_save_sync(int desc, api_errno *err);
extern const struct drive_ops fat_save_drive;

/* The SAVE: row, which an STD table and the driver list both name. Its
 * descriptors are fat_std_'s, from the same pool as every FatFs file. */
#define FAT_SAVE_DRIVER DRIVER(            \
    STD(.handles = fat_save_handles,       \
        .open = fat_save_open,             \
        .close = fat_std_close,            \
        .read = fat_std_read,              \
        .write = fat_std_write,            \
        .sync = fat_save_sync,             \
        .lseek = fat_std_lseek,            \
        .file = true,                      \
        .refuses_exec = true)              \
    DRIVE(fat_save_drive)                  \
    STD_SST(.ident = fat_std_ident,        \
            .reopen = fat_std_reopen,      \
            .resumes_writes = false)       \
    LAUNCH(save_launch)                    \
    STOP(save_unmount)                     \
    BREAK(save_unmount)                    \
    RESET(save_unmount)                    \
    SST("SAVE", save))

#endif /* _OSAL_FAT_SAVE_H_ */
