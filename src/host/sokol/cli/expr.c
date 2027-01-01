/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "host/sokol/cli/expr.h"
#include <string.h>

typedef enum
{
    EXPR_T_END,
    EXPR_T_BAD, /* pool->why says why */
    EXPR_T_NUM,
    EXPR_T_TEXT,
    EXPR_T_NAME,
    EXPR_T_WORD, /* a name of the machine, with its . */
    EXPR_T_TRUE,
    EXPR_T_FALSE,
    EXPR_T_NONE,
    EXPR_T_OR,
    EXPR_T_AND,
    EXPR_T_NOT,
    EXPR_T_IN,
    EXPR_T_DIV,
    EXPR_T_INV,
    EXPR_T_OPEN,
    EXPR_T_CLOSE,
    EXPR_T_OPEN_LIST,
    EXPR_T_CLOSE_LIST,
    EXPR_T_COMMA,
    EXPR_T_COLON,
    EXPR_T_DOT,
    EXPR_T_SET,
    EXPR_T_OP,                             /* and then each value_op_t */
    EXPR_T_SET_OP = EXPR_T_OP + VALUE_NE + 1, /* the same with an = after it */
} expr_tok_t;

#define EXPR_OP(op) (EXPR_T_OP + (op))
#define EXPR_SET_OP(op) (EXPR_T_SET_OP + (op))

/* The longer ones come first. */
static const struct
{
    const char *text;
    int tok;
} expr_marks[] = {
    {"//=", EXPR_SET_OP(VALUE_FLOORDIV)},
    {"<<=", EXPR_SET_OP(VALUE_SHL)},
    {">>=", EXPR_SET_OP(VALUE_SHR)},
    {"+=", EXPR_SET_OP(VALUE_ADD)},
    {"-=", EXPR_SET_OP(VALUE_SUB)},
    {"*=", EXPR_SET_OP(VALUE_MUL)},
    {"%=", EXPR_SET_OP(VALUE_MOD)},
    {"&=", EXPR_SET_OP(VALUE_AND)},
    {"|=", EXPR_SET_OP(VALUE_OR)},
    {"^=", EXPR_SET_OP(VALUE_XOR)},
    {"**", EXPR_OP(VALUE_POW)},
    {"//", EXPR_OP(VALUE_FLOORDIV)},
    {"<<", EXPR_OP(VALUE_SHL)},
    {">>", EXPR_OP(VALUE_SHR)},
    {"<=", EXPR_OP(VALUE_LE)},
    {">=", EXPR_OP(VALUE_GE)},
    {"==", EXPR_OP(VALUE_EQ)},
    {"!=", EXPR_OP(VALUE_NE)},
    {"<", EXPR_OP(VALUE_LT)},
    {">", EXPR_OP(VALUE_GT)},
    {"|", EXPR_OP(VALUE_OR)},
    {"^", EXPR_OP(VALUE_XOR)},
    {"&", EXPR_OP(VALUE_AND)},
    {"+", EXPR_OP(VALUE_ADD)},
    {"-", EXPR_OP(VALUE_SUB)},
    {"*", EXPR_OP(VALUE_MUL)},
    {"%", EXPR_OP(VALUE_MOD)},
    {"/", EXPR_T_DIV},
    {"~", EXPR_T_INV},
    {"(", EXPR_T_OPEN},
    {")", EXPR_T_CLOSE},
    {"[", EXPR_T_OPEN_LIST},
    {"]", EXPR_T_CLOSE_LIST},
    {",", EXPR_T_COMMA},
    {":", EXPR_T_COLON},
    {".", EXPR_T_DOT},
    {"=", EXPR_T_SET},
};

static const struct
{
    const char *text;
    expr_tok_t tok;
} expr_words[] = {
    {"or", EXPR_T_OR}, {"and", EXPR_T_AND}, {"not", EXPR_T_NOT}, {"in", EXPR_T_IN},
    {"True", EXPR_T_TRUE}, {"False", EXPR_T_FALSE}, {"None", EXPR_T_NONE},
};

/* ---------------- tokens ---------------- */

static bool expr_same(const char *word, const char *text, size_t len)
{
    return strlen(word) == len && !memcmp(word, text, len);
}

static bool expr_space(char c) { return c == ' ' || c == '\t'; }

static const char *expr_past_spaces(const char *s, const char *end)
{
    while (s < end && expr_space(*s))
        s++;
    return s;
}

static int expr_digit(char c, int base)
{
    int d = 99;
    if (c >= '0' && c <= '9')
        d = c - '0';
    else if (c >= 'a' && c <= 'z')
        d = c - 'a' + 10;
    else if (c >= 'A' && c <= 'Z')
        d = c - 'A' + 10;
    return d < base ? d : -1;
}

static bool expr_name_start(char c) { return expr_digit(c, 36) >= 10 || c == '_'; }

static const char *expr_name_end(const char *s, const char *end)
{
    while (s < end && (expr_digit(*s, 36) >= 0 || *s == '_'))
        s++;
    return s;
}

/* Reads digits with a _ allowed between two of them, and after a prefix when
 * lead is set. Returns the end, or NULL if they are not valid in Python. */
static const char *expr_digits(const char *s, const char *end, int base,
                               bool lead, uint64_t *value, bool *big)
{
    bool need = true; /* a digit must come next */
    if (lead && s < end && *s == '_')
        s++;
    for (; s < end; s++)
    {
        int d = expr_digit(*s, base);
        if (d < 0 && (need || *s != '_'))
            break;
        need = d < 0;
        if (d < 0)
            continue;
        if (*value > (UINT64_MAX - (uint64_t)d) / (uint64_t)base)
            *big = true;
        *value = *value * (uint64_t)base + (uint64_t)d;
    }
    return need ? NULL : s;
}

