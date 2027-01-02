/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/dap/program.h"
#include "core/dap/dbg.h"
#include "core/dap/prof.h"
#include "core/sys/sst.h"
#include "core/sys/xram.h"
#include "core/wdc/sram.h"
#include "osal/os.h"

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
    char *path;
} program;

/* What program_where reads: the symbol at each address and the sections, as
 * of one program and one set of loaded overlays. */
#define WHERE_SECTIONS 256
static struct
{
    const dwarf_name_t **at; /* by address of RAM, then of XRAM */
    dwarf_section_t sections[WHERE_SECTIONS];
    int nsections;
    int16_t section_at[2][0x10000]; /* the section that an address of RAM, or of XRAM, is in now, or -1 */
    unsigned opened;
    uint32_t loaded;
    bool built;
} where;

/* What a name lacks for a lookup. */
static const char *const program_lacks[] = {"", "has no size", "has no len()", "is a constant", ""};

/* The host's, so the savestate carries none of it. */
#define PROGRAM_SST(X)          \
    X(SKIP, program)            \
    X(SKIP, program_opened)     \
    X(SKIP, where)              \
    X(SKIP, program_lacks)
SST_TABLE(program, PROGRAM_SST)

bool program_rp6asm(void) { return dwarf_info_rp6asm(program.info); }

const dwarf_info_t *program_info(void) { return program.info; }
const dwarf_line_t *program_lines(void) { return program.lines; }
const dwarf_frame_t *program_frames(void) { return program.frames; }
const overlays_t *program_overlays(void) { return &program.overlays; }
const char *program_path(void) { return program.path; }

unsigned program_generation(void) { return program_opened; }

void program_close(void)
{
    program_opened++;
    dwarf_frame_free(program.frames);
    dwarf_line_free(program.lines);
    dwarf_info_free(program.info);
    overlays_free(&program.overlays);
    free(program.path);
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
    const bool ok = elf_open(elf_path, &im);
    if (ok)
    {
        overlays_load(&program.overlays, &im);
        program.info = dwarf_info_load(&im, &program.overlays);
        program.lines = dwarf_line_load(&im, &program.overlays, line_owner, program.info);
        program.frames = dwarf_frame_load(&im, &program.overlays);
        elf_close(&im);
        program.path = strdup(elf_path);
        prof_program();
    }
    /* Without a file, what was made from a symbol or a line has no place. */
    dbg_program_opened();
    return ok;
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

static bool is_file(const char *path)
{
    FILE *f = os_fopen(path, "rb");
    if (f)
        fclose(f);
    return f != NULL;
}

/* Whether path gets the part of a name from each directory that the ELF file
 * is in, from its own up, and one of them is a file. The path of the ELF file
 * may be one from the current directory. */
static bool source_from_elf(const char *part, char *path, size_t size)
{
    char dir[1024];
    size_t len = program.path ? strlen(program.path) : 0;
    while (len && program.path[len - 1] != '/' && program.path[len - 1] != '\\')
        len--;
    if (!program.path || len > sizeof dir - 32)
        return false;
    if (len)
        snprintf(dir, sizeof dir, "%.*s", (int)len - 1, program.path);
    else
        strcpy(dir, ".");
    for (int up = 0; up < 6; up++)
    {
        if (up)
        {
            char *name = dir + strlen(dir);
            while (name > dir && name[-1] != '/' && name[-1] != '\\')
                name--;
            if (!*name || name[strlen(name) - 1] == ':')
                return false; /* the root, or a drive, has nothing above it */
            if (!strcmp(name, ".") || !strcmp(name, ".."))
            {
                if (strlen(dir) + sizeof "/.." > sizeof dir)
                    return false;
                strcat(dir, "/..");
            }
            else if (name == dir)
                strcpy(dir, ".");
            else
                name[-1] = 0;
        }
        if ((size_t)snprintf(path, size, "%s/%s", dir, part) < size && is_file(path))
            return true;
    }
    return false;
}

bool program_source(const char *file, char *path, size_t size)
{
    if (is_file(file))
    {
        snprintf(path, size, "%s", file);
        return true;
    }
    const char *dirs[64];
    int ndirs = dwarf_line_dirs(program.lines, dirs, 64);
    for (int i = 0; i < ndirs; i++)
    {
        size_t n = strlen(dirs[i]);
        if (!strncmp(file, dirs[i], n) && file[n] == '/' && source_from_elf(file + n + 1, path, size))
            return true;
    }
    bool whole = file[0] == '/' || file[0] == '\\' || (file[0] && file[1] == ':');
    if (!whole && source_from_elf(file, path, size))
        return true;
    snprintf(path, size, "%s", file);
    return false;
}

bool program_source_changed(const char *file)
{
    char path[1024];
    int64_t source, elf;
    return program_source(file, path, sizeof path) && os_file_time(path, &source) &&
           os_file_time(program.path, &elf) && source > elf;
}

void program_look(void)
{
    overlays_look(&program.overlays, sram, (const uint8_t *)xram);
}

void program_look_timed(uint64_t (*clock)(void))
{
    overlays_look_timed(&program.overlays, sram, (const uint8_t *)xram, clock);
}

void program_look_reported(void)
{
    overlays_look_reported(&program.overlays, sram, (const uint8_t *)xram);
}

void program_look_at(uint16_t pc)
{
    overlays_look_at(&program.overlays, pc, sram, (const uint8_t *)xram);
}

/* Which overlays are loaded, as one number. */
static uint32_t where_loaded(void)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < program.overlays.count; i++)
        h = (h ^ (uint32_t)program.overlays.at[i].loaded) * 16777619u;
    return h;
}

