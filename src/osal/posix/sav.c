/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The backing of SAVE:'s block device (osal/fat/sav.h): the program's .sav,
 * a host file, found and opened, and locked, when the program starts, or
 * made when the program first uses SAVE:. See osal/fat/save.h for where it
 * is.
 */

#include "osal/fat/save.h"
#include "core/rom/rom.h"
#include "core/sys/sst.h"
#include "host/host.h"
#include "osal/os.h"
#include "osal/posix/dir.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static char *sav_host; /* the .sav's absolute host path while attached */
static int sav_fd = -1;

#define OSAL_SAV_SST(X)                                                   \
    X(SKIP, sav_host, "found again from the running program")             \
    X(SKIP, sav_fd)
SST_TABLE(osal_sav, OSAL_SAV_SST)

/* The host path of rom's ROM file, in UTF-8, allocated, or NULL. rom is
 * absolute, so the .sav is found where it is even after the program has
 * moved the process's working directory, FS:'s. An installed ROM's host
 * path is already UTF-8 and absolute. */
static char *sav_rom_file(const char *rom)
{
    const char *host = rom_alias_resolve(rom);
    if (host)
        return strdup(host);
    if (rom[0] == ':')
        return NULL;
    api_errno ignored;
    return path_to_utf8(rom, &ignored);
}

/* Beside the ROM file, named after it. A host name may hold a '\', which
 * is a separator only to a drive path, so the name is what follows the last
 * '/'. */
static char *sav_beside(const char *file)
{
    const char *slash = strrchr(file, '/');
    char *name = save_name(slash + 1);
    size_t dir = (size_t)(slash - file) + 1;
    char *sav = name ? malloc(dir + strlen(name) + 1) : NULL;
    if (sav)
    {
        memcpy(sav, file, dir);
        strcpy(sav + dir, name);
    }
    free(name);
    return sav;
}

bool sav_back_attach(const char *rom)
{
    sav_back_detach();
    const char *named = host_save_file();
    if (named)
        sav_host = strdup(named);
    else
    {
        char *file = sav_rom_file(rom);
        sav_host = file ? sav_beside(file) : NULL;
        free(file);
    }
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

/* The lock keeps a second emulator off the file while this one has it,
 * since each would cache the volume's FAT apart. 0 once it is locked, or
 * the errno of the lock, with the file closed. */
static int sav_lock(void)
{
    if (flock(sav_fd, LOCK_EX | LOCK_NB) == 0)
        return 0;
    int err = errno;
    close(sav_fd);
    sav_fd = -1;
    return err;
}

/* A file that refuses writing and still opens to read is read-only. */
static sav_back_t sav_refused(void)
{
    int fd = open(sav_host, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return SAV_BACK_UNREADABLE;
    close(fd);
    return SAV_BACK_READONLY;
}

sav_back_t sav_back_open(void)
{
    sav_fd = open(sav_host, O_RDWR | O_CLOEXEC);
    if (sav_fd < 0)
        return errno == ENOENT || errno == ENOTDIR                   ? SAV_BACK_ABSENT
               : errno == EACCES || errno == EPERM || errno == EROFS ? sav_refused()
                                                                     : SAV_BACK_UNREADABLE;
    int err = sav_lock();
    return !err ? SAV_BACK_OPEN : err == EWOULDBLOCK ? SAV_BACK_HELD : SAV_BACK_UNREADABLE;
}

/* A save folder that does not exist yet, as a frontend's may not, is made
 * with the .sav. A file this call made and could not lock is empty, so it
 * goes again. */
bool sav_back_create(void)
{
    os_ensure_parent_dir(sav_host);
    sav_fd = open(sav_host, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    if (sav_fd < 0)
        return false;
    if (!sav_lock())
        return true;
    unlink(sav_host);
    return false;
}

void sav_back_remove(void)
{
    close(sav_fd);
    sav_fd = -1;
    unlink(sav_host);
}

int32_t sav_back_size(void)
{
    struct stat st;
    if (fstat(sav_fd, &st) != 0)
        return -1;
    return st.st_size > INT32_MAX ? INT32_MAX : (int32_t)st.st_size;
}

bool sav_back_read(uint32_t off, void *buf, uint32_t len)
{
    return pread(sav_fd, buf, len, (off_t)off) == (ssize_t)len;
}

/* A write past the end leaves a gap that reads as zeros. */
bool sav_back_write(uint32_t off, const void *buf, uint32_t len)
{
    return pwrite(sav_fd, buf, len, (off_t)off) == (ssize_t)len;
}

bool sav_back_sync(void)
{
    return fsync(sav_fd) == 0;
}

void sav_back_trim(LBA_t first, LBA_t last)
{
    (void)first, (void)last;
}
