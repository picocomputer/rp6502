/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The debug console's block (core/com/dcon.h) with the test as its tool,
 * on a clock of the test's own, with a 16-byte output ring and an 8-byte
 * input ring, so both wrap. */

#include "core/com/dcon.h"
#include "host/host.h"
#include "utest.h"
#include <string.h>

#define OUT 16u
#define IN 8u
#define HEADER DCON_HEADER_SIZE

static uint64_t now_us;

uint64_t host_clock_us(void)
{
    return now_us;
}

static uint32_t block[DCON_SIZE / 4];

/* dcon.h's words, by their offsets. */
#define W(off) block[(off) / 4]
#define VERSION W(16)
#define BOOT W(20)
#define OUT_OFF W(24)
#define OUT_SIZE W(28)
#define IN_OFF W(32)
#define IN_SIZE W(36)
#define OUT_WR W(40)
#define OUT_RD W(44)
#define IN_WR W(48)
#define IN_RD W(52)
#define DROPPED W(56)
#define PACE W(60)
#define RELEASED W(64)
#define BRK W(68)
#define BRK_SEEN W(72)

static uint8_t *out_ring(void)
{
    return (uint8_t *)block + OUT_OFF;
}

static uint8_t *in_ring(void)
{
    return (uint8_t *)block + IN_OFF;
}

/* A block as RAM is at power-on: anything. */
static void power_on(void)
{
    memset(block, 0xA5, sizeof block);
    now_us = 1000;
    dcon_init(block, true, NULL);
}

/* What the tool reads, as a tool does: up to out_wr, then out_rd moves. */
static size_t tool_read(char *buf, size_t max)
{
    size_t n = 0;
    while (n < max && OUT_RD != OUT_WR)
    {
        buf[n++] = (char)out_ring()[OUT_RD];
        OUT_RD = (OUT_RD + 1) % OUT;
    }
    return n;
}

static void tool_type(const char *s)
{
    while (*s)
    {
        in_ring()[IN_WR] = (uint8_t)*s++;
        IN_WR = (IN_WR + 1) % IN;
    }
}

/* An ask, with the count one more. */
static void tool_pace(bool on)
{
    PACE = (((PACE >> 1) + 1) << 1) | (on ? 1u : 0u);
}

UTEST(dcon, a_block_from_power_on_is_cleared_with_its_layout)
{
    power_on();
    ASSERT_EQ(memcmp(block, "RP6502 DCON\0\0\0\0\0", 16), 0);
    ASSERT_EQ(VERSION, 1u);
    ASSERT_EQ(BOOT, 1u);
    ASSERT_EQ(OUT_OFF, HEADER);
    ASSERT_EQ(OUT_SIZE, OUT);
    ASSERT_EQ(IN_OFF, HEADER + OUT);
    ASSERT_EQ(IN_SIZE, IN);
    for (uint32_t off = 40; off < HEADER; off += 4)
        ASSERT_EQ(W(off), 0u);
    ASSERT_EQ(dcon_room(), SIZE_MAX);
}

UTEST(dcon, unpaced_output_drops_what_does_not_fit_and_counts_it)
{
    power_on();
    dcon_write("0123456789abcdefXYZ", 19);
    ASSERT_EQ(OUT_WR, OUT - 1);
    ASSERT_EQ(DROPPED, 19u - (OUT - 1));
    ASSERT_EQ(dcon_room(), SIZE_MAX);
    char buf[32];
    ASSERT_EQ(tool_read(buf, sizeof buf), (size_t)(OUT - 1));
    ASSERT_EQ(memcmp(buf, "0123456789abcde", OUT - 1), 0);
    /* The ring wraps. */
    dcon_write("ghijklmnop", 10);
    ASSERT_EQ(tool_read(buf, sizeof buf), (size_t)10);
    ASSERT_EQ(memcmp(buf, "ghijklmnop", 10), 0);
    ASSERT_EQ(DROPPED, 19u - (OUT - 1));
}

UTEST(dcon, paced_room_is_the_free_space_and_nothing_drops)
{
    power_on();
    tool_pace(true);
    ASSERT_EQ(dcon_room(), (size_t)(OUT - 1));
    dcon_write("abcde", 5);
    ASSERT_EQ(dcon_room(), (size_t)(OUT - 6));
    char buf[8];
    ASSERT_EQ(tool_read(buf, 3), (size_t)3);
    ASSERT_EQ(dcon_room(), (size_t)(OUT - 3));
    ASSERT_EQ(DROPPED, 0u);
    tool_pace(false);
    ASSERT_EQ(dcon_room(), SIZE_MAX);
}

