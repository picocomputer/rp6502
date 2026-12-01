/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_MISTER_SW_UART_H_
#define _HOST_MISTER_SW_UART_H_

/* The console's serial line: the core's UART, attached to the console as
 * its wire (core/com/manifold.h). */
void uart_init(void);

#define UART_MISTER_DRIVER DRIVER(INIT(uart_init))

#endif /* _HOST_MISTER_SW_UART_H_ */
