/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The Memory and Memory Segments windows of the debug overlay. Memory is a hex
 * editor that knows the program: each byte has the color of its segment, a
 * name where one begins, and a tooltip of what the ELF file says about it.
 * Memory Segments draws where the segments are and lists them.
 */

#include "imgui.h"

#include "host/sokol/dbg/code.h"
#include "host/sokol/dbg/ops.h"

extern "C"
{
#include "core/dap/program.h"
#include "core/ria/regs.h"
#include "core/sys/xram.h"
#include "core/wdc/sram.h"
}

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

enum { MEM_RAM, MEM_XRAM, MEM_XSTACK, MEM_COUNT };
static const char *const mem_names[] = {"RAM", "XRAM", "XSTACK"};
static int g_mem;        /* which memory shows */
static int g_at = -1;    /* the byte that is chosen */
static int g_show = -1;  /* an address to scroll to */
static int g_show_end;   /* and the last byte that should be in view with it */
static bool g_high;      /* the next digit typed is the low one */

static uint32_t mem_size(int mem) { return mem == MEM_XSTACK ? XSTACK_SIZE : 0x10000; }

static uint8_t mem_get(int mem, uint32_t a)
{
    /* The RIA's registers are its own, at the end of the 6502's memory. */
    if (mem == MEM_RAM)
        return a >= 0xFFE0 ? regs[a & 0x1F] : sram[a];
    return mem == MEM_XRAM ? xram[a] : xstack[a];
}

static void mem_set(int mem, uint32_t a, uint8_t v)
{
    if (mem == MEM_RAM && a >= 0xFFE0)
        regs[a & 0x1F] = v;
    else if (mem == MEM_RAM)
        sram[a] = v;
    else if (mem == MEM_XRAM)
        xram[a] = v;
    else
        xstack[a] = v;
}

static void mem_where(int mem, uint32_t a, program_where_t *w)
{
    if (mem == MEM_RAM)
        program_where((uint16_t)a, w);
    else if (mem == MEM_XRAM)
        program_where_xram((uint16_t)a, w);
    else
    {
        std::memset(w, 0, sizeof *w);
        w->overlay = OVERLAY_NONE;
    }
}

/* A color for a segment, the same each time, from its name. */
static ImU32 segment_color(const char *name, float alpha)
{
    uint32_t h = 2166136261u;
    for (const char *p = name; *p; p++)
        h = (h ^ (uint8_t)*p) * 16777619u;
    float r, g, b;
    ImGui::ColorConvertHSVtoRGB((float)(h % 360) / 360.0f, 0.45f, 0.80f, r, g, b);
    return ImGui::GetColorU32(ImVec4(r, g, b, alpha));
}

/* What a byte of an instruction is to it, by the opcode and how far in it is. */
static const char *op_role(uint8_t opcode, uint32_t at)
{
    const op_t *op = &ops[opcode];
    if (!op->name[0])
        return "";
    if (!at)
        return "opcode of ";
    switch (op->mode)
    {
    case OP_IMM: return "value of ";
    case OP_REL: return "branch offset of ";
    case OP_ZPREL: return at == 1 ? "ZP address of " : "branch offset of ";
    case OP_ABS: case OP_ABSX: case OP_ABSY: case OP_JIND: case OP_JINDX:
        return at == 1 ? "low byte of " : "high byte of ";
    default: return "ZP address of ";
    }
}

/* A byte of this window was clicked or moved to: it is chosen, with the rest
 * of its instruction when it is part of one. */
static void mem_choose(uint32_t a)
{
    uint16_t start = (uint16_t)a;
    uint32_t bytes = 1;
    if (g_mem == MEM_XSTACK)
        return;
    if (g_mem == MEM_RAM)
        code_op_at((uint16_t)a, &start, &bytes);
    select_set(SELECT_MEMORY, g_mem == MEM_XRAM, start, bytes);
}

void mem_show(bool xram_, uint16_t addr)
{
    g_mem = xram_ ? MEM_XRAM : MEM_RAM;
    g_at = g_show = g_show_end = addr;
    g_high = false;
}

