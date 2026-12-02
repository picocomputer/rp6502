/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The debug console, core/com/dcon.h, in a firmware built with
 * RP6502_CONSOLE_DEBUG, for the bench: its block is in the DDR3, at
 * gen/version.py's DCON_BASE, which the soft CPU reaches through the host
 * window's window 6 (bridge.h) and a tool reaches from MiSTer's Linux
 * through /dev/mem: src/core/dcon.py's mister transport runs
 * src/core/dcon_remote.py there over ssh. The DDR3 is kept through the
 * OSD's reset and a reload of the core, so a tool that asks for pacing and
 * then reloads the core captures the start from its first byte.
 *
 * It keeps a block a firmware with a debug console left there, too, so a
 * firmware without one, a release, clears the block's id at its start: a
 * tool then finds no debug console, rather than a block nobody runs. */

#ifndef _HOST_MISTER_SW_DDRCON_H_
#define _HOST_MISTER_SW_DDRCON_H_

void ddrcon_init(void);

#define DDRCON_MISTER_DRIVER DRIVER(INIT(ddrcon_init))

#endif /* _HOST_MISTER_SW_DDRCON_H_ */
