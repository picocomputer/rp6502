/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "host/sokol/cli/complete.h"
#include "core/dap/program.h"
#include "host/sokol/cli/class.h"
#include "host/sokol/cli/script.h"
#include <ctype.h>
#include <string.h>

typedef struct
{
    const char *begun; /* what is typed of the name */
    size_t len;
    complete_give_t give;
    void *user;
} complete_t;

static void complete_offer(const complete_t *c, complete_kind_t kind, const char *name, size_t len)
{
    bool same = len >= c->len;
    for (size_t i = 0; i < c->len && same; i++)
        same = tolower((unsigned char)name[i]) == tolower((unsigned char)c->begun[i]);
    /* A name that begins with a _ is mostly the linker's. */
    if (same && len && (*name != '_' || c->len))
        c->give(c->user, kind, name, len);
}

static void complete_words(const complete_t *c, complete_kind_t kind, const char *const *words, size_t count)
{
    for (size_t i = 0; i < count; i++)
        complete_offer(c, kind, words[i], strlen(words[i]));
}

static bool complete_letter(char ch) { return isalnum((unsigned char)ch) || ch == '_'; }

/* Where the thing before a dot begins: names with dots and brackets between them. */
static size_t complete_before(const char *text, size_t dot)
{
    size_t at = dot;
    while (at)
    {
        if (text[at - 1] == ']')
        {
            int open = 0;
            do
                open += text[at - 1] == ']' ? 1 : text[at - 1] == '[' ? -1 : 0;
            while (--at && open);
            continue;
        }
        if (!complete_letter(text[at - 1]) && text[at - 1] != '.')
            break;
        at--;
    }
    return at;
}

/* The names of the program: those that are there without a path, or those in a segment, a
 * region or an overlay. */
static void complete_names(const complete_t *c, const value_t *in)
{
    const overlays_t *ov = program_overlays();
    int count;
    uint32_t size = 0;
    const dwarf_name_t *names = dwarf_info_names(program_info(), &count);
    if (in && !class_size(in, &size))
        return;
    for (int i = 0; i < count; i++)
    {
        const dwarf_name_t *n = &names[i];
        const char *name = n->name;
        if (!overlays_visible(ov, n->made && n->overlay >= 0 && !strcmp(name, ov->at[n->overlay].name)
                                      ? ov->at[n->overlay].parent : n->overlay))
            continue;
        if (in && (n->kind != DWARF_NAME_ADDRESS || !n->has_value || n->xram != in->where->xram ||
                   (uint64_t)n->value - in->bits >= size || (in->where->overlay >= 0 && !overlays_within(ov, n->overlay, in->where->overlay))))
            continue;
        /* Without the path of the overlays around it. */
        for (int o = 0; o < ov->count; o++)
        {
            const size_t len = strlen(ov->at[o].name);
            if (!strncmp(n->name, ov->at[o].name, len) && n->name[len] == '.' && n->name + len + 1 > name)
                name = n->name + len + 1;
        }
        if (in && n->made && strlen(name) == in->where->len && !memcmp(name, in->where->name, in->where->len))
            continue; /* the segment itself */
        complete_offer(c, n->kind == DWARF_NAME_TYPE ? COMPLETE_CLASS : COMPLETE_SYMBOL, name, strlen(name));
    }
}

/* What is in the thing before the dot. */
static void complete_inside(const complete_t *c, value_pool_t *pool, const char *text, size_t len)
{
    value_t v;
    char *before = value_alloc(pool, len + 1);
    memcpy(before, text, len);
    before[len] = 0;
    if (script_value(pool, before, &v) != VALUE_OK)
        return;
    if (v.kind == VALUE_HASH)
        for (size_t i = 0; i < v.count; i++)
            complete_offer(c, COMPLETE_FIELD, v.hash[i].key, strlen(v.hash[i].key));
    else if (v.kind == VALUE_SYMBOL && v.where->made)
        complete_names(c, &v);
    else if (v.type)
    {
        const char *name;
        for (size_t i = 0; class_field(v.type, i, &name); i++)
            complete_offer(c, COMPLETE_FIELD, name, strlen(name));
    }
}

size_t complete(value_pool_t *pool, const char *text, size_t len, complete_give_t give, void *user)
{
    static const char *const functions[] = {"val", "sizeof", "len", "hex", "crc"};
    static const char *const machine[] = {"status", "stdout", "stderr", "console", "clipboard", "keyboard",
                                          "gamepad", "mouse", "tablet", "RAM", "XRAM"};
    static const char *const classes[] = {"uint8", "uint16", "uint24", "uint32", "uint40", "uint48", "uint56", "uint64",
                                          "int8", "int16", "int24", "int32", "int40", "int48", "int56", "int64"};
    size_t at = len;
    while (at && complete_letter(text[at - 1]))
        at--;
    const complete_t c = {text + at, len - at, give, user};
    size_t quotes = 0;
    for (size_t i = 0; i < at; i++)
        quotes += text[i] == '"' && !(i && text[i - 1] == '\\');
    /* Not in a text, nor in a number such as $FF or 0x10. */
    if (quotes & 1 || (at && text[at - 1] == '$') || (c.len && isdigit((unsigned char)*c.begun)))
        return 0;
    if (at && text[at - 1] == '.')
    {
        const size_t start = complete_before(text, at - 1);
        complete_inside(&c, pool, text + start, at - 1 - start);
        return c.len;
    }
    const char *word;
    if (strspn(text, " \t") >= at)
        for (size_t i = 0; (word = script_command(i)) != NULL; i++)
            complete_offer(&c, COMPLETE_COMMAND, word, strlen(word));
    complete_words(&c, COMPLETE_FUNCTION, functions, sizeof functions / sizeof *functions);
    complete_words(&c, COMPLETE_SYMBOL, machine, sizeof machine / sizeof *machine);
    complete_words(&c, COMPLETE_CLASS, classes, sizeof classes / sizeof *classes);
    complete_names(&c, NULL);
    return c.len;
}
