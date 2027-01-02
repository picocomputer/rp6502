/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * DAP (Debug Adapter Protocol) server over stdio, built on google/cppdap. VS
 * Code (hosted by the stock lldb-dap extension) spawns us with --dap and drives
 * debugging over stdin/stdout. This is the MACHINE level: registers, memory,
 * disassembly, instruction stepping and instruction (address) breakpoints, plus
 * the launch/continue/pause lifecycle and program output. Source-line mapping
 * (DWARF) is layered on in a later phase.
 *
 * Threading: cppdap reads messages on its own thread, so handlers run there.
 * They MARSHAL state changes to the main (emulation) thread via a command queue
 * drained by dap_pump() — the only thread that advances the CPU. Handlers that
 * READ machine state (registers/memory/stack) do so directly: VS Code only asks
 * once we are stopped (the CPU is then idle), so the reads are race-free.
 */

#include "dap/io.h"
#include "dap/protocol.h"
#include "dap/session.h"

#include "core/dap/dap_view.h"

extern "C"
{
#include "core/str/oem.h"
#include "core/sys/proc.h"
#include "core/dap/dbg.h"
#include "core/com/manifold.h"
#include "core/wdc/bus.h"
#include "core/wdc/cpu.h"
#include "core/sys/sys.h"
#include "core/wdc/sram.h"
#include "core/dap/dap.h"
#include "core/sys/debug_log.h"
#include "core/dap/program.h"
#include "core/sys/xram.h"
#include "host/sokol/cli/class.h"
#include "host/sokol/cli/complete.h"
#include "host/sokol/cli/names.h"
#include "host/sokol/cli/script.h"
}
#include "chips/chips/w65c02.h"
#include "chips/util/w65c02dasm.h"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>
#include <unistd.h>

/* ---- a custom launch request carrying the RP6502 config VS Code passes ---- */
namespace dap
{
struct RP6502LaunchRequest : public LaunchRequest
{
    optional<string> program;     /* the .rp6502 to load + run */
    optional<array<string>> args; /* the program's argv[1..] */
    optional<string> elf;         /* what is known of the program, or the .elf beside it */
    optional<boolean> stopOnEntry;
    optional<boolean> stopOnExit; /* keep the session stopped (not terminated) on exit */
};
DAP_DECLARE_STRUCT_TYPEINFO(RP6502LaunchRequest);
DAP_IMPLEMENT_STRUCT_TYPEINFO_EXT(RP6502LaunchRequest, LaunchRequest, "launch",
                                  DAP_FIELD(program, "program"),
                                  DAP_FIELD(args, "args"),
                                  DAP_FIELD(elf, "elf"),
                                  DAP_FIELD(stopOnEntry, "stopOnEntry"),
                                  DAP_FIELD(stopOnExit, "stopOnExit"));
} // namespace dap

namespace
{

std::unique_ptr<dap::Session> g_session;

std::mutex g_mtx;
std::vector<std::function<void()>> g_queue; /* the machine thread's work */

/* The host's lock on the machine, and its wake for the thread that runs it
 * (dap_set_host). Every reader-thread handler that reads or writes the
 * machine or the source maps holds the lock, as the machine's own thread does
 * whenever it runs, so neither sees the other's work half done. */
void (*g_host_lock)(void);
void (*g_host_unlock)(void);
void (*g_host_wake)(void);

struct machine_lock
{
    machine_lock()
    {
        if (g_host_lock)
            g_host_lock();
    }
    ~machine_lock()
    {
        if (g_host_unlock)
            g_host_unlock();
    }
    machine_lock(const machine_lock &) = delete;
    machine_lock &operator=(const machine_lock &) = delete;
};

void wake_machine()
{
    if (g_host_wake)
        g_host_wake();
}

/* What goes to the client from the machine's side waits here, in order, and
 * is sent by dap_send once the machine lock is let go: a client slow to read
 * blocks the write, and must not block the machine and the window with it. */
std::mutex g_outbox_mtx;
std::vector<std::function<void()>> g_outbox;

void outbox(std::function<void()> fn)
{
    std::lock_guard<std::mutex> lk(g_outbox_mtx);
    g_outbox.push_back(std::move(fn));
}

template <typename T>
void outbox_send(const T &ev)
{
    outbox([ev]() {
        if (g_session)
            g_session->send(ev);
    });
}
/* Optional per-breakpoint semantics (condition/hit-count/logpoint). One
 * with none of these always stops. */
struct BpMeta
{
    std::string condition, logMessage;
    std::string hit;            /* the hit count as the client wrote it */
    std::string hitWrong;       /* what is wrong with it, or empty */
    std::set<std::string> told; /* the errors that the debug console has */
    enum HitOp { HIT_NONE, HIT_EQ, HIT_GE, HIT_GT, HIT_LT, HIT_LE, HIT_MULT } hitOp = HIT_NONE;
    long hitN = 0;
    unsigned long hits = 0;
    bool plain() const { return condition.empty() && logMessage.empty() && hitOp == HIT_NONE && hitWrong.empty(); }
};
/* What the editor asked for. Its place, and whether the program has one for
 * it, is in the table of dbg.c under its id, which the client has too. */
struct Bp
{
    int id = 0;
    BpMeta meta;
    int line = 0;         /* of a source breakpoint, as it was asked for */
    bool here = false;    /* the overlay made it, on an instruction of that line, where it stays */
    std::string function; /* of a function breakpoint */
    uint16_t addr = 0;    /* of an instruction breakpoint */
};
std::map<std::string, std::vector<Bp>> g_src_bps; /* source breakpoints, per file */
std::vector<Bp> g_instr_bps, g_func_bps;

/* Data breakpoints (watchpoints): a store/load into [addr, addr+width) trips a
 * stop. */
struct Watch
{
    int id = 0;
    BpMeta meta = {};
    std::string name; /* what it watches, when that is a name of the program */
};
std::vector<Watch> g_watches;

/* What the client gave the breakpoint with that id, or NULL for one that is
 * not the editor's. */
BpMeta *meta_of(int id)
{
    for (auto &kv : g_src_bps)
        for (Bp &bp : kv.second)
            if (bp.id == id)
                return &bp.meta;
    for (Bp &bp : g_instr_bps)
        if (bp.id == id)
            return &bp.meta;
    for (Bp &bp : g_func_bps)
        if (bp.id == id)
            return &bp.meta;
    for (Watch &w : g_watches)
        if (w.id == id)
            return &w.meta;
    return nullptr;
}

/* Takes the breakpoints of a request that is replaced out of the table. */
template <typename T>
void drop(std::vector<T> &bps)
{
    for (T &bp : bps)
        dbg_bp_remove(bp.id);
    bps.clear();
}

void drop_all()
{
    for (auto &kv : g_src_bps)
        drop(kv.second);
    g_src_bps.clear();
    drop(g_instr_bps);
    drop(g_func_bps);
    drop(g_watches);
}

/* Read a byte of 6502 memory — the callback the variable resolvers use to fetch
 * the live frame base (soft / C stack pointer). Only called while stopped. */
uint8_t dap_readmem(uint16_t a) { return sram[a]; }

/* An address of a variable is in RAM, or from $10000 on in XRAM, as in the manual's
 * memory map. */
typedef uint32_t addr_t;
constexpr addr_t IN_XRAM = 0x10000;

uint8_t mem_read(addr_t a) { return a & IN_XRAM ? xram[a & 0xFFFF] : sram[a & 0xFFFF]; }
void mem_write(addr_t a, uint8_t v)
{
    if (a & IN_XRAM)
        xram[a & 0xFFFF] = v;
    else
    {
        overlays_wrote(program_overlays(), (uint16_t)a, v);
        sram[a & 0xFFFF] = v;
    }
}
/* Moves an address without leaving its memory. */
addr_t mem_at(addr_t a, uint32_t offset) { return (a & IN_XRAM) | ((a + offset) & 0xFFFF); }

bool src_addr_to_line(uint16_t addr, const char **file, int *line)
{
    return dwarf_line_addr_to_src(program_lines(), addr, file, line);
}
const char *src_addr_to_func(uint16_t addr) { return dwarf_line_addr_to_func(program_lines(), addr); }

/* addr -> source line, for dbg.c's source-level stepping (the machine thread). */
bool line_lookup(uint16_t addr, const char **file, int *line)
{
    program_look_at(addr);
    return src_addr_to_line(addr, file, line);
}

std::string base_name(const std::string &p)
{
    size_t s = p.find_last_of('/');
    return s == std::string::npos ? p : p.substr(s + 1);
}

std::atomic<bool> g_configured{false};
std::atomic<bool> g_client{false}; /* a client has said that it is there */
std::atomic<bool> g_quit{false};
bool g_reached_entry = false;
bool g_launch_done = false;
bool g_stop_on_entry = false;
bool g_stop_on_exit = true; /* present program exit as a stop, not a terminate */
bool g_terminated = false; /* the client knows that the program exited */
bool g_term_sent = false; /* a TerminatedEvent has gone out; don't repeat it at teardown */
bool g_launch_requested = false; /* a launch reached proc_exec_request; used to detect a load that never started */
bool g_shown_stopped = false;    /* what the client shows */
uint16_t g_shown_pc;
uint8_t g_shown_sp;
bool g_invalidates = false;      /* the client takes an InvalidatedEvent */
unsigned g_program = 0;          /* the program_generation() of what is kept here */
unsigned g_stop_gen = 0;         /* bumped on each client-visible stop */
unsigned g_varnodes_gen = ~0u;   /* the g_stop_gen g_varnodes were built for */
std::vector<std::string> g_default_args; /* ROM argv[1..] for launch requests that carry none */

void post(std::function<void()> fn)
{
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        g_queue.push_back(std::move(fn));
    }
    wake_machine();
}

w65c02_t *cpu() { return (w65c02_t *)cpu_chip(); }

const char *reason_str(int r)
{
    switch (r)
    {
    case DBG_REASON_BREAKPOINT:
        return "breakpoint";
    case DBG_REASON_STEP:
        return "step";
    case DBG_REASON_ENTRY:
        return "entry";
    case DBG_REASON_DATA:
        return "data breakpoint";
    default:
        return "pause";
    }
}

/* The reason of a stop at a breakpoint of the editor, by how it was set there. */
const char *origin_str(int origin)
{
    switch (origin)
    {
    case DBG_BP_FUNCTION:
        return "function breakpoint";
    case DBG_BP_INSTRUCTION:
        return "instruction breakpoint";
    case DBG_BP_DATA:
        return "data breakpoint";
    default:
        return "breakpoint";
    }
}

void out_flush();

std::string g_stop_wrong; /* the error of a breakpoint that this stop is for */

/* Tells the client that the program runs, unless it knows. */
void show_running()
{
    if (!g_shown_stopped)
        return;
    g_shown_stopped = false;
    dap::ContinuedEvent ev;
    ev.threadId = 1;
    ev.allThreadsContinued = true;
    outbox_send(ev);
}

void show_stopped(const std::string &reason, const std::string &description,
                  const dap::array<dap::integer> &ids = {})
{
    g_stop_gen++; /* a new stop: expandable-variable refs from the last one are stale */
    show_running();
    out_flush(); /* what the program said before it stopped, before the stop */
    dap::StoppedEvent ev;
    ev.reason = reason;
    ev.threadId = 1;
    ev.allThreadsStopped = true;
    if (!description.empty())
        ev.description = description;
    if (!ids.empty())
        ev.hitBreakpointIds = ids;
    outbox_send(ev);
    g_shown_stopped = true;
    g_shown_pc = dbg_stop_pc();
    g_shown_sp = w65c02_s(cpu());
}

std::string address_text(addr_t v);

/* A breakpoint of the overlay in the words of a stop. The client has no mark
 * for one, so the stop says whose it is. */
std::string window_text(const dbg_bp_t *bp)
{
    std::string text = "breakpoint of the emulator";
    if (bp->kind == DBG_BP_RUN)
        return text;
    if (bp->kind == DBG_BP_IRQ || bp->kind == DBG_BP_NMI)
        return text + (bp->kind == DBG_BP_IRQ ? ": IRQ" : ": NMI");
    char what[64];
    dbg_bp_what(bp, what, sizeof what);
    program_where_t w;
    if (bp->xram)
        program_where_xram(bp->addr, &w);
    else
        program_where(bp->addr, &w);
    const std::string place = w.label ? w.label : (bp->xram ? "XRAM " : "") + address_text(bp->addr);
    return text + ": " + place + ": " + what; /* "turns: Byte == $05", "turns: Written" */
}

/* A stop at breakpoints names those of the editor by their ids, and has the
 * reason of one of them. One at breakpoints of the overlay alone says so. */
void send_stopped(int reason)
{
    program_look();
    std::string why = reason_str(reason), description = g_stop_wrong, local;
    dap::array<dap::integer> ids;
    for (int i = 0; (reason == DBG_REASON_BREAKPOINT || reason == DBG_REASON_DATA) && i < dbg_bp_count(); i++)
    {
        const dbg_bp_t *bp = dbg_bp_at(i);
        if (!bp->stopped)
            continue;
        if (bp->origin == DBG_BP_WINDOW)
            local = window_text(bp);
        else
        {
            if (ids.empty())
                why = origin_str(bp->origin);
            ids.push_back(bp->of ? bp->of : bp->id);
        }
    }
    if (ids.empty() && description.empty())
        description = local;
    show_stopped(why, description, ids);
    g_stop_wrong.clear();
}

/* dbg.c stopped callback — fires on the machine thread, under the machine
 * lock, when execution halts. */
void on_stopped(int reason, uint16_t pc)
{
    (void)pc;
    /* The internal entry stop (used to hold the program during configuration) is
     * resolved by dap_pump once configurationDone has arrived. */
    if (reason == DBG_REASON_ENTRY && !g_launch_done)
    {
        g_reached_entry = true;
        return;
    }
    send_stopped(reason);
}

/* Program output -> the Debug Console: one OutputEvent per category per
 * frame rather than one per byte. The buffer grows to its high-water mark
 * and stays there. The taps feed it from the machine thread; a log line can
 * come from any, so the lock. */
char *g_out_buf;
size_t g_out_len, g_out_cap;
const char *g_out_category = "stdout";
std::mutex g_out_mutex;

void out_flush_locked()
{
    if (g_out_len && g_session)
    {
        dap::OutputEvent ev;
        ev.category = g_out_category;
        ev.output = std::string(g_out_buf, g_out_len);
        outbox_send(ev);
    }
    g_out_len = 0;
}

void out_flush()
{
    std::lock_guard<std::mutex> lock(g_out_mutex);
    out_flush_locked();
}

void out_select_locked(const char *category)
{
    if (strcmp(g_out_category, category) != 0)
    {
        out_flush_locked();
        g_out_category = category;
    }
}

void out_reserve_locked(size_t len)
{
    if (g_out_len + len > g_out_cap)
    {
        size_t cap = g_out_cap ? g_out_cap : 4096;
        while (cap < g_out_len + len)
            cap *= 2;
        g_out_buf = (char *)realloc(g_out_buf, cap);
        g_out_cap = cap;
    }
}

void out_append(const char *category, const char *utf8, size_t len)
{
    std::lock_guard<std::mutex> lock(g_out_mutex);
    out_select_locked(category);
    out_reserve_locked(len);
    memcpy(g_out_buf + g_out_len, utf8, len);
    g_out_len += len;
}

extern "C" void dap_log(int level, const char *category, const char *fmt, va_list ap)
{
    static const char *const names[] = RP6502_LOG_LEVEL_NAMES;
    va_list sizing;
    va_copy(sizing, ap);
    int text = vsnprintf(nullptr, 0, fmt, sizing);
    va_end(sizing);
    int head = snprintf(nullptr, 0, "%s %s: ", names[level], category);
    if (text < 0 || head < 0)
        return;
    std::lock_guard<std::mutex> lock(g_out_mutex);
    out_select_locked("stderr");
    out_reserve_locked((size_t)head + (size_t)text + 2); /* both NULs, one overwritten by the newline */
    g_out_len += (size_t)snprintf(g_out_buf + g_out_len, (size_t)head + 1, "%s %s: ", names[level], category);
    g_out_len += (size_t)vsnprintf(g_out_buf + g_out_len, (size_t)text + 1, fmt, ap);
    g_out_buf[g_out_len++] = '\n';
}

