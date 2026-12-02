/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _TESTS_BENCH_TB_SPAWN_H_
#define _TESTS_BENCH_TB_SPAWN_H_

/* Runs argv[0], the path of a program, with argv, a list that ends with
 * NULL, and waits for it. Its output is this process's. Returns its exit
 * status, or -1 when it could not be started or did not exit. */

#ifdef __cplusplus
extern "C"
{
#endif

    int tb_spawn(const char *const argv[]);

#ifdef __cplusplus
}
#endif

#endif /* _TESTS_BENCH_TB_SPAWN_H_ */
