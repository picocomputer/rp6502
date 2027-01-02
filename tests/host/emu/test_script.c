/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "host/sokol/cli/script.h"
#include "host/sokol/cli/place.h"
#include "core/hid/keyboard.h"
#include "core/hid/usage.h"
#include "core/dap/dbg.h"
#include "core/dap/program.h"
#include "core/rom/rom.h"
#include "emu_boot.h"
#include "host/host.h"
#include "core/com/manifold.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdio.h>

static bool load(const char *text)
{
    static char path[512]; /* script.c keeps it */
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
        if (script_running() && vga_run_frame())
            script_frame();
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
    ASSERT_EQ(frames_for("run 1\n"), 1ul);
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
    ASSERT_TRUE(load("expect \"OLD\" not in stdout\n"
                     "expect stdout[0] == \"K\"\n"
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
    ASSERT_EQ(frames_for("gamepad[0].connected = 1\ngamepad[0].start = 1\ngamepad[0].connected = 0\n"), 0ul);
    ASSERT_EQ(frames_for("run 5\nval(XRAM, uint8) = $A5\nexpect val(XRAM+$0000, uint8) == $A5\nrun 5\n"), 10ul);
    ASSERT_EQ(frames_for("run 5\nexpect status.running\nstop\nexpect not status.running\nrun 5\n"), 10ul);
    ASSERT_EQ(frames_for("status.seed = 5\nstdout = \"\"\nexpect status.seed == 5\n"), 0ul);
    ASSERT_EQ(script_exit_code(), 0);
}

/* A script has no keyboard, so its locks start off and only it changes
 * them. */
UTEST(script, locks_start_off)
{
    ASSERT_EQ(frames_for("expect not keyboard.num\n"), 0ul);
    ASSERT_EQ(keyboard_get_locks(), 0);
    ASSERT_EQ(frames_for("keyboard.num = 1\nkeyboard.scroll = 1\nexpect keyboard.num\n"), 0ul);
    ASSERT_EQ(keyboard_get_locks(), KEYBOARD_LED_NUMLOCK | KEYBOARD_LED_SCROLLLOCK);
}

UTEST(script, budget_is_exact)
{
    ASSERT_EQ(frames_for("wait \"no program says this\" within 5\n"), 5ul);
    ASSERT_EQ(frames_for("wait not status.running within 7\n"), 7ul);
    ASSERT_EQ(frames_for("wait 0\n"), 600ul);
    ASSERT_EQ(frames_for("run to $FE00 within 4\n"), 4ul);
    ASSERT_NE(script_exit_code(), 0);
}

UTEST(script, waiting_on_memory_is_exact)
{
    ASSERT_EQ(frames_for("val($0200, uint8) = $A5\nwait val($0200, uint8) == $A5 within 9\n"), 0ul);
    ASSERT_EQ(frames_for("val($0200, uint8) = $00\nwait val($0200, uint8) == $A5 within 5\n"), 5ul);
}

UTEST(script, the_render_gate_keeps_the_count)
{
    ASSERT_EQ(frames_for("run 30\n"), 30ul);
    ASSERT_EQ(frames_for("run 10\nval($0200, uint8) = $01\nrun 10\nrun 10\n"), 30ul);
}

/* catches: a line that is cut where a buffer ends. */
UTEST(script, a_line_has_any_length)
{
    static char text[32768] = "val($8000, uint8 * 4096) = [0";
    for (int i = 1; i < 4096; i++)
        snprintf(text + strlen(text), 8, ", %d", i & 0xFF);
    strcat(text, "]\nexpect val($8FFF, uint8) == 255 and val($8800, uint8 * 3) == [0, 1, 2]\n");
    ASSERT_EQ(frames_for(text), 0ul);
    ASSERT_EQ(script_exit_code(), 0);
}

/* With no window the clipboard is one the emulator keeps, which a script
 * sets and checks whole, at no cost in frames. */
UTEST(script, the_clipboard_reads_back)
{
    ASSERT_EQ(frames_for("clipboard = \"one\\ttwo\"\n"
                         "expect clipboard == \"one\\ttwo\"\n"
                         "expect clipboard != \"one\"\n"),
              0ul);
    ASSERT_EQ(script_exit_code(), 0);
    ASSERT_STREQ(host_clipboard_get(), "one\ttwo");
    ASSERT_EQ(frames_for("expect clipboard == \"two\"\n"), 0ul);
    ASSERT_NE(script_exit_code(), 0);
}

/* ---- lines from a debugger, with routines.asm ---- */

static char answers[1024]; /* each on a line, a failure after a ! */
static void answer(void *user, bool ok, const char *text)
{
    (void)user;
    snprintf(answers + strlen(answers), sizeof answers - strlen(answers), "%s%s\n", ok ? "" : "!", text ? text : "-");
}

static int reported;
static uint16_t reported_at;
static void on_stopped(int reason, uint16_t pc)
{
    (void)reason;
    reported++;
    reported_at = pc;
}

/* One turn of the loop of run.c. */
static void turn(void)
{
    script_task();
    if (vga_run_frame())
        script_frame();
}

/* The answers to the lines, after as many frames as they need. */
static const char *ask(const char *const *lines, int most, unsigned long *frames)
{
    const unsigned long before = vga_frame_count();
    size_t want = 0;
    answers[0] = 0;
    for (; *lines; lines++, want++)
        script_line(*lines, answer, NULL);
    for (int i = 0; i < most; i++)
    {
        size_t got = 0;
        script_task();
        for (const char *s = answers; (s = strchr(s, '\n')); s++)
            got++;
        if (got == want)
            break;
        if (vga_run_frame())
            script_frame();
    }
    if (frames)
        *frames = vga_frame_count() - before;
    return answers;
}
#define ASK(...) ask((const char *const[]){__VA_ARGS__, NULL}, 1000, NULL)

static uint16_t address(const char *name)
{
    program_value_t v;
    char why[128];
    return program_look_up(name, strlen(name), &v, why, sizeof why) ? (uint16_t)v.value : 0;
}

/* A session of the debugger, with the machine free or held. */
static bool session(bool held)
{
    if (!emu_restart(TEST_ROUTINES) || !program_open_beside(TEST_ROUTINES))
        return false;
    dbg_set_active(true);
    dbg_set_stopped_cb(on_stopped);
    dbg_clear_breakpoints();
    dbg_continue();
    script_open();
    turn();
    if (held)
    {
        dbg_add_breakpoint(address("main"));
        while (!dbg_is_stopped())
            turn();
        dbg_clear_breakpoints();
    }
    reported = 0;
    return true;
}

UTEST(debugger, a_free_machine_goes_on)
{
    ASSERT_TRUE(session(false));
    unsigned long frames;
    ask((const char *const[]){"1 + 2", "val(turns) == val(turns)", "", "# nothing", "\"a\\n\"", "nope", "val(deep) = 9",
                              "val(deep)", "steps", "main", "(1, None)", NULL}, 1, &frames);
    char want[256];
    snprintf(want, sizeof want, "3\nTrue\n-\n-\n\"a\\n\"\n!symbol 'nope' is not defined\n-\n9\nSymbol(name=\"steps\", address=0x%04X, value=int8([-1, 0, 127]))\n"
             "Symbol(name=\"main\", address=0x%04X)\n(1, None)\n", address("steps"), address("main"));
    ASSERT_STREQ(answers, want);
    ASSERT_EQ(frames, 0ul);
    ASSERT_STREQ(ASK("status.a = 5", "status.running", "expect 0", "run nope", "wait nope", "wait -\"a\"", "input \"a\""),
                 "-\nTrue\n!expected 0, got 0\n!symbol 'nope' is not defined\n!symbol 'nope' is not defined\n"
                 "!bad operand type for unary -: 'str'\n-\n");
    ASSERT_FALSE(dbg_is_stopped());
    ASSERT_EQ(reported, 0);
    const unsigned long before = vga_frame_count();
    turn();
    turn();
    ASSERT_EQ(vga_frame_count() - before, 2ul);
}

/* catches: a line that is there to run the program, and lets it get away before anyone
 * can look at it. */
UTEST(debugger, what_runs_a_free_machine_holds_it)
{
    static const struct
    {
        const char *line, *look, *want;
    } cases[] = {
        {"run 3", "1", "-\n1\n"},
        {"run to second", "status.pc == second", "-\nTrue\n"},
        {"call twice 4", "status.a", "-\n8\n"},
        {"call twice 4 within 9", "status.a", "-\n8\n"},
        {"call forever within 2", "1", "!call forever timed out after 2 frames at $"},
        {"wait 1", "1", "-\n1\n"},
        {"wait 0 within 2", "1", "!wait 0 timed out after 2 frames, got 0\n1\n"},
        {"wav \"" TEST_SCRATCH "/held.wav\" 2", "1", "-\n1\n"},
    };
    ASSERT_TRUE(session(false));
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++)
    {
        ASSERT_FALSE(dbg_is_stopped());
        reported = 0;
        const char *got = ASK(cases[i].line, cases[i].look);
        ASSERT_STRNEQ(got, cases[i].want, strlen(cases[i].want));
        ASSERT_TRUE(dbg_is_stopped());
        ASSERT_EQ(reported, 1);
        dbg_continue();
        turn();
    }
}

UTEST(debugger, a_held_machine_is_held_again)
{
    ASSERT_TRUE(session(true));
    const uint16_t main_at = address("main"), second = address("second");
    ASSERT_EQ(dbg_stop_pc(), main_at);
    /* What needs no frame leaves it where it is. */
    ASSERT_STREQ(ASK("status.pc == main", "expect 1", "wait 1", "val(deep) = 1"), "True\n-\n-\n-\n");
    ASSERT_EQ(reported, 0);
    ASSERT_STREQ(ASK("run 2"), "-\n");
    ASSERT_TRUE(dbg_is_stopped());
    ASSERT_EQ(reported, 1);
    ASSERT_STREQ(ASK("run to main", "status.pc == main"), "-\nTrue\n");
    ASSERT_EQ(reported, 2);
    ASSERT_EQ(reported_at, main_at);
    /* The routine's registers are there until the program goes on, also when it is
     * the debugger that lets it. */
    dbg_add_breakpoint(main_at);
    ASSERT_STREQ(ASK("call twice 21 1 9", "status.a", "status.pc == main"), "-\n42\nTrue\n");
    ASSERT_EQ(reported, 3);
    dbg_clear_breakpoints();
    dbg_add_breakpoint(second);
    dbg_continue();
    turn();
    ASSERT_TRUE(dbg_is_stopped());
    ASSERT_STREQ(ASK("status.a == $5A and status.pc == second"), "True\n");
    /* A failure holds it too. */
    dbg_clear_breakpoints();
    reported = 0;
    ASSERT_STREQ(ASK("wait 0 within 3"), "!wait 0 timed out after 3 frames, got 0\n");
    ASSERT_TRUE(dbg_is_stopped());
    ASSERT_EQ(reported, 1);
    ASSERT_STREQ(ASK("status.a = 3", "status.a", "status.pc = reset", "status.pc == reset"), "-\n3\n-\nTrue\n");
    ASSERT_EQ(dbg_stop_pc(), address("reset"));
}

/* catches: a wait that goes on for ever where a breakpoint of the user stopped it. */
UTEST(debugger, a_stop_of_the_user_ends_a_line)
{
    ASSERT_TRUE(session(false));
    char want[64];
    dbg_add_breakpoint(address("second"));
    snprintf(want, sizeof want, "!the program stopped at $%04X\n", address("second"));
    ASSERT_STREQ(ASK("run to never within 9"), "!symbol 'never' is not defined\n");
    ASSERT_STREQ(ASK("run 5"), want);
    ASSERT_TRUE(dbg_is_stopped());
    ASSERT_EQ(reported, 1);
    ASSERT_STREQ(ASK("run to $FE00"), want);
    dbg_clear_breakpoints();
    ASSERT_STREQ(ASK("run 5"), "-\n");
    ASSERT_EQ(reported, 3);
}

/* catches: a wav that a stop leaves open, without its size and with the sound of later
 * frames. */
UTEST(debugger, a_stop_ends_a_wav)
{
    ASSERT_TRUE(session(false));
    ASSERT_STREQ(ASK("wav \"" TEST_SCRATCH "/whole.wav\" 3"), "-\n");
    dbg_add_breakpoint(address("second"));
    ASSERT_TRUE(strstr(ASK("wav \"" TEST_SCRATCH "/cut.wav\" 3"), "!the program stopped at $") != NULL);
    dbg_clear_breakpoints();
    ASSERT_STREQ(ASK("run 3"), "-\n");
    for (int cut = 0; cut < 2; cut++)
    {
        FILE *f = fopen(cut ? TEST_SCRATCH "/cut.wav" : TEST_SCRATCH "/whole.wav", "rb");
        uint8_t header[45];
        const size_t size = fread(header, 1, sizeof header, f);
        fclose(f);
        ASSERT_EQ(size, cut ? 44u : 45u);
        /* A frame has 800 samples, and one more or fewer where the rates fall that way. */
        const int bytes = header[4] | header[5] << 8;
        ASSERT_TRUE(cut ? bytes == 36 : abs(bytes - (36 + 3 * 800 * 4)) <= 3 * 4);
    }
}

/* What an expression of a debugger gives, or why it fails. */
static const char *look(const char *text)
{
    static value_pool_t pool;
    value_t v;
    value_clear(&pool);
    return script_value(&pool, text, &v) == VALUE_OK ? value_python(&pool, &v) : pool.why;
}

/* The symbol that the text is, or "", or why there is none. */
static const char *named(const char *text)
{
    static value_pool_t pool;
    static char name[64];
    value_t v;
    value_clear(&pool);
    if (script_address(&pool, text, &v) != VALUE_OK)
        return pool.why;
    const bool symbol = v.kind == VALUE_SYMBOL && v.where->name;
    snprintf(name, sizeof name, "%.*s", symbol ? (int)v.where->len : 0, symbol ? v.where->name : "");
    return name;
}

/* catches: a watch that changes the program, or that takes the text that a script waits for. */
UTEST(debugger, one_expression_changes_nothing)
{
    ASSERT_TRUE(session(true));
    put_stdout("Ready", 5);
    ASSERT_STREQ(look("\"Ready\" in stdout"), "True");
    ASSERT_STREQ(look("stdout"), "\"Ready\"");
    ASSERT_STREQ(ASK("expect \"Ready\"", "stdout"), "-\n\"\"\n");
    ASSERT_STREQ(look("val(cold) + 1"), "-4");
    ASSERT_STREQ(look("status.pc == main and val(pair + 2, uint8) == 2"), "True");
    ASSERT_STREQ(look("steps == steps[0] and val(steps)[-1] == 127"), "True");
    ASSERT_STREQ(look("crc(screenshot) == crc(screenshot)"), "True");
    ASSERT_STREQ(look("val(turns) = 5"), "invalid syntax: '='");
    ASSERT_STREQ(look("val(turns) += 5"), "invalid syntax: '+='");
    ASSERT_STREQ(look("status.a = 5"), "invalid syntax: '='");
    ASSERT_STREQ(look("nope"), "symbol 'nope' is not defined");
    ASSERT_STREQ(look(""), "missing required argument");

    ASSERT_STREQ(named("turns"), "turns");
    ASSERT_STREQ(named(" (balls)[val(pair + 2, uint8)] . spin[0]"), "balls[2].spin[0]");
    ASSERT_STREQ(named("nope"), "symbol 'nope' is not defined");
    ASSERT_STREQ(named("steps[9]"), "list index out of range");
    ASSERT_STREQ(named("turns + 1"), "");
    ASSERT_STREQ(named("val(turns)"), "");
    /* The program's, as it is an address. */
    ASSERT_STREQ(named("status"), "status");
    ASSERT_STREQ(named("turns = 1"), "invalid syntax: '='");
}

/* catches: a name of the machine in a box for an address that hides the one of the program, or
 * that is refused where the program has no such name. */
UTEST(debugger, a_box_for_an_address_has_the_names_of_the_program)
{
    ASSERT_TRUE(session(true));
    dbg_place_t at;
    char why[128];
    ASSERT_EQ(place_typed("mouse", &at, 1, why, sizeof why), 1);
    ASSERT_EQ(at.addr, address("mouse"));
    ASSERT_EQ(at.size, 1u);
    ASSERT_EQ(place_typed("status.pad", &at, 1, why, sizeof why), 1);
    ASSERT_EQ(at.addr, address("status") + 1);
    ASSERT_EQ(place_typed("balls[1] + 2", &at, 1, why, sizeof why), 1);
    ASSERT_EQ(at.addr, address("balls") + 8);
    ASSERT_EQ(at.size, 1u);
    ASSERT_EQ(place_typed("balls[1]", &at, 1, why, sizeof why), 1);
    ASSERT_EQ(at.size, 6u);
    ASSERT_TRUE(at.named);
    ASSERT_EQ(place_typed("keyboard", &at, 1, why, sizeof why), 0);
    ASSERT_STREQ("an address cannot depend on memory or registers: 'keyboard'", why);
    ASSERT_EQ(place_typed("val(turns)", &at, 1, why, sizeof why), 0);
    ASSERT_STREQ("an address cannot depend on memory or registers: 'val'", why);
    ASSERT_EQ(place_typed("steps[-1]", &at, 1, why, sizeof why), 1);
    ASSERT_EQ(at.addr, address("steps") + 2);
    ASSERT_EQ(at.size, 1u);
    ASSERT_EQ(place_typed("steps + len(steps)", &at, 1, why, sizeof why), 1);
    ASSERT_EQ(at.addr, address("steps") + 3);
    ASSERT_EQ(place_typed("steps[3]", &at, 1, why, sizeof why), 0);
    ASSERT_STREQ("list index out of range", why);
}

UTEST_MAIN_EMU();
