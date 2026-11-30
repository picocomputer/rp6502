/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_FPGA_SW_OEM_H_
#define _HOST_FPGA_SW_OEM_H_

#include "core/sys/sst.h"

/* The code page in force, as the filesystem takes it, oem_fs_code_page.
 * Its load comes before the rows that reopen what is open on a FatFs
 * drive, whose names are in that page. */
extern const sst_table_t oem_fs_sst;

#define OEM_FS_DRIVER DRIVER( \
    SST("OEM_", oem_fs))

#endif /* _HOST_FPGA_SW_OEM_H_ */
