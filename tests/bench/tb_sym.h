/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _TESTS_BENCH_TB_SYM_H_
#define _TESTS_BENCH_TB_SYM_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The value of <name> in the ELF file that rp6asm.py writes beside the ROM
 * <rom>: a label's address, a constant, or the address of a member, player.pos.x.
 * The two are made together at build time, so a missing file or name is a broken
 * build and ends the executable. A test that calls it links rp6502_bench_sym. */
uint32_t tb_sym(const char *rom, const char *name);

#ifdef __cplusplus
}
#endif

#endif /* _TESTS_BENCH_TB_SYM_H_ */
