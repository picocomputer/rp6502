/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* pocket_link against a model of the other end: a clock master that
 * drives SCK idle high, changes its SI on each falling edge and samples
 * SO on each rising edge, most significant bit first, as a Game Boy on its
 * internal clock does. The framing of core/com/link_frame.c rides on top. */

#include "Vpocket_link.h"

extern "C"
{
#include "core/com/link_frame.h"
}

#include "utest.h"

#include <deque>
#include <string>
#include <vector>

/* pocket_link's defaults at 50.4 MHz. */
#define RESYNC_CLKS (50400 * 500 / 1000)
#define ACTIVE_CLKS (50400 * 1000)

static Vpocket_link *dut;
static long tsim;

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

static void reset(void)
{
    if (dut)
    {
        dut->final();
        delete dut;
    }
    dut = new Vpocket_link;
    tsim = 0;
    dut->clk = 0;
    dut->sck = 1;
    dut->si = 1;
    dut->tx_put = 0;
    dut->tx_data = 0;
    dut->rx_take = 0;
    dut->eval();
    ticks(8);
}

/* The firmware's side: one write or one read per clock, as the soft CPU's
 * strobes are. */
static bool put(uint8_t b)
{
    if (!dut->pocket_link_tx_room)
        return false;
    dut->tx_put = 1;
    dut->tx_data = b;
    tick();
    dut->tx_put = 0;
    return true;
}

static std::vector<uint8_t> drain(void)
{
    std::vector<uint8_t> got;
    while (dut->pocket_link_rx_valid)
    {
        got.push_back(dut->pocket_link_rx_data);
        dut->rx_take = 1;
        tick();
        dut->rx_take = 0;
    }
    return got;
}

/* One byte from the master, half a clock period half, and the byte the
 * master read from SO. */
static uint8_t exchange(uint8_t out, int half)
{
    uint8_t in = 0;
    for (int i = 7; i >= 0; i--)
    {
        dut->sck = 0;
        dut->si = (out >> i) & 1;
        ticks(half);
        in = (uint8_t)(in << 1 | dut->pocket_link_so);
        dut->sck = 1;
        ticks(half);
    }
    return in;
}

/* A message of the nanoloop adaptor: bytes back to back, then a gap. */
static std::vector<uint8_t> message(const std::vector<uint8_t> &out, int half,
                                    int gap)
{
    std::vector<uint8_t> in;
    for (uint8_t b : out)
        in.push_back(exchange(b, half));
    ticks(gap);
    return in;
}

UTEST(plink, idle_sends_fill_and_queues_nothing)
{
    reset();
    std::vector<uint8_t> in = message({0x00, 0xFF, 0x00, 0xFF}, 20, 100);
    for (uint8_t b : in)
        ASSERT_EQ(0x00, b);
    ASSERT_FALSE(dut->pocket_link_rx_valid);
}

UTEST(plink, full_duplex_bytes_in_order)
{
    reset();
    std::vector<uint8_t> tx = {0x41, 0x80, 0x01, 0x7E, 0xC3, 0x55};
    for (uint8_t b : tx)
        ASSERT_TRUE(put(b));
    std::vector<uint8_t> rx = {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC};
    std::vector<uint8_t> in = message(rx, 20, 100);
    ASSERT_EQ(tx.size(), in.size());
    for (size_t i = 0; i < tx.size(); i++)
        ASSERT_EQ(tx[i], in[i]);
    std::vector<uint8_t> got = drain();
    ASSERT_EQ(rx.size(), got.size());
    for (size_t i = 0; i < rx.size(); i++)
        ASSERT_EQ(rx[i], got[i]);
}

/* A byte put between messages goes out on the next byte, not after an idle
 * byte that was loaded while the queue was empty. */
UTEST(plink, byte_between_messages_goes_next)
{
    reset();
    message({0x00}, 20, 100);
    ASSERT_TRUE(put(0x5A));
    ticks(10);
    std::vector<uint8_t> in = message({0x00, 0x00}, 20, 100);
    ASSERT_EQ(0x5A, in[0]);
    ASSERT_EQ(0x00, in[1]);
}

/* The first byte put while the link waits between bytes is taken onto
 * the wire at once, so the queue holds TX_DEPTH more. */
UTEST(plink, tx_room_ends_at_depth)
{
    reset();
    int n = 0;
    while (put((uint8_t)(n + 1)))
        n++;
    ASSERT_EQ(17, n);
    std::vector<uint8_t> out(18, 0);
    std::vector<uint8_t> in = message(out, 20, 100);
    for (int i = 0; i < 17; i++)
        ASSERT_EQ(i + 1, in[i]);
    ASSERT_EQ(0x00, in[17]);
    ASSERT_TRUE(dut->pocket_link_tx_room);
}

UTEST(plink, rx_keeps_depth_and_drops_the_rest)
{
    reset();
    std::vector<uint8_t> out;
    for (int i = 0; i < 70; i++)
        out.push_back((uint8_t)(i + 1));
    message(out, 20, 100);
    std::vector<uint8_t> got = drain();
    ASSERT_EQ(64u, got.size());
    for (int i = 0; i < 64; i++)
        ASSERT_EQ(i + 1, got[i]);
}

UTEST(plink, fast_clock)
{
    reset();
    std::vector<uint8_t> tx = {0xA5, 0x5A, 0x3C, 0xC3};
    for (uint8_t b : tx)
        ASSERT_TRUE(put(b));
    std::vector<uint8_t> in = message({0x11, 0x22, 0x33, 0x44}, 8, 40);
    for (size_t i = 0; i < tx.size(); i++)
        ASSERT_EQ(tx[i], in[i]);
    std::vector<uint8_t> got = drain();
    ASSERT_EQ(4u, got.size());
    ASSERT_EQ(0x44, got[3]);
}

