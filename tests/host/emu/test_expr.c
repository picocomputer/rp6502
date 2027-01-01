/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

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

/* The same names as NAMES and REFUSED in expr_cases.py. */
static value_status_t lookup(value_pool_t *p, expr_form_t form, const char *name, size_t len, value_t *out,
                             expr_origin_t *origin)
{
    static const struct
    {
        expr_form_t form;
        const char *name;
        value_status_t status;
        int64_t value;
    } names[] = {
        {EXPR_NAME, "a", VALUE_OK, 7},
        {EXPR_NAME, "b", VALUE_OK, -3},
        {EXPR_NAME, "p.q", VALUE_OK, 0x1234},
        {EXPR_NAME, "INT64_MAX", VALUE_OK, INT64_MAX},
        {EXPR_NAME, "INT64_MIN", VALUE_OK, INT64_MIN},
        {EXPR_NAME, "keys", VALUE_OK, 0x20},
        {EXPR_NAME, "screenshot", VALUE_OK, 0x21},
        {EXPR_NAME, "t", VALUE_OK, 0x40},
        {EXPR_NAME, "t[1]", VALUE_OK, 0x42},
        {EXPR_NAME, "t[7]", VALUE_OK, 0x4E},
        {EXPR_NAME, "t[-1]", VALUE_OK, 0x4A},
        {EXPR_NAME, "p.r[1].s", VALUE_OK, 0x1250},
        {EXPR_ADDR, "a", VALUE_OK, 7},
        {EXPR_ADDR, "keys", VALUE_OK, 0x20},
        {EXPR_ADDR, "t[1]", VALUE_OK, 0x42},
        {EXPR_SIZE, "t", VALUE_OK, 12},
        {EXPR_SIZE, "t[1]", VALUE_OK, 2},
        {EXPR_SIZE, "p.q", VALUE_OK, 2},
        {EXPR_LEN, "t", VALUE_OK, 6},
        {EXPR_LEN, "t[1]", VALUE_OK, 3},
        {EXPR_LEN, "gone", VALUE_OK, 2},
        {EXPR_VAL, "a", VALUE_OK, 99},
        {EXPR_VAL, "t[1]", VALUE_OK, 5},
        {EXPR_VAL, "b", VALUE_REFUSED, 0},
    };
    if (form == EXPR_TYPE || form == EXPR_OVERLAY)
    {
        const bool t = same("t", name, len);
        *out = form == EXPR_TYPE && t ? value_string("uint16[6]") : value_none();
        return t ? VALUE_OK : value_fail(p, VALUE_NAME, "unknown name");
    }
    /* mote is in XRAM, and not a name of expr_cases.py. */
    if (form == EXPR_NAME && same("mote", name, len))
    {
        *out = value_number(0x300);
        *origin = (expr_origin_t){.name = name, .len = len, .xram = true};
        return VALUE_OK;
    }
    /* A name that is no array. */
    expr_origin_t unused;
    if (form == EXPR_LEN && !same("t", name, len) && !same("t[1]", name, len) &&
        lookup(p, EXPR_NAME, name, len, out, &unused) == VALUE_OK)
        return value_fail(p, VALUE_TYPE, "no such length");
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        if (names[i].form == form && same(names[i].name, name, len))
        {
            *out = value_number(names[i].value);
            if (form == EXPR_NAME || form == EXPR_ADDR || form == EXPR_VAL)
                *origin = (expr_origin_t){.name = name, .len = len};
            return names[i].status == VALUE_OK ? VALUE_OK : value_fail(p, names[i].status, "no such value");
        }
    return value_fail(p, VALUE_NAME, "unknown name");
}

