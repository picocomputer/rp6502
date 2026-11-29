/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The debug link: the console on the link port, in a firmware built with
 * RP6502_LINK_CONSOLE, for the bench. The nanoloop cable carries it to a
 * computer, where src/host/pocket/link/pocketlink.py is the other end;
 * the Pocket's README says how to use it, and link_frame.h gives the
 * framing.
 *
 * The link is one more end of the console's UART: it hears what the
 * UART is sent, on channel 0, and what is typed on channel 0 arrives as
 * the UART's. A computer types as a person does, so a Ctrl-C raises the
 * SIGINT.
 *
 * The link is slow, about 1.7 KB/s each way, and a byte waits for room
 * while the link is being clocked, so the console runs at the link's
 * speed. A byte for a link nobody clocks is dropped rather than waited
 * for.
 *
 * Channel 1 is for a developer's own debug output, patched in for one
 * problem: LINK_DEBUG(buf, len) sends bytes there and LINK_DEBUGF(...)
 * formats a line of up to 127 bytes, and the tool writes them to a file.
 * Without RP6502_LINK_CONSOLE none of it is built, both are nothing and
 * LINK_POCKET_DRIVER is an empty row; the bitstream's link port is there
 * either way and sends fill bytes. */

#ifndef _HOST_POCKET_SW_LINK_H_
#define _HOST_POCKET_SW_LINK_H_

#include <stddef.h>

#if RP6502_LINK_CONSOLE

#include "link_apf.h"

void link_init(void);

/* Bytes on channel ch. Waits for room while the link is clocked. */
void link_write(unsigned ch, const char *buf, size_t len);

/* Formatted, on channel 1. */
void link_debugf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#define LINK_DEBUG(buf, len) link_write(1u, (buf), (len))
#define LINK_DEBUGF(...) link_debugf(__VA_ARGS__)

/* LINK_POCKET_DRIVER follows MANIFOLD_TX_DRIVER, so the console it
 * attaches to is ready. Its task is the file monitor's, link_apf.h. */
#define LINK_POCKET_DRIVER DRIVER(INIT(link_init) TASK_PUMPED(link_apf_task))

#else

#define LINK_DEBUG(buf, len) ((void)(buf), (void)(len))
#define LINK_DEBUGF(...) ((void)0)

#define LINK_POCKET_DRIVER DRIVER()

#endif

#endif /* _HOST_POCKET_SW_LINK_H_ */
