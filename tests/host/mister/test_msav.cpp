/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The MiSTer firmware's own C through mmio.h's seam, against models of
 * what is on the other side of mister_core's host window (sw/bridge.h):
 * - sw/sav.c, SAVE:'s backing, on hps_io's SD slot 0 as Main serves it,
 *   tb_mainsav.h's model of Main's rules.
 * - sw/ss.c's answers to the OSD's savestate picks, on the slots in the
 *   staging store, with the machine's side of a savestate (state.h,
 *   sst.h, sys.h) the test's.
 * - fpga_host.h's clock and the OSD's settings, through time.c and cfg.c.
 * test_mister keeps what only the core shows: the first write that makes
 * the .sav through mister_core's SD buffer, and a save and load of a
 * running program.
 */

extern "C" {
#include "sw/bridge.h"
#include "sw/ss.h"
#include "fpga_host.h"
#include "host/fpga/sw/cfg.h"
#include "host/fpga/sw/state.h"
#include "host/fpga/sw/tim.h"
#include "core/sys/sst.h"
#include "core/sys/sys.h"
#include "core/tim/tim.h"
#include "osal/fat/sav.h"
#include "mmio_test.h"
}

#include "tb_mainsav.h"
#include "utest.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#define MIB (1024u * 1024u)
#define SAV_GROW 0x4000u
#define SAV_BLOCK 512u

/* The machine's side of a savestate, which sw/ss.c calls. */
static const char *g_save_refusal;
static int g_saves, g_holds, g_loads;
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
void state_loaded(const char *why) { (void)why; g_loads++; }
size_t sst_size(void) { return 64; }
const char *sst_check(const void *buf, size_t len, unsigned flags)
{
    (void)buf;
    (void)flags;
    return len == 64 ? NULL : "a savestate of a different size";
}
const char *sst_load_checked(const void *buf, unsigned flags)
{
    (void)buf;
    (void)flags;
    return NULL;
}
bool sys_active(void) { return g_active; }
void sys_stop(void) { g_active = false; }

/* The code page core/tim's words are given in. */
uint16_t oem_get_code_page_run(void) { return 437; }

/* cfg.c's keyboard, which sets the layouts' list by name. */
static std::string g_layouts;
bool layout_set_list(const char *v)
{
    g_layouts = v;
    return true;
}
}

/* The register file, the SD slot's buffer and the staging store. */
static tb_mainsav g_sav;
static uint32_t g_sdbuf[SD_BUF_SIZE / 4];
static std::vector<uint8_t> g_stage;
static uint32_t A_SD_IMG, A_SD_SIZE, A_SD_SIZE_HI, A_SD_LBA, A_SD_CTL;
static uint32_t A_SS_REQ, A_SS_INFO, A_ROM_LOADED, A_OSD_STATUS;
static uint32_t A_RTC_TIME, A_RTC_DATE, A_RTC_VALID, A_TIMESTAMP, A_TIMESTAMP_VALID;
static uint32_t g_mounts;
static std::vector<uint32_t> g_infos;

/* A request to the SD slot, served at once as Main serves it, the buffer
 * a 32-bit word at a time, little-endian. */
static void sd_ctl(uint32_t addr, uint32_t word)
{
    uint32_t lba = mmio_test_get(A_SD_LBA);
    uint32_t blocks = (word >> 8 & 0x1Fu) + 1;
    uint8_t *buf = (uint8_t *)g_sdbuf;
    if (word & SD_CTL_READ)
    {
        std::vector<uint8_t> got = g_sav.read(lba, blocks);
        for (size_t i = 0; i < got.size(); i++)
            g_sdbuf[i / 4] = (g_sdbuf[i / 4] & ~(0xFFu << (i % 4 * 8))) |
                             (uint32_t)got[i] << (i % 4 * 8);
    }
    else if (word & SD_CTL_WRITE)
    {
        std::vector<uint8_t> data(blocks * SAV_BLOCK);
        for (size_t i = 0; i < data.size(); i++)
            data[i] = (uint8_t)(g_sdbuf[i / 4] >> (i % 4 * 8));
        g_sav.write(lba, data);
    }
    (void)buf;
    mmio_test_set(addr, 0);
}

/* SS_REQ: a write of a request's bit takes it back. */
static void ss_req(uint32_t addr, uint32_t word)
{
    mmio_test_set(addr, mmio_test_get(addr) & ~word);
}