/* Reads a number in Python's syntax, or hex with a leading $. Returns the end,
 * or NULL with why set if the number is invalid. A float such as 1.5 sets
 * is_float. */
static const char *expr_number(const char *s, const char *end, uint64_t *whole,
                               bool *big, bool *is_float, const char **why)
{
    *whole = 0, *big = false, *is_float = false;
    *why = "invalid decimal literal";
    int base = 0;
    if (*s == '$')
        base = 16, s++;
    else if (*s == '0' && end - s > 1)
    {
        if (s[1] == 'x' || s[1] == 'X')
            base = 16;
        else if (s[1] == 'o' || s[1] == 'O')
            base = 8;
        else if (s[1] == 'b' || s[1] == 'B')
            base = 2;
        if (base)
            s += 2;
    }
    if (base)
    {
        *why = base == 16 ? "invalid hexadecimal literal" : base == 8 ? "invalid octal literal" : "invalid binary literal";
        return expr_digits(s, end, base, true, whole, big);
    }

    const char *start = s;
    uint64_t part = 0;
    bool part_big = false;
    if (*s != '.' && !(s = expr_digits(s, end, 10, false, whole, big)))
        return NULL;
    if (s < end && *s == '.')
    {
        *is_float = true;
        if (++s < end && expr_digit(*s, 10) >= 0 &&
            !(s = expr_digits(s, end, 10, false, &part, &part_big)))
            return NULL;
    }
    if (s < end && (*s == 'e' || *s == 'E'))
    {
        const char *t = s + 1;
        if (t < end && (*t == '+' || *t == '-'))
            t++;
        if (t < end && expr_digit(*t, 10) >= 0)
        {
            *is_float = true;
            s = expr_digits(t, end, 10, false, &part, &part_big);
        }
        else if (t > s + 1)
            return NULL;
    }
    /* In Python, 010 is a syntax error, but 00, 010.5 and 01e1 are valid. */
    if (s && !*is_float && *start == '0' && (*whole || *big))
    {
        *why = "leading zeros in decimal integer literals are not permitted:";
        return NULL;
    }
    return s;
}

/* The escape of C after a backslash. Hex takes one or two digits and octal one to
 * three. NULL for no escape. */
static const char *expr_escape(const char *s, const char *end, uint32_t *code)
{
    static const char names[] = "\\'\"?abfnrtv", codes[] = "\\'\"?\a\b\f\n\r\t\v";
    if (s == end)
        return NULL;
    const char *name = *s ? strchr(names, *s) : NULL;
    if (name)
    {
        *code = (uint32_t)codes[name - names];
        return s + 1;
    }
    int base = 16, least = 1, most = 2;
    if (*s == 'u')
        least = most = 4;
    else if (*s == 'U')
        least = most = 8;
    else if (*s != 'x')
        base = 8, most = 3;
    if (base == 16)
        s++;
    int digits = 0;
    for (*code = 0; digits < most && s < end && expr_digit(*s, base) >= 0; digits++)
        *code = *code * (uint32_t)base + (uint32_t)expr_digit(*s++, base);
    return digits < least ? NULL : s;
}

/* A character in single quotes, such as 'h' or '\n', which is its number: an ASCII
 * character or an escape. Returns the end, or NULL if there is no such character. */
static const char *expr_character(const char *s, const char *end, uint32_t *code)
{
    if (end - s < 3 || *s != '\'' || s[1] == '\'' || (unsigned char)s[1] >= 0x80)
        return NULL;
    *code = (unsigned char)*++s;
    s++;
    if (*code == '\\')
        s = expr_escape(s, end, code);
    return s && s < end && *s == '\'' ? s + 1 : NULL;
}

/* What no token begins with. */
static value_status_t expr_invalid(expr_t *e, const char *s)
{
    const size_t n = value_character(s, e->end);
    const unsigned char first = (unsigned char)*s;
    if (!n)
        return value_fail(e->pool, VALUE_SYNTAX, "'utf-8' codec can't decode byte 0x%02x", first);
    if (first > ' ' && first < 0x7F)
        return value_fail(e->pool, VALUE_SYNTAX, "invalid syntax: '%c'", first);
    unsigned code = n == 1 ? first : first & (0x7F >> n);
    for (size_t i = 1; i < n; i++)
        code = code << 6 | ((unsigned char)s[i] & 0x3F);
    if (code <= 0xA0)
        return value_fail(e->pool, VALUE_SYNTAX, "invalid non-printable character U+%04X", code);
    return value_fail(e->pool, VALUE_SYNTAX, "invalid character '%.*s' (U+%04X)", (int)n, s, code);
}

/* A text in double quotes. NULL with why set for none. */
static const char *expr_text(expr_t *e, const char *s, value_t *out)
{
    const char *close = s + 1;
    while (close < e->end && *close != '"')
        close += *close == '\\' && close + 1 < e->end ? 2 : 1;
    if (close >= e->end)
    {
        value_fail(e->pool, VALUE_SYNTAX, "unterminated string literal");
        return NULL;
    }
    char *text = value_alloc(e->pool, (size_t)(close - s));
    size_t len = 0;
    for (s++; s < close;)
    {
        size_t size = value_character(s, close);
        if (*s == '\\')
        {
            uint32_t code;
            const char *after = expr_escape(s + 1, close, &code);
            size = after ? value_utf8(code, text + len) : 0;
            if (!size)
            {
                value_fail(e->pool, VALUE_SYNTAX, "invalid escape sequence '\\%.*s'", (int)value_character(s + 1, close), s + 1);
                return NULL;
            }
            s = after;
        }
        else if (size)
        {
            memcpy(text + len, s, size);
            s += size;
        }
        else
        {
            expr_invalid(e, s);
            return NULL;
        }
        len += size;
    }
    *out = value_text(text, len);
    return close + 1;
}

