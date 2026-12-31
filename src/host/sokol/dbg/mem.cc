/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The Memory and Memory Segments windows of the debug overlay. Memory is a hex
 * editor that knows the program: each byte has the color of its segment, a
 * name where one begins, and a tooltip of what the ELF file says about it.
 * Memory Segments draws where the segments are and lists them as a tree: what
 * is in an overlay or a region is under it.
 */

#include "imgui.h"

#include "host/sokol/dbg/code.h"
#include "host/sokol/dbg/look.h"
#include "host/sokol/dbg/ops.h"
#include "host/sokol/dbg/sched.h"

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
#include <string>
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
    {
        overlays_wrote(program_overlays(), (uint16_t)a, v);
        sram[a] = v;
    }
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
static ImVec4 segment_tint(const char *name)
{
    uint32_t h = 2166136261u;
    for (const char *p = name; *p; p++)
        h = (h ^ (uint8_t)*p) * 16777619u;
    ImVec4 tint(0, 0, 0, 1);
    ImGui::ColorConvertHSVtoRGB((float)(h % 360) / 360.0f, 0.45f, 0.80f, tint.x, tint.y, tint.z);
    return tint;
}

static ImU32 tint_color(ImVec4 tint, float alpha)
{
    tint.w = alpha;
    return ImGui::GetColorU32(tint);
}

/* Another number when the program or the overlays that are loaded are not
 * what they were at the last call. What program_where says of an address is
 * the same until then. */
static unsigned where_serial(void)
{
    static std::vector<bool> loaded;
    static unsigned of = ~0u, serial;
    const overlays_t *ov = program_overlays();
    bool same = of == program_generation() && loaded.size() == (size_t)ov->count;
    for (int i = 0; same && i < ov->count; i++)
        same = loaded[(size_t)i] == ov->at[i].loaded;
    if (!same)
    {
        of = program_generation();
        loaded.resize((size_t)ov->count);
        for (int i = 0; i < ov->count; i++)
            loaded[(size_t)i] = ov->at[i].loaded;
        serial++;
    }
    return serial;
}

/* What program_where says of a row of 16 bytes, as much as the row shows:
 * which bytes are in a segment and its tint, which are in a segment or of a
 * symbol, and the names that begin in the row. A row is asked about when it
 * comes into view and kept at its number modulo 256, so the rows in view are
 * all here. */
struct mem_row
{
    int key = -1;               /* the memory and the row; -1 for none */
    uint16_t in_segment, known; /* a bit for each byte */
    ImVec4 tint[16];
    char names[256];
};
static mem_row g_rows[256];
static unsigned g_rows_of; /* the where_serial that they are of */

