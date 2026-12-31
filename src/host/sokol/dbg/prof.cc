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

#include "host/sokol/dbg/code.h"

extern "C"
{
#include "core/dap/prof.h"
#include "core/dap/program.h"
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
};

static std::vector<Function> g_functions;
static uint64_t g_cycles; /* of them all */

static void each(void *, const prof_row_t *row)
{
    const char *name = dwarf_line_func_in(program_lines(), row->addr, row->overlay);
    if (g_functions.empty() || g_functions.back().overlay != row->overlay ||
        g_functions.back().name != (name ? name : ""))
    {
        /* The rows come by address, so a function's are together. */
        uint16_t entry = 0;
        const bool begins = name && dwarf_line_func_addr(program_lines(), name, &entry, nullptr) && entry == row->addr;
        g_functions.push_back({name ? name : "", row->overlay, row->addr, begins ? row->runs : 0, 0, 0, {}});
    }
    Function &f = g_functions.back();
    f.runs += row->runs;
    f.cycles += row->cycles;
    f.rows.push_back(*row);
    g_cycles += row->cycles;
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

    /* The counts are added up a few times a second. */
    static int wait;
    if (wait-- <= 0)
    {
        wait = 12;
        g_functions.clear();
        g_cycles = 0;
        prof_each(each, nullptr);
    }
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
        std::vector<const Function *> order;
        for (const Function &f : g_functions)
            order.push_back(&f);
        std::stable_sort(order.begin(), order.end(), [&](const Function *a, const Function *b) {
            if (by == 0)
                return down ? a->name > b->name : a->name < b->name;
            const uint64_t x = by == 1 ? a->calls : by == 2 ? a->runs : a->cycles;
            const uint64_t y = by == 1 ? b->calls : by == 2 ? b->runs : b->cycles;
            return down ? x > y : x < y;
        });
        const overlays_t *ov = program_overlays();
        char text[256];
        for (const Function *f : order)
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (f->name.empty())
                std::snprintf(text, sizeof text, "(no function) $%04X###%d %u", f->addr, f->overlay, f->addr);
            else if (f->overlay != OVERLAY_NONE && f->overlay < ov->count)
                std::snprintf(text, sizeof text, "%s  in %s###%d %u", f->name.c_str(), ov->at[f->overlay].name, f->overlay, f->addr);
            else
                std::snprintf(text, sizeof text, "%s###%d %u", f->name.c_str(), f->overlay, f->addr);
            bool chosen = false;
            for (const prof_row_t &row : f->rows)
                chosen = chosen || ((row.overlay == OVERLAY_NONE || overlays_visible(ov, row.overlay)) && select_has_op(row.addr));
            if (chosen)
                ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, select_color());
            const bool is_open = ImGui::TreeNodeEx(text, ImGuiTreeNodeFlags_SpanAllColumns);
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
            if (!is_open)
                continue;
            /* Its instructions, as the Disassembler writes them. */
            for (const prof_row_t &row : f->rows)
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                std::snprintf(text, sizeof text, "%04X  ", row.addr);
                const size_t n = std::strlen(text);
                code_source_text(row.addr, text + n, sizeof text - n);
                ImGui::PushID(row.addr);
                if ((row.overlay == OVERLAY_NONE || overlays_visible(ov, row.overlay)) && select_has_op(row.addr))
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, select_color());
                if (ImGui::Selectable(text, false, ImGuiSelectableFlags_SpanAllColumns))
                    select_set(SELECT_ANY, false, row.addr, 1);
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
            }
            ImGui::TreePop();
        }
        ImGui::EndTable();
    }
    ImGui::End();
}
