/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/com/dcon.h"
#include "core/sys/sst.h"
#include "host/host.h"
#include "machine.h"
#include <assert.h>
#include <stdint.h>

#define DCON_OUT_SIZE ((uint32_t)RP6502_CONSOLE_DEBUG_OUT)
#define DCON_IN_SIZE ((uint32_t)RP6502_CONSOLE_DEBUG_IN)

static_assert(sizeof(dcon_header_t) == DCON_HEADER_SIZE, "dcon.h's header");
static_assert(offsetof(dcon_header_t, version) == 16, "dcon.h's offsets");
static_assert(offsetof(dcon_header_t, out_wr) == 40, "dcon.h's offsets");
static_assert(offsetof(dcon_header_t, brk_seen) == 72, "dcon.h's offsets");
static_assert(DCON_OUT_SIZE % 4 == 0 && DCON_IN_SIZE % 4 == 0,
              "src/core/dcon.cmake keeps every offset 4-aligned");

/* The id, backwards. A tool finds the block by searching RAM for the id,
 * and an image that runs from RAM, as the Pico VGA's does, would otherwise
 * hold a second copy for it to find. It is read as volatile, so the
 * compiler cannot turn it round into a copy of its own. */
static const volatile char dcon_id_backwards[] = "NOCD 2056PR";

/* Every access to the block is volatile: the tool reads and writes it
 * while the firmware runs, and a ring's bytes must be there before the
 * index that hands them over. */
static volatile dcon_header_t *dcon;
static volatile uint8_t *dcon_out;
static volatile uint8_t *dcon_in;
static bool dcon_pace;
static void (*dcon_poll)(void);

/* The tool's out_rd and pace as last seen, and when out_rd was last seen
 * to move, the ring to be empty or pace to be asked again: the start of the
 * wait that lets the tool go. */
static uint32_t dcon_rd_seen;
static uint32_t dcon_pace_seen;
static uint64_t dcon_rd_since;

/* The block is the tool's, not the machine's: a load must not rewind the
 * tool's indices, and the host attaches the block. */
#define DCON_SST(X)                                                 \
    X(SKIP, dcon_id_backwards, "a constant")                        \
    X(SKIP, dcon, "host wiring")                                    \
    X(SKIP, dcon_out, "host wiring")                                \
    X(SKIP, dcon_in, "host wiring")                                 \
    X(SKIP, dcon_pace, "host wiring")                               \
    X(SKIP, dcon_poll, "host wiring")                               \
    X(SKIP, dcon_rd_seen, "the tool's, on the host's clock")        \
    X(SKIP, dcon_pace_seen, "the tool's, on the host's clock")      \
    X(SKIP, dcon_rd_since, "the tool's, on the host's clock")
SST_TABLE(dcon, DCON_SST)

static bool dcon_whole(void)
{
    for (uint32_t i = 0; i < DCON_ID_SIZE; i++)
    {
        const char want = i < sizeof dcon_id_backwards - 1
                              ? dcon_id_backwards[sizeof dcon_id_backwards - 2 - i]
                              : 0;
        if (dcon->id[i] != want)
            return false;
    }
    return dcon->version == DCON_VERSION &&
           dcon->out_off == DCON_HEADER_SIZE &&
           dcon->out_size == DCON_OUT_SIZE &&
           dcon->in_off == DCON_HEADER_SIZE + DCON_OUT_SIZE &&
           dcon->in_size == DCON_IN_SIZE;
}

/* A block that is not whole is cleared, its id last, so a tool never finds
 * one half made. */
static void dcon_clear(void)
{
    volatile uint32_t *word = (volatile uint32_t *)dcon;
    for (uint32_t i = 0; i < DCON_HEADER_SIZE / 4; i++)
        word[i] = 0;
    dcon->version = DCON_VERSION;
    dcon->boot = 1;
    dcon->out_off = DCON_HEADER_SIZE;
    dcon->out_size = DCON_OUT_SIZE;
    dcon->in_off = DCON_HEADER_SIZE + DCON_OUT_SIZE;
    dcon->in_size = DCON_IN_SIZE;
    for (uint32_t i = 0; i < sizeof dcon_id_backwards - 1; i++)
        dcon->id[i] = dcon_id_backwards[sizeof dcon_id_backwards - 2 - i];
}

static uint32_t HOST_IN_RAM_FUNC dcon_out_rd(void)
{
    const uint32_t rd = dcon->out_rd;
    return rd < DCON_OUT_SIZE ? rd : 0;
}

