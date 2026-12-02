/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _TESTS_BENCH_TB_FORK_H_
#define _TESTS_BENCH_TB_FORK_H_

/* A machine executable boots its machine once and runs each case in a child
 * forked from it. A child is an exact copy of the booted machine, the model
 * and the bench in C++ alike, so nothing is saved or restored, and what a
 * case does to its copy, a card image it writes among it, no other case
 * sees. The models are single-threaded, and the context is held to one
 * thread, so it makes no pool of workers that a fork would leave behind.
 *
 * main() is TB_FORK_MAIN(boot): boot() brings the machine up to where the
 * cases start from and returns whether it got there. A case whose subject
 * is the boot itself powers its own machine on in its child.
 *
 * --filter=<case> runs one case, as utest's does, and --jobs=<n> runs up to
 * n children at a time (rp6502_add_test's JOBS). A child's output is shown
 * whole once it ends. With a trace (tb_trace.h), the boot is not traced and
 * each child traces its case from the fork, so a trace is of one case run
 * with --filter. */

#include "utest.h"

int tb_fork_main(int argc, const char *const argv[], bool (*boot)(void));

#define TB_FORK_MAIN(boot)                                       \
    UTEST_STATE();                                               \
    int main(int argc, const char *const argv[])                 \
    {                                                            \
        Verilated::commandArgs(argc, const_cast<char **>(argv)); \
        Verilated::defaultContextp()->threads(1);                \
        return tb_fork_main(argc, argv, boot);                   \
    }

#endif /* _TESTS_BENCH_TB_FORK_H_ */
