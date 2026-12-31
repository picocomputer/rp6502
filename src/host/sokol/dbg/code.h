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

/* Brings an address into view. */
void code_show(uint16_t addr);

/* The file name of a path. */
const char *code_base_name(const char *path);

/* Where an address is in the program, in words: "$0205 main  src/main.c:12". */
void code_where(uint16_t addr, char *out, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* _HOST_SOKOL_DBG_CODE_H_ */
