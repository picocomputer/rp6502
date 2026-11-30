/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_SOKOL_CREDITS_H_
#define _HOST_SOKOL_CREDITS_H_

/* The credits and third-party notices of the RP6502-EMU, the desktop
 * emulator: what rp6502-emu contains on Linux, Windows and macOS, and under
 * what licence. --credits prints them (cli/main.c) and the debugger's
 * Credits box shows them (dbg/dbgui.cc). Kept by hand: a new library,
 * vendored file or table from elsewhere comes with a line here.
 *
 * The title is separate so that --credits can print the version after it,
 * while the Credits box supplies its own title. The box does not wrap, so
 * no line is longer than 76 columns. */

static const char EMU_CREDITS_TITLE[] =
    "Picocomputer 6502 emulator - credits\n";

static const char EMU_CREDITS[] =
    "https://picocomputer.github.io/\n"
    "\n"
    "RP6502              Rumbledethumps    BSD-3-Clause\n"
    "floooh sokol, chips Andre Weissflog   Zlib\n"
    "FatFs               ChaN              LicenseRef-FatFs\n"
    "Dear ImGui          Omar Cornut       MIT\n"
    "cppdap              Google            Apache-2.0\n"
    "JSON for Modern C++ Niels Lohmann     MIT\n"
#if defined(_WIN32)
    "wingetopt           Todd C. Miller    ISC AND BSD-2-Clause\n"
#elif !defined(__APPLE__)
    "PipeWire            Wim Taymans       MIT\n"
#endif
#if defined(__GNUC__) && !defined(__clang__)
    "libgcc              GNU Project       GPL-3.0-or-later\n"
    "                                      WITH GCC-exception-3.1\n"
#elif defined(__clang__) && !defined(_MSC_VER)
    "compiler-rt         LLVM Project      Apache-2.0 WITH LLVM-exception\n"
#endif
    "\n"
    "With thanks to nukeykt (YM3812-LLE), Klaus Dormann (6502 functional\n"
    "tests) and Tom Harte (SingleStepTests).\n"
    "\n"
    "License texts: https://spdx.org/licenses/\n";

#endif /* _HOST_SOKOL_CREDITS_H_ */
