/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/dap/dwarf_line.h"
#include "core/dap/dwarf_cursor.h"
#include "core/dap/dwarf_elf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct
{
    uint32_t addr;
    const char *file; /* NULL on an end-of-sequence marker */
    int line;
    int16_t overlay;
    bool end_seq;
    bool body; /* the prologue of a function ends here */
} dl_row;

typedef struct
{
    uint32_t addr;
    uint32_t size;
    const char *name;
    int overlay;
} dl_func;

typedef struct
{
    const char *name;
    bool xram;
    uint16_t addr;
    uint32_t size;
    const char *init;
    int overlay;
    const char *region;
} dl_section;

/* The rows or the symbols of each overlay, which a lookup among what is loaded
 * goes through in place of every one below an address. */
typedef struct
{
    uint32_t *index; /* their numbers, by overlay and then rising */
    uint32_t *first; /* where those of an overlay begin in index: of none at [0], of overlay i at [i + 1] */
} dl_group;

struct dwarf_line
{
    dl_row *rows;
    size_t nrows;
    char **strs;
    size_t nstrs;
    dl_func *funcs; /* sorted by address, which dwarf_line_addr_to_func binary-searches */
    size_t nfuncs;
    dl_group row_group, func_group;
    dl_section *sections;
    int nsections;
    const char *dirs[64]; /* the directories that file names were joined to */
    int ndirs;
    const overlays_t *ov;
    int16_t overlay; /* of the unit that is being read */
    bool zero_is_gone;
    bool body;       /* the next row is the one after a prologue */
};

static const char *intern(dwarf_line_t *dl, const char *s)
{
    char *dup = strdup(s ? s : "");
    if (!dup)
        return "";
    char **ns = realloc(dl->strs, (dl->nstrs + 1) * sizeof(char *));
    if (!ns) { free(dup); return ""; }
    dl->strs = ns;
    dl->strs[dl->nstrs++] = dup;
    return dup;
}
static void push_row(dwarf_line_t *dl, uint32_t addr, const char *file, int line, bool end_seq)
{
    dl_row *nr = realloc(dl->rows, (dl->nrows + 1) * sizeof(dl_row));
    if (!nr)
        return;
    dl->rows = nr;
    dl->rows[dl->nrows].addr = addr;
    dl->rows[dl->nrows].file = file;
    dl->rows[dl->nrows].line = line;
    dl->rows[dl->nrows].end_seq = end_seq;
    dl->rows[dl->nrows].overlay = dl->overlay;
    dl->rows[dl->nrows].body = dl->body;
    dl->body = false;
    dl->nrows++;
}

static const char *base_name(const char *p)
{
    const char *name = p;
    for (; *p; p++)
        if (*p == '/' || *p == '\\')
            name = p + 1;
    return name;
}

/* True when one path is a trailing run of whole components of the other, so
 * that a client's absolute path matches a relative DWARF path while a/util.c
 * still fails to match b/util.c. Either separator ends a component. */
static bool path_suffix_match(const char *a, const char *b)
{
    size_t i = strlen(a), j = strlen(b);
    while (i > 0 && j > 0)
    {
        char ca = a[i - 1], cb = b[j - 1];
        bool sa = (ca == '/' || ca == '\\'), sb = (cb == '/' || cb == '\\');
        if (sa && sb) { i--; j--; continue; }
        if (sa || sb) break;
        if (ca != cb) return false;
        i--; j--;
    }
    return (i == 0 || a[i - 1] == '/' || a[i - 1] == '\\') &&
           (j == 0 || b[j - 1] == '/' || b[j - 1] == '\\');
}

enum
{
    LNS_copy = 1,
    LNS_advance_pc = 2,
    LNS_advance_line = 3,
    LNS_set_file = 4,
    LNS_set_column = 5,
    LNS_negate_stmt = 6,
    LNS_set_basic_block = 7,
    LNS_const_add_pc = 8,
    LNS_fixed_advance_pc = 9,
    LNS_set_prologue_end = 10,
    LNS_set_epilogue_begin = 11,
    LNS_set_isa = 12,
};
enum
{
    LNE_end_sequence = 1,
    LNE_set_address = 2,
    LNE_define_file = 3,
};

enum
{
    DW_LNCT_path = 1,
    DW_LNCT_directory_index = 2,
    DW_LNCT_timestamp = 3,
    DW_LNCT_size = 4,
    DW_LNCT_MD5 = 5,
};
/* The DW_FORM codes that appear in a version 5 line header. */
enum
{
    LF_data2 = 0x05,
    LF_data4 = 0x06,
    LF_data8 = 0x07,
    LF_string = 0x08,
    LF_block = 0x09,
    LF_data1 = 0x0b,
    LF_udata = 0x0f,
    LF_strp = 0x0e,
    LF_data16 = 0x1e,
    LF_line_strp = 0x1f,
    LF_strx = 0x1a,
    LF_strx1 = 0x25,
    LF_strx2 = 0x26,
};

