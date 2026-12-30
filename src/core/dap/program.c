/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/dap/program.h"
#include "core/dap/prof.h"
#include "core/sys/sst.h"
#include "core/sys/xram.h"
#include "core/wdc/sram.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned program_opened;

static struct
{
    overlays_t overlays;
    dwarf_info_t *info;
    dwarf_line_t *lines;
    dwarf_frame_t *frames;
} program;

/* What a lookup is written as, and what a name lacks for it. */
static const char *const program_forms[] = {"", "address", "define", "sizeof", "countof", ""};
static const char *const program_lacks[] = {"", "is a #define", "is not a #define",
                                            "has no size", "is not an array", ""};

/* The host's, so the savestate carries none of it. */
#define PROGRAM_SST(X)          \
    X(SKIP, program)            \
    X(SKIP, program_opened)     \
    X(SKIP, program_forms)      \
    X(SKIP, program_lacks)
SST_TABLE(program, PROGRAM_SST)

const dwarf_info_t *program_info(void) { return program.info; }
const dwarf_line_t *program_lines(void) { return program.lines; }
const dwarf_frame_t *program_frames(void) { return program.frames; }
const overlays_t *program_overlays(void) { return &program.overlays; }

unsigned program_generation(void) { return program_opened; }

void program_close(void)
{
    program_opened++;
    dwarf_frame_free(program.frames);
    dwarf_line_free(program.lines);
    dwarf_info_free(program.info);
    overlays_free(&program.overlays);
    memset(&program, 0, sizeof program);
    prof_program();
}

static int line_owner(void *user, uint32_t offset, bool *zero_is_gone)
{
    return dwarf_info_line_owner(user, offset, zero_is_gone);
}

bool program_open(const char *elf_path)
{
    program_close();
    elf_image im;
    if (!elf_open(elf_path, &im))
        return false;
    overlays_load(&program.overlays, &im);
    program.info = dwarf_info_load(&im, &program.overlays);
    program.lines = dwarf_line_load(&im, &program.overlays, line_owner, program.info);
    program.frames = dwarf_frame_load(&im, &program.overlays);
    elf_close(&im);
    prof_program();
    return true;
}

bool program_open_beside(const char *rom_path)
{
    size_t len = strlen(rom_path);
    const char *dot = strrchr(rom_path, '.');
    if (dot && !strpbrk(dot, "/\\"))
        len = (size_t)(dot - rom_path);
    char *path = malloc(len + sizeof ".elf");
    if (!path)
        return false;
    memcpy(path, rom_path, len);
    strcpy(path + len, ".elf");
    bool ok = program_open(path);
    free(path);
    return ok;
}

void program_look(void)
{
    overlays_look(&program.overlays, sram, (const uint8_t *)xram);
}

void program_look_at(uint16_t pc)
{
    overlays_look_at(&program.overlays, pc, sram, (const uint8_t *)xram);
}

/* Whether s, which can be NULL, is the text. */
static bool same(const char *s, const char *text, size_t len)
{
    return s && !strncmp(s, text, len) && !s[len];
}

