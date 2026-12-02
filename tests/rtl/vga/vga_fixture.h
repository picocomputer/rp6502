/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _TESTS_RTL_VGA_FIXTURE_H_
#define _TESTS_RTL_VGA_FIXTURE_H_

/* A corpus fixture on the emulator, whose C renderer is tb_vga's oracle,
 * and the state the FPGA firmware leaves in vga.sv for the same picture. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    void vga_fixture_init(void);

    /* Boots rom and draws until two frames in a row agree. The frame, w by
     * h, is the C renderer's, valid until the next call. */
    const uint32_t *vga_fixture_boot(const char *rom, int w, int h);

    /* XRAM as the settled machine has it. */
    const uint8_t *vga_fixture_xram(void);

    /* Each word the firmware writes to vga.sv's window for that state, by
     * its address in the window, the scanline table's every word among
     * them, so nothing of the fixture before is left. */
    void vga_fixture_window(void (*put)(uint32_t addr, uint32_t word));

#ifdef __cplusplus
}
#endif

#endif /* _TESTS_RTL_VGA_FIXTURE_H_ */