/* Whether a name is one that the tools made for a segment, a region or an
 * overlay and not a place in the source. */
static bool where_made(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (dot && !strcmp(dot, ".end"))
        return true;
    for (int i = 0; i < where.nsections; i++)
        if (!strcmp(name, where.sections[i].name) ||
            (where.sections[i].region && !strcmp(name, where.sections[i].region)))
            return true;
    for (int i = 0; i < program.overlays.count; i++)
        if (!strcmp(name, program.overlays.at[i].name))
            return true;
    for (int i = 0; i < program.overlays.nregions; i++)
        if (!strcmp(name, program.overlays.regions[i].name))
            return true;
    return false;
}

/* The bytes of a name: what the symbol table says, or its type. 0 when it is
 * not known. */
static uint32_t where_size(const dwarf_name_t *name)
{
    return name->size ? name->size : name->type ? dwarf_type_size(name->type) : 0;
}

static int where_rank(const dwarf_name_t *name)
{
    return name->function ? 4 : name->type && where_size(name) ? 3 : name->size ? 2 : name->name[0] != '_';
}

static void where_build(void)
{
    if (!where.at)
        where.at = malloc(0x20000 * sizeof *where.at);
    where.built = where.at != NULL;
    where.opened = program_opened;
    where.loaded = where_loaded();
    if (!where.built)
        return;
    memset(where.at, 0, 0x20000 * sizeof *where.at);
    where.nsections = dwarf_line_sections(program.lines, where.sections, WHERE_SECTIONS);
    memset(where.section_at, -1, sizeof where.section_at);
    for (int i = 0; i < where.nsections; i++)
    {
        const dwarf_section_t *s = &where.sections[i];
        if (overlays_visible(&program.overlays, s->overlay))
            for (uint32_t a = s->addr; a < 0x10000 && a - s->addr < s->size; a++)
                where.section_at[s->xram][a] = (int16_t)i;
    }
    int n;
    const dwarf_name_t *names = dwarf_info_names(program.info, &n);
    for (int i = 0; i < n; i++)
    {
        const dwarf_name_t *name = &names[i];
        if (name->kind != DWARF_NAME_ADDRESS || !name->has_value || name->number ||
            name->value < 0 || name->value > 0xFFFF || !overlays_visible(&program.overlays, name->overlay) ||
            where_made(name->name))
            continue;
        /* Of two names for an address, the one the source has: a function,
         * then a variable, then what has a size, and last a name of the
         * linker's, such as __data_start. */
        const dwarf_name_t **at = &where.at[name->value + (name->xram ? 0x10000 : 0)];
        if (!*at || where_rank(name) > where_rank(*at))
            *at = name;
    }
}

/* The overlay with a block that a name is in, by its path, or OVERLAY_NONE. */
static int where_block(const char *name)
{
    int block = OVERLAY_NONE;
    size_t most = 0;
    for (int i = 0; i < program.overlays.count; i++)
    {
        const size_t len = strlen(program.overlays.at[i].name);
        if (len > most && !strncmp(name, program.overlays.at[i].name, len) && name[len] == '.')
            block = i, most = len;
    }
    return block;
}

