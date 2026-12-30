/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "tb_sym.h"
#include "core/dap/dwarf_info.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint32_t tb_sym(const char *rom, const char *name)
{
    char path[1024];
    const char *dot = strrchr(rom, '.');
    snprintf(path, sizeof path, "%.*s.elf", (int)(dot ? dot - rom : (long)strlen(rom)), rom);
    elf_image im;
    if (!elf_open(path, &im))
    {
        fprintf(stderr, "tb_sym: no %s\n", path);
        exit(1);
    }
    overlays_t overlays;
    overlays_load(&overlays, &im);
    dwarf_info_t *info = dwarf_info_load(&im, &overlays);
    int count;
    const dwarf_name_t *names = dwarf_info_names(info, &count);
    int found = 0;
    while (found < count && strcmp(names[found].name, name))
        found++;
    if (found == count)
    {
        fprintf(stderr, "tb_sym: no %s in %s\n", name, path);
        exit(1);
    }
    uint32_t value = (uint32_t)names[found].value;
    dwarf_info_free(info);
    overlays_free(&overlays);
    elf_close(&im);
    return value;
}