void mem_draw(const char *title, bool *open)
{
    if (!*open)
        return;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 50, em * 26), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title, open))
    {
        ImGui::End();
        return;
    }
    ImGui::SetNextItemWidth(em * 6);
    if (ImGui::Combo("##memory", &g_mem, mem_names, MEM_COUNT))
        g_at = -1;
    ImGui::SameLine();
    static char go[64], why[128];
    ImGui::SetNextItemWidth(em * 13);
    if (ImGui::InputTextWithHint("##go", "go to symbol or address", go, sizeof go, ImGuiInputTextFlags_EnterReturnsTrue) && go[0])
    {
        program_value_t value;
        char *end;
        unsigned long hex = std::strtoul(go[0] == '$' ? go + 1 : go, &end, 16);
        why[0] = 0;
        if (program_look_up(PROGRAM_ADDRESS, go, std::strlen(go), &value, why, sizeof why) && value.address)
        {
            select_set(SELECT_ANY, value.xram, (uint16_t)value.value, value.size);
            go[0] = why[0] = 0;
        }
        else if (!*end && hex < mem_size(g_mem))
        {
            g_at = g_show = g_show_end = (int)hex;
            mem_choose((uint32_t)hex);
            go[0] = why[0] = 0;
        }
        else if (!why[0])
            std::snprintf(why, sizeof why, "'%s' is no address", go);
    }
    /* What was chosen in another window comes into view, in its memory. */
    static unsigned chosen;
    if (chosen != select_serial())
    {
        bool in_xram;
        uint16_t addr;
        uint32_t bytes;
        chosen = select_serial();
        if (select_get(&in_xram, &addr, &bytes) && select_from() != SELECT_MEMORY)
        {
            mem_show(in_xram, addr);
            g_show_end = (int)(addr + bytes - 1);
        }
    }
    const uint32_t size = mem_size(g_mem);
    if (g_at >= (int)size)
        g_at = -1;
    /* What is known about the byte that is chosen. */
    if (g_at >= 0)
    {
        program_where_t w;
        mem_where(g_mem, (uint32_t)g_at, &w);
        const uint8_t v = mem_get(g_mem, (uint32_t)g_at);
        ImGui::SameLine();
        uint16_t op;
        uint32_t op_size;
        if (g_mem == MEM_RAM && code_op_at((uint16_t)g_at, &op, &op_size))
        {
            /* A byte of an instruction: what it is to it, the instruction and
             * its line. */
            char line[200], text[200];
            code_source_text(op, line, sizeof line);
            /* The instruction alone: without a label before it or a comment
             * after it, and with one space where the source has several. */
            const char *from = line;
            for (const char *p = line; *p && *p != ';' && *p != '"' && *p != '\''; p++)
                if (*p == ':' && (p[1] == ' ' || !p[1]))
                    from = p + 1;
            size_t n = 0;
            for (bool quoted = false; *from && (quoted || *from != ';') && n < sizeof text - 1; from++)
            {
                if (*from == '"')
                    quoted = !quoted;
                if (*from == ' ' && !quoted && (!n || text[n - 1] == ' '))
                    continue;
                text[n++] = *from;
            }
            while (n && text[n - 1] == ' ')
                n--;
            text[n] = 0;
            const char *role = op_role(mem_get(MEM_RAM, op), (uint32_t)g_at - op);
            if (w.file)
                ImGui::Text("$%04X = $%02X %u   %s%s   %s:%d", g_at, v, v, role, text, code_base_name(w.file), w.line);
            else
                ImGui::Text("$%04X = $%02X %u   %s%s", g_at, v, v, role, text);
        }
        else if (w.base && w.offset)
            ImGui::Text("$%04X %s+%u  = $%02X %u", g_at, w.base, (unsigned)w.offset, v, v);
        else if (w.base)
            ImGui::Text("$%04X %s  = $%02X %u", g_at, w.base, v, v);
        else
            ImGui::Text("$%04X  = $%02X %u", g_at, v, v);
    }
    if (why[0])
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", why);

    /* A hex digit that is typed goes into the byte that is chosen. */
    const bool focus = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput;
    if (focus && g_at >= 0)
    {
        for (int d = 0; d < 16; d++)
        {
            const ImGuiKey key = d < 10 ? (ImGuiKey)(ImGuiKey_0 + d) : (ImGuiKey)(ImGuiKey_A + d - 10);
            const ImGuiKey pad = d < 10 ? (ImGuiKey)(ImGuiKey_Keypad0 + d) : ImGuiKey_None;
            if (ImGui::IsKeyPressed(key) || (pad != ImGuiKey_None && ImGui::IsKeyPressed(pad)))
            {
                const uint8_t v = mem_get(g_mem, (uint32_t)g_at);
                mem_set(g_mem, (uint32_t)g_at, g_high ? (uint8_t)((v & 0xF0) | d) : (uint8_t)((v & 0x0F) | d << 4));
                if (g_high && g_at + 1 < (int)size)
                    g_at++;
                g_high = !g_high;
            }
        }
        int move = 0;
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) move = -1;
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) move = 1;
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) move = -16;
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) move = 16;
        if (move && g_at + move >= 0 && g_at + move < (int)size)
        {
            g_at += move;
            g_show = g_show_end = g_at;
            g_high = false;
            mem_choose((uint32_t)g_at);
        }
    }

    /* What each byte was a frame ago, to light the ones that change. */
    static std::vector<uint8_t> was[MEM_COUNT];
    static std::vector<float> lit[MEM_COUNT];
    if (was[g_mem].size() != size)
    {
        was[g_mem].assign(size, 0);
        lit[g_mem].assign(size, 0.0f);
        for (uint32_t a = 0; a < size; a++)
            was[g_mem][a] = mem_get(g_mem, a);
    }
    const float now = (float)ImGui::GetTime();
    const ImU32 col_changed = ImGui::GetColorU32(ImVec4(1.0f, 0.85f, 0.2f, 1.0f));
    const ImU32 col_dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 col_text = ImGui::GetColorU32(ImGuiCol_Text);
    if (ImGui::BeginTable("##memory", 4, ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit |
                                             ImGuiTableFlags_Hideable | ImGuiTableFlags_Resizable))
    {
        const float cw = ImGui::CalcTextSize("0").x;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Address", ImGuiTableColumnFlags_NoHide, cw * 8);
        ImGui::TableSetupColumn("Bytes", ImGuiTableColumnFlags_NoHide | ImGuiTableColumnFlags_NoResize, cw * (16 * 3 + 1));
        ImGui::TableSetupColumn("Text", ImGuiTableColumnFlags_NoResize, cw * 17);
        ImGui::TableSetupColumn("Symbols", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        const float row_h = ImGui::GetTextLineHeightWithSpacing();
        if (g_show >= 0)
        {
            /* The whole range, or as much of it as the window holds. */
            const float y = (float)(g_show / 16) * row_h;
            const float top = ImGui::GetScrollY(), tall = ImGui::GetWindowHeight();
            float y_end = (float)(g_show_end / 16) * row_h;
            if (y_end > y + tall * 0.6f)
                y_end = y + tall * 0.6f;
            if (y < top || y_end > top + tall - row_h * 3)
                ImGui::SetScrollY(y - tall / 3 > 0 ? y - tall / 3 : 0);
            g_show = -1;
        }
        ImGuiListClipper clipper;
        clipper.Begin((int)(size / 16), row_h);
        while (clipper.Step())
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
            {
                const uint32_t base = (uint32_t)row * 16;
                ImGui::TableNextRow(0, row_h);
                ImGui::TableNextColumn();
                ImGui::Text("%04X", base);
                ImGui::TableNextColumn();
                const ImVec2 p = ImGui::GetCursorScreenPos();
                ImDrawList *dl = ImGui::GetWindowDrawList();
                char names[256];
                int names_n = 0;
                names[0] = 0;
                char text[17];
                for (uint32_t i = 0; i < 16; i++)
                {
                    const uint32_t a = base + i;
                    const uint8_t v = mem_get(g_mem, a);
                    program_where_t w;
                    mem_where(g_mem, a, &w);
                    if (v != was[g_mem][a])
                    {
                        was[g_mem][a] = v;
                        lit[g_mem][a] = now;
                    }
                    const float x = p.x + cw * (float)(i * 3 + (i >= 8));
                    const ImVec2 lo(x - cw * 0.25f, p.y), hi(x + cw * 2.25f, p.y + ImGui::GetTextLineHeight());
                    /* The segment's color behind the byte, and a frame around the
                     * one that is chosen. */
                    /* A segment's color is dim, and bright where it is chosen. What
                     * is chosen in no segment has the color of a chosen row. */
                    const bool chosen = g_mem != MEM_XSTACK && select_has(g_mem == MEM_XRAM, a, 1);
                    if (w.section)
                        dl->AddRectFilled(lo, hi, segment_color(w.section, chosen ? 0.65f : 0.11f));
                    else if (chosen)
                        dl->AddRectFilled(lo, hi, ImGui::GetColorU32(ImGuiCol_HeaderActive));
                    if ((int)a == g_at)
                        dl->AddRect(lo, hi, col_text);
                    char hex[4];
                    std::snprintf(hex, sizeof hex, "%02X", v);
                    const bool changed = lit[g_mem][a] && now - lit[g_mem][a] < 1.0f;
                    dl->AddText(ImVec2(x, p.y), changed ? col_changed : (w.section || w.base || g_mem != MEM_RAM) ? col_text : col_dim, hex);
                    if (ImGui::IsMouseHoveringRect(lo, hi) && ImGui::IsWindowHovered())
                    {
                        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                        {
                            g_at = (int)a;
                            g_high = false;
                            mem_choose(a);
                        }
                        if (ImGui::BeginTooltip())
                        {
                            ImGui::Text("$%04X = $%02X  %u  %%%d%d%d%d%d%d%d%d", a, v, v, v >> 7 & 1, v >> 6 & 1, v >> 5 & 1,
                                        v >> 4 & 1, v >> 3 & 1, v >> 2 & 1, v >> 1 & 1, v & 1);
                            if (w.base && w.offset)
                                ImGui::Text("%s+%u", w.base, (unsigned)w.offset);
                            else if (w.base)
                                ImGui::Text("%s", w.base);
                            if (w.section)
                                ImGui::Text("segment %s", w.section);
                            if (w.overlay != OVERLAY_NONE)
                                ImGui::Text("overlay %s", program_overlays()->at[w.overlay].name);
                            if (w.file)
                                ImGui::Text("%s:%d", code_base_name(w.file), w.line);
                            ImGui::EndTooltip();
                        }
                    }
                    text[i] = v >= 32 && v < 127 ? (char)v : '.';
                    if (w.label && names_n < (int)sizeof names - 1)
                        names_n += std::snprintf(names + names_n, sizeof names - (size_t)names_n, names_n ? "  %s" : "%s", w.label);
                }
                text[16] = 0;
                ImGui::Dummy(ImVec2(cw * 49, ImGui::GetTextLineHeight()));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(text);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(names);
            }
        ImGui::EndTable();
    }
    ImGui::End();
}

