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

#include "host/sokol/dbg/code.h"
#include "host/sokol/dbg/ops.h"

extern "C"
{
#include "core/api/proc.h"
#include "core/dap/dbg.h"
#include "core/dap/program.h"
#include "core/sys/sys.h"
#include "core/wdc/cpu.h"
#include "core/wdc/sram.h"
#include "osal/os.h"
}

#include "chips/chips/w65c02.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

enum : uint8_t
{
    ROW_CODE,   /* an instruction */
    ROW_DATA,   /* up to eight bytes */
    ROW_SOURCE, /* a line of source above its instructions */
};

struct Row
{
    uint16_t addr;
    uint8_t size;
    uint8_t kind;
    bool known; /* an instruction that ran, or that a line of source made */
    bool whole; /* the source line is this one instruction, and is shown for it */
    const char *file;
    int line;
};

static std::vector<Row> g_rows;
static std::vector<int> g_row_of; /* by address, its row */
static uint8_t g_ran[0x2000];     /* by address, a bit for an instruction that began there */
static bool g_ran_more;           /* since the rows were made */
static uint16_t g_pc;             /* of the instruction that runs */
static unsigned g_made_for = (unsigned)-1;
static int g_wait;
static bool g_follow = true;
static int g_show = -1;     /* an address to scroll to */
static int g_cursor = -1;   /* the address of the row that was clicked */
static bool g_focused;

static bool ran(uint16_t a) { return g_ran[a >> 3] >> (a & 7) & 1; }

void code_tick(uint64_t pins)
{
    if (!(pins & W65C02_SYNC))
        return;
    g_pc = (uint16_t)(pins & 0xFFFF);
    if (!ran(g_pc))
    {
        g_ran[g_pc >> 3] |= (uint8_t)(1u << (g_pc & 7));
        g_ran_more = true;
    }
}

bool code_focused(void) { return g_focused; }

void code_show(uint16_t addr) { g_show = addr; }

/* ---- the source ---- */

static std::map<std::string, std::vector<std::string>> g_sources;

/* The lines of a source file, which is looked for as it is named, then from
 * the directory of the ELF file and those above it. Empty when it is not
 * found. */
