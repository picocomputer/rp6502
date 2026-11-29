/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The backing of SAVE:'s block device (osal/fat/sav.h): the program's .sav,
 * a host file, which is found when the program starts and opened at its
 * first read, kept from other writers while it is open. See osal/fat/save.h for where it is.
 */

#include "osal/fat/save.h"
#include "core/str/oem.h"
#include "core/str/path.h"
#include "core/rom/rom.h"
#include "core/sys/sst.h"
#include "host/host.h"
#include "osal/windows/dir.h"
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

static wchar_t *sav_host; /* the .sav's host path while attached */
static HANDLE sav_h = INVALID_HANDLE_VALUE;

#define OSAL_SAV_SST(X)                                                   \
    X(SKIP, sav_host, "found again from the running program")             \
    X(SKIP, sav_h)
SST_TABLE(osal_sav, OSAL_SAV_SST)

/* The folder of rom's .sav as an absolute host path, allocated, for a ROM
 * file at host, which is NULL for a drive path. */
static wchar_t *sav_folder(const char *rom, const char *host)
{
    api_errno ignored;
    const char *dir = host_save_dir();
    wchar_t *w = dir    ? win_utf8_to_wide(dir, &ignored)
                 : host ? win_utf8_to_wide(host, &ignored)
                 : rom[0] != ':' ? path_to_wide(rom, &ignored)
                                 : NULL;
    wchar_t *full = w ? win_full_path(w, &ignored) : NULL;
    free(w);
    if (full && !dir)
    {
        wchar_t *slash = wcsrchr(full, L'\\');
        if (!slash)
        {
            free(full);
            return NULL;
        }
        slash[slash > full && slash[-1] == L':'] = 0; /* a drive's root keeps its "\" */
    }
    return full;
}

/* The name of rom's .sav as UTF-16, allocated. An installed ROM's host path
 * is UTF-8, and a drive path is in the code page, one UTF-16 unit a byte.
 * Win32 opens a device for a name such as CON.sav, so none is made. */
static wchar_t *sav_wide_name(const char *rom, const char *host)
{
    char *name = save_name(path_basename(host ? host : rom));
    api_errno ignored;
    wchar_t *w = !name ? NULL : host ? win_utf8_to_wide(name, &ignored)
                                     : malloc((strlen(name) + 1) * sizeof(wchar_t));
    if (w && !host)
        oem_to_wide(name, (uint16_t *)w, (int)(strlen(name) + 1));
    free(name);
    if (w && win_reserved(w))
    {
        free(w);
        return NULL;
    }
    return w;
}

bool sav_back_attach(const char *rom)
{
    sav_back_detach();
    const char *host = rom_alias_resolve(rom);
    wchar_t *name = sav_wide_name(rom, host);
    wchar_t *dir = name ? sav_folder(rom, host) : NULL;
    size_t dn = dir ? wcslen(dir) : 0, nn = name ? wcslen(name) : 0;
    sav_host = dir ? malloc((dn + 1 + nn + 1) * sizeof *sav_host) : NULL;
    if (sav_host)
    {
        wcscpy(sav_host, dir);
        if (dn && sav_host[dn - 1] != L'\\' && sav_host[dn - 1] != L'/')
            sav_host[dn++] = L'\\';
        wcscpy(sav_host + dn, name);
    }
    free(name);
    free(dir);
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

/* A file that cannot be written, or is on a medium that cannot be, is
 * still read. No other handle may write the file while this one has it,
 * since a second emulator would cache the volume's FAT apart; readers are
 * let in, and one that only reads shares it with others that only read. */
static bool sav_open(DWORD disp)
{
    if (sav_h != INVALID_HANDLE_VALUE)
        return true;
    if (!sav_host)
        return false;
    sav_h = CreateFileW(sav_host, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE,
                        NULL, disp, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD why = sav_h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    if (disp == OPEN_EXISTING && (why == ERROR_ACCESS_DENIED || why == ERROR_WRITE_PROTECT))
        sav_h = CreateFileW(sav_host, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL,
                            OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL, NULL);
    return sav_h != INVALID_HANDLE_VALUE;
}

int32_t sav_back_size(void)
{
    if (sav_h != INVALID_HANDLE_VALUE)
    {
        LARGE_INTEGER sz;
        if (!GetFileSizeEx(sav_h, &sz))
            return -1;
        return sz.QuadPart > INT32_MAX ? INT32_MAX : (int32_t)sz.QuadPart;
    }
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!sav_host || !GetFileAttributesExW(sav_host, GetFileExInfoStandard, &fa))
        return -1;
    return fa.nFileSizeHigh || fa.nFileSizeLow > INT32_MAX ? INT32_MAX
                                                           : (int32_t)fa.nFileSizeLow;
}

/* A save folder that does not exist yet is made with the first save. */
bool sav_back_create(void)
{
    if (sav_host)
        win_make_parents(sav_host);
    return sav_open(OPEN_ALWAYS);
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
    return sav_open(OPEN_EXISTING) && ReadFile(sav_h, buf, len, &got, &ov) && got == len;
}

/* NTFS and FAT both read the gap a write past the end leaves as zeros. */
bool sav_back_write(uint32_t off, const void *buf, uint32_t len)
{
    OVERLAPPED ov = sav_at(off);
    DWORD put;
    return sav_open(OPEN_EXISTING) && WriteFile(sav_h, buf, len, &put, &ov) && put == len;
}

bool sav_back_sync(void)
{
    return sav_h == INVALID_HANDLE_VALUE || FlushFileBuffers(sav_h);
}

void sav_back_trim(LBA_t first, LBA_t last)
{
    (void)first, (void)last;
}
