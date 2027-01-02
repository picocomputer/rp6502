/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "host/sokol/cli/class.h"
#include "host/sokol/cli/expr.h"
#include "utest.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

UTEST_MAIN();

/* By value_status_t. */
static const char *const statuses[] = {
    "ok", "syntax", "name", "type", "index", "key", "range", "zero", "overflow", "float", "refused",
};

static value_pool_t pool;

static bool same(const char *name, const char *text, size_t len)
{
    return strlen(name) == len && !memcmp(name, text, len);
}

static void *room(void *user, size_t size) { return value_alloc(user, size); }

/* The same names as NAMES and SIZES in expr_cases.py. */
static value_status_t lookup(value_pool_t *p, const char *name, size_t len, bool size, value_t *out)
{
    static const struct
    {
        const char *name;
        int64_t value;
        enum { NUMBER, SYMBOL, XRAM, GONE, ONLY_SIZE, CLASS } is;
        int bytes, counts[2]; /* a class: below 0 with a sign. 0 for none */
        uint32_t size;
    } names[] = {
        {"a", 7, NUMBER, 0, {0}, 0},
        {"b", -3, NUMBER, 0, {0}, 0},
        {"INT64_MAX", INT64_MAX, NUMBER, 0, {0}, 0},
        {"INT64_MIN", INT64_MIN, NUMBER, 0, {0}, 0},
        {"p.q", 0x1234, SYMBOL, 2, {0}, 0},
        {"p.r", 0x1240, SYMBOL, -1, {3, 2}, 0},
        {"t", 0x40, SYMBOL, 2, {6}, 0},
        {"mote", 0x300, XRAM, 2, {0}, 0},
        {"keys", 0x20, SYMBOL, 1, {0}, 0},
        {"screenshot", 0x21, SYMBOL, 1, {0}, 0},
        {"code", 0x200, SYMBOL, 0, {0}, 0},
        {"block", 0x210, SYMBOL, 0, {0}, 9},
        {"gone", 0, GONE, 2, {2}, 0},
        {"both", 0, ONLY_SIZE, 0, {0}, 4},
        {"Row", 0, CLASS, 1, {3}, 0},
    };
    size_t i = 0;
    while (i < sizeof names / sizeof *names && (!same(names[i].name, name, len) || (names[i].is == ONLY_SIZE && !size)))
        i++;
    if (i == sizeof names / sizeof *names)
        return value_fail(p, VALUE_NAME, "unknown name");
    const dtype_t *type = names[i].bytes ? dwarf_type_number(abs(names[i].bytes), names[i].bytes < 0) : NULL;
    for (int k = 0; k < 2 && names[i].counts[k]; k++)
        type = dwarf_type_array(type, (uint32_t)names[i].counts[k], room, p);
    value_place_t *where = value_alloc(p, sizeof *where);
    *where = (value_place_t){.name = name, .len = len, .there = names[i].is < GONE, .xram = names[i].is == XRAM,
                             .overlay = OVERLAY_NONE, .has_size = names[i].size, .size = names[i].size};
    *out = names[i].is == NUMBER  ? value_number(names[i].value)
           : names[i].is == CLASS ? value_class(type)
                                  : value_symbol((uint16_t)names[i].value, type, where);
    return VALUE_OK;
}

static bool has(const char *name, size_t len)
{
    return same("keys", name, len) || same("screenshot", name, len) || same("t", name, len);
}

/* The same as WORDS in expr_cases.py. */
static bool word(value_pool_t *p, const char *name, size_t len, value_t *out)
{
    const bool one = same("keys", name, len);
    if (!one && !same("pads", name, len))
        return false;
    if (!out)
        return true;
    value_t *n = value_alloc(p, 6 * sizeof *n), *at = value_alloc(p, 2 * sizeof *at);
    for (int i = 0; i < 4; i++)
        n[i] = value_number(i + 1);
    at[0] = value_list(n, 2);
    at[1] = value_list(n + 2, 2);
    value_entry_t *keys = value_alloc(p, 6 * sizeof *keys), *none = value_alloc(p, 2 * sizeof *none);
    keys[0] = (value_entry_t){"a", 4, value_bool(true)};
    keys[1] = (value_entry_t){"b", 5, value_bool(false)};
    keys[2] = (value_entry_t){"1", -1, value_number(7)};
    keys[3] = (value_entry_t){"word", -1, value_string("caf\xC3\xA9")};
    keys[4] = (value_entry_t){"at", -1, value_list(at, 2)};
    keys[5] = (value_entry_t){"none", -1, value_none()};
    none[0] = (value_entry_t){"a", -1, value_number(0)};
    none[1] = (value_entry_t){"b", -1, value_number(0)};
    value_t *pads = value_alloc(p, 2 * sizeof *pads);
    pads[0] = value_hash("keys", keys, 6, true);
    pads[1] = value_hash("pad", none, 2, true);
    *out = one ? pads[0] : value_list(pads, 2);
    return true;
}

