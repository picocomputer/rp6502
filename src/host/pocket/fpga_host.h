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

/* The UTC offset in minutes, east positive, from the interact menu. */
static inline int32_t fpga_tz_minutes(void)
{
    return set_tz_minutes();
}

/* A position in def/keyboard.def plus one, 0 for none yet. */
static inline int32_t fpga_kb_layout(void)
{
    return (int32_t)SET_KB;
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

/* argv[0] for a start of the staged ROM: its card path, which Get File
 * gives. False when there is none. */
static inline bool fpga_argv0(char *out, size_t cap)
{
    memcpy(out, FS_DRIVE, sizeof FS_DRIVE - 1);
    return fs_getfile(FS_SLOT_ROM, out + sizeof FS_DRIVE - 1,
                      cap - (sizeof FS_DRIVE - 1));
}

/* An exec's argv[0] made absolute. A relative path is taken under
 * FS_ASSETS_PATH, where the ROMs are, and not under the working directory:
 * an exec is the one call that does. False when it does not fit in cap. */
static inline bool fpga_exec_path(const char *path, char *out, size_t cap)
{
    memcpy(out, FS_DRIVE, sizeof FS_DRIVE - 1);
    return fs_card_path(fs_strip_drive(path), FS_ASSETS_PATH,
                        out + sizeof FS_DRIVE - 1,
                        cap - (sizeof FS_DRIVE - 1));
}

#endif /* __ASSEMBLER__ */

#endif /* _HOST_POCKET_FPGA_HOST_H_ */
