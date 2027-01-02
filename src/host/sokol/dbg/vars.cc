/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The Call Stack and Variables windows of the debug overlay. What they show
 * is what the debug adapter shows an editor (core/dap/dap_view.h).
 */

#include "imgui.h"
#include "imgui_internal.h" /* ImHashStr, PushOverrideID */

#include "core/dap/dap_view.h"
#include "host/sokol/dbg/code.h"
#include "host/sokol/dbg/sched.h"
#include "host/sokol/dbg/look.h"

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

/* What decides the names that the program has now: which program it is and
 * which of its overlays are loaded. */
struct Names
{
    unsigned program;
    std::vector<bool> loaded;
    bool operator==(const Names &o) const { return program == o.program && loaded == o.loaded; }
};

static Names names_now(void)
{
    Names now = {program_generation(), {}};
    const overlays_t *ov = program_overlays();
    for (int i = 0; i < ov->count; i++)
        now.loaded.push_back(ov->at[i].loaded);
    return now;
}

/* A frame of the stopped program, as the Call Stack writes it. */
struct Frame
{
    uint16_t at;
    std::string function; /* empty for none */
    std::string label;    /* of its row: the function or the address */
    std::string where;    /* its line, or the address */
    std::string file;     /* the path of that line's file; empty for none */
};
static std::vector<Frame> g_frames; /* innermost first; empty while the program runs */
static unsigned g_stack;            /* another number each time g_frames is made */
static size_t g_frame;              /* the frame whose variables show */

/* Looks at the stack: a hand can change the memory of a program that is
 * stopped, and with it the frames. Where they are in the program is found
 * when they are other frames or the names changed. The job of Call Stack. */