/* Why there is no character in the single quotes that begin before s. */
static void expr_no_character(expr_t *e, const char *s)
{
    const char *close = s;
    int count = 0;
    while (close < e->end && *close != '\'')
    {
        const size_t size = value_character(close, e->end);
        if (*close != '\\')
            close += size ? size : 1;
        else if (close + 1 < e->end)
        {
            uint32_t code;
            const char *after = expr_escape(close + 1, e->end, &code);
            if (!after)
            {
                value_fail(e->pool, VALUE_SYNTAX, "invalid escape sequence '\\%.*s'",
                           (int)value_character(close + 1, e->end), close + 1);
                return;
            }
            close = after;
        }
        else
            close++;
        count++;
    }
    if (close >= e->end)
        value_fail(e->pool, VALUE_SYNTAX, "unterminated string literal");
    else if (count == 1)
        expr_invalid(e, s);
    else
        value_fail(e->pool, VALUE_SYNTAX, "expected a character, but string of length %d found", count);
}

/* Whether the token is the end of a value. A . right after one leads to a part of it,
 * and one anywhere else begins a word, as .mouse. */
static bool expr_operand(int tok)
{
    return (tok >= EXPR_T_NUM && tok <= EXPR_T_NONE) || tok == EXPR_T_CLOSE || tok == EXPR_T_CLOSE_LIST;
}

static void expr_next(expr_t *e)
{
    const char *s = expr_past_spaces(e->s, e->end);
    const bool apart = s > e->s;
    e->before = e->tok;
    e->before_text = e->text;
    e->before_len = e->len;
    e->text = e->s = s;
    e->len = 0;
    e->tok = EXPR_T_BAD;
    if (s == e->end)
        e->tok = EXPR_T_END;
    else if (expr_digit(*s, 10) >= 0 || *s == '$' ||
             (*s == '.' && s + 1 < e->end && expr_digit(s[1], 10) >= 0))
    {
        uint64_t whole;
        const char *why;
        s = expr_number(s, e->end, &whole, &e->too_big, &e->is_float, &why);
        if (!s)
        {
            const char *stop = expr_name_end(e->text + 1, e->end);
            value_fail(e->pool, VALUE_SYNTAX, "%s '%.*s'", why, (int)(stop - e->text), e->text);
            return;
        }
        e->value = value_unsigned(whole);
        e->tok = EXPR_T_NUM;
    }
    else if (*s == '\'')
    {
        uint32_t code;
        s = expr_character(s, e->end, &code);
        if (!s)
        {
            expr_no_character(e, e->text + 1);
            return;
        }
        e->value = value_unsigned(code);
        e->too_big = e->is_float = false;
        e->tok = EXPR_T_NUM;
    }
    else if (*s == '"')
    {
        s = expr_text(e, s, &e->value);
        if (!s)
            return;
        e->tok = EXPR_T_TEXT;
    }
    else if (expr_name_start(*s))
    {
        s = expr_name_end(s, e->end);
        e->tok = EXPR_T_NAME;
        for (size_t i = 0; i < sizeof expr_words / sizeof *expr_words; i++)
            if (expr_same(expr_words[i].text, e->text, (size_t)(s - e->text)))
                e->tok = expr_words[i].tok;
    }
    else if (*s == '.' && s + 1 < e->end && expr_name_start(s[1]) && (apart || !expr_operand(e->before)))
    {
        s = expr_name_end(s + 1, e->end);
        e->tok = EXPR_T_WORD;
    }
    else
    {
        for (size_t i = 0; i < sizeof expr_marks / sizeof *expr_marks && e->tok == EXPR_T_BAD; i++)
        {
            const size_t n = strlen(expr_marks[i].text);
            if ((size_t)(e->end - s) >= n && !memcmp(s, expr_marks[i].text, n))
            {
                e->tok = expr_marks[i].tok;
                s += n;
            }
        }
        if (e->tok == EXPR_T_BAD)
        {
            expr_invalid(e, s);
            return;
        }
    }
    e->len = (size_t)(s - e->text);
    e->s = s;
    /* / always makes a float. */
    if ((e->tok == EXPR_T_NUM && e->is_float) || e->tok == EXPR_T_DIV)
        e->refused = VALUE_FLOAT;
}

static value_status_t expr_unclosed(expr_t *e, char open)
{
    return value_fail(e->pool, VALUE_SYNTAX, "'%c' was never closed", open);
}

static value_status_t expr_unexpected(expr_t *e)
{
    if (e->tok == EXPR_T_BAD)
        return VALUE_SYNTAX;
    if (e->before == EXPR_T_END && (e->tok == EXPR_T_CLOSE || e->tok == EXPR_T_CLOSE_LIST))
        return value_fail(e->pool, VALUE_SYNTAX, "unmatched '%c'", *e->text);
    if (e->tok != EXPR_T_END)
        return value_fail(e->pool, VALUE_SYNTAX, "invalid syntax: '%.*s'", (int)e->len, e->text);
    switch (e->before)
    {
    case EXPR_T_END:
        return value_fail(e->pool, VALUE_SYNTAX, "missing required argument");
    case EXPR_T_OPEN:
    case EXPR_T_COMMA:
        return expr_unclosed(e, '(');
    case EXPR_T_OPEN_LIST:
    case EXPR_T_COLON:
        return expr_unclosed(e, '[');
    default:
        return value_fail(e->pool, VALUE_SYNTAX, "expected %s after '%.*s'",
                          e->before == EXPR_T_DOT ? "an attribute" : "a value", (int)e->before_len, e->before_text);
    }
}

