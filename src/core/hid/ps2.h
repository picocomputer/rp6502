/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _CORE_HID_PS2_H_
#define _CORE_HID_PS2_H_

#include <stdint.h>

/* A key of a PS/2 keyboard in scan code set 2, as MiSTer's hps_io has it in
 * ps2_key: the make code in bits 7:0 and bit 8 for one that comes after
 * E0. Print Screen is E0 7C and Pause E0 77, the two hps_io makes of their
 * longer sequences. */
#define PS2_E0 0x100u

/* The key's HID usage (page 7), or 0 for a code that is no key. */
uint8_t ps2_set2_usage(uint16_t key);

#endif /* _CORE_HID_PS2_H_ */