/* Whether a byte of the program is text, and no part of an escape sequence or a
 * control. The debug console is no terminal.
 *
 * This is col_adv in src/print.asm of BASIC, with the same states, and both follow
 * the VGA terminal. A change to one goes in the other. */
class Plain
{
public:
    bool text(uint8_t c)
    {
        if (c < 0x20)
        {
            if (c == 0x1B)
                state = AFTER_ESC;
            else if (c == 0x18 || c == 0x1A || (state == STRING && c == 0x07))
                state = NONE;
            return (c == '\n' || c == '\t') && state != STRING;
        }
        switch (state)
        {
        case NONE:
            return c != 0x7F;
        case AFTER_ESC:
            state = c == '[' ? CSI
                    : c == ']' || c == 'P' || c == 'X' || c == '^' || c == '_' ? STRING
                    : c == 'Y' ? VT52_ROW
                    : c < 0x30 ? INTERMEDIATE
                               : NONE;
            break;
        case CSI:
            if (c >= 0x40)
                state = NONE;
            break;
        case INTERMEDIATE:
            if (c >= 0x30)
                state = NONE;
            break;
        case VT52_ROW:
            state = VT52_COLUMN;
            break;
        case VT52_COLUMN:
            state = NONE;
            break;
        case STRING:
            break;
        }
        return false;
    }

private:
    enum
    {
        NONE,
        AFTER_ESC,
        CSI,          /* to its final byte */
        STRING,       /* OSC, DCS, SOS, PM or APC, to BEL or ESC \ */
        INTERMEDIATE, /* as in ESC ( 0, to its final byte */
        VT52_ROW,
        VT52_COLUMN,
    } state = NONE;
};

/* The program's own streams, raw bytes in the active OEM code page; the
 * JSON wants UTF-8, or a high byte (CP437 0x81 'ü') makes a malformed
 * OutputEvent. A line goes out when it is whole, because the user types between
 * them. What is not whole yet is seen with the language's own stdout and stderr. */
constexpr size_t OUT_LINE_MAX = 4096;
void std_tap(int fd, const char *buf, int len)
{
    static struct
    {
        Plain plain;
        std::string line;
    } streams[2];
    script_output(fd, buf, len);
    auto &stream = streams[fd == STDERR_FILENO];
    for (int i = 0; i < len; i++)
    {
        const uint8_t c = (uint8_t)buf[i];
        if (!stream.plain.text(c))
            continue;
        char enc[3];
        stream.line.append(enc, (size_t)oem_to_utf8_char(c, enc));
        if (c != '\n' && stream.line.size() < OUT_LINE_MAX)
            continue;
        out_append(fd == STDERR_FILENO ? "stderr" : "stdout", stream.line.data(), stream.line.size());
        stream.line.clear();
    }
}

/* The inverse boundary: DAP JSON strings are UTF-8, the guest wants OEM. */
std::string oem_from_utf8_str(const std::string &u8)
{
    std::string oem;
    oem.reserve(u8.size());
    const char *p = u8.c_str();
    unsigned char b;
    while ((b = oem_from_utf8_next(&p)))
        oem.push_back((char)b);
    return oem;
}

addr_t parse_addr(const std::string &s)
{
    return (addr_t)strtoul(s.c_str(), nullptr, 0); /* "0x.." hex or decimal */
}

std::string hex16(addr_t v)
{
    char b[16];
    snprintf(b, sizeof b, "0x%04X", (unsigned)v);
    return b;
}

/* An address in a text for people, in the syntax of the language of the program.
 * The fields of the protocol have hex16. */
std::string address_text(addr_t v)
{
    if (!program_rp6asm())
        return hex16(v);
    char b[16];
    snprintf(b, sizeof b, "$%04X", (unsigned)v);
    return b;
}

std::string b64(const uint8_t *data, size_t n)
{
    static const char *T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < n; i += 3)
    {
        uint32_t v = (uint32_t)data[i] << 16;
        if (i + 1 < n)
            v |= (uint32_t)data[i + 1] << 8;
        if (i + 2 < n)
            v |= (uint32_t)data[i + 2];
        out += T[(v >> 18) & 63];
        out += T[(v >> 12) & 63];
        out += (i + 1 < n) ? T[(v >> 6) & 63] : '=';
        out += (i + 2 < n) ? T[v & 63] : '=';
    }
    return out;
}

/* One-instruction disassembly via w65c02dasm, capturing text + raw bytes. */
struct DasmCtx
{
    uint16_t pc;
    std::string text;
    std::string bytes;
};
uint8_t dasm_in(void *u)
{
    DasmCtx *c = (DasmCtx *)u;
    uint8_t b = sram[c->pc++];
    char h[4];
    snprintf(h, sizeof h, "%02X ", b);
    c->bytes += h;
    return b;
}
void dasm_out(char ch, void *u) { ((DasmCtx *)u)->text += ch; }

/* ---- variable inspection ----------------------------------------------------
 * Scopes: Locals (ref 2), Globals (ref 3), Registers (ref 1). Expandable
 * aggregates (arrays/structs/pointers) get a dynamic ref (1000+) into a per-stop
 * registry of {place, type} nodes, rebuilt each StackTrace. A C variable is
 * typed, and a program of cc65 has only sizes. */

/* Where a value is. Of one that the compiler took apart, place has the parts, and
 * at is how far into them this one is. */
struct Where
{
    addr_t addr = 0;
    bool addr_ok = true; /* false -> in no memory, or not in one piece */
    dwarf_place_t place = {};
    uint32_t at = 0;
    /* Without an address, a number whose bytes are all known: they are in
     * registers, or the compiler made them constants. */
    bool held = false;
    uint64_t value = 0;
};

/* Finds the value of a number that has no address. */
void hold(Where &w, const dtype_t *t)
{
    const dw_kind_t k = dwarf_type_kind(t);
    const uint32_t size = dwarf_type_extent(t);
    uint8_t bytes[8] = {};
    if (k == DW_KIND_STRUCT || k == DW_KIND_UNION || k == DW_KIND_ARRAY || !size || size > sizeof bytes ||
        (w.addr & IN_XRAM) || !dwarf_place_read(&w.place, w.at, size, dap_readmem, bytes))
        return;
    w.held = true;
    w.value = 0;
    for (uint32_t i = 0; i < size; i++)
        w.value |= (uint64_t)bytes[i] << (8 * i);
}

/* A member or an element, at an offset. */
Where part_of(const Where &w, uint32_t offset, const dtype_t *t)
{
    Where r = w;
    if (!w.place.count)
    {
        r.addr = mem_at(w.addr, offset);
        return r;
    }
    uint16_t addr = 0;
    r.at += offset;
    r.addr_ok = dwarf_place_at(&w.place, r.at, dwarf_type_extent(t), &addr);
    r.addr = addr;
    if (r.addr_ok)
        r.place = {};
    else
        hold(r, t);
    return r;
}

struct VarNode
{
    Where where;
    const dtype_t *type;
    std::string name; /* the variable with its parts, as in the source */
};
std::vector<VarNode> g_varnodes; /* index i -> variablesReference 1000+i */
/* The same for the debug overlay's windows (dap_view.h), apart from the
 * editor's, and where var_ref puts a node: the editor's but while the overlay
 * asks. */
std::vector<VarNode> g_viewnodes;
std::vector<VarNode> *g_nodes = &g_varnodes;
std::vector<uint32_t> g_viewsizes; /* the bytes of each variable made for the overlay, in order */

int var_ref(const Where &w, const dtype_t *t, const std::string &name)
{
    g_nodes->push_back({w, t, name});
    return 1000 + (int)g_nodes->size() - 1;
}

/* A call-stack frame, rebuilt each StackTrace: src_pc is the address whose source
 * line/function names the frame (frame 0 = the stopped PC; a caller = the JSR it
 * called from), ip is the machine instruction pointer to show. Frame id = the
 * index into g_frames; ScopesRequest.frameId selects it. */
struct Frame
{
    uint16_t src_pc;
    uint16_t ip;
    uint16_t base;  /* reconstructed soft/C stack frame base for locals */
    bool base_ok;   /* false -> frame-relative locals can't be resolved here */
};
std::vector<Frame> g_frames;

/* variablesReference scheme: 1 = Registers, 3 = Globals, 1000+ = expandable
 * aggregate nodes; a frame's Locals scope is LOCALS_REF_BASE + frameId (a band
 * clear of those, sized past the unwind's 64-frame cap). */
constexpr int64_t LOCALS_REF_BASE = 200;
constexpr int64_t LOCALS_REF_SPAN = 256;

/* Name-resolution context for one frame. have_base false => compute the base live
 * from pc (valid only for the innermost frame); true => use the base
 * unwind_stack() found. */
struct FrameCtx
{
    uint16_t pc = 0;
    uint16_t base = 0;
    bool base_ok = false;
    bool have_base = false;
    bool running = true; /* the innermost frame, whose registers the CPU has */
};

/* Map a client frameId to its resolution context. Falls back to the innermost
 * frame (live base) when the stack hasn't been unwound or the id is out of range.
 * Caller holds the machine lock. */
FrameCtx frame_ctx(int64_t frameId)
{
    FrameCtx fc;
    if (frameId >= 0 && (size_t)frameId < g_frames.size())
    {
        fc.pc = g_frames[(size_t)frameId].src_pc;
        fc.base = g_frames[(size_t)frameId].base;
        fc.base_ok = g_frames[(size_t)frameId].base_ok;
        fc.have_base = true;
        fc.running = frameId == 0;
    }
    else
        fc.pc = dbg_stop_pc();
    return fc;
}

/* A 6502 stack slot holds a JSR return address when a JSR (0x20) sits at pushed−2
 * and its operand is EXACTLY a known function's entry. Requiring the entry (not
 * merely an in-range address) is what makes the scan below safe: register/data
 * bytes practically never form a JSR pointing at a real entry, so no frame is
 * fabricated. Caller holds the machine lock (the source map reads). */
bool stack_return_target(uint16_t pushed)
{
    uint16_t jsr = (uint16_t)(pushed - 2);
    if (sram[jsr] != 0x20)
        return false;
    uint16_t target = (uint16_t)(sram[(uint16_t)(jsr + 1)] | (sram[(uint16_t)(jsr + 2)] << 8));
    const char *fn = src_addr_to_func(target);
    uint16_t entry;
    return fn && dwarf_line_func_addr(program_lines(), fn, &entry, nullptr) && entry == target;
}

/* Moves regs from a frame that no debug information describes to its caller, by
 * scanning the hardware stack for the next return address. Bytes that a function
 * saved there can lie before it, so the scan steps over a few. False when none
 * is found: too few frames, never an invented one. Caller holds the machine
 * lock. */
constexpr int UNWIND_SCAN_MAX = 16;
bool scan_for_caller(dwarf_regs_t *regs)
{
    int s = (regs->s & 0xff) + 1;
    for (int skip = 0; skip <= UNWIND_SCAN_MAX && s + skip < 0xff; skip++)
    {
        uint16_t slot = (uint16_t)(0x100 + s + skip);
        uint16_t pushed = (uint16_t)(sram[slot] | (sram[slot + 1] << 8));
        if (!stack_return_target(pushed))
            continue;
        *regs = {};
        regs->at = pushed;
        regs->pc = (uint16_t)(pushed + 1);
        regs->s = (uint16_t)(slot + 1);
        return true;
    }
    return false;
}

void unwind_into(std::vector<Frame> &g_frames);

/* Fills g_frames, outward from the stopped instruction. A frame that llvm-mos or
 * rp6asm.py described is left exactly; only code without call frame information,
 * which is all of cc65's, is scanned. Caller holds the machine lock. */
void unwind_stack()
{
    unwind_into(g_frames);
}

void unwind_into(std::vector<Frame> &g_frames)
{
    dwarf_regs_t regs = {};
    regs.pc = regs.at = dbg_stop_pc();
    regs.s = (uint16_t)(0x100 | w65c02_s(cpu()));
    program_look();
    const dwarf_info_t *info = program_info();
    const dwarf_frame_t *frames = program_frames();
    if (info)
    {
        regs.rs0 = dwarf_info_rs(info, 0, dap_readmem);
        regs.rs15 = dwarf_info_rs(info, 15, dap_readmem);
        regs.rs0_ok = regs.rs15_ok = true;
    }
    g_frames.clear();
    while (g_frames.size() < 64)
    {
        Frame f = {regs.at, regs.pc, 0, false};
        int32_t offset;
        int rs = dwarf_info_frame_reg(info, regs.at, &offset);
        if (rs == 0)
        {
            f.base = (uint16_t)(regs.rs0 + offset);
            f.base_ok = regs.rs0_ok;
        }
        else if (rs == 15)
        {
            f.base = (uint16_t)(regs.rs15 + offset);
            f.base_ok = regs.rs15_ok;
        }
        g_frames.push_back(f);
        if (!dwarf_frame_has(frames, regs.at))
        {
            /* A function of cc65 without parameters found c_sp as it leaves it. */
            bool same = f.base_ok && dwarf_info_no_parameters(info, regs.at);
            if (!scan_for_caller(&regs))
                break;
            regs.rs0 = f.base;
            regs.rs0_ok = same;
        }
        /* What was entered by a jump can have no function symbol. */
        else if (!dwarf_frame_step(frames, &regs, dap_readmem) ||
                 (!src_addr_to_func(regs.at) && !dwarf_frame_has(frames, regs.at)))
            break;
    }
}

uint64_t mem_le(addr_t addr, int n)
{
    uint64_t v = 0;
    for (int i = 0; i < n && i < 8; i++)
        v |= (uint64_t)mem_read(mem_at(addr, (uint32_t)i)) << (8 * i);
    return v;
}

/* Sign-extend the low bits of raw to a full int64_t (the test guards the
 * shift-by-64 UB). */
int64_t sign_extend(uint64_t raw, int bits)
{
    if (bits < 64 && (raw & ((uint64_t)1 << (bits - 1))))
        return (int64_t)(raw | (~(uint64_t)0 << bits));
    return (int64_t)raw;
}

/* The n bytes of a value, from memory or as they are held. */
uint64_t where_le(const Where &w, int n)
{
    if (w.addr_ok)
        return mem_le(w.addr, n);
    return n < 8 ? w.value & ~(~(uint64_t)0 << (8 * n)) : w.value;
}

/* A number of sz bytes, or the bits of a bit field. */
uint64_t load_bits(const Where &w, const dtype_t *t, int sz, int *bits)
{
    int at;
    *bits = dwarf_type_bits(t, &at);
    if (*bits)
        return (where_le(w, (int)dwarf_type_extent(t)) >> at) & (~(uint64_t)0 >> (64 - *bits));
    *bits = sz * 8;
    return where_le(w, sz);
}

std::string char_repr(uint8_t c)
{
    char b[8];
    switch (c)
    {
    case '\n': return "'\\n'";
    case '\r': return "'\\r'";
    case '\t': return "'\\t'";
    case 0: return "'\\0'";
    }
    if (c == '\\' || c == '\'') { snprintf(b, sizeof b, "'\\%c'", c); return b; }
    if (c >= 0x20 && c < 0x7f) { snprintf(b, sizeof b, "'%c'", c); return b; }
    snprintf(b, sizeof b, "'\\x%02X'", c);
    return b;
}

/* A NUL-terminated string at addr (up to max bytes), quoted + escaped. */
std::string str_repr(addr_t addr, int max)
{
    std::string s = "\"";
    for (int i = 0; i < max; i++)
    {
        uint8_t c = mem_read(mem_at(addr, (uint32_t)i));
        if (!c) break;
        if (c == '"' || c == '\\') { s += '\\'; s += (char)c; }
        else if (c >= 0x20 && c < 0x7f) s += (char)c;
        else { char b[8]; snprintf(b, sizeof b, "\\x%02X", c); s += b; }
    }
    s += "\"";
    return s;
}

bool is_char_type(const dtype_t *t)
{
    return t && dwarf_type_kind(t) == DW_KIND_BASE && dwarf_type_size(t) == 1 &&
           (dwarf_type_encoding(t) == DW_ATE_signed_char ||
            dwarf_type_encoding(t) == DW_ATE_unsigned_char);
}

