/*
 * This file is the source of dwopt.elf and dwopt.rp6502, the fixture of a C
 * program that llvm-mos optimized: its locals are in registers, in location
 * lists and in constants. test_program and test_dap read it. Rebuild both in
 * this directory:
 *   mos-rp6502-clang -O2 -g -fdebug-compilation-dir=. dwopt.c -o dwopt
 *   rp6502.py create -a file -r file -o dwopt.rp6502 dwopt
 *
 * The tests use addresses of this build, so a rebuild means reading them again:
 *   llvm-dwarfdump --debug-info dwopt.elf
 */

typedef struct
{
    int x, y;
} pt_t;
typedef struct
{
    pt_t at;
    unsigned char lives;
} player_t;
typedef struct
{
    unsigned char a, b;
} small_t;

player_t g_player = {{10, 20}, 3};
static const int k_limit = 7;
volatile int sink;

__attribute__((noinline)) int by_value(pt_t p, small_t s)
{
    sink = p.x;
    sink = s.a;
    return p.x + p.y + s.a + s.b;
}

__attribute__((noinline)) int by_pointer(const player_t *p)
{
    sink = p->lives;
    return p->at.x + p->lives;
}

__attribute__((noinline)) pt_t make(int x, int y)
{
    pt_t r;
    r.x = x;
    r.y = y;
    sink = x;
    return r;
}

__attribute__((noinline)) int locals(int n)
{
    pt_t l_pt = {n, n + 1};
    small_t l_small = {(unsigned char)n, 2};
    player_t l_player = g_player;
    pt_t l_untouched = {5, 6};
    sink = l_pt.x;
    l_player.at.x += n;
    sink = by_pointer(&l_player);
    return by_value(l_pt, l_small) + l_untouched.x + k_limit;
}

int main(void)
{
    for (;;)
    {
        pt_t m = make(sink, 2);
        sink = m.x;
        sink = locals(g_player.at.x++);
    }
}
