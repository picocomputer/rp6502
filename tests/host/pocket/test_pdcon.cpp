/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The debug console over the Pocket's link: core/com/dcon_link.c as the
 * firmware's proxy, on pocket_link, against a model of the tool on the
 * other end, which clocks four bytes a message as the nanoloop cable does
 * and speaks the framing and control lines of dcon_link.h. The rings are
 * 64 and 16 bytes, so both wrap. The firmware's clock is the model's,
 * 50.4 MHz, plus a skew a test adds to stand for time with nothing on the
 * link. */

#include "Vpocket_link.h"

extern "C"
{
#include "core/com/dcon.h"
#include "core/com/dcon_link.h"
#include "core/com/link_frame.h"
#include "host/host.h"
}

#include "utest.h"

#include <csetjmp>
#include <cstdio>
#include <deque>
#include <string>
#include <vector>

#define OUT 64u
#define IN 16u
#define APF_CH 2u

static Vpocket_link *dut;
static long tsim;
static uint64_t skew_us;

extern "C" uint64_t host_clock_us(void)
{
    return (uint64_t)tsim * 10 / 504 + skew_us;
}

static void tick(void)
{
    dut->clk = 1;
    dut->eval();
    dut->clk = 0;
    dut->eval();
    tsim++;
}

static void ticks(long n)
{
    for (long i = 0; i < n; i++)
        tick();
}

/* ---- the firmware's side --------------------------------------------- */

static uint32_t block[DCON_SIZE / 4];
static std::string host_rx;
static bool restarted;
static jmp_buf restart_at;

static bool port_put(uint8_t b)
{
    if (!dut->pocket_link_tx_room)
        return false;
    dut->tx_put = 1;
    dut->tx_data = b;
    tick();
    dut->tx_put = 0;
    return true;
}

static int port_take(void)
{
    if (!dut->pocket_link_rx_valid)
        return -1;
    int b = dut->pocket_link_rx_data;
    dut->rx_take = 1;
    tick();
    dut->rx_take = 0;
    return b;
}

static void port_rx(uint8_t b)
{
    host_rx += (char)b;
}

static void port_reset(void)
{
    restarted = true;
    longjmp(restart_at, 1);
}

static const dcon_link_port_t port = {
    port_put, port_take, APF_CH, port_rx, port_reset,
};

/* One pass of the firmware's main loop. A reset the tool asks for starts
 * the firmware again, with the block as it was. */
static void fw_pass(void)
{
    if (setjmp(restart_at))
    {
        dcon_link_init(block, &port);
        return;
    }
    dcon_link_task();
}

/* ---- the tool --------------------------------------------------------- */

struct St
{
    unsigned long boot, dropped, pace, released, in_room, in_got, out_size,
        in_size;
};

static link_enc_t tool_enc;
static link_dec_t tool_dec;
static std::deque<uint8_t> tool_wire;
static std::string tool_console, tool_apf, tool_line;
static std::vector<St> tool_st;

static void tool_send(uint8_t ch, const std::string &s)
{
    for (unsigned char c : s)
    {
        uint8_t out[LINK_FRAME_MAX];
        size_t n = link_enc_put(&tool_enc, ch, c, out);
        tool_wire.insert(tool_wire.end(), out, out + n);
    }
}

static void tool_take(uint8_t w)
{
    uint8_t ch, b;
    if (!link_dec_take(&tool_dec, w, &ch, &b))
        return;
    if (ch == LINK_CH_CONSOLE)
        tool_console += (char)b;
    else if (ch == APF_CH)
        tool_apf += (char)b;
    else if (ch == LINK_CH_CONTROL)
    {
        if (b != '\n')
        {
            tool_line += (char)b;
            return;
        }
        St s;
        if (sscanf(tool_line.c_str(), "st %lu %lu %lu %lu %lu %lu %lu %lu",
                   &s.boot, &s.dropped, &s.pace, &s.released, &s.in_room,
                   &s.in_got, &s.out_size, &s.in_size) == 8)
        {
            /* A start of the firmware: its decoder waits for a switch. */
            if (!tool_st.empty() && s.boot != tool_st.back().boot)
                link_enc_init(&tool_enc);
            tool_st.push_back(s);
        }
        tool_line.clear();
    }
}

/* One message of four bytes, as the cable clocks them: SCK idles high,
 * SI changes on each falling edge, SO is sampled on each rising edge. */