static const mem_row &mem_row_of(int mem, int row)
{
    mem_row &r = g_rows[row & 255];
    const int key = mem << 16 | row;
    if (r.key == key)
        return r;
    r.key = key;
    r.in_segment = r.known = 0;
    r.names[0] = 0;
    int names_n = 0;
    for (uint32_t i = 0; i < 16; i++)
    {
        program_where_t w;
        mem_where(mem, (uint32_t)row * 16 + i, &w);
        if (w.section)
        {
            r.in_segment |= (uint16_t)(1u << i);
            r.tint[i] = segment_tint(w.section);
        }
        if (w.section || w.base)
            r.known |= (uint16_t)(1u << i);
        if (w.label && names_n < (int)sizeof r.names - 1)
            names_n += std::snprintf(r.names + names_n, sizeof r.names - (size_t)names_n, names_n ? "  %s" : "%s", w.label);
    }
    return r;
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

/* The job of Memory: what was asked about the rows is forgotten when the
 * program or its loaded overlays are others. */
static void mem_work(void)
{
    const unsigned serial = where_serial();
    if (g_rows_of == serial)
        return;
    g_rows_of = serial;
    for (mem_row &r : g_rows)
        r.key = -1;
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
    static const int job = sched_job(title, mem_work);
    sched_on_screen(job);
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
    const unsigned serial = g_rows_of;
    /* What is known about the byte that is chosen. */
    if (g_at >= 0)
    {
        static program_where_t w;
        static int w_of = -1;
        static unsigned w_serial;
        if (w_of != (g_mem << 16 | g_at) || w_serial != serial)
        {
            w_of = g_mem << 16 | g_at;
            w_serial = serial;
            mem_where(g_mem, (uint32_t)g_at, &w);
        }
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
        ImGui::TextColored(look_vec4(LOOK_ERROR_TEXT), "%s", why);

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
    const ImU32 col_changed = look(LOOK_CHANGED);
    const ImU32 col_dim = look(LOOK_DIM_TEXT);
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
        const float row_h = ImGui::GetTextLineHeightWithSpacing(), line_h = ImGui::GetTextLineHeight();
        static const char digits[] = "0123456789ABCDEF";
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
                const mem_row &r = mem_row_of(g_mem, row);
                /* The pointer is over a byte only when it is over the row of them. */
                const bool over = ImGui::IsMouseHoveringRect(ImVec2(p.x - cw * 0.25f, p.y), ImVec2(p.x + cw * 46.0f + cw * 2.25f, p.y + line_h)) &&
                                  ImGui::IsWindowHovered();
                char text[17];
                for (uint32_t i = 0; i < 16; i++)
                {
                    const uint32_t a = base + i;
                    const uint8_t v = mem_get(g_mem, a);
                    if (v != was[g_mem][a])
                    {
                        was[g_mem][a] = v;
                        lit[g_mem][a] = now;
                    }
                    const float x = p.x + cw * (float)(i * 3 + (i >= 8));
                    const ImVec2 lo(x - cw * 0.25f, p.y), hi(x + cw * 2.25f, p.y + line_h);
                    /* A segment's color is behind its bytes, dim, and bright where
                     * it is chosen. What is chosen in no segment has the color of
                     * a chosen row. A frame is around the byte that is typed into. */
                    const bool in_segment = r.in_segment >> i & 1;
                    const bool chosen = g_mem != MEM_XSTACK && select_has(g_mem == MEM_XRAM, a, 1);
                    if (in_segment)
                        dl->AddRectFilled(lo, hi, tint_color(r.tint[i], look_strength(chosen ? LOOK_TINT_CHOSEN : LOOK_TINT)));
                    else if (chosen)
                        dl->AddRectFilled(lo, hi, look(LOOK_SELECTED_BYTE));
                    if ((int)a == g_at)
                        dl->AddRect(lo, hi, col_text);
                    const char hex[3] = {digits[v >> 4], digits[v & 15], 0};
                    const bool changed = lit[g_mem][a] && now - lit[g_mem][a] < 1.0f;
                    dl->AddText(ImVec2(x, p.y), changed ? col_changed : ((r.known >> i & 1) || g_mem != MEM_RAM) ? col_text : col_dim, hex, hex + 2);
                    if (over && ImGui::IsMouseHoveringRect(lo, hi))
                    {
                        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                        {
                            g_at = (int)a;
                            g_high = false;
                            mem_choose(a);
                        }
                        if (ImGui::BeginTooltip())
                        {
                            program_where_t w;
                            mem_where(g_mem, a, &w);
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
                }
                text[16] = 0;
                ImGui::Dummy(ImVec2(cw * 49, line_h));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(text);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(r.names);
            }
        ImGui::EndTable();
    }
    ImGui::End();
}

/* ---- Memory Segments ---- */

/* A row of the tree: a segment, a region or an overlay, and what is in it. */
enum { SEG_SEGMENT, SEG_REGION, SEG_OVERLAY };
struct seg_node
{
    int kind;
    int index; /* in the sections, the regions or the overlays */
    bool xram;
    uint32_t start, end;
    std::string name;  /* as what it is in has it */
    std::string how;   /* how it is known that an overlay is there */
    std::string waits; /* where its bytes are until the program loads them */
    std::vector<int> in;
    bool was = false; /* an overlay was there when it was last drawn */
    /* The texts of its row. */
    std::string label, start_text, end_text, bytes_text;
    ImVec4 tint;           /* of a segment */
    std::vector<int> bars; /* the segments with bytes that are it and in it, as its bar has them */
    /* As of what is loaded and what is chosen (seg_look). */
    bool there;   /* it is in memory: no overlay that it is, or is in, is away */
    bool chosen;  /* a segment that is there with what is chosen in it */
    bool nothing; /* a region with overlays, none of them loaded */
    int instead;  /* of an overlay: one that is loaded where it would be, or OVERLAY_NONE */
};
static std::vector<dwarf_section_t> g_sections;
static std::vector<seg_node> g_nodes;
static std::vector<int> g_top;
static unsigned g_tree_of = ~0u; /* the program that the tree is of */

/* A name without the path of the overlay that it is seen from, or of one
 * around that: dialect5.main is main inside dialect5. */
static const char *seg_name_in(const overlays_t *ov, int overlay, const char *name)
{
    for (; overlay >= 0; overlay = ov->at[overlay].parent)
    {
        const size_t len = std::strlen(ov->at[overlay].name);
        if (!std::strncmp(name, ov->at[overlay].name, len) && name[len] == '.')
            return name + len + 1;
    }
    return name;
}

static std::string seg_waits(const overlays_t *ov, int overlay, const overlay_waits_t &w)
{
    if (w.kind == OVERLAY_WAITS_ASSET)
        return std::string("in the asset ") + w.in;
    /* A section of XRAM has no name of the source. */
    char at[32];
    std::snprintf(at, sizeof at, "in XRAM at $%04X", w.addr);
    if (w.kind == OVERLAY_WAITS_SECTION)
        return w.xram ? at : std::string("in ") + seg_name_in(ov, overlay, w.in);
    return "";
}

/* The segments with bytes of a row and of what is in it, those in it first. */
static void seg_bars(int at, std::vector<int> &bars)
{
    const seg_node &n = g_nodes[(size_t)at];
    for (int in : n.in)
        seg_bars(in, bars);
    if (n.kind == SEG_SEGMENT && n.start != n.end)
        bars.push_back(at);
}

static void seg_tree_make(const overlays_t *ov)
{
    g_sections.resize(256);
    g_sections.resize((size_t)dwarf_line_sections(program_lines(), g_sections.data(), (int)g_sections.size()));
    g_nodes.clear();
    g_top.clear();
    const int regions = ov->count; /* the rows of the overlays are first, then those of the regions */
    std::vector<int> parent;
    for (int i = 0; i < ov->count; i++)
    {
        const overlay_t &o = ov->at[i];
        /* Under a region it has the name that the region is seen from: the
         * tables of each dialect in one region of XRAM are dialect5.tables. */
        const char *name = o.region >= 0 ? seg_name_in(ov, ov->regions[o.region].overlay, o.name) : o.last;
        seg_node n = {SEG_OVERLAY, i, o.xram, o.start, o.end, name, "", seg_waits(ov, o.parent, o.waits), {}};
        char text[160];
        if (o.tested)
        {
            const char *name = program_name_in(o.parent, o.test_addr);
            int at = name ? std::snprintf(text, sizeof text, "there while %s", name)
                          : std::snprintf(text, sizeof text, "there while $%04X", o.test_addr);
            if (o.equals)
                std::snprintf(text + at, sizeof text - (size_t)at, " = %u", o.test_value);
            n.how = text;
            if (o.with)
                n.how += std::string(", came with ") + seg_name_in(ov, o.parent, o.with);
        }
        else if (o.with)
            n.how = std::string("came with ") + seg_name_in(ov, o.parent, o.with);
        else
            n.how = "by its bytes";
        g_nodes.push_back(n);
        parent.push_back(o.region >= 0 ? regions + o.region : o.parent);
    }
    for (int i = 0; i < ov->nregions; i++)
    {
        const overlay_region_t &r = ov->regions[i];
        g_nodes.push_back({SEG_REGION, i, r.xram, r.start, r.end, r.last, "", seg_waits(ov, r.overlay, r.waits), {}});
        /* A region in a region is under it. */
        parent.push_back(r.region >= 0 ? regions + r.region : r.overlay);
    }
    for (size_t i = 0; i < g_sections.size(); i++)
    {
        const dwarf_section_t &s = g_sections[i];
        int region = -1;
        for (int r = 0; s.region && r < ov->nregions; r++)
            if (!std::strcmp(ov->regions[r].name, s.region))
                region = r;
        g_nodes.push_back({SEG_SEGMENT, (int)i, false, s.addr, s.addr + s.size, seg_name_in(ov, s.overlay, s.name), "", "", {}});
        /* A segment of a region is under it, and one of an overlay in a region under that overlay. */
        parent.push_back(region >= 0 && ov->regions[region].overlay == s.overlay ? regions + region : s.overlay);
    }
    for (size_t i = 0; i < g_nodes.size(); i++)
        (parent[i] < 0 ? g_top : g_nodes[(size_t)parent[i]].in).push_back((int)i);
    const auto by_address = [](int a, int b) {
        const seg_node &x = g_nodes[(size_t)a], &y = g_nodes[(size_t)b];
        return x.xram != y.xram ? y.xram : x.start != y.start ? x.start < y.start : a < b;
    };
    std::stable_sort(g_top.begin(), g_top.end(), by_address);
    for (seg_node &n : g_nodes)
        std::stable_sort(n.in.begin(), n.in.end(), by_address);
    for (size_t i = 0; i < g_nodes.size(); i++)
    {
        seg_node &n = g_nodes[i];
        char text[16];
        n.label = (n.kind == SEG_SEGMENT ? "   " : "") + n.name;
        std::snprintf(text, sizeof text, "$%04X", (unsigned)n.start);
        n.start_text = text;
        std::snprintf(text, sizeof text, "$%04X", (unsigned)(n.end - 1));
        n.end_text = text;
        n.bytes_text = std::to_string(n.end - n.start);
        if (n.kind == SEG_SEGMENT)
            n.tint = segment_tint(g_sections[(size_t)n.index].name);
        seg_bars((int)i, n.bars);
    }
}

/* Whether an overlay of a region, or of a region in it, is there. */
static bool seg_any_loaded(const overlays_t *ov, const seg_node &n, bool *has)
{
    for (int in : n.in)
    {
        const seg_node &k = g_nodes[(size_t)in];
        if (k.kind == SEG_REGION && seg_any_loaded(ov, k, has))
            return true;
        if (k.kind != SEG_OVERLAY)
            continue;
        *has = true;
        if (ov->at[k.index].loaded)
            return true;
    }
    return false;
}

/* What is loaded or what is chosen is not what it was: a row and those under
 * it, as they are now. above is whether what the row is in is there. */
static void seg_look(const overlays_t *ov, int at, bool above)
{
    seg_node &n = g_nodes[(size_t)at];
    bool has = false;
    n.there = above && (n.kind != SEG_OVERLAY || ov->at[n.index].loaded);
    n.chosen = n.kind == SEG_SEGMENT && n.there && n.end > n.start && select_has(false, n.start, n.end - n.start);
    n.nothing = n.kind == SEG_REGION && !seg_any_loaded(ov, n, &has) && has;
    n.instead = n.kind == SEG_OVERLAY ? overlays_instead(ov, n.index) : OVERLAY_NONE;
    for (int in : n.in)
        seg_look(ov, in, n.there);
}

/* The segments of a row and of what is in it, on a bar from $0000 to $FFFF.
 * One that is not in memory now is only an outline, or left out. */
static void seg_bar(int at, ImVec2 p, float w, float h, bool outlines)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    /* Every segment is inside the bar and the 2 pixels after it. */
    const bool over = ImGui::IsMouseHoveringRect(p, ImVec2(p.x + w + 2.0f, p.y + h)) && ImGui::IsWindowHovered();
    for (int bar : g_nodes[(size_t)at].bars)
    {
        const seg_node &n = g_nodes[(size_t)bar];
        if (!n.there && !outlines)
            continue;
        const float x0 = p.x + w * (float)n.start / 65536.0f;
        const float x1 = std::max(x0 + 2.0f, p.x + w * (float)n.end / 65536.0f);
        const ImVec2 lo(x0, p.y + (n.there ? 0 : 2)), hi(x1, p.y + h - (n.there ? 0 : 2));
        /* Dim, and bright when what is chosen is in it. */
        const ImU32 color = tint_color(n.tint, look_strength(n.chosen ? LOOK_BAR_CHOSEN : LOOK_BAR));
        if (n.there)
            dl->AddRectFilled(lo, hi, color);
        else
            dl->AddRect(lo, hi, color);
        if (over && ImGui::IsMouseHoveringRect(lo, hi))
        {
            const dwarf_section_t &s = g_sections[(size_t)n.index];
            ImGui::SetTooltip("%s  $%04X-$%04X  %u bytes%s", s.name, s.addr, (unsigned)(s.addr + s.size - 1), (unsigned)s.size,
                              n.there ? "" : "  (not loaded)");
        }
    }
}

static void seg_row(const overlays_t *ov, int at, bool above)
{
    seg_node &n = g_nodes[(size_t)at];
    const bool there = n.there;
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::PushID(at);
    if (!there)
        ImGui::PushStyleColor(ImGuiCol_Text, look_vec4(LOOK_DIM_TEXT));
    /* An overlay opens when it comes and closes when it goes. */
    if (n.kind == SEG_OVERLAY && there != n.was)
        ImGui::SetNextItemOpen(there);
    n.was = there;
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick;
    if (n.in.empty())
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    if (n.kind == SEG_REGION)
        flags |= ImGuiTreeNodeFlags_DefaultOpen;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetTextLineHeight();
    const bool open = ImGui::TreeNodeEx(n.label.c_str(), flags);
    /* A click shows its memory. */
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen() && there && n.end > n.start)
        select_set(SELECT_ANY, n.xram, (uint16_t)n.start, n.end - n.start);
    if (n.kind != SEG_SEGMENT && ImGui::IsItemHovered())
    {
        const overlay_waits_t &w = n.kind == SEG_OVERLAY ? ov->at[n.index].waits : ov->regions[n.index].waits;
        const char *path = n.kind == SEG_OVERLAY ? ov->at[n.index].name : ov->regions[n.index].name;
        if (w.kind == OVERLAY_WAITS_UNKNOWN)
            ImGui::SetTooltip("%s", path);
        else if (w.xram)
            ImGui::SetTooltip("%s\n%u bytes %s", path, (unsigned)w.count, n.waits.c_str());
        else
            ImGui::SetTooltip("%s\n%u bytes %s, from byte %u of it", path, (unsigned)w.count, n.waits.c_str(), (unsigned)w.offset);
    }
    /* The rest of a row is drawn when it is in view. */
    if (ImGui::IsItemVisible())
    {
        if (n.kind == SEG_SEGMENT)
        {
            const float x = p.x + ImGui::GetTreeNodeToLabelSpacing();
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x, p.y + h * 0.15f), ImVec2(x + h * 0.7f, p.y + h * 0.85f),
                                                      tint_color(n.tint, look_strength(n.chosen ? LOOK_BAR_CHOSEN : LOOK_BAR)));
        }
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(n.start_text.c_str());
        ImGui::TableNextColumn();
        if (n.end > n.start)
            ImGui::TextUnformatted(n.end_text.c_str());
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(n.bytes_text.c_str());
        ImGui::TableNextColumn();
        if (n.kind == SEG_OVERLAY)
            ImGui::TextUnformatted(there ? "yes" : "no");
        ImGui::TableNextColumn();
        if (n.nothing && there)
            ImGui::TextUnformatted("nothing is loaded");
        if (n.kind == SEG_OVERLAY)
        {
            const overlay_t &o = ov->at[n.index];
            const uint8_t byte = sram[o.test_addr];
            /* One that its byte or its bytes tell of, and that is not there: the
             * one that has its place. */
            const int instead = (o.tested || o.with) && above && !there ? n.instead : OVERLAY_NONE;
            if (o.tested && above && !there && !(o.equals ? byte == o.test_value : byte != 0))
                ImGui::Text("%s, now %u", n.how.c_str(), byte);
            else if (!o.tested && o.with && o.came == OVERLAY_CAME_GONE && above)
                ImGui::Text("%s, and went", n.how.c_str());
            else if (instead >= 0)
                ImGui::Text("%s, %s is there", n.how.c_str(), ov->at[instead].last);
            else
                ImGui::TextUnformatted(n.how.c_str());
        }
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(n.waits.c_str());
        ImGui::TableNextColumn();
        if (n.xram)
            ImGui::TextUnformatted("in XRAM");
        else
        {
            const ImVec2 bar = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            if (n.kind == SEG_REGION)
                ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(bar.x + w * (float)n.start / 65536.0f, bar.y + h * 0.4f),
                                                          ImVec2(bar.x + w * (float)n.end / 65536.0f, bar.y + h * 0.6f),
                                                          look(LOOK_BAR_EMPTY));
            seg_bar(at, bar, w, h, true);
        }
    }
    if (!there)
        ImGui::PopStyleColor();
    if (open && !n.in.empty())
    {
        for (int in : n.in)
            seg_row(ov, in, there);
        ImGui::TreePop();
    }
    ImGui::PopID();
}

