/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The backing of SAVE:'s block device (osal/fat/sav.h): the program's .sav,
 * a host file, opened when the program starts, or made at the program's
 * first write to SAVE:, and kept from other writers while it is open.
 * osal/fat/save.c names it.
 */

#include "osal/fat/sav.h"
#include "core/sys/sst.h"
#include "osal/windows/dir.h"
#include <stdlib.h>
#include <wchar.h>
#include <windows.h>

static wchar_t *sav_host; /* the .sav's host path while it is open */
static HANDLE sav_h = INVALID_HANDLE_VALUE;

#define OSAL_SAV_SST(X)                                                   \
    X(SKIP, sav_host, "opened again from the running program")            \
    X(SKIP, sav_h)
SST_TABLE(osal_sav, OSAL_SAV_SST)

/* A file that refuses writing and still opens to read is read-only. A
 * folder does not open as a file at all. */
static sav_back_t sav_refused(const wchar_t *w)
{
    HANDLE h = CreateFileW(w, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return SAV_BACK_UNREADABLE;
    CloseHandle(h);
    return SAV_BACK_READONLY;
}

/* No other handle may write the file while this one has it, since a second
 * emulator would cache the volume's FAT apart. A save folder that does not
 * exist yet, as a frontend's may not, is made with the .sav. Readers stay
 * welcome, so the handle asks for no DELETE access, which would turn away
 * every reader that does not share delete. */
sav_back_t sav_back_open(const char *path, bool create, uint32_t *size)
{
    api_errno ignored;
    wchar_t *w = win_utf8_to_wide(path, &ignored);
    if (!w)
        return SAV_BACK_UNREADABLE;
    if (create)
        win_make_parents(w);
    HANDLE h = CreateFileW(w, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_DELETE, NULL,
                           create ? CREATE_NEW : OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    LARGE_INTEGER sz;
    if (h != INVALID_HANDLE_VALUE && GetFileSizeEx(h, &sz))
    {
        sav_h = h;
        sav_host = w;
        *size = sz.QuadPart > INT32_MAX ? INT32_MAX : (uint32_t)sz.QuadPart;
        return SAV_BACK_OPEN;
    }
    if (h != INVALID_HANDLE_VALUE)
    {
        sav_h = h;
        sav_host = w;
        if (create)
            sav_back_remove();
        else
            sav_back_close();
        return SAV_BACK_UNREADABLE;
    }
    sav_back_t found;
    switch (GetLastError())
    {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
        found = SAV_BACK_ABSENT;
        break;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS:
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
        found = SAV_BACK_HELD;
        break;
    case ERROR_ACCESS_DENIED:
    case ERROR_WRITE_PROTECT:
        found = create ? SAV_BACK_READONLY : sav_refused(w);
        break;
    default:
        found = SAV_BACK_UNREADABLE;
        break;
    }
    free(w);
    return found;
}

/* The folder the .sav would be made in, or the nearest one above it that
 * there is, since the create makes the rest, up to the root of its drive:
 * a relative path is resolved first, against the working directory, as
 * the create resolves it. Windows tells whether a folder takes a new file
 * only by making one, so a folder that is there is enough. */
sav_back_t sav_back_creatable(const char *path)
{
    api_errno ignored;
    wchar_t *rel = win_utf8_to_wide(path, &ignored);
    wchar_t *w = rel ? win_full_path(rel, &ignored) : NULL;
    free(rel);
    if (!w)
        return SAV_BACK_UNREADABLE;
    sav_back_t found = SAV_BACK_UNREADABLE;
    for (;;)
    {
        wchar_t *sep = NULL;
        for (wchar_t *p = w; *p; p++)
            if (*p == L'\\' || *p == L'/')
                sep = p;
        if (!sep)
            break;
        /* A drive's root keeps its separator: "C:" alone is the drive's
         * working directory. */
        bool root = sep > w && sep[-1] == L':';
        sep[root] = 0;
        DWORD attr = GetFileAttributesW(w);
        if (attr == INVALID_FILE_ATTRIBUTES)
        {
            DWORD err = GetLastError();
            if (!root && (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND))
                continue;
            break;
        }
        if (attr & FILE_ATTRIBUTE_DIRECTORY)
            found = SAV_BACK_ABSENT;
        break;
    }
    free(w);
    return found;
}

static OVERLAPPED sav_at(uint32_t off)
{
    OVERLAPPED ov = {0};
    ov.Offset = off;
    return ov;
}

bool sav_back_read(uint32_t off, void *buf, uint32_t len)
{
    OVERLAPPED ov = sav_at(off);
    DWORD got;
    return ReadFile(sav_h, buf, len, &got, &ov) && got == len;
}

/* NTFS and FAT both read the gap a write past the end leaves as zeros. */
bool sav_back_write(uint32_t off, const void *buf, uint32_t len)
{
    OVERLAPPED ov = sav_at(off);
    DWORD put;
    return WriteFile(sav_h, buf, len, &put, &ov) && put == len;
}

bool sav_back_sync(void)
{
    return FlushFileBuffers(sav_h);
}

/* The sync kept it, or said it had not. */
sav_kept_t sav_back_kept(void)
{
    return SAV_KEPT;
}

bool sav_back_truncate(uint32_t size)
{
    LARGE_INTEGER at;
    at.QuadPart = size;
    return SetFilePointerEx(sav_h, at, NULL, FILE_BEGIN) && SetEndOfFile(sav_h);
}

/* A file keeps the sectors the volume freed. */
void sav_back_drop(uint32_t off, uint32_t len)
{
    (void)off;
    (void)len;
}

void sav_back_close(void)
{
    if (sav_h != INVALID_HANDLE_VALUE)
        CloseHandle(sav_h);
    sav_h = INVALID_HANDLE_VALUE;
    free(sav_host);
    sav_host = NULL;
}

/* Deleted through a second handle on the same file, opened for DELETE
 * alone while the one that made it goes on keeping other writers off it
 * until it closes, so no other emulator has it between. */
void sav_back_remove(void)
{
    if (sav_h != INVALID_HANDLE_VALUE)
    {
        HANDLE del = ReOpenFile(sav_h, DELETE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0);
        if (del != INVALID_HANDLE_VALUE)
        {
            FILE_DISPOSITION_INFO gone = {TRUE};
            SetFileInformationByHandle(del, FileDispositionInfo, &gone, sizeof gone);
            CloseHandle(del);
        }
    }
    sav_back_close();
}
