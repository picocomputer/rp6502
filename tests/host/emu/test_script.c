/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "host/sokol/cli/script.h"
#include "core/hid/keyboard.h"
#include "core/hid/usage.h"
#include "core/rom/rom.h"
#include "emu_boot.h"
#include "host/host.h"
#include "core/com/manifold.h"
#include <string.h>
#include <unistd.h>
#include <stdio.h>

static bool load(const char *text)
{
    char path[512];
    snprintf(path, sizeof path, "%s/script.txt", TEST_SCRATCH);
    FILE *f = fopen(path, "w");
    if (!f)
        return false;
    fputs(text, f);
    fclose(f);
    return emu_restart(TEST_FIXTURE) && script_load(path, TEST_FIXTURE);
}

/* This loop matches the one in main.c, which runs one frame after each
 * script_task call that leaves the script running. */
static unsigned long run(void)
{
    unsigned long before = vga_frame_count();
    while (script_running())
    {
        script_task();
        if (script_running())
        {
            emu_frames(1);
            script_listen();
        }
    }
    return vga_frame_count() - before;
}

static unsigned long frames_for(const char *text)
{
    if (!load(text))
        return (unsigned long)-1;
    return run();
}

/* buf written to stdout, as a program's write reaches the console. */
static void put_stdout(const char *buf, size_t len)
{
    while (len)
    {
        const size_t n = manifold_write(STDOUT_FILENO, buf, len);
        buf += n;
        len -= n;
        manifold_flush();
    }
}

/* len bytes of c written to stdout. */
static void put_run(char c, size_t len)
{
    static char run_of[1024];
    memset(run_of, c, sizeof run_of);
    while (len)
    {
        const size_t n = len < sizeof run_of ? len : sizeof run_of;
        put_stdout(run_of, n);
        len -= n;
    }
}

UTEST(script, run_is_exact)
{
    ASSERT_EQ(frames_for("run 0\n"), 0ul);
    ASSERT_EQ(frames_for("run 1\n"), 1ul);
    ASSERT_EQ(frames_for("run\n"), 1ul);
    ASSERT_EQ(frames_for("run 37\n"), 37ul);
    ASSERT_EQ(frames_for("run 10\nrun 20\nrun 30\n"), 60ul);
}

/* catches: a capture that outgrows its buffer keeping the wrong end, or
 * starting partway through a character. Output no check has taken fills
 * the 64 KiB capture, and the next byte keeps the newest 4 KiB, which
 * would start on the middle byte of a box-drawing character (CP437 0xB3 is
 * three bytes of UTF-8), so it starts just after it. */
UTEST(script, a_full_capture_keeps_its_newest_whole_characters)
{
    ASSERT_TRUE(load("expect-not \"OLD\"\n"
                     "expect-not \"\\x94\"\n"
                     "expect-not \"\\x82\"\n"
                     "expect \"KEPTa\"\n"
                     "expect \"aNEW\"\n"));
    const size_t size = 65536, keep = 4096;
    const size_t edge = size - keep - 1; /* where the character starts */
    put_stdout("OLD", 3);
    put_run('a', edge - 3);
    put_stdout("\xB3KEPT", 5);
    put_run('a', size - (edge + 7));
    put_stdout("NEW", 3);
    ASSERT_EQ(run(), 0ul);
    ASSERT_EQ(script_exit_code(), 0);
}

UTEST(script, checks_are_free)
{
    ASSERT_EQ(frames_for("# nothing but a comment\n\n"), 0ul);
    ASSERT_EQ(frames_for("pad 0 connect\npad 0 press start\npad 0 disconnect\n"), 0ul);
    ASSERT_EQ(frames_for("run 5\npoke xram.uint8($0000) $A5\nexpect xram.uint8($0000) == $A5\nrun 5\n"), 10ul);
    ASSERT_EQ(frames_for("run 5\nstatus\nsys stop\nstatus\nrun 5\n"), 10ul);
    ASSERT_EQ(frames_for("seed 5\ndiscard\n"), 0ul);
}

/* A script has no keyboard, so its locks start off and only it changes
 * them. */
UTEST(script, locks_start_off)
{
    ASSERT_EQ(frames_for("expect lock num off\n"), 0ul);
    ASSERT_EQ(keyboard_get_locks(), 0);
    ASSERT_EQ(frames_for("lock num on\nlock scroll\nexpect lock num on\n"), 0ul);
    ASSERT_EQ(keyboard_get_locks(), KEYBOARD_LED_NUMLOCK | KEYBOARD_LED_SCROLLLOCK);
}

UTEST(script, budget_is_exact)
{
    ASSERT_EQ(frames_for("wait \"no program says this\" 5\n"), 5ul);
    ASSERT_EQ(frames_for("wait exit 7\n"), 7ul);
}

UTEST(script, waiting_on_memory_is_exact)
{
    ASSERT_EQ(frames_for("poke uint8($0200) $A5\nwait uint8($0200) == $A5 9\n"), 0ul);
    ASSERT_EQ(frames_for("poke uint8($0200) $00\nwait uint8($0200) == $A5 5\n"), 5ul);
}

UTEST(script, the_render_gate_keeps_the_count)
{
    ASSERT_EQ(frames_for("run 30\n"), 30ul);
    ASSERT_EQ(frames_for("run 10\npoke uint8($0200) $01\nrun 10\nrun 10\n"), 30ul);
}

UTEST(script, replies_cost_no_frames)
{
    ASSERT_EQ(frames_for("reply\nreply off\n"), 0ul);
    ASSERT_EQ(frames_for("reply\nrun 4\n"), 4ul);
}

/* With no window the clipboard is one the emulator keeps, which a script
 * sets and checks whole, at no cost in frames. */
UTEST(script, the_clipboard_reads_back)
{
    ASSERT_EQ(frames_for("clip set \"one\\ttwo\"\n"
                         "expect clip \"one\\ttwo\"\n"
                         "expect-not clip \"one\"\n"),
              0ul);
    ASSERT_EQ(script_exit_code(), 0);
    ASSERT_STREQ(host_clipboard_get(), "one\ttwo");
    ASSERT_EQ(frames_for("expect clip \"two\"\n"), 0ul);
    ASSERT_NE(script_exit_code(), 0);
}

UTEST_MAIN_EMU();
