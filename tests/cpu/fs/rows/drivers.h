/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The STD table that test_rows.c builds core/api/std.c with: the console,
 * then two drives, B: and A:. The last row is the boot drive, so A: is
 * current at the start. */

#ifndef _HOST_DRIVERS_H_
#define _HOST_DRIVERS_H_

#include "core/sys/driver.h"
#include "core/com/console.h"
#include "rows.h"

#define RP6502_SST

#define RP6502_STD_DRIVERS \
    CONSOLE_DRIVER, ROWS_B_DRIVER, ROWS_A_DRIVER

#endif /* _HOST_DRIVERS_H_ */
