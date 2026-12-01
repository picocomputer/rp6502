/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The core manifold with a debug console (core/com/dcon.h) whose tool is
 * the test: what the UART is sent reaches the block, a paced tool holds the
 * console's output in the manifold's queue, an unpaced one never does, a
 * tool that stops reading is let go, and what the tool types and its
 * breaks reach the machine. The machine's clock is the beam's, which
 * vga_task moves. */

#include "core/com/com.h"
#include "core/com/dcon.h"
#include "core/com/manifold.h"
#include "core/sys/ria.h"
#include "core/sys/sys.h"
#include "core/term/draw.h"
#include "core/vga/vga_emu.h"
#include "host/host.h"
#include "utest.h"
#include <string.h>

#define OUT RP6502_CONSOLE_DEBUG_OUT

static uint32_t block[DCON_SIZE / 4];

/* dcon.h's words, by their offsets. */
#define W(off) block[(off) / 4]
#define OUT_OFF W(24)
#define IN_OFF W(32)
#define OUT_WR W(40)
#define OUT_RD W(44)
#define IN_WR W(48)
#define DROPPED W(56)
#define PACE W(60)
#define RELEASED W(64)
#define BRK W(68)

/* What the tool has read, and whether it reads when the ring is full, as a
 * proxy on the host does, or only lets the clock run, as a dead one. */
static char got[OUT * 8];
static size_t got_len;
static bool tool_reads;

static void tool_read(void)
{
    const uint8_t *ring = (const uint8_t *)block + OUT_OFF;
    while (OUT_RD != OUT_WR && got_len < sizeof got)
    {
        got[got_len++] = (char)ring[OUT_RD];
        OUT_RD = (OUT_RD + 1) % OUT;
    }
}

static void tool_poll(void)
{
    if (tool_reads)
        tool_read();
    else
        vga_task();
}

static void tool_pace(bool on)
{
    PACE = (((PACE >> 1) + 1) << 1) | (on ? 1u : 0u);
}

static void tool_type(const char *s)
{
    uint8_t *ring = (uint8_t *)block + IN_OFF;
    while (*s)
    {
        ring[IN_WR] = (uint8_t)*s++;
        IN_WR = (IN_WR + 1) % RP6502_CONSOLE_DEBUG_IN;
    }
}

/* A tool that has read everything, unpaced. */
static void attach(bool reads)
{
    manifold_flush();
    memset(block, 0, sizeof block);
    dcon_init(block, true, tool_poll);
    got_len = 0;
    tool_reads = reads;
}

static void fill(char *buf, size_t n)
{
    for (size_t i = 0; i < n; i++)
        buf[i] = (char)('a' + i % 26);
}

UTEST(dcon_manifold, the_uart_output_reaches_the_block_and_the_screens_does_not)
{
    attach(true);
    manifold_write_to(COM_TERM_UART, "uart", 4);
    manifold_write_to(COM_TERM_SCREEN, "screen", 6);
    manifold_write_to(COM_TERM_ALL, "all", 3);
    manifold_flush();
    tool_read();
    ASSERT_EQ(got_len, (size_t)7);
    ASSERT_EQ(memcmp(got, "uartall", 7), 0);
}

UTEST(dcon_manifold, unpaced_output_never_waits_and_drops_what_does_not_fit)
{
    attach(false);
    static char data[OUT * 4];
    fill(data, sizeof data);
    manifold_write_to(COM_TERM_UART, data, sizeof data);
    manifold_flush();
    ASSERT_TRUE(manifold_drained());
    tool_read();
    ASSERT_EQ(got_len, (size_t)(OUT - 1));
    ASSERT_EQ(memcmp(got, data, OUT - 1), 0);
    ASSERT_EQ(DROPPED, (uint32_t)(sizeof data - (OUT - 1)));
}

