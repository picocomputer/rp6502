/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "host/host.h"
#include "osal/os.h"
#include "core/sys/debug_log.h"
#include "core/sys/random.h"
#include "machine.h"

#include <littlefs/lfs_util.h>
#include <pico/time.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void HOST_IN_RAM_FUNC host_log(int level, const char *category, const char *fmt, ...)
{
    static const char *const names[] = RP6502_LOG_LEVEL_NAMES;
    printf("%s %s: ", names[level], category);
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    size_t n = strlen(fmt);
    if (!n || fmt[n - 1] != '\n')
        putchar('\n');
}

uint64_t HOST_IN_RAM_FUNC host_clock_us(void)
{
    return time_us_64();
}

/* The chip draws every number itself, in place of the generator of
 * core/sys/random.c, because nothing here asks for a stream to repeat. */
uint32_t HOST_IN_RAM_FUNC sys_random(void)
{
    return os_random();
}

bool host_mac_keys(void)
{
    return false;
}

/* Each program's .sav is beside its ROM (osal/fat/save.h). */
const char *host_save_file(void)
{
    return NULL;
}



uint32_t host_crc32(uint32_t crc, const void *buf, size_t len)
{
    return ~lfs_crc(~crc, buf, len);
}
