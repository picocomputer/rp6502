/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The abbreviation table and the DIE tree of each 32-bit DWARF5 compilation
 * unit, read into a C type graph, the variables of each unit, and each
 * function's locals with their lexical-scope PC ranges and frame base.
 *
 * The ELF image is freed once parsing finishes, so every string and every
 * expression byte the model keeps is copied onto the dwarf_info_t and a query
 * never reads the file again.
 */

#include "core/dap/dwarf_info.h"
#include "core/dap/dwarf_cursor.h"
#include "core/dap/dwarf_elf.h"
#include "core/dap/dwarf_line.h"
#include "core/sys/sst.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    DW_TAG_array_type = 0x01,
    DW_TAG_enumeration_type = 0x04,
    DW_TAG_formal_parameter = 0x05,
    DW_TAG_lexical_block = 0x0b,
    DW_TAG_label = 0x0a,
    DW_TAG_member = 0x0d,
    DW_TAG_pointer_type = 0x0f,
    DW_TAG_compile_unit = 0x11,
    DW_TAG_structure_type = 0x13,
    DW_TAG_subroutine_type = 0x15,
    DW_TAG_typedef = 0x16,
    DW_TAG_union_type = 0x17,
    DW_TAG_base_type = 0x24,
    DW_TAG_const_type = 0x26,
    DW_TAG_constant = 0x27,
    DW_TAG_enumerator = 0x28,
    DW_TAG_subprogram = 0x2e,
    DW_TAG_subrange_type = 0x21,
    DW_TAG_variable = 0x34,
    DW_TAG_volatile_type = 0x35,
    DW_TAG_restrict_type = 0x37,
};
enum
{
    DW_AT_name = 0x03,
    DW_AT_byte_size = 0x0b,
    DW_AT_bit_size = 0x0d,
    DW_AT_stmt_list = 0x10,
    DW_AT_low_pc = 0x11,
    DW_AT_high_pc = 0x12,
    DW_AT_location = 0x02,
    DW_AT_comp_dir = 0x1b,
    DW_AT_const_value = 0x1c,
    DW_AT_producer = 0x25,
    DW_AT_address_class = 0x33,
    DW_AT_artificial = 0x34,
    DW_AT_upper_bound = 0x2f,
    DW_AT_count = 0x37,
    DW_AT_data_member_location = 0x38,
    DW_AT_decl_file = 0x3a,
    DW_AT_decl_line = 0x3b,
    DW_AT_declaration = 0x3c,
    DW_AT_encoding = 0x3e,
    DW_AT_frame_base = 0x40,
    DW_AT_type = 0x49,
    DW_AT_data_bit_offset = 0x6b,
};
enum
{
    DW_FORM_addr = 0x01,
    DW_FORM_block2 = 0x03,
    DW_FORM_block4 = 0x04,
    DW_FORM_data2 = 0x05,
    DW_FORM_data4 = 0x06,
    DW_FORM_data8 = 0x07,
    DW_FORM_string = 0x08,
    DW_FORM_block = 0x09,
    DW_FORM_block1 = 0x0a,
    DW_FORM_data1 = 0x0b,
    DW_FORM_flag = 0x0c,
    DW_FORM_sdata = 0x0d,
    DW_FORM_strp = 0x0e,
    DW_FORM_udata = 0x0f,
    DW_FORM_ref_addr = 0x10,
    DW_FORM_ref1 = 0x11,
    DW_FORM_ref2 = 0x12,
    DW_FORM_ref4 = 0x13,
    DW_FORM_ref8 = 0x14,
    DW_FORM_ref_udata = 0x15,
    DW_FORM_indirect = 0x16,
    DW_FORM_sec_offset = 0x17,
    DW_FORM_exprloc = 0x18,
    DW_FORM_flag_present = 0x19,
    DW_FORM_data16 = 0x1e,
    DW_FORM_line_strp = 0x1f,
    DW_FORM_strx = 0x1a,
    DW_FORM_addrx = 0x1b,
    DW_FORM_implicit_const = 0x21,
    DW_FORM_loclistx = 0x22,
    DW_FORM_rnglistx = 0x23,
    DW_FORM_strx1 = 0x25,
    DW_FORM_strx2 = 0x26,
    DW_FORM_strx3 = 0x27,
    DW_FORM_strx4 = 0x28,
    DW_FORM_addrx1 = 0x29,
    DW_FORM_addrx2 = 0x2a,
    DW_FORM_addrx3 = 0x2b,
    DW_FORM_addrx4 = 0x2c,
};
enum
{
    DW_AT_str_offsets_base = 0x72,
    DW_AT_addr_base = 0x73,
    DW_AT_loclists_base = 0x8c,
};
enum
{
    DW_OP_addr = 0x03,
    DW_OP_const1u = 0x08,
    DW_OP_const1s = 0x09,
    DW_OP_const2u = 0x0a,
    DW_OP_const2s = 0x0b,
    DW_OP_const4u = 0x0c,
    DW_OP_const4s = 0x0d,
    DW_OP_const8u = 0x0e,
    DW_OP_const8s = 0x0f,
    DW_OP_constu = 0x10,
    DW_OP_consts = 0x11,
    DW_OP_pick = 0x15,
    DW_OP_plus_uconst = 0x23,
    DW_OP_lit0 = 0x30,
    DW_OP_lit31 = 0x4f,
    DW_OP_reg0 = 0x50,
    DW_OP_reg31 = 0x6f,
    DW_OP_bra = 0x28,
    DW_OP_skip = 0x2f,
    DW_OP_breg0 = 0x70,
    DW_OP_breg31 = 0x8f,
    DW_OP_regx = 0x90,
    DW_OP_fbreg = 0x91,
    DW_OP_bregx = 0x92,
    DW_OP_piece = 0x93,
    DW_OP_deref_size = 0x94,
    DW_OP_xderef_size = 0x95,
    DW_OP_bit_piece = 0x9d,
    DW_OP_implicit_value = 0x9e,
    DW_OP_stack_value = 0x9f,
    DW_OP_addrx = 0xa1,
    DW_OP_constx = 0xa2,
    DW_OP_entry_value = 0xa3,
    DW_OP_convert = 0xa8,
    DW_OP_reinterpret = 0xa9,
};
/* The DWARF register numbers llvm-mos gives its registers, from
 * MOSRegisterInfo.td. A, X and Y are 0, 1 and 2. RCn is a byte of zero page and
 * RSn is the pair RC2n and RC2n+1. RS0 is the soft stack pointer. */
enum
{
    DW_MOS_Y = 2,
    DW_MOS_RC0 = 0x20000,
    DW_MOS_RC_MAX = 0x100,
    DW_MOS_RS0 = 0x30000,
    DW_MOS_IMAG_MAX = 0x80, /* the registers run RS0 to RS127 */
};
/* The entries of a location list in .debug_loclists. */
enum
{
    DW_LLE_end_of_list = 0,
    DW_LLE_base_addressx = 1,
    DW_LLE_startx_endx = 2,
    DW_LLE_startx_length = 3,
    DW_LLE_offset_pair = 4,
    DW_LLE_default_location = 5,
    DW_LLE_base_address = 6,
    DW_LLE_start_end = 7,
    DW_LLE_start_length = 8,
};

struct dtype
{
    int kind; /* a dw_kind_t */
    uint32_t size;
    int encoding;
    char *name, *plain;
    struct dtype *inner; /* the pointee of a pointer or the element of an array */
    struct dtype *row;   /* what [0] of an array has: inner, or an array for one of more dimensions */
    uint32_t rows;       /* how many of those, when that is known */
    bool counted;        /* it is */
    uint32_t count;      /* of inner, in all dimensions */
    struct dmember
    {
        char *name;
        uint32_t offset;
        struct dtype *type;
    } *members;
    int nmembers;
    struct denum
    {
        char *name;
        int64_t value;
    } *enums;
    int nenums;
    /* A bit field has a copy of its type, with these. */
    uint8_t bits, bit_at;
};

struct dwarf_piece
{
    uint32_t offset, size; /* in the variable */
    enum
    {
        PIECE_NOWHERE,
        PIECE_ADDRESS,
        PIECE_FRAME,    /* addr is an offset from the frame base */
        PIECE_REGISTER, /* an imaginary register: addr is where it is in zero page */
        PIECE_CPU,      /* addr is 0, 1 or 2 for A, X or Y */
        PIECE_VALUE,    /* in no memory: its bytes are those of value */
    } at;
    uint16_t addr;
    int64_t value;
};

/* Where a variable is while the program counter is from lo up to hi. */
struct dwarf_range
{
    uint32_t lo, hi;
    int piece, npieces; /* from di->pieces[piece] */
};

typedef struct
{
    char *name;
    struct dtype *type;
    dwarf_place_t place;
    int range, nranges; /* of a location list, from di->ranges[range]: place is then not used */
    uint32_t lo, hi; /* the scope's PC range: an enclosing block, else the function */
    bool parameter;
} lvar_t;

typedef struct
{
    uint32_t lo, hi;
    uint8_t *fb; /* the DW_AT_frame_base expression */
    uint32_t fb_len;
    lvar_t *locals;
    int nlocals;
    int overlay;
} func_t;

struct dwarf_info
{
    char **strs;
    size_t nstrs;
    struct dtype **types; /* every dtype allocated, so that free can find them all */
    size_t ntypes;
    const overlays_t *ov;
    dwarf_var_t *globals;
    int nglobals;
    dwarf_name_t *names;
    int nnames;
    struct unit
    {
        uint32_t lines; /* where its lines are in .debug_line */
        bool has_lines;
        bool rp6asm;
        bool zero_is_gone; /* lld gives address 0 to what it drops, and nothing of C is there */
        int overlay;
    } *units;
    int nunits;
    struct dwarf_piece *pieces; /* of all variables */
    int npieces;
    struct dwarf_range *ranges; /* of all location lists */
    int nranges;
    func_t *funcs;
    int nfuncs;
    /* The zero-page address the linker gave each imaginary register, taken from
     * its absolute __rcN symbol. rc_addr[n] holds only when rc_known[n]. */
    uint16_t rc_addr[256];
    bool rc_known[256];
    bool rp6asm; /* it has a unit of rp6asm.py */
};

/* A query reads the stored expression bytes with no cursor around them, so
 * LEB128 is decoded over a plain byte span here. */
