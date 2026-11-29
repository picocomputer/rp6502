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
 * every sector past its end reads as zeros. Until the first write there is
 * no file at all: the volume reads as freshly formatted, from a template in
 * flash of the sectors that a format leaves nonzero. The first write makes
 * the file and writes the template into it, LBA 0 first, and then the
 * write. A file that ends before the template does, as an empty one or one
 * whose first write was cut short, reads as the template too, and the next
 * write writes the template again. The device keeps nothing in RAM.
 *
 * A machine's diskio sends its SAVE volume's calls here, and the machine
 * gives the device its backing, the sav_back_ calls below. */

#include "fatfs/ff.h"
#include "fatfs/diskio.h"
#include <stdbool.h>
#include <stdint.h>

#define SAV_SECTOR_SIZE 512
#define SAV_SECTORS 131072u /* 64 MB */

DRESULT sav_disk_read(BYTE *buff, LBA_t sector, UINT count);
DRESULT sav_disk_write(const BYTE *buff, LBA_t sector, UINT count);
DRESULT sav_disk_ioctl(BYTE cmd, void *buff);

/* The backing of the volume, which the machine provides. Offsets and
 * lengths are in bytes.
 * - sav_back_size: the bytes it holds, 0 when it is empty, and -1 when it
 *   does not exist.
 * - sav_back_create: makes it, empty.
 * - sav_back_read: reads within the size.
 * - sav_back_write: writes anywhere, and grows it to the end of the write.
 *   A gap it leaves past the old end reads as zeros.
 * - sav_back_sync: whatever was written is kept.
 * - sav_back_trim: the sectors from first to last, inclusive, hold nothing
 *   the volume needs. A store of sectors can drop them, since a sector it
 *   does not have reads as zeros here. */
int32_t sav_back_size(void);
bool sav_back_create(void);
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
