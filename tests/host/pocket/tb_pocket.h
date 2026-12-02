/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The Pocket's whole core, tb_pocket.sv, and the Pocket's host around it:
 * its clocks, the bridge as io_bridge_peripheral.v paces it, the data table,
 * the file commands served from tb_apfcard.h's card, and the records the
 * sleep cases compare. test_pocket boots it once and forks each case from
 * there (tests/bench/tb_fork.h); a case loads its ROM as the host does a
 * reload from the Core Settings menu, or powers on a machine of its own
 * when the boot is what it tests. */

#ifndef _TESTS_HOST_POCKET_TB_POCKET_H_
#define _TESTS_HOST_POCKET_TB_POCKET_H_

#include "Vtb_pocket.h"
#include "Vtb_pocket___024root.h"

#include "tb_apfcard.h"
#include "tb_stage.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#define MEM(f) (dut->rootp->tb_pocket__DOT__core__DOT__machine__DOT__##f)

/* The card path the host stages the ROM from, and its .sav's, by the rule
 * every machine names one by. */
#define TB_POCKET_ROM_PATH "/Assets/rp6502/common/test.rp6502"
#define TB_POCKET_SAV_PATH "/Saves/rp6502/common/test.sav"

/* The clk_74a edges the host takes to answer a file command. */
#define TB_POCKET_HOST_DELAY 5000

inline Vtb_pocket *dut;

enum { REQ_NONE = 0, REQ_OPEN, REQ_GETFILE, REQ_READ, REQ_WRITE };

/* The 6502's clock at a psg_tick: its PC and bus address, its PHI2
 * accumulator and VIA T1, so a machine that comes back a clock off shows
 * even where the mix does not. */
struct Cpu
{
    uint32_t pc, addr, acc, t1;
    bool operator!=(const Cpu &o) const
    {
        return pc != o.pc || addr != o.addr || acc != o.acc || t1 != o.t1;
    }
};

/* The host's side of a session. */
struct Bench
{
    /* The periods 330 and 224 give clk_sys and clk_74a the ratio of
     * 50.4 MHz to 74.25 MHz. XRAM's port clock rises 124 and 289 units
     * after each clk_sys edge, which is 7.4 and 17.4 ns, and clk_ph is low
     * across the first and high across the second. */
    long a_next = 224, s_next = 330, a2_next = 124;
    int a2_ph = 0;
    long t = 0, sys = 0;
    uint32_t dt[64] = {};
    uint32_t dt_pipe[2] = {};

    /* The card and the host's file commands on it. */
    tb_apfcard card;
    int req = REQ_NONE, servicing = 0;
    int prev_r = 0, prev_w = 0, prev_o = 0, prev_g = 0;
    /* loading is high from a load request until the host has seen it
     * answered. unserved counts the file commands sent in that time, and
     * rom_reads the Slot Reads of slot 0, the ROM slot. getfile_wrote
     * counts the Get Files after which pocket_file's wrote_flag was set,
     * of getfile_seen. */
    bool loading = false;
    int unserved = 0, rom_reads = 0;
    int getfile_seen = 0, getfile_wrote = 0;

    /* The bytes the 6502 writes to the RIA's TX register, and the soft
     * CPU's stream, which the link port carries. */
    std::string console, rv;

    /* The mix and the 6502's clock at each rising psg_tick, and the result
     * of each API call as the 6502 takes it. */
    std::vector<uint32_t> mix;
    std::vector<Cpu> cpu;
    std::vector<uint32_t> api;
    int tick_prev = 0;
    bool api_prev = false;
    /* Where the records stood when the machine was last held, and when it
     * was last let go: no tick passes in between. */
    bool held_prev = false;
    long hold_tick = -1, hold_api = 0, hold_con = 0;
    long free_tick = -1, free_api = 0, free_con = 0;
    /* clk_sys at the last hold, and how long the last hold lasted. */
    long hold_sys = 0, held_sys = 0;
};
inline Bench tb;

/* The 6502's API call as the RIA window shows it: $FFF2 holds BRA's -2
 * while a call is in flight, and $FFF4 and $FFF6 its result once it is
 * not. */
