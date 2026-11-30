/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The MiSTer's savestates (README.md's Savestates): core/sys/sst.c's,
 * the same as the Pocket's Memories, in the four slots of the DDR3 that
 * Main mirrors to savestates/RP6502/<rom>_<n>.ss (sw/bridge.h). Main
 * fills every slot from its file at each Load ROM, with word 0 all ones,
 * and about once a second writes the file of a slot whose word 0 has
 * changed: the 8-byte header and the word 1 32-bit words after it, when
 * they fit. It takes no other part, so the firmware saves into a slot and
 * loads from one by itself.
 *
 * A save is made as the Pocket makes one, with the machine held, into the
 * blob in the SDRAM, then written to the slot a word at a time, its header
 * last: word 1 the blob's 32-bit words, and word 0 one past what it held,
 * never all ones, so Main sees a change whatever it last saw.
 *
 * A load reads the slot into the blob and checks it there, with the
 * program running on: a slot that is empty, or holds no state this build
 * loads, is refused with a popup and changes nothing. One that checks out
 * stops the program, as the Pocket's load into a running machine does, so
 * the stop closes its files the usual way, and is then loaded with the
 * machine held. The ROM's .sav is the one Main has on SD slot 0 already,
 * so the SAVE row mounts it again and the rows after it reopen what was
 * open on it. A load refused partway has reset the machine, which says why
 * on the console and stays stopped until the OSD's reset or a Load ROM.
 *
 * A Load ROM has Main fill the slots afresh at its start, for the new ROM,
 * so a save or a load that a ROM's landing overtakes is dropped: a save
 * leaves the header as it was, so Main writes no file of it.
 *
 * The hotkeys, Win+F1 to F4 for a load and Win+Alt+F1 to F4 for a save,
 * come from sw/hps.c through ss_key and are answered here as the OSD's
 * picks are, popups and all, each naming its own slot.
 *
 * Where this comes from: Main_MiSTer master, user_io.cpp's process_ss
 * and parse_config, read 2026-11-29; the header's order, the data first
 * and its counter last, is the SNES and NES cores' savestates.
 */

#include "ss.h"
#include "bridge.h"
#include "host/fpga/sw/state.h"

#include "core/sys/debug_log.h"
#include "core/sys/sst.h"
#include "core/sys/sys.h"

#include <stdint.h>

/* A load that has checked out, in the blob, waiting for the program to
 * stop, and MMIO_ROM_UPD when it checked out. */
static bool ss_loading;
static uint8_t ss_upd;

/* The slot a hotkey asked to save to and to load from (ss_key), -1 for
 * none, until the next ss_task answers it. */
static int8_t ss_key_save = -1, ss_key_load = -1;

#define SS_MISTER_SST(X)                                                  \
    X(SKIP, ss_loading, "false whenever the machine can save")            \
    X(SKIP, ss_upd, "read only while a load is on its way")               \
    X(SKIP, ss_key_save, "the host's keys, taken before a save is made") \
    X(SKIP, ss_key_load, "the host's keys, taken before a save is made")
SST_TABLE(ss_mister, SS_MISTER_SST)

/* Main has filled the slots for the ROM in the slot: a Load ROM has come
 * since the core loaded, and none is landing now. */
static bool ss_armed(void)
{
    return ROM_SIZE != 0 && !MMIO_ROM_STOP;
}

static bool ss_overtaken(uint8_t upd)
{
    return MMIO_ROM_STOP || (uint8_t)MMIO_ROM_UPD != upd;
}

static void ss_wait(void)
{
    while (SS_CTL & SS_CTL_BUSY)
        ;
}

/* The next word into SS_LO and SS_HI. */
static void ss_read(void)
{
    SS_CTL = SS_CTL_READ;
    ss_wait();
}

/* A slot's header: word 0, Main's counter, and word 1, the 32-bit words
 * after it. SS_ADDR is at the slot's first data word after it. */
static uint32_t ss_header(uint32_t slot, uint32_t *count)
{
    ss_wait();
    SS_ADDR = slot * SS_SLOT_WORDS;
    ss_read();
    *count = SS_LO;
    return SS_HI;
}

