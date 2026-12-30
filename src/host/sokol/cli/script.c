/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "host/sokol/cli/script.h"
#include "host/sokol/cli/capture.h"
#include "host/sokol/cli/devices.h"
#include "host/sokol/cli/expr.h"
#include "host/sokol/cli/hold.h"
#include "host/sokol/cli/memory.h"
#include "host/sokol/cli/names.h"
#include "host/sokol/cli/png.h"
#include "host/sokol/cli/state.h"
#include "host/sokol/cli/status.h"
#include "host/sokol/cli/wav.h"
#include "core/aud/mix.h"
#include "core/com/console.h"
#include "core/com/manifold.h"
#include "core/com/rln.h"
#include "core/dap/dbg.h"
#include "core/dap/prof.h"
#include "core/dap/program.h"
#include "core/hid/hostkey.h"
#include "core/hid/paste_host.h"
#include "core/hid/typed.h"
#include "core/hid/usage.h"
#include "core/hid/vtkey.h"
#include "core/rom/nodrive.h"
#include "core/str/oem.h"
#include "core/sys/proc.h"
#include "core/sys/sys.h"
#include "core/vga/vga_emu.h"
#include "core/wdc/cpu.h"
#include "chips/chips/w65c02.h"
#include "host/host.h"
#include "osal/os.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCRIPT_WAIT_FRAMES 600

/* Sound is made at mix.c's own default rate, one frame of it per frame. */
#define SCRIPT_AUD_RATE 48000
#define SCRIPT_AUD_FRAMES (SCRIPT_AUD_RATE / VGA_HZ)

/* A wav larger than this would not fit the 32-bit sizes in its header. */
#define SCRIPT_WAV_MAX_FRAMES 1000000

typedef enum
{
    SCRIPT_CLOSED,
    SCRIPT_FILE,
    SCRIPT_STDIN,
    SCRIPT_DEBUGGER,
} script_from_t;

/* A line of a debugger that waits for its turn. */
typedef struct script_asked
{
    struct script_asked *next;
    script_answer_t answer;
    void *user;
    char text[];
} script_asked_t;

/* What a line waits for: whether it happened, or a failure. */
typedef value_status_t (*script_wait_t)(bool *done);

static struct
{
    script_from_t from;
    FILE *file;
    const char *path;
    int line_no;
    bool runs, failed;

    script_asked_t *asked;
    script_asked_t *asking; /* the one that runs */

    const char *line; /* without its end */
    size_t line_len;
    char *read; /* what a line of a file is in */
    size_t read_size;
    value_pool_t pool;
    expr_t e;

    value_t value; /* what the line gives */
    bool has_value;

    bool busy; /* a line is not finished */
    bool done; /* but for what script_left does */
    value_status_t status;

    script_wait_t wait; /* NULL for a line that needs no frame */
    uint64_t budget, elapsed; /* in frames */
    bool held; /* a debugger held the machine when the line began */
    bool went; /* the line let the machine run */
    bool holding; /* it is done, and the machine has to be held again */
    bool paused; /* the user wants a pause */
    bool cut; /* the user's stop ended it, and ends those after it */

    /* What the wait needs. The texts are in the line. */
    const char *condition;
    size_t condition_len;
    uint16_t addr;
    bool ended; /* a call is over that timed out */
} script;

static const char *(*script_clipboard)(void) = host_clipboard_get;

void script_set_clipboard(const char *(*get)(void)) { script_clipboard = get; }

/* ---------------- what expressions read and set ---------------- */

static bool script_same(const char *word, const char *text, size_t len)
{
    return strlen(word) == len && !memcmp(word, text, len);
}

static bool script_word(value_pool_t *pool, const char *name, size_t len, value_t *out)
{
    const capture_stream_t stream = capture_stream(name, len);
    const bool status = script_same("status", name, len), clipboard = script_same("clipboard", name, len);
    if (stream == CAPTURE_COUNT && !status && !clipboard)
        return devices_word(pool, name, len, out);
    if (out)
        *out = status ? status_value(pool) : clipboard ? value_string(script_clipboard()) : capture_text(stream);
    return true;
}

