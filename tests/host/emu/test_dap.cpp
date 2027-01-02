/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The debug adapter with a client: each case starts a machine that dap.cpp
 * serves, and debugs routines.asm on it, or a program of C.
 */

#include "utest.h"

#include "dap/io.h"
#include "dap/protocol.h"
#include "dap/session.h"

extern "C"
{
#include "core/dap/dap.h"
#include "core/dap/dbg.h"
#include "core/dap/overlay.h"
#include "core/sys/sys.h"
#include "core/vga/vga_emu.h"
#include "host/sokol/cli/script.h"
#define CHIPS_UTIL_IMPL
#include "chips/util/w65c02dasm.h" /* for dap.cpp */
}

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <deque>
#include <fcntl.h>
#include <fstream>
#include <memory>
#include <mutex>
#include <thread>
#include <string>
#include <sys/wait.h>
#include <utility>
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

/* What the user of the debug overlay does to the breakpoints, which the machine
 * hears of between two frames as it does of a click. */
struct Click
{
    char what; /* c: a click on the mark of the instruction at addr, o: the switch
                * of the overlay's breakpoint there, to off, b: a new one for the
                * byte at addr coming to be val, w: one for a write of it, x: Remove
                * of the breakpoint with the id val, r: a breakpoint at addr that
                * a script makes, which is not offered to the editor */
    uint16_t addr;
    int val;
};

void clicked(const Click &click)
{
    if (click.what == 'c')
        dbg_bp_click(click.addr);
    else if (click.what == 'b')
        dbg_bp_window_add(DBG_BP_BYTE, click.addr, OVERLAY_NONE, DBG_BP_EQ, click.val, NULL);
    else if (click.what == 'w')
        dbg_bp_window_access(click.addr, OVERLAY_NONE, 1, false, true, NULL);
    else if (click.what == 'x')
        dbg_bp_window_remove(click.val);
    else if (click.what == 'r')
        dbg_add_breakpoint(click.addr);
    else
        for (int i = 0; i < dbg_bp_count(); i++)
            if (dbg_bp_at(i)->addr == click.addr)
                dbg_bp_window_switch(dbg_bp_at(i)->id, false);
}