inline bool api_busy()
{
    return MEM(ria__DOT__regs)[0x12] == 0xFE;
}

/* Called on every edge, so no tick is missed. */
inline void observe()
{
    auto *r = dut->rootp;
    int t = MEM(psg_tick);
    if (t && !tb.tick_prev)
    {
        tb.mix.push_back((uint32_t)(uint16_t)r->tb_pocket__DOT__core__DOT__aud_l << 16
                         | (uint16_t)r->tb_pocket__DOT__core__DOT__aud_r);
        tb.cpu.push_back({(uint32_t)MEM(cpu__DOT__pc), (uint32_t)MEM(cpu_addr),
                          (uint32_t)MEM(phi2__DOT__acc),
                          (uint32_t)MEM(via__DOT__t1_counter)});
    }
    tb.tick_prev = t;
    bool busy = api_busy();
    if (tb.api_prev && !busy)
        tb.api.push_back(MEM(ria__DOT__regs)[0x14] | MEM(ria__DOT__regs)[0x16] << 8);
    tb.api_prev = busy;
    bool held = MEM(held);
    if (held && !tb.held_prev)
    {
        tb.hold_tick = (long)tb.mix.size();
        tb.hold_api = (long)tb.api.size();
        tb.hold_con = (long)tb.console.size();
        tb.hold_sys = tb.sys;
    }
    if (!held && tb.held_prev)
    {
        tb.free_tick = (long)tb.mix.size();
        tb.free_api = (long)tb.api.size();
        tb.free_con = (long)tb.console.size();
        tb.held_sys = tb.sys - tb.hold_sys;
    }
    tb.held_prev = held;
}

/* The next edge of the three clocks. */
inline void tick()
{
    long next = tb.a_next < tb.s_next ? tb.a_next : tb.s_next;
    if (tb.a2_next < next)
        next = tb.a2_next;
    tb.t = next;
    bool sedge = next == tb.s_next;
    bool aedge = next == tb.a_next;
    bool a2edge = next == tb.a2_next;
    if (a2edge)
    {
        dut->clk_ph = tb.a2_ph;
        dut->clk_a2 = 1;
    }
    if (sedge)
    {
        dut->clk_sys = 1;
        if ((tb.sys & 1) == 0)
            dut->clk_vid = 1;
    }
    if (aedge)
    {
        /* mf_datatable registers both the address and the output of port A
         * on clk_74a, so datatable_q follows the address by two clk_74a
         * cycles. */
        dut->datatable_q = tb.dt_pipe[1];
        tb.dt_pipe[1] = tb.dt_pipe[0];
        tb.dt_pipe[0] = tb.dt[dut->tb_pocket_dt_addr & 63];
        dut->clk_74a = 1;
    }
    dut->eval();
    if (sedge && dut->tb_pocket_tx_valid)
        tb.console += (char)dut->tb_pocket_tx_data;
    if (sedge && dut->tb_pocket_rv_tx_valid)
        tb.rv += (char)dut->tb_pocket_rv_tx_data;
    /* pocket_file raises each request line for a single clk_74a cycle,
     * and core_bridge_cmd queues a command on the rising edge of its
     * request line, so the lines are sampled on every tick(), and a request
     * raised while one is served is served by the next step(). */
    {
        int r = dut->tb_pocket_ds_read, w = dut->tb_pocket_ds_write,
            o = dut->tb_pocket_ds_openfile, g = dut->tb_pocket_ds_getfile;
        if (o && !tb.prev_o)
            tb.req = REQ_OPEN;
        else if (g && !tb.prev_g)
            tb.req = REQ_GETFILE;
        else if (r && !tb.prev_r)
            tb.req = REQ_READ;
        else if (w && !tb.prev_w)
            tb.req = REQ_WRITE;
        tb.prev_r = r;
        tb.prev_w = w;
        tb.prev_o = o;
        tb.prev_g = g;
    }
    if (sedge)
    {
        dut->clk_sys = 0;
        dut->clk_vid = 0;
        tb.s_next += 330;
        tb.sys++;
    }
    if (aedge)
    {
        dut->clk_74a = 0;
        tb.a_next += 224;
    }
    if (a2edge)
    {
        dut->clk_a2 = 0;
        tb.a2_next += 165;
        tb.a2_ph ^= 1;
    }
    dut->eval();
    observe();
}