static uint32_t HOST_IN_RAM_FUNC dcon_out_free(uint32_t rd, uint32_t wr)
{
    return (rd + DCON_OUT_SIZE - 1 - wr) % DCON_OUT_SIZE;
}

/* The wait for the tool starts again when it reads or has nothing to
 * read. */
static void HOST_IN_RAM_FUNC dcon_watch(uint32_t rd, uint32_t wr)
{
    if (rd != dcon_rd_seen || rd == wr)
    {
        dcon_rd_seen = rd;
        dcon_rd_since = host_clock_us();
    }
}

/* Pacing is in force. A host with no pace refuses it at once, and a tool
 * that asks again has a wait of its own. */
static bool HOST_IN_RAM_FUNC dcon_paced(void)
{
    const uint32_t pace = dcon->pace;
    if (!(pace & 1) || pace == dcon->released)
        return false;
    if (!dcon_pace)
    {
        dcon->released = pace;
        return false;
    }
    if (pace != dcon_pace_seen)
    {
        dcon_pace_seen = pace;
        dcon_rd_since = host_clock_us();
    }
    return true;
}

void dcon_init(void *block, bool pace, void (*poll)(void))
{
    dcon = block;
    dcon_out = (volatile uint8_t *)block + DCON_HEADER_SIZE;
    dcon_in = dcon_out + DCON_OUT_SIZE;
    dcon_pace = pace;
    dcon_poll = poll;
    if (dcon_whole())
    {
        if (dcon->out_wr >= DCON_OUT_SIZE)
            dcon->out_wr = dcon_out_rd();
        if (dcon->in_rd >= DCON_IN_SIZE)
            dcon->in_rd = 0;
        dcon->brk_seen = dcon->brk;
        dcon->boot = dcon->boot + 1;
    }
    else
        dcon_clear();
    dcon_rd_seen = dcon_out_rd();
    dcon_pace_seen = dcon->pace;
    dcon_rd_since = host_clock_us();
}

bool HOST_IN_RAM_FUNC dcon_attached(void)
{
    return dcon != NULL;
}

size_t HOST_IN_RAM_FUNC dcon_room(void)
{
    if (!dcon || !dcon_paced())
        return SIZE_MAX;
    const uint32_t wr = dcon->out_wr;
    uint32_t rd = dcon_out_rd();
    dcon_watch(rd, wr);
    uint32_t room = dcon_out_free(rd, wr);
    if (!room && dcon_poll)
    {
        /* The poll may hear the tool ask again, or let go. */
        dcon_poll();
        if (!dcon_paced())
            return SIZE_MAX;
        rd = dcon_out_rd();
        dcon_watch(rd, wr);
        room = dcon_out_free(rd, wr);
    }
    /* What is let go is the pace that waited, never one the tool asked for
     * since, which has a second of its own. */
    if (!room && host_clock_us() - dcon_rd_since >= DCON_RELEASE_US)
    {
        dcon->released = dcon_pace_seen;
        return SIZE_MAX;
    }
    return room;
}

void HOST_IN_RAM_FUNC dcon_write(const char *buf, size_t length)
{
    if (!dcon)
        return;
    dcon_paced();
    uint32_t wr = dcon->out_wr;
    const uint32_t rd = dcon_out_rd();
    dcon_watch(rd, wr);
    const uint32_t room = dcon_out_free(rd, wr);
    if (length > room)
    {
        dcon->dropped = dcon->dropped + (uint32_t)(length - room);
        length = room;
    }
    while (length--)
    {
        dcon_out[wr] = (uint8_t)*buf++;
        wr = (wr + 1) % DCON_OUT_SIZE;
    }
    dcon->out_wr = wr;
}

size_t HOST_IN_RAM_FUNC dcon_read(char *buf, size_t length)
{
    if (!dcon)
        return 0;
    const uint32_t wr = dcon->in_wr;
    if (wr >= DCON_IN_SIZE)
        return 0;
    uint32_t rd = dcon->in_rd;
    const uint32_t have = (wr + DCON_IN_SIZE - rd) % DCON_IN_SIZE;
    if (length > have)
        length = have;
    for (size_t i = 0; i < length; i++)
    {
        buf[i] = (char)dcon_in[rd];
        rd = (rd + 1) % DCON_IN_SIZE;
    }
    dcon->in_rd = rd;
    return length;
}

bool HOST_IN_RAM_FUNC dcon_break(void)
{
    if (!dcon)
        return false;
    if (!dcon_pace)
        dcon_paced();
    const uint32_t brk = dcon->brk;
    if (brk == dcon->brk_seen)
        return false;
    dcon->brk_seen = brk;
    return true;
}
