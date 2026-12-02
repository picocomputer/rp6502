/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_FPGA_SW_STATE_H_
#define _HOST_FPGA_SW_STATE_H_

#include <stddef.h>

/* The steps of a savestate every FPGA host takes around core/sys/sst.c,
 * whatever its host does with the blob: the Pocket's sw/sleep.c and the
 * MiSTer's sw/ss.c. A host calls these right after sys_commit, where the
 * machine is settled as stopped or running. */

/* Stops the machine on a clock its audio is quiet, and keeps it stopped
 * until state_loaded lets it go. */
void state_hold(void);

/* A savestate of the machine into the len bytes at buf, held while it is
 * made. NULL when it is made, else why not: a file open for writing, which
 * no load could reopen where it was, refuses it. */
const char *state_save(void *buf, size_t len);

/* The end of every load, made or refused, why being sst_load_checked's
 * answer, or a check's that refused it before anything changed: a refusal
 * says why in one '?' line on the console, as a refused start does. The
 * loaded machine has the players it saved, so the controllers are told
 * again (hid_remapped), and the machine is let go. */
void state_loaded(const char *why);

#endif /* _HOST_FPGA_SW_STATE_H_ */