/* What follows all that the line can have. */
static value_status_t expr_extra(expr_t *e)
{
    e->before = EXPR_T_END;
    return expr_unexpected(e);
}

/* Whether the next token is the bracket that closes, which is not taken. A comma can
 * be before it. */
static value_status_t expr_closed(expr_t *e, expr_tok_t close)
{
    const char *after = expr_past_spaces(e->s, e->end);
    if (e->tok == EXPR_T_COMMA && close == EXPR_T_CLOSE && after < e->end && *after == ')')
        expr_next(e);
    if (e->tok == (int)close)
        return VALUE_OK;
    const char open = close == EXPR_T_CLOSE ? '(' : '[';
    if (e->tok == EXPR_T_END)
        return expr_unclosed(e, open);
    if (e->tok == EXPR_T_CLOSE || e->tok == EXPR_T_CLOSE_LIST)
        return value_fail(e->pool, VALUE_SYNTAX, "closing parenthesis '%c' does not match opening parenthesis '%c'",
                          *e->text, open);
    return expr_unexpected(e);
}

/* ---------------- atoms ---------------- */

static value_status_t expr_or(expr_t *e, value_t *v);
static value_status_t expr_unary(expr_t *e, value_t *v);

/* What was read is more than one name, text or place. */
static void expr_compound(expr_t *e)
{
    e->only = EXPR_MORE;
    e->target_kind = EXPR_NO_TARGET;
}

/* uint8 to uint64 and int8 to int64, every 8 bits. */
static bool expr_type(const char *s, size_t len, expr_place_t *place)
{
    const char *end = s + len;
    place->is_signed = len && *s == 'i';
    if (len && *s == 'u')
        s++;
    if (end - s < 4 || end - s > 5 || memcmp(s, "int", 3) || s[3] == '0')
        return false;
    int bits = 0;
    for (s += 3; s < end; s++)
    {
        if (*s < '0' || *s > '9')
            return false;
        bits = bits * 10 + (*s - '0');
    }
    place->size = bits / 8;
    return bits % 8 == 0 && bits <= 64;
}

/* What a fixed expression is refused for: the name of what it would read. */
static value_status_t expr_not_fixed(expr_t *e, const char *name, size_t len)
{
    return value_fail(e->pool, VALUE_REFUSED, "an address cannot depend on memory or registers: '%.*s'", (int)len, name);
}

/* (address) or (address, count), after the type. */
static value_status_t expr_memory(expr_t *e, expr_place_t place, value_t *v)
{
    const bool target = e->target;
    const char *type = e->text;
    const size_t type_len = e->len;
    const expr_origin_t outer = e->origin;
    e->target = false;
    e->origin = (expr_origin_t){0};
    value_t addr, count = value_none();
    expr_next(e); /* the ( */
    expr_next(e);
    value_status_t st = expr_or(e, &addr);
    place.origin = e->origin;
    const char *after = expr_past_spaces(e->s, e->end);
    if (st == VALUE_OK && e->tok == EXPR_T_COMMA && !(after < e->end && *after == ')'))
    {
        place.is_list = true;
        expr_next(e);
        st = expr_or(e, &count);
    }
    if (st == VALUE_OK)
        st = expr_closed(e, EXPR_T_CLOSE);
    e->origin = outer;
    if (st == VALUE_OK && !e->skip)
        st = value_as_number(e->pool, "address", &addr, &place.addr);
    if (st == VALUE_OK && !e->skip && place.is_list)
        st = value_in_range(e->pool, "count", &count, 0, 0x10000, &place.count);
    if (st == VALUE_OK && !e->skip && e->fixed)
        st = expr_not_fixed(e, type, type_len);
    if (st == VALUE_OK && !e->skip && !target)
        st = e->host->read(e->pool, &place, v);
    e->only = EXPR_MORE;
    e->target_kind = EXPR_MEMORY;
    e->place = place;
    return st;
}

static bool expr_in_ram(const expr_origin_t *of) { return of->name && !of->xram; }

static value_status_t expr_not_in_xram(expr_t *e, const expr_origin_t *of)
{
    return value_fail(e->pool, VALUE_REFUSED, "'%.*s' is not in XRAM", (int)of->len, of->name);
}

/* xram(address): the number is an address of XRAM, and so is what it is added to. */
static value_status_t expr_xram(expr_t *e, value_t *v)
{
    const expr_origin_t outer = e->origin;
    int64_t unused;
    e->origin = (expr_origin_t){0};
    expr_next(e); /* the ( */
    expr_next(e);
    value_status_t st = expr_or(e, v);
    if (st == VALUE_OK)
        st = expr_closed(e, EXPR_T_CLOSE);
    const expr_origin_t inner = e->origin;
    e->origin = outer;
    expr_compound(e);
    if (st != VALUE_OK || e->skip)
        return st;
    st = value_as_number(e->pool, "address", v, &unused);
    if (st != VALUE_OK)
        return st;
    if (expr_in_ram(&inner))
        return expr_not_in_xram(e, &inner);
    if (expr_in_ram(&outer))
        return expr_not_in_xram(e, &outer);
    if (!outer.name)
        e->origin = inner.name ? inner : (expr_origin_t){.xram = true};
    return VALUE_OK;
}

/* The first address of an expression is where its value is. One of RAM is not added
 * to the number of xram(). */
