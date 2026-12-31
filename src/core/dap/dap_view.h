/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The call stack and the variables as the debug adapter shows them to an
 * editor, for the debug overlay's own windows. In dap.cpp, so the two never
 * differ. Call with the machine held.
 */

#ifndef _CORE_DAP_DAP_VIEW_H_
#define _CORE_DAP_DAP_VIEW_H_

#include <cstdint>
#include <string>
#include <vector>

struct dap_view_frame
{
    uint16_t at; /* the instruction it is in: where it stopped, or the JSR it called from */
};

struct dap_view_var
{
    std::string name, value, type;
    int parts;     /* for dap_view_parts; -1 when it has none */
    bool has_addr; /* it is in memory, at addr */
    bool xram;     /* and that memory is XRAM */
    uint16_t addr;
    uint32_t size; /* its bytes; 0 when they are not known */
};

/* Forgets the parts numbers that were given out. The overlay calls it once a
 * frame, before it asks for anything. */
void dap_view_begin(void);

/* The frames of the stopped program, innermost first. */
std::vector<dap_view_frame> dap_view_frames(void);

/* The variables of a frame, by its index in dap_view_frames, and the globals. */
std::vector<dap_view_var> dap_view_locals(size_t frame);
std::vector<dap_view_var> dap_view_globals(void);

/* The members, the elements or the target of one that has parts. */
std::vector<dap_view_var> dap_view_parts(int parts);

/* Runs the stopped program until the function it is in returns. */
void dap_view_step_out(void);

#endif /* _CORE_DAP_DAP_VIEW_H_ */
