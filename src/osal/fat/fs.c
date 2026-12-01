/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "osal/fat/fat.h"
#include "osal/dir.h"
#include "osal/fs.h"
#include "fatfs/ff.h"
#include "machine.h"
#include <assert.h>
#include <stdio.h> /* SEEK_SET/CUR/END */
#include <stdlib.h>
#include <string.h>

/* The eight files a program can be handed, and the ROM file where the
 * machine has one. fat_std_open never counts that high, so a program is
 * never given the ROM's. */
static FIL fat_fil_pool[FAT_FIL_MAX + FAT_ROM_FIL];

#ifdef RP6502_SST
/* The absolute path each descriptor was opened by, or NULL. */
static char *fat_paths[FAT_FIL_MAX];
#define FAT_PATHS_SST(X) X(SKIP, fat_paths, "the STD row carries each through fat_std_ident")
#else
#define FAT_PATHS_SST(X)
#endif

#define OSAL_FAT_FS_SST(X)                                                \
    X(SKIP, fat_fil_pool, "the STD row reopens each by its path")         \
    FAT_PATHS_SST(X)
SST_TABLE(osal_fat_fs, OSAL_FAT_FS_SST)

/* The slot of a descriptor closed or released, which forgets its path. */
static void fat_free_slot(FIL *fp)
{
    fp->obj.fs = NULL;
#ifdef RP6502_SST
    int desc = (int)(fp - fat_fil_pool);
    if (desc < FAT_FIL_MAX)
    {
        free(fat_paths[desc]);
        fat_paths[desc] = NULL;
    }
#endif
}

void fat_release_files(const FATFS *fs)
{
    for (int i = 0; i < FAT_FIL_MAX + FAT_ROM_FIL; i++)
        if (fat_fil_pool[i].obj.fs == fs)
        {
            f_close(&fat_fil_pool[i]);
            fat_free_slot(&fat_fil_pool[i]);
        }
}

/* FatFs takes a lock for each open file and directory. ffconf.h cannot see
 * these limits, so its sum is checked here: the files, the ROM file, the
 * file SAVE: is in, the directories, and the directory that
 * fat_names_dir() opens. */
static_assert(FF_FS_LOCK == FAT_FIL_MAX + FAT_ROM_FIL + FAT_SAV_FIL + DIR_MAX_OPEN + 1);

/* FatFs is the only one that takes the code page: the host's own drives
 * take names as bytes or as UTF-16. */
void oem_fs_code_page(uint16_t cp)
{
    f_setcp(cp);
}

FIL *HOST_IN_FLASH_FUNC fat_fil_spare(void)
{
    for (int i = 0; i < FAT_FIL_MAX; i++)
        if (!fat_fil_pool[i].obj.fs)
            return &fat_fil_pool[i];
    return NULL;
}

static FIL *fat_validate_fil(int desc)
{
    if (desc < 0 || desc >= FAT_FIL_MAX + FAT_ROM_FIL)
        return NULL;
    if (!fat_fil_pool[desc].obj.fs)
        return NULL;
    return &fat_fil_pool[desc];
}

#if FAT_ROM_FIL
int HOST_IN_FLASH_FUNC fat_rom_open(const char *path, api_errno *err)
{
    assert(!fat_fil_pool[FAT_DESC_ROM].obj.fs);
    if (!fat_path_ok(path, err))
        return -1;
    FRESULT fresult = f_open(&fat_fil_pool[FAT_DESC_ROM], path, FA_READ);
    if (fresult != FR_OK)
    {
        *err = fresult_to_api(fresult);
        return -1;
    }
    return FAT_DESC_ROM;
}
#endif

bool fat_std_handles(const char *path)
{
    (void)path;
    return true;
}

