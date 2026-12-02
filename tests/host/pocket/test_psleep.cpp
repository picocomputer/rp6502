/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The Pocket's sleep and wake on the whole core, test_pocket's machine:
 * the firmware makes the savestate in the blob window, the host reads it
 * back, and a later session loads it. A run is held to the same session
 * run on without a save, a child forked from just before the save.
 */

#include "pocket_version.h"
#include "tb_pocket.h"
#include "utest.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#ifdef __linux__
#include <signal.h>
#include <sys/prctl.h>
#endif

/* What the Pocket does with savestates, and where each piece comes from.
 * The bench holds the core to these, and nothing else in this file
 * guesses. Where a Pocket disagrees, suspect the guesses first.
 *
 * The sources: Analogue's docs,
 * https://www.analogue.co/developer/docs/openfpga/host-target-commands;
 * Analogue's template, vendor/openfpga,
 * https://github.com/open-fpga/core-template; the Spacewar core,
 * https://github.com/spacemen3/PDP-1, Analogue's own example with Sleep
 * and Memories, taken as canonical; a community PlayStation core,
 * https://github.com/GuardianSoul/openfpga-PlayStation; the owner's Pocket.
 *
 * - A save answers busy, then ok on a later query. The result codes are
 *   the docs'. Busy while the save is made is from the template's
 *   core_bridge_cmd.v notes, and Spacewar answers busy while it waits up
 *   to two video frames. That the host queries on through busy follows;
 *   nobody has watched it.
 * - A load into the running machine answers busy, then ok. The same
 *   sources, for the load.
 * - A wake: a fresh configuration of the core on the card the sleeping
 *   session left. The ROM slot already holds the ROM the host loaded, as
 *   it loads every data slot before Reset Exit: Analogue's docs on data
 *   slots, and measured on the owner's Pocket. The blob is written into
 *   the window, then Reset Exit, then the load is asked for. The order is
 *   inferred: the owner's Pocket left a wake's load unanswered while the
 *   firmware's rows ran (below), and this core answers ok at once a load
 *   asked for in reset. a_bad_savestate_stops_the_machine asks in reset,
 *   which the PlayStation core reports can happen; Spacewar answers a load
 *   there, its savestate logic running on its own power-on reset.
 * - A load writes the savestate at offset 0 of the window, with nothing
 *   in front: measured on the owner's Pocket, and it agrees with Spacewar,
 *   which takes the host's writes straight in at savestate_addr. The
 *   Memories file on the card has a 596-byte header and a thumbnail
 *   around the savestate, and neither comes to the core.
 * - While a load request is unanswered the host serves no file command:
 *   measured on the owner's Pocket, where an Open File sent then got no
 *   reply until the bridge's deadline. What the host does with such a
 *   command once the load is answered is not known. The bench never
 *   answers it, counts it, and ends the load there rather than wait out
 *   the deadline.
 * - The host serves no file reads while it writes a Memory: reported by
 *   the PlayStation core. The bench does not model it; the firmware
 *   saves only with no file command in flight.
 * - A save refused with err is the end of it here. What the Pocket then
 *   does with its sleep is not known. */
enum { RES_IDLE = 0, RES_BUSY = 1, RES_OK = 2, RES_ERR = 3 };
static const int ANSWER_SAVE = RES_BUSY;
static const int ANSWER_LOAD = RES_BUSY;
static const int ANSWER_LOAD_IN_RESET = RES_OK;

/* core_top's savestate_addr and savestate_size. */
#define BLOB_BRIDGE 0x00091000u
#define BLOB_BYTES POCKET_SST_BYTES

/* A clk_74a edge of steps, file commands served. */
static void a_step()
{
    long t = tb.a_next;
    while (tb.a_next == t)
        step();
}

