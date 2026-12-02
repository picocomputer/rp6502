/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The Pocket firmware's own C through mmio.h's seam, against models of
 * what is on the other side of pocket_core's host window (sw/bridge.h):
 * - sw/sav.c, SAVE:'s backing, through sw/fs.c's file commands, which
 *   pocket_file sends the host, served here from tb_apfcard.h's card.
 * - sw/sleep.c's answers to the host's savestate commands, with the
 *   machine's side of a savestate (state.h, sst.h, sys.h) the test's.
 * - fpga_host.h's clock and the interact menu's settings, through time.c
 *   and cfg.c.
 * The machine tests keep what only the core shows: the bridge and
 * pocket_file under the firmware, a sleep and a wake.
 */

extern "C" {
#include "sw/bridge.h"
#include "sw/fs.h"
#include "sw/sleep.h"
#include "fpga_host.h"
#include "host/fpga/sw/cfg.h"
#include "host/fpga/sw/state.h"
#include "host/fpga/sw/tim.h"
#include "core/rom/nodrive.h"
#include "core/sys/sst.h"
#include "core/sys/sys.h"
#include "core/tim/tim.h"
#include "osal/fat/save.h"
#include "osal/fat/sav.h"
#include "mmio_test.h"
}

#include "tb_apfcard.h"
#include "utest.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#define KIB 1024u
#define SAV_GROW (16 * KIB)
#define SAV_PATH FS_SAVES_PATH "/game.sav"

/* The machine's side of a savestate, which sw/sleep.c calls. */
static const char *g_save_refusal, *g_check_refusal;
static int g_saves, g_holds, g_loads;
static const char *g_loaded_why;
static bool g_active;

extern "C" {
const char *state_save(void *buf, size_t len)
{
    (void)buf;
    (void)len;
    g_saves++;
    return g_save_refusal;
}
void state_hold(void) { g_holds++; }
void state_loaded(const char *why)
{
    g_loads++;
    g_loaded_why = why;
}
const char *sst_check(const void *buf, size_t len, unsigned flags)
{
    (void)buf;
    (void)len;
    (void)flags;
    return g_check_refusal;
}
const char *sst_load_checked(const void *buf, unsigned flags)
{
    (void)buf;
    (void)flags;
    return NULL;
}
bool sys_active(void) { return g_active; }
void sys_stop(void) { g_active = false; }

/* The null drive and SAVE:'s name for the .sav, which sw/fs.c records the
 * ROM by: not this test's. */
const char *nodrive_set(const char *given, const char *host)
{
    (void)host;
    return given;
}
const char *nodrive_file(const char *rom) { return rom; }
int nodrive_open(const char *rom, api_errno *err)
{
    (void)rom;
    *err = API_ENOENT;
    return -1;
}
bool save_file_in(char *buf, size_t size, const char *folder, const char *rom_file)
{
    return (size_t)snprintf(buf, size, "%s/%s", folder, rom_file) < size;
}

/* The code page core/tim's words are given in. */
uint16_t oem_get_code_page_run(void) { return 437; }

/* cfg.c's keyboard, a layout of def/keyboard.def by its place there,
 * whose list the layout_json gate checks against the menu's. */
int layout_count(void) { return 0; }
const char *layout_name(int idx)
{
    (void)idx;
    return NULL;
}
bool layout_set_list(const char *v)
{
    (void)v;
    return true;
}
}

/* The register file, pocket_file's write window, the staging store and
 * the card. */
static tb_apfcard g_card;
static uint32_t g_filewin[FILE_WIN_SIZE / 4];
static std::vector<uint8_t> g_stage;
static uint32_t A_FILE_ID, A_FILE_OFFSET, A_FILE_LENGTH, A_FILE_BRIDGE;
static uint32_t A_FILE_CTL, A_FILE_RESULT, A_SST_CTL;
static uint32_t A_RTC_EPOCH, A_RTC_VALID, A_SET_TZ_HOUR, A_SET_TZ_MIN, A_SET_TZ_WEST;
static std::vector<uint32_t> g_answers;

