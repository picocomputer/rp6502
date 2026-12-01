/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * What the machine's worker gives osal/emscripten/sav.c (page.js): the
 * page's settings, and a store of sectors with no database under it. The
 * test sets settings.db and makes the store again for each case.
 */

Module.rp6502 = {settings: {db: ''}, sav: savSectors()};
