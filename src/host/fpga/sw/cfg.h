/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_FPGA_SW_CFG_H_
#define _HOST_FPGA_SW_CFG_H_

/* The host's Core Settings, the keyboard's layout and the time zone,
 * which cfg_task follows through fpga_host.h as they change. */

#include <stdbool.h>
#include <stdint.h>

void cfg_task(void);

#define CFG_DRIVER DRIVER(TASK_PUMPED(cfg_task))

/* The size of the buffer a host's fpga_tz writes its TZ string to. */
#define CFG_TZ_MAX 48

/* The UTC offset in minutes, east positive, from the three settings a
 * host's menu gives it as when the menu's list is too short for the
 * twenty-seven whole hours: its side, its hours, 0 to 14, and its
 * minutes, 0, 15, 30 or 45. */
static inline int32_t cfg_utc_offset(bool west, uint32_t hours, uint32_t minutes)
{
    int32_t m = (int32_t)(hours * 60u + minutes);
    return west ? -m : m;
}

/* The POSIX TZ string of a zone that is an offset alone, in minutes east,
 * named by the offset: "<-0700>7:00" for UTC-7, which is "-0700" by name.
 * It is at most 14 bytes with its 0. */
static inline void cfg_offset_tz(int32_t min, char tz[CFG_TZ_MAX])
{
    uint32_t m = (uint32_t)(min < 0 ? -min : min);
    char sign = min < 0 ? '-' : '+';
    uint32_t h = m / 60u, mm = m % 60u;
    char *p = tz;
    *p++ = '<';
    *p++ = sign;
    *p++ = (char)('0' + h / 10u % 10u);
    *p++ = (char)('0' + h % 10u);
    *p++ = (char)('0' + mm / 10u);
    *p++ = (char)('0' + mm % 10u);
    *p++ = '>';
    /* POSIX counts the offset west positive. */
    if (min > 0)
        *p++ = '-';
    if (h >= 10u)
        *p++ = (char)('0' + h / 10u % 10u);
    *p++ = (char)('0' + h % 10u);
    *p++ = ':';
    *p++ = (char)('0' + mm / 10u);
    *p++ = (char)('0' + mm % 10u);
    *p = 0;
}

#endif /* _HOST_FPGA_SW_CFG_H_ */