/* The bytes of the write window, each word most significant byte first,
 * as the host reads the bridge. */
static std::vector<uint8_t> filewin(uint32_t len)
{
    std::vector<uint8_t> b(len);
    for (uint32_t i = 0; i < len; i++)
        b[i] = (uint8_t)(g_filewin[i / 4] >> (24 - 8 * (i % 4)));
    return b;
}

/* A file command, served at once as the host serves it: its result in
 * FILE_CTL's error field, and a Slot Read's or a Get File's bytes landed
 * in the staging store at its bridge address. */
static void file_ctl(uint32_t addr, uint32_t op)
{
    uint32_t id = mmio_test_get(A_FILE_ID);
    uint32_t off = mmio_test_get(A_FILE_OFFSET);
    uint32_t len = mmio_test_get(A_FILE_LENGTH);
    uint32_t at = mmio_test_get(A_FILE_BRIDGE);
    int rc = 0;
    std::vector<uint8_t> got;
    switch (op)
    {
    case FILE_OP_OPEN:
        rc = g_card.open(id, filewin(264).data());
        break;
    case FILE_OP_READ:
        rc = g_card.read(id, off, len, got);
        if (!rc)
            memcpy(g_stage.data() + at, got.data(), got.size());
        break;
    case FILE_OP_WRITE:
        rc = g_card.write(id, off, filewin(len));
        break;
    case FILE_OP_DT:
        /* The data table, {slot, its size} for each slot. */
        mmio_test_set(A_FILE_RESULT,
                      id % 2 ? g_card.size[id / 2 % TB_APF_SLOTS] : id / 2);
        break;
    case FILE_OP_GETFILE:
    {
        std::string name = g_card.getfile(id);
        memset(g_stage.data() + at, 0, 256);
        memcpy(g_stage.data() + at, name.data(), std::min<size_t>(name.size(), 255));
        break;
    }
    }
    mmio_test_set(addr, (uint32_t)rc << 1);
}

/* The host's savestate commands: an answer takes its request back. */
static void sst_ctl(uint32_t addr, uint32_t word)
{
    g_answers.push_back(word);
    uint32_t ctl = mmio_test_get(addr);
    if (word == SST_SAVE_OK || word == SST_SAVE_ERR)
        ctl &= ~SST_SAVE_REQ;
    else
        ctl &= ~(SST_LOAD_REQ | SST_BLOB_SEEN);
    mmio_test_set(addr, ctl);
}

static void power_on(const tb_apfcard &card = tb_apfcard())
{
    mmio_test_reset();
    A_FILE_ID = MMIO_TEST_ADDR(FILE_ID);
    A_FILE_OFFSET = MMIO_TEST_ADDR(FILE_OFFSET);
    A_FILE_LENGTH = MMIO_TEST_ADDR(FILE_LENGTH);
    A_FILE_BRIDGE = MMIO_TEST_ADDR(FILE_BRIDGE);
    A_FILE_CTL = MMIO_TEST_ADDR(FILE_CTL);
    A_FILE_RESULT = MMIO_TEST_ADDR(FILE_RESULT);
    A_SST_CTL = MMIO_TEST_ADDR(SST_CTL);
    A_RTC_EPOCH = MMIO_TEST_ADDR(RTC_EPOCH);
    A_RTC_VALID = MMIO_TEST_ADDR(RTC_VALID);
    A_SET_TZ_HOUR = MMIO_TEST_ADDR(SET_TZ_HOUR);
    A_SET_TZ_MIN = MMIO_TEST_ADDR(SET_TZ_MIN);
    A_SET_TZ_WEST = MMIO_TEST_ADDR(SET_TZ_WEST);
    uint32_t filewin_at = MMIO_TEST_ADDR(FILE_WIN[0]);
    uint32_t stage = MMIO_TEST_ADDR(STAGE[0]);
    mmio_test_reset();
    mmio_test_reg(A_FILE_CTL, NULL, file_ctl);
    mmio_test_reg(A_SST_CTL, NULL, sst_ctl);
    memset(g_filewin, 0, sizeof g_filewin);
    mmio_test_window(filewin_at, g_filewin, sizeof g_filewin);
    g_stage.assign(ROM_BRIDGE, 0);
    mmio_test_window(stage, g_stage.data(), g_stage.size());
    g_card = card;
    g_card.power_on();
    g_answers.clear();
    g_save_refusal = g_check_refusal = g_loaded_why = NULL;
    g_saves = g_holds = g_loads = 0;
    g_active = true;
}