static char wrote[256];

/* A memory where each number is its address, cut to its size. */
static bool number_there(const class_bytes_t *at, uint32_t offset, uint32_t size)
{
    (void)at, (void)offset, (void)size;
    return true;
}

static void number_get(const class_bytes_t *at, uint32_t offset, uint32_t size, uint8_t *data)
{
    for (uint32_t i = 0; i < size; i++)
        data[i] = (uint8_t)((at->symbol->bits + offset) >> (8 * i));
}

static value_status_t read_memory(value_pool_t *p, const value_t *symbol, value_t *out)
{
    const class_bytes_t at = {.there = number_there, .get = number_get, .symbol = symbol};
    return class_read(p, &at, symbol->type, out);
}

static value_status_t write_memory(value_pool_t *p, const value_t *symbol, const value_t *value)
{
    snprintf(wrote, sizeof wrote, "%s%lld %s=%s", symbol->where->xram ? "XRAM+" : "", (long long)symbol->bits,
             class_text(p, symbol->type), value_python(p, value));
    return VALUE_OK;
}

static value_status_t set(value_pool_t *p, const expr_part_t *part, const value_t *value)
{
    const value_t keys = value_list(part->keys, (size_t)part->count);
    snprintf(wrote, sizeof wrote, "%.*s%s=%s", (int)part->len, part->name, value_python(p, &keys), value_python(p, value));
    return VALUE_OK;
}

static bool crc(const char *name, size_t len, uint32_t *out)
{
    if (out)
        *out = 1234;
    return same("screenshot", name, len) || same("screen", name, len);
}

static const char *match;
static void found(const char *end) { match = end; }

static const expr_host_t host = {lookup, has, word, read_memory, write_memory, set, crc, found};

static void start(expr_t *e, const char *text)
{
    value_clear(&pool);
    expr_start(e, &host, &pool, text, strlen(text));
}

UTEST(expr, matches_python)
{
    FILE *file = fopen(TEST_FIXTURE, "rb");
    ASSERT_TRUE(file != NULL);
    char line[4096];
    int cases = 0, wrong = 0;
    while (fgets(line, sizeof line, file))
    {
        line[strcspn(line, "\n")] = 0;
        char *text = strchr(line, '\t');
        ASSERT_TRUE(text != NULL);
        *text++ = 0;
        expr_t e;
        value_t v;
        start(&e, text);
        const value_status_t st = expr_read(&e, "", &v);
        const char *got = st == VALUE_OK ? value_python(&pool, &v) : statuses[st];
        cases++;
        if (!strcmp(line, got) && (st == VALUE_OK || pool.why[0] != 0))
            continue;
        wrong++;
        printf("%s: want %s, got %s\n", text, line, got);
    }
    fclose(file);
    EXPECT_EQ(wrong, 0);
    EXPECT_GE(cases, 20000);
}

/* What an assignment writes, or why it fails. */
static const char *assign(const char *text)
{
    expr_t e;
    value_t v;
    bool assigned;
    start(&e, text);
    wrote[0] = 0;
    if (expr_statement(&e, &assigned, &v) != VALUE_OK)
        return pool.why;
    return assigned ? wrote : value_python(&pool, &v);
}