static value_status_t script_set(value_pool_t *pool, const expr_part_t *part, const value_t *value)
{
    value_status_t status;
    if (devices_set(pool, part, value, &status))
        return status;
    if (script_same("status", part->name, part->len))
        return status_set(pool, part, value);
    if (part->count)
        return value_fail(pool, VALUE_TYPE, "cannot assign to a part of %.*s", (int)part->len, part->name);
    if (value->kind != VALUE_TEXT)
        return value_fail(pool, VALUE_TYPE, "%.*s is a text", (int)part->len, part->name);
    const capture_stream_t stream = capture_stream(part->name, part->len);
    if (stream != CAPTURE_COUNT)
    {
        if (value->count)
            return value_fail(pool, VALUE_RANGE, "%.*s can only be set to \"\"", (int)part->len, part->name);
        capture_drop(stream);
        return VALUE_OK;
    }
    char *text = value_alloc(pool, value->count + 1);
    memcpy(text, value->text, value->count);
    text[value->count] = 0;
    host_clipboard_set(text);
    return VALUE_OK;
}

/* The picture as it is shown. A window has the frame that it was drawn in, so for a
 * debugger it is drawn again. */
static const uint32_t *script_picture(void)
{
    static uint32_t *drawn;
    if (script.from != SCRIPT_DEBUGGER)
        return vga_get_framebuffer();
    if (!drawn)
        drawn = malloc(VGA_MAX_WIDTH * VGA_MAX_HEIGHT * sizeof *drawn);
    if (drawn)
        vga_draw(drawn);
    return drawn;
}

static bool script_crc(const char *name, size_t len, uint32_t *crc)
{
    if (!script_same("screenshot", name, len))
        return false;
    if (!crc)
        return true;
    const uint32_t *picture = script_picture();
    int w, h;
    vga_canvas_size(&w, &h);
    if (picture)
        *crc = host_crc32(0, picture, (size_t)w * (size_t)h * sizeof *picture);
    return picture != NULL;
}

static const expr_host_t script_host = {
    .lookup = memory_lookup,
    .word = script_word,
    .read = memory_read,
    .write = memory_write,
    .set = script_set,
    .crc = script_crc,
    .found = capture_found,
};

static void script_read(const char *text, size_t len)
{
    capture_expect();
    expr_start(&script.e, &script_host, &script.pool, text, len);
}

/* ---------------- parts of a line ---------------- */

/* The number of frames, up to the end of the line. */
static value_status_t script_frames(int64_t most, uint64_t *out)
{
    value_t v;
    int64_t frames;
    value_status_t status = expr_read(&script.e, "", &v);
    if (status == VALUE_OK)
        status = value_in_range(&script.pool, &v, 0, most, &frames);
    if (status == VALUE_OK)
        *out = (uint64_t)frames;
    return status;
}

/* `within` and a number of frames, or the end of the line. */
static value_status_t script_within(void)
{
    script.budget = SCRIPT_WAIT_FRAMES;
    return expr_keyword(&script.e, "within") ? script_frames(UINT32_MAX, &script.budget) : expr_end(&script.e);
}

/* A path in quotes, with until as for expr_read. */
static value_status_t script_file(const char *until, const char **path)
{
    value_t v;
    const value_status_t status = expr_read(&script.e, until, &v);
    if (status != VALUE_OK)
        return status;
    if (v.kind != VALUE_TEXT || !v.count || memchr(v.text, 0, v.count))
        return value_fail(&script.pool, VALUE_TYPE, "%s is not a path", value_shown(&script.pool, &v));
    char *text = value_alloc(&script.pool, v.count + 1);
    memcpy(text, v.text, v.count);
    text[v.count] = 0;
    *path = text;
    return VALUE_OK;
}

/* False when the line has had all its frames. */
static bool script_waits(void) { return script.elapsed < script.budget; }

/* ---------------- expect and wait ---------------- */

/* Works out the condition. A text alone is one in stdout. */
static value_status_t script_holds(bool *holds, value_t *v)
{
    expr_t *e = &script.e;
    script_read(script.condition, script.condition_len);
    const value_status_t status = expr_read(e, "", v);
    if (status != VALUE_OK)
        return status;
    if (e->only == EXPR_ONLY_TEXT)
    {
        const char *end;
        e->compared = "in";
        e->x = *v;
        e->y = capture_text(CAPTURE_STDOUT);
        value_in(&script.pool, &e->x, &e->y, holds, &end);
        if (end)
            capture_found(end);
    }
    else
        *holds = value_true(v);
    if (*holds)
        capture_use();
    return VALUE_OK;
}

/* What was not so: the condition, and what it is instead, unless that is a search in
 * all that the program printed. */
static value_status_t script_not(const char *what, const value_t *v)
{
    const expr_t *e = &script.e;
    value_pool_t *pool = &script.pool;
    const int len = (int)script.condition_len;
    if (!e->compared)
        return value_fail(pool, VALUE_REFUSED, "%s%.*s; it is %s", what, len, script.condition, value_shown(pool, v));
    if (strstr(e->compared, "in") && e->y.kind == VALUE_TEXT && capture_holds(&e->y))
        return value_fail(pool, VALUE_REFUSED, "%s%.*s", what, len, script.condition);
    return value_fail(pool, VALUE_REFUSED, "%s%.*s; it is %s %s %s", what, len, script.condition,
                      value_shown(pool, &e->x), e->compared, value_shown(pool, &e->y));
}

