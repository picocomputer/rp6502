/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The Disassembler: memory as the assembler's listing shows a program, with
 * the address, the bytes, the cycles and the source. A line of assembly that
 * made one instruction is shown as it was written. Any other line of source,
 * such as a line of C or a macro, is shown above the instructions it made,
 * which are written with the names of the program. It follows the program,
 * steps it and sets breakpoints through dbg.c.
 */

#include "imgui.h"
#include "imgui_internal.h" /* TableSetColumnWidth */

#include "core/dap/dap_view.h"
#include "host/sokol/dbg/code.h"
#include "host/sokol/dbg/look.h"
#include "host/sokol/dbg/ops.h"
#include "host/sokol/dbg/sched.h"

extern "C"
{
#include "core/api/proc.h"
#include "core/dap/dbg.h"
#include "core/dap/program.h"
#include "core/ria/regs.h"
#include "core/sys/sys.h"
#include "core/wdc/cpu.h"
#include "core/wdc/sram.h"
#include "osal/os.h"
}

#include "chips/chips/w65c02.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

enum : uint8_t
{
    ROW_CODE,   /* an instruction */
    ROW_DATA,   /* up to eight bytes */
    ROW_SOURCE, /* a line of source above its instructions */
    ROW_LABEL,  /* a name too long to stand before what it names */
};

struct Row
{
    uint16_t addr;
    uint8_t size;
    uint8_t kind;
    bool known; /* an instruction that ran, or that a line of source made */
    bool whole; /* the source line is this one instruction, and is shown for it */
    bool named; /* its name is in the row above */
    const char *text; /* the line of source that it is, or that is shown for it */
};

static std::vector<Row> g_rows;
static std::vector<int> g_row_of; /* by address, its row */
static uint8_t g_ran[0x2000];     /* by address, a bit for an instruction that began there */
static unsigned g_ran_in;         /* the program_generation() that those ran in */
static bool g_ran_more;           /* since the rows were made */
static uint16_t g_pc;             /* of the instruction that runs */
static unsigned g_made_for = (unsigned)-1;
static bool g_follow = true;
static unsigned g_rows_made; /* another number each time the rows are made */
static int g_show = -1;     /* an address to scroll to */
static bool g_focused;

/* A byte as the 6502 reads it: the RIA's registers, where the program's own
 * calls end, are the RIA's and not RAM. Without what a read of one does. */
static uint8_t peek(uint32_t a)
{
    a &= 0xFFFF;
    return a >= 0xFFE0 ? regs[a & 0x1F] : sram[a];
}

static bool ran(uint16_t a) { return g_ran[a >> 3] >> (a & 7) & 1; }

/* Where an instruction began in the program before is no instruction of this
 * one: asked before one is added, and before they are read. */
static void ran_in_this_program(void)
{
    if (g_ran_in == program_generation())
        return;
    g_ran_in = program_generation();
    std::memset(g_ran, 0, sizeof g_ran);
}

/* A number that is another one after another program was opened or another
 * overlay was loaded: until then an address has the same names and the same
 * line of source. Never 0. */
static unsigned names_now(void)
{
    static unsigned names, generation = (unsigned)-1;
    static std::vector<bool> loaded;
    const overlays_t *ov = program_overlays();
    bool same = generation == program_generation() && loaded.size() == (size_t)ov->count;
    for (int i = 0; same && i < ov->count; i++)
        same = loaded[(size_t)i] == ov->at[i].loaded;
    if (!same)
    {
        generation = program_generation();
        loaded.resize((size_t)ov->count);
        for (int i = 0; i < ov->count; i++)
            loaded[(size_t)i] = ov->at[i].loaded;
        names++;
    }
    return names;
}

/* program_where, asked once for an address while the names are the same. */
static program_where_t where(uint16_t addr)
{
    static struct
    {
        unsigned names;
        uint16_t addr;
        program_where_t w;
    } asked[256];
    auto &a = asked[addr & 255];
    const unsigned names = names_now();
    if (a.names != names || a.addr != addr)
    {
        program_where(addr, &a.w);
        a.names = names;
        a.addr = addr;
    }
    return a.w;
}

/* The instructions that ran last, oldest overwritten first. One that ran again
 * and again with nothing between, as a branch to itself does while it waits,
 * is there once, with the cycles of all its times. */
#define HISTORY 4096
static struct
{
    uint16_t addr;
    uint64_t times;
    uint64_t cycles; /* that it took, all its times together */
} g_history[HISTORY];
static unsigned g_history_at; /* how many there were in all; the newest is at this less one */

/* The kinds of breakpoint that the Breakpoints window makes, and how the
 * table of dbg.c, which has them all, calls each. */
static const char *const bp_kinds[] = {"Execute at", "Byte is", "Word is", "Written at", "Read at", "IRQ", "NMI"};
static const int bp_kind_is[] = {DBG_BP_RUN, DBG_BP_BYTE, DBG_BP_WORD, DBG_BP_ACCESS, DBG_BP_ACCESS, DBG_BP_IRQ, DBG_BP_NMI};
enum { BP_KIND_READ = 4 };
static const char *const bp_conds[] = {"==", "!=", ">", "<", ">=", "<="};

void code_tick(uint64_t pins)
{
    static uint64_t pins_were;
    const uint64_t rose = pins & ~pins_were;
    pins_were = pins;
    if (rose & W65C02_IRQ)
        dbg_interrupt(false);
    if (rose & W65C02_NMI)
        dbg_interrupt(true);
    if (!(pins & W65C02_SYNC))
    {
        /* Another cycle of the instruction that runs. */
        if (g_history_at)
            g_history[(g_history_at - 1) % HISTORY].cycles++;
        return;
    }
    g_pc = (uint16_t)(pins & 0xFFFF);
    if (g_history_at && g_history[(g_history_at - 1) % HISTORY].addr == g_pc)
        g_history[(g_history_at - 1) % HISTORY].times++;
    else
    {
        g_history[g_history_at % HISTORY].addr = g_pc;
        g_history[g_history_at % HISTORY].cycles = 0;
        g_history[g_history_at++ % HISTORY].times = 1;
    }
    g_history[(g_history_at - 1) % HISTORY].cycles++; /* the cycle that fetched it */
    ran_in_this_program();
    if (!ran(g_pc))
    {
        g_ran[g_pc >> 3] |= (uint8_t)(1u << (g_pc & 7));
        g_ran_more = true;
    }
}

bool code_focused(void) { return g_focused; }

/* ---- the place that is chosen ---- */

static struct
{
    bool has, xram;
    uint32_t addr, size;
    unsigned serial;
    int from;
} g_sel;
/* The lines of source that made what is chosen, with the line that defines the
 * name at its first address, and the first of them: a line of code, or else
 * that definition. */
static std::map<std::string, std::set<int>> g_sel_lines;
static std::string g_sel_file;
static int g_sel_line;

/* The lines of what is chosen, as memory is now. */
static void select_lines(void)
{
    g_sel_lines.clear();
    g_sel_file.clear();
    g_sel_line = 0;
    for (uint32_t a = g_sel.addr; g_sel.has && !g_sel.xram && a < g_sel.addr + g_sel.size; a++)
    {
        program_where_t w;
        program_where((uint16_t)a, &w);
        if (!w.file)
            continue;
        g_sel_lines[w.file].insert(w.line);
        if (g_sel_file.empty())
        {
            g_sel_file = w.file;
            g_sel_line = w.line;
        }
    }
    if (!g_sel.has)
        return;
    /* The name that the first address is, or the variable that it is inside:
     * an address with a line of its own is an instruction under a label. */
    program_where_t w;
    if (g_sel.xram)
        program_where_xram((uint16_t)g_sel.addr, &w);
    else
        program_where((uint16_t)g_sel.addr, &w);
    if (!w.label && w.base && !w.function && !w.file)
    {
        if (g_sel.xram)
            program_where_xram((uint16_t)(g_sel.addr - w.offset), &w);
        else
            program_where((uint16_t)(g_sel.addr - w.offset), &w);
    }
    if (!w.decl_file)
        return;
    g_sel_lines[w.decl_file].insert(w.decl_line);
    if (g_sel_file.empty())
    {
        g_sel_file = w.decl_file;
        g_sel_line = w.decl_line;
    }
}

