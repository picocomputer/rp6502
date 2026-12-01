/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * filetest.rp6502 (tests/filetest) in the libretro core. A frontend has no
 * text channel, so the ROM's lines are read from the log it keeps in xram,
 * and written to filetest.log, which tests/filetest/run.py judges by the
 * table of the machine libretro.
 */

#include "filetest_judge.h"
#include "retro_fe.h"
#include "tb_spawn.h"
#include "utest.h"

#include <stdio.h>
#include <string.h>

UTEST_STATE();

int main(int argc, const char *const argv[])
{
    fe_open();
    int rc = utest_main(argc, argv);
    fe_close();
    return rc;
}

/* tests/filetest/filetest.py: LOG, LOG_END, STATUS. */
#define LOG 0x8000
#define LOG_END 0xFF00
#define STATUS 0xFF00
/* The ROM's run is a few frames; a minute of them is a hang. */
#define FRAMES_MAX 3600

UTEST(filetest, the_whole_save_drive_is_logged)
{
    /* SAVE: is <content>.sav in the save folder, made new for the run. */
    remove(TEST_SCRATCH "/filetest.sav");
    fe.have_save_dir = true;
    snprintf(fe.save_dir, sizeof fe.save_dir, "%s", TEST_SCRATCH);
    ASSERT_TRUE(fe_load(FILETEST_ROM));

    const uint8_t *xram = (const uint8_t *)fe.get_memory_data(RETRO_MEMORY_VIDEO_RAM);
    ASSERT_TRUE(xram != NULL);
    /* Xram starts with random bytes, so the status counts once the log
     * holds the ROM's first line. */
    int frames = 0;
    while ((memcmp(&xram[LOG], "FILETEST BEGIN", 14) || !xram[STATUS]) &&
           frames < FRAMES_MAX)
    {
        fe_run(1);
        frames++;
        xram = (const uint8_t *)fe.get_memory_data(RETRO_MEMORY_VIDEO_RAM);
    }

    /* The lines follow one another, and a NUL follows the last. */
    FILE *f = fopen(TEST_SCRATCH "/filetest.log", "wb");
    ASSERT_TRUE(f != NULL);
    fwrite(&xram[LOG], 1, strnlen((const char *)&xram[LOG], LOG_END - LOG), f);
    fclose(f);

    /* 2: waiting at AGAIN, every default target run. */
    uint8_t status = xram[STATUS];
    fe.unload_game();
    fe.have_save_dir = false;
    ASSERT_EQ(status, 2);
    static const char *const judge[] = {
        FILETEST_JUDGE, "--machine", "libretro",
        TEST_SCRATCH "/filetest.log", NULL};
    ASSERT_EQ(tb_spawn(judge), 0);
}
