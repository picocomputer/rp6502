/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "tb_spawn.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#else
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;
#endif

#ifdef _WIN32

/* _spawnv joins the arguments into a command line as they are, so one
 * with a space or a quote is quoted as the C runtime splits it again. */
static char *tb_spawn_quote(const char *arg)
{
    if (*arg && !strpbrk(arg, " \t\""))
        return _strdup(arg);
    char *q = malloc(2 * strlen(arg) + 3);
    char *o = q;
    *o++ = '"';
    for (const char *s = arg;; s++)
    {
        size_t slashes = 0;
        while (*s == '\\')
            slashes++, s++;
        if (!*s || *s == '"')
        {
            /* Backslashes before a quote, ours or the closing one, are
             * doubled; the quote itself is escaped. */
            for (size_t i = 0; i < 2 * slashes; i++)
                *o++ = '\\';
            if (!*s)
                break;
            *o++ = '\\';
            *o++ = '"';
        }
        else
        {
            for (size_t i = 0; i < slashes; i++)
                *o++ = '\\';
            *o++ = *s;
        }
    }
    *o++ = '"';
    *o = '\0';
    return q;
}

int tb_spawn(const char *const argv[])
{
    size_t n = 0;
    while (argv[n])
        n++;
    char **quoted = calloc(n + 1, sizeof *quoted);
    for (size_t i = 0; i < n; i++)
        quoted[i] = tb_spawn_quote(argv[i]);
    fflush(stdout);
    fflush(stderr);
    intptr_t rc = _spawnv(_P_WAIT, argv[0], (const char *const *)quoted);
    for (size_t i = 0; i < n; i++)
        free(quoted[i]);
    free(quoted);
    if (rc < 0)
        printf("tb_spawn: could not start %s\n", argv[0]);
    return rc < 0 ? -1 : (int)rc;
}

#else

int tb_spawn(const char *const argv[])
{
    pid_t pid;
    int status;
    fflush(stdout);
    fflush(stderr);
    if (posix_spawn(&pid, argv[0], NULL, NULL, (char *const *)argv, environ))
    {
        printf("tb_spawn: could not start %s\n", argv[0]);
        return -1;
    }
    if (waitpid(pid, &status, 0) != pid)
        return -1;
    if (WIFSIGNALED(status))
    {
        printf("tb_spawn: %s ended on signal %d\n", argv[0],
               WTERMSIG(status));
        return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

#endif