static value_status_t expr_program(expr_t *e, expr_form_t form, const char *name, size_t len, value_t *v)
{
    if (e->skip)
        return VALUE_OK;
    expr_origin_t of = {0};
    const value_status_t st = e->host->lookup(e->pool, form, name, len, v, &of);
    if (st != VALUE_OK)
        return st;
    if (e->origin.xram && !e->origin.name && expr_in_ram(&of))
        return expr_not_in_xram(e, &of);
    if (!e->origin.name && (of.name || !e->origin.xram))
        e->origin = of;
    return VALUE_OK;
}

/* The end of the name that is the token, with what a . right after it leads to in the
 * program. last is its last part. */
static const char *expr_path_end(const expr_t *e, const char **last)
{
    const char *s = e->text + e->len;
    *last = e->text;
    while (e->end - s > 1 && *s == '.' && expr_name_start(s[1]))
    {
        *last = s + 1;
        s = expr_name_end(*last, e->end);
    }
    return s;
}

/* sizeof() and countof() take a name. */
static value_status_t expr_lookup(expr_t *e, expr_form_t form, value_t *v)
{
    expr_next(e); /* the ( */
    expr_next(e);
    if (e->tok != EXPR_T_NAME)
        return expr_unexpected(e);
    const char *name = e->text, *last;
    e->s = expr_path_end(e, &last);
    const size_t len = (size_t)(e->s - name);
    expr_next(e);
    const value_status_t st = expr_closed(e, EXPR_T_CLOSE);
    expr_compound(e);
    return st == VALUE_OK ? expr_program(e, form, name, len, v) : st;
}

static value_status_t expr_crc(expr_t *e, value_t *v)
{
    uint32_t crc;
    expr_next(e); /* the ( */
    expr_next(e);
    const char *name = e->text + 1;
    const size_t len = e->len - 1;
    value_status_t st;
    if (e->tok == EXPR_T_WORD && e->host->crc(name, len, NULL))
    {
        expr_next(e);
        st = expr_closed(e, EXPR_T_CLOSE);
        expr_compound(e);
        if (st != VALUE_OK || e->skip)
            return st;
        if (e->fixed)
            return expr_not_fixed(e, name, len);
        e->host->crc(name, len, &crc);
        *v = value_unsigned(crc);
        return VALUE_OK;
    }
    st = expr_or(e, v);
    if (st == VALUE_OK)
        st = expr_closed(e, EXPR_T_CLOSE);
    if (st == VALUE_OK && !e->skip)
    {
        st = value_crc(e->pool, v, &crc);
        *v = value_unsigned(crc);
    }
    expr_compound(e);
    return st;
}

/* A name of the machine. */
static value_status_t expr_machine(expr_t *e, value_t *v)
{
    const char *name = e->text + 1;
    const size_t len = e->len - 1;
    if (!e->host->word(e->pool, name, len, e->skip || e->target ? NULL : v))
        return expr_unexpected(e);
    if (e->fixed && !e->skip)
        return expr_not_fixed(e, name, len);
    e->target_kind = EXPR_PART;
    e->part = (expr_part_t){.name = name, .len = len};
    e->only = EXPR_ONLY_WORD;
    e->name = name;
    e->name_len = len;
    return VALUE_OK;
}

/* A name of the program, with what a . leads to in it, or a function and its
 * parentheses. The last token of it is not taken yet. */
static value_status_t expr_name(expr_t *e, value_t *v)
{
    const char *text = e->text, *last, *s = expr_path_end(e, &last);
    const char *after = expr_past_spaces(s, e->end);
    if (after < e->end && *after == '(')
    {
        expr_place_t place = {0};
        if (expr_type(last, (size_t)(s - last), &place))
        {
            /* A type has nothing in front. */
            if (last > text)
                return value_fail(e->pool, VALUE_SYNTAX, "invalid syntax: '%.*s'", (int)(s - text), text);
            e->s = s;
            return expr_memory(e, place, v);
        }
        if (expr_same("sizeof", text, (size_t)(s - text)))
            return expr_lookup(e, EXPR_SIZEOF, v);
        if (expr_same("countof", text, (size_t)(s - text)))
            return expr_lookup(e, EXPR_COUNTOF, v);
        if (expr_same("crc", text, (size_t)(s - text)))
            return expr_crc(e, v);
        if (expr_same("xram", text, (size_t)(s - text)))
            return expr_xram(e, v);
    }
    expr_compound(e);
    const value_status_t st = expr_program(e, EXPR_NAME, text, (size_t)(s - text), v);
    if (st != VALUE_OK)
        return st;
    e->s = s;
    e->only = EXPR_ONLY_NAME;
    e->name = text;
    e->name_len = (size_t)(s - text);
    return VALUE_OK;
}

static value_status_t expr_list(expr_t *e, value_t *v)
{
    size_t count = 0, room = 0;
    value_t *list = NULL;
    expr_next(e);
    while (e->tok != EXPR_T_CLOSE_LIST && e->tok != EXPR_T_END)
    {
        value_t item;
        const value_status_t st = expr_or(e, &item);
        if (st != VALUE_OK)
            return st;
        if (count == room && !e->skip)
        {
            room = room ? room * 2 : 8;
            value_t *more = value_alloc(e->pool, room * sizeof *more);
            if (count)
                memcpy(more, list, count * sizeof *more);
            list = more;
        }
        if (!e->skip)
            list[count++] = item;
        if (e->tok != EXPR_T_COMMA)
            break;
        expr_next(e);
    }
    *v = value_list(list, count);
    expr_compound(e);
    return expr_closed(e, EXPR_T_CLOSE_LIST);
}

