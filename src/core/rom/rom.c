/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The loader of the emulators and the FPGA hosts: it reads the
 * records of a .rp6502 with pump.c's pump and hands each one to the
 * machine's rom_deposit, which lands it where the 6502 runs.
 */

#include "osal/fs.h"
#include "core/rom/rom.h"
#include "core/sys/buf1k.h"
#include "core/str/str.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

/* The console message for the reason that the last rom_load failed. */
static const char *rom_error;

#define ROM_SST(X) X(SKIP, rom_error, "read right after the load that sets it")
SST_TABLE(rom, ROM_SST)

const char *rom_load_error(void)
{
    return rom_error;
}

bool rom_load(const char *path)
{
    rom_assets_reset();
    api_errno err;
    /* An installed ":name" is opened as its host file here, because
     * fs_rom_open on these hosts has no list of installed ROMs. */
    int fd = rom_alias_open(path, &err);
    if (fd < 0)
    {
        rom_error = api_errno_str(err);
        return false;
    }
    return rom_load_fd(fd);
}

bool rom_load_fd(int fd)
{
    api_errno err;
    rom_pump_t pump;
    if (!rom_pump_open_fd(&pump, fd, &err))
    {
        rom_error = api_errno_str(err);
        return false;
    }
    rom_record_t rec;
    rom_pump_result r;
    while ((r = rom_pump_next(&pump, &rec, &err)) != ROM_PUMP_EOF)
    {
        if (r == ROM_PUMP_SKIP)
            continue;
        if (r == ROM_PUMP_ERROR)
        {
            rom_error = api_errno_str(err);
            rom_pump_close(&pump);
            return false;
        }
        rom_deposit(&rec, buf1k);
    }
    if (!rom_pump_complete(&pump))
    {
        rom_error = S(STR_ERR_ROM_NO_RESET_VECTOR);
        rom_pump_close(&pump);
        return false;
    }
    rom_asset_adopt(pump.fd, pump.assets_start);
    return true;
}