static uint64_t uleb_raw(const uint8_t *p, const uint8_t *end, const uint8_t **out)
{
    uint64_t v = 0;
    int shift = 0;
    while (p < end)
    {
        uint8_t b = *p++;
        v |= (uint64_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) break;
        shift += 7;
        if (shift > 63) break;
    }
    if (out) *out = p;
    return v;
}
static int64_t sleb_raw(const uint8_t *p, const uint8_t *end)
{
    int64_t v = 0;
    int shift = 0;
    uint8_t b = 0;
    while (p < end)
    {
        b = *p++;
        v |= (int64_t)((uint64_t)(b & 0x7f) << shift);
        shift += 7;
        if (!(b & 0x80)) break;
        /* Shifting a 64-bit value by 64 or more is undefined, so a malformed
         * LEB128 that never terminates stops here. */
        if (shift > 63) break;
    }
    if (shift < 64 && (b & 0x40))
        v |= (int64_t)(~(uint64_t)0 << shift);
    return v;
}

static char *intern(dwarf_info_t *di, const char *s)
{
    char *dup = strdup(s ? s : "");
    if (!dup) return (char *)"";
    char **ns = realloc(di->strs, (di->nstrs + 1) * sizeof(char *));
    if (!ns) { free(dup); return (char *)""; }
    di->strs = ns;
    di->strs[di->nstrs++] = dup;
    return dup;
}
static struct dtype *new_dtype(dwarf_info_t *di)
{
    struct dtype *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    struct dtype **nt = realloc(di->types, (di->ntypes + 1) * sizeof(struct dtype *));
    if (!nt) { free(t); return NULL; }
    di->types = nt;
    di->types[di->ntypes++] = t;
    return t;
}

typedef struct
{
    uint16_t attr;
    uint16_t form;
    int64_t implicit; /* a DW_FORM_implicit_const carries its value in the abbrev */
} ab_attr;
typedef struct
{
    uint32_t code;
    uint16_t tag;
    bool has_children;
    ab_attr *attrs;
    int nattrs;
} abbrev;
typedef struct
{
    abbrev *list;
    int n;
} abbrev_tab;

static void abbrev_free(abbrev_tab *t)
{
    for (int i = 0; i < t->n; i++)
        free(t->list[i].attrs);
    free(t->list);
    t->list = NULL;
    t->n = 0;
}
static const abbrev *abbrev_find(const abbrev_tab *t, uint32_t code)
{
    for (int i = 0; i < t->n; i++)
        if (t->list[i].code == code)
            return &t->list[i];
    return NULL;
}
static void abbrev_parse(abbrev_tab *t, const uint8_t *base, const uint8_t *end, uint32_t off)
{
    if (base > end || off > (uint32_t)(end - base))
        return;
    dwarf_cur c = {base + off, end, true};
    for (;;)
    {
        uint32_t code = (uint32_t)dwarf_uleb(&c);
        if (!c.ok || code == 0)
            break;
        uint16_t tag = (uint16_t)dwarf_uleb(&c);
        uint8_t children = dwarf_u8(&c);
        ab_attr *attrs = NULL;
        int n = 0;
        for (;;)
        {
            uint16_t at = (uint16_t)dwarf_uleb(&c);
            uint16_t fm = (uint16_t)dwarf_uleb(&c);
            int64_t imp = 0;
            if (fm == DW_FORM_implicit_const)
                imp = dwarf_sleb(&c);
            if (!c.ok || (at == 0 && fm == 0))
                break;
            ab_attr *na = realloc(attrs, (n + 1) * sizeof(ab_attr));
            if (!na) break;
            attrs = na;
            attrs[n].attr = at;
            attrs[n].form = fm;
            attrs[n].implicit = imp;
            n++;
        }
        abbrev *nl = realloc(t->list, (t->n + 1) * sizeof(abbrev));
        if (!nl) { free(attrs); break; }
        t->list = nl;
        t->list[t->n].code = code;
        t->list[t->n].tag = tag;
        t->list[t->n].has_children = children != 0;
        t->list[t->n].attrs = attrs;
        t->list[t->n].nattrs = n;
        t->n++;
    }
}

/* One DIE, alive only while its compilation unit is being parsed. */
typedef struct
{
    uint32_t off; /* of this DIE within .debug_info */
    uint16_t tag;
    int parent;
    char *name;
    const char *alias; /* of a struct, a union or an enum: its typedef */
    uint32_t type_ref; /* an absolute .debug_info offset, 0 if none */
    bool has_type;
    const uint8_t *fb;
    uint32_t fb_len;
    uint32_t low_pc;
    bool has_low;
    uint32_t high_pc;
    bool has_high;
    bool high_is_addr;
    bool gone; /* code that the linker dropped */
    uint32_t byte_size;
    bool has_byte_size;
    int encoding;
    uint64_t count;
    bool has_count;
    uint32_t member_off;
    uint8_t bits, bit_at; /* of a bit field */
    int64_t const_value;
    bool has_const_value;
    bool xram;
    bool artificial;
    bool declaration;
    uint32_t decl_file; /* a number of the file table of the unit's line program */
    uint32_t decl_line; /* 0 for none */
    int unit;
    char *folder, *producer; /* of a compile unit */
    int piece, npieces;      /* where it is, from di->pieces[piece] */
    int range, nranges;      /* or where at each program counter, from di->ranges[range] */
} die_t;

/* The DIEs of all units, as link-time optimization makes one unit refer to the
 * types of another. */
typedef struct
{
    die_t *dies;
    int ndies, room;
    struct dtype **memo; /* the type built for each DIE, NULL until it is built */
    dwarf_info_t *di;
} cu_ctx;

typedef struct
{
    int kind;
    uint64_t u;
    int64_t s;
    const char *str;
    const uint8_t *block;
    uint32_t blen;
} formval;
enum { FV_U, FV_I, FV_STR, FV_BLOCK, FV_REF };

typedef struct
{
    uint8_t addr_size;
    uint32_t cu_off;                          /* the ref forms are relative to the CU header */
    const char *dstr; uint32_t dstr_size;     /* .debug_str */
    const char *dlstr; uint32_t dlstr_size;   /* .debug_line_str */
    const uint8_t *soff; uint32_t soff_size;  /* .debug_str_offsets */
    const uint8_t *daddr; uint32_t daddr_size;/* .debug_addr */
    const uint8_t *dloc; uint32_t dloc_size;  /* .debug_loclists */
    uint32_t str_offsets_base;                /* byte offset of this CU's slice */
    uint32_t addr_base;                       /* byte offset of this CU's slice */
    uint32_t loclists_base;                   /* byte offset of this CU's offsets */
} read_ctx;

static uint32_t read_ux(dwarf_cur *c, int nbytes)
{
    uint32_t v = 0;
    for (int i = 0; i < nbytes; i++)
        v |= (uint32_t)dwarf_u8(c) << (8 * i);
    return v;
}
/* A strx form is an index into this CU's slice of .debug_str_offsets, and the
 * four-byte entry found there is an offset into .debug_str. */
static const char *resolve_strx(const read_ctx *rc, uint64_t idx)
{
    uint64_t off = (uint64_t)rc->str_offsets_base + idx * 4;
    if (!rc->soff || off + 4 > rc->soff_size)
        return "";
    const uint8_t *p = rc->soff + off;
    uint32_t so = p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
    return (rc->dstr && so < rc->dstr_size) ? rc->dstr + so : "";
}
/* An addrx form is an index into this CU's slice of .debug_addr, whose entries
 * are one address each. */
static uint32_t resolve_addrx(const read_ctx *rc, uint64_t idx)
{
    uint64_t off = (uint64_t)rc->addr_base + idx * rc->addr_size;
    if (!rc->daddr || off + rc->addr_size > rc->daddr_size)
        return 0;
    const uint8_t *p = rc->daddr + off;
    uint32_t a = 0;
    for (uint32_t i = 0; i < rc->addr_size && i < 4; i++)
        a |= (uint32_t)p[i] << (8 * i);
    return a;
}

/* implicit is the value the abbreviation carries for DW_FORM_implicit_const and
 * is ignored for every other form. */
