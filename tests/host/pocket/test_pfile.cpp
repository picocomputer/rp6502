/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "Vtb_pocket.h"
#include "Vtb_pocket___024root.h"

#include "filetest_judge.h"
#include "tb_asm.h"
#include "tb_apfcard.h"
#include "tb_rom.h"
#include "tb_spawn.h"
#include "tb_stage.h"
#include "tb_shard.h"
#include "utest.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

static Vtb_pocket *dut;
static long a_next, s_next, g_sys;
static uint32_t dt_pipe[2];
static uint32_t g_dt[64];

/* The card, tb_apfcard.h's model of the host's file commands. */
static tb_apfcard g_card;
static std::string g_console;
static std::string g_rv;

/* Each data slot request line from pocket_file is high for one clk_74a
 * cycle. The handlers clock the DUT through tick(), so tick() latches
 * each rising edge, and a request raised while a handler runs is served
 * by the next step(). */
enum { REQ_NONE = 0, REQ_OPEN, REQ_GETFILE, REQ_READ, REQ_WRITE };
static int g_req, g_servicing;
static int g_prev_r, g_prev_w, g_prev_o, g_prev_g;

static void tick()
{
    long next = a_next < s_next ? a_next : s_next;
    bool sedge = next == s_next;
    bool aedge = next == a_next;
    if (sedge)
    {
        dut->clk_sys = 1;
        if ((g_sys & 1) == 0)
            dut->clk_vid = 1;
    }
    if (aedge)
    {
        /* mf_datatable registers both the address and the output of
         * port A on clk_74a, so datatable_q holds the word for an address
         * two clk_74a edges after the address is presented. */
        dut->datatable_q = dt_pipe[1];
        dt_pipe[1] = dt_pipe[0];
        dt_pipe[0] = g_dt[dut->tb_pocket_dt_addr & 63];
        dut->clk_74a = 1;
    }
    dut->eval();
    if (sedge && dut->tb_pocket_tx_valid)
        g_console += (char)dut->tb_pocket_tx_data;
    if (sedge && dut->tb_pocket_rv_tx_valid)
        g_rv += (char)dut->tb_pocket_rv_tx_data;

    {
        int r = dut->tb_pocket_ds_read, w = dut->tb_pocket_ds_write,
            o = dut->tb_pocket_ds_openfile, g = dut->tb_pocket_ds_getfile;
        if (o && !g_prev_o)
            g_req = REQ_OPEN;
        else if (g && !g_prev_g)
            g_req = REQ_GETFILE;
        else if (r && !g_prev_r)
            g_req = REQ_READ;
        else if (w && !g_prev_w)
            g_req = REQ_WRITE;
        g_prev_r = r;
        g_prev_w = w;
        g_prev_o = o;
        g_prev_g = g;
    }
    if (sedge)
    {
        dut->clk_sys = 0;
        dut->clk_vid = 0;
        s_next += 330;
        g_sys++;
    }
    if (aedge)
    {
        dut->clk_74a = 0;
        a_next += 224;
    }
    dut->eval();
}

static void a_edge()
{
    long t = a_next;
    while (a_next == t)
        tick();
}

static void host_write(uint32_t addr, uint32_t w)
{
    dut->bridge_wr = 1;
    dut->bridge_addr = addr;
    dut->bridge_wr_data = w;
    a_edge();
    dut->bridge_wr = 0;
    for (int k = 0; k < 39; k++)
        a_edge();
}

static uint32_t host_read(uint32_t addr)
{
    dut->bridge_addr = addr;
    a_edge();
    dut->bridge_rd = 1;
    a_edge();
    dut->bridge_rd = 0;
    /* io_bridge_peripheral.v takes the data for a read only after
     * bridge_addr has moved on to the next word, so the address is moved
     * here before bridge_rd_data is sampled. */
    dut->bridge_addr = addr + 4;
    for (int k = 0; k < 6; k++)
        a_edge();
    return dut->tb_pocket_bridge_rd_data;
}

/* Byte 0 of each word is in bits 31:24, because core_top.sv holds
 * bridge_endian_little low. */
static void host_put_bytes(uint32_t base, const uint8_t *p, size_t n)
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

static void host_get_bytes(uint32_t base, uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i += 4)
    {
        uint32_t w = host_read(base + (uint32_t)i);
        for (size_t k = 0; k < 4; k++)
            if (i + k < n)
                p[i + k] = (uint8_t)(w >> (24 - 8 * k));
    }
}