static void exchange(void)
{
    for (int k = 0; k < 4; k++)
    {
        uint8_t out = 0;
        if (!tool_wire.empty())
        {
            out = tool_wire.front();
            tool_wire.pop_front();
        }
        uint8_t in = 0;
        for (int i = 7; i >= 0; i--)
        {
            dut->sck = 0;
            dut->si = (out >> i) & 1;
            ticks(20);
            in = (uint8_t)(in << 1 | dut->pocket_link_so);
            dut->sck = 1;
            ticks(20);
        }
        tool_take(in);
    }
    ticks(100);
}

/* Messages, each followed by a pass of the firmware. */
static void run(int messages)
{
    for (int i = 0; i < messages; i++)
    {
        exchange();
        fw_pass();
    }
}

static const St &last_st(void)
{
    return tool_st.back();
}

/* A status line asked for and seen. One already on its way when the ask
 * arrives comes first, so the last line is taken once the link has had
 * time for both. */
static St ask_st(void)
{
    size_t had = tool_st.size();
    tool_send(LINK_CH_CONTROL, "credit\n");
    for (int i = 0; i < 200 && tool_st.size() == had; i++)
        run(1);
    run(60);
    return tool_st.size() > had ? last_st() : St{};
}

static void power_on(void)
{
    if (dut)
    {
        dut->final();
        delete dut;
    }
    dut = new Vpocket_link;
    tsim = 0;
    skew_us = 0;
    dut->clk = 0;
    dut->sck = 1;
    dut->si = 1;
    dut->tx_put = 0;
    dut->tx_data = 0;
    dut->rx_take = 0;
    dut->eval();
    ticks(8);
    memset(block, 0xA5, sizeof block);
    host_rx.clear();
    restarted = false;
    link_enc_init(&tool_enc);
    link_dec_init(&tool_dec);
    tool_wire.clear();
    tool_console.clear();
    tool_apf.clear();
    tool_line.clear();
    tool_st.clear();
    dcon_link_init(block, &port);
}

static std::string pattern(size_t n)
{
    std::string s;
    for (size_t i = 0; i < n; i++)
        s += (char)(' ' + i % 95);
    return s;
}

/* The firmware's output as the manifold sends it: no more than the room. */
static size_t fw_write(const std::string &s, size_t at)
{
    size_t room = dcon_room();
    size_t n = s.size() - at < room ? s.size() - at : room;
    dcon_write(s.data() + at, n);
    return n;
}

UTEST(pdcon, a_status_line_at_the_start)
{
    power_on();
    run(20);
    ASSERT_FALSE(tool_st.empty());
    const St &s = last_st();
    ASSERT_EQ(1ul, s.boot);
    ASSERT_EQ(0ul, s.dropped);
    ASSERT_EQ(0ul, s.pace);
    ASSERT_EQ(IN - 1, (unsigned)s.in_room);
    ASSERT_EQ(0ul, s.in_got);
    ASSERT_EQ(OUT, (unsigned)s.out_size);
    ASSERT_EQ(IN, (unsigned)s.in_size);
}

UTEST(pdcon, status_lines_keep_coming)
{
    power_on();
    run(20);
    size_t had = tool_st.size();
    skew_us += DCON_LINK_ST_MAX_US;
    run(20);
    ASSERT_EQ(had + 1, tool_st.size());
    run(20);
    ASSERT_EQ(had + 1, tool_st.size());
}

UTEST(pdcon, output_reaches_the_tool)
{
    power_on();
    run(20);
    dcon_write("hello\r\n", 7);
    run(10);
    ASSERT_STREQ("hello\r\n", tool_console.c_str());
}

/* Unpaced, the ring takes what it has room for and the rest is dropped
 * and counted, and the firmware never waits. */
UTEST(pdcon, unpaced_drops_and_counts)
{
    power_on();
    run(20);
    ASSERT_EQ(SIZE_MAX, dcon_room());
    std::string s = pattern(1000);
    dcon_write(s.data(), s.size());
    St st = ask_st();
    ASSERT_EQ(1000ul - (OUT - 1), st.dropped);
    run(60);
    const std::string kept = s.substr(0, OUT - 1);
    ASSERT_STREQ(kept.c_str(), tool_console.c_str());
}

/* Paced, the firmware's output waits for the link, and every byte gets
 * there in order. */
