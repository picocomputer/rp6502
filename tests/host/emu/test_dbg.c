/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/api/api.h"
#include "core/api/std.h"
#include "core/dap/dbg.h"
#include "core/dap/program.h"
#include "core/ria/ria.h"
#include "host/sokol/app/evq_machine.h"
#include "core/sys/sys.h"
#include "core/sys/xram.h"
#include "core/wdc/sram.h"
#include "host/host.h"
#include "host/sokol/cli/place.h"
#include "core/vga/vga_emu.h"
#include "core/hid/paste_host.h"
#include "core/aud/mix.h"
#include "core/aud/bel.h"
#include "emu_boot.h"
#include <string.h>

static uint16_t entry_pc(void)
{
    return (uint16_t)(sram[0xFFFC] | (sram[0xFFFD] << 8));
}

/* A place that is typed is an expression of the host, as in the window. */
static bool load(void)
{
    dbg_places = place_typed;
    return emu_restart(TEST_FIXTURE);
}

static void disarm(void)
{
    dbg_continue();
    dbg_clear_breakpoints();
    dbg_set_active(false);
}

static float g_out[800 * 2];

static bool held_at(float l, float r)
{
    for (int i = 0; i < 800; i++)
        if (g_out[i * 2] != l || g_out[i * 2 + 1] != r)
            return false;
    return true;
}

UTEST(dbg, a_pause_holds_the_machine_but_an_exit_stop_does_not)
{
    bel_add(&bel_teletype);
    emu_frames(1);
    int n = aud_render(g_out, 800);
    ASSERT_GT(n, 0);
    ASSERT_FALSE(held_at(g_out[0], g_out[1]));
    const float last_l = g_out[(n - 1) * 2], last_r = g_out[(n - 1) * 2 + 1];

    ASSERT_TRUE(load());
    dbg_set_active(true);
    dbg_add_breakpoint(entry_pc());
    emu_frames(1);
    ASSERT_TRUE(dbg_is_stopped());
    ASSERT_TRUE(sys_running());
    const unsigned long paused_at = vga_frame_count();
    ASSERT_EQ(aud_render(g_out, 800), 0);
    ASSERT_TRUE(held_at(last_l, last_r));
    emu_frames(1);
    ASSERT_EQ(vga_frame_count(), paused_at);
    ASSERT_EQ(aud_render(g_out, 800), 0);
    ASSERT_TRUE(held_at(last_l, last_r));

    dbg_clear_breakpoints();
    dbg_continue();
    emu_frames(1);
    ASSERT_GT(aud_render(g_out, 800), 0);
    ASSERT_FALSE(held_at(last_l, last_r));

    /* The stop the DAP adapter notes when a program exits under stopOnExit. */
    sys_stop();
    sys_commit();
    dbg_note_stop(0);
    ASSERT_TRUE(dbg_is_stopped());
    const unsigned long exited_at = vga_frame_count();
    bel_add(&bel_teletype);
    emu_frames(1);
    ASSERT_EQ(vga_frame_count(), exited_at + 1);
    ASSERT_GT(aud_render(g_out, 800), 0);
    ASSERT_FALSE(held_at(g_out[0], g_out[1]));

    disarm();
    emu_frames(60);
}

static int wp_writes, wp_reads, wp_reads_above_ram;

static void wp_tap(uint16_t addr, uint8_t val, bool is_write)
{
    (void)val;
    if (is_write)
        wp_writes++;
    else if (++wp_reads, addr > SRAM_MMAP_HI)
        wp_reads_above_ram++;
}

UTEST(dbg, watchpoints_see_only_sram_reads)
{
    ASSERT_TRUE(load());
    dbg_clear_breakpoints();
    dbg_set_active(true);
    wp_writes = wp_reads = wp_reads_above_ram = 0;
    dbg_set_watch_cb(wp_tap);
    dbg_watch_armed = 1;

    emu_frames(1);

    dbg_watch_armed = 0;
    dbg_set_watch_cb(NULL);

    ASSERT_GT(wp_writes, 0);
    ASSERT_GT(wp_reads, 0);
    ASSERT_EQ(wp_reads_above_ram, 0);

    disarm();
}

