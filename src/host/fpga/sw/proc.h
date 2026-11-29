/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_FPGA_SW_PROC_H_
#define _HOST_FPGA_SW_PROC_H_

#include "core/api/proc.h"

/* Before a start of the staged ROM: the launcher goes and argv is the
 * ROM's argv[0] from the host, or empty when the host gives none. It asks
 * the host for the name, which can block, so it is called with the machine
 * stopped. */
void proc_restage(void);

/* With no exec there is nothing of this machine's own to save: the
 * running program and argv are core's CHAN and ARG rows. */
#define PROC_DRIVER DRIVER(                                    \
    RUN(proc_run)                                              \
    STOP(proc_stop))

#endif /* _HOST_FPGA_SW_PROC_H_ */
