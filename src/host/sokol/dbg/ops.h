/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The instructions of the 65C02 as tools/rp6asm.py has them: the name, how the
 * operand is written, and the cycles of the assembler's listing, where a + is
 * one more if an index or a branch leads into another page. An opcode that the
 * assembler has no name for has an empty name. tests/rp6asm holds this table to
 * the assembler's.
 */

#ifndef _HOST_SOKOL_DBG_OPS_H_
#define _HOST_SOKOL_DBG_OPS_H_

#include <stdbool.h>
#include <stdint.h>

typedef enum
{
    OP_IMP,   /* asl */
    OP_IMM,   /* lda #1 */
    OP_ZP,    /* lda $12 */
    OP_ZPX,   /* lda $12,x */
    OP_ZPY,   /* ldx $12,y */
    OP_ABS,   /* lda $1234 */
    OP_ABSX,  /* lda $1234,x */
    OP_ABSY,  /* lda $1234,y */
    OP_INDX,  /* lda ($12,x) */
    OP_INDY,  /* lda ($12),y */
    OP_IND,   /* lda ($12) */
    OP_JIND,  /* jmp ($1234) */
    OP_JINDX, /* jmp ($1234,x) */
    OP_REL,   /* bne $1234 */
    OP_ZPREL, /* bbr0 $12,$1234 */
} op_mode_t;

typedef struct
{
    char name[5];
    uint8_t mode; /* an op_mode_t */
    uint8_t cycles;
    bool more;
} op_t;

/* The bytes of an instruction with each way to write an operand. */
static const uint8_t op_size[] = {1, 2, 2, 2, 2, 3, 3, 3, 2, 2, 2, 3, 3, 2, 3};

