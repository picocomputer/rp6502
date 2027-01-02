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

#ifdef __cplusplus
extern "C"
{
#endif

/* What a name of the program is for an expression: a symbol, a class or a number. */
value_t names_value(value_pool_t *pool, const program_value_t *found, const char *name, size_t len);

/* RAM and XRAM, which are as long as they can be and are in any program. False for another
 * name. */
bool names_memory(value_pool_t *pool, const char *name, size_t len, value_t *out);

/* For expr_host_t. */
value_status_t names_lookup(value_pool_t *pool, const char *name, size_t len, bool size, value_t *out);

/* A symbol or a class as Python shows an object: Symbol(name="score", address=0x0002,
 * value=uint16(5)). NULL for any other value. named is whether the name is in it, and few
 * cuts long lists short. */
const char *names_shown(value_pool_t *pool, const value_t *v, bool named, bool few);

/* What is at a symbol, as its class makes it: Player(120, 200). NULL when it cannot be
 * read or has no class. */
const char *names_contents(value_pool_t *pool, const value_t *v, bool few);

#ifdef __cplusplus
}
#endif

#endif /* _HOST_SOKOL_CLI_NAMES_H_ */