/* A string form returns a pointer into the ELF image, so it is only valid while
 * the image is still open and must be interned before the image closes. The strx
 * forms are left as indices because llvm-mos writes paths with line_strp. */
static void lnct_read(dwarf_cur *c, uint16_t form,
                      const uint8_t *lstr, uint32_t lstr_size,
                      const uint8_t *str, uint32_t str_size,
                      const char **sout, uint64_t *uout)
{
    switch (form)
    {
    case LF_string:
    {
        const char *s = (const char *)c->p;
        while (c->p < c->end && *c->p) c->p++;
        if (c->p < c->end) c->p++;
        *sout = s;
        break;
    }
    case LF_line_strp:
    {
        uint32_t o = dwarf_u32(c);
        *sout = (lstr && o < lstr_size) ? (const char *)(lstr + o) : "";
        break;
    }
    case LF_strp:
    {
        uint32_t o = dwarf_u32(c);
        *sout = (str && o < str_size) ? (const char *)(str + o) : "";
        break;
    }
    case LF_data1: *uout = dwarf_u8(c); break;
    case LF_data2: *uout = dwarf_u16(c); break;
    case LF_data4: *uout = dwarf_u32(c); break;
    case LF_data8: *uout = dwarf_u64(c); break;
    case LF_udata: *uout = dwarf_uleb(c); break;
    case LF_strx1: *uout = dwarf_u8(c); break;
    case LF_strx2: *uout = dwarf_u16(c); break;
    case LF_strx: *uout = dwarf_uleb(c); break;
    case LF_data16:
        for (int i = 0; i < 16; i++) (void)dwarf_u8(c);
        break;
    case LF_block:
    {
        uint64_t n = dwarf_uleb(c);
        if (n > (uint64_t)(c->end - c->p)) { c->ok = false; break; }
        c->p += n;
        break;
    }
    default:
        c->ok = false; /* an unknown form has no known size, so the entry cannot be skipped */
        break;
    }
}

/* DWARF5 numbers the file register from 0, so files[] is indexed by it
 * directly. Unused slots hold the empty string. */
static void run_line_program(dwarf_line_t *dl, dwarf_cur *c, const uint8_t *unit_end,
                             const char *const *files, uint8_t min_inst, uint8_t default_is_stmt,
                             int8_t line_base, uint8_t line_range, uint8_t opcode_base,
                             const uint8_t *std_len)
{
    uint32_t address = 0;
    int file = 1, line = 1;
    bool is_stmt = default_is_stmt != 0;
    (void)is_stmt;
    size_t first = dl->nrows; /* of the sequence */

    while (c->p < unit_end && c->ok)
    {
        uint8_t op = dwarf_u8(c);
        if (op == 0)
        {
            /* An extended opcode: a length, then a sub-opcode. */
            uint64_t len = dwarf_uleb(c);
            if (len > (uint64_t)(unit_end - c->p)) { c->ok = false; break; }
            const uint8_t *next = c->p + len;
            uint8_t sub = dwarf_u8(c);
            if (sub == LNE_end_sequence)
            {
                push_row(dl, address, NULL, line, true);
                if (dl->zero_is_gone && first < dl->nrows && !dl->rows[first].addr)
                    dl->nrows = first;
                first = dl->nrows;
                address = 0;
                file = 1;
                line = 1;
                is_stmt = default_is_stmt != 0;
            }
            else if (sub == LNE_set_address)
            {
                uint32_t a = 0;
                int nb = (int)len - 1; /* the length less the sub-opcode byte is the address size */
                for (int i = 0; i < nb; i++)
                {
                    uint8_t b = dwarf_u8(c);
                    if (i < 4)
                        a |= (uint32_t)b << (8 * i);
                }
                address = a;
            }
            /* Any other extended opcode is skipped by its own length. */
            c->p = next;
        }
        else if (op < opcode_base)
        {
            switch (op)
            {
            case LNS_copy:
                push_row(dl, address, (file >= 0 && file < 256) ? files[file] : "", line, false);
                break;
            case LNS_advance_pc:
                address += (uint32_t)(dwarf_uleb(c) * min_inst);
                break;
            case LNS_advance_line:
                line += (int)dwarf_sleb(c);
                break;
            case LNS_set_file:
                file = (int)dwarf_uleb(c);
                break;
            case LNS_set_column:
                (void)dwarf_uleb(c);
                break;
            case LNS_negate_stmt:
                is_stmt = !is_stmt;
                break;
            case LNS_set_basic_block:
                break;
            case LNS_const_add_pc:
                address += (uint32_t)(((255 - opcode_base) / line_range) * min_inst);
                break;
            case LNS_fixed_advance_pc:
                address += dwarf_u16(c);
                break;
            case LNS_set_prologue_end:
                dl->body = true;
                break;
            case LNS_set_epilogue_begin:
                break;
            case LNS_set_isa:
                (void)dwarf_uleb(c);
                break;
            default:
                /* The header gave the operand count of every standard opcode,
                 * so even an unknown one can be skipped. */
                for (int i = 0; i < std_len[op]; i++)
                    (void)dwarf_uleb(c);
                break;
            }
        }
        else
        {
            int adj = op - opcode_base;
            address += (uint32_t)((adj / line_range) * min_inst);
            line += line_base + (adj % line_range);
            push_row(dl, address, (file >= 0 && file < 256) ? files[file] : "", line, false);
        }
    }
}