int fat_std_open(const char *path, uint8_t flags, api_errno *err)
{
    // The low two bits of the public flags are FA_READ and FA_WRITE, so the
    // access mode passes straight through to f_open.
    static_assert(FA_READ == FS_RD);
    static_assert(FA_WRITE == FS_WR);

    // TRUNC and APPEND are applied after the open rather than folded into the
    // mode, because POSIX open() honors them with or without CREAT.
    uint8_t mode = flags & (FS_RD | FS_WR);
    if (flags & FS_CREAT)
        mode |= (flags & FS_EXCL) ? FA_CREATE_NEW : FA_OPEN_ALWAYS;
    // FA_OPEN_EXISTING is 0, so with no CREAT a missing file fails FR_NO_FILE.

    FIL *fp = NULL;
    for (int i = 0; i < FAT_FIL_MAX; i++)
    {
        if (!fat_fil_pool[i].obj.fs)
        {
            fp = &fat_fil_pool[i];
            break;
        }
    }
    if (!fp)
    {
        *err = API_EMFILE;
        return -1;
    }
    if (!fat_path_ok(path, err))
        return -1;

    // f_open refuses a directory as a missing file when it may not create one,
    // and a root or a bare drive name as an invalid name, where the other
    // machines give EACCES.
    FRESULT fresult = f_open(fp, path, mode);
    if ((fresult == FR_NO_FILE || fresult == FR_INVALID_NAME) &&
        fat_names_dir(path))
        fresult = FR_DENIED;
    if (fresult != FR_OK)
    {
        *err = fresult_to_api(fresult);
        return -1;
    }
    FRESULT post = FR_OK;
    if ((flags & FS_TRUNC) && (mode & FA_WRITE))
        post = f_truncate(fp); // truncates to nothing, the offset being 0 after open
    if (post == FR_OK && (flags & FS_APPEND))
        post = f_lseek(fp, f_size(fp));
    if (post != FR_OK)
    {
        f_close(fp);
        fp->obj.fs = NULL;
        *err = fresult_to_api(post);
        return -1;
    }

    int desc = (int)(fp - fat_fil_pool);
#ifdef RP6502_SST
    /* Made absolute now, because the program may chdir before a save. A
     * path that cannot be kept leaves the ident to fail. */
    fat_paths[desc] = fat_abs_path(path);
#endif
    return desc;
}

std_rw_result fat_std_close(int desc, api_errno *err)
{
    FIL *fp = fat_validate_fil(desc);
    if (!fp)
    {
        *err = API_EBADF;
        return STD_ERROR;
    }
    FRESULT fresult = f_close(fp);
    fat_free_slot(fp);
    if (fresult != FR_OK)
    {
        *err = fresult_to_api(fresult);
        return STD_ERROR;
    }
    return STD_OK;
}

std_rw_result fat_std_read(int desc, char *buf, uint32_t count, uint32_t *bytes_read, api_errno *err)
{
    FIL *fp = fat_validate_fil(desc);
    if (!fp)
    {
        *bytes_read = 0;
        *err = API_EBADF;
        return STD_ERROR;
    }
    UINT br;
    FRESULT fresult = f_read(fp, buf, count, &br);
    *bytes_read = br;
    if (fresult != FR_OK)
    {
        *err = fresult_to_api(fresult);
        return STD_ERROR;
    }
    return STD_OK;
}

std_rw_result fat_std_write(int desc, const char *buf, uint32_t count, uint32_t *bytes_written, api_errno *err)
{
    FIL *fp = fat_validate_fil(desc);
    if (!fp)
    {
        *bytes_written = 0;
        *err = API_EBADF;
        return STD_ERROR;
    }
    UINT bw;
    FRESULT fresult = f_write(fp, buf, count, &bw);
    *bytes_written = bw;
    if (fresult != FR_OK)
    {
        *err = fresult_to_api(fresult);
        return STD_ERROR;
    }
    /* f_write stops when it cannot get a cluster and reports the short count,
     * so on a full volume it writes nothing and still returns FR_OK. Nothing
     * written of something asked for is ENOSPC here. */
    if (count && !bw)
    {
        *err = API_ENOSPC;
        return STD_ERROR;
    }
    return STD_OK;
}

/* f_lseek past the end of a writable file extends it over clusters that
 * still hold old data, and when the volume fills it stops short with no
 * error, so the gap is written with zeros instead. A volume that fills leaves
 * the file and its position as they were. */
