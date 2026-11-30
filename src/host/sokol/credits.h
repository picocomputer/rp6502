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
 * The title is separate from the notices so that --credits can print the
 * version between the two, while the Credits box supplies its own title.
 * The box does not wrap, so no line is longer than 76 columns. */

static const char EMU_CREDITS_TITLE[] =
    "Picocomputer 6502 emulator - credits and third-party notices\n"
    "============================================================\n";

static const char EMU_CREDITS[] =
    "\n"
    "https://picocomputer.github.io/\n"
    "https://github.com/picocomputer/rp6502\n"
    "\n"
    "The emulator and its debugger (rp6502-emu)\n"
    "  RP6502 emulator          BSD-3     (c) 2026 Rumbledethumps\n"
    "  Pico scanvideo code      BSD-3     (c) 2020 Raspberry Pi (Trading) Ltd.\n"
    "    in mode 4 and the pixel formats\n"
    "  floooh/chips             zlib      (c) 2018 Andre Weissflog\n"
    "    the W65C02S and the 6522 VIA, and the debugger's windows\n"
    "  floooh/sokol             zlib      (c) 2018 Andre Weissflog\n"
    "    the window, graphics, input and debug text\n"
    "  FatFs                    FatFs     (c) 2025 ChaN\n"
    "    the SAVE: drive, also the source of the OEM code page tables\n"
    "  Dear ImGui               MIT       (c) 2014-2026 Omar Cornut\n"
    "    with stb_truetype, stb_rect_pack and stb_textedit by Sean\n"
    "    Barrett (MIT or public domain) and the ProggyClean font,\n"
    "    MIT, (c) 2004, 2005 Tristan Grimmer\n"
    "  cppdap                   Apache-2  (c) 2019-2020 Google LLC\n"
    "  JSON for Modern C++      MIT       (c) 2013-2019 Niels Lohmann\n"
    "    as cppdap's JSON backend\n"
#if defined(_WIN32)
    "  wingetopt                ISC       (c) 2002 Todd C. Miller\n"
    "                           BSD-2     (c) 2000 The NetBSD Foundation\n"
#elif !defined(__APPLE__)
    "  PipeWire SPA headers     MIT       (c) 2018 Wim Taymans and others\n"
    "    the inline parts of the PipeWire sound driver\n"
#endif
#if defined(__GNUC__) && !defined(__clang__)
    "  GCC runtime libraries    GPL-3 + GCC Runtime Library Exception\n"
    "                                     (c) Free Software Foundation, Inc.\n"
#elif defined(__clang__) && !defined(_MSC_VER)
    "  LLVM runtime libraries   Apache-2 + LLVM Exception\n"
    "                                     (c) the LLVM Project contributors\n"
#endif
    "\n"
    "With thanks to\n"
    "  nukeykt, for YM3812-LLE, which the OPL2 follows\n"
    "    https://github.com/nukeykt/YM3812-LLE\n"
    "  Klaus Dormann, for 6502_65C02_functional_tests\n"
    "    https://github.com/Klaus2m5/6502_65C02_functional_tests\n"
    "  Tom Harte and the SingleStepTests contributors, for 65x02\n"
    "    https://github.com/SingleStepTests/65x02\n"
    "  IBM, for the VGA typeface the fonts are based on\n"
    "\n"
    "------------------------------------------------------------\n"
    "BSD 3-Clause License  (applies to the BSD-3 components above)\n"
    "------------------------------------------------------------\n"
    "Redistribution and use in source and binary forms, with or without\n"
    "modification, are permitted provided that the following conditions are\n"
    "met:\n"
    "1. Redistributions of source code must retain the above copyright\n"
    "   notice, this list of conditions and the following disclaimer.\n"
    "2. Redistributions in binary form must reproduce the above copyright\n"
    "   notice, this list of conditions and the following disclaimer in the\n"
    "   documentation and/or other materials provided with the distribution.\n"
    "3. Neither the name of the copyright holder nor the names of its\n"
    "   contributors may be used to endorse or promote products derived from\n"
    "   this software without specific prior written permission.\n"
    "THIS SOFTWARE IS PROVIDED \"AS IS\" AND ANY EXPRESS OR IMPLIED WARRANTIES\n"
    "ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE\n"
    "LIABLE FOR ANY DAMAGES ARISING IN ANY WAY OUT OF THE USE OF THIS\n"
    "SOFTWARE.\n"
    "\n"
    "------------------------------------------------------------\n"
    "zlib License  (applies to floooh/chips and floooh/sokol)\n"
    "------------------------------------------------------------\n"
    "This software is provided 'as-is', without any express or implied\n"
    "warranty. Permission is granted to anyone to use this software for any\n"
    "purpose, including commercial applications, and to alter it and\n"
    "redistribute it freely, subject to the following restrictions: 1. The\n"
    "origin of this software must not be misrepresented. 2. Altered source\n"
    "versions must be plainly marked as such. 3. This notice may not be\n"
    "removed from any source distribution.\n"
    "\n"
    "------------------------------------------------------------\n"
    "FatFs License\n"
    "------------------------------------------------------------\n"
    "FatFs module is an open source software. Redistribution and use of FatFs\n"
    "in source and binary forms, with or without modification, are permitted\n"
    "provided that the following condition is met:\n"
    "1. Redistributions of source code must retain the above copyright\n"
    "   notice, this condition and the following disclaimer.\n"
    "This software is provided by the copyright holder and contributors \"AS\n"
    "IS\" and any warranties related to this software are DISCLAIMED. The\n"
    "copyright owner or contributors be NOT LIABLE for any damages caused by\n"
    "use of this software.\n"
    "\n"
    "------------------------------------------------------------\n"
    "MIT License  (applies to the MIT components above)\n"
    "------------------------------------------------------------\n"
    "Permission is hereby granted, free of charge, to any person obtaining a\n"
    "copy of this software and associated documentation files (the\n"
    "\"Software\"), to deal in the Software without restriction, including\n"
    "without limitation the rights to use, copy, modify, merge, publish,\n"
    "distribute, sublicense, and/or sell copies of the Software, and to\n"
    "permit persons to whom the Software is furnished to do so, subject to\n"
    "the following conditions:\n"
    "The above copyright notice and this permission notice shall be included\n"
    "in all copies or substantial portions of the Software.\n"
    "THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS\n"
    "OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF\n"
    "MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN\n"
    "NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,\n"
    "DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR\n"
    "OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE\n"
    "USE OR OTHER DEALINGS IN THE SOFTWARE.\n"
    "\n"
    "------------------------------------------------------------\n"
    "Apache License 2.0  (applies to cppdap"
