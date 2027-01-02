/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The Memory Heatmap window of the debug overlay: a picture of RAM or of XRAM
 * with a dot for each address, 256 in a row, in the color of what happened
 * there. RAM has what the 6502 ran, read and wrote. XRAM has what the program
 * read and wrote through RW0 and RW1, and nothing of what the video and the
 * sound read there themselves.
 */

#include "imgui.h"

#include "host/sokol/dbg/code.h"
#include "host/sokol/dbg/look.h"
#include "host/sokol/dbg/sched.h"

extern "C"
{
#include "core/dap/program.h"
#include "core/ria/regs.h"
#include "core/wdc/bus.h"
}

#include "chips/chips/w65c02.h"
#include "sokol/sokol_app.h"
#include "sokol/sokol_gfx.h"
#include "sokol/util/sokol_imgui.h"

#include <algorithm>
#include <cstring>

enum { HEAT_RAM, HEAT_XRAM, HEAT_COUNT };
static const char *const heat_names[] = {"RAM", "XRAM"};
enum { HEAT_SIDE = 256 }; /* the dots in a row, and the rows */

/* How often each thing happened at an address. */
struct Counts
{
    uint64_t run, read, written;
};
static Counts g_counts[HEAT_COUNT][0x10000];
static int g_heat;                               /* the memory that is shown */
static unsigned g_cleared;                       /* another number after each Clear */
static uint32_t g_pixels[HEAT_SIDE * HEAT_SIDE]; /* the picture, as the job made it */
static bool g_made;                              /* and it is not in the texture yet */

void heat_tick(uint64_t pins)
{
    const uint16_t addr = (uint16_t)(pins & 0xFFFF);
    Counts &ram = g_counts[HEAT_RAM][addr];
    if (pins & W65C02_SYNC)
        ram.run++;
    else if (pins & W65C02_RW)
        ram.read++;
    else
        ram.written++;
    /* RW0 is $FFE4 and RW1 $FFE8. The RIA has answered this cycle, so the
     * address of its register is already a step past the byte of XRAM. */
    if (addr >= 0xFFE4 && (addr == 0xFFE4 || addr == 0xFFE8))
    {
        Counts &xram = g_counts[HEAT_XRAM][(uint16_t)(REGSW(addr + 2) - (int8_t)REGS(addr + 1))];
        if (pins & W65C02_RW)
            xram.read++;
        else
            xram.written++;
    }
}

/* What an OS call wrote into XRAM for the program counts as written. */
void heat_xram_written(uint16_t addr, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        g_counts[HEAT_XRAM][(uint16_t)(addr + i)].written++;
}

/* The color of a dot where these things happened: the most red, green and
 * blue of their colors, and nothing where nothing did. */
static uint32_t dot_color(bool run, bool read, bool written)
{
    ImVec4 mix(0, 0, 0, 0);
    for (int i = 0; i < 3; i++)
        if (i == 0 ? run : i == 1 ? read : written)
        {
            const ImVec4 &c = look_vec4(LOOK_HEAT_RUN + i);
            mix = ImVec4(std::max(mix.x, c.x), std::max(mix.y, c.y), std::max(mix.z, c.z), 1.0f);
        }
    return ImGui::ColorConvertFloat4ToU32(mix);
}

/* The job of the window: the picture, when it can be another one. */
static void heat_work(void)
{
    static uint64_t cycles;
    static int heat = -1;
    static unsigned cleared;
    static uint32_t colors[8];
    uint32_t now[8];
    for (int i = 0; i < 8; i++)
        now[i] = dot_color(i & 1, i & 2, i & 4);
    if (cycles == bus_cycles() && heat == g_heat && cleared == g_cleared && !std::memcmp(now, colors, sizeof now))
        return;
    cycles = bus_cycles();
    heat = g_heat;
    cleared = g_cleared;
    std::memcpy(colors, now, sizeof now);
    const Counts *c = g_counts[g_heat];
    for (int i = 0; i < HEAT_SIDE * HEAT_SIDE; i++)
        g_pixels[i] = colors[(c[i].run ? 1 : 0) | (c[i].read ? 2 : 0) | (c[i].written ? 4 : 0)];
    g_made = true;
}

/* The picture in a texture of sokol-gfx, which takes its pixels through a
 * buffer. */