/* A savestate command as core_bridge_cmd runs it, which test_psst.cpp
 * holds the real one to. A query's result is the status lines on one
 * clk_74a edge. A request raises its line and holds it until the edge
 * that sees the ack and two more, and its result is the status lines on
 * the ack's edge. Returns -1 when no ack comes. In reset the bench answers
 * no file requests, as the firmware makes none. */
static int sst_cmd(bool load, bool request, bool service)
{
    auto status = [&]() {
        int busy = load ? dut->tb_pocket_savestate_load_busy
                        : dut->tb_pocket_savestate_start_busy;
        int ok = load ? dut->tb_pocket_savestate_load_ok
                      : dut->tb_pocket_savestate_start_ok;
        int err = load ? dut->tb_pocket_savestate_load_err
                       : dut->tb_pocket_savestate_start_err;
        return err ? RES_ERR : ok ? RES_OK : busy ? RES_BUSY : RES_IDLE;
    };
    auto edge = [&]() {
        if (service)
            a_step();
        else
            a_edge();
    };
    int code = status();
    if (!request)
    {
        edge();
        return code;
    }
    if (load)
        dut->savestate_load = 1;
    else
        dut->savestate_start = 1;
    bool acked = false;
    for (long i = 0; i < 200000L && !acked; i++)
    {
        code = status();
        acked = load ? dut->tb_pocket_savestate_load_ack
                     : dut->tb_pocket_savestate_start_ack;
        edge();
    }
    edge();
    edge();
    if (load)
        dut->savestate_load = 0;
    else
        dut->savestate_start = 0;
    return acked ? code : -1;
}

/* Asks for a save and steps until it is answered. Returns the answer. */
static int save(void)
{
    if (sst_cmd(false, true, true) != ANSWER_SAVE)
        return -1;
    for (long i = 0; i < 100000000L && dut->tb_pocket_savestate_start_busy; i++)
        step();
    return sst_cmd(false, false, true);
}

/* Asks for a load and queries it until it is answered, serving no file
 * command in between. True when the request answers first and the last
 * query ok, with no file command sent while the load was unanswered. */
static bool load(int first)
{
    tb.loading = true;
    int got = sst_cmd(true, true, true);
    for (long i = 0; i < 100000000L && got == first && !tb.unserved
                    && dut->tb_pocket_savestate_load_busy;
         i++)
        step();
    int last = got == first && !tb.unserved ? sst_cmd(true, false, true) : -1;
    tb.loading = false;
    if (last != RES_OK || tb.unserved)
        fprintf(stderr, "  the load answered %d, then %d, with %d file "
                        "commands sent before it was answered\n",
                got, last, tb.unserved);
    return last == RES_OK && !tb.unserved;
}

/* The window as the host reads it, BLOB_BYTES from its start. The bench
 * reads a few words over the bridge and holds them to the SDRAM, then
 * takes the rest from the SDRAM, which saves the host's minutes of reads.
 * test_psst.cpp reads the whole window over the bridge. */
static bool read_blob(std::vector<uint8_t> &blob)
{
    auto &mem = dut->rootp->tb_pocket__DOT__chip__DOT__mem;
    blob.resize(BLOB_BYTES);
    for (uint32_t i = 0; i < BLOB_BYTES; i++)
        blob[i] = (uint8_t)(mem[(BLOB_BRIDGE + i) >> 1] >> (8 * (i & 1)));
    for (uint32_t i = 0; i < BLOB_BYTES; i += BLOB_BYTES / 8 - 4)
    {
        uint32_t w = host_read(BLOB_BRIDGE + i);
        for (uint32_t k = 0; k < 4; k++)
            if (blob[i + k] != (uint8_t)(w >> (24 - 8 * k)))
                return false;
    }
    return !dut->tb_pocket_savestate_start_err;
}

/* The blob at offset 0 of the window, where the host's writes put it.
 * Streaming it over the bridge would cost minutes, so it goes straight
 * into the SDRAM, and its first word goes again over the bridge, which is
 * how the core sees a blob arrive. test_pbridge.cpp holds the bridge's
 * writes to the SDRAM. */
