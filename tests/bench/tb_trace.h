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
 * The trace reads the model, so tb_trace_close(dut) closes it before that
 * model is deleted (tb_free in tb_machine.h), and a later model in the same
 * process is not traced. While RP6502_TRACE_HELD is in the environment,
 * which tb_fork.h's boot has, the trace waits, so a forked case's trace
 * starts at its fork. Built without it, both are nothing. */

#ifdef RP6502_RTL_TRACE

#include "verilated.h"
#include "verilated_fst_c.h"

#include <cstdint>
#include <cstdlib>

struct tb_trace_file
{
    VerilatedFstC *fst = nullptr;
    const void *dut = nullptr;
    bool taken = false;
    uint64_t time = 0;
    void close()
    {
        if (fst)
        {
            fst->close();
            delete fst;
            fst = nullptr;
        }
        dut = nullptr;
    }
    ~tb_trace_file() { close(); }
};

static inline tb_trace_file &tb_trace_state()
{
    static tb_trace_file file;
    return file;
}

template <typename Dut> static void tb_trace(Dut *dut)
{
    tb_trace_file &file = tb_trace_state();
    if (!file.taken)
    {
        if (getenv("RP6502_TRACE_HELD"))
            return;
        file.taken = true;
        const char *path = getenv("RP6502_RTL_TRACE");
        if (!path)
            return;
        file.dut = dut;
        Verilated::traceEverOn(true);
        file.fst = new VerilatedFstC;
        dut->trace(file.fst, 99);
        file.fst->open(path);
    }
    if (file.fst && file.dut == dut)
        file.fst->dump(file.time++);
}

template <typename Dut> static void tb_trace_close(Dut *dut)
{
    tb_trace_file &file = tb_trace_state();
    if (file.dut == dut)
        file.close();
}

#else

template <typename Dut> static inline void tb_trace(Dut *) {}
template <typename Dut> static inline void tb_trace_close(Dut *) {}

#endif /* RP6502_RTL_TRACE */

#endif /* _TESTS_BENCH_TB_TRACE_H_ */