static void dt_set(uint32_t slot, uint32_t size)
{
    g_dt[slot * 2] = slot;
    g_dt[slot * 2 + 1] = size;
}

static long g_host_delay = 5000;

static void host_wait(long n)
{
    while (n-- > 0)
        tick();
}

static void target_answer(int err)
{
    host_wait(g_host_delay);
    dut->target_dataslot_done = 1;
    dut->target_dataslot_err = err;
    for (int k = 0; k < 4; k++)
        a_edge();
}

static void do_openfile()
{
    dut->target_dataslot_done = 0;
    uint32_t slot = dut->tb_pocket_ds_id;
    uint8_t param[264];
    host_get_bytes(dut->tb_pocket_param_struct, param, sizeof param);
    int rc = g_card.open(slot, param);
    if (slot < TB_APF_SLOTS)
        dt_set(slot, g_card.size[slot]);
    target_answer(rc);
}

static void do_slotread()
{
    dut->target_dataslot_done = 0;
    std::vector<uint8_t> chunk;
    int rc = g_card.read(dut->tb_pocket_ds_id, dut->tb_pocket_ds_slotoffset,
                         dut->tb_pocket_ds_length, chunk);
    if (!rc)
        host_put_bytes(dut->tb_pocket_ds_bridgeaddr, chunk.data(), chunk.size());
    target_answer(rc);
}

static void do_slotwrite()
{
    dut->target_dataslot_done = 0;
    std::vector<uint8_t> chunk(dut->tb_pocket_ds_length, 0);
    host_get_bytes(dut->tb_pocket_ds_bridgeaddr, chunk.data(), chunk.size());
    target_answer(g_card.write(dut->tb_pocket_ds_id, dut->tb_pocket_ds_slotoffset, chunk));
}

static int g_getfile_seen;
static int g_getfile_wrote;

static void do_getfile()
{
    dut->target_dataslot_done = 0;
    std::string name = g_card.getfile(dut->tb_pocket_ds_id);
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
    g_getfile_seen++;
    if (dut->rootp->tb_pocket__DOT__core__DOT__file__DOT__wrote_flag)
        g_getfile_wrote++;
}

static void step()
{
    tick();
    if (!g_req || g_servicing)
        return;
    int req = g_req;
    g_req = REQ_NONE;
    g_servicing = 1;
    switch (req)
    {
    case REQ_OPEN: do_openfile(); break;
    case REQ_GETFILE: do_getfile(); break;
    case REQ_READ: do_slotread(); break;
    default: do_slotwrite(); break;
    }
    g_servicing = 0;
}

static std::vector<uint8_t> read_file(const char *path)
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

/* The card path of the ROM the host stages, and of its .sav, by the rule
 * every machine names one by. */
#define PFILE_ROM_PATH "/Assets/rp6502/common/pfile.rp6502"
#define PFILE_SAV_PATH "/Saves/rp6502/common/pfile.sav"

#define KIB 1024u

/* A fresh core on card, with rom staged in slot 0, past its first passes. */
static void boot(const std::vector<uint8_t> &rom, const tb_apfcard &card)
{
    dut = new Vtb_pocket;
    a_next = s_next = g_sys = 0;
    g_console.clear();
    g_rv.clear();
    g_card = card;
    g_card.power_on();
    g_card.files[PFILE_ROM_PATH] = rom;
    g_card.bind(0, PFILE_ROM_PATH);
    memset(g_dt, 0, sizeof g_dt);

    dut->rst_n = 0;
    dut->arst_n = 0;
    dut->reset_n = 0;
    dut->dataslot_allcomplete = 0;
    dut->target_dataslot_done = 1;
    dut->target_dataslot_err = 0;
    for (int i = 0; i < 40; i++)
        tick();

    tb_stage_poke_firmware(dut->rootp->tb_pocket__DOT__chip__DOT__mem,
                           SW_BIN);

    dut->rst_n = 1;
    dut->arst_n = 1;
    /* pocket_sdram takes no write until its 200 us power-up wait is
     * over, and the bridge's write FIFO holds eight entries, so a load
     * started before tb_pocket_ready overflows the FIFO. */
    for (int i = 0; i < 40000 && !dut->tb_pocket_ready; i++)
        tick();

    host_put_bytes(TB_STAGE_ROM_BASE, rom.data(), rom.size());
    dt_set(0, (uint32_t)rom.size());
    dut->rtc_epoch = 1000000000u;
    dut->rtc_valid = 1;
    dut->datatable_q = g_dt[1];
    dut->dataslot_allcomplete = 1;
    dut->reset_n = 1;
    for (int i = 0; i < 4000; i++)
        tick();
}

