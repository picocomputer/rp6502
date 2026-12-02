/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "retro_fe.h"
#include "utest.h"

#include <string.h>

UTEST_STATE();

int main(int argc, const char *const argv[])
{
    fe_open();
    int rc = utest_main(argc, argv);
    fe_close();
    return rc;
}

UTEST(abi, what_a_frontend_reads_before_loading)
{
    ASSERT_EQ(fe.api_version(), (unsigned)RETRO_API_VERSION);
    ASSERT_EQ(fe.api_version(), 1u);

    struct retro_system_av_info av;
    fe.get_system_av_info(&av);
    ASSERT_EQ(av.geometry.max_width, 640u);
    ASSERT_EQ(av.geometry.max_height, 480u);
    ASSERT_EQ((int)av.timing.fps, 60);
    ASSERT_EQ((int)av.timing.sample_rate, 48000);

    ASSERT_EQ(av.geometry.base_width, 640u);
    ASSERT_EQ(av.geometry.base_height, 480u);
    ASSERT_EQ(av.geometry.aspect_ratio, 4.0f / 3.0f);
}

UTEST(abi, system_info_names_the_program_it_runs)
{
    struct retro_system_info info;
    fe.get_system_info(&info);
    ASSERT_TRUE(info.library_name && info.library_name[0]);
    ASSERT_TRUE(info.library_version && info.library_version[0]);
    ASSERT_TRUE(strncmp(info.library_version, "Version ", 8) != 0);
    ASSERT_TRUE(info.valid_extensions && strstr(info.valid_extensions, "rp6502"));
    ASSERT_TRUE(info.need_fullpath);
}

UTEST(abi, there_is_nothing_to_run_without_a_program)
{
    ASSERT_FALSE(fe.supports_no_game);
    ASSERT_FALSE(fe.load_game(NULL));
}

UTEST(abi, savestates_are_refused_until_a_program_stands)
{
    static char buf[1 << 20];
    ASSERT_LE(fe.serialize_size(), sizeof buf);
    ASSERT_FALSE(fe.serialize(buf, sizeof buf));
    ASSERT_FALSE(fe.unserialize(buf, sizeof buf));
}

UTEST(abi, the_memory_a_frontend_may_read)
{
    ASSERT_TRUE(fe.get_memory_data(RETRO_MEMORY_SYSTEM_RAM) != NULL);
    ASSERT_EQ(fe.get_memory_size(RETRO_MEMORY_SYSTEM_RAM), (size_t)0x10000);
    ASSERT_TRUE(fe.get_memory_data(RETRO_MEMORY_VIDEO_RAM) != NULL);
    ASSERT_EQ(fe.get_memory_size(RETRO_MEMORY_VIDEO_RAM), (size_t)0x10000);
    ASSERT_TRUE(fe.get_memory_data(RETRO_MEMORY_SAVE_RAM) == NULL);
    ASSERT_EQ(fe.get_memory_size(RETRO_MEMORY_SAVE_RAM), (size_t)0);
}

UTEST(abi, the_options_are_declared_before_anything_runs)
{
    ASSERT_TRUE(fe.options_declared);
    ASSERT_TRUE(fe.option_count > 0);
}
