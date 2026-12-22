/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The start loop every FPGA host runs. What a host decides, its wakes
 * from a savestate and where a staged ROM is found, comes through
 * fpga_host.h. */

#include "fpga_host.h"
#include "host/fpga/sw/mmio.h"
#include "host/fpga/sw/proc.h"
#include "core/api/api.h"
#include "core/api/arg.h"
#include "core/api/proc.h"
#include "core/com/com.h"
#include "core/com/manifold.h"
#include "core/rom/rom.h"
#include "core/str/str.h"
#include "core/sys/sst.h"
#include "core/sys/sys.h"

#include <stdint.h>
#include <stdio.h>

/* The C library's stdout and stderr are the console. */
static int main_stdio_putc(char c, FILE *f)
{
    (void)f;
    /* A session's end, still waiting for the program's output, goes out
     * ahead of what the firmware prints. */
    com_end_now();
    return manifold_putchar((unsigned char)c);
}

static FILE main_stdio = FDEV_SETUP_STREAM(main_stdio_putc, NULL, NULL,
                                           _FDEV_SETUP_WRITE);
FILE *const stdout = &main_stdio;
FILE *const stderr = &main_stdio;

static uint8_t main_upd_seen;

/* A start of the staged ROM asked for and not yet made. The boot asks for
 * the first one. */
static bool main_restaging;

#define MAIN_SST(X)                                                     \
    X(SKIP, main_stdio)                                                 \
    X(SKIP, main_upd_seen, "the host's ROM requests, not the machine's")  \
    X(SKIP, main_restaging)
SST_TABLE(main, MAIN_SST)

/* Why the staged ROM did not start: a ROM that could not be had, as the
 * host stages it, or the loader's own reason for one it refused. */
static const char *main_refusal(int fd, api_errno err)
{
    if (fd >= 0)
        return rom_load_error();
    switch (err)
    {
    case API_ENOMEM:
        return S(STR_ERR_ROM_TOO_LARGE);
    default:
        return api_errno_str(err);
    }
}

/* A start of the staged ROM, which the LAUNCH walk may refuse as on every
 * machine. One that is refused says why in one '?' line on the console, as
 * a refused start does on every machine. With no ROM staged there is
 * nothing to refuse, and the host shows what it shows then. */
static void main_stage(void)
{
    rom_assets_reset();
    api_errno err;
    int fd = fpga_rom_adopt(&err);
    bool ok = fd >= 0 && rom_load_fd(fd);
    proc_restage();
    /* MMIO_ROM_LEN is cleared only after the load has succeeded or failed,
     * because tb_quiet in tests/bench/tb_quiet.h does not count a run with
     * an image as quiet until MMIO_ROM_LEN reads zero. */
    MMIO_ROM_LEN = 0;
    if (fd < 0 && err == API_ENOENT)
        return;
    const char *argv0 = arg_index(0);
    const char *why = ok ? sys_launch(argv0 ? argv0 : "") : main_refusal(fd, err);
    if (!why)
    {
        /* What was typed while no program ran is not for this one. */
        com_rx_clear();
        sys_run();
        return;
    }
    com_clean_line();
    com_printf("%s", why);
}

int main(void)
{
    sys_init();

    main_upd_seen = (uint8_t)MMIO_ROM_UPD;
    main_restaging = true;

    for (;;)
    {
        /* DROP is done in the fabric. EXIT holds the 6502 until
         * proc_exit has it in reset. */
        if (API_PENDING)
        {
            API_PENDING = 0;
            if (API_OP == 0xFF)
            {
                proc_exit((int16_t)API_AX);
                api_return_ax(0);
                api_set_regs_released();
            }
        }
        sys_task();

        /* The host asks for a start by loading a ROM, which changes
         * MMIO_ROM_UPD and MMIO_ROM_LEN. The host of a wake sets both as well,
         * so neither is acted on while a load is on its way, and a load
         * that lands marks both as handled. */
        bool wake = fpga_waking();
        /* A new ROM is being written over the old one's file. The bitstream
         * already holds the 6502; the program stops here and nothing
         * starts until the image has landed and MMIO_ROM_LEN says so. */
        bool coming = MMIO_ROM_STOP != 0;
        uint8_t upd = (uint8_t)MMIO_ROM_UPD;
        if (!wake && (MMIO_ROM_LEN != 0 || upd != main_upd_seen))
        {
            main_upd_seen = upd;
            main_restaging = true;
        }
        if ((main_restaging || coming) && !wake)
        {
            proc_cancel_launcher();
            sys_stop();
        }
        sys_commit();
        if (fpga_wake_task())
        {
            /* The wake's ROM is handled here, before the load is answered,
             * and not after it is made: a load that fails can print for
             * long enough that the host has loaded the next ROM by then. */
            main_upd_seen = (uint8_t)MMIO_ROM_UPD;
            MMIO_ROM_LEN = 0;
            main_restaging = false;
            fpga_wake_load();
            continue;
        }
        /* The start comes after sys_commit rather than from a stop hook,
         * because the stop hooks run only when a running machine is
         * stopped, so a start asked for while the machine is already
         * stopped would never be made. Nothing starts while a load is on
         * its way, because the load replaces the machine. */
        if (!sys_active() && !fpga_waking() && !coming && main_restaging)
        {
            main_restaging = false;
            main_stage();
        }
    }
}
