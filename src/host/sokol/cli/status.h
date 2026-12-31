/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef _HOST_SOKOL_CLI_STATUS_H_
#define _HOST_SOKOL_CLI_STATUS_H_

#include "host/sokol/cli/expr.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The status of the script language, and the one line for a person. */

void status_reset(void);

/* How RAM and XRAM were filled: one byte, or a random fill from memseed. */
void status_set_memory(bool memfill_set, uint8_t memfill, uint32_t memseed);

/* A script stopped the program, which has no exit code then, or started one. */
void status_halted(bool halted);

value_t status_value(value_pool_t *pool);

/* The seed is set at once, and a register once the 6502 stands between two
 * instructions: status_pending says that there is one, and status_settle sets it. */
value_status_t status_set(value_pool_t *pool, const expr_part_t *part, const value_t *value);
bool status_pending(void);
void status_settle(void);

#define STATUS_LINE_SIZE 1024
void status_line(char *buf, size_t size);

#endif /* _HOST_SOKOL_CLI_STATUS_H_ */