UTEST(expr, assigns)
{
    ASSERT_STREQ(assign("val(p.q) = 5"), "4660 uint16=5");
    ASSERT_STREQ(assign("val(t[1]) += 1"), "66 uint16=67");
    ASSERT_STREQ(assign("(val( t [ a - 6 ] )) *= val(t)[0]"), "66 uint16=4224");
    ASSERT_STREQ(assign("val(p.r[1]) = [1, b, 0]"), "4675 int8 * 3=[1, -3, 0]");
    ASSERT_STREQ(assign("val(7, uint8) += 1"), "7 uint8=8");
    ASSERT_STREQ(assign("val(7, uint8)//=2"), "7 uint8=3");
    ASSERT_STREQ(assign("val(val(7, uint8), uint8 * 2) = [1, (2, 3)]"), "7 uint8 * 2=[1, (2, 3)]");
    ASSERT_STREQ(assign("val(t + 2, int24) = <p.q"), "66 int24=52");
    /* catches: a % that is a number where it is an operator, or the reverse. */
    ASSERT_STREQ(assign("val(t[0]) %= %1010"), "64 uint16=4");
    /* catches: a symbol of XRAM that is written in RAM, or a value that is made of one. */
    ASSERT_STREQ(assign("val(mote) = 100"), "XRAM+768 uint16=100");
    ASSERT_STREQ(assign("val(6 + mote - 1, uint8) = mote"), "XRAM+773 uint8=768");
    ASSERT_STREQ(assign("val(val(mote), uint8) = 1"), "768 uint8=1");
    ASSERT_STREQ(assign("val(mote - mote, uint8) = 1"), "0 uint8=1");
    ASSERT_STREQ(assign("keys=\"x\""), "keys[]=\"x\"");
    ASSERT_STREQ(assign("keys.a = 1 == 1"), "keys[\"a\"]=True");
    ASSERT_STREQ(assign("(pads[a - 7][\"a\"]) = []"), "pads[0, \"a\"]=[]");
    ASSERT_STREQ(assign("pads[0][\"1\"] -= 9"), "pads[0, \"1\"]=-2");
    ASSERT_STREQ(assign("pads[1].a ^= 0xFF"), "pads[1, \"a\"]=255");
    ASSERT_STREQ(assign("val(7, uint8) == 7"), "True");

    /* catches: a name that is the machine's where an address is meant, and the program's
     * anywhere else. */
    ASSERT_STREQ(assign("val(keys) = 1"), "32 uint8=1");
    ASSERT_STREQ(assign("val(1 + (keys), uint8) = keys.a"), "33 uint8=True");
    ASSERT_STREQ(assign("val(pads[0][\"1\"], uint8) = 1"), "7 uint8=1");
    ASSERT_STREQ(assign("val(val(1, uint8) + keys, uint8) = keys + 1"), "unsupported operand type(s) for +: 'dict' and 'int'");

    ASSERT_STREQ(assign("a = 5"), "cannot assign to 'a'");
    ASSERT_STREQ(assign("t[1] = 5"), "cannot assign to 't[1]'");
    ASSERT_STREQ(assign("keys = 5"), "keys[]=5");
    ASSERT_STREQ(assign("val(t) + 1 = 5"), "cannot assign to 'val(t) + 1'");
    ASSERT_STREQ(assign("val(t)[0] = 5"), "cannot assign to 'val(t)[0]'");
    ASSERT_STREQ(assign("sizeof(t) = 5"), "cannot assign to 'sizeof(t)'");
    ASSERT_STREQ(assign("len(t) = 5"), "cannot assign to 'len(t)'");
    ASSERT_STREQ(assign("uint8(t) = 5"), "cannot assign to 'uint8(t)'");
    ASSERT_STREQ(assign("(val(t), 1) = 5"), "cannot assign to '(val(t), 1)'");
    ASSERT_STREQ(assign("<val(t) = 5"), "cannot assign to '<val(t)'");
    ASSERT_STREQ(assign("keys.word[0:1] = 5"), "cannot assign to 'keys.word[0:1]'");
    ASSERT_STREQ(assign("not keys = 5"), "cannot assign to 'not keys'");
    ASSERT_STREQ(assign("\"x\" = 5"), "cannot assign to '\"x\"'");
    ASSERT_STREQ(assign("val(t) ="), "expected a value after '='");
    ASSERT_STREQ(assign("val(t) = 5 = 6"), "invalid syntax: '='");
    ASSERT_STREQ(assign("val(t) = 5 6"), "invalid syntax: '6'");
    ASSERT_STREQ(assign("val(nope) = "), "expected a value after '='");
    ASSERT_STREQ(assign("val(t) /= 5"), "invalid syntax: '='");
    ASSERT_STREQ(assign("val(t) **= 5"), "invalid syntax: '='");
    ASSERT_STREQ(assign("val(p.q) = 1.5"), "expected an integer, not 'float'");
    ASSERT_STREQ(assign("val(t) += 1"), "unsupported operand type(s) for +: 'list' and 'int'");
    ASSERT_STREQ(assign("val(code) = 1"), "'code' has no type: val(code, uint8)");
}

