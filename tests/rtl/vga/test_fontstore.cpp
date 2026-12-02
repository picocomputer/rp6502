/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "Vwiring.h"
#include "Vwiring___024root.h"

extern "C"
{
#include "core/sys/sys.h"
}
#include "tb_asm.h"
#include "tb_machine.h"
#include "tb_rom.h"
#include "utest.h"

extern "C" {
#include "core/term/font.h"
}

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static Vwiring *dut;

/* Code page cp asked for with the code page call, whose answer is the page
 * in force; then, through the attribute, each of sets, and the page read
 * back. Every answer is printed. */
static std::vector<uint8_t> rom_code_pages(const std::vector<uint16_t> &calls,
                                           const std::vector<uint16_t> &sets)
{
    const uint8_t ATTR_CODE_PAGE = 0x02;
    tb_asm a;
    for (uint16_t cp : calls)
    {
        a.store(TB_API_A, (uint8_t)cp);
        a.store(TB_API_X, (uint8_t)(cp >> 8));
        a.call(0x03);
        a.put_ax();
    }
    for (uint16_t cp : sets)
    {
        a.pushl(cp);
        a.call_a(0x0B, ATTR_CODE_PAGE);
        a.put_ax();
    }
    a.call_a(0x0A, ATTR_CODE_PAGE);
    a.put_ax();
    a.stp();
    return tb_rom_image(TB_ORG, a.b);
}

template <typename Face>
static uint8_t face_byte(Face &face, size_t at)
{
    return (uint8_t)(face[at / 4] >> (8 * (at % 4)));
}

static uint16_t reported(const std::string &out, size_t at)
{
    return (uint16_t)((uint8_t)out[at] | ((uint8_t)out[at + 1] << 8));
}

/* The font store holds what font.c makes for code page cp. */
static void store_holds(int *utest_result, uint16_t cp)
{
    font_init();
    font_set_code_page(cp);
    auto *r = dut->rootp;
    for (size_t i = 0; i < sizeof(font16); i++)
        ASSERT_EQ(face_byte(r->wiring__DOT__vga__DOT__font__DOT__f16, i), font16[i]);
    for (size_t i = 0; i < sizeof(font8); i++)
        ASSERT_EQ(face_byte(r->wiring__DOT__vga__DOT__font__DOT__f8, i), font8[i]);
}

/* The boot image is code page 437, and the attribute reads it back. */
UTEST(fontstore, boot_image_matches_font_init)
{
    std::string out;
    ASSERT_TRUE(tb_boot(dut, rom_code_pages({}, {}), &out));
    ASSERT_EQ(out.size(), (size_t)2);
    ASSERT_EQ(reported(out, 0), (uint16_t)437);
    store_holds(utest_result, 437);
}

/* Code page 866, set with the call and again through the attribute, stays
 * in force through the call for 999 and the attribute's set of 1252,
 * pages the fonts do not have. */
UTEST(fontstore, a_code_page_set_stays_through_unknown_ones)
{
    std::string out;
    ASSERT_TRUE(tb_boot(dut, rom_code_pages({866, 999}, {866, 1252}), &out));
    ASSERT_EQ(out.size(), (size_t)10);
    ASSERT_EQ(reported(out, 0), (uint16_t)866);
    ASSERT_EQ(reported(out, 2), (uint16_t)866);
    ASSERT_EQ(reported(out, 4), (uint16_t)0);
    ASSERT_EQ(reported(out, 6), (uint16_t)0xFFFF);
    ASSERT_EQ(reported(out, 8), (uint16_t)866);
    store_holds(utest_result, 866);
}

UTEST_STATE();

int main(int argc, const char *const argv[])
{
    sys_init();
    dut = new Vwiring;
    int rc = utest_main(argc, argv);
    tb_free(dut);
    return rc;
}
