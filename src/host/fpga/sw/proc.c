/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The process glue every FPGA host shares. An FPGA host plays the one ROM
 * its host staged and has no exec (fpga_machine.h), so the only start is
 * a start of the staged ROM, whose name comes from the host through
 * fpga_host.h. */

#include "fpga_host.h"
#include "host/fpga/sw/proc.h"

#include "core/api/api.h"
#include "core/api/arg.h"
#include "core/api/proc.h"

void proc_restage(void)
{
    char argv0[API_PATH_MAX + 1];
    proc_cancel_launcher();
    arg_clear();
    proc_run();
    if (fpga_argv0(argv0, sizeof argv0))
        arg_append(argv0);
}