inline void a_edge()
{
    long t = tb.a_next;
    while (tb.a_next == t)
        tick();
}

/* The bridge as io_bridge_peripheral.v paces the host: a write takes 40
 * clk_74a cycles. A read is buffered by one word, so the host puts the
 * next word's address on bridge_addr before it takes this word, and the
 * core has until the next read strobe, about a microsecond, to serve it. */
inline void host_write(uint32_t addr, uint32_t w)
{
    dut->bridge_wr = 1;
    dut->bridge_addr = addr;
    dut->bridge_wr_data = w;
    a_edge();
    dut->bridge_wr = 0;
    for (int k = 0; k < 39; k++)
        a_edge();
}

inline uint32_t host_read(uint32_t addr)
{
    dut->bridge_addr = addr;
    a_edge();
    dut->bridge_rd = 1;
    a_edge();
    dut->bridge_rd = 0;
    dut->bridge_addr = addr + 4;
    for (int k = 0; k < 74; k++)
        a_edge();
    return dut->tb_pocket_bridge_rd_data;
}

/* Byte 0 of each word is in bits 31:24, because core_top.sv holds
 * bridge_endian_little low. */
inline void host_put_bytes(uint32_t base, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i += 4)
    {
        uint32_t w = 0;
        for (size_t k = 0; k < 4; k++)
            if (i + k < n)
                w |= (uint32_t)p[i + k] << (24 - 8 * k);
        host_write(base + (uint32_t)i, w);
    }
}

inline void host_get_bytes(uint32_t base, uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i += 4)
    {
        uint32_t w = host_read(base + (uint32_t)i);
        for (size_t k = 0; k < 4; k++)
            if (i + k < n)
                p[i + k] = (uint8_t)(w >> (24 - 8 * k));
    }
}

inline void dt_set(uint32_t slot, uint32_t size)
{
    tb.dt[slot * 2] = slot;
    tb.dt[slot * 2 + 1] = size;
}

inline void target_answer(int err)
{
    for (long n = 0; n < TB_POCKET_HOST_DELAY; n++)
        tick();
    dut->target_dataslot_done = 1;
    dut->target_dataslot_err = err;
    for (int k = 0; k < 4; k++)
        a_edge();
}

inline void do_openfile()
{
    dut->target_dataslot_done = 0;
    uint32_t slot = dut->tb_pocket_ds_id;
    uint8_t param[264];
    host_get_bytes(dut->tb_pocket_param_struct, param, sizeof param);
    int rc = tb.card.open(slot, param);
    if (slot < TB_APF_SLOTS)
        dt_set(slot, tb.card.size[slot]);
    target_answer(rc);
}

inline void do_slotread()
{
    dut->target_dataslot_done = 0;
    uint32_t slot = dut->tb_pocket_ds_id;
    if (slot == 0)
        tb.rom_reads++;
    std::vector<uint8_t> chunk;
    int rc = tb.card.read(slot, dut->tb_pocket_ds_slotoffset,
                          dut->tb_pocket_ds_length, chunk);
    if (!rc)
        host_put_bytes(dut->tb_pocket_ds_bridgeaddr, chunk.data(), chunk.size());
    target_answer(rc);
}

inline void do_slotwrite()
{
    dut->target_dataslot_done = 0;
    std::vector<uint8_t> chunk(dut->tb_pocket_ds_length, 0);
    host_get_bytes(dut->tb_pocket_ds_bridgeaddr, chunk.data(), chunk.size());
    target_answer(tb.card.write(dut->tb_pocket_ds_id,
                                dut->tb_pocket_ds_slotoffset, chunk));
}

/* The host writes the whole 256-byte response struct, the slot's card path
 * at its start, as measured on a Pocket. */
