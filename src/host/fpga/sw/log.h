/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The debug port, MMIO_CONSOLE, a register of the machine's. host_log
 * writes the machine's own log lines to it, at the level the tree was
 * configured with, src/core/log.cmake's RP6502_LOG_LEVEL. The test bench
 * reads it, tests/bench/sw_log.c. No host takes it off the board: on the
 * Pocket the debug link, host/pocket/sw/link.h, is the way in. */

#ifndef _HOST_FPGA_SW_LOG_H_
#define _HOST_FPGA_SW_LOG_H_

/* Connects to the debug port whatever goes there besides the log lines. */
void log_init(void);

#define LOG_DRIVER DRIVER(INIT(log_init))

#endif /* _HOST_FPGA_SW_LOG_H_ */
