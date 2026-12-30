/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "host/sokol/cli/script.h"
#include "host/sokol/cli/expr.h"
#include "host/sokol/cli/png.h"
#include "host/sokol/cli/state.h"
#include "core/api/api.h"
#include "core/com/console.h"
#include "core/rom/nodrive.h"
#include "core/str/oem.h"
#include "core/sys/sys.h"
#include "host/host.h"
#include "core/api/arg.h"
#include "core/api/proc.h"
#include "core/sys/proc.h"
#include "core/sys/random.h"
#include "core/hid/keyboard.h"
#include "core/hid/usage.h"
#include "core/hid/hostkey.h"
#include "core/hid/paste_host.h"
#include "core/hid/mouse.h"
#include "core/hid/gamepad.h"
#include "core/sys/event.h"
#include "core/hid/tablet.h"
#include "core/com/manifold.h"
#include "core/com/rln.h"
#include "core/com/tio.h"
#include "core/dap/dbg.h"
#include "core/dap/prof.h"
#include "core/dap/program.h"
#include "core/wdc/bus.h"
#include "core/wdc/cpu.h"
#include "core/wdc/sram.h"
#include "core/wdc/via.h"
#include "core/ria/ria.h"
#include "core/sys/xram.h"
#include "core/vga/vga_emu.h"
#include "core/aud/mix.h"
#include "osal/os.h"
#include "chips/chips/w65c02.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define SCRIPT_LINE_MAX 1024
#define SCRIPT_CAP_SIZE 65536
#define SCRIPT_CAP_KEEP 4096
#define SCRIPT_WAIT_FRAMES 600

typedef enum
{
    SCRIPT_IDLE,
    SCRIPT_FRAMES,
    SCRIPT_TEXT,
    SCRIPT_TRUE,
    SCRIPT_AT,
    SCRIPT_CALL,
    SCRIPT_TYPING,
    SCRIPT_EXIT,
    SCRIPT_EOF,
    SCRIPT_WAV,
} script_wait_t;

static FILE *script_file;
static const char *script_path = "<script>"; /* until a file is opened */
static int script_line_no;
static bool script_run, script_fail;

static script_wait_t script_wait;
static unsigned long script_budget;
static char script_needle[256];
static size_t script_needle_len;
/* The text a type command waits to type, while the keyboard's queue has no
 * room for it. */
static char script_typing[SCRIPT_LINE_MAX];

/* The seeds and the memory fill that status prints. The RNG seed is the last
 * one that seed set, or host_seed() until then. */
static uint32_t script_memseed;
static uint8_t script_memfill;
static bool script_memfill_set;
static uint32_t script_rng_seed;
static bool script_rng_set;

/* A machine that sys stop or sys break stopped has no exit code of its own,
 * so EXIT and the exit checks wait for the next load, sys run, or state
 * load of a running machine. */
static bool script_halted;

/* Where a number is. ram, or nothing, is what the 6502 sees. bus is the same
 * space, written the way the 6502 writes it, and xbus is XRAM, written the way the
 * RIA writes it for the 6502. */
typedef enum
{
    SCRIPT_RAM,
    SCRIPT_XRAM,
    SCRIPT_BUS,
    SCRIPT_XBUS,
} script_space_t;

typedef struct
{
    script_space_t space;
    expr_type_t type;
    uint16_t addr;
} script_place_t;

/* What `wait` waits for: an expression that is not 0, looked at once a frame,
 * so a value that a program has for a few cycles can be missed. */
static char script_condition[SCRIPT_LINE_MAX];

/* Where `wait at` waits for the 6502, and the overlay that has to be loaded. The
 * machine stands there until the next command that lets it run. */
static uint16_t script_stop;
static int script_stop_overlay;

/* What `call` calls, with A, X and Y, or -1 for one that stays. Once it runs,
 * kept has the registers of the program, which go back when that runs on. */
static struct
{
    uint16_t addr;
    long a, x, y;
    bool runs, returned;
    struct
    {
        uint16_t pc;
        uint8_t a, x, y, s, p;
        cpu_hold_t hold;
        uint32_t interrupts;
    } kept;
} script_called;

static uint32_t script_mark;
static bool script_marked;

/* Sound is made at mix.c's own default rate, one frame of it per frame. */
#define SCRIPT_AUD_RATE 48000
#define SCRIPT_AUD_FRAMES (SCRIPT_AUD_RATE / VGA_HZ)

/* A wav larger than this would not fit the 32-bit sizes in its header. */
#define SCRIPT_WAV_MAX_FRAMES 1000000

/* The file `wav` is writing, NULL when it is not. */
static FILE *script_wav;
/* Sample frames written to script_wav. */
static uint32_t script_wav_frames;

static struct
{
    bool connected;
    bool sticks;
    uint8_t type;
    uint8_t dpad, button0, button1;
    int lx, ly, rx, ry, lt, rt;
} script_gamepad[4];

/* What no check has used yet, converted from the code page to UTF-8 as it was
 * written, so that it compares with the script's own text. stdout and stderr
 * are the bytes the program wrote. console is what reaches the screen: those
 * bytes with the CR the console puts before each newline, the line editor's
 * echo of typed text, and the system's own messages. */
typedef struct
{
    char buf[SCRIPT_CAP_SIZE];
    size_t len;
} script_cap_t;

static script_cap_t script_cap[3];
#define SCRIPT_STDOUT (&script_cap[0])
#define SCRIPT_STDERR (&script_cap[1])
#define SCRIPT_CONSOLE (&script_cap[2])

/* The text a `wait` is looking in. */
static script_cap_t *script_wait_cap;

/* The program's stderr reaches the host's as it is written. This says whether
 * it stopped partway through a line. */
static bool script_stderr_midline;

static void script_cap_put(script_cap_t *cap, const char *buf, int len)
{
    for (int i = 0; i < len; i++)
    {
        char utf8[3];
        size_t n = (size_t)oem_to_utf8_char((unsigned char)buf[i], utf8);
        if (cap->len + n > sizeof cap->buf)
        {
            /* Only output that no check has taken yet gets this far. The
             * newest SCRIPT_CAP_KEEP bytes are kept so that a needle
             * straddling the discard still has somewhere to match, starting
             * on a whole character. */
            size_t from = cap->len - SCRIPT_CAP_KEEP;
            while (((unsigned char)cap->buf[from] & 0xC0) == 0x80)
                from++;
            memmove(cap->buf, cap->buf + from, cap->len - from);
            cap->len -= from;
        }
        memcpy(cap->buf + cap->len, utf8, n);
        cap->len += n;
    }
}

static void script_std_tap(int fd, const char *buf, int len)
{
    if (fd != STDOUT_FILENO && fd != STDERR_FILENO)
        return;
    if (fd == STDERR_FILENO && len)
        script_stderr_midline = buf[len - 1] != '\n';
    script_cap_put(fd == STDOUT_FILENO ? SCRIPT_STDOUT : SCRIPT_STDERR, buf, len);
}

static void script_console_tap(const char *buf, int len)
{
    script_cap_put(SCRIPT_CONSOLE, buf, len);
}

/* Where the text first appears in the capture, or NULL. The program can write
 * a zero byte, so the search counts lengths rather than stopping at one. */
static char *script_find(script_cap_t *cap, const char *text, size_t len)
{
    char *end = cap->buf + cap->len;
    for (char *s = cap->buf; (size_t)(end - s) >= len; s++)
    {
        s = memchr(s, text[0], (size_t)(end - s) - len + 1);
        if (!s)
            return NULL;
        if (!memcmp(s, text, len))
            return s;
    }
    return NULL;
}

static void script_cap_take(script_cap_t *cap, const char *through)
{
    size_t used = (size_t)(through - cap->buf);
    memmove(cap->buf, cap->buf + used, cap->len - used);
    cap->len -= used;
}

static const char *const script_cap_names[] = {"stdout", "stderr", "console"};

/* An optional stream before a string. Without one it is stdout. */
static script_cap_t *script_stream(char **p)
{
    char *s = *p;
    while (*s == ' ' || *s == '\t')
        s++;
    size_t n = strcspn(s, " \t");
    for (int i = 0; i < 3; i++)
        if (n == strlen(script_cap_names[i]) && !strncasecmp(s, script_cap_names[i], n))
        {
            *p = s + n;
            return &script_cap[i];
        }
    return SCRIPT_STDOUT;
}

/* Messages name the stream only when it is not the default. */
static const char *script_on(const script_cap_t *cap)
{
    if (cap == SCRIPT_STDERR)
        return " on stderr";
    if (cap == SCRIPT_CONSOLE)
        return " on console";
    return "";
}

static uint32_t script_rng(void)
{
    return script_rng_set ? script_rng_seed : host_seed();
}

/* The program exited, as opposed to a stop that the script asked for. */
static bool script_exited(void)
{
    return proc_exited() && !script_halted;
}

/* The status line. ROM is last, so its path needs no quotes. */
#define SCRIPT_STATUS_SIZE 1024
static void script_status(char *buf, size_t size)
{
    w65c02_t *c = cpu_chip();
    char exit_code[16] = "", memory[24], rom[768];
    if (script_exited())
        snprintf(exit_code, sizeof exit_code, " EXIT=%d", proc_get_exit_code());
    if (script_memfill_set)
        snprintf(memory, sizeof memory, "MEMFILL=$%02X", script_memfill);
    else
        snprintf(memory, sizeof memory, "MEMSEED=%u", (unsigned)script_memseed);
    /* After a stop, argv[0] still names the ROM that ran last. */
    const char *running = proc_running();
    if (!running[0] && arg_index(0))
        running = arg_index(0);
    oem_to_utf8(running, rom, sizeof rom);
    snprintf(buf, size,
             "PC=$%04X A=$%02X X=$%02X Y=$%02X SP=$%02X P=$%02X OP=$%02X BUSY=$%02X "
             "RESB=%d%s SEED=%u %s ROM=%s",
             w65c02_pc(c), w65c02_a(c), w65c02_x(c), w65c02_y(c), w65c02_s(c),
             w65c02_p(c), API_OP, REGS(0xFFF2), sys_running() ? 1 : 0, exit_code,
             (unsigned)script_rng(), memory, rom);
}

