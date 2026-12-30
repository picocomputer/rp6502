/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Runs the fixture, notes every call and return the CPU makes, and at every
 * instruction compares those notes with what .debug_frame says.
 */

#include "core/dap/dbg.h"
#include "core/dap/dwarf_frame.h"
#include "core/dap/dwarf_info.h"
#include "core/sys/sys.h"
#include "core/wdc/cpu.h"
#include "core/wdc/sram.h"
#include "emu_boot.h"
#include "chips/chips/w65c02.h"

#include <string.h>

enum
{
    OP_BRK = 0x00,
    OP_JSR = 0x20,
    OP_RTI = 0x40,
    OP_PHA = 0x48,
    OP_RTS = 0x60,
    OP_PLA = 0x68,
    OP_PHX = 0xDA,
    OP_STA_ZP = 0x85,
};

static dwarf_frame_t *df;
static dwarf_info_t *di;
static dwarf_regs_t calls[64]; /* the callers, outermost first */
static int depth;
static dwarf_regs_t last; /* the registers at the instruction before this one */
static uint8_t last_op, last_operand;
static bool rs0_split;    /* one byte of RS0 has changed and the other has not */
/* The code uses A for something else until the PLA. clang 24 writes no rule for
 * such a PHA, so what .debug_frame says is wrong there. A PHA before a PHX is an
 * interrupt handler's save, which does have a rule. */
static bool a_pushed;

static int checked, interrupted, sized_known, wrong;
static uint16_t wrong_pc;

static uint8_t rd(uint16_t a) { return sram[a]; }

static dwarf_regs_t live(uint16_t pc)
{
    return (dwarf_regs_t){
        .pc = pc,
        .at = pc,
        .s = (uint16_t)(0x100 | w65c02_s((w65c02_t *)cpu_chip())),
        .rs0 = dwarf_info_rs(di, 0, rd),
        .rs15 = dwarf_info_rs(di, 15, rd),
        .rs0_ok = true,
        .rs15_ok = true,
    };
}

static void note_instruction(uint16_t pc)
{
    uint8_t op = last_op;
    if (op == OP_JSR || op == OP_BRK)
    {
        dwarf_regs_t caller = last;
        caller.pc = (uint16_t)(last.pc + (op == OP_JSR ? 3 : 2));
        caller.at = (uint16_t)(op == OP_JSR ? caller.pc - 1 : caller.pc);
        calls[depth++] = caller;
    }
    else if (op == OP_RTS || op == OP_RTI)
        depth--;
    else if (op == OP_STA_ZP && last_operand < 2)
        rs0_split = last_operand == 0;
    else if (op == OP_PHA && sram[pc] != OP_PHX)
        a_pushed = true;
    else if (op == OP_PLA)
        a_pushed = false;
}

static bool at_instruction(uint16_t pc)
{
    if (last.pc)
        note_instruction(pc);
    last = live(pc);
    last_op = pc == 0xFFF7 ? OP_RTS : sram[pc]; /* the RIA supplies the one at $FFF7 */
    last_operand = sram[(uint16_t)(pc + 1)];
    if (a_pushed)
        return false;
    dwarf_regs_t regs = last;
    bool no_rs0 = false; /* the way to RS0 goes through an RS15 that is not known */
    for (int i = depth; dwarf_frame_has(df, regs.at); )
    {
        no_rs0 |= dwarf_info_frame_reg(di, regs.at) == 15 && !regs.rs15_ok;
        bool ok = dwarf_frame_step(df, &regs, rd) && --i >= 0;
        const dwarf_regs_t *want = &calls[ok ? i : 0];
        ok = ok && regs.pc == want->pc && regs.at == want->at && regs.s == want->s &&
             (regs.rs0_ok ? rs0_split || regs.rs0 == want->rs0 : no_rs0) &&
             (rs0_split || !regs.rs15_ok || regs.rs15 == want->rs15);
        if (!ok)
        {
            if (!wrong++)
                wrong_pc = pc;
            break;
        }
        checked++;
        interrupted += regs.at == regs.pc;
        sized_known += regs.rs15_ok && dwarf_info_frame_reg(di, regs.at) == 15;
    }
    return false;
}

/* catches: a wrong rule at any one instruction, such as inside a prologue. */
UTEST(dwarf_frame, matches_the_calls_the_cpu_made)
{
    df = dwarf_frame_load(TEST_ELF);
    di = dwarf_info_load(TEST_ELF);
    ASSERT_TRUE(df && di);
    ASSERT_TRUE(emu_restart(TEST_FIXTURE));
    dbg_set_active(true);
    dbg_set_break_filter(at_instruction);
    for (int a = 0x200; a <= 0xFFFF; a++)
        dbg_add_breakpoint((uint16_t)a);
    for (int i = 0; i < 60 && sys_running(); i++)
        emu_frames(1);
    dbg_set_break_filter(NULL);
    dbg_clear_breakpoints();
    dbg_set_active(false);
    ASSERT_FALSE(sys_running());
    EXPECT_EQ(wrong_pc, 0);
    EXPECT_EQ(wrong, 0);
    EXPECT_GT(checked, 1000);
    EXPECT_GT(interrupted, 0);
    EXPECT_GT(sized_known, 0);
    dwarf_frame_free(df);
    dwarf_info_free(di);
}

UTEST_MAIN_EMU()
