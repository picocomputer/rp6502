/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "Vwiring.h"
#include "Vwiring___024root.h"

#include "tb_fork.h"
#include "tb_machine.h"
#include "tb_rom.h"
#include "tb_sym.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static Vwiring *dut;
static std::vector<uint8_t> rom;

static long g_valids;
static long g_energy;
static int g_peak;

#define AUD_GATE 512
static long g_cross;
static int g_side;

static void aud_clock()
{
    tb_platform_clock(dut, rom, nullptr);
    if (dut->wiring_aud_valid)
    {
        g_valids++;
        int dl = (int)(int16_t)dut->wiring_aud_l;
        int dr = (int)(int16_t)dut->wiring_aud_r;
        if (dl < 0)
            dl = -dl;
        if (dr < 0)
            dr = -dr;
        g_energy += dl + dr;
        if (dl > g_peak)
            g_peak = dl;
        if (dr > g_peak)
            g_peak = dr;
        const int l = (int)(int16_t)dut->wiring_aud_l;
        if (l > AUD_GATE)
        {
            if (g_side < 0)
                g_cross++;
            g_side = 1;
        }
        else if (l < -AUD_GATE)
        {
            if (g_side > 0)
                g_cross++;
            g_side = -1;
        }
    }
}

static void run_frame()
{
    while (dut->wiring_scanline != 524)
        aud_clock();
    while (dut->wiring_scanline != 0)
        aud_clock();
}

/* path loaded into the running machine, its counts from nothing. */
static bool load_rom(const char *path)
{
    rom.clear();
    if (!tb_rom_read(path, rom))
        return false;
    dut->rootp->wiring__DOT__soc__DOT__mmio_rom_len = (uint32_t)rom.size();
    g_valids = g_energy = 0;
    g_peak = 0;
    g_cross = 0;
    g_side = 0;
    return true;
}

/* The byte, or the word, at a name of the program <path> in the 6502's RAM. */
static uint8_t &ram_byte(const char *path, const char *name)
{
    return dut->rootp->wiring__DOT__sram__DOT__mem[tb_sym(path, name)];
}

static int ram_word(const char *path, const char *name)
{
    const uint8_t *p = &ram_byte(path, name);
    return p[0] | p[1] << 8;
}

static int frames_to_sound(int limit)
{
    for (int i = 0; i < limit; i++)
    {
        g_energy = 0;
        g_peak = 0;
        run_frame();
        if (g_peak > 0)
            return i;
    }
    return -1;
}

UTEST(aud, psg_makes_a_noise)
{
    ASSERT_TRUE(load_rom(AUD_ROM_PSG));
    int at = frames_to_sound(8);
    ASSERT_NE(at, -1);
    ASSERT_LT(at, 3);
    /* This ROM plays one PSG channel at full volume with centred pan,
     * which peaks at about 32767 * 63 / 128 = 16127, so 4096 leaves a wide
     * margin. */
    ASSERT_GT(g_peak, 4096);
    ASSERT_GT(g_valids, (long)0);
    run_frame();
    run_frame();
    run_frame();
    ASSERT_GT(g_cross, (long)10);
}

/* The note after the page clear sounds, and the burst after the note, which
 * the queue drops, changes nothing. One OPL2 voice at full volume peaks near
 * 4088, a real YM3812's level. */
UTEST(aud, opl_init_sounds_after_a_page_clear)
{
    ASSERT_TRUE(load_rom(AUD_ROM_OPL_INIT));
    int at = frames_to_sound(8);
    ASSERT_NE(at, -1);
    ASSERT_LT(at, 3);
    ASSERT_GT(g_peak, 2048);
    ASSERT_GT(g_valids, (long)0);
    run_frame();
    run_frame();
    run_frame();
    ASSERT_GT(g_cross, (long)10);
}

/* aud_counts.asm. First 300 writes to one OPL register, 4 cycles
 * apart at 8 MHz, against a queue of 256. They take about 7.5 samples to
 * arrive and the engine applies some of them meanwhile, so 44 less those
 * are dropped. Then 10 ms of PCM that run dry within a frame, one underrun.
 * Each attribute returns its count and clears it, and refuses a write. */
