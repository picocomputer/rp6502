/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "host/sokol/cli/hold.h"
#include "core/dap/dbg.h"
#include "core/dap/program.h"
#include "core/sys/sys.h"
#include "core/wdc/bus.h"
#include "core/wdc/cpu.h"
#include "core/wdc/sram.h"
#include "chips/chips/w65c02.h"
#include <string.h>

typedef enum
{
    HOLD_NOTHING,
    HOLD_NEXT,
    HOLD_AT,
    HOLD_CALL,   /* until the 6502 stands and the routine can begin */
    HOLD_RETURN, /* until the routine returns */
    HOLD_UNDO,   /* until the 6502 stands and the call can be undone */
} hold_for_t;

static struct
{
    hold_for_t for_what;
    bool activated; /* the debugger is on only for this */

    uint16_t at;
    int overlay;

    uint16_t routine;
    int registers[3];
    bool returned; /* the registers are those of the routine */
    struct
    {
        uint16_t pc;
        uint8_t a, x, y, s, p;
        cpu_hold_t hold;
        uint32_t interrupts;
    } kept;
} hold;

void hold_reset(void)
{
    memset(&hold, 0, sizeof hold);
    dbg_stop_when(NULL);
}

/* The 6502 is between two instructions, and stays there while nothing runs it. */
static bool hold_between(void)
{
    uint16_t pc;
    uint8_t sp;
    return cpu_fetch(&pc, &sp, false) != CPU_FETCH_NONE;
}

static bool hold_any(uint16_t pc, bool runs)
{
    (void)pc;
    (void)runs;
    return true;
}

static bool hold_reached(uint16_t pc, bool runs)
{
    if (!runs || pc != hold.at)
        return false;
    if (hold.overlay < 0)
        return true;
    program_look();
    return overlays_visible(program_overlays(), hold.overlay);
}

/* The routine returns to where the program stands, with the stack as it was. */
static bool hold_returned(uint16_t pc, bool runs)
{
    return runs && pc == hold.kept.pc && w65c02_s(cpu_chip()) == hold.kept.s;
}

/* The debugger is on while it is waited for, and while the 6502 stands. */
static void hold_stop_when(bool (*when)(uint16_t pc, bool runs))
{
    if (!dbg_is_active())
    {
        hold.activated = true;
        dbg_set_active(true);
    }
    dbg_stop_when(when);
}

bool hold_taken(void) { return dbg_is_stopped() && !dbg_stopped_when() && sys_running(); }

void hold_put_back(void)
{
    dbg_before_going(NULL);
    if (!hold.returned)
        return;
    w65c02_t *cpu = cpu_chip();
    w65c02_set_a(cpu, hold.kept.a);
    w65c02_set_x(cpu, hold.kept.x);
    w65c02_set_y(cpu, hold.kept.y);
    w65c02_set_p(cpu, hold.kept.p);
    hold.returned = false;
}

void hold_go(void)
{
    if (dbg_is_stopped())
        dbg_go_on(true);
    if (hold.activated && hold.for_what == HOLD_NOTHING)
    {
        dbg_set_active(false);
        hold.activated = false;
    }
}

void hold_next(void)
{
    hold.for_what = HOLD_NEXT;
    if (!dbg_is_stopped())
        hold_stop_when(hold_any);
}

void hold_at(uint16_t addr, int overlay)
{
    hold.for_what = HOLD_AT;
    hold.at = addr;
    hold.overlay = overlay;
    hold_go();
    hold_stop_when(hold_reached);
}