/* Whether a path names its place whole, in the way of POSIX or of Windows, so
 * that no directory is joined to it. */
static bool path_is_whole(const char *p)
{
    return p[0] == '/' || p[0] == '\\' || (p[0] && p[1] == ':');
}

/* Remembers a directory that a file name was joined to. */
static void add_dir(dwarf_line_t *dl, const char *dir)
{
    for (int i = 0; i < dl->ndirs; i++)
        if (!strcmp(dl->dirs[i], dir))
            return;
    if (dl->ndirs < (int)(sizeof dl->dirs / sizeof dl->dirs[0]))
        dl->dirs[dl->ndirs++] = intern(dl, dir);
}

/* The directory strings point into the ELF image, so keep copies each full
 * file path for the caller before that image closes. into is the table that
 * gets the directories, or NULL. */
static void parse_v5_tables(const char *(*keep)(void *user, const char *path), void *user,
                            dwarf_line_t *into, dwarf_cur *c, const char **files,
                            const uint8_t *lstr, uint32_t lstr_size,
                            const uint8_t *str, uint32_t str_size)
{
    const char *dirs[64];
    int ndirs = 0;
    uint8_t dfmt_n = dwarf_u8(c);
    uint16_t dct[16], dfm[16];
    for (int i = 0; i < dfmt_n; i++)
    {
        uint16_t ct = (uint16_t)dwarf_uleb(c), fm = (uint16_t)dwarf_uleb(c);
        if (i < 16) { dct[i] = ct; dfm[i] = fm; }
    }
    uint64_t dcount = dwarf_uleb(c);
    for (uint64_t d = 0; d < dcount && c->ok; d++)
    {
        const char *dp = "";
        for (int i = 0; i < dfmt_n && c->ok; i++)
        {
            const char *s = ""; uint64_t u = 0;
            uint16_t fm = (i < 16) ? dfm[i] : 0;
            if (!fm) { c->ok = false; break; }
            lnct_read(c, fm, lstr, lstr_size, str, str_size, &s, &u);
            if ((i < 16 ? dct[i] : 0) == DW_LNCT_path) dp = s;
        }
        if (d < 64) dirs[ndirs++] = dp;
    }

    uint8_t ffmt_n = dwarf_u8(c);
    uint16_t fct[16], ffm[16];
    for (int i = 0; i < ffmt_n; i++)
    {
        uint16_t ct = (uint16_t)dwarf_uleb(c), fm = (uint16_t)dwarf_uleb(c);
        if (i < 16) { fct[i] = ct; ffm[i] = fm; }
    }
    uint64_t fcount = dwarf_uleb(c);
    for (uint64_t fi = 0; fi < fcount && c->ok; fi++)
    {
        const char *fp = ""; uint64_t didx = 0;
        for (int i = 0; i < ffmt_n && c->ok; i++)
        {
            const char *s = ""; uint64_t u = 0;
            uint16_t fm = (i < 16) ? ffm[i] : 0;
            if (!fm) { c->ok = false; break; }
            lnct_read(c, fm, lstr, lstr_size, str, str_size, &s, &u);
            uint16_t ct = (i < 16) ? fct[i] : 0;
            if (ct == DW_LNCT_path) fp = s;
            else if (ct == DW_LNCT_directory_index) didx = u;
        }
        char full[1024];
        if (path_is_whole(fp) || didx >= (uint64_t)ndirs || didx >= 64)
            snprintf(full, sizeof full, "%s", fp);
        else
        {
            snprintf(full, sizeof full, "%s/%s", dirs[didx], fp);
            if (into)
                add_dir(into, dirs[didx]);
        }
        if (fi < 256) files[fi] = keep(user, full);
    }
}

