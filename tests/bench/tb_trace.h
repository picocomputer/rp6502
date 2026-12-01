/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _TESTS_BENCH_TB_TRACE_H_
#define _TESTS_BENCH_TB_TRACE_H_

/* The waves of a model, for a look on this machine. A tree configured with
 * -DRP6502_RTL_TRACE=ON builds every model with --trace-fst, and then
 * tb_trace(dut) after each eval() writes a step of the first model it is
 * given to the FST file that RP6502_RTL_TRACE names in the environment.
 * Built without it, tb_trace is nothing. */

#ifdef RP6502_RTL_TRACE

#include "verilated.h"
#include "verilated_fst_c.h"

#include <cstdint>
#include <cstdlib>

struct tb_trace_file
{
    VerilatedFstC *fst = nullptr;
    const void *dut = nullptr;
    uint64_t time = 0;
    ~tb_trace_file()
    {
        if (fst)
        {
            fst->close();
            delete fst;
        }
    }
};

template <typename Dut> static void tb_trace(Dut *dut)
{
    static tb_trace_file file;
    if (!file.dut)
    {
        const char *path = getenv("RP6502_RTL_TRACE");
        file.dut = dut;
        if (!path)
            return;
        Verilated::traceEverOn(true);
        file.fst = new VerilatedFstC;
        dut->trace(file.fst, 99);
        file.fst->open(path);
    }
    if (file.fst && file.dut == dut)
        file.fst->dump(file.time++);
}

#else

template <typename Dut> static inline void tb_trace(Dut *) {}

#endif /* RP6502_RTL_TRACE */

#endif /* _TESTS_BENCH_TB_TRACE_H_ */
