/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "cfg.h"
#include "core/sys/sst.h"
#include "tim.h"
#include "fpga_host.h"

#include "core/hid/keyboard.h"
#include "core/sys/config.h"
#include "core/hid/layout.h"

#include <string.h>

static int32_t cfg_tz;
static const char *cfg_kb;

#define CFG_SST(X)                                                      \
    X(SKIP, cfg_tz, "the host's settings, which cfg_task reads again")    \
    X(SKIP, cfg_kb)
SST_TABLE(cfg, CFG_SST)

void cfg_task(void)
{
    int32_t tz = fpga_tz_minutes();
    if (tz != cfg_tz)
    {
        cfg_tz = tz;
        tim_set_tz_minutes(tz);
    }

    /* Each host names its layouts from strings that never move, so a
     * change of setting is a change of pointer. */
    const char *kb = fpga_kb_layout();
    if (kb != cfg_kb)
    {
        cfg_kb = kb;
        if (kb)
            layout_set_list(kb);
    }
}