/* What the header of a unit says before its tables of directories and files. */
typedef struct
{
    const uint8_t *prog; /* the first byte of the line-number program */
    uint8_t min_inst, default_is_stmt, line_range, opcode_base;
    int8_t line_base;
    uint8_t std_len[256];
} line_header;

/* Leaves c at the tables. False for a unit that is not read. */
static bool read_header(dwarf_cur *c, const uint8_t *unit_end, line_header *h)
{
    uint16_t version = dwarf_u16(c);
    if (version != 5) /* version 5 is what llvm-mos emits */
        return false;

    (void)dwarf_u8(c); /* address_size */
    (void)dwarf_u8(c); /* segment_selector_size */
    uint32_t header_len = dwarf_u32(c);
    if (!c->ok || c->p > unit_end || header_len > (uint32_t)(unit_end - c->p))
        return false;
    /* header_length is measured from just past its own field, so it lands on the
     * first byte of the line-number program. */
    h->prog = c->p + header_len;

    h->min_inst = dwarf_u8(c);
    (void)dwarf_u8(c); /* maximum_operations_per_instruction */
    h->default_is_stmt = dwarf_u8(c);
    h->line_base = (int8_t)dwarf_u8(c);
    h->line_range = dwarf_u8(c);
    h->opcode_base = dwarf_u8(c);
    if (!c->ok || h->min_inst == 0 || h->line_range == 0)
        return false;
    memset(h->std_len, 0, sizeof h->std_len);
    for (int i = 1; i < h->opcode_base && i < 256; i++)
        h->std_len[i] = dwarf_u8(c);
    return true;
}

static const char *keep_in_dl(void *user, const char *path)
{
    return intern(user, path);
}

static void parse_unit(dwarf_line_t *dl, dwarf_cur *c, const uint8_t *unit_end,
                       const uint8_t *lstr, uint32_t lstr_size,
                       const uint8_t *str, uint32_t str_size)
{
    const char *files[256];
    for (int i = 0; i < 256; i++)
        files[i] = "";

    line_header h;
    if (!read_header(c, unit_end, &h))
        return;
    parse_v5_tables(keep_in_dl, dl, dl, c, files, lstr, lstr_size, str, str_size);
    if (!c->ok)
        return;

    c->p = h.prog;
    run_line_program(dl, c, unit_end, files, h.min_inst, h.default_is_stmt,
                     h.line_base, h.line_range, h.opcode_base, h.std_len);
}

static int row_cmp(const void *a, const void *b)
{
    const dl_row *ra = (const dl_row *)a, *rb = (const dl_row *)b;
    if (ra->addr != rb->addr)
        return (ra->addr > rb->addr) - (ra->addr < rb->addr);
    /* At one address an end-of-sequence marker sorts before a real row. The
     * lookups take the last row with an address at or below the target, so they
     * land on the row that covers the address rather than on the marker that
     * ended the previous sequence. qsort is not stable, so this order has to be
     * stated rather than assumed. */
    return (int)rb->end_seq - (int)ra->end_seq;
}
static int func_cmp(const void *a, const void *b)
{
    uint32_t x = ((const dl_func *)a)->addr, y = ((const dl_func *)b)->addr;
    return (x > y) - (x < y);
}

static int row_overlay(const dwarf_line_t *dl, size_t i) { return dl->rows[i].overlay; }
static int func_overlay(const dwarf_line_t *dl, size_t i) { return dl->funcs[i].overlay; }

/* Sorts the numbers 0 to n - 1 by the overlay of each, and keeps their order
 * within one. */
static void group(const dwarf_line_t *dl, dl_group *g, size_t n, int (*overlay)(const dwarf_line_t *dl, size_t i))
{
    const size_t groups = (size_t)dl->ov->count + 1;
    g->index = malloc(n * sizeof *g->index);
    g->first = calloc(groups + 1, sizeof *g->first);
    for (size_t i = 0; i < n; i++)
        g->first[overlay(dl, i) + 2]++;
    for (size_t o = 1; o <= groups; o++)
        g->first[o] += g->first[o - 1];
    for (size_t i = 0; i < n; i++)
        g->index[g->first[overlay(dl, i) + 1]++] = (uint32_t)i;
    for (size_t o = groups; o > 0; o--)
        g->first[o] = g->first[o - 1];
    g->first[0] = 0;
}