/* What a fixed expression is worth, or why it fails. */
static const char *fixed(const char *text)
{
    expr_t e;
    value_t v;
    start(&e, text);
    expr_fix(&e);
    return expr_read(&e, "", &v) == VALUE_OK ? value_python(&pool, &v) : pool.why;
}

/* catches: an address that is kept and was worked out from what the machine held; a fixed
 * expression that loses a rule of the language; a mistake in the line that is reported after
 * the refusal. */
UTEST(expr, a_fixed_one_reads_nothing)
{
    ASSERT_STREQ(fixed("t + 6 * 4"), "88");
    ASSERT_STREQ(fixed("(p.q - a) // 2 + t"), "2390");
    ASSERT_STREQ(fixed("mote + 6"), "774");
    ASSERT_STREQ(fixed("0x200 == $0200 == 512 == %1000000000"), "True");
    ASSERT_STREQ(fixed("sizeof(t) + len(t) + crc(\"x\") * 0"), "18");
    ASSERT_STREQ(fixed("t[1] + t[3 - 2] - t"), "cannot add two addresses");
    /* In an address the name is the program's. */
    ASSERT_STREQ(fixed("keys + 1"), "33");
    ASSERT_STREQ(fixed("t[val(t[0]) - 64]"), "an address cannot depend on memory or registers: 'val'");
    ASSERT_STREQ(fixed("val(a, uint8)"), "an address cannot depend on memory or registers: 'val'");
    ASSERT_STREQ(fixed("pads"), "an address cannot depend on memory or registers: 'pads'");
    ASSERT_STREQ(fixed("1 + pads[0].a"), "an address cannot depend on memory or registers: 'pads'");
    ASSERT_STREQ(fixed("crc(screen)"), "an address cannot depend on memory or registers: 'screen'");
    ASSERT_STREQ(fixed("val(t) +"), "expected a value after '+'");
    ASSERT_STREQ(fixed("nope + val(t)"), "unknown name");
}

/* catches: a mistake later in the line that is reported after something that fails when
 * it is worked out. */