static void read_form(dwarf_cur *c, uint16_t form, int64_t implicit, const read_ctx *rc, formval *v)
{
    memset(v, 0, sizeof *v);
    switch (form)
    {
    case DW_FORM_addr:
        v->kind = FV_U;
        v->u = (rc->addr_size == 8) ? dwarf_u64(c) : dwarf_u32(c);
        break;
    case DW_FORM_data1: v->kind = FV_U; v->u = dwarf_u8(c); break;
    case DW_FORM_data2: v->kind = FV_U; v->u = dwarf_u16(c); break;
    case DW_FORM_data4: v->kind = FV_U; v->u = dwarf_u32(c); break;
    case DW_FORM_data8: v->kind = FV_U; v->u = dwarf_u64(c); break;
    case DW_FORM_sdata: v->kind = FV_I; v->s = dwarf_sleb(c); break;
    case DW_FORM_udata: v->kind = FV_U; v->u = dwarf_uleb(c); break;
    case DW_FORM_flag: v->kind = FV_U; v->u = dwarf_u8(c); break;
    case DW_FORM_flag_present: v->kind = FV_U; v->u = 1; break;
    case DW_FORM_implicit_const: v->kind = FV_I; v->s = implicit; break;
    case DW_FORM_sec_offset: v->kind = FV_U; v->u = dwarf_u32(c); break;
    case DW_FORM_loclistx:
    case DW_FORM_rnglistx: v->kind = FV_U; v->u = dwarf_uleb(c); break;
    case DW_FORM_strp:
    {
        uint32_t o = dwarf_u32(c);
        v->kind = FV_STR;
        v->str = (rc->dstr && o < rc->dstr_size) ? rc->dstr + o : "";
        break;
    }
    case DW_FORM_line_strp:
    {
        uint32_t o = dwarf_u32(c);
        v->kind = FV_STR;
        v->str = (rc->dlstr && o < rc->dlstr_size) ? rc->dlstr + o : "";
        break;
    }
    case DW_FORM_strx:
    case DW_FORM_strx1:
    case DW_FORM_strx2:
    case DW_FORM_strx3:
    case DW_FORM_strx4:
    {
        uint64_t idx = (form == DW_FORM_strx1) ? read_ux(c, 1)
                       : (form == DW_FORM_strx2) ? read_ux(c, 2)
                       : (form == DW_FORM_strx3) ? read_ux(c, 3)
                       : (form == DW_FORM_strx4) ? read_ux(c, 4)
                                                 : dwarf_uleb(c);
        v->kind = FV_STR;
        v->str = resolve_strx(rc, idx);
        break;
    }
    case DW_FORM_addrx:
    case DW_FORM_addrx1:
    case DW_FORM_addrx2:
    case DW_FORM_addrx3:
    case DW_FORM_addrx4:
    {
        uint64_t idx = (form == DW_FORM_addrx1) ? read_ux(c, 1)
                       : (form == DW_FORM_addrx2) ? read_ux(c, 2)
                       : (form == DW_FORM_addrx3) ? read_ux(c, 3)
                       : (form == DW_FORM_addrx4) ? read_ux(c, 4)
                                                  : dwarf_uleb(c);
        v->kind = FV_U;
        v->u = resolve_addrx(rc, idx);
        break;
    }
    case DW_FORM_string:
    {
        v->kind = FV_STR;
        v->str = (const char *)c->p;
        while (c->p < c->end && *c->p) c->p++;
        if (c->p < c->end) c->p++;
        break;
    }
    case DW_FORM_ref1: v->kind = FV_REF; v->u = rc->cu_off + dwarf_u8(c); break;
    case DW_FORM_ref2: v->kind = FV_REF; v->u = rc->cu_off + dwarf_u16(c); break;
    case DW_FORM_ref4: v->kind = FV_REF; v->u = rc->cu_off + dwarf_u32(c); break;
    case DW_FORM_ref8: v->kind = FV_REF; v->u = rc->cu_off + dwarf_u64(c); break;
    case DW_FORM_ref_udata: v->kind = FV_REF; v->u = rc->cu_off + dwarf_uleb(c); break;
    case DW_FORM_ref_addr: v->kind = FV_REF; v->u = dwarf_u32(c); break;
    case DW_FORM_exprloc:
    {
        uint64_t n = dwarf_uleb(c);
        if (n > (uint64_t)(c->end - c->p)) { c->ok = false; break; }
        v->kind = FV_BLOCK;
        v->block = c->p;
        v->blen = (uint32_t)n;
        c->p += n;
        break;
    }
    case DW_FORM_block1:
    case DW_FORM_block2:
    case DW_FORM_block4:
    case DW_FORM_block:
    {
        uint64_t n = (form == DW_FORM_block1) ? dwarf_u8(c)
                     : (form == DW_FORM_block2) ? dwarf_u16(c)
                     : (form == DW_FORM_block4) ? dwarf_u32(c)
                                                : dwarf_uleb(c);
        if (n > (uint64_t)(c->end - c->p)) { c->ok = false; break; }
        v->kind = FV_BLOCK;
        v->block = c->p;
        v->blen = (uint32_t)n;
        c->p += n;
        break;
    }
    case DW_FORM_data16:
        if ((uint64_t)16 > (uint64_t)(c->end - c->p)) { c->ok = false; break; }
        v->kind = FV_BLOCK;
        v->block = c->p;
        v->blen = 16;
        c->p += 16;
        break;
    default:
        /* An unknown form has no known size, so nothing after it can be read. */
        c->ok = false;
        break;
    }
}

/* Steps over an operation and its operands. */
static const uint8_t *skip_op(const uint8_t *p, const uint8_t *end, int addr_size)
{
    uint8_t op = *p++;
    uint64_t n = 0;
    switch (op)
    {
    case DW_OP_addr: n = (uint64_t)addr_size; break;
    case DW_OP_const1u: case DW_OP_const1s: case DW_OP_pick:
    case DW_OP_deref_size: case DW_OP_xderef_size: n = 1; break;
    case DW_OP_const2u: case DW_OP_const2s: case DW_OP_bra: case DW_OP_skip: n = 2; break;
    case DW_OP_const4u: case DW_OP_const4s: n = 4; break;
    case DW_OP_const8u: case DW_OP_const8s: n = 8; break;
    case DW_OP_bregx: case DW_OP_bit_piece:
        uleb_raw(p, end, &p);
        uleb_raw(p, end, &p);
        break;
    case DW_OP_implicit_value: case DW_OP_entry_value: n = uleb_raw(p, end, &p); break;
    case DW_OP_constu: case DW_OP_consts: case DW_OP_plus_uconst: case DW_OP_regx: case DW_OP_fbreg:
    case DW_OP_piece: case DW_OP_addrx: case DW_OP_constx: case DW_OP_convert: case DW_OP_reinterpret:
        uleb_raw(p, end, &p);
        break;
    default:
        if (op >= DW_OP_breg0 && op <= DW_OP_breg31)
            uleb_raw(p, end, &p);
        break;
    }
    return n < (uint64_t)(end - p) ? p + n : end;
}

/* The number that an operation puts on the stack, for those that have it in
 * their own bytes. */
static bool constant_op(const uint8_t *p, const uint8_t *end, int64_t *value)
{
    const uint8_t op = *p++;
    uint64_t v = 0;
    int bytes = 0;
    if (op >= DW_OP_lit0 && op <= DW_OP_lit31)
        v = op - DW_OP_lit0;
    else if (op == DW_OP_constu)
        v = uleb_raw(p, end, NULL);
    else if (op == DW_OP_consts)
        v = (uint64_t)sleb_raw(p, end);
    else if (op >= DW_OP_const1u && op <= DW_OP_const8s)
        bytes = 1 << ((op - DW_OP_const1u) / 2);
    else
        return false;
    for (int k = 0; k < bytes && p + k < end; k++)
        v |= (uint64_t)p[k] << (8 * k);
    /* The signed ones are the odd ones. */
    if (bytes && bytes < 8 && (op - DW_OP_const1u) % 2 && v >> (8 * bytes - 1))
        v |= UINT64_MAX << (8 * bytes);
    *value = (int64_t)v;
    return true;
}

static void add_piece(dwarf_info_t *di, struct dwarf_piece piece)
{
    if (di->npieces % 256 == 0)
    {
        struct dwarf_piece *pieces = realloc(di->pieces, (size_t)(di->npieces + 256) * sizeof *pieces);
        if (!pieces)
            return;
        di->pieces = pieces;
    }
    di->pieces[di->npieces++] = piece;
}

/* Where the imaginary register RCn is in zero page. */
static uint16_t rc_place(const dwarf_info_t *di, int n)
{
    return di->rc_known[n] ? di->rc_addr[n] : (uint16_t)n;
}

/* Reads a location into di->pieces and returns how many there are. One without
 * DW_OP_piece is a single piece: a register of its own size, and anything else
 * of any size. 0 when nothing of it is left. */
static int read_place(dwarf_info_t *di, const uint8_t *p, uint32_t len, const read_ctx *rc, bool zero_is_gone)
{
    const uint8_t *end = p + len;
    const int first = di->npieces;
    uint32_t offset = 0;
    bool left = false;
    while (p < end)
    {
        struct dwarf_piece piece = {.offset = offset, .size = UINT32_MAX, .at = PIECE_NOWHERE};
        uint32_t addr = 0;
        bool gone = *p == DW_OP_piece;
        if (*p == DW_OP_regx || (*p >= DW_OP_reg0 && *p <= DW_OP_reg31))
        {
            const uint64_t reg = *p == DW_OP_regx ? uleb_raw(p + 1, end, NULL) : (uint64_t)(*p - DW_OP_reg0);
            if (reg <= DW_MOS_Y)
            {
                piece.at = PIECE_CPU;
                piece.size = 1;
                addr = (uint32_t)reg;
            }
            else if (reg >= DW_MOS_RC0 && reg < DW_MOS_RC0 + DW_MOS_RC_MAX)
            {
                piece.at = PIECE_REGISTER;
                piece.size = 1;
                addr = rc_place(di, (int)(reg - DW_MOS_RC0));
            }
            else if (reg >= DW_MOS_RS0 && reg < DW_MOS_RS0 + DW_MOS_IMAG_MAX)
            {
                piece.at = PIECE_REGISTER;
                piece.size = 2;
                addr = rc_place(di, (int)(reg - DW_MOS_RS0) * 2);
            }
            p = skip_op(p, end, rc->addr_size);
        }
        else if (constant_op(p, end, &piece.value))
        {
            /* It is the value and not an address only with DW_OP_stack_value. */
            const uint8_t *next = skip_op(p, end, rc->addr_size);
            if (next < end && *next == DW_OP_stack_value)
            {
                piece.at = PIECE_VALUE;
                p = next + 1;
            }
        }
        else if (*p == DW_OP_addr || *p == DW_OP_addrx)
        {
            const uint8_t *next = skip_op(p, end, rc->addr_size);
            if (*p == DW_OP_addrx)
                addr = resolve_addrx(rc, uleb_raw(p + 1, end, NULL));
            else
                for (int k = 0; p + 1 + k < next && k < 4; k++)
                    addr |= (uint32_t)p[1 + k] << (8 * k);
            gone = !addr && zero_is_gone;
            piece.at = gone ? PIECE_NOWHERE : PIECE_ADDRESS;
            p = next;
        }
        else if (*p == DW_OP_fbreg)
        {
            addr = (uint32_t)sleb_raw(p + 1, end);
            piece.at = PIECE_FRAME;
            p = skip_op(p, end, rc->addr_size);
        }
        if ((piece.at == PIECE_ADDRESS || piece.at == PIECE_FRAME) && p < end && *p == DW_OP_plus_uconst)
        {
            addr += (uint32_t)uleb_raw(p + 1, end, NULL);
            p = skip_op(p, end, rc->addr_size);
        }
        /* With more operations it is a value that they compute. */
        for (; p < end && *p != DW_OP_piece; p = skip_op(p, end, rc->addr_size))
            piece.at = PIECE_NOWHERE;
        if (p < end)
        {
            piece.size = (uint32_t)uleb_raw(p + 1, end, &p);
            offset += piece.size;
        }
        piece.addr = (uint16_t)addr;
        left = left || !gone;
        add_piece(di, piece);
    }
    if (!left)
        di->npieces = first;
    return di->npieces - first;
}

/* An address of rc->addr_size bytes. */
static uint32_t list_addr(const uint8_t **p, const uint8_t *end, const read_ctx *rc)
{
    uint32_t a = 0;
    for (uint32_t k = 0; k < rc->addr_size && *p < end; k++, (*p)++)
        if (k < 4)
            a |= (uint32_t)**p << (8 * k);
    return a;
}

/* Reads the location list at an offset of .debug_loclists into di->ranges and
 * returns how many ranges have something left. */