/* ---- Memory Segments ---- */

void mem_segments_draw(const char *title, bool *open)
{
    if (!*open)
        return;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 44, em * 24), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title, open))
    {
        ImGui::End();
        return;
    }
    static std::vector<dwarf_section_t> sections;
    static int wait;
    if (wait-- <= 0)
    {
        /* What is loaded changes while the program runs. A look compares every
         * overlay with memory, so it is a few times a second. */
        wait = 15;
        if (program_overlays()->count)
            program_look();
        sections.resize(256);
        sections.resize((size_t)dwarf_line_sections(program_lines(), sections.data(), (int)sections.size()));
        std::stable_sort(sections.begin(), sections.end(), [](const dwarf_section_t &a, const dwarf_section_t &b) {
            const char *ra = a.region ? a.region : "", *rb = b.region ? b.region : "";
            const int c = std::strcmp(ra, rb);
            return c ? c < 0 : a.addr < b.addr;
        });
    }
    const overlays_t *ov = program_overlays();
    if (sections.empty())
        ImGui::TextDisabled("The segments are known from the ELF file of a program, and this one has none.");

    /* A bar for each region, from $0000 to $FFFF, with its segments. One that
     * is in an overlay that is not loaded is only an outline. */
    std::vector<const char *> regions;
    for (const dwarf_section_t &s : sections)
    {
        const char *r = s.region ? s.region : "";
        if (std::none_of(regions.begin(), regions.end(), [&](const char *have) { return !std::strcmp(have, r); }))
            regions.push_back(r);
    }
    const float label_w = em * 8, bar_h = ImGui::GetTextLineHeight();
    const float bar_w = ImGui::GetContentRegionAvail().x - label_w;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    for (const char *region : regions)
    {
        ImGui::TextUnformatted(region[0] ? region : "(anonymous)");
        ImGui::SameLine(label_w);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        dl->AddRectFilled(p, ImVec2(p.x + bar_w, p.y + bar_h), ImGui::GetColorU32(ImGuiCol_FrameBg));
        for (const dwarf_section_t &s : sections)
        {
            if (std::strcmp(s.region ? s.region : "", region) || !s.size)
                continue;
            const bool loaded = overlays_visible(ov, s.overlay);
            const float x0 = p.x + bar_w * (float)s.addr / 65536.0f;
            const float x1 = std::max(x0 + 2.0f, p.x + bar_w * (float)(s.addr + s.size) / 65536.0f);
            const ImVec2 lo(x0, p.y + (loaded ? 0 : 2)), hi(x1, p.y + bar_h - (loaded ? 0 : 2));
            /* Dim, and bright when what is chosen is in it. */
            const float strength = loaded && select_has(false, s.addr, s.size) ? 1.0f : 0.4f;
            if (loaded)
                dl->AddRectFilled(lo, hi, segment_color(s.name, strength));
            else
                dl->AddRect(lo, hi, segment_color(s.name, strength));
            if (ImGui::IsMouseHoveringRect(lo, hi) && ImGui::IsWindowHovered())
                ImGui::SetTooltip("%s  $%04X-$%04X  %u bytes%s", s.name, s.addr, (unsigned)(s.addr + s.size - 1), (unsigned)s.size,
                                  loaded ? "" : "  (not loaded)");
        }
        ImGui::Dummy(ImVec2(bar_w, bar_h));
    }

    if (!sections.empty() &&
        ImGui::BeginTable("##segments", 6, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable |
                                               ImGuiTableFlags_Hideable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Segment", ImGuiTableColumnFlags_NoHide, em * 9);
        ImGui::TableSetupColumn("Region", 0, em * 7);
        ImGui::TableSetupColumn("Start", 0, em * 3.5f);
        ImGui::TableSetupColumn("End", 0, em * 3.5f);
        ImGui::TableSetupColumn("Bytes", 0, em * 4);
        ImGui::TableSetupColumn("Overlay", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < sections.size(); i++)
        {
            const dwarf_section_t &s = sections[i];
            const bool loaded = overlays_visible(ov, s.overlay);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float h = ImGui::GetTextLineHeight();
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(p.x, p.y + h * 0.15f), ImVec2(p.x + h * 0.7f, p.y + h * 0.85f),
                                                      segment_color(s.name, loaded && s.size && select_has(false, s.addr, s.size) ? 1.0f : 0.4f));
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + h);
            char name[160];
            std::snprintf(name, sizeof name, "%s##%zu", s.name, i);
            /* A click shows the segment's memory. */
            if (ImGui::Selectable(name, false, ImGuiSelectableFlags_SpanAllColumns) && loaded)
                select_set(SELECT_ANY, false, s.addr, s.size);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(s.region ? s.region : "");
            ImGui::TableNextColumn();
            ImGui::Text("$%04X", s.addr);
            ImGui::TableNextColumn();
            if (s.size)
                ImGui::Text("$%04X", (unsigned)(s.addr + s.size - 1));
            ImGui::TableNextColumn();
            ImGui::Text("%u", (unsigned)s.size);
            ImGui::TableNextColumn();
            if (s.overlay != OVERLAY_NONE)
                ImGui::Text("%s%s", ov->at[s.overlay].name, loaded ? ", loaded" : "");
        }
        ImGui::EndTable();
    }
    ImGui::End();
}