UTEST(aud, the_attributes_count_opl_overruns_and_pcm_underruns)
{
    ASSERT_TRUE(load_rom(AUD_ROM_COUNTS));
    auto *r = dut->rootp;
    const auto word = [](const char *name) { return ram_word(AUD_ROM_COUNTS, name); };
    uint8_t &opl_done = ram_byte(AUD_ROM_COUNTS, "overruns.done");
    uint8_t &pcm_done = ram_byte(AUD_ROM_COUNTS, "underruns.done");
    opl_done = pcm_done = 0;
    /* Each clock's push, drop and pop land on the next edge; a pop frees a
     * place only for the writes after its edge. */
    long pushed = 0, dropped = 0, taken = 0, frames = 0;
    while (!opl_done && frames < 20)
    {
        const int line = dut->wiring_scanline;
        aud_clock();
        const long seen = pushed + dropped;
        const int push = r->wiring__DOT__opl__DOT__q_push;
        const int drop = r->wiring__DOT__opl__DOT__q_drop;
        if (seen > 0 && seen + push + drop < 300)
            taken += r->wiring__DOT__opl__DOT__q_take;
        pushed += push;
        dropped += drop;
        if (line == 524 && dut->wiring_scanline == 0)
            frames++;
    }
    fprintf(stderr, "  %ld queued, %ld applied during the burst, %ld dropped\n",
            pushed, taken, dropped);
    ASSERT_EQ(opl_done, 1);
    ASSERT_EQ(pushed + dropped, 300L);
    ASSERT_GT(dropped, 0L);
    ASSERT_EQ(dropped, 300 - 256 - taken);
    ASSERT_EQ(word("overruns.first"), (int)dropped);
    ASSERT_EQ(word("overruns.second"), 0);
    ASSERT_EQ(word("overruns.set"), 0xFFFF);
    ASSERT_NE(ram_byte(AUD_ROM_COUNTS, "overruns.errno"), 0);

    for (frames = 0; frames < 12 && !pcm_done; frames++)
        run_frame();
    ASSERT_EQ(pcm_done, 1);
    ASSERT_EQ(word("underruns.first"), 1);
    ASSERT_EQ(word("underruns.second"), 0);
    ASSERT_EQ(word("underruns.set"), 0xFFFF);
    ASSERT_NE(ram_byte(AUD_ROM_COUNTS, "underruns.errno"), 0);
}

UTEST(aud, a_program_exit_goes_quiet)
{
    ASSERT_TRUE(load_rom(AUD_ROM_OPL_EXIT));
    int at = frames_to_sound(8);
    ASSERT_NE(at, -1);

    int stopped = -1;
    for (int i = 0; i < 20; i++)
    {
        run_frame();
        if (!dut->rootp->wiring__DOT__resb)
        {
            stopped = i;
            break;
        }
    }
    ASSERT_NE(stopped, -1);

    run_frame();
    g_energy = 0;
    g_peak = 0;
    g_valids = 0;
    run_frame();
    run_frame();
    ASSERT_GT(g_valids, (long)0);
    ASSERT_EQ(g_peak, 0);
    ASSERT_EQ(g_energy, (long)0);
}

/* pcm_rules.asm, whose test script.pcm_rules checks the same answers on the
 * emulator. */
#define RULES_EBUSY 16
#define RULES_EINVAL 22
/* What 48000 Hz 16-bit stereo plays in the program's delay between them. */
#define RULES_CUR_FALL 771

/* The fabric takes each open's step and format, and each close comes only
 * once the buffer has played. The exit with half a second waiting takes it
 * along: the 6502 is in reset within two frames, and silent after. */