static value_status_t expr_atom(expr_t *e, value_t *v)
{
    value_status_t st = VALUE_OK;
    *v = value_none();
    switch (e->tok)
    {
    case EXPR_T_NUM:
        if (e->too_big && !e->skip)
            return value_fail(e->pool, VALUE_OVERFLOW, "int too big to convert");
        *v = e->value;
        expr_compound(e);
        break;
    case EXPR_T_TEXT:
        *v = e->value;
        expr_compound(e);
        e->only = EXPR_ONLY_TEXT;
        break;
    case EXPR_T_TRUE:
    case EXPR_T_FALSE:
        *v = value_bool(e->tok == EXPR_T_TRUE);
        expr_compound(e);
        break;
    case EXPR_T_NONE:
        expr_compound(e);
        break;
    case EXPR_T_NAME:
        st = expr_name(e, v);
        break;
    case EXPR_T_WORD:
        st = expr_machine(e, v);
        break;
    case EXPR_T_OPEN_LIST:
        st = expr_list(e, v);
        break;
    case EXPR_T_OPEN:
        expr_next(e);
        st = expr_or(e, v);
        if (st == VALUE_OK && e->tok == EXPR_T_COMMA)
            st = expr_unexpected(e);
        if (st == VALUE_OK)
            st = expr_closed(e, EXPR_T_CLOSE);
        break;
    default:
        return expr_unexpected(e);
    }
    if (st == VALUE_OK)
        expr_next(e);
    return st;
}

/* ---------------- operators ---------------- */

static void expr_key(expr_part_t *part, const value_t *key)
{
    if (part->count == EXPR_KEYS)
        part->count = -1;
    else if (part->count >= 0)
        part->keys[part->count++] = *key;
}

/* The [ ] after a value, or with keys only what it adds to the part. A slice is no
 * part of the machine. */
static value_status_t expr_index(expr_t *e, bool keys, value_t *v, expr_part_t *part)
{
    value_t parts[3] = {value_none(), value_none(), value_none()};
    value_status_t st = VALUE_OK;
    int n = 0;
    expr_next(e);
    for (;; expr_next(e))
    {
        if (e->tok != EXPR_T_COLON && !(n && e->tok == EXPR_T_CLOSE_LIST))
            st = expr_or(e, &parts[n]);
        if (st != VALUE_OK || e->tok != EXPR_T_COLON || n == 2)
            break;
        n++;
    }
    if (st == VALUE_OK)
        st = expr_closed(e, EXPR_T_CLOSE_LIST);
    if (n)
        part->count = -1;
    else
        expr_key(part, &parts[0]);
    if (st != VALUE_OK || e->skip || keys)
        return st;
    return n ? value_slice(e->pool, v, parts) : value_index(e->pool, v, &parts[0]);
}

/* .pad[0].a and "text"[1:3]. */
static value_status_t expr_postfix(expr_t *e, value_t *v)
{
    value_status_t st = expr_atom(e, v);
    if (st != VALUE_OK || (e->tok != EXPR_T_OPEN_LIST && e->tok != EXPR_T_DOT))
        return st;
    const bool target = e->target;
    expr_part_t part = e->part;
    if (e->target_kind != EXPR_PART)
        part.count = -1;
    while (st == VALUE_OK && (e->tok == EXPR_T_OPEN_LIST || e->tok == EXPR_T_DOT))
    {
        if (e->tok == EXPR_T_OPEN_LIST)
        {
            e->target = false;
            st = expr_index(e, target, v, &part);
            e->target = target;
        }
        else
        {
            expr_next(e);
            if (e->tok != EXPR_T_NAME)
                return expr_unexpected(e);
            const value_t key = value_text(e->text, e->len);
            expr_key(&part, &key);
            if (!e->skip && !target)
            {
                if (v->kind != VALUE_HASH)
                    st = value_fail(e->pool, VALUE_TYPE, "'%s' object has no attribute '%.*s'",
                                    value_type(v), (int)e->len, e->text);
                else
                    st = value_index(e->pool, v, &key);
            }
        }
        if (st == VALUE_OK)
            expr_next(e);
    }
    expr_compound(e);
    if (part.count >= 0)
        e->target_kind = EXPR_PART;
    e->part = part;
    return st;
}

/* ** takes a unary minus on its right, as in 2 ** -1, and works right to
 * left. */
static value_status_t expr_power(expr_t *e, value_t *v)
{
    value_status_t st = expr_postfix(e, v);
    if (st != VALUE_OK || e->tok != EXPR_OP(VALUE_POW))
        return st;
    expr_next(e);
    value_t r;
    st = expr_unary(e, &r);
    expr_compound(e);
    if (st != VALUE_OK || e->skip)
        return st;
    return value_binary(e->pool, VALUE_POW, v, &r);
}

static value_status_t expr_unary(expr_t *e, value_t *v)
{
    const int op = e->tok;
    if (op != EXPR_OP(VALUE_SUB) && op != EXPR_OP(VALUE_ADD) && op != EXPR_T_INV)
        return expr_power(e, v);
    expr_next(e);
    const value_status_t st = expr_unary(e, v);
    expr_compound(e);
    if (st != VALUE_OK || e->skip)
        return st;
    return op == EXPR_T_INV ? value_invert(e->pool, v)
           : op == EXPR_OP(VALUE_SUB) ? value_negate(e->pool, v) : value_plus(e->pool, v);
}

