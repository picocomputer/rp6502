/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_FPGA_SW_TIM_H_
#define _HOST_FPGA_SW_TIM_H_

/* What core/tim/tim.h asks of a machine, for an FPGA host: the clock the
 * host gave at boot, and the zone its settings hold. */

#include <stdint.h>

void tim_init(void);

/* The zone, a POSIX TZ string, which a string that is not one leaves
 * UTC. */
void tim_set_tz(const char *tz);

/* Sets mtime to us, and moves the wall time's base with it. */
void tim_clock_set(uint64_t us);

#define TIM_DRIVER DRIVER(INIT(tim_init))

#endif /* _HOST_FPGA_SW_TIM_H_ */