static void put_blob(const std::vector<uint8_t> &blob)
{
    tb_stage_poke(dut->rootp->tb_pocket__DOT__chip__DOT__mem, BLOB_BRIDGE, blob);
    host_put_bytes(BLOB_BRIDGE, blob.data(), 4);
}

/* What a session did from a point on: the records from where they stood
 * then. */
struct Rec
{
    std::vector<uint32_t> mix, api;
    std::vector<Cpu> cpu;
    std::string console;
    uint32_t drops = 0, level = 0;
    int rom_reads = 0;
};

/* Steps until ticks psg_ticks and calls API results have passed since the
 * point, then takes the records from it. */
static Rec record(long tick, long call, long con, long ticks, long calls)
{
    for (long i = 0; i < 400000000L
                    && ((long)tb.mix.size() < tick + ticks
                        || (long)tb.api.size() < call + calls);
         i++)
        step();
    Rec r;
    r.mix.assign(tb.mix.begin() + tick, tb.mix.end());
    r.cpu.assign(tb.cpu.begin() + tick, tb.cpu.end());
    r.api.assign(tb.api.begin() + call, tb.api.end());
    r.console = tb.console.substr((size_t)con);
    r.drops = (uint32_t)MEM(opl_drops);
    r.level = (uint32_t)MEM(pcm_level);
    r.rom_reads = tb.rom_reads;
    return r;
}

/* The first index at which got differs from want over n, or -1. */
template <typename T>
static long first_diff(const std::vector<T> &want, const std::vector<T> &got,
                       long n)
{
    if ((long)want.size() < n || (long)got.size() < n)
        return 0;
    for (long i = 0; i < n; i++)
        if (want[(size_t)i] != got[(size_t)i])
            return i;
    return -1;
}

/* A session saved and run on (b), the same session run on unsaved (a),
 * a wake from b's savestate (c) and a load of it into a's running machine
 * once a has run its window (d), each from the point the machine stood
 * still. */
struct Trip
{
    Rec a, b, c, d;
};

/* The bench's clk_sys: 330 steps a cycle to clk_74a's 224. */
#define SYS_HZ 50400000.0

static void held_report(const char *what)
{
    fprintf(stderr, "  %s held the machine %.3f s\n", what,
            (double)tb.held_sys / SYS_HZ);
}

/* A Rec over a pipe, from the session forked to run on unsaved. */
static void rec_put(FILE *f, const Rec &r)
{
    auto put = [&](const void *p, size_t n) {
        uint64_t len = n;
        fwrite(&len, sizeof len, 1, f);
        fwrite(p, 1, n, f);
    };
    put(r.mix.data(), r.mix.size() * sizeof r.mix[0]);
    put(r.api.data(), r.api.size() * sizeof r.api[0]);
    put(r.cpu.data(), r.cpu.size() * sizeof r.cpu[0]);
    put(r.console.data(), r.console.size());
    fwrite(&r.drops, sizeof r.drops, 1, f);
    fwrite(&r.level, sizeof r.level, 1, f);
    fwrite(&r.rom_reads, sizeof r.rom_reads, 1, f);
}

template <typename T> static bool rec_get_v(FILE *f, std::vector<T> &v)
{
    uint64_t len;
    if (fread(&len, sizeof len, 1, f) != 1)
        return false;
    v.resize(len / sizeof(T));
    return fread(v.data(), 1, len, f) == len;
}

static bool rec_get(FILE *f, Rec &r)
{
    std::vector<char> con;
    bool ok = rec_get_v(f, r.mix) && rec_get_v(f, r.api) && rec_get_v(f, r.cpu)
              && rec_get_v(f, con);
    r.console.assign(con.begin(), con.end());
    return ok && fread(&r.drops, sizeof r.drops, 1, f) == 1
           && fread(&r.level, sizeof r.level, 1, f) == 1
           && fread(&r.rom_reads, sizeof r.rom_reads, 1, f) == 1;
}

