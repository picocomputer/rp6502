/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The debug link: the debug console, core/com/dcon.h, on the link port, in
 * a firmware built with RP6502_CONSOLE_DEBUG, for the bench. The nanoloop
 * cable carries it to a computer, where src/core/dcon.py is the other end;
 * the Pocket's README says how to use it.
 *
 * The firmware cannot be reached in its memory, so the link runs
 * core/com/dcon_link.h's proxy, which plays the tool's part of the block
 * and streams it over the port, framed as core/com/link_frame.h says: the
 * console on channel 0, control on channel 3, and the APF file monitor,
 * link_apf.h, on channel 2. Nothing waits on the link: output that goes
 * faster than the link waits in the manifold's queue while the tool asks
 * for pacing, and is dropped and counted when it does not.
 *
 * The block is kept through a start of the firmware, in .noinit, so a tool
 * that asks for pacing and then for a start captures it whole. Without
 * RP6502_CONSOLE_DEBUG none of it is built and LINK_POCKET_DRIVER is an
 * empty row; the bitstream's link port is there either way and sends fill
 * bytes. */

#ifndef _HOST_POCKET_SW_LINK_H_
#define _HOST_POCKET_SW_LINK_H_

#if RP6502_CONSOLE_DEBUG

void link_init(void);
void link_task(void);

/* LINK_POCKET_DRIVER's task moves the link's bytes and runs the file
 * monitor. */
#define LINK_POCKET_DRIVER DRIVER(INIT(link_init) TASK_PUMPED(link_task))

#else

#define LINK_POCKET_DRIVER DRIVER()

#endif

#endif /* _HOST_POCKET_SW_LINK_H_ */
