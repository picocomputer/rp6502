/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * mister_core with the real MiSTer firmware, boot.rom, sent as Main sends
 * it at core start: the OSD's reset (status[0]) raised, the file sent
 * over hps_io's download at index 0 through sys_top's handshake, then the
 * reset dropped (Main_MiSTer user_io.cpp, user_io_file_tx and the boot
 * ROMs of the core's start). The ARM is modelled at fpga_spi's pace
 * (fpga_io.cpp): each word is put on gp_out, then the strobe, then the
 * ARM waits for the ack to rise, drops the strobe and waits for the ack
 * to fall. Its latency is the clocks it takes to act on what it reads,
 * 0 for the fastest an ARM could be and 20 for one nearer the real
 * HPS's GPIO round trip.
 */

#include "Vtb_mister.h"
#include "Vtb_mister___024root.h"

#include "host/host.h"

#include "tb_asm.h"
#include "tb_mainsav.h"
#include "tb_rom.h"
#include "tb_snap.h"
#include "tb_stage.h"
#include "utest.h"

#include "tb_savvol.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static Vtb_mister *dut;

/* fpga_io.cpp's and spi.cpp's bits of gp_out: the strobe, and the
 * enables of hps_io's file transfer and of its user io. */
#define GP_STROBE (1u << 17)
#define GP_FPGA_EN (1u << 18)
#define GP_IO_EN (1u << 20)

/* hps_io.sv's commands. */
#define FIO_FILE_TX 0x53u
#define FIO_FILE_TX_DAT 0x54u
#define FIO_FILE_INDEX 0x55u
#define FIO_FILE_INFO 0x56u

/* user_io.h's commands of the SD slot. */
#define UIO_GET_SDSTAT 0x16u
#define UIO_SECTOR_RD 0x17u
#define UIO_SECTOR_WR 0x18u
#define UIO_SET_SDSTAT 0x1Cu
#define UIO_SET_SDINFO 0x1Du

/* An op of the ARM: a word sent with fpga_spi, EnableFpga, EnableIO, and
 * DisableFpga or DisableIO. */
#define OP_EN 0x10000u
#define OP_DIS 0x20000u
#define OP_IO 0x40000u

/* The clocks between two of Main's polls of the SD slot. Main polls once a
 * pass of its loop, far less often; a short gap keeps the tests short and
 * changes nothing the core can see but the pace. */
#define SD_GAP 64

/* A bit of 115200 baud is 437.5 clk_sys, so the bench counts the line in
 * half clocks. */
#define HALF_BIT 875L

struct Bench
{
    long s_next = 330, a2_next = 124;
    long t = 0, sys = 0;
    int a2_ph = 0;

    /* The ARM. */
    int lat = 0;
    std::vector<uint32_t> ops;
    size_t pc = 0;
    int phase = 0;
    long wait = 0;
    uint32_t gpo = 0;

    /* What came out of the UART: rx_at is the start bit's fall in
     * clk_sys, or -1 while the line is idle. */
    long rx_at = -1;
    int rx_bits = 0;
    uint32_t rx_shift = 0;
    int rx_prev = 1;
    bool line_bad = false;
    std::string said;

    /* What goes into the UART, a byte at a time, and what the firmware
     * read of it through UART_RX: a read of the host window whose word
     * is a byte with bit 8 set, which nothing else in the window gives
     * here. */
    std::vector<uint8_t> send;
    size_t send_at = 0;
    long tx_at = -1;
    bool stb_q = false;
    std::string heard;

    /* Main's service of the SD slot, once a ROM has mounted its save: a
     * poll of UIO_GET_SDSTAT, then the request it found. got is what
     * hps_io answered each word of the ARM's ops since the poll began.
     * sd_hold keeps the service out of a download. */
    tb_mainsav sav;
    bool sd_on = false;
    bool sd_hold = false;
    int sd_state = 0;
    long sd_gap = 0;
    uint32_t sd_lba = 0, sd_blocks = 0;
    std::vector<uint16_t> got;

    template <typename S> void io(S &s)
    {
        tb_snap_io(s, s_next);
        tb_snap_io(s, a2_next);
        tb_snap_io(s, t);
        tb_snap_io(s, sys);
        tb_snap_io(s, a2_ph);
        tb_snap_io(s, lat);
        tb_snap_io(s, ops);
        tb_snap_io(s, pc);
        tb_snap_io(s, phase);
        tb_snap_io(s, wait);
        tb_snap_io(s, gpo);
        tb_snap_io(s, rx_at);
        tb_snap_io(s, rx_bits);
        tb_snap_io(s, rx_shift);
        tb_snap_io(s, rx_prev);
        tb_snap_io(s, line_bad);
        tb_snap_io(s, said);
        tb_snap_io(s, send);
        tb_snap_io(s, send_at);
        tb_snap_io(s, tx_at);
        tb_snap_io(s, stb_q);
        tb_snap_io(s, heard);
        sav.io(s);
        tb_snap_io(s, sd_on);
        tb_snap_io(s, sd_hold);
        tb_snap_io(s, sd_state);
        tb_snap_io(s, sd_gap);
        tb_snap_io(s, sd_lba);
        tb_snap_io(s, sd_blocks);
        tb_snap_io(s, got);
    }
};
static Bench tb;

static void sd_service();

/* The ARM's step before a clk_sys edge. An action it decides on after a
 * read comes lat clocks later, and so does each write after the last.
 * With nothing else to do it serves the SD slot. */
static void arm_step()
{
    if (tb.pc >= tb.ops.size())
        sd_service();
    if (tb.pc >= tb.ops.size())
        return;
    if (tb.wait > 0)
    {
        tb.wait--;
        return;
    }
    uint32_t op = tb.ops[tb.pc];
    bool ack = dut->tb_mister_ack;
    if (op & (OP_EN | OP_IO | OP_DIS))
    {
        tb.gpo = op & OP_EN   ? tb.gpo | GP_FPGA_EN
                 : op & OP_IO ? tb.gpo | GP_IO_EN
                              : tb.gpo & ~(GP_FPGA_EN | GP_IO_EN);
        tb.pc++;
        tb.wait = tb.lat;
    }
    else
        switch (tb.phase)
        {
        case 0:
            tb.gpo = (tb.gpo & ~(0xFFFFu | GP_STROBE)) | op;
            tb.phase = 1;
            tb.wait = tb.lat;
            break;
        case 1:
            tb.gpo |= GP_STROBE;
            tb.phase = 2;
            tb.wait = tb.lat;
            break;
        case 2:
            if (ack)
            {
                tb.phase = 3;
                tb.wait = tb.lat;
            }
            break;
        case 3:
            tb.gpo &= ~GP_STROBE;
            tb.phase = 4;
            tb.wait = tb.lat;
            break;
        default:
            if (!ack)
            {
                if (tb.sd_state)
                    tb.got.push_back((uint16_t)dut->tb_mister_io_dout);
                tb.phase = 0;
                tb.pc++;
                tb.wait = tb.lat;
            }
            break;
        }
    dut->gp_out = tb.gpo;
}

/* Main's user_io_poll for the SD slot, a step each time the ARM has run
 * out of ops: the poll, then a write's blocks taken from the buffer, or a
 * read's put there, as tb_mainsav.h serves them. */
static void sd_service()
{
    if (!tb.sd_on || tb.sd_hold)
        return;
    std::vector<uint32_t> &o = tb.ops;
    switch (tb.sd_state)
    {
    case 0:
        if (tb.sd_gap > 0)
        {
            tb.sd_gap--;
            return;
        }
        tb.got.clear();
        o.assign({OP_IO, UIO_GET_SDSTAT, 0, 0, 0, OP_DIS});
        tb.pc = 0;
        tb.sd_state = 1;
        return;
    case 1:
    {
        uint16_t c = tb.got[0];
        uint32_t op = c & 3u;
        tb.sd_blocks = ((c >> 9) & 0x3Fu) + 1;
        tb.sd_lba = tb.got[2] | (uint32_t)tb.got[3] << 16;
        tb.got.clear();
        tb.pc = 0;
        if (!(c & 0x8000u) || !op)
        {
            o.clear();
            break;
        }
        if (op == 2)
        {
            o.assign({OP_IO, UIO_SECTOR_WR});
            o.insert(o.end(), tb.sd_blocks * 256, 0u);
            o.push_back(OP_DIS);
            tb.sd_state = 2;
            return;
        }
        std::vector<uint8_t> data = tb.sav.read(tb.sd_lba, tb.sd_blocks);
        o.assign({OP_IO, UIO_SECTOR_RD});
        for (size_t i = 0; i < data.size(); i += 2)
            o.push_back((uint32_t)data[i] | (uint32_t)data[i + 1] << 8);
        o.push_back(OP_DIS);
        tb.sd_state = 3;
        return;
    }
    case 2:
    {
        std::vector<uint8_t> data;
        for (size_t i = 1; i <= tb.sd_blocks * 256u; i++)
        {
            data.push_back((uint8_t)tb.got[i]);
            data.push_back((uint8_t)(tb.got[i] >> 8));
        }
        tb.sav.write(tb.sd_lba, data);
        o.clear();
        tb.pc = 0;
        break;
    }
    default:
        o.clear();
        tb.pc = 0;
        break;
    }
    tb.sd_state = 0;
    tb.sd_gap = SD_GAP;
}

static bool arm_idle()
{
    return tb.pc >= tb.ops.size();
}

static void cycle();

/* The SD slot's service between two requests, and held there, so a
 * download has the ARM to itself, as Main's user_io_file_tx has. */
static void sd_pause()
{
    while (tb.sd_on && (tb.sd_state || !arm_idle()))
        cycle();
    tb.sd_hold = true;
    tb.ops.clear();
    tb.pc = 0;
}

/* The far end of the UART after a clk_sys edge: it reads the core's TX,
 * holding every edge of a byte to 115200 within a clock, and drives the
 * core's RX. */
static void line_step()
{
    int txd = dut->tb_mister_uart_txd;
    long now = tb.sys;
    if (tb.rx_at < 0)
    {
        if (!txd && tb.rx_prev)
        {
            tb.rx_at = now;
            tb.rx_bits = 0;
            tb.rx_shift = 0;
        }
    }
    else
    {
        long h = 2 * (now - tb.rx_at);
        if (txd != tb.rx_prev)
        {
            long m = (h + HALF_BIT / 2) / HALF_BIT;
            long off = h - m * HALF_BIT;
            if (off < -2 || off > 2)
                tb.line_bad = true;
        }
        /* The first clock past the middle of the next bit. */
        if (2 * h >= (2 * tb.rx_bits + 1) * HALF_BIT)
        {
            tb.rx_shift |= (uint32_t)txd << tb.rx_bits;
            if (++tb.rx_bits == 10)
            {
                if ((tb.rx_shift & 1) || !(tb.rx_shift >> 9))
                    tb.line_bad = true;
                tb.said.push_back((char)(tb.rx_shift >> 1 & 0xFF));
                tb.rx_at = -1;
            }
        }
    }
    tb.rx_prev = txd;

    /* Into the core, back to back, each bit starting on the clock at or
     * after its time. */
    if (tb.tx_at < 0 && tb.send_at < tb.send.size())
        tb.tx_at = now;
    int rxd = 1;
    if (tb.tx_at >= 0)
    {
        long k = 2 * (now - tb.tx_at) / HALF_BIT;
        uint32_t frame = 0x200u | ((uint32_t)tb.send[tb.send_at] << 1);
        if (k < 10)
            rxd = (frame >> k) & 1;
        else
        {
            tb.send_at++;
            tb.tx_at = tb.send_at < tb.send.size() ? now : -1;
            rxd = tb.tx_at < 0 ? 1 : 0;
        }
    }
    dut->uart_rxd = rxd;

    if (tb.stb_q)
    {
        uint32_t v = dut->rootp->tb_mister__DOT__core__DOT__host_rdata;
        if (v >> 8 == 1u)
            tb.heard.push_back((char)(v & 0xFF));
    }
    tb.stb_q = dut->rootp->tb_mister__DOT__core__DOT__host_stb;
}

/* clk_sys has the period 330, and clk_a2 twice its rate, rising 124 and
 * 289 units after each clk_sys edge with clk_ph low across the first and
 * high across the second, as test_pocket.cpp has them. */
static void tick()
{
    long next = tb.s_next < tb.a2_next ? tb.s_next : tb.a2_next;
    tb.t = next;
    bool sedge = next == tb.s_next;
    bool a2edge = next == tb.a2_next;
    if (sedge)
        arm_step();
    if (a2edge)
    {
        dut->clk_ph = tb.a2_ph;
        dut->clk_a2 = 1;
    }
    if (sedge)
        dut->clk_sys = 1;
    dut->eval();
    if (sedge)
    {
        dut->clk_sys = 0;
        tb.s_next += 330;
        tb.sys++;
        line_step();
    }
    if (a2edge)
    {
        dut->clk_a2 = 0;
        tb.a2_next += 165;
        tb.a2_ph ^= 1;
    }
    dut->eval();
}

static void cycle()
{
    long s = tb.sys;
    while (tb.sys == s)
        tick();
}

static void cycles(long n)
{
    while (n-- > 0)
        cycle();
}

static auto &chip()
{
    return dut->rootp->tb_mister__DOT__chip__DOT__mem;
}

static bool soft_cpu_held()
{
    return !dut->rootp->tb_mister__DOT__core__DOT__mrst_n;
}

/* Main's user_io_file_tx for a file at an index, from set_index to the
 * end of the download. A start address other than 0 is sent with
 * FIO_FILE_TX as hps_io takes it, which Main does only for a load into
 * the DDR; here it stands for the words of a file before it. With mount,
 * a Load ROM's, the save is mounted on SD slot 0 after the last word and
 * before the download ends, as user_io_file_mount does it: the size, then
 * the mount and whether it is read-only. */
static void arm_send(const std::vector<uint8_t> &file, uint8_t index,
                     const char *ext, uint32_t start = 0, bool mount = false)
{
    std::vector<uint32_t> &o = tb.ops;
    o.insert(o.end(), {OP_EN, FIO_FILE_INDEX, index, OP_DIS});
    o.insert(o.end(), {OP_EN, FIO_FILE_INFO,
                       (uint32_t)(ext[0] << 8 | ext[1]),
                       (uint32_t)(ext[2] << 8 | ext[3]), OP_DIS});
    if (start)
        o.insert(o.end(), {OP_EN, FIO_FILE_TX, 0xFF, start & 0xFFFFu,
                           start >> 16, OP_DIS});
    else
        o.insert(o.end(), {OP_EN, FIO_FILE_TX, 0xFF, OP_DIS});
    for (size_t at = 0; at < file.size(); at += 4096)
    {
        size_t n = file.size() - at < 4096 ? file.size() - at : 4096;
        o.insert(o.end(), {OP_EN, FIO_FILE_TX_DAT});
        for (size_t i = 0; i < n; i += 2)
        {
            uint32_t lo = file[at + i];
            uint32_t hi = i + 1 < n ? file[at + i + 1] : 0;
            o.push_back(lo | hi << 8);
        }
        o.push_back(OP_DIS);
    }
    if (mount)
    {
        uint64_t size = tb.sav.mount();
        o.insert(o.end(), {OP_IO, UIO_SET_SDINFO, (uint32_t)(size & 0xFFFFu),
                           (uint32_t)(size >> 16 & 0xFFFFu),
                           (uint32_t)(size >> 32 & 0xFFFFu),
                           (uint32_t)(size >> 48 & 0xFFFFu), OP_DIS});
        o.insert(o.end(), {OP_IO, UIO_SET_SDSTAT,
                           1u | (tb.sav.readonly ? 0x80u : 0u), OP_DIS});
    }
    o.insert(o.end(), {OP_EN, FIO_FILE_TX, 0x00, OP_DIS});
}

/* Runs the ARM through what it was given. */
static bool arm_run(long limit)
{
    while (!arm_idle() && limit-- > 0)
        cycle();
    tb.ops.clear();
    tb.pc = 0;
    tb.sd_hold = false;
    return limit > 0;
}

static void power_on(int lat)
{
    tb = Bench{};
    tb.lat = lat;
    if (dut)
    {
        dut->final();
        delete dut;
    }
    dut = new Vtb_mister;
    dut->pll_locked = 0;
    dut->reset = 0;
    dut->status = 0;
    dut->gp_out = 0;
    dut->uart_rxd = 1;
    for (int i = 0; i < 3; i++)
        dut->rtc[i] = 0;
    dut->ps2_key = 0;
    dut->ps2_mouse = 0;
    dut->ps2_mouse_ext = 0;
    for (int i = 0; i < 4; i++)
        dut->joystick[i] = 0;
    dut->joystick_l_analog = 0;
    dut->joystick_r_analog = 0;
    dut->joystick_trig = 0;
    for (int i = 0; i < 32; i++)
        tick();
    dut->pll_locked = 1;
}

/* What RP6502.sv makes of status[0]. */
static void osd_reset(bool on)
{
    dut->status = on ? 1u : 0u;
    dut->reset = on;
}

/* Main's user_io_send_rtc after the boot ROMs: 2026-11-28 12:34:56, a
 * Saturday, MSM6242B's layout as in sw/bridge.h, and the toggle. */
static void send_rtc()
{
    dut->rtc[0] = 0x28123456u;
    dut->rtc[1] = 0x40062611u;
    dut->rtc[2] = dut->rtc[2] ^ 1u;
}

static std::vector<uint8_t> boot_rom()
{
    std::vector<uint8_t> fw;
    tb_stage_load(SW_BIN, fw);
    return fw;
}

static bool sdram_holds(const std::vector<uint8_t> &f, uint32_t base = 0)
{
    auto &m = chip();
    for (size_t i = 0; i < f.size(); i += 2)
    {
        uint16_t w = (uint16_t)(f[i] | (i + 1 < f.size() ? f[i + 1] << 8 : 0));
        if (m[(base + i) >> 1] != w)
            return false;
    }
    return true;
}

/* One frame of mister_video as sys/ takes it: the pixels with CE and DE
 * from one rise of VS to the next. */
static size_t capture_frame(std::vector<uint32_t> &fb)
{
    fb.clear();
    int vs = dut->tb_mister_vs;
    long budget = 900000;
    while (budget-- > 0)
    {
        cycle();
        int now = dut->tb_mister_vs;
        bool rise = now && !vs;
        vs = now;
        if (rise)
            break;
    }
    budget = 900000;
    while (budget-- > 0)
    {
        cycle();
        int now = dut->tb_mister_vs;
        if (now && !vs)
            break;
        vs = now;
        if (dut->tb_mister_ce && dut->tb_mister_de)
            fb.push_back((uint32_t)dut->tb_mister_r << 16 |
                         (uint32_t)dut->tb_mister_g << 8 | dut->tb_mister_b);
    }
    return fb.size();
}

/* Runs until the terminal is stable: a frame like the one before it, with
 * nothing said on the UART since. Returns its CRC, or 0 when it never
 * settles. */
static uint32_t settle(int limit = 60)
{
    std::vector<uint32_t> fb;
    uint32_t prev = 0;
    size_t said = tb.said.size();
    for (int f = 0; f < limit; f++)
    {
        size_t n = capture_frame(fb);
        uint32_t crc = host_crc32(0, fb.data(), n * sizeof(uint32_t));
        bool lit = false;
        for (uint32_t p : fb)
            lit |= p != 0;
        bool quiet = tb.said.size() == said && tb.rx_at < 0;
        said = tb.said.size();
        if (n == 640u * 480u && lit && quiet && crc == prev)
        {
            return crc;
        }
        prev = crc;
    }
    return 0;
}

/* The console's terminal as the firmware leaves it after its boot: its
 * line and the cursor, which blinks, 15 frames shown and 15 not, so the
 * frame that settles is either. */
#define TERMINAL_CRC 0xCDFE531Du
#define TERMINAL_BLINK_CRC 0xF15C12A7u

static void check_terminal(int *utest_result, uint32_t crc)
{
    ASSERT_NE(crc, 0u);
    if (getenv("RP6502_BLESS_CRC"))
        fprintf(stderr, "    %-12s 0x%08X\n", "terminal", crc);
    else if (crc != TERMINAL_BLINK_CRC)
        ASSERT_EQ(crc, TERMINAL_CRC);
}

/* Main's core start: the reset raised, boot.rom sent at index 0, the RTC
 * sent and the reset dropped. Through the download the soft CPU is held,
 * and once it ends the SDRAM holds the file. unready counts the clocks a
 * word waited, holding the ARM, for the controller to be ready. */
static void core_start(int *utest_result, const std::vector<uint8_t> &fw,
                       long *unready = nullptr)
{
    osd_reset(true);
    cycles(64);
    arm_send(fw, 0x00, "ROM\0");
    /* fw_ok falls on the clock after the download rises. */
    bool held = true, dl = false;
    while (!arm_idle())
    {
        cycle();
        held &= soft_cpu_held() && !(dl && dut->tb_mister_fw_ok);
        dl = dut->rootp->tb_mister__DOT__download;
        if (unready)
            *unready += dut->rootp->tb_mister__DOT__core__DOT__held
                        && !dut->rootp->tb_mister__DOT__core__DOT__sdram_ready;
    }
    ASSERT_TRUE(held);
    ASSERT_TRUE(arm_run(1));
    ASSERT_TRUE(sdram_holds(fw));
    send_rtc();
    cycles(64);
    osd_reset(false);
}

/* Boots from power on with boot.rom at an ARM latency, to the terminal. */
static void boot(int *utest_result, int lat)
{
    std::vector<uint8_t> fw = boot_rom();
    ASSERT_GT(fw.size(), (size_t)0x10000);
    power_on(lat);
    ASSERT_FALSE(sdram_holds(fw));
    /* Main starts at once: the first word waits for the controller. */
    ASSERT_FALSE((bool)dut->rootp->tb_mister__DOT__core__DOT__sdram_ready);
    long unready = 0;
    core_start(utest_result, fw, &unready);
    if (*utest_result)
        return;
    ASSERT_GT(unready, 1000L);
    ASSERT_TRUE(dut->tb_mister_fw_ok);
    check_terminal(utest_result, settle());
    ASSERT_FALSE(tb.line_bad);
}

/* The machine booted at latency 0 and settled, or the snapshot of it. */
static bool booted(int *utest_result)
{
    tb_snap_key k;
    tb_snap_io(k, boot_rom());
    k.flush();
    std::string path = tb_snap_path(tb_snap_dir(TEST_SCRATCH, "mister"), k.h);
    std::vector<uint8_t> v;
    if (tb_snap_read(path, v))
    {
        if (dut)
        {
            dut->final();
            delete dut;
        }
        dut = tb_snap_make<Vtb_mister>(v, tb);
        return true;
    }
    boot(utest_result, 0);
    if (*utest_result)
        return false;
    tb_snap_write(path, tb_snap_take(*dut, tb));
    return true;
}

UTEST(mister, boot_rom_boots_to_the_terminal_arm_latency_0)
{
    boot(utest_result, 0);
}

UTEST(mister, boot_rom_boots_to_the_terminal_arm_latency_20)
{
    boot(utest_result, 20);
}

/* The OSD's reset with no new download boots the same firmware again. */
UTEST(mister, an_osd_reset_boots_clean)
{
    ASSERT_TRUE(booted(utest_result));
    osd_reset(true);
    cycles(100000);
    ASSERT_TRUE(soft_cpu_held());
    ASSERT_TRUE(dut->tb_mister_fw_ok);
    osd_reset(false);
    check_terminal(utest_result, settle());
}

/* Main loading the core again: the reset, boot.rom over the old one, the
 * reset dropped. The soft CPU's memory, both blocks, is left unfit to run
 * in the reset, so the boot is from what the download wrote. */
UTEST(mister, a_download_after_a_reset_boots_clean)
{
    std::vector<uint8_t> fw = boot_rom();
    ASSERT_TRUE(booted(utest_result));
    osd_reset(true);
    cycles(64);
    ASSERT_TRUE(soft_cpu_held());
    tb_stage_poke(chip(), TB_STAGE_MEM_BASE,
                  std::vector<uint8_t>(TB_STAGE_MEM_SIZE, 0xFF));
    ASSERT_FALSE(sdram_holds(fw));
    core_start(utest_result, fw);
    check_terminal(utest_result, settle());
}

/* hps_io adds 2 to the address at the end of a download whether or not a
 * word came, so a 0-byte boot.rom ends at 2, and it never runs. */
UTEST(mister, an_empty_boot_rom_never_runs)
{
    power_on(0);
    osd_reset(true);
    arm_send({}, 0x00, "ROM\0");
    ASSERT_TRUE(arm_run(1000000));
    ASSERT_EQ((uint32_t)dut->rootp->tb_mister__DOT__addr, 2u);
    osd_reset(false);
    cycles(2 * 840000);
    ASSERT_FALSE(dut->tb_mister_fw_ok);
    ASSERT_TRUE(soft_cpu_held());
    ASSERT_TRUE(tb.said.empty());
}

/* A boot.rom past the ROM block never runs. */
UTEST(mister, an_oversized_boot_rom_never_runs)
{
    std::vector<uint8_t> fw = boot_rom();
    fw.resize(TB_STAGE_MEM_ROM_SIZE + 2, 0);
    power_on(0);
    osd_reset(true);
    arm_send(fw, 0x00, "ROM\0");
    ASSERT_TRUE(arm_run(20000000));
    osd_reset(false);
    cycles(2 * 840000);
    ASSERT_FALSE(dut->tb_mister_fw_ok);
    ASSERT_TRUE(soft_cpu_held());
    ASSERT_TRUE(tb.said.empty());
}

/* Main sends boot1.rom at index 0x40 before boot.rom. It is not the
 * firmware: nothing of it lands and nothing runs, and boot.rom after it
 * boots as ever. */
UTEST(mister, boot1_rom_at_index_0x40_is_ignored)
{
    std::vector<uint8_t> junk(4096, 0xA5);
    power_on(0);
    osd_reset(true);
    arm_send(junk, 0x40, "ROM\0");
    bool waited = false;
    while (!arm_idle())
    {
        cycle();
        waited |= (bool)dut->rootp->tb_mister__DOT__core__DOT__held;
    }
    ASSERT_TRUE(arm_run(1));
    ASSERT_FALSE(waited);
    ASSERT_FALSE(dut->tb_mister_fw_ok);
    for (size_t i = 0; i < junk.size(); i += 2)
        ASSERT_NE((uint32_t)chip()[i >> 1], 0xA5A5u);
    core_start(utest_result, boot_rom());
    check_terminal(utest_result, settle());
}

/* What the firmware prints goes out on the UART at 115200 8N1, every edge
 * where 115200 puts it: the line it prints with no ROM. Bytes into the
 * UART at 115200 reach the console, which takes each of them from the
 * core's queue in order. */
UTEST(mister, the_uart_carries_the_console)
{
    ASSERT_TRUE(booted(utest_result));
    ASSERT_FALSE(tb.line_bad);
    ASSERT_NE(tb.said.find("?No ROM loaded"), std::string::npos);

    /* As many as the console's ring holds, MANIFOLD_RING_SIZE, with no
     * program to read them; it takes them as the line brings them. */
    std::string typed;
    for (int i = 0; i < 32; i++)
        typed.push_back((char)(' ' + i));
    tb.heard.clear();
    tb.send.assign(typed.begin(), typed.end());
    tb.send_at = 0;
    cycles((long)(typed.size() + 4) * 4375);
    ASSERT_TRUE(tb.heard == typed);
    auto *r = dut->rootp;
    ASSERT_EQ(r->tb_mister__DOT__core__DOT__uart__DOT__rx_wp,
              r->tb_mister__DOT__core__DOT__uart__DOT__rx_rp);
    ASSERT_FALSE(tb.line_bad);
}

/* The OSD's Load ROM, F1 in CONF_STR: Main's user_io_file_tx at index 1,
 * the extension as Main sends it, the dot first. */
#define LOAD_ROM 0x01u
#define RP6_EXT ".RP6"

/* sw/bridge.h's ROM slot: ROM_BRIDGE, its SDRAM address, and ROM_MAX. */
#define ROM_BASE 0x00200000u
#define ROM_MAX 0x01E00000u

static std::vector<uint8_t> read_rom(const char *path)
{
    std::vector<uint8_t> rom;
    FILE *f = fopen(path, "rb");
    if (!f)
        return rom;
    uint8_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        rom.insert(rom.end(), buf, buf + n);
    fclose(f);
    return rom;
}

static bool sixty_five_held()
{
    return !dut->rootp->tb_mister__DOT__core__DOT__machine__DOT__resb;
}

static uint32_t rom_size()
{
    return dut->rootp->tb_mister__DOT__core__DOT__slot_size;
}

/* What a Load ROM's download saw: the 6502 held by the time each word
 * came, the download's start being a clock or two ahead of the hold, and
 * the clocks the ARM was held by ioctl_wait. */
struct Load
{
    bool held = true;
    long waited = 0;
    bool ended = false;
};

/* A Load ROM, as Main sends one, run to its end and a little past it,
 * where the ROM's size is posted. index's high 2 bits are where the file's
 * extension is in the F entry's list. */
static Load load_rom(const std::vector<uint8_t> &rom, uint32_t start = 0,
                     uint8_t index = LOAD_ROM)
{
    Load l;
    sd_pause();
    arm_send(rom, index, RP6_EXT, start, true);
    while (!arm_idle())
    {
        cycle();
        if (dut->rootp->tb_mister__DOT__wr)
            l.held &= sixty_five_held();
        l.waited += dut->rootp->tb_mister__DOT__core__DOT__held;
    }
    arm_run(1);
    tb.sd_on = true;
    cycles(16);
    l.ended = !dut->rootp->tb_mister__DOT__core__DOT__rom_stop;
    return l;
}

/* Runs until the UART has said what, at most limit frames. */
static bool said_by(const std::string &what, size_t from, int limit = 60)
{
    for (int f = 0; f < limit; f++)
    {
        if (tb.said.find(what, from) != std::string::npos)
            return true;
        cycles(840000);
    }
    bool found = tb.said.find(what, from) != std::string::npos;
    if (!found)
        fprintf(stderr, "said: [%s]\n", tb.said.substr(from).c_str());
    return found;
}

/* argv.rp6502 prints its argv, a | for each NUL: argv[0] ends it. */
#define ARGV_SAYS ":MiSTer.rp6502|]"

/* The terminal after the boot's line and argv.rp6502's, and after the
 * boot's line and the refusal's, each with the cursor shown and not. A
 * program the next ROM replaced leaves nothing of its own there. */
#define ARGV_TERMINAL_CRC 0xF194C7CDu
#define ARGV_TERMINAL_BLINK_CRC 0x1A4FB92Au
#define BIG_TERMINAL_CRC 0x43839F4Cu
#define BIG_TERMINAL_BLINK_CRC 0xA858E1ABu

static void check_crc(int *utest_result, const char *name, uint32_t crc,
                      uint32_t want, uint32_t blink)
{
    ASSERT_NE(crc, 0u);
    if (getenv("RP6502_BLESS_CRC"))
        fprintf(stderr, "    %-12s 0x%08X\n", name, crc);
    else if (crc != blink)
        ASSERT_EQ(crc, want);
}

/* A ROM from the OSD lands in the ROM slot, every word of it, with the
 * ARM held by ioctl_wait while the SDRAM takes each, and runs: argv[0] is
 * the slot's one name, and what it prints is on the terminal and the
 * UART. Its size is the file's, odd here, plus the 0 hps_io's last word
 * carries. The OSD's reset runs it again. */
UTEST(mister, a_rom_from_the_osd_runs)
{
    std::vector<uint8_t> rom = read_rom(ARGV_ROM);
    ASSERT_EQ(rom.size() & 1, (size_t)1);
    ASSERT_TRUE(booted(utest_result));
    size_t from = tb.said.size();
    Load l = load_rom(rom);
    ASSERT_TRUE(l.held && l.ended);
    ASSERT_GT(l.waited, (long)(rom.size() / 2));
    ASSERT_TRUE(sdram_holds(rom, ROM_BASE));
    ASSERT_EQ(rom_size(), (uint32_t)rom.size() + 1);
    ASSERT_TRUE(said_by(ARGV_SAYS, from));
    check_crc(utest_result, "argv", settle(), ARGV_TERMINAL_CRC,
              ARGV_TERMINAL_BLINK_CRC);
    ASSERT_FALSE(tb.line_bad);

    from = tb.said.size();
    osd_reset(true);
    cycles(100000);
    osd_reset(false);
    ASSERT_TRUE(said_by(ARGV_SAYS, from));
}

/* A Load ROM while a program runs stops it at the download's start, as
 * the Pocket's hot reload does, and the new ROM runs in its place. */
UTEST(mister, a_second_rom_replaces_the_first)
{
    std::vector<uint8_t> first = read_rom(ROMS_DIR "/mode3_8bpp.rp6502");
    std::vector<uint8_t> second = read_rom(ARGV_ROM);
    ASSERT_FALSE(first.empty());
    ASSERT_TRUE(booted(utest_result));
    Load l = load_rom(first);
    ASSERT_TRUE(l.held && l.ended);
    ASSERT_TRUE(sdram_holds(first, ROM_BASE));
    cycles(4 * 840000);
    ASSERT_FALSE(sixty_five_held());
    std::vector<uint32_t> fb;
    size_t n = capture_frame(fb);
    uint32_t crc = host_crc32(0, fb.data(), n * sizeof(uint32_t));
    ASSERT_NE(crc, TERMINAL_CRC);
    ASSERT_NE(crc, TERMINAL_BLINK_CRC);

    size_t from = tb.said.size();
    l = load_rom(second);
    ASSERT_TRUE(l.held && l.ended);
    ASSERT_TRUE(sdram_holds(second, ROM_BASE));
    ASSERT_TRUE(said_by(ARGV_SAYS, from));
    check_crc(utest_result, "hot", settle(), ARGV_TERMINAL_CRC,
              ARGV_TERMINAL_BLINK_CRC);
}

/* A ROM past the slot's 30 MB is refused: what fell past the slot is
 * written nowhere, the console says why, and nothing runs. A download
 * that starts 2 bytes short of the end stands for the 30 MB before it.
 * The next ROM loads and runs as ever, here at index 0x41, as Main sends
 * a file whose extension is second in the F entry's list. */
UTEST(mister, a_rom_too_large_is_refused)
{
    ASSERT_TRUE(booted(utest_result));
    auto &m = chip();
    uint16_t bottom = m[0];
    size_t from = tb.said.size();
    std::vector<uint8_t> big = {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC};
    Load l = load_rom(big, ROM_MAX - 2);
    ASSERT_TRUE(l.held && l.ended);
    ASSERT_EQ((uint32_t)m[(ROM_BASE + ROM_MAX - 2) >> 1], 0x3412u);
    ASSERT_EQ((uint32_t)m[0], (uint32_t)bottom);
    ASSERT_EQ(rom_size(), 0xFFFFFFFFu);
    ASSERT_TRUE(said_by("?ROM too large", from));
    check_crc(utest_result, "big", settle(), BIG_TERMINAL_CRC,
              BIG_TERMINAL_BLINK_CRC);
    ASSERT_TRUE(sixty_five_held());

    std::vector<uint8_t> rom = read_rom(ARGV_ROM);
    from = tb.said.size();
    ASSERT_TRUE(load_rom(rom, 0, LOAD_ROM | 0x40u).ended);
    ASSERT_EQ(rom_size(), (uint32_t)rom.size() + 1);
    ASSERT_TRUE(said_by(ARGV_SAYS, from));
}

/* Main's input, as hps_io gives it: a program that maps the keyboard's,
 * the mouse's and the gamepads' blocks into XRAM, and then waits. */
#define AT_KEYS 0xFE00u
#define AT_MOUSE 0xFE40u
#define AT_PADS 0xFF00u

static std::vector<uint8_t> input_mapper()
{
    tb_asm p;
    p.xreg(0, 0, 0, AT_KEYS);
    p.xreg(0, 0, 1, AT_MOUSE);
    p.xreg(0, 0, 2, AT_PADS);
    p.jmp(p.here());
    return tb_rom_image(TB_ORG, p.b);
}

static uint8_t xram_at(uint16_t a)
{
    auto *r = dut->rootp;
    size_t w = a >> 2;
    switch (a & 3)
    {
    case 0: return r->tb_mister__DOT__core__DOT__machine__DOT__xram__DOT__mem0[w];
    case 1: return r->tb_mister__DOT__core__DOT__machine__DOT__xram__DOT__mem1[w];
    case 2: return r->tb_mister__DOT__core__DOT__machine__DOT__xram__DOT__mem2[w];
    default: return r->tb_mister__DOT__core__DOT__machine__DOT__xram__DOT__mem3[w];
    }
}

static bool key_bit(uint8_t usage)
{
    return xram_at((uint16_t)(AT_KEYS + (usage >> 3))) >> (usage & 7) & 1;
}

/* Runs until what holds, a frame at most, so the firmware has polled. */
template <typename F> static bool until(F what, long limit = 840000)
{
    while (limit > 0)
    {
        if (what())
            return true;
        cycles(1000);
        limit -= 1000;
    }
    return what();
}

/* ps2_key as hps_io sets it at the end of a key's command: bit 10 toggled,
 * bit 9 for down, bit 8 for E0. It holds for two clocks, as the next
 * command could change it no sooner. */
static void ps2_key(uint16_t code, bool down)
{
    uint16_t t = (uint16_t)(~dut->ps2_key & 0x400u);
    dut->ps2_key = (uint16_t)(t | (down ? 0x200u : 0) | code);
    cycles(2);
}

/* ps2_mouse as hps_io sets it at the end of a mouse's command: the three
 * PS/2 bytes, bit 24 toggled. dx and dy are nine bits, Y up. */
static void ps2_mouse(uint8_t buttons, int dx, int dy)
{
    uint32_t t = ~dut->ps2_mouse & (1u << 24);
    uint32_t status = 0x08u | (buttons & 7u) | (dx < 0 ? 0x10u : 0)
                      | (dy < 0 ? 0x20u : 0);
    dut->ps2_mouse = t | (uint32_t)(dy & 0xFF) << 16 | (uint32_t)(dx & 0xFF) << 8
                     | status;
    cycles(2);
}

/* Keys, mouse and joysticks from hps_io's ports reach the XRAM blocks:
 * through mister_core's registers and its key queue, sw/hps.c and the HID
 * drivers. Keys that come faster than the firmware reads them wait in the
 * queue, so a key that went down and up between two reads still did. */
UTEST(mister, hps_io_input_reaches_xram)
{
    ASSERT_TRUE(booted(utest_result));
    ASSERT_TRUE(load_rom(input_mapper()).ended);
    ASSERT_TRUE(until([] { return xram_at(AT_KEYS) & 1; }, 20 * 840000L));
    auto *r = dut->rootp;

    ps2_key(0x1C, true); /* A */
    ASSERT_TRUE(until([] { return key_bit(0x04); }));
    ASSERT_EQ(xram_at(AT_KEYS) & 1, 0);
    ps2_key(0x100 | 0x74, true); /* E0 74, right */
    ASSERT_TRUE(until([] { return key_bit(0x4F); }));
    ASSERT_FALSE(key_bit(0x5E)); /* not the keypad's 6 */
    ps2_key(0x1C, false);
    ps2_key(0x100 | 0x74, false);
    ASSERT_TRUE(until([] { return xram_at(AT_KEYS) & 1; }));
    ASSERT_FALSE(key_bit(0x04));
    ASSERT_FALSE(key_bit(0x4F));

    /* B down and up, then C down, before the firmware can read one. */
    ps2_key(0x32, true);
    ps2_key(0x32, false);
    ps2_key(0x21, true);
    ASSERT_EQ((r->tb_mister__DOT__core__DOT__key_wp
               - r->tb_mister__DOT__core__DOT__key_rp) & 0x1F, 3u);
    ASSERT_TRUE(until([] { return key_bit(0x06); }));
    ASSERT_FALSE(key_bit(0x05));
    ps2_key(0x21, false);
    ASSERT_TRUE(until([] { return xram_at(AT_KEYS) & 1; }));
    ASSERT_EQ(r->tb_mister__DOT__core__DOT__key_wp,
              r->tb_mister__DOT__core__DOT__key_rp);

    /* The mouse: right 0x40 with the left button, then left 2, a count
     * of the block for each two; up 0x20; then from ps2_mouse_ext the
     * fourth button and a notch of the wheel away from the user, which
     * PS/2 counts -1 and HID +1. */
    uint8_t x0 = xram_at(AT_MOUSE + 1), y0 = xram_at(AT_MOUSE + 2);
    uint16_t sx0 = r->tb_mister__DOT__core__DOT__mouse_x;
    uint16_t sy0 = r->tb_mister__DOT__core__DOT__mouse_y;
    ps2_mouse(0x01, 0x40, 0);
    ASSERT_TRUE(until([&] { return xram_at(AT_MOUSE + 1) == (uint8_t)(x0 + 0x20); }));
    ASSERT_EQ(xram_at(AT_MOUSE), 0x01);
    ps2_mouse(0x01, -2, 0x20);
    ASSERT_TRUE(until([&] { return xram_at(AT_MOUSE + 2) == (uint8_t)(y0 - 0x10); }));
    ASSERT_EQ(xram_at(AT_MOUSE + 1), (uint8_t)(x0 + 0x1F));
    /* The block's counts are eight bits, which hide the high byte of the
     * sums that the console's pointer follows: a nine bit -2 is -2 in all
     * sixteen. */
    ASSERT_EQ((uint16_t)(r->tb_mister__DOT__core__DOT__mouse_x - sx0), 0x003Eu);
    ASSERT_EQ((uint16_t)(r->tb_mister__DOT__core__DOT__mouse_y - sy0), 0x0020u);
    ps2_mouse(0x00, 0, -0x20);
    ASSERT_TRUE(until([&] { return xram_at(AT_MOUSE + 2) == y0; }));
    ASSERT_EQ((uint16_t)(r->tb_mister__DOT__core__DOT__mouse_y - sy0), 0u);
    uint8_t w0 = xram_at(AT_MOUSE + 3);
    dut->ps2_mouse_ext = 0x0100 | 0xFF;
    ps2_mouse(0x00, 0, 0);
    ASSERT_TRUE(until([&] { return xram_at(AT_MOUSE + 3) == (uint8_t)(w0 + 1); }));
    ASSERT_EQ(xram_at(AT_MOUSE), 0x08);

    /* Player 1 holds down with A, its left stick up and right and its
     * left trigger most of the way; player 2 holds B. Player 3 has sent
     * nothing, so is no controller. */
    dut->joystick[0] = (1u << 2) | (1u << 4);
    dut->joystick_l_analog = 0x817Fu;
    dut->joystick_trig = 0x40C0u;
    dut->joystick[1] = 1u << 5;
    ASSERT_TRUE(until([] {
        return xram_at(AT_PADS + 2) == 0x01 && xram_at(AT_PADS + 12) == 0x02;
    }));
    ASSERT_EQ(xram_at(AT_PADS), 0x80u | 0x20u | 0x02u); /* eastern, down */
    ASSERT_EQ((int8_t)xram_at(AT_PADS + 4), 127);
    ASSERT_EQ((int8_t)xram_at(AT_PADS + 5), -127);
    ASSERT_EQ(xram_at(AT_PADS + 8), 0xC0);
    ASSERT_EQ(xram_at(AT_PADS + 9), 0x40);
    ASSERT_EQ(xram_at(AT_PADS + 10), 0x80u | 0x20u);
    ASSERT_EQ(xram_at(AT_PADS + 12), 0x02);
    for (int i = 0; i < 10; i++)
        ASSERT_EQ(xram_at((uint16_t)(AT_PADS + 20 + i)), 0);

    dut->joystick[0] = 0;
    dut->joystick[1] = 0;
    dut->joystick_l_analog = 0;
    dut->joystick_trig = 0;
    ASSERT_TRUE(until([] {
        return xram_at(AT_PADS + 2) == 0 && xram_at(AT_PADS + 12) == 0;
    }));
    ASSERT_EQ(xram_at(AT_PADS), 0x80u | 0x20u);
    ASSERT_EQ(xram_at(AT_PADS + 10), 0x80u | 0x20u);
}

/* SAVE: in the ROM's .sav on SD slot 0, which Main serves by its own
 * rules, tb_mainsav.h's, and sw/sav.c keeps to them: it grows the file
 * by 16 KiB appends from the block that holds its end, confirms each by a
 * marker read back, and never reads at or past the size it knows. */
#define SAV_GROW 0x4000u
#define SAV_BLOCK 512u
#define MIB (1024u * 1024u)

/* savgrow.py's bytes: B.TMP, written after A.TMP is removed. */
#define SAVGROW_B 0x3C
#define SAVGROW_B_BYTES (20u * 1024u)

/* A file of bytes bytes holding a fresh volume. */
static std::vector<uint8_t> fresh_volume(size_t bytes)
{
    std::vector<uint8_t> v(bytes, 0);
    tb_savvol(v.data(), v.size());
    return v;
}

static uint64_t core_sav_size()
{
    return dut->rootp->tb_mister__DOT__core__DOT__sd_size;
}

/* A run of n bytes of b in the .sav. */
static bool sav_holds(uint8_t b, size_t n)
{
    const std::vector<uint8_t> &f = tb.sav.file;
    return std::search_n(f.begin(), f.end(), n, b) != f.end();
}

/* What every .sav the backing leaves holds to: a volume at its start;
 * Main dropped none of its writes, nor kept less of one, and it read
 * nothing at or past the end of the file; no request was over 16 KiB; and
 * the core's size is the file's. */
static void sav_check(int *utest_result)
{
    const std::vector<uint8_t> &f = tb.sav.file;
    ASSERT_TRUE(tb.sav.exists);
    ASSERT_GE(f.size(), (size_t)SAV_BLOCK);
    ASSERT_EQ(f[510], 0x55);
    ASSERT_EQ(f[511], 0xAA);
    ASSERT_EQ(tb.sav.dropped, 0L);
    ASSERT_EQ(tb.sav.cut, 0L);
    ASSERT_EQ(tb.sav.past_end, 0L);
    ASSERT_LE(tb.sav.max_blocks, 32L);
    ASSERT_EQ(core_sav_size(), (uint64_t)f.size());
}

/* Runs a savgrow.py program loaded from the OSD until it says DONE. */
static bool savgrow_runs(int *utest_result, const char *path, const char *done)
{
    std::vector<uint8_t> rom = read_rom(path);
    if (rom.empty() || !booted(utest_result))
        return false;
    size_t from = tb.said.size();
    if (!load_rom(rom).ended)
        return false;
    return said_by(done, from, 1200);
}

/* With no .sav, Main mounts the slot to make one at its first write, of
 * block 0: SAVE:'s first write makes it, with the volume in it, and grows
 * it by appends after that. */
UTEST(mister, the_first_write_makes_the_save)
{
    ASSERT_TRUE(savgrow_runs(utest_result, SAVGROW_ROM, "SAVGROW DONE"));
    sav_check(utest_result);
    ASSERT_EQ(tb.sav.first_append, 0L);
    ASSERT_EQ(tb.sav.file.size() % SAV_GROW, 0u);
    ASSERT_GT(tb.sav.appends, 1L);
    ASSERT_TRUE(sav_holds(SAVGROW_B, SAVGROW_B_BYTES));
}

/* A .sav of any whole number of blocks grows from its last, the first
 * block Main takes a write of past it, and ends on a 16 KiB boundary. */
UTEST(mister, a_save_of_any_block_count_grows_from_its_end)
{
    ASSERT_TRUE(booted(utest_result));
    tb.sav.with(fresh_volume(SAV_GROW + SAV_BLOCK));
    size_t from = tb.said.size();
    ASSERT_TRUE(load_rom(read_rom(SAVGROW_ROM)).ended);
    ASSERT_TRUE(said_by("SAVGROW DONE", from, 1200));
    sav_check(utest_result);
    ASSERT_EQ(tb.sav.first_append, (long)(SAV_GROW / SAV_BLOCK + 1));
    ASSERT_EQ(tb.sav.file.size() % SAV_GROW, 0u);
    ASSERT_TRUE(sav_holds(SAVGROW_B, SAVGROW_B_BYTES));
}

/* A .sav padded to the volume's 64 MiB is written where it is: nothing
 * grows it. */
UTEST(mister, a_64_mib_save_is_written_without_growing)
{
    ASSERT_TRUE(booted(utest_result));
    tb.sav.with(fresh_volume(64 * MIB));
    size_t from = tb.said.size();
    ASSERT_TRUE(load_rom(read_rom(SAVGROW_ROM)).ended);
    ASSERT_TRUE(said_by("SAVGROW DONE", from, 1200));
    sav_check(utest_result);
    ASSERT_EQ(tb.sav.file.size(), (size_t)(64 * MIB));
    ASSERT_EQ(tb.sav.appends, 0L);
    ASSERT_TRUE(sav_holds(SAVGROW_B, SAVGROW_B_BYTES));
}

/* Main tells the core nothing of a write it kept less of, here on a card
 * that fills at 16 KiB: the create lands whole, and the growth past it
 * lands not at all, its first request cut to nothing and the rest of the
 * append, past what landed, dropped. Its marker reads back as zeros, so
 * the program is told, and the core's size stays at what landed, where
 * every later try starts again. */
UTEST(mister, a_growth_the_card_dropped_is_caught_by_its_marker)
{
    ASSERT_TRUE(booted(utest_result));
    tb.sav.none();
    tb.sav.cap = SAV_GROW;
    size_t from = tb.said.size();
    ASSERT_TRUE(load_rom(read_rom(SAVFAR_ROM)).ended);
    ASSERT_TRUE(said_by("SAVFAR FAILED e=", from, 1200));
    ASSERT_TRUE(tb.sav.exists);
    ASSERT_EQ(tb.sav.file.size(), (size_t)SAV_GROW);
    ASSERT_GE(tb.sav.cut, 1L);
    ASSERT_GE(tb.sav.past_end, 1L);
    ASSERT_EQ(core_sav_size(), (uint64_t)SAV_GROW);
    ASSERT_EQ(tb.said.find("SAVFAR DONE", from), std::string::npos);
}

/* A .sav of 31 blocks grows by appends from block 31, so the last request
 * of each is one block, the marker's alone, and the card fills partway
 * into it. The read that confirms it fills Main's buffer with the part
 * that landed, and the rest of the block is the buffer's from before,
 * which, read where the request wrote, is the rest of the same marker.
 * It is read from the block before, so the program is told, and the
 * core's size never passes the file's. */
UTEST(mister, a_lone_marker_block_the_card_cut_is_caught)
{
    ASSERT_TRUE(booted(utest_result));
    tb.sav.with(fresh_volume(SAV_GROW - SAV_BLOCK));
    tb.sav.fill_in_lone = true;
    size_t from = tb.said.size();
    ASSERT_TRUE(load_rom(read_rom(SAVFAR_ROM)).ended);
    ASSERT_TRUE(said_by("SAVFAR FAILED e=", from, 1200));
    ASSERT_FALSE(tb.sav.fill_in_lone);
    ASSERT_GE(tb.sav.cut, 1L);
    ASSERT_EQ(tb.sav.file.size() % SAV_BLOCK, (size_t)tb_mainsav::FILL_IN_LONE);
    ASSERT_EQ(core_sav_size(), (uint64_t)(SAV_GROW - SAV_BLOCK));
    ASSERT_EQ(tb.said.find("SAVFAR DONE", from), std::string::npos);
}

/* A .sav Main could open only to read refuses the ROM at its launch, and
 * nothing is written. */
UTEST(mister, a_read_only_save_refuses_the_rom)
{
    ASSERT_TRUE(booted(utest_result));
    tb.sav.with(fresh_volume(SAV_GROW), true);
    size_t from = tb.said.size();
    ASSERT_TRUE(load_rom(read_rom(ARGV_ROM)).ended);
    ASSERT_TRUE(said_by("?Save file read-only", from));
    cycles(2 * 840000);
    ASSERT_EQ(tb.said.find(ARGV_SAYS, from), std::string::npos);
    ASSERT_TRUE(sixty_five_held());
    ASSERT_EQ(tb.sav.writes, 0L);
}

/* A .sav that holds no volume refuses the ROM at its launch, and is left
 * as it was. */
UTEST(mister, an_invalid_save_refuses_the_rom)
{
    ASSERT_TRUE(booted(utest_result));
    std::vector<uint8_t> junk(4096, 0xA5);
    tb.sav.with(junk);
    size_t from = tb.said.size();
    ASSERT_TRUE(load_rom(read_rom(ARGV_ROM)).ended);
    ASSERT_TRUE(said_by("?Save file invalid", from));
    cycles(2 * 840000);
    ASSERT_EQ(tb.said.find(ARGV_SAYS, from), std::string::npos);
    ASSERT_TRUE(sixty_five_held());
    ASSERT_EQ(tb.sav.writes, 0L);
    ASSERT_TRUE(tb.sav.file == junk);
}

/* filetest.rp6502 (tests/filetest) on SAVE:, the MiSTer's only drive,
 * run to its AGAIN prompt. What the console said goes to filetest.log,
 * which tests/filetest/run.py judges as the test filetest.mister-rtl. It
 * removes what it made at its end, and the .sav keeps to the rules. */
UTEST(mister, the_whole_drive_conforms)
{
    std::vector<uint8_t> rom = read_rom(FILETEST_ROM);
    ASSERT_FALSE(rom.empty());
    ASSERT_TRUE(booted(utest_result));
    tb.sav.none();
    size_t from = tb.said.size();
    ASSERT_TRUE(load_rom(rom).ended);
    bool done = said_by("FILETEST AGAIN?", from, 6000);
    FILE *log = fopen(TEST_SCRATCH "/filetest.log", "wb");
    ASSERT_TRUE(log != NULL);
    fwrite(tb.said.data() + from, 1, tb.said.size() - from, log);
    fclose(log);
    ASSERT_TRUE(done);
    sav_check(utest_result);
}

UTEST_STATE();

int main(int argc, const char *const argv[])
{
    Verilated::commandArgs(argc, const_cast<char **>(argv));
    dut = new Vtb_mister;
    int rc = utest_main(argc, argv);
    dut->final();
    delete dut;
    return rc;
}
