/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "tb_fork.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

#define TB_FORK_JOBS "--jobs="
#define TB_FORK_FILTER "--filter="

/* tb_trace.h holds a trace back while this is in the environment. */
#define TB_FORK_HELD "RP6502_TRACE_HELD"

/* In the child: runs case i as utest does and exits with its result. Its
 * output goes to out, which the parent shows when it ends. */
[[noreturn]] static void tb_fork_child(size_t i, FILE *out)
{
#ifdef __linux__
    /* A parent stopped by ctest's timeout takes its children with it. */
    prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
    fflush(stdout);
    fflush(stderr);
    dup2(fileno(out), STDOUT_FILENO);
    dup2(fileno(out), STDERR_FILENO);
    unsetenv(TB_FORK_HELD);
    const utest_test_state_s &t = utest_state.tests[i];
    printf("[ RUN      ] %s\n", t.name);
    fflush(stdout);
    auto t0 = std::chrono::steady_clock::now();
    int result = UTEST_TEST_PASSED;
    t.func(&result, t.index);
    double s = std::chrono::duration<double>(std::chrono::steady_clock::now()
                                             - t0)
                   .count();
    if (result == UTEST_TEST_FAILURE)
        printf("[  FAILED  ] %s (%.1f s)\n", t.name, s);
    else if (result == UTEST_TEST_SKIPPED)
        printf("[  SKIPPED ] %s (%.1f s)\n", t.name, s);
    else
        printf("[       OK ] %s (%.1f s)\n", t.name, s);
    /* exit, not _exit: a trace closes in its destructor. */
    exit(result == UTEST_TEST_FAILURE ? 1 : 0);
}

int tb_fork_main(int argc, const char *const argv[], bool (*boot)(void))
{
    const char *filter = nullptr;
    long jobs = 1;
    for (int i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "--list-tests") || !strcmp(argv[i], "--help"))
            return utest_main(argc, argv);
        if (!strncmp(argv[i], TB_FORK_FILTER, strlen(TB_FORK_FILTER)))
            filter = argv[i] + strlen(TB_FORK_FILTER);
        else if (!strncmp(argv[i], TB_FORK_JOBS, strlen(TB_FORK_JOBS)))
            jobs = strtol(argv[i] + strlen(TB_FORK_JOBS), nullptr, 10);
    }
    if (jobs < 1)
        jobs = 1;

    utest_sort_tests();
    std::vector<size_t> cases;
    for (size_t i = 0; i < utest_state.tests_length; i++)
        if (!utest_should_filter_test(filter, utest_state.tests[i].name))
            cases.push_back(i);
    if (cases.empty())
    {
        printf("[  FORK    ] no case is named %s\n", filter ? filter : "");
        return 1;
    }

    auto t0 = std::chrono::steady_clock::now();
    if (getenv("RP6502_RTL_TRACE"))
        setenv(TB_FORK_HELD, "1", 1);
    bool up = boot();
    double boot_s = std::chrono::duration<double>(
                        std::chrono::steady_clock::now() - t0)
                        .count();
    if (!up)
    {
        printf("[  FORK    ] the boot failed (%.1f s)\n", boot_s);
        return 1;
    }
    printf("[  FORK    ] booted in %.1f s; %zu cases, %ld at a time\n",
           boot_s, cases.size(), jobs);
    fflush(stdout);

    std::map<pid_t, std::pair<size_t, FILE *>> running;
    std::vector<std::string> failed;
    size_t next = 0;
    while (next < cases.size() || !running.empty())
    {
        if (next < cases.size() && (long)running.size() < jobs)
        {
            size_t i = cases[next++];
            FILE *out = tmpfile();
            if (!out)
            {
                perror("tmpfile");
                return 1;
            }
            fflush(stdout);
            fflush(stderr);
            pid_t pid = fork();
            if (pid < 0)
            {
                perror("fork");
                return 1;
            }
            if (pid == 0)
                tb_fork_child(i, out);
            running[pid] = {i, out};
            continue;
        }
        int status;
        pid_t pid = wait(&status);
        if (pid < 0)
        {
            perror("wait");
            return 1;
        }
        auto it = running.find(pid);
        if (it == running.end())
            continue;
        const char *name = utest_state.tests[it->second.first].name;
        FILE *out = it->second.second;
        rewind(out);
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, out)) > 0)
            fwrite(buf, 1, n, stdout);
        fclose(out);
        if (WIFSIGNALED(status))
            printf("[  FAILED  ] %s: signal %d\n", name, WTERMSIG(status));
        if (!WIFEXITED(status) || WEXITSTATUS(status))
            failed.push_back(name);
        fflush(stdout);
        running.erase(it);
    }

    double s = std::chrono::duration<double>(std::chrono::steady_clock::now()
                                             - t0)
                   .count();
    printf("[  FORK    ] %zu cases, %zu failed (%.1f s)\n", cases.size(),
           failed.size(), s);
    for (const std::string &name : failed)
        printf("[  FAILED  ] %s\n", name.c_str());
    return failed.empty() ? 0 : 1;
}
