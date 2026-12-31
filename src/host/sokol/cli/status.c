/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "host/sokol/cli/status.h"
#include "host/sokol/cli/hold.h"
#include "core/api/api.h"
#include "core/api/arg.h"
#include "core/str/oem.h"
#include "core/sys/proc.h"
#include "core/sys/random.h"
#include "core/sys/sys.h"
#include "core/wdc/cpu.h"
#include "host/host.h"
#include "chips/chips/w65c02.h"
#include <stdio.h>
#include <string.h>

static struct
{
    /* The RNG's seed is the last one that was set, or host_seed() until then. */
    bool seeded;
    uint32_t seed;

    /* A machine that a script stopped has no exit code of its own, until the next
     * program or a state with one that runs. */
    bool halted;

    bool pending;
    hold_register_t which;
    uint16_t to;
} status;

static struct
{
    bool filled;
    uint8_t fill;
    uint32_t seed;
} status_memory;

void status_reset(void) { memset(&status, 0, sizeof status); }

void status_set_memory(bool memfill_set, uint8_t memfill, uint32_t memseed)
{
    status_memory.filled = memfill_set;
    status_memory.fill = memfill;
    status_memory.seed = memseed;
}

void status_halted(bool halted) { status.halted = halted; }

static uint32_t status_seed(void) { return status.seeded ? status.seed : host_seed(); }

static bool status_exited(void) { return proc_exited() && !status.halted; }

/* The path of the ROM in UTF-8. After a stop, argv[0] still names the one that ran
 * last. */
static void status_rom(char *buf, size_t size)
{
    const char *running = proc_running();
    if (!running[0] && arg_index(0))
        running = arg_index(0);
    oem_to_utf8(running, buf, size);
}

#define STATUS_ROM_SIZE 768

/* The registers, by hold_register_t, and then the rest. */
static const char *const status_names[] = {"pc", "a", "x", "y", "sp", "p", "op", "busy", "running",
                                           "exit", "seed", "memseed", "memfill", "rom"};
enum { STATUS_REGISTERS = 6, STATUS_NAMES = sizeof status_names / sizeof *status_names };

value_t status_value(value_pool_t *pool)
{
    w65c02_t *c = cpu_chip();
    char *rom = value_alloc(pool, STATUS_ROM_SIZE);
    status_rom(rom, STATUS_ROM_SIZE);
    const value_t values[STATUS_NAMES] = {
        value_number(w65c02_pc(c)), value_number(w65c02_a(c)), value_number(w65c02_x(c)),
        value_number(w65c02_y(c)), value_number(w65c02_s(c)), value_number(w65c02_p(c)),
        value_number(API_OP), value_number(REGS(0xFFF2)), value_bool(sys_running()),
        status_exited() ? value_number(proc_get_exit_code()) : value_none(),
        value_number(status_seed()),
        status_memory.filled ? value_none() : value_number(status_memory.seed),
        status_memory.filled ? value_number(status_memory.fill) : value_none(),
        value_string(rom),
    };
    value_entry_t *entries = value_alloc(pool, STATUS_NAMES * sizeof *entries);
    for (int i = 0; i < STATUS_NAMES; i++)
        entries[i] = (value_entry_t){status_names[i], -1, values[i]};
    return value_hash("status", entries, STATUS_NAMES, false);
}

value_status_t status_set(value_pool_t *pool, const expr_part_t *part, const value_t *value)
{
    if (part->count != 1)
        return value_fail(pool, VALUE_TYPE, "cannot assign to 'status'");
    const value_t *key = &part->keys[0];
    int i = 0;
    while (i < STATUS_NAMES && (key->kind != VALUE_TEXT || strlen(status_names[i]) != key->count ||
                                memcmp(status_names[i], key->text, key->count)))
        i++;
    if (i == STATUS_NAMES)
    {
        value_t v = status_value(pool);
        return value_index(pool, &v, key);
    }
    const bool seed = !strcmp(status_names[i], "seed");
    if (i >= STATUS_REGISTERS && !seed)
        return value_fail(pool, VALUE_REFUSED, "cannot assign to 'status.%s'", status_names[i]);
    int64_t number;
    char what[16];
    snprintf(what, sizeof what, "status.%s", status_names[i]);
    const value_status_t result = value_in_range(pool, what, value, 0,
                                                 seed ? UINT32_MAX : i == HOLD_PC ? 0xFFFF : 0xFF, &number);
    if (result != VALUE_OK)
        return result;
    if (seed)
    {
        /* It takes effect at the program's next draw. */
        status.seeded = true;
        status.seed = (uint32_t)number;
        sys_random_set(status.seed);
        return VALUE_OK;
    }
    if (!sys_running())
        return value_fail(pool, VALUE_REFUSED, "the program is not running");
    status.pending = true;
    status.which = (hold_register_t)i;
    status.to = (uint16_t)number;
    return VALUE_OK;
}

bool status_pending(void) { return status.pending; }

void status_settle(void)
{
    if (sys_running())
        hold_set(status.which, status.to);
    status.pending = false;
}

/* ROM is last, so its path needs no quotes. */
void status_line(char *buf, size_t size)
{
    w65c02_t *c = cpu_chip();
    char exit_code[16] = "", memory[24], rom[STATUS_ROM_SIZE];
    if (status_exited())
        snprintf(exit_code, sizeof exit_code, " EXIT=%d", proc_get_exit_code());
    if (status_memory.filled)
        snprintf(memory, sizeof memory, "MEMFILL=$%02X", status_memory.fill);
    else
        snprintf(memory, sizeof memory, "MEMSEED=%u", (unsigned)status_memory.seed);
    status_rom(rom, sizeof rom);
    snprintf(buf, size,
             "PC=$%04X A=$%02X X=$%02X Y=$%02X SP=$%02X P=$%02X OP=$%02X BUSY=$%02X "
             "RESB=%d%s SEED=%u %s ROM=%s",
             w65c02_pc(c), w65c02_a(c), w65c02_x(c), w65c02_y(c), w65c02_s(c),
             w65c02_p(c), API_OP, REGS(0xFFF2), sys_running() ? 1 : 0, exit_code,
             (unsigned)status_seed(), memory, rom);
}
