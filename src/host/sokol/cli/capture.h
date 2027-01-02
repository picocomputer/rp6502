/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef _HOST_SOKOL_CLI_CAPTURE_H_
#define _HOST_SOKOL_CLI_CAPTURE_H_

#include "host/sokol/cli/value.h"
#include <stdbool.h>
#include <stddef.h>

/* What the program printed and nothing has used yet, in UTF-8. stdout and stderr are
 * the bytes that it wrote. console is what reaches the screen: those bytes with the CR
 * that the console puts before each newline, the line editor's echo of typed text, and
 * the system's own messages. */
typedef enum
{
    CAPTURE_STDOUT,
    CAPTURE_STDERR,
    CAPTURE_CONSOLE,
    CAPTURE_COUNT,
} capture_stream_t;

void capture_clear(void);

/* For the taps of core/com/manifold.h. */
void capture_std(int fd, const char *buf, int len);
void capture_console(const char *buf, int len);

/* The stream with a name, or CAPTURE_COUNT. */
capture_stream_t capture_stream(const char *name, size_t len);

/* What nothing has used, which stays where it is until something is printed or used. */
value_t capture_text(capture_stream_t stream);
void capture_drop(capture_stream_t stream);
bool capture_holds(const value_t *text); /* the text is part of a stream */

/* An expression found a text that ends there. If it was in a stream, capture_use uses
 * up everything to that end. capture_expect forgets what was found. */
void capture_expect(void);
void capture_found(const char *end);
void capture_use(void);

/* Whether the program's stderr stopped partway through a line. */
bool capture_midline(void);

#endif /* _HOST_SOKOL_CLI_CAPTURE_H_ */