static int expr_prec(int tok)
{
    switch (tok)
    {
    case EXPR_OP(VALUE_OR):
        return 1;
    case EXPR_OP(VALUE_XOR):
        return 2;
    case EXPR_OP(VALUE_AND):
        return 3;
    case EXPR_OP(VALUE_SHL):
    case EXPR_OP(VALUE_SHR):
        return 4;
    case EXPR_OP(VALUE_ADD):
    case EXPR_OP(VALUE_SUB):
        return 5;
    case EXPR_OP(VALUE_MUL):
    case EXPR_T_DIV:
    case EXPR_OP(VALUE_FLOORDIV):
    case EXPR_OP(VALUE_MOD):
        return 6;
    default:
        return 0;
    }
}

/* Parses the binary operators | ^ & << >> + - * / // %, and stops at an
 * operator whose precedence is below min. */
static value_status_t expr_arith(expr_t *e, value_t *v, int min)
{
    value_status_t st = expr_unary(e, v);
    int prec;
    while (st == VALUE_OK && (prec = expr_prec(e->tok)) >= min)
    {
        const int op = e->tok - EXPR_T_OP;
        expr_next(e);
        value_t r;
        st = expr_arith(e, &r, prec + 1);
        expr_compound(e);
        if (st == VALUE_OK && !e->skip)
            st = value_binary(e->pool, (value_op_t)op, v, &r);
    }
    return st;
}

/* Takes a comparison, with in and not in, or nothing. */
static bool expr_comparison(expr_t *e, int *op, bool *in, bool *not_in)
{
    *op = e->tok - EXPR_T_OP;
    *not_in = false;
    if (e->tok == EXPR_T_NOT)
    {
        const char *s = expr_past_spaces(e->s, e->end);
        *not_in = expr_same("in", s, (size_t)(expr_name_end(s, e->end) - s));
        if (*not_in)
            expr_next(e);
    }
    *in = e->tok == EXPR_T_IN;
    if (!*in && (e->tok < EXPR_OP(VALUE_LT) || e->tok > EXPR_OP(VALUE_NE)))
        return false;
    expr_next(e);
    return true;
}

/* a < b < c is a < b and b < c, with b worked out once and c skipped when
 * a < b is false. */
static value_status_t expr_compare(expr_t *e, value_t *v)
{
    if (!e->skip)
        e->compared = NULL;
    value_status_t st = expr_arith(e, v, 1);
    const bool skip = e->skip;
    value_t x = *v;
    int op;
    bool in, not_in;
    while (st == VALUE_OK && expr_comparison(e, &op, &in, &not_in))
    {
        value_t y;
        st = expr_arith(e, &y, 1);
        expr_compound(e);
        if (st != VALUE_OK || e->skip)
            continue;
        *v = x;
        if (in)
        {
            bool is_in;
            const char *end;
            st = value_in(e->pool, &x, &y, &is_in, &end);
            *v = value_bool(is_in != not_in);
            if (end && !not_in)
                e->host->found(end);
        }
        else
            st = value_binary(e->pool, (value_op_t)op, v, &y);
        e->compared = in ? (not_in ? "not in" : "in") : value_op_text((value_op_t)op);
        e->x = x;
        e->y = y;
        e->skip = !v->bits;
        x = y;
    }
    e->skip = skip;
    return st;
}

static value_status_t expr_not(expr_t *e, value_t *v)
{
    if (e->tok != EXPR_T_NOT)
        return expr_compare(e, v);
    expr_next(e);
    const value_status_t st = expr_not(e, v);
    expr_compound(e);
    if (st == VALUE_OK && !e->skip)
        *v = value_bool(!value_true(v));
    return st;
}

/* a and b is a when a is not true, and then b is skipped. Otherwise it is b. */
static value_status_t expr_and(expr_t *e, value_t *v)
{
    value_status_t st = expr_not(e, v);
    while (st == VALUE_OK && e->tok == EXPR_T_AND)
    {
        const bool skip = e->skip;
        e->skip = skip || !value_true(v);
        expr_next(e);
        value_t r;
        st = expr_not(e, &r);
        expr_compound(e);
        if (!e->skip)
            *v = r;
        e->skip = skip;
    }
    return st;
}

/* a or b is a when a is true, and then b is skipped. Otherwise it is b. */
static value_status_t expr_or(expr_t *e, value_t *v)
{
    value_status_t st = expr_and(e, v);
    while (st == VALUE_OK && e->tok == EXPR_T_OR)
    {
        const bool skip = e->skip;
        e->skip = skip || value_true(v);
        expr_next(e);
        value_t r;
        st = expr_and(e, &r);
        expr_compound(e);
        if (!e->skip)
            *v = r;
        e->skip = skip;
    }
    return st;
}

/* ---------------- a line ---------------- */

void expr_start(expr_t *e, const expr_host_t *host, value_pool_t *pool, const char *text, size_t len)
{
    memset(e, 0, sizeof *e);
    e->host = host;
    e->pool = pool;
    e->s = text;
    e->end = text + len;
}

void expr_fix(expr_t *e) { e->fixed = true; }

/* The syntax of an expression alone, so that a mistake in it is reported before
 * anything is worked out, and then a float. */
static value_status_t expr_check(expr_t *e)
{
    value_t unused;
    e->skip = true;
    e->refused = VALUE_OK;
    e->tok = EXPR_T_END;
    expr_next(e);
    return expr_or(e, &unused);
}

static value_status_t expr_checked(expr_t *e)
{
    e->skip = false;
    return e->refused ? value_fail(e->pool, e->refused, "expected an integer, not 'float'") : VALUE_OK;
}

static value_status_t expr_work_out(expr_t *e, value_t *out)
{
    e->origin = (expr_origin_t){0};
    e->tok = EXPR_T_END;
    expr_next(e);
    return expr_or(e, out);
}