void select_set(int from, bool xram, uint16_t addr, uint32_t size)
{
    g_sel.has = true;
    g_sel.xram = xram;
    g_sel.addr = addr;
    g_sel.size = size ? size : 1;
    if (g_sel.addr + g_sel.size > 0x10000)
        g_sel.size = 0x10000 - g_sel.addr;
    g_sel.from = from;
    g_sel.serial++;
    select_lines();
}

bool select_has(bool xram, uint32_t addr, uint32_t size)
{
    return g_sel.has && g_sel.xram == xram && addr < g_sel.addr + g_sel.size && g_sel.addr < addr + (size ? size : 1);
}

bool select_has_op(uint16_t addr)
{
    const op_t *op = &ops[peek(addr)];
    return select_has(false, addr, op->name[0] ? op_size[op->mode] : 1);
}

bool select_get(bool *xram, uint16_t *addr, uint32_t *size)
{
    *xram = g_sel.xram;
    *addr = (uint16_t)g_sel.addr;
    *size = g_sel.size;
    return g_sel.has;
}

unsigned select_serial(void) { return g_sel.serial; }
int select_from(void) { return g_sel.from; }
unsigned select_color(void) { return look(LOOK_SELECTED); }

void code_show(uint16_t addr) { select_set(SELECT_ANY, false, addr, 1); }

/* ---- the source ---- */

const char *code_base_name(const char *path)
{
    const char *slash = std::strrchr(path, '/');
    const char *back = std::strrchr(path, '\\');
    if (back > slash)
        slash = back;
    return slash ? slash + 1 : path;
}

static std::map<std::string, std::vector<std::string>> g_sources;
/* By source file and line, where the line's code begins in each overlay that
 * has it, loaded or not, and in none. A file that only defines names, such as
 * one of variables, has no lines here. */
struct Place
{
    uint16_t addr;
    int overlay;
    int nth; /* among the places of its line, as the line table has them */
};
static std::map<std::string, std::map<int, std::vector<Place>>> g_line_addr;
static unsigned g_line_addr_of = (unsigned)-1; /* the program_generation() that its places are of */

/* The lines of a source file, by the name that the ELF file has for it. The
 * file is where program_source finds it. Empty when it is not found. */
static const std::vector<std::string> &source_lines(const char *file)
{
    auto found = g_sources.find(file);
    if (found != g_sources.end())
        return found->second;
    std::vector<std::string> &lines = g_sources[file];
    char path[1024];
    FILE *f = program_source(file, path, sizeof path) ? os_fopen(path, "rb") : nullptr;
    if (!f)
        return lines;
    std::string line;
    for (int c; (c = std::fgetc(f)) != EOF;)
    {
        if (c == '\n')
        {
            lines.push_back(line);
            line.clear();
        }
        else if (c == '\t')
            line.append(8 - line.size() % 8, ' ');
        else if (c != '\r')
            line.push_back((char)c);
    }
    if (!line.empty())
        lines.push_back(line);
    std::fclose(f);
    return lines;
}

/* Whether a source file was written after the program was built, asked once
 * for each time the rows are made. */
static std::map<std::string, bool> g_changed;
static bool source_changed(const char *file)
{
    auto found = g_changed.find(file);
    if (found != g_changed.end())
        return found->second;
    return g_changed[file] = program_source_changed(file);
}

/* A line of source for the Disassembler, which shows none of a file that
 * changed: its lines may not be those of the instructions. */
static const char *source_line(const char *file, int line)
{
    if (source_changed(file))
        return nullptr;
    const std::vector<std::string> &lines = source_lines(file);
    return line >= 1 && (size_t)line <= lines.size() ? lines[(size_t)line - 1].c_str() : nullptr;
}

static bool is_assembly(const char *file)
{
    const char *dot = std::strrchr(file, '.');
    return dot && (!std::strcmp(dot, ".asm") || !std::strcmp(dot, ".s") || !std::strcmp(dot, ".S") ||
                   !std::strcmp(dot, ".inc") || !std::strcmp(dot, ".a65"));
}

/* ---- the rows ---- */

/* The registers every program has, by the names of rp6asm.inc, and the
 * vectors after them. From RIA_SPIN to the RTS they are a few instructions
 * that the RIA writes: where a call waits and gets its result. */
static const struct { uint16_t addr; uint8_t size; const char *name; } ria_names[] = {
    {0xFFD0, 16, "VIA"}, {0xFFE0, 1, "RIA_READY"}, {0xFFE1, 1, "RIA_TX"}, {0xFFE2, 1, "RIA_RX"},
    {0xFFE3, 1, "RIA_VSYNC"}, {0xFFE4, 1, "RIA_RW0"}, {0xFFE5, 1, "RIA_STEP0"}, {0xFFE6, 2, "RIA_ADDR0"},
    {0xFFE8, 1, "RIA_RW1"}, {0xFFE9, 1, "RIA_STEP1"}, {0xFFEA, 2, "RIA_ADDR1"}, {0xFFEC, 1, "RIA_XSTACK"},
    {0xFFED, 2, "RIA_ERRNO"}, {0xFFEF, 1, "RIA_OP"}, {0xFFF0, 1, "RIA_IRQ"}, {0xFFF1, 1, "RIA_SPIN"},
    {0xFFF2, 1, "RIA_BUSY"}, {0xFFF4, 1, "RIA_A"}, {0xFFF6, 1, "RIA_X"}, {0xFFF8, 2, "RIA_SREG"},
    {0xFFFA, 2, "NMI"}, {0xFFFC, 2, "RESET"}, {0xFFFE, 2, "IRQ"},
};

/* The name of an address: the program's, or a register's. */
static const char *label_of(uint16_t addr)
{
    const program_where_t w = where(addr);
    if (w.label)
        return w.label;
    for (const auto &r : ria_names)
        if (r.addr == addr && addr >= 0xFFE0)
            return r.name;
    return nullptr;
}

/* Whether the instruction leaves nothing to run after it. */
static bool ends_flow(uint8_t opcode)
{
    return opcode == 0x60 || opcode == 0x40 || opcode == 0x4C || opcode == 0x6C || opcode == 0x7C ||
           opcode == 0x80 || opcode == 0xDB;
}

/* What the program says of each address, read while the names are the same. */
static struct
{
    const char *file; /* the source line of its instruction; NULL for none */
    int line;
    bool starts;   /* that line's first instruction is here */
    uint8_t label; /* 1: a name with a size that is no function is there: data, 2: a name too long for its row, which has seven columns for it and its colon */
    bool vacant;   /* overlays take turns there and none is loaded: bytes of no part of the program */
} g_about[0x10000];
static unsigned g_about_names; /* the names_now() that it was read in */

