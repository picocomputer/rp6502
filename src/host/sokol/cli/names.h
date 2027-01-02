/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef _HOST_SOKOL_CLI_NAMES_H_
#define _HOST_SOKOL_CLI_NAMES_H_

#include "core/dap/program.h"
#include "host/sokol/cli/value.h"

/* What a name of the program is for an expression: a symbol, a class or a number. */
value_t names_value(value_pool_t *pool, const program_value_t *found, const char *name, size_t len);

/* RAM and XRAM, which are as long as they can be and are in any program. False for another
 * name. */
bool names_memory(value_pool_t *pool, const char *name, size_t len, value_t *out);

/* For expr_host_t. */
value_status_t names_lookup(value_pool_t *pool, const char *name, size_t len, bool size, value_t *out);

/* A symbol as its source declares it, with what is there and where, or a class with its
 * size. NULL for any other value. */
const char *names_declared(value_pool_t *pool, const value_t *v);

#endif /* _HOST_SOKOL_CLI_NAMES_H_ */
