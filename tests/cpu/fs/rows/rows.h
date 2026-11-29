/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* Two drives made up for test_rows.c, each a row of the STD table with a
 * drive of its own, osal/dir.h's calls kept in test_rows.c. */

#ifndef _ROWS_H_
#define _ROWS_H_

#include "core/api/std.h"

bool rows_a_handles(const char *path);
bool rows_b_handles(const char *path);
int rows_a_open(const char *path, uint8_t flags, api_errno *err);
int rows_b_open(const char *path, uint8_t flags, api_errno *err);
std_rw_result rows_close(int desc, api_errno *err);
extern const struct drive_ops rows_a_drive, rows_b_drive;

#define ROWS_A_DRIVER DRIVER(            \
    STD(.handles = rows_a_handles,       \
        .open = rows_a_open,             \
        .close = rows_close,             \
        .file = true,                    \
        .drive = &rows_a_drive))

#define ROWS_B_DRIVER DRIVER(            \
    STD(.handles = rows_b_handles,       \
        .open = rows_b_open,             \
        .close = rows_close,             \
        .file = true,                    \
        .drive = &rows_b_drive))

#endif /* _ROWS_H_ */