[[noreturn]] void serve(int in, int out, int clicks)
{
    dup2(in, STDIN_FILENO);
    dup2(out, STDOUT_FILENO);
    fcntl(clicks, F_SETFL, O_NONBLOCK);
    sys_init();
    dbg_set_active(true);
    dap_set_host([]() { machine.lock(); }, []() { machine.unlock(); }, []() {});
    dap_start();
    while (!dap_quit_requested())
    {
        {
            std::lock_guard<std::mutex> lk(machine);
            for (Click click; read(clicks, &click, sizeof click) == sizeof click;)
                clicked(click);
            dap_pump();
            script_task();
            if (vga_run_frame())
                script_frame();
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
    std::string console, output;
    std::string events; /* the reason of each stop, > where the program goes on */
    std::string changes; /* what the adapter said became of each breakpoint */
    std::string new_path; /* the file of the last one that it said was new */
    int clicks;

    explicit Client(const std::string &rom = TEST_FIXTURE)
    {
        int down[2], up[2], window[2];
        if (pipe(down) || pipe(up) || pipe(window))
            abort();
        clicks = window[1];
        fflush(stdout);
        pid = fork();
        if (!pid)
        {
            close(down[1]);
            close(up[0]);
            serve(down[0], up[1], window[0]);
        }
        close(window[0]);
        close(down[0]);
        close(up[1]);
        session->registerHandler([this](const dap::StoppedEvent &ev) {
            std::lock_guard<std::mutex> lk(mutex);
            stops.push_back(ev);
            events += ev.reason + " ";
            came.notify_all();
        });
        session->registerHandler([this](const dap::ContinuedEvent &) {
            std::lock_guard<std::mutex> lk(mutex);
            events += "> ";
        });
        session->registerHandler([this](const dap::InvalidatedEvent &) {
            std::lock_guard<std::mutex> lk(mutex);
            events += "again ";
        });
        session->registerHandler([](const dap::ExitedEvent &) {});
        session->registerHandler([this](const dap::BreakpointEvent &ev) {
            std::lock_guard<std::mutex> lk(mutex);
            changes += ev.reason + " " + std::to_string(ev.breakpoint.id.value(0));
            if (ev.reason == "new")
            {
                new_path = ev.breakpoint.source.value(dap::Source()).path.value("");
                changes += " line " + std::to_string(ev.breakpoint.line.value(0));
            }
            else if (ev.reason != "removed" && !ev.breakpoint.verified)
                changes += " unverified: " + ev.breakpoint.message.value("");
            changes += "|";
            came.notify_all();
        });
        session->registerHandler([this](const dap::OutputEvent &ev) {
            std::lock_guard<std::mutex> lk(mutex);
            if (ev.category.value("") == "stdout")
                output += ev.output + "|";
            if (ev.category.value("") == "console")
                console += ev.output;
        });
        session->registerHandler([](const dap::InitializedEvent &) {});
        session->bind(std::make_shared<Replies>(up[0]), dap::file(fdopen(down[1], "wb")));
        dap::InitializeRequest init;
        init.adapterID = "test";
        init.supportsInvalidatedEvent = true;
        send(init);
        dap::TestLaunchRequest launch;
        launch.program = rom;
        send(launch);
    }
    ~Client()
    {
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
        close(clicks);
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
    /* A breakpoint on a function, for a program whose source is not here. */
    dap::Breakpoint in(const std::string &function, const std::string &condition = "")
    {
        dap::SetFunctionBreakpointsRequest r;
        dap::FunctionBreakpoint bp;
        bp.name = function;
        if (!condition.empty())
            bp.condition = condition;
        r.breakpoints.push_back(bp);
        return send(r).breakpoints.at(0);
    }
    /* The new value, or the error after a !. */
    std::string set(const std::string &expression, const std::string &value)
    {
        dap::SetExpressionRequest r;
        r.expression = expression;
        r.value = value;
        auto got = session->send(r).get();
        return got.error ? "!" + got.error.message : got.response.value;
    }
    std::string set(dap::integer in, const std::string &name, const std::string &value)
    {
        dap::SetVariableRequest r;
        r.variablesReference = in;
        r.name = name;
        r.value = value;
        auto got = session->send(r).get();
        return got.error ? "!" + got.error.message : got.response.value;
    }
    dap::EvaluateResponse watch(const std::string &expression, const char *context = "watch")
    {
        dap::EvaluateRequest r;
        r.expression = expression;
        r.context = context;
        return send(r);
    }
    /* Each part with its type and its value. */
    std::string parts(dap::integer of)
    {
        dap::VariablesRequest r;
        r.variablesReference = of;
        std::string all;
        for (const dap::Variable &v : send(r).variables)
            all += v.name + " " + v.type.value("") + " " + v.value + "|";
        return all;
    }
    dap::integer part(dap::integer of, const std::string &name)
    {
        dap::VariablesRequest r;
        r.variablesReference = of;
        for (const dap::Variable &v : send(r).variables)
            if (v.name == name)
                return v.variablesReference;
        return 0;
    }
    std::string value(const std::string &expression)
    {
        dap::EvaluateRequest r;
        r.expression = expression;
        return send(r).result;
    }

    typedef dap::future<dap::ResponseOrError<dap::EvaluateResponse>> Asked;
    std::string value_or_error(const std::string &expression)
    {
        dap::EvaluateRequest r;
        r.expression = expression;
        return answer(session->send(r));
    }

    /* What is typed into the debug console. */
    Asked type(const std::string &lines)
    {
        dap::EvaluateRequest r;
        r.expression = lines;
        r.context = "repl";
        return session->send(r);
    }
    /* The answer, a failure after a !. */
    static std::string answer(Asked asked)
    {
        if (asked.wait_for(std::chrono::seconds(10)) != dap::future_status::ready)
            return "no answer";
        auto got = asked.get();
        return got.error ? "!" + got.error.message : got.response.result;
    }
    std::string line(const std::string &lines) { return answer(type(lines)); }
    uint16_t address(const std::string &name) { return (uint16_t)std::stoi(line("0 + " + name)); }
    /* The overlay's user does that, before whatever is asked next of the machine's
     * thread. */
    void window(char what, uint16_t addr, int val = 0)
    {
        const Click click = {what, addr, val};
        if (write(clicks, &click, sizeof click) != sizeof click)
            abort();
    }
    /* What the adapter said became of the breakpoints since the last call, once
     * it has said something. */
    std::string told()
    {
        std::unique_lock<std::mutex> lk(mutex);
        came.wait_for(lk, std::chrono::seconds(5), [this]() { return !changes.empty(); });
        return std::exchange(changes, "");
    }
    /* The ids of the breakpoints that a stop names. */
    static std::string ids(const dap::StoppedEvent &ev)
    {
        std::string all;
        if (ev.hitBreakpointIds.has_value())
            for (dap::integer id : ev.hitBreakpointIds.value())
                all += std::to_string(id) + " ";
        return all;
    }
    static bool waits(const Asked &asked)
    {
        return asked.wait_for(std::chrono::milliseconds(50)) == dap::future_status::timeout;
    }
    /* The groups of variables of the innermost frame. */
    std::string scopes()
    {
        dap::StackTraceRequest frames;
        frames.threadId = 1;
        dap::ScopesRequest r;
        r.frameId = send(frames).stackFrames.at(0).id;
        std::string all;
        for (const dap::Scope &scope : send(r).scopes)
            all += scope.name + " ";
        return all;
    }
    /* The events since the last look. An event leaves the adapter when the machine's
     * thread gets to it, which can be after the answer to a later request, so this
     * waits for the ones that are wanted. */
    std::string happened(const std::string &want = "")
    {
        for (int tries = 0; tries < 500; tries++)
        {
            send(dap::SetFunctionBreakpointsRequest());
            {
                std::lock_guard<std::mutex> lk(mutex);
                if (want.empty() || events == want)
                    break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        std::lock_guard<std::mutex> lk(mutex);
        stops.clear();
        return std::exchange(events, "");
    }
    /* Held at main. */
    void at_main()
    {
        at("main:");
        configured();
        stop();
        at("reset:");
        happened();
    }
};

/* As the editor has a number. */
std::string number_as_shown(unsigned n)
{
    char text[32];
    snprintf(text, sizeof text, "%u ($%0*X)", n, n > 0xFF ? 4 : 2, n);
    return text;
}

} // namespace

#define ASSERT_TEXT(want, got)                       \
    do                                               \
    {                                                \
        const std::string wanted = want, was = got;  \
        ASSERT_STREQ(wanted.c_str(), was.c_str());   \
    } while (0)

/* catches: a breakpoint on the first instruction that the program runs past, because
 * the hold of the launch is at the same place. */
UTEST(dap, a_breakpoint_on_the_first_instruction_stops)
{
    Client c;
    ASSERT_TRUE(c.at("reset:").verified);
    c.configured();
    dap::StoppedEvent ev = c.stop();
    ASSERT_TEXT("breakpoint", ev.reason);
    dap::StackTraceRequest r;
    r.threadId = 1;
    ASSERT_EQ(line_of("reset:"), (int)c.send(r).stackFrames.at(0).line);
    /* It goes on from there. */
    c.at("main:");
    ASSERT_TEXT("breakpoint", c.next().reason);
}

UTEST(dap, a_condition_with_an_error_stops_and_says_why_once)
{
    Client c;
    const std::string why = "condition \"nope == 1\": symbol 'nope' is not defined";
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

    c.at("main:", "val(draw, uint8) == 1");
    ASSERT_TEXT("condition \"val(draw, uint8) == 1\": overlay 'castle' is not loaded",
                 c.next().description.value(""));

    c.at("main:", "val(turns) == 9 == val(turns, uint8) and status.pc == main and status.a == $5A");
    ASSERT_TEXT("", c.next().description.value(""));
    ASSERT_TEXT("9 ($09)", c.value("val(turns)"));
    /* catches: a name that is its value in a condition, as in C. */
    c.at("main:", "turns == $10 and not cold == -5 and steps[-3] == steps and len(steps) == 3 and status.exit is None");
    ASSERT_TEXT("", c.next().description.value(""));
    ASSERT_TEXT("10 ($0A)", c.value("val(turns)"));
}

UTEST(dap, what_cannot_be_read_is_unverified)
{
    Client c;
    ASSERT_TRUE(c.at("main:", "val(turns.low[0] + nope, uint8) == 1").verified);
    /* catches: why an array of the program is not what is meant taken for a mistake, where the machine's is. */
    ASSERT_TRUE(c.at("main:", "len(gamepad[1:]) == 1").verified);
    dap::Breakpoint bp = c.at("main:", "turns ==");
    ASSERT_FALSE(bp.verified);
    ASSERT_TEXT("condition \"turns ==\": expected a value after '=='",
                 bp.message.value(""));
    static const char *const cases[][2] = {
        {"turns foo", "invalid syntax: 'foo'"},
        {"(turns", "'(' was never closed"},
        {"turns)", "unmatched ')'"},
        {"val(turns) && 1", "invalid syntax: '&'"},
        {"<val(turns) == %102", "invalid syntax: '2'"},
        {"val(turns) / 2", "expected an integer, not 'float'"},
        /* catches: a condition that changes what it asks for. */
        {"val(turns) = 5", "invalid syntax: '='"},
        {"status.a = 5", "invalid syntax: '='"},
    };
    for (auto &[text, why] : cases)
        ASSERT_TEXT("condition \"" + std::string(text) + "\": " + why, c.at("main:", text).message.value(""));
    bp = c.at("main:", "turns ==");
    c.configured();
    ASSERT_TEXT(bp.message.value(""), c.stop().description.value(""));

    bp = c.at("main:", "", "often");
    ASSERT_FALSE(bp.verified);
    ASSERT_TEXT("hit count must be an integer, not 'often'", bp.message.value(""));
    ASSERT_TEXT(bp.message.value(""), c.next().description.value(""));
    ASSERT_TRUE(c.at("main:", "", ">= 2 ").verified);
}

UTEST(dap, an_expression_says_what_is_wrong)
{
    Client c;
    c.at("main:");
    c.configured();
    c.stop();
    static const char *const cases[][2] = {
        {"turns.nope", "symbol 'turns.nope' is not defined"},
        {"turns[0]", "'turns' is not an array"},
        {"steps[3]", "list index out of range"},
        {"steps[-4]", "list index out of range"},
        {"len(turns)", "object of type 'int' has no len()"},
        {"turns is 5", "invalid syntax: '5'"},
        {"*turns", "invalid syntax: '*'"},
        {"draw[0]", "'draw' is not an array"},
        {"val(draw, uint8)", "overlay 'castle' is not loaded"},
        {"val(main)", "'main' has no type: val(main, uint8)"},
        {"turns + steps", "cannot add two addresses"},
        {"addr(turns)", "symbol 'addr' is not defined"},
        {"val(turns) = 1", "invalid syntax: '='"},
        {"turns += 1", "invalid syntax: '+='"},
        {"", "missing required argument"},
    };
    for (auto &[text, why] : cases)
        ASSERT_TEXT(std::string("!") + why, c.value_or_error(text));
    ASSERT_TEXT("!maximum recursion depth exceeded", c.value_or_error(std::string(20000, '(') + "1" + std::string(20000, ')')));
}

/* catches: a program of C that has the script language, whose words and rules mean
 * something else there. */
UTEST(dap, a_program_of_c_has_expressions_of_c)
{
    Client c(TEST_OPTIMIZED);
    static const char *const unread[][2] = {
        {"sink ==", "expected a value after '=='"},
        {"sink foo", "invalid syntax: 'foo'"},
        {"sink + \xE2\x82\xAC", "invalid syntax: '\xE2\x82\xAC'"},
        {"(sink", "'(' was never closed"},
        {"sink[", "'[' was never closed"},
        {"(sink]", "closing parenthesis ']' does not match opening parenthesis '('"},
        {"sink)", "unmatched ')'"},
        {"sink.", "expected an attribute after '.'"},
        {"uint8(sink)", "invalid syntax: '('"},
    };
    for (auto &[text, why] : unread)
    {
        const dap::Breakpoint bp = c.in("make", text);
        ASSERT_FALSE(bp.verified);
        ASSERT_TEXT("condition \"" + std::string(text) + "\": " + why, bp.message.value(""));
    }
    ASSERT_TRUE(c.in("make", "*(g_player.low[0] + &nope) == 1").verified);
    ASSERT_TRUE(c.in("make", "g_player.lives == 3 && g_player.at.y / 3 == 6 && *&g_player.at.x == *&g_player.at.x && g_player.at.x < $PC").verified);
    c.configured();
    dap::StoppedEvent ev = c.stop();
    ASSERT_TEXT("function breakpoint", ev.reason);
    ASSERT_TEXT("", ev.description.value(""));
    static const char *const wrong[][2] = {
        {"sink.nope", "'int' object has no attribute 'nope'"},
        {"sink[0]", "'int' object is not subscriptable"},
        {"*sink", "expected a pointer, not 'int'"},
        {"sink->nope", "expected a pointer, not 'int'"},
        {"g_player.at.nope", "'pt_t' object has no attribute 'nope'"},
        {"&5", "cannot take the address of an rvalue"},
        {"$Q", "unknown register '$Q'"},
        {"sizeof(nope)", "symbol 'nope' is not defined"},
        {"sizeof(5)", "symbol '5' is not defined"},
        {"sizeof()", "symbol '' is not defined"},
        {"sizeof(sink", "'(' was never closed"},
    };
    for (auto &[text, why] : wrong)
        ASSERT_TEXT(std::string("!") + why, c.value_or_error(text));
    ASSERT_TEXT("!maximum recursion depth exceeded", c.value_or_error(std::string(300, '(')));
    ASSERT_TEXT("!cannot assign to 'sink + 1'", c.set("sink + 1", "1"));
    ASSERT_TEXT("7", c.set("g_player.at.x", "g_player.lives * 2 + 1"));
    ASSERT_TEXT("7 (0x7)", c.value("g_player.at.x + 0"));
    ASSERT_TEXT("true", c.value("sizeof(g_player) == sizeof(player_t) && sizeof(g_player.at) == 2 * sizeof(pt_t.x)") == "1 (0x1)" ? "true" : "false");
    ASSERT_TEXT("2 (0x2)", c.value("sizeof( sink )"));
    ASSERT_TEXT("-8 (0xFFFFFFFFFFFFFFF8)", c.value("-g_player.at.x - 1"));
    const dap::EvaluateResponse player = c.watch("g_player");
    ASSERT_TEXT("player_t", player.type.value(""));
    ASSERT_TEXT("at pt_t pt_t|lives unsigned char '\\x03' (3)|", c.parts(player.variablesReference));
    ASSERT_TEXT("9", c.set(c.part(player.variablesReference, "at"), "y", "9"));
    ASSERT_TEXT("9", c.value("g_player.at.y"));
}

/* catches: a uint64_t of C from 2^63 on that is taken for a negative number. */
UTEST(dap, a_large_number_of_c)
{
    Client c(TEST_OTHER);
    c.configured();
    c.pause();
    ASSERT_TEXT("entry", c.stop().reason);
    ASSERT_TEXT("18446744073709551615", c.set("big", "18446744073709551615"));
    ASSERT_TEXT("-2", c.set("low", "-2"));
    ASSERT_TEXT("4294967295", c.set("half", "4294967295"));
    ASSERT_TEXT("18446744073709551615", c.set("bits.full", "big"));
    static const char *const cases[][2] = {
        {"big + 0", "18446744073709551615 (0xFFFFFFFFFFFFFFFF)"},
        {"big > 5", "1 (0x1)"},
        {"5 < big", "1 (0x1)"},
        {"big >= big", "1 (0x1)"},
        {"big <= 5", "0 (0x0)"},
        {"big > 9223372036854775807", "1 (0x1)"},
        {"big == 18446744073709551615", "1 (0x1)"},
        {"big == 0xFFFFFFFFFFFFFFFF", "1 (0x1)"},
        {"big / 2", "9223372036854775807 (0x7FFFFFFFFFFFFFFF)"},
        {"big % 10", "5 (0x5)"},
        {"big - 1", "18446744073709551614 (0xFFFFFFFFFFFFFFFE)"},
        {"big + 1", "0 (0x0)"},
        {"big / 0", "0 (0x0)"},
        {"-big", "1 (0x1)"},
        {"1 - big / big - 1", "18446744073709551615 (0xFFFFFFFFFFFFFFFF)"},
        {"big && low", "1 (0x1)"},
        /* What is worked out with one is as large. */
        {"low > big - 5", "1 (0x1)"},
        {"low < big", "1 (0x1)"},
        /* The other numbers have their sign. */
        {"low < 5", "1 (0x1)"},
        {"low / 2", "-1 (0xFFFFFFFFFFFFFFFF)"},
        {"low - half", "-4294967297 (0xFFFFFFFEFFFFFFFF)"},
        {"half > -1", "1 (0x1)"},
        {"half - 4294967296", "-1 (0xFFFFFFFFFFFFFFFF)"},
        /* catches: a bit field of all the bits that has a sign. */
        {"bits.full > 5", "1 (0x1)"},
        {"bits.full / 2", "9223372036854775807 (0x7FFFFFFFFFFFFFFF)"},
    };
    for (auto &[text, value] : cases)
        ASSERT_TEXT(value, c.value_or_error(text));
    ASSERT_TEXT("18446744073709551614", c.set("big", "big - 1"));
    ASSERT_TEXT("9223372036854775808", c.set(3, "big", "9223372036854775808"));
    ASSERT_TEXT("-9223372036854775808", c.set(3, "low", "-9223372036854775808"));
    ASSERT_TEXT("1 (0x1)", c.value("low < 0"));
}

/* catches: a watch of a name that shows its address or all that is known of it, and not
 * what the scopes show; a struct or an array that does not open; and another
 * expression that is taken for a name. */
UTEST(dap, a_watch_of_assembly)
{
    Client c;
    c.at_main();
    ASSERT_TEXT("Globals Registers ", c.scopes()); /* assembly has no locals */
    const dap::EvaluateResponse turns = c.watch("turns");
    ASSERT_TEXT("uint16", turns.type.value(""));
    ASSERT_TEXT("0", turns.result);
    ASSERT_TEXT("0x0010", turns.memoryReference.value(""));
    c.line("val(balls[1]. x) = -7\nval(balls[1].spin) = [3, -4]\nval(balls[1].y) = [9, 0]");
    const dap::EvaluateResponse ball = c.watch("balls[val(goes) + 1]");
    ASSERT_TEXT("Ball", ball.type.value(""));
    ASSERT_TEXT("Ball(-7, [9, 0], [3, -4])", ball.result);
    ASSERT_TEXT("x int16 -7|y uint8 * 2 uint8([9, 0])|spin int8 * 2 int8([3, -4])|", c.parts(ball.variablesReference));
    ASSERT_TEXT("[0] int8 3|[1] int8 -4|", c.parts(c.part(ball.variablesReference, "spin")));
    ASSERT_TEXT("[0] int8 -1|[1] int8 0|[2] int8 127|", c.parts(c.watch("steps").variablesReference));
    ASSERT_TEXT("127", c.watch("steps[-1]").result);
    ASSERT_TEXT("Ball", c.watch("balls[-1]").type.value(""));
    ASSERT_TEXT("[3, 2, True]", c.value("[len(steps), len(val(steps)[1:]), status.exit is None]"));
    const std::string main = std::to_string(c.address("main"));
    const std::string low = number_as_shown((c.address("main") & 0xFF) + 1);
    const char *const cases[][2] = {
        {"balls[1].spin[1]", "-4"},
        {"(cold)", "-5"},
        {"bare", "65531"},
        {"sizeof(ball)", "6 ($06)"},
        {"sizeof(Ball)", "6 ($06)"},
        {"sizeof(Ball.spin)", "2 ($02)"},
        {"Ball", "\"Ball\""},
        {"turns + 1", "17 ($11)"},
        {"<main+1", low.c_str()},
        {"XRAM+$1000", "4096 ($1000)"},
        {"XRAM", "0 ($00)"},
        {"val(cold)", "-5"},
        {"val(stars)", "18446744073709551615 ($FFFFFFFFFFFFFFFF)"},
        {"val(balls[1])", "(-7, [9, 0], [3, -4])"},
        {"val(balls[1]).spin", "[3, -4]"},
        {"val(steps)[2]", "127 ($7F)"},
        {"none", "int8 * 0"},
        {"val(turns) == 0 and not val(goes)", "True"},
        {"val(ball.x, Ball) == val(ball)", "True"},
        {"status.a", "90 ($5A)"},
        {"status.pc - main", "0 ($00)"},
        {"$A", "10 ($0A)"},
        {"$205", "517 ($0205)"},
        {"mouse.left", "False"},
    };
    for (auto &[text, value] : cases)
        ASSERT_TEXT(value, c.value_or_error(text));
    ASSERT_TEXT(main, c.value("main").substr(0, main.size()));
    ASSERT_TEXT("16384 ($4000)", c.value("draw")); /* it has no value to show, so nothing of it is missing */
}

/* catches: a hover without the address, a name in it that the editor shows already, and a
 * long array of which all is sent. */
UTEST(dap, a_hover_of_assembly)
{
    Client c;
    c.at_main();
    ASSERT_TEXT("Symbol(address=0x0010, value=uint16(0))", c.watch("turns", "hover").result);
    const dap::EvaluateResponse steps = c.watch("steps", "hover");
    char want[96];
    snprintf(want, sizeof want, "Symbol(address=0x%04X, value=int8([-1, 0, 127]))", c.address("steps"));
    ASSERT_TEXT(want, steps.result);
    ASSERT_TEXT("[0] int8 -1|[1] int8 0|[2] int8 127|", c.parts(steps.variablesReference));
    snprintf(want, sizeof want, "Symbol(address=0x%04X)", c.address("main"));
    ASSERT_TEXT(want, c.watch("main", "hover").result);
    snprintf(want, sizeof want, "Symbol(address=0x%04X, type=int16 * 2, overlay=\"castle\", loaded=False)", c.address("bricks"));
    ASSERT_TEXT(want, c.watch("bricks", "hover").result);
}

/* catches: names of the wrong place, those of an overlay that is not loaded, a part that
 * is put after what is typed of it, and names inside a text or a number. */
UTEST(dap, what_can_end_a_line)
{
    Client c;
    c.at_main();
    static const char *const cases[][2] = {
        {"tur", "turns 1+3|"},
        {"ru", "run 1+2|"},
        {"val(ball.", "spin 10+0|x 10+0|y 10+0|"},
        {"val(balls[1].sp", "spin 14+2|"},
        {"expect gamepad[0].conn", "connected 19+4|"},
        {"size", "sizeof 1+4|"},
        {"brick", ""},
        {"expect \"tur", ""},
        {"$F", ""},
    };
    for (auto &[text, want] : cases)
    {
        dap::CompletionsRequest r;
        r.text = text;
        r.column = (dap::integer)strlen(text) + 1;
        std::string got;
        for (const dap::CompletionItem &item : c.send(r).targets)
            got += item.label + " " + std::to_string((int64_t)item.start.value(0)) + "+" + std::to_string((int64_t)item.length.value(0)) + "|";
        ASSERT_TEXT(want, got);
    }
}

/* catches: an element inside an overlay that only the whole array of leads to. */
UTEST(dap, an_element_in_an_overlay)
{
    Client c;
    c.at_main();
    ASSERT_TEXT("!overlay 'castle' is not loaded", c.value_or_error("bricks[1]"));
    ASSERT_TEXT("ok", c.line("call to_castle"));
    ASSERT_TEXT("6", c.value("bricks[1]"));
    ASSERT_TEXT("9", c.set(c.watch("bricks").variablesReference, "[1]", "9"));
    ASSERT_TEXT("8", c.set(c.part(3, "bricks"), "[0]", "8"));
    ASSERT_TEXT("[8, 9]", c.value("val(bricks)"));
    c.at("second:", "val(bricks[1]) == 9");
    ASSERT_TEXT("", c.next().description.value(""));
}

UTEST(dap, a_change_of_assembly)
{
    Client c;
    c.at_main();
    /* A name, its parts, and memory. */
    ASSERT_TEXT("-300", c.set("ball.x", "val(cold) * 60"));
    ASSERT_TEXT("-300", c.value("ball.x"));
    ASSERT_TEXT("-9", c.set("val(balls[1 + 1].spin[1])", "-9"));
    ASSERT_TEXT("-9", c.value("balls[2].spin[1]"));
    ASSERT_TEXT("[1, 2] ", c.set("val(bare, uint8 * 2)", "[1, 2]") + " ");
    ASSERT_TEXT("513", c.value("bare"));
    ASSERT_TEXT("uint8([7, 8])", c.set("mote", "[7, 8]"));
    ASSERT_TEXT("2055 ($0807)", c.value("val(mote, uint16)"));
    ASSERT_TEXT("int8([5, 0, 127])", c.set("steps", "[5, 0, 127]"));
    ASSERT_TEXT("Ball(1, [2, 0], [3, 4])", c.set("balls[2]", "(1, [2, 0], [3, 4])"));
    ASSERT_TEXT("(1, [2, 0], [3, 4])", c.value("val(balls[2])"));
    ASSERT_TEXT("[5, 0, 127]", c.value("val(steps)"));
    ASSERT_TEXT("2 ($02)", c.set("status.x", "2"));
    /* Registers and the scopes. */
    ASSERT_TEXT("$06", c.set(1, "A", "2 * 3"));
    ASSERT_TEXT("$FF", c.set(1, "SP", "$FF"));
    ASSERT_TEXT("6 ($06)", c.value("status.a"));
    ASSERT_TEXT("18446744073709551615", c.set(3, "stars", "$FFFFFFFFFFFFFFFF"));
    ASSERT_TEXT("6", c.set(3, "bare", "val(steps[0]) + 1"));
    const dap::integer balls = c.watch("balls").variablesReference, ball = c.part(balls, "[1]");
    ASSERT_TEXT("8", c.set(ball, "x", "8"));
    ASSERT_TEXT("9", c.set(c.part(ball, "y"), "[0]", "9"));
    ASSERT_TEXT("-1", c.set(c.part(ball, "spin"), "[1]", "-1"));
    const dap::integer pair = c.watch("pair").variablesReference;
    ASSERT_TEXT("[0] uint16 1|[1] uint16 2|", c.parts(pair));
    ASSERT_TEXT("513", c.set(pair, "[1]", "$201"));
    ASSERT_TEXT("[1, 513]", c.value("val(pair)"));
    ASSERT_TEXT("[8, 9, -1]", c.value("[val(balls[1].x), val(balls[1]).y[0], val(balls[1].spin[1])]"));
    static const char *const wrong[][3] = {
        {"turns", "70000", "uint16 must be in range(0, 65536), not 70000"},
        {"ball.x", "40000", "int16 must be in range(-32768, 32768), not 40000"},
        {"ball", "1", "expected a tuple for 'Ball', not 'int'"},
        {"main", "1", "cannot assign to 'main'"},
        {"turns + 1", "1", "cannot assign to 'turns + 1'"},
        {"turns", "7 / 2", "expected an integer, not 'float'"},
        {"turns", "1 = 2", "invalid syntax: '='"},
        {"turns", "", "missing required argument"},
        {"\"a", "b\"", "unterminated string literal"},
        {"draw", "1", "cannot assign to 'draw'"},
        {"steps", "[1]", "expected a list of 3, got 1"},
        {"status.a", "300", "status.a must be in range(0, 256), not 300"},
        {"nope", "1", "symbol 'nope' is not defined"},
    };
    for (auto &[to, value, why] : wrong)
        ASSERT_TEXT(std::string("!") + why, c.set(to, value));
    ASSERT_TEXT("!int8 must be in range(-128, 128), not 200", c.set(c.part(ball, "spin"), "[0]", "200"));
    ASSERT_TEXT("!expected a tuple for 'Ball', not 'int'", c.set(balls, "[1]", "1"));
    ASSERT_TEXT("0", c.value("turns"));
    c.happened();
    /* A program that stands elsewhere is shown there. */
    ASSERT_TEXT("$", c.set(1, "PC", "second").substr(0, 1));
    ASSERT_TEXT("again ", c.happened("again "));
    ASSERT_TEXT("0 ($00)", c.value("status.pc - second"));
    ASSERT_TEXT("ok", c.line("continue"));
    ASSERT_TEXT("!the program is running", c.set("status.a", "1"));
    ASSERT_TEXT("1", c.set("goes", "1"));
}

/* catches: a watch that uses up what the program printed. */
UTEST(dap, a_watch_changes_nothing)
{
    Client c(TEST_STDIO);
    c.configured();
    ASSERT_TEXT("ok\nok", c.line("input \"hi\\n\"\nwait \"hi\\n\""));
    ASSERT_TEXT("\"err\\n\"", c.value("stderr"));
    ASSERT_TEXT("True", c.value("\"rr\" in stderr"));
    ASSERT_TEXT("\"err\\n\"", c.value("stderr"));
    ASSERT_TEXT("\"err\\n\"", c.line("stderr"));
    ASSERT_TEXT("\"\"", c.value("stderr"));
}

UTEST(dap, a_logpoint_of_assembly)
{
    Client c;
    dap::SetBreakpointsRequest r;
    r.source.path = TEST_ASM;
    dap::SourceBreakpoint log, stop;
    log.line = line_of("main:");
    log.condition = "val(turns) == 2";
    log.logMessage = "{turns} {val(turns)} {turns + 1} {steps} {val(steps)} {status.a == $5A} {cold} {nope} {val(turns) = 9} {stdout}";
    stop.line = line_of("second:");
    stop.condition = "val(turns) == 3";
    r.breakpoints = dap::array<dap::SourceBreakpoint>{log, stop};
    c.send(r);
    c.configured();
    ASSERT_TEXT("breakpoint", c.stop().reason);
    ASSERT_TEXT("3", c.value("turns"));
    std::lock_guard<std::mutex> lk(c.mutex);
    ASSERT_TEXT("2 2 17 int8([-1, 0, 127]) [-1, 0, 127] True -5 {nope?} {val(turns) = 9?} \"\"\n", c.console);
}

/* catches: a number with a sign that is shown without it, or that compares without it. */
UTEST(dap, a_number_of_assembly_has_its_sign)
{
    Client c;
    c.at("main:", "val(cold) == -5 and val(depth) < 0");
    c.configured();
    ASSERT_TEXT("breakpoint", c.stop().reason);
    dap::VariablesRequest globals;
    globals.variablesReference = 3;
    std::string shown;
    for (const dap::Variable &v : c.send(globals).variables)
        if (v.name == "cold" || v.name == "depth" || v.name == "bare" || v.name == "debt")
            shown += v.name + " " + v.type.value("") + " " + v.value + "|";
    ASSERT_TEXT("cold int16 -5|depth int24 -100000|debt int64 -2|bare uint16 65531|", shown);
    /* catches: the type of a struct of assembly with the word of C before it. */
    shown.clear();
    for (const dap::Variable &v : c.send(globals).variables)
        if (v.name == "ball" || v.name == "balls" || v.name == "steps")
            shown += v.name + " " + v.type.value("") + "|";
    ASSERT_TEXT("steps int8 * 3|ball Ball|balls Ball * 3|", shown);
    ASSERT_TEXT("-5", c.value("cold"));
    ASSERT_TEXT("-1", c.value("steps[0]"));
    ASSERT_TEXT("18446744073709551615", c.value("stars"));
    ASSERT_TEXT("-4", c.value("val(cold) + 1"));
}

UTEST(dap, a_data_breakpoint_has_a_condition)
{
    Client c;
    c.at("main:");
    c.configured();
    c.stop();
    c.at("both:");
    const dap::Breakpoint bp = c.on_write("turns", "val(turns) == 5");
    ASSERT_TRUE(bp.verified);
    dap::StoppedEvent first = c.next();
    ASSERT_TEXT("data breakpoint", first.reason);
    ASSERT_TEXT(std::to_string(bp.id.value(0)) + " ", Client::ids(first));
    ASSERT_TEXT("5", c.value("turns"));
    c.on_write("turns", "nope");
    dap::StoppedEvent ev = c.next();
    ASSERT_TEXT("data breakpoint", ev.reason);
    ASSERT_TEXT("condition \"nope\": symbol 'nope' is not defined", ev.description.value(""));
    ASSERT_TEXT("6", c.value("turns"));
    /* catches: a variable in XRAM that the editor cannot watch, or whose
     * breakpoint never stops. The program writes mote through RW0. */
    dap::DataBreakpointInfoRequest info;
    info.name = "balls[3 - 2] .spin";
    char id[32];
    snprintf(id, sizeof id, "%04X:2:balls[1].spin", c.address("balls[1].spin"));
    ASSERT_TEXT(id, c.send(info).dataId.get<dap::string>());
    /* catches: an address that is taken for a part of the machine with its name. */
    info.name = "mouse";
    snprintf(id, sizeof id, "%04X:1:mouse", c.address("ROOM.mouse"));
    ASSERT_TEXT(id, c.send(info).dataId.get<dap::string>());
    info.variablesReference = 3;
    ASSERT_TEXT(id, c.send(info).dataId.get<dap::string>());
    /* catches: a hover on that name in the source that shows the machine's. */
    ASSERT_TEXT("uint8", c.watch("mouse", "hover").type.value(""));
    ASSERT_TEXT("", c.watch("mouse").type.value(""));
    /* Any address is a place, of a byte when nothing tells. */
    info.variablesReference = {};
    static const char *const places[][2] = {{"turns + 1", "0011:1:turns + 1"}, {"XRAM+$1000", "11000:1:XRAM+$1000"}, {"$10", "0010:1:$10"}, {"main - main + 5", "0005:1:main - main + 5"}};
    for (auto &[text, want] : places)
    {
        info.name = text;
        ASSERT_TEXT(want, c.send(info).dataId.get<dap::string>());
    }
    info.name = "nope";
    ASSERT_TEXT("symbol 'nope' is not defined", c.send(info).description);
    const dap::Breakpoint in_xram = c.on_write("mote", "");
    ASSERT_TRUE(in_xram.verified);
    dap::StoppedEvent far = c.next();
    ASSERT_TEXT("data breakpoint", far.reason);
    ASSERT_TEXT(std::to_string(in_xram.id.value(0)) + " ", Client::ids(far));
}

/* catches: one that is set from a row of the variables and stops for what another
 * overlay has at the address, unlike one that is set by its name. */
UTEST(dap, a_data_breakpoint_of_a_row_knows_its_overlay)
{
    Client c;
    c.at_main();
    dap::DataBreakpointInfoRequest info;
    dap::SetDataBreakpointsRequest r;
    dap::VariablesRequest globals;
    globals.variablesReference = 3;
    for (const dap::Variable &v : c.send(globals).variables)
        if (v.name == "balls")
            info.variablesReference = v.variablesReference;
    info.name = "[1]";
    const std::string id = c.send(info).dataId.get<dap::string>();
    ASSERT_TEXT(":balls[1]", id.substr(id.rfind(':')));
    info.variablesReference = 3;
    info.name = "bricks";
    dap::DataBreakpoint bp;
    bp.dataId = c.send(info).dataId.get<dap::string>();
    bp.accessType = "write";
    r.breakpoints.push_back(bp);
    c.send(r);
    ASSERT_TRUE(c.send(r).breakpoints.at(0).verified);
    /* The castle is copied there, and is not loaded before most of it is. */
    c.at("draw:");
    c.set("goes", "1");
    ASSERT_TEXT("breakpoint", c.next().reason);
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
    const dap::Breakpoint set = c.send(r).breakpoints.at(0);
    ASSERT_TRUE(set.verified);
    dap::SetExpressionRequest goes;
    goes.expression = "goes";
    goes.value = "1";
    c.send(goes);
    c.at("recurse:");
    dap::StoppedEvent ev = c.next();
    ASSERT_TEXT("condition \"nope\": symbol 'nope' is not defined", ev.description.value(""));
    /* The stop says which breakpoint it is, and how that was set. */
    ASSERT_TEXT("function breakpoint", ev.reason);
    ASSERT_TEXT(std::to_string(set.id.value(0)) + " ", Client::ids(ev));
    dap::SetInstructionBreakpointsRequest at;
    dap::InstructionBreakpoint to_castle;
    to_castle.instructionReference = std::to_string(c.address("to_castle"));
    at.breakpoints.push_back(to_castle);
    const dap::Breakpoint there = c.send(at).breakpoints.at(0);
    ASSERT_NE(set.id.value(0), there.id.value(0));
    ev = c.next();
    ASSERT_TEXT("instruction breakpoint", ev.reason);
    ASSERT_TEXT(std::to_string(there.id.value(0)) + " ", Client::ids(ev));
}

/* catches: a variable of an optimized C program that is in registers or is a
 * constant and is shown as not in memory, or with an address, or takes a new
 * value; a struct behind a pointer in a register that does not open; and a
 * register of a caller read as if the function that runs had not used it. */
UTEST(dap, a_value_in_registers_is_shown)
{
    Client c(TEST_OPTIMIZED);
    dap::SetFunctionBreakpointsRequest r;
    for (const char *name : {"make", "by_pointer"})
    {
        dap::FunctionBreakpoint bp;
        bp.name = name;
        r.breakpoints.push_back(bp);
    }
    c.send(r);
    c.configured();
    ASSERT_TEXT("function breakpoint", c.stop().reason);
    /* The value in a frame, and @ with its address when it has one. */
    auto in_frame = [&c](int frame, const std::string &expression) {
        dap::StackTraceRequest frames;
        frames.threadId = 1;
        dap::EvaluateRequest ask;
        ask.expression = expression;
        ask.frameId = c.send(frames).stackFrames.at((size_t)frame).id;
        auto got = c.session->send(ask).get();
        if (got.error)
            return "!" + got.error.message;
        return got.response.result + (got.response.memoryReference.has_value() ? " @" : "");
    };
    ASSERT_TEXT("Locals Globals Registers ", c.scopes());
    /* make(sink, 2): the compiler made y the constant 2, and x is in A and X. */
    ASSERT_TEXT("2", in_frame(0, "y"));
    ASSERT_TEXT("0", in_frame(0, "x"));
    ASSERT_TEXT("2 (0x2)", in_frame(0, "r.y + x"));
    dap::SetExpressionRequest set;
    set.expression = "y";
    set.value = "1";
    ASSERT_TRUE(c.session->send(set).get().error);
    ASSERT_TEXT("2", in_frame(0, "y"));
    /* by_pointer(&l_player): p is in RS1, which is memory, and locals has n in
     * registers that by_pointer may use. */
    ASSERT_TEXT("function breakpoint", c.next().reason);
    ASSERT_TEXT("20 @", in_frame(0, "p->at.y"));
    ASSERT_TEXT("'\\x03' (3) @", in_frame(0, "p->lives"));
    ASSERT_TEXT("<in a register that the called function may use>", in_frame(1, "n"));
    ASSERT_TEXT("5", in_frame(1, "l_untouched.x"));
}

/* catches: a breakpoint that the overlay makes on a line of the source and that
 * the editor never shows, or shows without the file, the line or the id that a
 * stop there names; and word to the editor of one where no line is. */
UTEST(dap, the_editor_is_told_of_a_breakpoint_of_the_overlay)
{
    Client c;
    c.at_main();
    c.window('c', 0x7000); /* no code of the program is there */
    c.window('c', c.address("second"));
    const std::string told = c.told();
    ASSERT_TEXT("new ", told.substr(0, 4));
    const int id = std::stoi(told.substr(4));
    ASSERT_TEXT("new " + std::to_string(id) + " line " + std::to_string(line_of("second:")) + "|", told);
    ASSERT_TEXT(TEST_ASM, c.new_path);
    dap::StoppedEvent ev = c.next();
    ASSERT_TEXT("breakpoint", ev.reason);
    ASSERT_TEXT(std::to_string(id) + " ", Client::ids(ev));
    ASSERT_TEXT("True", c.line("status.pc == second"));
}

/* catches: a breakpoint of the overlay that is there twice, or under another
 * id, once the editor sends its list of the file, and one that stays when that
 * list no longer has it. */
UTEST(dap, the_list_of_the_editor_has_the_breakpoint_of_the_overlay)
{
    Client c;
    c.at_main();
    c.window('c', c.address("second"));
    const int id = std::stoi(c.told().substr(4));
    const dap::Breakpoint bp = c.at("second:", "turns > 0");
    ASSERT_EQ(id, (int)bp.id.value(0));
    ASSERT_TRUE(bp.verified);
    dap::StoppedEvent ev = c.next();
    ASSERT_TEXT(std::to_string(id) + " ", Client::ids(ev));
    ASSERT_TEXT("True", c.line("status.pc == second"));
    /* The condition that the editor gave it since is asked. */
    c.at("second:", "goes == 9"); /* which is not so */
    ASSERT_TEXT("ok", c.line("run 3"));
    c.at("second:");
    c.happened();
    ASSERT_TEXT(std::to_string(id) + " ", Client::ids(c.next()));
    c.at("reset:");
    ASSERT_TEXT("ok", c.line("run 3"));
    ASSERT_TEXT("", c.changes);
}

/* catches: a click or a Remove in the overlay that leaves the editor showing a
 * breakpoint which is gone, and one that takes an instruction breakpoint away,
 * of which the editor cannot be told. */
UTEST(dap, the_editor_is_told_of_a_breakpoint_that_the_overlay_removes)
{
    Client c;
    c.at_main();
    const uint16_t second = c.address("second");
    const dap::Breakpoint on_line = c.at("second:", "turns > 0");
    c.window('c', second);
    ASSERT_TEXT("removed " + std::to_string(on_line.id.value(0)) + "|", c.told());
    dap::SetFunctionBreakpointsRequest functions;
    dap::FunctionBreakpoint both;
    both.name = "both";
    functions.breakpoints.push_back(both);
    const dap::Breakpoint on_function = c.send(functions).breakpoints.at(0);
    c.window('x', 0, (int)on_function.id.value(0));
    ASSERT_TEXT("removed " + std::to_string(on_function.id.value(0)) + "|", c.told());
    const dap::Breakpoint on_data = c.on_write("turns", "");
    c.window('x', 0, (int)on_data.id.value(0));
    ASSERT_TEXT("removed " + std::to_string(on_data.id.value(0)) + "|", c.told());
    /* None of the three stops the program now. */
    dap::SetExpressionRequest goes;
    goes.expression = "goes";
    goes.value = "1";
    c.send(goes);
    ASSERT_TEXT("ok", c.line("run 3"));
    /* An instruction breakpoint stays, and stops. */
    dap::SetInstructionBreakpointsRequest at;
    dap::InstructionBreakpoint there;
    there.instructionReference = std::to_string(second);
    at.breakpoints.push_back(there);
    const dap::Breakpoint on_instruction = c.send(at).breakpoints.at(0);
    c.window('c', second);
    c.happened();
    dap::StoppedEvent ev = c.next();
    ASSERT_TEXT("instruction breakpoint", ev.reason);
    ASSERT_TEXT(std::to_string(on_instruction.id.value(0)) + " ", Client::ids(ev));
    ASSERT_TEXT("", c.changes);
}

/* catches: a breakpoint of the emulator alone that the editor's at the same
 * place hides or takes with it, and a stop at one, or at a write that the
 * emulator watches, that the editor cannot tell from its own. */
UTEST(dap, the_editor_leaves_the_breakpoints_of_the_emulator)
{
    Client c;
    c.at_main();
    const uint16_t second = c.address("second");
    c.window('r', second);
    c.at("second:", "turns == 200"); /* which is not so */
    for (int editors = 1; editors >= 0; editors--)
    {
        dap::StoppedEvent ev = c.next();
        ASSERT_TEXT("breakpoint", ev.reason);
        ASSERT_TEXT("breakpoint of the emulator", ev.description.value(""));
        ASSERT_TEXT("", Client::ids(ev));
        ASSERT_TEXT("True", c.line("status.pc == second"));
        c.at("reset:"); /* the editor's is taken away */
    }
    /* Switched off, it is still the one breakpoint there, and stops nothing. */
    c.window('o', second);
    ASSERT_TEXT("ok", c.line("run 3"));
    c.window('c', second);
    c.window('r', second);
    c.happened();
    ASSERT_TEXT("breakpoint of the emulator", c.next().description.value(""));
    /* One on a value says what it is. */
    c.window('c', second);
    const int comes = std::stoi(c.line("val(turns, uint8)")) + 3;
    char text[80];
    snprintf(text, sizeof text, "breakpoint of the emulator: turns: Byte == $%02X", comes);
    c.window('b', c.address("turns"), comes);
    c.happened();
    ASSERT_TEXT(text, c.next().description.value(""));
    ASSERT_EQ(comes, std::stoi(c.line("val(turns, uint8)")));
    /* And one on a write. */
    c.window('w', c.address("turns"));
    c.happened();
    dap::StoppedEvent ev = c.next();
    ASSERT_TEXT("data breakpoint", ev.reason);
    ASSERT_TEXT("breakpoint of the emulator: turns: Written", ev.description.value(""));
    ASSERT_TEXT("", Client::ids(ev));
    ASSERT_TEXT("", c.changes);
    /* catches: an address without a name that is not as assembly has it. */
    c.window('o', c.address("turns"));
    const int pushed = 0x100 + std::stoi(c.line("status.sp"));
    c.window('w', (uint16_t)pushed);
    ASSERT_TEXT("ok", c.line("val(goes) = 1"));
    c.happened();
    snprintf(text, sizeof text, "breakpoint of the emulator: $%04X: Written", pushed);
    ASSERT_TEXT(text, c.next().description.value(""));
}

UTEST(dap, a_pause_of_a_stopped_program_is_dropped)
{
    Client c;
    c.at("main:");
    c.configured();
    c.stop();
    c.pause();
    ASSERT_TEXT("breakpoint", c.next().reason);
    ASSERT_TEXT("1 ($01)", c.value("val(turns)"));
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

/* ---- the debug console ---- */

UTEST(console, a_line_is_answered)
{
    Client c;
    c.at_main();
    ASSERT_TEXT("3", c.line("1 + 2"));
    ASSERT_TEXT("ok", c.line("val(deep) = 7"));
    ASSERT_TEXT("7", c.line("val(deep)"));
    ASSERT_TEXT("7 ($07)", c.value("val(deep)"));
    ASSERT_TEXT("!symbol 'nope' is not defined", c.line("nope"));
    ASSERT_TEXT("ok", c.line("# nothing"));
    ASSERT_TEXT("ok\n9\n\"a\"", c.line("val(deep) = 9\nval(deep)\n\"a\""));
    ASSERT_TEXT("1\nsymbol 'nope' is not defined", c.line("1\nnope\nval(deep) = 1").substr(1));
    ASSERT_TEXT("9", c.line("val(deep)"));
    ASSERT_TEXT("", c.happened());
}

/* catches: buttons that show a program that is held as running, or the reverse. */
UTEST(console, a_held_program_is_held_again)
{
    Client c;
    c.at_main();
    ASSERT_TEXT("ok", c.line("run 3"));
    ASSERT_TEXT("> pause ", c.happened("> pause "));
    ASSERT_TEXT("ok", c.line("run to second"));
    ASSERT_TEXT("> pause ", c.happened("> pause "));
    ASSERT_TEXT("ok\n42", c.line("call twice 21\nstatus.a"));
    ASSERT_TEXT("> pause ", c.happened("> pause "));
    ASSERT_TEXT("ok", c.line("status.pc = both"));
    ASSERT_TEXT("again ", c.happened("again "));
    dap::StackTraceRequest r;
    r.threadId = 1;
    ASSERT_TEXT("both", c.send(r).stackFrames.at(0).name);
    ASSERT_TEXT("ok", c.line("continue"));
    ASSERT_TEXT("> ", c.happened("> "));
    ASSERT_TEXT("ok\nTrue", c.line("pause # here\nstatus.pc == status.pc"));
    ASSERT_TEXT("pause ", c.happened("pause "));
}

UTEST(console, a_free_program_goes_on)
{
    Client c;
    c.at_main();
    c.go();
    ASSERT_TEXT("ok", c.line("status.a = 1"));
    ASSERT_TEXT("ok", c.line("status.pc = second"));
    ASSERT_TEXT("", c.happened());
    c.pause();
    ASSERT_TEXT("pause", c.stop().reason);
}

/* catches: a result that is gone before anyone can look at it. */
UTEST(console, what_runs_a_free_program_holds_it)
{
    Client c;
    c.at_main();
    c.go();
    ASSERT_TEXT("!symbol 'nope' is not defined", c.line("run to nope"));
    ASSERT_TEXT("", c.happened());
    ASSERT_TEXT("ok\nTrue", c.line("run to second\nstatus.pc == second"));
    ASSERT_TEXT("pause ", c.happened("pause "));
    c.go();
    ASSERT_TEXT("ok\n42", c.line("call twice 21\nstatus.a"));
    ASSERT_TEXT("pause ", c.happened("pause "));
    c.go();
    ASSERT_TEXT("!call forever timed out after 600 frames at $", c.line("call forever").substr(0, 45));
    ASSERT_TEXT("pause ", c.happened("pause "));
    c.go();
    ASSERT_TEXT("ok", c.line("run 3"));
    ASSERT_TEXT("pause ", c.happened("pause "));
    c.go();
    ASSERT_TEXT("ok", c.line("wait 1"));
    ASSERT_TEXT("pause ", c.happened("pause "));
}

/* catches: an adapter that does nothing else while a line waits, and a line that loses
 * its wait to a watch. */
UTEST(console, others_work_while_a_line_waits)
{
    Client c;
    c.at_main();
    ASSERT_TEXT("ok", c.line("val(deep) = 0"));
    auto first = c.type("wait val(deep) == 5 within 100000");
    auto second = c.type("val(deep) = 6");
    ASSERT_TRUE(Client::waits(first));
    ASSERT_TRUE(Client::waits(second));
    for (int i = 0; i < 50; i++)
    {
        ASSERT_TEXT("0 ($00)", c.value("val(deep)"));
        ASSERT_TEXT("!symbol 'nope' is not defined", c.value_or_error("nope"));
    }
    ASSERT_TEXT("> ", c.happened("> "));
    dap::SetExpressionRequest five;
    five.expression = "deep";
    five.value = "5";
    c.send(five);
    ASSERT_TEXT("ok", Client::answer(std::move(first)));
    ASSERT_TEXT("ok", Client::answer(std::move(second)));
    ASSERT_TEXT("6 ($06)", c.value("val(deep)"));
    ASSERT_TEXT("pause ", c.happened("pause "));

    /* It was held, and is let go meanwhile. */
    auto again = c.type("wait val(deep) == 5 within 100000");
    ASSERT_TRUE(Client::waits(again));
    ASSERT_TEXT("ok", c.line("continue"));
    c.send(five);
    ASSERT_TEXT("ok", Client::answer(std::move(again)));
    ASSERT_TEXT("> ", c.happened("> "));
}

UTEST(console, a_pause_ends_what_waits)
{
    Client c;
    c.at_main();
    for (int typed = 0; typed < 2; typed++)
    {
        auto first = c.type("wait 0 within 100000");
        auto second = c.type("run 100000");
        ASSERT_TRUE(Client::waits(first));
        if (typed)
            ASSERT_TEXT("ok\nTrue", c.line("pause\nstatus.running"));
        else
            c.pause();
        ASSERT_TEXT("!the program stopped at $", Client::answer(std::move(first)).substr(0, 25));
        ASSERT_TEXT("!the program stopped at $", Client::answer(std::move(second)).substr(0, 25));
        ASSERT_TEXT("> pause ", c.happened("> pause "));
    }
    /* In a routine it stops there, and in one that does not return. */
    auto call = c.type("call forever");
    ASSERT_TRUE(Client::waits(call));
    c.pause();
    ASSERT_TEXT("!the program stopped at $", Client::answer(std::move(call)).substr(0, 25));
    ASSERT_TEXT("True", c.line("status.pc >= forever and status.pc < recurse"));
}

/* catches: a breakpoint or a step of the user that a line loses. */
UTEST(console, breakpoints_of_the_user_stay)
{
    Client c;
    c.at_main();
    c.at("second:");
    ASSERT_TEXT("!the program stopped at $", c.line("wait 0").substr(0, 25));
    ASSERT_TEXT("> breakpoint ", c.happened("> breakpoint "));
    ASSERT_TEXT("True", c.line("status.pc == second"));
    /* One where a line of a held program ends has been seen. */
    ASSERT_TEXT("ok", c.line("run to second"));
    ASSERT_TEXT("> pause ", c.happened("> pause "));
    c.go();
    ASSERT_TEXT("breakpoint", c.stop().reason);

    /* The same where a line of a free program ends, which holds it once. */
    c.at("reset:");
    c.go();
    c.happened();
    auto line = c.type("run to both within 100000");
    ASSERT_TRUE(Client::waits(line));
    c.at("both:");
    dap::SetExpressionRequest goes;
    goes.expression = "goes";
    goes.value = "1";
    c.send(goes);
    ASSERT_TEXT("ok", Client::answer(std::move(line)));
    ASSERT_TEXT("pause", c.stop().reason);
    ASSERT_TEXT("pause ", c.happened("pause "));

    /* The step over a routine goes on after a line. */
    c.at("reset:");
    ASSERT_TEXT("ok", c.line("status.pc = to_castle"));
    c.happened();
    c.send(dap::StepOutRequest());
    ASSERT_TEXT("ok", c.line("status.x = 0"));
    ASSERT_TEXT("step", c.stop().reason);
}

/* catches: a program that exited and that the client shows as running, and names of
 * the program before. */
UTEST(console, a_program_that_exited)
{
    Client c;
    c.at_main();
    ASSERT_TEXT("ok", c.line("stop"));
    ASSERT_TEXT("exited", c.stop().reason);
    ASSERT_TEXT("> exited ", c.happened("> exited "));
    ASSERT_TEXT("False", c.line("status.running"));
    auto line = c.type("wait 0 within 100000");
    ASSERT_TRUE(Client::waits(line));
    ASSERT_TEXT("> ", c.happened("> "));
    c.pause();
    ASSERT_TEXT("!the program is not running", Client::answer(std::move(line)));
    ASSERT_TEXT("exited", c.stop().reason);
    c.go();
    ASSERT_TEXT("exited", c.stop().reason);
    c.happened();
    /* It begins where start: was. */
    const std::string start = std::to_string(c.at("reset:").id.value(0));
    ASSERT_TEXT("ok\nok\nok", c.line("load \"" TEST_STDIO "\"\ninput \"a\\n\"\nwait \"a\""));
    ASSERT_TEXT("> pause ", c.happened("> pause "));
    ASSERT_TEXT("ok", c.line("stop"));
    ASSERT_TEXT("exited", c.stop().reason);
    /* The breakpoint on start: has no place in that program, which the client
     * was told, and has its place again in this one. */
    ASSERT_TEXT("ok", c.line("load \"" TEST_FIXTURE "\""));
    ASSERT_TEXT("> exited > breakpoint ", c.happened("> exited > breakpoint "));
    {
        std::lock_guard<std::mutex> lk(c.mutex);
        ASSERT_TEXT("changed " + start + " unverified: line " + std::to_string(line_of("reset:")) + " has no code|changed " +
                        start + "|",
                    c.changes);
    }
    ASSERT_TEXT("True", c.line("status.pc == reset"));
    ASSERT_TEXT("ok", c.line("stop"));
    ASSERT_TEXT("exited", c.stop().reason);
    c.at("main:");
    c.happened();
    ASSERT_TEXT("ok", c.line("load \"" TEST_FIXTURE "\""));
    ASSERT_TEXT("breakpoint", c.stop().reason);
    ASSERT_TEXT("> breakpoint ", c.happened("> breakpoint "));
    ASSERT_TEXT("True", c.line("status.pc == main"));
}

UTEST(console, what_the_program_prints_is_in_both)
{
    Client c(TEST_STDIO);
    c.configured();
    ASSERT_TEXT("ok", c.line("input \"hi\\n\""));
    ASSERT_TEXT("ok", c.line("wait \"hi\\n\""));
    ASSERT_TEXT("\"err\\n\"", c.line("stderr"));
    c.happened();
    std::lock_guard<std::mutex> lk(c.mutex);
    ASSERT_TEXT("hi\n|", c.output); /* whole, though each byte is a write of its own */
}

/* catches: colors and other sequences of a terminal in a console that is none. */
UTEST(console, only_the_text_of_the_program_comes)
{
    Client c(TEST_STDIO);
    c.configured();
    std::string lines;
    for (char ch : std::string("\x1B[0;37;40m\x1B]104\aa\x1B(Bb\x1B[?25lc\x1BY  d\x1BPno\n\x1B\\e\x1B[1\x18" "f\t\x01\x7F.\r\n"))
        lines += "poke $FFE1 " + std::to_string((unsigned char)ch) + "\n";
    ASSERT_TEXT("ok", c.line(lines).substr(0, 2));
    ASSERT_TEXT("True", c.line("\"[0;37;40m\" in stdout"));
    c.happened();
    std::lock_guard<std::mutex> lk(c.mutex);
    ASSERT_TEXT("abcdef\t.\n|", c.output);
}