static void ss_info(uint32_t addr, uint32_t word)
{
    (void)addr;
    g_infos.push_back(word);
}

/* A fresh register file, with the machine's ROM loaded. */
static void power_on()
{
    mmio_test_reset();
    A_SD_IMG = MMIO_TEST_ADDR(SD_IMG);
    A_SD_SIZE = MMIO_TEST_ADDR(SD_SIZE);
    A_SD_SIZE_HI = MMIO_TEST_ADDR(SD_SIZE_HI);
    A_SD_LBA = MMIO_TEST_ADDR(SD_LBA);
    A_SD_CTL = MMIO_TEST_ADDR(SD_CTL);
    A_SS_REQ = MMIO_TEST_ADDR(SS_REQ);
    A_SS_INFO = MMIO_TEST_ADDR(SS_INFO);
    A_ROM_LOADED = MMIO_TEST_ADDR(ROM_LOADED);
    A_OSD_STATUS = MMIO_TEST_ADDR(OSD_STATUS);
    A_RTC_TIME = MMIO_TEST_ADDR(RTC_TIME);
    A_RTC_DATE = MMIO_TEST_ADDR(RTC_DATE);
    A_RTC_VALID = MMIO_TEST_ADDR(RTC_VALID);
    A_TIMESTAMP = MMIO_TEST_ADDR(TIMESTAMP);
    A_TIMESTAMP_VALID = MMIO_TEST_ADDR(TIMESTAMP_VALID);
    uint32_t sd_buf = MMIO_TEST_ADDR(SD_BUF[0]);
    uint32_t stage = MMIO_TEST_ADDR(STAGE[0]);
    mmio_test_reset();
    mmio_test_reg(A_SD_CTL, NULL, sd_ctl);
    mmio_test_reg(A_SS_REQ, NULL, ss_req);
    mmio_test_reg(A_SS_INFO, NULL, ss_info);
    memset(g_sdbuf, 0, sizeof g_sdbuf);
    mmio_test_window(sd_buf, g_sdbuf, sizeof g_sdbuf);
    g_stage.assign(SST_SLOT_BRIDGE + 4 * MISTER_SS_SLOT, 0);
    mmio_test_window(stage, g_stage.data(), g_stage.size());
    mmio_test_set(A_ROM_LOADED, 1);
    g_sav = tb_mainsav();
    g_infos.clear();
    g_save_refusal = NULL;
    g_saves = g_holds = g_loads = 0;
    g_active = true;
}

/* Main mounts the slot, as it does inside each Load ROM, and the backing
 * is opened as a launch opens it. */
static sav_back_t mount(bool ro = false)
{
    uint64_t size = g_sav.mount();
    g_mounts++;
    mmio_test_set(A_SD_IMG, SD_IMG_MOUNTED | (ro ? SD_IMG_READONLY : 0) |
                                (g_mounts & 0xFFu) << 8);
    mmio_test_set(A_SD_SIZE, (uint32_t)size);
    mmio_test_set(A_SD_SIZE_HI, (uint32_t)(size >> 32));
    uint32_t got = 0;
    sav_back_t r = sav_back_open("SAVE", false, &got);
    mmio_test_settle();
    return r;
}

/* A fresh volume's worth of bytes: what sav_back_write is handed. */
static std::vector<uint8_t> pattern(size_t n, uint8_t seed)
{
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; i++)
        v[i] = (uint8_t)(seed + i * 7 + (i >> 9));
    return v;
}

static bool sav_write(uint32_t off, const std::vector<uint8_t> &bytes)
{
    bool ok = sav_back_write(off, bytes.data(), (uint32_t)bytes.size());
    mmio_test_settle();
    return ok;
}

/* What every .sav the backing leaves holds to: Main dropped none of its
 * writes, nor kept less of one, and read nothing at or past the end of
 * the file; no request was over 16 KiB; and the core's size is the
 * file's. */
static void sav_check(int *utest_result)
{
    ASSERT_TRUE(g_sav.exists);
    ASSERT_EQ(g_sav.dropped, 0L);
    ASSERT_EQ(g_sav.cut, 0L);
    ASSERT_EQ(g_sav.past_end, 0L);
    ASSERT_LE(g_sav.max_blocks, 32L);
    ASSERT_EQ((uint64_t)mmio_test_get(A_SD_SIZE), (uint64_t)g_sav.file.size());
}

