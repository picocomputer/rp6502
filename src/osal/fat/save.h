/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _OSAL_FAT_SAVE_H_
#define _OSAL_FAT_SAVE_H_

/* SAVE:, the FatFs volume in the running program's .sav (osal/fat/sav.h), on
 * a machine whose only FatFs volume it is: the desktop emulators, the web
 * build and the libretro core. It is FatFs volume 0, named SAVE, and save.c
 * is its diskio.
 *
 * SAVE: is there only while a program runs. A program's start mounts its
 * .sav, a boot by name, the program of an exec once the one that asked has
 * stopped, or a savestate's load, and the STOP walk unmounts it, closing
 * whatever the program left open on it first, so its data is written, as a
 * failed savestate load does too, since it leaves no program. A break
 * unmounts it as well, since one in the pass of a start stops a program
 * that never ran, which no STOP walk follows. With no program running,
 * SAVE: is a drive the machine does not have, and every call on it fails
 * with ENODEV, as a drive name no row claims does.
 *
 * At the END of a chain the boot drive is current again (dir_boot_drive), so
 * a program started by name never begins on the SAVE: of another. An exec
 * keeps the current drive, and SAVE:'s folder is / again on the new .sav. */

#include "osal/fat/fat.h"
#include "osal/fat/sav.h"
#include <stdbool.h>

/* SAVE: on the .sav of rom, argv[0] of the program: a drive path or a
 * ":name". Whatever was mounted before is unmounted first. A .sav that is
 * there must open to read and write, be no other emulator's, and hold a
 * volume. NULL once SAVE: is mounted; otherwise SAVE: stays unmounted and
 * the program does not start, and this is the console's line that says
 * why. With no .sav, SAVE: is mounted and nothing is made until the
 * program first uses it. */
const char *save_mount(const char *rom);
void save_unmount(void);

/* Each host gives the backing of sav.h a file. sav_back_attach finds the
 * .sav of rom, as save_mount takes it, without opening or making it, and
 * returns false when it cannot name one. The file is the host_save_file of
 * host/host.h when that is not NULL. Otherwise it is named after the ROM
 * file, by save_name, in the folder of the ROM file: for a drive path, the
 * folder of the path; for a ":name", the folder of the host file installed
 * under it (rom_alias_resolve), whose own name, not the ":name", names the
 * .sav. sav_back_detach closes the file.
 *
 * Two emulators on one .sav would each cache its FAT, so the backing locks
 * the file while it has it open, and a second emulator's program does not
 * start on it. */
bool sav_back_attach(const char *rom);
void sav_back_detach(void);

/* The name of a ROM file's .sav: the name with a .rp6502 at its end, in any
 * case, made .sav, or with .sav added. name has no folder, and the result,
 * a heap copy, is in name's own encoding. NULL for an empty name or no
 * memory. */
char *save_name(const char *name);

void save_stop(void);
void save_end(void);
extern const sst_table_t save_sst;

/* The SAVE: row, which an STD table and the driver list both name. Its
 * descriptors are fat_std_'s, from the same pool as every FatFs file. */
#define FAT_SAVE_DRIVER DRIVER(            \
    STD(.handles = fat_save_handles,       \
        .open = fat_std_open,              \
        .close = fat_std_close,            \
        .read = fat_std_read,              \
        .write = fat_std_write,            \
        .sync = fat_std_sync,              \
        .lseek = fat_std_lseek,            \
        .file = true,                      \
        .refuses_exec = true)              \
    DRIVE(fat_save_drive)                  \
    STD_SST(.ident = fat_std_ident,        \
            .reopen = fat_std_reopen,      \
            .resumes_writes = false)       \
    STOP(save_stop)                        \
    BREAK(save_stop)                       \
    END(save_end)                          \
    RESET(save_stop)                       \
    SST("SAVE", save))

#endif /* _OSAL_FAT_SAVE_H_ */
