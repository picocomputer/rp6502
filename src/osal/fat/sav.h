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
 * every sector past its end reads as zeros. A .sav that is there when the
 * program starts is opened then, and must hold a volume. Without one, the
 * volume's first disk_initialize, which is FatFs's first use of it, makes
 * the file, and writes into it, LBA 0 first, a template in flash of the
 * sectors that a format leaves nonzero. The device keeps nothing of the
 * volume in RAM.
 *
 * A machine's diskio sends its SAVE volume's calls here, and the machine
 * gives the device its backing, the sav_back_ calls below. sav_disk_attach
 * starts each mount, with the file open or with none, and
 * sav_disk_untouched says whether FatFs has not yet asked for a volume
 * that had no file. */

#include "fatfs/ff.h"
#include "fatfs/diskio.h"
#include <stdbool.h>
#include <stdint.h>

#define SAV_SECTOR_SIZE 512
#define SAV_SECTORS 131072u /* 64 MB */

void sav_disk_attach(bool open);
bool sav_disk_untouched(void);
DSTATUS sav_disk_status(void);
DSTATUS sav_disk_initialize(void);
DRESULT sav_disk_read(BYTE *buff, LBA_t sector, UINT count);
DRESULT sav_disk_write(const BYTE *buff, LBA_t sector, UINT count);
DRESULT sav_disk_ioctl(BYTE cmd, void *buff);

/* What sav_back_open found. */
typedef enum
{
    SAV_BACK_OPEN,       /* the file, open to read and write, and locked */
    SAV_BACK_ABSENT,     /* no file */
    SAV_BACK_READONLY,   /* a file that cannot be written */
    SAV_BACK_HELD,       /* a file that another emulator has */
    SAV_BACK_UNREADABLE, /* a file the host fails to open for another reason */
} sav_back_t;

/* The backing of the volume, which the machine provides. Offsets and
 * lengths are in bytes.
 * - sav_back_open: opens the file that is there, to read and write, and
 *   locks it where the host has locks, so no other emulator has it too.
 * - sav_back_create: makes the file, empty, only when there is none, and
 *   opens and locks it as above. False when it cannot, with no file made.
 * - sav_back_remove: closes and removes the file sav_back_create made.
 * - sav_back_size: the bytes the file holds, and -1 when the host cannot
 *   tell.
 * - sav_back_read: reads within the size.
 * - sav_back_write: writes anywhere, and grows the file to the end of the
 *   write. A gap it leaves past the old end reads as zeros.
 * - sav_back_sync: whatever was written is kept.
 * - sav_back_trim: the sectors from first to last, inclusive, hold nothing
 *   the volume needs. A store of sectors can drop them, since a sector it
 *   does not have reads as zeros here. */
sav_back_t sav_back_open(void);
bool sav_back_create(void);
void sav_back_remove(void);
int32_t sav_back_size(void);
bool sav_back_read(uint32_t off, void *buf, uint32_t len);
bool sav_back_write(uint32_t off, const void *buf, uint32_t len);
bool sav_back_sync(void);
#if FF_USE_TRIM
void sav_back_trim(LBA_t first, LBA_t last);
#endif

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
