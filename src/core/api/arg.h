/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _CORE_API_ARG_H_
#define _CORE_API_ARG_H_

#include "core/sys/sst.h"
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

void arg_clear(void);

/* ARGV data with no strings is ARG_SIZE_EMPTY bytes, the zero that ends its
 * offset table. arg_size_append is its size once arg_append adds str, which
 * fits while it is at most XSTACK_SIZE, so a caller can size data before it
 * writes any. */
#define ARG_SIZE_EMPTY 2
size_t arg_size_append(size_t size, const char *str);
bool arg_append(const char *str);
bool arg_replace(uint16_t idx, const char *str);
const char *arg_index(uint16_t idx);

uint16_t arg_push_xstack(void);
/* argv[0] of the ARGV data on the XSTACK, where it lies there, when the
 * layout is valid, it has at least one string, and the first is at most
 * first_max bytes, or NULL. The arguments and the XSTACK are left as they
 * are, so a caller can refuse the request for what argv[0] names.
 * arg_take_xstack then takes the data that was accepted as the arguments,
 * and empties the XSTACK. */
const char *arg_peek_xstack(uint16_t first_max);
void arg_take_xstack(void);

/* The whole buffer, as it is. After a failed load, proc_chain_reset of
 * core/api/proc.h, the CHAN row's RESET, empties it. */
extern const sst_table_t arg_sst;

#define ARG_DRIVER DRIVER(                                  \
    SST("ARG_", arg))

#endif /* _CORE_API_ARG_H_ */
