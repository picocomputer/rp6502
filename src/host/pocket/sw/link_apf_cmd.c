/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "link_apf_cmd.h"
#include "bridge.h"

#include <string.h>

static const char *const link_apf_names[] = {
    [LINK_APF_PING] = "ping",
    [LINK_APF_OPEN] = "open",
    [LINK_APF_WRITE] = "write",
    [LINK_APF_READ] = "read",
    [LINK_APF_DT] = "dt",
    [LINK_APF_TABLE] = "table",
    [LINK_APF_GETFILE] = "getfile",
    [LINK_APF_SLEEP] = "sleep",
    [LINK_APF_BUSY] = "busy",
};

#define LINK_APF_OPS (sizeof link_apf_names / sizeof link_apf_names[0])

const char *link_apf_op_name(link_apf_op_t op)
{
    return (unsigned)op < LINK_APF_OPS ? link_apf_names[op] : "?";
}

static const char *link_apf_skip(const char *s)
{
    while (*s == ' ' || *s == '\t')
        s++;
    return s;
}

/* The word at *s, which is left after it; NULL at the line's end. */
static const char *link_apf_word(const char **s, size_t *n)
{
    const char *w = link_apf_skip(*s);
    if (!*w)
        return NULL;
    const char *e = w;
    while (*e && *e != ' ' && *e != '\t')
        e++;
    *n = (size_t)(e - w);
    *s = e;
    return w;
}

