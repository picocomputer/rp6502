/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The Pocket's file commands on the whole core, test_pocket's machine:
 * each case loads its program into the machine booted once, on the card
 * tb_pocket.h serves.
 */

#include "tb_asm.h"
#include "tb_pocket.h"
#include "tb_rom.h"
#include "utest.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

/* What every .sav the backing leaves holds to (src/host/pocket/sw/sav.c):
 * none of the bytes a resize added is left as the card had them. */
static void sav_check(int *utest_result, tb_apfcard &card)
{
    ASSERT_GT(card.files[TB_POCKET_SAV_PATH].size(), 0u);
    ASSERT_EQ(card.stale_bytes(TB_POCKET_SAV_PATH), (size_t)0);
}

/* Steps until the soft CPU's stream, the one the link port carries,
 * holds want at or past from, which a program's stdout goes to. */
static bool said(const std::string &want, long steps, size_t from = 0)
{
    for (long i = 0; i < steps && tb.rv.find(want, from) == std::string::npos;
         i++)
        step();
    if (tb.rv.find(want, from) != std::string::npos)
        return true;
    fprintf(stderr, "stream: [%s] opens=%d reads=%d writes=%d\n",
            tb.rv.c_str(), tb.card.opens, tb.card.reads, tb.card.writes);
    return false;
}

/* The frames the first write to SAVE: may take to fail on a card without
 * the folder: two host commands, each well inside a frame, where the wait
 * for pocket_file's timeout is about 100. */
#define REFUSED_FRAMES 2

/* storage.rp6502 (tests/host/fpga/storage.py) on a card without the
 * /Saves folder: its first write to SAVE: fails promptly with EIO, and
 * once the folder is there it makes the .sav and every file call, a file
 * of many chunks written and read back among them, goes through. It
 * removes what it made at its end, which cuts the .sav back, and the host
 * saw one Get File, the start's, and no command it does not know.
 * catches: a file call, a chunk or a missing folder that fs.c,
 * pocket_file or the bridge mishandles, which test_psav's C cannot see. */
UTEST(pfile, every_file_call_reaches_the_card)
{
    std::vector<uint8_t> rom = read_file(STORAGE_ROM);
    ASSERT_GT(rom.size(), 0u);
    static const char *const saves[] = {"/Saves", "/Saves/rp6502",
                                        "/Saves/rp6502/common"};
    for (const char *d : saves)
        tb.card.dirs.erase(d);
    hot_load(rom);
    ASSERT_TRUE(said("STORAGE save.refused EIO frames=", 40000000L));
    for (const char *d : saves)
        tb.card.dirs.insert(d);
    size_t at = tb.rv.find("frames=") + 7;
    ASSERT_LE(atoi(tb.rv.c_str() + at), REFUSED_FRAMES);
    ASSERT_TRUE(said("STORAGE DONE", 120000000L));
    ASSERT_TRUE(said("\n", 4000000L, tb.rv.find("STORAGE DONE")));
    if (tb.rv.find(" fail=0 skip=0") == std::string::npos)
        fprintf(stderr, "stream: [%s]\n", tb.rv.c_str());
    ASSERT_TRUE(tb.rv.find(" fail=0 skip=0") != std::string::npos);
    sav_check(utest_result, tb.card);
    ASSERT_EQ(tb.card.getfiles, 1);
    ASSERT_EQ(tb.card.stray, 0);
}

/* argv[0] is the ROM's ":name" on the null drive, which the start's Get
 * File gave, and pocket_file's wrote_flag, which crosses from clk_74a, is
 * set when every Get File is answered. */
UTEST(pfile, the_get_file_names_the_program)
{
    std::vector<uint8_t> rom = read_file(ARGV_ROM);
    ASSERT_GT(rom.size(), 0u);
    hot_load(rom);

    for (long i = 0; i < 60000000L && tb.console.find("]") == std::string::npos;
         i++)
        step();

    if (tb.console.find(":test.rp6502|") == std::string::npos
        || tb.getfile_wrote != tb.getfile_seen)
        fprintf(stderr, "seen=%d wrote=%d console=[%s]\n", tb.getfile_seen,
                tb.getfile_wrote, tb.console.c_str());
    ASSERT_TRUE(tb.console.find(":test.rp6502|") != std::string::npos);
    ASSERT_GE(tb.getfile_seen, 1);
    ASSERT_EQ(tb.getfile_wrote, tb.getfile_seen);
}

#define PFILE_FD 0x0200

static void pfile_fd_call(tb_asm &p, uint8_t op)
{
    p.lda_abs(PFILE_FD);
    p.sta(TB_API_A);
    p.call(op);
}

/* The ROM writes old! at the start of a file and new! at TWICE_AT, then
 * reads four bytes at the start, four at TWICE_AT, and the first four
 * again. Every read of a sector has the host fill the .sav's window from
 * its start, so the three reads are of the same four bytes of the SDRAM
 * with a host write between them. */
#define TWICE_AT 0x2000u

static std::vector<uint8_t> twice_rom(void)
{
    tb_asm p;
    p.push_str("twice.dat");
    p.store(TB_API_A, 0x02 | 0x10 | 0x20); /* O_WRONLY | O_CREAT | O_TRUNC */
    p.call(0x14);                           /* OP_OPEN */
    p.sta(PFILE_FD);
    for (const char *c = "!dlo"; *c; c++)
        p.push((uint8_t)*c);
    pfile_fd_call(p, 0x18); /* OP_WRITE_XSTACK */
    p.pushl(TWICE_AT);
    p.push(2);              /* SEEK_SET in cc65's numbering */
    pfile_fd_call(p, 0x1A); /* OP_LSEEK */
    for (const char *c = "!wen"; *c; c++)
        p.push((uint8_t)*c);
    pfile_fd_call(p, 0x18); /* OP_WRITE_XSTACK */
    pfile_fd_call(p, 0x15); /* OP_CLOSE */
    p.push_str("twice.dat");
    p.store(TB_API_A, 0x01); /* O_RDONLY */
    p.call(0x14);            /* OP_OPEN */
    p.sta(PFILE_FD);
    for (int pass = 0; pass < 3; pass++)
    {
        if (pass)
        {
            p.pushl(pass == 1 ? TWICE_AT : 0);
            p.push(2);              /* SEEK_SET in cc65's numbering */
            pfile_fd_call(p, 0x1A); /* OP_LSEEK */
        }
        p.pushw(4);
        pfile_fd_call(p, 0x16); /* OP_READ_XSTACK */
        for (int i = 0; i < 4; i++)
        {
            p.lda_abs(TB_XSTACK);
            p.putc_a();
        }
    }
    for (const char *c = "\r\n"; *c; c++)
    {
        p.lda((uint8_t)*c);
        p.putc_a();
    }
    p.stp();
    return tb_rom_image(TB_ORG, p.b);
}

/* The look-ahead holds the line of the first read when the host writes
 * the window again. The write throws the line away, so the second read
 * is of the bytes the host just wrote. */
UTEST(pfile, a_window_filled_again_is_read_again)
{
    hot_load(twice_rom());
    for (long i = 0; i < 40000000L && tb.console.find('\n') == std::string::npos;
         i++)
        step();
    if (tb.console != "old!new!old!\r\n")
        fprintf(stderr, "console: [%s] opens=%d reads=%d\n",
                tb.console.c_str(), tb.card.opens, tb.card.reads);
    ASSERT_TRUE(tb.console == "old!new!old!\r\n");
}