static const op_t ops[256] = {
    {"brk", OP_IMP, 7, false},        /* 00 */
    {"ora", OP_INDX, 6, false},       /* 01 */
    {"", OP_IMP, 0, false},           /* 02 */
    {"", OP_IMP, 0, false},           /* 03 */
    {"tsb", OP_ZP, 5, false},         /* 04 */
    {"ora", OP_ZP, 3, false},         /* 05 */
    {"asl", OP_ZP, 5, false},         /* 06 */
    {"rmb0", OP_ZP, 5, false},        /* 07 */
    {"php", OP_IMP, 3, false},        /* 08 */
    {"ora", OP_IMM, 2, false},        /* 09 */
    {"asl", OP_IMP, 2, false},        /* 0A */
    {"", OP_IMP, 0, false},           /* 0B */
    {"tsb", OP_ABS, 6, false},        /* 0C */
    {"ora", OP_ABS, 4, false},        /* 0D */
    {"asl", OP_ABS, 6, false},        /* 0E */
    {"bbr0", OP_ZPREL, 5, true},      /* 0F */
    {"bpl", OP_REL, 2, true},         /* 10 */
    {"ora", OP_INDY, 5, true},        /* 11 */
    {"ora", OP_IND, 5, false},        /* 12 */
    {"", OP_IMP, 0, false},           /* 13 */
    {"trb", OP_ZP, 5, false},         /* 14 */
    {"ora", OP_ZPX, 4, false},        /* 15 */
    {"asl", OP_ZPX, 6, false},        /* 16 */
    {"rmb1", OP_ZP, 5, false},        /* 17 */
    {"clc", OP_IMP, 2, false},        /* 18 */
    {"ora", OP_ABSY, 4, true},        /* 19 */
    {"inc", OP_IMP, 2, false},        /* 1A */
    {"", OP_IMP, 0, false},           /* 1B */
    {"trb", OP_ABS, 6, false},        /* 1C */
    {"ora", OP_ABSX, 4, true},        /* 1D */
    {"asl", OP_ABSX, 6, true},        /* 1E */
    {"bbr1", OP_ZPREL, 5, true},      /* 1F */
    {"jsr", OP_ABS, 6, false},        /* 20 */
    {"and", OP_INDX, 6, false},       /* 21 */
    {"", OP_IMP, 0, false},           /* 22 */
    {"", OP_IMP, 0, false},           /* 23 */
    {"bit", OP_ZP, 3, false},         /* 24 */
    {"and", OP_ZP, 3, false},         /* 25 */
    {"rol", OP_ZP, 5, false},         /* 26 */
    {"rmb2", OP_ZP, 5, false},        /* 27 */
    {"plp", OP_IMP, 4, false},        /* 28 */
    {"and", OP_IMM, 2, false},        /* 29 */
    {"rol", OP_IMP, 2, false},        /* 2A */
    {"", OP_IMP, 0, false},           /* 2B */
    {"bit", OP_ABS, 4, false},        /* 2C */
    {"and", OP_ABS, 4, false},        /* 2D */
    {"rol", OP_ABS, 6, false},        /* 2E */
    {"bbr2", OP_ZPREL, 5, true},      /* 2F */
    {"bmi", OP_REL, 2, true},         /* 30 */
    {"and", OP_INDY, 5, true},        /* 31 */
    {"and", OP_IND, 5, false},        /* 32 */
    {"", OP_IMP, 0, false},           /* 33 */
    {"bit", OP_ZPX, 4, false},        /* 34 */
    {"and", OP_ZPX, 4, false},        /* 35 */
    {"rol", OP_ZPX, 6, false},        /* 36 */
    {"rmb3", OP_ZP, 5, false},        /* 37 */
    {"sec", OP_IMP, 2, false},        /* 38 */
    {"and", OP_ABSY, 4, true},        /* 39 */
    {"dec", OP_IMP, 2, false},        /* 3A */
    {"", OP_IMP, 0, false},           /* 3B */
    {"bit", OP_ABSX, 4, true},        /* 3C */
    {"and", OP_ABSX, 4, true},        /* 3D */
    {"rol", OP_ABSX, 6, true},        /* 3E */
    {"bbr3", OP_ZPREL, 5, true},      /* 3F */
    {"rti", OP_IMP, 6, false},        /* 40 */
    {"eor", OP_INDX, 6, false},       /* 41 */
    {"", OP_IMP, 0, false},           /* 42 */
    {"", OP_IMP, 0, false},           /* 43 */
    {"", OP_IMP, 0, false},           /* 44 */
    {"eor", OP_ZP, 3, false},         /* 45 */
    {"lsr", OP_ZP, 5, false},         /* 46 */
    {"rmb4", OP_ZP, 5, false},        /* 47 */
    {"pha", OP_IMP, 3, false},        /* 48 */
    {"eor", OP_IMM, 2, false},        /* 49 */
    {"lsr", OP_IMP, 2, false},        /* 4A */
    {"", OP_IMP, 0, false},           /* 4B */
    {"jmp", OP_ABS, 3, false},        /* 4C */
    {"eor", OP_ABS, 4, false},        /* 4D */
    {"lsr", OP_ABS, 6, false},        /* 4E */
    {"bbr4", OP_ZPREL, 5, true},      /* 4F */
    {"bvc", OP_REL, 2, true},         /* 50 */
    {"eor", OP_INDY, 5, true},        /* 51 */
    {"eor", OP_IND, 5, false},        /* 52 */
    {"", OP_IMP, 0, false},           /* 53 */
    {"", OP_IMP, 0, false},           /* 54 */
    {"eor", OP_ZPX, 4, false},        /* 55 */
    {"lsr", OP_ZPX, 6, false},        /* 56 */
    {"rmb5", OP_ZP, 5, false},        /* 57 */
    {"cli", OP_IMP, 2, false},        /* 58 */
    {"eor", OP_ABSY, 4, true},        /* 59 */
    {"phy", OP_IMP, 3, false},        /* 5A */
    {"", OP_IMP, 0, false},           /* 5B */
    {"", OP_IMP, 0, false},           /* 5C */
    {"eor", OP_ABSX, 4, true},        /* 5D */
    {"lsr", OP_ABSX, 6, true},        /* 5E */
    {"bbr5", OP_ZPREL, 5, true},      /* 5F */
    {"rts", OP_IMP, 6, false},        /* 60 */
    {"adc", OP_INDX, 6, false},       /* 61 */
    {"", OP_IMP, 0, false},           /* 62 */
    {"", OP_IMP, 0, false},           /* 63 */
    {"stz", OP_ZP, 3, false},         /* 64 */
    {"adc", OP_ZP, 3, false},         /* 65 */
    {"ror", OP_ZP, 5, false},         /* 66 */
    {"rmb6", OP_ZP, 5, false},        /* 67 */
    {"pla", OP_IMP, 4, false},        /* 68 */
    {"adc", OP_IMM, 2, false},        /* 69 */
    {"ror", OP_IMP, 2, false},        /* 6A */
    {"", OP_IMP, 0, false},           /* 6B */
    {"jmp", OP_JIND, 6, false},       /* 6C */
    {"adc", OP_ABS, 4, false},        /* 6D */
    {"ror", OP_ABS, 6, false},        /* 6E */
    {"bbr6", OP_ZPREL, 5, true},      /* 6F */
    {"bvs", OP_REL, 2, true},         /* 70 */
    {"adc", OP_INDY, 5, true},        /* 71 */
    {"adc", OP_IND, 5, false},        /* 72 */
    {"", OP_IMP, 0, false},           /* 73 */
    {"stz", OP_ZPX, 4, false},        /* 74 */
    {"adc", OP_ZPX, 4, false},        /* 75 */
    {"ror", OP_ZPX, 6, false},        /* 76 */
    {"rmb7", OP_ZP, 5, false},        /* 77 */
    {"sei", OP_IMP, 2, false},        /* 78 */
    {"adc", OP_ABSY, 4, true},        /* 79 */
    {"ply", OP_IMP, 4, false},        /* 7A */
    {"", OP_IMP, 0, false},           /* 7B */
    {"jmp", OP_JINDX, 6, false},      /* 7C */
    {"adc", OP_ABSX, 4, true},        /* 7D */
    {"ror", OP_ABSX, 6, true},        /* 7E */
    {"bbr7", OP_ZPREL, 5, true},      /* 7F */
    {"bra", OP_REL, 3, true},         /* 80 */
    {"sta", OP_INDX, 6, false},       /* 81 */
    {"", OP_IMP, 0, false},           /* 82 */
    {"", OP_IMP, 0, false},           /* 83 */
    {"sty", OP_ZP, 3, false},         /* 84 */
    {"sta", OP_ZP, 3, false},         /* 85 */
    {"stx", OP_ZP, 3, false},         /* 86 */
    {"smb0", OP_ZP, 5, false},        /* 87 */
    {"dey", OP_IMP, 2, false},        /* 88 */
    {"bit", OP_IMM, 2, false},        /* 89 */
    {"txa", OP_IMP, 2, false},        /* 8A */
    {"", OP_IMP, 0, false},           /* 8B */
    {"sty", OP_ABS, 4, false},        /* 8C */
    {"sta", OP_ABS, 4, false},        /* 8D */
    {"stx", OP_ABS, 4, false},        /* 8E */
    {"bbs0", OP_ZPREL, 5, true},      /* 8F */
    {"bcc", OP_REL, 2, true},         /* 90 */
    {"sta", OP_INDY, 6, false},       /* 91 */
    {"sta", OP_IND, 5, false},        /* 92 */
    {"", OP_IMP, 0, false},           /* 93 */
    {"sty", OP_ZPX, 4, false},        /* 94 */
    {"sta", OP_ZPX, 4, false},        /* 95 */
    {"stx", OP_ZPY, 4, false},        /* 96 */
    {"smb1", OP_ZP, 5, false},        /* 97 */
    {"tya", OP_IMP, 2, false},        /* 98 */
    {"sta", OP_ABSY, 5, false},       /* 99 */
    {"txs", OP_IMP, 2, false},        /* 9A */
    {"", OP_IMP, 0, false},           /* 9B */
    {"stz", OP_ABS, 4, false},        /* 9C */
    {"sta", OP_ABSX, 5, false},       /* 9D */
    {"stz", OP_ABSX, 5, false},       /* 9E */
    {"bbs1", OP_ZPREL, 5, true},      /* 9F */
    {"ldy", OP_IMM, 2, false},        /* A0 */
    {"lda", OP_INDX, 6, false},       /* A1 */
    {"ldx", OP_IMM, 2, false},        /* A2 */
    {"", OP_IMP, 0, false},           /* A3 */
    {"ldy", OP_ZP, 3, false},         /* A4 */
    {"lda", OP_ZP, 3, false},         /* A5 */
    {"ldx", OP_ZP, 3, false},         /* A6 */
    {"smb2", OP_ZP, 5, false},        /* A7 */
    {"tay", OP_IMP, 2, false},        /* A8 */
    {"lda", OP_IMM, 2, false},        /* A9 */
    {"tax", OP_IMP, 2, false},        /* AA */
    {"", OP_IMP, 0, false},           /* AB */
    {"ldy", OP_ABS, 4, false},        /* AC */
    {"lda", OP_ABS, 4, false},        /* AD */
    {"ldx", OP_ABS, 4, false},        /* AE */
    {"bbs2", OP_ZPREL, 5, true},      /* AF */
    {"bcs", OP_REL, 2, true},         /* B0 */
    {"lda", OP_INDY, 5, true},        /* B1 */
    {"lda", OP_IND, 5, false},        /* B2 */
    {"", OP_IMP, 0, false},           /* B3 */
    {"ldy", OP_ZPX, 4, false},        /* B4 */
    {"lda", OP_ZPX, 4, false},        /* B5 */
    {"ldx", OP_ZPY, 4, false},        /* B6 */
    {"smb3", OP_ZP, 5, false},        /* B7 */
    {"clv", OP_IMP, 2, false},        /* B8 */
    {"lda", OP_ABSY, 4, true},        /* B9 */
    {"tsx", OP_IMP, 2, false},        /* BA */
    {"", OP_IMP, 0, false},           /* BB */
    {"ldy", OP_ABSX, 4, true},        /* BC */
    {"lda", OP_ABSX, 4, true},        /* BD */
    {"ldx", OP_ABSY, 4, true},        /* BE */
    {"bbs3", OP_ZPREL, 5, true},      /* BF */
    {"cpy", OP_IMM, 2, false},        /* C0 */
    {"cmp", OP_INDX, 6, false},       /* C1 */
    {"", OP_IMP, 0, false},           /* C2 */
    {"", OP_IMP, 0, false},           /* C3 */
    {"cpy", OP_ZP, 3, false},         /* C4 */
    {"cmp", OP_ZP, 3, false},         /* C5 */
    {"dec", OP_ZP, 5, false},         /* C6 */
    {"smb4", OP_ZP, 5, false},        /* C7 */
    {"iny", OP_IMP, 2, false},        /* C8 */
    {"cmp", OP_IMM, 2, false},        /* C9 */
    {"dex", OP_IMP, 2, false},        /* CA */
    {"wai", OP_IMP, 3, false},        /* CB */
    {"cpy", OP_ABS, 4, false},        /* CC */
    {"cmp", OP_ABS, 4, false},        /* CD */
    {"dec", OP_ABS, 6, false},        /* CE */
    {"bbs4", OP_ZPREL, 5, true},      /* CF */
    {"bne", OP_REL, 2, true},         /* D0 */
    {"cmp", OP_INDY, 5, true},        /* D1 */
    {"cmp", OP_IND, 5, false},        /* D2 */
    {"", OP_IMP, 0, false},           /* D3 */
    {"", OP_IMP, 0, false},           /* D4 */
    {"cmp", OP_ZPX, 4, false},        /* D5 */
    {"dec", OP_ZPX, 6, false},        /* D6 */
    {"smb5", OP_ZP, 5, false},        /* D7 */
    {"cld", OP_IMP, 2, false},        /* D8 */
    {"cmp", OP_ABSY, 4, true},        /* D9 */
    {"phx", OP_IMP, 3, false},        /* DA */
    {"stp", OP_IMP, 3, false},        /* DB */
    {"", OP_IMP, 0, false},           /* DC */
    {"cmp", OP_ABSX, 4, true},        /* DD */
    {"dec", OP_ABSX, 7, false},       /* DE */
    {"bbs5", OP_ZPREL, 5, true},      /* DF */
    {"cpx", OP_IMM, 2, false},        /* E0 */
    {"sbc", OP_INDX, 6, false},       /* E1 */
    {"", OP_IMP, 0, false},           /* E2 */
    {"", OP_IMP, 0, false},           /* E3 */
    {"cpx", OP_ZP, 3, false},         /* E4 */
    {"sbc", OP_ZP, 3, false},         /* E5 */
    {"inc", OP_ZP, 5, false},         /* E6 */
    {"smb6", OP_ZP, 5, false},        /* E7 */
    {"inx", OP_IMP, 2, false},        /* E8 */
    {"sbc", OP_IMM, 2, false},        /* E9 */
    {"nop", OP_IMP, 2, false},        /* EA */
    {"", OP_IMP, 0, false},           /* EB */
    {"cpx", OP_ABS, 4, false},        /* EC */
    {"sbc", OP_ABS, 4, false},        /* ED */
    {"inc", OP_ABS, 6, false},        /* EE */
    {"bbs6", OP_ZPREL, 5, true},      /* EF */
    {"beq", OP_REL, 2, true},         /* F0 */
    {"sbc", OP_INDY, 5, true},        /* F1 */
    {"sbc", OP_IND, 5, false},        /* F2 */
    {"", OP_IMP, 0, false},           /* F3 */
    {"", OP_IMP, 0, false},           /* F4 */
    {"sbc", OP_ZPX, 4, false},        /* F5 */
    {"inc", OP_ZPX, 6, false},        /* F6 */
    {"smb7", OP_ZP, 5, false},        /* F7 */
    {"sed", OP_IMP, 2, false},        /* F8 */
    {"sbc", OP_ABSY, 4, true},        /* F9 */
    {"plx", OP_IMP, 4, false},        /* FA */
    {"", OP_IMP, 0, false},           /* FB */
    {"", OP_IMP, 0, false},           /* FC */
    {"sbc", OP_ABSX, 4, true},        /* FD */
    {"inc", OP_ABSX, 7, false},       /* FE */
    {"bbs7", OP_ZPREL, 5, true},      /* FF */
};

#endif /* _HOST_SOKOL_DBG_OPS_H_ */
