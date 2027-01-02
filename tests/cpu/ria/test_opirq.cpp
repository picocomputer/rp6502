/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "mut.h"
#include "utest.h"

#include <string>

/* catches: a finished op that interrupts twice, not at all, or before the
 * 6502 is released, and a DROP that interrupts */
UTEST(opirq, each_finished_op_interrupts_once)
{
    mut_console_start();
    ASSERT_TRUE(mut_boot(OPIRQ_ROM));
    size_t len;
    const char *out = mut_console(&len);
    /* 300 taken, none bad, and no VSYNC taken twice. */
    ASSERT_NE(std::string(out, len).find("irq012C0000\r\n"), std::string::npos);
}

MUT_MAIN()
