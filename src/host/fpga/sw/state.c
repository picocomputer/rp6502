/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "host/fpga/sw/state.h"
#include "host/fpga/sw/mmio.h"

#include "core/api/std.h"
#include "core/com/com.h"
#include "core/hid/hid.h"
#include "core/str/str.h"
#include "core/sys/debug_log.h"
#include "core/sys/event.h"
#include "core/sys/sst.h"

void state_hold(void)
{
    MACH_HOLD = MACH_HOLD_ON;
    while (!(MACH_HOLD & MACH_HELD))
        ;
}

const char *state_save(void *buf, size_t len)
{
    if (std_sst_refused())
        return "a file is open for writing";
    state_hold();
    const char *why = sst_save(buf, len, 0);
    MACH_HOLD = 0;
    if (why)
        RP6502_LOG(sst, ERROR, "save: %s", why);
    return why;
}

void state_loaded(const char *why)
{
    if (why)
    {
        com_clean_line();
        com_printf(S(STR_ERR_SAVESTATE_REFUSED), why);
    }
    event_state_loaded();
    hid_remapped();
    MACH_HOLD = 0;
}
