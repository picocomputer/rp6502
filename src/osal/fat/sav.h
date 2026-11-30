/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _OSAL_FAT_SAV_H_
#define _OSAL_FAT_SAV_H_

/* The block device of SAVE:, a FatFs volume in a .sav file. The volume is
 * FAT16, declared as 64 MB with 4 KB clusters and two FATs, and has no
 * partition table. The file holds only up to the last sector written, and
 * every sector past its end reads as zeros. The device keeps nothing of the
 * volume in RAM.
 *
 * Until the volume's first write there may be no file. The volume then
 * reads as a template in flash of the sectors that a format leaves
 * nonzero, so a program can list, stat, chdir and getfree an empty drive
 * without making anything. The first write makes the file, writes the
 * template into it, LBA 0 first, and then the write. A first write cut
 * short leaves no file, and the next write tries again.
 *
 * A volume with nowhere to put its file is write-protected: it reads as the
 * template, and FatFs refuses every write to it, FR_WRITE_PROTECTED, before
 * the device sees one.
 *
 * A machine's diskio sends its SAVE volume's calls here, and the machine
 * gives the device its backing, the sav_back_ calls below. sav_disk_attach
 * starts each mount, with the file open, size bytes long, or with none, at
 * path, and sav_disk_detach ends it, closing the file. */

#include "fatfs/ff.h"
#include "fatfs/diskio.h"
#include <stdbool.h>
#include <stdint.h>

#define SAV_SECTOR_SIZE 512
#define SAV_SECTORS 131072u /* 64 MB */

/* path is the backing's name for the .sav, kept until the detach, or NULL
 * when the .sav has nowhere to go, which makes the volume write-protected.
 * open says whether sav_back_open has opened it, size bytes long. */
void sav_disk_attach(const char *path, bool open, uint32_t size);
void sav_disk_detach(void);
DSTATUS sav_disk_status(void);
DSTATUS sav_disk_initialize(void);
DRESULT sav_disk_read(BYTE *buff, LBA_t sector, UINT count);
DRESULT sav_disk_write(const BYTE *buff, LBA_t sector, UINT count);
DRESULT sav_disk_ioctl(BYTE cmd, void *buff);

/* Whether what the syncs so far wrote is kept. A host that keeps it as the
 * sync returns, the desktop's, is always SAV_KEPT, since a sync that failed
 * said so itself. The web stores it in the background, and a sync there only
 * starts the store. */
typedef enum
{
    SAV_KEPT,    /* kept, or nothing to keep */
    SAV_KEEPING, /* still being stored */
    SAV_LOST,    /* a store failed, so what was written is not kept */
} sav_kept_t;

/* SAV_KEPT with no file, otherwise sav_back_kept. */
sav_kept_t sav_disk_kept(void);

/* What sav_back_open found. */
typedef enum
{
    SAV_BACK_OPEN,       /* the file, open to read and write, and locked */
    SAV_BACK_ABSENT,     /* no file */
    SAV_BACK_READONLY,   /* a file that cannot be written */
    SAV_BACK_HELD,       /* a file that another emulator has, or made first */
    SAV_BACK_UNREADABLE, /* a file the host fails to open for another reason */
    SAV_BACK_NOWHERE,    /* no file, and by the host's design nowhere to make one */
} sav_back_t;

/* The backing of the volume, which each host provides: one file at a time,
 * named by path, a host path in UTF-8 (osal/fat/save.h names it). Offsets
 * and lengths are in bytes.
 * - sav_back_open: opens the file that is there, to read and write, and
 *   locks it where the host has locks, so no other emulator has it too,
 *   and sets *size to the bytes it holds. With create, it makes the file,
 *   empty, only when there is none, and opens and locks it the same way;
 *   a file that is there already is SAV_BACK_HELD, since another emulator
 *   made it first. A host that keeps no saves at all, the web page without
 *   its db setting, is SAV_BACK_NOWHERE, and SAVE: is then the empty
 *   volume, write-protected. Anything but SAV_BACK_OPEN leaves no file
 *   open, and no file made.
 * - sav_back_creatable: whether a create would find a place for the file,
 *   checked without making or writing anything: SAV_BACK_ABSENT when it
 *   would, or what stops it. Only a machine whose only drive is SAVE:
 *   asks, at the launch of a program with no .sav.
 * - sav_back_read: reads within the size.
 * - sav_back_write: writes anywhere, and grows the file to the end of the
 *   write. A gap it leaves past the old end reads as zeros.
 * - sav_back_sync: whatever was written is kept, or, where the host keeps
 *   it in the background, is being stored; false once the host knows it is
 *   not kept.
 * - sav_back_kept: whether what the syncs started is kept yet.
 * - sav_back_truncate: the file ends at size, which is below its end. The
 *   sectors past it hold nothing the volume needs.
 * - sav_back_drop: the len bytes at off, whole sectors before the end of
 *   the file, hold nothing the volume needs. A host that keeps the sectors
 *   apart, the web's, deletes them, and they read as zeros; a file keeps
 *   them as they are.
 * - sav_back_close: closes the file.
 * - sav_back_remove: closes and removes the file that a create made. */
sav_back_t sav_back_open(const char *path, bool create, uint32_t *size);
sav_back_t sav_back_creatable(const char *path);
bool sav_back_read(uint32_t off, void *buf, uint32_t len);
bool sav_back_write(uint32_t off, const void *buf, uint32_t len);
bool sav_back_sync(void);
sav_kept_t sav_back_kept(void);
bool sav_back_truncate(uint32_t size);
void sav_back_drop(uint32_t off, uint32_t len);
void sav_back_close(void);
void sav_back_remove(void);

/* One sector of the template: len bytes at the start of sector lba, zeros
 * after them. The generator, sav.py, lists them in the order of their
 * LBA. */
typedef struct
{
    uint16_t lba;
    uint16_t len;
    const uint8_t *data;
} sav_sector_t;

extern const sav_sector_t sav_template[];
extern const uint8_t sav_template_count;

#endif /* _OSAL_FAT_SAV_H_ */
