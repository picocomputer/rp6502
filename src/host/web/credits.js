/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The license notices of what rp6502.js and rp6502.wasm contain, which a
 * page shows with ?credits (page.js). --pre-js puts this file in the scope
 * of each instance, before page.js.
 */

var credits = `Picocomputer 6502 web player - credits and third-party notices
==============================================================

The web player is rp6502.js, the page's half and Emscripten's runtime,
and rp6502.wasm, the emulator. These made them:

  RP6502 web player        BSD-3     (c) 2026 Rumbledethumps
  Pico scanvideo code      BSD-3     (c) 2020 Raspberry Pi (Trading) Ltd.
    in mode 4 and the pixel formats
  FatFs                    FatFs     (c) 2025 ChaN
    also the source of the OEM code page tables
  floooh/chips             zlib      (c) 2018 Andre Weissflog
    the W65C02 and the 6522
  floooh/sokol             zlib      (c) 2018 Andre Weissflog
    the window, input and WebGL 2 graphics
  Emscripten               MIT or University of Illinois/NCSA
                                     (c) 2010-2014 Emscripten authors
    its JavaScript runtime in rp6502.js and its system libraries
  musl libc                MIT       (c) 2005-2020 Rich Felker, et al.
    the C library, as Emscripten adapts it
  dlmalloc                 public domain (CC0)  Doug Lea
    the heap, as Emscripten adapts it
  compiler-rt              Apache-2 with LLVM Exceptions
                                     (c) the LLVM Project

With thanks
  The OPL2 follows nukeykt's YM3812-LLE, a gate-level model of the die;
  it is written from that model's behaviour and reproduces none of its
  code. The fonts are based on the IBM VGA typeface.

https://github.com/picocomputer/rp6502 is the complete source of the
web player, with the full text of its license in LICENSE.

https://picocomputer.github.io/

------------------------------------------------------------
BSD 3-Clause License  (applies to the BSD-3 components above)
------------------------------------------------------------
Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:
1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.
3. Neither the name of the copyright holder nor the names of its
   contributors may be used to endorse or promote products derived from
   this software without specific prior written permission.
THIS SOFTWARE IS PROVIDED "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
LIABLE FOR ANY DAMAGES ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE.

------------------------------------------------------------
FatFs License
------------------------------------------------------------
FatFs module is an open source software. Redistribution and use of FatFs
in source and binary forms, with or without modification, are permitted
provided that the following condition is met:
1. Redistributions of source code must retain the above copyright
   notice, this condition and the following disclaimer.
This software is provided by the copyright holder and contributors "AS
IS" and any warranties related to this software are DISCLAIMED. The
copyright owner or contributors be NOT LIABLE for any damages caused by
use of this software.

------------------------------------------------------------
zlib License  (applies to floooh/chips and floooh/sokol)
------------------------------------------------------------
This software is provided 'as-is', without any express or implied
warranty. Permission is granted to anyone to use this software for any
purpose, including commercial applications, and to alter it and
redistribute it freely, subject to the following restrictions: 1. The
origin of this software must not be misrepresented. 2. Altered source
versions must be plainly marked as such. 3. This notice may not be
removed from any source distribution.

------------------------------------------------------------
MIT License  (applies to Emscripten and musl libc)
------------------------------------------------------------
Permission is hereby granted, free of charge, to any person obtaining a
copy of this software and associated documentation files (the
"Software"), to deal in the Software without restriction, including
without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to
the following conditions:
The above copyright notice and this permission notice shall be included
in all copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN
NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE
USE OR OTHER DEALINGS IN THE SOFTWARE.

------------------------------------------------------------
Apache License 2.0 with LLVM Exceptions  (applies to compiler-rt)
------------------------------------------------------------
Licensed under the Apache License, Version 2.0 with LLVM Exceptions; full
text at https://llvm.org/LICENSE.txt
Distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
KIND.
`;