static void parse_symbols(dwarf_line_t *dl, const uint8_t *buf, long sz,
                          uint32_t sym_off, uint32_t sym_size,
                          uint32_t str_off, uint32_t str_size)
{
    if (!sym_off || !str_off)
        return;
    if ((uint64_t)sym_off + sym_size > (uint64_t)sz ||
        (uint64_t)str_off + str_size > (uint64_t)sz)
        return;
    const char *strtab = (const char *)(buf + str_off);
    for (uint32_t o = 0; o + 16 <= sym_size; o += 16) /* an Elf32_Sym is 16 bytes */
    {
        const uint8_t *s = buf + sym_off + o;
        uint32_t st_name = s[0] | (s[1] << 8) | (s[2] << 16) | ((uint32_t)s[3] << 24);
        uint32_t st_value = s[4] | (s[5] << 8) | (s[6] << 16) | ((uint32_t)s[7] << 24);
        uint32_t st_size = s[8] | (s[9] << 8) | (s[10] << 16) | ((uint32_t)s[11] << 24);
        uint8_t st_info = s[12];
        if ((st_info & 0xf) != 2 /*STT_FUNC*/ || st_name >= str_size)
            continue;
        const char *nm = strtab + st_name;
        if (!nm[0])
            continue;
        dl_func *nf = realloc(dl->funcs, (dl->nfuncs + 1) * sizeof(dl_func));
        if (!nf)
            break;
        dl->funcs = nf;
        dl->funcs[dl->nfuncs].addr = st_value;
        dl->funcs[dl->nfuncs].size = st_size;
        dl->funcs[dl->nfuncs].name = intern(dl, nm);
        dl->funcs[dl->nfuncs].overlay = overlays_of_section(dl->ov, s[14] | (s[15] << 8));
        dl->nfuncs++;
    }
    if (dl->nfuncs)
        qsort(dl->funcs, dl->nfuncs, sizeof(dl_func), func_cmp);
}

/* Where .debug_line and the two string tables of its paths are in the image.
 * False without a line table. */
static bool line_sections(const elf_image *im, uint32_t *dl_off, uint32_t *dl_size,
                          const uint8_t **lstr, uint32_t *lstr_size,
                          const uint8_t **dstr, uint32_t *dstr_size)
{
    uint32_t lstr_off = 0, dstr_off = 0;
    *dl_off = *dl_size = *lstr_size = *dstr_size = 0;
    elf_find_section(im, ".debug_line", dl_off, dl_size);
    elf_find_section(im, ".debug_line_str", &lstr_off, lstr_size);
    elf_find_section(im, ".debug_str", &dstr_off, dstr_size);
    if (*dl_off == 0 || *dl_size == 0 || (uint64_t)*dl_off + *dl_size > (uint64_t)im->size)
        return false;
    /* A string table that runs past the end of the file would let a version 5
     * path form read outside the image, so drop it and let those paths resolve
     * to the empty string. */
    if (lstr_off && (uint64_t)lstr_off + *lstr_size > (uint64_t)im->size)
        lstr_off = *lstr_size = 0;
    if (dstr_off && (uint64_t)dstr_off + *dstr_size > (uint64_t)im->size)
        dstr_off = *dstr_size = 0;
    *lstr = lstr_off ? im->buf + lstr_off : NULL;
    *dstr = dstr_off ? im->buf + dstr_off : NULL;
    return true;
}

int dwarf_line_files(const elf_image *im, uint32_t offset, const char **files, int max,
                     const char *(*keep)(void *user, const char *path), void *user)
{
    uint32_t dl_off, dl_size, lstr_size, dstr_size;
    const uint8_t *lstr, *dstr;
    if (!line_sections(im, &dl_off, &dl_size, &lstr, &lstr_size, &dstr, &dstr_size) ||
        offset >= dl_size || dl_size - offset < 4)
        return 0;
    dwarf_cur c = {im->buf + dl_off + offset, im->buf + dl_off + dl_size, true};
    uint32_t unit_len = dwarf_u32(&c);
    if (unit_len == 0 || unit_len == 0xffffffffu)
        return 0;
    if (unit_len < (uint32_t)(c.end - c.p))
        c.end = c.p + unit_len;
    const char *all[256];
    for (int i = 0; i < 256; i++)
        all[i] = NULL;
    line_header h;
    if (!read_header(&c, c.end, &h))
        return 0;
    parse_v5_tables(keep, user, NULL, &c, all, lstr, lstr_size, dstr, dstr_size);
    int count = 0;
    for (int i = 0; i < 256 && i < max; i++)
        if ((files[i] = all[i]) != NULL)
            count = i + 1;
    return count;
}

