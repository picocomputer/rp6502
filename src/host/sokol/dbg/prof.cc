/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The Profiler window of the debug overlay: the counts of core/dap/prof.h, which
 * the script command `profile` starts and saves too, by function, while they
 * are counted.
 */

#include "imgui.h"
#include "imgui_internal.h" /* PushOverrideID */

#include "host/sokol/dbg/code.h"
#include "host/sokol/dbg/sched.h"

extern "C"
{
#include "core/dap/prof.h"
#include "core/dap/program.h"
#include "core/wdc/bus.h"
}

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

struct Function
{
    std::string name;
    int overlay;
    uint16_t addr;   /* of its first instruction that ran */
    uint64_t calls;  /* the runs of the instruction that the function begins with */
    uint64_t runs, cycles;
    std::vector<prof_row_t> rows;
    ImGuiID id; /* of its tree node, which is where ImGui has whether it is open */
};

static std::vector<Function> g_functions;
static uint64_t g_cycles; /* of them all */
static bool g_sorted;     /* g_order and g_lines are of these counts */

static void each(void *, const prof_row_t *row)
{
    const char *name = dwarf_line_func_in(program_lines(), row->addr, row->overlay);
    if (g_functions.empty() || g_functions.back().overlay != row->overlay ||
        g_functions.back().name != (name ? name : ""))
    {
        /* The rows come by address, so a function's are together. */
        uint16_t entry = 0;
        const bool begins = name && dwarf_line_func_addr(program_lines(), name, &entry, nullptr) && entry == row->addr;
        g_functions.push_back({name ? name : "", row->overlay, row->addr, begins ? row->runs : 0, 0, 0, {}, 0});
    }
    Function &f = g_functions.back();
    f.runs += row->runs;
    f.cycles += row->cycles;
    f.rows.push_back(*row);
    g_cycles += row->cycles;
}

/* A row of the table: a function, or one of its instructions under it. */
struct Line
{
    Function *f;
    int row; /* of f->rows; -1 for the function */
};
static std::vector<Function *> g_order; /* the functions as the table sorts them */
static std::vector<Line> g_lines;       /* the rows of the table, from the top */

/* Makes the rows of the table, in the table: the functions in their order,
 * and under each that is open its instructions. */
static void list_lines(void)
{
    g_lines.clear();
    for (Function *f : g_order)
    {
        g_lines.push_back({f, -1});
        if (ImGui::GetStateStorage()->GetInt(f->id, 0))
            for (size_t i = 0; i < f->rows.size(); i++)
                g_lines.push_back({f, (int)i});
    }
}

/* Whether an instruction of a function is in what is chosen. The rows are in
 * rising address order, and an instruction has 3 bytes at most. */
static bool chosen(const Function &f, const overlays_t *ov)
{
    bool xram;
    uint16_t addr;
    uint32_t size;
    if (!select_get(&xram, &addr, &size) || xram)
        return false;
    auto row = std::lower_bound(f.rows.begin(), f.rows.end(), addr < 2 ? 0 : addr - 2,
                                [](const prof_row_t &r, int a) { return r.addr < a; });
    for (; row != f.rows.end() && row->addr < addr + size; ++row)
        if ((row->overlay == OVERLAY_NONE || overlays_visible(ov, row->overlay)) && select_has_op(row->addr))
            return true;
    return false;
}

/* The job of the window: the counts are added up when there can be other
 * counts: the profile was started or stopped, the machine ran while it was
 * on, or the program is another. */
static void prof_work(void)
{
    static bool added, was_on;
    static uint64_t cycles; /* of the machine, when they were added up */
    static unsigned program;
    const bool on = prof_is_on();
    if (added && on == was_on && program == program_generation() && !(on && cycles != bus_cycles()))
        return;
    added = true;
    was_on = on;
    cycles = bus_cycles();
    program = program_generation();
    g_functions.clear();
    g_cycles = 0;
    prof_each(each, nullptr);
    g_sorted = false;
}