UTEST(expr, says_what_is_wrong)
{
    static const struct
    {
        const char *text, *why;
    } cases[] = {
        {"nope = 3", "cannot assign to 'nope'"},
        {"1 // 0 +", "expected a value after '+'"},
        {"val(a", "'(' was never closed"},
        {"[1, 2", "'[' was never closed"},
        {"keys[1", "'[' was never closed"},
        {"sizeof(t", "'(' was never closed"},
        {"1 // 0 @", "invalid syntax: '@'"},
        {"1 \xE2\x82\xAC", "invalid character '\xE2\x82\xAC' (U+20AC)"},
        {"0x + 1", "invalid hexadecimal literal '0x'"},
        {"'ab'", "expected a character, but string of length 2 found"},
        {"''", "expected a character, but string of length 0 found"},
        {"'\\q'", "invalid escape sequence '\\q'"},
        {"'\xC3\xA9'", "invalid character '\xC3\xA9' (U+00E9)"},
        {"'\\'", "unterminated string literal"},
        {"'a", "unterminated string literal"},
        {"0b", "invalid binary literal '0b'"},
        {"1_", "invalid decimal literal '1_'"},
        {"010", "leading zeros in decimal integer literals are not permitted: '010'"},
        {"1 \xC2\xA0", "invalid non-printable character U+00A0"},
        {"", "missing required argument"},
        {"not", "expected a value after 'not'"},
        {"keys.", "expected an attribute after '.'"},
        {"(", "'(' was never closed"},
        {"val(a,", "'(' was never closed"},
        {"[1,", "'[' was never closed"},
        {"keys[1:", "'[' was never closed"},
        {"1)", "unmatched ')'"},
        {")", "unmatched ')'"},
        {"(1]", "closing parenthesis ']' does not match opening parenthesis '('"},
        {"1 < \"a\"", "'<' not supported between instances of 'int' and 'str'"},
        {"0 ** -1", "0.0 cannot be raised to a negative power"},
        {"\"ab", "unterminated string literal"},
        {"\"a\\q\"", "invalid escape sequence '\\q'"},
        {"\"\xFF\"", "'utf-8' codec can't decode byte 0xff"},
        {"1 // 0", "division by zero"},
        {"1 << -1", "negative shift count"},
        {"1 << 64", "int too big to convert"},
        {"1 << True << None", "unsupported operand type(s) for <<: 'int' and 'NoneType'"},
        {"\"a\" + \"b\"", "unsupported operand type(s) for +: 'str' and 'str'"},
        {"-[1]", "bad operand type for unary -: 'list'"},
        {"1 in 5", "argument of type 'int' is not iterable"},
        {"1 in \"5\"", "'in <string>' requires string as left operand, not int"},
        {"5[0]", "'int' object is not subscriptable"},
        {"(5).a", "'int' object has no attribute 'a'"},
        {"5 .a", "'int' object has no attribute 'a'"},
        {"a keys", "invalid syntax: 'keys'"},
        {".keys", "invalid syntax: '.'"},
        {"5 in .keys", "invalid syntax: '.'"},
        {"crc(screenshot", "'(' was never closed"},
        {"crc(screenshot, 1)", "crc() takes exactly one argument (2 given)"},
        {"sizeof(src/m.c/t)", "expected an integer, not 'float'"},
        {"size(t)", "unknown name"},
        {"a(1)", "'int' object is not callable"},
        {"val(5)", "'5' has no type: val(5, uint8)"},
        {"val( t + 1 )", "'t + 1' has no type: val(t + 1, uint8)"},
        {"val(t, 2)", "expected a class, not 'int'"},
        {"val(t, uint8, 1)", "val() takes 1 or 2 arguments (3 given)"},
        {"val(70000, uint8)", "address must be in range(0, 65536), not 70000"},
        {"val(gone)", "'gone' is not in the linked program"},
        {"[gone]", "'gone' is not in the linked program"},
        {"sizeof(code)", "'code' has no size"},
        {"sizeof(5)", "object of type 'int' has no sizeof()"},
        {"t + mote", "cannot add two addresses"},
        {"t - mote", "cannot subtract addresses in different memories"},
        {"t[", "'[' was never closed"},
        {"t[]", "invalid syntax: ']'"},
        {"t[1:2]", "'int' object is not subscriptable"},
        {"t[\"a\"]", "expected an integer, not 'str'"},
        {"t[1.5]", "expected an integer, not 'float'"},
        {"t[2 ** 63]", "list index out of range"},
        {"p.q[0]", "'p.q' is not an array"},
        {"p.r[1][-1][0]", "'p.r[1][-1]' is not an array"},
        {"t[1 << -1]", "negative shift count"},
        {"uint8(300)", "uint8 must be in range(0, 256), not 300"},
        {"uint8(t[0], 2)", "uint8() takes one number or one list (2 given)"},
        {"(int16 * 2)([1])", "expected a list of 2, got 1"},
        {"(int16 * 2)(1, 2)", "int16 * 2() takes one list (2 given)"},
        {"uint8 * -1", "count must be in range(0, 65537), not -1"},
        {"<\"a\"", "unsupported operand type(s) for &: 'str' and 'int'"},
        {"%2", "invalid binary literal '%2'"},
        {"(1, 2)[2]", "tuple index out of range"},
        {"len(5)", "object of type 'int' has no len()"},
        {"len(t + 1)", "object of type 'int' has no len()"},
        {"len(None)", "object of type 'NoneType' has no len()"},
        {"len(pads[0])", "object of type 'dict' has no len()"},
        {"hex(\"5\")", "expected an integer, not 'str'"},
        {"1 is 1", "invalid syntax: '1'"},
        {"1 is not t", "invalid syntax: 't'"},
        {"1 is (None)", "invalid syntax: '('"},
        {"1 is", "expected a value after 'is'"},
        {"1 is not", "expected a value after 'not'"},
        {"t.", "expected an attribute after '.'"},
        {"[1][None]", "list indices must be integers or slices, not NoneType"},
        {"[1][-2]", "list index out of range"},
        {"[1][::0]", "slice step cannot be zero"},
        {"keys.nope", "'keys' has no attribute 'nope'"},
        {"pads[0][99]", "'keys' has no key 99"},
        {"crc(256)", "byte must be in range(0, 256), not 256"},
        {"crc(None)", "expected an integer, not 'NoneType'"},
        {"uint8(\"a\")", "expected an integer, not 'str'"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++)
        ASSERT_STREQ(assign(cases[i].text), cases[i].why);
}

/* catches: a line of brackets or of operators that ends the emulator. */
UTEST(expr, goes_so_deep_and_no_deeper)
{
    static const char *const around[][3] = {
        {"(", "1", ")"}, {"[", "1", "]"}, {"uint8(", "1", ")"}, {"val(", "1", ", uint8)"}, {"(", "1", ",)"}, {"crc(", "1", ")"}, {"len(", "1", ")"}, {"hex(", "1", ")"},
        {"t[", "1", "]"}, {"[1][", "0", "]"}, {"not ", "1", ""}, {"- ", "1", ""}, {"< ", "1", ""}, {"1 ** ", "1", ""},
    };
    static char text[300000];
    for (size_t i = 0; i < sizeof around / sizeof *around; i++)
        for (int deep = 250; deep <= 20000; deep += 19750)
        {
            size_t len = 0;
            for (int k = 0; k <= 2 * deep; k++)
            {
                const char *part = around[i][k < deep ? 0 : k == deep ? 1 : 2];
                strcpy(text + len, part);
                len += strlen(part);
            }
            const bool refused = !strcmp(assign(text), "maximum recursion depth exceeded");
            ASSERT_EQ(deep > 250, refused);
        }
}

/* A command takes its parts one after the other. */
UTEST(expr, reads_the_parts_of_a_line)
{
    expr_t e;
    value_t v;
    /* poke: an address and a value. Without a space, or with one on both sides, it is an operator. */
    static const struct
    {
        const char *text, *address, *value;
    } cases[] = {
        {"t 5", "64", "5"}, {"t+1 5", "65", "5"}, {"t + 1 5", "65", "5"}, {"t -5", "64", "-5"}, {"t-1 - 2 -5", "61", "-5"},
        {"t [1, 2]", "64", "[1, 2]"}, {"t[1] [1]", "66", "[1]"}, {"t (1, 2)", "64", "(1, 2)"}, {"t %101", "64", "5"}, {"t <p.q", "64", "52"},
        {"(t -1) 5", "63", "5"}, {"t >p.q + 1", "64", "19"}, {"t[2 -1] -1", "66", "-1"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++)
    {
        start(&e, cases[i].text);
        ASSERT_EQ(expr_address(&e, NULL, &v), VALUE_OK);
        ASSERT_STREQ(value_python(&pool, &v), cases[i].address);
        ASSERT_EQ(expr_read(&e, "", &v), VALUE_OK);
        ASSERT_STREQ(value_python(&pool, &v), cases[i].value);
    }

    start(&e, "t[1] [1, 2] within a + 1");
    ASSERT_EQ(expr_address(&e, NULL, &v), VALUE_OK);
    ASSERT_EQ(v.kind, VALUE_SYMBOL);
    ASSERT_EQ(expr_read(&e, "within", &v), VALUE_OK);
    ASSERT_STREQ(value_python(&pool, &v), "[1, 2]");
    ASSERT_FALSE(expr_keyword(&e, "with"));
    ASSERT_TRUE(expr_keyword(&e, "within"));
    ASSERT_EQ(expr_read(&e, "", &v), VALUE_OK);
    ASSERT_STREQ(value_python(&pool, &v), "8");
    ASSERT_EQ(expr_end(&e), VALUE_OK);

    start(&e, "a keys[4] pads[0].a (keys) keys.a");
    for (int i = 0; i < 5; i++)
    {
        ASSERT_TRUE(expr_more(&e));
        ASSERT_EQ(expr_read(&e, NULL, &v), VALUE_OK);
    }
    ASSERT_EQ(expr_end(&e), VALUE_OK);

    /* The address of run to and call. */
    start(&e, "keys + 1 keys");
    ASSERT_EQ(expr_address(&e, NULL, &v), VALUE_OK);
    ASSERT_STREQ(value_python(&pool, &v), "33");
    ASSERT_EQ(expr_read(&e, NULL, &v), VALUE_OK);
    ASSERT_EQ(v.kind, VALUE_HASH);
}

UTEST(expr, knows_a_word_or_a_text_alone)
{
    static const struct
    {
        const char *text;
        expr_only_t only;
    } cases[] = {
        {"keys", EXPR_ONLY_WORD}, {"(keys)", EXPR_ONLY_WORD}, {"\"x\"", EXPR_ONLY_TEXT}, {"(\"x\")", EXPR_ONLY_TEXT},
        {"a", EXPR_MORE}, {"0 or keys", EXPR_MORE}, {"(keys,)", EXPR_MORE}, {"\"x\"[0]", EXPR_MORE}, {"keys.a", EXPR_MORE},
        {"\"x\" == \"x\"", EXPR_MORE}, {"crc(\"x\")", EXPR_MORE}, {"[\"x\"]", EXPR_MORE}, {"not \"x\"", EXPR_MORE},
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++)
    {
        expr_t e;
        value_t v;
        start(&e, cases[i].text);
        ASSERT_EQ(expr_read(&e, "", &v), VALUE_OK);
        ASSERT_EQ(e.only, cases[i].only);
    }
}

/* catches: a symbol that loses its name, its class or its memory on the way, or an address
 * that was worked out and has a name or a class. */
UTEST(expr, gives_a_symbol_with_what_is_known)
{
    static const struct
    {
        const char *text, *name, *type;
        int64_t addr;
        bool xram;
    } cases[] = {
        {"t", "t", "uint16 * 6", 0x40, false}, {"( t ) [ a - 6 ]", "t[1]", "uint16", 0x42, false}, {"p . r[1][-1]", "p.r[1][-1]", "int8", 0x1245, false},
        {"t + 1", NULL, NULL, 0x41, false}, {"mote", "mote", "uint16", 0x300, true}, {"1 + mote - 2", NULL, NULL, 0x2FF, true},
        {"code", "code", NULL, 0x200, false}, {"0 or t", "t", "uint16 * 6", 0x40, false},
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++)
    {
        expr_t e;
        value_t v;
        start(&e, cases[i].text);
        ASSERT_EQ(expr_read(&e, "", &v), VALUE_OK);
        ASSERT_EQ(v.kind, VALUE_SYMBOL);
        ASSERT_EQ((int64_t)v.bits, cases[i].addr);
        ASSERT_EQ(v.where->xram, cases[i].xram);
        ASSERT_EQ(!v.where->name, !cases[i].name);
        if (cases[i].name)
            ASSERT_TRUE(same(cases[i].name, v.where->name, v.where->len));
        ASSERT_EQ(!v.type, !cases[i].type);
        if (cases[i].type)
            ASSERT_STREQ(class_text(&pool, v.type), cases[i].type);
    }
}

UTEST(expr, tells_where_a_match_ends)
{
    expr_t e;
    value_t v;
    const char *text = "\"b\" in \"abc\"";
    match = NULL;
    start(&e, text);
    ASSERT_EQ(expr_read(&e, "", &v), VALUE_OK);
    ASSERT_TRUE(match != NULL && *match == 'c');
    match = NULL;
    start(&e, "\"b\" not in \"abc\" or \"x\" in \"abc\"");
    ASSERT_EQ(expr_read(&e, "", &v), VALUE_OK);
    ASSERT_TRUE(match == NULL);
}

UTEST(expr, ends_at_a_comment)
{
    static const struct
    {
        const char *line, *rest;
    } cases[] = {
        {"# all", "# all"}, {"a # b", "# b"}, {"a#b", ""}, {"a '#' # b", "# b"}, {"\"# \\\" # \" # b", "# b"},
        {"' #", "#"}, {"'\"' # \"", "# \""}, {"\" # b", ""},
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++)
        ASSERT_STREQ(cases[i].line + expr_length(cases[i].line, strlen(cases[i].line)), cases[i].rest);
}

UTEST(value, is_cut_short_in_a_message)
{
    char text[301];
    memset(text, 'x', 300);
    text[300] = 0;
    const value_t v = value_string(text);
    const char *shown = value_shown(&pool, &v);
    ASSERT_EQ(strlen(shown), 103u);
    ASSERT_STREQ(shown + 100, "...");
}
