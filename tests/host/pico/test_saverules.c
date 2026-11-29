/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* core/api/save.c, the flat SAVE: folder that the Pico, the Pocket and the
 * MiSTer still have: one rule for a name everywhere, and one separator after
 * the colon dropped, before the machine's fs_save_open sees the name. */

#include "core/api/save.h"
#include "core/str/str.h"
#include "utest.h"
#include <string.h>

/* The strings save.c names, as core/str/str.c defines them. */
#define X(name, value) const char name[] = value;
#define XR(name, value) X(name, value)
#include "core/def/str_sys.def"
#undef X
#undef XR

static char opened[64];

int fs_save_open(const char *name, uint8_t flags, api_errno *err)
{
    (void)flags, (void)err;
    strcpy(opened, name);
    return 3;
}

static int open_save(const char *path, api_errno *err)
{
    opened[0] = 0;
    return save_std_open(path, 0x12, err);
}

UTEST(saverules, a_name_follows_one_rule_everywhere)
{
    static const char *const refused[] = {
        "SAVE:", "SAVE:/", "SAVE:..", "SAVE:../x", "SAVE:a/b", "SAVE:FS:/x",
        "SAVE:x.", "SAVE:a b", "SAVE:CON", "SAVE:con.txt", "SAVE:Com1",
        "SAVE:lpt9.sav", "SAVE:nnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnn"};
    for (size_t i = 0; i < sizeof refused / sizeof *refused; i++)
    {
        api_errno err = API_EIO;
        ASSERT_EQ(open_save(refused[i], &err), -1);
        ASSERT_EQ(err, API_EINVAL);
        ASSERT_STREQ(opened, "");
    }
    static const char *const taken[] = {
        "SAVE:fs_32_chars_long_name.0123456789", "SAVE:console.txt",
        "SAVE:hopper.X42", "SAVE:com0", "SAVE:lpt"};
    for (size_t i = 0; i < sizeof taken / sizeof *taken; i++)
    {
        api_errno err = API_EIO;
        ASSERT_EQ(open_save(taken[i], &err), 3);
        ASSERT_STREQ(opened, taken[i] + 5);
    }
}

UTEST(saverules, one_separator_and_any_case)
{
    api_errno err;
    ASSERT_TRUE(save_std_handles("save:x"));
    ASSERT_TRUE(save_std_handles("SAVE:"));
    ASSERT_FALSE(save_std_handles("SAV:x"));
    ASSERT_EQ(open_save("save:/hopper.hiscore", &err), 3);
    ASSERT_STREQ(opened, "hopper.hiscore");
    ASSERT_EQ(open_save("SAVE:\\hopper.hiscore", &err), 3);
    ASSERT_STREQ(opened, "hopper.hiscore");
}

UTEST_MAIN();