static const std::vector<std::string> &source_lines(const char *file)
{
    auto found = g_sources.find(file);
    if (found != g_sources.end())
        return found->second;
    std::vector<std::string> &lines = g_sources[file];
    FILE *f = os_fopen(file, "rb");
    std::string dir = program_path() ? program_path() : "";
    for (int up = 0; !f && up < 6 && file[0] != '/'; up++)
    {
        size_t cut = dir.find_last_of("/\\");
        if (cut == std::string::npos)
            break;
        dir.resize(cut);
        f = os_fopen((dir + "/" + file).c_str(), "rb");
    }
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

static const char *source_line(const char *file, int line)
{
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

/* Whether the instruction leaves nothing to run after it. */
static bool ends_flow(uint8_t opcode)
{
    return opcode == 0x60 || opcode == 0x40 || opcode == 0x4C || opcode == 0x6C || opcode == 0x7C ||
           opcode == 0x80 || opcode == 0xDB;
}

static void make_rows(void)
{
    g_rows.clear();
    g_row_of.assign(0x10000, 0);
    g_sources.clear();
    static uint8_t start[0x10000]; /* 1: a line of source begins, 2: an instruction ran */
    static uint8_t label[0x10000]; /* 1: a name of data is there */
    const dwarf_line_t *lines = program_lines();
    for (uint32_t a = 0; a < 0x10000; a++)
    {
        program_where_t w;
        program_where((uint16_t)a, &w);
        start[a] = (uint8_t)((w.starts ? 1 : 0) | (ran((uint16_t)a) ? 2 : 0));
        label[a] = w.label && !w.function && !w.file;
    }
    (void)lines;
    bool code = false;
    const char *last_file = nullptr;
    int last_line = 0;
    for (uint32_t a = 0; a < 0x10000;)
    {
        if (label[a] && !start[a])
            code = false;
        if (start[a] || code)
        {
            const op_t *op = &ops[sram[a]];
            uint32_t size = op->name[0] ? op_size[op->mode] : 1;
            /* An instruction that the next known one begins inside of is not one. */
            bool fits = a + size <= 0x10000;
            for (uint32_t i = 1; fits && i < size; i++)
                fits = !start[a + i];
            if (fits && (start[a] || op->name[0]))
            {
                Row row = {(uint16_t)a, (uint8_t)size, ROW_CODE, start[a] != 0, false, nullptr, 0};
                program_where_t w;
                program_where((uint16_t)a, &w);
                if (w.file && w.starts && (w.file != last_file || w.line != last_line))
                {
                    last_file = w.file;
                    last_line = w.line;
                    /* A line of assembly is shown for its instruction when it made
                     * only that one: the next line begins right after it. */
                    program_where_t next;
                    program_where((uint16_t)(a + size), &next);
                    const bool only = a + size > 0xFFFF || !next.file || next.starts;
                    if (is_assembly(w.file) && only && source_line(w.file, w.line))
                        row.whole = true;
                    else if (source_line(w.file, w.line))
                        g_rows.push_back({(uint16_t)a, 0, ROW_SOURCE, true, false, w.file, w.line});
                    row.file = w.file;
                    row.line = w.line;
                }
                for (uint32_t i = 0; i < size; i++)
                    g_row_of[a + i] = (int)g_rows.size();
                g_rows.push_back(row);
                code = !ends_flow(sram[a]);
                a += size;
                continue;
            }
            code = false;
        }
        /* Data: to the next name, the next instruction or the eighth byte. */
        uint32_t size = 1;
        while (size < 8 && a + size < 0x10000 && !start[a + size] && !label[a + size])
            size++;
        for (uint32_t i = 0; i < size; i++)
            g_row_of[a + i] = (int)g_rows.size();
        g_rows.push_back({(uint16_t)a, (uint8_t)size, ROW_DATA, false, false, nullptr, 0});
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
    program_where_t w;
    program_where(addr, &w);
    if (w.label)
        return std::snprintf(out, size, "%s", w.label);
    if (w.base && !w.function)
        return std::snprintf(out, size, "%s+%u", w.base, (unsigned)w.offset);
    return std::snprintf(out, size, zp ? "$%02X" : "$%04X", addr);
}

/* The instruction at addr, as the assembler reads it. */
static void instruction(uint16_t addr, char *out, size_t size)
{
    const uint8_t opcode = sram[addr];
    const op_t *op = &ops[opcode];
    const uint8_t b1 = sram[(uint16_t)(addr + 1)], b2 = sram[(uint16_t)(addr + 2)];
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
 * the address, as a label, and the instruction or the bytes. */
static void written(const Row &row, char *out, size_t size)
{
    program_where_t w;
    program_where(row.addr, &w);
    char text[128];
    if (row.kind == ROW_CODE)
        instruction(row.addr, text, sizeof text);
    else
    {
        /* Data, as the characters it may be. */
        int n = 0;
        text[n++] = '|';
        for (int i = 0; i < row.size; i++)
        {
            const uint8_t c = sram[(uint16_t)(row.addr + i)];
            text[n++] = c >= 32 && c < 127 ? (char)c : '.';
        }
        text[n++] = '|';
        text[n] = 0;
    }
    if (w.label)
    {
        char name[80];
        std::snprintf(name, sizeof name, "%s:", w.label);
        std::snprintf(out, size, "%-7s %s", name, text);
    }
    else
        std::snprintf(out, size, "        %s", text);
}

/* Where the program is, in words: "$0205 main  src/main.c:12". */
void code_where(uint16_t addr, char *out, size_t size)
{
    program_where_t w;
    program_where(addr, &w);
    int n = std::snprintf(out, size, "$%04X", addr);
    if (w.base && n < (int)size)
        n += w.offset ? std::snprintf(out + n, size - (size_t)n, " %s+%u", w.base, (unsigned)w.offset)
                      : std::snprintf(out + n, size - (size_t)n, " %s", w.base);
    if (w.file && n < (int)size)
        std::snprintf(out + n, size - (size_t)n, "  %s:%d", w.file, w.line);
}

/* ---- the window ---- */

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

    /* The rows follow the program: another one, another overlay, or an
     * instruction that ran where none was known. */
    if (g_wait-- <= 0)
    {
        g_wait = 20;
        if (program_overlays()->count)
            program_look();
        program_where_t probe;
        static uint32_t overlays_were;
        uint32_t overlays_are = 0;
        for (int i = 0; i < program_overlays()->count; i++)
            overlays_are = overlays_are * 2 + program_overlays()->at[i].loaded;
        program_where(0, &probe);
        if (g_rows.empty() || g_made_for != program_generation() || g_ran_more || overlays_are != overlays_were)
            make_rows();
        overlays_were = overlays_are;
    }

    const bool running = sys_running();
    const bool stopped = running && dbg_is_stopped();
    const uint16_t pc = stopped ? dbg_stop_pc() : g_pc;
    char text[256];
    if (!running)
        ImGui::Text("Exited with code %d", proc_get_exit_code());
    else
    {
        code_where(pc, text, sizeof text);
        ImGui::Text("%s %s", stopped ? "Paused at" : "Running at", text);
    }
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
        dbg_step_out(w65c02_s((w65c02_t *)cpu_chip()));
    ImGui::SameLine();
    ImGui::Checkbox("Follow", &g_follow);
    ImGui::SetItemTooltip("Keep the instruction that runs in view");
    ImGui::SameLine();
    static char go[64];
    static char why[128];
    ImGui::SetNextItemWidth(em * 12);
    if (ImGui::InputTextWithHint("##go", "go to symbol or address", go, sizeof go, ImGuiInputTextFlags_EnterReturnsTrue) && go[0])
    {
        program_value_t value;
        char *end;
        unsigned long hex = std::strtoul(go[0] == '$' ? go + 1 : go, &end, 16);
        why[0] = 0;
        if (program_look_up(PROGRAM_ADDRESS, go, std::strlen(go), &value, why, sizeof why) && value.address && !value.xram)
            g_show = g_cursor = (int)(value.value & 0xFFFF), why[0] = go[0] = 0;
        else if (!*end && hex <= 0xFFFF)
            g_show = g_cursor = (int)hex, why[0] = go[0] = 0;
        else if (!why[0])
            std::snprintf(why, sizeof why, "'%s' is no address", go);
        if (!why[0])
            g_follow = false;
    }
    if (why[0])
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", why);

    /* Stopping anew brings the place into view. */
    static bool was_stopped;
    static uint16_t was_pc;
    if (stopped && (!was_stopped || pc != was_pc))
        g_show = pc;
    else if (g_follow && running && !stopped && g_row_of[pc] != g_row_of[was_pc])
        g_show = pc;
    was_stopped = stopped;
    was_pc = pc;

    if (g_focused && g_cursor >= 0 && ImGui::IsKeyPressed(ImGuiKey_F9, false))
    {
        if (dbg_has_breakpoint((uint16_t)g_cursor))
            dbg_remove_breakpoint((uint16_t)g_cursor);
        else
            dbg_add_breakpoint((uint16_t)g_cursor);
    }

    const ImU32 col_dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 col_source = ImGui::GetColorU32(ImVec4(0.45f, 0.75f, 0.45f, 1.0f));
    const ImU32 col_pc = ImGui::GetColorU32(ImVec4(1.0f, 0.85f, 0.2f, 1.0f));
    const ImU32 col_bp = ImGui::GetColorU32(ImVec4(0.9f, 0.2f, 0.2f, 1.0f));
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
                const bool has_bp = row.kind == ROW_CODE && dbg_has_breakpoint(row.addr);
                if (at_pc)
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ImGui::GetColorU32(ImVec4(1.0f, 0.85f, 0.2f, 0.18f)));
                else if (row.kind != ROW_SOURCE && (int)row.addr == g_cursor)
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ImGui::GetColorU32(ImGuiCol_Header, 0.5f));

                /* The mark: a breakpoint's dot and the arrow of the instruction
                 * that runs. A click sets and clears the breakpoint. */
                ImGui::TableNextColumn();
                if (row.kind == ROW_CODE)
                {
                    const ImVec2 p = ImGui::GetCursorScreenPos();
                    const float h = ImGui::GetTextLineHeight();
                    if (ImGui::InvisibleButton("##bp", ImVec2(em * 1.6f, h)))
                    {
                        if (has_bp)
                            dbg_remove_breakpoint(row.addr);
                        else
                            dbg_add_breakpoint(row.addr);
                    }
                    ImDrawList *dl = ImGui::GetWindowDrawList();
                    if (has_bp)
                        dl->AddCircleFilled(ImVec2(p.x + h * 0.45f, p.y + h * 0.5f), h * 0.36f, col_bp);
                    else if (ImGui::IsItemHovered())
                        dl->AddCircle(ImVec2(p.x + h * 0.45f, p.y + h * 0.5f), h * 0.36f, col_bp);
                    if (at_pc)
                        dl->AddTriangleFilled(ImVec2(p.x + h * 0.95f, p.y + h * 0.15f), ImVec2(p.x + h * 0.95f, p.y + h * 0.85f),
                                              ImVec2(p.x + h * 1.5f, p.y + h * 0.5f), col_pc);
                }

                if (row.kind == ROW_SOURCE)
                {
                    ImGui::TableSetColumnIndex(4);
                    ImGui::PushStyleColor(ImGuiCol_Text, col_source);
                    const char *line = source_line(row.file, row.line);
                    ImGui::TextUnformatted(line ? line : "");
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
                    g_cursor = row.addr;
                ImGui::TableNextColumn();
                int n = 0;
                for (int b = 0; b < row.size; b++)
                    n += std::snprintf(text + n, sizeof text - (size_t)n, b ? " %02X" : "%02X", sram[(uint16_t)(row.addr + b)]);
                ImGui::TextUnformatted(text);
                ImGui::TableNextColumn();
                if (row.kind == ROW_CODE && ops[sram[row.addr]].name[0])
                    ImGui::Text("%d%s", ops[sram[row.addr]].cycles, ops[sram[row.addr]].more ? "+" : "");
                ImGui::TableNextColumn();
                const char *line = row.whole ? source_line(row.file, row.line) : nullptr;
                if (!line)
                {
                    written(row, text, sizeof text);
                    line = text;
                }
                ImGui::TextUnformatted(line);
                if (dim)
                    ImGui::PopStyleColor();
                ImGui::PopID();
            }
        ImGui::EndTable();
    }
    ImGui::End();
}