/* A pulse shorter than the filter is no edge. */
UTEST(plink, glitch_is_no_edge)
{
    reset();
    ASSERT_TRUE(put(0x81));
    for (int i = 0; i < 5; i++)
    {
        dut->sck = 0;
        ticks(2);
        dut->sck = 1;
        ticks(20);
    }
    std::vector<uint8_t> in = message({0x42}, 20, 100);
    ASSERT_EQ(0x81, in[0]);
    std::vector<uint8_t> got = drain();
    ASSERT_EQ(1u, got.size());
    ASSERT_EQ(0x42, got[0]);
}

/* Three bits, as from a cable plugged in part way through a byte, then a
 * pause: the byte is abandoned and the byte being sent starts again. */
UTEST(plink, resync_after_a_partial_byte)
{
    reset();
    ASSERT_TRUE(put(0xB7));
    for (int i = 0; i < 3; i++)
    {
        dut->sck = 0;
        dut->si = 1;
        ticks(20);
        dut->sck = 1;
        ticks(20);
    }
    ticks(RESYNC_CLKS + 10);
    std::vector<uint8_t> in = message({0x66}, 20, 100);
    ASSERT_EQ(0xB7, in[0]);
    std::vector<uint8_t> got = drain();
    ASSERT_EQ(1u, got.size());
    ASSERT_EQ(0x66, got[0]);
}

UTEST(plink, active_follows_the_clock)
{
    reset();
    ASSERT_FALSE(dut->pocket_link_active);
    message({0x00}, 20, 10);
    ASSERT_TRUE(dut->pocket_link_active);
    ticks(ACTIVE_CLKS - 1000);
    ASSERT_TRUE(dut->pocket_link_active);
    ticks(2000);
    ASSERT_FALSE(dut->pocket_link_active);
}

/* The framing through the link both ways, four bytes to a message as the
 * tool sends them, with every byte value on two channels and the queue
 * filled and emptied as the firmware would. */
UTEST(plink, framing_round_trip)
{
    reset();
    std::vector<std::pair<uint8_t, uint8_t>> send;
    for (int i = 0; i < 256; i++)
        send.push_back({(uint8_t)((i % 7) == 3), (uint8_t)i});
    send.push_back({0, 0xFE});
    send.push_back({1, 0x00});

    std::deque<uint8_t> wire_fw, wire_pc;
    link_enc_t enc_fw, enc_pc;
    link_enc_init(&enc_fw);
    link_enc_init(&enc_pc);
    for (auto &cb : send)
    {
        uint8_t out[LINK_FRAME_MAX];
        size_t n = link_enc_put(&enc_fw, cb.first, cb.second, out);
        wire_fw.insert(wire_fw.end(), out, out + n);
        n = link_enc_put(&enc_pc, cb.first, (uint8_t)(cb.second ^ 0x5A), out);
        wire_pc.insert(wire_pc.end(), out, out + n);
    }

    link_dec_t dec_pc, dec_fw;
    link_dec_init(&dec_pc);
    link_dec_init(&dec_fw);
    std::vector<std::pair<uint8_t, uint8_t>> got_pc, got_fw;
    for (int m = 0; m < 400 && (got_pc.size() < send.size() ||
                                got_fw.size() < send.size());
         m++)
    {
        while (!wire_fw.empty() && put(wire_fw.front()))
            wire_fw.pop_front();
        std::vector<uint8_t> out;
        for (int i = 0; i < 4; i++)
        {
            out.push_back(wire_pc.empty() ? 0x00 : wire_pc.front());
            if (!wire_pc.empty())
                wire_pc.pop_front();
        }
        for (uint8_t w : message(out, 20, 200))
        {
            uint8_t ch, b;
            if (link_dec_take(&dec_pc, w, &ch, &b))
                got_pc.push_back({ch, b});
        }
        for (uint8_t w : drain())
        {
            uint8_t ch, b;
            if (link_dec_take(&dec_fw, w, &ch, &b))
                got_fw.push_back({ch, b});
        }
    }
    ASSERT_EQ(send.size(), got_pc.size());
    ASSERT_EQ(send.size(), got_fw.size());
    for (size_t i = 0; i < send.size(); i++)
    {
        ASSERT_EQ(send[i].first, got_pc[i].first);
        ASSERT_EQ(send[i].second, got_pc[i].second);
        ASSERT_EQ(send[i].first, got_fw[i].first);
        ASSERT_EQ((uint8_t)(send[i].second ^ 0x5A), got_fw[i].second);
    }
}

/* A frame cut short, its escaped byte lost, then a switch: the decoder
 * drops the escape and follows the switch. */
UTEST(plink, decoder_recovers_from_a_lost_byte)
{
    link_dec_t d;
    link_dec_init(&d);
    uint8_t ch = 9, b = 0;
    ASSERT_FALSE(link_dec_take(&d, 0xF1, &ch, &b));
    ASSERT_FALSE(link_dec_take(&d, 0xFE, &ch, &b));
    ASSERT_FALSE(link_dec_take(&d, 0x00, &ch, &b));
    ASSERT_FALSE(link_dec_take(&d, 0xF0, &ch, &b));
    ASSERT_TRUE(link_dec_take(&d, 'A', &ch, &b));
    ASSERT_EQ(0, ch);
    ASSERT_EQ('A', b);
}

UTEST_MAIN()
