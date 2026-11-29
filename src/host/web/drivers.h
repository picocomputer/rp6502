/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_WEB_DRIVERS_H_
#define _HOST_WEB_DRIVERS_H_

/* The web build is the sokol machine in a browser, with its drivers, except
 * that a page gives its program no drive of the host's: SAVE: is the only
 * drive, and as the last row it is the boot drive, as in a game player. */
#include "host/sokol/drivers.h"

#undef RP6502_STD_DRIVERS
#define RP6502_STD_DRIVERS                           \
    CONSOLE_DRIVER, TTY_DRIVER,                      \
    ASSET_DRIVER, PCM_DRIVER,                        \
    FAT_SAVE_DRIVER

#endif /* _HOST_WEB_DRIVERS_H_ */