UTEST(dcon, a_full_ring_lets_a_tool_that_stops_reading_go_after_a_second)
{
    power_on();
    tool_pace(true);
    dcon_write("0123456789abcde", OUT - 1);
    ASSERT_EQ(dcon_room(), (size_t)0);
    now_us += DCON_RELEASE_US - 1;
    ASSERT_EQ(dcon_room(), (size_t)0);
    ASSERT_NE(RELEASED, PACE);
    now_us += 1;
    ASSERT_EQ(dcon_room(), SIZE_MAX);
    ASSERT_EQ(RELEASED, PACE);
    /* Released, output drops as it does unpaced. */
    dcon_write("x", 1);
    ASSERT_EQ(DROPPED, 1u);
    /* A tool that asks again with the count one more is paced again, and
     * has a second of its own. */
    tool_pace(true);
    ASSERT_EQ(dcon_room(), (size_t)0);
    now_us += DCON_RELEASE_US - 1;
    ASSERT_EQ(dcon_room(), (size_t)0);
    now_us += 1;
    ASSERT_EQ(dcon_room(), SIZE_MAX);
}

UTEST(dcon, a_tool_that_reads_restarts_the_second)
{
    power_on();
    tool_pace(true);
    dcon_write("0123456789abcde", OUT - 1);
    char buf[4];
    for (int i = 0; i < 5; i++)
    {
        now_us += DCON_RELEASE_US - 1;
        ASSERT_EQ(dcon_room(), (size_t)0);
        ASSERT_EQ(tool_read(buf, 1), (size_t)1);
        ASSERT_EQ(dcon_room(), (size_t)1);
        dcon_write("y", 1);
    }
    ASSERT_NE(RELEASED, PACE);
    ASSERT_EQ(DROPPED, 0u);
}

UTEST(dcon, the_second_counts_from_the_first_unread_byte)
{
    power_on();
    tool_pace(true);
    /* A ring left empty for a long while waits a whole second all the
     * same once it fills. */
    now_us += 10 * DCON_RELEASE_US;
    dcon_write("0123456789abcde", OUT - 1);
    now_us += DCON_RELEASE_US / 2;
    ASSERT_EQ(dcon_room(), (size_t)0);
    ASSERT_NE(RELEASED, PACE);
    now_us += DCON_RELEASE_US / 2;
    ASSERT_EQ(dcon_room(), SIZE_MAX);
    ASSERT_EQ(RELEASED, PACE);
}

static int polls;

/* A host whose tool is behind a proxy: the proxy reads two bytes. */
static void poll_two(void)
{
    char buf[2];
    polls++;
    tool_read(buf, 2);
}

UTEST(dcon, a_full_ring_polls_the_host_first)
{
    memset(block, 0, sizeof block);
    dcon_init(block, true, poll_two);
    tool_pace(true);
    polls = 0;
    ASSERT_EQ(dcon_room(), (size_t)(OUT - 1));
    ASSERT_EQ(polls, 0);
    dcon_write("0123456789abcde", OUT - 1);
    ASSERT_EQ(dcon_room(), (size_t)2);
    ASSERT_EQ(polls, 1);
}

/* A host whose proxy hears the tool ask again, once, while it polls. */
static void poll_asks_again(void)
{
    if (!polls++)
        tool_pace(true);
}

UTEST(dcon, an_ask_heard_in_the_poll_has_a_second_of_its_own)
{
    power_on();
    dcon_init(block, true, poll_asks_again);
    tool_pace(true);
    dcon_write("0123456789abcde", OUT - 1);
    now_us += DCON_RELEASE_US;
    polls = 0;
    ASSERT_EQ(dcon_room(), (size_t)0);
    ASSERT_EQ(polls, 1);
    ASSERT_NE(RELEASED, PACE);
    now_us += DCON_RELEASE_US - 1;
    ASSERT_EQ(dcon_room(), (size_t)0);
    ASSERT_NE(RELEASED, PACE);
    now_us += 1;
    ASSERT_EQ(dcon_room(), SIZE_MAX);
    ASSERT_EQ(RELEASED, PACE);
}

UTEST(dcon, a_host_with_no_pace_releases_at_once)
{
    memset(block, 0, sizeof block);
    dcon_init(block, false, NULL);
    tool_pace(true);
    dcon_write("a", 1);
    ASSERT_EQ(RELEASED, PACE);
    tool_pace(true);
    ASSERT_EQ(dcon_room(), SIZE_MAX);
    ASSERT_EQ(RELEASED, PACE);
}