/* The first of the names, which are sorted, and how many there are. */
static const dwarf_name_t *names_of(const char *text, size_t len, int *count)
{
    int n;
    const dwarf_name_t *names = dwarf_info_names(program.info, &n);
    int lo = 0, hi = n;
    while (lo < hi)
    {
        int mid = (lo + hi) / 2;
        int c = strncmp(names[mid].name, text, len);
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    *count = 0;
    while (lo + *count < n && same(names[lo + *count].name, text, len))
        ++*count;
    return names + lo;
}

/* A name as a lookup reads it. size and count are 0 when it has none. */
typedef struct
{
    const dwarf_name_t *of;
    int64_t value;
    bool define;
    bool has_value;
    uint32_t size, count;
    const dtype_t *type;
    uint32_t offset;
} found_t;

static found_t whole(const dwarf_name_t *n)
{
    found_t f = {.of = n, .value = n->value, .define = n->kind == DWARF_NAME_DEFINE,
                 .has_value = n->has_value};
    f.type = n->type;
    if (n->type)
    {
        f.count = dwarf_type_count(n->type);
        bool open = dwarf_type_kind(n->type) == DW_KIND_ARRAY && !f.count;
        f.size = open ? 0 : dwarf_type_size(n->type);
    }
    else
        f.size = n->size;
    return f;
}

/* What the parts after a . lead to: "pos.x" of a variable, or of a struct, where
 * the value is the offset. */
static bool part_of(const dwarf_name_t *n, const char *parts, const char *end, found_t *out)
{
    const dtype_t *type = n->type;
    uint32_t offset = 0;
    if (!type)
        return false;
    for (const char *part = parts; part <= end;)
    {
        const char *dot = memchr(part, '.', (size_t)(end - part));
        size_t len = (size_t)((dot ? dot : end) - part);
        const dtype_t *in = type;
        if (dwarf_type_kind(in) == DW_KIND_ARRAY) /* the first one has the names */
            in = dwarf_type_element(in, NULL);
        const dtype_t *next;
        uint32_t in_it;
        if (!dwarf_type_find(in, part, len, &in_it, &next))
        {
            if (dot || len != 4 || memcmp(part, "size", 4) || !dwarf_type_size(type))
                return false;
            *out = (found_t){.of = n, .value = dwarf_type_size(type), .define = true, .has_value = true};
            return true;
        }
        type = next;
        offset += in_it;
        part += len + 1;
    }
    const bool define = n->kind == DWARF_NAME_TYPE;
    uint16_t addr = 0;
    const bool there = dwarf_place_at(&n->place, offset, dwarf_type_extent(type), &addr);
    *out = (found_t){
        .of = n, .value = define ? offset : addr, .define = define, .has_value = define || there,
        .size = dwarf_type_size(type), .count = dwarf_type_count(type),
        .type = define ? NULL : type, .offset = offset};
    return true;
}

#define FOUND_MAX 64

/* All that a name can mean, but not the structs, which are only for their parts
 * and then after a variable of the same name. */
static int find(const char *name, size_t len, found_t *out)
{
    int n, kept = 0;
    const dwarf_name_t *names = names_of(name, len, &n);
    for (int i = 0; i < n && kept < FOUND_MAX; i++)
        if (names[i].kind != DWARF_NAME_TYPE)
            out[kept++] = whole(&names[i]);
    if (kept)
        return kept;
    for (const char *dot = name; (dot = memchr(dot, '.', (size_t)(name + len - dot))); dot++)
    {
        names = names_of(name, (size_t)(dot - name), &n);
        for (int structs = 0; structs < 2 && !kept; structs++)
            for (int i = 0; i < n && kept < FOUND_MAX; i++)
                if ((names[i].kind == DWARF_NAME_TYPE) == structs)
                    kept += part_of(&names[i], dot + 1, name + len, &out[kept]);
        if (n)
            return kept;
    }
    return 0;
}

bool program_look_up(program_form_t form, const char *text, size_t len,
                     program_value_t *out, char *why, size_t why_size)
{
    const char *name = text, *path = NULL;
    size_t path_len = 0;
    for (size_t i = len; i--;)
        if (text[i] == '/')
        {
            path = text;
            path_len = i;
            name = text + i + 1;
            break;
        }
    int name_len = (int)(len - (size_t)(name - text));
    /* A refusal starts with what was asked, unless that is the name. */
    char asked[256] = "";
    if (*program_forms[form])
        snprintf(asked, sizeof asked, "%s(%.*s): ", program_forms[form], (int)len, text);
    else if (path)
        snprintf(asked, sizeof asked, "%.*s: ", (int)len, text);

    found_t found[FOUND_MAX];
    int n = find(name, (size_t)name_len, found), kept = 0;
    if (path)
    {
        /* The names of the file, or those of the whole program, or the only one. */
        bool own = false, shared = false;
        for (int i = 0; i < n; i++)
        {
            own = own || same(found[i].of->path, path, path_len);
            shared = shared || !found[i].of->path;
        }
        int all = n;
        for (int i = 0; i < all; i++)
            if (own ? same(found[i].of->path, path, path_len)
                    : shared ? !found[i].of->path : all == 1)
                found[kept++] = found[i];
        n = kept;
    }
    if (!n)
    {
        snprintf(why, why_size, "unknown name '%.*s'", (int)len, text);
        return false;
    }
    kept = 0;
    for (int i = 0; i < n; i++)
        if (!*program_forms[form] || found[i].define == (form == PROGRAM_DEFINE))
            found[kept++] = found[i];

    int missing = 0;
    bool agree = true, split = false;
    int64_t first = 0;
    const found_t *from = NULL;
    for (int i = 0; i < kept; i++)
    {
        const found_t *f = &found[i];
        bool has = form == PROGRAM_SIZEOF ? f->size > 0
                   : form == PROGRAM_COUNTOF ? f->count > 0
                   : f->has_value || (form == PROGRAM_NAME && f->of->place.count);
        int64_t value = form == PROGRAM_SIZEOF ? f->size : form == PROGRAM_COUNTOF ? f->count : f->value;
        if (!has)
        {
            missing++;
            split = split || f->of->place.count;
        }
        else if (!from)
        {
            first = value;
            from = f;
        }
        else if (value != first)
            agree = false;
    }
    bool measure = form == PROGRAM_SIZEOF || form == PROGRAM_COUNTOF;
    if (!kept || (measure && missing == kept))
        snprintf(why, why_size, "%s%.*s %s", asked, name_len, name, program_lacks[form]);
    else if (missing == kept)
        snprintf(why, why_size, "%s%.*s is not in %s", asked, name_len, name,
                 split ? "memory as it is declared" : "the linked program");
    else if (!missing && agree)
    {
        *out = (program_value_t){
            .value = first, .address = !measure && !from->define && !from->of->number,
            .xram = from->of->xram, .overlay = from->of->overlay,
            .has_value = from->has_value, .define = from->define, .function = from->of->function,
            .type = from->type, .size = from->size, .place = from->of->place, .offset = from->offset};
        return true;
    }
    else
    {
        /* The paths that pick each one. */
        size_t at = (size_t)snprintf(why, why_size, "ambiguous name '%.*s'", (int)len, text);
        const char *last = NULL, *sep = ": ";
        for (int i = 0; i < kept && at < why_size; i++)
        {
            const char *p = found[i].of->path;
            if (!p || (last && !strcmp(last, p)))
                continue;
            at += (size_t)snprintf(why + at, why_size - at, "%s%s/%.*s", sep, p, name_len, name);
            last = p;
            sep = " ";
        }
    }
    return false;
}