UTEST(dbg, breakpoint_stops_at_entry)
{
    ASSERT_TRUE(load());
    uint16_t entry = entry_pc();
    dbg_clear_breakpoints();
    dbg_add_breakpoint(entry);
    dbg_set_active(true);

    emu_frames(1);

    ASSERT_TRUE(dbg_is_stopped());
    ASSERT_EQ((int)dbg_stop_pc(), (int)entry);
    ASSERT_EQ(dbg_stop_reason(), (int)DBG_REASON_BREAKPOINT);
    ASSERT_TRUE(sys_running());

    emu_frames(1);
    ASSERT_TRUE(dbg_is_stopped());
    ASSERT_EQ((int)dbg_stop_pc(), (int)entry);

    disarm();
}

UTEST(dbg, step_advances_one_instruction)
{
    ASSERT_TRUE(load());
    uint16_t entry = entry_pc();
    dbg_add_breakpoint(entry);
    dbg_set_active(true);
    emu_frames(1);
    ASSERT_TRUE(dbg_is_stopped());

    dbg_remove_breakpoint(entry);
    dbg_step(DBG_STEP_INSTR);
    emu_frames(1);

    ASSERT_TRUE(dbg_is_stopped());
    ASSERT_EQ(dbg_stop_reason(), (int)DBG_REASON_STEP);
    ASSERT_NE((int)dbg_stop_pc(), (int)entry);

    disarm();
}

UTEST(dbg, pause_stops_running_cpu)
{
    ASSERT_TRUE(load());
    dbg_set_active(true);
    dbg_request_pause();

    emu_frames(1);

    ASSERT_TRUE(dbg_is_stopped());
    ASSERT_EQ(dbg_stop_reason(), (int)DBG_REASON_PAUSE);

    disarm();
}

/* catches: a step or a breakpoint that takes an opcode that does not run. */
UTEST(dbg, only_a_request_stops_where_nothing_runs)
{
    dbg_note_stop(0x200);
    dbg_step(DBG_STEP_INSTR);
    dbg_add_breakpoint(0x202);
    ASSERT_FALSE(dbg_at_instruction(0x202, 0xFF, false));
    ASSERT_TRUE(dbg_at_instruction(0x202, 0xFF, true));
    ASSERT_EQ(dbg_stop_reason(), (int)DBG_REASON_STEP);
    dbg_request_pause(); /* of no use now, and not kept */
    dbg_continue();
    ASSERT_FALSE(dbg_at_instruction(0x202, 0xFF, false));
    dbg_request_pause();
    ASSERT_TRUE(dbg_at_instruction(0x202, 0xFF, false));
    dbg_continue();
    dbg_request_break();
    ASSERT_TRUE(dbg_at_instruction(0x202, 0xFF, false));
    ASSERT_EQ(dbg_stop_reason(), (int)DBG_REASON_BREAKPOINT);
    disarm();
}

UTEST(dbg, break_request_stops_as_breakpoint)
{
    ASSERT_TRUE(load());
    dbg_set_active(true);
    dbg_request_break();

    emu_frames(1);

    ASSERT_TRUE(dbg_is_stopped());
    ASSERT_EQ(dbg_stop_reason(), (int)DBG_REASON_BREAKPOINT);

    disarm();
}

UTEST(dbg, stop_at_entry)
{
    ASSERT_TRUE(load());
    dbg_set_active(true);
    dbg_stop_at_entry();

    emu_frames(1);

    ASSERT_TRUE(dbg_is_stopped());
    ASSERT_EQ((int)dbg_stop_pc(), (int)entry_pc());
    ASSERT_EQ(dbg_stop_reason(), (int)DBG_REASON_ENTRY);

    disarm();
}

static uint32_t fb[VGA_MAX_WIDTH * VGA_MAX_HEIGHT];

static uint32_t frame_crc(void)
{
    int cw, ch;
    vga_canvas_size(&cw, &ch);
    return host_crc32(0, fb, (size_t)cw * ch * 4);
}

UTEST(dbg, a_stop_holds_the_cpu_and_not_the_screen)
{
    ASSERT_TRUE(load());
    vga_set_framebuffer(fb);
    memset(fb, 0, sizeof(fb));
    uint32_t untouched = frame_crc();
    dbg_set_active(true);

    dbg_add_breakpoint(entry_pc());
    emu_frames(1);
    ASSERT_TRUE(dbg_is_stopped());
    uint32_t console_blank = frame_crc();
    ASSERT_NE(console_blank, untouched);
    const unsigned long held_at = vga_frame_count();
    for (int i = 0; i < 200000; i++)
    {
        sys_task();
        sys_commit();
    }
    ASSERT_TRUE(dbg_is_stopped());
    ASSERT_EQ(vga_frame_count(), held_at);
    ASSERT_EQ(frame_crc(), console_blank);

    dbg_clear_breakpoints();
    dbg_continue();
    emu_frames(60);
    dbg_request_break();
    emu_frames(1);
    ASSERT_TRUE(dbg_is_stopped());

    emu_frames(1);
    ASSERT_TRUE(dbg_is_stopped());
    ASSERT_NE(frame_crc(), console_blank);

    disarm();
    vga_set_framebuffer(NULL);
}

