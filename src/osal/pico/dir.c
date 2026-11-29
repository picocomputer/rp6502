/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The Pico's drives are FatFs volumes, whose calls are osal/fat's. */

#include "osal/dir.h"
#include "fatfs/ff.h"
#include "machine.h"
#include <string.h>

/* core/api/proc.c holds at most two paths: what is running and what to
 * return to. */
static char paths[2][FF_LFN_BUF + 1];

char *HOST_IN_RAM_FUNC os_dir_path_hold(const char *path)
{
    size_t len = strlen(path);
    for (size_t i = 0; i < 2; i++)
        if (!paths[i][0] && len < sizeof paths[i])
        {
            memcpy(paths[i], path, len + 1);
            return paths[i];
        }
    return NULL;
}

void HOST_IN_RAM_FUNC os_dir_path_drop(char *path)
{
    path[0] = '\0';
}

void oem_fs_code_page(uint16_t cp)
{
    f_setcp(cp);
}