static void boot(const std::vector<uint8_t> &rom)
{
    boot(rom, tb_apfcard{});
}

static void teardown()
{
    dut->final();
    delete dut;
    dut = nullptr;
}

/* Steps until the console holds want. */
static bool run_until(const std::string &want, long steps = 40000000L)
{
    for (long i = 0; i < steps && g_console.find(want) == std::string::npos; i++)
        step();
    if (g_console.find(want) != std::string::npos)
        return true;
    fprintf(stderr, "console: [%s] stream: [%s] opens=%d reads=%d writes=%d\n",
            g_console.c_str(), g_rv.c_str(), g_card.opens, g_card.reads,
            g_card.writes);
    return false;
}

/* The card's files other than the ROM. */
static size_t made(void)
{
    return g_card.files.size() - g_card.files.count(PFILE_ROM_PATH);
}

/* Where needle is in the .sav, or npos. */
static size_t sav_find(const std::vector<uint8_t> &sav, const std::string &needle)
{
    auto it = std::search(sav.begin(), sav.end(), needle.begin(), needle.end());
    return it == sav.end() ? std::string::npos : (size_t)(it - sav.begin());
}

/* What every .sav the backing leaves holds to (src/host/pocket/sw/sav.c):
 * none of the bytes a resize added is left as the card had them. One that
 * last grew, rather than being cut back, ends on a 16 KiB boundary. */
static void sav_check(int *utest_result, tb_apfcard &card, bool grew)
{
    const std::vector<uint8_t> &sav = card.files[PFILE_SAV_PATH];
    ASSERT_GT(sav.size(), 0u);
    if (grew)
        ASSERT_EQ(sav.size() % (16 * KIB), 0u);
    ASSERT_EQ(card.stale_bytes(PFILE_SAV_PATH), (size_t)0);
}

TB_MAIN();

/* The ROM writes SAVE:T.DAT and reads it back. SAVE: is a FatFs volume in
 * the ROM's .sav, made by that first write, in the folder for the core's
 * saves, named after the ROM. */
UTEST(pfile, a_program_writes_a_file_and_reads_it_back)
{
    std::vector<uint8_t> rom = read_file(FILE_ROM);
    ASSERT_GT(rom.size(), 0u);
    boot(rom);

    const std::string want = "pocket file ok\r\n";
    ASSERT_TRUE(run_until(want));
    ASSERT_EQ(made(), (size_t)1);
    auto it = g_card.files.find(PFILE_SAV_PATH);
    ASSERT_TRUE(it != g_card.files.end());
    sav_check(utest_result, g_card, true);
    ASSERT_NE(sav_find(it->second, want), std::string::npos);
    /* The one Get File is the start's, which names the ROM. */
    ASSERT_EQ(g_card.getfiles, 1);
    ASSERT_EQ(g_card.stray, 0);
    teardown();
}

/* Steps until filetest.rp6502 (tests/filetest) has run its default
 * targets and waits at AGAIN, which a card without the Saves folder must
 * reach as promptly as one with it. The ROM prints to its console, which
 * leaves the core as the soft CPU's stream, g_rv, the one the link port
 * carries. */
static bool run_filetest()
{
    const std::string again = "FILETEST AGAIN?";
    for (long i = 0; i < 600000000L && g_rv.find(again) == std::string::npos; i++)
        step();
    if (g_rv.find(again) != std::string::npos)
        return true;
    fprintf(stderr, "console: [%s] opens=%d reads=%d writes=%d\n",
            g_rv.c_str(), g_card.opens, g_card.reads, g_card.writes);
    return false;
}

/* The console goes to filetest.log, which tests/filetest/run.py judges by
 * the table of the machine pocket-rtl. */