/* Control bytes are written as C escapes, so a failure is always one line. */
static void script_printable(char *out, size_t size, const char *in, size_t len)
{
    size_t n = 0;
    for (size_t i = 0; i < len && n + 5 < size; i++)
    {
        unsigned char c = (unsigned char)in[i];
        if (c == '\n')
            n += (size_t)snprintf(out + n, size - n, "\\n");
        else if (c == '\r')
            n += (size_t)snprintf(out + n, size - n, "\\r");
        else if (c == '\t')
            n += (size_t)snprintf(out + n, size - n, "\\t");
        else if (c < ' ' || c == 0x7F)
            n += (size_t)snprintf(out + n, size - n, "\\x%02X", c);
        else
            out[n++] = (char)c;
    }
    out[n] = 0;
}

static bool script_replies;
static bool script_answered; /* the finished command replied for itself */
static bool script_pending;  /* a command is running and owes an answer */

static void script_reply(const char *fmt, ...)
{
    if (!script_replies)
        return;
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    fputc('\n', stdout);
    fflush(stdout);
    script_answered = true;
}

/* Every failure is followed by a status line, because the run ends here and a
 * driver can't ask afterwards. */
static bool script_error(const char *fmt, ...)
{
    /* Only the first error on a line is reported, so a command's usage
     * message never follows the error from its expression. */
    if (script_fail)
        return false;
    char msg[1024], text[4096], status[SCRIPT_STATUS_SIZE];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    script_printable(text, sizeof text, msg, strlen(msg));
    script_status(status, sizeof status);
    script_reply("fail %s", text);
    script_reply("%s", status);
    /* The program's stdout that no check has used goes out after the failure,
     * up to EOF, in the UTF-8 the checks search. Its stderr is on stderr
     * already. */
    fwrite(SCRIPT_STDOUT->buf, 1, SCRIPT_STDOUT->len, stdout);
    fflush(stdout);
    /* The message goes last, on a line of its own, so a program that clears
     * or resets the screen can't wipe it. A driver has it already. */
    if (!script_replies)
    {
        if ((SCRIPT_STDOUT->len && SCRIPT_STDOUT->buf[SCRIPT_STDOUT->len - 1] != '\n') ||
            script_stderr_midline)
            fputc('\n', stderr);
        fprintf(stderr, "rp6502-emu: %s:%d: %s\nrp6502-emu: %s\n", script_path,
                script_line_no, text, status);
    }
    script_pending = false;
    script_fail = true;
    script_run = false;
    return false;
}

/* Whether anything but a comment is left on the line. A quoted string is read
 * by script_string before this ever sees it, so a '#' inside one is safe. */
static bool script_more(char **p)
{
    char *s = *p;
    while (*s == ' ' || *s == '\t')
        s++;
    if (*s == '#')
        *s = 0;
    *p = s;
    return *s != 0;
}

/* The length of the character in single quotes at s, or 0 when there is none. */
static size_t script_character(const char *s)
{
    int64_t value;
    const char *end = expr_character(s, s + strlen(s), &value);
    return end ? (size_t)(end - s) : 0;
}

/* The first of the stop characters outside parentheses and single quotes, or
 * the end. */
static char *script_outside(char *s, const char *stop)
{
    int depth = 0;
    while (*s && (depth || !strchr(stop, *s)))
    {
        size_t quoted = script_character(s);
        if (*s == '(')
            depth++;
        else if (*s == ')' && depth)
            depth--;
        s += quoted ? quoted : 1;
    }
    return s;
}

/* A space inside parentheses or single quotes is part of the word, so (base + 4)
 * is one, and so is ' '. */
static char *script_word(char **p)
{
    char *s = *p;
    while (*s == ' ' || *s == '\t')
        s++;
    if (!*s || *s == '#')
    {
        *p = s;
        return NULL;
    }
    char *word = s;
    s = script_outside(s, " \t");
    if (*s)
        *s++ = 0;
    *p = s;
    return word;
}

/* Takes the next word when it is the keyword. The line is left as it was
 * when it is not, so another grammar can read it. */
static bool script_keyword(char **p, const char *keyword)
{
    char *s = *p;
    while (*s == ' ' || *s == '\t')
        s++;
    size_t n = strlen(keyword);
    if (strncasecmp(s, keyword, n) || (s[n] && s[n] != ' ' && s[n] != '\t'))
        return false;
    *p = s + n;
    return true;
}

/* A command fails on a word after its last argument, as the monitor does. */
static bool script_end(char *p)
{
    char *word = script_word(&p);
    if (word)
        return script_error("unexpected '%s'; spaces separate arguments", word);
    return true;
}

static int script_hex_digit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/* The C escapes, so that a script can put any byte in a string. Hex takes one
 * or two digits and octal one to three, where C lets \x run as far as there
 * are digits, because a script writes a byte and then more text. An escape C
 * does not define is the character itself, which is what makes \" and \\
 * work. */
static char script_escape(char **p)
{
    char esc = *(*p)++;
    switch (esc)
    {
    case 'a':
        return '\a';
    case 'b':
        return '\b';
    case 'f':
        return '\f';
    case 'n':
        return '\n';
    case 'r':
        return '\r';
    case 't':
        return '\t';
    case 'v':
        return '\v';
    case 'x':
    {
        int value = 0, digits = 0;
        for (; digits < 2 && script_hex_digit(**p) >= 0; digits++)
            value = value * 16 + script_hex_digit(*(*p)++);
        return digits ? (char)value : esc;
    }
    default:
        if (esc >= '0' && esc <= '7')
        {
            int value = esc - '0';
            for (int digits = 1; digits < 3 && **p >= '0' && **p <= '7'; digits++)
                value = value * 8 + (*(*p)++ - '0');
            return (char)value;
        }
        return esc;
    }
}

/* A quoted string and its length, which counts any \0 written in it. */
static bool script_text(char **p, char *out, size_t outsz, size_t *len)
{
    char *s = *p;
    while (*s == ' ' || *s == '\t')
        s++;
    if (*s != '"')
        return false;
    s++;
    size_t n = 0;
    while (*s && *s != '"')
    {
        char c = *s++;
        if (c == '\\' && *s)
            c = script_escape(&s);
        if (n + 1 >= outsz)
            return false;
        out[n++] = c;
    }
    if (*s != '"')
        return false;
    out[n] = 0;
    *len = n;
    *p = s + 1;
    return true;
}

/* The paths and typed text from here use C strings, so a \0 would end one
 * early and send part of what was written. The command fails instead. */
static bool script_string(char **p, char *out, size_t outsz)
{
    size_t len;
    return script_text(p, out, outsz, &len) && strlen(out) == len;
}

/* Why the last lookup failed. */
static char script_why[SCRIPT_LINE_MAX];

/* The memories of the names that the address of a number in memory is made of.
 * One such address can have another in it. */
#define SCRIPT_NESTED 8
typedef struct
{
    char name[128];
    bool any, xram;
    int overlay;
} script_seen_t;
static script_seen_t script_seen[SCRIPT_NESTED + 1];
static int script_depth;

/* The size of the canvas, as canvas.width. */
static bool script_canvas(const char *name, size_t len, int64_t *value)
{
    int w, h;
    vga_canvas_size(&w, &h);
    if (len == 12 && !memcmp(name, "canvas.width", len))
        *value = w;
    else if (len == 13 && !memcmp(name, "canvas.height", len))
        *value = h;
    else
        return false;
    return true;
}

/* The registers, as cpu.a. */
static bool script_register(const char *name, size_t len, int64_t *value)
{
    w65c02_t *cpu = cpu_chip();
    if (len < 5 || memcmp(name, "cpu.", 4))
        return false;
    if (len == 6 && !memcmp(name + 4, "pc", 2))
        *value = w65c02_pc(cpu);
    else if (len != 5)
        return false;
    else if (name[4] == 'a')
        *value = w65c02_a(cpu);
    else if (name[4] == 'x')
        *value = w65c02_x(cpu);
    else if (name[4] == 'y')
        *value = w65c02_y(cpu);
    else if (name[4] == 's')
        *value = w65c02_s(cpu);
    else if (name[4] == 'p')
        *value = w65c02_p(cpu);
    else
        return false;
    return true;
}

static expr_status_t script_lookup(expr_form_t form, const char *text, size_t len,
                                   int64_t *value)
{
    if (form == EXPR_NAME && (script_register(text, len, value) || script_canvas(text, len, value)))
        return EXPR_OK;
    program_value_t found;
    if (!program_look_up((program_form_t)form, text, len, &found, script_why, sizeof script_why))
        return strncmp(script_why, "unknown", 7) ? EXPR_REFUSED : EXPR_UNKNOWN;
    *value = found.value;
    script_seen_t *seen = &script_seen[script_depth];
    if (found.address && !seen->any)
    {
        *seen = (script_seen_t){.any = true, .xram = found.xram, .overlay = found.overlay};
        snprintf(seen->name, sizeof seen->name, "%.*s", (int)len, text);
    }
    return EXPR_OK;
}

static void script_begin(void)
{
    if (script_depth < SCRIPT_NESTED)
        script_depth++;
    script_seen[script_depth] = (script_seen_t){.overlay = OVERLAY_NONE};
}

static expr_status_t script_refuse(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(script_why, sizeof script_why, fmt, ap);
    va_end(ap);
    return EXPR_REFUSED;
}

/* Nothing answers a read of $FF00-$FFCF or takes a write there. */
static bool script_unassigned(script_space_t space, long addr)
{
    return (space == SCRIPT_RAM || space == SCRIPT_BUS) &&
           addr > SRAM_MMAP_HI && addr < VIA_MMAP_LO;
}

/* What a read finds, with none of what a read on the bus does. */
static uint8_t script_peek(script_space_t space, uint16_t addr)
{
    if (space == SCRIPT_XRAM)
        return xram[addr];
    if (addr >= RIA_MMAP_LO)
        return REGS(addr);
    if (addr >= VIA_MMAP_LO)
        return via_reg_peek(addr);
    return sram[addr];
}

static int64_t script_get(const script_place_t *place)
{
    uint32_t v = 0;
    int size = expr_type_size(place->type);
    for (int i = 0; i < size; i++)
        v |= (uint32_t)script_peek(place->space, (uint16_t)(place->addr + i)) << (8 * i);
    if (place->type == EXPR_INT8)
        return (int8_t)v;
    if (place->type == EXPR_INT16)
        return (int16_t)v;
    if (place->type == EXPR_INT32)
        return (int32_t)v;
    return v;
}