UTEST(aud, pcm_keeps_the_rules)
{
    ASSERT_TRUE(load_rom(AUD_ROM_PCM_RULES));
    auto *r = dut->rootp;
    const auto word = [](const char *name) { return ram_word(AUD_ROM_PCM_RULES, name); };
    uint8_t &done = ram_byte(AUD_ROM_PCM_RULES, "done");
    done = 0;
    uint32_t step[2] = {0, 0};
    int fmt[2] = {0, 0}, level[2] = {-1, -1};
    int opens = 0, closes = 0;
    bool was = r->wiring__DOT__pcm__DOT__open;
    long frames = 0;
    while (!done && frames < 40)
    {
        const int line = dut->wiring_scanline;
        aud_clock();
        const bool open = r->wiring__DOT__pcm__DOT__open;
        if (open && !was && opens < 2)
        {
            step[opens] = r->wiring__DOT__pcm__DOT__step_m1;
            fmt[opens++] = r->wiring__DOT__pcm__DOT__b16 | r->wiring__DOT__pcm__DOT__st << 1;
        }
        if (!open && was && opens && closes < 2)
            level[closes++] = (r->wiring__DOT__pcm__DOT__wr - r->wiring__DOT__pcm__DOT__rd) & 0x1FFF;
        was = open;
        if (line == 524 && dut->wiring_scanline == 0)
            frames++;
    }
    ASSERT_EQ(done, 1);
    const uint8_t *answers = &ram_byte(AUD_ROM_PCM_RULES, "answers");
    fprintf(stderr, " ");
    for (const uint8_t *p = answers; p < &done; p += 2)
        fprintf(stderr, " %u", p[0] | p[1] << 8);
    fprintf(stderr, "\n  %ld frames\n", frames);
    ASSERT_EQ(word("open_48001"), 0xFFFF);
    ASSERT_EQ(word("errno_48001"), RULES_EINVAL);
    ASSERT_LT(word("open_48000"), 0x8000);
    ASSERT_EQ(word("open_busy"), 0xFFFF);
    ASSERT_EQ(word("errno_busy"), RULES_EBUSY);
    ASSERT_EQ(word("room"), 4096);
    ASSERT_EQ(word("write_8192"), 4096);
    const uint8_t *cur = &ram_byte(AUD_ROM_PCM_RULES, "left");
    int left[3];
    for (int i = 0; i < 3; i++)
        left[i] = cur[2 * i] | cur[2 * i + 1] << 8;
    ASSERT_LE(left[0], 4096);
    for (int i = 0; i < 2; i++)
        ASSERT_LT(abs(left[i] - left[i + 1] - RULES_CUR_FALL), RULES_CUR_FALL / 8);
    for (int i = 0; i < 3; i++)
    {
        ASSERT_GT(left[i], 0);
        ASSERT_EQ(left[i] % 4, 0);
    }
    ASSERT_EQ(word("sync"), 0);
    ASSERT_EQ(word("left_synced"), 0);
    ASSERT_EQ(word("write_4096"), 4096);
    ASSERT_EQ(word("emptied"), 0);
    ASSERT_EQ(word("left_set"), 0);
    ASSERT_EQ(word("closed"), 0);
    ASSERT_LT(word("reopen"), 0x8000);
    ASSERT_EQ(word("write_800"), 800);
    ASSERT_EQ(word("close_800"), 0);
    const int waited = (ram_byte(AUD_ROM_PCM_RULES, "vsync_after") -
                        ram_byte(AUD_ROM_PCM_RULES, "vsync_before")) & 0xFF;
    ASSERT_GE(waited, 5);
    ASSERT_LE(waited, 7);

    ASSERT_EQ(opens, 2);
    ASSERT_EQ(step[0], 0xFFFFFFFFu);
    ASSERT_EQ(fmt[0], 3);
    ASSERT_EQ(step[1], (uint32_t)((8000ull << 32) / 48000 - 1));
    ASSERT_EQ(fmt[1], 0);
    ASSERT_EQ(closes, 2);
    ASSERT_EQ(level[0], 0);
    ASSERT_EQ(level[1], 0);

    ASSERT_EQ(word("write_exit"), 4096);
    int stopped = -1;
    for (int i = 0; i < 40 && stopped < 0; i++)
    {
        run_frame();
        if (!r->wiring__DOT__resb)
            stopped = i;
    }
    fprintf(stderr, "  stopped in frame %d\n", stopped);
    ASSERT_NE(stopped, -1);
    ASSERT_LT(stopped, 2);
    run_frame();
    g_peak = 0;
    run_frame();
    ASSERT_EQ(g_peak, 0);
    ASSERT_FALSE(r->wiring__DOT__pcm__DOT__open);
}

/* pcm_order.asm: the sizes of its writes, from XRAM and then from
 * the xstack. The count each returns is a word from counts. */
static const int order_sizes[] = {1, 3, 2, 5, 7, 4, 9, 6, 11, 13, 8, 1, 1, 1, 17, 30, 2, 3,
                                  1, 2, 3, 5, 7, 4, 6, 1, 3};
#define ORDER_N (int)(sizeof order_sizes / sizeof order_sizes[0])

/* FIFO byte i is bank i & 3, row i >> 2. */
static uint8_t pcm_fifo(int i)
{
    auto *r = dut->rootp;
    const int row = i >> 2;
    switch (i & 3)
    {
    case 0:
        return r->wiring__DOT__pcm__DOT__bank0[row];
    case 1:
        return r->wiring__DOT__pcm__DOT__bank1[row];
    case 2:
        return r->wiring__DOT__pcm__DOT__bank2[row];
    }
    return r->wiring__DOT__pcm__DOT__bank3[row];
}

/* At PCM:1,8,1 the FIFO still holds every byte written. Each write, of 1
 * to 30 bytes from any alignment, returns its size, and the bytes land in
 * order: byte i is i * 7 + 3. */
UTEST(aud, pcm_writes_land_in_order)
{
    ASSERT_TRUE(load_rom(AUD_ROM_PCM_ORDER));
    auto *r = dut->rootp;
    const uint8_t *counts = &ram_byte(AUD_ROM_PCM_ORDER, "counts");
    uint8_t &done = ram_byte(AUD_ROM_PCM_ORDER, "done");
    done = 0;
    for (int i = 0; i < 40 && !done; i++)
        run_frame();
    ASSERT_EQ(done, 1);
    int total = 0;
    for (int i = 0; i < ORDER_N; i++)
    {
        ASSERT_EQ(counts[2 * i] | counts[2 * i + 1] << 8, order_sizes[i]);
        total += order_sizes[i];
    }
    ASSERT_EQ((int)r->wiring__DOT__pcm__DOT__wr, total);
    int bad = 0;
    for (int i = 0; i < total; i++)
        if (pcm_fifo(i) != (uint8_t)(i * 7 + 3))
        {
            if (bad++ < 4)
                fprintf(stderr, "  byte %d is %02X\n", i, pcm_fifo(i));
        }
    ASSERT_EQ(bad, 0);
}

/* The firmware up with a program that has stopped, which each case's ROM
 * replaces as the host loads one. */
static bool boot()
{
    dut = new Vwiring;
    return tb_boot_idle(dut);
}

TB_FORK_MAIN(boot)
