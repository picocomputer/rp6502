/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_SOKOL_CLI_HELP_H_
#define _HOST_SOKOL_CLI_HELP_H_

#include <stdio.h>

/* What the script language says of itself: of a word that begins the text, as run,
 * gamepad[0] or status, or of all of it when there is none. NULL when there is no such
 * word. */
const char *help_about(const char *text);

/* All of it, for --help. */
void help_print(FILE *out);

#endif /* _HOST_SOKOL_CLI_HELP_H_ */
