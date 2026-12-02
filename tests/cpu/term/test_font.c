/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/sys/sys.h"

#include "utest.h"

#include <stdio.h>

#include "core/term/color.h"
#include "core/term/font.h"

#include "font_tables.h"
#include "color_tables.h"


/* Whether font.c's tables are the i-th code page's: the generated ones,
 * with that page's own glyphs in the first table's high half. */
static bool tables_hold(int i)
{
    for (size_t at = 0; at < sizeof(font16); at++)
    {
        const size_t row = at / 256 % 16, code = at % 256;
        const uint8_t want = at < FONT_OTHER(16) && code >= 128
                                 ? FONT16_HI[i][row * 128 + code - 128]
                                 : FONT16[at];
        if (font16[at] != want)
            return false;
    }
    for (size_t at = 0; at < sizeof(font8); at++)
    {
        const size_t row = at / 256 % 8, code = at % 256;
        const uint8_t want = at < FONT_OTHER(8) && code >= 128
                                 ? FONT8_HI[i][row * 128 + code - 128]
                                 : FONT8[at];
        if (font8[at] != want)
            return false;
    }
    return true;
}

/* font_init gives 437, and each code page, loaded, its own glyphs.
 * catches: a code page arm that serves another page's glyphs. */
UTEST(font, generated_rom_matches_every_code_page)
{
    font_init();
    int cp437 = -1;
    for (int i = 0; i < FONT_PAGE_COUNT; i++)
        if (FONT_PAGES[i] == 437)
            cp437 = i;
    ASSERT_GE(cp437, 0);
    ASSERT_TRUE(tables_hold(cp437));
    for (int i = 0; i < FONT_PAGE_COUNT; i++)
    {
        static char label[16];
        snprintf(label, sizeof label, "%u", FONT_PAGES[i]);
        font_load_code_page(FONT_PAGES[i]);
        ASSERT_TRUE_MSG(tables_hold(i), label);
        EXPECT_EQ(FONT_PAGES[i], font_code_page_of(FONT_PAGES[i]));
    }
}

UTEST(font, generated_palettes_match_color_c)
{
    for (int i = 0; i < 2; i++)
        ASSERT_EQ(COLOR_2[i], color_2[i]);
    for (int i = 0; i < 256; i++)
        ASSERT_EQ(COLOR_256[i], color_256[i]);
}

UTEST_STATE();

int main(int argc, const char *const argv[])
{
    sys_init();
    return utest_main(argc, argv);
}
