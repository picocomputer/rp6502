/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_MISTER_SW_WELCOME_H_
#define _HOST_MISTER_SW_WELCOME_H_

/* The title screen: drawn on the first pass of the main loop when no
 * program has run and the slot holds no ROM, and cleared with a terminal
 * reset when the first program runs. */
void welcome_task(void);
void welcome_run(void);

#define WELCOME_DRIVER DRIVER(TASK_PUMPED(welcome_task) RUN(welcome_run))

#endif /* _HOST_MISTER_SW_WELCOME_H_ */