static sav_back_t sav_open(bool create)
{
    uint32_t size = 0;
    sav_back_t r = sav_back_open(SAV_PATH, create, &size);
    mmio_test_settle();
    return r;
}

static bool sav_write(uint32_t off, const std::vector<uint8_t> &bytes)
{
    bool ok = sav_back_write(off, bytes.data(), (uint32_t)bytes.size());
    mmio_test_settle();
    return ok;
}

static std::vector<uint8_t> &sav() { return g_card.files[SAV_PATH]; }

static bool sav_holds(uint32_t off, const std::vector<uint8_t> &bytes)
{
    return sav().size() >= off + bytes.size() &&
           !memcmp(sav().data() + off, bytes.data(), bytes.size());
}

static std::vector<uint8_t> pattern(size_t n, uint8_t seed)
{
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; i++)
        v[i] = (uint8_t)(seed + i * 7 + (i >> 9));
    return v;
}

/* What every .sav the backing leaves holds to: none of the bytes a resize
 * added is left as the card had them, and one that last grew ends on a
 * 16 KiB boundary. */
static void sav_check(int *utest_result, bool grew)
{
    ASSERT_GT(sav().size(), 0u);
    if (grew)
        ASSERT_EQ(sav().size() % SAV_GROW, 0u);
    ASSERT_EQ(g_card.stale_bytes(SAV_PATH), (size_t)0);
    ASSERT_EQ(g_card.stray, 0);
}

/* The host makes no folders, and its create into one that is not there
 * answers as if it made the file: the backing finds that out from the
 * size table, so the create is an error to the program, nothing is made,
 * and it took a bounded few commands. catches: a create taken as made
 * without its size checked. */
UTEST(psav, a_card_without_the_saves_folder_fails_promptly)
{
    tb_apfcard card;
    card.dirs.erase("/Saves/rp6502/common");
    card.dirs.erase("/Saves/rp6502");
    power_on(card);
    ASSERT_EQ(sav_open(false), SAV_BACK_ABSENT);
    ASSERT_EQ(sav_open(true), SAV_BACK_UNREADABLE);
    ASSERT_TRUE(g_card.files.empty());
    ASSERT_LE(g_card.opens, 3);
}

/* A create makes the file, SAV_GROW bytes of the card's old ones, and the
 * first write zeros every one of them it does not write, before and after
 * it. catches: a write past the zeroed bytes that leaves the gap before it
 * as the card had it. */
UTEST(psav, a_seek_past_the_end_fills_the_gap_with_zeros)
{
    power_on();
    ASSERT_EQ(sav_open(true), SAV_BACK_OPEN);
    std::vector<uint8_t> abcd = {'a', 'b', 'c', 'd'};
    ASSERT_TRUE(sav_write(8 * KIB, abcd));
    sav_check(utest_result, true);
    ASSERT_EQ(tb_apfcard::count(sav(), 0), (size_t)SAV_GROW - 4);
    ASSERT_TRUE(sav_holds(8 * KIB, abcd));
}

/* A file the volume cut back, and grown again over what it held, holds
 * zeros there wherever the next write has not written. catches: a cut
 * that leaves the zeroed mark past the new end, so a growth brings the
 * old bytes back. */
