/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* What src/host/fpga/sw asks of the Pocket, src/host/fpga/README.md's host
 * seam. crt0.S includes it too, so only the version is seen by the
 * assembler. */

#ifndef _HOST_POCKET_FPGA_HOST_H_
#define _HOST_POCKET_FPGA_HOST_H_

#include "pocket_version.h"

/* The register layout version crt0.S carries after its reset jump. */
#define FPGA_REG_VERSION POCKET_REG_VERSION

#ifndef __ASSEMBLER__

#include "sw/bridge.h"
#include "sw/fs.h"
#include "sw/sleep.h"
#include "host/fpga/sw/cfg.h"
#include "core/hid/layout.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The RTC reading is the local time in seconds since 1970, from APF
 * command 0x0090, which the host sends once at core boot and which sets
 * RTC_VALID. The command has no time zone field. */
static inline bool fpga_rtc_valid(void)
{
    return RTC_VALID != 0;
}

static inline uint32_t fpga_rtc_epoch(void)
{
    return RTC_EPOCH;
}

/* The host's clock in UTC: the Pocket has none. */
static inline bool fpga_rtc_utc(uint32_t *utc)
{
    (void)utc;
    return false;
}

/* The zone's setting, the UTC offset in minutes, east positive, from the
 * interact menu's three entries, which a list of sixteen options cannot
 * hold whole, and its TZ string, a zone of that offset alone. */
static inline uint32_t fpga_tz_setting(void)
{
    return (uint32_t)cfg_utc_offset(SET_TZ_WEST & 1u, SET_TZ_HOUR & 0xFFu,
                                    SET_TZ_MIN & 0xFFu);
}

static inline void fpga_tz(uint32_t setting, char tz[CFG_TZ_MAX])
{
    cfg_offset_tz((int32_t)setting, tz);
}

/* The keyboard's layout by its name in def/keyboard.def, NULL until the
 * host has written SET_KB. */
static inline const char *fpga_kb_layout(void)
{
    uint32_t kb = SET_KB;
    return kb && kb <= (uint32_t)layout_count() ? layout_name((int)kb - 1) : NULL;
}

/* A wake is a savestate's load into a firmware that has just booted. The
 * start loop asks fpga_waking whether one is on its way, calls
 * fpga_wake_task right after sys_commit, and fpga_wake_load when that
 * returned true. sleep.h says what each does. */
static inline bool fpga_waking(void)
{
    return sleep_waking();
}

static inline bool fpga_wake_task(void)
{
    return sleep_task();
}

static inline void fpga_wake_load(void)
{
    sleep_load();
}

/* The staged ROM, opened for core's ROM loader: the image the host wrote
 * through the ROM's data slot. */
static inline int fpga_rom_adopt(api_errno *err)
{
    return fs_rom_adopt(err);
}



/* argv[0] for a start of the staged ROM: the ":name" of its card file,
 * which Get File gives, on the null drive, as fs_rom_record records it.
 * False when there is none. */
static inline bool fpga_argv0(char *out, size_t cap)
{
    const char *rom = fs_rom_record();
    if (!rom || strlen(rom) >= cap)
        return false;
    strcpy(out, rom);
    return true;
}

#endif /* __ASSEMBLER__ */

#endif /* _HOST_POCKET_FPGA_HOST_H_ */
