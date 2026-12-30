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
    EXPR_T_BAD,
    EXPR_T_NUM,
    EXPR_T_NAME,
    EXPR_T_READ,
    EXPR_T_OR,
    EXPR_T_AND,
    EXPR_T_NOT,
    EXPR_T_LT,
    EXPR_T_LE,
    EXPR_T_GT,
    EXPR_T_GE,
    EXPR_T_EQ,
    EXPR_T_NE,
    EXPR_T_BOR,
    EXPR_T_XOR,
    EXPR_T_BAND,
    EXPR_T_SHL,
    EXPR_T_SHR,
    EXPR_T_ADD,
    EXPR_T_SUB,
    EXPR_T_MUL,
    EXPR_T_DIV,
    EXPR_T_FLOORDIV,
    EXPR_T_MOD,
    EXPR_T_POW,
    EXPR_T_INV,
    EXPR_T_OPEN,
    EXPR_T_CLOSE,
} expr_tok_t;

/* The two-character operators are listed first so that ** matches before *. */
static const struct
{
    const char *text;
    expr_tok_t tok;
} expr_ops[] = {
    {"**", EXPR_T_POW},
    {"//", EXPR_T_FLOORDIV},
    {"<<", EXPR_T_SHL},
    {">>", EXPR_T_SHR},
    {"<=", EXPR_T_LE},
    {">=", EXPR_T_GE},
    {"==", EXPR_T_EQ},
    {"!=", EXPR_T_NE},
    {"<", EXPR_T_LT},
    {">", EXPR_T_GT},
    {"|", EXPR_T_BOR},
    {"^", EXPR_T_XOR},
    {"&", EXPR_T_BAND},
    {"+", EXPR_T_ADD},
    {"-", EXPR_T_SUB},
    {"*", EXPR_T_MUL},
    {"/", EXPR_T_DIV},
    {"%", EXPR_T_MOD},
    {"~", EXPR_T_INV},
    {"(", EXPR_T_OPEN},
    {")", EXPR_T_CLOSE},
};

typedef struct
{
    const char *s, *end;
    expr_tok_t tok;
    const char *text; /* the token, for numbers and names */
    size_t len;
    expr_form_t form; /* for a name, with text between its parentheses */
    uint64_t whole;
    bool big; /* the whole number is past UINT64_MAX */
    bool is_float;
    bool no_character; /* a single quote that begins no character */
    bool skip; /* read the expression without working anything out */
    bool place; /* a number in memory is wanted for its place */
    expr_type_t type; /* for a number in memory, with its space in text */
    expr_status_t refused; /* set by the first float or / in the text */
    const expr_host_t *host;
    expr_compared_t compared;
} expr_t;

static const char *const expr_types[] = {"uint8", "int8", "uint16", "int16", "uint32", "int32"};

int expr_type_size(expr_type_t type) { return 1 << (type / 2); }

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