static int read_list(dwarf_info_t *di, uint32_t at, const read_ctx *rc, bool zero_is_gone)
{
    const int first = di->nranges;
    const uint8_t *end = rc->dloc + rc->dloc_size;
    const uint8_t *p = at < rc->dloc_size ? rc->dloc + at : end;
    uint32_t base = 0;
    while (p < end)
    {
        const uint8_t kind = *p++;
        struct dwarf_range r = {0, UINT32_MAX, di->npieces, 0};
        switch (kind)
        {
        case DW_LLE_base_addressx:
            base = resolve_addrx(rc, uleb_raw(p, end, &p));
            continue;
        case DW_LLE_base_address:
            base = list_addr(&p, end, rc);
            continue;
        case DW_LLE_startx_endx:
            r.lo = resolve_addrx(rc, uleb_raw(p, end, &p));
            r.hi = resolve_addrx(rc, uleb_raw(p, end, &p));
            break;
        case DW_LLE_startx_length:
            r.lo = resolve_addrx(rc, uleb_raw(p, end, &p));
            r.hi = r.lo + (uint32_t)uleb_raw(p, end, &p);
            break;
        case DW_LLE_offset_pair:
            r.lo = base + (uint32_t)uleb_raw(p, end, &p);
            r.hi = base + (uint32_t)uleb_raw(p, end, &p);
            break;
        case DW_LLE_default_location:
            break;
        case DW_LLE_start_end:
            r.lo = list_addr(&p, end, rc);
            r.hi = list_addr(&p, end, rc);
            break;
        case DW_LLE_start_length:
            r.lo = list_addr(&p, end, rc);
            r.hi = r.lo + (uint32_t)uleb_raw(p, end, &p);
            break;
        default: /* DW_LLE_end_of_list */
            return di->nranges - first;
        }
        const uint64_t len = uleb_raw(p, end, &p);
        if (len > (uint64_t)(end - p))
            break;
        r.npieces = read_place(di, p, (uint32_t)len, rc, zero_is_gone);
        p += len;
        if (!r.npieces)
            continue;
        if (di->nranges % 256 == 0)
        {
            struct dwarf_range *ranges = realloc(di->ranges, (size_t)(di->nranges + 256) * sizeof *ranges);
            if (!ranges)
                break;
            di->ranges = ranges;
        }
        di->ranges[di->nranges++] = r;
    }
    return di->nranges - first;
}

/* Whether a piece is memory of the frame that the place is of. */
static bool in_memory(const dwarf_place_t *p, const struct dwarf_piece *at)
{
    return at->at == PIECE_ADDRESS || at->at == PIECE_FRAME || (at->at == PIECE_REGISTER && p->running);
}

bool dwarf_place_at(const dwarf_place_t *p, uint32_t offset, uint32_t size, uint16_t *addr)
{
    int i = 0;
    while (i < p->count && offset - p->pieces[i].offset >= p->pieces[i].size)
        i++;
    uint32_t have = 0;
    uint16_t next = 0;
    for (; i < p->count; i++)
    {
        const struct dwarf_piece *at = &p->pieces[i];
        const uint32_t skip = have ? 0 : offset - at->offset;
        const uint16_t here = (uint16_t)(at->addr + skip + (at->at == PIECE_FRAME ? p->base : 0));
        if (!in_memory(p, at) || (have && here != next))
            return false;
        if (!have)
            *addr = here;
        have += at->size - skip;
        next = (uint16_t)(here + at->size - skip);
        if (have >= size)
            return true;
    }
    return false;
}

bool dwarf_place_in_caller(const dwarf_place_t *p, uint32_t offset, uint32_t size)
{
    for (int i = 0; i < p->count && !p->running; i++)
    {
        const struct dwarf_piece *at = &p->pieces[i];
        if ((at->at == PIECE_REGISTER || at->at == PIECE_CPU) && at->offset < (uint64_t)offset + size &&
            offset < (uint64_t)at->offset + at->size)
            return true;
    }
    return false;
}

bool dwarf_place_read(const dwarf_place_t *p, uint32_t offset, uint32_t size,
                      uint8_t (*readmem)(uint16_t addr), uint8_t *out)
{
    int i = 0;
    for (uint32_t k = 0; k < size; k++)
    {
        while (i < p->count && offset + k - p->pieces[i].offset >= p->pieces[i].size)
            i++;
        if (i == p->count)
            return false;
        const struct dwarf_piece *at = &p->pieces[i];
        const uint32_t n = offset + k - at->offset;
        if (in_memory(p, at))
            out[k] = readmem((uint16_t)(at->addr + n + (at->at == PIECE_FRAME ? p->base : 0)));
        else if (at->at == PIECE_CPU && p->running)
            out[k] = p->axy[at->addr];
        else if (at->at == PIECE_VALUE)
            out[k] = n < 8 ? (uint8_t)((uint64_t)at->value >> (8 * n)) : at->value < 0 ? 0xFF : 0;
        else
            return false;
    }
    return true;
}

/* The same for all of a variable. */
static bool whole_place(const dwarf_place_t *p, const struct dtype *type, uint16_t *addr)
{
    const struct dwarf_piece *last = p->count ? &p->pieces[p->count - 1] : NULL;
    uint32_t size = type ? type->size : 0;
    if (last && last->size != UINT32_MAX && last->offset + last->size > size)
        size = last->offset + last->size;
    return dwarf_place_at(p, 0, size, addr);
}

static int die_index_by_off(const cu_ctx *cu, uint32_t off)
{
    /* The DIEs were appended in increasing offset order, so a binary search
     * over off is sound. */
    int lo = 0, hi = cu->ndies;
    while (lo < hi)
    {
        int mid = (lo + hi) / 2;
        if (cu->dies[mid].off < off) lo = mid + 1;
        else hi = mid;
    }
    if (lo < cu->ndies && cu->dies[lo].off == off)
        return lo;
    return -1;
}

static struct dtype *void_type(dwarf_info_t *di)
{
    struct dtype *t = new_dtype(di);
    if (t) { t->kind = DW_KIND_VOID; t->name = (char *)"void"; }
    return t;
}

static struct dtype *build_type(cu_ctx *cu, int idx, int depth);

/* Makes t an array of row, with the dimension of a subrange DIE, or NULL for one of which
 * nothing is known. count, size and name are for all dimensions together, as the editor
 * shows an array of C, where a dimension without a count, or with 0, is one element. One of
 * assembly has the name that its source has. */
static void array_of(dwarf_info_t *di, struct dtype *t, struct dtype *row, struct dtype *inner, const die_t *range)
{
    char buf[160];
    const bool rp6asm = range && di->units[range->unit].rp6asm;
    t->kind = DW_KIND_ARRAY;
    t->row = row;
    t->inner = inner;
    if (range)
    {
        t->counted = range->has_count;
        t->rows = (uint32_t)range->count;
        const bool none = t->counted && !t->rows && rp6asm;
        const uint64_t total = (uint64_t)(row == inner ? 1 : row->count) * (none ? 0 : t->rows ? t->rows : 1);
        t->count = total > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)total;
    }
    const uint64_t size = (uint64_t)(inner ? inner->size : 0) * t->count;
    t->size = size > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)size;
    snprintf(buf, sizeof buf, t->count ? "%s [%u]" : "%s []", inner && inner->name ? inner->name : "?", t->count);
    t->name = intern(di, buf);
    if (rp6asm)
    {
        snprintf(buf, sizeof buf, "%s * %u", dwarf_type_plain(row), t->rows);
        t->name = t->plain = intern(di, buf);
        return;
    }
    const struct dtype *base = row;
    while (base && base->kind == DW_KIND_ARRAY)
        base = base->row;
    const char *of = dwarf_type_plain(base), *rest = base == row ? "" : dwarf_type_plain(row) + strlen(of);
    if (t->counted)
        snprintf(buf, sizeof buf, "%s[%u]%s", of, t->rows, rest);
    else
        snprintf(buf, sizeof buf, "%s[]%s", of, rest);
    t->plain = intern(di, buf);
}

/* An array of more dimensions is one DIE with a subrange child for each. */
static void build_array(cu_ctx *cu, int arr_idx, struct dtype *t, struct dtype *inner)
{
    int end = arr_idx + 1, left = 0;
    for (; end < cu->ndies && cu->dies[end].parent >= arr_idx; end++)
        left += cu->dies[end].parent == arr_idx && cu->dies[end].tag == DW_TAG_subrange_type;
    if (!left)
        array_of(cu->di, t, inner, inner, NULL);
    struct dtype *row = inner;
    for (int i = end - 1; left; i--)
    {
        if (cu->dies[i].parent != arr_idx || cu->dies[i].tag != DW_TAG_subrange_type)
            continue;
        struct dtype *of = --left ? new_dtype(cu->di) : t;
        if (!of)
            return;
        array_of(cu->di, of, row, inner, &cu->dies[i]);
        row = of;
    }
}

/* The type of a member that has only some bits. */
static struct dtype *bit_field(dwarf_info_t *di, const struct dtype *of, const die_t *d)
{
    struct dtype *t = new_dtype(di);
    if (!t) return NULL;
    *t = *of;
    t->bits = d->bits;
    t->bit_at = d->bit_at;
    char buf[160];
    snprintf(buf, sizeof buf, "%s : %d", of->name, d->bits);
    t->name = intern(di, buf);
    snprintf(buf, sizeof buf, "%s : %d", dwarf_type_plain(of), d->bits);
    t->plain = intern(di, buf);
    return t;
}

static bool is_alias(const die_t *d)
{
    return d->tag == DW_TAG_typedef || d->tag == DW_TAG_const_type ||
           d->tag == DW_TAG_volatile_type || d->tag == DW_TAG_restrict_type;
}

/* Sets the names of a struct, a union or an enum. One that has no name has only the
 * word. */
static void tag_name(dwarf_info_t *di, struct dtype *t, const char *tag, const die_t *d)
{
    char buf[160];
    t->plain = d->name ? d->name : intern(di, d->alias ? d->alias : tag);
    if (d->alias && !d->name)
        snprintf(buf, sizeof buf, "%s", d->alias);
    else
        snprintf(buf, sizeof buf, "%s %s", tag, d->name ? d->name : "");
    t->name = intern(di, buf);
}

static struct dtype *build_type(cu_ctx *cu, int idx, int depth)
{
    if (idx < 0 || idx >= cu->ndies)
        return NULL;
    if (cu->memo[idx])
        return cu->memo[idx];
    dwarf_info_t *di = cu->di;
    /* The memo below guards against a cycle but not against depth, so a long
     * chain of types would exhaust the C stack without this bound. */
    if (depth > 256)
        return void_type(di);
    die_t *d = &cu->dies[idx];