UTEST(pdcon, paced_output_waits_and_none_is_lost)
{
    power_on();
    run(20);
    tool_send(LINK_CH_CONTROL, "pace 1 1\n");
    run(20);
    ASSERT_EQ(3u, (unsigned)ask_st().pace);
    std::string s = pattern(2000);
    size_t at = 0;
    int waits = 0;
    for (int i = 0; i < 5000 && tool_console.size() < s.size(); i++)
    {
        at += fw_write(s, at);
        const size_t more = at < s.size() ? fw_write(s, at) : 1;
        at += more;
        waits += !more;
        run(1);
    }
    ASSERT_GT(waits, 0);
    ASSERT_EQ(s.size(), tool_console.size());
    ASSERT_STREQ(s.c_str(), tool_console.c_str());
    const St st = ask_st();
    ASSERT_EQ(0ul, st.dropped);
    ASSERT_NE(st.pace, st.released);
}

/* A tool that stops clocking the link holds the paced firmware for a
 * second and is then let go, which it hears when it comes back. */
UTEST(pdcon, a_tool_that_stops_is_let_go)
{
    power_on();
    run(20);
    tool_send(LINK_CH_CONTROL, "pace 1 1\n");
    run(20);
    std::string s = pattern(200);
    size_t at = 0;
    for (int i = 0; i < 50; i++)
        at += fw_write(s, at);
    ASSERT_EQ(0u, dcon_room());
    skew_us += DCON_RELEASE_US - 1000;
    ASSERT_EQ(0u, dcon_room());
    skew_us += 1000;
    ASSERT_EQ(SIZE_MAX, dcon_room());
    const St st = ask_st();
    ASSERT_EQ(3ul, st.pace);
    ASSERT_EQ(3ul, st.released);
    tool_send(LINK_CH_CONTROL, "pace 1 2\n");
    run(20);
    ASSERT_EQ(5ul, ask_st().pace);
    ASSERT_NE(SIZE_MAX, dcon_room());
}

/* A tool that comes back after a second and asks again, its ask heard by
 * the poll of a full ring, is paced from then, with a second of its own. */
UTEST(pdcon, an_ask_heard_by_the_poll_is_not_let_go)
{
    power_on();
    run(20);
    tool_send(LINK_CH_CONTROL, "pace 1 1\n");
    run(20);
    std::string s = pattern(200);
    size_t at = 0;
    for (int i = 0; i < 50; i++)
        at += fw_write(s, at);
    ASSERT_EQ(0u, dcon_room());
    skew_us += DCON_RELEASE_US;
    /* The ask reaches the port, and the firmware's next look is the poll
     * of the full ring. */
    tool_send(LINK_CH_CONTROL, "pace 1 2\n");
    while (!tool_wire.empty())
        exchange();
    ASSERT_NE(SIZE_MAX, dcon_room());
    ASSERT_EQ(5u, block[60 / 4]);
    ASSERT_NE(5u, block[64 / 4]);
    const St st = ask_st();
    ASSERT_EQ(5ul, st.pace);
    ASSERT_NE(st.pace, st.released);
}

/* Typed bytes reach the input ring, and the status line says how many have
 * come and how much room is left, so the tool sends no more than that. */
UTEST(pdcon, typed_input_and_its_credit)
{
    power_on();
    run(20);
    tool_send(LINK_CH_CONSOLE, "abc");
    run(10);
    char buf[IN];
    ASSERT_EQ(3u, dcon_read(buf, sizeof buf));
    ASSERT_EQ(0, memcmp(buf, "abc", 3));
    St st = ask_st();
    ASSERT_EQ(3ul, st.in_got);
    ASSERT_EQ(IN - 1, (unsigned)st.in_room);
    std::string full = pattern(IN - 1);
    tool_send(LINK_CH_CONSOLE, full);
    run(20);
    st = ask_st();
    ASSERT_EQ(3ul + IN - 1, st.in_got);
    ASSERT_EQ(0ul, st.in_room);
    ASSERT_EQ(IN - 1, (unsigned)dcon_read(buf, sizeof buf));
    ASSERT_EQ(0, memcmp(buf, full.data(), IN - 1));
}