const char *program_name_in(int overlay, uint16_t addr)
{
    if (!where.built || where.opened != program_opened || where.loaded != where_loaded())
        where_build();
    int n;
    const dwarf_name_t *names = dwarf_info_names(program.info, &n);
    for (int scope = overlay;; scope = program.overlays.at[scope].parent)
    {
        const dwarf_name_t *best = NULL;
        for (int i = 0; i < n; i++)
        {
            const dwarf_name_t *name = &names[i];
            if (name->kind != DWARF_NAME_ADDRESS || !name->has_value || name->number || name->xram ||
                name->value != addr || where_made(name->name))
                continue;
            if (where_block(name->name) != scope)
                continue;
            if (!best || where_rank(name) > where_rank(best))
                best = name;
        }
        if (best)
            return best->name + (scope < 0 ? 0 : strlen(program.overlays.at[scope].name) + 1);
        if (scope < 0)
            return NULL;
    }
}

/* What the sections and the names say of an address of RAM or of XRAM. */
static void where_in(bool xram, uint16_t addr, program_where_t *out)
{
    memset(out, 0, sizeof *out);
    out->overlay = OVERLAY_NONE;
    if (!where.built || where.opened != program_opened || where.loaded != where_loaded())
        where_build();
    if (!where.built)
        return;
    const dwarf_name_t **at = where.at + (xram ? 0x10000 : 0);
    uint16_t low = 0;
    if (where.section_at[xram][addr] >= 0)
    {
        const dwarf_section_t *s = &where.sections[where.section_at[xram][addr]];
        out->section = s->name;
        out->overlay = s->overlay;
        low = s->addr;
        /* A segment with bytes and room has a section for each run of them. */
        for (; s > where.sections && !strcmp(s[-1].name, s->name) && s[-1].xram == xram && s[-1].addr + s[-1].size == s->addr; s--)
            low = s[-1].addr;
    }
    if (at[addr])
    {
        out->label = at[addr]->name;
        out->size = where_size(at[addr]);
        out->type = at[addr]->type;
        out->decl_file = at[addr]->file;
        out->decl_line = at[addr]->line;
    }
    /* The nearest symbol before it, when its size reaches or is not known and
     * it is in the same section. */
    for (uint32_t a = addr; out->section && a >= low && addr - a < 0x400; a--)
    {
        const dwarf_name_t *name = at[a];
        if (name)
        {
            if (!where_size(name) || addr - a < where_size(name))
            {
                out->base = name->name;
                out->offset = addr - a;
                out->function = name->function;
            }
            break;
        }
        if (!a)
            break;
    }
}

void program_where_xram(uint16_t addr, program_where_t *out)
{
    where_in(true, addr, out);
}

