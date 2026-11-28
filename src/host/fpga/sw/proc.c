/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The process glue every FPGA host shares. Where a staged ROM's name comes
 * from, and where an exec's relative path resolves, are the host's, through
 * fpga_host.h. */

#include "fpga_host.h"
#include "host/fpga/sw/proc.h"
#include "host/fpga/sw/rom.h"

#include "core/api/api.h"
#include "core/api/arg.h"
#include "core/api/proc.h"
#include "core/sys/sys.h"

#include <stdio.h>

static char proc_argv0[API_PATH_MAX + 1];
static bool proc_exec_pending;

/* proc_exec_take loads what argv[0] names, so an exec on its way with no
 * argv[0] is refused. argv is the ARG row's, which loads before this one. */
static bool proc_exec_check(sst_cursor_t *c)
{
    if (proc_exec_pending && !arg_index(0))
        return sst_refuse(c, "an exec is on its way with no program");
    return true;
}

#define PROC_FPGA_SST(X)                                              \
    X(STR, proc_argv0, "the path a start by name staged")               \
    X(BOOL, proc_exec_pending)                                          \
    X(VALIDATE, proc_exec_check)
SST_TABLE(proc_fpga, PROC_FPGA_SST)

void proc_exec_drop(void)
{
    /* The stop an exec made did not end the chain, so it ends here. */
    if (proc_exec_pending)
    {
        proc_exec_pending = false;
        proc_chain_end();
    }
    proc_cancel_launcher();
}

/* No exec is on its way, so proc_exec_take starts nothing, and the chain is
 * empty. proc_argv0 is only saved, and proc_restage writes it before the
 * next start. What ends a chain in other drivers is their own reset's
 * job. */
void proc_reset(void)
{
    proc_exec_pending = false;
    proc_chain_reset();
}

void proc_restage(void)
{
    /* A start by name overrides an exec still on its way. */
    proc_exec_drop();
    arg_clear();
    proc_run();
    if (fpga_argv0(proc_argv0, sizeof proc_argv0))
        arg_append(proc_argv0);
    else
        proc_argv0[0] = 0;
}

void proc_exec_start(void)
{
    proc_exec_relaunch();
    sys_stop();
}

void proc_exec_relaunch(void)
{
    proc_exec_pending = true;
}

bool proc_exec_inflight(void)
{
    return proc_exec_pending;
}

/* An exec leaves argv[0] as the program wrote it, so it is made absolute
 * here, by fpga_exec_path, to record where the ROM was. A ':name' is left
 * as written, because it is not a path. The function is kept out of line
 * so that abs takes stack only during an exec, rather than in main's frame
 * for as long as the firmware runs. */
__attribute__((noinline)) static bool proc_argv0_absolute(void)
{
    const char *path = arg_index(0);
    if (path[0] == ':')
        return true;
    char abs[API_PATH_MAX + 1];
    return fpga_exec_path(path, abs, sizeof abs) && arg_replace(0, abs);
}

bool proc_exec_take(void)
{
    if (!proc_exec_pending)
        return false;
    proc_exec_pending = false;
    if (!proc_argv0_absolute())
    {
        proc_exec_failed();
        printf("argv does not fit for ROM '%s'\n", arg_index(0));
        return false;
    }
    const char *path = arg_index(0);
    if (!rom_load(path))
    {
        proc_exec_failed();
        printf("exec: no %s\n", path);
        return false;
    }
    return true;
}