static bool sav_holds(uint32_t off, const std::vector<uint8_t> &bytes)
{
    return g_sav.file.size() >= off + bytes.size() &&
           !memcmp(g_sav.file.data() + off, bytes.data(), bytes.size());
}

/* catches: a growth that appends from anywhere but the block holding the
 * old end, which writes over what the file held or is dropped by Main. */
UTEST(msav, a_save_of_any_block_count_grows_from_its_end)
{
    power_on();
    std::vector<uint8_t> old = pattern(SAV_GROW + SAV_BLOCK, 1);
    g_sav.with(old);
    ASSERT_EQ(mount(), SAV_BACK_OPEN);
    std::vector<uint8_t> more = pattern(3000, 9);
    ASSERT_TRUE(sav_write(SAV_GROW + 5 * SAV_BLOCK + 17, more));
    sav_check(utest_result);
    ASSERT_EQ(g_sav.first_append, (long)(SAV_GROW / SAV_BLOCK + 1));
    ASSERT_EQ(g_sav.file.size() % SAV_GROW, 0u);
    ASSERT_TRUE(sav_holds(0, old));
    ASSERT_TRUE(sav_holds(SAV_GROW + 5 * SAV_BLOCK + 17, more));
}

/* catches: a write that ends at the file's end taken as one past it, so a
 * .sav padded to the volume's 64 MiB is grown, and the growth fails. */
UTEST(msav, a_64_mib_save_is_written_without_growing)
{
    power_on();
    g_sav.with(std::vector<uint8_t>(64 * MIB, 0));
    ASSERT_EQ(mount(), SAV_BACK_OPEN);
    std::vector<uint8_t> last = pattern(SAV_BLOCK + 100, 3);
    ASSERT_TRUE(sav_write(64 * MIB - (uint32_t)last.size(), last));
    sav_check(utest_result);
    ASSERT_EQ(g_sav.file.size(), (size_t)(64 * MIB));
    ASSERT_EQ(g_sav.appends, 0L);
    ASSERT_TRUE(sav_holds(64 * MIB - (uint32_t)last.size(), last));
}

/* Main tells the core nothing of a write it kept less of, here on a card
 * that fills at 16 KiB: the create lands whole, and the growth past it
 * not at all. Its marker reads back as zeros, so the write is an error,
 * and the core's size stays where it was, where the next try starts.
 * catches: a growth taken as made without its marker read back. */
UTEST(msav, a_growth_the_card_dropped_is_caught_by_its_marker)
{
    power_on();
    g_sav.none();
    g_sav.cap = SAV_GROW;
    ASSERT_EQ(mount(), SAV_BACK_ABSENT);
    uint32_t size = 1;
    ASSERT_EQ(sav_back_open("SAVE", true, &size), SAV_BACK_OPEN);
    ASSERT_EQ(size, 0u);
    ASSERT_TRUE(sav_write(0, pattern(SAV_BLOCK, 5)));
    ASSERT_EQ(g_sav.file.size(), (size_t)SAV_GROW);
    ASSERT_FALSE(sav_write(SAV_GROW, pattern(SAV_BLOCK, 6)));
    ASSERT_EQ(g_sav.file.size(), (size_t)SAV_GROW);
    ASSERT_GE(g_sav.cut, 1L);
    ASSERT_EQ(mmio_test_get(A_SD_SIZE), SAV_GROW);
}

/* A .sav of 31 blocks grows by an append from block 31, the marker's block
 * alone, which the card fills partway. The rest of that block reads back
 * as Main's buffer had it, the rest of the same marker, so the marker is
 * read from the block before. catches: a marker read back from its own
 * request's block. */
UTEST(msav, a_lone_marker_block_the_card_cut_is_caught)
{
    power_on();
    g_sav.with(std::vector<uint8_t>(SAV_GROW - SAV_BLOCK, 0));
    g_sav.fill_in_lone = true;
    ASSERT_EQ(mount(), SAV_BACK_OPEN);
    ASSERT_FALSE(sav_write(SAV_GROW, pattern(SAV_BLOCK, 7)));
    ASSERT_FALSE(g_sav.fill_in_lone);
    ASSERT_GE(g_sav.cut, 1L);
    ASSERT_EQ(g_sav.file.size() % SAV_BLOCK, (size_t)tb_mainsav::FILL_IN_LONE);
    ASSERT_EQ(mmio_test_get(A_SD_SIZE), SAV_GROW - SAV_BLOCK);
}