void program_where(uint16_t addr, program_where_t *out)
{
    where_in(false, addr, out);
    if (!where.built)
        return;
    /* A function of assembly can be one by the symbol table alone. A variable
     * among its code is none. */
    if (out->base && !out->function && !where.at[addr - out->offset]->type &&
        dwarf_line_addr_to_func(program.lines, addr))
        out->function = true;
    if (dwarf_line_addr_to_src(program.lines, addr, &out->file, &out->line))
        out->starts = dwarf_line_starts(program.lines, addr);
    else
        out->file = NULL, out->line = 0;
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

#define FOUND_MAX 64

/* A name as a lookup reads it. */
typedef struct
{
    const dwarf_name_t *of;
    int block; /* the overlay that it was found in by the last of its name, or OVERLAY_NONE */
    int64_t value;
    bool define;
    bool has_value;
    bool has_size, has_count;
    uint32_t size, count; /* 0 when it has none */
    const dtype_t *type;
    uint32_t offset;
} found_t;

/* Whether a part of a name of rp6asm.py is bytes of no type, which have no elements. */
static bool untyped(const dwarf_name_t *n, const dtype_t *type)
{
    while (dwarf_type_kind(type) == DW_KIND_ARRAY)
        type = dwarf_type_row(type);
    return n->rp6asm && dwarf_type_only_size(type);
}

static void measure(found_t *f, const dtype_t *type)
{
    f->has_size = dwarf_type_measure(type, &f->size);
    if (!f->has_size)
        f->size = 0;
    f->has_count = dwarf_type_count(type, &f->count) && !untyped(f->of, type);
    if (!f->has_count)
        f->count = 0;
}

static found_t whole(const dwarf_name_t *n)
{
    found_t f = {.of = n, .block = OVERLAY_NONE, .value = n->value, .define = n->kind == DWARF_NAME_DEFINE,
                 .has_value = n->has_value};
    f.type = n->type;
    if (n->type)
        measure(&f, n->type);
    else
    {
        f.size = n->sized ? n->extent : n->size;
        f.has_size = n->sized || n->size;
    }
    return f;
}

/* Why a name was not found, for the first [ ] that leads nowhere, or "". The name
 * begins at text. */
typedef struct
{
    const char *text;
    char why[256];
} lost_t;

/* Takes the [ ] at part, which has a number. type is then that of the element, and
 * offset where it begins. */
static bool element_of(const dwarf_name_t *n, const char **part, const char *end, const dtype_t **type, uint32_t *offset, lost_t *lost)
{
    const char *s = *part + 1;
    const size_t room = lost->why[0] ? 0 : sizeof lost->why;
    if (dwarf_type_kind(*type) != DW_KIND_ARRAY || untyped(n, *type))
    {
        snprintf(lost->why, room, "'%.*s' is not an array", (int)(*part - lost->text), lost->text);
        return false;
    }
    /* One without a count can go on to the end of memory. */
    const uint32_t step = dwarf_type_size(dwarf_type_row(*type));
    uint32_t most;
    const bool counted = dwarf_type_count(*type, &most);
    if (!counted)
        most = step ? 0x10000 / step : 0;
    const bool negative = *s == '-';
    uint64_t index = 0;
    for (s += negative; s < end && *s != ']'; s++)
        index = index > most ? index : index * 10 + (uint64_t)(*s - '0');
    if (negative ? !counted || index > most : index >= most)
    {
        snprintf(lost->why, room, "list index out of range");
        return false;
    }
    *offset += (negative ? most - (uint32_t)index : (uint32_t)index) * step;
    *type = dwarf_type_row(*type);
    *part = s + 1;
    return true;
}

/* What the parts after a name lead to: ".pos.x" and "[1]" of a variable, or of a struct,
 * where the value is the offset. */
static bool part_of(const dwarf_name_t *n, const char *parts, const char *end, found_t *out, lost_t *lost)
{
    const dtype_t *type = n->type;
    uint32_t offset = 0;
    for (const char *part = parts; part < end;)
    {
        if (*part == '[')
        {
            if (!element_of(n, &part, end, &type, &offset, lost))
                return false;
            continue;
        }
        size_t len = 0;
        part++;
        while (part + len < end && part[len] != '.' && part[len] != '[')
            len++;
        const dtype_t *in = type;
        if (dwarf_type_kind(in) == DW_KIND_ARRAY) /* the first one has the names */
            in = dwarf_type_element(in, NULL);
        const dtype_t *next;
        uint32_t in_it;
        if (!dwarf_type_find(in, part, len, &in_it, &next))
            return false;
        type = next;
        offset += in_it;
        part += len;
    }
    const bool define = n->kind == DWARF_NAME_TYPE;
    uint16_t addr = 0;
    const bool there = dwarf_place_at(&n->place, offset, dwarf_type_extent(type), &addr);
    *out = (found_t){
        .of = n, .block = OVERLAY_NONE, .value = define ? offset : addr, .define = define, .has_value = define || there,
        .type = define ? NULL : type, .offset = offset};
    measure(out, type);
    return true;
}

/* All that a whole name can mean. A struct is only for its size and for its parts, and
 * then after a variable of the same name. */
static int find_whole(program_form_t form, const char *name, size_t len, found_t *out, int max, lost_t *lost)
{
    int n, kept = 0;
    const dwarf_name_t *names = names_of(name, len, &n);
    for (int structs = 0; structs <= (form == PROGRAM_SIZE) && !kept; structs++)
        for (int i = 0; i < n && kept < max; i++)
            if ((names[i].kind == DWARF_NAME_TYPE) == structs)
                out[kept++] = whole(&names[i]);
    if (kept)
        return kept;
    for (const char *dot = name; dot < name + len; dot++)
    {
        if (*dot != '.' && *dot != '[')
            continue;
        names = names_of(name, (size_t)(dot - name), &n);
        for (int structs = 0; structs < 2 && !kept; structs++)
            for (int i = 0; i < n && kept < max; i++)
                if ((names[i].kind == DWARF_NAME_TYPE) == structs)
                    kept += part_of(&names[i], dot, name + len, &out[kept], lost);
        /* An overlay is a name too, and what is in it begins with that. */
        if (kept)
            return kept;
    }
    return 0;
}

/* All that a name can mean. A name is a path, as dialect5.LINNUM, and one that
 * is not the whole of any is looked for in each overlay: LINNUM. */
static int find(program_form_t form, const char *name, size_t len, found_t *out, lost_t *lost)
{
    *lost = (lost_t){.text = name};
    int kept = find_whole(form, name, len, out, FOUND_MAX, lost);
    char path[512];
    if (kept)
        return kept;
    for (int i = 0; i < program.overlays.count; i++)
    {
        const int size = snprintf(path, sizeof path, "%s.%.*s", program.overlays.at[i].name, (int)len, name);
        if (size >= (int)sizeof path)
            continue;
        lost->text = path + size - len;
        const int more = find_whole(form, path, (size_t)size, out + kept, FOUND_MAX - kept, lost);
        for (int k = 0; k < more; k++)
            out[kept++].block = i;
    }
    return kept;
}

/* Whether a name of the program is the text, or begins with it and a dot. */
static bool has_whole(const char *text, size_t len)
{
    int n;
    const dwarf_name_t *names = dwarf_info_names(program.info, &n);
    for (int lo = 0, hi = n; lo < hi;)
    {
        const int mid = (lo + hi) / 2, c = strncmp(names[mid].name, text, len);
        if (!c && (!names[mid].name[len] || names[mid].name[len] == '.'))
            return true;
        if (c < 0 || (!c && names[mid].name[len] < '.'))
            lo = mid + 1;
        else
            hi = mid;
    }
    return false;
}

bool program_has(const char *text, size_t len)
{
    char path[512];
    bool has = has_whole(text, len);
    for (int i = 0; i < program.overlays.count && !has; i++)
    {
        const int size = snprintf(path, sizeof path, "%s.%.*s", program.overlays.at[i].name, (int)len, text);
        has = size < (int)sizeof path && has_whole(path, (size_t)size);
    }
    return has;
}

/* Whether an overlay is inside one that is loaded now. */
static bool in_loaded(int overlay)
{
    for (int up = program.overlays.at[overlay].parent; up >= 0; up = program.overlays.at[up].parent)
        if (program.overlays.at[up].loaded)
            return true;
    return false;
}

/* Of the names that were found inside overlays, those of what is loaded now,
 * when there are any, else those of what is inside a loaded one: the group
 * that the loaded dialect has not read yet. */
static int find_loaded(found_t *found, int n)
{
    for (int i = 0; i < n; i++)
        if (found[i].block < 0)
            return n;
    if (n)
        program_look();
    for (int inside = 0; inside < 2; inside++)
    {
        int kept = 0;
        for (int i = 0; i < n; i++)
            if (inside ? in_loaded(found[i].block) : program.overlays.at[found[i].block].loaded)
                found[kept++] = found[i];
        if (kept)
            return kept;
    }
    return n;
}

/* What a name that the assembler made for a part of the memory map is. Only such a name
 * has another one with .end after it. */
static const char *made_of(const found_t *f)
{
    const char *name = f->of->name;
    const size_t len = strlen(name);
    char end[512];
    int n;
    if (!program_rp6asm() || f->define || f->type || f->of->function)
        return NULL;
    names_of(end, (size_t)snprintf(end, sizeof end, "%.500s.end", name), &n);
    if (!n)
        return NULL;
    if (overlays_find(&program.overlays, name, len) != OVERLAY_NONE)
        return "overlay";
    for (int i = 0; i < program.overlays.nregions; i++)
        if (!strcmp(name, program.overlays.regions[i].name))
            return "region";
    return "segment";
}

/* Whether a name has what a lookup asks for. What the assembler made has a size, also with
 * nothing in it. */
static bool has_it(program_form_t form, const found_t *f)
{
    return form == PROGRAM_SIZE ? f->has_size || made_of(f)
           : form == PROGRAM_LEN ? f->has_count
                                 : f->has_value || (form == PROGRAM_NAME && f->of->place.count);
}

bool program_look_up(program_form_t form, const char *text, size_t len,
                     program_value_t *out, char *why, size_t why_size)
{
    found_t found[FOUND_MAX];
    lost_t lost;
    const int n = find_loaded(found, find(form, text, len, found, &lost));
    if (!n)
    {
        if (lost.why[0])
            snprintf(why, why_size, "%s", lost.why);
        else
            snprintf(why, why_size, "symbol '%.*s' is not defined", (int)len, text);
        return false;
    }
    const bool measured = form == PROGRAM_SIZE || form == PROGRAM_LEN;
    int kept = 0;
    for (int i = 0; i < n; i++)
        if (!*program_lacks[form] || !found[i].define || (measured && has_it(form, &found[i])))
            found[kept++] = found[i];

    int missing = 0;
    bool agree = true, split = false;
    int64_t first = 0;
    const found_t *from = NULL;
    for (int i = 0; i < kept; i++)
    {
        const found_t *f = &found[i];
        int64_t value = form == PROGRAM_SIZE ? f->size : form == PROGRAM_LEN ? f->count : f->value;
        if (!has_it(form, f))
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
    if (form == PROGRAM_LEN && missing == kept)
        snprintf(why, why_size, "object of type 'int' %s", program_lacks[form]); /* the address */
    else if (!kept || (measured && missing == kept))
        snprintf(why, why_size, "'%.*s' %s", (int)len, text, program_lacks[form]);
    else if (missing == kept)
        snprintf(why, why_size, "'%.*s' is not in %s", (int)len, text,
                 split ? "memory as it is declared" : "the linked program");
    else if (!missing && agree)
    {
        *out = (program_value_t){
            .value = first, .address = !measured && !from->define && !from->of->number,
            .xram = from->of->xram, .overlay = from->of->overlay,
            .has_value = from->has_value, .define = from->define, .function = from->of->function,
            .type = from->type, .made = made_of(from), .has_size = has_it(PROGRAM_SIZE, from), .size = from->size, .place = from->of->place, .offset = from->offset};
        return true;
    }
    else
    {
        /* Where each one is. */
        size_t at = (size_t)snprintf(why, why_size, "symbol '%.*s' is ambiguous", (int)len, text);
        const char *last = NULL, *sep = ": ";
        for (int i = 0; i < kept && at < why_size; i++)
        {
            const char *p = found[i].of->path;
            if (found[i].block >= 0)
            {
                at += (size_t)snprintf(why + at, why_size - at, "%s%s.%.*s", sep,
                                       program.overlays.at[found[i].block].name, (int)len, text);
                sep = " ";
                continue;
            }
            if (!p || (last && !strcmp(last, p)))
                continue;
            at += (size_t)snprintf(why + at, why_size - at, "%s%s/%.*s", sep, p, (int)len, text);
            last = p;
            sep = " ";
        }
    }
    return false;
}

int program_places(const char *text, size_t len, program_place_t *out, int max, char *why, size_t why_size)
{
    found_t found[FOUND_MAX];
    lost_t lost;
    const int n = find(PROGRAM_ADDRESS, text, len, found, &lost);
    bool turns = n > 1;
    for (int i = 0; i < n && turns; i++)
    {
        const dwarf_name_t *name = found[i].of;
        turns = found[i].block >= 0 && name->overlay >= 0 && found[i].has_value && !found[i].define &&
                !name->number && name->xram == found[0].of->xram;
        for (int k = 0; k < i && turns; k++)
            turns = overlays_take_turns(&program.overlays, found[k].of->overlay, name->overlay);
    }
    why[0] = 0;
    if (!turns)
    {
        program_value_t value;
        if (!max || !program_look_up(PROGRAM_ADDRESS, text, len, &value, why, why_size) || !value.address)
            return 0;
        out[0] = (program_place_t){(uint16_t)value.value, value.xram, value.overlay, value.size ? value.size : 1};
        return 1;
    }
    /* First what is loaded, then what is inside a loaded one: the group that
     * the loaded dialect has not read yet. */
    program_look();
    int kept = 0;
    for (int rank = 2; rank >= 0; rank--)
        for (int i = 0; i < n && kept < max; i++)
        {
            const int overlay = found[i].of->overlay;
            if ((program.overlays.at[overlay].loaded ? 2 : in_loaded(overlay)) == rank)
                out[kept++] = (program_place_t){(uint16_t)found[i].value, found[i].of->xram, overlay,
                                                found[i].size ? found[i].size : 1};
        }
    return kept;
}