static void read_program(void)
{
    const dwarf_line_t *lines = program_lines();
    const overlays_t *ov = program_overlays();
    for (uint32_t a = 0; a < 0x10000; a++)
    {
        program_where_t w;
        program_where((uint16_t)a, &w);
        g_about[a].file = w.file;
        g_about[a].line = w.line;
        g_about[a].starts = w.starts;
        g_about[a].label = (uint8_t)((w.label && !w.function && !w.file && w.size ? 1 : 0) | (w.label && std::strlen(w.label) > 6 ? 2 : 0));
        g_about[a].vacant = overlays_vacant(ov, (uint16_t)a);
    }
    /* The lines of every overlay, loaded or not, so that a breakpoint can be
     * where the code is yet to come: the lowest address of a line in each.
     * They are the same while the program is. */
    if (g_line_addr_of != program_generation())
    {
        g_line_addr_of = program_generation();
        g_line_addr.clear();
        const char *file;
        int line, overlay;
        uint16_t addr;
        for (size_t i = 0; dwarf_line_row(lines, i, &file, &line, &addr, &overlay); i++)
        {
            if (!file)
                continue;
            std::vector<Place> &places = g_line_addr[file][line];
            bool has = false;
            for (const Place &place : places)
                has = has || place.overlay == overlay;
            if (!has)
                places.push_back({addr, overlay, (int)places.size()});
        }
    }
    /* First the places that are loaded now, the last of them in the line
     * table first, and then the others as the table has them. A file that
     * has no lines is here for its names alone, of what was loaded before. */
    for (auto file = g_line_addr.begin(); file != g_line_addr.end();)
    {
        for (auto &line : file->second)
            if (line.second.size() > 1)
                std::sort(line.second.begin(), line.second.end(), [ov](const Place &a, const Place &b) {
                    const bool a_loaded = overlays_visible(ov, a.overlay), b_loaded = overlays_visible(ov, b.overlay);
                    if (a_loaded != b_loaded)
                        return a_loaded;
                    return a_loaded ? a.nth > b.nth : a.nth < b.nth;
                });
        file = file->second.empty() ? g_line_addr.erase(file) : std::next(file);
    }
    int names_count;
    const dwarf_name_t *names = dwarf_info_names(program_info(), &names_count);
    for (int i = 0; i < names_count; i++)
        if (names[i].kind == DWARF_NAME_ADDRESS && names[i].has_value && names[i].file &&
            overlays_visible(program_overlays(), names[i].overlay))
            g_line_addr[names[i].file];
    /* The registers: each on a row of its own, and the instructions among them. */
    for (const auto &r : ria_names)
        if (r.addr >= 0xFFE0)
            g_about[r.addr].label = (uint8_t)(1 | (std::strlen(r.name) > 6 ? 2 : 0));
    for (uint32_t a : {0xFFF1u, 0xFFF3u, 0xFFF5u, 0xFFF7u})
        g_about[a].label &= (uint8_t)~1;
    g_about[0xFFF2].label = g_about[0xFFF4].label = g_about[0xFFF6].label = 0; /* operands of those */
}

static void make_rows(void)
{
    ran_in_this_program();
    const unsigned names = names_now();
    if (g_about_names != names)
    {
        read_program();
        g_about_names = names;
    }
    /* A file of the program before, one that changed and one that was not
     * found are read again. */
    g_changed.clear();
    if (g_made_for != program_generation())
        g_sources.clear();
    for (auto file = g_sources.begin(); file != g_sources.end();)
        if (file->second.empty() || source_changed(file->first.c_str()))
            file = g_sources.erase(file);
        else
            file++;
    g_rows.clear();
    g_rows_made++;
    g_row_of.assign(0x10000, 0);
    static uint8_t start[0x10000]; /* 1: a line of source begins, 2: an instruction ran */
    for (uint32_t a = 0; a < 0x10000; a++)
    {
        /* What ran there was of an overlay that is gone. */
        if (g_about[a].vacant)
            g_ran[a >> 3] &= (uint8_t)~(1u << (a & 7));
        start[a] = (uint8_t)((g_about[a].starts ? 1 : 0) | (ran((uint16_t)a) ? 2 : 0));
    }
    for (uint32_t a : {0xFFF1u, 0xFFF3u, 0xFFF5u, 0xFFF7u})
        start[a] |= 1; /* the instructions among the registers */
    bool code = false;
    const char *last_file = nullptr;
    int last_line = 0;
    for (uint32_t a = 0; a < 0x10000;)
    {
        const uint8_t label = g_about[a].label;
        if (((label & 1) && !start[a]) || g_about[a].vacant)
            code = false;
        if (start[a] || code)
        {
            const op_t *op = &ops[peek(a)];
            uint32_t size = op->name[0] ? op_size[op->mode] : 1;
            /* An instruction that the next known one begins inside of is not
             * one, nor one that reaches into bytes of nothing. */
            bool fits = a + size <= 0x10000;
            for (uint32_t i = 1; fits && i < size; i++)
                fits = !start[a + i] && !g_about[a + i].vacant;
            if (fits && (start[a] || op->name[0]))
            {
                Row row = {(uint16_t)a, (uint8_t)size, ROW_CODE, start[a] != 0, false, false, nullptr};
                const char *const file = g_about[a].file;
                const int line = g_about[a].line;
                if (file && g_about[a].starts && (file != last_file || line != last_line))
                {
                    last_file = file;
                    last_line = line;
                    /* A line of assembly is shown for its instruction when it made
                     * only that one: the next line begins right after it. */
                    const bool only = a + size > 0xFFFF || !g_about[a + size].file || g_about[a + size].starts;
                    const char *const text = source_line(file, line);
                    if (text && is_assembly(file) && only)
                    {
                        row.whole = true;
                        row.text = text;
                    }
                    else if (text)
                        g_rows.push_back({(uint16_t)a, 0, ROW_SOURCE, true, false, false, text});
                }
                if ((label & 2) && !row.whole)
                {
                    g_rows.push_back({(uint16_t)a, 0, ROW_LABEL, true, false, false, nullptr});
                    row.named = true;
                }
                for (uint32_t i = 0; i < size; i++)
                    g_row_of[a + i] = (int)g_rows.size();
                g_rows.push_back(row);
                code = !ends_flow(peek(a));
                a += size;
                continue;
            }
            code = false;
        }
        /* Data: to the next name, the next instruction or the eighth byte. */
        uint32_t size = 1;
        while (size < 8 && a + size < 0x10000 && !start[a + size] && !g_about[a + size].label)
            size++;
        if (label & 2)
            g_rows.push_back({(uint16_t)a, 0, ROW_LABEL, false, false, false, nullptr});
        for (uint32_t i = 0; i < size; i++)
            g_row_of[a + i] = (int)g_rows.size();
        g_rows.push_back({(uint16_t)a, (uint8_t)size, ROW_DATA, false, false, (label & 2) != 0, nullptr});
        a += size;
    }
    g_ran_more = false;
    g_made_for = program_generation();
}

/* ---- the text ---- */

/* An address as the program names it: the name, the name and how far past it,
 * or the number. */
static int name_of(uint16_t addr, bool zp, char *out, size_t size)
{
    const program_where_t w = where(addr);
    if (w.label)
        return std::snprintf(out, size, "%s", w.label);
    if (w.base && !w.function)
        return std::snprintf(out, size, "%s+%u", w.base, (unsigned)w.offset);
    for (const auto &r : ria_names)
        if (addr >= r.addr && addr - r.addr < r.size)
            return addr == r.addr ? std::snprintf(out, size, "%s", r.name)
                                  : std::snprintf(out, size, "%s+%u", r.name, (unsigned)(addr - r.addr));
    return std::snprintf(out, size, zp ? "$%02X" : "$%04X", addr);
}

