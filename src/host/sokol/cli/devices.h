/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef _HOST_SOKOL_CLI_DEVICES_H_
#define _HOST_SOKOL_CLI_DEVICES_H_

#include "host/sokol/app/evq.h"
#include "host/sokol/cli/expr.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* keyboard, gamepad, mouse and tablet of the script language, as they are, whoever uses
 * them. Like the other hosts, it raises the events of core/sys/event.h that a real
 * device would. */

/* For expr_host_t: false for another word. */
bool devices_word(value_pool_t *pool, const char *name, size_t len, value_t *out);
bool devices_set(value_pool_t *pool, const expr_part_t *part, const value_t *value, value_status_t *status);

/* The usage of a key with a name, or 0. */
uint8_t devices_key(const char *name, size_t len);

/* A program's xreg blanks the gamepads until the next report, so the other hosts
 * report theirs on every poll, and this does it for those that a script connected.
 * Before each frame. */
void devices_restate(void);

/* What the window's devices do goes through here first (evq_machine.h), to count how
 * far they went. True when it goes no further: while a script has gamepads, the
 * window's are not there. */
bool devices_tap(const evq_msg_t *m);

/* As at the start. */
void devices_reset(void);

#endif /* _HOST_SOKOL_CLI_DEVICES_H_ */
