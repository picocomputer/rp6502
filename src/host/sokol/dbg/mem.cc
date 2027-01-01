/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The Memory and Memory Segments windows of the debug overlay. Memory is a hex
 * editor that knows the program: the bytes of what is chosen are lit, a name
 * is where a symbol begins, and a tooltip has what the ELF file says about a
 * byte. Memory Segments draws where the segments of RAM and of XRAM are and
 * lists them as a tree: what is in an overlay or a region is under it.
 */

#include "imgui.h"

#include "host/sokol/dbg/code.h"
#include "host/sokol/dbg/look.h"
#include "host/sokol/dbg/ops.h"
#include "host/sokol/dbg/sched.h"

extern "C"
{
#include "core/dap/dbg.h"
#include "core/dap/program.h"
#include "core/ria/regs.h"
#include "core/sys/xram.h"
#include "core/wdc/sram.h"
}

#include <algorithm>
#include <cmath>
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

/* A color for a segment, the same each time, from its name: a hue of the
 * Oklab color space at one lightness and one chroma, so that every segment
 * looks as bright as every other and only its hue tells it apart. At this
 * lightness a display has the most chroma that every hue can reach, 0.127. */
static ImVec4 segment_tint(const char *name)
{
    uint32_t h = 2166136261u;
    for (const char *p = name; *p; p++)
        h = (h ^ (uint8_t)*p) * 16777619u;
    const float lightness = 0.75f, chroma = 0.12f;
    const float hue = (float)(h % 360) * 3.14159265f / 180.0f;
    const float a = chroma * std::cos(hue), b = chroma * std::sin(hue);
    /* Oklab to the cone responses, and those to linear red, green and blue
     * (Ottosson, "A perceptual color space for image processing"). */
    const float l = std::pow(lightness + 0.3963377774f * a + 0.2158037573f * b, 3.0f);
    const float m = std::pow(lightness - 0.1055613458f * a - 0.0638541728f * b, 3.0f);
    const float s = std::pow(lightness - 0.0894841775f * a - 1.2914855480f * b, 3.0f);
    const float linear[3] = {
        4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s,
        -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s,
        -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s,
    };
    /* And to what a display is sent. */
    float sent[3];
    for (int i = 0; i < 3; i++)
        sent[i] = linear[i] <= 0.0031308f ? 12.92f * linear[i] : 1.055f * std::pow(linear[i], 1.0f / 2.4f) - 0.055f;
    return ImVec4(sent[0], sent[1], sent[2], 1.0f);
}

/* That color as much as a bar or a square shows of it. */
static ImU32 tint_color(ImVec4 tint)
{
    tint.w = look_segment_strength();
    return ImGui::GetColorU32(tint);
}

/* And as much as lies behind the bytes of Memory: less, because a window
 * full of it is far more of it than a square. */
