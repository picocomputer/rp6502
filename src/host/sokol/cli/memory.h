/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef _HOST_SOKOL_CLI_MEMORY_H_
#define _HOST_SOKOL_CLI_MEMORY_H_

#include "host/sokol/cli/value.h"
#include <stdbool.h>
#include <stdint.h>

/* The values in memory, for expressions. A symbol knows its memory, so what is at it is
 * read there, and one in an overlay that is not loaded is a mistake. */

/* For expr_host_t: what is at a symbol, as its class says. A read has none of the
 * actions that a read of the 6502 has, and neither has a write. */
value_status_t memory_read(value_pool_t *pool, const value_t *symbol, value_t *out);
value_status_t memory_write(value_pool_t *pool, const value_t *symbol, const value_t *value);

/* The same as the 6502 does it, a register doing what it does. In XRAM a write is
 * that of the RIA. */
value_status_t memory_load(value_pool_t *pool, const value_t *symbol, value_t *out);
value_status_t memory_store(value_pool_t *pool, const value_t *symbol, const value_t *value);

/* Where code is. overlay is the one that it is in, or OVERLAY_NONE. */
value_status_t memory_code(value_pool_t *pool, const value_t *v, uint16_t *addr, int *overlay);

/* A byte as a read finds it. False where nothing answers. */
bool memory_peek(bool xram, uint16_t addr, uint8_t *out);

#endif /* _HOST_SOKOL_CLI_MEMORY_H_ */
