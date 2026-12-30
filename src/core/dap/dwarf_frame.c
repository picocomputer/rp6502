/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/dap/dwarf_frame.h"
#include "core/dap/dwarf_cursor.h"
#include "core/dap/dwarf_elf.h"

#include <stdlib.h>
#include <string.h>

/* The DWARF register numbers of llvm-mos that a rule here can name. */
enum
{
    REG_P = 3,
    REG_S = 4,
    REG_PC = 5,
    REG_RC30 = 0x2001e,
    REG_RC31 = 0x2001f,
    REG_RS0 = 0x30000,
    REG_RS15 = 0x3000f,
};

/* CFA_advance_loc and CFA_restore are opcodes in the top two bits of the byte,
 * with their operand in the low six. The rest are whole bytes, with those two
 * bits clear. */
enum
{
    CFA_advance_loc = 0x40,
    CFA_restore = 0xc0,
    CFA_nop = 0x00,
    CFA_advance_loc1 = 0x02,
    CFA_advance_loc2 = 0x03,
    CFA_advance_loc4 = 0x04,
    CFA_restore_extended = 0x06,
    CFA_undefined = 0x07,
    CFA_same_value = 0x08,
    CFA_remember_state = 0x0a,
    CFA_restore_state = 0x0b,
    CFA_def_cfa_expression = 0x0f,
    CFA_expression = 0x10,
    CFA_val_expression = 0x16,
};

enum
{
    OP_const1u = 0x08,
    OP_const2u = 0x0a,
    OP_and = 0x1a,
    OP_or = 0x21,
    OP_plus_uconst = 0x23,
    OP_shl = 0x24,
    OP_breg4 = 0x74,
    OP_bregx = 0x92,
    OP_deref_size = 0x94,
};

typedef struct
{
    uint32_t off; /* within .debug_frame, which is what an FDE's CIE_pointer holds */
    uint32_t code_align;
    const uint8_t *insns;
    uint32_t insns_len;
} cie_t;

typedef struct
{
    uint32_t cie_off;
    uint32_t initial_loc;
    uint32_t range;
    int overlay;
    const uint8_t *insns;
    uint32_t insns_len;
} fde_t;

struct dwarf_frame
{
    const overlays_t *ov;
    uint8_t *frame; /* a private copy, because the insns pointers outlive the ELF image */
    cie_t *cies;
    int ncies;
    fde_t *fdes;
    int nfdes;
};

enum
{
    RULE_NONE = 0, /* the caller's value is not known */
    RULE_SAME,     /* value = current value */
    RULE_EXPR,     /* value = the byte at the address expr gives */
    RULE_VAL_EXPR, /* value = what expr gives */
};
typedef struct
{
    int type;
    const uint8_t *expr;
    uint32_t elen;
} rule_t;

enum
{
    SLOT_PC,
    SLOT_S,
    SLOT_P,
    SLOT_RS0,
    SLOT_RC30,
    SLOT_RC31,
    SLOTS,
};
typedef struct
{
    rule_t r[SLOTS];
} row_t;

/* The slot of a register, or -1 for one this unwinder does not recover. */
static int slot_for(uint64_t reg)
{
    switch (reg)
    {
    case REG_PC: return SLOT_PC;
    case REG_S: return SLOT_S;
    case REG_P: return SLOT_P;
    case REG_RS0: return SLOT_RS0;
    case REG_RC30: return SLOT_RC30;
    case REG_RC31: return SLOT_RC31;
    }
    return -1;
}

/* False when the expression reads a register whose value is not known, or has
 * an opcode llvm-mos does not write. */
static bool eval_expr(const rule_t *r, const dwarf_regs_t *regs,
                      uint8_t (*rd)(uint16_t), uint16_t *out)
{
    uint32_t st[8];
    int sp = 0;
    dwarf_cur c = {r->expr, r->expr + r->elen, true};
    while (c.p < c.end && c.ok)
    {
        uint8_t op = dwarf_u8(&c);
        switch (op)
        {
        case OP_const1u:
        case OP_const2u:
        case OP_breg4:
        case OP_bregx:
        {
            uint32_t v;
            if (op == OP_const1u)
                v = dwarf_u8(&c);
            else if (op == OP_const2u)
                v = dwarf_u16(&c);
            else
            {
                uint64_t reg = (op == OP_breg4) ? REG_S : dwarf_uleb(&c);
                if (reg == REG_S)
                    v = regs->s;
                else if (reg == REG_RS0 && regs->rs0_ok)
                    v = regs->rs0;
                else if (reg == REG_RS15 && regs->rs15_ok)
                    v = regs->rs15;
                else
                    return false;
                v += (uint32_t)dwarf_sleb(&c);
            }
            if (sp == (int)(sizeof st / sizeof *st))
                return false;
            st[sp++] = v;
            break;
        }
        case OP_and:
        case OP_or:
        case OP_shl:
        {
            if (sp < 2)
                return false;
            uint32_t b = st[--sp];
            uint32_t *a = &st[sp - 1];
            *a = (op == OP_and) ? (*a & b) : (op == OP_or) ? (*a | b) : (b < 32) ? (*a << b) : 0;
            break;
        }
        case OP_plus_uconst:
            if (sp < 1)
                return false;
            st[sp - 1] += (uint32_t)dwarf_uleb(&c);
            break;
        case OP_deref_size:
            if (sp < 1 || dwarf_u8(&c) != 1)
                return false;
            st[sp - 1] = rd((uint16_t)st[sp - 1]);
            break;
        default:
            return false;
        }
    }
    if (!c.ok || sp < 1)
        return false;
    *out = (uint16_t)st[sp - 1];
    return true;
}

