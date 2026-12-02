/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_MISTER_SW_SS_H_
#define _HOST_MISTER_SW_SS_H_

#include <stdbool.h>
#include <stdint.h>

/* The savestates in the OSD's four slots (sw/ss.c), behind fpga_host.h's
 * wake seam, which the shared start loop calls as it calls the Pocket's.
 *
 * ss_waking: a load has checked out and waits for the program to stop, so
 * nothing else may start the machine.
 *
 * ss_task: answers the OSD's Save state and Load state, right after
 * sys_commit, where the machine is settled as stopped or running. True
 * when a load is ready, which the start loop then calls ss_load for.
 *
 * ss_load: makes the load ss_task found ready, or refuses it, which leaves
 * the machine stopped.
 *
 * ss_key: a hotkey from sw/hps.c, a save to slot, 0 to 3, or a load from
 * it, which the next ss_task answers as it does the OSD's pick of that
 * slot. The OSD's Savestate Slot is left as it is. */
bool ss_waking(void);
bool ss_task(void);
void ss_load(void);
void ss_key(uint32_t slot, bool save);

#endif /* _HOST_MISTER_SW_SS_H_ */