UTEST(dcon, a_host_with_no_pace_refuses_with_no_output)
{
    memset(block, 0, sizeof block);
    dcon_init(block, false, NULL);
    tool_pace(true);
    ASSERT_NE(RELEASED, PACE);
    ASSERT_FALSE(dcon_break());
    ASSERT_EQ(RELEASED, PACE);
}

UTEST(dcon, input_is_read_no_faster_than_asked_and_wraps)
{
    power_on();
    char buf[IN];
    tool_type("abcde");
    ASSERT_EQ(dcon_read(buf, 2), (size_t)2);
    ASSERT_EQ(memcmp(buf, "ab", 2), 0);
    ASSERT_EQ(dcon_read(buf, sizeof buf), (size_t)3);
    ASSERT_EQ(memcmp(buf, "cde", 3), 0);
    ASSERT_EQ(dcon_read(buf, sizeof buf), (size_t)0);
    tool_type("fghij");
    ASSERT_EQ(dcon_read(buf, sizeof buf), (size_t)5);
    ASSERT_EQ(memcmp(buf, "fghij", 5), 0);
}

UTEST(dcon, a_break_is_one_for_every_ask_since_the_last_look)
{
    power_on();
    ASSERT_FALSE(dcon_break());
    BRK = BRK + 1;
    ASSERT_TRUE(dcon_break());
    ASSERT_FALSE(dcon_break());
    BRK = BRK + 3;
    ASSERT_TRUE(dcon_break());
    ASSERT_FALSE(dcon_break());
    ASSERT_EQ(BRK_SEEN, BRK);
}

UTEST(dcon, a_tool_index_out_of_range_stays_out_of_the_rings)
{
    power_on();
    OUT_RD = 0x12345678;
    dcon_write("0123456789abcdefghij", 20);
    ASSERT_LT(OUT_WR, OUT);
    ASSERT_EQ(DROPPED, 20u - (OUT - 1));
    IN_WR = IN;
    char buf[IN];
    ASSERT_EQ(dcon_read(buf, sizeof buf), (size_t)0);
    ASSERT_EQ(IN_RD, 0u);
    tool_pace(true);
    OUT_RD = 0xFFFFFFFF;
    ASSERT_LE(dcon_room(), (size_t)(OUT - 1));
}

UTEST(dcon, a_start_keeps_a_whole_block_and_the_tools_pace)
{
    power_on();
    dcon_write("before", 6);
    char buf[OUT];
    ASSERT_EQ(tool_read(buf, 2), (size_t)2);
    tool_pace(true);
    const uint32_t pace = PACE;
    tool_type("in");
    BRK = BRK + 1;
    DROPPED = 7;
    /* The tool resets the machine, which starts again on the same block. */
    dcon_init(block, true, NULL);
    ASSERT_EQ(BOOT, 2u);
    ASSERT_EQ(PACE, pace);
    ASSERT_NE(RELEASED, PACE);
    ASSERT_EQ(DROPPED, 7u);
    ASSERT_FALSE(dcon_break());
    /* What was unread before the reset is still there, and the start's
     * output goes after it, paced. */
    ASSERT_EQ(dcon_room(), (size_t)(OUT - 1 - 4));
    dcon_write("after", 5);
    ASSERT_EQ(tool_read(buf, sizeof buf), (size_t)9);
    ASSERT_EQ(memcmp(buf, "foreafter", 9), 0);
    ASSERT_EQ(dcon_read(buf, sizeof buf), (size_t)2);
    ASSERT_EQ(memcmp(buf, "in", 2), 0);
    dcon_init(block, true, NULL);
    ASSERT_EQ(BOOT, 3u);
}

UTEST(dcon, a_start_takes_its_own_index_back_into_range)
{
    power_on();
    OUT_RD = 5;
    OUT_WR = OUT + 3;
    IN_RD = IN;
    dcon_init(block, true, NULL);
    ASSERT_EQ(OUT_WR, 5u);
    ASSERT_EQ(IN_RD, 0u);
    ASSERT_EQ(BOOT, 2u);
}

UTEST(dcon, a_block_of_another_layout_is_cleared)
{
    power_on();
    tool_pace(true);
    BOOT = 9;
    OUT_SIZE = OUT * 2;
    dcon_init(block, true, NULL);
    ASSERT_EQ(OUT_SIZE, OUT);
    ASSERT_EQ(BOOT, 1u);
    ASSERT_EQ(PACE, 0u);
    VERSION = 2;
    dcon_init(block, true, NULL);
    ASSERT_EQ(VERSION, 1u);
    block[0] ^= 1;
    dcon_init(block, true, NULL);
    ASSERT_EQ(memcmp(block, "RP6502 DCON\0\0\0\0\0", 16), 0);
}

UTEST_MAIN();