/* Runs the instructions into row, stopping where a row would begin past target.
 * The restore opcodes copy from init, the row the CIE built, so init is NULL
 * only while the CIE's own instructions are running. False on an instruction
 * llvm-mos does not write: its operands have no known size, so nothing after it
 * can be read. */
static bool run_insns(const uint8_t *insns, uint32_t len, row_t *row, const row_t *init,
                      uint32_t code_align, uint32_t loc, uint32_t target)
{
    dwarf_cur c = {insns, insns + len, true};
    row_t stack[8];
    int depth = 0;
    while (c.p < c.end && c.ok)
    {
        uint8_t op = dwarf_u8(&c);
        uint32_t operand = op & 0x3f;
        if ((op & 0xc0) == CFA_advance_loc || (op & 0xc0) == CFA_restore)
            op &= 0xc0;
        switch (op)
        {
        case CFA_nop:
            break;
        case CFA_advance_loc:
        case CFA_advance_loc1:
        case CFA_advance_loc2:
        case CFA_advance_loc4:
            if (op == CFA_advance_loc1)
                operand = dwarf_u8(&c);
            else if (op == CFA_advance_loc2)
                operand = dwarf_u16(&c);
            else if (op == CFA_advance_loc4)
                operand = dwarf_u32(&c);
            loc += operand * code_align;
            if (loc > target)
                return c.ok;
            break;
        case CFA_restore:
        case CFA_restore_extended:
        {
            int i = slot_for(op == CFA_restore ? operand : dwarf_uleb(&c));
            if (i >= 0 && init)
                row->r[i] = init->r[i];
            break;
        }
        case CFA_undefined:
        case CFA_same_value:
        {
            int i = slot_for(dwarf_uleb(&c));
            if (i >= 0)
                row->r[i].type = (op == CFA_undefined) ? RULE_NONE : RULE_SAME;
            break;
        }
        case CFA_remember_state:
            if (depth == (int)(sizeof stack / sizeof *stack))
                return false;
            stack[depth++] = *row;
            break;
        case CFA_restore_state:
            if (depth == 0)
                return false;
            *row = stack[--depth];
            break;
        case CFA_def_cfa_expression: /* no rule of llvm-mos is relative to the CFA */
        case CFA_expression:
        case CFA_val_expression:
        {
            int i = (op == CFA_def_cfa_expression) ? -1 : slot_for(dwarf_uleb(&c));
            uint64_t n = dwarf_uleb(&c);
            if (n > (uint64_t)(c.end - c.p))
                return false;
            if (i >= 0)
                row->r[i] = (rule_t){(op == CFA_expression) ? RULE_EXPR : RULE_VAL_EXPR,
                                     c.p, (uint32_t)n};
            c.p += n;
            break;
        }
        default:
            return false;
        }
    }
    return c.ok;
}

static const cie_t *find_cie(const dwarf_frame_t *df, uint32_t off)
{
    for (int i = 0; i < df->ncies; i++)
        if (df->cies[i].off == off)
            return &df->cies[i];
    return NULL;
}

static const fde_t *find_fde(const dwarf_frame_t *df, uint16_t pc)
{
    for (int i = 0; i < df->nfdes; i++)
        if (pc >= df->fdes[i].initial_loc && pc < df->fdes[i].initial_loc + df->fdes[i].range &&
            overlays_visible(df->ov, df->fdes[i].overlay))
            return &df->fdes[i];
    return NULL;
}

/* The caller's value of one register. */
static bool apply_rule(const rule_t *r, const dwarf_regs_t *regs,
                       uint8_t (*rd)(uint16_t), uint16_t *out)
{
    if (r->type != RULE_EXPR && r->type != RULE_VAL_EXPR)
        return false;
    if (!eval_expr(r, regs, rd, out))
        return false;
    if (r->type == RULE_EXPR)
        *out = rd(*out);
    return true;
}

