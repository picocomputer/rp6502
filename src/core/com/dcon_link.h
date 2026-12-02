/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The debug console over a link: for a host whose tool cannot reach the
 * block's memory, a proxy in the firmware plays the tool's part of
 * core/com/dcon.h and streams the block to the real tool over a byte port,
 * framed as core/com/link_frame.h says. The Pocket's link port carries it,
 * src/host/pocket/sw/link.c, and src/core/dcon.py is the tool's end.
 *
 * Channel 0 is the console both ways. Output goes from the output ring to
 * the port only while the port has room and the tool does not hold it, and
 * out_rd moves as it goes, so a tool that stops clocking the link, or
 * holds the output, stops the reads, and a paced console lets it go after
 * DCON_RELEASE_US, as dcon.h says. Typed bytes go to the
 * input ring, and a byte the ring has no room for is dropped: the tool
 * sends no more than the room the status line gives it.
 *
 * Channel 3 is control, short lines of text, each ending in '\n'. The tool
 * sends:
 *
 *   pace B SEQ   the pace word, SEQ << 1 | B, as dcon.h has it
 *   brk          a break
 *   hold B       B 1 holds the console's output, unread, while the rest
 *                goes on: typed bytes, control and the host's channel; B 0
 *                lets it go again, as does a start of the firmware
 *   skip         the output not yet sent stays unsent: out_rd = out_wr
 *   credit       a status line now
 *   reset        the firmware starts again, keeping the block, so a tool
 *                that has asked for pacing captures the start
 *
 * and the firmware sends the status line, decimal numbers:
 *
 *   st BOOT DROPPED PACE RELEASED IN_ROOM IN_GOT OUT_SIZE IN_SIZE
 *
 * BOOT, DROPPED, PACE, RELEASED, OUT_SIZE and IN_SIZE are the block's
 * words. IN_ROOM is the room in the input ring, and IN_GOT counts, from
 * the start of the firmware and modulo 2^32, the console bytes the port has
 * brought, so the tool may send IN_ROOM less what it has sent beyond
 * IN_GOT. A BOOT that changes is a start of the firmware, whose decoder
 * drops what comes before a switch and which holds nothing, so the tool
 * names its channel again then, and says hold again if it holds. A status
 * line goes when BOOT, PACE, RELEASED or IN_ROOM has changed, no sooner
 * than DCON_LINK_ST_MIN_US after the last, and at least every
 * DCON_LINK_ST_MAX_US. A line longer than DCON_LINK_LINE_MAX, or one
 * that is none of these, is ignored.
 *
 * The host has one channel of its own, the Pocket's APF file monitor on 2:
 * what arrives there goes to the host's rx, and what the host sends waits
 * in a queue of DCON_LINK_QUEUE bytes for the port. Bytes on any other
 * channel are dropped. Control goes first, then the host's channel, then
 * the console. */

#ifndef _CORE_COM_DCON_LINK_H_
#define _CORE_COM_DCON_LINK_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DCON_LINK_ST_MIN_US 100000u
#define DCON_LINK_ST_MAX_US 250000u
#define DCON_LINK_LINE_MAX 32u
/* The host's queue holds three of the APF monitor's longest lines,
 * src/host/pocket/sw/link_apf.c. */
#define DCON_LINK_QUEUE 4608u

/* The host's port, and its own channel. */
typedef struct
{
    /* One byte to the port; false, and the byte is not taken, when the
     * port has no room. */
    bool (*put)(uint8_t wire);
    /* The oldest byte the port received, -1 for none. */
    int (*take)(void);
    /* The host's own channel, and a data byte that arrived on it. */
    uint8_t ch;
    void (*rx)(uint8_t b);
    /* Starts the firmware again, as its reset does, with the block kept.
     * It does not return. */
    void (*reset)(void);
} dcon_link_port_t;

/* Gives dcon its block, DCON_SIZE bytes, with pacing, and this proxy as its
 * poll. */
void dcon_link_init(void *block, const dcon_link_port_t *port);

/* Moves what it can both ways and never waits. The host's task, and dcon's
 * poll when a paced ring is full. */
void dcon_link_task(void);

/* Queues bytes on the host's channel: all of them, true, or none, false,
 * when the queue has no room for them all. */
bool dcon_link_send(const char *buf, size_t len);

/* Nothing of the host's channel waits to go. */
bool dcon_link_idle(void);

#endif /* _CORE_COM_DCON_LINK_H_ */