std::string base_value(const Where &where, const dtype_t *t)
{
    int enc = dwarf_type_encoding(t);
    int sz = (int)dwarf_type_size(t);
    if (sz <= 0) sz = 1;
    char b[48];
    if (enc == DW_ATE_float)
    {
        if (sz == 8) { uint64_t u = where_le(where, 8); double d; memcpy(&d, &u, 8); snprintf(b, sizeof b, "%g", d); }
        else { uint32_t u = (uint32_t)where_le(where, 4); float fv; memcpy(&fv, &u, 4); snprintf(b, sizeof b, "%g", (double)fv); }
        return b;
    }
    int bits;
    uint64_t raw = load_bits(where, t, sz, &bits);
    if (enc == DW_ATE_boolean)
        return raw ? "true" : "false";
    if (enc == DW_ATE_signed || enc == DW_ATE_signed_char)
    {
        int64_t s = sign_extend(raw, bits);
        if (enc == DW_ATE_signed_char)
        {
            snprintf(b, sizeof b, " (%lld)", (long long)s);
            return char_repr((uint8_t)raw) + b;
        }
        snprintf(b, sizeof b, "%lld", (long long)s);
        return b;
    }
    if (enc == DW_ATE_unsigned_char)
    {
        snprintf(b, sizeof b, " (%llu)", (unsigned long long)raw);
        return char_repr((uint8_t)raw) + b;
    }
    snprintf(b, sizeof b, "%llu", (unsigned long long)raw);
    return b;
}

bool type_expandable(const dtype_t *t)
{
    if (!t) return false;
    switch (dwarf_type_kind(t))
    {
    case DW_KIND_ARRAY: { uint32_t c; dwarf_type_element(t, &c); return c > 0; }
    case DW_KIND_STRUCT:
    case DW_KIND_UNION: return dwarf_type_member_count(t) > 0;
    case DW_KIND_POINTER:
    {
        const dtype_t *p = dwarf_type_pointee(t);
        return p && dwarf_type_kind(p) != DW_KIND_VOID;
    }
    default: return false;
    }
}

/* Build a DAP Variable for (name, where, type). type == nullptr -> an untyped
 * hex word (the cc65 path): `width` bytes wide (1/2/4), defaulting to 2. path is
 * the whole name of a part. */
/* What a structure or an array of assembly has, for the line that it is on. Empty when it
 * cannot be read. */
std::string contents_shown(const Where &where, const dtype_t *t)
{
    value_pool_t pool = {};
    const value_place_t at = {.there = true, .xram = (where.addr & IN_XRAM) != 0, .overlay = OVERLAY_NONE};
    const value_t v = value_symbol((uint16_t)where.addr, t, &at);
    const char *text = names_contents(&pool, &v, true);
    const std::string shown = text ? text : "";
    value_clear(&pool);
    return shown;
}

dap::Variable make_var(const std::string &name, const Where &where, const dtype_t *t,
                       int width = 0, const std::string &path = "")
{
    dap::Variable v;
    v.name = name;
    v.variablesReference = 0;
    if (g_nodes == &g_viewnodes)
        g_viewsizes.push_back(t ? dwarf_type_extent(t) : (uint32_t)((width == 1 || width == 4) ? width : 2));
    if (t) v.type = dwarf_type_name(t);
    if (!where.addr_ok && !where.held)
    {
        dw_kind_t k = dwarf_type_kind(t);
        bool parts = k == DW_KIND_STRUCT || k == DW_KIND_UNION || k == DW_KIND_ARRAY;
        if (!where.place.count)
            v.value = "<optimized out>";
        else if (parts && type_expandable(t))
        {
            v.value = dwarf_type_name(t);
            v.variablesReference = var_ref(where, t, path.empty() ? name : path);
        }
        else if (dwarf_place_in_caller(&where.place, where.at, dwarf_type_extent(t)))
            v.value = "<in a register that the called function may use>";
        else
            v.value = "<not in memory as it is declared>";
        return v;
    }
    const addr_t addr = where.addr;
    if (where.addr_ok)
        v.memoryReference = hex16(addr);
    if (!t)
    {
        int w = (width == 1 || width == 2 || width == 4) ? width : 2;
        const char *fmt = w == 1 ? "0x%02X" : w == 4 ? "0x%08X" : "0x%04X";
        char b[24];
        snprintf(b, sizeof b, fmt, (unsigned)mem_le(addr, w));
        v.value = b;
        return v;
    }
    switch (dwarf_type_kind(t))
    {
    case DW_KIND_BASE: v.value = base_value(where, t); break;
    case DW_KIND_ENUM:
    {
        int sz = (int)dwarf_type_size(t);
        if (sz <= 0) sz = 2;
        int bits;
        int64_t val = (int64_t)load_bits(where, t, sz, &bits);
        const char *en = dwarf_type_enum_name(t, val);
        char b[48];
        if (en) { snprintf(b, sizeof b, " (%lld)", (long long)val); v.value = std::string(en) + b; }
        else { snprintf(b, sizeof b, "%lld", (long long)val); v.value = b; }
        break;
    }
    case DW_KIND_POINTER:
    {
        uint16_t tgt = (uint16_t)where_le(where, 2);
        char b[24];
        snprintf(b, sizeof b, "0x%04X", tgt);
        v.value = b;
        if (is_char_type(dwarf_type_pointee(t)) && tgt)
            v.value += " " + str_repr(tgt, 64);
        break;
    }
    case DW_KIND_ARRAY:
    {
        uint32_t c;
        const dtype_t *e = dwarf_type_element(t, &c);
        v.value = is_char_type(e) ? str_repr(addr, (int)c) : std::string(dwarf_type_name(t));
        break;
    }
    case DW_KIND_STRUCT:
    case DW_KIND_UNION: v.value = dwarf_type_name(t); break;
    default:
    {
        char b[24];
        snprintf(b, sizeof b, "0x%04X", (unsigned)where_le(where, 2));
        v.value = b;
        break;
    }
    }
    if (type_expandable(t))
        v.variablesReference = var_ref(where, t, path.empty() ? name : path);
    if (program_rp6asm() && v.variablesReference)
        if (const std::string shown = contents_shown(where, t); !shown.empty())
            v.value = shown;
    return v;
}

/* The parts of a node: count of them from the one numbered first, and all of
 * them without the two. */
std::vector<dap::Variable> expand_node(VarNode n, size_t first = 0, size_t count = SIZE_MAX)
{
    std::vector<dap::Variable> out;
    const dtype_t *t = n.type;
    if (!t) return out;
    switch (dwarf_type_kind(t))
    {
    case DW_KIND_ARRAY:
    {
        uint32_t c;
        const dtype_t *e = dwarf_type_element(t, &c);
        uint32_t es = e ? dwarf_type_size(e) : 1;
        if (!es) es = 1;
        uint32_t lim = c > 256 ? 256 : c;
        for (size_t i = first; i < lim && i - first < count; i++)
        {
            char nm[24];
            snprintf(nm, sizeof nm, "[%u]", (unsigned)i);
            out.push_back(make_var(nm, part_of(n.where, (uint32_t)i * es, e), e, 0, n.name + nm));
        }
        if (c > lim && first <= lim && lim - first < count)
        {
            dap::Variable more;
            more.name = "...";
            char b[32];
            snprintf(b, sizeof b, "%u more", c - lim);
            more.value = b;
            more.variablesReference = 0;
            out.push_back(more);
        }
        break;
    }
    case DW_KIND_STRUCT:
    case DW_KIND_UNION:
    {
        int m = dwarf_type_member_count(t);
        size_t at = 0; /* the number of the next one */
        for (int i = 0; i < m; i++)
        {
            const char *nm;
            uint32_t off;
            const dtype_t *mt;
            if (!dwarf_type_member(t, i, &nm, &off, &mt))
                continue;
            if (at >= first && at - first < count)
                out.push_back(make_var(nm ? nm : "", part_of(n.where, off, mt), mt, 0, n.name + "." + (nm ? nm : "")));
            at++;
        }
        break;
    }
    case DW_KIND_POINTER:
    {
        if (first)
            break;
        Where tgt;
        tgt.addr = (uint16_t)where_le(n.where, 2);
        out.push_back(make_var("*", tgt, dwarf_type_pointee(t)));
        break;
    }
    default: break;
    }
    return out;
}

/* ---- expression evaluation --------------------------------------------------
 * The expressions of a program that rp6asm.py made are those of the script language
 * (script.h). For any other program there is a small C-ish evaluator shared by
 * EvaluateRequest (watch/hover), SetVariable/SetExpression (target + RHS), and
 * breakpoint conditions. Reuses the DWARF/cc65 symbol resolvers, the dtype_t graph,
 * and make_var() for formatting. Both read sram[] + the source map, so every caller
 * holds the machine lock: the reader thread's handlers and the condition filter on
 * the machine's. cc65 has no type graph, so member/typed-index there report an honest
 * error. */

struct EvalResult : Where
{
    bool ok = false;
    std::string err;
    std::string what;              /* how it was written, for a message */
    bool lvalue = false;           /* where it is, type and width describe a memory object */
    const dtype_t *type = nullptr; /* null on the cc65 (untyped) path */
    int width = 2;                 /* byte width when type == null */
    int64_t ival = 0;              /* value of a computed rvalue */
    bool big = false;              /* ival has the bits of a uint64_t */
    bool has_ival = false;         /* true -> rvalue, not a memory lvalue */
};

EvalResult ev_rvalue(int64_t v, bool big = false)
{
    EvalResult r;
    r.ok = true;
    r.has_ival = true;
    r.ival = v;
    r.big = big;
    r.width = 2;
    return r;
}

/* A number of C in 64 bits. Only a uint64_t has no sign, and what one is worked out
 * with has none either. */
struct Number
{
    int64_t bits = 0;
    bool big = false;
};

int64_t load_scalar(const EvalResult &e)
{
    if (e.has_ival) return e.ival;
    if (!e.addr_ok && !e.held) return 0;
    int sz = e.type ? (int)dwarf_type_size(e.type) : e.width;
    if (sz <= 0 || sz > 8) sz = 2;
    int bits;
    uint64_t raw = load_bits(e, e.type, sz, &bits);
    if (e.type && dwarf_type_kind(e.type) == DW_KIND_BASE)
    {
        int enc = dwarf_type_encoding(e.type);
        if (enc == DW_ATE_signed || enc == DW_ATE_signed_char)
            return sign_extend(raw, bits);
    }
    return (int64_t)raw;
}

Number load_number(const EvalResult &e)
{
    if (e.has_ival) return {e.ival, e.big};
    int at;
    const int bits = dwarf_type_bits(e.type, &at);
    return {load_scalar(e), dwarf_type_kind(e.type) == DW_KIND_BASE && dwarf_type_encoding(e.type) == DW_ATE_unsigned &&
                                dwarf_type_size(e.type) == 8 && (!bits || bits == 64)};
}

std::string number_text(const Number &n)
{
    return n.big ? std::to_string((uint64_t)n.bits) : std::to_string(n.bits);
}

/* Write value to the little-endian bytes of e, or to its bits. */
void store_scalar(const EvalResult &e, int64_t value)
{
    int at, bits = dwarf_type_bits(e.type, &at);
    int sz = e.type ? (int)dwarf_type_extent(e.type) : e.width;
    if (sz <= 0 || sz > 8) sz = 2;
    uint64_t v = (uint64_t)value;
    if (bits)
    {
        uint64_t mask = (~(uint64_t)0 >> (64 - bits)) << at;
        v = (mem_le(e.addr, sz) & ~mask) | ((v << at) & mask);
    }
    for (int i = 0; i < sz; i++)
        mem_write(mem_at(e.addr, (uint32_t)i), (uint8_t)(v >> (8 * i)));
}

/* The frame base of the innermost frame. */
bool live_frame_base(uint16_t pc, uint16_t *base)
{
    int32_t offset;
    int rs = dwarf_info_frame_reg(program_info(), pc, &offset);
    if (rs < 0)
        return false;
    *base = (uint16_t)(dwarf_info_rs(program_info(), rs, dap_readmem) + offset);
    return true;
}

bool visible(const dwarf_var_t &v) { return overlays_visible(program_overlays(), v.overlay); }
Where where_is(const dwarf_var_t &v)
{
    Where w;
    w.addr = v.addr | (v.xram ? IN_XRAM : 0);
    w.addr_ok = v.addr_ok;
    if (!v.addr_ok)
    {
        w.place = v.place;
        hold(w, v.type);
    }
    return w;
}

/* The locals of a function that cover pc, and with them the parameters. running
 * is for the innermost frame, whose registers the CPU has. */
std::vector<dwarf_var_t> locals_at(uint16_t pc, uint16_t base, bool base_ok, bool running)
{
    std::vector<dwarf_var_t> found(512);
    const uint8_t axy[3] = {w65c02_a(cpu()), w65c02_x(cpu()), w65c02_y(cpu())};
    found.resize((size_t)dwarf_info_locals(program_info(), pc, base, base_ok, running ? axy : nullptr,
                                           found.data(), (int)found.size()));
    return found;
}

/* A local, or a global of what is loaded. */
bool resolve_variable(const std::string &name, const FrameCtx &fc, EvalResult &r)
{
    uint16_t fb = fc.base;
    bool fb_ok = fc.have_base ? fc.base_ok : live_frame_base(fc.pc, &fb);
    const dwarf_var_t *found = nullptr;
    std::vector<dwarf_var_t> locals = locals_at(fc.pc, fb, fb_ok, fc.running);
    for (const dwarf_var_t &v : locals)
        if (!found && name == v.name)
            found = &v;
    int n;
    const dwarf_var_t *globals = dwarf_info_globals(program_info(), &n);
    for (int i = 0; i < n && !found; i++)
        if (visible(globals[i]) && name == globals[i].name)
            found = &globals[i];
    if (!found)
        return false;
    static_cast<Where &>(r) = where_is(*found);
    r.ok = r.lvalue = true;
    r.what = name;
    r.type = found->type;
    return true;
}

/* A variable, or any other name of the program: a #define, a label, a function. */
bool resolve_ident(const std::string &name, const FrameCtx &fc, EvalResult &r)
{
    if (resolve_variable(name, fc, r))
        return true;
    program_value_t value;
    char why[256];
    if (!program_look_up(name.c_str(), name.size(), &value, why, sizeof why))
    {
        r.err = why;
        return false;
    }
    if (value.is_class || !value.has_value)
    {
        r.err = value.is_class ? "symbol '" + name + "' is not defined" : "'" + name + "' is not in the linked program";
        return false;
    }
    if (!value.define && !overlays_visible(program_overlays(), value.overlay))
    {
        r.err = "overlay '" + std::string(program_overlays()->at[value.overlay].name) + "' is not loaded";
        return false;
    }
    r = ev_rvalue(value.value | (!value.define && value.xram ? IN_XRAM : 0));
    return true;
}

struct Eval
{
    const char *p;
    const char *start = nullptr;
    FrameCtx fc;
    int depth = 0;
    bool err = false;
    bool only_read = false; /* finds what is wrong in the text, and looks nothing up */
    std::string errmsg;

    /* Bound native recursion: the descent re-enters through expr() (parentheses,
     * '[' index) and unary() (prefix operators), so a pathological expression like
     * "((((...))))" or "----x" would otherwise overflow the C stack. */
    static constexpr int MAX_DEPTH = 256;
    struct Depth
    {
        Eval &e;
        Depth(Eval &ev) : e(ev) { if (++e.depth > MAX_DEPTH) e.fail("maximum recursion depth exceeded"); }
        ~Depth() { --e.depth; }
    };