static bool has(const char *name, size_t len)
{
    return same("keys", name, len) || same("screenshot", name, len) || same("a", name, len) || same("t", name, len);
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

static value_t at_address(uint64_t addr, const expr_place_t *place)
{
    uint8_t data[8];
    for (int i = 0; i < 8; i++)
        data[i] = (uint8_t)(addr >> (8 * i));
    return value_from_memory(data, place->size, place->is_signed);
}

/* A memory where each number is its address, cut to its size. */
static value_status_t number(value_pool_t *p, const expr_place_t *place, value_t *out)
{
    (void)p;
    value_t *list = value_alloc(p, (size_t)place->count * sizeof *list);
    for (int64_t i = 0; i < place->count; i++)
        list[i] = at_address((uint64_t)(place->addr + i * place->size), place);
    *out = place->is_list ? value_list(list, (size_t)place->count) : at_address((uint64_t)place->addr, place);
    return VALUE_OK;
}

static value_status_t write_number(value_pool_t *p, const expr_place_t *place, const value_t *value)
{
    const int len = place->origin.name ? (int)place->origin.len : 0;
    snprintf(wrote, sizeof wrote, "%s:%.*s:%c%d:%lld:%d=%s", place->origin.xram ? "xram" : "", len,
             len ? place->origin.name : "",
             place->is_signed ? 'i' : 'u', place->size, (long long)place->addr,
             place->is_list ? (int)place->count : -1, value_json(p, value));
    return VALUE_OK;
}

static value_status_t assign_name(value_pool_t *p, const char *name, size_t len, const value_t *value)
{
    snprintf(wrote, sizeof wrote, "val %.*s=%s", (int)len, name, value_json(p, value));
    return VALUE_OK;
}

static value_status_t set(value_pool_t *p, const expr_part_t *part, const value_t *value)
{
    const value_t keys = value_list(part->keys, (size_t)part->count);
    snprintf(wrote, sizeof wrote, "%.*s%s=%s", (int)part->len, part->name, value_json(p, &keys), value_json(p, value));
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

static const expr_host_t host = {lookup, has, assign_name, word, number, write_number, set, crc, found};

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
        const char *got = st == VALUE_OK ? value_json(&pool, &v) : statuses[st];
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
    return assigned ? wrote : value_json(&pool, &v);
}

UTEST(expr, assigns)
{
    ASSERT_STREQ(assign("uint8(a) = 5"), ":a:u1:7:-1=5");
    ASSERT_STREQ(assign("int16(1 + a - b + b, 2) = [1, b]"), ":a:i2:8:2=[1, -3]");
    ASSERT_STREQ(assign("uint8(7) += 1"), "::u1:7:-1=8");
    ASSERT_STREQ(assign("uint8(uint8(7)) <<= uint8(2)"), "::u1:7:-1=28");
    ASSERT_STREQ(assign("uint8(7)//=2"), "::u1:7:-1=3");
    /* catches: a name of the value, or of an address in the address, taken for the memory of
     * what is assigned to. */
    ASSERT_STREQ(assign("uint16(7) += a"), "::u2:7:-1=14");
    ASSERT_STREQ(assign("uint8(uint8(a) + 1, a) = a"), "::u1:8:7=7");
    ASSERT_STREQ(assign("uint8(uint8(a) + p.q) = 1"), ":p.q:u1:4667:-1=1");
    /* catches: a symbol of XRAM that is written in RAM, or a number of xram() that is. */
    ASSERT_STREQ(assign("uint16(mote) = 100"), "xram:mote:u2:768:-1=100");
    ASSERT_STREQ(assign("uint8(6 + mote, 2) = [1, 2]"), "xram:mote:u1:774:2=[1, 2]");
    ASSERT_STREQ(assign("uint8(xram($C400)) = 1"), "xram::u1:50176:-1=1");
    ASSERT_STREQ(assign("uint8(6 + xram($C400)) = 1"), "xram::u1:50182:-1=1");
    ASSERT_STREQ(assign("uint8(xram(uint16(a)) + 6) = 1"), "xram::u1:13:-1=1");
    ASSERT_STREQ(assign("uint8(xram(mote + 1)) = 1"), "xram:mote:u1:769:-1=1");
    ASSERT_STREQ(assign("uint8(xram(4) + mote) = 1"), "xram:mote:u1:772:-1=1");
    /* catches: the XRAM of an address that stays for the next one, or for the value. */
    ASSERT_STREQ(assign("uint8(uint8(xram(5)) + uint8(mote)) = xram(1)"), "::u1:5:-1=1");
    ASSERT_STREQ(assign("uint8(uint8(mote, 2)[0] + a) = 1"), ":a:u1:7:-1=1");
    /* catches: a symbol of RAM that xram() moves to XRAM. */
    ASSERT_STREQ(assign("uint8(xram(a)) = 1"), "'a' is not in XRAM");
    ASSERT_STREQ(assign("uint8(xram(1 + p.q)) = 1"), "'p.q' is not in XRAM");
    ASSERT_STREQ(assign("uint8(a + xram(1)) = 1"), "'a' is not in XRAM");
    ASSERT_STREQ(assign("uint8(xram(1) + a) = 1"), "'a' is not in XRAM");
    ASSERT_STREQ(assign("xram(a)"), "'a' is not in XRAM");
    ASSERT_STREQ(assign("xram(\"a\")"), "expected an integer, not 'str'");
    /* catches: a type with a memory in front that is read as the type alone. */
    ASSERT_STREQ(assign("xram.uint8(5) = 1"), "invalid syntax: 'xram.uint8'");
    ASSERT_STREQ(assign("0 and xram.uint16(5, 2)"), "invalid syntax: 'xram.uint16'");
    ASSERT_STREQ(assign("castle.hall.int8($4000)"), "invalid syntax: 'castle.hall.int8'");
    ASSERT_STREQ(assign("keys=\"x\""), "keys[]=\"x\"");
    ASSERT_STREQ(assign("keys.a = 1 == 1"), "keys[\"a\"]=true");
    ASSERT_STREQ(assign("(pads[a - 7][\"a\"]) = []"), "pads[0, \"a\"]=[]");
    ASSERT_STREQ(assign("pads[0][\"1\"] -= 9"), "pads[0, \"1\"]=-2");
    ASSERT_STREQ(assign("pads[1].a ^= 0xFF"), "pads[1, \"a\"]=255");
    ASSERT_STREQ(assign("uint8(a) == 7"), "true");

    /* val() takes a name with what follows it. */
    ASSERT_STREQ(assign("val(a) = 5"), "val a=5");
    ASSERT_STREQ(assign("val(a) += 1"), "val a=100");
    ASSERT_STREQ(assign("(val( t [ a - 6 ] )) *= val(a)"), "val t[1]=495");
    ASSERT_STREQ(assign("val(p.r[uint8(1)].s) = [1, 2]"), "val p.r[1].s=[1, 2]");
    ASSERT_STREQ(assign("val(keys) = 1"), "val keys=1");
    ASSERT_STREQ(assign("val(a) + 1 = 5"), "cannot assign to 'val(a) + 1'");
    ASSERT_STREQ(assign("val(a)[0] = 5"), "cannot assign to 'val(a)[0]'");
    ASSERT_STREQ(assign("addr(a) = 5"), "cannot assign to 'addr(a)'");
    ASSERT_STREQ(assign("size(t) = 5"), "cannot assign to 'size(t)'");
    ASSERT_STREQ(assign("len(t) = 5"), "cannot assign to 'len(t)'");
    /* catches: an argument that is a name in one half of the line, taken for one in the other. */
    ASSERT_STREQ(assign("uint8(len(t)) = len(t) + len([a])"), "::u1:6:-1=7");
    ASSERT_STREQ(assign("uint8(len(t)) += len((t))"), "::u1:6:-1=12");
    /* catches: a value in an argument that says where the answer is. */
    ASSERT_STREQ(assign("uint8(len([mote]) + a) = crc([mote & 1]) & 1"), ":a:u1:8:-1=1");

    /* catches: a name that is the machine's where an address is meant, and the program's
     * anywhere else. */
    ASSERT_STREQ(assign("uint8(keys) = 1"), ":keys:u1:32:-1=1");
    ASSERT_STREQ(assign("uint8(1 + (keys)) = keys.a"), ":keys:u1:33:-1=true");
    ASSERT_STREQ(assign("uint8(pads[0][\"1\"]) = 1"), "::u1:7:-1=1");
    ASSERT_STREQ(assign("uint8(5, keys + 1) = 1"), "::u1:5:33=1");
    ASSERT_STREQ(assign("uint8(xram(keys)) = 1"), "'keys' is not in XRAM");
    ASSERT_STREQ(assign("uint8(uint8(1) + keys) = keys + 1"), "unsupported operand type(s) for +: 'dict' and 'int'");

    ASSERT_STREQ(assign("a = 5"), "cannot assign to 'a'");
    ASSERT_STREQ(assign("t[1] = 5"), "cannot assign to 't[1]'");
    ASSERT_STREQ(assign("keys = 5"), "keys[]=5");
    ASSERT_STREQ(assign("uint8(a) + 1 = 5"), "cannot assign to 'uint8(a) + 1'");
    ASSERT_STREQ(assign("uint8(a, 2)[0] = 5"), "cannot assign to 'uint8(a, 2)[0]'");
    ASSERT_STREQ(assign("keys.word[0:1] = 5"), "cannot assign to 'keys.word[0:1]'");
    ASSERT_STREQ(assign("not keys = 5"), "cannot assign to 'not keys'");
    ASSERT_STREQ(assign("\"x\" = 5"), "cannot assign to '\"x\"'");
    ASSERT_STREQ(assign("uint8(a) ="), "expected a value after '='");
    ASSERT_STREQ(assign("uint8(a) = 5 = 6"), "invalid syntax: '='");
    ASSERT_STREQ(assign("uint8(a) = 5 6"), "invalid syntax: '6'");
    ASSERT_STREQ(assign("uint8(nope) = "), "expected a value after '='");
    ASSERT_STREQ(assign("uint8(a) /= 5"), "invalid syntax: '='");
    ASSERT_STREQ(assign("uint8(a) **= 5"), "invalid syntax: '='");
    ASSERT_STREQ(assign("uint8(a) = 1.5"), "expected an integer, not 'float'");
    ASSERT_STREQ(assign("uint8(a, 2) += 1"), "unsupported operand type(s) for +: 'list' and 'int'");
}

/* What a fixed expression is worth, or why it fails. */
static const char *fixed(const char *text)
{
    expr_t e;
    value_t v;
    start(&e, text);
    expr_fix(&e);
    return expr_read(&e, "", &v) == VALUE_OK ? value_json(&pool, &v) : pool.why;
}

/* catches: an address that is kept and was worked out from what the machine held; a fixed
 * expression that loses a rule of the language; a mistake in the line that is reported after
 * the refusal. */
UTEST(expr, a_fixed_one_reads_nothing)
{
    ASSERT_STREQ(fixed("a + 6 * 4"), "31");
    ASSERT_STREQ(fixed("(p.q - a) // 2 + a"), "2333");
    ASSERT_STREQ(fixed("xram(mote + 6)"), "774");
    ASSERT_STREQ(fixed("xram(a)"), "'a' is not in XRAM");
    ASSERT_STREQ(fixed("0x200 == $0200 == 512"), "true");
    ASSERT_STREQ(fixed("size(t) + crc(\"x\") * 0"), "12");
    ASSERT_STREQ(fixed("len(t) + len(hex(a))"), "9");
    ASSERT_STREQ(fixed("len(val(t))"), "unknown name");
    ASSERT_STREQ(fixed("addr(t[1]) + t[3 - 2] - a"), "125");
    /* In an address the name is the program's. */
    ASSERT_STREQ(fixed("keys + 1"), "33");
    ASSERT_STREQ(fixed("t[uint8(a)]"), "an address cannot depend on memory or registers: 'uint8'");
    ASSERT_STREQ(fixed("val(a)"), "an address cannot depend on memory or registers: 'val'");
    ASSERT_STREQ(fixed("uint8(a)"), "an address cannot depend on memory or registers: 'uint8'");
    ASSERT_STREQ(fixed("a + int16(a, 2)[0]"), "an address cannot depend on memory or registers: 'int16'");
    ASSERT_STREQ(fixed("xram(uint64(mote))"), "an address cannot depend on memory or registers: 'uint64'");
    ASSERT_STREQ(fixed("pads"), "an address cannot depend on memory or registers: 'pads'");
    ASSERT_STREQ(fixed("1 + pads[0].a"), "an address cannot depend on memory or registers: 'pads'");
    ASSERT_STREQ(fixed("crc(screen)"), "an address cannot depend on memory or registers: 'screen'");
    ASSERT_STREQ(fixed("uint8(a) +"), "expected a value after '+'");
    ASSERT_STREQ(fixed("nope + uint8(a)"), "unknown name");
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
        {"uint8(a", "'(' was never closed"},
        {"[1, 2", "'[' was never closed"},
        {"keys[1", "'[' was never closed"},
        {"size(t", "'(' was never closed"},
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
        {"uint8(a,", "'(' was never closed"},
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
        {"crc(screenshot, 1)", "invalid syntax: ','"},
        {"size(src/m.c/t)", "invalid syntax: '/'"},
        {"sizeof(t)", "invalid syntax: '('"},
        {"countof(t)", "invalid syntax: '('"},
        {"count(t)", "invalid syntax: '('"},
        {"address(t)", "invalid syntax: '('"},
        {"define(t)", "invalid syntax: '('"},
        {"val(5)", "invalid syntax: '5'"},
        {"val((a))", "invalid syntax: '('"},
        {"val(a + 1)", "invalid syntax: '+'"},
        {"val(a, 2)", "invalid syntax: ','"},
        {"addr(pads)", "unknown name"},
        {"t[", "'[' was never closed"},
        {"t[]", "invalid syntax: ']'"},
        {"t[1:2]", "invalid syntax: ':'"},
        {"t[\"a\"]", "expected an integer, not 'str'"},
        {"t[1.5]", "expected an integer, not 'float'"},
        {"t[2 ** 63]", "unknown name"},
        {"t[1 << -1]", "negative shift count"},
        {"len(5)", "object of type 'int' has no len()"},
        {"len(t + 1)", "object of type 'int' has no len()"},
        {"len(None)", "object of type 'NoneType' has no len()"},
        {"len(keys)", "object of type 'dict' has no len()"},
        {"len(t, 1)", "invalid syntax: ','"},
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
        {"uint8(1, -1)", "count must be in range(0, 65537), not -1"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++)
        ASSERT_STREQ(assign(cases[i].text), cases[i].why);
}

/* catches: a line of brackets or of operators that ends the emulator. */
UTEST(expr, goes_so_deep_and_no_deeper)
{
    static const char *const around[][3] = {
        {"(", "1", ")"}, {"[", "1", "]"}, {"uint8(", "1", ")"}, {"xram(", "1", ")"}, {"crc(", "1", ")"}, {"len(", "1", ")"}, {"hex(", "1", ")"},
        {"t[", "1", "]"}, {"val(t[", "1", "])"}, {"[1][", "0", "]"}, {"not ", "1", ""}, {"- ", "1", ""}, {"1 ** ", "1", ""},
    };
    static char text[200000];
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
    expr_place_t place;
    start(&e, "uint8(a, 2) [1, 2] within a + 1");
    ASSERT_EQ(expr_place(&e, &place), VALUE_OK);
    ASSERT_EQ(place.addr, 7);
    ASSERT_EQ(place.count, 2);
    ASSERT_EQ(expr_read(&e, "within", &v), VALUE_OK);
    ASSERT_STREQ(value_json(&pool, &v), "[1, 2]");
    ASSERT_FALSE(expr_keyword(&e, "with"));
    ASSERT_TRUE(expr_keyword(&e, "within"));
    ASSERT_EQ(expr_read(&e, "", &v), VALUE_OK);
    ASSERT_STREQ(value_json(&pool, &v), "8");
    ASSERT_EQ(expr_end(&e), VALUE_OK);

    start(&e, "a (1) -2");
    ASSERT_EQ(expr_read(&e, NULL, &v), VALUE_OK);
    ASSERT_EQ(e.only, EXPR_ONLY_NAME);
    ASSERT_EQ(expr_read(&e, NULL, &v), VALUE_OK);
    ASSERT_STREQ(value_json(&pool, &v), "-1");
    ASSERT_FALSE(expr_more(&e));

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
    ASSERT_STREQ(value_json(&pool, &v), "33");
    ASSERT_EQ(expr_read(&e, NULL, &v), VALUE_OK);
    ASSERT_EQ(v.kind, VALUE_HASH);

    start(&e, "uint8(a)[0] 5");
    ASSERT_EQ(expr_place(&e, &place), VALUE_OK);
    ASSERT_EQ(expr_read(&e, "", &v), VALUE_SYNTAX);
    start(&e, "keys 5");
    ASSERT_EQ(expr_place(&e, &place), VALUE_SYNTAX);
    ASSERT_STREQ(pool.why, "expected memory, not 'keys'");
    start(&e, "val(a) 5");
    ASSERT_EQ(expr_place(&e, &place), VALUE_SYNTAX);
    ASSERT_STREQ(pool.why, "expected memory, not 'val(a)'");
}

UTEST(expr, knows_a_name_or_a_text_alone)
{
    static const struct
    {
        const char *text;
        expr_only_t only;
    } cases[] = {
        {"a", EXPR_ONLY_NAME}, {"(a)", EXPR_ONLY_NAME}, {"p.q", EXPR_ONLY_NAME}, {"keys", EXPR_ONLY_WORD},
        {"t[1]", EXPR_ONLY_NAME}, {"(t)[a]", EXPR_ONLY_NAME}, {"val(a)", EXPR_MORE}, {"addr(a)", EXPR_MORE},
        {"\"x\"", EXPR_ONLY_TEXT}, {"-a", EXPR_MORE}, {"a + b", EXPR_MORE}, {"0 or a", EXPR_MORE},
        {"[a]", EXPR_MORE}, {"uint8(a)", EXPR_MORE}, {"size(t)", EXPR_MORE}, {"len(t)", EXPR_MORE}, {"hex(a)", EXPR_MORE}, {"\"x\"[0]", EXPR_MORE},
        {"keys.a", EXPR_MORE}, {"\"x\" == \"x\"", EXPR_MORE}, {"not a", EXPR_MORE}, {"crc(\"x\")", EXPR_MORE},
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

/* catches: a name alone that is looked up before anyone asks, or with an index that is
 * not worked out. */
UTEST(expr, gives_a_name_alone_with_its_indexes)
{
    static const struct
    {
        const char *text, *name;
    } cases[] = {
        {"a", "a"}, {" nope ", "nope"}, {"(nope).x", "nope.x"}, {"t[a]", "t[7]"}, {"t [ -1 ] . in [ uint8(300) ]", "t[-1].in[44]"},
        {"((p.r)[1]).s", "p.r[1].s"}, {"t[keys.a]", "t[1]"},
    };
    expr_t e;
    expr_only_t only;
    const char *name;
    size_t len;
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++)
    {
        start(&e, cases[i].text);
        ASSERT_EQ(expr_alone(&e, &only, &name, &len), VALUE_OK);
        ASSERT_EQ(only, EXPR_ONLY_NAME);
        ASSERT_EQ(len, strlen(cases[i].name));
        ASSERT_STRNEQ(name, cases[i].name, len);
    }
    start(&e, "t[nope]");
    ASSERT_EQ(expr_alone(&e, &only, &name, &len), VALUE_NAME);
    start(&e, "nope + 1");
    ASSERT_EQ(expr_alone(&e, &only, &name, &len), VALUE_OK);
    ASSERT_EQ(only, EXPR_MORE);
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