/* The instruction at addr, as the assembler reads it. */
static void instruction(uint16_t addr, char *out, size_t size)
{
    const uint8_t opcode = peek(addr);
    const op_t *op = &ops[opcode];
    const uint8_t b1 = peek((uint16_t)(addr + 1)), b2 = peek((uint16_t)(addr + 2));
    const uint16_t word = (uint16_t)(b1 | b2 << 8);
    char n[96], m[96];
    if (!op->name[0])
    {
        std::snprintf(out, size, ".byte $%02X", opcode);
        return;
    }
    switch (op->mode)
    {
    case OP_IMP: std::snprintf(out, size, "%s", op->name); break;
    case OP_IMM: std::snprintf(out, size, "%s #$%02X", op->name, b1); break;
    case OP_ZP: name_of(b1, true, n, sizeof n); std::snprintf(out, size, "%s %s", op->name, n); break;
    case OP_ZPX: name_of(b1, true, n, sizeof n); std::snprintf(out, size, "%s %s,x", op->name, n); break;
    case OP_ZPY: name_of(b1, true, n, sizeof n); std::snprintf(out, size, "%s %s,y", op->name, n); break;
    case OP_ABS: name_of(word, false, n, sizeof n); std::snprintf(out, size, "%s %s", op->name, n); break;
    case OP_ABSX: name_of(word, false, n, sizeof n); std::snprintf(out, size, "%s %s,x", op->name, n); break;
    case OP_ABSY: name_of(word, false, n, sizeof n); std::snprintf(out, size, "%s %s,y", op->name, n); break;
    case OP_INDX: name_of(b1, true, n, sizeof n); std::snprintf(out, size, "%s (%s,x)", op->name, n); break;
    case OP_INDY: name_of(b1, true, n, sizeof n); std::snprintf(out, size, "%s (%s),y", op->name, n); break;
    case OP_IND: name_of(b1, true, n, sizeof n); std::snprintf(out, size, "%s (%s)", op->name, n); break;
    case OP_JIND: name_of(word, false, n, sizeof n); std::snprintf(out, size, "%s (%s)", op->name, n); break;
    case OP_JINDX: name_of(word, false, n, sizeof n); std::snprintf(out, size, "%s (%s,x)", op->name, n); break;
    case OP_REL:
        name_of((uint16_t)(addr + 2 + (int8_t)b1), false, n, sizeof n);
        std::snprintf(out, size, "%s %s", op->name, n);
        break;
    case OP_ZPREL:
        name_of(b1, true, n, sizeof n);
        name_of((uint16_t)(addr + 3 + (int8_t)b2), false, m, sizeof m);
        std::snprintf(out, size, "%s %s,%s", op->name, n, m);
        break;
    }
}

/* The source column of a row that has no line of source to show: the name of
 * the address, as a label, and the instruction or the bytes; or the name alone
 * on its own row. Written once while the bytes and the names are the same. */
static const char *written(const Row &row)
{
    static struct
    {
        unsigned names;
        uint16_t addr;
        uint8_t kind, count;
        bool named;
        uint8_t bytes[8];
        char text[256];
    } made[1024];
    /* The bytes that the text says: an instruction's are its opcode and two
     * more, as instruction() reads them. */
    const uint8_t count = row.kind == ROW_CODE ? 3 : row.size;
    uint8_t bytes[8];
    for (int i = 0; i < count; i++)
        bytes[i] = peek((uint16_t)(row.addr + i));
    /* A name's own row and the row that it names are not at the same place. */
    auto &m = made[(row.addr ^ (row.kind == ROW_LABEL ? 512 : 0)) & 1023];
    const unsigned names = names_now();
    if (m.names == names && m.addr == row.addr && m.kind == row.kind && m.count == count && m.named == row.named &&
        !std::memcmp(m.bytes, bytes, count))
        return m.text;
    m.names = names;
    m.addr = row.addr;
    m.kind = row.kind;
    m.count = count;
    m.named = row.named;
    std::memcpy(m.bytes, bytes, count);
    const char *label = label_of(row.addr);
    if (row.kind == ROW_LABEL)
    {
        std::snprintf(m.text, sizeof m.text, "%s:", label ? label : "");
        return m.text;
    }
    char text[128];
    if (row.kind == ROW_CODE)
        instruction(row.addr, text, sizeof text);
    else
    {
        /* Data, as the characters it may be. */
        int n = 0;
        text[n++] = '|';
        for (int i = 0; i < row.size; i++)
            text[n++] = bytes[i] >= 32 && bytes[i] < 127 ? (char)bytes[i] : '.';
        text[n++] = '|';
        text[n] = 0;
    }
    if (label && !row.named)
    {
        char name[80];
        std::snprintf(name, sizeof name, "%s:", label);
        std::snprintf(m.text, sizeof m.text, "%-7s %s", name, text);
    }
    else
        std::snprintf(m.text, sizeof m.text, "        %s", text);
    return m.text;
}

/* The source column of the instruction at addr, as the Disassembler has it. */
static const char *source_of(uint16_t addr)
{
    if (g_rows.empty())
        return "";
    const Row &row = g_rows[(size_t)g_row_of[addr]];
    if (row.whole && row.addr == addr)
        return row.text;
    Row at = row;
    if (row.addr != addr || row.kind != ROW_CODE)
        at = {addr, 1, ROW_CODE, false, false, false, nullptr};
    return written(at);
}

static void refresh(void);

bool code_op_at(uint16_t addr, uint16_t *start, uint32_t *size)
{
    if (g_rows.empty())
        refresh();
    if (g_rows.empty())
        return false;
    const Row &row = g_rows[(size_t)g_row_of[addr]];
    if (row.kind != ROW_CODE || !row.known)
        return false;
    *start = row.addr;
    *size = row.size;
    return true;
}

void code_source_text(uint16_t addr, char *out, size_t size)
{
    if (g_rows.empty())
        refresh();
    const char *line = source_of(addr);
    /* Without what a label's column leaves blank. */
    while (*line == ' ')
        line++;
    std::snprintf(out, size, "%s", line);
}

/* The place that was typed, as dbg_places reads it: a symbol, an address in
 * hex, or xram( ) around one. A symbol of overlays that take turns is where
 * the one that is loaded has it. On a failure why says why. */
static bool typed_address(const char *text, dbg_place_t *place, char *why, size_t why_size)
{
    return dbg_places(text, place, 1, why, why_size) == 1;
}

/* Where the program is, in words: "$0205 main  src/main.c:12". */
void code_where(uint16_t addr, char *out, size_t size)
{
    const program_where_t w = where(addr);
    int n = std::snprintf(out, size, "$%04X", addr);
    if (w.base && n < (int)size)
        n += w.offset ? std::snprintf(out + n, size - (size_t)n, " %s+%u", w.base, (unsigned)w.offset)
                      : std::snprintf(out + n, size - (size_t)n, " %s", w.base);
    if (w.file && n < (int)size)
        std::snprintf(out + n, size - (size_t)n, "  %s:%d", code_base_name(w.file), w.line);
}

/* The rows follow the program: another one, another overlay, or an
 * instruction that ran where none was known. The job of the Disassembler,
 * of Source and of Execution History. */
static void refresh(void)
{
    const overlays_t *ov = program_overlays();
    /* What is chosen has other lines in another program or another overlay. */
    static std::vector<bool> loaded_were;
    static std::vector<uint32_t> arrived_were;
    bool other = g_made_for != program_generation();
    if (other)
    {
        loaded_were.clear();
        arrived_were.clear();
    }
    loaded_were.resize((size_t)ov->count);
    arrived_were.resize((size_t)ov->count);
    for (int i = 0; i < ov->count; i++)
    {
        /* One that went and came back since the last look arrived again. */
        const overlay_t *o = &ov->at[i];
        if (o->loaded == loaded_were[(size_t)i] && o->arrived == arrived_were[(size_t)i])
            continue;
        loaded_were[(size_t)i] = o->loaded;
        arrived_were[(size_t)i] = o->arrived;
        other = true;
        /* The instructions that ran where it is are not those of what is
         * there now. */
        for (int k = 0; k < o->nparts && !o->xram; k++)
            for (uint32_t a = o->parts[k].addr; a < o->parts[k].addr + o->parts[k].size; a++)
                g_ran[a >> 3] &= (uint8_t)~(1u << (a & 7));
    }
    if (g_rows.empty() || other || g_ran_more)
        make_rows();
    if (other)
        select_lines();
}

/* ---- the window ---- */

/* The dot of a breakpoint in the column of marks, over the item that takes its
 * click: the overlay's own red, dim when it is switched off, and the editor's
 * blue, which a click here does not change. */
static void draw_mark(ImDrawList *dl, ImVec2 p, float h, int mark)
{
    const ImVec2 at(p.x + h * 0.45f, p.y + h * 0.5f);
    if (mark == DBG_MARK_ON)
        dl->AddCircleFilled(at, h * 0.36f, look(LOOK_BREAKPOINT));
    else if (mark == DBG_MARK_OFF)
        dl->AddCircleFilled(at, h * 0.36f, look(LOOK_BREAKPOINT_OFF));
    else if (mark == DBG_MARK_EDITOR)
    {
        dl->AddCircleFilled(at, h * 0.36f, look(LOOK_EDITOR_BREAKPOINT));
        ImGui::SetItemTooltip("An instruction breakpoint of the editor, which removes it");
    }
    else if (ImGui::IsItemHovered())
        dl->AddCircle(at, h * 0.36f, look(LOOK_BREAKPOINT));
}