/* A .sav Main could open only to read is read-only to the launch, which
 * refuses the ROM, and nothing is written. catches: a read-only mount
 * opened to write. */
UTEST(msav, a_read_only_save_refuses_the_rom)
{
    power_on();
    g_sav.with(std::vector<uint8_t>(SAV_GROW, 0), true);
    ASSERT_EQ(mount(true), SAV_BACK_READONLY);
    ASSERT_EQ(g_sav.writes, 0L);
}

/* A slot Main has not mounted is unreadable, whatever size it shows, and
 * nothing is written. catches: an image the slot never mounted opened as
 * a .sav. */
UTEST(msav, an_unmounted_slot_refuses_the_rom)
{
    power_on();
    mmio_test_set(A_SD_IMG, 0);
    mmio_test_set(A_SD_SIZE, 4096);
    uint32_t size = 0;
    ASSERT_EQ(sav_back_open("SAVE", false, &size), SAV_BACK_UNREADABLE);
    ASSERT_EQ(sav_back_open("SAVE", true, &size), SAV_BACK_UNREADABLE);
    mmio_test_settle();
    ASSERT_EQ(g_sav.writes, 0L);
    ASSERT_EQ(g_sav.reads, 0L);
}

static uint32_t slot_word(uint32_t slot, uint32_t w)
{
    uint32_t v;
    memcpy(&v, g_stage.data() + SST_SLOT_BRIDGE + slot * MISTER_SS_SLOT + w * 4, 4);
    return v;
}

static void pick(uint32_t req)
{
    mmio_test_set(A_SS_REQ, req);
    ss_task();
    mmio_test_settle();
}

/* A save the machine refuses, as with a file open for writing, is
 * answered with the OSD's popup and leaves the slot's header as it was,
 * so Main writes no file. catches: a refused save that says nothing. */
UTEST(msav, a_save_with_a_file_open_for_writing_is_refused)
{
    power_on();
    g_save_refusal = "a file is open for writing";
    uint32_t count = slot_word(1, 0), words = slot_word(1, 1);
    pick(SS_REQ_SAVE | 1u << 4);
    ASSERT_EQ(g_saves, 1);
    ASSERT_EQ(g_infos.size(), (size_t)1);
    ASSERT_EQ(g_infos[0], SS_INFO_SAVE_REFUSED);
    ASSERT_EQ(slot_word(1, 0), count);
    ASSERT_EQ(slot_word(1, 1), words);
    ASSERT_EQ(mmio_test_get(A_SS_REQ) & (SS_REQ_SAVE | SS_REQ_LOAD), 0u);
    ASSERT_TRUE(g_active);
}

/* A load of a slot Main has no file for, word 1 0, is refused with the
 * OSD's popup for an empty slot, and the program runs on. A hotkey's is
 * answered as the OSD's pick is. */
UTEST(msav, a_load_of_an_empty_slot_is_refused)
{
    power_on();
    pick(SS_REQ_LOAD | 2u << 6);
    ss_key(0, false);
    ASSERT_FALSE(ss_task());
    mmio_test_settle();
    ASSERT_EQ(g_infos.size(), (size_t)2);
    ASSERT_EQ(g_infos[0], SS_INFO_SLOT_EMPTY);
    ASSERT_EQ(g_infos[1], SS_INFO_SLOT_EMPTY);
    ASSERT_FALSE(ss_waking());
    ASSERT_TRUE(g_active);
}

/* The OSD's settings, as gen/version.py lays the Keyboard and the time
 * zone out in status. */
static uint32_t osd_kb(uint32_t n)
{
    return n << 5;
}

/* The Region and City the OSD lists a zone by: tz.def's zones, each region
 * the name before a slash in the order it first comes. */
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
            return (uint32_t)(regions.size() - 1) << MISTER_TZ_REGION_SHIFT |
                   city << MISTER_TZ_CITY_SHIFT;
        city++;
    }
    return ~0u;
}

static void osd_set(uint32_t status)
{
    mmio_test_set(A_OSD_STATUS, status);
    cfg_task();
}

static uint32_t now()
{
    tim_spec_t ts;
    tim_get_time(&ts);
    return (uint32_t)ts.sec;
}

