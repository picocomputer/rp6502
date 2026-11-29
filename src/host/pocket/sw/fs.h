/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_POCKET_SW_FS_H_
#define _HOST_POCKET_SW_FS_H_

#include "core/api/api.h"
#include "osal/dir.h"
#include "osal/fs.h"
#include "core/api/save.h"
#include "core/api/std.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FS_DRIVE "FS:"

/* A relative name resolves under FS_SAVES_PATH, the working directory, as
 * a name on SAVE: does. The ROMs are in FS_ASSETS_PATH, and the relative
 * path of an exec resolves there instead. */
#define FS_SAVES_PATH "/Saves/rp6502/common"
#define FS_ASSETS_PATH "/Assets/rp6502/common"

/* The ROM is the first slot in data.json because a hot reload writes the
 * new image through the first slot record. */
#define FS_SLOT_ROM 0

/* Opens the image in the ROM slot, host/fpga/sw/stage.h's STAGE_DESC_ROM,
 * which is clear of the eight descriptors fs_std_open hands out. */
int fs_rom_adopt(api_errno *err);

void fs_stop(void);

/* No pocket_file command is in flight. A command spans passes of the main
 * loop, and a savestate is made only between them. */
bool fs_idle(void);

#if RP6502_LINK_CONSOLE
/* One command for the debug link's monitor, sw/link_apf.c, which sets the
 * command's registers itself while fs_idle. fs_ext_start starts op and is
 * false while another command is in flight. fs_ext_poll is true once the
 * command is done, with its final FILE_CTL status in *st and in *at the
 * uptime when the status was collected, which may be inside another
 * caller's fs_wait_free. A program's stop drops a status nobody has
 * collected, so a monitor that finds fs_idle with no status has lost it.
 * fs_slot_used is true while a program's descriptor has the File slot. */
bool fs_ext_start(uint32_t op);
bool fs_ext_poll(uint32_t *st, uint32_t *at);
bool fs_slot_used(uint32_t slot);
#endif

bool fs_slot_len(uint32_t slot, uint32_t *len);

bool fs_getfile(uint32_t slot, char *out, size_t cap);

const char *fs_strip_drive(const char *path);

/* fs_card_path writes the absolute card path for path, which has FS:
 * already stripped. A relative path is taken under root, and . and .. are
 * resolved. It returns false when the result does not fit in cap. */
bool fs_card_path(const char *path, const char *root, char *out, size_t cap);

#define FS_POCKET_DRIVER DRIVER(STOP(fs_stop))

#endif /* _HOST_POCKET_SW_FS_H_ */