/* The breakpoint that stopped the program, in words after where it stopped:
 * " (breakpoint)", " (ticks: Written)". Empty for another stop. */
static void stopped_by(char *out, size_t size)
{
    out[0] = 0;
    for (int i = 0; i < dbg_bp_count(); i++)
    {
        const dbg_bp_t *bp = dbg_bp_at(i);
        if (!bp->stopped)
            continue;
        char what[128];
        dbg_bp_what(bp, what, sizeof what);
        program_where_t w;
        if (bp->xram)
            program_where_xram(bp->addr, &w);
        else
            w = where(bp->addr);
        if (bp->kind == DBG_BP_RUN)
            std::snprintf(out, size, " (breakpoint%s)", bp->origin == DBG_BP_WINDOW ? "" : " of the editor");
        else if (bp->kind == DBG_BP_IRQ || bp->kind == DBG_BP_NMI)
            std::snprintf(out, size, " (%s)", what);
        else if (w.label)
            std::snprintf(out, size, " (%s: %s)", w.label, what);
        else
            std::snprintf(out, size, " (%s$%04X: %s)", bp->xram ? "XRAM " : "", bp->addr, what);
        return;
    }
}

static bool button(const char *label, ImGuiKey key, const char *key_name, bool enabled)
{
    ImGui::BeginDisabled(!enabled);
    bool hit = ImGui::Button(label);
    if (key_name)
        ImGui::SetItemTooltip("%s", key_name);
    ImGui::EndDisabled();
    return enabled && (hit || (g_focused && key != ImGuiKey_None &&
                               ImGui::IsKeyPressed(key, key != ImGuiKey_F5 && key != ImGuiKey_F6)));
}

void code_draw(const char *title, bool *open)
{
    g_focused = false;
    if (!*open)
        return;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 46, em * 34), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title, open))
    {
        ImGui::End();
        return;
    }
    g_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

    static const int job = sched_job(title, refresh);
    sched_on_screen(job);

    const bool running = sys_running();
    const bool stopped = running && dbg_is_stopped();
    const uint16_t pc = stopped ? dbg_stop_pc() : g_pc;
    char text[256], state[512];
    if (!running)
        std::snprintf(state, sizeof state, "Exited with code %d", proc_get_exit_code());
    else
    {
        code_where(pc, text, sizeof text);
        char why[160];
        stopped_by(why, sizeof why);
        std::snprintf(state, sizeof state, "%s %s%s", stopped ? "Paused at" : "Running at", text, stopped ? why : "");
    }
    look_text("##state", state);
    if (button("Continue", ImGuiKey_F5, "F5", stopped))
        dbg_continue();
    ImGui::SameLine();
    if (button("Pause", ImGuiKey_F6, "F6", running && !stopped))
        dbg_request_pause();
    ImGui::SameLine();
    if (button("Step Into", ImGuiKey_F11, "F11", stopped))
        dbg_step(DBG_STEP_INSTR);
    ImGui::SameLine();
    if (button("Step Over", ImGuiKey_F10, "F10", stopped))
        dbg_step(DBG_STEP_LINE_OVER);
    ImGui::SameLine();
    if (button("Step Out", ImGuiKey_None, nullptr, stopped))
        dap_view_step_out();
    ImGui::SameLine();
    if (ImGui::Checkbox("Follow", &g_follow) && g_follow)
        g_show = pc;
    ImGui::SetItemTooltip("Keep the instruction that runs in view");
    ImGui::SameLine();
    static char go[64];
    static char why[128];
    ImGui::SetNextItemWidth(em * 12);
    if (ImGui::InputTextWithHint("##go", "go to symbol or address", go, sizeof go, ImGuiInputTextFlags_EnterReturnsTrue) && go[0])
    {
        dbg_place_t place;
        if (typed_address(go, &place, why, sizeof why))
        {
            select_set(SELECT_ANY, place.xram, place.addr, 1);
            go[0] = 0;
        }
    }
    if (why[0])
        ImGui::TextColored(look_vec4(LOOK_ERROR_TEXT), "%s", why);

    /* What was chosen in another window comes into view, and the program is no
     * longer followed away from it. */
    static unsigned chosen;
    static int drawn;
    const bool shown_before = ImGui::GetFrameCount() - drawn <= 1;
    drawn = ImGui::GetFrameCount();
    if (chosen != g_sel.serial)
    {
        chosen = g_sel.serial;
        /* A window that was not in sight when the choice was made keeps
         * following the program, if it was. */
        if (g_sel.has && !g_sel.xram && g_sel.from != SELECT_CODE && (shown_before || !g_follow))
        {
            g_show = (int)g_sel.addr;
            g_follow = false;
        }
    }

    /* Stopping anew brings the place into view. A program that is followed
     * comes into view when it is at another row, and when the rows were made
     * again, which moves them under the view. */
    static bool was_stopped;
    static uint16_t was_pc;
    static unsigned was_made;
    if (stopped && (!was_stopped || pc != was_pc))
        g_show = pc;
    else if (g_follow && running && !stopped && (g_row_of[pc] != g_row_of[was_pc] || was_made != g_rows_made))
        g_show = pc;
    was_stopped = stopped;
    was_pc = pc;
    was_made = g_rows_made;

    if (g_focused && g_sel.has && !g_sel.xram && !g_rows.empty() && ImGui::IsKeyPressed(ImGuiKey_F9, false))
    {
        /* At the instruction that holds what is chosen, which can be one of its
         * later bytes, and not at data. */
        const Row &row = g_rows[(size_t)g_row_of[g_sel.addr]];
        if (row.kind == ROW_CODE)
            dbg_bp_click(row.addr);
    }

    const ImU32 col_dim = look(LOOK_DIM_TEXT);
    const ImU32 col_source = look(LOOK_SOURCE_TEXT);
    const ImU32 col_pc = look(LOOK_STOP_ARROW);
    if (ImGui::BeginTable("##code", 5,
                          ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable |
                              ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("##mark", ImGuiTableColumnFlags_NoHide | ImGuiTableColumnFlags_NoResize, em * 1.6f);
        ImGui::TableSetupColumn("Address", 0, em * 4.3f);
        ImGui::TableSetupColumn("Bytes", 0, em * 12.5f);
        ImGui::TableSetupColumn("Cycles", 0, em * 3.6f);
        ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_NoHide);
        ImGui::TableHeadersRow();
        const float row_h = ImGui::GetTextLineHeightWithSpacing();
        if (g_show >= 0 && !g_rows.empty())
        {
            /* Into view, a third of the way down, when it is not in view yet. */
            const float at = (float)g_row_of[g_show] * row_h;
            const float top = ImGui::GetScrollY(), tall = ImGui::GetWindowHeight() - row_h * 2;
            if (at < top || at > top + tall - row_h * 2)
                ImGui::SetScrollY(at - tall / 3 > 0 ? at - tall / 3 : 0);
            g_show = -1;
        }
        ImGuiListClipper clipper;
        clipper.Begin((int)g_rows.size(), row_h);
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++)
            {
                const Row &row = g_rows[(size_t)i];
                ImGui::TableNextRow(0, row_h);
                ImGui::PushID(i);
                const bool at_pc = running && row.kind == ROW_CODE && row.addr == pc;
                if (at_pc)
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, look(LOOK_STOP_ROW));
                else if (row.kind != ROW_SOURCE && row.kind != ROW_LABEL && select_has(false, row.addr, row.size))
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, select_color());

                /* The mark: a breakpoint's dot and the arrow of the instruction
                 * that runs. A click sets and clears the breakpoint. */
                ImGui::TableNextColumn();
                if (row.kind == ROW_CODE)
                {
                    const ImVec2 p = ImGui::GetCursorScreenPos();
                    const float h = ImGui::GetTextLineHeight();
                    if (ImGui::InvisibleButton("##bp", ImVec2(em * 1.6f, h)))
                        dbg_bp_click(row.addr);
                    ImDrawList *dl = ImGui::GetWindowDrawList();
                    draw_mark(dl, p, h, dbg_bp_mark(row.addr));
                    if (at_pc)
                        dl->AddTriangleFilled(ImVec2(p.x + h * 0.95f, p.y + h * 0.15f), ImVec2(p.x + h * 0.95f, p.y + h * 0.85f),
                                              ImVec2(p.x + h * 1.5f, p.y + h * 0.5f), col_pc);
                }

                if (row.kind == ROW_LABEL)
                {
                    ImGui::TableSetColumnIndex(4);
                    ImGui::TextUnformatted(written(row));
                    ImGui::PopID();
                    continue;
                }
                if (row.kind == ROW_SOURCE)
                {
                    ImGui::TableSetColumnIndex(4);
                    ImGui::PushStyleColor(ImGuiCol_Text, col_source);
                    ImGui::TextUnformatted(row.text);
                    ImGui::PopStyleColor();
                    ImGui::PopID();
                    continue;
                }
                const bool dim = row.kind == ROW_DATA || !row.known;
                if (dim)
                    ImGui::PushStyleColor(ImGuiCol_Text, col_dim);
                ImGui::TableNextColumn();
                std::snprintf(text, sizeof text, "%04X", row.addr);
                if (ImGui::Selectable(text, false, ImGuiSelectableFlags_SpanAllColumns))
                    select_set(SELECT_CODE, false, row.addr, row.size);
                ImGui::TableNextColumn();
                int n = 0;
                for (int b = 0; b < row.size; b++)
                    n += std::snprintf(text + n, sizeof text - (size_t)n, b ? " %02X" : "%02X", peek((uint16_t)(row.addr + b)));
                ImGui::TextUnformatted(text);
                ImGui::TableNextColumn();
                if (row.kind == ROW_CODE && ops[peek(row.addr)].name[0])
                    ImGui::Text("%d%s", ops[peek(row.addr)].cycles, ops[peek(row.addr)].more ? "+" : "");
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row.whole ? row.text : written(row));
                if (dim)
                    ImGui::PopStyleColor();
                ImGui::PopID();
            }
        ImGui::EndTable();
    }
    ImGui::End();
}