/* The condition is what is left of the line, up to until. */
static value_status_t script_condition(const char *until)
{
    expr_t *e = &script.e;
    value_t unused;
    expr_more(e);
    script.condition = e->s;
    const value_status_t status = expr_read(e, until, &unused);
    const char *end = e->s;
    while (end > script.condition && (end[-1] == ' ' || end[-1] == '\t'))
        end--;
    script.condition_len = (size_t)(end - script.condition);
    return status;
}

static value_status_t script_expect(void)
{
    bool holds;
    value_t v;
    value_status_t status = script_condition("");
    if (status == VALUE_OK)
        status = script_holds(&holds, &v);
    if (status == VALUE_OK && !holds)
        return script_not("expected ", &v);
    return status;
}

static value_status_t script_wait_true(bool *done)
{
    value_t v;
    value_clear(&script.pool);
    const value_status_t status = script_holds(done, &v);
    if (status != VALUE_OK || *done || script_waits())
        return status;
    return script_not("timed out waiting for ", &v);
}

static value_status_t script_wait(void)
{
    value_status_t status = script_condition("within");
    if (status == VALUE_OK)
        status = script_within();
    script.wait = script_wait_true;
    return status;
}

/* ---------------- run and call ---------------- */

static value_status_t script_wait_frames(bool *done)
{
    *done = !script_waits();
    return VALUE_OK;
}

static value_status_t script_wait_at(bool *done)
{
    *done = hold_done();
    if (*done || script_waits())
        return VALUE_OK;
    hold_give_up();
    return value_fail(&script.pool, VALUE_REFUSED, "timed out waiting for the program to reach $%04X", script.addr);
}

static value_status_t script_run(void)
{
    if (!expr_keyword(&script.e, "to"))
    {
        script.budget = 1;
        script.wait = script_wait_frames;
        return expr_more(&script.e) ? script_frames(UINT32_MAX, &script.budget) : VALUE_OK;
    }
    value_t v;
    int overlay;
    value_status_t status = expr_read(&script.e, "within", &v);
    if (status == VALUE_OK)
        status = memory_code(&script.pool, &v, &script.e.origin, &script.addr, &overlay);
    if (status == VALUE_OK)
        status = script_within();
    if (status != VALUE_OK)
        return status;
    script.wait = script_wait_at;
    script.went = true;
    hold_at(script.addr, overlay);
    return VALUE_OK;
}

static value_status_t script_wait_call(bool *done)
{
    *done = hold_done();
    if (*done && script.ended)
        return VALUE_REFUSED;
    if (*done && !sys_running())
        return value_fail(&script.pool, VALUE_REFUSED, "the program ended in the call of $%04X", script.addr);
    if (*done || script_waits() || script.ended)
        return VALUE_OK;
    script.ended = true;
    value_fail(&script.pool, VALUE_REFUSED, "timed out waiting for the call of $%04X to return; it is at $%04X",
               script.addr, w65c02_pc(cpu_chip()));
    hold_give_up();
    return VALUE_OK;
}

static value_status_t script_call(void)
{
    value_pool_t *pool = &script.pool;
    value_t v;
    int overlay, registers[3] = {-1, -1, -1};
    value_status_t status = expr_read(&script.e, NULL, &v);
    if (status == VALUE_OK)
        status = memory_code(pool, &v, &script.e.origin, &script.addr, &overlay);
    for (int i = 0; i < 3 && status == VALUE_OK && expr_more(&script.e); i++)
    {
        int64_t number = 0;
        status = expr_read(&script.e, NULL, &v);
        if (status == VALUE_OK)
            status = value_in_range(pool, &v, 0, 255, &number);
        registers[i] = (int)number;
    }
    if (status == VALUE_OK)
        status = expr_end(&script.e);
    if (status != VALUE_OK)
        return status;
    program_look();
    if (!overlays_visible(program_overlays(), overlay))
        return value_fail(pool, VALUE_REFUSED, "%s is not loaded", program_overlays()->at[overlay].name);
    if (!sys_running())
        return value_fail(pool, VALUE_REFUSED, "the program is not running");
    script.budget = SCRIPT_WAIT_FRAMES;
    script.wait = script_wait_call;
    script.went = true;
    hold_call(script.addr, registers);
    return VALUE_OK;
}