/* Where the save held the machine, which the session run on unsaved
 * records from. */
struct Point
{
    long tick, call, con;
};

/* The session run on unsaved, a, forked before the save: once the saved
 * session sends where its save held the machine, it records from there,
 * and when running asks, it then takes the blob it sends and loads it
 * into its running machine, d. It sends back a, d and whether all went
 * well. */
[[noreturn]] static void unsaved(FILE *in, FILE *out, long ticks, long calls,
                                 bool running)
{
#ifdef __linux__
    prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
    Point at;
    std::vector<uint8_t> blob(BLOB_BYTES);
    bool ok = fread(&at, sizeof at, 1, in) == 1
              && fread(blob.data(), 1, blob.size(), in) == blob.size();
    Rec a, d;
    if (ok)
        a = record(at.tick, at.call, at.con, ticks, calls);
    if (ok && running)
    {
        tb.free_tick = -1;
        put_blob(blob);
        ok = load(ANSWER_LOAD);
        for (long i = 0; ok && i < 100000000L && tb.free_tick < 0; i++)
            step();
        ok = ok && tb.free_tick >= 0;
        if (ok)
        {
            held_report("the load");
            d = record(tb.free_tick, tb.free_api, tb.free_con, ticks, calls);
        }
    }
    ok = ok && !tb.card.stray;
    fwrite(&ok, sizeof ok, 1, out);
    rec_put(out, a);
    rec_put(out, d);
    fflush(stdout);
    fflush(stderr);
    fclose(out);
    _exit(0);
}

/* Loads rom into the machine, steps until at() is true, and forks the
 * session that runs on unsaved; then saves, and records ticks and calls
 * from there in each session that wake and running ask for. */
template <typename At>
static bool round_trip(const std::vector<uint8_t> &rom, At at, long ticks,
                       long calls, bool wake, bool running, Trip &t)
{
    hot_load(rom);
    for (long i = 0; i < 100000000L && !at(); i++)
        step();
    if (!at())
        return false;

    int to[2], from[2];
    if (pipe(to) || pipe(from))
        return false;
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    if (pid < 0)
        return false;
    if (pid == 0)
    {
        close(to[1]);
        close(from[0]);
        unsaved(fdopen(to[0], "rb"), fdopen(from[1], "wb"), ticks, calls,
                running);
    }
    close(to[0]);
    close(from[1]);
    FILE *in = fdopen(from[0], "rb");
    FILE *out = fdopen(to[1], "wb");

    tb.hold_tick = -1;
    std::vector<uint8_t> blob;
    bool ok = save() == RES_OK && tb.hold_tick >= 0;
    if (ok)
        held_report("the save");
    ok = ok && read_blob(blob);
    if (!ok)
        blob.assign(BLOB_BYTES, 0);
    /* The card the sleeping session leaves. */
    tb_apfcard slept = tb.card;
    Point p = {tb.hold_tick, tb.hold_api, tb.hold_con};
    fwrite(&p, sizeof p, 1, out);
    fwrite(blob.data(), 1, blob.size(), out);
    fclose(out);
    if (ok)
        t.b = record(p.tick, p.call, p.con, ticks, calls);
    ok = ok && !tb.card.stray;

    bool ran = false;
    bool got = fread(&ran, sizeof ran, 1, in) == 1 && rec_get(in, t.a)
               && rec_get(in, t.d);
    ran = got && ran;
    fclose(in);
    int status;
    waitpid(pid, &status, 0);
    if (!ok || !ran)
        return false;

    if (wake)
    {
        if (!boot_held(rom, slept))
            return false;
        put_blob(blob);
        release_reset();
        if (!load(ANSWER_LOAD))
            return false;
        for (long i = 0; i < 100000000L && tb.free_tick < 0; i++)
            step();
        if (tb.free_tick < 0)
            return false;
        held_report("the wake");
        t.c = record(tb.free_tick, tb.free_api, tb.free_con, ticks, calls);
        if (tb.card.stray)
            return false;
    }
    return true;
}

