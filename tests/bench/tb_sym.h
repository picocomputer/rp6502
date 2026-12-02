/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _TESTS_BENCH_TB_SYM_H_
#define _TESTS_BENCH_TB_SYM_H_

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The value of <name> in the .sym file that tests/lib's assembler writes
 * beside the ROM <rom>: a label's address, or a whole number of the
 * generator. A ROM and its .sym are made together at build time, so a
 * missing file or name is a broken build and ends the executable. */
static uint32_t tb_sym(const char *rom, const char *name)
{
    char path[1024];
    size_t n = strlen(rom);
    const char ext[] = ".rp6502";
    if (n < sizeof ext - 1 || strcmp(rom + n - (sizeof ext - 1), ext) ||
        n - (sizeof ext - 1) + sizeof ".sym" > sizeof path)
    {
        fprintf(stderr, "tb_sym: %s is not a .rp6502 ROM\n", rom);
        exit(1);
    }
    memcpy(path, rom, n - (sizeof ext - 1));
    strcpy(path + n - (sizeof ext - 1), ".sym");
    FILE *f = fopen(path, "r");
    if (!f)
    {
        fprintf(stderr, "tb_sym: no %s\n", path);
        exit(1);
    }
    char line[256], have[128], kind[32];
    long value;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "%127s %31s %li", have, kind, &value) == 3 &&
            !strcmp(have, name))
        {
            fclose(f);
            return (uint32_t)value;
        }
    fclose(f);
    fprintf(stderr, "tb_sym: no %s in %s\n", name, path);
    exit(1);
}

#endif /* _TESTS_BENCH_TB_SYM_H_ */