UTEST(pdcon, break_and_skip)
{
    power_on();
    run(20);
    ASSERT_FALSE(dcon_break());
    tool_send(LINK_CH_CONTROL, "brk\nbrk\n");
    run(20);
    ASSERT_TRUE(dcon_break());
    ASSERT_FALSE(dcon_break());
    /* Output the link has not taken yet, then a skip ahead of the next
     * pass: none of it goes. */
    dcon_write("old", 3);
    tool_send(LINK_CH_CONTROL, "skip\n");
    for (int i = 0; i < 10; i++)
        exchange();
    run(10);
    ASSERT_STREQ("", tool_console.c_str());
    dcon_write("new", 3);
    run(10);
    ASSERT_STREQ("new", tool_console.c_str());
}

/* A tool that holds the output leaves it in the ring, while typed bytes,
 * status lines and breaks go on; a start of the firmware holds nothing. */
UTEST(pdcon, hold_leaves_the_output_and_the_rest_goes_on)
{
    power_on();
    run(20);
    tool_send(LINK_CH_CONTROL, "hold 1\n");
    run(20);
    dcon_write("held", 4);
    tool_send(LINK_CH_CONSOLE, "ab");
    tool_send(LINK_CH_CONTROL, "brk\n");
    const size_t had = tool_st.size();
    skew_us += DCON_LINK_ST_MAX_US;
    run(40);
    ASSERT_STREQ("", tool_console.c_str());
    ASSERT_GT(tool_st.size(), had);
    char buf[IN];
    ASSERT_EQ(2u, dcon_read(buf, sizeof buf));
    ASSERT_EQ(0, memcmp(buf, "ab", 2));
    ASSERT_TRUE(dcon_break());
    tool_send(LINK_CH_CONTROL, "hold 0\n");
    run(20);
    ASSERT_STREQ("held", tool_console.c_str());
    tool_send(LINK_CH_CONTROL, "hold 1\nreset\n");
    run(20);
    ASSERT_TRUE(restarted);
    dcon_write("after", 5);
    run(20);
    ASSERT_STREQ("heldafter", tool_console.c_str());
}

/* The host's channel both ways, beside the console. */
UTEST(pdcon, the_host_channel)
{
    power_on();
    run(20);
    tool_send(APF_CH, "ping\n");
    tool_send(LINK_CH_CONSOLE, "x");
    run(10);
    ASSERT_STREQ("ping\n", host_rx.c_str());
    ASSERT_TRUE(dcon_link_idle());
    ASSERT_TRUE(dcon_link_send("ok ping\n", 8));
    ASSERT_FALSE(dcon_link_idle());
    dcon_write("con", 3);
    run(20);
    ASSERT_TRUE(dcon_link_idle());
    ASSERT_STREQ("ok ping\n", tool_apf.c_str());
    ASSERT_STREQ("con", tool_console.c_str());
    std::string big(DCON_LINK_QUEUE, 'q');
    ASSERT_TRUE(dcon_link_send(big.data(), big.size()));
    ASSERT_FALSE(dcon_link_send("z", 1));
}

/* A tool that asks for pacing and then for a start captures the start
 * from its first byte: the block, pace and unread output with it, is
 * kept, and boot goes up. */
UTEST(pdcon, a_start_asked_for_is_captured_paced)
{
    power_on();
    run(20);
    tool_send(LINK_CH_CONTROL, "pace 1 1\n");
    run(20);
    dcon_write("before ", 7);
    tool_send(LINK_CH_CONTROL, "reset\n");
    run(20);
    ASSERT_TRUE(restarted);
    std::string banner = "\x18" + pattern(300);
    size_t at = 0;
    for (int i = 0; i < 2000 && tool_console.size() < 7 + banner.size(); i++)
    {
        at += fw_write(banner, at);
        run(1);
    }
    const std::string want = "before " + banner;
    ASSERT_STREQ(want.c_str(), tool_console.c_str());
    const St st = ask_st();
    ASSERT_EQ(2ul, st.boot);
    ASSERT_EQ(3ul, st.pace);
    ASSERT_EQ(0ul, st.dropped);
}

/* A control line that is too long, or no command, changes nothing. */
UTEST(pdcon, bad_control_lines_are_ignored)
{
    power_on();
    run(20);
    tool_send(LINK_CH_CONTROL, std::string(DCON_LINK_LINE_MAX, 'b') + "\n");
    tool_send(LINK_CH_CONTROL, "pace 1\npace x 2\nbrkk\n");
    run(30);
    ASSERT_FALSE(dcon_break());
    ASSERT_EQ(0ul, ask_st().pace);
}

UTEST_MAIN()
