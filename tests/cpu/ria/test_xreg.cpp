/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "mut.h"
#include "utest.h"
#include "xreg_prog.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

UTEST(xreg, dispatch_and_attributes)
{
    std::vector<uint8_t> rom;
    xreg_rom(rom);
    const char *path = TEST_SCRATCH "/test_xreg.rp6502";
    ASSERT_TRUE(tb_rom_write(path, rom));

    mut_console_start();
    ASSERT_TRUE(mut_boot(path));

    size_t len;
    const char *out = mut_console(&len);
    if (getenv("RP6502_BLESS_CRC"))
        for (size_t i = 0; i < len; i++)
            fprintf(stderr, i % 12 == 0 ? "\n        0x%02X," : " 0x%02X,",
                    (unsigned char)out[i]);
    ASSERT_EQ(len, sizeof xreg_console);
    ASSERT_EQ(memcmp(out, xreg_console, sizeof xreg_console), 0);
}

MUT_MAIN()