static ImTextureID heat_texture(void)
{
    static sg_image image;
    static sg_buffer staging;
    static sg_view view;
    if (image.id == SG_INVALID_ID)
    {
        sg_image_desc id{};
        id.usage.copy_dst = true;
        id.width = id.height = HEAT_SIDE;
        id.pixel_format = SG_PIXELFORMAT_RGBA8;
        image = sg_make_image(&id);
        sg_buffer_desc bd{};
        bd.usage.staging_buffer = true;
        bd.usage.write_transient = true;
        bd.usage.copy_src = true;
        bd.size = (size_t)sg_query_surface_pitch(SG_PIXELFORMAT_RGBA8, HEAT_SIDE, HEAT_SIDE, 1);
        staging = sg_make_buffer(&bd);
        sg_view_desc vd{};
        vd.texture.image = image;
        view = sg_make_view(&vd);
    }
    if (g_made)
    {
        g_made = false;
        sg_write_buffer_desc wd{};
        wd.src.data.ptr = g_pixels;
        wd.src.data.size = sizeof g_pixels;
        wd.dst.buffer = staging;
        sg_write_buffer_transient(&wd);
        sg_copy_buffer_to_image_desc cd{};
        cd.src.buffer = staging;
        cd.dst.image = image;
        sg_copy_buffer_to_image(&cd);
    }
    return simgui_imtextureid(view);
}

/* A square of a color and what it is the color of, on the line of the
 * buttons. */
static void legend(int color, const char *name)
{
    ImGui::SameLine();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetFrameHeight(), side = ImGui::GetFontSize() * 0.7f;
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(p.x, p.y + (h - side) / 2), ImVec2(p.x + side, p.y + (h + side) / 2),
                                              look(color));
    ImGui::SetCursorScreenPos(ImVec2(p.x + side + ImGui::GetStyle().ItemInnerSpacing.x, p.y));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(name);
}

void heat_draw(const char *title, bool *open)
{
    if (!*open)
        return;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 24, em * 27), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title, open))
    {
        ImGui::End();
        return;
    }
    static const int job = sched_job(title, heat_work);
    sched_on_screen(job);
    ImGui::SetNextItemWidth(em * 6);
    ImGui::Combo("##memory", &g_heat, heat_names, HEAT_COUNT);
    ImGui::SameLine();
    if (ImGui::Button("Clear"))
    {
        std::memset(g_counts, 0, sizeof g_counts);
        g_cleared++;
    }
    if (g_heat == HEAT_RAM)
        legend(LOOK_HEAT_RUN, "run");
    legend(LOOK_HEAT_READ, "read");
    legend(LOOK_HEAT_WRITTEN, "written");

    /* The largest square that the window has room for. */
    const ImVec2 room = ImGui::GetContentRegionAvail();
    const float side = std::max(1.0f, std::min(room.x, room.y));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + side, p.y + side), look(LOOK_BAR_EMPTY));
    ImGui::Image(heat_texture(), ImVec2(side, side));
    if (ImGui::IsItemHovered())
    {
        const ImVec2 mouse = ImGui::GetMousePos();
        const int x = std::clamp((int)((mouse.x - p.x) * HEAT_SIDE / side), 0, HEAT_SIDE - 1);
        const int y = std::clamp((int)((mouse.y - p.y) * HEAT_SIDE / side), 0, HEAT_SIDE - 1);
        const uint16_t addr = (uint16_t)(y * HEAT_SIDE + x);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            select_set(SELECT_ANY, g_heat == HEAT_XRAM, addr, 1);
        if (ImGui::BeginTooltip())
        {
            program_where_t w;
            if (g_heat == HEAT_XRAM)
                program_where_xram(addr, &w);
            else
                program_where(addr, &w);
            ImGui::Text("$%04X", addr);
            if (w.base && w.offset)
                ImGui::Text("%s+%u", w.base, (unsigned)w.offset);
            else if (w.base)
                ImGui::Text("%s", w.base);
            if (w.section)
                ImGui::Text("segment %s", w.section);
            const Counts &c = g_counts[g_heat][addr];
            if (g_heat == HEAT_RAM)
                ImGui::Text("run %llu", (unsigned long long)c.run);
            ImGui::Text("read %llu", (unsigned long long)c.read);
            ImGui::Text("written %llu", (unsigned long long)c.written);
            ImGui::EndTooltip();
        }
    }
    ImGui::End();
}
