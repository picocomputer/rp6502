/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_WEB_MACHINE_H_
#define _HOST_WEB_MACHINE_H_

/* The sokol machine, which a page plays one program on, so EXEC fails, and
 * gives it no drive of the host's. */
#define RP6502_HAS_EXEC 0
#define RP6502_HOST_DRIVE 0
#include "host/sokol/machine.h"

#endif /* _HOST_WEB_MACHINE_H_ */
