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

#include "core/com/dcon.h"
#include "core/sys/version.h"
#include "host/host.h"

#include "mister_version.h"
#include "filetest_judge.h"
#include "tb_asm.h"
#include "tb_mainsav.h"
#include "tb_mainss.h"
#include "tb_rom.h"
#include "tb_snap.h"
#include "tb_spawn.h"
#include "tb_stage.h"
#include "tb_shard.h"
#include "utest.h"

#include "tb_savvol.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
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
#define UIO_ATRIG 0x46u

/* An op of the ARM: a word sent with fpga_spi, EnableFpga, EnableIO, and
 * DisableFpga or DisableIO, or one of Main's own between them: OP_MAIN
 * with MAIN_SS, process_ss for the ROM file main_name, or with MAIN_COPY,
 * main_file's copy into the DDR3 at main_at. */
#define OP_EN 0x10000u
#define OP_DIS 0x20000u
#define OP_IO 0x40000u
#define OP_MAIN 0x80000u
#define MAIN_SS 0u
#define MAIN_COPY 1u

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

    /* What Main's own ops act on. */
    std::string main_name;
    std::vector<uint8_t> main_file;
    uint32_t main_at = 0;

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

    /* The DDR3, its port and Main's side of it, and the popups the core
     * asked hps_io for: the last, and how many. sys_reset is sys_top's
     * RESET. we_q and held_q are the port's write and the soft CPU's
     * reset a clock before, since the port shows a request a clock after
     * it is taken: victims counts line writes begun on the port that were
     * taken while the soft CPU was held, and slot_writes the core's
     * writes into the ROM slot, which only Main writes. */
    tb_mainss ss;
    bool sys_reset = false;
    bool we_q = false, held_q = false;
    long victims = 0, slot_writes = 0;
    bool info_q = false;
    uint8_t info = 0;
    long infos = 0;

    /* The tool on MiSTer's Linux, on the debug console's block in the
     * DDR3 (src/core/dcon_remote.py): while on, it polls every poll_every
     * clocks, taking up to take_max bytes of the output ring into out and
     * putting what waits in typing into the input ring. */
    bool tool_on = false;
    long poll_every = 5000, poll_in = 0;
    uint32_t take_max = UINT32_MAX;
    std::string out;
    size_t out_from = 0; /* where in said out starts */
    std::string typing;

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
        tb_snap_io(s, main_name);
        tb_snap_io(s, main_file);
        tb_snap_io(s, main_at);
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
        ss.io(s);
        tb_snap_io(s, sys_reset);
        tb_snap_io(s, we_q);
        tb_snap_io(s, held_q);
        tb_snap_io(s, victims);
        tb_snap_io(s, slot_writes);
        tb_snap_io(s, info_q);
        tb_snap_io(s, info);
        tb_snap_io(s, infos);
        tb_snap_io(s, tool_on);
        tb_snap_io(s, poll_every);
        tb_snap_io(s, poll_in);
        tb_snap_io(s, take_max);
        tb_snap_io(s, out);
        tb_snap_io(s, out_from);
        tb_snap_io(s, typing);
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
    if (op & OP_MAIN)
    {
        if ((op & 0xFFFFu) == MAIN_SS)
            tb.ss.load_rom(tb.main_name);
        else
            tb.ss.copy(tb.main_at, tb.main_file);
        tb.pc++;
        tb.wait = tb.lat;
    }
    else if (op & (OP_EN | OP_IO | OP_DIS))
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

static bool soft_cpu_held();

/* The DDR3's port and Main's poll of the slots before a clk_sys edge,
 * and the popups after it, with sys_top's RESET as the bench has it. */
static void ddr_step()
{
    tb_mainss::port p = {};
    p.addr = dut->tb_mister_ddr_addr;
    p.din = dut->tb_mister_ddr_din;
    p.be = dut->tb_mister_ddr_be;
    p.burstcnt = dut->tb_mister_ddr_burstcnt;
    p.rd = dut->tb_mister_ddr_rd;
    p.we = dut->tb_mister_ddr_we;
    bool begun = p.we && !tb.we_q;
    tb.victims += begun && p.burstcnt > 1 && tb.held_q;
    tb.slot_writes += begun && (uint64_t)p.addr * 8 >= MISTER_SLOT_BASE;
    tb.ss.step(p, tb.sys_reset);
    tb.we_q = p.we;
    tb.held_q = soft_cpu_held();
    dut->sys_reset = tb.sys_reset;
    dut->ddr_busy = p.busy;
    dut->ddr_dout = p.dout;
    dut->ddr_dout_ready = p.ready;
    tb.ss.poll();
}

/* The offset of a word of core/com/dcon.h's block. */
#define DC(field) ((uint32_t)offsetof(dcon_header_t, field))

static uint32_t dc(uint32_t off)
{
    return tb.ss.dcon_word(off);
}

/* The block is whole: its id and version. */
static bool dc_found()
{
    return memcmp(tb.ss.dcon_bytes(0, DCON_ID_SIZE).data(),
                  "RP6502 DCON\0\0\0\0\0", DCON_ID_SIZE) == 0 &&
           dc(DC(version)) == DCON_VERSION;
}

/* One poll of the tool, as dcon_remote.py makes it. */
static void tool_poll()
{
    if (!dc_found())
        return;
    const uint32_t os = dc(DC(out_size)), wr = dc(DC(out_wr));
    uint32_t rd = dc(DC(out_rd));
    const uint32_t ring = dc(DC(out_off));
    for (uint32_t n = 0; rd != wr && n < tb.take_max; n++)
    {
        tb.out.push_back((char)tb.ss.dcon_byte(ring + rd));
        rd = (rd + 1) % os;
    }
    tb.ss.dcon_set(DC(out_rd), rd);
    const uint32_t is = dc(DC(in_size)), ir = dc(DC(in_rd));
    uint32_t iw = dc(DC(in_wr));
    size_t n = 0;
    while (n < tb.typing.size() && (iw + 1) % is != ir)
    {
        tb.ss.dcon_put(dc(DC(in_off)) + iw, (uint8_t)tb.typing[n++]);
        iw = (iw + 1) % is;
    }
    tb.typing.erase(0, n);
    tb.ss.dcon_set(DC(in_wr), iw);
}

static void tool_step()
{
    if (tb.tool_on && --tb.poll_in <= 0)
    {
        tb.poll_in = tb.poll_every;
        tool_poll();
    }
}

/* The tool asks for pacing, or gives it up: the count one more, bit 0
 * on or off. */
static void tool_pace(bool on)
{
    tb.ss.dcon_set(DC(pace), ((dc(DC(pace)) >> 1) + 1) << 1 | (on ? 1u : 0u));
}

static bool tool_paced()
{
    return (dc(DC(pace)) & 1) && dc(DC(pace)) != dc(DC(released));
}