UTEST(dbg, continue_runs_to_exit)
{
    ASSERT_TRUE(load());
    uint16_t entry = entry_pc();
    dbg_add_breakpoint(entry);
    dbg_set_active(true);
    emu_frames(1);
    ASSERT_TRUE(dbg_is_stopped());

    dbg_clear_breakpoints();
    dbg_continue();
    ASSERT_FALSE(dbg_is_stopped());

    /* Adventure asks a yes-or-no question about instructions when it starts
     * and another to confirm "quit", so pasting "no", "quit" and "yes" ends the
     * program. */
    typed_text("no\rquit\ryes\r");
    for (int i = 0; i < 600 && sys_running(); i++)
        emu_frames(1);
    ASSERT_FALSE(sys_running());
    ASSERT_FALSE(dbg_is_stopped());

    disarm();
}

/* catches: a ROM that the window opens, or that is dropped on it, runs under
 * the names of the program before it, with a breakpoint on a symbol where
 * that program had the symbol, or is held where that program was stopped. */
UTEST(dbg, an_opened_rom_brings_its_own_program)
{
    ASSERT_TRUE(load());
    dbg_clear_breakpoints();
    dbg_set_active(true);
    ASSERT_TRUE(program_open_beside(TEST_OVERLAYS));
    program_place_t was, is;
    char why[128];
    ASSERT_EQ(program_places("reset", 5, &was, 1, why, sizeof why), 1);
    const int id = dbg_bp_window_add(DBG_BP_BYTE, was.addr, was.overlay, DBG_BP_EQ, 0, "reset");
    const int sum = dbg_bp_window_add(DBG_BP_BYTE, was.addr + 2, was.overlay, DBG_BP_EQ, 0, "(reset + 1) * 1 + 1");
    dbg_request_pause();
    emu_frames(1);
    ASSERT_TRUE(dbg_is_stopped());
    ASSERT_TRUE(machine_boot_rom(TEST_DIALECTS));
    ASSERT_FALSE(dbg_is_stopped());
    ASSERT_TRUE(program_path() && strstr(program_path(), "dialects.elf"));
    ASSERT_EQ(program_places("reset", 5, &is, 1, why, sizeof why), 1);
    ASSERT_NE(is.addr, was.addr);
    ASSERT_EQ(dbg_bp_find(id)->addr, is.addr);
    /* catches: an expression that keeps the place it was worked out to when another build moves its symbol. */
    ASSERT_EQ(dbg_bp_find(sum)->addr, is.addr + 2);
    /* A ROM with no ELF file beside it has no names. */
    ASSERT_TRUE(machine_boot_rom(TEST_FIXTURE));
    ASSERT_TRUE(program_path() == NULL);
    ASSERT_FALSE(dbg_bp_find(id)->placed);
    ASSERT_TRUE(machine_boot_rom(TEST_DIALECTS));
    ASSERT_TRUE(dbg_bp_find(id)->placed);
    program_close();
    disarm();
}

/* A cycle of the bus of the 6502 at a register of the RIA. */
static void ria_cycle(uint16_t addr, bool read, uint8_t data)
{
    ria_tick(addr, read, &data);
}

/* An OS call of the 6502, its last argument in A, run until it returns. */
static void os_call(uint8_t op, uint8_t a)
{
    ria_cycle(0xFFF4, false, a);
    ria_cycle(0xFFEF, false, op);
    while (API_BUSY)
    {
        api_task();
        std_task();
    }
}

