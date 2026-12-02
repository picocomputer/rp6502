/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * exec.rp6502 writes 1 to XRAM $0000 when it starts with only argv[0], then
 * executes itself again with "Foo". The second run writes 2 and argv[1] from
 * $0001, so the six bytes show that both runs happened and that the argument
 * arrived. A game player, the libretro core, the Pocket and the MiSTer,
 * refuses every EXEC, so there the first run exits and the second never
 * writes its 2.
 */

#include "mut.h"
#include "utest.h"

#include <cstring>

#ifdef EXEC_REFUSED
UTEST(exec, a_game_player_refuses_it)
{
    ASSERT_TRUE(mut_boot(EXEC_ROM));
    uint8_t got[2];
    mut_xram(0, got, sizeof got);
    ASSERT_EQ(got[0], 1);
    ASSERT_NE(got[1], 2);
}
#else
UTEST(exec, reexecs_self_with_arg)
{
    ASSERT_TRUE(mut_boot(EXEC_ROM));
    static const uint8_t want[] = {1, 2, 'F', 'o', 'o', 0};
    uint8_t got[sizeof want];
    mut_xram(0, got, sizeof got);
    ASSERT_EQ(memcmp(got, want, sizeof want), 0);
}
#endif

MUT_MAIN()
