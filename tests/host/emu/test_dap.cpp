/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The debug adapter with a client: each case starts a machine that dap.cpp
 * serves, and debugs routines.asm on it.
 */

#include "utest.h"

#include "dap/io.h"
#include "dap/protocol.h"
#include "dap/session.h"

extern "C"
{
#include "core/dap/dap.h"
#include "core/dap/dbg.h"
#include "core/sys/sys.h"
#include "core/vga/vga_emu.h"
#define CHIPS_UTIL_IMPL
#include "chips/util/w65c02dasm.h" /* for dap.cpp */
}

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

UTEST_MAIN()

namespace dap
{
struct TestLaunchRequest : public LaunchRequest
{
    optional<string> program;
};
DAP_DECLARE_STRUCT_TYPEINFO(TestLaunchRequest);
DAP_IMPLEMENT_STRUCT_TYPEINFO_EXT(TestLaunchRequest, LaunchRequest, "launch",
                                  DAP_FIELD(program, "program"));
} // namespace dap

namespace
{

std::mutex machine;

[[noreturn]] void serve(int in, int out)
{
    dup2(in, STDIN_FILENO);
    dup2(out, STDOUT_FILENO);
    sys_init();
    dbg_set_active(true);
    dap_set_host([]() { machine.lock(); }, []() { machine.unlock(); }, []() {});
    dap_start();
    while (!dap_quit_requested())
    {
        {
            std::lock_guard<std::mutex> lk(machine);
            dap_pump();
            vga_run_frame();
        }
        dap_send();
        usleep(500);
    }
    _exit(0);
}

/* The line of routines.asm that begins so. */
int line_of(const std::string &text)
{
    std::ifstream file(TEST_ASM);
    std::string line;
    for (int n = 1; std::getline(file, line); n++)
        if (line.compare(0, text.size(), text) == 0)
            return n;
    return 0;
}

/* What the machine sends. That of dap::file never ends. */
class Replies : public dap::Reader
{
public:
    explicit Replies(int fd) : fd(fd) {}
    ~Replies() { ::close(fd); }
    bool isOpen() override { return open; }
    void close() override { open = false; }
    size_t read(void *buffer, size_t n) override
    {
        size_t got = 0;
        while (open && got < n)
        {
            ssize_t more = ::read(fd, (char *)buffer + got, n - got);
            if (more > 0)
                got += (size_t)more;
            else
                open = false;
        }
        return got;
    }

private:
    int fd;
    std::atomic<bool> open{true};
};

struct Client
{
    pid_t pid;
    std::unique_ptr<dap::Session> session = dap::Session::create();
    std::mutex mutex;
    std::condition_variable came;
    std::deque<dap::StoppedEvent> stops;
    std::string console;

    Client()
    {
        int down[2], up[2];
        if (pipe(down) || pipe(up))
            abort();
        fflush(stdout);
        pid = fork();
        if (!pid)
        {
            close(down[1]);
            close(up[0]);
            serve(down[0], up[1]);
        }
        close(down[0]);
        close(up[1]);
        session->registerHandler([this](const dap::StoppedEvent &ev) {
            std::lock_guard<std::mutex> lk(mutex);
            stops.push_back(ev);
            came.notify_all();
        });
        session->registerHandler([this](const dap::OutputEvent &ev) {
            std::lock_guard<std::mutex> lk(mutex);
            if (ev.category.value("") == "console")
                console += ev.output;
        });
        session->registerHandler([](const dap::InitializedEvent &) {});
        session->bind(std::make_shared<Replies>(up[0]), dap::file(fdopen(down[1], "wb")));
        dap::InitializeRequest init;
        init.adapterID = "test";
        send(init);
        dap::TestLaunchRequest launch;
        launch.program = TEST_FIXTURE;
        send(launch);
    }
    ~Client()
    {
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
        session.reset();
    }

    template <typename T>
    typename T::Response send(const T &request)
    {
        auto got = session->send(request).get();
        if (got.error)
            printf("%s\n", got.error.message.c_str());
        return got.response;
    }
    /* The next stop. Its reason is empty when none comes. */
    dap::StoppedEvent stop()
    {
        std::unique_lock<std::mutex> lk(mutex);
        if (!came.wait_for(lk, std::chrono::seconds(10), [this]() { return !stops.empty(); }))
            return dap::StoppedEvent();
        dap::StoppedEvent ev = stops.front();
        stops.pop_front();
        return ev;
    }
    void configured() { send(dap::ConfigurationDoneRequest()); }
    void go() { send(dap::ContinueRequest()); }
    void pause() { send(dap::PauseRequest()); }
    dap::StoppedEvent next()
    {
        go();
        return stop();
    }
    dap::Breakpoint at(const std::string &line, const std::string &condition = "",
                       const std::string &hits = "")
    {
        dap::SetBreakpointsRequest r;
        r.source.path = TEST_ASM;
        dap::SourceBreakpoint bp;
        bp.line = line_of(line);
        if (!condition.empty())
            bp.condition = condition;
        if (!hits.empty())
            bp.hitCondition = hits;
        r.breakpoints = dap::array<dap::SourceBreakpoint>{bp};
        return send(r).breakpoints.at(0);
    }
    dap::Breakpoint on_write(const std::string &name, const std::string &condition)
    {
        dap::DataBreakpointInfoRequest info;
        info.name = name;
        dap::DataBreakpoint bp;
        bp.dataId = send(info).dataId.get<dap::string>();
        bp.accessType = "write";
        bp.condition = condition;
        dap::SetDataBreakpointsRequest r;
        r.breakpoints.push_back(bp);
        return send(r).breakpoints.at(0);
    }
    std::string value(const std::string &expression)
    {
        dap::EvaluateRequest r;
        r.expression = expression;
        return send(r).result;
    }
};

} // namespace