UTEST(pfile, the_whole_drive_conforms)
{
    std::vector<uint8_t> rom = read_file(FILETEST_ROM);
    ASSERT_GT(rom.size(), 0u);
    boot(rom);
    bool done = run_filetest();
    FILE *log = fopen(TEST_SCRATCH "/filetest.log", "wb");
    ASSERT_TRUE(log != NULL);
    fwrite(g_rv.data(), 1, g_rv.size(), log);
    fclose(log);
    ASSERT_TRUE(done);
    /* It removes what it made at its end, which cuts the .sav back. */
    auto it = g_card.files.find(PFILE_SAV_PATH);
    ASSERT_TRUE(it != g_card.files.end());
    sav_check(utest_result, g_card, false);
    static const char *const judge[] = {
        FILETEST_JUDGE, "--machine", "pocket-rtl",
        TEST_SCRATCH "/filetest.log", NULL};
    ASSERT_EQ(tb_spawn(judge), 0);
    teardown();
}

/* The host makes no folders, and its create into one that is not there
 * answers as if it made the file: the backing finds that out from the size
 * table, so every write is an error to the program and nothing is made. */
UTEST(pfile, a_card_without_the_saves_folder_fails_promptly)
{
    std::vector<uint8_t> rom = read_file(FILETEST_ROM);
    ASSERT_GT(rom.size(), 0u);
    tb_apfcard card;
    card.dirs.erase("/Saves/rp6502/common");
    card.dirs.erase("/Saves/rp6502");
    boot(rom, card);
    ASSERT_TRUE(run_filetest());
    ASSERT_EQ(made(), (size_t)0);
    teardown();
}

/* argv[0] is the ROM's ":name" on the null drive. */
UTEST(pfile, the_program_is_told_what_it_is_called)
{
    std::vector<uint8_t> rom = read_file(ARGV_ROM);
    ASSERT_GT(rom.size(), 0u);
    boot(rom);

    for (long i = 0; i < 60000000L && g_console.find("]") == std::string::npos;
         i++)
        step();

    if (g_console.find(":pfile.rp6502|") == std::string::npos)
        fprintf(stderr, "console: [%s]\n", g_console.c_str());
    ASSERT_TRUE(g_console.find(":pfile.rp6502|") != std::string::npos);
    teardown();
}

UTEST(pfile, every_get_file_is_seen_to_be_answered)
{
    std::vector<uint8_t> rom = read_file(ARGV_ROM);
    ASSERT_GT(rom.size(), 0u);
    g_getfile_seen = 0;
    g_getfile_wrote = 0;
    boot(rom);

    for (long i = 0; i < 30000000L && g_getfile_seen < 1; i++)
        step();

    if (g_getfile_wrote != g_getfile_seen)
        fprintf(stderr, "seen=%d wrote=%d console=[%s]\n", g_getfile_seen,
                g_getfile_wrote, g_console.c_str());
    ASSERT_GE(g_getfile_seen, 1);
    ASSERT_EQ(g_getfile_wrote, g_getfile_seen);
    teardown();
}

/* The file program writes probe.dat, then reads it 16 bytes a call,
 * rewinding at its end, three times over in 1000 bytes of console, each
 * read starting where the last left off. */
UTEST(pfile, a_file_written_reads_back_chunk_by_chunk)
{
    std::vector<uint8_t> rom = read_file(SLEEPFILE_ROM);
    boot(rom);
    for (long i = 0; i < 80000000L && g_console.size() < 1000; i++)
        step();

    if (g_console.find("CROOKED") != std::string::npos
        || g_console.find("FAILED") != std::string::npos
        || g_console.find("counting") == std::string::npos)
        fprintf(stderr, "console: [%s]\n", g_console.c_str());
    ASSERT_TRUE(g_console.find("counting") != std::string::npos);
    ASSERT_TRUE(g_console.find("CROOKED") == std::string::npos);
    ASSERT_TRUE(g_console.find("FAILED") == std::string::npos);
    teardown();
}

#define PFILE_FD 0x0200

static void pfile_fd_call(tb_asm &p, uint8_t op)
{
    p.lda_abs(PFILE_FD);
    p.sta(TB_API_A);
    p.call(op);
}

/* The ROM writes abcd, seeks to GAP_AT and writes Z, so the bytes from 4 up
 * to GAP_AT are the gap that the seek opened. */
#define GAP_AT 1000u

