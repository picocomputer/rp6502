/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef _HOST_SOKOL_CLI_PLACE_H_
#define _HOST_SOKOL_CLI_PLACE_H_

#include "core/dap/dbg.h"
#include <stddef.h>

/* For dbg_places: the text is an expression of the script language, with its rules
 * for where an address is. It is worked out here and now, so it cannot read memory
 * or a name of the machine. */
int place_typed(const char *text, dbg_place_t *out, int max, char *why, size_t why_size);

#endif /* _HOST_SOKOL_CLI_PLACE_H_ */