inline void do_getfile()
{
    dut->target_dataslot_done = 0;
    std::string name = tb.card.getfile(dut->tb_pocket_ds_id);
    std::vector<uint8_t> resp(256, 0);
    for (size_t i = 0; i < name.size() && i + 1 < resp.size(); i++)
        resp[i] = (uint8_t)name[i];
    host_put_bytes(dut->tb_pocket_resp_struct, resp.data(), resp.size());
    target_answer(0);
    /* pocket_file copies wrote_q into wrote_flag when its completion
     * toggle, ret_t, crosses into clk_sys, a few clk_sys cycles after
     * target_dataslot_done rises. */
    for (int k = 0; k < 64; k++)
        a_edge();
    tb.getfile_seen++;
    if (dut->rootp->tb_pocket__DOT__core__DOT__file__DOT__wrote_flag)
        tb.getfile_wrote++;
}

/* A tick, and the file command it raised served. While a savestate load
 * is unanswered the host serves none: it counts them. */
inline void step()
{
    tick();
    if (!tb.req || tb.servicing)
        return;
    int req = tb.req;
    tb.req = REQ_NONE;
    if (tb.loading)
    {
        tb.unserved++;
        return;
    }
    tb.servicing = 1;
    switch (req)
    {
    case REQ_OPEN: do_openfile(); break;
    case REQ_GETFILE: do_getfile(); break;
    case REQ_READ: do_slotread(); break;
    default: do_slotwrite(); break;
    }
    tb.servicing = 0;
}

/* A fresh configuration of the core on card, held in reset with the
 * firmware in its memory where the host loads it, or none, and the menu's
 * settings. The DUT is made anew rather than reset because the timing and
 * pocket_video modules have no reset. */
inline bool power_on(const tb_apfcard &card = tb_apfcard{},
                     bool firmware = true)
{
    if (dut)
    {
        dut->final();
        delete dut;
    }
    dut = new Vtb_pocket;
    tb = Bench{};
    tb.card = card;
    tb.card.power_on();

    dut->rst_n = 0;
    dut->arst_n = 0;
    dut->reset_n = 0;
    dut->savestate_start = 0;
    dut->savestate_load = 0;
    dut->cont1_key = 0;
    dut->dataslot_allcomplete = 0;
    dut->target_dataslot_done = 1;
    dut->target_dataslot_err = 0;
    for (int i = 0; i < 40; i++)
        tick();
    if (firmware && !tb_stage_poke_firmware(
                        dut->rootp->tb_pocket__DOT__chip__DOT__mem, SW_BIN))
        return false;
    dut->rst_n = 1;
    dut->arst_n = 1;
    /* pocket_sdram takes no write until its 200 us power-up wait is over,
     * and the bridge's write FIFO holds eight entries, so a load started
     * before tb_pocket_ready overflows the FIFO. */
    for (int i = 0; i < 60000 && !dut->tb_pocket_ready; i++)
        tick();
    if (!dut->tb_pocket_ready)
        return false;
    dut->rtc_epoch = 1000000000u;
    dut->rtc_valid = 1;
    host_write(0x1000000Cu, 5);
    host_write(0x10000010u, 30);
    host_write(0x10000014u, 0);
    return true;
}

/* rom on the card and in the ROM slot, the image the host writes over the
 * bridge and its data table entry. */
inline void stage(const std::vector<uint8_t> &rom)
{
    tb.card.files[TB_POCKET_ROM_PATH] = rom;
    tb.card.bind(0, TB_POCKET_ROM_PATH);
    host_put_bytes(POCKET_ROM_BRIDGE, rom.data(), rom.size());
    dt_set(0, (uint32_t)rom.size());
}

/* The host's 0x008F and Reset Exit. */
inline void release_reset()
{
    dut->datatable_q = tb.dt[1];
    dut->dataslot_allcomplete = 1;
    dut->reset_n = 1;
}

/* A fresh configuration on card with rom staged, held in reset. */
inline bool boot_held(const std::vector<uint8_t> &rom,
                      const tb_apfcard &card = tb_apfcard{})
{
    if (!power_on(card))
        return false;
    stage(rom);
    return true;
}

