/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The backing of SAVE:'s block device (osal/fat/sav.h): the program's .sav,
 * a host file, opened and locked when the program starts, or made at the
 * program's first write to SAVE:. osal/fat/save.c names it.
 */

#include "osal/fat/sav.h"
#include "core/sys/sst.h"
#include "osal/os.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *sav_host; /* the .sav's host path while it is open */
static int sav_fd = -1;

#define OSAL_SAV_SST(X)                                                   \
    X(SKIP, sav_host, "opened again from the running program")            \
    X(SKIP, sav_fd)
SST_TABLE(osal_sav, OSAL_SAV_SST)

/* A file that refuses writing and still opens to read is read-only. */
static sav_back_t sav_refused(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return SAV_BACK_UNREADABLE;
    close(fd);
    return SAV_BACK_READONLY;
}

/* The lock keeps a second emulator off the file while this one has it,
 * since each would cache the volume's FAT apart. A save folder that does
 * not exist yet, as a frontend's may not, is made with the .sav. A file
 * this call makes is locked waiting: a launch that opened it in between
 * finds no volume in it and lets go at once, and the file is not this
 * call's to remove while another has it. */
sav_back_t sav_back_open(const char *path, bool create, uint32_t *size)
{
    if (create)
        os_ensure_parent_dir(path);
    int fd = open(path, O_RDWR | O_CLOEXEC | (create ? O_CREAT | O_EXCL : 0), 0666);
    if (fd < 0)
        return errno == EEXIST                                       ? SAV_BACK_HELD
               : errno == ENOENT || errno == ENOTDIR                 ? SAV_BACK_ABSENT
               : errno == EACCES || errno == EPERM || errno == EROFS ? sav_refused(path)
                                                                     : SAV_BACK_UNREADABLE;
    if (flock(fd, create ? LOCK_EX : LOCK_EX | LOCK_NB) != 0)
    {
        sav_back_t why = errno == EWOULDBLOCK ? SAV_BACK_HELD : SAV_BACK_UNREADABLE;
        close(fd);
        return why;
    }
    sav_fd = fd;
    sav_host = path;
    struct stat st;
    if (fstat(fd, &st) != 0)
    {
        if (create)
            sav_back_remove();
        else
            sav_back_close();
        return SAV_BACK_UNREADABLE;
    }
    *size = st.st_size > INT32_MAX ? INT32_MAX : (uint32_t)st.st_size;
    return SAV_BACK_OPEN;
}

/* The folder the .sav would be made in, or the nearest one above it that
 * there is, since the create makes the rest, must take a new file. */
sav_back_t sav_back_creatable(const char *path)
{
    char *dir = strdup(path);
    if (!dir)
        return SAV_BACK_UNREADABLE;
    sav_back_t found = SAV_BACK_UNREADABLE;
    for (;;)
    {
        char *slash = strrchr(dir, '/');
        if (slash)
            slash[slash == dir] = 0;
        else
            strcpy(dir, ".");
        struct stat st;
        if (stat(dir, &st) != 0)
        {
            if (errno == ENOENT && slash && slash != dir)
                continue;
            break;
        }
        found = !S_ISDIR(st.st_mode)        ? SAV_BACK_UNREADABLE
                : access(dir, W_OK | X_OK) ? SAV_BACK_READONLY
                                           : SAV_BACK_ABSENT;
        break;
    }
    free(dir);
    return found;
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

/* The sync kept it, or said it had not. */
sav_kept_t sav_back_kept(void)
{
    return SAV_KEPT;
}

bool sav_back_truncate(uint32_t size)
{
    return ftruncate(sav_fd, (off_t)size) == 0;
}

/* A file keeps the sectors the volume freed. */
void sav_back_drop(uint32_t off, uint32_t len)
{
    (void)off;
    (void)len;
}

void sav_back_close(void)
{
    if (sav_fd >= 0)
        close(sav_fd);
    sav_fd = -1;
    sav_host = NULL;
}

/* Removed while it is still locked, so no other emulator has it between. */
void sav_back_remove(void)
{
    if (sav_host)
        unlink(sav_host);
    sav_back_close();
}