dwarf_line_t *dwarf_line_load(const elf_image *im, const overlays_t *ov,
                              int (*owner)(void *user, uint32_t offset, bool *zero_is_gone), void *user)
{
    /* The fields of a section header, by byte offset: name 0, type 4, flags 8,
     * addr 12, offset 16, size 20. */
    uint32_t dl_off, dl_size, lstr_size, dstr_size;
    uint32_t sym_off = 0, sym_size = 0, str_off = 0, str_size = 0;
    const uint8_t *lstr, *dstr;
    elf_find_section(im, ".symtab", &sym_off, &sym_size);
    elf_find_section(im, ".strtab", &str_off, &str_size);
    if (!line_sections(im, &dl_off, &dl_size, &lstr, &lstr_size, &dstr, &dstr_size))
        return NULL;

    dwarf_line_t *dl = calloc(1, sizeof *dl);
    if (!dl)
        return NULL;
    dl->ov = ov;
    dl->sections = calloc((size_t)elf_section_count(im), sizeof *dl->sections);

    /* The sections that are segments: of RAM, which are those with SHF_ALLOC
     * in flags bit 1, and of XRAM, which .rp6.memory says. Their names are
     * interned because the image is freed below. */
    for (int i = 0; dl->sections && i < elf_section_count(im); i++)
    {
        uint32_t flags = elf_shdr_u32(im, i, 8), saddr = elf_shdr_u32(im, i, 12), ssize = elf_shdr_u32(im, i, 20);
        const bool in_xram = overlays_section_in_xram(ov, i);
        if (!((flags & 0x2) || in_xram) || ssize == 0)
            continue;
        dl->sections[dl->nsections].name = intern(dl, elf_section_name(im, i));
        dl->sections[dl->nsections].xram = in_xram;
        dl->sections[dl->nsections].addr = (uint16_t)saddr;
        dl->sections[dl->nsections].size = ssize;
        dl->sections[dl->nsections].init = elf_shdr_u32(im, i, 4) == 8 /* SHT_NOBITS */ ? "none" : flags & 0x20000000 ? "bytes" : "rom";
        dl->sections[dl->nsections].overlay = overlays_of_section(ov, i);
        const char *region = overlays_region_of_section(ov, i);
        dl->sections[dl->nsections].region = region ? intern(dl, region) : NULL;
        dl->nsections++;
    }

    dwarf_cur c = {im->buf + dl_off, im->buf + dl_off + dl_size, true};
    while (c.p + 4 <= c.end && c.ok)
    {
        const uint8_t *unit_start = c.p;
        uint32_t unit_len = dwarf_u32(&c);
        if (unit_len == 0 || unit_len == 0xffffffffu)
            break; /* a zero length terminates the section and 0xffffffff means 64-bit DWARF */
        const uint8_t *unit_end = unit_start + 4 + unit_len;
        if (unit_end > c.end)
            unit_end = c.end;
        dwarf_cur uc = {c.p, unit_end, true};
        dl->overlay = (int16_t)owner(user, (uint32_t)(unit_start - (im->buf + dl_off)), &dl->zero_is_gone);
        parse_unit(dl, &uc, unit_end, lstr, lstr_size, dstr, dstr_size);
        c.p = unit_end;
    }
    parse_symbols(dl, im->buf, im->size, sym_off, sym_size, str_off, str_size);

    if (dl->nrows == 0)
    {
        dwarf_line_free(dl);
        return NULL;
    }
    qsort(dl->rows, dl->nrows, sizeof(dl_row), row_cmp);
    group(dl, &dl->row_group, dl->nrows, row_overlay);
    group(dl, &dl->func_group, dl->nfuncs, func_overlay);
    return dl;
}

void dwarf_line_free(dwarf_line_t *dl)
{
    if (!dl)
        return;
    for (size_t i = 0; i < dl->nstrs; i++)
        free(dl->strs[i]);
    free(dl->strs);
    free(dl->rows);
    free(dl->funcs);
    free(dl->row_group.index);
    free(dl->row_group.first);
    free(dl->func_group.index);
    free(dl->func_group.first);
    free(dl->sections);
    free(dl);
}

int dwarf_line_sections(const dwarf_line_t *dl, dwarf_section_t *out, int max)
{
    if (!dl)
        return 0;
    int n = 0;
    for (int i = 0; i < dl->nsections && n < max; i++)
    {
        out[n].name = dl->sections[i].name;
        out[n].xram = dl->sections[i].xram;
        out[n].addr = dl->sections[i].addr;
        out[n].size = dl->sections[i].size;
        out[n].init = dl->sections[i].init;
        out[n].overlay = dl->sections[i].overlay;
        out[n].region = dl->sections[i].region;
        n++;
    }
    return n;
}

/* What is wanted: what is in one overlay, or whatever is loaded. */
#define ANY_LOADED -2
static bool wanted(const dwarf_line_t *dl, int in, int overlay)
{
    return in == ANY_LOADED ? overlays_visible(dl->ov, overlay) : overlay == in;
}