/* ---- Execution History ---- */

/* A column of the table made as wide as `want` when that is wider than
 * `widest`, the widest it has been made. Dear ImGui takes a width between the
 * columns' set-up and the first row of a frame, from the frame after the
 * table's first layout, and fits a column to what is in it first. */
static void history_column(int column, float want, float *widest)
{
    const ImGuiTable *table = ImGui::GetCurrentTable();
    if (want <= *widest || table->MinColumnWidth <= 0.0f || table->Columns[column].AutoFitQueue)
        return;
    ImGui::TableSetColumnWidth(column, *widest = want);
}

void code_history_draw(const char *title, bool *open)
{
    if (!*open)
        return;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 34, em * 24), ImGuiCond_FirstUseEver);
    static const int job = sched_job(title, refresh);
    const bool shown = ImGui::Begin(title, open);
    if (shown)
        sched_on_screen(job);
    if (shown &&
        ImGui::BeginTable("##history", 4,
                          ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable |
                              ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Ago");
        ImGui::TableSetupColumn("Address");
        ImGui::TableSetupColumn("Cycles");
        ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_NoHide);
        /* The newest first, each with how many instructions ago it began. */
        const unsigned count = g_history_at < HISTORY ? g_history_at : HISTORY;
        const unsigned newest = g_history_at;
        static std::vector<uint64_t> ago;
        static uint64_t before, longest;
        /* Counted again after a cycle: each one is one more of the newest
         * instruction, or brings another. */
        static unsigned counted_at;
        static uint64_t counted_cycles;
        const uint64_t cycles = count ? g_history[(newest - 1) % HISTORY].cycles : 0;
        if (counted_at != newest || counted_cycles != cycles)
        {
            counted_at = newest;
            counted_cycles = cycles;
            ago.resize(count);
            before = longest = 0;
            for (unsigned i = 0; i < count; i++)
            {
                ago[i] = before;
                before += g_history[(newest - 1 - i) % HISTORY].times;
                if (g_history[(newest - 1 - i) % HISTORY].cycles > longest)
                    longest = g_history[(newest - 1 - i) % HISTORY].cycles;
            }
        }
        /* The two columns of numbers grow with them, and are the user's to
         * make narrow again. */
        char text[256];
        std::snprintf(text, sizeof text, "%llu", (unsigned long long)before);
        static float ago_w, addr_w, cycles_w;
        history_column(0, ImGui::CalcTextSize(text).x, &ago_w);
        history_column(1, ImGui::CalcTextSize("Address").x, &addr_w);
        std::snprintf(text, sizeof text, "%llu", (unsigned long long)longest);
        history_column(2, std::max(ImGui::CalcTextSize(text).x, ImGui::CalcTextSize("Cycles").x), &cycles_w);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin((int)count);
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++)
            {
                const uint16_t addr = g_history[(newest - 1 - (unsigned)i) % HISTORY].addr;
                ImGui::TableNextRow();
                ImGui::PushID(i);
                ImGui::TableNextColumn();
                std::snprintf(text, sizeof text, "%llu", (unsigned long long)ago[(size_t)i]);
                if (select_has_op(addr))
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, select_color());
                if (ImGui::Selectable(text, false, ImGuiSelectableFlags_SpanAllColumns))
                    select_set(SELECT_ANY, false, addr, 1);
                ImGui::TableNextColumn();
                ImGui::Text("%04X", addr);
                ImGui::TableNextColumn();
                ImGui::Text("%llu", (unsigned long long)g_history[(newest - 1 - (unsigned)i) % HISTORY].cycles);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(source_of(addr));
                ImGui::PopID();
            }
        ImGui::EndTable();
    }
    ImGui::End();
}

/* ---- Breakpoints ---- */

/* A place in XRAM, in words: "XRAM $C400  mote". */
static void xram_where(uint16_t addr, char *out, size_t size)
{
    program_where_t w;
    program_where_xram(addr, &w);
    const int n = std::snprintf(out, size, "XRAM $%04X", addr);
    if (w.base && n < (int)size)
        w.offset ? std::snprintf(out + n, size - (size_t)n, "  %s+%u", w.base, (unsigned)w.offset)
                 : std::snprintf(out + n, size - (size_t)n, "  %s", w.base);
}