/* A register is set once the 6502 stands between two instructions. */
static value_status_t script_wait_set(bool *done)
{
    *done = hold_done();
    if (*done)
        status_settle();
    return VALUE_OK;
}

/* ---------------- input ---------------- */

/* A key of input, with its modifiers. */
static value_status_t script_key(const char *word, size_t len, uint8_t *usage, uint8_t *modifiers)
{
    static const struct
    {
        const char *name;
        uint8_t bit;
    } names[] = {{"ctrl", KEYBOARD_MODIFIER_LEFTCTRL}, {"shift", KEYBOARD_MODIFIER_LEFTSHIFT},
                 {"alt", KEYBOARD_MODIFIER_LEFTALT}, {"cmd", KEYBOARD_MODIFIER_LEFTGUI}};
    const char *end = word + len, *plus = memchr(word, '+', len);
    *usage = devices_key(word, (size_t)((plus ? plus : end) - word));
    if (!*usage)
        return value_fail(&script.pool, VALUE_NAME, "unknown key '%.*s'", (int)((plus ? plus : end) - word), word);
    *modifiers = 0;
    while (plus)
    {
        const char *name = plus + 1;
        plus = memchr(name, '+', (size_t)(end - name));
        const size_t n = (size_t)((plus ? plus : end) - name);
        int i = 0;
        while (i < 4 && !script_same(names[i].name, name, n))
            i++;
        if (i == 4)
            return value_fail(&script.pool, VALUE_NAME, "unknown modifier '%.*s'", (int)n, name);
        *modifiers |= names[i].bit;
    }
    return VALUE_OK;
}

/* Sends what is left of the items, each once there is room for it. With only_check
 * nothing is sent. */
static value_status_t script_send(bool only_check, bool *done)
{
    expr_t *e = &script.e;
    value_status_t status = VALUE_OK;
    *done = false;
    while (status == VALUE_OK && expr_more(e))
    {
        const char *start = e->s, *word = NULL;
        size_t len;
        value_t text;
        status = expr_item(e, &word, &len, &text);
        if (status != VALUE_OK)
            return status;
        if (script_same("within", word ? word : "", len))
        {
            e->s = start;
            break;
        }
        if (text.kind == VALUE_TEXT)
        {
            if (memchr(text.text, 0, text.count))
                return value_fail(&script.pool, VALUE_RANGE, "a text with \\0 cannot be typed");
            char *typed = value_alloc(&script.pool, text.count + 1);
            memcpy(typed, text.text, text.count);
            typed[text.count] = 0;
            if (only_check || typed_text(typed))
                continue;
        }
        else if (script_same("eof", word, len))
        {
            /* The moment console.c ends a piped stdin: a read is waiting and
             * everything typed has been taken, so no typed key is lost. */
            if (only_check)
                continue;
            if (console_waiting() && rln_idle())
            {
                console_eof();
                continue;
            }
        }
        else
        {
            uint8_t usage, modifiers;
            status = script_key(word, len, &usage, &modifiers);
            if (only_check || status != VALUE_OK)
                continue;
            /* A script has no system to give the key's character, so every key
             * is a US keyboard's. */
            if (typed_free() >= VTKEY_MAX)
            {
                if (hostkey_press(usage, modifiers, false, true) == HOSTKEY_NONE)
                    status = value_fail(&script.pool, VALUE_REFUSED, "%.*s sends nothing", (int)len, word);
                continue;
            }
        }
        e->s = start;
        return VALUE_OK;
    }
    *done = true;
    return status;
}

static value_status_t script_wait_sent(bool *done)
{
    value_clear(&script.pool);
    const value_status_t status = script_send(false, done);
    if (status != VALUE_OK || *done || script_waits())
        return status;
    return value_fail(&script.pool, VALUE_REFUSED, "timed out typing; the program does not read its input");
}

static value_status_t script_input(void)
{
    expr_t *e = &script.e;
    bool done;
    expr_more(e);
    const char *start = e->s;
    value_status_t status = script_send(true, &done);
    if (status == VALUE_OK && e->s == start)
        return expr_wrong(e);
    if (status == VALUE_OK)
        status = script_within();
    e->s = start;
    script.wait = script_wait_sent;
    return status;
}

/* ---------------- the other commands ---------------- */

static value_status_t script_peek(void)
{
    expr_place_t place;
    value_status_t status = expr_place(&script.e, &place);
    if (status == VALUE_OK)
        status = expr_end(&script.e);
    if (status == VALUE_OK)
        status = memory_load(&script.pool, &place, &script.value);
    script.has_value = true;
    return status;
}