    /* A typedef or a qualifier maps straight through to the type underneath,
     * whose kind and members are what formatting a value needs. The name of the
     * typedef is lost, but for a struct, a union or an enum that has no other. */
    if (is_alias(d))
    {
        const char *name = NULL;
        int under = idx;
        for (int i = 0; i < 256 && under >= 0 && is_alias(&cu->dies[under]); i++)
        {
            if (cu->dies[under].tag == DW_TAG_typedef)
                name = cu->dies[under].name;
            under = cu->dies[under].has_type ? die_index_by_off(cu, cu->dies[under].type_ref) : -1;
        }
        if (under >= 0 && !cu->dies[under].name)
            cu->dies[under].alias = name;
        return cu->memo[idx] = under >= 0 && !is_alias(&cu->dies[under]) ? build_type(cu, under, depth + 1)
                                                                         : void_type(di);
    }

    struct dtype *t = new_dtype(di);
    if (!t) return NULL;
    cu->memo[idx] = t; /* memoized before recursing, so a cycle terminates */

    switch (d->tag)
    {
    case DW_TAG_base_type:
        t->kind = DW_KIND_BASE;
        t->size = d->has_byte_size ? d->byte_size : 0;
        t->encoding = d->encoding;
        t->name = d->name ? d->name : (char *)"?";
        break;
    case DW_TAG_pointer_type:
    {
        t->kind = DW_KIND_POINTER;
        t->size = d->has_byte_size ? d->byte_size : 2;
        t->inner = d->has_type ? build_type(cu, die_index_by_off(cu, d->type_ref), depth + 1) : NULL;
        const char *pt = t->inner && t->inner->name ? t->inner->name : "void";
        char buf[160];
        snprintf(buf, sizeof buf, "%s *", pt);
        t->name = intern(di, buf);
        snprintf(buf, sizeof buf, "%s *", t->inner ? dwarf_type_plain(t->inner) : "void");
        t->plain = intern(di, buf);
        break;
    }
    case DW_TAG_array_type:
    {
        t->kind = DW_KIND_ARRAY;
        build_array(cu, idx, t, d->has_type ? build_type(cu, die_index_by_off(cu, d->type_ref), depth + 1) : NULL);
        break;
    }
    case DW_TAG_structure_type:
    case DW_TAG_union_type:
    {
        bool uni = d->tag == DW_TAG_union_type;
        t->kind = uni ? DW_KIND_UNION : DW_KIND_STRUCT;
        t->size = d->has_byte_size ? d->byte_size : 0;
        tag_name(di, t, uni ? "union" : "struct", d);
        for (int i = idx + 1; i < cu->ndies && cu->dies[i].parent >= idx; i++)
        {
            if (cu->dies[i].parent != idx || cu->dies[i].tag != DW_TAG_member)
                continue;
            struct dmember *nm = realloc(t->members, (t->nmembers + 1) * sizeof *nm);
            if (!nm) break;
            t->members = nm;
            t->members[t->nmembers].name = cu->dies[i].name ? cu->dies[i].name : (char *)"";
            t->members[t->nmembers].offset = cu->dies[i].member_off;
            t->members[t->nmembers].type =
                cu->dies[i].has_type ? build_type(cu, die_index_by_off(cu, cu->dies[i].type_ref), depth + 1) : NULL;
            if (cu->dies[i].bits && t->members[t->nmembers].type)
                t->members[t->nmembers].type = bit_field(di, t->members[t->nmembers].type, &cu->dies[i]);
            t->nmembers++;
        }
        break;
    }
    case DW_TAG_enumeration_type:
    {
        t->kind = DW_KIND_ENUM;
        t->size = d->has_byte_size ? d->byte_size : 2;
        tag_name(di, t, "enum", d);
        for (int i = idx + 1; i < cu->ndies && cu->dies[i].parent >= idx; i++)
        {
            if (cu->dies[i].parent != idx || cu->dies[i].tag != DW_TAG_enumerator)
                continue;
            struct denum *ne = realloc(t->enums, (t->nenums + 1) * sizeof *ne);
            if (!ne) break;
            t->enums = ne;
            t->enums[t->nenums].name = cu->dies[i].name ? cu->dies[i].name : (char *)"";
            t->enums[t->nenums].value = cu->dies[i].const_value;
            t->nenums++;
        }
        break;
    }
    case DW_TAG_subroutine_type:
        t->kind = DW_KIND_FUNC;
        t->size = 2;
        t->name = (char *)"()";
        break;
    default:
        t->kind = DW_KIND_UNKNOWN;
        t->name = d->name ? d->name : (char *)"?";
        break;
    }
    if (di->units[d->unit].rp6asm && t->plain)
        t->name = t->plain;
    return t;
}

static void parse_cu(cu_ctx *cu, const uint8_t *info, const uint8_t *cu_data,
                     const uint8_t *cu_end, const abbrev_tab *ab, read_ctx rc)
{
    dwarf_info_t *di = cu->di;
    struct unit *units = realloc(di->units, (size_t)(di->nunits + 1) * sizeof *units);
    if (!units)
        return;
    di->units = units;
    memset(&units[di->nunits++], 0, sizeof *units);
    uint32_t lines = 0;
    bool has_lines = false;

    dwarf_cur c = {cu_data, cu_end, true};
    int stack[64];
    const int stack_max = (int)(sizeof stack / sizeof stack[0]);
    int depth = 0;
    int current_parent = -1;

    while (c.p < cu_end && c.ok)
    {
        uint32_t off = (uint32_t)(c.p - info);
        uint32_t code = (uint32_t)dwarf_uleb(&c);
        if (code == 0)
        {
            if (depth == 0) break;
            /* The depth counts every level, including those past the end of
             * stack, because clamping a push without clamping its pop would put
             * the rest of the unit under the wrong parents. Only a level still
             * within stack restores an exact parent. */
            depth--;
            if (depth < stack_max)
                current_parent = stack[depth];
            continue;
        }
        const abbrev *a = abbrev_find(ab, code);
        if (!a)
        {
            c.ok = false;
            break;
        }

        die_t d;
        memset(&d, 0, sizeof d);
        d.off = off;
        d.tag = a->tag;
        d.parent = current_parent;
        const uint8_t *loc = NULL;
        uint32_t loc_len = 0, list = 0;
        bool has_list = false;

        for (int i = 0; i < a->nattrs && c.ok; i++)
        {
            uint16_t at = a->attrs[i].attr;
            uint16_t fm = a->attrs[i].form;
            int64_t implicit = a->attrs[i].implicit;
            if (fm == DW_FORM_indirect)
                fm = (uint16_t)dwarf_uleb(&c);
            formval v;
            read_form(&c, fm, implicit, &rc, &v);
            if (!c.ok) break;
            switch (at)
            {
            case DW_AT_str_offsets_base:
                rc.str_offsets_base = (uint32_t)v.u; /* it governs the DIEs that follow */
                break;
            case DW_AT_addr_base:
                rc.addr_base = (uint32_t)v.u;
                break;
            case DW_AT_loclists_base:
                rc.loclists_base = (uint32_t)v.u;
                break;
            case DW_AT_stmt_list:
                lines = (uint32_t)v.u;
                has_lines = true;
                break;
            case DW_AT_comp_dir:
                if (v.kind == FV_STR) d.folder = intern(di, v.str);
                break;
            case DW_AT_producer:
                if (v.kind == FV_STR && d.tag == DW_TAG_compile_unit) d.producer = intern(di, v.str);
                break;
            case DW_AT_declaration:
                d.declaration = true;
                break;
            case DW_AT_decl_file:
                d.decl_file = (v.kind == FV_I) ? (uint32_t)v.s : (uint32_t)v.u;
                break;
            case DW_AT_decl_line:
                d.decl_line = (v.kind == FV_I) ? (uint32_t)v.s : (uint32_t)v.u;
                break;
            case DW_AT_name:
                if (v.kind == FV_STR) d.name = intern(di, v.str);
                break;
            case DW_AT_type:
                d.type_ref = (uint32_t)v.u;
                d.has_type = true;
                break;
            case DW_AT_location:
                if (v.kind == FV_BLOCK) { loc = v.block; loc_len = v.blen; }
                else if (fm == DW_FORM_sec_offset) { list = (uint32_t)v.u; has_list = true; }
                else if (fm == DW_FORM_loclistx)
                {
                    /* An index into this CU's offsets, which are from their own start. */
                    const uint64_t entry = (uint64_t)rc.loclists_base + v.u * 4;
                    if (entry + 4 > rc.dloc_size)
                        break;
                    const uint8_t *e = rc.dloc + entry;
                    list = rc.loclists_base + (e[0] | (e[1] << 8) | (e[2] << 16) | ((uint32_t)e[3] << 24));
                    has_list = true;
                }
                break;
            case DW_AT_frame_base:
                if (v.kind == FV_BLOCK) { d.fb = v.block; d.fb_len = v.blen; }
                break;
            case DW_AT_low_pc:
                d.low_pc = (uint32_t)v.u;
                d.has_low = true;
                break;
            case DW_AT_high_pc:
                d.high_pc = (uint32_t)v.u;
                d.has_high = true;
                d.high_is_addr = (fm == DW_FORM_addr);
                break;
            case DW_AT_byte_size:
                d.byte_size = (uint32_t)v.u;
                d.has_byte_size = true;
                break;
            case DW_AT_encoding:
                d.encoding = (int)v.u;
                break;
            case DW_AT_count:
                d.count = v.u;
                d.has_count = true;
                break;
            case DW_AT_upper_bound:
                if (!d.has_count)
                {
                    int64_t ub = (v.kind == FV_I) ? v.s : (int64_t)v.u;
                    if (ub >= 0) { d.count = (uint64_t)ub + 1; d.has_count = true; }
                    /* A negative upper bound marks a flexible array, so the
                     * count stays unset. */
                }
                break;
            case DW_AT_data_member_location:
                if (v.kind == FV_BLOCK)
                {
                    if (v.blen >= 1 && v.block[0] == DW_OP_plus_uconst)
                        d.member_off = (uint32_t)uleb_raw(v.block + 1, v.block + v.blen, NULL);
                }
                else
                    d.member_off = (v.kind == FV_I) ? (uint32_t)v.s : (uint32_t)v.u;
                break;
            case DW_AT_data_bit_offset:
            {
                uint64_t at = v.kind == FV_I ? (uint64_t)v.s : v.u;
                d.member_off = (uint32_t)(at / 8);
                d.bit_at = (uint8_t)(at % 8);
                break;
            }
            case DW_AT_bit_size:
                d.bits = (uint8_t)(v.kind == FV_I ? v.s : (int64_t)v.u);
                break;
            case DW_AT_address_class:
                d.xram = v.u == 1; /* rp6asm.py marks a variable in XRAM so */
                break;
            case DW_AT_artificial:
                d.artificial = v.kind != FV_U || v.u;
                break;
            case DW_AT_const_value:
                if (v.kind != FV_I && v.kind != FV_U)
                    break;
                d.const_value = (v.kind == FV_I) ? v.s : (int64_t)v.u;
                d.has_const_value = true;
                break;
            default:
                break;
            }
        }
        if (!c.ok)
            break;

        d.unit = di->nunits - 1;
        if (d.tag == DW_TAG_compile_unit)
        {
            struct unit *u = &di->units[d.unit];
            u->overlay = overlays_of_unit(di->ov, rc.cu_off);
            u->has_lines = has_lines;
            u->lines = lines;
            u->zero_is_gone = d.producer && strstr(d.producer, "clang");
            u->rp6asm = d.producer && !strcmp(d.producer, "rp6asm.py");
            di->rp6asm = di->rp6asm || u->rp6asm;
        }
        d.gone = d.has_low && !d.low_pc && di->units[d.unit].zero_is_gone;
        d.piece = di->npieces;
        d.npieces = loc ? read_place(di, loc, loc_len, &rc, di->units[d.unit].zero_is_gone) : 0;
        d.range = di->nranges;
        if (has_list)
            d.nranges = read_list(di, list, &rc, di->units[d.unit].zero_is_gone);
        /* A variable that the compiler made a constant of is its value, whole. */
        else if (!loc && d.has_const_value && (d.tag == DW_TAG_variable || d.tag == DW_TAG_formal_parameter))
        {
            d.piece = di->npieces;
            add_piece(di, (struct dwarf_piece){.size = UINT32_MAX, .at = PIECE_VALUE, .value = d.const_value});
            d.npieces = di->npieces - d.piece;
        }
        if (cu->ndies == cu->room)
        {
            die_t *nd = realloc(cu->dies, (size_t)(cu->room * 2 + 256) * sizeof(die_t));
            if (!nd) break;
            cu->dies = nd;
            cu->room = cu->room * 2 + 256;
        }
        cu->dies[cu->ndies] = d;
        int idx = cu->ndies;
        cu->ndies++;

        if (a->has_children)
        {
            if (depth < stack_max)
                stack[depth] = current_parent;
            depth++;
            current_parent = idx;
        }
    }

}