/* Calls the routine as a jsr does. */
static void hold_begin(void)
{
    w65c02_t *cpu = cpu_chip();
    const uint16_t pc = w65c02_pc(cpu);
    const uint8_t s = w65c02_s(cpu);
    hold.kept.pc = pc;
    hold.kept.a = w65c02_a(cpu);
    hold.kept.x = w65c02_x(cpu);
    hold.kept.y = w65c02_y(cpu);
    hold.kept.s = s;
    hold.kept.p = w65c02_p(cpu);
    hold.kept.hold = cpu_hold();
    sram[0x100 + s] = (uint8_t)((uint16_t)(pc - 1) >> 8);
    sram[0x100 + (uint8_t)(s - 1)] = (uint8_t)(pc - 1);
    w65c02_set_s(cpu, (uint8_t)(s - 2));
    if (hold.registers[0] >= 0)
        w65c02_set_a(cpu, (uint8_t)hold.registers[0]);
    if (hold.registers[1] >= 0)
        w65c02_set_x(cpu, (uint8_t)hold.registers[1]);
    if (hold.registers[2] >= 0)
        w65c02_set_y(cpu, (uint8_t)hold.registers[2]);
    hold.for_what = HOLD_RETURN;
    dbg_go_on(false);
    hold_stop_when(hold_returned);
    hold.kept.interrupts = bus_interrupts();
    bus_goto(hold.routine);
}

/* Where the program was, unless the interrupt that a WAI waits for came during the
 * call. */
static void hold_back(void)
{
    if (hold.kept.hold == CPU_HOLD_STP ||
        (hold.kept.hold == CPU_HOLD_WAI && hold.kept.interrupts == bus_interrupts()))
        bus_goto_held(hold.kept.pc, hold.kept.hold);
    else if (hold.for_what == HOLD_UNDO)
        bus_goto(hold.kept.pc);
}

void hold_call(uint16_t addr, const int registers[3])
{
    hold_put_back();
    hold.routine = addr;
    memcpy(hold.registers, registers, sizeof hold.registers);
    hold.for_what = HOLD_CALL;
    if (hold_between())
        hold_begin();
    else
        hold_stop_when(hold_any);
}

void hold_give_up(void)
{
    if (hold.for_what == HOLD_RETURN && !dbg_is_stopped())
    {
        hold.for_what = HOLD_UNDO;
        hold_stop_when(hold_any);
        return;
    }
    dbg_stop_when(NULL);
    hold.for_what = HOLD_NOTHING;
}

bool hold_done(void)
{
    if (hold.for_what == HOLD_NOTHING)
        return true;
    /* A program that is not there can come back, but not to its call. */
    if (!dbg_is_stopped() && (sys_running() || hold.for_what == HOLD_AT))
        return false;
    if (!sys_running())
    {
        dbg_stop_when(NULL);
        hold.for_what = HOLD_NOTHING;
        return true;
    }
    if (hold.for_what == HOLD_CALL)
    {
        hold_begin();
        return false;
    }
    if (hold.for_what == HOLD_RETURN || hold.for_what == HOLD_UNDO)
    {
        hold_back();
        hold.returned = true;
        dbg_before_going(hold_put_back);
    }
    if (hold.for_what == HOLD_UNDO)
    {
        w65c02_set_s(cpu_chip(), hold.kept.s);
        hold_put_back();
        dbg_note_pc(hold.kept.pc);
    }
    hold.for_what = HOLD_NOTHING;
    return true;
}

void hold_set(hold_register_t which, uint16_t value)
{
    w65c02_t *cpu = cpu_chip();
    const uint8_t byte = (uint8_t)value;
    switch (which)
    {
    case HOLD_PC:
        bus_goto(value);
        dbg_note_pc(value);
        break;
    case HOLD_A:
        w65c02_set_a(cpu, hold.kept.a = byte);
        break;
    case HOLD_X:
        w65c02_set_x(cpu, hold.kept.x = byte);
        break;
    case HOLD_Y:
        w65c02_set_y(cpu, hold.kept.y = byte);
        break;
    case HOLD_SP:
        w65c02_set_s(cpu, byte);
        break;
    case HOLD_P:
        w65c02_set_p(cpu, hold.kept.p = byte);
        break;
    }
}
