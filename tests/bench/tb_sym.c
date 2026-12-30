/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "tb_sym.h"
#include "core/dap/dwarf_info.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The name <text>, or the member that the parts after its dots lead to. */
static bool leads_to(const dwarf_name_t *n, const char *text, uint32_t *value)
{
    size_t len = strcspn(text, ".");
    if (strncmp(n->name, text, len) || n->name[len])
        return false;
    *value = (uint32_t)n->value;
    const dtype_t *type = n->type;
    while (*(text += len))
    {
        len = strcspn(++text, ".");
        const dtype_t *next = NULL;
        for (int i = 0; type && !next && i < dwarf_type_member_count(type); i++)
        {
            const char *name;
            uint32_t offset;
            if (!dwarf_type_member(type, i, &name, &offset, &next) ||
                strncmp(name, text, len) || name[len])
                next = NULL;
            else
                *value += offset;
        }
        if (!next)
            return false;
        type = next;
    }
    return true;
}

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
    uint32_t value = 0;
    while (found < count && !leads_to(&names[found], name, &value))
        found++;
    if (found == count)
    {
        fprintf(stderr, "tb_sym: no %s in %s\n", name, path);
        exit(1);
    }
    dwarf_info_free(info);
    overlays_free(&overlays);
    elf_close(&im);
    return value;
}
