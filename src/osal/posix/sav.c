/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The backing of SAVE:'s block device (osal/fat/sav.h): the program's .sav,
 * a host file, which is found when the program starts and opened, and
 * locked, at its first read. See osal/fat/save.h for where it is.
 */

#include "osal/fat/save.h"
#include "core/str/oem.h"
#include "core/str/path.h"
#include "core/rom/rom.h"
#include "core/sys/sst.h"
#include "host/host.h"
#include "osal/os.h"
#include "osal/posix/dir.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static char *sav_host; /* the .sav's host path while attached */
static int sav_fd = -1;

#define OSAL_SAV_SST(X)                                                   \
    X(SKIP, sav_host, "found again from the running program")             \
    X(SKIP, sav_fd)
SST_TABLE(osal_sav, OSAL_SAV_SST)

/* The folder of rom's .sav as a host path, allocated, for a ROM file at
 * host, which is NULL for a drive path. */
static char *sav_folder(const char *rom, const char *host)
{
    const char *dir = host_save_dir();
    if (dir)
        return strdup(dir);
    api_errno ignored;
    char *folder = host ? strdup(host) : rom[0] != ':' ? path_to_utf8(rom, &ignored) : NULL;
    char *slash = folder ? strrchr(folder, '/') : NULL;
    if (!slash)
    {
        free(folder);
        return NULL;
    }
    slash[slash == folder] = 0; /* the root keeps its "/" */
    return folder;
}

bool sav_back_attach(const char *rom)
{
    sav_back_detach();
    /* An installed ROM's host path is already UTF-8. */
    const char *host = rom_alias_resolve(rom);
    char *name = save_name(path_basename(host ? host : rom));
    char *dir = name ? sav_folder(rom, host) : NULL;
    size_t nsz = !dir ? 0 : host ? strlen(name) + 1 : oem_to_utf8(name, NULL, 0) + 1;
    size_t sz = dir ? strlen(dir) + 1 + nsz : 0;
    sav_host = sz ? malloc(sz) : NULL;
    if (sav_host)
    {
        size_t at = (size_t)snprintf(sav_host, sz, "%s%s", dir,
                                     dir[strlen(dir) - 1] == '/' ? "" : "/");
        if (host)
            strcpy(sav_host + at, name);
        else
            oem_to_utf8(name, sav_host + at, sz - at);
    }
    free(name);
    free(dir);
    return sav_host != NULL;
}

void sav_back_detach(void)
{
    if (sav_fd >= 0)
        close(sav_fd);
    sav_fd = -1;
    free(sav_host);
    sav_host = NULL;
}

/* A file that cannot be written, or is on a medium that cannot be, is
 * still read. The lock keeps a second emulator off the file while this one
 * has it, since each would cache the volume's FAT apart; one that only reads
 * shares it with others that only read. */
static bool sav_open(int flags)
{
    if (sav_fd >= 0)
        return true;
    if (!sav_host)
        return false;
    int lock = LOCK_EX;
    sav_fd = open(sav_host, O_RDWR | flags, 0666);
    if (sav_fd < 0 && !flags && (errno == EACCES || errno == EROFS))
    {
        sav_fd = open(sav_host, O_RDONLY);
        lock = LOCK_SH;
    }
    if (sav_fd >= 0 && flock(sav_fd, lock | LOCK_NB) != 0)
    {
        close(sav_fd);
        sav_fd = -1;
    }
    return sav_fd >= 0;
}

int32_t sav_back_size(void)
{
    struct stat st;
    if (sav_fd >= 0 ? fstat(sav_fd, &st) != 0 : !sav_host || stat(sav_host, &st) != 0)
        return -1;
    return st.st_size > INT32_MAX ? INT32_MAX : (int32_t)st.st_size;
}

/* A save folder that does not exist yet is made with the first save. */
bool sav_back_create(void)
{
    if (sav_host)
        os_ensure_parent_dir(sav_host);
    return sav_open(O_CREAT);
}

bool sav_back_read(uint32_t off, void *buf, uint32_t len)
{
    return sav_open(0) && pread(sav_fd, buf, len, (off_t)off) == (ssize_t)len;
}

/* A write past the end leaves a gap that reads as zeros. */
bool sav_back_write(uint32_t off, const void *buf, uint32_t len)
{
    return sav_open(0) && pwrite(sav_fd, buf, len, (off_t)off) == (ssize_t)len;
}

/* The browser's file store keeps a file when it is closed, so the .sav is
 * closed there and opened again at the next read or write. */
bool sav_back_sync(void)
{
    if (sav_fd < 0)
        return true;
#ifdef __EMSCRIPTEN__
    bool ok = close(sav_fd) == 0;
    sav_fd = -1;
    return ok;
#else
    return fsync(sav_fd) == 0;
#endif
}

void sav_back_trim(LBA_t first, LBA_t last)
{
    (void)first, (void)last;
}