/* The place that a command writes or reads, for expr_place. */
static script_place_t script_place;

/* A name knows its memory, so a number that is asked for in another one is a
 * mistake, and so is one in an overlay that is not loaded. */
static expr_status_t script_read(const char *space, size_t len, expr_type_t type, int64_t addr,
                                 int64_t *value)
{
    static const char *const spaces[] = {"ram", "xram", "bus", "xbus"};
    const script_seen_t seen = script_seen[script_depth];
    if (script_depth)
        script_depth--;
    const overlays_t *ov = program_overlays();
    if (ov->count)
        program_look();
    script_place_t place = {.space = SCRIPT_RAM, .type = type};
    int overlay = OVERLAY_NONE;
    bool known = !len;
    for (int i = 0; i < 4 && !known; i++)
        if (strlen(spaces[i]) == len && !memcmp(spaces[i], space, len))
        {
            place.space = (script_space_t)i;
            known = true;
        }
    for (int i = 0; i < ov->count && !known; i++)
        if (strlen(ov->at[i].name) == len && !memcmp(ov->at[i].name, space, len))
        {
            overlay = i;
            place.space = ov->at[i].xram ? SCRIPT_XRAM : SCRIPT_RAM;
            known = true;
        }
    if (!known)
        return script_refuse("unknown memory '%.*s'", (int)len, space);
    bool in_xram = place.space == SCRIPT_XRAM || place.space == SCRIPT_XBUS;
    if (seen.any && seen.xram != in_xram)
        return script_refuse(in_xram ? "%s is not in XRAM" : "%s is in XRAM", seen.name);
    if (overlay >= 0 && seen.any && seen.overlay != overlay)
        return script_refuse("%s is not in %s", seen.name, ov->at[overlay].name);
    if (overlay < 0 && seen.any)
        overlay = seen.overlay;
    if (overlay >= 0 && !ov->at[overlay].loaded)
        return script_refuse("%s is not loaded", ov->at[overlay].name);
    if (addr < 0 || addr + expr_type_size(type) > 0x10000)
        return script_refuse("address %lld is outside memory", (long long)addr);
    for (int i = 0; i < expr_type_size(type); i++)
        if (script_unassigned(place.space, (long)addr + i))
            return script_refuse("$%04lX is unassigned", (long)addr + i);
    place.addr = (uint16_t)addr;
    script_place = place;
    if (!value)
        return EXPR_OK;
    if (place.space == SCRIPT_BUS || place.space == SCRIPT_XBUS)
        return script_refuse("%s is only for poke", spaces[place.space]);
    *value = script_get(&place);
    return EXPR_OK;
}

static const expr_host_t script_host = {script_lookup, script_begin, script_read};

/* The end of the name at s, or s when no name starts there. Names are as in
 * Python, with . allowed after the first character. */
static char *script_name_end(char *s)
{
    if (isalpha((unsigned char)*s) || *s == '_')
        while (isalnum((unsigned char)*s) || *s == '_' || *s == '.')
            s++;
    return s;
}

/* Fails the line with what is wrong in an expression. A message shows the
 * expression without one pair of parentheses around all of it. */
static bool script_expr_error(expr_status_t st, const char *text, int len)
{
    int depth = 0;
    bool outer = text[0] == '(';
    for (int i = 0; i < len; i++)
    {
        size_t quoted = script_character(text + i);
        if (quoted)
            i += (int)quoted - 1;
        else if (text[i] == '(')
            depth++;
        else if (text[i] == ')' && depth)
        {
            depth--;
            if (!depth && i + 1 < len)
                outer = false;
        }
    }
    if (depth && st != EXPR_CHARACTER)
        return script_error("missing ) in '%.*s'", len, text);
    outer = outer && !depth;
    const char *shown = outer ? text + 1 : text;
    int n = outer ? len - 2 : len;
    switch (st)
    {
    case EXPR_OK:
        return true;
    case EXPR_BAD:
        return script_error("bad expression '%.*s'", n, shown);
    case EXPR_UNKNOWN:
    case EXPR_AMBIGUOUS:
    case EXPR_REFUSED:
        return script_error("%s", script_why);
    case EXPR_ZERO:
        return script_error("%.*s divides by zero", n, shown);
    case EXPR_OVERFLOW:
        return script_error("%.*s overflows 64 bits", n, shown);
    case EXPR_SHIFT:
        return script_error("%.*s shifts by a negative count", n, shown);
    case EXPR_CHARACTER:
        return script_error("%.*s: single quotes hold one ASCII character", n, shown);
    case EXPR_FLOAT:
        break;
    case EXPR_DIVIDE:
        return script_error("%.*s: floats are not allowed, use //", n, shown);
    }
    return script_error("%.*s: floats are not allowed", n, shown);
}

/* Works out an expression, failing the line with its error. With rest, more can
 * follow it. */
static bool script_expr_rest(const char *text, int64_t *out, const char **rest,
                             expr_compared_t *compared)
{
    size_t len = strlen(text);
    script_depth = 0;
    script_seen[0] = (script_seen_t){.overlay = OVERLAY_NONE};
    expr_status_t st = expr_eval(text, len, &script_host, out, rest, compared);
    return st == EXPR_OK || script_expr_error(st, text, (int)len);
}

static bool script_expr(const char *text, int64_t *out)
{
    return script_expr_rest(text, out, NULL, NULL);
}

/* The rest of a line up to its comment, without the spaces around it. A # that
 * starts a word begins a comment. */
static char *script_rest(char *p)
{
    while (*p == ' ' || *p == '\t')
        p++;
    char *end = p;
    while (*end && *end != '#')
    {
        end = script_outside(end, " \t");
        while (*end == ' ' || *end == '\t')
            end++;
    }
    while (end > p && (end[-1] == ' ' || end[-1] == '\t'))
        end--;
    *end = 0;
    return p;
}

/* What a condition that does not hold is instead. */
static const char *script_is(int64_t value, const expr_compared_t *compared)
{
    static char text[96];
    if (compared->any)
        snprintf(text, sizeof text, "it is %lld %s %lld", (long long)compared->x, compared->op,
                 (long long)compared->y);
    else
        snprintf(text, sizeof text, "it is %lld", (long long)value);
    return text;
}

/* Every number is an expression. */
static bool script_value(char *word, long *out)
{
    int64_t v;
    if (!script_expr(word, &v) || (long)v != v)
        return false;
    *out = (long)v;
    return true;
}

static bool script_number(char **p, long *out)
{
    char *word = script_word(p);
    return word && script_value(word, out);
}

/* The place of a number in memory, as xram.uint16(ball). */
static bool script_number_place(char **p, const char *cmd, script_place_t *out)
{
    char *word = script_word(p);
    if (!word)
        return script_error("%s wants a number in memory, such as uint8(lives)", cmd);
    script_depth = 0;
    expr_status_t st = expr_place(word, strlen(word), &script_host);
    if (st == EXPR_BAD && strchr(word, '(') == NULL)
        return script_error("%s wants a number in memory, such as uint8(lives), not '%s'", cmd, word);
    if (st != EXPR_OK)
        return script_expr_error(st, word, (int)strlen(word));
    *out = script_place;
    return true;
}

/* The next number of a list, checked against the size of the numbers. */
static bool script_listed(char **p, const script_place_t *place, int64_t *value)
{
    int bits = 8 * expr_type_size(place->type);
    char *word = script_word(p);
    if (!script_expr(word, value))
        return false;
    if (*value < -(1ll << (bits - 1)) || *value >= 1ll << bits)
        return script_error("%lld does not fit in %d bits", (long long)*value, bits);
    return true;
}

/* Moves on to the next number of a list. */
static bool script_onward(script_place_t *place, bool more)
{
    long next = (long)place->addr + expr_type_size(place->type);
    if (more && next + expr_type_size(place->type) > 0x10000)
        return script_error("this runs past the end of memory");
    place->addr = (uint16_t)next;
    if (more && script_unassigned(place->space, next))
        return script_error("$%04lX is unassigned", next);
    return true;
}

static bool script_read_only(const script_place_t *place)
{
    if (place->space == SCRIPT_BUS || place->space == SCRIPT_XBUS)
        return script_error("%s is only for poke", place->space == SCRIPT_BUS ? "bus" : "xbus");
    return true;
}

/* A plain poke sets what a read finds. bus: stores the way the 6502 does, so
 * a register does what a store to it does, and sram[] takes every byte the
 * way sram_tick does. */
static void script_poke(script_space_t space, uint16_t addr, uint8_t value)
{
    if (space == SCRIPT_XRAM)
        xram[addr] = value;
    else if (space == SCRIPT_XBUS)
        ria_xram_write(addr, value);
    else if (space == SCRIPT_BUS)
    {
        sram[addr] = value;
        if (addr >= RIA_MMAP_LO)
            ria_reg_write(addr, value);
        else if (addr >= VIA_MMAP_LO)
            via_reg_write(addr, value);
    }
    else if (addr >= RIA_MMAP_LO)
        REGS(addr) = value;
    else if (addr >= VIA_MMAP_LO)
        via_reg_poke(addr, value);
    else
        sram[addr] = value;
}

static void script_put_le(uint32_t v, int bytes)
{
    for (int i = 0; i < bytes; i++)
        fputc((int)(v >> (8 * i)) & 0xFF, script_wav);
}

/* The sound the frame just run made, taken after every frame the script
 * runs: SCRIPT_AUD_FRAMES sample frames, one more or one fewer where the
 * rates fall that way. The window holds two frames, so none is dropped.
 * With --mute it is SCRIPT_AUD_FRAMES of silence. */
void script_listen(void)
{
    float out[SCRIPT_AUD_FRAMES * 2 * 2];
    int n = aud_render(out, SCRIPT_AUD_FRAMES * 2);
    if (!script_wav)
        return;
    if (!n)
        n = SCRIPT_AUD_FRAMES;
    /* aud_render divides a 16-bit sample by 32768, so this gives it back
     * exactly. */
    for (int i = 0; i < n * 2; i++)
        script_put_le((uint16_t)(int16_t)(out[i] * 32768.0f), 2);
    script_wav_frames += (uint32_t)n;
}

/* The script's controllers, each at its own player (event_gamepads,
 * fixed). */
