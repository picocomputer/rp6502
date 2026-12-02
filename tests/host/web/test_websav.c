/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* SAVE: in the web player, as save_mount mounts it for the page's one ROM,
 * on osal/emscripten/sav.c and the sectors of src/host/web/sav.js. Without
 * the page's db setting, SAVE: is an empty volume that refuses every write,
 * EACCES. With db, a write goes into the sectors the page stores. */

#include "osal/fat/save.h"
#include "osal/fat/fat.h"
#include "core/api/std.h"
#include "osal/fs.h"
#include <emscripten.h>
#include <string.h>
#include "utest.h"

/* The host's own .sav, as --save-file names it, so the test needs no file
 * system of the page's. */
const char *host_save_file(void)
{
    return "/roms/game.sav";
}

/* SAVE: mounted on a fresh store, with db set to db. */
static save_why_t mount(const char *db)
{
    save_unmount();
    EM_ASM({
        Module.rp6502.settings.db = UTF8ToString($0);
        Module.rp6502.sav = savSectors();
    }, db);
    return save_mount("/roms/game.rp6502");
}

static int sectors_held(void)
{
    return EM_ASM_INT({ return Module.rp6502.sav.map.size; });
}

UTEST(websav, without_db_save_is_empty_and_refuses_writes)
{
    ASSERT_EQ(mount(""), SAVE_MOUNTED);
    api_errno err = API_EIO;
    f_stat_t info;
    ASSERT_TRUE(fat_save_drive.opendir(0, "SAVE:/", &err));
    ASSERT_TRUE(fat_save_drive.readdir(0, &info, &err));
    ASSERT_EQ(info.fname[0], 0);
    ASSERT_TRUE(fat_save_drive.closedir(0, &err));
    ASSERT_TRUE(fat_save_drive.stat("SAVE:/", &info, &err));
    ASSERT_TRUE(fat_save_drive.chdir("SAVE:/", &err));
    uint32_t tot, fre;
    ASSERT_EQ(fat_save_drive.getfree("SAVE:", &tot, &fre, &err), STD_OK);
    ASSERT_EQ(fre, tot);

    err = API_EIO;
    ASSERT_EQ(fat_save_open("SAVE:/GAME.DAT", FS_WR | FS_CREAT | FS_TRUNC, &err), -1);
    ASSERT_EQ(err, API_EACCES);
    err = API_EIO;
    ASSERT_FALSE(fat_save_drive.mkdir("SAVE:/DIR", &err));
    ASSERT_EQ(err, API_EACCES);
    err = API_EIO;
    ASSERT_FALSE(fat_save_drive.setlabel("SAVE:GAME", &err));
    ASSERT_EQ(err, API_EACCES);
    ASSERT_EQ(sectors_held(), 0);
    save_unmount();
}

UTEST(websav, with_db_a_write_is_kept)
{
    ASSERT_EQ(mount("game"), SAVE_MOUNTED);
    api_errno err = API_EIO;
    int fd = fat_save_open("SAVE:/GAME.DAT", FS_WR | FS_CREAT | FS_TRUNC, &err);
    ASSERT_GE(fd, 0);
    uint32_t put = 0;
    ASSERT_EQ(fat_std_write(fd, "level 3", 7, &put, &err), STD_OK);
    ASSERT_EQ(put, 7u);
    ASSERT_EQ(fat_std_close(fd, &err), STD_OK);
    ASSERT_GT(sectors_held(), 0);
    f_stat_t info;
    ASSERT_TRUE(fat_save_drive.stat("SAVE:/GAME.DAT", &info, &err));
    ASSERT_EQ(info.fsize, 7u);
    save_unmount();
}

UTEST_MAIN()