/* The path of a source from the project folder, or NULL for one that is the whole
 * program. The folder is what rp6502.py put in its units, or else the unit's. */
static char *source_path(dwarf_info_t *di, const die_t *unit, const char *root)
{
    if (!unit->name || (unit->producer && !strcmp(unit->producer, "rp6asm.py")))
        return NULL;
    const char *folder = unit->folder ? unit->folder : "";
    bool whole = unit->name[0] == '/' || (unit->name[0] && unit->name[1] == ':');
    size_t size = strlen(folder) + strlen(unit->name) + 2;
    char *path = malloc(size);
    if (!path)
        return NULL;
    snprintf(path, size, "%s%s%s", whole ? "" : folder, whole ? "" : "/", unit->name);
    for (char *c = path; *c; c++)
        if (*c == '\\')
            *c = '/';
    size_t n = strlen(root);
    const char *from = path;
    if (!strncmp(path, root, n) && path[n] == '/')
        from = path + n + 1;
    char *kept = intern(di, from);
    free(path);
    return kept;
}

static dwarf_name_t *add_name(dwarf_info_t *di)
{
    if (di->nnames % 256 == 0)
    {
        dwarf_name_t *names = realloc(di->names, (size_t)(di->nnames + 256) * sizeof *names);
        if (!names)
            return NULL;
        di->names = names;
    }
    dwarf_name_t *n = &di->names[di->nnames++];
    memset(n, 0, sizeof *n);
    n->overlay = OVERLAY_NONE;
    return n;
}

static dwarf_place_t place_of(const dwarf_info_t *di, const die_t *d)
{
    return (dwarf_place_t){.pieces = di->pieces + d->piece, .count = d->npieces};
}

static const char *keep_path(void *user, const char *path)
{
    return intern(user, path);
}

/* The names of the units: their constants, variables, functions, labels and
 * structs and unions. */
static void collect_names(cu_ctx *cu, const elf_image *im)
{
    dwarf_info_t *di = cu->di;
    /* The file table of the line program of one unit, read when the first name
     * of the unit says where it is defined. */
    const char *files[256];
    int nfiles = 0, files_of = -1;
    const char *root = "";
    for (int i = 0; i < cu->ndies; i++)
        if (cu->dies[i].producer && !strcmp(cu->dies[i].producer, "rp6502.py") && cu->dies[i].folder)
            root = cu->dies[i].folder;
    const char *path = NULL;
    for (int i = 0; i < cu->ndies; i++)
    {
        die_t *d = &cu->dies[i];
        if (d->tag == DW_TAG_compile_unit)
        {
            path = source_path(di, d, *root || !d->folder ? root : d->folder);
            continue;
        }
        if (d->parent < 0 || cu->dies[d->parent].tag != DW_TAG_compile_unit || !d->name || d->declaration)
            continue;
        bool type = d->tag == DW_TAG_structure_type || d->tag == DW_TAG_union_type || d->tag == DW_TAG_typedef;
        bool code = (d->tag == DW_TAG_subprogram || d->tag == DW_TAG_label) && d->has_low;
        if (d->tag != DW_TAG_constant && d->tag != DW_TAG_variable && !type && !code)
            continue;
        dwarf_name_t *n = add_name(di);
        if (!n)
            return;
        n->name = d->name;
        n->path = path;
        n->overlay = di->units[d->unit].overlay;
        n->kind = type ? DWARF_NAME_TYPE : d->tag == DW_TAG_constant ? DWARF_NAME_DEFINE : DWARF_NAME_ADDRESS;
        n->xram = d->xram;
        n->value = d->tag == DW_TAG_constant ? d->const_value : d->low_pc;
        n->has_value = !d->gone;
        n->function = d->tag == DW_TAG_subprogram;
        n->artificial = d->artificial;
        n->sized = code && d->has_byte_size;
        n->extent = n->sized ? d->byte_size : 0;
        if (d->decl_line && di->units[d->unit].has_lines)
        {
            if (files_of != d->unit)
            {
                nfiles = dwarf_line_files(im, di->units[d->unit].lines, files, 256, keep_path, di);
                files_of = d->unit;
            }
            /* Version 5 numbers the files from 0, which is the unit's own. */
            if (d->decl_file < (uint32_t)nfiles && files[d->decl_file])
            {
                n->file = files[d->decl_file];
                n->line = (int)d->decl_line;
            }
        }
        if (d->tag == DW_TAG_variable)
            n->type = d->has_type ? build_type(cu, die_index_by_off(cu, d->type_ref), 0) : NULL;
        else if (type)
            n->type = build_type(cu, i, 0);
        if (d->tag != DW_TAG_variable)
            continue;
        uint16_t addr = 0;
        n->place = place_of(di, d);
        n->has_value = whole_place(&n->place, n->type, &addr);
        n->value = addr;
        dwarf_var_t *globals = di->nglobals % 256 ? di->globals
            : realloc(di->globals, (size_t)(di->nglobals + 256) * sizeof *globals);
        if (!globals)
            return;
        di->globals = globals;
        globals[di->nglobals++] = (dwarf_var_t){
            .name = d->name, .addr = addr, .type = n->type,
            .addr_ok = n->has_value, .place = n->place, .xram = d->xram, .overlay = n->overlay};
    }
}

static void collect_functions(cu_ctx *cu)
{
    dwarf_info_t *di = cu->di;
    for (int i = 0; i < cu->ndies; i++)
    {
        die_t *sp = &cu->dies[i];
        if (sp->tag != DW_TAG_subprogram || !sp->has_low || !sp->has_high || sp->gone)
            continue;
        func_t fn;
        memset(&fn, 0, sizeof fn);
        fn.overlay = di->units[sp->unit].overlay;
        fn.lo = sp->low_pc;
        fn.hi = sp->high_is_addr ? sp->high_pc : sp->low_pc + sp->high_pc;
        if (sp->fb && sp->fb_len)
        {
            fn.fb = malloc(sp->fb_len);
            if (fn.fb) { memcpy(fn.fb, sp->fb, sp->fb_len); fn.fb_len = sp->fb_len; }
        }
        for (int j = i + 1; j < cu->ndies && cu->dies[j].parent >= i; j++)
        {
            die_t *v = &cu->dies[j];
            if (v->tag != DW_TAG_variable && v->tag != DW_TAG_formal_parameter)
                continue;
            if (!v->name)
                continue;
            /* The scope is the nearest enclosing DIE that carries a PC range,
             * and the function itself when no block does. */
            uint32_t lo = fn.lo, hi = fn.hi;
            for (int q = v->parent; q >= 0; q = cu->dies[q].parent)
            {
                if (cu->dies[q].has_low && cu->dies[q].has_high)
                {
                    lo = cu->dies[q].low_pc;
                    hi = cu->dies[q].high_is_addr ? cu->dies[q].high_pc
                                                 : cu->dies[q].low_pc + cu->dies[q].high_pc;
                    break;
                }
                if (q == i) break;
            }
            lvar_t lv;
            memset(&lv, 0, sizeof lv);
            lv.name = v->name;
            lv.type = v->has_type ? build_type(cu, die_index_by_off(cu, v->type_ref), 0) : NULL;
            lv.place = place_of(di, v);
            lv.range = v->range;
            lv.nranges = v->nranges;
            lv.parameter = v->tag == DW_TAG_formal_parameter;
            lv.lo = lo;
            lv.hi = hi;
            lvar_t *nl = realloc(fn.locals, (fn.nlocals + 1) * sizeof(lvar_t));
            if (!nl) break;
            fn.locals = nl;
            fn.locals[fn.nlocals++] = lv;
        }
        func_t *nf = realloc(di->funcs, (di->nfuncs + 1) * sizeof(func_t));
        if (!nf) { free(fn.fb); free(fn.locals); break; }
        di->funcs = nf;
        di->funcs[di->nfuncs++] = fn;
    }

}

static int name_cmp(const void *a, const void *b)
{
    const dwarf_name_t *x = a, *y = b;
    int c = strcmp(x->name, y->name);
    if (!c)
        c = strcmp(x->path ? x->path : "", y->path ? y->path : "");
    if (!c)
        c = (int)x->kind - (int)y->kind;
    return c ? c : (x->value > y->value) - (x->value < y->value);
}

static bool same_name(const dwarf_name_t *a, const dwarf_name_t *b)
{
    return !name_cmp(a, b) && a->has_value == b->has_value && a->type == b->type && a->overlay == b->overlay;
}