    static bool is_alpha(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'; }
    static bool is_dig(char c) { return c >= '0' && c <= '9'; }
    void skip() { while (*p == ' ' || *p == '\t') p++; }
    void fail(const std::string &m) { if (!err) { err = true; errmsg = m; } }

    /* Whether a value can be read. One that is held can, though it is not in memory. */
    static std::string missing(const EvalResult &v)
    {
        if (dwarf_place_in_caller(&v.place, v.at, dwarf_type_extent(v.type)))
            return "'" + v.what + "' is in a register that the called function may use";
        return "'" + v.what + "' is not in memory" + (v.place.count ? " as it is declared" : "");
    }
    bool there(const EvalResult &v)
    {
        if (v.addr_ok || v.held) return true;
        fail(missing(v));
        return false;
    }
    static std::string type_text(const dtype_t *t)
    {
        std::string s = t ? dwarf_type_name(t) : "void";
        while (!s.empty() && s.back() == ' ') s.pop_back(); /* a struct without a name */
        return "'" + s + "'";
    }

    /* What is at p, where something else has to be. */
    void unexpected(const char *wanted = "a value")
    {
        const char *s = p;
        if (*s)
        {
            if (is_alpha(*s) || is_dig(*s))
                while (is_alpha(*s) || is_dig(*s)) s++;
            else
                do s++; while ((*s & 0xC0) == 0x80);
            fail("invalid syntax: '" + std::string(p, s) + "'");
            return;
        }
        if (!start) start = p;
        while (s > start && (s[-1] == ' ' || s[-1] == '\t')) s--;
        const char *end = s;
        while (s > start && strchr("+-*/%=!<>&|.", s[-1])) s--;
        if (s < end) fail(std::string("expected ") + wanted + " after '" + std::string(s, end) + "'");
        else if (s > start) fail(std::string("'") + s[-1] + "' was never closed");
        else fail("invalid syntax");
    }
    void close(char open, char shut)
    {
        skip();
        if (*p == shut) p++;
        else if (!*p) fail(std::string("'") + open + "' was never closed");
        else if (*p == ')' || *p == ']')
            fail(std::string("closing parenthesis '") + *p + "' does not match opening parenthesis '" + open + "'");
        else unexpected();
    }
    /* After the whole expression. */
    void finish()
    {
        skip();
        if (*p == ')' || *p == ']') fail(std::string("unmatched '") + *p + "'");
        else if (*p) unexpected();
    }
    Number number_of(const EvalResult &v) { return there(v) ? load_number(v) : Number(); }
    int64_t scalar(const EvalResult &v) { return number_of(v).bits; }

    std::string ident()
    {
        skip();
        std::string s;
        while (is_alpha(*p) || is_dig(*p)) s += *p++;
        return s;
    }

    EvalResult expr() { Depth d(*this); if (!start) start = p; if (err) return EvalResult{}; return lor(); }

    EvalResult lor()
    {
        EvalResult a = land();
        for (;;)
        {
            skip();
            if (!(p[0] == '|' && p[1] == '|')) break;
            p += 2;
            EvalResult b = land();
            if (err) return a;
            a = ev_rvalue((scalar(a) != 0 || scalar(b) != 0) ? 1 : 0);
        }
        return a;
    }
    EvalResult land()
    {
        EvalResult a = equality();
        for (;;)
        {
            skip();
            if (!(p[0] == '&' && p[1] == '&')) break;
            p += 2;
            EvalResult b = equality();
            if (err) return a;
            a = ev_rvalue((scalar(a) != 0 && scalar(b) != 0) ? 1 : 0);
        }
        return a;
    }
    EvalResult equality()
    {
        EvalResult a = relational();
        for (;;)
        {
            skip();
            bool eq = (p[0] == '=' && p[1] == '=');
            bool ne = (p[0] == '!' && p[1] == '=');
            if (!eq && !ne) break;
            p += 2;
            EvalResult b = relational();
            if (err) return a;
            bool r = scalar(a) == scalar(b);
            a = ev_rvalue((eq ? r : !r) ? 1 : 0);
        }
        return a;
    }
    EvalResult relational()
    {
        EvalResult a = add();
        for (;;)
        {
            skip();
            char c0 = p[0], c1 = c0 ? p[1] : 0;
            int op = 0; /* 1:<  2:>  3:<=  4:>= */
            if (c0 == '<' && c1 == '=') { op = 3; p += 2; }
            else if (c0 == '>' && c1 == '=') { op = 4; p += 2; }
            else if (c0 == '<') { op = 1; p++; }
            else if (c0 == '>') { op = 2; p++; }
            else break;
            EvalResult b = add();
            if (err) return a;
            const Number x = number_of(a), y = number_of(b);
            const bool less = x.big || y.big ? (uint64_t)x.bits < (uint64_t)y.bits : x.bits < y.bits;
            const bool same = x.bits == y.bits;
            bool r = op == 1 ? less : op == 2 ? !less && !same : op == 3 ? less || same : !less;
            a = ev_rvalue(r ? 1 : 0);
        }
        return a;
    }

    EvalResult add()
    {
        EvalResult a = mul();
        for (;;)
        {
            skip();
            char op = *p;
            if (op != '+' && op != '-') break;
            p++;
            EvalResult b = mul();
            if (err) return a;
            const Number m = number_of(a), n = number_of(b);
            uint64_t x = (uint64_t)m.bits, y = (uint64_t)n.bits;
            a = ev_rvalue((int64_t)(op == '+' ? x + y : x - y), m.big || n.big);
        }
        return a;
    }
    EvalResult mul()
    {
        EvalResult a = unary();
        for (;;)
        {
            skip();
            char op = *p;
            if (op != '*' && op != '/' && op != '%') break; /* prefix deref is in unary */
            p++;
            EvalResult b = unary();
            if (err) return a;
            const Number m = number_of(a), n = number_of(b);
            const bool big = m.big || n.big;
            int64_t x = m.bits, y = n.bits;
            int64_t res;
            if (op == '*')
                res = (int64_t)((uint64_t)x * (uint64_t)y);
            else if (y == 0)
                res = 0;                                  /* keep the existing "div by zero -> 0" */
            else if (big)
                res = (int64_t)(op == '/' ? (uint64_t)x / (uint64_t)y : (uint64_t)x % (uint64_t)y);
            else if (x == INT64_MIN && y == -1)
                res = (op == '/') ? INT64_MIN : 0;        /* the one signed-overflow div/mod case */
            else
                res = (op == '/') ? x / y : x % y;
            a = ev_rvalue(res, big);
        }
        return a;
    }
    EvalResult unary()
    {
        Depth d(*this);
        if (err) return EvalResult{};
        skip();
        char c = *p;
        if (c == '-')
        {
            p++;
            const Number n = number_of(unary());
            return ev_rvalue((int64_t)(0 - (uint64_t)n.bits), n.big);
        }
        if (c == '+') { p++; return unary(); }
        if (c == '*') { p++; return deref(unary()); }
        if (c == '&')
        {
            p++;
            EvalResult v = unary();
            if (only_read) return v;
            if (!v.lvalue) { fail("cannot take the address of an rvalue"); return v; }
            if (!v.addr_ok) { fail(missing(v)); return v; }
            return ev_rvalue(v.addr);
        }
        return postfix();
    }
    static EvalResult part(const EvalResult &v, uint32_t offset, const dtype_t *t, const std::string &what)
    {
        EvalResult r;
        static_cast<Where &>(r) = part_of(v, offset, t);
        r.ok = r.lvalue = true;
        r.what = v.what + what;
        r.type = t;
        return r;
    }
    EvalResult deref(EvalResult v)
    {
        if (err || only_read) return v;
        if (v.type)
        {
            dw_kind_t k = dwarf_type_kind(v.type);
            if (k == DW_KIND_POINTER)
            {
                if (!there(v)) return v;
                EvalResult r; r.ok = r.lvalue = true;
                r.addr = (uint16_t)where_le(v, 2);
                r.type = dwarf_type_pointee(v.type);
                return r;
            }
            if (k == DW_KIND_ARRAY)
            {
                uint32_t c;
                return part(v, 0, dwarf_type_element(v.type, &c), "[0]");
            }
            fail("expected a pointer, not " + type_text(v.type)); return v;
        }
        EvalResult r; r.ok = r.lvalue = true; /* cc65: raw 16-bit pointer */
        r.addr = v.lvalue ? (uint16_t)mem_le(v.addr, 2) : (addr_t)v.ival & (IN_XRAM | 0xFFFF);
        r.width = 2;
        return r;
    }
    EvalResult postfix()
    {
        EvalResult v = primary();
        for (;;)
        {
            skip();
            if (*p == '.') { p++; v = member(v, false); }
            else if (p[0] == '-' && p[1] == '>') { p += 2; v = member(v, true); }
            else if (*p == '[')
            {
                p++;
                EvalResult idx = expr();
                close('[', ']');
                v = index(v, scalar(idx));
            }
            else break;
            if (err) break;
        }
        return v;
    }
    EvalResult member(EvalResult v, bool arrow)
    {
        std::string nm = ident();
        if (nm.empty()) { unexpected("an attribute"); return v; }
        if (only_read) return v;
        if (!v.type) { fail("type is unknown"); return v; }
        const dtype_t *st = v.type;
        if (arrow)
        {
            if (dwarf_type_kind(st) != DW_KIND_POINTER) { fail("expected a pointer, not " + type_text(st)); return v; }
            if (!there(v)) return v;
            const uint16_t to = (uint16_t)where_le(v, 2);
            static_cast<Where &>(v) = Where();
            v.addr = to;
            st = dwarf_type_pointee(st);
        }
        uint32_t off;
        const dtype_t *mt;
        if (st && (dwarf_type_kind(st) == DW_KIND_STRUCT || dwarf_type_kind(st) == DW_KIND_UNION) &&
            dwarf_type_find(st, nm.c_str(), nm.size(), &off, &mt))
            return part(v, off, mt, "." + nm);
        fail(type_text(st) + " object has no attribute '" + nm + "'"); return v;
    }
    EvalResult index(EvalResult v, int64_t i)
    {
        if (only_read) return v;
        if (!v.type) { fail("type is unknown"); return v; }
        dw_kind_t k = dwarf_type_kind(v.type);
        if (k == DW_KIND_ARRAY)
        {
            uint32_t c;
            const dtype_t *e = dwarf_type_element(v.type, &c);
            int es = e ? (int)dwarf_type_size(e) : 1; if (es <= 0) es = 1;
            return part(v, (uint32_t)(i * es), e, "[" + std::to_string(i) + "]");
        }
        if (k == DW_KIND_POINTER)
        {
            if (!there(v)) return v;
            const dtype_t *e = dwarf_type_pointee(v.type);
            int es = e ? (int)dwarf_type_size(e) : 1; if (es <= 0) es = 1;
            EvalResult r; r.ok = r.lvalue = true;
            r.addr = (uint16_t)((uint16_t)where_le(v, 2) + i * es); r.type = e;
            return r;
        }
        fail(type_text(v.type) + " object is not subscriptable"); return v;
    }
    EvalResult reg()
    {
        std::string nm = ident();
        w65c02_t *c = cpu();
        if (nm == "A") return ev_rvalue(w65c02_a(c));
        if (nm == "X") return ev_rvalue(w65c02_x(c));
        if (nm == "Y") return ev_rvalue(w65c02_y(c));
        if (nm == "S" || nm == "SP") return ev_rvalue(w65c02_s(c));
        if (nm == "P") return ev_rvalue(w65c02_p(c));
        if (nm == "PC") return ev_rvalue(w65c02_pc(c));
        fail("unknown register '$" + nm + "'");
        return EvalResult{};
    }
    EvalResult number()
    {
        char *end = nullptr;
        const unsigned long long v = strtoull(p, &end, p[0] == '0' && (p[1] == 'x' || p[1] == 'X') ? 16 : 10);
        if (end) p = end;
        return ev_rvalue((int64_t)v, v > INT64_MAX);
    }
    /* sizeof(name): of a variable, or of any other name of the program, such as a struct. */
    EvalResult size_of()
    {
        const char *from = ++p;
        const EvalResult v = expr();
        uint32_t bytes;
        if (only_read || (!err && dwarf_type_measure(v.type, &bytes)))
        {
            close('(', ')');
            return ev_rvalue(only_read ? 0 : bytes);
        }
        err = false;
        p = from;
        skip();
        from = p;
        p += strcspn(p, " \t)");
        bytes = 0;
        char why[256];
        if (!program_size(from, (size_t)(p - from), &bytes, why, sizeof why)) fail(why);
        close('(', ')');
        return ev_rvalue(bytes);
    }
    EvalResult primary()
    {
        skip();
        char c = *p;
        if (c == '(')
        {
            p++;
            EvalResult v = expr();
            close('(', ')');
            return v;
        }
        if (c == '$') { p++; return reg(); }
        if (is_dig(c)) return number();
        if (is_alpha(c))
        {
            /* A name of the program can have dots, as in a .namespace. The
             * longest that is a variable leaves the rest to member(). */
            const char *start = p;
            std::string nm = ident();
            while (*p == '.' && is_alpha(p[1]))
            {
                p++;
                nm += "." + ident();
            }
            skip();
            if (nm == "sizeof" && *p == '(') return size_of();
            if (only_read) return ev_rvalue(0);
            EvalResult r;
            for (size_t n = nm.size(); n != std::string::npos; n = nm.rfind('.', n - 1))
                if (resolve_variable(nm.substr(0, n), fc, r))
                {
                    p = start + n;
                    return r;
                }
            if (!resolve_ident(nm, fc, r)) fail(r.err);
            return r;
        }
        unexpected();
        return EvalResult{};
    }
};

/* Evaluate expr in the given frame context. On success .ok is set; else .err
 * holds a message. */
EvalResult eval_expr_at(const char *expr, const FrameCtx &fc)
{
    Eval e;
    e.p = expr;
    e.fc = fc;
    EvalResult r = e.expr();
    e.finish();
    if (e.err) { EvalResult bad; bad.ok = false; bad.err = e.errmsg; return bad; }
    return r;
}

/* ---- the script language ----
 * What its expressions make is in g_values until the next one. The machine lock is held
 * by whoever uses it. */
value_pool_t g_values;

/* The variable at a symbol that has a class, as the scopes show it. Anything else is not ok,
 * and has no error when it is a number. */
EvalResult script_variable(const value_t &v)
{
    EvalResult r;
    if (v.kind != VALUE_SYMBOL || !class_known(v.type))
        return r;
    const value_place_t &at = *v.where;
    program_look();
    if (!overlays_visible(program_overlays(), at.overlay))
    {
        r.err = "overlay '" + std::string(program_overlays()->at[at.overlay].name) + "' is not loaded";
        return r;
    }
    Where whole;
    whole.addr = (addr_t)v.bits | (at.xram ? IN_XRAM : 0);
    if (!at.there)
        whole.place = at.place;
    static_cast<Where &>(r) = at.there ? whole : part_of(whole, at.offset, v.type);
    r.ok = r.lvalue = true;
    r.what = std::string(at.name, at.len);
    r.type = v.type;
    return r;
}

/* Works out an expression of the script language, or an address. One that is a variable is
 * in named too. */
bool script_expression(const std::string &text, EvalResult &named, value_t &v, std::string &why, bool address = false)
{
    value_clear(&g_values);
    named = EvalResult();
    const bool ok = (address ? script_address : script_value)(&g_values, text.c_str(), &v) == VALUE_OK;
    why = g_values.why;
    if (ok)
        named = script_variable(v);
    if (ok && !named.err.empty())
        why = named.err;
    return ok && named.err.empty();
}

/* A row of the scopes is a name of the program. */
EvalResult script_named(const std::string &name)
{
    EvalResult r;
    value_t v;
    std::string why;
    if (!script_expression(name, r, v, why, true))
        r.err = why;
    return r;
}

/* How the script language writes what is in a variable, to change it. */
std::string script_target(const EvalResult &r) { return "val(" + r.what + ")"; }

/* What is wrong with the text of an expression, whatever its names are, or empty. */
std::string misread(const std::string &expr)
{
    if (program_rp6asm())
    {
        value_clear(&g_values);
        return script_syntax(&g_values, expr.c_str()) == VALUE_OK ? "" : g_values.why;
    }
    Eval e;
    e.p = expr.c_str();
    e.only_read = true;
    e.expr();
    e.finish();
    return e.errmsg;
}

/* Evaluate expr at the innermost frame's pc (live base). */
EvalResult eval_expr(const char *expr, uint16_t pc)
{
    FrameCtx fc;
    fc.pc = pc;
    return eval_expr_at(expr, fc);
}

/* Resolve an expanded aggregate child (a g_varnodes entry + a DAP child name like
 * "[3]", "member", or "*") to its lvalue, so SetVariable can write it. */
EvalResult resolve_child(const VarNode &pn, const std::string &name)
{
    EvalResult base;
    static_cast<Where &>(base) = pn.where;
    base.ok = base.lvalue = true;
    base.type = pn.type;
    base.what = pn.name;
    Eval e;
    e.p = "";
    e.fc.pc = dbg_stop_pc();
    EvalResult r;
    if (!name.empty() && name[0] == '[')
        r = e.index(base, strtoll(name.c_str() + 1, nullptr, 10));
    else if (name == "*")
        r = e.deref(base);
    else
    {
        e.p = name.c_str();
        r = e.member(base, false);
    }
    r.ok = !e.err;
    r.err = e.errmsg;
    return r;
}

std::vector<uint8_t> b64decode(const std::string &s)
{
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<uint8_t> out;
    unsigned buf = 0, bits = 0;
    for (char c : s)
    {
        int v = val(c);
        if (v < 0) continue;
        buf = ((buf << 6) | (unsigned)v) & 0xFFFFu; /* keep only the pending bits */
        bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back((uint8_t)((buf >> bits) & 0xFF)); }
    }
    return out;
}

