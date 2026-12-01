/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _OSAL_PICO_FS_H_
#define _OSAL_PICO_FS_H_

#include "osal/fs.h"

/* Installed ROMs, which only the Pico has: the monitor's INSTALL copies a
 * ROM into littlefs as a ":NAME" on the null drive, and REMOVE deletes it.
 * The install writes through fs_rom_open(":NAME", FS_WR | FS_CREAT |
 * FS_EXCL), a descriptor of its own beside the one a ROM is read through,
 * and fs_rom_remove takes the name, with or without its ":". */
bool fs_rom_remove(const char *name, api_errno *err);

#endif /* _OSAL_PICO_FS_H_ */