/* The host's slot request write, which starts a reload from the Core
 * Settings menu. */
inline void request_write()
{
    dut->dataslot_requestwrite_id = 0;
    dut->dataslot_requestwrite = 1;
    a_edge();
    a_edge();
    dut->dataslot_requestwrite = 0;
}

/* The rest of a reload as measured on a Pocket: the new image, its data
 * table entry, and a second 0x008F, with no 0x008A. The request write
 * cleared dataslot_allcomplete and 0x008F sets it; pocket_bridge posts the
 * slot size on its rising edge, so the low level is clocked in first, even
 * for an empty image. What the bench records starts again here. */
inline void host_load(const std::vector<uint8_t> &rom)
{
    dut->dataslot_allcomplete = 0;
    tb.console.clear();
    tb.rv.clear();
    tb.mix.clear();
    tb.cpu.clear();
    tb.api.clear();
    tb.hold_tick = tb.free_tick = -1;
    tb.rom_reads = tb.getfile_seen = tb.getfile_wrote = 0;
    tb.card.opens = tb.card.resizes = tb.card.reads = tb.card.writes = 0;
    tb.card.getfiles = tb.card.stray = 0;
    tb.card.resized.clear();
    stage(rom);
    for (int i = 0; i < 40; i++)
        a_edge();
    dut->datatable_q = tb.dt[1];
    dut->dataslot_allcomplete = 1;
}

/* A reload of rom from the Core Settings menu into the running machine,
 * which is how a forked case starts its program. */
inline void hot_load(const std::vector<uint8_t> &rom)
{
    request_write();
    host_load(rom);
}

/* Steps until the machine is quiet: the program loaded and run, the 6502
 * stopped or in reset, and a frame with nothing said on either console.
 * The budget is in clk_sys cycles, 840,000 to a frame, so it stops a run
 * whose video has stopped rather than one that is slow to go quiet. */
inline bool run_until_quiet()
{
    long frames = 0;
    const long flimit = 20;
    long budget = flimit * 900000L;
    bool moved = false;
    bool ran = false;
    int prev = dut->tb_pocket_vs;
    while (frames < flimit && budget > 0)
    {
        long sys_before = tb.sys;
        step();
        if (tb.sys == sys_before)
            continue;
        budget--;

        if (dut->tb_pocket_tx_valid || dut->tb_pocket_rv_tx_valid)
            moved = true;
        /* A ROM the host has posted and the firmware has not yet loaded
         * replaces whatever ran before it, so a run counts only from the
         * load on. main_stage clears mmio_rom_len only once the load has
         * succeeded or failed, before the 6502 is released. */
        if (MEM(soc__DOT__mmio_rom_len))
            ran = false;
        else if (MEM(resb))
            ran = true;
        int vs = dut->tb_pocket_vs;
        bool frame_edge = vs && !prev;
        prev = vs;
        if (!frame_edge)
            continue;
        frames++;
        bool stopped = MEM(cpu__DOT__stop_flag) != 0 || !MEM(resb);
        if (ran && stopped && !moved)
            return true;
        moved = false;
    }
    fprintf(stderr, "quiet gave up: frames=%ld ran=%d run=%d resb=%d stop=%d\n",
            frames, (int)ran, (int)dut->rootp->tb_pocket__DOT__core__DOT__run,
            (int)MEM(resb), (int)MEM(cpu__DOT__stop_flag));
    return false;
}

inline std::vector<uint8_t> read_file(const char *path)
{
    std::vector<uint8_t> v;
    FILE *f = fopen(path, "rb");
    if (!f)
        return v;
    uint8_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0)
        v.insert(v.end(), buf, buf + n);
    fclose(f);
    return v;
}

/* The characters of the terminal's cell memory, where the firmware prints:
 * a cell is a word, and a character of the code page is its low byte. */
inline std::string screen()
{
    std::string s;
    for (size_t i = 0; i < 7440; i++)
        s += (char)MEM(vga__DOT__mode0__DOT__cell0)[i];
    return s;
}

#endif /* _TESTS_HOST_POCKET_TB_POCKET_H_ */
