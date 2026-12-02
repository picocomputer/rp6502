/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "osal/os.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

// The device rather than getrandom(), because <sys/random.h> arrived in glibc
// 2.25 and the libretro buildbot builds this core on Ubuntu Xenial, which has
// 2.23. Reading the device needs no version test and is what the Android layer
// beside this one already does.
uint32_t os_random(void)
{
    uint64_t s;
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd >= 0)
    {
        ssize_t got = read(fd, &s, sizeof s);
        close(fd);
        if (got == (ssize_t)sizeof s && s)
            return (uint32_t)(s ^ (s >> 32));
    }
    struct timespec mono = {0}, real = {0};
    clock_gettime(CLOCK_MONOTONIC, &mono);
    clock_gettime(CLOCK_REALTIME, &real);
    s = (uint64_t)mono.tv_nsec * 6364136223846793005ull +
        (uint64_t)real.tv_sec * 1442695040888963407ull +
        (uint64_t)real.tv_nsec + (uint64_t)(uintptr_t)&mono;
    return (uint32_t)(s ^ (s >> 32));
}

/* rp6502-emu in the XDG config directory: $XDG_CONFIG_HOME when it is set
 * and absolute, as the XDG Base Directory spec requires, else ~/.config. */
char *os_config_dir(void)
{
    static const char app[] = "/rp6502-emu";
    const char *base = getenv("XDG_CONFIG_HOME");
    const char *mid = "";
    if (!base || base[0] != '/')
    {
        base = getenv("HOME");
        mid = "/.config";
    }
    if (!base || !base[0])
        return NULL;
    size_t sz = strlen(base) + strlen(mid) + sizeof app;
    char *dir = malloc(sz);
    if (dir)
        snprintf(dir, sz, "%s%s%s", base, mid, app);
    return dir;
}

