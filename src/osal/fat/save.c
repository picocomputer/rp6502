/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * See save.h.
 */

#include "osal/fat/save.h"
#include "core/api/dir.h"
#include "core/api/proc.h"
#include "osal/dir.h"
#include "fatfs/diskio.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

/* Volume 0 is SAVE, reached by its name alone. */
static_assert(FF_VOLUMES == 1);
const char *VolumeStr[FF_VOLUMES] = {"SAVE"};

static FATFS save_fs;
/* The argv[0] whose .sav is mounted, or NULL with nothing mounted. */
static char *save_rom;

/* A savestate holds whether SAVE: was mounted. Its .sav is the one of the
 * program the state runs, which the CHAN row has put back by then, and
 * what the .sav holds is not in the state. */
static void save_put(sst_cursor_t *c, unsigned flags)
{
    (void)flags;
    sst_put_bool(c, save_rom != NULL);
}

/* The same .sav stays mounted, so a frontend that loads a state every frame
 * does not remount it each time. The STD and DIR rows that follow close and
 * reopen what is open on it. Under SST_SHARED the state comes from a
 * netplay peer, whose argv[0] names the content as that peer has it, so a
 * machine that has its own .sav mounted keeps it. */
static bool save_get(sst_cursor_t *c, unsigned flags)
{
    bool mounted = sst_get_bool(c);
    if (!sst_ok(c))
        return false;
    if (!mounted)
    {
        save_unmount();
        return true;
    }
    const char *rom = proc_running();
    if (!rom[0])
        return sst_refuse(c, "SAVE: is mounted with no program running");
    if (!save_rom || (!(flags & SST_SHARED) && strcmp(save_rom, rom) != 0))
        save_mount(rom);
    return true;
}

#define SAVE_SST(X)                                                       \
    X(SKIP, VolumeStr, "fixed at build")                                  \
    X(SKIP, save_fs, "mounted again from the running program")            \
    X(FN, save_put, save_get, 1, 1)                                       \
    X(IN_FN, save_rom)
SST_TABLE(save, SAVE_SST)

char *save_name(const char *name)
{
    size_t len = strlen(name);
    if (len > 7 && strcasecmp(name + len - 7, ".rp6502") == 0)
        len -= 7;
    if (!len)
        return NULL;
    char *sav = malloc(len + sizeof ".sav");
    if (sav)
    {
        memcpy(sav, name, len);
        strcpy(sav + len, ".sav");
    }
    return sav;
}

void save_mount(const char *rom)
{
    save_unmount();
    if (!rom || !rom[0] || !sav_back_attach(rom))
        return;
    save_rom = strdup(rom);
    if (!save_rom)
    {
        sav_back_detach();
        return;
    }
    /* Not read until a program uses it. */
    f_mount(&save_fs, "SAVE:", 0);
}

void save_unmount(void)
{
    if (!save_rom)
        return;
    fat_release(&save_fs);
    f_unmount("SAVE:");
    sav_back_detach();
    free(save_rom);
    save_rom = NULL;
}

/* The host's own drive takes names as bytes or as UTF-16, so the only code
 * page to set is FatFs's. */
void oem_fs_code_page(uint16_t cp)
{
    f_setcp(cp);
}

void save_run(void)
{
    save_mount(proc_running());
}

void save_stop(void)
{
    save_unmount();
}

void save_end(void)
{
    dir_boot_drive();
}

DSTATUS disk_status(BYTE pdrv)
{
    return pdrv == 0 && save_rom ? 0 : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE pdrv)
{
    return disk_status(pdrv);
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    return disk_status(pdrv) ? RES_NOTRDY : sav_disk_read(buff, sector, count);
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    return disk_status(pdrv) ? RES_NOTRDY : sav_disk_write(buff, sector, count);
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    return disk_status(pdrv) ? RES_NOTRDY : sav_disk_ioctl(cmd, buff);
}

/* Local time, which is what a FAT stamp holds. A clock outside the years a
 * stamp can hold gives the nearest end. */
DWORD get_fattime(void)
{
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    if (!tm || tm->tm_year < 80)
        return (DWORD)(1 << 21 | 1 << 16); /* 1980-01-01 */
    if (tm->tm_year > 207)
        return (DWORD)(127u << 25 | 12 << 21 | 31 << 16 | 23 << 11 | 59 << 5 | 29);
    return (DWORD)((tm->tm_year - 80) << 25 | (tm->tm_mon + 1) << 21 |
                   tm->tm_mday << 16 | tm->tm_hour << 11 | tm->tm_min << 5 |
                   tm->tm_sec / 2);
}