/* 2026-07-04 12:34:56, a Saturday in summer time, by the RTC. */
#define SUMMER_LOCAL 1783168496u

static void clock_from_main(uint32_t timestamp)
{
    mmio_test_set(A_RTC_TIME, 0x04123456u);
    mmio_test_set(A_RTC_DATE, 0x40062607u);
    mmio_test_set(A_RTC_VALID, 1);
    mmio_test_set(A_TIMESTAMP, timestamp);
    mmio_test_set(A_TIMESTAMP_VALID, 1);
    tim_init();
}

/* A stock Main sends the MiSTer's local time on the RTC and its local
 * standard time on the TIMESTAMP, an hour behind in summer, and the OSD's
 * zone takes the local time to UTC by that zone's rules, at once. A City
 * past its region's list, which Main shows as the region's first, is that
 * first; a Region past the list is Etc/UTC. catches: a stock Main's summer
 * TIMESTAMP taken as UTC; a City past its region's list taken as it is. */
UTEST(msav, the_osd_time_zone_sets_the_clock)
{
    power_on();
    clock_from_main(SUMMER_LOCAL - 3600u);
    ASSERT_EQ(now(), SUMMER_LOCAL);
    uint32_t la = osd_tz("America/Los_Angeles");
    uint32_t bangkok = osd_tz("Asia/Bangkok");
    osd_set(la);
    ASSERT_EQ(now(), SUMMER_LOCAL + 7u * 3600u);
    osd_set(osd_tz("Asia/Kathmandu"));
    ASSERT_EQ(now(), SUMMER_LOCAL - (5u * 3600u + 45u * 60u));
    osd_set(bangkok | 31u << MISTER_TZ_CITY_SHIFT);
    ASSERT_EQ(now(), SUMMER_LOCAL - 7u * 3600u);
    osd_set((uint32_t)MISTER_TZ_REGIONS << MISTER_TZ_REGION_SHIFT);
    ASSERT_EQ(now(), SUMMER_LOCAL);
    osd_set(0);
    ASSERT_EQ(now(), SUMMER_LOCAL);
}

/* A Main that sends UTC on the TIMESTAMP, which is then neither the RTC's
 * local time nor an hour behind it: the clock is the TIMESTAMP, whatever
 * the OSD's zone. catches: a UTC TIMESTAMP never taken. */
UTEST(msav, a_utc_timestamp_is_used_over_the_rtc)
{
    power_on();
    uint32_t utc = SUMMER_LOCAL + 7u * 3600u;
    clock_from_main(utc);
    ASSERT_EQ(now(), utc);
    osd_set(osd_tz("America/Los_Angeles"));
    ASSERT_EQ(now(), utc);
    osd_set(osd_tz("Asia/Tokyo"));
    ASSERT_EQ(now(), utc);
}

/* The Keyboard entry of RP6502.sv's CONF_STR, its options in order. */
static std::vector<std::string> conf_keyboards()
{
    std::ifstream f(RP6502_SV);
    std::stringstream ss;
    ss << f.rdbuf();
    std::string sv = ss.str();
    const std::string key = ",Keyboard,";
    size_t at = sv.find(key);
    std::vector<std::string> names;
    if (at == std::string::npos)
        return names;
    std::string list = sv.substr(at + key.size(), sv.find(';', at) - at - key.size());
    for (size_t from = 0, to; from <= list.size(); from = to + 1)
    {
        to = list.find(',', from);
        if (to == std::string::npos)
            to = list.size();
        names.push_back(list.substr(from, to - from));
    }
    return names;
}

/* The OSD's Keyboard picks the layout of that name, in the order the OSD
 * lists them, and one past the list leaves the layout as it is.
 * catches: the firmware's list out of the OSD's order. */
UTEST(msav, the_osd_keyboard_setting_picks_the_layout)
{
    power_on();
    std::vector<std::string> names = conf_keyboards();
    ASSERT_GE(names.size(), (size_t)2);
    for (uint32_t n = 0; n < names.size(); n++)
    {
        osd_set(osd_kb(n));
        ASSERT_STREQ(g_layouts.c_str(), names[n].c_str());
    }
    g_layouts.clear();
    osd_set(osd_kb((uint32_t)names.size()));
    ASSERT_TRUE(g_layouts.empty());
}

UTEST_MAIN();