/* The last row or symbol that is wanted, at best or below it, or -1. */
static size_t last_wanted(const dwarf_line_t *dl, const dl_group *g, int in, size_t best, int overlay_of_best)
{
    if (best == (size_t)-1 || wanted(dl, in, overlay_of_best))
        return best;
    size_t last = (size_t)-1;
    for (int o = in == ANY_LOADED ? OVERLAY_NONE : in; o < dl->ov->count; o++)
    {
        if (wanted(dl, in, o))
        {
            /* The last of this overlay that is below best. */
            size_t lo = g->first[o + 1], hi = g->first[o + 2];
            const size_t none = lo;
            while (lo < hi)
            {
                const size_t mid = (lo + hi) / 2;
                if (g->index[mid] < best)
                    lo = mid + 1;
                else
                    hi = mid;
            }
            if (lo > none && (last == (size_t)-1 || g->index[lo - 1] > last))
                last = g->index[lo - 1];
        }
        if (in != ANY_LOADED)
            break;
    }
    return last;
}

static bool addr_to_src(const dwarf_line_t *dl, uint16_t addr, int in, const char **file, int *line)
{
    if (!dl || dl->nrows == 0)
        return false;
    /* The last row at or below addr covers it, unless that row is the marker
     * that ended a sequence, in which case addr is in no range at all. */
    size_t lo = 0, hi = dl->nrows, best = (size_t)-1;
    while (lo < hi)
    {
        size_t mid = (lo + hi) / 2;
        if (dl->rows[mid].addr <= addr)
        {
            best = mid;
            lo = mid + 1;
        }
        else
            hi = mid;
    }
    best = last_wanted(dl, &dl->row_group, in, best, best == (size_t)-1 ? OVERLAY_NONE : dl->rows[best].overlay);
    if (best == (size_t)-1)
        return false;
    const dl_row *r = &dl->rows[best];
    if (r->end_seq || !r->file)
        return false;
    if (file)
        *file = r->file;
    if (line)
        *line = r->line;
    return true;
}

int dwarf_line_dirs(const dwarf_line_t *dl, const char **dirs, int max)
{
    int n = 0;
    for (; dl && n < dl->ndirs && n < max; n++)
        dirs[n] = dl->dirs[n];
    return n;
}

/* Of two rows of one line, the one in what is loaded now, then the lowest
 * address: a source that is in two overlays has its lines in both. */
static bool nearer(const dwarf_line_t *dl, const dl_row *r, uint32_t addr, int overlay)
{
    const bool is = overlays_visible(dl->ov, r->overlay), was = overlays_visible(dl->ov, overlay);
    return is != was ? is : r->addr < addr;
}

bool dwarf_line_src_to_addr(const dwarf_line_t *dl, const char *file, int line,
                            uint16_t *addr, int *overlay, int *bound_line)
{
    if (!dl || !file)
        return false;
    /* Of the rows at or after the requested line, the lowest line and then the
     * one that nearer() prefers wins, so a breakpoint on a blank line binds forward to the
     * next line with code. A path suffix match is preferred because it tells two
     * files of the same name apart, and a basename match is accepted so that a
     * client's absolute path still binds to a build-relative DWARF path. */
    const char *want = base_name(file);
    bool sfound = false, bfound = false;
    int sline = 0, bline = 0;
    uint32_t saddr = 0, baddr = 0;
    int soverlay = OVERLAY_NONE, boverlay = OVERLAY_NONE;
    for (size_t i = 0; i < dl->nrows; i++)
    {
        const dl_row *r = &dl->rows[i];
        if (r->end_seq || !r->file || r->line < line)
            continue;
        if (strcmp(base_name(r->file), want) != 0)
            continue;
        if (!bfound || r->line < bline || (r->line == bline && nearer(dl, r, baddr, boverlay)))
        {
            bfound = true; bline = r->line; baddr = r->addr; boverlay = r->overlay;
        }
        if (path_suffix_match(r->file, file) &&
            (!sfound || r->line < sline || (r->line == sline && nearer(dl, r, saddr, soverlay))))
        {
            sfound = true; sline = r->line; saddr = r->addr; soverlay = r->overlay;
        }
    }
    if (!sfound && !bfound)
        return false;
    if (addr)
        *addr = (uint16_t)(sfound ? saddr : baddr);
    if (overlay)
        *overlay = sfound ? soverlay : boverlay;
    if (bound_line)
        *bound_line = sfound ? sline : bline;
    return true;
}

