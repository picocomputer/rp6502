/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef _HOST_SOKOL_CLI_NAMES_H_
#define _HOST_SOKOL_CLI_NAMES_H_

#include "host/sokol/cli/value.h"

/* All that is known about a name of the program: a hash with its address, its type and
 * its value, or the number of a #define. */
value_status_t names_describe(value_pool_t *pool, const char *name, size_t len, value_t *out);

#endif /* _HOST_SOKOL_CLI_NAMES_H_ */