/* Parse a DAP hitCondition ("> 5", ">=5", "==5", "%3", or bare "5" => >=) into m. */
void parse_hit(const std::string &s, BpMeta &m)
{
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
    if (i >= s.size()) { m.hitOp = BpMeta::HIT_NONE; return; }
    BpMeta::HitOp op = BpMeta::HIT_GE; /* bare N => >= */
    if (s.compare(i, 2, ">=") == 0) { op = BpMeta::HIT_GE; i += 2; }
    else if (s.compare(i, 2, "<=") == 0) { op = BpMeta::HIT_LE; i += 2; }
    else if (s.compare(i, 2, "==") == 0) { op = BpMeta::HIT_EQ; i += 2; }
    else if (s[i] == '>') { op = BpMeta::HIT_GT; i++; }
    else if (s[i] == '<') { op = BpMeta::HIT_LT; i++; }
    else if (s[i] == '=') { op = BpMeta::HIT_EQ; i++; }
    else if (s[i] == '%') { op = BpMeta::HIT_MULT; i++; }
    m.hitOp = op;
    char *end;
    m.hitN = strtol(s.c_str() + i, &end, 0);
    bool number = end != s.c_str() + i;
    while (*end == ' ' || *end == '\t') end++;
    if (!number || *end)
        m.hitWrong = "hit count must be an integer, not '" + s + "'";
}

std::string condition_wrong(const BpMeta &m, const std::string &why)
{
    return "condition \"" + m.condition + "\": " + why;
}

/* A condition or a hit count that cannot be read shows as unverified, and the
 * breakpoint stops when it is reached. */
void show_wrong(const BpMeta &m, dap::Breakpoint &shown)
{
    std::string wrong = m.hitWrong;
    std::string why = m.condition.empty() ? "" : misread(m.condition);
    if (!why.empty())
        wrong = condition_wrong(m, why);
    if (wrong.empty())
        return;
    shown.verified = false;
    shown.message = wrong;
}

/* The condition and the hit count that the client gave a breakpoint. */
template <typename B>
void set_meta(const B &from, BpMeta &m, dap::Breakpoint &shown)
{
    m.condition = from.condition.value("");
    m.hit = from.hitCondition.value("");
    parse_hit(m.hit, m);
    show_wrong(m, shown);
}

/* Hit-count test, after the condition held and m.hits was bumped. */
bool hit_satisfied(const BpMeta &m)
{
    long h = (long)m.hits, n = m.hitN;
    switch (m.hitOp)
    {
    case BpMeta::HIT_EQ:   return h == n;
    case BpMeta::HIT_GE:   return h >= n;
    case BpMeta::HIT_GT:   return h > n;
    case BpMeta::HIT_LT:   return h < n;
    case BpMeta::HIT_LE:   return h <= n;
    case BpMeta::HIT_MULT: return n > 0 && (h % n) == 0;
    default:               return true;
    }
}

/* The value of an expression in a logpoint. False when it has none. */
bool log_value(const std::string &expr, uint16_t pc, std::string &out)
{
    EvalResult r;
    value_t v = value_none();
    std::string why;
    if (!program_rp6asm())
        r = eval_expr(expr.c_str(), pc);
    else if (!script_expression(expr, r, v, why))
        return false;
    else if (!r.ok)
    {
        out = value_python(&g_values, &v);
        return true;
    }
    out = r.lvalue ? make_var("", r, r.type, r.width).value : number_text(load_number(r));
    return r.ok;
}

/* Splice {expr} occurrences in a logpoint message via the evaluator. */
std::string interp_log(const std::string &msg, uint16_t pc)
{
    std::string out;
    const size_t nodes = g_varnodes.size();
    for (size_t i = 0; i < msg.size();)
    {
        if (msg[i] != '{') { out += msg[i++]; continue; }
        size_t e = msg.find('}', i);
        if (e == std::string::npos) { out += msg.substr(i); break; }
        std::string ex = msg.substr(i + 1, e - i - 1);
        std::string value;
        out += log_value(ex, pc, value) ? value : "{" + ex + "?}";
        i = e + 1;
    }
    g_varnodes.resize(nodes); /* a text has nothing to open */
    return out;
}

/* A breakpoint with an error stops, and the debug console has each error once. */
void bp_wrong(BpMeta &m, uint16_t pc, const std::string &wrong)
{
    g_stop_wrong = wrong;
    if (!m.told.insert(wrong).second)
        return;
    const char *file;
    int line;
    std::string msg = src_addr_to_line(pc, &file, &line)
                          ? base_name(file) + ":" + std::to_string(line)
                          : address_text(pc);
    msg += ": " + wrong + "\n";
    out_append("console", msg.data(), msg.size());
}

/* Works out a condition. False when that failed, and why says why. */
bool ask_condition(const std::string &condition, uint16_t pc, bool &holds, std::string &why)
{
    if (program_rp6asm())
    {
        value_t v;
        value_clear(&g_values);
        const bool ok = script_value(&g_values, condition.c_str(), &v) == VALUE_OK;
        if (ok)
            holds = value_true(&v);
        else
            why = g_values.why;
        return ok;
    }
    EvalResult e = eval_expr(condition.c_str(), pc);
    if (!e.ok || (!e.addr_ok && !e.held))
    {
        why = e.ok ? Eval::missing(e) : e.err;
        return false;
    }
    holds = load_scalar(e) != 0;
    return true;
}

/* Whether a breakpoint that was reached stops: its condition, hit count and
 * logpoint. */
bool bp_stops(BpMeta &m, uint16_t pc)
{
    if (m.plain())
        return true;
    if (!m.condition.empty())
    {
        bool holds = false;
        std::string why;
        if (!ask_condition(m.condition, pc, holds, why))
        {
            bp_wrong(m, pc, condition_wrong(m, why));
            return true;
        }
        if (!holds)
            return false; /* not a hit to count */
    }
    if (!m.hitWrong.empty())
    {
        bp_wrong(m, pc, m.hitWrong);
        return true;
    }
    m.hits++;
    if (!hit_satisfied(m))
        return false;
    if (!m.logMessage.empty())
    {
        if (g_session)
        {
            std::string msg = interp_log(m.logMessage, pc) + "\n";
            out_append("console", msg.data(), msg.size());
        }
        return false; /* logpoint: logged, keep running */
    }
    return true;
}

/* The machine thread's gate registered via dbg_set_break_filter, for each
 * breakpoint of the table that is reached: one of the editor's stops by what the
 * client gave it. Runs while the CPU is live at an instruction boundary, so eval
 * reads the about-to-execute frame/registers directly, under the machine lock,
 * which every writer holds, the reader thread's Write handlers too. */
bool bp_filter(uint16_t pc)
{
    dbg_bp_t *bp = dbg_bp_asked();
    BpMeta *m = meta_of(bp->of ? bp->of : bp->id);
    if (!m || m->plain())
        return true;
    program_look();
    const bool stops = bp_stops(*m, pc);
    bp->hits = m->hits;
    return stops;
}

/* What the table shows of what the client gave a breakpoint. */
void meta_texts(const BpMeta &m, dbg_bp_t &e)
{
    e.condition = const_cast<char *>(m.condition.c_str());
    e.hit_rule = const_cast<char *>(m.hit.c_str());
    e.log = const_cast<char *>(m.logMessage.c_str());
}

/* Finds the place of a breakpoint of the editor in the program that is open and
 * has the table know it, a new one too. What the client is to show for it: one
 * without a place stays, unverified, for a program that has one. */
dap::Breakpoint bp_settle(Bp &bp, const std::string &path)
{
    const dwarf_line_t *lines = program_lines();
    uint16_t addr = bp.addr;
    int overlay = OVERLAY_NONE, bound = bp.line;
    bool placed = true;
    if (bp.line)
        placed = dwarf_line_src_to_addr(lines, path.c_str(), bp.line, &addr, &overlay, &bound);
    else if (!bp.function.empty())
        placed = dwarf_line_func_addr(lines, bp.function.c_str(), &addr, &overlay);
    if (placed && (bp.line || !bp.function.empty()))
        addr = dwarf_line_after_prologue(lines, addr, overlay);
    if (bp.id)
    {
        dbg_bp_place(bp.id, placed, addr, overlay);
        bp.here = false;
    }
    else
    {
        const std::string name = bp.line ? base_name(path) + ":" + std::to_string(bp.line) : bp.function;
        dbg_bp_t e = {};
        e.kind = DBG_BP_RUN;
        e.origin = bp.line ? DBG_BP_SOURCE : bp.function.empty() ? DBG_BP_INSTRUCTION : DBG_BP_FUNCTION;
        e.enabled = true;
        e.placed = placed;
        e.addr = addr;
        e.overlay = overlay;
        e.name = const_cast<char *>(name.c_str());
        meta_texts(bp.meta, e);
        bp.id = dbg_bp_add(&e);
    }
    /* A line that is in several overlays stops in each of them. */
    const int most = program_overlays()->count + 1;
    std::vector<uint16_t> addrs(most);
    std::vector<int> overlays(most);
    const int places = bp.line && placed ? dwarf_line_src_places(lines, path.c_str(), bound, addrs.data(), overlays.data(), most) : 0;
    for (int i = 0; i < places; i++)
        if (overlays[i] != overlay)
            dbg_bp_also(bp.id, dwarf_line_after_prologue(lines, addrs[i], overlays[i]), overlays[i]);
    dap::Breakpoint shown;
    shown.id = bp.id;
    shown.verified = placed;
    if (bp.line)
        shown.line = placed ? bound : bp.line;
    if (placed)
        shown.instructionReference = hex16(addr);
    else
        shown.message = bp.line ? "line " + std::to_string(bp.line) + " has no code"
                                : "function '" + bp.function + "' is not defined";
    show_wrong(bp.meta, shown);
    return shown;
}

/* Where the name of a data breakpoint is: of a program of rp6asm.py any address. */
bool watch_place(const std::string &name, program_value_t &v, std::string &why)
{
    char text[256] = "it was set in another program";
    bool ok = !name.empty();
    if (ok && program_rp6asm())
    {
        value_t at;
        value_clear(&g_values);
        ok = script_address(&g_values, name.c_str(), &at) == VALUE_OK && value_place(&g_values, &at, &at) == VALUE_OK;
        why = g_values.why;
        if (ok)
        {
            v = {};
            v.value = (int64_t)at.bits;
            v.xram = at.where->xram;
            v.overlay = at.where->overlay;
        }
        return ok;
    }
    ok = ok && program_look_up(name.c_str(), name.size(), &v, text, sizeof text);
    if (ok && (v.define || v.is_class || !v.has_value))
        ok = false, snprintf(text, sizeof text, "not a memory location");
    why = text;
    return ok;
}

/* The same for a data breakpoint after another program was opened: it goes
 * where its name is in that. */
dap::Breakpoint watch_settle(Watch &w)
{
    program_value_t v;
    std::string why;
    const bool placed = watch_place(w.name, v, why);
    if (placed)
        dbg_bp_find(w.id)->xram = v.xram;
    dbg_bp_place(w.id, placed, placed ? (uint16_t)v.value : dbg_bp_find(w.id)->addr, placed ? v.overlay : OVERLAY_NONE);
    dap::Breakpoint shown;
    shown.id = w.id;
    shown.verified = placed;
    if (!placed)
        shown.message = why;
    show_wrong(w.meta, shown);
    return shown;
}

/* Whether two paths are of one file. */
bool same_file(const std::string &a, const std::string &b)
{
    std::error_code failed;
    return a == b || std::filesystem::equivalent(a, b, failed);
}

/* The overlay made a breakpoint where an instruction runs (dbg_editor_t). On
 * a line of the source, where the editor has none yet, it becomes a source
 * breakpoint of the editor, which is told of it as a new one: a client adds
 * that to its own, and has it in the next list that it sends of the file. */
bool overlay_made(int id)
{
    const dbg_bp_t *bp = dbg_bp_find(id);
    const dwarf_line_t *lines = program_lines();
    const char *file = nullptr;
    int line = 0;
    if (!g_client.load() || g_quit.load() || !dwarf_line_src_in(lines, bp->addr, bp->overlay, &file, &line) || !line)
        return false;
    for (int i = 0; i < dbg_bp_count(); i++)
    {
        const dbg_bp_t *has = dbg_bp_at(i);
        const char *its_file = nullptr;
        int its_line = 0;
        if (has->origin == DBG_BP_SOURCE && has->placed &&
            dwarf_line_src_in(lines, has->addr, has->overlay, &its_file, &its_line) && its_line == line &&
            !strcmp(its_file, file))
            return false;
    }
    char path[1024];
    program_source(file, path, sizeof path);
    Bp made;
    made.id = id;
    made.line = line;
    made.here = true;
    g_src_bps[path].push_back(made);
    dbg_bp_give(id, DBG_BP_SOURCE, (base_name(file) + ":" + std::to_string(line)).c_str());
    dap::Source source;
    source.path = path;
    source.name = base_name(file);
    dap::BreakpointEvent ev;
    ev.reason = "new";
    ev.breakpoint.id = id;
    ev.breakpoint.verified = true;
    ev.breakpoint.source = source;
    ev.breakpoint.line = line;
    ev.breakpoint.instructionReference = hex16(bp->addr);
    outbox_send(ev);
    return true;
}

/* The overlay takes a breakpoint of the editor away (dbg_editor_t): one on a
 * line, a function or data, which a client removes from its own when it is
 * told so by the id. An instruction breakpoint is not removed that way. */
bool overlay_removed(int id)
{
    const auto gone = [id](auto &bps) {
        for (auto bp = bps.begin(); bp != bps.end(); bp++)
            if (bp->id == id)
            {
                bps.erase(bp);
                return true;
            }
        return false;
    };
    bool found = gone(g_func_bps) || gone(g_watches);
    for (auto &kv : g_src_bps)
        found = found || gone(kv.second);
    if (!found)
        return false;
    dap::BreakpointEvent ev;
    ev.reason = "removed";
    ev.breakpoint.id = id;
    ev.breakpoint.verified = false;
    outbox_send(ev);
    return true;
}

/* Another program was opened: each breakpoint of the editor is where that has
 * its line, its function or its name, and the client is told of those that are
 * elsewhere now or nowhere. */
void program_changed()
{
    if (program_generation() == g_program)
        return;
    g_program = program_generation();
    g_varnodes.clear();
    auto settle = [](int id, const std::function<dap::Breakpoint()> &again) {
        const dbg_bp_t was = *dbg_bp_find(id);
        dap::BreakpointEvent ev;
        ev.reason = "changed";
        ev.breakpoint = again();
        const dbg_bp_t *is = dbg_bp_find(id);
        if (is->placed != was.placed || is->addr != was.addr || is->overlay != was.overlay)
            outbox_send(ev);
    };
    for (auto &kv : g_src_bps)
        for (Bp &bp : kv.second)
            settle(bp.id, [&]() { return bp_settle(bp, kv.first); });
    for (Bp &bp : g_func_bps)
        settle(bp.id, [&]() { return bp_settle(bp, ""); });
    for (Watch &w : g_watches)
        settle(w.id, [&]() { return watch_settle(w); });
}

/* ---- the debug console ----
 * Its lines are those of the script language, with pause and continue. They are
 * typed while others wait, so script.c keeps them in order and answers each when it
 * is finished. All of this is the machine thread's. */

void let_go()
{
    if (!script_continue())
        dbg_continue();
}

void step(dbg_step_t kind)
{
    dbg_step(kind);
    g_shown_stopped = dbg_is_stopped();
}

