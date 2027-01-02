/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The Disassembler window of the debug overlay (code.cc), for dbgui.cc.
 */

#ifndef _HOST_SOKOL_DBG_CODE_H_
#define _HOST_SOKOL_DBG_CODE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* One CPU cycle, with its pins: which instruction runs, and where one ran. */
void code_tick(uint64_t pins);

/* The window, between ImGui's NewFrame and Render, with the machine held. */
void code_draw(const char *title, bool *open);

/* The Execution History and Breakpoints windows. */
void code_history_draw(const char *title, bool *open);
void code_breakpoints_draw(const char *title, bool *open);

/* The Memory and Memory Segments windows (mem.cc), and a byte of RAM or XRAM
 * brought into view in Memory. */
void mem_draw(const char *title, bool *open);
void mem_segments_draw(const char *title, bool *open);
void mem_show(bool xram, uint16_t addr);

/* The Profiler window (prof.cc). */
void prof_draw(const char *title, bool *open);

/* The CPU, VIA and RIA windows (chipwin.cc). */
void chipwin_cpu_draw(const char *title, bool *open);
void chipwin_via_draw(const char *title, bool *open);
void chipwin_ria_draw(const char *title, bool *open);

/* The Memory Heatmap window (heat.cc), and one CPU cycle, with its pins, after
 * the RIA answered it: what ran, was read or was written there. */
void heat_draw(const char *title, bool *open);
void heat_tick(uint64_t pins);
void heat_xram_written(uint16_t addr, uint32_t n);

/* The Audio window (audio.cc). */
void audio_draw(const char *title, bool *open);

/* The instruction that a byte of RAM is part of, as the Disassembler has it:
 * where it begins and its bytes. False for data. */
bool code_op_at(uint16_t addr, uint16_t *start, uint32_t *size);

/* The source column of the Disassembler for the instruction at addr. */
void code_source_text(uint16_t addr, char *out, size_t size);

/* The Call Stack and Variables windows (vars.cc). */
void vars_stack_draw(const char *title, bool *open);
void vars_draw(const char *title, bool *open);

/* The Source window: a file of the program with the line that runs. */
void code_source_draw(const char *title, bool *open);

/* Whether the window had the focus when it was last drawn: the step keys are
 * its own then. */
bool code_focused(void);

/* The place that is chosen: a range of RAM or of XRAM that a click in any
 * window sets, and that every window that has it lights, apart from the mark
 * of the instruction that runs, and brings into view. from is the window that
 * was clicked, which stays where it is. */
enum
{
    SELECT_ANY,    /* every window shows it */
    SELECT_CODE,   /* the Disassembler was clicked */
    SELECT_SOURCE, /* Source */
    SELECT_MEMORY, /* Memory */
};
void select_set(int from, bool xram, uint16_t addr, uint32_t size);
bool select_has(bool xram, uint32_t addr, uint32_t size); /* it overlaps these bytes */
bool select_has_op(uint16_t addr);                        /* it overlaps the instruction there */
bool select_get(bool *xram, uint16_t *addr, uint32_t *size);              /* false when nothing is chosen */
unsigned select_serial(void);                             /* another number after each select_set */
int select_from(void);
unsigned select_color(void); /* of its rows, an ImU32 */

/* Chooses an address, from a window that has no place of its own for it. */
void code_show(uint16_t addr);

/* The file name of a path. */
const char *code_base_name(const char *path);

/* Where an address is in the program, in words: "$0205 main  src/main.c:12". */
void code_where(uint16_t addr, char *out, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* _HOST_SOKOL_DBG_CODE_H_ */
