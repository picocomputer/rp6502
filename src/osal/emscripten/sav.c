/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The backing of SAVE:'s block device (osal/fat/sav.h) in a browser: the
 * sectors of the page's one ROM's .sav, which page.js keeps in RAM and, with
 * the page's db setting, in IndexedDB, one record a sector. A sector that is
 * not there reads as zeros, so a freed one is dropped. The page holds its
 * database under a lock, so no second player has the volume while this one
 * does. See page.js.
 */

#include "osal/fat/save.h"
#include <emscripten.h>

/* The sectors held, up to the last one. */
EM_JS(uint32_t, sav_js_sectors, (void), { return Module.rp6502.sav.sectors(); });
EM_JS(void, sav_js_read, (uint32_t off, void *buf, uint32_t len),
      { Module.rp6502.sav.read(off, buf, len); });
/* 0 once a store has failed. */
EM_JS(int, sav_js_write, (uint32_t off, const void *buf, uint32_t len),
      { return Module.rp6502.sav.write(off, buf, len); });
EM_JS(int, sav_js_ok, (void), { return Module.rp6502.sav.ok(); });
EM_JS(void, sav_js_trim, (uint32_t first, uint32_t last),
      { Module.rp6502.sav.trim(first, last); });
EM_JS(void, sav_js_flush, (void), { Module.rp6502.sav.flush(); });

/* The page plays one ROM, and its sectors are that ROM's .sav. */
bool sav_back_attach(const char *rom)
{
    (void)rom;
    return true;
}

void sav_back_detach(void)
{
}

/* The page's lock has kept other players off the sectors since before the
 * machine started. */
sav_back_t sav_back_open(void)
{
    return sav_js_sectors() ? SAV_BACK_OPEN : SAV_BACK_ABSENT;
}

bool sav_back_create(void)
{
    return true;
}

/* A template that did not go in failed with a store, which no removal
 * mends. */
void sav_back_remove(void)
{
}

int32_t sav_back_size(void)
{
    return (int32_t)(sav_js_sectors() * SAV_SECTOR_SIZE);
}

bool sav_back_read(uint32_t off, void *buf, uint32_t len)
{
    sav_js_read(off, buf, len);
    return true;
}

/* A store that failed fails every write after it, and the sync, since
 * what the program wrote is not kept. */
bool sav_back_write(uint32_t off, const void *buf, uint32_t len)
{
    return sav_js_write(off, buf, len) != 0;
}

/* The page stores what changed after each script that changed it; a sync
 * stores it at once. */
bool sav_back_sync(void)
{
    sav_js_flush();
    return sav_js_ok() != 0;
}

void sav_back_trim(LBA_t first, LBA_t last)
{
    sav_js_trim((uint32_t)first, (uint32_t)last);
}