static void stack_look(void)
{
    static Names names;
    if (!dbg_is_stopped())
    {
        if (!g_frames.empty())
            g_stack++;
        g_frames.clear();
        return;
    }
    const std::vector<dap_view_frame> frames = dap_view_frames();
    Names now = names_now();
    bool same = frames.size() == g_frames.size() && now == names;
    for (size_t i = 0; same && i < frames.size(); i++)
        same = frames[i].at == g_frames[i].at;
    if (same)
        return;
    names = std::move(now);
    g_stack++;
    g_frames.clear();
    for (size_t i = 0; i < frames.size(); i++)
    {
        program_where_t w;
        program_where(frames[i].at, &w);
        char text[256];
        Frame f = {frames[i].at, w.base ? w.base : "", "", "", w.file ? w.file : ""};
        if (w.base)
            std::snprintf(text, sizeof text, "%s##%zu", w.base, i);
        else
            std::snprintf(text, sizeof text, "$%04X##%zu", f.at, i);
        f.label = text;
        if (w.file)
            std::snprintf(text, sizeof text, "%s:%d", code_base_name(w.file), w.line);
        else
            std::snprintf(text, sizeof text, "$%04X", f.at);
        f.where = text;
        g_frames.push_back(std::move(f));
    }
}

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
    static const int job = sched_job(title, stack_look);
    sched_on_screen(job);
    if (g_frame >= g_frames.size())
        g_frame = 0;
    if (g_frames.empty())
        ImGui::TextDisabled(sys_running() ? "The call stack shows while the program is paused." : "The program has exited.");
    else if (ImGui::BeginTable("##stack", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Function", ImGuiTableColumnFlags_NoHide, em * 12);
        ImGui::TableSetupColumn("Where", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin((int)g_frames.size());
        while (clipper.Step())
            for (size_t i = (size_t)clipper.DisplayStart; i < (size_t)clipper.DisplayEnd; i++)
            {
                const Frame &f = g_frames[i];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                /* A click shows the frame's place and its variables. */
                if (ImGui::Selectable(f.label.c_str(), i == g_frame, ImGuiSelectableFlags_SpanAllColumns))
                {
                    g_frame = i;
                    select_set(SELECT_ANY, false, f.at, 1);
                }
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(f.where.c_str());
                if (!f.file.empty())
                    ImGui::SetItemTooltip("%s", f.file.c_str());
            }
        ImGui::EndTable();
    }
    ImGui::End();
}

/* A variable of the table, or one of its two lists. Its parts are asked for
 * when it is first open, and then only those of them that are on screen are
 * asked for again, each time the window works. */
struct Node
{
    dap_view_var var;       /* as it was when it was asked for last */
    int asked = -1;         /* the g_asks that was in: var.parts is good in that one alone */
    Node *parent = nullptr; /* NULL for the two lists */
    size_t index = 0;       /* its number among the parts of its parent */
    int depth = 0;
    ImGuiID id = 0;         /* of its tree node, which is where ImGui has whether it is open */
    bool made = false;      /* kids has its parts */
    std::vector<Node> kids;
};
static Node g_locals, g_globals;
static std::vector<Node *> g_rows; /* the rows of the table, from the top */
static ImGuiTextFilter g_filter;   /* of the names of the globals */
static int g_now;                  /* the frame of ImGui that is drawn */
static int g_asks;                 /* another number each time the window works: what was asked before is old */
static bool g_listed;              /* g_rows is as the table is */
static size_t g_view, g_view_end;  /* the rows that were drawn last */

static void ask(Node &n);

/* count of the parts of a node from the one numbered first, as they are now. */
static std::vector<dap_view_var> parts_of(Node &n, size_t first, size_t count)
{
    if (&n == &g_locals)
        return dap_view_locals(g_frame, first, count);
    if (&n == &g_globals)
        return dap_view_globals(first, count);
    ask(n);
    return dap_view_parts(n.var.parts, first, count);
}

/* Asks for the rows from i on that are one after the other under one parent,
 * and before row end: they come in one call. */
static void ask_rows(size_t i, size_t end)
{
    Node &first = *g_rows[i];
    size_t n = 1;
    while (i + n < end && g_rows[i + n]->parent == first.parent && g_rows[i + n]->index == first.index + n)
        n++;
    std::vector<dap_view_var> now = parts_of(*first.parent, first.index, n);
    for (size_t k = 0; k < now.size(); k++)
    {
        g_rows[i + k]->var = std::move(now[k]);
        g_rows[i + k]->asked = g_asks;
    }
}

/* Asks for one that was not asked for since the window worked. */
static void ask(Node &n)
{
    if (n.asked == g_asks)
        return;
    for (dap_view_var &now : parts_of(*n.parent, n.index, 1))
    {
        n.var = std::move(now);
        n.asked = g_asks;
    }
}

static void make_kids(Node &n)
{
    std::vector<dap_view_var> all = parts_of(n, 0, DAP_VIEW_ALL);
    n.kids.clear();
    for (size_t i = 0; i < all.size(); i++)
    {
        if (!all[i].loaded)
            continue;
        Node kid;
        kid.var = std::move(all[i]);
        kid.asked = g_asks;
        kid.parent = &n;
        kid.index = i;
        kid.depth = n.depth + 1;
        kid.id = ImHashStr(kid.var.name.c_str(), 0, n.id);
        n.kids.push_back(std::move(kid));
    }
    n.made = true;
}

/* Adds the rows under a node that is open: its parts, and under each that is
 * open its own. */
static void list_under(Node &n, const ImGuiTextFilter *filter)
{
    if (!n.made)
        make_kids(n);
    for (Node &kid : n.kids)
    {
        if (filter && !filter->PassFilter(kid.var.name.c_str()))
            continue;
        g_rows.push_back(&kid);
        if (kid.var.parts >= 0 && ImGui::GetStateStorage()->GetInt(kid.id, 0))
            list_under(kid, nullptr);
    }
}

/* Makes the rows of the table, in the table. A program of rp6asm.py has no locals. */
static void list_rows(void)
{
    g_rows.clear();
    if (!g_frames.empty() && !program_rp6asm())
    {
        g_rows.push_back(&g_locals);
        if (ImGui::GetStateStorage()->GetInt(g_locals.id, 1))
            list_under(g_locals, nullptr);
    }
    g_rows.push_back(&g_globals);
    if (ImGui::GetStateStorage()->GetInt(g_globals.id, 1))
        list_under(g_globals, &g_filter);
}

/* What each value was, to light one up when it changes. */
struct Seen
{
    std::string value;
    double changed;
    int frame; /* of ImGui, when its row was drawn last */
};
static std::unordered_map<ImGuiID, Seen> g_seen;

/* Draws a row. True when a click opened or closed it. watched is false in the
 * first frame after one in which the window was not drawn. */
static bool draw_row(Node &n, bool watched)
{
    /* As the tree node of its parent would indent it and name it. */
    const float indent = (float)n.depth * ImGui::GetStyle().IndentSpacing;
    if (n.depth)
        ImGui::Indent(indent);
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    bool toggled;
    if (!n.parent)
    {
        char text[160];
        if (&n == &g_locals)
            std::snprintf(text, sizeof text, "Locals of %s###locals",
                          g_frames[g_frame].function.empty() ? "this frame" : g_frames[g_frame].function.c_str());
        else
            std::snprintf(text, sizeof text, "Globals");
        ImGui::TreeNodeEx(text, ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_NoTreePushOnOpen);
        toggled = ImGui::IsItemToggledOpen();
    }
    else
    {
        const dap_view_var &v = n.var;
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_NoTreePushOnOpen;
        if (v.parts < 0)
            flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_Bullet;
        else /* the arrow opens it, and a click on its name chooses it */
            flags |= ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick;
        const uint32_t bytes = v.size ? v.size : 1;
        if (v.has_addr && select_has(v.xram, v.addr, bytes))
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, select_color());
        ImGui::PushOverrideID(n.parent->id);
        ImGui::TreeNodeEx(v.name.c_str(), flags);
        ImGui::PopID();
        toggled = ImGui::IsItemToggledOpen();
        if (v.has_addr && ImGui::IsItemClicked() && !toggled)
            select_set(SELECT_ANY, v.xram, v.addr, bytes);
        if (v.has_addr)
            ImGui::SetItemTooltip(v.xram ? "XRAM $%04X" : "$%04X", v.addr);
        Seen &seen = g_seen[n.id];
        const double now = ImGui::GetTime();
        if (seen.value != v.value)
        {
            /* A change lights it up when it was seen to happen: not in a row
             * that came into view with another value than it left with. */
            if (!seen.value.empty() && (seen.frame + 1 == g_now || !watched))
                seen.changed = now;
            seen.value = v.value;
        }
        seen.frame = g_now;
        ImGui::TableNextColumn();
        if (seen.changed && now - seen.changed < 1.0)
            ImGui::TextColored(look_vec4(LOOK_CHANGED), "%s", v.value.c_str());
        else
            ImGui::TextUnformatted(v.value.c_str());
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", v.type.c_str());
    }
    if (n.depth)
        ImGui::Unindent(indent);
    return toggled;
}