UTEST(psav, a_sav_cut_back_and_grown_again_holds_nothing_from_before)
{
    power_on();
    ASSERT_EQ(sav_open(true), SAV_BACK_OPEN);
    ASSERT_TRUE(sav_write(0, std::vector<uint8_t>(2 * SAV_GROW, 0xAA)));
    ASSERT_TRUE(sav_back_truncate(SAV_GROW + 512));
    mmio_test_settle();
    ASSERT_EQ(sav().size(), (size_t)SAV_GROW + 512);
    ASSERT_TRUE(sav_write(24 * KIB, {'Z'}));
    sav_check(utest_result, true);
    ASSERT_EQ(tb_apfcard::count(sav(), 0xAA), (size_t)SAV_GROW + 512);
    ASSERT_EQ(sav()[24 * KIB], 'Z');
}

/* A .sav may be any size: one cut to its last sector in use grows straight
 * to the next 16 KiB boundary, in one resize, holds what it held, and
 * reads back. catches: a growth to the write's end, off the boundary. */
UTEST(psav, a_sav_of_any_size_grows_to_the_next_16_kib_boundary)
{
    tb_apfcard card;
    std::vector<uint8_t> old = pattern(SAV_GROW + 512, 3);
    card.files[SAV_PATH] = old;
    power_on(card);
    ASSERT_EQ(sav_open(false), SAV_BACK_OPEN);
    std::vector<uint8_t> far = pattern(100, 9);
    ASSERT_TRUE(sav_write(20000, far));
    sav_check(utest_result, true);
    ASSERT_TRUE(g_card.resized == std::vector<uint32_t>({2 * SAV_GROW}));
    ASSERT_TRUE(sav_holds(0, old));
    ASSERT_TRUE(sav_holds(20000, far));
    std::vector<uint8_t> back(old.size());
    ASSERT_TRUE(sav_back_read(0, back.data(), (uint32_t)back.size()));
    mmio_test_settle();
    ASSERT_TRUE(back == old);
}

/* A .sav padded to the whole volume, 64 MiB, takes a write that ends at its
 * end with no resize. catches: a write that ends at the end taken as one
 * past it. */
UTEST(psav, a_sav_of_the_whole_volume_is_never_resized)
{
    tb_apfcard card;
    card.files[SAV_PATH].assign(64u * KIB * KIB, 0);
    power_on(card);
    ASSERT_EQ(sav_open(false), SAV_BACK_OPEN);
    std::vector<uint8_t> last = pattern(700, 5);
    ASSERT_TRUE(sav_write(64u * KIB * KIB - 700, last));
    ASSERT_EQ(sav().size(), (size_t)64u * KIB * KIB);
    ASSERT_EQ(g_card.resizes, 0);
    ASSERT_TRUE(sav_holds(64u * KIB * KIB - 700, last));
}

/* The host has no delete, so a first write that fails leaves the .sav it
 * made cut to no bytes, and the next create of the launch grows that file
 * again, as a delete would have let it make it again. A resize that fails
 * leaves the size where it was, so the next write resizes again. catches:
 * a failed resize taken as made. */
UTEST(psav, a_first_write_that_fails_is_tried_again)
{
    tb_apfcard card;
    card.fail_write = 1;
    power_on(card);
    ASSERT_EQ(sav_open(true), SAV_BACK_OPEN);
    std::vector<uint8_t> first = pattern(4 * KIB, 1);
    ASSERT_FALSE(sav_write(0, first));
    sav_back_remove();
    mmio_test_settle();
    ASSERT_EQ(g_card.resized.back(), 0u);
    ASSERT_EQ(sav_open(true), SAV_BACK_OPEN);
    ASSERT_TRUE(sav_write(0, first));
    sav_check(utest_result, true);
    ASSERT_TRUE(sav_holds(0, first));

    g_card.fail_open = g_card.opens + 1;
    std::vector<uint8_t> far = pattern(512, 2);
    ASSERT_FALSE(sav_write(SAV_GROW + 4 * KIB, far));
    ASSERT_EQ(sav().size(), (size_t)SAV_GROW);
    int resizes = g_card.resizes;
    ASSERT_TRUE(sav_write(SAV_GROW + 4 * KIB, far));
    ASSERT_EQ(g_card.resizes, resizes + 1);
    sav_check(utest_result, true);
    ASSERT_TRUE(sav_holds(SAV_GROW + 4 * KIB, far));
}

