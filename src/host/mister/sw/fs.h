/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_MISTER_SW_FS_H_
#define _HOST_MISTER_SW_FS_H_

#include "core/api/api.h"

/* The ROM in the slot. The MiSTer's program has one drive, SAVE:, a
 * FatFs volume in its ROM's .sav (osal/fat/save.h), whose backing,
 * sw/sav.c, is hps_io's SD slot 0, and the ROM is the null drive's one ROM
 * (core/rom/nodrive.h), the image in the slot, opened through
 * host/fpga/sw/stage.h, whose descriptor is the only one sw/fs.c's STD
 * calls take.
 *
 * FS_ROM_FILE is the ROM's file as the null drive records it, which makes
 * argv[0] of its start ":MiSTer.rp6502". Main tells the core a file's
 * extension and never its name, so every ROM has this one. EXEC is ENOSYS
 * here (host/fpga/sw/fpga_machine.h), so nothing execs it. */
#define FS_ROM_FILE "MiSTer.rp6502"

/* Opens the ROM in the slot, an empty file for an empty one. ENOENT
 * before any Load ROM, and ENOMEM when the slot refused one too large. */
int fs_rom_adopt(api_errno *err);

#endif /* _HOST_MISTER_SW_FS_H_ */
