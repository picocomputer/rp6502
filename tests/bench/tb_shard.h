/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _TESTS_BENCH_TB_SHARD_H_
#define _TESTS_BENCH_TB_SHARD_H_

/* An executable whose cases each want a process of their own runs as a few
 * ctest entries, its shards (rp6502_add_test's SHARDS). The entry of shard
 * I of N runs it with --shard=I/N, which takes every Nth case in utest's
 * order, from the Ith, and runs each in a new process of this executable,
 * one after another, as --filter=<case>. With --list-tests it names those
 * cases instead. Without --shard the executable is utest's as ever, so
 * --filter reruns any one case.
 *
 * main() hands a shard over before anything else, so the process that
 * starts the cases builds no model and boots nothing:
 *
 *     if (tb_shard(argc, argv))
 *         return tb_shard_run(argc, argv);
 *
 * TB_MAIN() is UTEST_MAIN() with that added. */

#include "utest.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C"
{
#endif

    bool tb_shard(int argc, const char *const argv[]);
    int tb_shard_run(int argc, const char *const argv[]);

#ifdef __cplusplus
}
#endif

#define TB_MAIN()                                    \
    UTEST_STATE();                                   \
    int main(int argc, const char *const argv[])     \
    {                                                \
        if (tb_shard(argc, argv))                    \
            return tb_shard_run(argc, argv);         \
        return utest_main(argc, argv);               \
    }

#endif /* _TESTS_BENCH_TB_SHARD_H_ */
