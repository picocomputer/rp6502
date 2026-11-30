/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "link_apf.h"
#include "link_apf_cmd.h"
#include "bridge.h"
#include "core/com/dcon_link.h"
#include "fs.h"
#include "host/fpga/sw/mmio.h"
#include "host/fpga/sw/stage.h"
#include "core/sys/sst.h"

#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* The monitor's open, read and write name only the debug slot, which no
 * program's file is on, so they never move a program's slot to another
 * file or refill its window under its cache. */
static_assert(LINK_APF_SLOT_LO == SLOT_DEBUG && LINK_APF_SLOT_HI == SLOT_DEBUG,
              "the monitor's File slot is the debug slot");

/* Lines received and not yet taken, in order. A line that finds the queue
 * full is dropped and counted, and the next answer says so. */
#define APF_QUEUE 2u

typedef struct
{
    char text[LINK_APF_LINE_MAX];
    bool overflow;
} apf_line_t;

static apf_line_t apf_queue[APF_QUEUE];
static uint32_t apf_q_head, apf_q_tail;
static apf_line_t apf_in;
static uint32_t apf_in_len;
static uint32_t apf_dropped;
static bool apf_head_seen; /* the queue's head was checked for a busy */

typedef enum
{
    APF_IDLE,
    APF_WAIT,  /* for the bridge, while a program's command is in flight */
    APF_RUN,   /* the command is in flight */
    APF_POLL,  /* an open's 7 is being polled with plain opens */
    APF_SLEEP,
} apf_state_t;

static apf_state_t apf_state;
static link_apf_cmd_t apf_cmd;
static uint32_t apf_t_taken;  /* when the line was taken */
static uint32_t apf_t_start;  /* when its first bridge command started */
static uint32_t apf_t_issue;  /* when the bridge command in flight started */
static uint32_t apf_t_done;   /* when the last status was collected */
static uint32_t apf_st;       /* the first command's status */
static uint32_t apf_us;       /* the first command's time */
static uint32_t apf_polls;
static uint32_t apf_poll_st;
static bool apf_inflight; /* a bridge command of the monitor's */

static char apf_out[1400];

/* A line is taken only when nothing of the monitor's waits for the link,
 * and before the next is taken the monitor sends three lines at most: a
 * dropped-lines notice, the line's own answer or a busy, and the answer of
 * the command a busy came during. So every line it sends has room. */
static_assert(DCON_LINK_QUEUE >= 3 * sizeof apf_out,
              "the link holds what the monitor sends between lines");
/* An answer's longest field, a quoted name or the size table, kept off
 * the stack. */
static char apf_field[LINK_APF_PATH_MAX * 4 + 3];

/* The monitor is on the bench, not in a save, and starts over with the
 * bitstream. */
#define LINK_APF_SST(X)                                    \
    X(SKIP, apf_queue, "a bench monitor, not in a save")   \
    X(SKIP, apf_q_head)                                    \
    X(SKIP, apf_q_tail)                                    \
    X(SKIP, apf_in)                                        \
    X(SKIP, apf_in_len)                                    \
    X(SKIP, apf_dropped)                                   \
    X(SKIP, apf_head_seen)                                 \
    X(SKIP, apf_state)                                     \
    X(SKIP, apf_cmd)                                       \
    X(SKIP, apf_t_taken)                                   \
    X(SKIP, apf_t_start)                                   \
    X(SKIP, apf_t_issue)                                   \
    X(SKIP, apf_t_done)                                    \
    X(SKIP, apf_st)                                        \
    X(SKIP, apf_us)                                        \
    X(SKIP, apf_polls)                                     \
    X(SKIP, apf_poll_st)                                   \
    X(SKIP, apf_inflight)                                  \
    X(SKIP, apf_out)                                       \
    X(SKIP, apf_field)
SST_TABLE(link_apf, LINK_APF_SST)

/* An open whose host is still busy is polled this long at most. */
#define APF_POLL_MAX_US 120000000u

/* What a read's window and Get File's struct are filled with first, so an
 * answer shows how much of them the host wrote. */
#define APF_FILL 0xA5u

static uint32_t apf_now(void)
{
    return UPTIME_LO;
}