void code_breakpoints_draw(const char *title, bool *open)
{
    if (!*open)
        return;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 54, em * 18), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title, open))
    {
        ImGui::End();
        return;
    }
    static int kind, cond;
    static char at[64], val[16], why[128];
    ImGui::SetNextItemWidth(em * 7.5f);
    ImGui::Combo("##kind", &kind, bp_kinds, IM_ARRAYSIZE(bp_kinds));
    const int is = bp_kind_is[kind];
    const bool has_addr = is != DBG_BP_IRQ && is != DBG_BP_NMI, has_val = is == DBG_BP_BYTE || is == DBG_BP_WORD;
    bool add = false;
    if (has_addr)
    {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(em * 12);
        add = ImGui::InputTextWithHint("##at", "symbol or address", at, sizeof at, ImGuiInputTextFlags_EnterReturnsTrue);
    }
    if (has_val)
    {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(em * 3.5f);
        ImGui::Combo("##cond", &cond, bp_conds, 6);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(em * 5);
        add = ImGui::InputTextWithHint("##val", "value", val, sizeof val, ImGuiInputTextFlags_EnterReturnsTrue) || add;
    }
    ImGui::SameLine();
    add = ImGui::Button("Add") || add;
    if (add)
    {
        dbg_place_t place = {};
        char *end = val;
        long v = 0;
        why[0] = 0;
        if (has_val)
        {
            v = val[0] == '$' ? std::strtol(val + 1, &end, 16) : std::strtol(val, &end, 0);
            if (!val[0] || *end)
                std::snprintf(why, sizeof why, "'%s' is no number", val);
        }
        if (!why[0] && (!has_addr || typed_address(at, &place, why, sizeof why)))
        {
            /* One that was typed as a symbol goes with the symbol when the
             * program is built again. */
            const char *from = place.size ? at : nullptr;
            const uint16_t width = (uint16_t)std::min<uint32_t>(place.size, 256);
            const bool read = kind == BP_KIND_READ;
            /* A symbol of an overlay means the code or the bytes of that one,
             * loaded or not. */
            if (!place.xram && is == DBG_BP_ACCESS)
                dbg_bp_window_access(place.addr, place.overlay, width, read, !read, from);
            else if (!place.xram)
                dbg_bp_window_add(is, place.addr, place.overlay, cond, (int)v, from);
            else if (is == DBG_BP_ACCESS)
                dbg_bp_window_access_xram(place.addr, place.overlay, width, read, !read, from);
            else if (is == DBG_BP_RUN)
                std::snprintf(why, sizeof why, "'%s' is in XRAM", at);
            else
                dbg_bp_window_add_xram(is, place.addr, place.overlay, cond, (int)v, from);
            if (!why[0])
                at[0] = val[0] = 0;
        }
    }
    if (why[0])
        ImGui::TextColored(look_vec4(LOOK_ERROR_TEXT), "%s", why);

    /* Every breakpoint there is: the table of dbg.c, and whose each is. One
     * of the editor has no switch, which the editor could not show, and goes
     * from the editor too when it is removed here. One that is in several
     * overlays has one row, for its place in what is loaded now. */
    if (ImGui::BeginTable("##breakpoints", 6,
                          ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable |
                              ImGuiTableFlags_Hideable | ImGuiTableFlags_BordersInnerV |
                              ImGuiTableFlags_SizingFixedFit))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("On", ImGuiTableColumnFlags_NoHide | ImGuiTableColumnFlags_NoResize, em * 2.0f);
        ImGui::TableSetupColumn("Kind", 0, em * 12.0f);
        ImGui::TableSetupColumn("Where", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Hits", 0, em * 3.0f);
        ImGui::TableSetupColumn("Whose", 0, em * 4.5f);
        ImGui::TableSetupColumn("##remove", ImGuiTableColumnFlags_NoResize, em * 4.5f);
        ImGui::TableHeadersRow();
        char text[256];
        int remove = 0, change = 0;
        bool change_to = false;
        for (int i = 0; i < dbg_bp_count(); i++)
        {
            const dbg_bp_t *bp = dbg_bp_at(i);
            if (bp->of && dbg_bp_find(bp->of))
                continue;
            const dbg_bp_t *now = dbg_bp_now(bp);
            bool stopped = false;
            unsigned long hits = 0;
            for (int k = 0; k < dbg_bp_count(); k++)
                if (dbg_bp_at(k) == bp || dbg_bp_at(k)->of == bp->id)
                {
                    stopped = stopped || dbg_bp_at(k)->stopped;
                    hits += dbg_bp_at(k)->hits;
                }
            const bool ours = bp->origin == DBG_BP_WINDOW;
            const bool has_addr = bp->kind != DBG_BP_IRQ && bp->kind != DBG_BP_NMI;
            const bool code = bp->kind == DBG_BP_RUN;
            ImGui::TableNextRow();
            ImGui::PushID(bp->id);
            if (stopped)
                ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, look(LOOK_STOP_ROW));
            ImGui::TableNextColumn();
            bool on = bp->enabled && bp->placed;
            ImGui::BeginDisabled(!ours);
            if (ImGui::Checkbox("##on", &on))
            {
                change = bp->id;
                change_to = on;
            }
            ImGui::EndDisabled();
            if (!ours && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("A breakpoint of the editor, which switches it");
            ImGui::TableNextColumn();
            dbg_bp_what(bp, text, sizeof text);
            ImGui::TextUnformatted(text);
            ImGui::SetItemTooltip("%s", text);
            ImGui::TableNextColumn();
            if (!bp->placed)
                ImGui::TextDisabled("%s is not in this program", bp->name ? bp->name : "it");
            else if (has_addr)
            {
                if (bp->origin == DBG_BP_FUNCTION && bp->name)
                    std::snprintf(text, sizeof text, "function %s", bp->name);
                else if (now->xram)
                    xram_where(now->addr, text, sizeof text);
                else
                    code_where(now->addr, text, sizeof text);
                if (!dbg_bp_loaded(now))
                {
                    /* What is at the address now is not what it is for. */
                    const overlays_t *ov = program_overlays();
                    const size_t n = (size_t)std::snprintf(text, sizeof text, "%s$%04X", now->xram ? "XRAM " : "", now->addr);
                    if (ov && now->overlay < ov->count)
                        std::snprintf(text + n, sizeof text - n, "  overlay '%s' is not loaded", ov->at[now->overlay].name);
                    else
                        std::snprintf(text + n, sizeof text - n, "  its overlay is not in this program");
                }
                if (!stopped && (code ? select_has_op(now->addr) : select_has(now->xram, now->addr, now->width ? now->width : 1)))
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, select_color());
                if (ImGui::Selectable(text))
                    select_set(SELECT_ANY, now->xram, now->addr, code || !now->width ? 1 : now->width);
                ImGui::SetItemTooltip("%s", text);
            }
            ImGui::TableNextColumn();
            if (hits)
                ImGui::Text("%lu", hits);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(ours ? "emulator" : "editor");
            if (ours)
            {
                if (dbg_has_editor())
                    ImGui::SetItemTooltip("The editor does not show it");
            }
            else if (dbg_bp_removable(bp))
                ImGui::SetItemTooltip("The editor shows it too, and changes it");
            else
                ImGui::SetItemTooltip("An instruction breakpoint of the editor, which removes it");
            ImGui::TableNextColumn();
            if (dbg_bp_removable(bp) && ImGui::SmallButton("Remove"))
                remove = bp->id;
            ImGui::PopID();
        }
        if (change)
            dbg_bp_window_switch(change, change_to);
        if (remove)
            dbg_bp_window_remove(remove);
        ImGui::EndTable();
    }
    ImGui::End();
}

/* ---- Source ---- */

