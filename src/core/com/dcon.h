/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The debug console: the console in a block of memory that a tool on the
 * bench reads and writes with no help from the firmware, through a debug
 * probe, /dev/mem or a proxy the host runs. A firmware built with
 * RP6502_CONSOLE_DEBUG has one, for the bench; a release has none, and
 * without it every call here is nothing. The emulators' core library always
 * has one, which no emulator attaches, so the core's tests reach it.
 * src/core/dcon.cmake sets the build up.
 *
 * The block is one more end of the console's UART: it hears what the UART
 * is sent, and what the tool types arrives as the UART's. The host says
 * where the block lives and calls dcon_init before the console's first
 * byte. The manifold does the rest, in the main loop: nothing here is
 * called from an interrupt, and nothing here waits.
 *
 * The block, version 1, is 32-bit little-endian words at these offsets from
 * its base, which is 4-aligned. Each word has one writer, the firmware (fw)
 * or the tool, so nothing is locked, over a probe, /dev/mem and a proxy
 * alike.
 *
 *    0  id        fw    "RP6502 DCON" and five NULs, which a tool finds
 *                       the block by
 *   16  version   fw    1
 *   20  boot      fw    one more at each start of the firmware
 *   24  out_off   fw    the output ring, from the base
 *   28  out_size  fw    RP6502_CONSOLE_DEBUG_OUT
 *   32  in_off    fw    the input ring, from the base
 *   36  in_size   fw    RP6502_CONSOLE_DEBUG_IN
 *   40  out_wr    fw
 *   44  out_rd    tool  also the tool's heartbeat
 *   48  in_wr     tool
 *   52  in_rd     fw
 *   56  dropped   fw    output bytes the ring had no room for
 *   60  pace      tool  bit 0 asks for pacing, bits 31:1 count the asks
 *   64  released  fw    pace, as it was when the firmware let it go
 *   68  brk       tool  one more for each break the tool asks for
 *   72  brk_seen  fw    the brk the firmware last broke for
 *
 * The output ring is at out_off and the input ring after it, at in_off. A
 * ring's indices are byte offsets in [0, size), and a ring holds one byte
 * less than its size, so that full and empty differ. The firmware treats
 * an index of the tool's that is out of range as 0 in the output ring and
 * as an empty input ring, so a tool gone wrong cannot send it outside.
 *
 * Unpaced, output never waits: what the output ring has no room for is
 * dropped and counted in dropped, so a tool that only watches never slows
 * the machine. Paced, output waits in the manifold's queue for room in the
 * ring, and what waits behind it waits as it does for a slow UART, so a
 * capture loses nothing. Pacing is in force while (pace & 1) and pace is
 * not released. When the ring is full, and for DCON_RELEASE_US out_rd has
 * not moved, with output unread all along, and pace has not changed, the
 * firmware lets the tool go: it copies pace to released, and output is
 * unpaced until the tool asks again with the count one more. A tool that
 * dies holds the machine up for that long, once.
 *
 * A break is asked for by adding one to brk, and the firmware breaks once
 * however many it finds when it looks.
 *
 * A start of the firmware keeps a block it finds whole, with this
 * firmware's id, version and layout: the rings and what is unread in them,
 * dropped and pace. So a tool that asks for pacing and then resets the
 * machine captures the start paced, from its first byte, and a tool that
 * watches across a reset reads on from where it was. boot goes up, and a
 * break asked for before the start is forgotten. Any other block is
 * cleared, the id last, and boot starts at 1. */

#ifndef _CORE_COM_DCON_H_
#define _CORE_COM_DCON_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A tool that leaves the full output ring unread this long is let go. */
#define DCON_RELEASE_US 1000000u

#define DCON_VERSION 1u
#define DCON_HEADER_SIZE 76u
#define DCON_ID_SIZE 16u

/* The table above, for whatever plays the tool's part: a proxy in the
 * firmware, core/com/dcon_link.h, or a test, which may be built without a
 * debug console of its own. */
typedef struct
{
    char id[DCON_ID_SIZE];
    uint32_t version;
    uint32_t boot;
    uint32_t out_off;
    uint32_t out_size;
    uint32_t in_off;
    uint32_t in_size;
    uint32_t out_wr;
    uint32_t out_rd;
    uint32_t in_wr;
    uint32_t in_rd;
    uint32_t dropped;
    uint32_t pace;
    uint32_t released;
    uint32_t brk;
    uint32_t brk_seen;
} dcon_header_t;

#if RP6502_CONSOLE_DEBUG

/* The bytes of the block the host gives dcon_init. */
#define DCON_SIZE (DCON_HEADER_SIZE + RP6502_CONSOLE_DEBUG_OUT + RP6502_CONSOLE_DEBUG_IN)

/* The host's block, of DCON_SIZE bytes, 4-aligned, which keeps its contents
 * through the reset a tool asks for wherever it can. A host whose console
 * cannot be held, such as the Pico VGA's, which takes the RIA's UART with no
 * flow control, has no pace, and a tool that asks for pacing there is
 * released at once. poll, when not NULL, is called when a paced ring is
 * full, so a host whose tool is reached through a proxy of its own moves
 * bytes there. */
void dcon_init(void *block, bool pace, void (*poll)(void));

/* The host has given the block, with dcon_init. */
bool dcon_attached(void);

/* The bytes of output the ring takes now: its free space while pacing is
 * in force, SIZE_MAX otherwise. It is where a full ring's tool is let go,
 * so a loop that waits for room calls it on every pass. */
size_t dcon_room(void);

/* Output. Never waits: what does not fit is dropped and counted. */
void dcon_write(const char *buf, size_t length);

/* Input, no more than length, so the tool holds what is not read yet. */
size_t dcon_read(char *buf, size_t length);

/* True once for the breaks the tool asked for since the last call. The
 * host calls it on every pass of its loop, which is where a host with no
 * pace refuses a tool that asks, so the tool hears at once, whether or not
 * there is output. */
bool dcon_break(void);

#else

static inline bool dcon_attached(void)
{
    return false;
}

static inline size_t dcon_room(void)
{
    return SIZE_MAX;
}

static inline void dcon_write(const char *buf, size_t length)
{
    (void)buf;
    (void)length;
}

static inline size_t dcon_read(char *buf, size_t length)
{
    (void)buf;
    (void)length;
    return 0;
}

static inline bool dcon_break(void)
{
    return false;
}

#endif

#endif /* _CORE_COM_DCON_H_ */