static bool expr_name_char(char c)
{
    return expr_digit(c, 36) >= 0 || c == '_' || c == '.';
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
 * or NULL if the number is invalid. A float such as 1.5 sets is_float, and
 * expr_eval reports it as an error. */
static const char *expr_number(const char *s, const char *end, uint64_t *whole,
                               bool *big, bool *is_float)
{
    *whole = 0, *big = false, *is_float = false;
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
        return expr_digits(s, end, base, true, whole, big);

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
        return NULL;
    return s;
}

const char *expr_character(const char *s, const char *end, int64_t *value)
{
    static const char names[] = "\\'\"abfnrtv", codes[] = "\\'\"\a\b\f\n\r\t\v";
    if (end - s < 3 || *s != '\'' || s[1] == '\'' || (unsigned char)s[1] >= 0x80)
        return NULL;
    char c = *++s;
    *value = c;
    s++;
    if (c == '\\')
    {
        const char *name = strchr(names, *s);
        int base = *s == 'x' ? 16 : 8;
        int most = 3, digits = 0;
        if (base == 16)
            most = 2, s++;
        if (name && *name)
            *value = codes[name - names], s++;
        else
        {
            for (*value = 0; digits < most && s < end && expr_digit(*s, base) >= 0; digits++)
                *value = *value * base + expr_digit(*s++, base);
            if (!digits || (base == 16 && digits < 2))
                return NULL;
        }
    }
    return s < end && *s == '\'' ? s + 1 : NULL;
}

/* address(), define(), sizeof() and countof() take the text up to the ),
 * without the spaces around it, so a path's / and . are not operators.
 * With a name from e->text to *s, a ( after one of the four makes e->text
 * and e->len that text, and moves *s past the ). False for a missing ) or
 * no text. */
static bool expr_form(expr_t *e, const char **s)
{
    static const char *const forms[] = {"address", "define", "sizeof", "countof"};
    const char *t = *s;
    while (t < e->end && (*t == ' ' || *t == '\t'))
        t++;
    if (t == e->end || *t != '(')
        return true;
    size_t len = (size_t)(*s - e->text);
    for (size_t i = 0; i < sizeof forms / sizeof *forms; i++)
        if (strlen(forms[i]) == len && !memcmp(e->text, forms[i], len))
            e->form = (expr_form_t)(EXPR_ADDRESS + i);
    if (e->form == EXPR_NAME)
        return true;
    const char *close = memchr(t, ')', (size_t)(e->end - t));
    if (!close)
        return false;
    *s = close + 1;
    for (t++; t < close && (*t == ' ' || *t == '\t'); t++)
        ;
    while (close > t && (close[-1] == ' ' || close[-1] == '\t'))
        close--;
    e->text = t;
    e->len = (size_t)(close - t);
    return e->len > 0;
}

/* Whether the name from e->text to s is a type, or a space, a . and a type, and a
 * ( comes next. */
static bool expr_memory(expr_t *e, const char *s)
{
    const char *t = s, *word = e->text;
    while (t < e->end && (*t == ' ' || *t == '\t'))
        t++;
    if (t == e->end || *t != '(')
        return false;
    for (t = e->text; t < s; t++)
        if (*t == '.')
            word = t + 1;
    for (size_t i = 0; i < sizeof expr_types / sizeof *expr_types; i++)
        if (strlen(expr_types[i]) == (size_t)(s - word) && !memcmp(word, expr_types[i], (size_t)(s - word)))
        {
            e->type = (expr_type_t)i;
            e->len = word > e->text ? (size_t)(word - 1 - e->text) : 0;
            return true;
        }
    return false;
}

static void expr_next(expr_t *e)
{
    const char *s = e->s;
    while (s < e->end && (*s == ' ' || *s == '\t'))
        s++;
    e->text = s;
    e->tok = EXPR_T_BAD;
    e->form = EXPR_NAME;
    if (s == e->end)
        e->tok = EXPR_T_END;
    else if (expr_digit(*s, 10) >= 0 || *s == '$' ||
             (*s == '.' && s + 1 < e->end && expr_digit(s[1], 10) >= 0))
    {
        s = expr_number(s, e->end, &e->whole, &e->big, &e->is_float);
        if (!s)
            return;
        e->tok = EXPR_T_NUM;
    }
    else if (*s == '\'')
    {
        int64_t value;
        s = expr_character(s, e->end, &value);
        e->no_character = !s;
        if (!s)
            return;
        e->whole = (uint64_t)value;
        e->big = e->is_float = false;
        e->tok = EXPR_T_NUM;
    }
    else if (expr_digit(*s, 36) >= 10 || *s == '_')
    {
        /* A keyword ends at a ., as in Python's 1 and.5. */
        while (s < e->end && expr_name_char(*s) && *s != '.')
            s++;
        size_t len = (size_t)(s - e->text);
        if (len == 2 && !memcmp(e->text, "or", 2))
            e->tok = EXPR_T_OR;
        else if (len == 3 && !memcmp(e->text, "and", 3))
            e->tok = EXPR_T_AND;
        else if (len == 3 && !memcmp(e->text, "not", 3))
            e->tok = EXPR_T_NOT;
        else
        {
            while (s < e->end && expr_name_char(*s))
                s++;
            if (expr_memory(e, s))
            {
                e->tok = EXPR_T_READ;
                e->s = s;
                return;
            }
            if (!expr_form(e, &s))
                return;
            e->tok = EXPR_T_NAME;
        }
    }
    else
    {
        for (size_t i = 0; i < sizeof expr_ops / sizeof *expr_ops; i++)
        {
            size_t n = strlen(expr_ops[i].text);
            if ((size_t)(e->end - s) >= n && !memcmp(s, expr_ops[i].text, n))
            {
                e->tok = expr_ops[i].tok;
                s += n;
                break;
            }
        }
        if (e->tok == EXPR_T_BAD)
            return;
    }
    if (e->form == EXPR_NAME)
        e->len = (size_t)(s - e->text);
    e->s = s;
    /* Floats are not allowed, and / always makes a float. */
    if (!e->refused && ((e->tok == EXPR_T_NUM && e->is_float) ||
                        e->tok == EXPR_T_DIV))
        e->refused = e->tok == EXPR_T_DIV ? EXPR_DIVIDE : EXPR_FLOAT;
}

static bool expr_mul(int64_t x, int64_t y, int64_t *out)
{
    if (x && y &&
        (x > 0 ? (y > 0 ? x > INT64_MAX / y : y < INT64_MIN / x)
               : (y > 0 ? x < INT64_MIN / y : x < INT64_MAX / y)))
        return false;
    *out = x * y;
    return true;
}

static expr_status_t expr_binary(expr_tok_t op, int64_t *v, int64_t y)
{
    int64_t x = *v;
    switch (op)
    {
    case EXPR_T_ADD:
        if (y > 0 ? x > INT64_MAX - y : x < INT64_MIN - y)
            return EXPR_OVERFLOW;
        *v = x + y;
        return EXPR_OK;
    case EXPR_T_SUB:
        if (y < 0 ? x > INT64_MAX + y : x < INT64_MIN + y)
            return EXPR_OVERFLOW;
        *v = x - y;
        return EXPR_OK;
    case EXPR_T_MUL:
        return expr_mul(x, y, v) ? EXPR_OK : EXPR_OVERFLOW;
    case EXPR_T_FLOORDIV:
    case EXPR_T_MOD:
        if (!y)
            return EXPR_ZERO;
        if (y == -1)
        {
            /* C's INT64_MIN / -1 and INT64_MIN % -1 crash. */
            if (op == EXPR_T_MOD)
                *v = 0;
            else if (x == INT64_MIN)
                return EXPR_OVERFLOW;
            else
                *v = -x;
            return EXPR_OK;
        }
        {
            /* Python rounds down where C rounds toward zero. */
            int64_t q = x / y, r = x % y;
            if (r && (r < 0) != (y < 0))
                q--, r += y;
            *v = op == EXPR_T_MOD ? r : q;
        }
        return EXPR_OK;
    case EXPR_T_POW:
        /* Python gives a float for a negative power, or an error for 0. */
        if (y < 0)
            return x ? EXPR_FLOAT : EXPR_ZERO;
        {
            /* Squaring stops after the last bit, so (-2) ** 63 fits. */
            int64_t r = 1;
            for (;;)
            {
                if ((y & 1) && !expr_mul(r, x, &r))
                    return EXPR_OVERFLOW;
                y >>= 1;
                if (!y)
                    break;
                if (!expr_mul(x, x, &x))
                    return EXPR_OVERFLOW;
            }
            *v = r;
        }
        return EXPR_OK;
    case EXPR_T_SHL:
        if (y < 0)
            return EXPR_SHIFT;
        if (!x)
            return EXPR_OK;
        if (y >= 64)
            return EXPR_OVERFLOW;
        /* The result overflows unless shifting it back gives x. */
        *v = (int64_t)((uint64_t)x << y);
        return *v >> y == x ? EXPR_OK : EXPR_OVERFLOW;
    case EXPR_T_SHR:
        if (y < 0)
            return EXPR_SHIFT;
        *v = y >= 64 ? (x < 0 ? -1 : 0) : x >> y;
        return EXPR_OK;
    case EXPR_T_BAND:
        *v = x & y;
        return EXPR_OK;
    case EXPR_T_BOR:
        *v = x | y;
        return EXPR_OK;
    default:
        *v = x ^ y;
        return EXPR_OK;
    }
}

static bool expr_holds(expr_tok_t op, int64_t x, int64_t y)
{
    switch (op)
    {
    case EXPR_T_LT:
        return x < y;
    case EXPR_T_LE:
        return x <= y;
    case EXPR_T_GT:
        return x > y;
    case EXPR_T_GE:
        return x >= y;
    case EXPR_T_EQ:
        return x == y;
    default:
        return x != y;
    }
}

static int expr_prec(expr_tok_t tok)
{
    switch (tok)
    {
    case EXPR_T_BOR:
        return 1;
    case EXPR_T_XOR:
        return 2;
    case EXPR_T_BAND:
        return 3;
    case EXPR_T_SHL:
    case EXPR_T_SHR:
        return 4;
    case EXPR_T_ADD:
    case EXPR_T_SUB:
        return 5;
    case EXPR_T_MUL:
    case EXPR_T_DIV:
    case EXPR_T_FLOORDIV:
    case EXPR_T_MOD:
        return 6;
    default:
        return 0;
    }
}

static expr_status_t expr_or(expr_t *e, int64_t *v);
static expr_status_t expr_unary(expr_t *e, int64_t *v);

static expr_status_t expr_atom(expr_t *e, int64_t *v)
{
    expr_status_t st = EXPR_OK;
    *v = 0;
    switch (e->tok)
    {
    case EXPR_T_NUM:
        if (!e->skip)
        {
            if (e->big || e->whole > INT64_MAX)
                st = EXPR_OVERFLOW;
            else
                *v = (int64_t)e->whole;
        }
        break;
    case EXPR_T_NAME:
        if (!e->skip)
            st = e->host->lookup(e->form, e->text, e->len, v);
        break;
    case EXPR_T_READ:
    {
        const char *space = e->text;
        size_t len = e->len;
        expr_type_t type = e->type;
        bool place = e->place;
        e->place = false;
        expr_next(e); /* the ( */
        expr_next(e);
        if (!e->skip)
            e->host->begin();
        int64_t addr;
        st = expr_or(e, &addr);
        if (st == EXPR_OK && e->tok != EXPR_T_CLOSE)
            st = EXPR_BAD;
        if (st == EXPR_OK && !e->skip)
            st = e->host->read(space, len, type, addr, place ? NULL : v);
        break;
    }
    case EXPR_T_OPEN:
        expr_next(e);
        st = expr_or(e, v);
        if (st == EXPR_OK && e->tok != EXPR_T_CLOSE)
            st = EXPR_BAD;
        break;
    default:
        return EXPR_BAD;
    }
    if (st == EXPR_OK)
        expr_next(e);
    return st;
}

/* ** takes a unary minus on its right, as in 2 ** -1, and works right to
 * left. */
static expr_status_t expr_power(expr_t *e, int64_t *v)
{
    expr_status_t st = expr_atom(e, v);
    if (st != EXPR_OK || e->tok != EXPR_T_POW)
        return st;
    expr_next(e);
    int64_t r;
    st = expr_unary(e, &r);
    if (st != EXPR_OK || e->skip)
        return st;
    return expr_binary(EXPR_T_POW, v, r);
}

static expr_status_t expr_unary(expr_t *e, int64_t *v)
{
    expr_tok_t op = e->tok;
    if (op != EXPR_T_SUB && op != EXPR_T_ADD && op != EXPR_T_INV)
        return expr_power(e, v);
    expr_next(e);
    expr_status_t st = expr_unary(e, v);
    if (st != EXPR_OK || e->skip || op == EXPR_T_ADD)
        return st;
    if (op == EXPR_T_INV)
        *v = ~*v;
    else if (*v == INT64_MIN)
        return EXPR_OVERFLOW;
    else
        *v = -*v;
    return EXPR_OK;
}

/* Parses the binary operators | ^ & << >> + - * / // %, and stops at an
 * operator whose precedence is below min. */
static expr_status_t expr_arith(expr_t *e, int64_t *v, int min)
{
    expr_status_t st = expr_unary(e, v);
    int prec;
    while (st == EXPR_OK && (prec = expr_prec(e->tok)) >= min)
    {
        expr_tok_t op = e->tok;
        expr_next(e);
        int64_t r;
        st = expr_arith(e, &r, prec + 1);
        if (st == EXPR_OK && !e->skip)
            st = expr_binary(op, v, r);
    }
    return st;
}

/* a < b < c is a < b and b < c, with b worked out once and c skipped when
 * a < b is false. */
static expr_status_t expr_compare(expr_t *e, int64_t *v)
{
    expr_status_t st = expr_arith(e, v, 1);
    if (st != EXPR_OK || e->tok < EXPR_T_LT || e->tok > EXPR_T_NE)
        return st;
    bool skip = e->skip, holds = true;
    int64_t x = *v;
    while (st == EXPR_OK && e->tok >= EXPR_T_LT && e->tok <= EXPR_T_NE)
    {
        expr_tok_t op = e->tok;
        expr_next(e);
        int64_t y;
        st = expr_arith(e, &y, 1);
        if (st == EXPR_OK && !e->skip)
        {
            holds = expr_holds(op, x, y);
            e->compared = (expr_compared_t){.any = true, .x = x, .y = y};
            for (size_t i = 0; i < sizeof expr_ops / sizeof *expr_ops; i++)
                if (expr_ops[i].tok == op)
                    e->compared.op = expr_ops[i].text;
            e->skip = !holds;
            x = y;
        }
    }
    e->skip = skip;
    *v = holds;
    return st;
}

static expr_status_t expr_not(expr_t *e, int64_t *v)
{
    if (e->tok != EXPR_T_NOT)
        return expr_compare(e, v);
    expr_next(e);
    expr_status_t st = expr_not(e, v);
    if (st == EXPR_OK && !e->skip)
        *v = !*v;
    return st;
}

/* a and b is a when a is zero, and then b is skipped. Otherwise it is b. */
static expr_status_t expr_and(expr_t *e, int64_t *v)
{
    expr_status_t st = expr_not(e, v);
    while (st == EXPR_OK && e->tok == EXPR_T_AND)
    {
        bool skip = e->skip;
        e->skip = skip || !*v;
        expr_next(e);
        int64_t r;
        st = expr_not(e, &r);
        if (!e->skip)
            *v = r;
        e->skip = skip;
    }
    return st;
}

/* a or b is a when a is not zero, and then b is skipped. Otherwise it is b. */
static expr_status_t expr_or(expr_t *e, int64_t *v)
{
    expr_status_t st = expr_and(e, v);
    while (st == EXPR_OK && e->tok == EXPR_T_OR)
    {
        bool skip = e->skip;
        e->skip = skip || *v;
        expr_next(e);
        int64_t r;
        st = expr_and(e, &r);
        if (!e->skip)
            *v = r;
        e->skip = skip;
    }
    return st;
}

expr_status_t expr_eval(const char *text, size_t len, const expr_host_t *host,
                        int64_t *out, const char **rest, expr_compared_t *compared)
{
    expr_t e = {
        .end = text + len,
        .host = host,
    };
    /* The first pass only checks syntax, so a syntax error is reported before
     * any other error, and a float or a / is reported next. */
    for (int pass = 0; pass < 2; pass++)
    {
        e.s = text;
        e.skip = pass == 0;
        expr_next(&e);
        expr_status_t st = expr_or(&e, out);
        if (st == EXPR_OK && e.tok != EXPR_T_END)
        {
            if (!rest)
                st = EXPR_BAD;
            else
                e.end = e.text; /* the second pass ends here */
        }
        if (st == EXPR_BAD && e.no_character)
            st = EXPR_CHARACTER;
        if (st == EXPR_OK)
            st = e.refused;
        if (st != EXPR_OK)
            return st;
    }
    if (rest)
        *rest = e.end;
    if (compared)
        *compared = e.compared;
    return EXPR_OK;
}

expr_status_t expr_place(const char *text, size_t len, const expr_host_t *host)
{
    int64_t unused;
    for (int pass = 0; pass < 2; pass++)
    {
        expr_t e = {.s = text, .end = text + len, .host = host, .skip = pass == 0, .place = true};
        expr_next(&e);
        if (e.tok != EXPR_T_READ)
            return EXPR_BAD;
        expr_status_t st = expr_atom(&e, &unused);
        if (st == EXPR_OK && e.tok != EXPR_T_END)
            st = EXPR_BAD;
        if (st == EXPR_BAD && e.no_character)
            st = EXPR_CHARACTER;
        if (st == EXPR_OK)
            st = e.refused;
        if (st != EXPR_OK)
            return st;
    }
    return EXPR_OK;
}
