/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The Call Stack and Variables windows of the debug overlay. What they show
 * is what the debug adapter shows an editor (core/dap/dap_view.h).
 */

#include "imgui.h"

#include "core/dap/dap_view.h"
#include "host/sokol/dbg/code.h"

extern "C"
{
#include "core/dap/dbg.h"
#include "core/dap/program.h"
#include "core/sys/sys.h"
}

#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

static size_t g_frame; /* the frame whose variables show */

void vars_stack_draw(const char *title, bool *open)
{
    if (!*open)
        return;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 34, em * 12), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title, open))
    {
        ImGui::End();
        return;
    }
    const std::vector<dap_view_frame> frames = dap_view_frames();
    if (g_frame >= frames.size())
        g_frame = 0;
    if (frames.empty())
        ImGui::TextDisabled(sys_running() ? "The call stack shows while the program is paused." : "The program has exited.");
    else if (ImGui::BeginTable("##stack", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Function", 0, em * 12);
        ImGui::TableSetupColumn("Where", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < frames.size(); i++)
        {
            program_where_t w;
            program_where(frames[i].at, &w);
            char text[256];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (w.base)
                std::snprintf(text, sizeof text, "%s##%zu", w.base, i);
            else
                std::snprintf(text, sizeof text, "$%04X##%zu", frames[i].at, i);
            /* A click shows the frame's place and its variables. */
            if (ImGui::Selectable(text, i == g_frame, ImGuiSelectableFlags_SpanAllColumns))
            {
                g_frame = i;
                select_set(SELECT_ANY, false, frames[i].at, 1);
            }
            ImGui::TableNextColumn();
            if (w.file)
            {
                ImGui::Text("%s:%d", code_base_name(w.file), w.line);
                ImGui::SetItemTooltip("%s", w.file);
            }
            else
                ImGui::Text("$%04X", frames[i].at);
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

/* What each value was, to light one up when it changes. */
struct Seen
{
    std::string value;
    double changed;
};
static std::unordered_map<ImGuiID, Seen> g_seen;

static void draw_vars(const std::vector<dap_view_var> &vars, const ImGuiTextFilter *filter)
{
    for (const dap_view_var &v : vars)
    {
        if (filter && !filter->PassFilter(v.name.c_str()))
            continue;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAllColumns;
        if (v.parts < 0)
            flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_Bullet;
        else /* the arrow opens it, and a click on its name chooses it */
            flags |= ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick;
        const uint32_t bytes = v.size ? v.size : 1;
        if (v.has_addr && select_has(v.xram, v.addr, bytes))
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, select_color());
        const bool is_open = ImGui::TreeNodeEx(v.name.c_str(), flags);
        if (v.has_addr && ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
            select_set(SELECT_ANY, v.xram, v.addr, bytes);
        if (v.has_addr)
            ImGui::SetItemTooltip(v.xram ? "XRAM $%04X" : "$%04X", v.addr);
        Seen &seen = g_seen[ImGui::GetItemID()];
        const double now = ImGui::GetTime();
        if (seen.value != v.value)
        {
            if (!seen.value.empty())
                seen.changed = now;
            seen.value = v.value;
        }
        ImGui::TableNextColumn();
        if (seen.changed && now - seen.changed < 1.0)
            ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.2f, 1.0f), "%s", v.value.c_str());
        else
            ImGui::TextUnformatted(v.value.c_str());
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", v.type.c_str());
        if (is_open && v.parts >= 0)
        {
            draw_vars(dap_view_parts(v.parts), nullptr);
            ImGui::TreePop();
        }
    }
}

void vars_draw(const char *title, bool *open)
{
    if (!*open)
        return;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 38, em * 24), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title, open))
    {
        ImGui::End();
        return;
    }
    /* What is loaded changes while the program runs, and with it the globals. */
    static int wait;
    if (wait-- <= 0)
    {
        wait = 15;
        if (program_overlays()->count)
            program_look();
    }
    dap_view_begin();
    const std::vector<dap_view_frame> frames = dap_view_frames();
    if (g_frame >= frames.size())
        g_frame = 0;
    static ImGuiTextFilter filter;
    ImGui::SetNextItemWidth(em * 14);
    filter.DrawWithHint("##filter", "globals named");
    if (!program_info())
        ImGui::TextDisabled("The variables are known from the ELF file of a program, and this one has none.");
    else if (ImGui::BeginTable("##vars", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Name", 0, em * 14);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Type", 0, em * 9);
        ImGui::TableHeadersRow();
        if (!frames.empty())
        {
            program_where_t w;
            program_where(frames[g_frame].at, &w);
            char text[160];
            std::snprintf(text, sizeof text, "Locals of %s###locals", w.base ? w.base : "this frame");
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::TreeNodeEx(text, ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_DefaultOpen))
            {
                draw_vars(dap_view_locals(g_frame), nullptr);
                ImGui::TreePop();
            }
        }
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (ImGui::TreeNodeEx("Globals", ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_DefaultOpen))
        {
            draw_vars(dap_view_globals(), &filter);
            ImGui::TreePop();
        }
        ImGui::EndTable();
    }
    ImGui::End();
}