void ask_pause()
{
    if (!g_launch_done)
        g_stop_on_entry = true; /* it is held there already */
    else
    {
        script_pause();
        if (!proc_exited())
            dbg_request_pause();
    }
}

/* What was typed at once, and the answers to it, each on a line. The first failure
 * is the end of it. */
struct Typed
{
    std::vector<std::string> lines;
    size_t next = 0;
    std::string answers;
    std::function<void(dap::ResponseOrError<dap::EvaluateResponse>)> respond;
};
std::deque<Typed *> g_typed; /* whose next line has its turn */
Typed *g_pausing;            /* its pause has not come yet, and what is typed after it waits */

/* Tells the client to ask again when the program stands elsewhere than it shows. */
void show_moved()
{
    if (g_invalidates && g_shown_stopped && dbg_is_stopped() &&
        (dbg_stop_pc() != g_shown_pc || w65c02_s(cpu()) != g_shown_sp))
    {
        g_shown_pc = dbg_stop_pc();
        g_shown_sp = w65c02_s(cpu());
        outbox_send(dap::InvalidatedEvent());
    }
}

void said(void *user, bool ok, const char *text)
{
    Typed *t = static_cast<Typed *>(user);
    program_changed();
    t->answers += (t->next ? "\n" : "") + std::string(text ? text : "ok");
    if (ok && ++t->next < t->lines.size())
    {
        g_typed.push_back(t);
        return;
    }
    if (!dbg_is_stopped())
        show_running();
    out_flush(); /* what the program said before the answer */
    dap::EvaluateResponse r;
    r.result = t->answers;
    r.variablesReference = 0;
    dap::ResponseOrError<dap::EvaluateResponse> answer(r);
    if (!ok)
        answer = dap::Error(t->answers);
    outbox([respond = t->respond, answer]() { respond(answer); });
    delete t;
    show_moved();
}

/* Whether the line is only this word. */
bool is_word(const std::string &line, const std::string &word)
{
    const char *const blanks = " \t\r";
    size_t at = line.find_first_not_of(blanks);
    if (at == std::string::npos || line.compare(at, word.size(), word) != 0)
        return false;
    at += word.size();
    size_t rest = line.find_first_not_of(blanks, at);
    return rest == std::string::npos || (rest > at && line[rest] == '#');
}

void type_lines()
{
    if (g_pausing && (script_busy() || !(dbg_is_stopped() || proc_exited())))
        return;
    if (g_pausing)
        said(std::exchange(g_pausing, nullptr), true, nullptr);
    while (!g_pausing && !g_typed.empty())
    {
        Typed *t = g_typed.front();
        g_typed.pop_front();
        const std::string &line = t->lines[t->next];
        if (is_word(line, "pause"))
        {
            ask_pause();
            g_pausing = t;
        }
        else if (is_word(line, "continue"))
        {
            let_go();
            said(t, true, nullptr);
        }
        else
            script_line(line.c_str(), said, t);
    }
}

/* What changed has its value, and its parts to open. */
template <typename R>
R assigned(const EvalResult &e)
{
    const dap::Variable v = make_var("", e, e.type, e.width, e.what);
    R r;
    r.value = v.value;
    r.type = v.type;
    r.variablesReference = v.variablesReference;
    r.memoryReference = v.memoryReference;
    return r;
}

/* A number that was worked out, with its hexadecimal in the syntax of the language of
 * the program. In assembly a negative number has none. */
std::string number_shown(const Number &n)
{
    char b[24];
    if (!program_rp6asm())
        snprintf(b, sizeof b, " (0x%llX)", (unsigned long long)n.bits);
    else if (n.big || n.bits >= 0)
        snprintf(b, sizeof b, " ($%0*llX)", (uint64_t)n.bits > 0xFF ? 4 : 2, (unsigned long long)n.bits);
    else
        return number_text(n);
    return number_text(n) + b;
}

/* The same for what the script language has, where anything else is as the debug
 * console shows it. */
std::string value_result(const value_t &v)
{
    return v.kind == VALUE_NUMBER || v.kind == VALUE_SYMBOL ? number_shown({(int64_t)v.bits, !v.negative})
                                                            : value_python(&g_values, &v);
}

/* Watch, hover and the rest: an expression of the script language, or for C one of C
 * in the frame that the client selected. It runs on the reader thread under the
 * machine lock like VariablesRequest, so sram[] and the registers hold still whether
 * or not the CPU is stopped. */
dap::ResponseOrError<dap::EvaluateResponse> evaluate(const dap::EvaluateRequest &req)
{
    machine_lock lk; /* the machine and the source maps are the machine thread's */
    if (!program_info())
        return dap::Error("no debug info loaded");
    EvalResult e;
    dap::EvaluateResponse r;
    if (program_rp6asm())
    {
        value_t v = value_none();
        std::string why;
        if (req.context.value("") == "hover")
        {
            /* A name in the source is the program's: where it is and what is there. */
            const bool ok = script_expression(req.expression, e, v, why, true);
            const char *shown = v.kind == VALUE_SYMBOL || v.kind == VALUE_CLASS ? names_shown(&g_values, &v, false, true) : nullptr;
            if (shown)
            {
                r.result = shown;
                r.variablesReference = 0;
                if (ok && e.ok)
                {
                    const dap::Variable of = make_var("", e, e.type, e.width, e.what);
                    r.type = of.type;
                    r.variablesReference = of.variablesReference;
                    r.memoryReference = of.memoryReference;
                }
                return r;
            }
        }
        if (!e.ok && !script_expression(req.expression, e, v, why))
            return dap::Error(why);
        if (!e.ok)
        {
            r.result = value_result(v);
            r.variablesReference = 0;
            return r;
        }
    }
    else
        e = eval_expr_at(req.expression.c_str(), frame_ctx(req.frameId.value(0)));
    if (!e.ok)
        return dap::Error(e.err);
    if (e.lvalue)
    {
        dap::Variable v = make_var("", e, e.type, e.width, e.what);
        r.result = v.value;
        r.type = v.type;
        r.variablesReference = v.variablesReference;
        r.memoryReference = v.memoryReference;
    }
    else
    {
        r.result = number_shown(load_number(e));
        r.variablesReference = 0;
    }
    return r;
}

/* to = value in the script language. Empty, or what is wrong. */
std::string script_change(const std::string &to, const std::string &value)
{
    value_clear(&g_values);
    if (script_assign(&g_values, to.c_str(), value.c_str()) != VALUE_OK)
        return g_values.why;
    show_moved();
    return "";
}

/* A register as the scope of the registers shows it. */
std::string register_shown(const std::string &name)
{
    w65c02_t *c = cpu();
    char b[16];
    if (name == "PC")
        snprintf(b, sizeof b, "$%04X", w65c02_pc(c));
    else
        snprintf(b, sizeof b, "$%02X", name == "A" ? w65c02_a(c) : name == "X" ? w65c02_x(c) : name == "Y" ? w65c02_y(c)
                                       : name == "P" ? w65c02_p(c) : w65c02_s(c));
    return b;
}

/* SetVariable of a program of rp6asm.py. */
dap::ResponseOrError<dap::SetVariableResponse> script_set_variable(const dap::SetVariableRequest &req)
{
    const int64_t ref = req.variablesReference;
    const std::string name = req.name;
    EvalResult e;
    if (ref == 1)
    {
        std::string to = "status.";
        for (char c : name)
            to += (char)tolower((unsigned char)c);
        const std::string wrong = script_change(to, req.value);
        if (!wrong.empty())
            return dap::Error(wrong);
        dap::SetVariableResponse r;
        r.value = register_shown(name);
        return r;
    }
    if (ref >= 1000)
    {
        const size_t idx = (size_t)(ref - 1000);
        if (idx >= g_varnodes.size())
            return dap::Error("stale variable reference");
        e = resolve_child(g_varnodes[idx], name);
    }
    else
        e = script_named(name);
    const std::string wrong = e.ok ? script_change(script_target(e), req.value) : e.err;
    if (!wrong.empty())
        return dap::Error(wrong);
    return assigned<dap::SetVariableResponse>(e);
}

/* SetExpression of one. */
dap::ResponseOrError<dap::SetExpressionResponse> script_set_expression(const dap::SetExpressionRequest &req)
{
    EvalResult e;
    value_t v = value_none();
    std::string why;
    if (!script_expression(req.expression, e, v, why))
        return dap::Error(why);
    why = script_change(e.ok ? script_target(e) : req.expression, req.value);
    if (!why.empty())
        return dap::Error(why);
    if (e.ok)
        return assigned<dap::SetExpressionResponse>(e);
    if (!script_expression(req.expression, e, v, why))
        return dap::Error(why);
    dap::SetExpressionResponse r;
    r.value = value_result(v);
    return r;
}

/* stdin as the DAP reader. cppdap's dap::file(stdin, false) never reports
 * closed, so when the client goes away its reader thread spins forever. */
class StdinReader : public dap::Reader
{
public:
    bool isOpen() override { return !closed.load(); }
    void close() override { closed.store(true); }
    size_t read(void *buffer, size_t n) override
    {
        /* Not fread: it holds the lock of stdin while it waits, and the flush of
         * all files at the exit would wait for that. */
        size_t got = 0;
        while (got < n)
        {
            const auto more = ::read(STDIN_FILENO, (char *)buffer + got, (unsigned)(n - got));
            if (more < 0 && errno == EINTR)
                continue;
            if (more <= 0)
            {
                closed.store(true);
                break;
            }
            got += (size_t)more;
        }
        return got;
    }

private:
    std::atomic<bool> closed{false};
};

/* ---- the debug overlay's view (dap_view.h) ---- */

std::vector<Frame> g_viewframes;

/* What make_var made, which has size bytes. */
dap_view_var view_var(const dap::Variable &v, uint32_t size)
{
    dap_view_var o;
    o.size = size;
    o.loaded = true;
    o.name = v.name;
    o.value = v.value;
    o.type = v.type.value("");
    o.parts = v.variablesReference >= 1000 ? (int)(v.variablesReference - 1000) : -1;
    const std::string mem = v.memoryReference.value("");
    o.has_addr = !mem.empty();
    o.addr = o.has_addr ? (uint16_t)parse_addr(mem) : 0;
    o.xram = o.has_addr && (parse_addr(mem) & IN_XRAM);
    return o;
}

/* While it lives, var_ref hands out the overlay's nodes. */
struct view_nodes
{
    view_nodes()
    {
        g_nodes = &g_viewnodes;
        g_viewsizes.clear();
    }
    ~view_nodes() { g_nodes = &g_varnodes; }
};

} // namespace

void dap_view_begin(void) { g_viewnodes.clear(); }

std::vector<dap_view_frame> dap_view_frames(void)
{
    std::vector<dap_view_frame> out;
    if (!dbg_is_stopped())
    {
        g_viewframes.clear();
        return out;
    }
    unwind_into(g_viewframes);
    for (const Frame &f : g_viewframes)
        out.push_back({f.src_pc});
    return out;
}

std::vector<dap_view_var> dap_view_locals(size_t frame, size_t first, size_t count)
{
    view_nodes nodes;
    std::vector<dap_view_var> out;
    if (frame >= g_viewframes.size())
        return out;
    const std::vector<dwarf_var_t> found = locals_at(g_viewframes[frame].src_pc, g_viewframes[frame].base, g_viewframes[frame].base_ok, frame == 0);
    for (size_t i = first; i < found.size() && i - first < count; i++)
    {
        const dap::Variable v = make_var(found[i].name, where_is(found[i]), found[i].type);
        out.push_back(view_var(v, g_viewsizes.back()));
    }
    return out;
}

std::vector<dap_view_var> dap_view_globals(size_t first, size_t count)
{
    view_nodes nodes;
    std::vector<dap_view_var> out;
    int n;
    const dwarf_var_t *globals = dwarf_info_globals(program_info(), &n);
    for (size_t i = first; i < (size_t)n && i - first < count; i++)
    {
        if (visible(globals[i]))
        {
            const dap::Variable v = make_var(globals[i].name, where_is(globals[i]), globals[i].type);
            out.push_back(view_var(v, g_viewsizes.back()));
            continue;
        }
        out.emplace_back();
        out.back().parts = -1;
        out.back().loaded = false;
    }
    return out;
}

std::vector<dap_view_var> dap_view_parts(int parts, size_t first, size_t count)
{
    view_nodes nodes;
    std::vector<dap_view_var> out;
    if (parts < 0 || (size_t)parts >= g_viewnodes.size())
        return out;
    const std::vector<dap::Variable> vars = expand_node(g_viewnodes[(size_t)parts], first, count);
    /* What make_var made has its size; a row that says how many more has none. */
    for (size_t i = 0; i < vars.size(); i++)
        out.push_back(view_var(vars[i], i < g_viewsizes.size() ? g_viewsizes[i] : 0));
    return out;
}

void dap_view_step_out(void)
{
    dwarf_regs_t regs = {};
    regs.at = dbg_stop_pc();
    regs.s = (uint16_t)(0x100 | w65c02_s(cpu()));
    /* As the editor's Step Out: what the function saved on the stack comes off
     * it before it returns, so the depth alone does not tell when it did. */
    if (dbg_is_stopped() && dwarf_frame_step(program_frames(), &regs, dap_readmem))
        dbg_step_out((uint8_t)regs.s);
    else
        dbg_step(DBG_STEP_LINE_OUT);
}

extern "C" void dap_set_default_args(int argc, char **argv)
{
    g_default_args.assign(argv, argv + argc);
}

extern "C" bool dap_is_active(void)
{
    return g_session != nullptr; /* only dap_start() creates it; plain --debug never does */
}

