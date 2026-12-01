/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_LIBRETRO_MACHINE_H_
#define _HOST_LIBRETRO_MACHINE_H_

/* The sokol machine as a libretro core, which plays the one program the
 * frontend loaded, so EXEC fails, and gives it no drive of the host's. */
#define RP6502_HAS_EXEC 0
#define RP6502_HOST_DRIVE 0
/* The host has no clipboard of its own, so it keeps the clipboard's code
 * page bytes for the machine, which builds core/hid/clip_codepage.c. */
#define CLIP_CODEPAGE 1
#include "host/sokol/machine.h"

#endif /* _HOST_LIBRETRO_MACHINE_H_ */