/* The audio program: the PSG, the OPL, PCM three quarters full and a VIA
 * timer, the 6502 writing them through RW0 and making no API call. The
 * save comes 2 ms after W, and a tick is a sample, 1050 clocks. The
 * window is 1,200 ticks, 25 ms. */
#define AUD_WINDOW 1200L

static bool aud_trip(const char *path, bool wake, bool running, Trip &t)
{
    std::vector<uint8_t> rom = read_file(path);
    long after = -1;
    return !rom.empty()
           && round_trip(rom, [&] {
                  if (after < 0 && tb.console.find('W') != std::string::npos)
                      after = (long)tb.mix.size();
                  return after >= 0 && (long)tb.mix.size() >= after + 100;
              }, AUD_WINDOW, 0, wake, running, t);
}

static void aud_check(int *utest_result, const Rec &want, const Rec &got)
{
    long nz = 0;
    for (long i = 0; i < AUD_WINDOW; i++)
        nz += want.mix[(size_t)i] != 0;
    ASSERT_GT(nz, AUD_WINDOW / 2);
    ASSERT_EQ(-1L, first_diff(want.cpu, got.cpu, AUD_WINDOW));
    ASSERT_EQ(-1L, first_diff(want.mix, got.mix, AUD_WINDOW));
    ASSERT_EQ(want.drops, got.drops);
    ASSERT_EQ(want.level, got.level);
}

/* A save leaves the session as if none was made, and a wake into a fresh
 * boot, and a load into the running machine, run on from it tick for
 * tick: the 6502's clock, the mix, the OPL's drops and PCM's level. */
UTEST(psleep, a_wake_plays_on_as_if_never_saved)
{
    Trip t;
    ASSERT_TRUE(aud_trip(AUD_SST_ROM, true, true, t));
    aud_check(utest_result, t.a, t.b);
    aud_check(utest_result, t.a, t.c);
    aud_check(utest_result, t.a, t.d);
}

/* The same with the PCM written as an odd length, so the save is made
 * partway into a word of the FIFO. */
UTEST(psleep, a_wake_after_an_odd_pcm_write_plays_on)
{
    Trip t;
    ASSERT_TRUE(aud_trip(AUD_SST_ODD_ROM, true, false, t));
    aud_check(utest_result, t.a, t.b);
    aud_check(utest_result, t.a, t.c);
}

/* The file program, in code page 850, writes a file on SAVE: whose name
 * has a byte that is another character in 437, the page the machine starts
 * in. Then it reads it 16 bytes a call, rewinding at its end, each read
 * followed by one of its ROM's asset through ROM:, and prints a count. The
 * save comes 20 calls into the reads, partway through the file, and the 50
 * calls compared reach the end of both and their rewinds. A wake gives
 * FatFs the saved page before it reopens the file by its name, where it
 * was, and opens the ROM again from the slot the host loaded, reading none
 * of it off the card. Each call after it returns what it would have, and
 * the count runs on. */
UTEST(psleep, a_file_named_in_another_code_page_reads_on_after_a_wake)
{
    std::vector<uint8_t> rom = read_file(SLEEPCP_ROM);
    ASSERT_GT(rom.size(), 0u);
    const long calls = 50;
    long reading = -1;
    Trip t;
    ASSERT_TRUE(round_trip(rom, [&] {
        if (reading < 0 && tb.console.find("counting") != std::string::npos)
            reading = (long)tb.api.size();
        return reading >= 0 && (long)tb.api.size() >= reading + 20;
    }, 0, calls, true, false, t));
    ASSERT_TRUE(t.a.console.find("FAILED") == std::string::npos);
    ASSERT_TRUE(t.c.console.find("FAILED") == std::string::npos);
    ASSERT_TRUE(t.c.console.find("CROOKED") == std::string::npos);
    ASSERT_EQ(-1L, first_diff(t.a.api, t.b.api, calls));
    ASSERT_EQ(-1L, first_diff(t.a.api, t.c.api, calls));
    ASSERT_EQ(0, t.c.rom_reads);
    size_t n = std::min(t.a.console.size(), t.c.console.size());
    ASSERT_GT(n, 64u);
    ASSERT_TRUE(t.a.console.compare(0, n, t.c.console, 0, n) == 0);
}