UTEST(dcon_manifold, paced_output_waits_in_the_queue_and_loses_nothing)
{
    attach(false);
    tool_pace(true);
    /* Written as a program writes, without waiting: the ring fills, then
     * the queue, and then there is no room to write. */
    static char data[OUT * 4];
    fill(data, sizeof data);
    size_t put = 0;
    while (put < sizeof data && manifold_cts())
    {
        manifold_putchar_raw(data[put++]);
        manifold_task();
    }
    ASSERT_LT(put, sizeof data);
    ASSERT_FALSE(manifold_drained());
    ASSERT_EQ(OUT_WR, (uint32_t)(OUT - 1));
    /* The tool reads, and the rest follows. */
    while (put < sizeof data || !manifold_drained())
    {
        tool_read();
        manifold_task();
        while (put < sizeof data && manifold_cts())
            manifold_putchar_raw(data[put++]);
    }
    tool_read();
    ASSERT_EQ(got_len, sizeof data);
    ASSERT_EQ(memcmp(got, data, sizeof data), 0);
    ASSERT_EQ(DROPPED, 0u);
    ASSERT_NE(RELEASED, PACE);
}

UTEST(dcon_manifold, a_write_that_must_go_in_waits_for_a_tool_that_reads)
{
    attach(true);
    tool_pace(true);
    static char data[OUT * 8];
    fill(data, sizeof data);
    manifold_write_to(COM_TERM_UART, data, sizeof data);
    manifold_flush();
    tool_read();
    ASSERT_EQ(got_len, sizeof data);
    ASSERT_EQ(memcmp(got, data, sizeof data), 0);
    ASSERT_EQ(DROPPED, 0u);
}

UTEST(dcon_manifold, a_flush_lets_a_tool_that_stops_reading_go_after_a_second)
{
    attach(false);
    tool_pace(true);
    static char data[OUT * 4];
    fill(data, sizeof data);
    const uint64_t from = host_clock_us();
    manifold_write_to(COM_TERM_UART, data, sizeof data);
    manifold_flush();
    const uint64_t waited = host_clock_us() - from;
    ASSERT_TRUE(manifold_drained());
    ASSERT_EQ(RELEASED, PACE);
    ASSERT_GE(waited, (uint64_t)DCON_RELEASE_US);
    ASSERT_LT(waited, (uint64_t)DCON_RELEASE_US + 100000);
    tool_read();
    ASSERT_EQ(got_len, (size_t)(OUT - 1));
    ASSERT_EQ(memcmp(got, data, OUT - 1), 0);
    ASSERT_EQ(DROPPED, (uint32_t)(sizeof data - (OUT - 1)));
}

UTEST(dcon_manifold, what_the_tool_types_is_the_uarts_and_a_ctrl_c_signals)
{
    attach(true);
    manifold_uart_clear();
    ria_get_sigint();
    tool_type("ab\3");
    manifold_task();
    ASSERT_TRUE(ria_get_sigint());
    char buf[8];
    ASSERT_EQ(manifold_uart_read(buf, sizeof buf), (size_t)3);
    ASSERT_EQ(memcmp(buf, "ab\3", 3), 0);
}

UTEST(dcon_manifold, a_full_uart_ring_leaves_the_input_with_the_tool)
{
    attach(true);
    manifold_uart_clear();
    static char full[MANIFOLD_RING_SIZE];
    memset(full, 'x', sizeof full);
    manifold_uart_push(full, sizeof full);
    tool_type("ab");
    manifold_task();
    char buf[MANIFOLD_RING_SIZE];
    ASSERT_EQ(manifold_uart_read(buf, sizeof buf), sizeof full);
    manifold_task();
    ASSERT_EQ(manifold_uart_read(buf, sizeof buf), (size_t)2);
    ASSERT_EQ(memcmp(buf, "ab", 2), 0);
}

UTEST(dcon_manifold, a_break_from_the_tool_breaks_the_machine)
{
    attach(true);
    sys_latch_t latch;
    sys_latch_get(&latch);
    ASSERT_FALSE(latch.breaking);
    BRK = BRK + 1;
    manifold_task();
    sys_latch_get(&latch);
    ASSERT_TRUE(latch.breaking);
    sys_commit();
    manifold_task();
    sys_latch_get(&latch);
    ASSERT_FALSE(latch.breaking);
}

UTEST_STATE();
int main(int argc, const char *const argv[])
{
    draw_init();
    /* No frames run, so the console's line keeps no pace. */
    manifold_set_paced(false);
    return utest_main(argc, argv);
}