static void script_gamepad_publish(void)
{
    event_gamepads_t pads = {.n = GAMEPAD_PLAYERS, .opened = true, .fixed = true};
    for (int player = 0; player < GAMEPAD_PLAYERS; player++)
        if (script_gamepad[player].connected)
            pads.pad[player] = (gamepad_host_t){
                .id = (uint64_t)player + 1,
                .dpad = script_gamepad[player].dpad,
                .button0 = script_gamepad[player].button0,
                .button1 = script_gamepad[player].button1,
                .lx = (int8_t)script_gamepad[player].lx,
                .ly = (int8_t)script_gamepad[player].ly,
                .rx = (int8_t)script_gamepad[player].rx,
                .ry = (int8_t)script_gamepad[player].ry,
                .lt = (uint8_t)script_gamepad[player].lt,
                .rt = (uint8_t)script_gamepad[player].rt,
                .type = script_gamepad[player].type,
                .sticks = script_gamepad[player].sticks,
            };
    event_gamepads(&pads);
}

static const struct
{
    const char *name;
    gamepad_button_t button;
} gamepad_names[] = {
    {"up", GAMEPAD_BTN_DPAD_UP},
    {"down", GAMEPAD_BTN_DPAD_DOWN},
    {"left", GAMEPAD_BTN_DPAD_LEFT},
    {"right", GAMEPAD_BTN_DPAD_RIGHT},
    {"a", GAMEPAD_BTN_A},
    {"b", GAMEPAD_BTN_B},
    {"c", GAMEPAD_BTN_C},
    {"x", GAMEPAD_BTN_X},
    {"y", GAMEPAD_BTN_Y},
    {"z", GAMEPAD_BTN_Z},
    {"l1", GAMEPAD_BTN_L1},
    {"r1", GAMEPAD_BTN_R1},
    {"l2", GAMEPAD_BTN_L2},
    {"r2", GAMEPAD_BTN_R2},
    {"select", GAMEPAD_BTN_SELECT},
    {"start", GAMEPAD_BTN_START},
    {"home", GAMEPAD_BTN_HOME},
    {"l3", GAMEPAD_BTN_L3},
    {"r3", GAMEPAD_BTN_R3},
};

static bool gamepad_button_from_name(const char *name, gamepad_button_t *button)
{
    if (!name)
        return false;
    for (size_t i = 0; i < sizeof gamepad_names / sizeof gamepad_names[0]; i++)
        if (!strcasecmp(name, gamepad_names[i].name))
        {
            *button = gamepad_names[i].button;
            return true;
        }
    return false;
}

static bool script_cmd_gamepad(char *p)
{
    long player;
    if (!script_number(&p, &player) || player < 0 || player > 3)
        return script_error("pad wants a player 0-3");
    char *verb = script_word(&p);
    if (!verb)
        return script_error("pad wants connect, disconnect, press, release, stick or trigger");
    if (!strcasecmp(verb, "connect") || !strcasecmp(verb, "disconnect"))
    {
        bool connect = !strcasecmp(verb, "connect");
        memset(&script_gamepad[player], 0, sizeof script_gamepad[player]);
        script_gamepad[player].connected = connect;
        char *word;
        while (connect && (word = script_word(&p)) != NULL)
        {
            if (!strcasecmp(word, "sticks"))
                script_gamepad[player].sticks = true;
            else if (!strcasecmp(word, "western"))
                script_gamepad[player].type = GAMEPAD_TYPE_WESTERN;
            else if (!strcasecmp(word, "eastern"))
                script_gamepad[player].type = GAMEPAD_TYPE_EASTERN;
            else if (!strcasecmp(word, "playstation"))
                script_gamepad[player].type = GAMEPAD_TYPE_PLAYSTATION;
            else
                return script_error("pad connect wants western, eastern, "
                                 "playstation or sticks, not '%s'",
                                 word);
        }
        if (!script_end(p))
            return false;
        script_gamepad_publish();
        return true;
    }
    if (!script_gamepad[player].connected)
        return script_error("pad %ld is not connected", player);
    if (!strcasecmp(verb, "press") || !strcasecmp(verb, "release"))
    {
        bool down = !strcasecmp(verb, "press");
        char *name;
        int count = 0;
        while ((name = script_word(&p)) != NULL)
        {
            gamepad_button_t button;
            if (!gamepad_button_from_name(name, &button))
                return script_error("unknown pad button '%s'", name);
            gamepad_button_apply(button, down, &script_gamepad[player].dpad,
                                 &script_gamepad[player].button0, &script_gamepad[player].button1);
            count++;
        }
        if (!count)
            return script_error("pad %s wants a button name", verb);
    }
    else if (!strcasecmp(verb, "stick"))
    {
        long v[4];
        for (int i = 0; i < 4; i++)
            if (!script_number(&p, &v[i]) || v[i] < -128 || v[i] > 127)
                return script_error("pad stick wants lx ly rx ry, each -128..127");
        if (!script_end(p))
            return false;
        script_gamepad[player].lx = (int)v[0];
        script_gamepad[player].ly = (int)v[1];
        script_gamepad[player].rx = (int)v[2];
        script_gamepad[player].ry = (int)v[3];
    }
    else if (!strcasecmp(verb, "trigger"))
    {
        long v[2];
        for (int i = 0; i < 2; i++)
            if (!script_number(&p, &v[i]) || v[i] < 0 || v[i] > 255)
                return script_error("pad trigger wants lt rt, each 0..255");
        if (!script_end(p))
            return false;
        script_gamepad[player].lt = (int)v[0];
        script_gamepad[player].rt = (int)v[1];
    }
    else
        return script_error("unknown pad verb '%s'", verb);
    script_gamepad_publish();
    return true;
}

/* The script's mouse buttons, which every report of its mouse carries. */
static uint8_t script_mouse_buttons;

static bool script_cmd_mouse(char *p)
{
    char *verb = script_word(&p);
    if (verb && !strcasecmp(verb, "move"))
    {
        long dx, dy;
        if (!script_number(&p, &dx) || !script_number(&p, &dy))
            return script_error("mouse move wants dx dy");
        if (!script_end(p))
            return false;
        event_mouse(&(event_mouse_t){.dx = (int32_t)dx * MOUSE_ONE, .dy = (int32_t)dy * MOUSE_ONE,
                                     .buttons = script_mouse_buttons});
        return true;
    }
    if (verb && !strcasecmp(verb, "wheel"))
    {
        long wheel, pan = 0;
        if (!script_number(&p, &wheel))
            return script_error("mouse wheel wants a count");
        if (script_more(&p) && !script_number(&p, &pan))
            return script_error("mouse wheel wants a pan count");
        if (!script_end(p))
            return false;
        event_mouse(&(event_mouse_t){.wheel = (int16_t)wheel, .pan = (int16_t)pan,
                                     .buttons = script_mouse_buttons});
        return true;
    }
    if (verb && !strcasecmp(verb, "buttons"))
    {
        long mask;
        if (!script_number(&p, &mask) || mask < 0 || mask > 255)
            return script_error("mouse buttons wants a bitmap 0..255");
        if (!script_end(p))
            return false;
        script_mouse_buttons = (uint8_t)mask;
        event_mouse(&(event_mouse_t){.buttons = script_mouse_buttons});
        return true;
    }
    return script_error("mouse wants move, wheel or buttons");
}

static bool script_cmd_tablet(char *p)
{
    char *verb = script_word(&p);
    if (verb && !strcasecmp(verb, "at"))
    {
        long x, y, buttons = 0;
        if (!script_number(&p, &x) || !script_number(&p, &y))
            return script_error("tablet at wants x y");
        if (script_more(&p) && (!script_number(&p, &buttons) || buttons < 0 || buttons > 255))
            return script_error("tablet at wants a button bitmap 0..255");
        if (!script_end(p))
            return false;
        event_tablet(&(event_tablet_t){
            .n = 1,
            .host_cursor = true,
            .at = {{(int16_t)x, (int16_t)y, (uint8_t)(buttons | TABLET_FLAG_HOVER)}}});
        return true;
    }
    if (verb && !strcasecmp(verb, "touch"))
    {
        event_tablet_t touch = {0};
        int count = 0;
        char *word;
        while ((word = script_word(&p)) != NULL)
        {
            if (count == EVENT_CONTACTS)
                return script_error("tablet touch takes at most %d contacts", TABLET_MAX_CONTACTS);
            char *comma = script_outside(word, ",");
            if (!*comma)
                return script_error("tablet touch wants x,y pairs");
            *comma = 0;
            char *xs = word, *ys = comma + 1;
            long x, y;
            if (!script_number(&xs, &x) || !script_number(&ys, &y))
                return script_error("tablet touch wants x,y pairs");
            touch.at[count].x = (int16_t)x;
            touch.at[count].y = (int16_t)y;
            touch.at[count].flags = TABLET_FLAG_LEFT; /* tip down, no hover */
            count++;
        }
        touch.n = (uint8_t)count;
        event_tablet(&touch);
        return true;
    }
    if (verb && !strcasecmp(verb, "wheel"))
    {
        long wheel, pan = 0;
        if (!script_number(&p, &wheel))
            return script_error("tablet wheel wants a count");
        if (script_more(&p) && !script_number(&p, &pan))
            return script_error("tablet wheel wants a pan count");
        if (!script_end(p))
            return false;
        event_wheel(&(event_wheel_t){.wheel = (int16_t)wheel, .pan = (int16_t)pan});
        return true;
    }
    if (verb && !strcasecmp(verb, "clear"))
    {
        if (!script_end(p))
            return false;
        event_tablet(&(event_tablet_t){0});
        return true;
    }
    return script_error("tablet wants at, touch, wheel or clear");
}

/* The keys with a name instead of a character. Letters, digits, function
 * keys and the keypad's digits are computed below rather than listed. Only
 * the script language takes a key as text, so the table lives here and not in
 * core. */
