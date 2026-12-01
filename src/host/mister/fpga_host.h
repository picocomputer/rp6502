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
#include "sw/ss.h"
#include "host/fpga/sw/cfg.h"
#include "core/rom/nodrive.h"
#include "core/api/api.h"
#include "core/tim/tim.h"
#include "core/tim/tz.h"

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

/* The TIMESTAMP when it is UTC. A stock Main sends both it and the RTC
 * from one reading of its clock, the RTC in local time and the TIMESTAMP
 * in local standard time (user_io_send_rtc), so the two are the same, or
 * an hour apart in summer time, the hour every zone of core/def/tz.def
 * moves by. A TIMESTAMP that is neither, by more than a few seconds, is
 * taken as a Main that sends UTC. Such a Main on a MiSTer that is at UTC
 * or UTC+1 just then looks like a stock one, and its RTC is used through
 * the zone, which is the same time when the OSD's zone is the MiSTer's. */
#define MISTER_TS_SLACK 2
static inline bool fpga_rtc_utc(uint32_t *utc)
{
    if (!TIMESTAMP_VALID || !RTC_VALID)
        return false;
    uint32_t ts = TIMESTAMP;
    int32_t d = (int32_t)(ts - fpga_rtc_epoch());
    if ((d >= -MISTER_TS_SLACK && d <= MISTER_TS_SLACK) ||
        (d >= -3600 - MISTER_TS_SLACK && d <= -3600 + MISTER_TS_SLACK))
        return false;
    *utc = ts;
    return true;
}

/* The zone's setting, a place in core/def/tz.def, from the OSD's Region
 * and City, each region's zones a run there that gen/version.py lists
 * for the OSD. A City past its region's list, which Main shows as the
 * first, is that first, and a Region past the list, which Main shows as
 * Etc/UTC, is Etc/UTC. Main sends its own local time on the RTC, so the
 * zone should be the MiSTer's. */
static inline uint32_t fpga_tz_setting(void)
{
    static const uint16_t firsts[] = MISTER_TZ_FIRSTS;
    static const uint8_t cities[] = MISTER_TZ_CITIES;
    uint32_t s = OSD_STATUS;
    uint32_t region = OSD_REGION(s), city = OSD_CITY(s);
    if (region >= MISTER_TZ_REGIONS)
        return 0;
    return firsts[region] + (city < cities[region] ? city : 0);
}

static inline void fpga_tz(uint32_t setting, char tz[CFG_TZ_MAX])
{
    const char *s = tim_tz_string(setting < tim_tz_count() ? setting : 0);
    size_t n = strlen(s);
    if (n >= CFG_TZ_MAX)
        n = 0;
    memcpy(tz, s, n);
    tz[n] = 0;
}

/* The keyboard's layout by its name in def/keyboard.def, from the OSD's
 * Keyboard, in the order of its list in RP6502.sv's CONF_STR. */
static inline const char *fpga_kb_layout(void)
{
    static const char *const names[] = {
        "US", "DK", "DE", "FR", "PL-PROG", "SE", "US-INTL",
    };
    uint32_t kb = OSD_KB(OSD_STATUS);
    return kb < sizeof names / sizeof names[0] ? names[kb] : NULL;
}

/* A wake is a load from one of the OSD's savestate slots into the running
 * firmware. The start loop asks fpga_waking whether one is on its way,
 * calls fpga_wake_task right after sys_commit, which also answers the
 * OSD's saves, and fpga_wake_load when that returned true. sw/ss.h says
 * what each does. */
static inline bool fpga_waking(void)
{
    return ss_waking();
}

static inline bool fpga_wake_task(void)
{
    return ss_task();
}

static inline void fpga_wake_load(void)
{
    ss_load();
}

/* The ROM in the slot, from the OSD's Load ROM: ENOENT before any, and
 * ENOMEM for one the slot refused. */
static inline int fpga_rom_adopt(api_errno *err)
{
    return fs_rom_adopt(err);
}


/* argv[0] for a start of the ROM in the slot: the ":name" of FS_ROM_FILE
 * on the null drive, since Main never tells the core the file's name.
 * False when there is none. */
static inline bool fpga_argv0(char *out, size_t cap)
{
    const char *rom = ROM_LOADED && ROM_SIZE <= ROM_MAX
                          ? nodrive_set(FS_ROM_FILE, FS_ROM_FILE)
                          : NULL;
    if (!rom || strlen(rom) >= cap)
        return false;
    strcpy(out, rom);
    return true;
}

#endif /* __ASSEMBLER__ */

#endif /* _HOST_MISTER_FPGA_HOST_H_ */