/* The job of Variables: the values of the rows in view are asked for again.
 * The locals are those of a frame of a stack, and the globals those of the
 * names that the program has now; when either are others the rows are made
 * again as the table is drawn, and asked for there. */
static void vars_work(void)
{
    g_asks++;
    dap_view_begin();
    stack_look();
    if (g_frame >= g_frames.size())
        g_frame = 0;
    static unsigned locals_stack;
    static size_t locals_frame;
    if (locals_stack != g_stack || locals_frame != g_frame)
    {
        locals_stack = g_stack;
        locals_frame = g_frame;
        g_locals.made = g_listed = false;
    }
    static Names names;
    if (Names now = names_now(); !(now == names))
    {
        names = std::move(now);
        g_globals.made = g_listed = false;
    }
    if (!g_listed)
        return;
    const size_t end = g_view_end < g_rows.size() ? g_view_end : g_rows.size();
    for (size_t i = g_view; i < end; i++)
        if (g_rows[i]->parent && g_rows[i]->asked != g_asks)
            ask_rows(i, end);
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
    static int drawn = -1; /* the frame of ImGui that the table was drawn in last */
    g_now = ImGui::GetFrameCount();
    static const int job = sched_job(title, vars_work);
    sched_on_screen(job);
    if (g_frame >= g_frames.size())
        g_frame = 0;
    ImGui::SetNextItemWidth(em * 14);
    if (g_filter.DrawWithHint("##filter", "globals named"))
        g_listed = false;
    if (!program_info())
        ImGui::TextDisabled("The variables are known from the ELF file of a program, and this one has none.");
    else if (ImGui::BeginTable("##vars", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_NoHide, em * 14);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Type", 0, em * 9);
        ImGui::TableHeadersRow();
        g_locals.id = ImGui::GetID("###locals");
        g_globals.id = ImGui::GetID("Globals");
        if (!g_listed)
            list_rows();
        g_listed = true;
        const bool watched = drawn + 1 == g_now;
        drawn = g_now;
        ImGuiListClipper clipper;
        clipper.Begin((int)g_rows.size());
        while (clipper.Step())
        {
            /* The last step has the rows in view. */
            g_view = (size_t)clipper.DisplayStart;
            g_view_end = (size_t)clipper.DisplayEnd;
            for (size_t i = (size_t)clipper.DisplayStart; i < (size_t)clipper.DisplayEnd && i < g_rows.size(); i++)
            {
                if (g_rows[i]->parent && g_rows[i]->asked != g_asks)
                    ask_rows(i, (size_t)clipper.DisplayEnd < g_rows.size() ? (size_t)clipper.DisplayEnd : g_rows.size());
                /* The rows under one that was opened or closed are other rows
                 * from this frame on. */
                if (draw_row(*g_rows[i], watched))
                    list_rows();
            }
        }
        ImGui::EndTable();
    }
    ImGui::End();
}