static value_status_t script_poke(void)
{
    expr_place_t place;
    value_t v;
    value_status_t status = expr_place(&script.e, &place);
    if (status == VALUE_OK)
        status = expr_read(&script.e, "", &v);
    return status == VALUE_OK ? memory_store(&script.pool, &place, &v) : status;
}

/* The script is UTF-8, and the path, a drive path, is converted to OEM, which only
 * ever shortens it. */
static value_status_t script_load_rom(void)
{
    const char *path;
    const value_status_t status = script_file("", &path);
    if (status != VALUE_OK)
        return status;
    char *oem = value_alloc(&script.pool, strlen(path) + 1);
    oem_from_utf8(path, oem, strlen(path) + 1);
    /* A running program would have its memory written out from under it,
     * so a load happens only between programs. */
    if (sys_active())
        return value_fail(&script.pool, VALUE_REFUSED, "the machine is not stopped");
    /* The program runs from a drive, so nothing names the ROM on no
     * drive from before, and its savestates name none. */
    nodrive_clear();
    hold_put_back();
    if (!proc_boot(oem, 0, NULL, 0))
    {
        const char *why = proc_boot_error();
        return value_fail(&script.pool, VALUE_REFUSED, "%.*s", (int)strcspn(why, "\n"), why);
    }
    status_halted(false);
    hold_go();
    sys_commit();
    /* The names now come from the new program's ELF file. The machine
     * takes either slash, so the way to that file does too. */
    const bool drive = !strncmp(path, "FS:", 3) || !strncmp(path, "fs:", 3);
    char *host = value_alloc(&script.pool, strlen(path) + 1);
    strcpy(host, drive ? path + 3 : path);
#ifndef _WIN32
    for (char *s = host; *s; s++)
        if (*s == '\\')
            *s = '/';
#endif
    program_open_beside(host);
    return VALUE_OK;
}

static value_status_t script_start(void)
{
    const value_status_t status = expr_end(&script.e);
    if (status != VALUE_OK)
        return status;
    status_halted(false);
    hold_go();
    sys_run();
    sys_commit();
    return VALUE_OK;
}

/* A stop of a machine that already stopped keeps its exit, and one that brings a
 * launcher back is no end. */
static value_status_t script_stop(void)
{
    const value_status_t status = expr_end(&script.e);
    if (status != VALUE_OK)
        return status;
    const bool ran = sys_running();
    hold_go();
    sys_stop();
    sys_commit();
    if (ran)
        status_halted(!proc_exec_inflight());
    return VALUE_OK;
}

static value_status_t script_state(void)
{
    const bool save = expr_keyword(&script.e, "save");
    if (!save && !expr_keyword(&script.e, "load"))
        return expr_wrong(&script.e);
    const char *path, *why = "";
    const value_status_t status = script_file("", &path);
    if (status != VALUE_OK)
        return status;
    hold_put_back();
    if (save ? !state_save_file(path, &why) : !state_load_file(path, &why))
        return value_fail(&script.pool, VALUE_REFUSED, "cannot %s '%s': %s", save ? "save" : "load", path, why);
    if (save)
        return VALUE_OK;
    /* A loaded machine that runs has a program that will make an exit
     * of its own, whatever stopped the machine before. */
    if (sys_running())
        status_halted(false);
    script.went = dbg_is_stopped();
    hold_go();
    return VALUE_OK;
}

static value_status_t script_screenshot(void)
{
    const char *path;
    const value_status_t status = script_file("", &path);
    if (status != VALUE_OK)
        return status;
    int w, h;
    const uint32_t *picture = script_picture();
    vga_canvas_size(&w, &h);
    if (!picture || !png_write(path, w, h, picture))
        return value_fail(&script.pool, VALUE_REFUSED, "cannot write '%s'", path);
    return VALUE_OK;
}

/* The sound the frame just run made: SCRIPT_AUD_FRAMES sample frames, one more or
 * one fewer where the rates fall that way. The window holds two frames, so none is
 * dropped. With --mute it is SCRIPT_AUD_FRAMES of silence. */
static void script_sound(void)
{
    float out[SCRIPT_AUD_FRAMES * 2 * 2];
    const int n = aud_render(out, SCRIPT_AUD_FRAMES * 2);
    wav_put(out, n ? n : SCRIPT_AUD_FRAMES, SCRIPT_AUD_RATE);
}

static value_status_t script_wait_wav(bool *done)
{
    *done = !script_waits();
    if (*done && !wav_close())
        return value_fail(&script.pool, VALUE_REFUSED, "cannot write the wav");
    return VALUE_OK;
}