#define ASSERT_TEXT(want, got)                       \
    do                                               \
    {                                                \
        const std::string wanted = want, was = got;  \
        ASSERT_STREQ(wanted.c_str(), was.c_str());   \
    } while (0)

UTEST(dap, a_condition_with_an_error_stops_and_says_why_once)
{
    Client c;
    const std::string why = "condition \"nope == 1\": unknown name 'nope'";
    const std::string where = "routines.asm:" + std::to_string(line_of("main:")) + ": ";
    ASSERT_TRUE(c.at("main:", "nope == 1").verified);
    c.configured();
    for (int i = 0; i < 2; i++)
    {
        dap::StoppedEvent ev = c.stop();
        ASSERT_TEXT("breakpoint", ev.reason);
        ASSERT_TEXT(why, ev.description.value(""));
        c.go();
    }
    c.stop();
    ASSERT_TEXT(where + why + "\n", c.console);

    c.at("main:", "draw == 1");
    ASSERT_TEXT("condition \"draw == 1\": castle is not loaded",
                 c.next().description.value(""));

    c.at("main:", "turns == 9");
    ASSERT_TEXT("", c.next().description.value(""));
    ASSERT_TEXT("9 (0x9)", c.value("turns + 0"));
}

UTEST(dap, what_cannot_be_read_is_unverified)
{
    Client c;
    ASSERT_TRUE(c.at("main:", "*(turns.low[0] + &nope) == 1").verified);
    dap::Breakpoint bp = c.at("main:", "turns ==");
    ASSERT_FALSE(bp.verified);
    ASSERT_TEXT("condition \"turns ==\": a value is missing at the end",
                 bp.message.value(""));
    c.configured();
    ASSERT_TEXT(bp.message.value(""), c.stop().description.value(""));

    bp = c.at("main:", "", "often");
    ASSERT_FALSE(bp.verified);
    ASSERT_TEXT("hit count \"often\" is not a number", bp.message.value(""));
    ASSERT_TEXT(bp.message.value(""), c.next().description.value(""));
    ASSERT_TRUE(c.at("main:", "", ">= 2 ").verified);
}

UTEST(dap, a_data_breakpoint_has_a_condition)
{
    Client c;
    c.at("main:");
    c.configured();
    c.stop();
    c.at("both:");
    ASSERT_TRUE(c.on_write("turns", "turns == 5").verified);
    ASSERT_TEXT("data breakpoint", c.next().reason);
    ASSERT_TEXT("5 (0x5)", c.value("turns + 0"));
    c.on_write("turns", "nope");
    dap::StoppedEvent ev = c.next();
    ASSERT_TEXT("data breakpoint", ev.reason);
    ASSERT_TEXT("condition \"nope\": unknown name 'nope'", ev.description.value(""));
    ASSERT_TEXT("6 (0x6)", c.value("turns + 0"));
}

UTEST(dap, a_function_breakpoint_has_a_condition)
{
    Client c;
    c.at("main:");
    c.configured();
    c.stop();
    dap::SetFunctionBreakpointsRequest r;
    dap::FunctionBreakpoint bp;
    bp.name = "both";
    bp.condition = "nope";
    r.breakpoints.push_back(bp);
    ASSERT_TRUE(c.send(r).breakpoints.at(0).verified);
    dap::SetExpressionRequest goes;
    goes.expression = "goes";
    goes.value = "1";
    c.send(goes);
    c.at("recurse:");
    ASSERT_TEXT("condition \"nope\": unknown name 'nope'", c.next().description.value(""));
}

UTEST(dap, a_pause_of_a_stopped_program_is_dropped)
{
    Client c;
    c.at("main:");
    c.configured();
    c.stop();
    c.pause();
    ASSERT_TEXT("breakpoint", c.next().reason);
    ASSERT_TEXT("1 (0x1)", c.value("turns + 0"));
    c.at("both:");
    c.go();
    c.pause();
    ASSERT_TEXT("pause", c.stop().reason);
}

/* catches: a pause dropped while the program is held for the configuration. */
UTEST(dap, a_pause_before_the_start_stops_there)
{
    Client c;
    c.pause();
    c.configured();
    ASSERT_TEXT("entry", c.stop().reason);
}
