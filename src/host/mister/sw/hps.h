/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_MISTER_SW_HPS_H_
#define _HOST_MISTER_SW_HPS_H_

/* The keyboard, the mouse and the joysticks Main sends through hps_io, to
 * the HID drivers (sw/bridge.h has the registers). */
void hps_init(void);
void hps_task(void);

/* The joysticks are told again, after a driver's XRAM block is mapped. */
void hps_refresh(void);

#define HPS_DRIVER DRIVER(INIT(hps_init) TASK_PUMPED(hps_task))

#endif /* _HOST_MISTER_SW_HPS_H_ */