static value_status_t script_wav(void)
{
    const char *path;
    value_status_t status = script_file(NULL, &path);
    script.budget = 1;
    if (status == VALUE_OK && expr_more(&script.e))
        status = script_frames(SCRIPT_WAV_MAX_FRAMES, &script.budget);
    if (status != VALUE_OK)
        return status;
    script.wait = script_wait_wav;
    /* What nothing has played is of frames before. */
    if (script_is_open() && !wav_played())
        script_sound();
    return wav_open(path) ? VALUE_OK : value_fail(&script.pool, VALUE_REFUSED, "cannot write '%s'", path);
}

static value_status_t script_profile(void)
{
    value_status_t status;
    if (expr_keyword(&script.e, "start"))
    {
        status = expr_end(&script.e);
        if (status == VALUE_OK)
            prof_start();
        return status;
    }
    if (!expr_keyword(&script.e, "stop"))
        return expr_wrong(&script.e);
    const char *path;
    status = script_file("", &path);
    if (status != VALUE_OK)
        return status;
    prof_stop();
    FILE *out = os_fopen(path, "w");
    if (out)
        prof_write(out);
    const bool failed = !out || ferror(out);
    if ((out && fclose(out)) || failed)
        return value_fail(&script.pool, VALUE_REFUSED, "cannot write '%s'", path);
    return VALUE_OK;
}

static const struct
{
    const char *word;
    value_status_t (*run)(void);
} script_commands[] = {
    {"input", script_input},
    {"peek", script_peek},
    {"poke", script_poke},
    {"expect", script_expect},
    {"wait", script_wait},
    {"run", script_run},
    {"call", script_call},
    {"load", script_load_rom},
    {"start", script_start},
    {"stop", script_stop},
    {"state", script_state},
    {"screenshot", script_screenshot},
    {"wav", script_wav},
    {"profile", script_profile},
};

/* ---------------- a line ---------------- */

/* A line that is no command. A stream alone is used up. */
static value_status_t script_statement(void)
{
    const char *name;
    size_t len;
    bool assigned = false;
    script.has_value = true;
    if (expr_name_alone(&script.e, &name, &len))
    {
        const capture_stream_t stream = capture_stream(name, len);
        if (stream != CAPTURE_COUNT)
        {
            script.value = capture_text(stream);
            capture_drop(stream);
            return VALUE_OK;
        }
        if (!script_word(&script.pool, name, len, NULL))
            return names_describe(&script.pool, name, len, &script.value);
    }
    const value_status_t status = expr_statement(&script.e, &assigned, &script.value);
    script.has_value = !assigned;
    if (status == VALUE_OK && status_pending() && dbg_is_stopped())
        status_settle();
    else if (status == VALUE_OK && status_pending())
    {
        script.wait = script_wait_set;
        script.budget = UINT64_MAX;
        script.went = true;
        hold_next();
    }
    return status;
}

/* Starts the line. */
static value_status_t script_begin(void)
{
    script.has_value = false;
    script.wait = NULL;
    script.budget = script.elapsed = 0;
    script.held = dbg_is_stopped();
    script.went = script.holding = script.ended = script.paused = script.cut = false;
    value_clear(&script.pool);
    script_read(script.line, expr_length(script.line, script.line_len));
    if (!expr_more(&script.e))
        return VALUE_OK;
    for (size_t i = 0; i < sizeof script_commands / sizeof *script_commands; i++)
        if (expr_keyword(&script.e, script_commands[i].word))
            return script_commands[i].run();
    return script_statement();
}

/* Goes on with a line that waits. */
static value_status_t script_go_on(bool *done)
{
    *done = false;
    const bool taken = script.went && hold_taken();
    if (taken || (script.paused && !sys_running()))
    {
        hold_give_up();
        if (script.wait == script_wait_wav)
            wav_close();
        script.cut = true;
        return taken ? value_fail(&script.pool, VALUE_REFUSED, "the program stopped at $%04X", dbg_stop_pc())
                     : value_fail(&script.pool, VALUE_REFUSED, "paused; the program is not running");
    }
    const value_status_t status = script.wait(done);
    if (status == VALUE_OK && !*done && !script.went)
    {
        script.went = true;
        hold_go();
    }
    return status;
}

/* ---------------- answers ---------------- */

/* The last line of a file: the failure, and what the program printed. */
static void script_die(const char *why)
{
    char line[STATUS_LINE_SIZE];
    status_line(line, sizeof line);
    /* The program's stderr went there too. */
    if (capture_midline())
        fputc('\n', stderr);
    fprintf(stderr, "%s:%d: %s\n%s\n", script.path, script.line_no, why, line);
    fflush(stderr);
    const value_t text = capture_text(CAPTURE_STDOUT);
    fwrite(text.text, 1, text.count, stdout);
    script.failed = true;
    script.runs = false;
}