static void info_step()
{
    bool req = dut->tb_mister_info_req;
    if (req && !tb.info_q)
    {
        tb.info = dut->tb_mister_info;
        tb.infos++;
    }
    tb.info_q = req;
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
    {
        arm_step();
        ddr_step();
    }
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
        info_step();
        tool_step();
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

static bool soft_cpu_held()
{
    return !dut->rootp->tb_mister__DOT__core__DOT__mrst_n;
}

/* Main's user_io_file_tx for a file at an index, from set_index to the
 * end of the download. load_at is the F entry's address in the DDR3, 0
 * for none. With one, Main sends hps_io the file's size as it starts the
 * download, and when the file ends at or below the DDR3's end, copies it
 * there itself and sends none of it; any other file goes through hps_io,
 * a word at a time. size is the file's when file is only its start, whose
 * words past file are not sent, standing for the rest. With fs_name, an
 * FS entry's file of that name, Main fills the savestate slots once the
 * download has begun (process_ss), and mounts the save on SD slot 0 after
 * the file and before the download ends, as user_io_file_mount does it:
 * the size, then the mount and whether it is read-only. */
static void arm_send(const std::vector<uint8_t> &file, uint8_t index,
                     const char *ext, uint32_t load_at = 0,
                     const char *fs_name = nullptr, uint32_t size = 0)
{
    if (!size)
        size = (uint32_t)file.size();
    std::vector<uint32_t> &o = tb.ops;
    o.insert(o.end(), {OP_EN, FIO_FILE_INDEX, index, OP_DIS});
    o.insert(o.end(), {OP_EN, FIO_FILE_INFO,
                       (uint32_t)(ext[0] << 8 | ext[1]),
                       (uint32_t)(ext[2] << 8 | ext[3]), OP_DIS});
    if (load_at && size)
        o.insert(o.end(), {OP_EN, FIO_FILE_TX, 0xFF, size & 0xFFFFu,
                           size >> 16, OP_DIS});
    else
        o.insert(o.end(), {OP_EN, FIO_FILE_TX, 0xFF, OP_DIS});
    if (fs_name)
    {
        tb.main_name = fs_name;
        o.push_back(OP_MAIN | MAIN_SS);
    }
    if (load_at >= 0x20000000u &&
        (uint64_t)load_at + size <= tb_mainss::DDR_END)
    {
        tb.main_file = file;
        tb.main_at = load_at;
        o.push_back(OP_MAIN | MAIN_COPY);
    }
    else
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
    if (fs_name)
    {
        uint64_t sav = tb.sav.mount();
        o.insert(o.end(), {OP_IO, UIO_SET_SDINFO, (uint32_t)(sav & 0xFFFFu),
                           (uint32_t)(sav >> 16 & 0xFFFFu),
                           (uint32_t)(sav >> 32 & 0xFFFFu),
                           (uint32_t)(sav >> 48 & 0xFFFFu), OP_DIS});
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

/* The firmware the bench boots: the release's, or with the debug console,
 * sw_bin_mister_dcon. */
static const char *sw_bin = SW_BIN;

static void power_on(int lat, const char *fw = SW_BIN)
{
    sw_bin = fw;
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
    dut->sys_reset = 0;
    dut->status = 0;
    dut->gp_out = 0;
    dut->uart_rxd = 1;
    dut->ddr_busy = 0;
    dut->ddr_dout = 0;
    dut->ddr_dout_ready = 0;
    for (int i = 0; i < 3; i++)
        dut->rtc[i] = 0;
    dut->timestamp = 0;
    dut->ps2_key = 0;
    dut->ps2_mouse = 0;
    dut->ps2_mouse_ext = 0;
    for (int i = 0; i < 4; i++)
        dut->joystick[i] = 0;
    dut->joystick_l_analog = 0;
    dut->joystick_r_analog = 0;
    for (int i = 0; i < 32; i++)
        tick();
    dut->pll_locked = 1;
}

/* What RP6502.sv makes of status[0]. */
static void osd_reset(bool on)
{
    dut->status = (dut->status & ~1u) | (on ? 1u : 0u);
    dut->reset = on;
}

/* The clock Main sends at a core start, user_io_send_rtc's: the RTC, the
 * local time in MSM6242B's layout as in sw/bridge.h, and the TIMESTAMP,
 * seconds since 1970. A stock Main sends the local standard time there.
 * The bench's is 2026-11-28 12:34:56, a Saturday, out of summer time, so
 * the two are the same. */
struct MainClock
{
    uint32_t rtc_time, rtc_date, timestamp;
};
#define RTC_LOCAL 1795869296u
static const MainClock MAIN_CLOCK = {0x28123456u, 0x40062611u, RTC_LOCAL};
static MainClock main_clock = MAIN_CLOCK;

/* Main's user_io_send_rtc after the boot ROMs, each with its toggle. */
static void send_rtc()
{
    dut->rtc[0] = main_clock.rtc_time;
    dut->rtc[1] = main_clock.rtc_date;
    dut->rtc[2] = dut->rtc[2] ^ 1u;
    dut->timestamp = (uint64_t)main_clock.timestamp
                     | (~dut->timestamp & (1ull << 32));
}


static std::vector<uint8_t> boot_rom()
{
    std::vector<uint8_t> fw;
    tb_stage_load(sw_bin, fw);
    return fw;
}

/* The DDR3 holds f at at, the soft CPU's memory by default. */
static bool ddr_holds(const std::vector<uint8_t> &f,
                      uint32_t at = MISTER_MEM_BASE)
{
    return tb.ss.read(at, f.size()) == f;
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

/* The title screen's text, sw/welcome.c's, each row as it shows, the
 * version's what the bench's firmware is stamped with. */
static std::vector<std::string> welcome_rows()
{
    return {"Picocomputer 6502", version_string(),
            "https://picocomputer.github.io/",
            "  Win+F12              Menu and Load ROM   ",
            "  Win+F1 to F4         Load savestate 1-4  ",
            "  Win+Alt+F1 to F4     Save savestate 1-4  "};
}

/* The firmware sent the title screen on the UART since from. */
static bool welcome_said(size_t from)
{
    for (const std::string &row : welcome_rows())
        if (tb.said.find(row, from) == std::string::npos)
        {
            fprintf(stderr, "said: [%s]\n", tb.said.substr(from).c_str());
            return false;
        }
    return true;
}

/* The characters of the terminal's cell memory: a cell is a word, and a
 * character of the code page is its low byte. */
static std::string screen_text()
{
    auto &cells = dut->rootp->tb_mister__DOT__core__DOT__machine__DOT__mode0__DOT__cell0;
    std::string s;
    for (size_t i = 0; i < 7440; i++)
        s += (char)cells[i];
    return s;
}

/* The terminal shows the title screen's text. */
static bool welcome_shown()
{
    std::string s = screen_text();
    for (const std::string &row : welcome_rows())
        if (s.find(row) == std::string::npos)
        {
            fprintf(stderr, "not shown: [%s]\n", row.c_str());
            return false;
        }
    return true;
}

/* The console's terminal as the firmware leaves it after its boot: the
 * title screen, its cursor hidden, so the frame that settles is the one
 * frame there is. */
#define TERMINAL_CRC 0x81E3D2A2u

static void check_terminal(int *utest_result, uint32_t crc)
{
    ASSERT_NE(crc, 0u);
    if (getenv("RP6502_BLESS_CRC"))
        fprintf(stderr, "    %-12s 0x%08X\n", "terminal", crc);
    else
        ASSERT_EQ(crc, TERMINAL_CRC);
}

/* Main's core start: the reset raised, boot.rom sent at index 0, the RTC
 * sent and the reset dropped. Through the download the soft CPU is held,
 * and once it ends the DDR3 holds the file. */
static void core_start(int *utest_result, const std::vector<uint8_t> &fw)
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
    }
    ASSERT_TRUE(held);
    ASSERT_TRUE(arm_run(1));
    ASSERT_TRUE(ddr_holds(fw));
    send_rtc();
    cycles(64);
    osd_reset(false);
}

/* Boots from power on with boot.rom at an ARM latency, to the terminal,
 * with the DDR3's random latency when jitter. */
static void boot(int *utest_result, int lat, const char *path = SW_BIN,
                 bool jitter = false)
{
    sw_bin = path;
    std::vector<uint8_t> fw = boot_rom();
    ASSERT_GT(fw.size(), (size_t)0x10000);
    power_on(lat, path);
    tb.ss.jitter = jitter;
    ASSERT_FALSE(ddr_holds(fw));
    core_start(utest_result, fw);
    if (*utest_result)
        return;
    ASSERT_TRUE(dut->tb_mister_fw_ok);
    check_terminal(utest_result, settle());
    ASSERT_FALSE(tb.line_bad);
}

/* The machine booted at latency 0 and settled with Main's clock at
 * clock, or the snapshot of it. */
static bool booted(int *utest_result, const MainClock &clock = MAIN_CLOCK,
                   const char *fw = SW_BIN)
{
    main_clock = clock;
    sw_bin = fw;
    tb_snap_key k;
    tb_snap_io(k, boot_rom());
    tb_snap_io(k, clock);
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
    boot(utest_result, 0, fw);
    if (*utest_result)
        return false;
    tb_snap_write(path, tb_snap_take(*dut, tb));
    return true;
}

/* Every case ends with the DDR3's port as the guards of tb_mainss.h want
 * it: nothing asked for outside the core's part of the DDR3, no write cut
 * short and nothing asked for while the terminator held the port. */
struct mister
{
};

UTEST_F_SETUP(mister)
{
    (void)utest_result;
    (void)utest_fixture;
}

UTEST_F_TEARDOWN(mister)
{
    (void)utest_fixture;
    ASSERT_EQ(tb.ss.outside, 0L);
    ASSERT_EQ(tb.ss.in_flight_at_reset, 0L);
    ASSERT_EQ(tb.ss.while_reset, 0L);
}

UTEST_F(mister, boot_rom_boots_to_the_terminal_arm_latency_0)
{
    boot(utest_result, 0);
}

UTEST_F(mister, boot_rom_boots_to_the_terminal_arm_latency_20)
{
    boot(utest_result, 20);
}

/* The OSD's reset with no new download boots the same firmware again. */
UTEST_F(mister, an_osd_reset_boots_clean)
{
    ASSERT_TRUE(booted(utest_result));
    size_t from = tb.said.size();
    osd_reset(true);
    cycles(100000);
    ASSERT_TRUE(soft_cpu_held());
    ASSERT_TRUE(dut->tb_mister_fw_ok);
    osd_reset(false);
    check_terminal(utest_result, settle());
    ASSERT_TRUE(welcome_said(from));
}

/* Main loading the core again: the reset, boot.rom over the old one, the
 * reset dropped. The soft CPU's memory in the DDR3, both blocks, is left
 * unfit to run in the reset, as whatever ran before in the DDR3 could
 * leave it, so the boot is from what the download wrote. */
UTEST_F(mister, a_download_after_a_reset_boots_clean)
{
    std::vector<uint8_t> fw = boot_rom();
    ASSERT_TRUE(booted(utest_result));
    osd_reset(true);
    cycles(64);
    ASSERT_TRUE(soft_cpu_held());
    tb.ss.write(MISTER_MEM_BASE,
                std::vector<uint8_t>(TB_STAGE_MEM_SIZE, 0xA5));
    ASSERT_FALSE(ddr_holds(fw));
    core_start(utest_result, fw);
    check_terminal(utest_result, settle());
}

/* hps_io adds 2 to the address at the end of a download whether or not a
 * word came, so a 0-byte boot.rom ends at 2, and it never runs. */
UTEST_F(mister, an_empty_boot_rom_never_runs)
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
UTEST_F(mister, an_oversized_boot_rom_never_runs)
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
 * firmware: nothing of it lands, the DDR3 is not touched, nothing runs,
 * and boot.rom after it boots as ever. */
UTEST_F(mister, boot1_rom_at_index_0x40_is_ignored)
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
    ASSERT_EQ(tb.ss.writes, 0L);
    ASSERT_TRUE(tb.ss.pages.empty());
    core_start(utest_result, boot_rom());
    check_terminal(utest_result, settle());
}

/* The soft CPU leaves its reset only once the DDR3 has taken boot.rom's
 * last word, not when the download ends, so its first fetch never finds
 * the firmware short of a word. The DDR3 holds the write of the last word
 * far past the download's end, and holds each other command a random
 * while. */
UTEST_F(mister, the_firmware_runs_only_after_its_last_write_is_taken)
{
    std::vector<uint8_t> fw = boot_rom();
    power_on(0);
    tb.ss.jitter = true;
    tb.ss.slow_at = (MISTER_MEM_BASE + (uint32_t)fw.size() - 1) / 8;
    tb.ss.slow_wait = 1000;
    osd_reset(true);
    cycles(64);
    arm_send(fw, 0x00, "ROM\0");
    bool rose = false, ok_q = false, dl_q = false, slow_at_end = false;
    long guard = 0;
    while ((!arm_idle() || !rose) && guard++ < 100000000L)
    {
        cycle();
        bool dl = dut->rootp->tb_mister__DOT__download;
        if (!dl && dl_q)
            slow_at_end = dut->tb_mister_ddr_we &&
                          dut->tb_mister_ddr_addr == tb.ss.slow_at;
        dl_q = dl;
        bool ok = dut->tb_mister_fw_ok;
        if (ok && !ok_q)
        {
            rose = true;
            ASSERT_FALSE((bool)dut->tb_mister_ddr_we);
            ASSERT_FALSE((bool)dut->rootp->tb_mister__DOT__core__DOT__held);
            ASSERT_TRUE(ddr_holds(fw));
        }
        ok_q = ok;
    }
    ASSERT_TRUE(rose);
    ASSERT_TRUE(slow_at_end);
    tb.ss.slow_at = UINT32_MAX;
    ASSERT_TRUE(arm_run(1));
    send_rtc();
    cycles(64);
    osd_reset(false);
    check_terminal(utest_result, settle());
}

/* The boot, with the DDR3's latency random from the bench's p99 to its
 * worst and its port holding commands and burst words at random. */
UTEST_F(mister, boot_with_random_ddr3_latency)
{
    boot(utest_result, 0, SW_BIN, true);
}

/* The OSD's reset, and Main's download of boot.rom after it, at any time
 * the firmware runs: no line of the cache's reaches the DDR3 once the
 * soft CPU is held, before the boot loader's words or after them, so
 * boot.rom lands whole and boots. The few times here are unlikely to find
 * a line write asked for on the very clock of the reset; the mddr case
 * a_victim_write_pending_at_reset_is_dropped gives mister_mem that clock
 * itself. */
UTEST_F(mister, a_dirty_line_at_reset_never_overwrites_a_new_boot_rom)
{
    std::vector<uint8_t> fw = boot_rom();
    ASSERT_TRUE(booted(utest_result));
    for (long k = 0; k < 4; k++)
    {
        cycles(1000 + 997 * k);
        core_start(utest_result, fw);
        if (*utest_result)
            return;
        ASSERT_EQ(tb.victims, 0L);
        cycles(840000L);
    }
    check_terminal(utest_result, settle());
}

/* What the firmware prints goes out on the UART at 115200 8N1, every edge
 * where 115200 puts it: the welcome it prints with no ROM. Bytes into the
 * UART at 115200 reach the console, which takes each of them from the
 * core's queue in order. */
UTEST_F(mister, the_uart_carries_the_console)
{
    ASSERT_TRUE(booted(utest_result));
    ASSERT_FALSE(tb.line_bad);
    ASSERT_TRUE(welcome_said(0));
    ASSERT_TRUE(welcome_shown());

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
 * the extension as Main sends it, the dot first. The entry gives the ROM
 * slot's address, ROM_AT, so Main copies a file that fits into the DDR3
 * itself. ROM_AT and ROM_MAX are the slot, sw/bridge.h's ROM_IMG in the
 * DDR3 and its ROM_MAX. */
#define LOAD_ROM 0x01u
#define RP6_EXT ".RP6"
#define ROM_AT MISTER_SLOT_BASE
#define ROM_MAX MISTER_SLOT_MAX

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

/* What a Load ROM's download saw: the 6502 held from a few clocks into
 * the download, which the hold follows by a clock or two, to its end; the
 * words hps_io wrote, which only Main's fallback for a file too large for
 * the DDR3 sends; and the clocks the ARM was held by ioctl_wait. */
struct Load
{
    bool held = true;
    long words = 0;
    long waited = 0;
    bool ended = false;
};

/* A Load ROM, as Main sends one, run to its end and a little past it,
 * where the ROM's size is posted. index's high 2 bits are where the file's
 * extension is in the F entry's list, and name is the file's, which names
 * its savestates, whose slots Main fills before it sends the file. load_at
 * and size are arm_send's. */
static Load load_rom(const std::vector<uint8_t> &rom, uint8_t index = LOAD_ROM,
                     const char *name = "rom.rp6502",
                     uint32_t load_at = ROM_AT, uint32_t size = 0)
{
    Load l;
    sd_pause();
    arm_send(rom, index, RP6_EXT, load_at, name, size);
    long in_dl = 0;
    while (!arm_idle())
    {
        cycle();
        if (dut->rootp->tb_mister__DOT__download)
        {
            if (++in_dl > 4)
                l.held &= sixty_five_held();
        }
        else
            in_dl = 0;
        l.words += dut->rootp->tb_mister__DOT__wr;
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

/* The terminal after the title screen and argv.rp6502's line, and
 * after the title screen and the refusal's. A program the next ROM
 * replaced leaves nothing of its own there, but its session's end shows
 * the cursor, which blinks, 15 frames shown and 15 not, so that frame is
 * either; after the title screen alone the cursor is hidden. */
#define ARGV_TERMINAL_CRC 0x8A88C556u
#define ARGV_TERMINAL_BLINK_CRC 0x3108DC33u
#define BIG_TERMINAL_CRC 0x2873B4B5u

static void check_crc(int *utest_result, const char *name, uint32_t crc,
                      uint32_t want, uint32_t blink)
{
    ASSERT_NE(crc, 0u);
    if (getenv("RP6502_BLESS_CRC"))
        fprintf(stderr, "    %-12s 0x%08X\n", name, crc);
    else if (crc != blink)
        ASSERT_EQ(crc, want);
}

/* A ROM from the OSD lands in the ROM slot, Main's copy, with nothing
 * through hps_io and the ARM never held, and runs: argv[0] is the slot's
 * one name, and what it prints is on the terminal and the UART. The OSD's
 * reset runs it again. The welcome is for no ROM, so neither start
 * prints it. */
UTEST_F(mister, a_rom_from_the_osd_runs)
{
    std::vector<uint8_t> rom = read_rom(ARGV_ROM);
    ASSERT_FALSE(rom.empty());
    ASSERT_TRUE(booted(utest_result));
    size_t from = tb.said.size();
    Load l = load_rom(rom);
    ASSERT_TRUE(l.held && l.ended);
    ASSERT_EQ(l.words, 0L);
    ASSERT_EQ(l.waited, 0L);
    ASSERT_TRUE(ddr_holds(rom, ROM_AT));
    ASSERT_TRUE(said_by(ARGV_SAYS, from));
    check_crc(utest_result, "argv", settle(), ARGV_TERMINAL_CRC,
              ARGV_TERMINAL_BLINK_CRC);
    ASSERT_FALSE(tb.line_bad);
    ASSERT_EQ(tb.said.find("Picocomputer 6502", from), std::string::npos);

    from = tb.said.size();
    osd_reset(true);
    cycles(100000);
    osd_reset(false);
    ASSERT_TRUE(said_by(ARGV_SAYS, from));
    ASSERT_EQ(tb.said.find("Picocomputer 6502", from), std::string::npos);
    ASSERT_EQ(tb.slot_writes, 0L);
}

/* The ROM's size is what hps_io held through the download, the file's,
 * which the host window gives the firmware and soc's ROM landing has. */
UTEST_F(mister, a_rom_reports_its_size)
{
    std::vector<uint8_t> rom = read_rom(ROMS_DIR "/mode3_8bpp.rp6502");
    ASSERT_FALSE(rom.empty());
    ASSERT_TRUE(booted(utest_result));
    uint8_t upd = dut->rootp->tb_mister__DOT__core__DOT__rom_upd;
    Load l = load_rom(rom);
    ASSERT_TRUE(l.held && l.ended);
    ASSERT_EQ(rom_size(), (uint32_t)rom.size());
    ASSERT_EQ((uint8_t)dut->rootp->tb_mister__DOT__core__DOT__rom_upd,
              (uint8_t)(upd + 1));
    ASSERT_TRUE(dut->tb_mister_menumask & 1);
}

/* A file of an odd size is a ROM of that size, its last byte its own: the
 * slot past it, which holds what the ROM before left there, is never
 * read as the ROM's. */
UTEST_F(mister, a_rom_of_odd_size_loads)
{
    std::vector<uint8_t> rom = read_rom(ARGV_ROM);
    ASSERT_EQ(rom.size() & 1, (size_t)1);
    ASSERT_TRUE(booted(utest_result));
    tb.ss.write(ROM_AT + (uint32_t)rom.size(),
                std::vector<uint8_t>(16, 0xA5));
    size_t from = tb.said.size();
    Load l = load_rom(rom);
    ASSERT_TRUE(l.held && l.ended);
    ASSERT_EQ(rom_size(), (uint32_t)rom.size());
    ASSERT_TRUE(said_by(ARGV_SAYS, from));
    ASSERT_EQ(tb.said.find("?", from), std::string::npos);
}

/* A Load ROM while a program runs stops it at the download's start, as
 * the Pocket's hot reload does, and the new ROM runs in its place. */
UTEST_F(mister, a_second_rom_replaces_the_first)
{
    std::vector<uint8_t> first = read_rom(ROMS_DIR "/mode3_8bpp.rp6502");
    std::vector<uint8_t> second = read_rom(ARGV_ROM);
    ASSERT_FALSE(first.empty());
    ASSERT_TRUE(booted(utest_result));
    Load l = load_rom(first);
    ASSERT_TRUE(l.held && l.ended);
    ASSERT_TRUE(ddr_holds(first, ROM_AT));
    cycles(4 * 840000);
    ASSERT_FALSE(sixty_five_held());
    std::vector<uint32_t> fb;
    size_t n = capture_frame(fb);
    uint32_t crc = host_crc32(0, fb.data(), n * sizeof(uint32_t));
    ASSERT_NE(crc, TERMINAL_CRC);

    size_t from = tb.said.size();
    l = load_rom(second);
    ASSERT_TRUE(l.held && l.ended);
    ASSERT_TRUE(ddr_holds(second, ROM_AT));
    ASSERT_TRUE(said_by(ARGV_SAYS, from));
    check_crc(utest_result, "hot", settle(), ARGV_TERMINAL_CRC,
              ARGV_TERMINAL_BLINK_CRC);
}

/* The staging store's look-ahead, a line of the cache's length, and the
 * line of the DDR3 at addr, by which it is held. */
#define LINE_BYTES \
    ((uint32_t)sizeof(Vtb_mister___024root::tb_mister__DOT__core__DOT__mem__DOT__la_data))
#define LINE_OF(addr) (((addr) - MISTER_MEM_BASE) / LINE_BYTES)

/* The look-ahead made to hold the line of the DDR3 at addr, with bytes,
 * as a read of that line by the firmware leaves it. */
static void look_ahead(uint32_t addr, const std::vector<uint8_t> &bytes)
{
    auto *r = dut->rootp;
    r->tb_mister__DOT__core__DOT__mem__DOT__la_addr = LINE_OF(addr);
    for (uint32_t i = 0; i < LINE_BYTES / 4; i++)
    {
        uint32_t w;
        memcpy(&w, &bytes[i * 4], 4);
        r->tb_mister__DOT__core__DOT__mem__DOT__la_data[i] = w;
    }
    r->tb_mister__DOT__core__DOT__mem__DOT__la_valid = 1;
}

/* Main writes the ROM slot only between a Load ROM's two edges, and each
 * drops the staging store's look-ahead, so the firmware reads the new ROM
 * and not a line of the slot it read before. The look-ahead is made to
 * hold the slot's first line as it was before Main's copy, unlike the
 * ROM's. First it is made so before the download, and is gone by the
 * download's last clock, which only its start can have done. Then it is
 * made so after Main's copy, is still there on the download's last clock,
 * and the firmware reads the new ROM all the same, which only its end can
 * have made so. */
UTEST_F(mister, a_load_rom_drops_the_look_ahead_on_the_slot)
{
    std::vector<uint8_t> rom = read_rom(ARGV_ROM);
    ASSERT_FALSE(rom.empty());
    ASSERT_TRUE(booted(utest_result));
    std::vector<uint8_t> old(LINE_BYTES, 0xA5);
    for (int edge = 0; edge < 2; edge++)
    {
        tb.ss.write(ROM_AT, old);
        size_t from = tb.said.size();
        sd_pause();
        if (edge == 0)
            look_ahead(ROM_AT, old);
        arm_send(rom, LOAD_ROM, RP6_EXT, ROM_AT, "rom.rp6502");
        /* set says the look-ahead was made to hold the old line, and
         * kept that it still did on the download's last clock. */
        bool set = edge == 0, kept = false;
        long copied = 0;
        while (!arm_idle())
        {
            cycle();
            auto *r = dut->rootp;
            bool dl = r->tb_mister__DOT__download;
            copied += dl && tb.ss.byte(ROM_AT) == rom[0];
            if (!set && copied == 16)
            {
                look_ahead(ROM_AT, old);
                set = true;
            }
            if (dl)
                kept = r->tb_mister__DOT__core__DOT__mem__DOT__la_valid &&
                       r->tb_mister__DOT__core__DOT__mem__DOT__la_addr ==
                           LINE_OF(ROM_AT);
        }
        ASSERT_TRUE(set);
        ASSERT_EQ(kept, edge == 1);
        arm_run(1);
        tb.sd_on = true;
        ASSERT_TRUE(ddr_holds(rom, ROM_AT));
        ASSERT_TRUE(said_by(ARGV_SAYS, from));
    }
}

/* A file too large for the slot runs past the DDR3's end, so Main sends
 * it through hps_io instead. hps_io addresses the words from the size Main
 * sent it, kept in 27 bits, so wrapped: here the file is the slot's size
 * and ROM_MAX - 2 more, so its first word comes at ROM_MAX - 2, and its
 * first three words stand for the whole of it. A word through hps_io
 * refuses the ROM, the console says why, and nothing runs. The next ROM
 * loads and runs as ever, here at index 0x41, as Main sends a file whose
 * extension is second in the F entry's list. */
UTEST_F(mister, a_rom_too_large_is_refused)
{
    ASSERT_TRUE(booted(utest_result));
    size_t from = tb.said.size();
    std::vector<uint8_t> big = {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC};
    Load l = load_rom(big, LOAD_ROM, "rom.rp6502", ROM_AT,
                      ROM_MAX + ROM_MAX - 2);
    ASSERT_TRUE(l.held && l.ended);
    ASSERT_EQ(l.words, 3L);
    ASSERT_EQ(l.waited, 0L);
    ASSERT_EQ(rom_size(), 0xFFFFFFFFu);
    ASSERT_TRUE(said_by("?ROM too large", from));
    check_crc(utest_result, "big", settle(), BIG_TERMINAL_CRC,
              BIG_TERMINAL_CRC);
    ASSERT_TRUE(sixty_five_held());

    std::vector<uint8_t> rom = read_rom(ARGV_ROM);
    from = tb.said.size();
    ASSERT_TRUE(load_rom(rom, LOAD_ROM | 0x40u).ended);
    ASSERT_EQ(rom_size(), (uint32_t)rom.size());
    ASSERT_TRUE(said_by(ARGV_SAYS, from));
}

/* The words of a file too large for the slot land nowhere: none is held
 * for the DDR3, which is the only way a word of hps_io's reaches it, so
 * the ROM before is in the slot as it was, and the savestate slots are as
 * Main filled them. */
UTEST_F(mister, a_rom_too_large_writes_nothing_in_ddr3)
{
    std::vector<uint8_t> rom = read_rom(ARGV_ROM);
    ASSERT_TRUE(booted(utest_result));
    ASSERT_TRUE(load_rom(rom).ended);
    std::vector<uint8_t> slots = tb.ss.read(MISTER_SS_BASE, 4 * MISTER_SS_SLOT);
    std::vector<uint8_t> big(4096);
    for (size_t i = 0; i < big.size(); i++)
        big[i] = (uint8_t)(0x80 | i);
    Load l = load_rom(big, LOAD_ROM, "rom.rp6502", ROM_AT,
                      ROM_MAX + 0x100000u);
    ASSERT_EQ(l.words, 2048L);
    ASSERT_EQ(l.waited, 0L);
    ASSERT_EQ(rom_size(), 0xFFFFFFFFu);
    ASSERT_TRUE(ddr_holds(rom, ROM_AT));
    ASSERT_TRUE(tb.ss.read(MISTER_SS_BASE, 4 * MISTER_SS_SLOT) == slots);
    ASSERT_EQ(tb.slot_writes, 0L);
}

/* An empty file gives hps_io a size of 0, which goes to the loader as an
 * empty ROM, and the loader refuses it as it refuses an empty .rp6502 on
 * every machine. It is a ROM all the same, so the OSD's savestates are no
 * longer greyed. */
UTEST_F(mister, an_empty_rom_is_refused)
{
    ASSERT_TRUE(booted(utest_result));
    ASSERT_FALSE(dut->tb_mister_menumask & 1);
    size_t from = tb.said.size();
    Load l = load_rom({});
    ASSERT_TRUE(l.held && l.ended);
    ASSERT_EQ(l.words, 0L);
    ASSERT_EQ(rom_size(), 0u);
    ASSERT_TRUE(dut->tb_mister_menumask & 1);
    ASSERT_TRUE(said_by("?ROM data invalid", from));
    ASSERT_TRUE(sixty_five_held());
}

/* A file of exactly the slot's 128 MB gives a size that wraps to 0, so it
 * is taken for an empty file and refused as one. */
UTEST_F(mister, a_rom_of_exactly_128_mb_is_refused)
{
    std::vector<uint8_t> rom = read_rom(ARGV_ROM);
    ASSERT_TRUE(booted(utest_result));
    size_t from = tb.said.size();
    Load l = load_rom(rom, LOAD_ROM, "rom.rp6502", ROM_AT, ROM_MAX);
    ASSERT_TRUE(l.held && l.ended);
    ASSERT_EQ(l.words, 0L);
    ASSERT_TRUE(ddr_holds(rom, ROM_AT));
    ASSERT_EQ(rom_size(), 0u);
    ASSERT_TRUE(said_by("?ROM data invalid", from));
    ASSERT_TRUE(sixty_five_held());
}

/* sys_top's RESET, as Main's app_restart pulses it with the core loaded,
 * on each clock of a read's way through the DDR3's port, with the
 * terminator seeing it a clock before the core, with it and a clock
 * after: RESET alone resets the machine, the terminator holds the port,
 * nothing is asked of it meanwhile but what it may swallow, the read is
 * answered or asked for again, and the port goes on, so the boot.rom Main
 * sends next lands and boots, and runs the ROM again. The reads are
 * sleepasset's, which reads its asset through ROM: over and over, each
 * pass from the slot in the DDR3; the firmware's idle loop fits the cache
 * and asks for none. RESET is held 256 clocks, far longer than a read,
 * as mister_ddr.sv rests on. */
UTEST_F(mister, a_request_during_sys_reset_does_not_hang_the_port)
{
    std::vector<uint8_t> fw = boot_rom();
    ASSERT_TRUE(booted(utest_result));
    std::vector<uint8_t> rom = read_rom(SLEEPASSET_ROM);
    ASSERT_GT(rom.size(), 0u);
    size_t from = tb.said.size();
    ASSERT_TRUE(load_rom(rom).ended);
    ASSERT_TRUE(said_by("reading ROM:", from));
    for (long lag = 0; lag < 12; lag++)
    {
        long guard = 0;
        while (!dut->tb_mister_ddr_rd && guard++ < 10000000L)
            cycle();
        ASSERT_TRUE(dut->tb_mister_ddr_rd);
        tb.ss.reset_skew = (int)(lag % 3) - 1;
        cycles(lag);
        tb.sys_reset = true;
        cycles(256);
        tb.sys_reset = false;
        guard = 0;
        while (!dut->rootp->tb_mister__DOT__core__DOT__ddr_idle
               && guard++ < 10000)
            cycle();
        ASSERT_LT(guard, 10000L);
        cycles(2 * 840000L);
    }
    from = tb.said.size();
    core_start(utest_result, fw);
    ASSERT_TRUE(said_by("reading ROM:", from));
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
UTEST_F(mister, hps_io_input_reaches_xram)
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

    /* Player 1 holds down with A and its left stick up and right; player
     * 2 holds B. Player 3 has sent nothing, so is no controller. */
    dut->joystick[0] = (1u << 2) | (1u << 4);
    dut->joystick_l_analog = 0x817Fu;
    dut->joystick[1] = 1u << 5;
    ASSERT_TRUE(until([] {
        return xram_at(AT_PADS + 2) == 0x01 && xram_at(AT_PADS + 12) == 0x02;
    }));
    ASSERT_EQ(xram_at(AT_PADS), 0x80u | 0x02u); /* of no type, down */
    ASSERT_EQ((int8_t)xram_at(AT_PADS + 4), 127);
    ASSERT_EQ((int8_t)xram_at(AT_PADS + 5), -127);
    ASSERT_EQ(xram_at(AT_PADS + 10), 0x80u);
    ASSERT_EQ(xram_at(AT_PADS + 12), 0x02);
    for (int i = 0; i < 10; i++)
        ASSERT_EQ(xram_at((uint16_t)(AT_PADS + 20 + i)), 0);

    dut->joystick[0] = 0;
    dut->joystick[1] = 0;
    dut->joystick_l_analog = 0;
    ASSERT_TRUE(until([] {
        return xram_at(AT_PADS + 2) == 0 && xram_at(AT_PADS + 12) == 0;
    }));
    ASSERT_EQ(xram_at(AT_PADS), 0x80u);
    ASSERT_EQ(xram_at(AT_PADS + 10), 0x80u);
}

/* Main's UIO_ATRIG for a player: {RT, LT}, as its analog triggers stand,
 * sent between two of its polls of the SD slot. */
static bool arm_atrig(uint8_t player, uint8_t lt, uint8_t rt)
{
    sd_pause();
    tb.ops.assign({OP_IO, UIO_ATRIG, player, (uint32_t)(rt << 8 | lt),
                   OP_DIS});
    return arm_run(100000);
}

/* The analog triggers Main sends with UIO_ATRIG reach the gamepads' block:
 * through hps_io's joystick_lt_analog and _rt_analog, mister_core's
 * JOY_TRIG and sw/hps.c, LT at +8 and RT at +9 of each player's ten
 * bytes. A trigger alone makes a player a controller, and a player Main
 * never named stays none. Released, the triggers read 0 and the player
 * stays a controller. */
UTEST_F(mister, analog_triggers_reach_the_gamepad)
{
    ASSERT_TRUE(booted(utest_result));
    ASSERT_TRUE(load_rom(input_mapper()).ended);
    ASSERT_TRUE(until([] { return xram_at(AT_KEYS) & 1; }, 20 * 840000L));
    ASSERT_EQ(xram_at(AT_PADS + 10), 0x00u);

    ASSERT_TRUE(arm_atrig(0, 0xC0, 0x40));
    ASSERT_TRUE(arm_atrig(1, 0x01, 0xFF));
    ASSERT_TRUE(until([] {
        return xram_at(AT_PADS + 8) == 0xC0 && xram_at(AT_PADS + 19) == 0xFF;
    }));
    ASSERT_EQ(xram_at(AT_PADS), 0x80u);
    ASSERT_EQ(xram_at(AT_PADS + 9), 0x40);
    ASSERT_EQ(xram_at(AT_PADS + 10), 0x80u);
    ASSERT_EQ(xram_at(AT_PADS + 18), 0x01);
    for (int i = 20; i < 40; i++)
        ASSERT_EQ(xram_at((uint16_t)(AT_PADS + i)), 0);

    ASSERT_TRUE(arm_atrig(0, 0, 0));
    ASSERT_TRUE(arm_atrig(1, 0, 0));
    ASSERT_TRUE(until([] {
        return xram_at(AT_PADS + 8) == 0 && xram_at(AT_PADS + 19) == 0;
    }));
    ASSERT_EQ(xram_at(AT_PADS + 9), 0);
    ASSERT_EQ(xram_at(AT_PADS + 18), 0);
    ASSERT_EQ(xram_at(AT_PADS), 0x80u);
    ASSERT_EQ(xram_at(AT_PADS + 10), 0x80u);
}

/* The OSD's Settings, status bits 15:5 as RP6502.sv's CONF_STR has them,
 * each 0 by default: the Keyboard's place in its list, US first, then the
 * time zone, a Region of core/def/tz.def, Etc/UTC first and then each
 * name before a slash in the order it first comes, and a City, the
 * zone's place among its region's. A change takes effect at once, with
 * no reset, as the Pocket's interact menu's does. */
#define OSD_SETTINGS (0x7FFu << 5)
#define OSD_KB(n) ((uint32_t)(n) << 5)
#define OSD_KB_DE OSD_KB(2)
#define OSD_REGION(n) ((uint32_t)(n) << 8)
#define OSD_CITY(n) ((uint32_t)(n) << 11)
#define OSD_REGIONS 7

/* The Region and City the OSD lists a zone by. */
static uint32_t osd_tz(const char *name)
{
    static const char *const zones[] = {
#define X(zone, tz) zone,
#include "core/def/tz.def"
#undef X
    };
    std::vector<std::string> regions = {zones[0]};
    uint32_t city = 0;
    for (size_t i = 1; i < sizeof zones / sizeof zones[0]; i++)
    {
        std::string z = zones[i];
        std::string region = z.substr(0, z.find('/'));
        if (region != regions.back())
        {
            regions.push_back(region);
            city = 0;
        }
        if (z == name)
            return OSD_REGION(regions.size() - 1) | OSD_CITY(city);
        city++;
    }
    return ~0u;
}

/* The OSD's settings changed to bits, and a frame for the firmware to
 * follow them. */
static void osd_settings(uint32_t bits)
{
    dut->status = (dut->status & ~OSD_SETTINGS) | bits;
    cycles(840000);
}

/* A program that echoes what the console has typed back to it. */
static std::vector<uint8_t> echoer()
{
    tb_asm p;
    uint16_t top = p.here();
    p.bit(TB_RIA_READY);
    p.raw({0x50, 0xFB}); /* bvc -5, until a byte is ready */
    p.lda_abs(TB_RIA_RX);
    p.put_a();
    p.jmp(top);
    return tb_rom_image(TB_ORG, p.b);
}

/* What the key in US's Y place, PS/2 0x35, types as the program sees it. */
static bool y_place_types(char want)
{
    size_t from = tb.said.size();
    ps2_key(0x35, true);
    ps2_key(0x35, false);
    return said_by(std::string(1, want), from, 10);
}

UTEST_F(mister, the_osd_keyboard_setting_picks_the_layout)
{
    ASSERT_TRUE(booted(utest_result));
    ASSERT_TRUE(load_rom(echoer()).ended);
    cycles(20 * 840000L);
    ASSERT_TRUE(y_place_types('y'));
    osd_settings(OSD_KB_DE);
    ASSERT_TRUE(y_place_types('z'));
    osd_settings(0);
    ASSERT_TRUE(y_place_types('y'));
}

#define AT_TIME 0xFE80u

/* A program that writes the low word of the API's time, UTC seconds since
 * 1970, to XRAM at AT_TIME, again and again. */
static std::vector<uint8_t> time_teller()
{
    tb_asm p;
    p.store(TB_RW0_DATA + 1, 1); /* STEP0 */
    uint16_t top = p.here();
    p.store(TB_RW0_ADDR, (uint8_t)AT_TIME);
    p.store(TB_RW0_ADDR + 1, (uint8_t)(AT_TIME >> 8));
    p.call(0x3F);
    for (int i = 0; i < 8; i++)
    {
        p.lda_abs(TB_XSTACK);
        if (i < 4)
            p.sta(TB_RW0_DATA);
    }
    p.jmp(top);
    return tb_rom_image(TB_ORG, p.b);
}

static uint32_t xram_time()
{
    return (uint32_t)xram_at(AT_TIME) | (uint32_t)xram_at(AT_TIME + 1) << 8
           | (uint32_t)xram_at(AT_TIME + 2) << 16
           | (uint32_t)xram_at(AT_TIME + 3) << 24;
}

/* Runs until the program's time is within a few seconds past want. */
static bool time_near(uint32_t want)
{
    return until([want] { return xram_time() - want <= 5u; }, 20 * 840000L);
}

/* 2026-07-04 12:34:56, a Saturday in summer time, by the RTC, and the
 * TIMESTAMP a stock Main on a MiSTer in Los Angeles sends with it: its
 * local standard time, an hour behind. */
#define SUMMER_LOCAL 1783168496u
static const MainClock SUMMER_CLOCK = {0x04123456u, 0x40062607u,
                                       SUMMER_LOCAL - 3600u};

/* Main sends the MiSTer's local time, and the OSD's Time zone takes it to
 * UTC by that zone's rules, its summer time with them, at once. */
UTEST_F(mister, the_osd_time_zone_sets_the_clock)
{
    uint32_t la = osd_tz("America/Los_Angeles");
    ASSERT_EQ(la, OSD_REGION(2) | OSD_CITY(9));
    ASSERT_EQ(osd_tz("Asia/Bangkok"), OSD_REGION(3));
    ASSERT_TRUE(booted(utest_result));
    ASSERT_TRUE(load_rom(time_teller()).ended);
    ASSERT_TRUE(until([] { return xram_time() - RTC_LOCAL <= 600u; },
                      20 * 840000L));
    uint32_t t0 = xram_time();
    osd_settings(la);
    ASSERT_TRUE(time_near(t0 + 8u * 3600u));
    osd_settings(osd_tz("Asia/Kathmandu"));
    ASSERT_TRUE(time_near(t0 - (5u * 3600u + 45u * 60u)));
    /* A City past its region's list, which Main shows as the region's
     * first, is that first, Asia/Bangkok; a Region past the list is
     * Etc/UTC, as is Etc/UTC's whatever the City. */
    osd_settings(OSD_REGION(3) | OSD_CITY(31));
    ASSERT_TRUE(time_near(t0 - 7u * 3600u));
    osd_settings(OSD_REGION(OSD_REGIONS) | OSD_CITY(9));
    ASSERT_TRUE(time_near(t0));
    osd_settings(la);
    ASSERT_TRUE(time_near(t0 + 8u * 3600u));
    osd_settings(OSD_CITY(9));
    ASSERT_TRUE(time_near(t0));

    ASSERT_TRUE(booted(utest_result, SUMMER_CLOCK));
    ASSERT_TRUE(load_rom(time_teller()).ended);
    ASSERT_TRUE(until([] { return xram_time() - SUMMER_LOCAL <= 600u; },
                      20 * 840000L));
    t0 = xram_time();
    osd_settings(la);
    ASSERT_TRUE(time_near(t0 + 7u * 3600u));
    osd_settings(0);
    ASSERT_TRUE(time_near(t0));
}

/* The OSD shows the one City of the Region picked: the firmware sets
 * status_menumask bit n for region n, which Main reads again while the
 * OSD is open, and none for Etc/UTC or a Region past the list. Bit 0 is
 * the savestates', which the firmware leaves be. */
UTEST_F(mister, the_osd_shows_the_cities_of_the_region)
{
    ASSERT_TRUE(booted(utest_result));
    ASSERT_TRUE(until([] { return (dut->tb_mister_menumask & ~1u) == 0; }));
    for (uint32_t region = 1; region <= OSD_REGIONS; region++)
    {
        uint32_t want = region < OSD_REGIONS ? 1u << region : 0;
        osd_settings(OSD_REGION(region) | OSD_CITY(region));
        ASSERT_TRUE(until([want] {
            return (dut->tb_mister_menumask & ~1u) == want;
        }));
    }
    osd_settings(OSD_REGION(2));
    ASSERT_TRUE(until([] { return (dut->tb_mister_menumask & ~1u) == 4u; }));
    ASSERT_FALSE(dut->tb_mister_menumask & 1);
    ASSERT_TRUE(load_rom(time_teller()).ended);
    ASSERT_TRUE(until([] { return dut->tb_mister_menumask == 5u; }));
    osd_settings(0);
    ASSERT_TRUE(until([] { return dut->tb_mister_menumask == 1u; }));
}

/* A Main that sends UTC on the TIMESTAMP, which is then neither the RTC's
 * local time nor an hour behind it: the clock is the TIMESTAMP, whatever
 * the OSD's zone, which only names the local time. */
#define SUMMER_UTC (SUMMER_LOCAL + 7u * 3600u)
static const MainClock UTC_CLOCK = {0x04123456u, 0x40062607u, SUMMER_UTC};

UTEST_F(mister, a_utc_timestamp_is_used_over_the_rtc)
{
    ASSERT_TRUE(booted(utest_result, UTC_CLOCK));
    ASSERT_TRUE(load_rom(time_teller()).ended);
    ASSERT_TRUE(until([] { return xram_time() - SUMMER_UTC <= 600u; },
                      20 * 840000L));
    uint32_t t0 = xram_time();
    osd_settings(osd_tz("America/Los_Angeles"));
    cycles(4 * 840000L);
    ASSERT_TRUE(time_near(t0));
    osd_settings(osd_tz("Asia/Tokyo"));
    cycles(4 * 840000L);
    ASSERT_TRUE(time_near(t0));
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
UTEST_F(mister, the_first_write_makes_the_save)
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
UTEST_F(mister, a_save_of_any_block_count_grows_from_its_end)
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
UTEST_F(mister, a_64_mib_save_is_written_without_growing)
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
UTEST_F(mister, a_growth_the_card_dropped_is_caught_by_its_marker)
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
UTEST_F(mister, a_lone_marker_block_the_card_cut_is_caught)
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
UTEST_F(mister, a_read_only_save_refuses_the_rom)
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
UTEST_F(mister, an_invalid_save_refuses_the_rom)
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
 * which tests/filetest/run.py judges by the table of the machine
 * mister-rtl. It removes what it made at its end, and the .sav keeps to
 * the rules. */
UTEST_F(mister, the_whole_drive_conforms)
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
    static const char *const judge[] = {
        FILETEST_JUDGE, "--machine", "mister-rtl",
        TEST_SCRATCH "/filetest.log", NULL};
    ASSERT_EQ(tb_spawn(judge), 0);
}

/* The savestates in the OSD's four slots, in the DDR3 Main mirrors to the
 * ROM's savestate files, as tb_mainss.h has Main serve them. CONF_STR's
 * Savestate Slot is status bits 2:1, and its Save state and Load state
 * are R entries, status bits 3 and 4, which Main raises and drops again at
 * its next command, a few microseconds on. */
#define OSD_SLOT(n) ((uint32_t)(n) << 1)
#define OSD_SAVE (1u << 3)
#define OSD_LOAD (1u << 4)
#define OSD_PULSE 200

/* sw/bridge.h's popups. */
#define INFO_SAVE_REFUSED 1u
#define INFO_SLOT_EMPTY 2u
#define INFO_LOAD_REFUSED 3u

#define SLEEPFILE "sleepfile.rp6502"
#define SLEEPHELD "sleepheld.rp6502"

/* A pick of entry in the OSD with the Savestate Slot at slot, 0 to 3. */
static void osd_pick(uint32_t entry, uint32_t slot)
{
    dut->status = (dut->status & ~(OSD_SLOT(3) | OSD_SAVE | OSD_LOAD))
                  | OSD_SLOT(slot);
    cycles(OSD_PULSE);
    dut->status |= entry;
    cycles(OSD_PULSE);
    dut->status &= ~entry;
}

/* The OSD's Savestate Slot set to slot, 0 to 3, with nothing picked. */
static void osd_slot(uint32_t slot)
{
    dut->status = (dut->status & ~OSD_SLOT(3)) | OSD_SLOT(slot);
    cycles(OSD_PULSE);
}

/* The savestate hotkeys in set 2: F1 to F4, and the Win and Alt keys
 * they are held with. */
static const uint16_t F_KEYS[4] = {0x05, 0x06, 0x04, 0x0C};
#define PS2_LEFT_WIN (0x100 | 0x1F)
#define PS2_RIGHT_WIN (0x100 | 0x27)
#define PS2_LEFT_ALT 0x11

/* F1 to F4, for slot 0 to 3, pressed and let go with held held. */
static void hotkey(uint32_t slot, std::initializer_list<uint16_t> held)
{
    for (uint16_t k : held)
        ps2_key(k, true);
    ps2_key(F_KEYS[slot], true);
    ps2_key(F_KEYS[slot], false);
    for (uint16_t k : held)
        ps2_key(k, false);
}

/* sleepfile.rp6502 (tests/host/pocket) writes probe.dat on SAVE:, then
 * reads it 16 bytes a call, over and over, and prints a count after each,
 * four hex digits and a space. These are the counts the UART said from
 * from on. */
static std::vector<long> counts_from(size_t from)
{
    std::vector<long> out;
    const std::string &s = tb.said;
    for (size_t i = from; i + 5 <= s.size(); i++)
    {
        bool lead = i == from || s[i - 1] == ' ' || s[i - 1] == '\n';
        if (!lead || s[i + 4] != ' ')
            continue;
        bool hex = true;
        for (size_t k = 0; k < 4; k++)
            hex &= isdigit((unsigned char)s[i + k]) || (s[i + k] >= 'A' && s[i + k] <= 'F');
        if (!hex)
            continue;
        out.push_back(strtol(s.substr(i, 4).c_str(), nullptr, 16));
        i += 4;
    }
    return out;
}

static long last_count(size_t from)
{
    std::vector<long> c = counts_from(from);
    return c.empty() ? -1 : c.back();
}

/* Runs until sleepfile's last count from from on is at least n. */
static bool count_to(size_t from, long n, int frames = 60)
{
    return until([&] { return last_count(from) >= n; }, frames * 840000L);
}

/* Runs until Main has written another savestate file. */
static bool main_wrote(long before)
{
    return until([&] { return tb.ss.written > before; }, 60 * 840000L);
}

/* sleepfile, or another of its ROMs at path, loaded from the OSD as name
 * into the booted machine, counting. Gives where its counts start. */
static bool sleepfile_runs(size_t *counting, const char *path = SLEEPFILE_ROM,
                           const char *name = SLEEPFILE)
{
    std::vector<uint8_t> rom = read_rom(path);
    if (rom.empty())
        return false;
    size_t from = tb.said.size();
    if (!load_rom(rom, LOAD_ROM, name).ended || !said_by("counting", from))
        return false;
    *counting = tb.said.find("counting", from);
    return count_to(*counting, 20);
}

/* A save of slot, picked from the OSD, or keyed with Win+Alt and its F
 * key while the OSD's Savestate Slot names another, which Main writes to
 * its file: the blob in the slot past its 8-byte header, word 1 its
 * 32-bit words, and word 0 one past what it held. saved is the count
 * sleepfile last printed before it. */
static void save_slot(int *utest_result, size_t counting, uint32_t slot,
                      long *saved, bool keyed = false)
{
    *saved = last_count(counting);
    long written = tb.ss.written;
    uint32_t count = tb.ss.word0(slot);
    if (keyed)
    {
        osd_slot((slot + 1) & 3);
        hotkey(slot, {PS2_LEFT_WIN, PS2_LEFT_ALT});
    }
    else
        osd_pick(OSD_SAVE, slot);
    ASSERT_TRUE(main_wrote(written));
    const std::vector<uint8_t> *f =
        tb.ss.file(tb_mainss::name_of(SLEEPFILE, slot));
    ASSERT_TRUE(f != nullptr);
    uint32_t words = tb.ss.word1(slot);
    ASSERT_EQ(tb.ss.word0(slot), count == UINT32_MAX - 1 ? 0u : count + 1);
    ASSERT_GT(words, 0u);
    ASSERT_EQ(f->size(), ((size_t)words + 2) * 4);
    ASSERT_TRUE(*f == tb.ss.bytes(slot, 0, f->size()));
    ASSERT_EQ(memcmp(f->data() + 8, "RP65", 4), 0);
    ASSERT_EQ(tb.ss.outside, 0L);
}

/* After a load picked at at, sleepfile counts on from the count saved
 * was printed at, give or take what the console held, and not from where
 * it had got to, before, and reads its file, reopened on SAVE:, with no
 * failure. The program runs on while the slot is read and checked, so it
 * may print a count or two of its own first. */
static void resumes(int *utest_result, size_t at, long saved, long before)
{
    ASSERT_TRUE(until([&] { return counts_from(at).size() >= 24; },
                      60 * 840000L));
    std::vector<long> c = counts_from(at);
    size_t k = 0;
    while (k < c.size() && (c[k] < saved - 4 || c[k] > saved + 16))
        k++;
    ASSERT_LE(k, (size_t)3);
    if (before >= 0)
        ASSERT_GT(before, saved + 16);
    for (size_t i = k + 2; i < c.size(); i++)
        ASSERT_EQ(c[i], c[i - 1] + 1);
    ASSERT_EQ(tb.said.find("FAILED", at), std::string::npos);
    ASSERT_EQ(tb.said.find("CROOKED", at), std::string::npos);
    ASSERT_EQ(tb.said.find("?Savestate", at), std::string::npos);
    ASSERT_FALSE(sixty_five_held());
}

/* A save of the running program goes to its slot, which Main writes to
 * sleepfile_1.ss, and a load of the slot takes the program back to it, the
 * file it reads reopened on SAVE: where it was. A Load ROM of the same ROM
 * starts it over and has Main fill the slot from the file, and a load of
 * it takes the program back there again. The OSD greys both until a Load
 * ROM has come. */
UTEST_F(mister, a_save_then_load_round_trips_a_running_program)
{
    ASSERT_TRUE(booted(utest_result));
    tb.ss.poll_each_write = true;
    ASSERT_FALSE(dut->tb_mister_menumask & 1);
    size_t counting;
    ASSERT_TRUE(sleepfile_runs(&counting));
    ASSERT_TRUE(dut->tb_mister_menumask & 1);
    long saved;
    save_slot(utest_result, counting, 0, &saved);
    if (*utest_result)
        return;
    ASSERT_GE(saved, 20L);
    uint32_t words = tb.ss.word1(0);
    for (uint32_t n = 1; n < 4; n++)
    {
        ASSERT_EQ(tb.ss.word1(n), 0u);
        ASSERT_TRUE(tb.ss.file(tb_mainss::name_of(SLEEPFILE, n)) == nullptr);
    }
    ASSERT_EQ(tb.infos, 0L);

    ASSERT_TRUE(count_to(counting, saved + 60));
    long before = last_count(counting);
    size_t at = tb.said.size();
    osd_pick(OSD_LOAD, 0);
    resumes(utest_result, at, saved, before);
    if (*utest_result)
        return;
    ASSERT_EQ(tb.infos, 0L);

    std::vector<uint8_t> rom = read_rom(SLEEPFILE_ROM);
    size_t from = tb.said.size();
    ASSERT_TRUE(load_rom(rom, LOAD_ROM, SLEEPFILE).ended);
    ASSERT_EQ(tb.ss.word0(0), 0xFFFFFFFFu);
    ASSERT_EQ(tb.ss.word1(0), words);
    ASSERT_TRUE(said_by("counting", from));
    counting = tb.said.find("counting", from);
    ASSERT_TRUE(count_to(counting, 4));
    ASSERT_LT(last_count(counting), saved);
    at = tb.said.size();
    osd_pick(OSD_LOAD, 0);
    resumes(utest_result, at, saved, -1);
    ASSERT_EQ(tb.infos, 0L);
    ASSERT_EQ(tb.ss.outside, 0L);
    sav_check(utest_result);
}

/* The round trip, with the DDR3's latency random from the bench's p99 to
 * its worst and its port holding commands and burst words at random. */
UTEST_F(mister, a_save_then_load_round_trips_with_random_ddr3_latency)
{
    ASSERT_TRUE(booted(utest_result));
    tb.ss.jitter = true;
    tb.ss.poll_each_write = true;
    size_t counting;
    ASSERT_TRUE(sleepfile_runs(&counting));
    long saved;
    save_slot(utest_result, counting, 0, &saved);
    if (*utest_result)
        return;
    ASSERT_GE(saved, 20L);
    ASSERT_TRUE(count_to(counting, saved + 60));
    long before = last_count(counting);
    size_t at = tb.said.size();
    osd_pick(OSD_LOAD, 0);
    resumes(utest_result, at, saved, before);
    if (*utest_result)
        return;
    ASSERT_EQ(tb.infos, 0L);
    sav_check(utest_result);
}

/* A slot holding another ROM's state, as when two ROMs' names differ only
 * in their extension, which Main's file names leave off, checks out, so
 * the program stops, and its rows refuse it: the console says why, the
 * popup says so, and the machine stays stopped until the OSD's reset runs
 * the ROM again. */
UTEST_F(mister, a_state_of_another_rom_is_refused)
{
    ASSERT_TRUE(booted(utest_result));
    size_t counting;
    ASSERT_TRUE(sleepfile_runs(&counting));
    long saved;
    save_slot(utest_result, counting, 0, &saved);
    if (*utest_result)
        return;
    ASSERT_GE(saved, 20L);
    const std::vector<uint8_t> state =
        *tb.ss.file(tb_mainss::name_of(SLEEPFILE, 0));
    tb.ss.put("other_1.ss", state);

    std::vector<uint8_t> other = input_mapper();
    ASSERT_NE(other.size(), read_rom(SLEEPFILE_ROM).size());
    ASSERT_TRUE(load_rom(other, LOAD_ROM, "other.rp6502").ended);
    ASSERT_TRUE(tb.ss.bytes(0, 0, state.size()) != state);
    ASSERT_TRUE(tb.ss.bytes(0, 8, state.size() - 8)
                == std::vector<uint8_t>(state.begin() + 8, state.end()));
    ASSERT_TRUE(until([] { return !sixty_five_held(); }, 20 * 840000L));
    cycles(840000);
    ASSERT_FALSE(sixty_five_held());

    size_t at = tb.said.size();
    long infos = tb.infos;
    osd_pick(OSD_LOAD, 0);
    ASSERT_TRUE(said_by("?Savestate refused", at));
    ASSERT_TRUE(said_by("image has changed", at));
    ASSERT_TRUE(until([&] { return tb.infos > infos; }));
    ASSERT_EQ((uint32_t)tb.info, INFO_LOAD_REFUSED);
    cycles(2 * 840000);
    ASSERT_TRUE(sixty_five_held());

    osd_reset(true);
    cycles(100000);
    osd_reset(false);
    ASSERT_TRUE(until([] { return !sixty_five_held(); }, 20 * 840000L));
}

/* Each of the four slots is its own: saves to slots 1 and 3 make their own
 * files and leave 2 and 4 empty; a load of an empty one is refused with a
 * popup and the program runs on; a load of 3 and then of 1 takes the
 * program back to each one's save; and a second save to 1 steps its
 * counter, writes its file again and leaves 3 as it was. */
UTEST_F(mister, the_four_slots_are_independent)
{
    ASSERT_TRUE(booted(utest_result));
    size_t counting;
    ASSERT_TRUE(sleepfile_runs(&counting));
    long first, third, again;
    save_slot(utest_result, counting, 0, &first);
    if (*utest_result)
        return;
    ASSERT_GE(first, 20L);
    ASSERT_TRUE(count_to(counting, first + 60));
    save_slot(utest_result, counting, 2, &third);
    if (*utest_result)
        return;
    ASSERT_GE(third, first + 60);
    for (uint32_t n : {1u, 3u})
    {
        ASSERT_EQ(tb.ss.word1(n), 0u);
        ASSERT_TRUE(tb.ss.file(tb_mainss::name_of(SLEEPFILE, n)) == nullptr);
    }
    ASSERT_EQ(tb.infos, 0L);

    ASSERT_TRUE(count_to(counting, third + 60));
    long before = last_count(counting);
    size_t at = tb.said.size();
    osd_pick(OSD_LOAD, 1);
    ASSERT_TRUE(until([] { return tb.infos > 0; }, 20 * 840000L));
    ASSERT_EQ((uint32_t)tb.info, INFO_SLOT_EMPTY);
    ASSERT_TRUE(count_to(counting, before + 30));
    ASSERT_EQ(tb.said.find("?Savestate", at), std::string::npos);
    ASSERT_FALSE(sixty_five_held());

    before = last_count(counting);
    at = tb.said.size();
    osd_pick(OSD_LOAD, 2);
    resumes(utest_result, at, third, before);
    if (*utest_result)
        return;

    ASSERT_TRUE(count_to(counting, third + 60));
    before = last_count(counting);
    at = tb.said.size();
    osd_pick(OSD_LOAD, 0);
    resumes(utest_result, at, first, before);
    if (*utest_result)
        return;
    ASSERT_EQ(tb.infos, 1L);

    std::vector<uint8_t> slot3 = *tb.ss.file(tb_mainss::name_of(SLEEPFILE, 2));
    ASSERT_TRUE(count_to(counting, first + 60));
    save_slot(utest_result, counting, 0, &again);
    if (*utest_result)
        return;
    ASSERT_GE(again, first + 60);
    ASSERT_EQ(tb.ss.word0(0), 1u);
    ASSERT_EQ(tb.ss.word0(2), 0u);
    ASSERT_TRUE(tb.ss.bytes(2, 0, slot3.size()) == slot3);
    ASSERT_TRUE(*tb.ss.file(tb_mainss::name_of(SLEEPFILE, 2)) == slot3);
}

/* A save picked while the program has a file open for writing, as
 * sleepheld keeps held.dat, is refused before the machine is held: the
 * popup says so, the slot's header is left as it was, so Main writes no
 * file, and the program counts on. */
UTEST_F(mister, a_save_with_a_file_open_for_writing_is_refused)
{
    ASSERT_TRUE(booted(utest_result));
    size_t counting;
    ASSERT_TRUE(sleepfile_runs(&counting, SLEEPHELD_ROM, SLEEPHELD));
    ASSERT_TRUE(dut->tb_mister_menumask & 1);
    uint32_t count = tb.ss.word0(1);
    uint32_t words = tb.ss.word1(1);
    std::vector<uint8_t> slot = tb.ss.bytes(1, 0, tb_mainss::SLOT);
    long written = tb.ss.written;
    long infos = tb.infos;
    long before = last_count(counting);
    size_t at = tb.said.size();
    osd_pick(OSD_SAVE, 1);
    ASSERT_TRUE(until([&] { return tb.infos > infos; }, 20 * 840000L));
    ASSERT_EQ(tb.infos, infos + 1);
    ASSERT_EQ((uint32_t)tb.info, INFO_SAVE_REFUSED);
    /* Long enough for Main to have looked at the slots several times. */
    ASSERT_TRUE(count_to(counting, before + 60));
    ASSERT_EQ(tb.ss.written, written);
    ASSERT_EQ(tb.ss.word0(1), count);
    ASSERT_EQ(tb.ss.word1(1), words);
    ASSERT_TRUE(tb.ss.bytes(1, 0, tb_mainss::SLOT) == slot);
    for (uint32_t n = 0; n < 4; n++)
        ASSERT_TRUE(tb.ss.file(tb_mainss::name_of(SLEEPHELD, n)) == nullptr);
    std::vector<long> c = counts_from(at);
    for (size_t i = 1; i < c.size(); i++)
        ASSERT_EQ(c[i], c[i - 1] + 1);
    ASSERT_EQ(tb.said.find("FAILED", at), std::string::npos);
    ASSERT_EQ(tb.said.find("?Savestate", at), std::string::npos);
    ASSERT_FALSE(sixty_five_held());
    ASSERT_EQ(tb.ss.outside, 0L);
}

/* The savestate hotkeys, sw/hps.c's: Win+F2 loads slot 2 as the OSD's
 * Load state of it does, while the OSD's Savestate Slot names the empty
 * slot 4, which the key leaves alone. Either Win key will do. */
UTEST_F(mister, win_f2_loads_slot_2)
{
    ASSERT_TRUE(booted(utest_result));
    size_t counting;
    ASSERT_TRUE(sleepfile_runs(&counting));
    long saved;
    save_slot(utest_result, counting, 1, &saved);
    if (*utest_result)
        return;
    ASSERT_GE(saved, 20L);
    ASSERT_EQ(tb.ss.word1(3), 0u);

    ASSERT_TRUE(count_to(counting, saved + 60));
    osd_slot(3);
    long before = last_count(counting);
    size_t at = tb.said.size();
    hotkey(1, {PS2_RIGHT_WIN});
    resumes(utest_result, at, saved, before);
    if (*utest_result)
        return;
    ASSERT_EQ(tb.infos, 0L);
    ASSERT_EQ(dut->status & OSD_SLOT(3), OSD_SLOT(3));
}

/* Win+Alt+F3 saves to slot 3 as the OSD's Save state of it does, while the
 * OSD's Savestate Slot names slot 4, and no other slot gets a file; the
 * OSD's load of slot 3 then takes the program back to it. */
UTEST_F(mister, win_alt_f3_saves_to_slot_3)
{
    ASSERT_TRUE(booted(utest_result));
    size_t counting;
    ASSERT_TRUE(sleepfile_runs(&counting));
    long saved;
    save_slot(utest_result, counting, 2, &saved, true);
    if (*utest_result)
        return;
    ASSERT_GE(saved, 20L);
    for (uint32_t n : {0u, 1u, 3u})
    {
        ASSERT_EQ(tb.ss.word1(n), 0u);
        ASSERT_TRUE(tb.ss.file(tb_mainss::name_of(SLEEPFILE, n)) == nullptr);
    }
    ASSERT_EQ(tb.infos, 0L);

    ASSERT_TRUE(count_to(counting, saved + 60));
    long before = last_count(counting);
    size_t at = tb.said.size();
    osd_pick(OSD_LOAD, 2);
    resumes(utest_result, at, saved, before);
    ASSERT_EQ(tb.infos, 0L);
}

/* F1 alone and Alt+F1 reach a program that maps the keyboard into XRAM,
 * as any key does. Win+F1 does not: the F1 is taken for a load of slot 1,
 * empty for this ROM, so the popup says so, and the Win key alone reaches
 * the program. */
UTEST_F(mister, plain_f1_reaches_the_program)
{
    ASSERT_TRUE(booted(utest_result));
    ASSERT_TRUE(load_rom(input_mapper()).ended);
    ASSERT_TRUE(until([] { return xram_at(AT_KEYS) & 1; }, 20 * 840000L));

    ps2_key(F_KEYS[0], true);
    ASSERT_TRUE(until([] { return key_bit(0x3A); }));
    ps2_key(F_KEYS[0], false);
    ASSERT_TRUE(until([] { return xram_at(AT_KEYS) & 1; }));

    ps2_key(PS2_LEFT_ALT, true);
    ps2_key(F_KEYS[0], true);
    ASSERT_TRUE(until([] { return key_bit(0x3A) && key_bit(0xE2); }));
    ps2_key(F_KEYS[0], false);
    ps2_key(PS2_LEFT_ALT, false);
    ASSERT_TRUE(until([] { return xram_at(AT_KEYS) & 1; }));
    ASSERT_EQ(tb.infos, 0L);

    ps2_key(PS2_LEFT_WIN, true);
    ASSERT_TRUE(until([] { return key_bit(0xE3); }));
    ps2_key(F_KEYS[0], true);
    ASSERT_TRUE(until([] { return tb.infos > 0; }, 20 * 840000L));
    ASSERT_EQ((uint32_t)tb.info, INFO_SLOT_EMPTY);
    ASSERT_FALSE(key_bit(0x3A));
    ps2_key(PS2_LEFT_WIN, false);
    ASSERT_TRUE(until([] { return !key_bit(0xE3); }));
    ps2_key(F_KEYS[0], false);
    cycles(840000);
    ASSERT_TRUE(xram_at(AT_KEYS) & 1);
    ASSERT_FALSE(key_bit(0x3A));
    ASSERT_EQ(tb.infos, 1L);
    ASSERT_FALSE(sixty_five_held());
}

/* The debug console (core/com/dcon.h), in sw_bin_mister_dcon: its block
 * in the DDR3 at DCON_BASE, which the firmware reaches through window 6
 * and the test reads and writes as the tool on MiSTer's Linux does, as
 * tool_poll has it. The block is made at the firmware's start, with the
 * rings the build gives it, and it hears what the UART is sent: the
 * title screen, byte for byte, read by a tool that polls from power on.
 * What the tool types the firmware takes. */
UTEST_F(mister, the_debug_console_is_in_the_ddr3)
{
    std::vector<uint8_t> fw;
    tb_stage_load(SW_BIN_DCON, fw);
    power_on(0, SW_BIN_DCON);
    tb.tool_on = true;
    core_start(utest_result, fw);
    check_terminal(utest_result, settle());
    ASSERT_TRUE(dc_found());
    ASSERT_EQ(dc(DC(boot)), 1u);
    ASSERT_EQ(dc(DC(out_off)), DCON_HEADER_SIZE);
    ASSERT_EQ(dc(DC(out_size)), 256u);
    ASSERT_EQ(dc(DC(in_off)), DCON_HEADER_SIZE + 256u);
    ASSERT_EQ(dc(DC(in_size)), 64u);
    ASSERT_EQ(dc(DC(dropped)), 0u);
    ASSERT_TRUE(welcome_said(0));
    ASSERT_TRUE(tb.out == tb.said);
    ASSERT_EQ(tb.ss.outside, 0L);
    ASSERT_GT(tb.ss.dcon_writes, (long)tb.out.size());

    /* As many as the console's ring holds, MANIFOLD_RING_SIZE, with no
     * program to read them, which is more than the input ring holds: the
     * firmware takes them from the block as the console has room. */
    for (int i = 0; i < 32; i++)
        tb.typing.push_back((char)('a' + i % 26));
    ASSERT_TRUE(until([] {
        return tb.typing.empty() && dc(DC(in_rd)) == dc(DC(in_wr));
    }, 10 * 840000L));
}

/* The firmware with the debug console boots to the same terminal, and
 * the snapshot of it starts the cases after. */
static bool booted_dcon(int *utest_result)
{
    if (!booted(utest_result, MAIN_CLOCK, SW_BIN_DCON))
        return false;
    return dc_found();
}

/* sleepfile, counting, with the tool on from here on, or not. */
static bool counting_dcon(int *utest_result, size_t *counting, bool tool)
{
    if (!booted_dcon(utest_result))
        return false;
    tb.tool_on = tool;
    tool_poll();
    tb.out.clear();
    tb.out_from = tb.said.size();
    return sleepfile_runs(counting);
}

/* What the tool took is what the UART said from where it started, byte
 * for byte, and no more than the ring behind it. */
static bool tool_took_all()
{
    cycles(20000);
    if (tb.said.compare(tb.out_from, tb.out.size(), tb.out) != 0)
        return false;
    return tb.said.size() - tb.out_from - tb.out.size() < 256;
}

/* Unpaced, the default, output never waits for the tool: one that reads
 * nothing leaves the ring full, the firmware drops and counts what it has
 * no room for, and the program counts on at the UART's pace. */
UTEST_F(mister, unpaced_the_console_never_waits_for_the_tool)
{
    size_t counting;
    ASSERT_TRUE(counting_dcon(utest_result, &counting, false));
    long from = last_count(counting);
    uint32_t dropped = dc(DC(dropped));
    size_t said = tb.said.size();
    cycles(10 * 840000L);
    /* A sixth of a second of the program's pace, some 4600 bytes a
     * second, far more than the ring holds. */
    ASSERT_GT(tb.said.size() - said, (size_t)700);
    ASSERT_GT(last_count(counting), from + 100);
    ASSERT_GE(dc(DC(dropped)) - dropped, (uint32_t)(tb.said.size() - said - 256));
    ASSERT_EQ((dc(DC(out_wr)) + 1) % 256, dc(DC(out_rd)));
    ASSERT_FALSE(tool_paced());
}

/* Paced, output waits for the tool: one that takes 2 bytes a millisecond,
 * slower than the program prints, some 4.6, holds the console, the UART
 * with it, to its pace, and gets every byte the UART is sent, with none
 * dropped. */
UTEST_F(mister, paced_the_console_keeps_the_tools_pace)
{
    size_t counting;
    ASSERT_TRUE(counting_dcon(utest_result, &counting, true));
    tool_pace(true);
    tb.poll_every = 50400;
    tb.take_max = 2;
    ASSERT_TRUE(until([] { return tb.out.size() >= 512; }, 120 * 840000L));
    size_t said = tb.said.size(), got = tb.out.size();
    uint32_t dropped = dc(DC(dropped));
    cycles(30 * 840000L);
    /* Half a second: 1000 bytes at the tool's pace, give or take a poll,
     * where the program alone prints some 2300. */
    size_t sent = tb.said.size() - said, took = tb.out.size() - got;
    ASSERT_GE(took, (size_t)996);
    ASSERT_LE(took, (size_t)1004);
    ASSERT_LE(sent, took + 64);
    ASSERT_EQ(dc(DC(dropped)), dropped);
    ASSERT_TRUE(tool_paced());
    ASSERT_TRUE(tool_took_all());
    ASSERT_EQ(tb.said.find("FAILED", counting), std::string::npos);
}

/* A paced tool that stops reading holds the console, and once the full
 * ring has gone unread for a second the firmware lets it go: released
 * takes pace, and output goes on unpaced, dropped and counted. The tool
 * asks again, the count one more, and is paced again, taking the output
 * at the pace the program made it unpaced. */
UTEST_F(mister, a_paced_tool_that_stops_is_let_go_after_a_second)
{
    size_t counting;
    ASSERT_TRUE(counting_dcon(utest_result, &counting, true));
    tool_pace(true);
    ASSERT_TRUE(until([] { return tb.out.size() >= 256; }, 60 * 840000L));
    /* The tool's last read is at most a poll before it stops, and the
     * second runs from that read. */
    tb.tool_on = false;
    long stopped = tb.sys;
    ASSERT_TRUE(until([] { return (dc(DC(out_wr)) + 1) % 256 == dc(DC(out_rd)); },
                      60 * 840000L));
    size_t said = tb.said.size();
    uint32_t dropped = dc(DC(dropped));
    /* Most of the second: held, the UART quiet but for what was on its
     * way. */
    cycles(50 * 840000L);
    ASSERT_TRUE(tool_paced());
    ASSERT_LE(tb.said.size() - said, (size_t)8);
    ASSERT_EQ(dc(DC(dropped)), dropped);
    /* Let go at a second, and output goes on, dropped. */
    ASSERT_TRUE(until([] { return !tool_paced(); }, 20 * 840000L));
    long waited = tb.sys - stopped;
    ASSERT_GE(waited, 50400000L - tb.poll_every);
    ASSERT_LE(waited, 50400000L + 2 * 840000L);
    ASSERT_EQ(dc(DC(released)), dc(DC(pace)));
    cycles(10 * 840000L);
    size_t unpaced = tb.said.size() - said;
    ASSERT_GT(unpaced, (size_t)700);
    ASSERT_GT(dc(DC(dropped)), dropped);
    /* Asked again, and reading: paced again, nothing dropped. */
    tool_pace(true);
    tb.tool_on = true;
    ASSERT_TRUE(until([] { return tb.out.size() >= 1024 + 256; }, 60 * 840000L));
    dropped = dc(DC(dropped));
    size_t got = tb.out.size();
    cycles(10 * 840000L);
    ASSERT_GT((tb.out.size() - got) * 8, unpaced * 7);
    ASSERT_TRUE(tool_paced());
    ASSERT_EQ(dc(DC(dropped)), dropped);
}

/* A savestate, saved and loaded while a paced tool reads the console as
 * it prints, shares the DDR3's port with it: the state round trips, as
 * a_save_then_load_round_trips_a_running_program has it, and the tool
 * misses nothing the UART is sent. */
UTEST_F(mister, a_savestate_while_the_console_is_busy)
{
    size_t counting;
    ASSERT_TRUE(counting_dcon(utest_result, &counting, true));
    tool_pace(true);
    tb.poll_every = 20000;
    ASSERT_TRUE(until([] { return tb.out.size() >= 256; }, 60 * 840000L));
    uint32_t dropped = dc(DC(dropped));
    long dcon_writes = tb.ss.dcon_writes;
    long saved;
    save_slot(utest_result, counting, 1, &saved);
    if (*utest_result)
        return;
    ASSERT_GT(tb.ss.dcon_writes, dcon_writes);
    ASSERT_TRUE(count_to(counting, saved + 60));
    long before = last_count(counting);
    size_t at = tb.said.size();
    osd_pick(OSD_LOAD, 1);
    resumes(utest_result, at, saved, before);
    if (*utest_result)
        return;
    ASSERT_EQ(tb.infos, 0L);
    ASSERT_TRUE(tool_paced());
    ASSERT_EQ(dc(DC(dropped)), dropped);
    ASSERT_TRUE(tool_took_all());
    ASSERT_EQ(tb.ss.outside, 0L);
}

/* A tool that asks for pacing and then starts the machine again, here
 * with the OSD's reset, and a reload of the core, which sends boot.rom
 * again, captures the start from its first byte: the DDR3 keeps the
 * block, the firmware keeps the pace, and boot goes up. */
UTEST_F(mister, a_paced_start_is_captured_from_its_first_byte)
{
    ASSERT_TRUE(booted_dcon(utest_result));
    tb.tool_on = true;
    tool_poll();
    tool_pace(true);
    uint32_t pace = dc(DC(pace));
    for (int how = 0; how < 2; how++)
    {
        tb.tool_on = false;
        tb.out.clear();
        size_t from = tb.said.size();
        uint32_t boot = dc(DC(boot));
        if (how == 0)
        {
            osd_reset(true);
            cycles(100000);
            osd_reset(false);
        }
        else
            core_start(utest_result, boot_rom());
        /* Paced from the start, before the tool reads. */
        ASSERT_TRUE(until([=] { return dc(DC(boot)) == boot + 1; }, 60 * 840000L));
        cycles(20 * 840000L);
        ASSERT_TRUE(tool_paced());
        ASSERT_EQ(dc(DC(pace)), pace);
        tb.tool_on = true;
        check_terminal(utest_result, settle());
        tool_poll();
        ASSERT_TRUE(welcome_said(from));
        ASSERT_TRUE(tb.out == tb.said.substr(from));
        ASSERT_TRUE(tool_paced());
    }
}

UTEST_STATE();

int main(int argc, const char *const argv[])
{
    if (tb_shard(argc, argv))
        return tb_shard_run(argc, argv);
    Verilated::commandArgs(argc, const_cast<char **>(argv));
    dut = new Vtb_mister;
    int rc = utest_main(argc, argv);
    dut->final();
    delete dut;
    return rc;
}