#define MEM_TINT 0.4f
static ImU32 tint_behind(ImVec4 tint)
{
    tint.w = look_segment_strength() * MEM_TINT;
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
 * which bytes are in a segment or of a symbol, the color of the segment that
 * a byte is in, and the names that begin in the row. A row is asked about
 * when it comes into view and kept at its number modulo 256, so the rows in
 * view are all here. */
struct mem_row
{
    int key = -1;    /* the memory and the row; -1 for none */
    uint16_t known;  /* a bit for each byte */
    uint16_t tinted; /* a bit for each byte that is in a segment that is loaded */
    ImVec4 tint[16]; /* the color of that segment, as Memory Segments has it */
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
    r.known = r.tinted = 0;
    r.names[0] = 0;
    int names_n = 0;
    for (uint32_t i = 0; i < 16; i++)
    {
        const uint32_t a = (uint32_t)row * 16 + i;
        program_where_t w;
        mem_where(mem, a, &w);
        if (w.section || w.base)
            r.known |= (uint16_t)(1u << i);
        if (w.section)
        {
            r.tinted |= (uint16_t)(1u << i);
            r.tint[i] = segment_tint(w.section);
        }
        if (w.label && names_n < (int)sizeof r.names - 1)
            names_n += std::snprintf(r.names + names_n, sizeof r.names - (size_t)names_n, names_n ? "  %s" : "%s", w.label);
    }
    return r;
}

/* A dotted line along a row or a column of the screen. The dots are where
 * they would be on one long line, so lines that meet end to end go on as one. */
static void dotted(ImDrawList *dl, ImVec2 a, ImVec2 b, float dot, ImU32 color)
{
    const bool across = a.y == b.y;
    const float from = across ? a.x : a.y, to = across ? b.x : b.y;
    for (float at = std::floor(from / (dot * 2)) * dot * 2; at < to; at += dot * 2)
    {
        const float lo = std::max(at, from), hi = std::min(at + dot, to);
        if (hi > lo)
            dl->AddLine(across ? ImVec2(lo, a.y) : ImVec2(a.x, lo), across ? ImVec2(hi, a.y) : ImVec2(a.x, hi), color);
    }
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

/* Whether a type is int8 to int64, which no base type of C is named. */
static bool can_be_negative(const dtype_t *type)
{
    return dwarf_type_kind(type) == DW_KIND_BASE && dwarf_type_encoding(type) == DW_ATE_signed &&
           !std::strncmp(dwarf_type_name(type), "int", 3) && dwarf_type_name(type)[3];
}

/* The menu of the byte that is chosen, in RAM or in XRAM. Beside an item that
 * copies is the text that it copies, which is an expression of the script
 * language, so a box that takes one takes it. */
static void mem_menu(void)
{
    const bool in_xram = g_mem == MEM_XRAM;
    const uint32_t a = (uint32_t)g_at;
    /* The place as every box takes it. */
    char place[16], text[80];
    std::snprintf(place, sizeof place, in_xram ? "xram($%04X)" : "$%04X", a);
    for (int read = 0; read < 2; read++)
    {
        std::snprintf(text, sizeof text, "at %s", place);
        if (!ImGui::MenuItem(read ? "Stop on read" : "Stop on write", text))
            continue;
        /* As the Breakpoints window adds one at a place that was typed. */
        dbg_place_t at;
        char why[128];
        dbg_places(place, &at, 1, why, sizeof why);
        if (in_xram)
            dbg_bp_window_access_xram(at.addr, at.overlay, (uint16_t)at.size, read, !read, nullptr);
        else
            dbg_bp_window_access(at.addr, at.overlay, (uint16_t)at.size, read, !read, nullptr);
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Copy address", place))
        ImGui::SetClipboardText(place);
    std::snprintf(text, sizeof text, "$%02X", mem_get(g_mem, a));
    if (ImGui::MenuItem("Copy byte", text))
        ImGui::SetClipboardText(text);
    /* The value that the byte is part of: its instruction, or else the symbol
     * that it is in, when that has a size. */
    uint16_t start = (uint16_t)a;
    uint32_t bytes = 1;
    bool negative = false; /* the symbol has a type that can be */
    const bool code = !in_xram && code_op_at((uint16_t)a, &start, &bytes);
    if (!code)
    {
        program_where_t w;
        mem_where(g_mem, a, &w);
        if (w.base && !w.function)
        {
            start = (uint16_t)(a - w.offset);
            mem_where(g_mem, start, &w);
            bytes = w.size ? w.size : 1;
            negative = can_be_negative(w.type);
        }
    }
    /* A symbol of int8 to int64 is that number. Another one of 2, 4 or 8 bytes
     * is the number that they are, the low byte first in memory. Anything else
     * is a list of its bytes, of the first 256, and the first 8 of them are
     * beside the item. */
    const bool number = !code && (bytes == 2 || bytes == 4 || bytes == 8);
    std::string value = number ? "$" : "[", shown;
    bytes = std::min<uint32_t>(bytes, 256);
    for (uint32_t i = 0; i < bytes; i++)
    {
        char hex[8];
        if (i == 8)
            shown = value + ", ...]";
        std::snprintf(hex, sizeof hex, number ? "%02X" : i ? ", $%02X" : "$%02X", mem_get(g_mem, start + (number ? bytes - 1 - i : i)));
        value += hex;
    }
    if (!number)
        value += "]";
    if (negative)
    {
        uint64_t n = mem_get(g_mem, start + bytes - 1) & 0x80 ? ~(uint64_t)0 : 0;
        for (uint32_t i = bytes; i--;)
            n = n << 8 | mem_get(g_mem, start + i);
        value = std::to_string((int64_t)n);
    }
    const bool some = bytes > 1 || negative;
    if (ImGui::MenuItem("Copy value", !some ? "" : bytes > 8 ? shown.c_str() : value.c_str(), false, some))
        ImGui::SetClipboardText(value.c_str());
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
    static char go[256], why[128];
    ImGui::SetNextItemWidth(em * 13);
    if (ImGui::InputTextWithHint("##go", "address expression", go, sizeof go, ImGuiInputTextFlags_EnterReturnsTrue) && go[0])
    {
        /* A symbol is chosen whole, in every window, and any other place here,
         * in its memory. */
        dbg_place_t place;
        if (dbg_places(go, &place, 1, why, sizeof why) && place.size)
            select_set(SELECT_ANY, place.xram, place.addr, place.size);
        else if (!why[0])
        {
            mem_show(place.xram, place.addr);
            mem_choose(place.addr);
        }
        if (!why[0])
            go[0] = 0;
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
        char about[512];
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
                std::snprintf(about, sizeof about, "$%04X = $%02X %u   %s%s   %s:%d", g_at, v, v, role, text, code_base_name(w.file), w.line);
            else
                std::snprintf(about, sizeof about, "$%04X = $%02X %u   %s%s", g_at, v, v, role, text);
        }
        else if (w.base && w.offset)
            std::snprintf(about, sizeof about, "$%04X %s+%u  = $%02X %u", g_at, w.base, (unsigned)w.offset, v, v);
        else if (w.base)
            std::snprintf(about, sizeof about, "$%04X %s  = $%02X %u", g_at, w.base, v, v);
        else
            std::snprintf(about, sizeof about, "$%04X  = $%02X %u", g_at, v, v);
        look_text("##about", about);
    }
    if (why[0])
        ImGui::TextColored(look_vec4(LOOK_ERROR_TEXT), "%s", why);

    /* A hex digit that is typed goes into the byte that is chosen, and not
     * while a text of the window has the keys. */
    const bool focus = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput &&
                       !ImGui::IsAnyItemActive();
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
        const float pad_y = ImGui::GetStyle().CellPadding.y;
        const float dot = std::max(2.0f, std::floor(cw * 0.3f));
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
                    /* The room of the byte in the table: up to the next byte
                     * and the next row, so that neighbors meet. */
                    const ImVec2 room_lo(x - cw * 0.25f, p.y - pad_y);
                    const ImVec2 room_hi(i == 15 ? hi.x : p.x + cw * (float)((i + 1) * 3 + (i + 1 >= 8)) - cw * 0.25f, p.y + line_h + pad_y);
                    /* A byte of a segment has the segment's color behind it. */
                    if (r.tinted >> i & 1)
                        dl->AddRectFilled(room_lo, room_hi, tint_behind(r.tint[i]));
                    /* A dotted line is around what is chosen, all its bytes
                     * as one shape, and a frame around the byte that is typed
                     * into. */
                    const bool in_xram = g_mem == MEM_XRAM;
                    if (g_mem != MEM_XSTACK && select_has(in_xram, a, 1))
                    {
                        if (a < 16 || !select_has(in_xram, a - 16, 1))
                            dotted(dl, room_lo, ImVec2(room_hi.x, room_lo.y), dot, col_text);
                        if (a + 16 >= size || !select_has(in_xram, a + 16, 1))
                            dotted(dl, ImVec2(room_lo.x, room_hi.y), room_hi, dot, col_text);
                        if (i == 0 || !select_has(in_xram, a - 1, 1))
                            dotted(dl, room_lo, ImVec2(room_lo.x, room_hi.y), dot, col_text);
                        if (i == 15 || !select_has(in_xram, a + 1, 1))
                            dotted(dl, ImVec2(room_hi.x, room_lo.y), room_hi, dot, col_text);
                    }
                    if ((int)a == g_at)
                        dl->AddRect(lo, hi, col_text);
                    const char hex[3] = {digits[v >> 4], digits[v & 15], 0};
                    const bool changed = lit[g_mem][a] && now - lit[g_mem][a] < 1.0f;
                    dl->AddText(ImVec2(x, p.y), changed ? col_changed : (r.known >> i & 1) || g_mem == MEM_XSTACK ? col_text : col_dim, hex, hex + 2);
                    if (over && ImGui::IsMouseHoveringRect(lo, hi))
                    {
                        /* Either button chooses the byte, and the right one
                         * opens the menu of it. */
                        const bool menu = g_mem != MEM_XSTACK && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
                        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || menu)
                        {
                            g_at = (int)a;
                            g_high = false;
                            mem_choose(a);
                        }
                        if (menu)
                            ImGui::OpenPopup("##byte");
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
        if (ImGui::BeginPopup("##byte"))
        {
            mem_menu();
            ImGui::EndPopup();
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
    std::string name; /* as what it is in has it */
    std::string path; /* its full name */
    int up = -1;      /* the row that it is in, or -1 */
    std::vector<int> in;
    bool was = false;  /* an overlay was there when it was last drawn */
    bool open = false; /* the next draw opens it */
    /* The texts of its row. */
    std::string label, start_text, end_text, bytes_text;
    std::string sentinel, is, with; /* of an overlay: its loaded=, the value written after it, its with= */
    std::string init;               /* rom, data or res: of a segment, and of an overlay (seg_init) */
    std::string waits;              /* where its bytes are until the program loads them */
    bool painted;                   /* it has a color: a segment with bytes */
    ImVec4 tint;
    std::vector<int> bars; /* the painted rows that are it and in it, as its bar has them */
    /* As of what is loaded and what is chosen (seg_work). */
    bool there;  /* it is in memory: no overlay that it is, or is in, is away */
    bool chosen; /* it is the row of what is chosen */
};
static std::vector<dwarf_section_t> g_sections;
static std::vector<seg_node> g_nodes;
static std::vector<int> g_top;
static unsigned g_tree_of = ~0u; /* the program that the tree is of */
static bool g_top_open[2];       /* the next draw opens RAM, XRAM */
static int g_seg_show = -1;      /* a row to scroll to */
static int g_clicked = -1;       /* the row that was clicked, */
static unsigned g_clicked_serial; /* and the select_serial of what that chose */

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

/* The asset, or the segment of RAM or of XRAM. */
static std::string seg_waits(const overlays_t *ov, int overlay, const overlay_waits_t &w)
{
    if (w.kind == OVERLAY_WAITS_ASSET)
        return w.in;
    if (w.kind == OVERLAY_WAITS_SECTION)
        return seg_name_in(ov, overlay, w.in);
    return "";
}

/* The painted rows that are a row and in it, those around others first. */
static void seg_bars(int at, std::vector<int> &bars)
{
    const seg_node &n = g_nodes[(size_t)at];
    if (n.painted)
        bars.push_back(at);
    for (int in : n.in)
        seg_bars(in, bars);
}

/* What is true of all the contents of an overlay: rom or data, nothing for some
 * of each, and res without any. */
static const char *seg_init(const overlays_t *ov, int overlay)
{
    const char *init = "res";
    for (const dwarf_section_t &s : g_sections)
    {
        if (!std::strcmp(s.init, "res") || !overlays_within(ov, s.overlay, overlay))
            continue;
        if (std::strcmp(init, "res") && std::strcmp(init, s.init))
            return "";
        init = s.init;
    }
    return init;
}

static void seg_tree_make(const overlays_t *ov)
{
    g_sections.resize(256);
    g_sections.resize((size_t)dwarf_line_sections(program_lines(), g_sections.data(), (int)g_sections.size()));
    g_nodes.clear();
    g_top.clear();
    const int regions = ov->count; /* the rows of the overlays are first, then those of the regions */
    for (int i = 0; i < ov->count; i++)
    {
        const overlay_t &o = ov->at[i];
        seg_node n = {SEG_OVERLAY, i, o.xram, o.start, o.end};
        /* Under a region it has the name that the region is seen from: the
         * tables of each dialect in one region of XRAM are dialect5.tables. */
        n.name = o.region >= 0 ? seg_name_in(ov, ov->regions[o.region].overlay, o.name) : o.last;
        n.path = o.name;
        n.up = o.region >= 0 ? regions + o.region : o.parent;
        n.waits = seg_waits(ov, o.parent, o.waits);
        if (o.tested)
        {
            program_where_t w;
            if (o.test_xram)
                program_where_xram(o.test_addr, &w);
            const char *name = o.test_xram ? w.label : program_name_in(o.parent, o.test_addr);
            char text[16];
            std::snprintf(text, sizeof text, "$%04X", o.test_addr);
            n.sentinel = name ? name : text;
            if (o.equals)
                n.is = std::to_string(o.test_value);
        }
        if (o.with)
            n.with = seg_name_in(ov, o.parent, o.with);
        n.init = seg_init(ov, i);
        g_nodes.push_back(n);
    }
    for (int i = 0; i < ov->nregions; i++)
    {
        const overlay_region_t &r = ov->regions[i];
        seg_node n = {SEG_REGION, i, r.xram, r.start, r.end};
        n.name = r.last;
        n.path = r.name;
        /* A region in a region is under it. */
        n.up = r.region >= 0 ? regions + r.region : r.overlay;
        n.waits = seg_waits(ov, r.overlay, r.waits);
        g_nodes.push_back(n);
    }
    for (size_t i = 0; i < g_sections.size(); i++)
    {
        const dwarf_section_t &s = g_sections[i];
        int region = -1;
        for (int r = 0; s.region && r < ov->nregions; r++)
            if (!std::strcmp(ov->regions[r].name, s.region))
                region = r;
        seg_node n = {SEG_SEGMENT, (int)i, false, s.addr, s.addr + s.size};
        n.name = seg_name_in(ov, s.overlay, s.name);
        n.path = s.name;
        /* A segment of a region is under it, and one of an overlay in a region under that overlay. */
        n.up = region >= 0 && ov->regions[region].overlay == s.overlay ? regions + region : s.overlay;
        n.xram = s.xram;
        n.init = s.init;
        g_nodes.push_back(n);
    }
    for (size_t i = 0; i < g_nodes.size(); i++)
        (g_nodes[i].up < 0 ? g_top : g_nodes[(size_t)g_nodes[i].up].in).push_back((int)i);
    const auto by_address = [](int a, int b) {
        const seg_node &x = g_nodes[(size_t)a], &y = g_nodes[(size_t)b];
        return x.xram != y.xram ? y.xram : x.start != y.start ? x.start < y.start : a < b;
    };
    std::stable_sort(g_top.begin(), g_top.end(), by_address);
    for (seg_node &n : g_nodes)
        std::stable_sort(n.in.begin(), n.in.end(), by_address);
    for (seg_node &n : g_nodes)
    {
        char text[16];
        n.painted = n.end > n.start && n.kind == SEG_SEGMENT;
        n.label = (n.kind == SEG_SEGMENT ? "   " : "") + n.name;
        std::snprintf(text, sizeof text, "$%04X", (unsigned)n.start);
        n.start_text = text;
        std::snprintf(text, sizeof text, "$%04X", (unsigned)(n.end - 1));
        n.end_text = text;
        n.bytes_text = std::to_string(n.end - n.start);
        n.tint = segment_tint(n.path.c_str());
    }
    for (size_t i = 0; i < g_nodes.size(); i++)
        seg_bars((int)i, g_nodes[i].bars);
}

/* What is loaded is not what it was: whether a row and those under it are
 * there. above is whether what the row is in is there. */
static void seg_look(const overlays_t *ov, int at, bool above)
{
    seg_node &n = g_nodes[(size_t)at];
    n.there = above && (n.kind != SEG_OVERLAY || ov->at[n.index].loaded);
    for (int in : n.in)
        seg_look(ov, in, n.there);
}

/* The innermost of some rows and of what is in them that is there and has an
 * address, or -1. */
static int seg_holding(const std::vector<int> &rows, bool xram, uint32_t addr)
{
    for (int at : rows)
    {
        const seg_node &n = g_nodes[(size_t)at];
        if (!n.there)
            continue;
        const int in = seg_holding(n.in, xram, addr);
        if (in >= 0)
            return in;
        if (n.xram == xram && n.start <= addr && addr < n.end)
            return at;
    }
    return -1;
}

/* The painted rows of a row and of what is in it, on a bar from $0000 to
 * $FFFF. One that is not in memory now is only an outline, or left out. */
static void seg_bar(int at, ImVec2 p, float w, float h, bool outlines)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    /* Every one is inside the bar and the 2 pixels after it. */
    const bool over = ImGui::IsMouseHoveringRect(p, ImVec2(p.x + w + 2.0f, p.y + h)) && ImGui::IsWindowHovered();
    for (int bar : g_nodes[(size_t)at].bars)
    {
        const seg_node &n = g_nodes[(size_t)bar];
        if (!n.there && !outlines)
            continue;
        const float x0 = p.x + w * (float)n.start / 65536.0f;
        const float x1 = std::max(x0 + 2.0f, p.x + w * (float)n.end / 65536.0f);
        const ImVec2 lo(x0, p.y + (n.there ? 0 : 2)), hi(x1, p.y + h - (n.there ? 0 : 2));
        if (n.there)
            dl->AddRectFilled(lo, hi, tint_color(n.tint));
        else
            dl->AddRect(lo, hi, tint_color(n.tint));
        if (over && ImGui::IsMouseHoveringRect(lo, hi))
            ImGui::SetTooltip("%s  $%04X-$%04X  %u bytes%s", n.path.c_str(), (unsigned)n.start, (unsigned)(n.end - 1),
                              (unsigned)(n.end - n.start), n.there ? "" : "  (not loaded)");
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
    if (n.open)
        ImGui::SetNextItemOpen(true);
    n.open = false;
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick;
    if (n.in.empty())
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    if (n.kind == SEG_REGION)
        flags |= ImGuiTreeNodeFlags_DefaultOpen;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetTextLineHeight();
    const bool open = ImGui::TreeNodeEx(n.label.c_str(), flags);
    if (n.chosen)
        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, select_color());
    if (g_seg_show == at)
    {
        if (!ImGui::IsItemVisible())
            ImGui::SetScrollHereY();
        g_seg_show = -1;
    }
    /* A click chooses its memory. */
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen() && there && n.end > n.start)
    {
        select_set(SELECT_ANY, n.xram, (uint16_t)n.start, n.end - n.start);
        g_clicked = at;
        g_clicked_serial = select_serial();
    }
    if (n.kind != SEG_SEGMENT && ImGui::IsItemHovered())
    {
        const overlay_waits_t &w = n.kind == SEG_OVERLAY ? ov->at[n.index].waits : ov->regions[n.index].waits;
        if (w.kind == OVERLAY_WAITS_UNKNOWN)
            ImGui::SetTooltip("%s", n.path.c_str());
        else
            ImGui::SetTooltip("%s\n%u bytes, %s+%u", n.path.c_str(), (unsigned)w.count, n.waits.c_str(), (unsigned)w.offset);
    }
    /* The rest of a row is drawn when it is in view. */
    if (ImGui::IsItemVisible())
    {
        if (n.kind == SEG_SEGMENT)
        {
            const float x = p.x + ImGui::GetTreeNodeToLabelSpacing();
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x, p.y + h * 0.15f), ImVec2(x + h * 0.7f, p.y + h * 0.85f),
                                                      tint_color(n.tint));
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
        ImGui::TextUnformatted(n.sentinel.c_str());
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(n.is.c_str());
        ImGui::TableNextColumn();
        /* The byte of its loaded=, which is one while what it is in is there. */
        if (n.kind == SEG_OVERLAY && ov->at[n.index].tested && above)
            ImGui::Text("%u", (ov->at[n.index].test_xram ? (const uint8_t *)xram : sram)[ov->at[n.index].test_addr]);
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(n.init.c_str());
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(n.with.c_str());
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(n.waits.c_str());
        ImGui::TableNextColumn();
        const ImVec2 bar = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        if (n.kind == SEG_REGION)
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(bar.x + w * (float)n.start / 65536.0f, bar.y + h * 0.4f),
                                                      ImVec2(bar.x + w * (float)n.end / 65536.0f, bar.y + h * 0.6f),
                                                      look(LOOK_BAR_EMPTY));
        seg_bar(at, bar, w, h, true);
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

/* The row of a memory, with everything of that memory under it. */
static void seg_memory(const overlays_t *ov, bool xram)
{
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    if (g_top_open[xram])
        ImGui::SetNextItemOpen(true);
    g_top_open[xram] = false;
    if (ImGui::TreeNodeEx(xram ? "XRAM" : "RAM", ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_DefaultOpen))
    {
        for (int at : g_top)
            if (g_nodes[(size_t)at].xram == xram)
                seg_row(ov, at, true);
        ImGui::TreePop();
    }
}

/* The bar of a memory: what is in it now. */
static void seg_memory_bar(bool xram, float label_w)
{
    const float bar_h = ImGui::GetTextLineHeight();
    const float bar_w = ImGui::GetContentRegionAvail().x - label_w;
    ImGui::TextUnformatted(xram ? "XRAM" : "RAM");
    ImGui::SameLine(label_w);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + bar_w, p.y + bar_h), look(LOOK_BAR_EMPTY));
    for (size_t at = 0; at < g_nodes.size(); at++)
        if (g_nodes[at].painted && g_nodes[at].xram == xram && g_nodes[at].there)
            seg_bar((int)at, p, bar_w, bar_h, false);
    ImGui::Dummy(ImVec2(bar_w, bar_h));
}