extern "C" void dap_start(void)
{
    dbg_set_stopped_cb(on_stopped);
    dbg_set_line_lookup(line_lookup);
    dbg_set_break_filter(bp_filter);
    static const dbg_editor_t editor = {overlay_made, overlay_removed};
    dbg_set_editor(&editor);
    manifold_set_std_tap(std_tap);
    script_open();

    g_session = dap::Session::create();
    g_session->onError([](const char *msg) { RP6502_LOG(dap, ERROR, "%s", msg); });

    g_session->registerHandler([](const dap::InitializeRequest &req) {
        g_client.store(true);
        g_invalidates = req.supportsInvalidatedEvent.value(false);
        dap::InitializeResponse r;
        r.supportsConfigurationDoneRequest = true;
        r.supportsReadMemoryRequest = true;
        r.supportsDisassembleRequest = true;
        r.supportsInstructionBreakpoints = true;
        r.supportsSteppingGranularity = true;
        r.supportsDelayedStackTraceLoading = true;
        r.supportsEvaluateForHovers = true;
        r.supportsSetVariable = true;
        r.supportsSetExpression = true;
        r.supportsWriteMemoryRequest = true;
        r.supportsConditionalBreakpoints = true;
        r.supportsHitConditionalBreakpoints = true;
        r.supportsLogPoints = true;
        r.supportsCompletionsRequest = true;
        r.supportsDataBreakpoints = true;
        r.supportsFunctionBreakpoints = true;
        /* Variable.type + Variable.memoryReference are gated on CLIENT caps
         * (supportsVariableType / supportsMemoryReferences), which VS Code sends;
         * the adapter need not advertise anything for them. */
        return r;
    });
    g_session->registerSentHandler(
        [](const dap::ResponseOrError<dap::InitializeResponse> &) {
            g_session->send(dap::InitializedEvent());
        });

    g_session->registerHandler([](const dap::RP6502LaunchRequest &req)
                                   -> dap::ResponseOrError<dap::LaunchResponse> {
        machine_lock lk; /* the machine and the source maps are the machine thread's */
        std::string program = req.program.value("");
        /* Request args are UTF-8 JSON and convert here; the --dap command-line
         * defaults arrived already OEM (main.c converted its argv), so they
         * pass through — converting them again would mangle high bytes. */
        std::vector<std::string> args;
        /* value({}) returns a reference to the temporary default, and C++17
         * destroys that temporary before the loop body runs. */
        if (req.args.has_value())
            for (const std::string &a : req.args.value())
                args.push_back(oem_from_utf8_str(a));
        if (args.empty())
            args = g_default_args;
        /* The exec is refused here, where the error can still be returned to
         * the client. The exec loads the file in argv[0], so argv[0] has to
         * fit even with no other arguments. */
        if (!program.empty())
        {
            std::vector<char *> argv;
            for (const std::string &a : args)
                argv.push_back(const_cast<char *>(a.c_str()));
            if (!proc_argv_fits(oem_from_utf8_str(program).c_str(), (int)argv.size(), argv.data()))
                return dap::Error("ROM argv overflow");
        }
        std::string elf = req.elf.value("");
        bool soe = req.stopOnEntry.value(false);
        bool sox = req.stopOnExit.value(true);

        post([program, args, soe, sox, elf]() {
            /* What is known of the program (program.h) and CPU state are owned
             * by the machine's thread; the loads and segment push run here, under
             * the machine lock dap_pump runs in, so a reader-thread handler, which
             * takes it too, never sees a half-freed or half-loaded map. */
            {
                if (elf.empty())
                    program_open_beside(program.c_str());
                else
                    program_open(elf.c_str());
                g_program = program_generation();
            }

            g_stop_on_entry = soe;
            g_stop_on_exit = sox;
            g_reached_entry = false;
            g_launch_done = false;
            g_terminated = false;
            drop_all(); /* the client sends its breakpoints again; the overlay's stay */
            dbg_stop_at_entry();   /* hold at the first instruction for config */
            if (!program.empty())
            {
                /* The .dbg/ELF companions above open host-side (UTF-8 paths);
                 * program crosses into the guest here, so it goes OEM (args
                 * were converted at the request boundary). */
                std::string prog_oem = oem_from_utf8_str(program);
                std::vector<char *> argv;
                for (const std::string &a : args)
                    argv.push_back(const_cast<char *>(a.c_str()));
                proc_start_by_name();
                proc_set_argv(prog_oem.c_str(), (int)argv.size(), argv.data());
                proc_exec_request();
            }
            g_launch_requested = true; /* dap_pump can now detect a load that never started */
        });
        return dap::LaunchResponse();
    });

    g_session->registerHandler([](const dap::SetBreakpointsRequest &req,
                                  std::function<void(dap::SetBreakpointsResponse)> respond) {
        std::string path = req.source.path.value("");
        auto sbs = req.breakpoints.value({});
        /* Resolve on the machine thread: the post queue is FIFO, so a launch
         * queued ahead of us has loaded the source map before the lookup runs.
         * cppdap frees req when this handler returns (hence the copies);
         * respond() is thread-safe and may fire after we return. */
        post([path, sbs, respond]() {
            dap::SetBreakpointsResponse r;
            /* This request has all of the file, and so the breakpoints that the
             * overlay made in it, which are under the path that the client was
             * told. */
            std::vector<Bp> was;
            for (auto &kv : g_src_bps)
                if (same_file(kv.first, path))
                {
                    was.insert(was.end(), kv.second.begin(), kv.second.end());
                    kv.second.clear();
                }
            std::vector<Bp> &bps = g_src_bps[path];
            for (auto &sb : sbs)
            {
                dap::Breakpoint unused;
                Bp bp;
                bp.line = (int)sb.line;
                set_meta(sb, bp.meta, unused);
                bp.meta.logMessage = sb.logMessage.value("");
                /* One that the overlay made on the line is that one still, with
                 * its id, and stays on its instruction. */
                const auto made = std::find_if(was.begin(), was.end(),
                                               [&](const Bp &b) { return b.here && b.line == bp.line; });
                if (made == was.end())
                    r.breakpoints.push_back(bp_settle(bp, path));
                else
                {
                    bp.id = made->id;
                    bp.here = true;
                    was.erase(made);
                    dbg_bp_texts(bp.id, bp.meta.condition.c_str(), bp.meta.hit.c_str(), bp.meta.logMessage.c_str());
                    dap::Breakpoint shown;
                    shown.id = bp.id;
                    shown.verified = true;
                    shown.line = bp.line;
                    shown.instructionReference = hex16(dbg_bp_find(bp.id)->addr);
                    show_wrong(bp.meta, shown);
                    r.breakpoints.push_back(shown);
                }
                bps.push_back(bp);
            }
            drop(was);
            outbox([respond, r]() { respond(r); });
        });
    });

    g_session->registerHandler([](const dap::ConfigurationDoneRequest &) {
        g_configured.store(true);
        wake_machine(); /* dap_pump resolves the launch hold */
        return dap::ConfigurationDoneResponse();
    });

    g_session->registerHandler([](const dap::DisconnectRequest &) {
        post([]() { dbg_continue(); });
        g_quit.store(true); /* the window loop closes the app (see dap_quit_requested) */
        return dap::DisconnectResponse();
    });

    g_session->registerHandler([](const dap::ThreadsRequest &) {
        dap::ThreadsResponse r;
        dap::Thread t;
        t.id = 1;
        t.name = "6502";
        r.threads.push_back(t);
        return r;
    });

    g_session->registerHandler([](const dap::StackTraceRequest &req) {
        machine_lock lk; /* the machine and the source maps are the machine thread's */
        dap::StackTraceResponse r;
        /* Invalidate expandable-variable refs only on a genuinely new stop — VS Code
         * issues several StackTrace requests per stop when paging the call stack
         * (supportsDelayedStackTraceLoading), and refs already handed to the client
         * must keep resolving across those pages. g_frames is always rebuilt (cheap,
         * deterministic). */
        if (g_varnodes_gen != g_stop_gen)
        {
            g_varnodes.clear();
            g_varnodes_gen = g_stop_gen;
        }
        unwind_stack();
        {
            /* Return the requested window; g_frames holds all frames so Scopes
             * can select any frameId. */
            int64_t start = req.startFrame.value(0);
            if (start < 0) start = 0;
            int64_t levels = req.levels.value(0);
            int64_t end = (levels > 0) ? start + levels : (int64_t)g_frames.size();
            if (end > (int64_t)g_frames.size()) end = (int64_t)g_frames.size();
            for (int64_t i = start; i < end; i++)
            {
                dap::StackFrame f;
                f.id = i;
                f.instructionPointerReference = hex16(g_frames[(size_t)i].ip);
                f.line = 0;
                f.column = 0;
                const char *file = nullptr;
                int line = 0;
                if (src_addr_to_line(g_frames[(size_t)i].src_pc, &file, &line))
                {
                    /* The editor opens the file where it is now. */
                    char path[1024];
                    program_source(file, path, sizeof path);
                    dap::Source src;
                    src.path = path;
                    src.name = base_name(file);
                    f.source = src;
                    f.line = line;
                    f.column = 1;
                }
                const char *fn = src_addr_to_func(g_frames[(size_t)i].src_pc);
                if (fn)
                    f.name = fn;
                else
                {
                    char name[16];
                    snprintf(name, sizeof name, "$%04X", g_frames[(size_t)i].ip);
                    f.name = name;
                }
                r.stackFrames.push_back(f);
            }
        }
        r.totalFrames = (int)g_frames.size();
        return r;
    });

    g_session->registerHandler([](const dap::ScopesRequest &req) {
        machine_lock lk; /* the machine and the source maps are the machine thread's */
        dap::ScopesResponse r;
        bool have_map;
        have_map = program_info() != nullptr;
        /* Locals apply to any frame (the Variables handler resolves them against
         * that frame's reconstructed base, marking unresolvable ones unavailable).
         * A program of rp6asm.py has none.
         * Globals are frame-independent (fixed addresses). Registers are the live
         * top frame only — a caller's registers aren't recoverable without CFI. */
        bool valid_frame = req.frameId >= 0 && (size_t)req.frameId < g_frames.size();
        if (have_map && valid_frame && !program_rp6asm())
        {
            dap::Scope loc;
            loc.name = "Locals";
            loc.variablesReference = LOCALS_REF_BASE + req.frameId;
            loc.expensive = false;
            r.scopes.push_back(loc);
        }
        if (have_map)
        {
            dap::Scope glb;
            glb.name = "Globals";
            glb.variablesReference = 3;
            glb.expensive = false;
            r.scopes.push_back(glb);
        }
        if (req.frameId == 0)
        {
            dap::Scope reg;
            reg.name = "Registers";
            reg.presentationHint = "registers";
            reg.variablesReference = 1;
            reg.expensive = false;
            r.scopes.push_back(reg);
        }
        return r;
    });

    g_session->registerHandler([](const dap::VariablesRequest &req) {
        machine_lock lk; /* the machine and the source maps are the machine thread's */
        dap::VariablesResponse r;
        int64_t ref = req.variablesReference;
        if (ref == 1)
        {
            /* Registers. */
            w65c02_t *c = cpu();
            auto add = [&](const char *nm, unsigned val, int width) {
                dap::Variable v;
                v.name = nm;
                char b[16];
                snprintf(b, sizeof b, width == 2 ? "$%04X" : "$%02X", val);
                v.value = b;
                v.variablesReference = 0;
                r.variables.push_back(v);
            };
            add("A", w65c02_a(c), 1);
            add("X", w65c02_x(c), 1);
            add("Y", w65c02_y(c), 1);
            add("SP", w65c02_s(c), 1);
            add("PC", w65c02_pc(c), 2);
            add("P", w65c02_p(c), 1);
        }
        else if (ref >= LOCALS_REF_BASE && ref < LOCALS_REF_BASE + LOCALS_REF_SPAN)
        {
            /* Locals of the selected frame, resolved at that frame's call-site PC
             * against its reconstructed base. The resolvers read the source/type
             * map and return name pointers into it, which the machine lock keeps
             * a (re)load from freeing. */
            size_t fi = (size_t)(ref - LOCALS_REF_BASE);
            if (fi < g_frames.size())
            {
                uint16_t pc = g_frames[fi].src_pc;
                uint16_t base = g_frames[fi].base;
                bool base_ok = g_frames[fi].base_ok;
                for (const dwarf_var_t &v : locals_at(pc, base, base_ok, fi == 0))
                    r.variables.push_back(make_var(v.name, where_is(v), v.type));
            }
        }
        else if (ref == 3)
        {
            /* Global / file-static variables. */
            int n;
            const dwarf_var_t *globals = dwarf_info_globals(program_info(), &n);
            for (int i = 0; i < n; i++)
                if (visible(globals[i]))
                    r.variables.push_back(make_var(globals[i].name, where_is(globals[i]), globals[i].type));
        }
        else if (ref >= 1000)
        {
            /* Expand a previously emitted aggregate/pointer node. The node holds a
             * dtype_t* into program_info(), which the machine lock keeps a (re)load from
             * freeing. */
            size_t idx = (size_t)(ref - 1000);
            if (idx < g_varnodes.size())
                r.variables = expand_node(g_varnodes[idx]);
        }
        return r;
    });

    /* What can end the line of the Debug Console that is typed up to column. */
    g_session->registerHandler([](const dap::CompletionsRequest &req) {
        dap::CompletionsResponse r;
        std::istringstream lines(req.text);
        std::string line;
        for (int64_t i = req.line.value(1); i > 0 && std::getline(lines, line); i--) {}
        line.resize(std::min<size_t>(line.size(), (size_t)std::max<int64_t>(req.column - 1, 0)));
        struct Found
        {
            std::map<std::string, complete_kind_t> names;
        } found;
        machine_lock lk;
        value_pool_t pool = {};
        const size_t typed = complete(&pool, line.data(), line.size(), [](void *user, complete_kind_t kind, const char *name, size_t len) {
            static_cast<Found *>(user)->names.emplace(std::string(name, len), kind);
        }, &found);
        value_clear(&pool);
        static const char *const kinds[] = {"keyword", "function", "class", "variable", "field"};
        for (const auto &[name, kind] : found.names)
        {
            dap::CompletionItem item;
            item.label = name;
            item.type = kinds[kind];
            item.start = (int64_t)(line.size() - typed + 1);
            item.length = (int64_t)typed;
            r.targets.push_back(item);
        }
        return r;
    });

    g_session->registerHandler([](const dap::ContinueRequest &) {
        post([]() {
            let_go();
            g_shown_stopped = dbg_is_stopped();
        });
        dap::ContinueResponse r;
        r.allThreadsContinued = true;
        return r;
    });
    g_session->registerHandler([](const dap::PauseRequest &) {
        post(ask_pause);
        return dap::PauseResponse();
    });
    /* Stepping granularity: "instruction" (the Disassembly view) -> one machine
     * instruction; otherwise source-line over/into/out. */
    g_session->registerHandler([](const dap::NextRequest &req) {
        bool insn = req.granularity.value("") == "instruction";
        post([insn]() { step(insn ? DBG_STEP_INSTR : DBG_STEP_LINE_OVER); });
        return dap::NextResponse();
    });
    g_session->registerHandler([](const dap::StepInRequest &req) {
        bool insn = req.granularity.value("") == "instruction";
        post([insn]() { step(insn ? DBG_STEP_INSTR : DBG_STEP_LINE_INTO); });
        return dap::StepInResponse();
    });
    g_session->registerHandler([](const dap::StepOutRequest &) {
        post([]() {
            dwarf_regs_t regs = {};
            regs.at = dbg_stop_pc();
            regs.s = (uint16_t)(0x100 | w65c02_s(cpu()));
            /* What the function saved on the stack comes off it before it returns,
             * so the depth alone does not tell when it did. */
            if (dbg_is_stopped() && dwarf_frame_step(program_frames(), &regs, dap_readmem))
                dbg_step_out((uint8_t)regs.s);
            else
                dbg_step(DBG_STEP_LINE_OUT);
            g_shown_stopped = dbg_is_stopped();
        });
        return dap::StepOutResponse();
    });

    /* As SetBreakpoints: on the machine thread, after a launch that waits there. */
    g_session->registerHandler([](const dap::SetInstructionBreakpointsRequest &req,
                                  std::function<void(dap::SetInstructionBreakpointsResponse)> respond) {
        auto ibs = req.breakpoints;
        post([ibs, respond]() {
            dap::SetInstructionBreakpointsResponse r;
            drop(g_instr_bps); /* DAP replace-semantics: this request carries the full instruction-bp set. */
            for (auto &ib : ibs)
            {
                long a = (long)parse_addr(ib.instructionReference);
                if (ib.offset.has_value())
                    a += ib.offset.value();
                dap::Breakpoint unused;
                Bp bp;
                bp.addr = (uint16_t)(a & 0xFFFF);
                set_meta(ib, bp.meta, unused);
                r.breakpoints.push_back(bp_settle(bp, ""));
                g_instr_bps.push_back(bp);
            }
            outbox([respond, r]() { respond(r); });
        });
    });

    g_session->registerHandler([](const dap::ReadMemoryRequest &req) {
        machine_lock lk; /* the machine and the source maps are the machine thread's */
        dap::ReadMemoryResponse r;
        long base = (long)parse_addr(req.memoryReference);
        if (req.offset.has_value())
            base += req.offset.value();
        long count = req.count;
        if (count < 0)
            count = 0;
        std::vector<uint8_t> buf;
        buf.reserve((size_t)count);
        for (long i = 0; i < count; i++)
        {
            long a = base + i;
            buf.push_back((a >= 0 && a <= 0x1FFFF) ? mem_read((addr_t)a) : 0);
        }
        r.address = hex16((addr_t)(base & 0x1FFFF));
        if (!buf.empty())
            r.data = b64(buf.data(), buf.size());
        return r;
    });

    g_session->registerHandler([](const dap::DisassembleRequest &req) {
        machine_lock lk; /* the machine and the source maps are the machine thread's */
        dap::DisassembleResponse r;
        long base = (long)parse_addr(req.memoryReference);
        if (req.offset.has_value())
            base += req.offset.value();
        long want = req.instructionCount;
        if (want < 0)
            want = 0;
        uint16_t pc = (uint16_t)(base & 0xFFFF);
        long ioff = req.instructionOffset.has_value() ? (long)req.instructionOffset.value() : 0;
        long lead_pad = 0; /* placeholder rows before base when the back-decode can't align */
        if (ioff < 0)
        {
            // No backward decode on the variable-length 65C02: scan candidate
            // starts back from base and keep the one whose forward decode lands
            // on base after exactly n instructions.
            long n = -ioff;
            uint16_t tgt = (uint16_t)(base & 0xFFFF);
            uint16_t best = tgt;
            bool aligned = false;
            for (long back = n * 3; back >= 1; back--)
            {
                uint16_t p = (uint16_t)((base - back) & 0xFFFF);
                long k = 0;
                while (k < n && p != tgt)
                {
                    DasmCtx c;
                    c.pc = p;
                    p = w65c02dasm_op(p, dasm_in, dasm_out, &c);
                    k++;
                }
                if (p == tgt && k == n)
                {
                    best = (uint16_t)((base - back) & 0xFFFF);
                    aligned = true;
                    break;
                }
            }
            pc = best;
            // Couldn't decode n instructions before base: keep base at result
            // index n by padding the leading slots with placeholder rows, as the
            // DAP spec requires (rather than shifting every row up by n).
            if (!aligned)
                lead_pad = n;
        }
        else if (ioff > 0)
        {
            for (long k = 0; k < ioff; k++)
            {
                DasmCtx c;
                c.pc = pc;
                pc = w65c02dasm_op(pc, dasm_in, dasm_out, &c);
            }
        }
        for (long i = 0; i < lead_pad && (long)r.instructions.size() < want; i++)
        {
            uint16_t a = (uint16_t)((base - (lead_pad - i)) & 0xFFFF);
            dap::DisassembledInstruction di;
            di.address = hex16(a);
            di.instruction = "(unknown)";
            di.presentationHint = "invalid";
            r.instructions.push_back(di);
        }
        while ((long)r.instructions.size() < want)
        {
            DasmCtx ctx;
            ctx.pc = pc;
            uint16_t next = w65c02dasm_op(pc, dasm_in, dasm_out, &ctx);
            dap::DisassembledInstruction di;
            di.address = hex16(pc);
            di.instruction = ctx.text;
            di.instructionBytes = ctx.bytes;
            r.instructions.push_back(di);
            pc = next;
        }
        return r;
    });

    g_session->registerHandler(
        [](const dap::EvaluateRequest &req,
           std::function<void(dap::ResponseOrError<dap::EvaluateResponse>)> respond) {
            if (req.context.value("") != "repl")
            {
                respond(evaluate(req));
                return;
            }
            Typed *t = new Typed;
            std::istringstream text(req.expression);
            for (std::string line; std::getline(text, line);)
                t->lines.push_back(line);
            if (t->lines.empty())
                t->lines.push_back("");
            t->respond = respond;
            post([t]() { g_typed.push_back(t); });
        });

    /* SetVariable / SetExpression / WriteMemory: writes to sram[]/registers, on
     * the reader thread under the machine lock, as the reads are. */
    g_session->registerHandler(
        [](const dap::SetVariableRequest &req) -> dap::ResponseOrError<dap::SetVariableResponse> {
            machine_lock lk; /* the machine and the source maps are the machine thread's */
            if (program_rp6asm())
                return script_set_variable(req);
            int64_t ref = req.variablesReference;
            /* The Locals scope ref encodes the frame (LOCALS_REF_BASE + frameId);
             * resolve both the value expression and the target in that frame. */
            int64_t fid = (ref >= LOCALS_REF_BASE && ref < LOCALS_REF_BASE + LOCALS_REF_SPAN)
                              ? ref - LOCALS_REF_BASE : -1;
            FrameCtx fc = frame_ctx(fid);
            EvalResult rhs = eval_expr_at(req.value.c_str(), fc);
            if (!rhs.ok)
                return dap::Error(rhs.err);
            if (!rhs.addr_ok && !rhs.held)
                return dap::Error(Eval::missing(rhs));
            int64_t val = load_scalar(rhs);
            dap::SetVariableResponse r;
            if (ref == 1) /* Registers */
            {
                w65c02_t *c = cpu();
                const std::string &nm = req.name;
                if (nm == "A") w65c02_set_a(c, (uint8_t)val);
                else if (nm == "X") w65c02_set_x(c, (uint8_t)val);
                else if (nm == "Y") w65c02_set_y(c, (uint8_t)val);
                else if (nm == "SP" || nm == "S") w65c02_set_s(c, (uint8_t)val);
                else if (nm == "P") w65c02_set_p(c, (uint8_t)val);
                else if (nm == "PC")
                {
                    if (!dbg_is_stopped())
                        return dap::Error("the program is running");
                    bus_goto((uint16_t)val);
                    dbg_note_stop((uint16_t)val);
                }
                else return dap::Error("unknown register '%s'", nm.c_str());
                char b[16];
                snprintf(b, sizeof b, nm == "PC" ? "$%04X" : "$%02X", (unsigned)val);
                r.value = b;
                return r;
            }
            EvalResult tgt;
            if (ref >= 1000)
            {
                size_t idx = (size_t)(ref - 1000);
                if (idx >= g_varnodes.size())
                    return dap::Error("stale variable reference");
                tgt = resolve_child(g_varnodes[idx], req.name);
            }
            else /* Locals (LOCALS_REF_BASE + frameId) / Globals (3) */
                resolve_ident(req.name, fc, tgt);
            if (!tgt.ok || !tgt.lvalue)
                return dap::Error(tgt.ok ? "cannot assign to '" + req.name + "'" : tgt.err);
            if (!tgt.addr_ok)
                return dap::Error(Eval::missing(tgt));
            store_scalar(tgt, val);
            return assigned<dap::SetVariableResponse>(tgt);
        });

    g_session->registerHandler(
        [](const dap::SetExpressionRequest &req) -> dap::ResponseOrError<dap::SetExpressionResponse> {
            machine_lock lk; /* the machine and the source maps are the machine thread's */
            if (program_rp6asm())
                return script_set_expression(req);
            FrameCtx fc = frame_ctx(req.frameId.value(0));
            EvalResult tgt = eval_expr_at(req.expression.c_str(), fc);
            if (!tgt.ok || !tgt.lvalue)
                return dap::Error(tgt.ok ? "cannot assign to '" + req.expression + "'" : tgt.err);
            if (!tgt.addr_ok)
                return dap::Error(Eval::missing(tgt));
            EvalResult rhs = eval_expr_at(req.value.c_str(), fc);
            if (!rhs.ok)
                return dap::Error(rhs.err);
            if (!rhs.addr_ok && !rhs.held)
                return dap::Error(Eval::missing(rhs));
            store_scalar(tgt, load_scalar(rhs));
            return assigned<dap::SetExpressionResponse>(tgt);
        });

    g_session->registerHandler([](const dap::WriteMemoryRequest &req) {
        machine_lock lk; /* the machine and the source maps are the machine thread's */
        dap::WriteMemoryResponse r;
        long base = (long)parse_addr(req.memoryReference);
        if (req.offset.has_value())
            base += req.offset.value();
        std::vector<uint8_t> bytes = b64decode(req.data);
        int written = 0;
        for (size_t i = 0; i < bytes.size(); i++)
        {
            long a = base + (long)i;
            if (a < 0 || a > 0x1FFFF) break;
            mem_write((addr_t)a, bytes[i]);
            written++;
        }
        r.bytesWritten = written;
        r.offset = 0;
        return r;
    });

    /* Data breakpoints (watchpoints). Info: resolve an expression/variable to an
     * address + width and mint a dataId. Read-only, reader thread under the
     * machine lock. */
    g_session->registerHandler(
        [](const dap::DataBreakpointInfoRequest &req)
            -> dap::ResponseOrError<dap::DataBreakpointInfoResponse> {
            machine_lock lk; /* the machine and the source maps are the machine thread's */
            dap::DataBreakpointInfoResponse r;
            EvalResult e;
            if (req.variablesReference.has_value() && req.variablesReference.value() >= 1000)
            {
                size_t idx = (size_t)(req.variablesReference.value() - 1000);
                if (idx < g_varnodes.size())
                    e = resolve_child(g_varnodes[idx], req.name);
            }
            else if (program_rp6asm())
            {
                /* Any address, of which one without a class is a byte. */
                value_t v;
                value_clear(&g_values);
                e.ok = e.lvalue = script_address(&g_values, req.name.c_str(), &v) == VALUE_OK &&
                                  value_place(&g_values, &v, &v) == VALUE_OK;
                e.err = g_values.why;
                if (e.ok)
                {
                    e.addr = (addr_t)v.bits | (v.where->xram ? IN_XRAM : 0);
                    e.type = class_known(v.type) ? v.type : dwarf_type_number(1, false);
                    e.what = v.where->name ? std::string(v.where->name, v.where->len) : req.name;
                }
            }
            else
            {
                /* The variable's Locals scope ref (if any) names its frame. */
                int64_t ref = req.variablesReference.value(-1);
                int64_t fid = (ref >= LOCALS_REF_BASE && ref < LOCALS_REF_BASE + LOCALS_REF_SPAN)
                                  ? ref - LOCALS_REF_BASE : -1;
                e = eval_expr_at(req.name.c_str(), frame_ctx(fid));
            }
            if (!e.ok || !e.lvalue || !e.addr_ok)
            {
                r.dataId = dap::null();
                r.description = e.ok ? "not a memory location" : e.err;
                return r;
            }
            int w = e.type ? (int)dwarf_type_extent(e.type) : e.width;
            if (w <= 0 || w > 256) w = 1;
            /* The name comes too when it is one of the program and not of a frame or
             * a part of another variable: another program has it elsewhere. A program
             * of rp6asm.py has no frames, and each row is an address expression. */
            char id[16];
            snprintf(id, sizeof id, "%04X:%d:", e.addr, w);
            r.dataId = std::string(id) + (program_rp6asm() ? e.what : req.variablesReference.has_value() ? "" : req.name);
            r.description = req.name;
            r.accessTypes = {std::string("read"), std::string("write"), std::string("readWrite")};
            r.canPersist = false;
            return r;
        });

    g_session->registerHandler([](const dap::SetDataBreakpointsRequest &req,
                                  std::function<void(dap::SetDataBreakpointsResponse)> respond) {
        auto dbs = req.breakpoints;
        post([dbs, respond]() {
            dap::SetDataBreakpointsResponse r;
            drop(g_watches);
            for (auto &db : dbs)
            {
                dap::Breakpoint ob;
                unsigned addr = 0, width = 1;
                int name = 0;
                if (sscanf(db.dataId.c_str(), "%x:%u:%n", &addr, &width, &name) >= 2)
                {
                    Watch w;
                    w.name = name ? db.dataId.substr((size_t)name) : "";
                    const std::string acc = db.accessType.value("write");
                    dbg_bp_t e = {};
                    e.kind = DBG_BP_ACCESS;
                    e.origin = DBG_BP_DATA;
                    e.enabled = e.placed = true;
                    e.xram = addr & IN_XRAM;
                    e.addr = (uint16_t)addr;
                    e.width = (uint16_t)(width ? width : 1);
                    program_value_t at;
                    std::string why;
                    e.overlay = watch_place(w.name, at, why) ? at.overlay : OVERLAY_NONE;
                    e.write = (acc == "write" || acc == "readWrite");
                    e.read = (acc == "read" || acc == "readWrite");
                    e.name = const_cast<char *>(w.name.c_str());
                    ob.verified = true;
                    set_meta(db, w.meta, ob);
                    meta_texts(w.meta, e);
                    ob.id = w.id = dbg_bp_add(&e);
                    g_watches.push_back(w);
                }
                else
                    ob.verified = false;
                r.breakpoints.push_back(ob);
            }
            outbox([respond, r]() { respond(r); });
        });
    });

    /* Function breakpoints: resolve each name to its entry on the machine thread
     * (FIFO after the launch that loads the map), then respond — same ordering as
     * SetBreakpoints, since these arrive during configuration before the map exists. */
    g_session->registerHandler(
        [](const dap::SetFunctionBreakpointsRequest &req,
           std::function<void(dap::SetFunctionBreakpointsResponse)> respond) {
            auto fbs = req.breakpoints;
            post([fbs, respond]() {
                dap::SetFunctionBreakpointsResponse r;
                drop(g_func_bps);
                for (auto &fb : fbs)
                {
                    dap::Breakpoint unused;
                    Bp bp;
                    bp.function = fb.name;
                    set_meta(fb, bp.meta, unused);
                    r.breakpoints.push_back(bp_settle(bp, ""));
                    g_func_bps.push_back(bp);
                }
                outbox([respond, r]() { respond(r); });
            });
        });

    /* Bind to the stdio DAP channel; cppdap spawns the reader thread. */
#ifdef _WIN32
    /* CRLF translation would corrupt the Content-Length framing. */
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    auto in = std::make_shared<StdinReader>();
    auto out = dap::file(stdout, false);
    /* A closed pipe means the client is gone, so quit as on a disconnect. */
    g_session->bind(in, out, []() { g_quit.store(true); });
}