static std::vector<uint8_t> gap_rom(void)
{
    tb_asm p;
    p.push_str("SAVE:gap.dat");
    p.store(TB_API_A, 0x03 | 0x10 | 0x20); /* O_RDWR | O_CREAT | O_TRUNC */
    p.call(0x14);                           /* OP_OPEN */
    p.sta(PFILE_FD);
    for (const char *c = "dcba"; *c; c++)
        p.push((uint8_t)*c);
    pfile_fd_call(p, 0x18); /* OP_WRITE_XSTACK */
    p.pushl(GAP_AT);
    p.push(2);              /* SEEK_SET in cc65's numbering */
    pfile_fd_call(p, 0x1A); /* OP_LSEEK */
    p.push('Z');
    pfile_fd_call(p, 0x18); /* OP_WRITE_XSTACK */
    pfile_fd_call(p, 0x15); /* OP_CLOSE */
    for (const char *c = "gap done\r\n"; *c; c++)
    {
        p.lda((uint8_t)*c);
        p.putc_a();
    }
    p.stp();
    return tb_rom_image(TB_ORG, p.b);
}

/* The file is in one cluster of the volume, so its bytes are together in
 * the .sav. */
UTEST(pfile, a_seek_past_the_end_fills_the_gap_with_zeros)
{
    boot(gap_rom());
    ASSERT_TRUE(run_until("gap done"));

    auto it = g_card.files.find(PFILE_SAV_PATH);
    ASSERT_TRUE(it != g_card.files.end());
    const std::vector<uint8_t> &f = it->second;
    sav_check(utest_result, g_card, true);
    size_t at = sav_find(f, "abcd");
    ASSERT_NE(at, std::string::npos);
    ASSERT_LE(at + GAP_AT + 1, f.size());
    size_t nonzero = 0;
    for (size_t i = at + 4; i < at + GAP_AT; i++)
        if (f[i])
            nonzero++;
    ASSERT_EQ(nonzero, (size_t)0);
    ASSERT_EQ(f[at + GAP_AT], (uint8_t)'Z');
    teardown();
}

/* The ROM writes old! at the start of a file and new! at TWICE_AT, then
 * reads four bytes at the start, four at TWICE_AT, and the first four
 * again. Every read of a sector has the host fill the .sav's window from
 * its start, so the three reads are of the same four bytes of the SDRAM
 * with a host write between them. */
#define TWICE_AT 0x2000u

static std::vector<uint8_t> twice_rom(void)
{
    tb_asm p;
    p.push_str("twice.dat");
    p.store(TB_API_A, 0x02 | 0x10 | 0x20); /* O_WRONLY | O_CREAT | O_TRUNC */
    p.call(0x14);                           /* OP_OPEN */
    p.sta(PFILE_FD);
    for (const char *c = "!dlo"; *c; c++)
        p.push((uint8_t)*c);
    pfile_fd_call(p, 0x18); /* OP_WRITE_XSTACK */
    p.pushl(TWICE_AT);
    p.push(2);              /* SEEK_SET in cc65's numbering */
    pfile_fd_call(p, 0x1A); /* OP_LSEEK */
    for (const char *c = "!wen"; *c; c++)
        p.push((uint8_t)*c);
    pfile_fd_call(p, 0x18); /* OP_WRITE_XSTACK */
    pfile_fd_call(p, 0x15); /* OP_CLOSE */
    p.push_str("twice.dat");
    p.store(TB_API_A, 0x01); /* O_RDONLY */
    p.call(0x14);            /* OP_OPEN */
    p.sta(PFILE_FD);
    for (int pass = 0; pass < 3; pass++)
    {
        if (pass)
        {
            p.pushl(pass == 1 ? TWICE_AT : 0);
            p.push(2);              /* SEEK_SET in cc65's numbering */
            pfile_fd_call(p, 0x1A); /* OP_LSEEK */
        }
        p.pushw(4);
        pfile_fd_call(p, 0x16); /* OP_READ_XSTACK */
        for (int i = 0; i < 4; i++)
        {
            p.lda_abs(TB_XSTACK);
            p.putc_a();
        }
    }
    for (const char *c = "\r\n"; *c; c++)
    {
        p.lda((uint8_t)*c);
        p.putc_a();
    }
    p.stp();
    return tb_rom_image(TB_ORG, p.b);
}

/* The look-ahead holds the line of the first read when the host writes
 * the window again. The write throws the line away, so the second read
 * is of the bytes the host just wrote. */
