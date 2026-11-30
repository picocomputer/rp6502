/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "oem.h"
#include "core/str/oem.h"
#include "core/str/unicode.h"
#include "core/term/vterm.h"
#include "core/vga/vga.h"
#include "osal/dir.h"

/* The page in force is the terminal's, which the FONT row carries. The
 * page the filesystem was last given is carried here, so a load gives it
 * back before the rows that reopen files and directories by name. Zero is
 * none given yet, a locale's page that the tables do not carry. */
static uint16_t oem_fs_page;

static void oem_fs_put(sst_cursor_t *c, unsigned flags)
{
    (void)flags;
    sst_put_u16(c, oem_fs_page);
}

static bool oem_fs_get(sst_cursor_t *c, unsigned flags)
{
    (void)flags;
    uint16_t cp = sst_get_u16(c);
    if (!sst_ok(c))
        return false;
    if (cp != 0 && !unicode_has_page(cp))
        return sst_refuse(c, "unknown code page");
    oem_fs_page = cp;
    oem_fs_code_page(cp);
    return true;
}

#define OEM_FS_SST(X)                       \
    X(FN, oem_fs_put, oem_fs_get, 2, 1)     \
    X(IN_FN, oem_fs_page)
SST_TABLE(oem_fs, OEM_FS_SST)

uint16_t oem_get_code_page_run(void)
{
    return vterm_get_code_page();
}

size_t oem_from_utf8(const char *u8, char *dst, size_t dstsz)
{
    return unicode_from_utf8(u8, oem_get_code_page_run(), dst, dstsz);
}

bool oem_set_code_page_run(uint16_t cp)
{
    if (!unicode_has_page(cp))
        return false;
    vga_set_code_page(cp);
    oem_fs_page = cp;
    oem_fs_code_page(cp);
    return true;
}

void oem_restore_code_page(void)
{
    oem_set_code_page_run(437);
}

void oem_locale_changed(uint16_t cp)
{
    oem_set_code_page_run(cp);
}