#if defined(__clang__) && !defined(_MSC_VER)
    " and the LLVM runtime"
#endif
    ")\n"
    "------------------------------------------------------------\n"
    "Licensed under the Apache License, Version 2.0; full text at\n"
    "https://www.apache.org/licenses/LICENSE-2.0\n"
#if defined(__clang__) && !defined(_MSC_VER)
    "The LLVM runtime adds the LLVM Exception, full text at\n"
    "https://llvm.org/LICENSE.txt\n"
#endif
    "Distributed on an \"AS IS\" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY\n"
    "KIND.\n"
#if defined(_WIN32)
    "\n"
    "------------------------------------------------------------\n"
    "ISC License  (applies to wingetopt)\n"
    "------------------------------------------------------------\n"
    "Permission to use, copy, modify, and distribute this software for any\n"
    "purpose with or without fee is hereby granted, provided that the above\n"
    "copyright notice and this permission notice appear in all copies.\n"
    "THE SOFTWARE IS PROVIDED \"AS IS\" AND THE AUTHOR DISCLAIMS ALL\n"
    "WARRANTIES WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES\n"
    "OF MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE\n"
    "FOR ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY\n"
    "DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER\n"
    "IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING\n"
    "OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.\n"
    "Sponsored in part by the Defense Advanced Research Projects Agency\n"
    "(DARPA) and Air Force Research Laboratory, Air Force Materiel Command,\n"
    "USAF, under agreement number F39502-99-1-0512.\n"
    "\n"
    "------------------------------------------------------------\n"
    "BSD 2-Clause License  (applies to wingetopt)\n"
    "------------------------------------------------------------\n"
    "This code is derived from software contributed to The NetBSD Foundation\n"
    "by Dieter Baron and Thomas Klausner.\n"
    "Redistribution and use in source and binary forms, with or without\n"
    "modification, are permitted provided that the following conditions are\n"
    "met:\n"
    "1. Redistributions of source code must retain the above copyright\n"
    "   notice, this list of conditions and the following disclaimer.\n"
    "2. Redistributions in binary form must reproduce the above copyright\n"
    "   notice, this list of conditions and the following disclaimer in the\n"
    "   documentation and/or other materials provided with the distribution.\n"
    "THIS SOFTWARE IS PROVIDED BY THE NETBSD FOUNDATION, INC. AND\n"
    "CONTRIBUTORS \"AS IS\" AND ANY EXPRESS OR IMPLIED WARRANTIES ARE\n"
    "DISCLAIMED. IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS BE LIABLE\n"
    "FOR ANY DAMAGES ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE.\n"
#endif
#if defined(__GNUC__) && !defined(__clang__)
    "\n"
    "------------------------------------------------------------\n"
    "GNU GPL v3 + GCC Runtime Library Exception  (applies to the GCC runtime)\n"
    "------------------------------------------------------------\n"
    "The GCC runtime libraries are part of GCC, under the GNU General Public\n"
    "License version 3 with the GCC Runtime Library Exception; full texts at\n"
    "https://www.gnu.org/licenses/ (gpl-3.0.html, gcc-exception-3.1.html).\n"
#endif
    ;

#endif /* _HOST_SOKOL_CREDITS_H_ */
