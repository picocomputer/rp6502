/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * os_dir_path_hold (osal/dir.h) for a machine that keeps no paths on a heap,
 * the Pico and the FPGA hosts: two fixed slots, each as long as a path the
 * API passes, since core/api/proc.c holds at most two paths, what is running
 * and what to return to.
 */

#include "osal/dir.h"
#include "core/api/api.h"
#include "core/sys/sst.h"
#include "machine.h"
#include <string.h>

static char paths[2][API_PATH_MAX + 1];

#define HOLD_SST(X) \
    X(SKIP, paths, "held again by the paths a load puts back")
SST_TABLE(hold, HOLD_SST)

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