/* The job of Memory Segments: the tree of another program, and what of it
 * is loaded and chosen now. */
static void seg_work(void)
{
    const overlays_t *ov = program_overlays();
    static unsigned looked_of, chosen_of;
    const unsigned serial = where_serial();
    const bool made = g_tree_of != program_generation();
    if (made)
    {
        g_tree_of = program_generation();
        seg_tree_make(ov);
    }
    if (made || looked_of != serial || chosen_of != select_serial())
    {
        looked_of = serial;
        chosen_of = select_serial();
        for (int at : g_top)
            seg_look(ov, at, true);
    }
}

void mem_segments_draw(const char *title, bool *open)
{
    if (!*open)
        return;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 66, em * 28), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title, open))
    {
        ImGui::End();
        return;
    }
    const overlays_t *ov = program_overlays();
    static const int job = sched_job(title, seg_work);
    sched_on_screen(job);
    if (g_sections.empty())
        ImGui::TextDisabled("The segments are known from the ELF file of a program, and this one has none.");

    /* What is in memory now, on one bar. */
    if (!g_sections.empty())
    {
        const float label_w = em * 4, bar_h = ImGui::GetTextLineHeight();
        const float bar_w = ImGui::GetContentRegionAvail().x - label_w;
        ImGui::TextUnformatted("now");
        ImGui::SameLine(label_w);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + bar_w, p.y + bar_h), look(LOOK_BAR_EMPTY));
        for (int at : g_top)
            seg_bar(at, p, bar_w, bar_h, false);
        ImGui::Dummy(ImVec2(bar_w, bar_h));
    }

    if (!g_sections.empty() &&
        ImGui::BeginTable("##segments", 8, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable |
                                               ImGuiTableFlags_Hideable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_NoHide, em * 11);
        ImGui::TableSetupColumn("Start", 0, em * 3.5f);
        ImGui::TableSetupColumn("End", 0, em * 3.5f);
        ImGui::TableSetupColumn("Bytes", 0, em * 3.5f);
        ImGui::TableSetupColumn("There", 0, em * 3);
        ImGui::TableSetupColumn("How that is known", 0, em * 19);
        ImGui::TableSetupColumn("Its bytes wait", 0, em * 12);
        ImGui::TableSetupColumn("Where", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        ImGui::PushID((int)g_tree_of);
        for (int at : g_top)
            seg_row(ov, at, true);
        ImGui::PopID();
        ImGui::EndTable();
    }
    ImGui::End();
}
