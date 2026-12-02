/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _BENCH_CORPUS_H_
#define _BENCH_CORPUS_H_

/* The video corpus's manifest, which vidmodes.py writes from
 * tests/cpu/vga/fixtures.txt: a line per ROM, its name, its canvas's width
 * and height, the CRC of the frame the C renderer draws for it ("-" until
 * blessed), and how the tests read it, as words:
 *   ref=<rom>     the frame is that ROM's, pixel for pixel;
 *   pointer=x,y   the CRC is of the frame with the pointer at x,y;
 *   smooth=n,f    the CRC is of a smooth scroll's n pictures, f frames each,
 *                 and the one it lands on;
 *   after=n       the frame settles only n frames after the boot;
 *   vsync=n       the scanline the vsync pulse comes on, in lines of timing;
 *   rtl           tb_vga draws it against the C renderer;
 *   machine       the machine draws it on the fabric too. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct
{
    char name[64];
    int width, height;
    bool blessed;
    uint32_t crc;
    char how[192]; /* the words after the CRC, space separated */
} corpus_row_t;

/* The next row of the manifest f, false at its end. */
static inline bool corpus_next(FILE *f, corpus_row_t *row)
{
    char line[512], crc[16];
    while (fgets(line, sizeof line, f))
    {
        int at = 0;
        if (sscanf(line, "%63s %d %d %15s %n", row->name, &row->width,
                   &row->height, crc, &at) < 4)
            continue;
        row->blessed = strcmp(crc, "-") != 0;
        row->crc = (uint32_t)strtoul(crc, NULL, 16);
        snprintf(row->how, sizeof row->how, "%s", line + at);
        row->how[strcspn(row->how, "\r\n")] = 0;
        return true;
    }
    return false;
}

static inline FILE *corpus_open(void)
{
    return fopen(ROMS_DIR "/manifest.txt", "r");
}

static inline bool corpus_find(const char *name, corpus_row_t *row)
{
    FILE *f = corpus_open();
    if (!f)
        return false;
    bool found = false;
    while (!found && corpus_next(f, row))
        found = !strcmp(row->name, name);
    fclose(f);
    return found;
}

static inline bool corpus_size(const char *name, int *width, int *height)
{
    corpus_row_t row;
    if (!corpus_find(name, &row))
        return false;
    *width = row.width;
    *height = row.height;
    return true;
}

/* The value of a word of how, such as "ref" in "ref=mode3_dbl_1bpp_ref",
 * or "" for a word with no value; NULL when how has no such word. */
static inline const char *corpus_how(const corpus_row_t *row, const char *word,
                                     char *value, size_t size)
{
    const size_t n = strlen(word);
    for (const char *p = row->how; *p;)
    {
        const size_t len = strcspn(p, " ");
        if (len >= n && !strncmp(p, word, n) && (len == n || p[n] == '='))
        {
            const size_t v = len == n ? 0 : len - n - 1;
            snprintf(value, size, "%.*s", (int)v, len == n ? "" : p + n + 1);
            return value;
        }
        p += len;
        while (*p == ' ')
            p++;
    }
    return NULL;
}

#endif /* _BENCH_CORPUS_H_ */
