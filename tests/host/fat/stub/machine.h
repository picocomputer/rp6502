/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _TEST_FAT_MACHINE_H_
#define _TEST_FAT_MACHINE_H_

/* A machine.h for FatFs and osal/fat built for the host: nothing goes in
 * flash or RAM of its own. */

#define HOST_IN_FLASH
#define HOST_IN_FLASH_FUNC
#define HOST_IN_RAM
#define HOST_IN_RAM_FUNC

#endif /* _TEST_FAT_MACHINE_H_ */