static const struct
{
    const char *name;
    uint8_t hid;
} script_named[] = {
    {"enter", 0x28},
    {"escape", 0x29},
    {"backspace", 0x2A},
    {"tab", 0x2B},
    {"up", 0x52},
    {"down", 0x51},
    {"left", 0x50},
    {"right", 0x4F},
    {"home", 0x4A},
    {"end", 0x4D},
    {"insert", 0x49},
    {"delete", 0x4C},
    {"pageup", 0x4B},
    {"pagedown", 0x4E},
    {"kpenter", 0x58},
    {"space", 0x2C},
    {"minus", 0x2D},
    {"equal", 0x2E},
    {"leftbracket", 0x2F},
    {"rightbracket", 0x30},
    {"backslash", 0x31},
    {"semicolon", 0x33},
    {"apostrophe", 0x34},
    {"grave", 0x35},
    {"comma", 0x36},
    {"period", 0x37},
    {"slash", 0x38},
    {"capslock", 0x39},
    {"printscreen", 0x46},
    {"scrolllock", 0x47},
    {"pause", 0x48},
    {"numlock", 0x53},
    {"menu", 0x65},
    {"kpdivide", 0x54},
    {"kpmultiply", 0x55},
    {"kpsubtract", 0x56},
    {"kpadd", 0x57},
    {"kpdecimal", 0x63},
    {"kpequal", 0x67},
    {"lctrl", 0xE0},
    {"lshift", 0xE1},
    {"lalt", 0xE2},
    {"lsuper", 0xE3},
    {"rctrl", 0xE4},
    {"rshift", 0xE5},
    {"ralt", 0xE6},
    {"rsuper", 0xE7},
};

static int script_fkey_num(const char *name)
{
    if (name[0] != 'f' && name[0] != 'F')
        return 0;
    int n = 0;
    const char *p = name + 1;
    if (!*p)
        return 0;
    for (; *p; p++)
    {
        if (*p < '0' || *p > '9')
            return 0;
        n = n * 10 + (*p - '0');
    }
    return (n >= 1 && n <= 12) ? n : 0;
}

/* The usage a name means, or 0. */
static uint8_t script_key_from_name(const char *name)
{
    if (!name || !name[0])
        return 0;
    if (!name[1])
    {
        char c = name[0];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c + 32);
        if (c >= 'a' && c <= 'z')
            return (uint8_t)(0x04 + c - 'a');
        if (c >= '0' && c <= '9')
            return c == '0' ? 0x27 : (uint8_t)(0x1E + c - '1');
        return 0;
    }
    if ((name[0] == 'k' || name[0] == 'K') && (name[1] == 'p' || name[1] == 'P') &&
        name[2] >= '0' && name[2] <= '9' && !name[3])
        return name[2] == '0' ? 0x62 : (uint8_t)(0x59 + name[2] - '1');
    int f = script_fkey_num(name);
    if (f)
        return (uint8_t)(0x3A + f - 1);
    for (size_t i = 0; i < sizeof script_named / sizeof script_named[0]; i++)
        if (!strcasecmp(name, script_named[i].name))
            return script_named[i].hid;
    return 0;
}

/* The lock a script names, as its KEYBOARD_LED_ bit, or 0. */
static uint8_t script_lock_from_name(const char *name)
{
    if (!name)
        return 0;
    if (!strcasecmp(name, "num"))
        return KEYBOARD_LED_NUMLOCK;
    if (!strcasecmp(name, "caps"))
        return KEYBOARD_LED_CAPSLOCK;
    if (!strcasecmp(name, "scroll"))
        return KEYBOARD_LED_SCROLLLOCK;
    return 0;
}

/* The program gets the registers back that it had before `call`. */
static void script_put_back(void)
{
    if (!script_called.returned)
        return;
    w65c02_t *cpu = cpu_chip();
    w65c02_set_a(cpu, script_called.kept.a);
    w65c02_set_x(cpu, script_called.kept.x);
    w65c02_set_y(cpu, script_called.kept.y);
    w65c02_set_p(cpu, script_called.kept.p);
    script_called.returned = false;
}

/* Run one command line. False on a bad line or a failed assertion, either of
 * which ends the run. */
