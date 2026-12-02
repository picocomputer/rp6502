/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/aud/mix.h"
#include "core/aud/bel.h"
#include "emu_boot.h"

static float g_out[800 * 2];

static bool rendered_audio(int frames)
{
    for (int p = 0; p < frames; p++)
    {
        emu_frames(1);
        const int n = aud_render(g_out, 800);
        for (int i = 0; i < n * 2; i++)
            if (g_out[i] != 0.0f)
                return true;
    }
    return false;
}

UTEST(features, audio_disable)
{
    ASSERT_TRUE(emu_restart(TEST_FIXTURE));
    ASSERT_TRUE(aud_enabled());

    aud_set_enabled(false);
    ASSERT_FALSE(aud_enabled());

    bel_add(&bel_teletype);
    ASSERT_FALSE(rendered_audio(8));

    aud_set_enabled(true);
    emu_frames(60);
}

UTEST_MAIN_EMU()