UTEST(pfile, a_window_filled_again_is_read_again)
{
    boot(twice_rom());
    for (long i = 0; i < 40000000L && g_console.find('\n') == std::string::npos;
         i++)
        step();
    if (g_console != "old!new!old!\r\n")
        fprintf(stderr, "console: [%s] opens=%d reads=%d\n", g_console.c_str(),
                g_card.opens, g_card.reads);
    ASSERT_TRUE(g_console == "old!new!old!\r\n");
    teardown();
}

/* The Pocket plays the one program it loaded, so EXEC fails with ENOSYS
 * before it looks at the path, here one of no file, and the program that
 * asked goes on: it prints the call's AX, then errno with llvm-mos's
 * numbers, then '!'. */
static std::vector<uint8_t> exec_rom(const char *name)
{
    tb_asm p;
    p.call_a(0x06, 2); /* OP_ERRNO_OPT, llvm-mos */
    /* The argv block is one offset, the zero pair that ends the table, then
     * the name, all pushed from the end so that they land in reading
     * order. */
    size_t n = strlen(name);
    p.push(0);
    while (n--)
        p.push((uint8_t)name[n]);
    p.pushw(0);
    p.pushw(4);
    p.call(0x09); /* OP_EXEC */
    p.put_ax();
    p.put_errno();
    p.lda('!');
    p.putc_a();
    p.stp();
    return tb_rom_image(TB_ORG, p.b);
}

UTEST(pfile, an_exec_is_refused_and_the_program_goes_on)
{
    static const std::string refused("\xFF\xFF\x26\x00!", 5); /* ENOSYS, 38 */
    boot(exec_rom("none.rp6502"));
    for (long i = 0; i < 40000000L && g_console.find('!') == std::string::npos; i++)
        step();
    if (g_console != refused)
        fprintf(stderr, "console: [%s]\n", g_console.c_str());
    ASSERT_TRUE(g_console == refused);
    teardown();
}

/* ---- The .sav's growth, src/host/pocket/sw/sav.c's rules ---- */

/* savgrow.py's bytes. */
#define SAVGROW_A 0xC3
#define SAVGROW_B 0x3C
#define SAVGROW_B_BYTES (20 * KIB)
#define SAVFAR_BYTE 0x5A
#define SAVFAR_BYTES 512u
#define SAVRETRY_BYTE 0x96
#define SAVRETRY_BYTES (4 * KIB)

/* The .sav savgrow leaves on a fresh card, and the resizes it took. */
static bool savgrow_card(tb_apfcard &card)
{
    std::vector<uint8_t> rom = read_file(SAVGROW_ROM);
    if (rom.empty())
        return false;
    boot(rom);
    bool done = run_until("SAVGROW DONE", 400000000L);
    card = g_card;
    teardown();
    return done && card.files.count(PFILE_SAV_PATH);
}

/* A file removed frees the volume's last clusters, which cuts the .sav back
 * to a cluster's boundary, and the next file grows it again over them: what
 * the removed file left there is zeros now, wherever the next one has not
 * written. Every growth is one resize to a 16 KiB boundary. */
UTEST(pfile, a_sav_cut_back_and_grown_again_holds_nothing_from_before)
{
    tb_apfcard card;
    ASSERT_TRUE(savgrow_card(card));
    const std::vector<uint8_t> &sav = card.files[PFILE_SAV_PATH];
    sav_check(utest_result, card, true);
    ASSERT_EQ(tb_apfcard::count(sav, SAVGROW_A), 0u);
    ASSERT_EQ(tb_apfcard::count(sav, SAVGROW_B), (size_t)SAVGROW_B_BYTES);
    size_t cuts = 0;
    uint32_t was = 0;
    for (uint32_t size : card.resized)
    {
        if (size < was)
        {
            /* A cut is to the first sector of a free cluster. */
            ASSERT_EQ(size % 512u, 0u);
            cuts++;
        }
        else
            ASSERT_EQ(size % (16 * KIB), 0u);
        was = size;
    }
    ASSERT_GE(cuts, (size_t)1);
}

/* A .sav may be any size: one cut to its last sector in use, which no
 * growth of 16 KiB leaves, grows straight to the next 16 KiB boundary, and
 * holds what it held. */