value_status_t expr_read(expr_t *e, const char *until, value_t *out)
{
    const char *start = e->s;
    value_status_t st = expr_check(e);
    if (st == VALUE_OK && until && e->tok != EXPR_T_END &&
        !(*until && expr_same(until, e->text, e->len)))
        st = expr_extra(e);
    if (st == VALUE_OK)
        st = expr_checked(e);
    e->s = start;
    if (st == VALUE_OK)
        st = expr_work_out(e, out);
    e->s = e->text;
    return st;
}

value_status_t expr_place(expr_t *e, expr_place_t *out)
{
    const char *start = e->s;
    value_t unused = value_none();
    value_status_t st = VALUE_OK;
    for (int pass = 0; pass < 2 && st == VALUE_OK; pass++)
    {
        e->s = start;
        e->skip = pass == 0;
        e->refused = VALUE_OK;
        e->target = true;
        e->tok = EXPR_T_END;
        expr_next(e);
        e->target_kind = EXPR_NO_TARGET;
        st = e->tok == EXPR_T_NAME ? expr_name(e, &unused)
             : e->tok == EXPR_T_WORD ? expr_machine(e, &unused) : expr_unexpected(e);
        e->target = false;
        if (st == VALUE_OK && e->target_kind != EXPR_MEMORY)
            st = value_fail(e->pool, VALUE_SYNTAX, "expected memory, not '%.*s'",
                            (int)(e->s - e->text), e->text);
        if (st == VALUE_OK && !pass)
            st = expr_checked(e);
    }
    *out = e->place;
    return st;
}

value_status_t expr_statement(expr_t *e, bool *assigned, value_t *out)
{
    const char *start = expr_past_spaces(e->s, e->end);
    value_status_t st = expr_check(e);
    const int set = e->tok;
    const char *after = e->s;
    *assigned = st == VALUE_OK && (set == EXPR_T_SET || set >= EXPR_T_SET_OP);
    if (*assigned)
    {
        if (e->target_kind == EXPR_NO_TARGET)
        {
            const char *end = e->text;
            while (end > start && expr_space(end[-1]))
                end--;
            return value_fail(e->pool, VALUE_SYNTAX, "cannot assign to '%.*s'", (int)(end - start), start);
        }
        value_t unused;
        expr_next(e);
        st = expr_or(e, &unused);
    }
    if (st == VALUE_OK && e->tok != EXPR_T_END)
        st = expr_extra(e);
    if (st == VALUE_OK)
        st = expr_checked(e);
    if (st != VALUE_OK)
        return st;

    e->s = start;
    if (!*assigned)
        return expr_work_out(e, out);
    value_t was, value;
    if (set != EXPR_T_SET)
    {
        st = expr_work_out(e, &was);
        if (st != VALUE_OK)
            return st;
        e->s = start;
    }
    e->target = true;
    st = expr_work_out(e, &value);
    e->target = false;
    const expr_target_t kind = e->target_kind;
    const expr_place_t place = e->place;
    const expr_part_t part = e->part;
    e->s = after;
    if (st == VALUE_OK)
        st = expr_work_out(e, &value);
    if (st == VALUE_OK && set != EXPR_T_SET)
    {
        st = value_binary(e->pool, (value_op_t)(set - EXPR_T_SET_OP), &was, &value);
        value = was;
    }
    if (st != VALUE_OK)
        return st;
    return kind == EXPR_MEMORY ? e->host->write(e->pool, &place, &value) : e->host->set(e->pool, &part, &value);
}

bool expr_more(expr_t *e)
{
    e->s = expr_past_spaces(e->s, e->end);
    return e->s < e->end;
}

static size_t expr_word(const char *s, const char *end)
{
    const char *start = s;
    while (s < end && !expr_space(*s))
        s++;
    return (size_t)(s - start);
}

bool expr_keyword(expr_t *e, const char *word)
{
    if (!expr_more(e) || !expr_same(word, e->s, expr_word(e->s, e->end)))
        return false;
    e->s += strlen(word);
    return true;
}

value_status_t expr_item(expr_t *e, const char **word, size_t *len, value_t *text)
{
    *text = value_none();
    *len = 0;
    expr_more(e);
    if (e->s < e->end && *e->s == '"')
    {
        const char *after = expr_text(e, e->s, text);
        if (!after)
            return VALUE_SYNTAX;
        e->s = after;
        return VALUE_OK;
    }
    *word = e->s;
    *len = expr_word(e->s, e->end);
    e->s += *len;
    return VALUE_OK;
}

value_status_t expr_wrong(expr_t *e)
{
    e->tok = EXPR_T_END;
    expr_next(e);
    return expr_extra(e);
}

value_status_t expr_end(expr_t *e) { return expr_more(e) ? expr_wrong(e) : VALUE_OK; }

expr_only_t expr_alone(expr_t *e, const char **name, size_t *len)
{
    const char *start = e->s;
    const value_status_t st = expr_check(e);
    e->s = start;
    *name = e->name;
    *len = e->name_len;
    return st == VALUE_OK && e->tok == EXPR_T_END ? e->only : EXPR_MORE;
}

size_t expr_length(const char *text, size_t len)
{
    const char *end = text + len;
    for (const char *s = text; s < end;)
    {
        uint32_t code;
        const char *after = expr_character(s, end, &code);
        if (*s == '#' && (s == text || expr_space(s[-1])))
            return (size_t)(s - text);
        if (after)
            s = after;
        else if (*s++ == '"')
        {
            while (s < end && *s != '"')
                s += *s == '\\' && s + 1 < end ? 2 : 1;
            s += s < end;
        }
    }
    return len;
}