static bool script_command(const char *line)
{
    char buf[SCRIPT_LINE_MAX];
    snprintf(buf, sizeof buf, "%s", line);
    char *end = buf + strlen(buf);
    while (end > buf && (end[-1] == '\n' || end[-1] == '\r' ||
                         end[-1] == ' ' || end[-1] == '\t'))
        *--end = 0;

    char *p = buf;
    char *cmd = script_word(&p);
    if (!cmd || cmd[0] == '#')
        return true;

    if (!strcasecmp(cmd, "run"))
    {
        long frames = 1;
        if (script_more(&p) && (!script_number(&p, &frames) || frames < 0))
            return script_error("run wants a frame count");
        script_wait = SCRIPT_FRAMES;
        script_budget = (unsigned long)frames;
        return script_end(p);
    }

    if (!strcasecmp(cmd, "wait"))
    {
        /* A form that does not match leaves the line for the next one, so a
         * name spelled exit needs parentheses to be an address. */
        if (script_keyword(&p, "exit"))
        {
            long frames = SCRIPT_WAIT_FRAMES;
            if (script_more(&p) && (!script_number(&p, &frames) || frames < 0))
                return script_error("wait exit wants a frame budget");
            script_wait = SCRIPT_EXIT;
            script_budget = (unsigned long)frames;
            return script_end(p);
        }
        if (script_keyword(&p, "at"))
        {
            char *word = script_word(&p);
            int64_t addr;
            if (!word)
                return script_error("wait at wants an address");
            if (!script_expr(word, &addr))
                return false;
            if (addr < 0 || addr > 0xFFFF)
                return script_error("%s is %lld, which is outside memory", word, (long long)addr);
            if (script_seen[0].any && script_seen[0].xram)
                return script_error("%s is in XRAM", word);
            long frames = SCRIPT_WAIT_FRAMES;
            if (script_more(&p) && (!script_number(&p, &frames) || frames < 0))
                return script_error("wait at wants a frame budget");
            script_stop = (uint16_t)addr;
            script_stop_overlay = script_seen[0].any ? script_seen[0].overlay : OVERLAY_NONE;
            script_wait = SCRIPT_AT;
            script_budget = (unsigned long)frames;
            return script_end(p);
        }
        char *before = p;
        script_cap_t *cap = script_stream(&p);
        if (script_text(&p, script_needle, sizeof script_needle, &script_needle_len))
        {
            if (!script_needle_len)
                return script_error("wait wants a quoted string");
            script_wait_cap = cap;
            script_wait = SCRIPT_TEXT;
        }
        else if (p != before)
            return script_error("wait %s wants a quoted string",
                                script_cap_names[cap - script_cap]);
        else
        {
            p = script_rest(p);
            if (!*p)
                return script_error("wait wants a quoted string, exit, at, or an expression");
            int64_t now;
            const char *rest;
            if (!script_expr_rest(p, &now, &rest, NULL))
                return false;
            size_t len = (size_t)(rest - p);
            memcpy(script_condition, p, len);
            p += len;
            while (len && (script_condition[len - 1] == ' ' || script_condition[len - 1] == '\t'))
                len--;
            script_condition[len] = 0;
            script_wait = SCRIPT_TRUE;
        }
        long frames = SCRIPT_WAIT_FRAMES;
        if (script_more(&p) && (!script_number(&p, &frames) || frames < 0))
            return script_error("wait wants a frame budget");
        script_budget = (unsigned long)frames;
        return script_end(p);
    }

    if (!strcasecmp(cmd, "call"))
    {
        char *word = script_word(&p);
        int64_t addr;
        if (!word)
            return script_error("call wants an address");
        if (!script_expr(word, &addr))
            return false;
        const script_seen_t seen = script_seen[0];
        if (addr < 0 || addr > 0xFFFF)
            return script_error("%s is %lld, which is outside memory", word, (long long)addr);
        if (seen.any && seen.xram)
            return script_error("%s is in XRAM", word);
        if (seen.any && seen.overlay >= 0)
        {
            program_look();
            if (!overlays_visible(program_overlays(), seen.overlay))
                return script_error("%s is not loaded", program_overlays()->at[seen.overlay].name);
        }
        if (!sys_running())
            return script_error("the program does not run");
        long *const registers[] = {&script_called.a, &script_called.x, &script_called.y};
        for (int i = 0; i < 3; i++)
        {
            *registers[i] = -1;
            if (script_more(&p) && (!script_number(&p, registers[i]) || *registers[i] < 0 || *registers[i] > 255))
                return script_error("call wants A, X and Y from 0 to 255");
        }
        script_called.addr = (uint16_t)addr;
        script_wait = SCRIPT_CALL;
        script_budget = SCRIPT_WAIT_FRAMES;
        return script_end(p);
    }

    if (!strcasecmp(cmd, "expect") || !strcasecmp(cmd, "expect-not"))
    {
        bool want = !strcasecmp(cmd, "expect");
        if (script_keyword(&p, "exit"))
        {
            long code;
            if (!script_number(&p, &code))
                return script_error("%s exit wants an exit code", cmd);
            if (!script_end(p))
                return false;
            if (!script_exited())
                return script_error("the program has not exited");
            int got = proc_get_exit_code();
            if (want && got != code)
                return script_error("exit code %d, expected %ld", got, code);
            if (!want && got == code)
                return script_error("did not expect exit code %d", got);
            return true;
        }
        if (script_keyword(&p, "lock"))
        {
            char *which = script_word(&p);
            uint8_t bit = script_lock_from_name(which);
            if (!bit)
                return script_error("%s lock wants num, caps or scroll", cmd);
            bool on = script_keyword(&p, "on");
            if (!on && !script_keyword(&p, "off"))
                return script_error("%s lock wants on or off", cmd);
            if (!script_end(p))
                return false;
            bool got = keyboard_get_locks() & bit;
            if (want && got != on)
                return script_error("%s lock is %s, expected %s", which,
                                    got ? "on" : "off", on ? "on" : "off");
            if (!want && got == on)
                return script_error("did not expect %s lock %s", which,
                                    on ? "on" : "off");
            return true;
        }
        if (script_keyword(&p, "clip"))
        {
            char text[SCRIPT_LINE_MAX], shown[4 * sizeof text];
            if (!script_string(&p, text, sizeof text))
                return script_error("%s clip wants a quoted string", cmd);
            if (!script_end(p))
                return false;
            /* A script runs with no window, where the clipboard is one
             * the emulator keeps (app/clip.c). */
            const char *got = host_clipboard_get();
            script_printable(shown, sizeof shown, text, strlen(text));
            if (want && strcmp(got, text))
            {
                char held[4 * sizeof text];
                script_printable(held, sizeof held, got, strlen(got));
                return script_error("the clipboard holds \"%s\", expected \"%s\"", held, shown);
            }
            if (!want && !strcmp(got, text))
                return script_error("did not expect the clipboard to hold \"%s\"", shown);
            return true;
        }
        char *before = p;
        script_cap_t *cap = script_stream(&p);
        char text[256], shown[4 * sizeof text];
        size_t len;
        bool quoted = script_text(&p, text, sizeof text, &len);
        if (!quoted && p == before && *(p = script_rest(p)) && *p != '"')
        {
            int64_t value;
            expr_compared_t compared;
            if (!script_expr_rest(p, &value, NULL, &compared))
                return false;
            if (want && !value)
                return script_error("expected %s; %s", p, script_is(value, &compared));
            if (!want && value)
                return script_error("did not expect %s", p);
            return true;
        }
        if (!quoted || !len)
            return script_error("%s wants a quoted string", cmd);
        if (!script_end(p))
            return false;
        char *found = script_find(cap, text, len);
        script_printable(shown, sizeof shown, text, len);
        if (want && !found)
            return script_error("expected \"%s\"%s", shown, script_on(cap));
        if (!want && found)
            return script_error("did not expect \"%s\"%s", shown, script_on(cap));
        if (found)
            script_cap_take(cap, found + len);
        return true;
    }

    /* Captured output stays until a check takes it, so a script that starts
     * over discards what the last program wrote. */
    if (!strcasecmp(cmd, "discard"))
    {
        int from = 0, to = 3;
        char *name = script_word(&p);
        if (name)
        {
            for (from = 0; from < 3 && strcasecmp(name, script_cap_names[from]); from++)
                ;
            if (from == 3)
                return script_error("discard wants stdout, stderr or console");
            to = from + 1;
        }
        if (!script_end(p))
            return false;
        for (int i = from; i < to; i++)
            script_cap[i].len = 0;
        return true;
    }

    /* The seed of the program's RNG, which takes effect at its next draw. An
     * int64_t, because a long is 32 bits on Windows. */
    if (!strcasecmp(cmd, "seed"))
    {
        char *word = script_word(&p);
        int64_t seed;
        if (!word)
            return script_error("seed wants a number from 0 to 4294967295");
        if (!script_expr(word, &seed))
            return false;
        if (seed < 0 || seed > UINT32_MAX)
            return script_error("seed wants a number from 0 to 4294967295");
        if (!script_end(p))
            return false;
        script_rng_seed = (uint32_t)seed;
        script_rng_set = true;
        sys_random_set(script_rng_seed);
        return true;
    }

    if (!strcasecmp(cmd, "eof"))
    {
        long frames = SCRIPT_WAIT_FRAMES;
        if (script_more(&p) && (!script_number(&p, &frames) || frames < 0))
            return script_error("eof wants a frame budget");
        script_wait = SCRIPT_EOF;
        script_budget = (unsigned long)frames;
        return script_end(p);
    }

    if (!strcasecmp(cmd, "type"))
    {
        if (!script_string(&p, script_typing, sizeof script_typing))
            return script_error("type wants a quoted string");
        long frames = SCRIPT_WAIT_FRAMES;
        if (script_more(&p) && (!script_number(&p, &frames) || frames < 0))
            return script_error("type wants a frame budget");
        if (!script_end(p))
            return false;
        /* The keyboard's queue takes the text whole, in its place among
         * the keys, or waits here until it has room. */
        script_wait = SCRIPT_TYPING;
        script_budget = (unsigned long)frames;
        return true;
    }


    /* The host's clipboard, which with no window is one the emulator keeps
     * for itself. */
    if (!strcasecmp(cmd, "clip"))
    {
        char text[SCRIPT_LINE_MAX];
        if (!script_keyword(&p, "set"))
            return script_error("clip wants set");
        if (!script_string(&p, text, sizeof text))
            return script_error("clip set wants a quoted string");
        if (!script_end(p))
            return false;
        host_clipboard_set(text);
        return true;
    }

    if (!strcasecmp(cmd, "key"))
    {
        char *name = script_word(&p);
        if (!name)
            return script_error("key wants a key name");
        uint8_t modifier = 0;
        char *plus;
        while ((plus = strrchr(name, '+')) != NULL)
        {
            *plus = 0;
            if (!strcasecmp(plus + 1, "ctrl"))
                modifier |= KEYBOARD_MODIFIER_LEFTCTRL;
            else if (!strcasecmp(plus + 1, "shift"))
                modifier |= KEYBOARD_MODIFIER_LEFTSHIFT;
            else if (!strcasecmp(plus + 1, "alt"))
                modifier |= KEYBOARD_MODIFIER_LEFTALT;
            else if (!strcasecmp(plus + 1, "cmd"))
                modifier |= KEYBOARD_MODIFIER_LEFTGUI;
            else
                return script_error("unknown modifier '%s'", plus + 1);
        }
        uint8_t hid = script_key_from_name(name);
        if (!hid)
            return script_error("unknown key '%s'", name);
        if (!script_end(p))
            return false;
        /* A script has no system to give the key's character, so every key
         * is a US keyboard's. */
        if (hostkey_press(hid, modifier, false, true) != HOSTKEY_NONE)
            return true;
        return script_error("'%s' sends nothing", name);
    }

    if (!strcasecmp(cmd, "press") || !strcasecmp(cmd, "release"))
    {
        bool down = !strcasecmp(cmd, "press");
        char *name;
        int count = 0;
        while ((name = script_word(&p)) != NULL)
        {
            uint8_t hid = script_key_from_name(name);
            if (!hid)
            {
                /* A word that is neither a key nor a known name is an
                 * unknown key, not an unknown name. */
                int64_t value;
                if (!*script_name_end(name) &&
                    script_lookup(EXPR_NAME, name, strlen(name), &value) == EXPR_UNKNOWN)
                    return script_error("unknown key '%s'", name);
                char *num = name;
                long usage;
                if (!script_number(&num, &usage) || usage < 4 || usage > 255)
                    return script_error("unknown key '%s'", name);
                hid = (uint8_t)usage;
            }
            /* The key goes into the keyboard's bitmap only; text is typed
             * with type. */
            event_key(&(event_key_t){.usage = hid, .down = down});
            count++;
        }
        if (!count)
            return script_error("%s wants a key name", cmd);
        return true;
    }

    if (!strcasecmp(cmd, "lock"))
    {
        uint8_t bit = script_lock_from_name(script_word(&p));
        if (!bit)
            return script_error("lock wants num, caps or scroll");
        uint8_t locks = keyboard_get_locks() ^ bit;
        if (script_keyword(&p, "on"))
            locks |= bit;
        else if (script_keyword(&p, "off"))
            locks &= (uint8_t)~bit;
        if (!script_end(p))
            return false;
        event_locks(locks);
        return true;
    }

    if (!strcasecmp(cmd, "pad"))
        return script_cmd_gamepad(p);
    if (!strcasecmp(cmd, "mouse"))
        return script_cmd_mouse(p);
    if (!strcasecmp(cmd, "tablet"))
        return script_cmd_tablet(p);

    if (!strcasecmp(cmd, "peek"))
    {
        script_place_t place;
        if (!script_number_place(&p, "peek", &place) || !script_read_only(&place))
            return false;
        const uint16_t first = place.addr;
        if (!script_more(&p))
            return script_error("peek wants the numbers that are there");
        while (script_more(&p))
        {
            int64_t want;
            if (!script_listed(&p, &place, &want))
                return false;
            int64_t got = script_get(&place);
            if (got != want)
                return script_error("$%04X+%d is %lld, expected %lld", first,
                                    (place.addr - first) / expr_type_size(place.type), (long long)got,
                                    (long long)want);
            if (!script_onward(&place, script_more(&p)))
                return false;
        }
        return true;
    }

    if (!strcasecmp(cmd, "poke"))
    {
        script_place_t place;
        if (!script_number_place(&p, "poke", &place))
            return false;
        if (!script_more(&p))
            return script_error("poke wants the numbers to write");
        while (script_more(&p))
        {
            int64_t value;
            if (!script_listed(&p, &place, &value))
                return false;
            for (int i = 0; i < expr_type_size(place.type); i++)
                script_poke(place.space, (uint16_t)(place.addr + i), (uint8_t)(value >> (8 * i)));
            if (!script_onward(&place, script_more(&p)))
                return false;
        }
        overlays_unseen(program_overlays());
        return true;
    }

    if (!strcasecmp(cmd, "reply"))
    {
        bool on = true;
        char *word = script_word(&p);
        if (word && !strcasecmp(word, "off"))
            on = false;
        else if (word && strcasecmp(word, "on"))
            return script_error("reply wants on or off");
        if (!script_end(p))
            return false;
        script_replies = on;
        return true;
    }

    /* The value of an expression, for a driver. */
    if (!strcasecmp(cmd, "eval"))
    {
        int64_t value;
        p = script_rest(p);
        if (!*p)
            return script_error("eval wants an expression");
        if (!script_expr(p, &value))
            return false;
        printf(script_replies ? "ok %lld\n" : "%lld\n", (long long)value);
        fflush(stdout);
        script_answered = script_replies;
        return true;
    }

    if (!strcasecmp(cmd, "dump"))
    {
        script_place_t place;
        long count = 1;
        if (!script_number_place(&p, "dump", &place) || !script_read_only(&place))
            return false;
        if (script_more(&p) && (!script_number(&p, &count) || count < 1))
            return script_error("dump wants how many");
        if (!script_end(p))
            return false;
        long bytes = count * expr_type_size(place.type);
        if (place.addr + bytes > 0x10000)
            return script_error("this runs past the end of memory");
        for (long i = 0; i < bytes; i++)
            if (script_unassigned(place.space, place.addr + i))
                return script_error("$%04lX is unassigned", place.addr + i);
        if (script_replies)
            printf("ok");
        for (long i = 0; i < bytes; i++)
            printf("%s%02X", i || script_replies ? " " : "",
                   script_peek(place.space, (uint16_t)(place.addr + i)));
        printf("\n");
        fflush(stdout);
        script_answered = script_replies;
        return true;
    }

    if (!strcasecmp(cmd, "status"))
    {
        if (!script_end(p))
            return false;
        char status[SCRIPT_STATUS_SIZE];
        script_status(status, sizeof status);
        printf(script_replies ? "ok %s\n" : "%s\n", status);
        fflush(stdout);
        script_answered = script_replies;
        return true;
    }

    /* The canvas is checked against a remembered hash rather than a literal
     * one, because a hash written into a script is invalidated by every
     * unrelated rendering change. A driver that wants the number reads
     * `crc`. */
    if (!strcasecmp(cmd, "crc") || !strcasecmp(cmd, "mark") ||
        !strcasecmp(cmd, "expect-same") || !strcasecmp(cmd, "expect-changed"))
    {
        if (!script_end(p))
            return false;
        uint32_t crc;
        if (!vga_frame_crc(&crc))
            return script_error("no framebuffer to hash");
        if (!strcasecmp(cmd, "crc"))
        {
            printf(script_replies ? "ok %08X\n" : "%08X\n", crc);
            fflush(stdout);
            script_answered = script_replies;
            return true;
        }
        if (!strcasecmp(cmd, "mark"))
        {
            script_mark = crc;
            script_marked = true;
            return true;
        }
        if (!script_marked)
            return script_error("%s wants a mark first", cmd);
        bool same = crc == script_mark;
        if (same != !strcasecmp(cmd, "expect-same"))
            return script_error("the canvas %s since the mark", same ? "has not changed" : "changed");
        return true;
    }

    if (!strcasecmp(cmd, "wav"))
    {
        char path[SCRIPT_LINE_MAX];
        if (!script_string(&p, path, sizeof path) || !path[0])
            return script_error("wav wants a quoted path");
        long frames = 1;
        if (script_more(&p) && (!script_number(&p, &frames) || frames < 0 ||
                                frames > SCRIPT_WAV_MAX_FRAMES))
            return script_error("wav wants a frame count");
        if (!script_end(p))
            return false;
        script_wav = os_fopen(path, "wb");
        if (!script_wav)
            return script_error("cannot write '%s'", path);
        uint32_t data = (uint32_t)frames * SCRIPT_AUD_FRAMES * 4;
        fwrite("RIFF", 1, 4, script_wav);
        script_put_le(36 + data, 4);
        fwrite("WAVEfmt ", 1, 8, script_wav);
        script_put_le(16, 4);
        script_put_le(1, 2); /* PCM */
        script_put_le(2, 2); /* stereo */
        script_put_le(SCRIPT_AUD_RATE, 4);
        script_put_le(SCRIPT_AUD_RATE * 4, 4);
        script_put_le(4, 2);
        script_put_le(16, 2);
        fwrite("data", 1, 4, script_wav);
        script_put_le(data, 4);
        script_wav_frames = 0;
        script_wait = SCRIPT_WAV;
        script_budget = (unsigned long)frames;
        return true;
    }

    if (!strcasecmp(cmd, "shot"))
    {
        char path[SCRIPT_LINE_MAX]; /* a token cannot outrun its own line */
        if (!script_string(&p, path, sizeof path))
            return script_error("shot wants a quoted path");
        if (!script_end(p))
            return false;
        const uint32_t *fb = vga_get_framebuffer();
        if (!fb)
            return script_error("no framebuffer to write");
        int w, h;
        vga_canvas_size(&w, &h);
        if (!png_write(path, w, h, fb))
            return script_error("cannot write '%s'", path);
        return true;
    }

    if (!strcasecmp(cmd, "state"))
    {
        char *what = script_word(&p);
        if (!what || (strcasecmp(what, "save") && strcasecmp(what, "load")))
            return script_error("state wants save or load");
        bool saving = !strcasecmp(what, "save");
        char path[SCRIPT_LINE_MAX];
        if (!script_string(&p, path, sizeof path) || !path[0])
            return script_error("state %s wants a quoted path",
                                saving ? "save" : "load");
        if (!script_end(p))
            return false;
        const char *why = "";
        if (saving)
            script_put_back();
        if (saving ? !state_save_file(path, &why) : !state_load_file(path, &why))
            return script_error("cannot %s '%s': %s", saving ? "save" : "load",
                                path, why);
        /* A loaded machine that runs has a program that will make an exit
         * of its own, whatever stopped the machine before. */
        if (!saving && sys_running())
            script_halted = false;
        if (!saving)
            dbg_continue();
        script_called.returned = false;
        return true;
    }

    /* The script is UTF-8, and the path, a drive path, is converted to OEM,
     * which only ever shortens it. */
    if (!strcasecmp(cmd, "load"))
    {
        char path[SCRIPT_LINE_MAX], oem[SCRIPT_LINE_MAX];
        if (!script_string(&p, path, sizeof path) || !path[0])
            return script_error("load wants a quoted path");
        if (!script_end(p))
            return false;
        oem_from_utf8(path, oem, sizeof oem);
        /* A running program would have its memory written out from under it,
         * so a load happens only between programs. */
        if (sys_active())
            return script_error("load wants a stopped machine");
        /* The program runs from a drive, so nothing names the ROM on no
         * drive from before, and its savestates name none. */
        nodrive_clear();
        if (!proc_boot(oem, 0, NULL, 0))
        {
            const char *why = proc_boot_error();
            return script_error("%.*s", (int)strcspn(why, "\n"), why);
        }
        script_halted = false;
        script_called.returned = false;
        dbg_continue();
        sys_commit();
        /* The names now come from the new program's ELF file. The machine
         * takes either slash, so the way to that file does too. */
        char host[SCRIPT_LINE_MAX];
        snprintf(host, sizeof host, "%s", strncasecmp(path, "FS:", 3) ? path : path + 3);
#ifndef _WIN32
        for (char *s = host; *s; s++)
            if (*s == '\\')
                *s = '/';
#endif
        program_open_beside(host);
        return true;
    }

    if (!strcasecmp(cmd, "sys"))
    {
        char *what = script_word(&p);
        if (!what || (strcasecmp(what, "run") && strcasecmp(what, "stop") &&
                      strcasecmp(what, "break")))
            return script_error("sys wants run, stop or break");
        if (!script_end(p))
            return false;
        /* A stop of a machine that already stopped keeps its exit. */
        if (!strcasecmp(what, "run"))
            script_halted = false;
        else if (sys_running())
            script_halted = true;
        script_put_back();
        dbg_continue();
        if (!strcasecmp(what, "run"))
            sys_run();
        else if (!strcasecmp(what, "stop"))
            sys_stop();
        else
            proc_break();
        sys_commit();
        return true;
    }

    if (!strcasecmp(cmd, "profile"))
    {
        char *what = script_word(&p);
        if (!what || (strcasecmp(what, "start") && strcasecmp(what, "stop") &&
                      strcasecmp(what, "dump")))
            return script_error("profile wants start, stop or dump");
        if (!strcasecmp(what, "dump"))
        {
            char path[SCRIPT_LINE_MAX]; /* a token cannot outrun its own line */
            if (!script_string(&p, path, sizeof path))
                return script_error("profile dump wants a quoted path");
            if (!script_end(p))
                return false;
            FILE *out = os_fopen(path, "w");
            if (!out)
                return script_error("cannot write '%s'", path);
            prof_write(out);
            if (fclose(out))
                return script_error("cannot write '%s'", path);
            return true;
        }
        if (!script_end(p))
            return false;
        if (!strcasecmp(what, "start"))
            prof_start();
        else
            prof_stop();
        return true;
    }

    return script_error("unknown command '%s'", cmd);
}