static void script_answer(bool ok)
{
    value_pool_t *pool = &script.pool;
    const char *json = ok && script.has_value ? value_json(pool, &script.value) : NULL;
    if (script.from == SCRIPT_DEBUGGER)
    {
        script_asked_t *asked = script.asking;
        script.asking = NULL;
        asked->answer(asked->user, ok, ok ? json : pool->why);
        free(asked);
        return;
    }
    if (script.from == SCRIPT_STDIN)
    {
        const value_t why = value_string(pool->why);
        printf("%s %s\n", ok ? "ok" : "fail", !ok ? value_json(pool, &why) : json ? json : "null");
    }
    else if (!ok)
        script_die(pool->why);
    else if (json)
        printf("%s\n", json);
    fflush(stdout);
}

/* ---------------- lines ---------------- */

/* The next line of a file, of any length. */
static bool script_get_line(void)
{
    size_t len = 0;
    int c;
    while ((c = getc(script.file)) != EOF && c != '\n')
    {
        if (len == script.read_size)
        {
            script.read_size = len ? len * 2 : 1024;
            script.read = realloc(script.read, script.read_size);
            if (!script.read)
                abort();
        }
        script.read[len++] = (char)c;
    }
    script.line = script.read;
    script.line_len = len && script.read[len - 1] == '\r' ? len - 1 : len;
    return len || c != EOF;
}

/* The next line of a debugger. */
static void script_take(void)
{
    script.asking = script.asked;
    script.asked = script.asked->next;
}

/* False when there is none, which ends a file. */
static bool script_next(void)
{
    if (script.from == SCRIPT_DEBUGGER)
    {
        if (!script.asked)
            return false;
        script_take();
        script.line = script.asking->text;
        script.line_len = strlen(script.line);
        return true;
    }
    script.line_no++;
    script.runs = script_get_line();
    if (!script.runs)
        hold_go();
    return script.runs;
}

/* Whether a line of a file says nothing, which nothing answers. */
static bool script_blank(void)
{
    script_read(script.line, expr_length(script.line, script.line_len));
    return !expr_more(&script.e);
}

/* The machine is as it was for a debugger, once a line is done. False while that
 * takes another frame. */
static bool script_left(void)
{
    if (script.from != SCRIPT_DEBUGGER || !script.went || hold_taken())
        return true;
    if (!script.held)
    {
        if (script.holding)
            hold_give_up();
        hold_go();
        return true;
    }
    if (!script.holding)
        hold_next();
    script.holding = true;
    if (!hold_done())
        return false;
    if (dbg_is_stopped())
        dbg_report_stop();
    return true;
}

void script_task(void)
{
    devices_restate();
    for (;;)
    {
        if (!script.busy)
        {
            if (!script_next())
                return;
            if (script.from != SCRIPT_DEBUGGER && script_blank())
                continue;
            script.busy = true;
            script.status = script_begin();
            script.done = script.status != VALUE_OK || !script.wait;
        }
        if (!script.done)
        {
            script.status = script_go_on(&script.done);
            script.done = script.done || script.status != VALUE_OK;
        }
        if (!script.done || !script_left())
            return;
        script.busy = false;
        script_answer(script.status == VALUE_OK);
        while (script.cut && script.asked)
        {
            script_take();
            script_answer(false);
        }
        if (script.failed)
            return;
    }
}

void script_frame(void)
{
    script.elapsed++;
    if (script.from != SCRIPT_DEBUGGER || (script.wait == script_wait_wav && !wav_played()))
        script_sound();
}

/* ---------------- opening ---------------- */

static void script_reset(script_from_t from)
{
    script.from = from;
    script.line_no = 0;
    script.busy = script.failed = false;
    capture_clear();
    devices_reset();
    status_reset();
    hold_reset();
    manifold_set_tx_tap(capture_console);
}

bool script_load(const char *path, const char *rom)
{
    const bool from_stdin = !strcmp(path, "-");
    program_open_beside(rom);
    script.file = from_stdin ? stdin : os_fopen(path, "r");
    if (!script.file)
    {
        fprintf(stderr, "rp6502-emu: cannot open script '%s'\n", path);
        return false;
    }
    script_reset(from_stdin ? SCRIPT_STDIN : SCRIPT_FILE);
    script.path = path;
    script.runs = true;
    manifold_set_std_tap(capture_std);
    aud_set_sink_rate(SCRIPT_AUD_RATE);
    return true;
}

