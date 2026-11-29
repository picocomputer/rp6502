/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The backing of SAVE:'s block device (osal/fat/sav.h): the program's .sav,
 * a host file, found and opened when the program starts, or made when the
 * program first uses SAVE:, and kept from other writers while it is open.
 * See osal/fat/save.h for where it is.
 */

#include "osal/fat/save.h"
#include "core/rom/rom.h"
#include "core/sys/sst.h"
#include "host/host.h"
#include "osal/windows/dir.h"
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

static wchar_t *sav_host; /* the .sav's absolute host path while attached */
static HANDLE sav_h = INVALID_HANDLE_VALUE;

#define OSAL_SAV_SST(X)                                                   \
    X(SKIP, sav_host, "found again from the running program")             \
    X(SKIP, sav_h)
SST_TABLE(osal_sav, OSAL_SAV_SST)

/* The absolute host path of rom's ROM file, allocated, or NULL. A drive
 * path is relative to the process's working directory, the letters', which
 * no program has moved yet when its .sav is found. */
static wchar_t *sav_rom_file(const char *rom)
{
    api_errno ignored;
    const char *host = rom_alias_resolve(rom);
    if (!host && rom[0] == ':')
        return NULL;
    wchar_t *w = host ? win_utf8_to_wide(host, &ignored) : path_to_wide(rom, &ignored);
    wchar_t *full = w ? win_full_path(w, &ignored) : NULL;
    free(w);
    return full;
}

/* Beside the ROM file, named after it. */
static wchar_t *sav_beside(const wchar_t *file)
{
    const wchar_t *sep = file;
    for (const wchar_t *p = file; *p; p++)
        if (*p == L'\\' || *p == L'/')
            sep = p + 1;
    char *u8 = win_wide_to_utf8(sep);
    char *name = u8 ? save_name(u8) : NULL;
    free(u8);
    api_errno ignored;
    wchar_t *w = name ? win_utf8_to_wide(name, &ignored) : NULL;
    free(name);
    size_t dir = (size_t)(sep - file);
    wchar_t *sav = w ? malloc((dir + wcslen(w) + 1) * sizeof *sav) : NULL;
    if (sav)
    {
        wmemcpy(sav, file, dir);
        wcscpy(sav + dir, w);
    }
    free(w);
    return sav;
}

bool sav_back_attach(const char *rom)
{
    sav_back_detach();
    const char *named = host_save_file();
    if (named)
    {
        api_errno ignored;
        sav_host = win_utf8_to_wide(named, &ignored);
    }
    else
    {
        wchar_t *file = sav_rom_file(rom);
        sav_host = file ? sav_beside(file) : NULL;
        free(file);
    }
    return sav_host != NULL;
}

void sav_back_detach(void)
{
    if (sav_h != INVALID_HANDLE_VALUE)
        CloseHandle(sav_h);
    sav_h = INVALID_HANDLE_VALUE;
    free(sav_host);
    sav_host = NULL;
}

/* No other handle may write the file while this one has it, since a second
 * emulator would cache the volume's FAT apart. */
static HANDLE sav_create(DWORD disp)
{
    return CreateFileW(sav_host, GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, disp,
                       FILE_ATTRIBUTE_NORMAL, NULL);
}

/* A file that refuses writing and still opens to read is read-only. A
 * folder does not open as a file at all. */
static sav_back_t sav_refused(void)
{
    HANDLE h = CreateFileW(sav_host, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return SAV_BACK_UNREADABLE;
    CloseHandle(h);
    return SAV_BACK_READONLY;
}

sav_back_t sav_back_open(void)
{
    sav_h = sav_create(OPEN_EXISTING);
    if (sav_h != INVALID_HANDLE_VALUE)
        return SAV_BACK_OPEN;
    switch (GetLastError())
    {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
        return SAV_BACK_ABSENT;
    case ERROR_ACCESS_DENIED:
    case ERROR_WRITE_PROTECT:
        return sav_refused();
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
        return SAV_BACK_HELD;
    default:
        return SAV_BACK_UNREADABLE;
    }
}

/* A save folder that does not exist yet, as a frontend's may not, is made
 * with the .sav. */
bool sav_back_create(void)
{
    win_make_parents(sav_host);
    sav_h = sav_create(CREATE_NEW);
    return sav_h != INVALID_HANDLE_VALUE;
}

void sav_back_remove(void)
{
    CloseHandle(sav_h);
    sav_h = INVALID_HANDLE_VALUE;
    DeleteFileW(sav_host);
}

int32_t sav_back_size(void)
{
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(sav_h, &sz))
        return -1;
    return sz.QuadPart > INT32_MAX ? INT32_MAX : (int32_t)sz.QuadPart;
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

void sav_back_trim(LBA_t first, LBA_t last)
{
    (void)first, (void)last;
}
