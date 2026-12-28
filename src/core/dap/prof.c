/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * A branch is judged at the opcode fetch of the instruction that follows it:
 * taken when that fetch is at its target, not taken when it is at the address
 * after it. The offset is taken off the bus as the 6502 reads it, so the
 * profile reads no memory of its own, and code in the RIA's registers or code
 * that changes its own offset counts as it ran.
 *
 * An interrupt is taken on a fetch cycle, whose opcode the 6502 then drops
 * for a BRK. A branch dropped that way never has its offset read, and a
 * branch whose next fetch is at neither address is not one the profile can
 * judge, so neither is counted.
 */

#include "core/dap/prof.h"
#include "core/sys/sst.h"
#include <inttypes.h>
#include <string.h>

static bool prof_on;

/* The branch whose outcome the next fetch decides. */
static bool prof_pending;
static bool prof_have_offset;
static uint16_t prof_pc;
static uint16_t prof_next; /* the address after the branch */
static int8_t prof_offset;

static uint64_t prof_executed[0x10000];
static uint64_t prof_taken[0x10000];

/* A profile is the host's, so the savestate carries none of it. */
#define PROF_SST(X)                                         \
    X(SKIP, prof_on)                                        \
    X(SKIP, prof_pending)                                   \
    X(SKIP, prof_have_offset)                               \
    X(SKIP, prof_pc)                                        \
    X(SKIP, prof_next)                                      \
    X(SKIP, prof_offset)                                    \
    X(SKIP, prof_executed)                                  \
    X(SKIP, prof_taken)
SST_TABLE(prof, PROF_SST)

void prof_start(void)
{
    memset(prof_executed, 0, sizeof prof_executed);
    memset(prof_taken, 0, sizeof prof_taken);
    prof_pending = false;
    prof_on = true;
}

void prof_stop(void)
{
    prof_pending = false;
    prof_on = false;
}

bool prof_is_on(void) { return prof_on; }

/* The length of a relative branch, whose offset is its last byte, or 0 for
 * any other opcode: BPL BMI BVC BVS BCC BCS BNE BEQ and BRA are two bytes,
 * BBR0-7 and BBS0-7 three. */
static inline unsigned prof_branch_len(uint8_t opcode)
{
    if ((opcode & 0x1F) == 0x10 || opcode == 0x80)
        return 2;
    if ((opcode & 0x0F) == 0x0F)
        return 3;
    return 0;
}

void prof_cycle(uint16_t addr, uint8_t data, bool fetch)
{
    if (!fetch)
    {
        if (prof_pending && addr == (uint16_t)(prof_next - 1))
        {
            prof_offset = (int8_t)data;
            prof_have_offset = true;
        }
        return;
    }
    if (prof_pending && prof_have_offset)
    {
        if (addr == (uint16_t)(prof_next + prof_offset))
        {
            prof_executed[prof_pc]++;
            prof_taken[prof_pc]++;
        }
        else if (addr == prof_next)
            prof_executed[prof_pc]++;
    }
    const unsigned len = prof_branch_len(data);
    prof_pending = len != 0;
    prof_have_offset = false;
    prof_pc = addr;
    prof_next = (uint16_t)(addr + len);
}

void prof_write(FILE *out)
{
    for (unsigned a = 0; a < 0x10000; a++)
        if (prof_executed[a])
            fprintf(out, "%04X %" PRIu64 " %" PRIu64 "\n", a,
                    prof_executed[a], prof_taken[a]);
}