static void sst_request(uint32_t ctl)
{
    mmio_test_set(A_SST_CTL, ctl);
}

/* A save the machine refuses, as with a file open for writing, is
 * answered err, and the program runs on. A save asked for while a load is
 * on its way would write over the blob the load waits on, so it is
 * answered err without one being made. catches: a refused save answered
 * ok. */
UTEST(psav, a_refused_save_answers_err)
{
    power_on();
    g_save_refusal = "a file is open for writing";
    sst_request(SST_SAVE_REQ | SST_WQ_EMPTY);
    ASSERT_FALSE(sleep_task());
    mmio_test_settle();
    ASSERT_EQ(g_saves, 1);
    ASSERT_TRUE(g_answers == std::vector<uint32_t>({SST_SAVE_ERR}));
    ASSERT_TRUE(g_active);

    g_save_refusal = NULL;
    sst_request(SST_SAVE_REQ | SST_BLOB_SEEN | SST_WQ_EMPTY);
    sleep_task();
    mmio_test_settle();
    ASSERT_EQ(g_saves, 1);
    ASSERT_EQ(g_answers.back(), SST_SAVE_ERR);
}

/* A load stops a running program first, and is ready only once the
 * host's blob is all in the window; one whose blob fails its check is
 * answered err, holds nothing and leaves the machine stopped. */
UTEST(psav, a_load_stops_the_program_and_a_bad_blob_answers_err)
{
    power_on();
    sst_request(SST_LOAD_REQ | SST_BLOB_SEEN);
    ASSERT_TRUE(sleep_waking());
    ASSERT_FALSE(sleep_task());
    ASSERT_FALSE(g_active);
    ASSERT_FALSE(sleep_task());
    sst_request(SST_LOAD_REQ | SST_BLOB_SEEN | SST_WQ_EMPTY);
    ASSERT_TRUE(sleep_task());
    g_check_refusal = "not a savestate of this build";
    sleep_load();
    mmio_test_settle();
    ASSERT_TRUE(g_answers == std::vector<uint32_t>({SST_LOAD_ERR}));
    ASSERT_EQ(g_holds, 0);
    ASSERT_EQ(g_loads, 1);
    ASSERT_STREQ(g_loaded_why, g_check_refusal);
    ASSERT_FALSE(sleep_waking());
}

static uint32_t now()
{
    tim_spec_t ts;
    tim_get_time(&ts);
    return (uint32_t)ts.sec;
}

/* The host's RTC is the local time, and the interact menu's three entries
 * are its UTC offset, which takes it to UTC at once. */
UTEST(psav, the_menu_offset_sets_the_clock)
{
    power_on();
    const uint32_t local = 1783168496u;
    mmio_test_set(A_RTC_EPOCH, local);
    mmio_test_set(A_RTC_VALID, 1);
    tim_init();
    ASSERT_EQ(now(), local);
    mmio_test_set(A_SET_TZ_WEST, 1);
    mmio_test_set(A_SET_TZ_HOUR, 7);
    cfg_task();
    ASSERT_EQ(now(), local + 7u * 3600u);
    mmio_test_set(A_SET_TZ_WEST, 0);
    mmio_test_set(A_SET_TZ_HOUR, 5);
    mmio_test_set(A_SET_TZ_MIN, 45);
    cfg_task();
    ASSERT_EQ(now(), local - (5u * 3600u + 45u * 60u));
}

UTEST_MAIN();