static int link_apf_hexval(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    c = (char)(c | 0x20);
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

static bool link_apf_num(const char **s, uint32_t *v)
{
    size_t n;
    const char *w = link_apf_word(s, &n);
    if (!w)
        return false;
    uint32_t base = 10;
    if (n > 2 && w[0] == '0' && (w[1] | 0x20) == 'x')
    {
        base = 16;
        w += 2;
        n -= 2;
    }
    uint64_t x = 0;
    for (size_t i = 0; i < n; i++)
    {
        int d = link_apf_hexval(w[i]);
        if (d < 0 || (uint32_t)d >= base)
            return false;
        x = x * base + (uint32_t)d;
        if (x > 0xFFFFFFFFu)
            return false;
    }
    *v = (uint32_t)x;
    return true;
}

static bool link_apf_path(const char **s, link_apf_cmd_t *c)
{
    const char *p = link_apf_skip(*s);
    size_t n = 0;
    if (*p != '"')
    {
        size_t len;
        const char *w = link_apf_word(s, &len);
        if (!w || len >= LINK_APF_PATH_MAX)
            return false;
        memcpy(c->path, w, len);
        n = len;
    }
    else
    {
        for (p++;; p++)
        {
            uint8_t b;
            if (!*p)
                return false;
            if (*p == '"')
                break;
            if (*p != '\\')
                b = (uint8_t)*p;
            else if (p[1] == '"' || p[1] == '\\')
                b = (uint8_t)*++p;
            else if (p[1] == 'x' && link_apf_hexval(p[2]) >= 0
                     && link_apf_hexval(p[3]) >= 0)
            {
                b = (uint8_t)(link_apf_hexval(p[2]) * 16
                              + link_apf_hexval(p[3]));
                p += 3;
            }
            else
                return false;
            if (n + 1 >= LINK_APF_PATH_MAX)
                return false;
            c->path[n++] = b;
        }
        p++;
        if (*p && *p != ' ' && *p != '\t')
            return false;
        *s = p;
    }
    c->path[n] = 0;
    c->path_len = (uint32_t)n;
    return true;
}

/* The only File slot of data.json an open, read or write may name is the
 * debug slot, SLOT_DEBUG, which no program's file is on. The ROM, the
 * firmware and the .sav's slot are left alone, so the monitor never moves
 * a program's slot to another file or refills its window under its
 * cache. */
static bool link_apf_slot(const char **s, uint32_t *slot, bool file_only)
{
    if (!link_apf_num(s, slot))
        return false;
    if (file_only)
        return *slot == SLOT_DEBUG;
    return *slot <= 0xFFFFu;
}

bool link_apf_parse(const char *line, link_apf_cmd_t *c, const char **why)
{
    memset(c, 0, sizeof *c);
    const char *s = line;
    size_t n;
    const char *w = link_apf_word(&s, &n);
    if (w && *w == '#')
    {
        if (n >= LINK_APF_TAG_MAX)
        {
            *why = "tag too long";
            return false;
        }
        memcpy(c->tag, w, n);
        w = link_apf_word(&s, &n);
    }
    if (!w)
    {
        *why = "empty line";
        return false;
    }
    unsigned op;
    for (op = 0; op < LINK_APF_OPS; op++)
        if (strlen(link_apf_names[op]) == n && !memcmp(link_apf_names[op], w, n))
            break;
    if (op == LINK_APF_OPS)
    {
        *why = "unknown command";
        return false;
    }
    c->op = (link_apf_op_t)op;
    switch (c->op)
    {
    case LINK_APF_OPEN:
        if (!link_apf_slot(&s, &c->slot, true))
        {
            *why = "open: SLOT is 2, the debug slot";
            return false;
        }
        if (!link_apf_path(&s, c))
        {
            *why = "open: bad PATH";
            return false;
        }
        if (!link_apf_num(&s, &c->flags) || !link_apf_num(&s, &c->size))
        {
            *why = "open: needs FLAGS SIZE";
            return false;
        }
        c->slot2 = c->slot;
        if (*link_apf_skip(s) && !link_apf_slot(&s, &c->slot2, true))
        {
            *why = "open: POLLSLOT is 2, the debug slot";
            return false;
        }
        break;
    case LINK_APF_WRITE:
    case LINK_APF_READ:
    {
        bool rd = c->op == LINK_APF_READ;
        uint32_t max = rd ? LINK_APF_READ_MAX : LINK_APF_WRITE_MAX;
        if (!link_apf_slot(&s, &c->slot, true))
        {
            *why = "SLOT is 2, the debug slot";
            return false;
        }
        if (!link_apf_num(&s, &c->off) || !link_apf_num(&s, &c->len))
        {
            *why = "needs OFFSET LEN";
            return false;
        }
        if (!c->len || c->len > max)
        {
            *why = rd ? "read: LEN is 1 to 32768" : "write: LEN is 1 to 512";
            return false;
        }
        c->has_seed = *link_apf_skip(s) != 0;
        if ((c->has_seed || !rd) && !link_apf_num(&s, &c->seed))
        {
            *why = "bad SEED";
            return false;
        }
        break;
    }
    case LINK_APF_DT:
    case LINK_APF_GETFILE:
        if (!link_apf_slot(&s, &c->slot, false))
        {
            *why = "SLOT is 0 to 65535";
            return false;
        }
        break;
    case LINK_APF_SLEEP:
        if (!link_apf_num(&s, &c->ms) || c->ms > LINK_APF_SLEEP_MAX)
        {
            *why = "sleep: MS is 0 to 600000";
            return false;
        }
        break;
    default:
        break;
    }
    if (*link_apf_skip(s))
    {
        *why = "too many arguments";
        return false;
    }
    return true;
}

uint8_t link_apf_pattern(uint32_t seed, uint32_t pos)
{
    uint32_t x = pos ^ (seed * 0x9E3779B9u);
    x *= 0x85EBCA6Bu;
    x ^= x >> 13;
    x *= 0xC2B2AE35u;
    x ^= x >> 16;
    return (uint8_t)x;
}

static const char link_apf_digits[] = "0123456789abcdef";

size_t link_apf_quote(char *out, size_t cap, const uint8_t *name, size_t n)
{
    size_t o = 0;
    if (cap < 3)
    {
        if (cap)
            out[0] = 0;
        return 0;
    }
    out[o++] = '"';
    for (size_t i = 0; i < n; i++)
    {
        uint8_t b = name[i];
        char e[4];
        size_t k = 0;
        if (b == '"' || b == '\\')
        {
            e[k++] = '\\';
            e[k++] = (char)b;
        }
        else if (b >= 0x20 && b < 0x7F)
            e[k++] = (char)b;
        else
        {
            e[k++] = '\\';
            e[k++] = 'x';
            e[k++] = link_apf_digits[b >> 4];
            e[k++] = link_apf_digits[b & 15];
        }
        if (o + k + 2 > cap)
            break;
        memcpy(out + o, e, k);
        o += k;
    }
    out[o++] = '"';
    out[o] = 0;
    return o;
}

void link_apf_hex(char *out, const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++)
    {
        out[2 * i] = link_apf_digits[b[i] >> 4];
        out[2 * i + 1] = link_apf_digits[b[i] & 15];
    }
    out[2 * n] = 0;
}