/* Whether the 6502 is where `wait at` waits for it. */
static bool script_reached(uint16_t pc)
{
    (void)pc;
    if (script_stop_overlay < 0)
        return true;
    program_look();
    return overlays_visible(program_overlays(), script_stop_overlay);
}

/* The routine returns to where the program stands, with the stack as it was. */
static bool script_returned(uint16_t pc)
{
    (void)pc;
    return w65c02_s(cpu_chip()) == script_called.kept.s;
}

/* Calls the routine as a jsr does, once the 6502 stands between two
 * instructions. */
static void script_begin_call(void)
{
    w65c02_t *cpu = cpu_chip();
    const uint16_t pc = w65c02_pc(cpu);
    script_called.kept.pc = pc;
    script_called.kept.a = w65c02_a(cpu);
    script_called.kept.x = w65c02_x(cpu);
    script_called.kept.y = w65c02_y(cpu);
    script_called.kept.s = w65c02_s(cpu);
    script_called.kept.p = w65c02_p(cpu);
    script_called.kept.hold = cpu_hold();
    script_called.kept.interrupts = bus_interrupts();
    script_called.runs = true;
    uint8_t s = script_called.kept.s;
    sram[0x100 + s] = (uint8_t)((uint16_t)(pc - 1) >> 8);
    sram[0x100 + (uint8_t)(s - 1)] = (uint8_t)(pc - 1);
    w65c02_set_s(cpu, (uint8_t)(s - 2));
    if (script_called.a >= 0)
        w65c02_set_a(cpu, (uint8_t)script_called.a);
    if (script_called.x >= 0)
        w65c02_set_x(cpu, (uint8_t)script_called.x);
    if (script_called.y >= 0)
        w65c02_set_y(cpu, (uint8_t)script_called.y);
    bus_goto(script_called.addr);
    dbg_clear_breakpoints();
    dbg_set_break_filter(script_returned);
    dbg_add_breakpoint(pc);
    dbg_continue();
}

/* A command that waits lets a machine run on that `wait at` or `call` stopped. */
static void script_run_on(void)
{
    if (script_wait == SCRIPT_IDLE)
        return;
    script_put_back();
    if (script_wait == SCRIPT_CALL)
    {
        script_called.runs = false;
        dbg_set_active(true);
        uint16_t pc;
        uint8_t sp;
        if (cpu_fetch(&pc, &sp, false) != CPU_FETCH_NONE)
            script_begin_call();
        else
            dbg_request_pause();
        return;
    }
    dbg_clear_breakpoints();
    dbg_continue();
    dbg_set_active(script_wait == SCRIPT_AT);
    if (script_wait == SCRIPT_AT)
    {
        dbg_set_break_filter(script_reached);
        dbg_add_breakpoint(script_stop);
    }
}

static bool script_spend(void)
{
    if (!script_budget)
        return false;
    script_budget--;
    return true;
}

/* An exhausted budget is how a 'run' finishes; on every other wait the same
 * counter is a timeout that fails the run rather than hanging it. */