static const char *ss_save(uint32_t slot)
{
    if (!ss_armed())
        return "no ROM loaded";
    if (ss_loading)
        return "a load is on its way";
    uint8_t upd = (uint8_t)MMIO_ROM_UPD;
    const char *why = state_save(SST_BLOB, SST_BLOB_MAX);
    if (why)
        return why;
    uint32_t words = (uint32_t)((sst_size() + 3) / 4);
    uint32_t count;
    ss_header(slot, &count);
    const volatile uint32_t *src = (const volatile uint32_t *)SST_BLOB;
    for (uint32_t i = 0; i < words; i += 2)
    {
        SS_LO = src[i];
        uint32_t hi = i + 1 < words ? src[i + 1] : 0;
        ss_wait();
        SS_HI = hi;
    }
    ss_wait();
    if (ss_overtaken(upd))
        return "a ROM landed";
    if (++count == UINT32_MAX)
        count = 0;
    SS_ADDR = slot * SS_SLOT_WORDS;
    SS_LO = count;
    SS_HI = words;
    ss_wait();
    return NULL;
}

/* Reads the slot into the blob and checks it, leaving the popup of a
 * refusal in info. */
static const char *ss_check(uint32_t slot, uint32_t *info)
{
    *info = SS_INFO_LOAD_REFUSED;
    if (!ss_armed())
        return "no ROM loaded";
    uint32_t count;
    uint32_t words = ss_header(slot, &count);
    if (!words)
    {
        *info = SS_INFO_SLOT_EMPTY;
        return "the slot is empty";
    }
    if (words > SST_BLOB_MAX / 4)
        return "a savestate of a different size";
    volatile uint32_t *dst = (volatile uint32_t *)SST_BLOB;
    for (uint32_t i = 0; i < words; i += 2)
    {
        ss_read();
        dst[i] = SS_LO;
        if (i + 1 < words)
            dst[i + 1] = SS_HI;
    }
    return sst_check(SST_BLOB, words * 4, 0);
}

bool ss_waking(void)
{
    return ss_loading;
}

/* A save of slot, from the OSD or a key, refused with a popup. */
static void ss_answer_save(uint32_t slot)
{
    const char *why = ss_save(slot);
    if (why)
    {
        RP6502_LOG(sst, WARN, "save refused: %s", why);
        SS_INFO = SS_INFO_SAVE_REFUSED;
    }
}

/* A load of slot, from the OSD or a key: on its way when it checks out,
 * refused with a popup when not. */
static void ss_answer_load(uint32_t slot)
{
    uint32_t info = SS_INFO_LOAD_REFUSED;
    uint8_t upd = (uint8_t)MMIO_ROM_UPD;
    const char *why = ss_loading ? "a load is on its way"
                                 : ss_check(slot, &info);
    if (!why && ss_overtaken(upd))
        why = "a ROM landed";
    if (why)
    {
        RP6502_LOG(sst, WARN, "load refused: %s", why);
        SS_INFO = info;
    }
    else
    {
        ss_loading = true;
        ss_upd = upd;
    }
}

void ss_key(uint32_t slot, bool save)
{
    if (save)
        ss_key_save = (int8_t)(slot & 3u);
    else
        ss_key_load = (int8_t)(slot & 3u);
}

bool ss_task(void)
{
    if (ss_loading && ss_overtaken(ss_upd))
        ss_loading = false;
    uint32_t req = SS_REQ;
    if (req & SS_REQ_SAVE)
    {
        SS_REQ = SS_REQ_SAVE;
        ss_answer_save(SS_REQ_SAVE_SLOT(req));
    }
    if (ss_key_save >= 0)
    {
        uint32_t slot = (uint32_t)ss_key_save;
        ss_key_save = -1;
        ss_answer_save(slot);
    }
    if (req & SS_REQ_LOAD)
    {
        SS_REQ = SS_REQ_LOAD;
        ss_answer_load(SS_REQ_LOAD_SLOT(req));
    }
    if (ss_key_load >= 0)
    {
        uint32_t slot = (uint32_t)ss_key_load;
        ss_key_load = -1;
        ss_answer_load(slot);
    }
    if (!ss_loading)
        return false;
    if (sys_active())
    {
        sys_stop();
        return false;
    }
    return true;
}

void ss_load(void)
{
    ss_loading = false;
    state_hold();
    const char *why = sst_load_checked(SST_BLOB, 0);
    if (why)
        SS_INFO = SS_INFO_LOAD_REFUSED;
    state_loaded(why);
}