void prof_draw(const char *title, bool *open)
{
    if (!*open)
        return;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 46, em * 26), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title, open))
    {
        ImGui::End();
        return;
    }
    static const int job = sched_job(title, prof_work);
    sched_on_screen(job);
    const bool on = prof_is_on();
    if (ImGui::Button(on ? "Stop" : "Start"))
    {
        if (on)
            prof_stop();
        else
            prof_start();
    }
    ImGui::SetItemTooltip(on ? "Stop counting; the counts stay" : "Clear the counts and count the instructions that run");
    ImGui::SameLine();
    ImGui::TextUnformatted(on ? "Counting." : g_functions.empty() ? "Not counting." : "Stopped.");

    if (ImGui::BeginTable("##profile", 5,
                          ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable |
                              ImGuiTableFlags_Sortable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Function", ImGuiTableColumnFlags_NoHide | ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Calls", ImGuiTableColumnFlags_PreferSortDescending, em * 5);
        ImGui::TableSetupColumn("Instructions", ImGuiTableColumnFlags_PreferSortDescending, em * 7);
        ImGui::TableSetupColumn("Cycles", ImGuiTableColumnFlags_PreferSortDescending | ImGuiTableColumnFlags_DefaultSort, em * 7);
        ImGui::TableSetupColumn("Share", ImGuiTableColumnFlags_NoSort, em * 8);
        ImGui::TableHeadersRow();
        int by = 3;
        bool down = true;
        if (const ImGuiTableSortSpecs *specs = ImGui::TableGetSortSpecs())
            if (specs->SpecsCount)
            {
                by = specs->Specs[0].ColumnIndex;
                down = specs->Specs[0].SortDirection == ImGuiSortDirection_Descending;
            }
        /* The functions are sorted when they were counted or the table sorts
         * another way. */
        static int sorted_by;
        static bool sorted_down;
        char text[256];
        if (!g_sorted || by != sorted_by || down != sorted_down)
        {
            g_sorted = true;
            sorted_by = by;
            sorted_down = down;
            g_order.clear();
            for (Function &f : g_functions)
            {
                std::snprintf(text, sizeof text, "###%d %u", f.overlay, f.addr);
                f.id = ImGui::GetID(text);
                g_order.push_back(&f);
            }
            std::stable_sort(g_order.begin(), g_order.end(), [&](const Function *a, const Function *b) {
                if (by == 0)
                    return down ? a->name > b->name : a->name < b->name;
                const uint64_t x = by == 1 ? a->calls : by == 2 ? a->runs : a->cycles;
                const uint64_t y = by == 1 ? b->calls : by == 2 ? b->runs : b->cycles;
                return down ? x > y : x < y;
            });
            list_lines();
        }
        const overlays_t *ov = program_overlays();
        const float indent = ImGui::GetStyle().IndentSpacing;
        ImGuiListClipper clipper;
        clipper.Begin((int)g_lines.size());
        while (clipper.Step())
            for (size_t i = (size_t)clipper.DisplayStart; i < (size_t)clipper.DisplayEnd && i < g_lines.size(); i++)
            {
                const Function *f = g_lines[i].f;
                if (g_lines[i].row < 0)
                {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    if (f->name.empty())
                        std::snprintf(text, sizeof text, "(no function) $%04X###%d %u", f->addr, f->overlay, f->addr);
                    else if (f->overlay != OVERLAY_NONE && f->overlay < ov->count)
                        std::snprintf(text, sizeof text, "%s  in %s###%d %u", f->name.c_str(), ov->at[f->overlay].name, f->overlay, f->addr);
                    else
                        std::snprintf(text, sizeof text, "%s###%d %u", f->name.c_str(), f->overlay, f->addr);
                    if (chosen(*f, ov))
                        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, select_color());
                    ImGui::TreeNodeEx(text, ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_NoTreePushOnOpen);
                    const bool toggled = ImGui::IsItemToggledOpen();
                    ImGui::TableNextColumn();
                    if (f->calls)
                        ImGui::Text("%llu", (unsigned long long)f->calls);
                    ImGui::TableNextColumn();
                    ImGui::Text("%llu", (unsigned long long)f->runs);
                    ImGui::TableNextColumn();
                    ImGui::Text("%llu", (unsigned long long)f->cycles);
                    ImGui::TableNextColumn();
                    const float share = g_cycles ? (float)((double)f->cycles / (double)g_cycles) : 0.0f;
                    std::snprintf(text, sizeof text, "%.1f%%", share * 100.0f);
                    ImGui::ProgressBar(share, ImVec2(-FLT_MIN, ImGui::GetTextLineHeight()), text);
                    /* The rows under one that was opened or closed are other
                     * rows from this frame on. */
                    if (toggled)
                        list_lines();
                    continue;
                }
                /* One of its instructions, as the Disassembler writes it, and
                 * as the tree node of its function would indent it and name
                 * it. */
                const prof_row_t &row = f->rows[(size_t)g_lines[i].row];
                ImGui::Indent(indent);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                std::snprintf(text, sizeof text, "%04X  ", row.addr);
                const size_t n = std::strlen(text);
                code_source_text(row.addr, text + n, sizeof text - n);
                ImGui::PushOverrideID(f->id);
                ImGui::PushID(row.addr);
                if ((row.overlay == OVERLAY_NONE || overlays_visible(ov, row.overlay)) && select_has_op(row.addr))
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, select_color());
                if (ImGui::Selectable(text, false, ImGuiSelectableFlags_SpanAllColumns))
                    select_set(SELECT_ANY, false, row.addr, 1);
                ImGui::PopID();
                ImGui::PopID();
                ImGui::TableNextColumn();
                if (row.branch)
                {
                    ImGui::Text("%llu", (unsigned long long)row.taken);
                    ImGui::SetItemTooltip("The times the branch was taken");
                }
                ImGui::TableNextColumn();
                ImGui::Text("%llu", (unsigned long long)row.runs);
                ImGui::TableNextColumn();
                ImGui::Text("%llu", (unsigned long long)row.cycles);
                ImGui::TableNextColumn();
                const float part = f->cycles ? (float)((double)row.cycles / (double)f->cycles) : 0.0f;
                std::snprintf(text, sizeof text, "%.1f%%", part * 100.0f);
                ImGui::ProgressBar(part, ImVec2(-FLT_MIN, ImGui::GetTextLineHeight()), text);
                ImGui::Unindent(indent);
            }
        ImGui::EndTable();
    }
    ImGui::End();
}