/* The fixture's file is read, n bytes of it, into XRAM at addr. */
static void read_into_xram(uint16_t addr, uint16_t n)
{
    const char *path = TEST_FIXTURE;
    for (size_t i = strlen(path); i-- > 0;)
        ria_cycle(0xFFEC, false, (uint8_t)path[i]);
    os_call(0x14, 0x01);
    const uint8_t fd = API_A;
    ria_cycle(0xFFEC, false, (uint8_t)(addr >> 8));
    ria_cycle(0xFFEC, false, (uint8_t)addr);
    ria_cycle(0xFFEC, false, (uint8_t)(n >> 8));
    ria_cycle(0xFFEC, false, (uint8_t)n);
    os_call(0x17, fd);
    os_call(0x15, fd);
}

/* catches: a breakpoint on a place in XRAM that an access of the same address
 * of RAM stops, or that the program's own through RW0 does not; a symbol of
 * XRAM that is typed and taken for an address of RAM. */
UTEST(dbg, a_breakpoint_in_xram)
{
    ASSERT_TRUE(load());
    dbg_clear_breakpoints();
    dbg_set_active(true);
    ASSERT_TRUE(program_open_beside(TEST_DIALECTS));
    const uint16_t pc = entry_pc();
    dbg_place_t words, place;
    char why[128];
    ASSERT_EQ(dbg_places("dialect5.words", &words, 1, why, sizeof why), 1);
    ASSERT_TRUE(words.xram);
    ASSERT_EQ(dbg_places(" dialect5.words + 2", &place, 1, why, sizeof why), 1);
    ASSERT_TRUE(place.xram && place.addr == words.addr + 2);
    ASSERT_EQ(dbg_places("xram($C400)", &place, 1, why, sizeof why), 1);
    ASSERT_TRUE(place.xram && place.addr == 0xC400 && !place.size);
    ASSERT_EQ(dbg_places("$C400", &place, 1, why, sizeof why), 1);
    ASSERT_TRUE(!place.xram && place.addr == 0xC400);
    ASSERT_EQ(dbg_places("xram(nope)", &place, 1, why, sizeof why), 0);
    ASSERT_STREQ("symbol 'nope' is not defined", why);
    /* catches: xram( ) that takes a number only, or a symbol of RAM as its number. */
    ASSERT_EQ(dbg_places("xram(dialect5.words)", &place, 1, why, sizeof why), 1);
    ASSERT_TRUE(place.xram && place.addr == words.addr);
    ASSERT_EQ(dbg_places("xram(dialect)", &place, 1, why, sizeof why), 0);
    ASSERT_STREQ("'dialect' is not in XRAM", why);
    ASSERT_EQ(dbg_places("xram($C400) + 6", &place, 1, why, sizeof why), 1);
    ASSERT_TRUE(place.xram && place.addr == 0xC406 && !place.size);
    ASSERT_STREQ("", why); /* catches: a place that is found, and why still says that its whole text is no symbol */
    /* catches: a box that reads a place by other rules than a script does: a number
     * without a $ in hex, no product or brackets, a number alone inside xram( ). */
    ASSERT_EQ(dbg_places("512", &place, 1, why, sizeof why), 1);
    ASSERT_TRUE(!place.xram && place.addr == 0x200 && !place.size && !place.named);
    ASSERT_EQ(dbg_places("$0200 + 6 * 4", &place, 1, why, sizeof why), 1);
    ASSERT_TRUE(!place.xram && place.addr == 0x218 && !place.named);
    ASSERT_EQ(dbg_places("(dialect5.words + 6) * 1 - 2", &place, 1, why, sizeof why), 1);
    ASSERT_TRUE(place.xram && place.addr == words.addr + 4 && place.size == 1 && place.named);
    ASSERT_EQ(place.overlay, words.overlay);
    ASSERT_EQ(dbg_places("xram($C400 + 6 * 4)", &place, 1, why, sizeof why), 1);
    ASSERT_TRUE(place.xram && place.addr == 0xC418);
    ASSERT_EQ(dbg_places("0200", &place, 1, why, sizeof why), 0);
    ASSERT_STREQ("leading zeros in decimal integer literals are not permitted: '0200'", why);
    ASSERT_EQ(dbg_places("$FFFF + 1", &place, 1, why, sizeof why), 0);
    ASSERT_STREQ("address must be in range(0, 65536), not 65536", why);
    /* catches: a place that is kept and came from what memory or a register held. */
    ASSERT_EQ(dbg_places("uint16(dialect)", &place, 1, why, sizeof why), 0);
    ASSERT_STREQ("an address cannot depend on memory or registers: 'uint16'", why);
    ASSERT_EQ(dbg_places(".status.pc + 1", &place, 1, why, sizeof why), 0);
    ASSERT_STREQ("an address cannot depend on memory or registers: 'status'", why);
    /* catches: a symbol that overlays which take turns have, with a number added, in one of them only. */
    dbg_place_t each[4], moved[4];
    const int turns = dbg_places("ov_on", each, 4, why, sizeof why);
    ASSERT_GT(turns, 1);
    ASSERT_EQ(dbg_places("ov_on + 1", moved, 4, why, sizeof why), turns);
    for (int i = 0; i < turns; i++)
        ASSERT_TRUE(moved[i].addr == each[i].addr + 1 && moved[i].overlay == each[i].overlay);
    ASSERT_NE(each[0].overlay, each[1].overlay);

    /* One from a symbol stays in XRAM when the program is opened again. */
    const int on_symbol = dbg_bp_window_add_xram(DBG_BP_BYTE, words.addr, words.overlay, DBG_BP_EQ, 0, "dialect5.words");
    ASSERT_TRUE(program_open_beside(TEST_DIALECTS));
    ASSERT_TRUE(dbg_bp_find(on_symbol)->placed && dbg_bp_find(on_symbol)->xram);
    ASSERT_EQ(dbg_bp_find(on_symbol)->addr, words.addr);
    ASSERT_TRUE(dbg_bp_window_remove(on_symbol));

    /* RW0 is the byte at $C400, and stays there. */
    ria_cycle(0xFFE6, false, 0x00);
    ria_cycle(0xFFE7, false, 0xC4);
    ria_cycle(0xFFE5, false, 0);
    const int written = dbg_bp_window_access_xram(0xC400, OVERLAY_NONE, 1, false, true, NULL);
    dbg_watch_access(0xC400, 1, true);
    ASSERT_FALSE(dbg_at_instruction(pc, 0xFF, true));
    ria_cycle(0xFFE4, true, 0);
    ASSERT_FALSE(dbg_at_instruction(pc, 0xFF, true));
    /* What a script writes there is not the program's. */
    ria_bus_write(0xFFE4, 1);
    ASSERT_FALSE(dbg_at_instruction(pc, 0xFF, true));
    ria_cycle(0xFFE4, false, 2);
    ASSERT_TRUE(dbg_at_instruction(pc, 0xFF, true));
    ASSERT_EQ(dbg_stop_reason(), DBG_REASON_DATA);
    dbg_continue();
    /* catches: a file that an OS call reads into XRAM over the place, which
     * changes and does not stop; one read beside the place that does. */
    xram[0xC400] = 0;
    read_into_xram(0xC3FC, 4);
    ASSERT_FALSE(dbg_at_instruction(pc, 0xFF, true));
    read_into_xram(0xC3FC, 8);
    ASSERT_NE(xram[0xC400], 0); /* the file begins "#!RP6502" */
    ASSERT_TRUE(dbg_at_instruction(pc, 0xFF, true));
    ASSERT_EQ(dbg_stop_reason(), DBG_REASON_DATA);
    dbg_continue();
    ASSERT_TRUE(dbg_bp_window_remove(written));

    const int read = dbg_bp_window_access_xram(0xC400, OVERLAY_NONE, 1, true, false, NULL);
    ria_cycle(0xFFE4, false, 3);
    ASSERT_FALSE(dbg_at_instruction(pc, 0xFF, true));
    ria_cycle(0xFFE4, true, 0);
    ASSERT_TRUE(dbg_at_instruction(pc, 0xFF, true));
    dbg_continue();
    ASSERT_TRUE(dbg_bp_window_remove(read));

    /* The word at $C400 of XRAM, and not the one of RAM. */
    const int word = dbg_bp_window_add_xram(DBG_BP_WORD, 0xC400, OVERLAY_NONE, DBG_BP_EQ, 0x0509, NULL);
    sram[0xC400] = 9;
    sram[0xC401] = 5;
    ASSERT_FALSE(dbg_at_instruction(pc, 0xFF, true));
    ria_cycle(0xFFE4, false, 9);
    ria_cycle(0xFFE6, false, 0x01);
    ria_cycle(0xFFE4, false, 5);
    ASSERT_TRUE(dbg_at_instruction(pc, 0xFF, true));
    ASSERT_EQ(dbg_stop_reason(), DBG_REASON_BREAKPOINT);
    ASSERT_TRUE(dbg_bp_find(word)->stopped);
    program_close();
    disarm();
}

UTEST_MAIN_EMU()
