/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * A reader of the .debug_frame that llvm-mos writes, which gives the registers of
 * the caller for every instruction of a function. The format is specified in
 * https://llvm-mos.org/wiki/DWARF_specification. A function has a hardware stack
 * at 0x0100 to 0x01FF and a soft stack, addressed through RS0, or through RS15
 * in a function with a variable-sized array.
 */

#ifndef _CORE_DAP_DWARF_FRAME_H_
#define _CORE_DAP_DWARF_FRAME_H_

#include "core/dap/overlay.h"
#include <stdbool.h>
#include <stdint.h>

typedef struct dwarf_frame dwarf_frame_t;

/* ov tells which overlay each frame is in, and stays with the caller. What is in
 * an overlay that is not loaded is not found. */
dwarf_frame_t *dwarf_frame_load(const elf_image *im, const overlays_t *ov);
void dwarf_frame_free(dwarf_frame_t *df);

/* The registers of one frame. */
typedef struct
{
    uint16_t pc; /* the next instruction it runs */
    uint16_t at; /* the instruction it is in: pc, or the JSR it called from */
    uint16_t s;
    uint16_t rs0;
    uint16_t rs15;
    bool rs0_ok; /* false when the value is not known */
    bool rs15_ok;
} dwarf_regs_t;

/* Changes regs from those of a frame to those of its caller. False, with regs
 * unchanged, when the ELF does not say how. */
bool dwarf_frame_step(const dwarf_frame_t *df, dwarf_regs_t *regs,
                      uint8_t (*readmem)(uint16_t addr));

/* True when an FDE covers pc, so dwarf_frame_step can leave the function there. */
bool dwarf_frame_has(const dwarf_frame_t *df, uint16_t pc);

#endif /* _CORE_DAP_DWARF_FRAME_H_ */
