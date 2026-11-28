/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* What src/host/fpga/sw asks of the MiSTer, src/host/fpga/README.md's host
 * seam. crt0.S includes it too, so only the version is seen by the
 * assembler. */

#ifndef _HOST_MISTER_FPGA_HOST_H_
#define _HOST_MISTER_FPGA_HOST_H_

#include "mister_version.h"

/* The register layout version crt0.S carries after its reset jump. */
#define FPGA_REG_VERSION MISTER_REG_VERSION

#ifndef __ASSEMBLER__

#include "sw/bridge.h"
#include "sw/fs.h"
#include "core/api/api.h"
#include "core/tim/tim.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static inline bool fpga_rtc_valid(void)
{
    return RTC_VALID != 0;
}

static inline uint32_t mister_bcd(uint32_t word, unsigned byte)
{
    uint32_t b = word >> (byte * 8) & 0xFFu;
    return (b >> 4) * 10 + (b & 0xFu);
}

/* The RTC is the local time, BCD in bridge.h's layout, with the year in
 * the century. */
static inline uint32_t fpga_rtc_epoch(void)
{
    uint32_t t = RTC_TIME, d = RTC_DATE;
    uint32_t days = (uint32_t)tim_days_from_civil(
        2000 + (int32_t)mister_bcd(d, 1), (int)mister_bcd(d, 0),
        (int)mister_bcd(t, 3));
    return ((days * 24 + mister_bcd(t, 2)) * 60 + mister_bcd(t, 1)) * 60 +
           mister_bcd(t, 0);
}

/* The UTC offset in minutes, east positive. The OSD has no setting for it
 * yet, so the RTC's local time is taken as UTC. */
static inline int32_t fpga_tz_minutes(void)
{
    return 0;
}

/* A position in def/keyboard.def plus one. The OSD has no setting for it
 * yet, so it is 0, none. */
static inline int32_t fpga_kb_layout(void)
{
    return 0;
}

/* The MiSTer makes no savestates, so nothing wakes. */
static inline bool fpga_waking(void)
{
    return false;
}

static inline bool fpga_wake_task(void)
{
    return false;
}

static inline void fpga_wake_load(void)
{
}

/* The ROM in the slot, from the OSD's Load ROM. With none, or with one
 * the slot refused, the start says so on the console in one line. */
static inline int fpga_rom_adopt(api_errno *err)
{
    int fd = fs_rom_adopt(err);
    if (fd < 0)
        printf(*err == API_ENOMEM ? "ROM too large, 30 MB at most.\n"
                                  : "No ROM loaded.\n");
    return fd;
}

/* argv[0] for a start of the ROM in the slot: FS_ROM_NAME, since Main
 * never tells the core the file's name. False when there is none. */
static inline bool fpga_argv0(char *out, size_t cap)
{
    uint32_t len = ROM_SIZE;
    if (!len || len > ROM_MAX || cap < sizeof FS_ROM_NAME)
        return false;
    memcpy(out, FS_ROM_NAME, sizeof FS_ROM_NAME);
    return true;
}

/* With no filesystem an exec of a path has no ROM to find, so it fails
 * here. An exec of FS_ROM_NAME, a ':name', never comes here. */
static inline bool fpga_exec_path(const char *path, char *out, size_t cap)
{
    (void)path, (void)out, (void)cap;
    return false;
}

#endif /* __ASSEMBLER__ */

#endif /* _HOST_MISTER_FPGA_HOST_H_ */
