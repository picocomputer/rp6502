/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef _HOST_SOKOL_CLI_NAMES_H_
#define _HOST_SOKOL_CLI_NAMES_H_

#include "host/sokol/cli/expr.h"

/* All that is known about a name of the program: a hash with its address, its size, its
 * type, its value and its overlay, or the number of a constant. */
value_status_t names_describe(value_pool_t *pool, const char *name, size_t len, value_t *out);

/* For expr_host_t: one of those, or the length of an array. The value of a number in an
 * overlay that is not loaded is a mistake, as is that of something without a type. That
 * of a segment, a region or an overlay is None. */
value_status_t names_lookup(value_pool_t *pool, expr_form_t form, const char *name, size_t len, value_t *out,
                            expr_origin_t *origin);

/* val(name) = value. Nothing is written unless all of it can be. */
value_status_t names_assign(value_pool_t *pool, const char *name, size_t len, const value_t *value);

#endif /* _HOST_SOKOL_CLI_NAMES_H_ */
