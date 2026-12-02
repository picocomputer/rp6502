/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * See nodrive.h.
 */

#include "core/rom/nodrive.h"
#include "core/str/oem.h"
#include "core/str/path.h"
#include "osal/fs.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static char nodrive_rom[API_PATH_MAX + 1]; /* the ":name", empty with none */
static char *nodrive_host;                 /* the host's file, allocated */

/* The ROM's name, empty with none. A blob that names one loads only where
 * the host has the same one, and one that names none leaves the host's
 * alone, since its program runs from a drive. */
static void nodrive_put(sst_cursor_t *c, unsigned flags)
{
    (void)flags;
    sst_put_str(c, nodrive_rom, sizeof nodrive_rom);
}

static bool nodrive_get(sst_cursor_t *c, unsigned flags)
{
    (void)flags;
    char rom[sizeof nodrive_rom];
    sst_get_str(c, rom, sizeof rom);
    if (!sst_ok(c))
        return false;
    if (rom[0] && strcasecmp(rom, nodrive_rom) != 0)
        return sst_refuse(c, "a program from another ROM on no drive");
    return true;
}

#define NODRIVE_SST(X)                                                      \
    X(FN, nodrive_put, nodrive_get, API_PATH_MAX + 1, 1)                    \
    X(IN_FN, nodrive_rom)                                                   \
    X(SKIP, nodrive_host, "the host's own path, which it records again")
SST_TABLE(nodrive, NODRIVE_SST)

const char *nodrive_set(const char *given, const char *host)
{
    char rom[sizeof nodrive_rom];
    rom[0] = ':';
    if (oem_from_utf8(path_basename(given), rom + 1, sizeof rom - 1) >= sizeof rom - 1 ||
        !rom[1])
        return NULL;
    char *kept = strdup(host);
    if (!kept)
        return NULL;
    free(nodrive_host);
    nodrive_host = kept;
    memcpy(nodrive_rom, rom, sizeof rom);
    return nodrive_rom;
}

void nodrive_clear(void)
{
    free(nodrive_host);
    nodrive_host = NULL;
    nodrive_rom[0] = 0;
}

const char *nodrive_file(const char *rom)
{
    if (!nodrive_rom[0] || strcasecmp(rom, nodrive_rom) != 0)
        return NULL;
    return nodrive_host;
}

int nodrive_open(const char *rom, api_errno *err)
{
    const char *host = nodrive_file(rom);
    if (!host)
    {
        *err = API_ENODEV;
        return -1;
    }
    return fs_rom_open_host(host, err);
}
