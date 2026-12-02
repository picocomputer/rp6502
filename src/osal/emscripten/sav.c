/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The backing of SAVE:'s block device (osal/fat/sav.h) in a browser: the
 * sectors of the page's one ROM's .sav, which the page keeps in the
 * IndexedDB database its db setting names, one record a sector, and in RAM
 * while the machine runs (sav.js). A sector that is not there reads as
 * zeros, so the sectors the volume frees are dropped. The page starts the
 * machine only once it has read the database whole under a lock that keeps
 * other players off it, so the database is there to take a new .sav, and no
 * other player has the volume while this one does. A page without db keeps
 * no saves, so its SAVE: is the empty volume, write-protected. The page
 * plays one ROM, so the path names nothing here. See page.js.
 */

#include "osal/fat/sav.h"
#include "osal/fat/save.h"
#include <emscripten.h>

/* Whether the page keeps saves: it has the db setting. */
EM_JS(int, sav_js_keeps, (void), { return !!Module.rp6502.settings.db; });
/* The sectors held, up to the last one. */
EM_JS(uint32_t, sav_js_sectors, (void), { return Module.rp6502.sav.top; });
EM_JS(void, sav_js_read, (uint32_t off, void *buf, uint32_t len),
      { Module.rp6502.sav.read(off, buf, len); });
/* 0 once a store has failed. */
EM_JS(int, sav_js_write, (uint32_t off, const void *buf, uint32_t len),
      { return Module.rp6502.sav.write(off, buf, len); });
/* A sav_kept_t: 0 kept, 1 still being stored, 2 lost. */
EM_JS(int, sav_js_kept, (void), { return Module.rp6502.sav.kept(); });
EM_JS(void, sav_js_truncate, (uint32_t sectors),
      { Module.rp6502.sav.truncate(sectors); });
EM_JS(void, sav_js_drop, (uint32_t first, uint32_t count),
      { Module.rp6502.sav.drop(first, count); });
EM_JS(void, sav_js_template, (uint32_t lba, const void *data, uint32_t len),
      { Module.rp6502.template(lba, HEAPU8.slice(data, data + len)); });

/* What the page's half of a player (page.js) asks of this module, which it
 * runs too, with no machine. */

/* The empty volume, sector by sector through sav_js_template, which the
 * page downloads as the .sav before the program has written to SAVE:. */
EMSCRIPTEN_KEEPALIVE void sav_web_template(void)
{
    for (uint8_t i = 0; i < sav_template_count; i++)
        sav_js_template(sav_template[i].lba, sav_template[i].data, sav_template[i].len);
}

/* The name of rom's .sav, which the page gives a downloaded one, by the
 * rule that names every .sav. Empty for a name the rule refuses. page.js
 * passes and reads the strings with these helpers. */
EM_JS_DEPS(sav_web, "$withStackSave,$stringToUTF8OnStack,$UTF8ToString");
EMSCRIPTEN_KEEPALIVE const char *sav_web_name(const char *rom)
{
    static char name[SAVE_FILE_MAX];
    return save_file_in(name, sizeof name, "", rom) ? name : "";
}

/* The page's lock has kept other players off the sectors since before the
 * machine started, and a create has nothing to make. */
sav_back_t sav_back_open(const char *path, bool create, uint32_t *size)
{
    (void)path;
    if (!sav_js_keeps())
        return SAV_BACK_NOWHERE;
    uint32_t sectors = sav_js_sectors();
    if (!sectors && !create)
        return SAV_BACK_ABSENT;
    if (sectors && create)
        return SAV_BACK_HELD;
    *size = sectors * SAV_SECTOR_SIZE;
    return SAV_BACK_OPEN;
}

/* The page started the machine only with somewhere to keep the sectors. */
sav_back_t sav_back_creatable(const char *path)
{
    (void)path;
    return SAV_BACK_ABSENT;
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

/* The page stores what changed once the script that changed it is done, in
 * the background, so a sync has started it already, and sav_back_kept says
 * when it is done. */
bool sav_back_sync(void)
{
    return sav_js_kept() != SAV_LOST;
}

sav_kept_t sav_back_kept(void)
{
    return (sav_kept_t)sav_js_kept();
}

bool sav_back_truncate(uint32_t size)
{
    sav_js_truncate((size + SAV_SECTOR_SIZE - 1) / SAV_SECTOR_SIZE);
    return true;
}

/* The sectors the volume freed leave the page's store, as those past its
 * end do. */
void sav_back_drop(uint32_t off, uint32_t len)
{
    sav_js_drop(off / SAV_SECTOR_SIZE, len / SAV_SECTOR_SIZE);
}

void sav_back_close(void)
{
}

/* A first write that did not all go in failed with a store, and the sectors
 * it left are dropped. */
void sav_back_remove(void)
{
    sav_js_truncate(0);
}
