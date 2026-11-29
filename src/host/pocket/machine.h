/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_MACHINE_H_
#define _HOST_MACHINE_H_

#include "host/fpga/sw/fpga_machine.h"

/* APF has four controller slots, and apf.c mounts at most one HID slot
 * for each of them. */
#define HID_MAX_SLOTS 4

/* This machine makes savestates, so its stdio rows keep their STD_SST
 * parts. */
#define RP6502_SST

#endif /* _HOST_MACHINE_H_ */