static int fat_extend(FIL *fp, FSIZE_t to, int32_t *pos, api_errno *err)
{
    const char zeros[128] = {0};
    FSIZE_t from = f_tell(fp);
    FSIZE_t size = f_size(fp);
    FRESULT fresult = f_lseek(fp, size);
    UINT want = 0, bw = 0;
    while (fresult == FR_OK && bw == want && f_tell(fp) < to)
    {
        FSIZE_t gap = to - f_tell(fp);
        want = gap < sizeof zeros ? (UINT)gap : sizeof zeros;
        fresult = f_write(fp, zeros, want, &bw);
    }
    if (fresult == FR_OK && bw == want)
    {
        *pos = (int32_t)to;
        return 0;
    }
    *err = fresult == FR_OK ? API_ENOSPC : fresult_to_api(fresult);
    if (f_lseek(fp, size) == FR_OK && f_truncate(fp) == FR_OK)
        f_lseek(fp, from);
    return -1;
}

int fat_std_lseek(int desc, int8_t whence, int32_t offset, int32_t *pos, api_errno *err)
{
    FIL *fp = fat_validate_fil(desc);
    if (!fp)
    {
        *err = API_EBADF;
        return -1;
    }
    int64_t absolute_offset = whence == SEEK_SET   ? offset
                              : whence == SEEK_CUR ? (int64_t)f_tell(fp) + offset
                              : whence == SEEK_END ? (int64_t)f_size(fp) + offset
                                                   : -1;
    if (absolute_offset < 0)
    {
        *err = API_EINVAL;
        return -1;
    }
    // *pos comes back as a signed 32-bit value, 0xFFFFFFFF being the error
    // sentinel, so a target past 2GB-1 is refused before the seek rather than
    // moving the file pointer somewhere that cannot be reported.
    if (absolute_offset > 0x7FFFFFFF)
    {
        *err = API_ERANGE;
        return -1;
    }
    if ((FSIZE_t)absolute_offset > f_size(fp) && (fp->flag & FA_WRITE))
        return fat_extend(fp, absolute_offset, pos, err);
    FRESULT fresult = f_lseek(fp, absolute_offset);
    if (fresult != FR_OK)
    {
        *err = fresult_to_api(fresult);
        return -1;
    }
    *pos = (int32_t)f_tell(fp);
    return 0;
}

std_rw_result fat_std_sync(int desc, api_errno *err)
{
    FIL *fp = fat_validate_fil(desc);
    if (!fp)
    {
        *err = API_EBADF;
        return STD_ERROR;
    }
    FRESULT fresult = f_sync(fp);
    if (fresult != FR_OK)
    {
        *err = fresult_to_api(fresult);
        return STD_ERROR;
    }
    return STD_OK;
}

#ifdef RP6502_SST
bool fat_std_ident(int desc, sst_cursor_t *c)
{
    FIL *fp = fat_validate_fil(desc);
    if (!fp || desc >= FAT_FIL_MAX || !fat_paths[desc] || f_tell(fp) > INT32_MAX)
        return false;
    sst_put_str(c, fat_paths[desc], FS_PATH_SLOT);
    sst_put_i32(c, (int32_t)f_tell(fp));
    return sst_ok(c);
}

/* The file is opened as it is now: the savestate does not carry what it
 * holds, and a seek past its end stops there. */
int fat_std_reopen(sst_cursor_t *c, uint8_t mode, api_errno *err)
{
    char path[FS_PATH_SLOT];
    sst_get_str(c, path, FS_PATH_SLOT);
    int32_t pos = sst_get_i32(c);
    if (!sst_ok(c) || pos < 0)
    {
        *err = API_EINVAL;
        return -1;
    }
    int desc = fat_std_open(path, mode, err);
    if (desc < 0)
        return -1;
    /* f_lseek past the end of a writable file would grow it. */
    FIL *fp = &fat_fil_pool[desc];
    FRESULT fresult = f_lseek(fp, (FSIZE_t)pos < f_size(fp) ? (FSIZE_t)pos : f_size(fp));
    if (fresult != FR_OK)
    {
        *err = fresult_to_api(fresult);
        api_errno ignored;
        fat_std_close(desc, &ignored);
        return -1;
    }
    return desc;
}
#endif
