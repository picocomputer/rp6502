/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_MISTER_SW_FS_H_
#define _HOST_MISTER_SW_FS_H_

#include "core/api/api.h"

/* The name of the ROM in the slot, argv[0] of its start. Main tells the
 * core a file's extension and never its name, so every ROM has this
 * one, in the ':name' form of a ROM with no directory. EXEC is ENOSYS
 * here (host/fpga/sw/fpga_machine.h), so nothing execs it. */
#define FS_ROM_NAME ":MiSTer.rp6502"

/* Opens the ROM in the slot. ENOENT when there is none, and ENOMEM when
 * the slot refused one too large. */
int fs_rom_adopt(api_errno *err);

#endif /* _HOST_MISTER_SW_FS_H_ */
