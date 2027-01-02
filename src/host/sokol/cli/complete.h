/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef _HOST_SOKOL_CLI_COMPLETE_H_
#define _HOST_SOKOL_CLI_COMPLETE_H_

#include "host/sokol/cli/value.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

typedef enum
{
    COMPLETE_COMMAND,
    COMPLETE_FUNCTION,
    COMPLETE_CLASS,
    COMPLETE_SYMBOL,
    COMPLETE_FIELD,
} complete_kind_t;

/* What can end a line of the script language that is typed as far as text: a command at its
 * start, a name or a function, or after a dot what is in the thing before it. give gets each,
 * and some twice. Returns how many characters at the end of text are the beginning of it.
 * Call with the machine held. */
typedef void (*complete_give_t)(void *user, complete_kind_t kind, const char *name, size_t len);
size_t complete(value_pool_t *pool, const char *text, size_t len, complete_give_t give, void *user);

#ifdef __cplusplus
}
#endif

#endif /* _HOST_SOKOL_CLI_COMPLETE_H_ */
