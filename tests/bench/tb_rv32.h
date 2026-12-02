/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _TESTS_BENCH_TB_RV32_H_
#define _TESTS_BENCH_TB_RV32_H_

#include <cstdint>
#include <vector>

/* Enough RV32I for the soft CPU programs the machine tests write, which
 * tb_ram_put puts at the soft CPU's address 0. */
enum
{
    X0 = 0,
    S0 = 8,
    S1 = 9,
    T0 = 5,
    T1 = 6,
    T2 = 7,
    A0 = 10,
    A1 = 11,
    A2 = 12,
    A3 = 13,
    A4 = 14,
    A5 = 15
};

struct prog_t
{
    std::vector<uint32_t> w;

    uint32_t here() const { return (uint32_t)w.size() * 4; }
    void i_type(int32_t imm, int rs1, int f3, int rd, int op)
    {
        w.push_back(((uint32_t)imm & 0xFFFu) << 20 | rs1 << 15 | f3 << 12
                    | rd << 7 | op);
    }
    void r_type(int f7, int rs2, int rs1, int f3, int rd)
    {
        w.push_back((uint32_t)f7 << 25 | rs2 << 20 | rs1 << 15 | f3 << 12
                    | rd << 7 | 0x33u);
    }
    void s_type(int32_t imm, int rs2, int rs1, int f3)
    {
        uint32_t u = (uint32_t)imm;
        w.push_back((u >> 5 & 0x7Fu) << 25 | rs2 << 20 | rs1 << 15
                    | f3 << 12 | (u & 0x1Fu) << 7 | 0x23u);
    }
    void li(int rd, uint32_t v)
    {
        uint32_t up = (v + 0x800u) >> 12;
        w.push_back(up << 12 | rd << 7 | 0x37u);
        i_type((int32_t)(v - (up << 12)), rd, 0, rd, 0x13);
    }
    void addi(int rd, int rs1, int32_t imm) { i_type(imm, rs1, 0, rd, 0x13); }
    void andi(int rd, int rs1, int32_t imm) { i_type(imm, rs1, 7, rd, 0x13); }
    void slli(int rd, int rs1, int sh) { i_type(sh, rs1, 1, rd, 0x13); }
    void srli(int rd, int rs1, int sh) { i_type(sh, rs1, 5, rd, 0x13); }
    void xor_(int rd, int rs1, int rs2) { r_type(0, rs2, rs1, 4, rd); }
    void lw(int rd, int32_t off, int rs1) { i_type(off, rs1, 2, rd, 0x03); }
    void lbu(int rd, int32_t off, int rs1) { i_type(off, rs1, 4, rd, 0x03); }
    void sw(int rs2, int32_t off, int rs1) { s_type(off, rs2, rs1, 2); }
    void sb(int rs2, int32_t off, int rs1) { s_type(off, rs2, rs1, 0); }
    /* A branch back to at, taken when rs1 and rs2 compare as f3 says. */
    void b_back(int f3, int rs1, int rs2, uint32_t at)
    {
        uint32_t u = at - here();
        w.push_back((u >> 12 & 1u) << 31 | (u >> 5 & 0x3Fu) << 25
                    | rs2 << 20 | rs1 << 15 | f3 << 12 | (u >> 1 & 0xFu) << 8
                    | (u >> 11 & 1u) << 7 | 0x63u);
    }
    /* A jump back to at. */
    void j_back(uint32_t at)
    {
        uint32_t u = at - here();
        w.push_back((u >> 20 & 1u) << 31 | (u >> 1 & 0x3FFu) << 21
                    | (u >> 11 & 1u) << 20 | (u >> 12 & 0xFFu) << 12 | 0x6Fu);
    }
    void spin() { w.push_back(0x0000006Fu); }

    /* The next number of the xorshift32 in rd, using tmp. */
    void xorshift(int rd, int tmp)
    {
        slli(tmp, rd, 13);
        xor_(rd, rd, tmp);
        srli(tmp, rd, 17);
        xor_(rd, rd, tmp);
        slli(tmp, rd, 5);
        xor_(rd, rd, tmp);
    }

    /* A wait of 1 to mask + 1 turns of a loop, as the low bits of rs say,
     * using tmp. */
    void wait_random(int rs, int tmp, int32_t mask)
    {
        andi(tmp, rs, mask);
        addi(tmp, tmp, 1);
        uint32_t at = here();
        addi(tmp, tmp, -1);
        b_back(1, tmp, X0, at);
    }

    /* MACH_HOLD on, then wait for MACH_HELD. a0 holds the window. */
    void hold()
    {
        li(A0, 0x90000000u);
        li(T0, 1);
        sw(T0, 0x00, A0);
        uint32_t at = here();
        lw(T1, 0x00, A0);
        andi(T1, T1, 2);
        b_back(0, T1, X0, at);
    }
};

/* wiring.sv's JAM_DATA words, and ST_SEL's group and word for each. */
static const int JAM_WORDS = 15;
static inline uint32_t st_pick(int k)
{
    if (k < 5)
        return 1u << 3 | (uint32_t)k;
    if (k < 12)
        return 2u << 3 | (uint32_t)(k - 5);
    if (k < 14)
        return (uint32_t)(k - 12);
    return 3u << 3;
}

#endif /* _TESTS_BENCH_TB_RV32_H_ */