UTEST(pfile, a_sav_of_any_size_grows_to_the_next_16_kib_boundary)
{
    tb_apfcard card;
    ASSERT_TRUE(savgrow_card(card));
    std::vector<uint8_t> &sav = card.files[PFILE_SAV_PATH];
    size_t used = sav.size();
    while (used >= 512 && std::all_of(sav.begin() + (long)(used - 512),
                                      sav.begin() + (long)used,
                                      [](uint8_t b) { return b == 0; }))
        used -= 512;
    if (used % (16 * KIB) == 0)
        used += 512;
    sav.resize(used);
    card.ghosts.clear();

    boot(read_file(SAVFAR_ROM), card);
    ASSERT_TRUE(run_until("SAVFAR DONE", 400000000L));
    const std::vector<uint8_t> &grown = g_card.files[PFILE_SAV_PATH];
    sav_check(utest_result, g_card, true);
    ASSERT_GE(g_card.resizes, 1);
    for (uint32_t size : g_card.resized)
        ASSERT_EQ(size % (16 * KIB), 0u);
    ASSERT_EQ(tb_apfcard::count(grown, SAVGROW_B), (size_t)SAVGROW_B_BYTES);
    ASSERT_EQ(tb_apfcard::count(grown, SAVFAR_BYTE), (size_t)SAVFAR_BYTES);
    teardown();
}

/* A .sav padded to the whole volume, 64 MiB, takes a write anywhere with no
 * resize. */
UTEST(pfile, a_sav_of_the_whole_volume_is_never_resized)
{
    tb_apfcard card;
    ASSERT_TRUE(savgrow_card(card));
    card.files[PFILE_SAV_PATH].resize(64u * KIB * KIB, 0);

    boot(read_file(SAVFAR_ROM), card);
    ASSERT_TRUE(run_until("SAVFAR DONE", 400000000L));
    const std::vector<uint8_t> &sav = g_card.files[PFILE_SAV_PATH];
    ASSERT_EQ(sav.size(), (size_t)64u * KIB * KIB);
    ASSERT_EQ(g_card.resizes, 0);
    ASSERT_EQ(tb_apfcard::count(sav, SAVGROW_B), (size_t)SAVGROW_B_BYTES);
    ASSERT_EQ(tb_apfcard::count(sav, SAVFAR_BYTE), (size_t)SAVFAR_BYTES);
    teardown();
}

/* The host has no delete, so a first write that fails leaves the .sav it
 * made cut to no bytes, and the next write of the same launch grows that
 * file again and makes the volume in it, as a delete would have let it
 * make the file again. */
UTEST(pfile, a_first_write_that_fails_is_tried_again)
{
    tb_apfcard card;
    card.fail_write = 1;
    boot(read_file(SAVRETRY_ROM), card);
    ASSERT_TRUE(run_until("SAVRETRY DONE", 400000000L));
    ASSERT_GE(g_card.writes, 2);
    /* The cut to nothing, then the growth again. */
    ASSERT_TRUE(std::find(g_card.resized.begin(), g_card.resized.end(), 0u) !=
                g_card.resized.end());
    ASSERT_EQ(made(), (size_t)1);
    sav_check(utest_result, g_card, true);
    const std::vector<uint8_t> &sav = g_card.files[PFILE_SAV_PATH];
    ASSERT_GE(tb_apfcard::count(sav, SAVRETRY_BYTE), (size_t)SAVRETRY_BYTES);
    teardown();
}

/* A .sav that is there must hold a volume, or the program does not start:
 * the refusal is the console's one '?' line, as on every machine. */
UTEST(pfile, a_sav_that_holds_no_volume_refuses_the_launch)
{
    tb_apfcard card;
    card.files[PFILE_SAV_PATH] = std::vector<uint8_t>(16 * KIB, tb_apfcard::STALE);
    boot(read_file(FILE_ROM), card);
    const std::string want = "?Save file invalid";
    for (long i = 0; i < 40000000L && g_rv.find(want) == std::string::npos; i++)
        step();
    if (g_rv.find(want) == std::string::npos)
        fprintf(stderr, "stream: [%s] console: [%s]\n", g_rv.c_str(),
                g_console.c_str());
    ASSERT_NE(g_rv.find(want), std::string::npos);
    ASSERT_TRUE(g_console.find("pocket file ok") == std::string::npos);
    /* Nothing was written to it. */
    ASSERT_EQ(g_card.writes, 0);
    ASSERT_EQ(g_card.files[PFILE_SAV_PATH].size(), (size_t)16 * KIB);
    teardown();
}