bool dwarf_frame_step(const dwarf_frame_t *df, dwarf_regs_t *regs,
                      uint8_t (*readmem)(uint16_t))
{
    const fde_t *fde = df ? find_fde(df, regs->at) : NULL;
    const cie_t *cie = fde ? find_cie(df, fde->cie_off) : NULL;
    if (!cie)
        return false;

    /* The CIE program builds the initial row, running to its end because no
     * address can pass a target of 0xffffffff, and the FDE program then advances
     * that row to the address. */
    row_t init;
    memset(&init, 0, sizeof init);
    if (!run_insns(cie->insns, cie->insns_len, &init, NULL,
                   cie->code_align, fde->initial_loc, 0xffffffffu))
        return false;
    row_t row = init;
    if (!run_insns(fde->insns, fde->insns_len, &row, &init,
                   cie->code_align, fde->initial_loc, regs->at))
        return false;

    dwarf_regs_t up;
    memset(&up, 0, sizeof up);
    if (!apply_rule(&row.r[SLOT_PC], regs, readmem, &up.pc) ||
        !apply_rule(&row.r[SLOT_S], regs, readmem, &up.s))
        return false;
    if (row.r[SLOT_RS0].type == RULE_SAME)
    {
        up.rs0 = regs->rs0;
        up.rs0_ok = regs->rs0_ok;
    }
    else
        up.rs0_ok = apply_rule(&row.r[SLOT_RS0], regs, readmem, &up.rs0);
    uint16_t lo, hi;
    if (apply_rule(&row.r[SLOT_RC30], regs, readmem, &lo) &&
        apply_rule(&row.r[SLOT_RC31], regs, readmem, &hi))
    {
        up.rs15 = (uint16_t)(lo | (hi << 8));
        up.rs15_ok = true;
    }
    /* Only an interrupt handler has a rule for P. An interrupt returns to the
     * instruction it came before, and a JSR to the one after itself. */
    bool interrupt = row.r[SLOT_P].type != RULE_NONE;
    up.at = interrupt ? up.pc : (uint16_t)(up.pc - 1);
    *regs = up;
    return true;
}

bool dwarf_frame_has(const dwarf_frame_t *df, uint16_t pc)
{
    return df && find_fde(df, pc) != NULL;
}

dwarf_frame_t *dwarf_frame_load(const elf_image *im, const overlays_t *ov)
{
    uint32_t fr_off = 0, fr_size = 0;
    if (!elf_find_section(im, ".debug_frame", &fr_off, &fr_size) ||
        !fr_size || (uint64_t)fr_off + fr_size > (uint64_t)im->size)
        return NULL;

    dwarf_frame_t *df = calloc(1, sizeof *df);
    if (!df)
        return NULL;
    df->ov = ov;
    df->frame = malloc(fr_size);
    if (!df->frame) { free(df); return NULL; }
    memcpy(df->frame, im->buf + fr_off, fr_size);

    const uint8_t *base = df->frame;
    dwarf_cur c = {base, base + fr_size, true};
    while (c.p + 4 <= c.end && c.ok)
    {
        const uint8_t *ent = c.p;
        uint32_t entry_off = (uint32_t)(ent - base);
        uint32_t length = dwarf_u32(&c);
        if (length == 0 || length == 0xffffffffu)
            break; /* a zero length terminates the section and 0xffffffff means 64-bit DWARF */
        const uint8_t *ent_end = c.p + length;
        if (ent_end > c.end)
            ent_end = c.end;
        uint32_t id = dwarf_u32(&c);
        if (id == 0xffffffffu)
        {
            /* A CIE_id of 0xffffffff marks this entry a CIE rather than an FDE.
             * llvm-mos writes version 4, with no augmentation and with 4-byte
             * addresses. */
            uint8_t version = dwarf_u8(&c);
            uint8_t augmentation = dwarf_u8(&c);
            uint8_t address_size = dwarf_u8(&c);
            (void)dwarf_u8(&c); /* segment_selector_size */
            uint32_t code_align = (uint32_t)dwarf_uleb(&c);
            (void)dwarf_sleb(&c); /* data_alignment_factor */
            (void)dwarf_uleb(&c); /* return_address_register */
            if (version != 4 || augmentation != 0 || address_size != 4)
            {
                c.p = ent_end;
                continue;
            }
            cie_t *nc = realloc(df->cies, (df->ncies + 1) * sizeof(cie_t));
            if (!nc) break;
            df->cies = nc;
            cie_t *ci = &df->cies[df->ncies++];
            ci->off = entry_off;
            ci->code_align = code_align;
            ci->insns = c.p;
            ci->insns_len = (uint32_t)(ent_end - c.p);
        }
        else
        {
            uint32_t initial_loc = dwarf_u32(&c);
            uint32_t range = dwarf_u32(&c);
            fde_t *nf = realloc(df->fdes, (df->nfdes + 1) * sizeof(fde_t));
            if (!nf) break;
            df->fdes = nf;
            fde_t *fd = &df->fdes[df->nfdes++];
            fd->cie_off = id;
            fd->overlay = overlays_of_cie(ov, id);
            fd->initial_loc = initial_loc;
            fd->range = range;
            fd->insns = c.p;
            fd->insns_len = (uint32_t)(ent_end - c.p);
        }
        c.p = ent_end;
    }

    if (df->nfdes == 0)
    {
        dwarf_frame_free(df);
        return NULL;
    }
    return df;
}

void dwarf_frame_free(dwarf_frame_t *df)
{
    if (!df)
        return;
    free(df->frame);
    free(df->cies);
    free(df->fdes);
    free(df);
}