void link_apf_rx(uint8_t b)
{
    if (b != '\r' && b != '\n')
    {
        if (apf_in_len + 1 < LINK_APF_LINE_MAX)
            apf_in.text[apf_in_len++] = (char)b;
        else
            apf_in.overflow = true;
        return;
    }
    if (!apf_in_len && !apf_in.overflow)
        return;
    apf_in.text[apf_in_len] = 0;
    if (apf_q_head - apf_q_tail < APF_QUEUE)
        apf_queue[apf_q_head++ % APF_QUEUE] = apf_in;
    else
        apf_dropped++;
    apf_in_len = 0;
    apf_in.overflow = false;
}

static void apf_send(const char *tag, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

/* One answer line, with the tag of the line it answers. */
static void apf_send(const char *tag, const char *fmt, ...)
{
    size_t n = 0;
    if (*tag)
        n = (size_t)snprintf(apf_out, sizeof apf_out, "%s ", tag);
    va_list va;
    va_start(va, fmt);
    int k = vsnprintf(apf_out + n, sizeof apf_out - n - 1, fmt, va);
    va_end(va);
    if (k < 0)
        k = 0;
    n += (size_t)k;
    if (n > sizeof apf_out - 2)
        n = sizeof apf_out - 2;
    apf_out[n++] = '\n';
    dcon_link_send(apf_out, n);
}

/* A status word's fields: the host's result in bits 3:1, which is all of
 * it the bitstream keeps, and pocket_file's own deadline in bit 4. */
static uint32_t apf_rc(uint32_t st)
{
    return (st & FILE_ST_ERR) >> 1;
}

static void apf_win_bytes(uint32_t off, const uint8_t *b, uint32_t len)
{
    for (uint32_t i = 0; i < len; i += 4)
    {
        uint32_t w = 0;
        for (uint32_t j = 0; j < 4; j++)
            if (i + j < len)
                w |= (uint32_t)b[i + j] << (24 - 8 * j);
        FILE_WIN[(off + i) >> 2] = w;
    }
}

/* The staging store is written as memory, a word at a time. */
static void apf_fill(volatile const uint8_t *at, uint32_t len)
{
    volatile uint32_t *w = (volatile uint32_t *)(uintptr_t)at;
    for (uint32_t i = 0; i < (len + 3) / 4; i++)
        w[i] = APF_FILL * 0x01010101u;
}

/* How many bytes at the end of len are still the fill. */
static uint32_t apf_untouched(volatile const uint8_t *at, uint32_t len)
{
    uint32_t n = 0;
    while (n < len && at[len - 1 - n] == APF_FILL)
        n++;
    return n;
}

static bool apf_issue_open(uint32_t slot, uint32_t flags, uint32_t size)
{
    uint8_t pad[LINK_APF_PATH_MAX];
    memset(pad, 0, sizeof pad);
    memcpy(pad, apf_cmd.path, apf_cmd.path_len);
    FILE_ID = slot;
    apf_win_bytes(0, pad, sizeof pad);
    FILE_WIN[LINK_APF_PATH_MAX / 4] = flags;
    FILE_WIN[LINK_APF_PATH_MAX / 4 + 1] = size;
    return fs_ext_start(FILE_OP_OPEN);
}

static bool apf_issue(void)
{
    const link_apf_cmd_t *c = &apf_cmd;
    switch (c->op)
    {
    case LINK_APF_OPEN:
        return apf_issue_open(c->slot, c->flags, c->size);
    case LINK_APF_WRITE:
    {
        for (uint32_t i = 0; i < c->len; i += 4)
        {
            uint32_t w = 0;
            for (uint32_t j = 0; j < 4 && i + j < c->len; j++)
                w |= (uint32_t)link_apf_pattern(c->seed, c->off + i + j)
                     << (24 - 8 * j);
            FILE_WIN[i >> 2] = w;
        }
        FILE_ID = c->slot;
        FILE_OFFSET = c->off;
        FILE_BRIDGE = FILE_WIN_BASE;
        FILE_LENGTH = c->len;
        return fs_ext_start(FILE_OP_WRITE);
    }
    case LINK_APF_READ:
        apf_fill(SLOT_WIN(c->slot), c->len);
        FILE_ID = c->slot;
        FILE_OFFSET = c->off;
        FILE_BRIDGE = SLOT_WIN_BRIDGE(c->slot);
        FILE_LENGTH = c->len;
        return fs_ext_start(FILE_OP_READ);
    case LINK_APF_GETFILE:
        apf_fill(GETFILE_WIN, LINK_APF_PATH_MAX);
        FILE_ID = c->slot;
        FILE_BRIDGE = GETFILE_BRIDGE;
        return fs_ext_start(FILE_OP_GETFILE);
    default:
        return false;
    }
}

/* One word of the size table, which pocket_file reads from the bridge's
 * own copy without the host, so it is done at once. Only while fs_idle. */
static bool apf_dt(uint32_t word, uint32_t *v)
{
    uint32_t st, at;
    FILE_ID = word;
    if (!fs_ext_start(FILE_OP_DT))
        return false;
    while (!fs_ext_poll(&st, &at))
        if (fs_idle())
            return false;
    *v = FILE_RESULT;
    return true;
}

/* The size table's entry for slot, as fs_slot_len looks it up: 1 with
 * *len, 0 when the slot is not in the table, -1 when a lookup failed. */
#define APF_DT_PAIRS 20u

static int apf_size(uint32_t slot, uint32_t *len)
{
    for (uint32_t i = 0; i < APF_DT_PAIRS; i++)
    {
        uint32_t id;
        if (!apf_dt(i * 2, &id))
            return -1;
        if (id == slot)
            return apf_dt(i * 2 + 1, len) ? 1 : -1;
    }
    return 0;
}

static void apf_size_text(char *out, size_t cap, uint32_t slot)
{
    uint32_t len;
    int found = apf_size(slot, &len);
    if (found > 0)
        snprintf(out, cap, "%lu", (unsigned long)len);
    else
        snprintf(out, cap, found ? "failed" : "none");
}

static void apf_answer_table(void)
{
    char *text = apf_field;
    size_t n = 0;
    text[0] = 0;
    for (uint32_t i = 0; i < APF_DT_PAIRS; i++)
    {
        uint32_t id, len;
        if (!apf_dt(i * 2, &id) || !apf_dt(i * 2 + 1, &len))
        {
            apf_send(apf_cmd.tag, "err table: the size table did not answer");
            return;
        }
        n += (size_t)snprintf(text + n, sizeof apf_field - n, "%s%lu:%lu",
                              i ? "," : "", (unsigned long)id,
                              (unsigned long)len);
        if (n >= sizeof apf_field)
            n = sizeof apf_field - 1;
    }
    apf_send(apf_cmd.tag, "ok table pairs=%s", text);
}

static void apf_answer_open(void)
{
    const link_apf_cmd_t *c = &apf_cmd;
    char size[16];
    apf_size_text(size, sizeof size, c->slot);
    char tail[96] = "";
    if (apf_rc(apf_st) == 7)
    {
        uint32_t busy = apf_t_done - apf_t_start;
        if (apf_rc(apf_poll_st) == 7)
            snprintf(tail, sizeof tail, " slot2=%lu polls=%lu busy_us=%lu still_busy=1",
                     (unsigned long)c->slot2, (unsigned long)apf_polls,
                     (unsigned long)busy);
        else
            snprintf(tail, sizeof tail,
                     " slot2=%lu polls=%lu busy_us=%lu rc_after=%lu st_after=0x%02lx",
                     (unsigned long)c->slot2, (unsigned long)apf_polls,
                     (unsigned long)busy, (unsigned long)apf_rc(apf_poll_st),
                     (unsigned long)(apf_poll_st & 0xFFu));
    }
    apf_send(c->tag,
             "ok open slot=%lu flags=%lu size_asked=%lu rc=%lu tmo=%lu st=0x%02lx us=%lu wait_us=%lu size=%s%s",
             (unsigned long)c->slot, (unsigned long)c->flags,
             (unsigned long)c->size, (unsigned long)apf_rc(apf_st),
             (unsigned long)!!(apf_st & FILE_ST_TIMEOUT),
             (unsigned long)(apf_st & 0xFFu), (unsigned long)apf_us,
             (unsigned long)(apf_t_start - apf_t_taken), size, tail);
}

static void apf_answer_read(void)
{
    const link_apf_cmd_t *c = &apf_cmd;
    volatile const uint8_t *win = SLOT_WIN(c->slot);
    uint8_t head[16];
    uint32_t hn = c->len < sizeof head ? c->len : sizeof head;
    stage_copy((char *)head, win, hn);
    char hex[2 * sizeof head + 1];
    link_apf_hex(hex, head, hn);
    char match[48] = "";
    if (c->has_seed)
    {
        uint32_t bad = c->len;
        uint8_t buf[256];
        for (uint32_t at = 0; at < c->len && bad == c->len; at += sizeof buf)
        {
            uint32_t n = c->len - at < sizeof buf ? c->len - at : sizeof buf;
            stage_copy((char *)buf, win + at, n);
            for (uint32_t i = 0; i < n; i++)
                if (buf[i] != link_apf_pattern(c->seed, c->off + at + i))
                {
                    bad = at + i;
                    break;
                }
        }
        if (bad == c->len)
            snprintf(match, sizeof match, " match=1");
        else
            snprintf(match, sizeof match, " match=0 bad_at=%lu",
                     (unsigned long)bad);
    }
    apf_send(c->tag,
             "ok read slot=%lu off=%lu len=%lu rc=%lu tmo=%lu st=0x%02lx us=%lu wait_us=%lu untouched=%lu head=%s%s",
             (unsigned long)c->slot, (unsigned long)c->off,
             (unsigned long)c->len, (unsigned long)apf_rc(apf_st),
             (unsigned long)!!(apf_st & FILE_ST_TIMEOUT),
             (unsigned long)(apf_st & 0xFFu), (unsigned long)apf_us,
             (unsigned long)(apf_t_start - apf_t_taken),
             (unsigned long)apf_untouched(win, c->len), hex, match);
}

static void apf_answer_getfile(void)
{
    const link_apf_cmd_t *c = &apf_cmd;
    uint8_t name[LINK_APF_PATH_MAX];
    stage_copy((char *)name, GETFILE_WIN, sizeof name);
    size_t n = 0;
    while (n < sizeof name && name[n])
        n++;
    link_apf_quote(apf_field, sizeof apf_field, name, n);
    apf_send(c->tag,
             "ok getfile slot=%lu rc=%lu tmo=%lu st=0x%02lx us=%lu wait_us=%lu wrote=%lu untouched=%lu name=%s",
             (unsigned long)c->slot, (unsigned long)apf_rc(apf_st),
             (unsigned long)!!(apf_st & FILE_ST_TIMEOUT),
             (unsigned long)(apf_st & 0xFFu), (unsigned long)apf_us,
             (unsigned long)(apf_t_start - apf_t_taken),
             (unsigned long)!!(apf_st & FILE_ST_WROTE),
             (unsigned long)apf_untouched(GETFILE_WIN, sizeof name),
             apf_field);
}

static void apf_answer(void)
{
    const link_apf_cmd_t *c = &apf_cmd;
    switch (c->op)
    {
    case LINK_APF_OPEN:
        apf_answer_open();
        break;
    case LINK_APF_WRITE:
        apf_send(c->tag,
                 "ok write slot=%lu off=%lu len=%lu seed=%lu rc=%lu tmo=%lu st=0x%02lx us=%lu wait_us=%lu",
                 (unsigned long)c->slot, (unsigned long)c->off,
                 (unsigned long)c->len, (unsigned long)c->seed,
                 (unsigned long)apf_rc(apf_st),
                 (unsigned long)!!(apf_st & FILE_ST_TIMEOUT),
                 (unsigned long)(apf_st & 0xFFu), (unsigned long)apf_us,
                 (unsigned long)(apf_t_start - apf_t_taken));
        break;
    case LINK_APF_READ:
        apf_answer_read();
        break;
    case LINK_APF_GETFILE:
        apf_answer_getfile();
        break;
    default:
        break;
    }
    apf_state = APF_IDLE;
}

static const char *const apf_state_names[] = {
    [APF_IDLE] = "idle",
    [APF_WAIT] = "wait",
    [APF_RUN] = "run",
    [APF_POLL] = "poll",
    [APF_SLEEP] = "sleep",
};

static void apf_busy(const char *tag)
{
    bool running = apf_state != APF_IDLE;
    apf_send(tag,
             "ok busy running=%u cmd=%s state=%s us=%lu polls=%lu fs_idle=%u st=0x%02lx",
             (unsigned)running,
             running ? link_apf_op_name(apf_cmd.op) : "none",
             apf_state_names[apf_state],
             (unsigned long)(running ? apf_now() - apf_t_taken : 0),
             (unsigned long)apf_polls, (unsigned)fs_idle(),
             (unsigned long)(FILE_CTL & 0xFFu));
}

/* Takes a parsed command. Those that need no bridge are answered here. */
static void apf_begin(void)
{
    const link_apf_cmd_t *c = &apf_cmd;
    apf_t_taken = apf_now();
    apf_polls = 0;
    switch (c->op)
    {
    case LINK_APF_PING:
        apf_send(c->tag, "ok ping proto=1 slots=%u-%u write_max=%u read_max=%u",
                 LINK_APF_SLOT_LO, LINK_APF_SLOT_HI, LINK_APF_WRITE_MAX,
                 LINK_APF_READ_MAX);
        return;
    case LINK_APF_BUSY:
        apf_busy(c->tag);
        return;
    case LINK_APF_FLUSH:
        apf_send(c->tag, "err flush: the bitstream has no flush command; "
                         "pocket_file has read, write, open, size table and "
                         "get file only");
        return;
    case LINK_APF_SLEEP:
        apf_state = APF_SLEEP;
        return;
    default:
        apf_state = APF_WAIT;
        return;
    }
}

/* The size table is read at once, so dt and table only wait for the
 * bridge. */
static void apf_local(void)
{
    const link_apf_cmd_t *c = &apf_cmd;
    if (c->op == LINK_APF_TABLE)
        apf_answer_table();
    else
    {
        char size[16];
        apf_size_text(size, sizeof size, c->slot);
        apf_send(c->tag, "ok dt slot=%lu size=%s", (unsigned long)c->slot,
                 size);
    }
    apf_state = APF_IDLE;
}

static void apf_step(void)
{
    uint32_t st;
    switch (apf_state)
    {
    case APF_SLEEP:
        if (apf_now() - apf_t_taken >= apf_cmd.ms * 1000u)
        {
            apf_send(apf_cmd.tag, "ok sleep ms=%lu", (unsigned long)apf_cmd.ms);
            apf_state = APF_IDLE;
        }
        return;
    case APF_WAIT:
        if (!fs_idle())
            return;
        apf_t_start = apf_now();
        if (apf_cmd.op == LINK_APF_DT || apf_cmd.op == LINK_APF_TABLE)
        {
            apf_local();
            return;
        }
        apf_t_issue = apf_t_start;
        if (apf_issue())
        {
            apf_inflight = true;
            apf_state = APF_RUN;
        }
        return;
    case APF_RUN:
    case APF_POLL:
        break;
    default:
        return;
    }
    if (!apf_inflight)
    {
        /* The next plain open of a poll, once nothing else waits for the
         * bridge. */
        if (!fs_idle())
            return;
        if (apf_issue_open(apf_cmd.slot2, 0, 0))
        {
            apf_inflight = true;
            apf_t_issue = apf_now();
        }
        return;
    }
    uint32_t at;
    if (!fs_ext_poll(&st, &at))
    {
        if (fs_idle())
        {
            apf_send(apf_cmd.tag, "err %s: its status was dropped by a "
                                  "program's stop",
                     link_apf_op_name(apf_cmd.op));
            apf_inflight = false;
            apf_state = APF_IDLE;
        }
        return;
    }
    apf_inflight = false;
    apf_t_done = at;
    if (apf_state == APF_RUN)
    {
        apf_st = st;
        apf_us = at - apf_t_issue;
        if (apf_cmd.op == LINK_APF_OPEN && apf_rc(st) == 7)
            apf_state = APF_POLL;
        else
            apf_answer();
        return;
    }
    apf_polls++;
    apf_poll_st = st;
    if (apf_rc(st) != 7 || at - apf_t_start >= APF_POLL_MAX_US)
        apf_answer();
}

void link_apf_task(void)
{
    /* A busy is answered while a command runs; the next command waits for
     * the last. */
    if (apf_q_head != apf_q_tail && (apf_state == APF_IDLE || !apf_head_seen) &&
        dcon_link_idle())
    {
        apf_line_t *l = &apf_queue[apf_q_tail % APF_QUEUE];
        /* An overlong line is parsed as far as it was kept, for its tag. */
        link_apf_cmd_t c;
        const char *why = "";
        bool ok = link_apf_parse(l->text, &c, &why) && !l->overflow;
        if (l->overflow)
        {
            ok = false;
            why = "line too long";
        }
        if (apf_state != APF_IDLE && !(ok && c.op == LINK_APF_BUSY))
            apf_head_seen = true;
        else
        {
            apf_q_tail++;
            apf_head_seen = false;
            if (apf_dropped)
            {
                apf_send("", "err dropped %lu lines: one command at a time",
                         (unsigned long)apf_dropped);
                apf_dropped = 0;
            }
            if (!ok)
                apf_send(c.tag, "err %s", why);
            else if (c.op == LINK_APF_BUSY)
                apf_busy(c.tag);
            else
            {
                apf_cmd = c;
                apf_begin();
            }
        }
    }
    apf_step();
}
