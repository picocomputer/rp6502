/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "tb_shard.h"
#include "tb_spawn.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <unistd.h>
#endif

#define TB_SHARD_ARG "--shard="

bool tb_shard(int argc, const char *const argv[])
{
    for (int i = 1; i < argc; i++)
        if (!strncmp(argv[i], TB_SHARD_ARG, strlen(TB_SHARD_ARG)))
            return true;
    return false;
}

/* This executable's path, to start it again. */
static bool tb_shard_self(char *path, size_t size)
{
#if defined(_WIN32)
    DWORD n = GetModuleFileNameA(NULL, path, (DWORD)size);
    return n > 0 && n < size;
#elif defined(__APPLE__)
    uint32_t n = (uint32_t)size;
    return _NSGetExecutablePath(path, &n) == 0;
#else
    ssize_t n = readlink("/proc/self/exe", path, size - 1);
    if (n <= 0)
        return false;
    path[n] = '\0';
    return true;
#endif
}

int tb_shard_run(int argc, const char *const argv[])
{
    unsigned shard = 0, shards = 0;
    bool list = false;
    for (int i = 1; i < argc; i++)
    {
        if (!strncmp(argv[i], TB_SHARD_ARG, strlen(TB_SHARD_ARG))
            && sscanf(argv[i] + strlen(TB_SHARD_ARG), "%u/%u", &shard,
                      &shards)
                   != 2)
            shards = 0;
        if (!strcmp(argv[i], "--list-tests"))
            list = true;
    }
    if (!shards || !shard || shard > shards)
    {
        printf("[  SHARD   ] --shard=I/N wants 1 <= I <= N\n");
        return 1;
    }

    /* A case runs as this executable with --filter=<case> and the other
     * arguments it was given, but --shard. */
    static char self[4096];
    char filter[512];
    const char **child = calloc((size_t)argc + 2, sizeof *child);
    int n = 0;
    child[n++] = self;
    child[n++] = filter;
    for (int i = 1; i < argc; i++)
        if (strncmp(argv[i], TB_SHARD_ARG, strlen(TB_SHARD_ARG)))
            child[n++] = argv[i];
    child[n] = NULL;
    if (!list && !tb_shard_self(self, sizeof self))
    {
        printf("[  SHARD   ] cannot find this executable's path\n");
        free(child);
        return 1;
    }

    utest_sort_tests();
    size_t ran = 0, failed = 0;
    for (size_t i = shard - 1; i < utest_state.tests_length; i += shards)
    {
        const char *name = utest_state.tests[i].name;
        ran++;
        if (list)
        {
            printf("%s\n", name);
            continue;
        }
        snprintf(filter, sizeof filter, "--filter=%s", name);
        if (tb_spawn(child))
        {
            failed++;
            printf("[  SHARD   ] FAILED %s\n", name);
        }
    }
    free(child);
    if (list)
        return 0;
    printf("[  SHARD   ] %u of %u: %zu cases, %zu failed\n", shard, shards,
           ran, failed);
    return ran && !failed ? 0 : 1;
}
