/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_FPGA_SW_CFG_H_
#define _HOST_FPGA_SW_CFG_H_

/* The host's Core Settings, the keyboard's layout and the UTC offset,
 * which cfg_task follows through fpga_host.h as they change. */

#include <stdbool.h>
#include <stdint.h>

void cfg_task(void);

#define CFG_DRIVER DRIVER(TASK_PUMPED(cfg_task))

/* The UTC offset in minutes, east positive, from the three settings every
 * host's menu gives it as, since a menu's list is too short for the
 * twenty-seven whole hours: its side, its hours, 0 to 14, and its
 * minutes, 0, 15, 30 or 45. */
static inline int32_t cfg_utc_offset(bool west, uint32_t hours, uint32_t minutes)
{
    int32_t m = (int32_t)(hours * 60u + minutes);
    return west ? -m : m;
}

#endif /* _HOST_FPGA_SW_CFG_H_ */