bool script_loaded(void) { return script.file != NULL; }

bool script_running(void) { return script.runs; }

int script_exit_code(void) { return script.failed; }

void script_set_memory(bool memfill_set, uint8_t memfill, uint32_t memseed)
{
    status_set_memory(memfill_set, memfill, memseed);
}

void script_open(void) { script_reset(SCRIPT_DEBUGGER); }

bool script_is_open(void) { return script.from == SCRIPT_DEBUGGER; }

void script_output(int fd, const char *buf, int len) { capture_std(fd, buf, len); }

void script_line(const char *line, script_answer_t answer, void *user)
{
    const size_t size = strlen(line) + 1;
    script_asked_t *asked = malloc(sizeof *asked + size);
    if (!asked)
        abort();
    *asked = (script_asked_t){.answer = answer, .user = user};
    memcpy(asked->text, line, size);
    script_asked_t **last = &script.asked;
    while (*last)
        last = &(*last)->next;
    *last = asked;
}

bool script_busy(void) { return script.busy; }

void script_pause(void) { script.paused = true; }

bool script_continue(void)
{
    script.held = false;
    return script.busy;
}

void script_usage(FILE *out)
{
    fprintf(out,
            "\nscript lines (# comments; a file prints values as JSON, and the first line that\n"
            "fails ends it with exit code 1; with - each line of stdin is answered with\n"
            "ok <value> or fail <reason>):\n"
            "  an expression, which gives its value; Python 3's syntax\n"
            "    255 $FF 'h' \"text\\n\" True None [1, 2] value[1:3]\n"
            "    + - * // %% ** & | ^ ~ << >> == != < <= > >= in, not in, and or not\n"
            "    lives                   a name of the program: its address; alone on a line all\n"
            "                            that is known about it\n"
            "    player.x player_t.x     the address of a part, and where it is in the struct\n"
            "    address(x) define(x) sizeof(x) countof(x)\n"
            "                            one value of a name or of src/game.c/x\n"
            "    uint8(lives) int16(x)   the number in memory there, of 8 to 64 bits\n"
            "    uint8(board, 9)         a list of them\n"
            "    xram.uint8(x) castle.uint8(x)\n"
            "                            the same in XRAM, and in the overlay castle\n"
            "    crc(value) crc(screenshot)\n"
            "                            CRC-32\n"
            "    stdout stderr console   what the program printed and nothing has used\n"
            "    clipboard\n"
            "    status                  pc a x y sp p op busy running exit seed memseed memfill\n"
            "                            rom, as status.pc\n"
            "    keyboard                keyboard.space keyboard[\"1\"] keyboard[0x2C], and num caps\n"
            "                            scroll\n"
            "    pad[0] to pad[3]        connected type sticks up down left right a b c x y z l1 r1\n"
            "                            l2 r2 l3 r3 select start home lx ly rx ry lt rt\n"
            "    mouse                   x y wheel pan left right middle back forward\n"
            "    tablet                  the same, and hover touch\n"
            "  an assignment, also += -= *= //= %%= &= |= ^= <<= >>=\n"
            "    uint8(lives) = 99       memory, without what a register does\n"
            "    status.a = 1            pc a x y sp p seed\n"
            "    keyboard.space = 1      and pad[0].a, mouse.x, tablet.touch = [[10, 20]]\n"
            "    clipboard = \"text\"\n"
            "    stdout = \"\"             throws away what nothing has used\n"
            "  a command\n"
            "    input <item>... [within <frames>]\n"
            "                            types \"text\", a key as left or a+ctrl+shift+alt+cmd, or\n"
            "                            eof, the end of stdin\n"
            "    peek <number>           reads memory as the 6502 does\n"
            "    poke <number> <value>   writes it as the 6502 does, or the RIA in XRAM\n"
            "    expect <expression>     fails unless it is true\n"
            "    wait <expression> [within <frames>]\n"
            "                            looks once a frame until it is true\n"
            "                            a text alone means that text in stdout, and what a text\n"
            "                            was found in is used up to there\n"
            "    run [<frames>]          1 by default\n"
            "    run to <address> [within <frames>]\n"
            "    call <address> [a] [x] [y]\n"
            "                            a routine, until it returns\n"
            "    load \"path\"             a program, on a stopped machine\n"
            "    start, stop\n"
            "    state save \"file\", state load \"file\"\n"
            "    screenshot \"file.png\"\n"
            "    wav \"file.wav\" [<frames>]\n"
            "    profile start, profile stop \"file.json\"\n"
            "within is 600 frames by default.\n");
}