/* Whether a unit has the name for more than a struct. */
static bool has_name(const dwarf_name_t *names, int n, const char *name)
{
    int lo = 0, hi = n;
    while (lo < hi)
    {
        int mid = (lo + hi) / 2;
        if (strcmp(names[mid].name, name) < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    while (lo < n && !strcmp(names[lo].name, name))
        if (names[lo++].kind != DWARF_NAME_TYPE)
            return true;
    return false;
}

/* The symbol table and its strings. False for an ELF file without them. */
static bool symbol_table(const elf_image *im, uint32_t *at, uint32_t *size, uint32_t *strings, uint32_t *strings_size)
{
    *at = *size = *strings = *strings_size = 0;
    elf_find_section(im, ".symtab", at, size);
    elf_find_section(im, ".strtab", strings, strings_size);
    return *at && *strings && (uint64_t)*at + *size <= (uint64_t)im->size &&
           (uint64_t)*strings + *strings_size <= (uint64_t)im->size;
}

/* The n of the name __rcN of an imaginary register, or -1 for another name. */
static long register_number(const char *text)
{
    char *end;
    const long n = !strncmp(text, "__rc", 4) && text[4] ? strtol(text + 4, &end, 10) : -1;
    return n >= 0 && n < 256 && !*end ? n : -1;
}

/* The absolute __rcN symbols give the zero-page address of each imaginary
 * register. The 16-bit register RSn is the pair rc[2n] and rc[2n+1]. */
static void collect_registers(dwarf_info_t *di, const elf_image *im)
{
    uint32_t at, size, strings, strings_size;
    if (!symbol_table(im, &at, &size, &strings, &strings_size))
        return;
    for (uint32_t o = 0; o + 16 <= size; o += 16)
    {
        const uint8_t *s = im->buf + at + o;
        uint32_t name = s[0] | (s[1] << 8) | (s[2] << 16) | ((uint32_t)s[3] << 24);
        uint32_t value = s[4] | (s[5] << 8) | (s[6] << 16) | ((uint32_t)s[7] << 24);
        const long n = name && name < strings_size ? register_number((const char *)im->buf + strings + name) : -1;
        if (n >= 0)
        {
            di->rc_addr[n] = (uint16_t)value;
            di->rc_known[n] = true;
        }
    }
}

/* Whether rp6asm.py made the whole program. A unit has each label of it then, and the
 * symbol table alone has the segments, the regions and the overlays. */
static bool whole_rp6asm(const dwarf_info_t *di)
{
    for (int i = 0; i < di->nunits; i++)
        if (!di->units[i].rp6asm)
            return false;
    return di->nunits > 0;
}

/* A region has no section, and its record says where it is. */
static void place_region(const overlays_t *ov, dwarf_name_t *name)
{
    for (int i = 0; i < ov->nregions; i++)
        if (!strcmp(ov->regions[i].name, name->name))
        {
            name->xram = ov->regions[i].xram;
            name->overlay = ov->regions[i].overlay;
        }
}

/* The symbol table has the names that no unit does, such as those of a library. */
static void collect_symbols(dwarf_info_t *di, const elf_image *im)
{
    uint32_t at, size, strings, strings_size;
    if (!symbol_table(im, &at, &size, &strings, &strings_size))
        return;
    const bool made = whole_rp6asm(di);
    int known = di->nnames;
    if (known)
        qsort(di->names, (size_t)known, sizeof *di->names, name_cmp);
    for (uint32_t o = 0; o + 16 <= size; o += 16)
    {
        const uint8_t *s = im->buf + at + o;
        uint32_t name = s[0] | (s[1] << 8) | (s[2] << 16) | ((uint32_t)s[3] << 24);
        uint32_t value = s[4] | (s[5] << 8) | (s[6] << 16) | ((uint32_t)s[7] << 24);
        uint32_t room = s[8] | (s[9] << 8) | (s[10] << 16) | ((uint32_t)s[11] << 24);
        int kind = s[12] & 0xf, home = s[14] | (s[15] << 8);
        if (!name || name >= strings_size || kind == 3 /* STT_SECTION */ || kind == 4 /* STT_FILE */)
            continue;
        const char *text = (const char *)im->buf + strings + name;
        const bool reg = register_number(text) >= 0;
        /* Link-time optimization gives a static that has the name of another a
         * number, as in hit.6. No name of C has a dot. */
        char *base = intern(di, text);
        char *dot = strrchr(base, '.');
        if (dot && dot[1] && strspn(dot + 1, "0123456789") == strlen(dot + 1))
            *dot = 0;
        if (has_name(di->names, known, base))
            continue;
        dwarf_name_t *add = add_name(di);
        if (!add)
            return;
        add->name = base;
        add->kind = DWARF_NAME_ADDRESS;
        add->value = value;
        add->has_value = true;
        /* A register is absolute too, but it is a place in zero page. */
        add->number = home == 0xFFF1 /* SHN_ABS */ && !reg && !made;
        add->size = room;
        add->function = kind == 2 /* STT_FUNC */;
        add->overlay = overlays_of_section(di->ov, home);
        add->xram = home < di->ov->nsections && di->ov->in_xram[home];
        add->made = made;
        if (made)
            place_region(di->ov, add);
    }
    qsort(di->names, (size_t)di->nnames, sizeof *di->names, name_cmp);
    int kept = 0;
    for (int i = 0; i < di->nnames; i++)
        if (!kept || !same_name(&di->names[kept - 1], &di->names[i]))
            di->names[kept++] = di->names[i];
    di->nnames = kept;
}

dwarf_info_t *dwarf_info_load(const elf_image *im, const overlays_t *ov)
{
    uint32_t info_off = 0, info_size = 0, abbrev_off = 0, abbrev_size = 0;
    uint32_t str_off = 0, str_size = 0, lstr_off = 0, lstr_size = 0;
    uint32_t soff_off = 0, soff_size = 0, addr_off = 0, addr_size_sec = 0;
    uint32_t loc_off = 0, loc_size = 0;
    elf_find_section(im, ".debug_loclists", &loc_off, &loc_size);
    elf_find_section(im, ".debug_info", &info_off, &info_size);
    elf_find_section(im, ".debug_abbrev", &abbrev_off, &abbrev_size);
    elf_find_section(im, ".debug_str", &str_off, &str_size);
    elf_find_section(im, ".debug_line_str", &lstr_off, &lstr_size);
    elf_find_section(im, ".debug_str_offsets", &soff_off, &soff_size);
    elf_find_section(im, ".debug_addr", &addr_off, &addr_size_sec);
    if (!info_off || !info_size || !abbrev_off ||
        (uint64_t)info_off + info_size > (uint64_t)im->size ||
        (uint64_t)abbrev_off + abbrev_size > (uint64_t)im->size)
        info_off = info_size = 0;
    /* read_form bounds a strp or line_strp offset against the section size
     * alone, so a section that runs past the end of the file would let one read
     * outside the image. Dropping such a section makes those forms resolve to
     * the empty string instead. */
    if (str_off && (uint64_t)str_off + str_size > (uint64_t)im->size)
        str_off = str_size = 0;
    if (lstr_off && (uint64_t)lstr_off + lstr_size > (uint64_t)im->size)
        lstr_off = lstr_size = 0;
    if (soff_off && (uint64_t)soff_off + soff_size > (uint64_t)im->size)
        soff_off = soff_size = 0;
    if (addr_off && (uint64_t)addr_off + addr_size_sec > (uint64_t)im->size)
        addr_off = addr_size_sec = 0;
    if (!loc_off || (uint64_t)loc_off + loc_size > (uint64_t)im->size)
        loc_off = loc_size = 0;

    dwarf_info_t *di = calloc(1, sizeof *di);
    if (!di)
        return NULL;
    di->ov = ov;
    collect_registers(di, im);
    cu_ctx cu = {.di = di};

    const char *dstr = str_off ? (const char *)(im->buf + str_off) : "";
    const char *dlstr = lstr_off ? (const char *)(im->buf + lstr_off) : NULL;
    const uint8_t *soff = soff_off ? im->buf + soff_off : NULL;
    const uint8_t *daddr = addr_off ? im->buf + addr_off : NULL;
    const uint8_t *info = im->buf + info_off;
    const uint8_t *info_end = info + info_size;
    const uint8_t *ab_base = im->buf + abbrev_off;
    const uint8_t *ab_end = ab_base + abbrev_size;

    dwarf_cur c = {info, info_end, true};
    while (c.p + 4 <= info_end && c.ok)
    {
        const uint8_t *unit_start = c.p;
        uint32_t cu_off = (uint32_t)(unit_start - info);
        uint32_t unit_len = dwarf_u32(&c);
        if (unit_len == 0 || unit_len == 0xffffffffu)
            break;
        const uint8_t *unit_end = unit_start + 4 + unit_len;
        if (unit_end > info_end) unit_end = info_end;

        uint16_t version = dwarf_u16(&c);
        if (version != 5) /* version 5 is what llvm-mos emits */
        {
            c.p = unit_end;
            continue;
        }
        /* A version 5 header continues with unit_type, address_size, and the
         * offset of this unit's abbreviations. */
        uint8_t unit_type = dwarf_u8(&c);
        uint8_t addr_size = dwarf_u8(&c);
        uint32_t ab_off = dwarf_u32(&c);
        if (unit_type != 0x01 /*DW_UT_compile*/)
        {
            c.p = unit_end; /* a skeleton or split unit has further header fields */
            continue;
        }
        if (!c.ok) break;

        abbrev_tab ab;
        memset(&ab, 0, sizeof ab);
        abbrev_parse(&ab, ab_base, ab_end, ab_off);

        read_ctx rc;
        memset(&rc, 0, sizeof rc);
        rc.addr_size = addr_size;
        rc.cu_off = cu_off;
        rc.dstr = dstr; rc.dstr_size = str_size;
        rc.dlstr = dlstr; rc.dlstr_size = lstr_size;
        rc.soff = soff; rc.soff_size = soff_size;
        rc.daddr = daddr; rc.daddr_size = addr_size_sec;
        rc.dloc = im->buf + loc_off; rc.dloc_size = loc_size;
        /* Without an explicit base, a CU's slice starts just past the eight-byte
         * section header. */
        rc.str_offsets_base = 8;
        rc.addr_base = 8;
        rc.loclists_base = 12;
        parse_cu(&cu, info, c.p, unit_end, &ab, rc);
        abbrev_free(&ab);

        c.p = unit_end;
    }

    cu.memo = calloc((size_t)cu.ndies + 1, sizeof *cu.memo);
    if (cu.memo)
    {
        collect_names(&cu, im);
        collect_functions(&cu);
    }
    free(cu.memo);
    free(cu.dies);
    collect_symbols(di, im);
    if (!di->nnames)
    {
        dwarf_info_free(di);
        return NULL;
    }
    return di;
}

void dwarf_info_free(dwarf_info_t *di)
{
    if (!di) return;
    for (size_t i = 0; i < di->nstrs; i++)
        free(di->strs[i]);
    free(di->strs);
    for (size_t i = 0; i < di->ntypes; i++)
    {
        free(di->types[i]->members);
        if (!di->types[i]->bits)
            free(di->types[i]->enums);
        free(di->types[i]);
    }
    free(di->types);
    free(di->globals);
    for (int i = 0; i < di->nfuncs; i++)
    {
        free(di->funcs[i].fb);
        free(di->funcs[i].locals);
    }
    free(di->funcs);
    free(di->names);
    free(di->units);
    free(di->pieces);
    free(di->ranges);
    free(di);
}

const dwarf_var_t *dwarf_info_globals(const dwarf_info_t *di, int *count)
{
    *count = di ? di->nglobals : 0;
    return di ? di->globals : NULL;
}

bool dwarf_info_rp6asm(const dwarf_info_t *di) { return di && di->rp6asm; }

const dwarf_name_t *dwarf_info_names(const dwarf_info_t *di, int *count)
{
    *count = di ? di->nnames : 0;
    return di ? di->names : NULL;
}

int dwarf_info_line_owner(const dwarf_info_t *di, uint32_t lines, bool *zero_is_gone)
{
    for (int i = 0; di && i < di->nunits; i++)
        if (di->units[i].has_lines && di->units[i].lines == lines)
        {
            *zero_is_gone = di->units[i].zero_is_gone;
            return di->units[i].overlay;
        }
    *zero_is_gone = false;
    return OVERLAY_NONE;
}

static const func_t *find_func(const dwarf_info_t *di, uint16_t pc)
{
    for (int i = 0; i < di->nfuncs; i++)
        if (pc >= di->funcs[i].lo && pc < di->funcs[i].hi && overlays_visible(di->ov, di->funcs[i].overlay))
            return &di->funcs[i];
    return NULL;
}

int dwarf_info_frame_reg(const dwarf_info_t *di, uint16_t pc, int32_t *offset)
{
    const func_t *fn = di ? find_func(di, pc) : NULL;
    *offset = 0;
    if (!fn || !fn->fb || fn->fb_len < 2 || (fn->fb[0] != DW_OP_regx && fn->fb[0] != DW_OP_bregx))
        return -1;
    const uint8_t *end = fn->fb + fn->fb_len, *p;
    uint64_t reg = uleb_raw(fn->fb + 1, end, &p);
    if (fn->fb[0] == DW_OP_bregx)
        *offset = (int32_t)sleb_raw(p, end);
    if (reg < DW_MOS_RS0 || reg >= DW_MOS_RS0 + DW_MOS_IMAG_MAX)
        return -1;
    return (int)(reg - DW_MOS_RS0);
}

bool dwarf_info_no_parameters(const dwarf_info_t *di, uint16_t pc)
{
    const func_t *fn = di ? find_func(di, pc) : NULL;
    for (int i = 0; fn && i < fn->nlocals; i++)
        if (fn->locals[i].parameter)
            return false;
    return fn != NULL;
}

uint16_t dwarf_info_rs(const dwarf_info_t *di, int n, uint8_t (*readmem)(uint16_t addr))
{
    int rc = n * 2;
    uint16_t zp = (di && di->rc_known[rc]) ? (uint16_t)di->rc_addr[rc] : (uint16_t)rc;
    return (uint16_t)(readmem(zp) | (readmem((uint16_t)(zp + 1)) << 8));
}

int dwarf_info_locals(const dwarf_info_t *di, uint16_t pc, uint16_t frame_base,
                      bool base_ok, const uint8_t *axy, dwarf_var_t *out, int max)
{
    if (!di)
        return 0;
    const func_t *fn = find_func(di, pc);
    if (!fn)
        return 0;

    int n = 0;
    for (int i = 0; i < fn->nlocals && n < max; i++)
    {
        const lvar_t *v = &fn->locals[i];
        if (pc < v->lo || pc >= v->hi)
            continue;
        dwarf_var_t r;
        r.name = v->name;
        r.type = v->type;
        r.addr = 0;
        r.xram = false;
        r.overlay = fn->overlay;
        r.place = v->place;
        /* Of a location list, the range that pc is in, and the narrowest of
         * them, as a default covers everything. */
        const struct dwarf_range *in = NULL;
        for (int k = 0; k < v->nranges; k++)
        {
            const struct dwarf_range *range = &di->ranges[v->range + k];
            if (pc >= range->lo && pc < range->hi && (!in || range->hi - range->lo < in->hi - in->lo))
                in = range;
        }
        if (in)
            r.place = (dwarf_place_t){.pieces = di->pieces + in->piece, .count = in->npieces};
        r.place.base = frame_base;
        r.place.running = axy != NULL;
        if (axy)
            memcpy(r.place.axy, axy, sizeof r.place.axy);
        for (int k = 0; !base_ok && k < r.place.count; k++)
            if (r.place.pieces[k].at == PIECE_FRAME)
                r.place.count = 0;
        r.addr_ok = whole_place(&r.place, v->type, &r.addr);
        out[n++] = r;
    }
    return n;
}

dw_kind_t dwarf_type_kind(const dtype_t *t) { return t ? (dw_kind_t)t->kind : DW_KIND_UNKNOWN; }
uint32_t dwarf_type_size(const dtype_t *t) { return t ? t->size : 0; }
uint32_t dwarf_type_extent(const dtype_t *t)
{
    return t && t->bits ? (uint32_t)(t->bit_at + t->bits + 7) / 8 : dwarf_type_size(t);
}
int dwarf_type_bits(const dtype_t *t, int *at)
{
    *at = t ? t->bit_at : 0;
    return t ? t->bits : 0;
}
const char *dwarf_type_name(const dtype_t *t) { return t && t->name ? t->name : "?"; }
const char *dwarf_type_plain(const dtype_t *t) { return t && t->plain ? t->plain : dwarf_type_name(t); }
int dwarf_type_encoding(const dtype_t *t) { return t ? t->encoding : 0; }

const dtype_t *dwarf_type_pointee(const dtype_t *t) { return t ? t->inner : NULL; }

const dtype_t *dwarf_type_element(const dtype_t *t, uint32_t *count)
{
    if (!t) return NULL;
    if (count) *count = t->count;
    return t->inner;
}

bool dwarf_type_count(const dtype_t *t, uint32_t *count)
{
    *count = t && t->counted ? t->rows : 0;
    return t && t->counted;
}

bool dwarf_type_only_size(const dtype_t *t)
{
    if (dwarf_type_kind(t) == DW_KIND_STRUCT)
        return !dwarf_type_member_count(t);
    const char *name = dwarf_type_name(t);
    return dwarf_type_kind(t) == DW_KIND_BASE &&
           (!strcmp(name, "byte") || !strcmp(name, "word") || !strcmp(name, "dword"));
}

const dtype_t *dwarf_type_row(const dtype_t *t) { return t ? t->row : NULL; }

bool dwarf_type_measure(const dtype_t *t, uint32_t *size)
{
    uint64_t count = 1;
    for (; t && t->kind == DW_KIND_ARRAY; t = t->row)
    {
        if (!t->counted)
            return false;
        count *= t->rows;
        if (count > UINT32_MAX)
            count = UINT32_MAX;
    }
    const uint64_t all = count * (t ? t->size : 0);
    *size = all > UINT32_MAX ? UINT32_MAX : (uint32_t)all;
    return t && t->size;
}

int dwarf_type_member_count(const dtype_t *t) { return t ? t->nmembers : 0; }

bool dwarf_type_member(const dtype_t *t, int i, const char **name,
                       uint32_t *offset, const dtype_t **type)
{
    if (!t || i < 0 || i >= t->nmembers)
        return false;
    if (name) *name = t->members[i].name;
    if (offset) *offset = t->members[i].offset;
    if (type) *type = t->members[i].type;
    return true;
}

bool dwarf_type_find(const dtype_t *t, const char *name, size_t len,
                     uint32_t *offset, const dtype_t **type)
{
    for (int i = 0; t && i < t->nmembers; i++)
    {
        const struct dmember *m = &t->members[i];
        *offset = m->offset;
        *type = m->type;
        if (!strncmp(m->name, name, len) && !m->name[len])
            return true;
        if (!m->name[0] && dwarf_type_find(m->type, name, len, offset, type))
        {
            *offset += m->offset;
            return true;
        }
    }
    return false;
}

#define NUMBER(bits, code, word) {.kind = DW_KIND_BASE, .size = (bits) / 8, .encoding = (code), .name = (char *)word #bits}
#define NUMBERS(code, word)                                                                       \
    {NUMBER(8, code, word), NUMBER(16, code, word), NUMBER(24, code, word), NUMBER(32, code, word), \
     NUMBER(40, code, word), NUMBER(48, code, word), NUMBER(56, code, word), NUMBER(64, code, word)}
static const struct dtype numbers[2][8] = {NUMBERS(DW_ATE_unsigned, "uint"), NUMBERS(DW_ATE_signed, "int")};

#define DWARF_INFO_SST(X) X(SKIP, numbers)
SST_TABLE(dwarf_info, DWARF_INFO_SST)

const dtype_t *dwarf_type_number(int size, bool is_signed) { return &numbers[is_signed][size - 1]; }

const dtype_t *dwarf_type_array(const dtype_t *row, uint32_t count, void *(*room)(void *user, size_t size), void *user)
{
    struct dtype *t = room(user, sizeof *t);
    uint32_t size;
    dwarf_type_measure(row, &size);
    const uint64_t all = (uint64_t)size * count;
    *t = (struct dtype){.kind = DW_KIND_ARRAY, .row = (struct dtype *)row, .rows = count, .counted = true,
                        .size = all > UINT32_MAX ? UINT32_MAX : (uint32_t)all};
    while (dwarf_type_kind(row) == DW_KIND_ARRAY)
        row = row->row;
    t->inner = (struct dtype *)row;
    t->count = row && row->size ? t->size / row->size : 0;
    return t;
}

const char *dwarf_type_enum_name(const dtype_t *t, int64_t value)
{
    if (!t) return NULL;
    for (int i = 0; i < t->nenums; i++)
        if (t->enums[i].value == value)
            return t->enums[i].name;
    return NULL;
}
