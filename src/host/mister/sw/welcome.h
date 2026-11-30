/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_MISTER_SW_WELCOME_H_
#define _HOST_MISTER_SW_WELCOME_H_

/* The title screen: drawn once when the firmware starts, with the cursor
 * hidden, and the cursor given back when the first program runs, since a
 * start does not reset the terminal. */
void welcome_init(void);
void welcome_run(void);

#define WELCOME_DRIVER DRIVER(INIT(welcome_init) RUN(welcome_run))

#endif /* _HOST_MISTER_SW_WELCOME_H_ */