void code_source_draw(const char *title, bool *open)
{
    if (!*open)
        return;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 46, em * 30), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title, open))
    {
        ImGui::End();
        return;
    }
    static const int job = sched_job(title, refresh);
    sched_on_screen(job);
    static std::string shown;
    static bool follow = true;
    static int scroll_to = -1;
    static int was_line;
    static std::string was_file;
    const bool running = sys_running();
    const bool stopped = running && dbg_is_stopped();
    const uint16_t pc = stopped ? dbg_stop_pc() : g_pc;
    const program_where_t at = where(pc);
    /* The file and the line of the instruction that runs come into view when
     * they change. */
    if (follow && running && at.file && (was_file != at.file || was_line != at.line))
    {
        shown = at.file;
        scroll_to = at.line;
    }
    was_file = at.file ? at.file : "";
    was_line = at.line;
    /* What was chosen in another window comes into view, and the program is no
     * longer followed away from it. */
    static unsigned chosen;
    static int drawn;
    const bool shown_before = ImGui::GetFrameCount() - drawn <= 1;
    drawn = ImGui::GetFrameCount();
    if (chosen != g_sel.serial)
    {
        chosen = g_sel.serial;
        if (g_sel.from != SELECT_SOURCE && !g_sel_file.empty() && (shown_before || !follow))
        {
            shown = g_sel_file;
            scroll_to = g_sel_line;
            follow = false;
        }
    }
    if (shown.empty() && !g_line_addr.empty())
        shown = g_line_addr.begin()->first;
    if (!shown.empty() && !g_line_addr.count(shown) && g_made_for == program_generation() && !g_rows.empty())
        shown = g_line_addr.empty() ? "" : g_line_addr.begin()->first;

    ImGui::SetNextItemWidth(em * 20);
    if (ImGui::BeginCombo("##file", shown.empty() ? "" : code_base_name(shown.c_str())))
    {
        for (const auto &file : g_line_addr)
        {
            if (ImGui::Selectable(code_base_name(file.first.c_str()), file.first == shown))
            {
                shown = file.first;
                follow = false;
            }
            ImGui::SetItemTooltip("%s", file.first.c_str());
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("Follow", &follow) && follow && at.file)
    {
        shown = at.file;
        scroll_to = at.line;
    }
    ImGui::SetItemTooltip("Show the line that runs");
    if (g_line_addr.empty())
        ImGui::TextDisabled("The source is known from the ELF file of a program, and this one has none.");
    const std::vector<std::string> empty;
    const std::vector<std::string> &lines = shown.empty() ? empty : source_lines(shown.c_str());
    if (!shown.empty() && lines.empty())
        ImGui::TextDisabled("%s is not found", shown.c_str());
    else if (!shown.empty() && source_changed(shown.c_str()))
        ImGui::TextDisabled("%s changed after the program was built", code_base_name(shown.c_str()));
    const std::map<int, std::vector<Place>> none;
    const std::map<int, std::vector<Place>> &addrs = g_line_addr.count(shown) ? g_line_addr[shown] : none;
    const ImU32 col_pc = look(LOOK_STOP_ARROW);
    /* The breakpoints on the code of each line of the file, wherever in the
     * line and in whichever overlay, loaded or not: its mark, and their ids.
     * Their lines are looked up again when one of them, the file or the names
     * are other than they were. */
    static std::map<int, int> marks;
    static std::set<std::pair<int, int>> marked;
    struct Marked
    {
        int id, overlay, mark;
        uint16_t addr;
        bool operator==(const Marked &o) const { return id == o.id && overlay == o.overlay && mark == o.mark && addr == o.addr; }
    };
    static std::vector<Marked> marked_for, now;
    static std::string marked_in;
    static unsigned marked_names;
    now.clear();
    for (int i = 0; i < dbg_bp_count(); i++)
    {
        const dbg_bp_t *bp = dbg_bp_at(i);
        if (bp->kind == DBG_BP_RUN && bp->placed)
            now.push_back({bp->id, bp->overlay, !dbg_bp_removable(bp) ? DBG_MARK_EDITOR : bp->enabled ? DBG_MARK_ON : DBG_MARK_OFF, bp->addr});
    }
    if (now != marked_for || marked_in != shown || marked_names != names_now())
    {
        marked_for = now;
        marked_in = shown;
        marked_names = names_now();
        marks.clear();
        marked.clear();
        for (const Marked &bp : now)
        {
            const char *file = nullptr;
            int line = 0;
            if (bp.overlay < 0)
            {
                const program_where_t w = where(bp.addr);
                file = w.file;
                line = w.line;
            }
            else if (!dwarf_line_src_in(program_lines(), bp.addr, bp.overlay, &file, &line))
                file = nullptr;
            if (!file || shown != file)
                continue;
            marks[line] = std::max(marks[line], bp.mark);
            marked.emplace(line, bp.id);
        }
    }
    /* The text is as wide as the longest line of the file, measured when the
     * lines or the font are other than they were, and at least as wide as
     * the window has room for. */
    static const std::string *wide_of;
    static size_t wide_count;
    static float wide_em, wide;
    if (!lines.empty() && (wide_of != lines.data() || wide_count != lines.size() || wide_em != em))
    {
        wide_of = lines.data();
        wide_count = lines.size();
        wide_em = em;
        wide = 0;
        for (const std::string &line : lines)
            wide = std::max(wide, ImGui::CalcTextSize(line.c_str(), line.c_str() + line.size()).x);
    }
    const float beside = em * 4.6f + ImGui::GetStyle().CellPadding.x * 6;
    const float inner = std::max(beside + wide, ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ScrollbarSize);
    if (!lines.empty() &&
        ImGui::BeginTable("##source", 3,
                          ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Hideable |
                              ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit,
                          ImVec2(0, 0), inner))
    {
        /* The marks and the line numbers stay when the text is moved. */
        ImGui::TableSetupScrollFreeze(2, 0);
        ImGui::TableSetupColumn("##mark", ImGuiTableColumnFlags_NoHide, em * 1.6f);
        ImGui::TableSetupColumn("##line", 0, em * 3.0f);
        ImGui::TableSetupColumn("##text", ImGuiTableColumnFlags_WidthStretch);
        const float row_h = ImGui::GetTextLineHeightWithSpacing();
        if (scroll_to > 0)
        {
            const float y = (float)(scroll_to - 1) * row_h;
            const float top = ImGui::GetScrollY(), tall = ImGui::GetWindowHeight();
            if (y < top || y > top + tall - row_h * 3)
                ImGui::SetScrollY(y - tall / 3 > 0 ? y - tall / 3 : 0);
            scroll_to = -1;
        }
        const int line_here = running && at.file && shown == at.file ? at.line : 0; /* the line that runs, when it is of this file */
        ImGuiListClipper clipper;
        clipper.Begin((int)lines.size(), row_h);
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++)
            {
                const int line = i + 1;
                const auto code = addrs.find(line);
                const bool has_code = code != addrs.end();
                const bool here = line == line_here;
                ImGui::TableNextRow(0, row_h);
                ImGui::PushID(i);
                if (here)
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, look(LOOK_STOP_ROW));
                else
                {
                    /* Looked up for each row: a click on a row above made another choice. */
                    const auto chosen_lines = g_sel_lines.find(shown);
                    if (chosen_lines != g_sel_lines.end() && chosen_lines->second.count(line))
                        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, select_color());
                }
                ImGui::TableNextColumn();
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float h = ImGui::GetTextLineHeight();
                ImDrawList *dl = ImGui::GetWindowDrawList();
                if (has_code)
                {
                    /* A click takes the breakpoints of the line away, and gives a
                     * line without one a breakpoint on its first instruction. */
                    const auto mark = marks.find(line);
                    if (ImGui::InvisibleButton("##bp", ImVec2(em * 1.6f, h)))
                    {
                        if (mark == marks.end())
                            dbg_bp_window_line(shown.c_str(), line); /* one breakpoint, where the line is in each overlay */
                        else
                            for (auto at = marked.lower_bound({line, 0}); at != marked.end() && at->first == line; at++)
                                dbg_bp_window_remove(at->second);
                    }
                    draw_mark(dl, p, h, mark == marks.end() ? DBG_MARK_NONE : mark->second);
                }
                if (here)
                    dl->AddTriangleFilled(ImVec2(p.x + h * 0.95f, p.y + h * 0.15f), ImVec2(p.x + h * 0.95f, p.y + h * 0.85f),
                                          ImVec2(p.x + h * 1.5f, p.y + h * 0.5f), col_pc);
                ImGui::TableNextColumn();
                /* A line without code is dim, and a click on one with code that
                 * is loaded shows it in the Disassembler. */
                char number[16];
                std::snprintf(number, sizeof number, "%4d", line);
                if (!has_code)
                    ImGui::TextDisabled("%s", number);
                else if (ImGui::Selectable(number, false, ImGuiSelectableFlags_SpanAllColumns) &&
                         overlays_visible(program_overlays(), code->second[0].overlay))
                {
                    /* The line's code: to where another line's begins. */
                    const uint16_t first = code->second[0].addr;
                    uint32_t end = first;
                    for (program_where_t w; end < 0x10000 && end - first < 0x400; end++)
                    {
                        program_where((uint16_t)end, &w);
                        if (!w.file || shown != w.file || w.line != line)
                            break;
                    }
                    select_set(SELECT_SOURCE, false, first, end - first);
                }
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(lines[(size_t)i].c_str());
                ImGui::PopID();
            }
        ImGui::EndTable();
    }
    ImGui::End();
}
