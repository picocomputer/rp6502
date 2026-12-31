/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "host/sokol/cli/capture.h"
#include "core/str/oem.h"
#include <string.h>
#include <unistd.h>

#define CAPTURE_SIZE 65536
#define CAPTURE_KEEP 4096

static struct
{
    char buf[CAPTURE_SIZE];
    size_t len;
    size_t found; /* the end of what an expression found, or 0 */
} capture[CAPTURE_COUNT];

static bool capture_stderr_midline;

static void capture_put(capture_stream_t stream, const char *buf, int len)
{
    char *const text = capture[stream].buf;
    size_t *const used = &capture[stream].len;
    for (int i = 0; i < len; i++)
    {
        char utf8[3];
        const size_t n = (size_t)oem_to_utf8_char((unsigned char)buf[i], utf8);
        if (*used + n > CAPTURE_SIZE)
        {
            /* The newest CAPTURE_KEEP bytes are kept so that a text that was
             * printed in part can still be found, starting on a whole
             * character. */
            size_t from = *used - CAPTURE_KEEP;
            while (((unsigned char)text[from] & 0xC0) == 0x80)
                from++;
            memmove(text, text + from, *used - from);
            *used -= from;
        }
        memcpy(text + *used, utf8, n);
        *used += n;
    }
}

void capture_clear(void)
{
    for (int i = 0; i < CAPTURE_COUNT; i++)
        capture_drop((capture_stream_t)i);
    capture_stderr_midline = false;
}

void capture_std(int fd, const char *buf, int len)
{
    if (fd == STDOUT_FILENO)
        capture_put(CAPTURE_STDOUT, buf, len);
    if (fd != STDERR_FILENO)
        return;
    if (len)
        capture_stderr_midline = buf[len - 1] != '\n';
    capture_put(CAPTURE_STDERR, buf, len);
}

void capture_console(const char *buf, int len) { capture_put(CAPTURE_CONSOLE, buf, len); }

capture_stream_t capture_stream(const char *name, size_t len)
{
    static const char *const names[] = {"stdout", "stderr", "console"};
    int i = 0;
    while (i < CAPTURE_COUNT && (strlen(names[i]) != len || memcmp(names[i], name, len)))
        i++;
    return (capture_stream_t)i;
}

value_t capture_text(capture_stream_t stream) { return value_text(capture[stream].buf, capture[stream].len); }

void capture_drop(capture_stream_t stream) { capture[stream].len = 0; }

bool capture_holds(const value_t *text)
{
    for (int i = 0; i < CAPTURE_COUNT; i++)
        if (text->text >= capture[i].buf && text->text <= capture[i].buf + capture[i].len)
            return true;
    return false;
}

void capture_expect(void)
{
    for (int i = 0; i < CAPTURE_COUNT; i++)
        capture[i].found = 0;
}

void capture_found(const char *end)
{
    for (int i = 0; i < CAPTURE_COUNT; i++)
        if (end > capture[i].buf + capture[i].found && end <= capture[i].buf + capture[i].len)
            capture[i].found = (size_t)(end - capture[i].buf);
}

void capture_use(void)
{
    for (int i = 0; i < CAPTURE_COUNT; i++)
    {
        capture[i].len -= capture[i].found;
        memmove(capture[i].buf, capture[i].buf + capture[i].found, capture[i].len);
        capture[i].found = 0;
    }
}

bool capture_midline(void) { return capture_stderr_midline; }