int dwarf_line_src_places(const dwarf_line_t *dl, const char *file, int line,
                          uint16_t *addrs, int *overlays, int max)
{
    if (!dl || !file)
        return 0;
    const char *want = base_name(file);
    bool whole = false;
    for (size_t i = 0; i < dl->nrows && !whole; i++)
    {
        const dl_row *r = &dl->rows[i];
        whole = !r->end_seq && r->file && r->line == line && path_suffix_match(r->file, file);
    }
    /* The rows are in the order of their addresses, so the first of an
     * overlay is its lowest. */
    int n = 0;
    for (size_t i = 0; i < dl->nrows && n < max; i++)
    {
        const dl_row *r = &dl->rows[i];
        if (r->end_seq || !r->file || r->line != line)
            continue;
        if (whole ? !path_suffix_match(r->file, file) : strcmp(base_name(r->file), want) != 0)
            continue;
        int k = 0;
        while (k < n && overlays[k] != r->overlay)
            k++;
        if (k < n)
            continue;
        addrs[n] = (uint16_t)r->addr;
        overlays[n++] = r->overlay;
    }
    return n;
}

bool dwarf_line_row(const dwarf_line_t *dl, size_t i, const char **file, int *line, uint16_t *addr, int *overlay)
{
    if (!dl || i >= dl->nrows)
        return false;
    const dl_row *r = &dl->rows[i];
    *file = r->end_seq ? NULL : r->file;
    *line = r->line;
    *addr = (uint16_t)r->addr;
    *overlay = r->overlay;
    return true;
}

bool dwarf_line_starts(const dwarf_line_t *dl, uint16_t addr)
{
    if (!dl)
        return false;
    size_t lo = 0, hi = dl->nrows;
    while (lo < hi)
    {
        size_t mid = (lo + hi) / 2;
        if (dl->rows[mid].addr < addr)
            lo = mid + 1;
        else
            hi = mid;
    }
    for (; lo < dl->nrows && dl->rows[lo].addr == addr; lo++)
        if (!dl->rows[lo].end_seq && dl->rows[lo].file && wanted(dl, ANY_LOADED, dl->rows[lo].overlay))
            return true;
    return false;
}

bool dwarf_line_addr_to_src(const dwarf_line_t *dl, uint16_t addr, const char **file, int *line)
{
    return addr_to_src(dl, addr, ANY_LOADED, file, line);
}

bool dwarf_line_src_in(const dwarf_line_t *dl, uint16_t addr, int overlay, const char **file, int *line)
{
    return addr_to_src(dl, addr, overlay, file, line);
}

uint16_t dwarf_line_after_prologue(const dwarf_line_t *dl, uint16_t addr, int overlay)
{
    const dl_func *fn = NULL;
    for (size_t i = 0; dl && i < dl->nfuncs && !fn; i++)
        if (dl->funcs[i].addr == addr && dl->funcs[i].overlay == overlay && dl->funcs[i].size)
            fn = &dl->funcs[i];
    for (size_t i = 0; fn && i < dl->nrows; i++)
        if (dl->rows[i].body && dl->rows[i].overlay == overlay && dl->rows[i].addr >= addr &&
            dl->rows[i].addr < addr + fn->size)
            return (uint16_t)dl->rows[i].addr;
    return addr;
}

static const char *addr_to_func(const dwarf_line_t *dl, uint16_t addr, int in)
{
    if (!dl || dl->nfuncs == 0)
        return NULL;
    /* The last symbol at or below addr, accepted when addr falls within its
     * size. A size of zero is unknown rather than empty, so it is accepted. */
    size_t lo = 0, hi = dl->nfuncs, best = (size_t)-1;
    while (lo < hi)
    {
        size_t mid = (lo + hi) / 2;
        if (dl->funcs[mid].addr <= addr)
        {
            best = mid;
            lo = mid + 1;
        }
        else
            hi = mid;
    }
    best = last_wanted(dl, &dl->func_group, in, best, best == (size_t)-1 ? OVERLAY_NONE : dl->funcs[best].overlay);
    if (best == (size_t)-1)
        return NULL;
    const dl_func *fn = &dl->funcs[best];
    if (fn->size != 0 && addr >= fn->addr + fn->size)
        return NULL;
    return fn->name;
}

const char *dwarf_line_addr_to_func(const dwarf_line_t *dl, uint16_t addr)
{
    return addr_to_func(dl, addr, ANY_LOADED);
}

const char *dwarf_line_func_in(const dwarf_line_t *dl, uint16_t addr, int overlay)
{
    return addr_to_func(dl, addr, overlay);
}

bool dwarf_line_func_addr(const dwarf_line_t *dl, const char *name, uint16_t *addr, int *overlay)
{
    if (!dl || !name)
        return false;
    for (size_t i = 0; i < dl->nfuncs; i++)
        if (strcmp(dl->funcs[i].name, name) == 0)
        {
            if (addr)
                *addr = (uint16_t)dl->funcs[i].addr;
            if (overlay)
                *overlay = dl->funcs[i].overlay;
            return true;
        }
    return false;
}