extern "C" void dap_pump(void)
{
    out_flush();
    std::vector<std::function<void()>> work;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        work.swap(g_queue);
    }
    for (auto &fn : work)
        fn();

    /* Resolve the launch hold once the program has reached its entry point and
     * the client has finished configuring (breakpoints set): either present the
     * entry stop, or silently continue. */
    if (!g_launch_done && g_configured.load() && g_reached_entry)
    {
        g_launch_done = true;
        if (g_stop_on_entry)
            send_stopped(DBG_REASON_ENTRY);
        else
            dbg_leave_entry();
    }

    /* A launched program that never reached its entry point: rom_load failed at the
     * frame commit (CPU left halted, entry stop unconsumed) or an empty program was
     * launched. Without this the session hangs — both the entry-resolve branch above
     * and the exit branch below wait on g_reached_entry / g_launch_done. Resolve the
     * launch so the exit branch announces/terminates. proc_exec_inflight() excludes the
     * window between proc_exec_request() and its commit. */
    if (!g_launch_done && g_launch_requested && g_configured.load() &&
        !g_reached_entry && !proc_exec_inflight() && !sys_running() && !dbg_is_stopped())
    {
        g_launch_done = true;
        if (g_session)
        {
            dap::OutputEvent ev;
            ev.category = "console";
            const char *why = proc_boot_error();
            ev.output = std::string("rp6502-emu: ") +
                        (why[0] ? why : "program failed to start\n");
            outbox_send(ev);
        }
    }

    program_changed();
    if (g_launch_done)
        type_lines();
    if (!dbg_is_stopped())
        show_running();

    /* A line of the console started a program again. */
    if (!proc_exited())
        g_terminated = false;

    /* Program exit: either keep the session alive in a stopped state so the final
     * screen + machine state stay inspectable until the client disconnects
     * (stopOnExit, the default), or terminate the session. A line of the console
     * that waits still can, and the program stays stopped however the client lets
     * it go on. */
    if (g_launch_done && proc_exited() && !dbg_is_stopped() && !script_busy())
    {
        const int code = proc_get_exit_code();
        if (!g_terminated)
        {
            /* The numeric exit code the client (VS Code) renders itself. */
            dap::ExitedEvent exited;
            exited.exitCode = code;
            outbox_send(exited);
        }
        if (g_stop_on_exit)
        {
            dbg_note_stop(w65c02_pc(cpu())); /* present halt as a stop */
            show_stopped("exited", "Program exited (code " + std::to_string(code) + ") — press Stop to close");
        }
        else if (!g_terminated)
        {
            outbox_send(dap::TerminatedEvent());
            g_term_sent = true;
        }
        g_terminated = true;
    }
}

extern "C" bool dap_quit_requested(void) { return g_quit.load(); }

extern "C" void dap_send(void)
{
    std::vector<std::function<void()>> out;
    {
        std::lock_guard<std::mutex> lk(g_outbox_mtx);
        out.swap(g_outbox);
    }
    for (auto &fn : out)
        fn();
}

extern "C" void dap_set_host(void (*lock)(void), void (*unlock)(void), void (*wake)(void))
{
    g_host_lock = lock;
    g_host_unlock = unlock;
    g_host_wake = wake;
}

extern "C" void dap_stop(void)
{
    /* The window is going away with the client still attached (the user hit [X],
     * not VS Code's Stop): announce it so the session ends cleanly instead of the
     * client seeing a dropped pipe. send() flushes (cppdap's File::write). Skip
     * when the client disconnected or closed the pipe (g_quit) or a
     * TerminatedEvent already went out. */
    out_flush();
    dap_send();
    if (g_session && !g_quit.load() && !g_term_sent)
    {
        g_session->send(dap::TerminatedEvent());
        g_term_sent = true;
    }
    /* Do NOT destroy the session: its reader thread is parked in a blocking,
     * non-interruptible read on stdin (the pipe stays open while VS Code holds its
     * end), so cppdap's destructor join would hang teardown forever. Leak it — we
     * are exiting and the OS reclaims the threads and memory. */
    (void)g_session.release();
}
