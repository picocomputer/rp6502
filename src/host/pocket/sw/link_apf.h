/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The debug link's APF file monitor, on channel 2 of a firmware built
 * with RP6502_CONSOLE_DEBUG (sw/link.h): text commands that run the host's
 * target file commands, Open File, Read, Write, Get File and the size
 * table, through pocket_file directly and answer with their raw results
 * and timing, so the Pocket's file system can be asked questions from a
 * computer. The protocol is in src/host/pocket/link/README.md, the parser
 * in link_apf_cmd.h, and src/host/pocket/link/apfmon.py is the computer's
 * end.
 *
 * It shares the bridge with sw/fs.c through fs_ext_start, one command at
 * a time from the main loop, so a running program's files and the
 * monitor's commands take turns, and it opens, reads and writes only the
 * debug slot, sw/bridge.h's SLOT_DEBUG, which no program's file uses. */

#ifndef _HOST_POCKET_SW_LINK_APF_H_
#define _HOST_POCKET_SW_LINK_APF_H_

#include <stdint.h>

#define LINK_CH_APF 2u

/* One data byte the link received on channel 2. */
void link_apf_rx(uint8_t b);

void link_apf_task(void);

#endif /* _HOST_POCKET_SW_LINK_APF_H_ */