static bool script_settle(void)
{
    switch (script_wait)
    {
    case SCRIPT_IDLE:
        return true;
    case SCRIPT_FRAMES:
        if (script_spend())
            return false;
        break;
    case SCRIPT_TEXT:
    {
        char *found = script_find(script_wait_cap, script_needle, script_needle_len);
        if (found)
        {
            script_cap_take(script_wait_cap, found + script_needle_len);
            break;
        }
        if (script_spend())
            return false;
        char shown[4 * sizeof script_needle];
        script_printable(shown, sizeof shown, script_needle, script_needle_len);
        return script_error("timed out waiting for \"%s\"%s", shown,
                            script_on(script_wait_cap));
    }
    case SCRIPT_TRUE:
    {
        int64_t value;
        expr_compared_t compared;
        if (!script_expr_rest(script_condition, &value, NULL, &compared))
            return false;
        if (value)
            break;
        if (script_spend())
            return false;
        return script_error("timed out waiting for %s; %s", script_condition,
                            script_is(value, &compared));
    }
    case SCRIPT_AT:
        if (dbg_is_stopped())
            break;
        if (script_spend())
            return false;
        return script_error("timed out waiting for the program to reach $%04X", script_stop);
    case SCRIPT_CALL:
        if (dbg_is_stopped() && script_called.runs)
        {
            script_called.returned = true;
            /* A WAI is over when its interrupt came during the call. */
            if (script_called.kept.hold == CPU_HOLD_STP ||
                (script_called.kept.hold == CPU_HOLD_WAI && script_called.kept.interrupts == bus_interrupts()))
                bus_goto_held(script_called.kept.pc, script_called.kept.hold);
            break;
        }
        if (dbg_is_stopped())
            script_begin_call();
        if (script_spend())
            return false;
        return script_error("timed out waiting for the call of $%04X to return", script_called.addr);
    case SCRIPT_TYPING:
        if (typed_text(script_typing))
            break;
        if (script_spend())
            return false;
        return script_error("timed out typing; the program is not reading its input");
    case SCRIPT_EXIT:
        if (script_exited())
            break;
        if (script_spend())
            return false;
        return script_error("timed out waiting for the program to exit");
    case SCRIPT_EOF:
        /* The moment console.c ends a piped stdin: a read is waiting and
         * everything typed has been taken, so no typed key is lost. */
        if (console_waiting() && rln_idle())
        {
            console_eof();
            break;
        }
        if (script_spend())
            return false;
        return script_error("timed out ending stdin; the program is not reading it");
    case SCRIPT_WAV:
    {
        if (script_spend())
            return false;
        /* The sizes the header guessed at the open, made exact. */
        const uint32_t data = script_wav_frames * 4;
        fseek(script_wav, 4, SEEK_SET);
        script_put_le(36 + data, 4);
        fseek(script_wav, 40, SEEK_SET);
        script_put_le(data, 4);
        FILE *f = script_wav;
        script_wav = NULL;
        if (ferror(f) | fclose(f))
            return script_error("cannot write the wav");
        break;
    }
    }
    script_wait = SCRIPT_IDLE;
    return true;
}

/* A program's xreg blanks the gamepad block until the next report, so the other
 * hosts restate their pads on every poll, and a script restates its own before
 * every frame. */
static void script_gamepads_restate(void)
{
    script_gamepad_publish();
}

void script_task(void)
{
    char line[SCRIPT_LINE_MAX];
    script_gamepads_restate();
    while (script_run && script_settle())
    {
        /* Settling is what says the last command finished, so this is where it
         * is answered: after the frames it asked for, not when it parsed. */
        if (script_pending)
        {
            if (!script_answered)
                script_reply("ok");
            script_pending = script_answered = false;
        }
        if (!fgets(line, sizeof line, script_file))
        {
            script_run = false;
            return;
        }
        script_line_no++;
        script_pending = true;
        if (!script_command(line))
            return;
        script_run_on();
    }
}

void script_usage(FILE *out)
{
    fprintf(out,
            "\nscript commands (one per line, # comments, text always quoted;\n"
            "a failed check names the line and the status, then exits 1):\n"
            "  run [frames]              let frames elapse (default 1)\n"
            "  wait [stdout|stderr|console] \"text\" [frames]\n"
            "                                      run until the program writes it\n"
            "                                      (default stdout)\n"
            "  wait <expr> [frames]      run until it is true: wait uint8(lives) < 3\n"
            "  wait at <addr> [frames]   run until the 6502 gets there, and stop it\n"
            "  call <addr> [a] [x] [y]   run a routine until it returns, with these in\n"
            "                            the registers; then cpu.a is what it left there,\n"
            "                            and the program goes on as if it had not been\n"
            "  wait exit [frames]        run until the program exits\n"
            "  type \"text\" [frames]      type it (\\r = Enter, \\t = Tab)\n"
            "  clip set \"text\"           put it in the clipboard\n"
            "  key <key>[+ctrl][+shift][+alt][+cmd]\n"
            "                                      send what a terminal sends\n"
            "  press/release <key>...    the direct HID bitmap, by name or 0xNN\n"
            "  lock num|caps|scroll [on|off]     set a lock, or toggle it; all\n"
            "                                      three start off\n"
            "  pad <n> connect [western|eastern|playstation] [sticks] | disconnect\n"
            "  pad <n> press|release <button>...   a b c x y z l1 r1 l2 r2 l3 r3\n"
            "                                      select start home up down left right\n"
            "  pad <n> stick <lx> <ly> <rx> <ry>   -128..127\n"
            "  pad <n> trigger <lt> <rt>           0..255\n"
            "  mouse move <dx> <dy> | wheel <n> [pan] | buttons <mask>\n"
            "  tablet at <x> <y> [buttons] | touch <x>,<y>... | wheel <n> [pan] | clear\n"
            "  expect [stdout|stderr|console] \"text\"\n"
            "  expect-not [stdout|stderr|console] \"text\"\n"
            "                                      check the stream since its last\n"
            "                                      match (default stdout)\n"
            "  expect exit <code>        check the exit code of the program\n"
            "  expect-not exit <code>\n"
            "  expect lock num|caps|scroll on|off  check a lock\n"
            "  expect-not lock num|caps|scroll on|off\n"
            "  expect clip \"text\"        check what the clipboard holds\n"
            "  expect-not clip \"text\"\n"
            "  discard [stdout|stderr|console]     drop what no check has taken\n"
            "                                      (default all three)\n"
            "  eof [frames]              end stdin once the program has read what was typed\n"
            "  expect <expr>             check it: expect uint16(score) == 437\n"
            "  expect-not <expr>\n"
            "  peek <number> <n>...      compare what is in memory from there on:\n"
            "                            peek xram.uint8(tiles) 1 2 3\n"
            "  poke <number> <n>...      write memory; bus and xbus store the way the\n"
            "                            6502 and the RIA do: poke bus.uint8($FFF0) 1\n"
            "  dump <number> [count]     print memory as hex\n"
            "  eval <expr>               print the value\n"
            "  status                              PC A X Y SP P, OP BUSY RESB, EXIT\n"
            "                                      once the program exits, SEED,\n"
            "                                      MEMSEED or MEMFILL, then ROM\n"
            "  seed <n>                  set the seed of the program's RNG, 0 to\n"
            "                            4294967295\n"
            "  crc                                 the canvas as a CRC-32\n"
            "  mark, expect-same, expect-changed   the canvas against a remembered one\n"
            "  shot \"file.png\"           write the canvas\n"
            "  wav \"file.wav\" [frames]   record that many frames of sound (default 1)\n"
            "  state save \"file\" / state load \"file\"   the machine, written down\n"
            "  load \"path\"               boot a program on a stopped machine\n"
            "  sys run|stop|break        start, stop, or interrupt the machine\n"
            "  profile start|stop        count each instruction from now, clearing the\n"
            "                            counts first, or stop counting\n"
            "  profile dump \"file\"       write a line for each that ran: its address, the\n"
            "                            times it ran, the times a branch was taken, the\n"
            "                            cycles, the overlay, the function, the line\n"
            "  reply [on|off]            answer every command on stdout, for a\n"
            "                            driver on the other end of a pipe\n"
            "\nEvery number is a Python 3 expression of whole numbers, such as 255, $FF,\n"
            "'h' or XRAM_PSG+5. Spaces separate arguments, so one with spaces must be in\n"
            "parentheses, but not after wait and expect. Names come from the ELF file\n"
            "beside the ROM, and player.x is a part of a struct.\n"
            "A number in memory is uint8(), int8(), uint16(), int16(), uint32() or\n"
            "int32() of its address, in RAM. xram.uint16() is in XRAM, and\n"
            "castle.uint8() in RAM while the overlay castle is loaded.\n"
            "cpu.a, cpu.x, cpu.y, cpu.s, cpu.p and cpu.pc are the registers.\n"
            "canvas.width and canvas.height are the size of the canvas in pixels.\n"
            "address(), define(), sizeof() and countof() read one value of a name,\n"
            "or of a path such as src/game.c/events. Use // to divide. A command\n"
            "that waits fails when its [frames] run out, 600 by default.\n");
}

bool script_load(const char *path, const char *rom)
{
    script_mouse_buttons = 0;
    program_open_beside(rom);
    if (!strcmp(path, "-"))
    {
        script_file = stdin;
        script_path = "<stdin>";
    }
    else
    {
        script_file = os_fopen(path, "r");
        if (!script_file)
        {
            fprintf(stderr, "rp6502-emu: cannot open script '%s'\n", path);
            return false;
        }
        script_path = path;
    }
    manifold_set_std_tap(script_std_tap);
    manifold_set_tx_tap(script_console_tap);
    script_line_no = 0;
    script_wait = SCRIPT_IDLE;
    script_budget = 0;
    for (int i = 0; i < 3; i++)
        script_cap[i].len = 0;
    script_stderr_midline = false;
    aud_set_sink_rate(SCRIPT_AUD_RATE);
    script_marked = false;
    script_rng_set = false;
    script_halted = false;
    script_called.returned = false;
    script_fail = false;
    script_replies = false;
    script_answered = false;
    script_pending = false;
    script_run = true;
    return true;
}

bool script_loaded(void)
{
    return script_file != NULL;
}

bool script_running(void)
{
    return script_run;
}

int script_exit_code(void)
{
    return script_fail ? 1 : 0;
}

void script_set_memory(bool memfill_set, uint8_t memfill, uint32_t memseed)
{
    script_memfill_set = memfill_set;
    script_memfill = memfill;
    script_memseed = memseed;
}