/* The clock program reads the program's clock in milliseconds over and
 * over. After a wake it reads what the session that saved read at the
 * same call, within the millisecond a call can straddle. */
UTEST(psleep, the_program_clock_comes_back_after_a_wake)
{
    std::vector<uint8_t> rom = read_file(WAKECLK_ROM);
    ASSERT_GT(rom.size(), 0u);
    const long calls = 50;
    Trip t;
    ASSERT_TRUE(round_trip(rom, [] { return tb.api.size() >= 20; }, 0,
                           calls, true, false, t));
    long worst = 0;
    for (long i = 0; i < calls; i++)
    {
        long ab = (long)t.b.api[(size_t)i] - (long)t.a.api[(size_t)i];
        long ac = (long)t.c.api[(size_t)i] - (long)t.a.api[(size_t)i];
        worst = std::max(worst, std::max(std::labs(ab), std::labs(ac)));
    }
    fprintf(stderr, "  first call after the save: %u ms unsaved, %u saved, "
                    "%u woken\n",
            t.a.api[0], t.b.api[0], t.c.api[0]);
    ASSERT_LE(worst, 1L);
}

/* A save while the program has a file open for writing answers err, and
 * the program runs on to its end. */
UTEST(psleep, a_save_with_a_file_open_for_writing_answers_err)
{
    std::vector<uint8_t> rom = read_file(FILE_ROM);
    ASSERT_GT(rom.size(), 0u);
    hot_load(rom);
    /* The first call is the open of T.DAT for writing. */
    for (long i = 0; i < 20000000L && tb.api.empty(); i++)
        step();
    ASSERT_FALSE(tb.api.empty());
    ASSERT_EQ(RES_ERR, save());
    for (long i = 0;
         i < 20000000L && tb.console.find("pocket file ok") == std::string::npos;
         i++)
        step();
    ASSERT_NE(std::string::npos, tb.console.find("pocket file ok"));
    ASSERT_EQ(0, tb.card.stray);
}

/* A savestate that fails its checks: the wake prints "?Savestate refused" and
 * the 6502 stays in reset, as it does after a program ends, until the user
 * picks a ROM, which starts. */
UTEST(psleep, a_bad_savestate_stops_the_machine_until_a_rom_is_picked)
{
    std::vector<uint8_t> rom = read_file(FILE_ROM);
    ASSERT_GT(rom.size(), 0u);
    ASSERT_TRUE(boot_held(rom));
    std::vector<uint8_t> blob(BLOB_BYTES, 0x5A);
    memcpy(blob.data(), "RP65", 4);
    put_blob(blob);
    ASSERT_EQ(ANSWER_LOAD_IN_RESET, sst_cmd(true, true, false));
    release_reset();
    for (long i = 0;
         i < 2000 && screen().find("?Savestate refused") == std::string::npos; i++)
        for (long k = 0; k < 10000; k++)
            step();
    ASSERT_NE(std::string::npos, screen().find("?Savestate refused"));
    for (long i = 0; i < 2000000L; i++)
        step();
    ASSERT_FALSE((int)MEM(resb));
    hot_load(rom);
    for (long i = 0; i < 4000000L && !MEM(resb); i++)
        step();
    ASSERT_TRUE((int)MEM(resb));
}