/* The job of Memory Segments: the tree of another program, what of it is
 * loaded now, and the row of what is chosen. */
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
        g_clicked = -1;
    }
    const bool chose = chosen_of != select_serial();
    if (!made && looked_of == serial && !chose)
        return;
    looked_of = serial;
    chosen_of = select_serial();
    for (int at : g_top)
        seg_look(ov, at, true);
    /* A row that was clicked is the row of what that chose. Of what another
     * window chose, the row that holds its first byte, which comes into view. */
    bool xram;
    uint16_t addr;
    uint32_t bytes;
    int row = -1;
    if (select_get(&xram, &addr, &bytes))
        row = g_clicked >= 0 && g_clicked_serial == chosen_of ? g_clicked : seg_holding(g_top, xram, addr);
    for (size_t at = 0; at < g_nodes.size(); at++)
        g_nodes[at].chosen = (int)at == row;
    if (chose && row >= 0 && row != g_clicked)
    {
        g_seg_show = row;
        g_top_open[xram] = true;
        for (int up = g_nodes[(size_t)row].up; up >= 0; up = g_nodes[(size_t)up].up)
            g_nodes[(size_t)up].open = true;
    }
}

void mem_segments_draw(const char *title, bool *open)
{
    if (!*open)
        return;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 88, em * 28), ImGuiCond_FirstUseEver);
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

    if (!g_sections.empty())
    {
        seg_memory_bar(false, em * 4);
        seg_memory_bar(true, em * 4);
    }

    if (!g_sections.empty() &&
        ImGui::BeginTable("##segments", 12, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable |
                                                ImGuiTableFlags_Hideable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        /* Each column is as wide as what it holds, and End, which is Start
         * and Bytes, starts hidden: so the table fits beside the screen in the
         * starting layout. */
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_NoHide, em * 14.6f);
        ImGui::TableSetupColumn("Start", 0, em * 2.8f);
        ImGui::TableSetupColumn("End", 0, em * 2.8f);
        ImGui::TableSetupColumn("Bytes", 0, em * 2.8f);
        ImGui::TableSetupColumn("Loaded", 0, em * 3.3f);
        ImGui::TableSetupColumn("loaded=", 0, em * 3.9f);
        ImGui::TableSetupColumn("is=", 0, em * 1.7f);
        ImGui::TableSetupColumn("now", 0, em * 1.7f);
        ImGui::TableSetupColumn("init=", 0, em * 3.3f);
        ImGui::TableSetupColumn("with=", 0, em * 3.3f);
        ImGui::TableSetupColumn("asset", 0, em * 6.5f);
        ImGui::TableSetupColumn("Where", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        ImGui::PushID((int)g_tree_of);
        seg_memory(ov, false);
        seg_memory(ov, true);
        ImGui::PopID();
        ImGui::EndTable();
    }
    ImGui::End();
}
