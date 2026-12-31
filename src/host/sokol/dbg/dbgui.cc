/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * On-screen machine debugger overlay, shown only in debug mode (--debug/--dap).
 * Hosts floooh/chips ui_dbg (disassembly), a forked ui_m6502 (CPU; our ui_w65c02.h,
 * with the 6510 I/O-port panel removed) and ui_m6522 (VIA) as VIEWS, plus small native
 * windows (run/step/breakpoints, RIA) that drive the one engine in dbg.c. Layout
 * persistence lives in dbgui_layout.cc. The DAP adapter drives the same dbg.c, so VS Code and
 * this overlay stay consistent. We never let ui_dbg drive the CPU: ui_dbg_tick
 * runs every cycle (heatmap/history/PC plus its breakpoint engine, the only
 * evaluator of the non-EXEC types), but a trap only files a break request with
 * dbg.c, which gates the CPU; we reflect its stop-state into ui_dbg for display.
 * We never set ui_dbg's step_mode, so it never self-steps.
 */

#include "imgui.h"
#include <string>
#include "imgui_internal.h" /* chips ui_*.h reach a few internal ImGui APIs */

#include <algorithm>
#include <vector>

extern "C"
{
#include "core/aud/mix.h"
#include "core/dap/program.h"
#include "core/dap/dbg.h"
#include "core/wdc/cpu.h"
#include "core/wdc/phi2.h"
#include "core/sys/sys.h"
#include "core/ria/regs.h"
#include "core/wdc/sram.h"
#include "core/sys/xram.h"
#include "core/str/oem.h" /* oem_get_code_page_run (RIA panel status) */
#include "core/api/proc.h"
#include "core/vga/vga_emu.h"
#include "core/wdc/via.h"
#include "host/host.h"
#include "host/sokol/dbg/dbgui.h"        /* the C-callable entry points this TU defines */
#include "host/sokol/dbg/dbgui_layout.h" /* ImGui-owned layout persistence (file side) */
#include "host/sokol/dbg/code.h"         /* our Disassembler */
#include "host/sokol/app/app.h"
#include "host/sokol/app/gfx.h"      /* window-scale presets */
#include "host/sokol/app/prompt.h"   /* the Open dialog */
#include "host/sokol/app/run.h"      /* run_machine_ns */
#include "osal/os.h"
#include "core/rom/rom.h"        /* rom_read_asset (ROM Help viewer) */
}
#include "host/sokol/credits.h" /* EMU_CREDITS */
#include "core/sys/version.h"
#include "host/sokol/app/icon.h"    /* icon_desc() - Credits masthead icon */

#include "chips/chips/w65c02.h" /* w65c02_t (type + macros; CHIPS_IMPL is in wdc/w65c02.c) */
#include "chips/chips/m6522.h"  /* m6522_t (type; CHIPS_IMPL is in via.c) */

#include "sokol/sokol_app.h"
#include "sokol/sokol_gfx.h"
#include "sokol/util/sokol_imgui.h" /* simgui_* + simgui_imtextureid */
#include "sokol/util/sokol_app_imgui.h" /* the host's frame timing and events */

/* chips UI headers — CHIPS_UI_IMPL is set by CMake on this TU only. Order per
 * ui_dbg.h's "include before the implementation" note. All come from
 * vendor/chips; only ui_ria.h/ui_ini.h below are ours. */
#include "chips/ui/ui_util.h"
#include "chips/ui/ui_settings.h"
#include "chips/ui/ui_chip.h"
#include "chips/ui/ui_memedit.h"
#include "chips/ui/ui_memmap.h"
#include "chips/ui/ui_audio.h"
#define CHIPS_UTIL_IMPL        /* emit w65c02dasm_op (the disassembler ui_dbg calls) */
#include "chips/util/w65c02dasm.h"   /* WDC 65C02 disassembler */
#include "chips/ui/ui_dasm.h"        /* after w65c02dasm.h (impl calls w65c02dasm_op) */
#include "chips/ui/ui_w65c02.h"      /* CPU register window */
#include "host/sokol/dbg/ui_ria.h"  /* our RIA debug window (bespoke, not a chips fork) */
#include "host/sokol/dbg/ui_ini.h"  /* dummy elements: [RP6502][PICO] + [Window][Manager] */
#include "chips/ui/ui_m6522.h"
#include "chips/ui/ui_dbg.h"         /* disassembly/breakpoints */

#include <cstdio>  /* snprintf, sscanf */
#include <cstring> /* strcmp (ini section match) */
#include <cmath>   /* fabsf (font-scale snap) */

static ui_dbg_t g_dbg;
/* The desktop's clipboard as it was at the last paste into a debugger field. */
static std::string g_clipboard_in;
static ui_w65c02_t g_cpuwin;
static ui_m6522_t g_viawin;
static ui_memedit_t g_memedit;
static ui_memmap_t g_memmap;
static ui_ria_t g_ria;
static ui_dasm_t g_dasm;
static ui_audio_t g_audio;
static float g_audio_samples[AUD_VIZ_SAMPLES];
static bool g_inited;
static bool g_control_open = false;  /* the native "Debug Control" window */
static bool g_code_open = false;     /* our "Disassembler" (code.cc) */
static bool g_open_asked;            /* File > Open ROM, for after the machine's lock */
static bool g_step_keys;             /* a window with the step keys has the focus */
static bool g_credits_open = false;  /* the native "Credits" about box */
static bool g_rom_help_open = false; /* the loaded ROM's "help" asset viewer */
static float g_menu_h;              /* main-menu-bar height in ImGui points (see dbgui_menu_height) */

/* UI scale. The font is DBGUI_FONT_BASE px at 1.0x; the Options menu offers these
 * multipliers, applied as style.FontScaleMain each frame (font, in dbgui_new_frame)
 * and via style.ScaleAllSizes (widget spacing/padding/rounding, rebuilt from
 * g_style_base on change). ProggyClean, a bitmap, is sharp only at whole multiples,
 * so the scales between them take ProggyForever, the same letters as outlines.
 * Persisted via the [RP6502UI][Look] ini section. */
static const float DBGUI_FONT_BASE = 13.0f;
static const struct
{
    float scale;
    const char *label;
} DBGUI_UI_SCALES[] = {
    {1.0f, "1.0x"}, {1.25f, "1.25x"}, {1.5f, "1.5x"},
    {1.75f, "1.75x"}, {2.0f, "2.0x"}, {2.5f, "2.5x"},
};
static float g_ui_scale = 1.0f;
static ImFont *g_font_bitmap, *g_font_vector;
/* Pristine (unscaled) style captured in dbgui_init; dbgui_apply_ui_scale re-derives the
 * scaled sizes from it so repeated changes don't accumulate ScaleAllSizes' truncation. */
static ImGuiStyle g_style_base;
static bool g_style_base_valid = false;
static int g_theme = 0;      /* Options > Theme: 0=Dark 1=Light 2=Classic */
static float g_alpha = 1.0f; /* Options > UI Alpha */
static float g_bg_alpha;     /* Options > BG Alpha; 0 is the theme's own */

/* Rebuild the widget metrics (spacing/padding/rounding/...) from the pristine base at
 * g_ui_scale, preserving the live theme colors + alpha. ScaleAllSizes truncates every
 * field, so we re-derive from base rather than apply deltas. Font is applied per-frame
 * in dbgui_new_frame. No-op until dbgui_init has captured the base (e.g. the throwaway
 * peek context in dbgui_window_size). */
static void dbgui_apply_ui_scale(void)
{
    if (!g_style_base_valid)
        return;
    ImGuiStyle &style = ImGui::GetStyle();
    ImVec4 colors[ImGuiCol_COUNT];
    std::memcpy(colors, style.Colors, sizeof colors);
    float alpha = style.Alpha;
    style = g_style_base;
    style.ScaleAllSizes(g_ui_scale);
    std::memcpy(style.Colors, colors, sizeof colors);
    style.Alpha = alpha;
}

/* Select the UI scale, snapping to one of the offered multipliers. True when it
 * changed, and the caller then marks the ini dirty so the choice survives a
 * restart (a style change alone doesn't dirty ImGui). */
static bool dbgui_set_ui_scale(float scale)
{
    for (auto &e : DBGUI_UI_SCALES)
        if (fabsf(e.scale - scale) < 0.01f && g_ui_scale != e.scale)
        {
            g_ui_scale = e.scale;
            dbgui_apply_ui_scale();
            return true;
        }
    return false;
}

/* The theme's colors, then the two alphas of the Options menu over them. */
static void dbgui_apply_theme(void)
{
    if (g_theme == 1)
        ImGui::StyleColorsLight();
    else if (g_theme == 2)
        ImGui::StyleColorsClassic();
    else
        ImGui::StyleColorsDark();
    ImGuiStyle &style = ImGui::GetStyle();
    style.Alpha = g_alpha;
    if (g_bg_alpha > 0.0f)
        style.Colors[ImGuiCol_WindowBg].w = g_bg_alpha;
}

/* A text that can be selected and copied, which fills the rest of the window. */
static void dbgui_text_block(const char *id, const char *text)
{
    ImGui::PushStyleColor(ImGuiCol_FrameBg, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
    ImGui::InputTextMultiline(id, const_cast<char *>(text), std::strlen(text) + 1, ImVec2(-FLT_MIN, -FLT_MIN),
                              ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_WordWrap);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

/* Credits masthead: 64x64 icon + RP6502-EMU title (integer-scaled bitmap font). */
static constexpr int CREDITS_TITLE_SCALE = 4;
static sg_image g_credits_icon_img;
static sg_view g_credits_icon_view;
static ui_texture_t g_credits_icon_texid;

/* ---- ui_dbg texture callbacks: back its heatmap with a sokol-gfx image, used
 * as an ImTextureID via simgui_imtextureid. Called from ui_dbg_draw on the main
 * thread, so sokol-gfx access is safe. ---- */
struct dbg_tex
{
    sg_image img;
    sg_view view;
    sg_buffer staging; /* each update goes through it into img */
    bool used;
};
static dbg_tex g_tex[4];

static ui_texture_t tex_create(int w, int h, const char *label)
{
    (void)label;
    for (auto &t : g_tex)
    {
        if (t.used)
            continue;
        sg_image_desc id{};
        id.usage.copy_dst = true;
        id.width = w;
        id.height = h;
        id.pixel_format = SG_PIXELFORMAT_RGBA8;
        t.img = sg_make_image(&id);
        sg_buffer_desc bd{};
        bd.usage.staging_buffer = true;
        bd.usage.write_transient = true;
        bd.usage.copy_src = true;
        bd.size = (size_t)sg_query_surface_pitch(SG_PIXELFORMAT_RGBA8, w, h, 1);
        t.staging = sg_make_buffer(&bd);
        sg_view_desc vd{};
        vd.texture.image = t.img;
        t.view = sg_make_view(&vd);
        t.used = true;
        return simgui_imtextureid(t.view);
    }
    return 0;
}

static dbg_tex *tex_find(ui_texture_t h)
{
    for (auto &t : g_tex)
        if (t.used && simgui_imtextureid(t.view) == h)
            return &t;
    return nullptr;
}

static void tex_update(ui_texture_t h, void *data, int size)
{
    dbg_tex *t = tex_find(h);
    if (!t)
        return;
    sg_write_buffer_desc wd{};
    wd.src.data.ptr = data;
    wd.src.data.size = (size_t)size;
    wd.dst.buffer = t->staging;
    sg_write_buffer_transient(&wd);
    sg_copy_buffer_to_image_desc cd{};
    cd.src.buffer = t->staging;
    cd.dst.image = t->img;
    sg_copy_buffer_to_image(&cd);
}

static void tex_destroy(ui_texture_t h)
{
    dbg_tex *t = tex_find(h);
    if (!t)
        return;
    sg_destroy_view(t->view);
    sg_destroy_image(t->img);
    sg_destroy_buffer(t->staging);
    t->used = false;
}

/* Side-effect-free peek/poke of the 6502 address space for the debugger views.
 * The RIA register file lives in ram[] ($FFE0-$FFFF), so a plain ram[] access
 * reads the live registers and the API trampoline opcodes the 6502 executes
 * there — and, unlike ria_reg_read(), without the side effects (xstack pop, IRQ
 * ack, RW auto-increment) that a debugger view must never trigger. */
static uint8_t mem_peek(uint16_t addr)
{
    return sram[addr];
}

static void mem_poke(uint16_t addr, uint8_t data)
{
    sram[addr] = data;
}

/* ui_dbg memory read callback (the disassembler + heatmap). */
static uint8_t mem_read(int layer, uint16_t addr, void *user)
{
    (void)layer;
    (void)user;
    return mem_peek(addr);
}

/* ui_memedit callbacks. Layer 0 is RAM ($0000-$FFEF of the 6502 space; the RIA
 * register file lives in it at $FFE0); layer 1 is XRAM, which the system maps at $10000-$1FFFF (its
 * own 64KB bank — the 6502 reaches it only through the RIA's RW0/RW1 windows);
 * layer 2 is the 512-byte RIA xstack ($000-$1FF, a top-down LIFO). dbgui_draw
 * scopes the window's max_addr to 512 while that layer is selected, so the editor
 * only addresses $000-$1FF there; the bound below is a defensive guard. */
static uint8_t memedit_read(int layer, uint16_t addr, void *user)
{
    (void)user;
    switch (layer)
    {
    case 1:
        return xram[addr];
    case 2:
        return addr < XSTACK_SIZE ? xstack[addr] : 0;
    default:
        return mem_peek(addr);
    }
}

static void memedit_write(int layer, uint16_t addr, uint8_t data, void *user)
{
    (void)user;
    switch (layer)
    {
    case 1:
        xram[addr] = data;
        break;
    case 2:
        if (addr < XSTACK_SIZE)
            xstack[addr] = data;
        break;
    default:
        mem_poke(addr, data);
        break;
    }
}

/* Where an address is in the program: "$0205 main  src/main.c:12", with what
 * of it is known. */
static void dbgui_where(uint16_t addr, char *out, size_t size)
{
    const char *func = dwarf_line_addr_to_func(program_lines(), addr);
    const char *file;
    int line;
    int n = std::snprintf(out, size, "$%04X", addr);
    if (func && n < (int)size)
        n += std::snprintf(out + n, size - (size_t)n, " %s", func);
    if (dwarf_line_addr_to_src(program_lines(), addr, &file, &line) && n < (int)size)
        std::snprintf(out + n, size - (size_t)n, "  %s:%d", file, line);
}

/* The native control window: where the program is, step/continue/pause and the
 * breakpoints, all driving dbg.c (the same engine VS Code drives over DAP). Its
 * keys are the Disassembler's, and like those they act only while this window
 * has the focus: every other key is the program's. */
static void draw_control(void)
{
    if (!g_control_open)
        return;
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 28, ImGui::GetFontSize() * 16), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Debug Control", &g_control_open))
    {
        char where[160];
        const bool running = sys_running();
        const bool stopped = running && dbg_is_stopped();
        if (!running)
            ImGui::Text("Exited with code %d", proc_get_exit_code()); /* no CPU to step/pause */
        else
        {
            dbgui_where(stopped ? dbg_stop_pc() : g_dbg.dbg.cur_op_pc, where, sizeof where);
            ImGui::Text("%s %s", stopped ? "Paused at" : "Running at", where);
        }

        const bool focus = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        g_step_keys = g_step_keys || focus;
        auto button = [&](const char *label, ImGuiKey key, const char *key_name, bool enabled) {
            ImGui::BeginDisabled(!enabled);
            bool hit = ImGui::Button(label);
            ImGui::SetItemTooltip("%s", key_name);
            ImGui::EndDisabled();
            return enabled && (hit || (focus && ImGui::IsKeyPressed(key, key != ImGuiKey_F5 && key != ImGuiKey_F6)));
        };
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

        ImGui::SeparatorText("Breakpoints");
        static char text[64];
        static char why[128];
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
        bool add = ImGui::InputTextWithHint("##at", "name or hex address", text, sizeof text,
                                            ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        add = ImGui::Button("Add") || add;
        if (add && text[0])
        {
            program_value_t value;
            char *end;
            unsigned long hex = std::strtoul(text[0] == '$' ? text + 1 : text, &end, 16);
            why[0] = 0;
            if (program_look_up(PROGRAM_ADDRESS, text, std::strlen(text), &value, why, sizeof why) &&
                value.address && !value.xram)
                dbg_add_breakpoint((uint16_t)value.value), text[0] = why[0] = 0;
            else if (!*end && hex <= 0xFFFF)
                dbg_add_breakpoint((uint16_t)hex), text[0] = why[0] = 0;
            else if (!why[0])
                std::snprintf(why, sizeof why, "'%s' is no address", text);
        }
        if (why[0])
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", why);

        static uint16_t at[256];
        int count = dbg_breakpoints(at, 256);
        if (count && ImGui::BeginTable("##breakpoints", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY))
        {
            ImGui::TableSetupColumn("where", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("remove", ImGuiTableColumnFlags_WidthFixed);
            for (int i = 0; i < count; i++)
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                dbgui_where(at[i], where, sizeof where);
                ImGui::TextUnformatted(where);
                ImGui::TableNextColumn();
                ImGui::PushID(i);
                if (ImGui::SmallButton("Remove"))
                    dbg_remove_breakpoint(at[i]);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
}

/* Third-party credits, the same text --credits prints. */
static void draw_credits(void)
{
    if (!g_credits_open)
        return;
    ImGui::SetNextWindowSize(ImVec2(620 * g_ui_scale, 420 * g_ui_scale), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Credits", &g_credits_open))
    {
        const float icon = 64.0f * g_ui_scale;
        ImGui::Image(g_credits_icon_texid, ImVec2(icon, icon));
        ImGui::SameLine();
        /* Title tracks the UI scale so it stays balanced with the (also scaled) icon. */
        ImGui::PushFont(nullptr, DBGUI_FONT_BASE * CREDITS_TITLE_SCALE);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (icon - ImGui::GetTextLineHeight()) * 0.5f);
        ImGui::TextUnformatted("RP6502-EMU");
        ImGui::PopFont();
        ImGui::TextUnformatted(version_string());
        ImGui::Spacing();
        dbgui_text_block("##credits", EMU_CREDITS);
    }
    ImGui::End();
}

/* The loaded ROM's "help" asset (UTF-8), word-wrapped. Re-read whenever a new ROM
 * loads (rom_generation) while the window is open, so dropping a ROM refreshes it;
 * the asset is the same one the monitor's HELP shows. */
static void draw_rom_help(void)
{
    static char help[32 * 1024];
    static bool have_help;
    static uint32_t seen_gen; /* ROM generation the cached text reflects */
    uint32_t gen = rom_generation();
    if (g_rom_help_open && gen != seen_gen)
    {
        have_help = rom_read_asset("help", help, sizeof help) >= 0;
        seen_gen = gen;
    }
    if (!g_rom_help_open)
        return;
    ImGui::SetNextWindowSize(ImVec2(560 * g_ui_scale, 480 * g_ui_scale), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("ROM Help", &g_rom_help_open))
    {
        dbgui_text_block("##help", have_help ? help : "This ROM has no help.");
    }
    ImGui::End();
}

/* Pin diagrams for the chip windows. ui_chip requires a named desc with pins. */
static const ui_chip_pin_t pins_6502[] = {
    {"D0", 0, W65C02_D0},
    {"D1", 1, W65C02_D1},
    {"D2", 2, W65C02_D2},
    {"D3", 3, W65C02_D3},
    {"D4", 4, W65C02_D4},
    {"D5", 5, W65C02_D5},
    {"D6", 6, W65C02_D6},
    {"D7", 7, W65C02_D7},
    {"RW", 9, W65C02_RW},
    {"SYNC", 10, W65C02_SYNC},
    {"RDY", 11, W65C02_RDY},
    {"IRQ", 12, W65C02_IRQ},
    {"NMI", 13, W65C02_NMI},
    {"RES", 14, W65C02_RES},
    {"A0", 16, W65C02_A0},
    {"A1", 17, W65C02_A1},
    {"A2", 18, W65C02_A2},
    {"A3", 19, W65C02_A3},
    {"A4", 20, W65C02_A4},
    {"A5", 21, W65C02_A5},
    {"A6", 22, W65C02_A6},
    {"A7", 23, W65C02_A7},
    {"A8", 24, W65C02_A8},
    {"A9", 25, W65C02_A9},
    {"A10", 26, W65C02_A10},
    {"A11", 27, W65C02_A11},
    {"A12", 28, W65C02_A12},
    {"A13", 29, W65C02_A13},
    {"A14", 30, W65C02_A14},
    {"A15", 31, W65C02_A15},
};

static const ui_chip_pin_t pins_6522[] = {
    {"D0", 0, M6522_D0},
    {"D1", 1, M6522_D1},
    {"D2", 2, M6522_D2},
    {"D3", 3, M6522_D3},
    {"D4", 4, M6522_D4},
    {"D5", 5, M6522_D5},
    {"D6", 6, M6522_D6},
    {"D7", 7, M6522_D7},
    {"RS0", 9, M6522_RS0},
    {"RS1", 10, M6522_RS1},
    {"RS2", 11, M6522_RS2},
    {"RS3", 12, M6522_RS3},
    {"RW", 14, M6522_RW},
    {"CS1", 15, M6522_CS1},
    {"CS2", 16, M6522_CS2},
    {"IRQ", 17, M6522_IRQ},
    {"PA0", 20, M6522_PA0},
    {"PA1", 21, M6522_PA1},
    {"PA2", 22, M6522_PA2},
    {"PA3", 23, M6522_PA3},
    {"PA4", 24, M6522_PA4},
    {"PA5", 25, M6522_PA5},
    {"PA6", 26, M6522_PA6},
    {"PA7", 27, M6522_PA7},
    {"PB0", 28, M6522_PB0},
    {"PB1", 29, M6522_PB1},
    {"PB2", 30, M6522_PB2},
    {"PB3", 31, M6522_PB3},
    {"PB4", 32, M6522_PB4},
    {"PB5", 33, M6522_PB5},
    {"PB6", 34, M6522_PB6},
    {"PB7", 35, M6522_PB7},
};

/* ---- Layout persistence: the config file is owned by ImGui's settings system.
 * Two custom ImGuiSettingsHandlers (registered in dbgui_init) ride in that ini:
 *   [Chips][<window title>]  IsOpen=1  — per-window open flags (chips ui_settings_t)
 *   [RP6502][PICO] + [Window][Manager] entry — ui_ini.h's elements
 * Window geometry rides in ImGui's built-in [Window] handler; the menu bar (below)
 * just toggles each window's open flag. ---- */
static ui_settings_t g_settings;

/* Collect every window's open flag into g_settings. The native windows (Debug
 * Control, Credits) have no chips struct, so they are added by title here. */
static void dbgui_collect_settings(void)
{
    ui_settings_init(&g_settings);
    ui_dbg_save_settings(&g_dbg, &g_settings);
    ui_w65c02_save_settings(&g_cpuwin, &g_settings);
    ui_m6522_save_settings(&g_viawin, &g_settings);
    ui_memedit_save_settings(&g_memedit, &g_settings);
    ui_memmap_save_settings(&g_memmap, &g_settings);
    ui_ria_save_settings(&g_ria, &g_settings);
    ui_dasm_save_settings(&g_dasm, &g_settings);
    ui_audio_save_settings(&g_audio, &g_settings);
    ui_settings_add(&g_settings, "Debug Control", g_control_open);
    ui_settings_add(&g_settings, "Disassembler", g_code_open);
    ui_settings_add(&g_settings, "Credits", g_credits_open);
    ui_settings_add(&g_settings, "ROM Help", g_rom_help_open);
}

/* A bit signature of every window's open flag, for cheap per-frame change
 * detection: toggling a window (menu item or its title-bar X) flips our own bool
 * and does NOT dirty ImGui's settings, so WantSaveIniSettings won't fire — we
 * watch the flags directly and persist the change ourselves. (<= 32 windows.) */
static unsigned dbgui_open_sig(void)
{
    dbgui_collect_settings();
    unsigned sig = 0;
    for (int i = 0; i < g_settings.num_slots; i++)
        sig = (sig << 1) | (g_settings.slots[i].open ? 1u : 0u);
    return sig;
}

/* [Chips] handler: per-window open flags (mirrors chips-test examples/common/ui.cc). */
static int g_chips_cur_slot = -1;
static void chips_ini_clear(ImGuiContext *, ImGuiSettingsHandler *) { ui_settings_init(&g_settings); }
static void *chips_ini_readopen(ImGuiContext *, ImGuiSettingsHandler *, const char *name)
{
    g_chips_cur_slot = ui_settings_add(&g_settings, name, false) ? g_settings.num_slots - 1 : -1;
    return (void *)&g_settings; /* any non-null: this section has lines to read */
}
static void chips_ini_readline(ImGuiContext *, ImGuiSettingsHandler *, void *, const char *line)
{
    int is_open = 0;
    if (g_chips_cur_slot >= 0 && std::sscanf(line, "IsOpen=%i", &is_open) == 1)
        g_settings.slots[g_chips_cur_slot].open = (is_open != 0);
}
static void chips_ini_applyall(ImGuiContext *, ImGuiSettingsHandler *)
{
    ui_dbg_load_settings(&g_dbg, &g_settings);
    ui_w65c02_load_settings(&g_cpuwin, &g_settings);
    ui_m6522_load_settings(&g_viawin, &g_settings);
    ui_memedit_load_settings(&g_memedit, &g_settings);
    ui_memmap_load_settings(&g_memmap, &g_settings);
    ui_ria_load_settings(&g_ria, &g_settings);
    ui_dasm_load_settings(&g_dasm, &g_settings);
    ui_audio_load_settings(&g_audio, &g_settings);
    g_control_open = ui_settings_isopen(&g_settings, "Debug Control");
    g_code_open = ui_settings_isopen(&g_settings, "Disassembler");
    g_credits_open = ui_settings_isopen(&g_settings, "Credits");
    g_rom_help_open = ui_settings_isopen(&g_settings, "ROM Help");
}
static void chips_ini_writeall(ImGuiContext *, ImGuiSettingsHandler *handler, ImGuiTextBuffer *buf)
{
    dbgui_collect_settings();
    for (int i = 0; i < g_settings.num_slots; i++)
    {
        buf->appendf("[%s][%s]\n", handler->TypeName, g_settings.slots[i].window_title.buf);
        if (g_settings.slots[i].open)
            buf->append("IsOpen=1\n");
        buf->append("\n");
    }
}

/* [RP6502UI][Look] handler: the Options menu's UI scale, theme and alphas. "Scale"
 * and "Font" are the section's older names, still read so an old dbgui.ini migrates. */
static void rp6502ui_ini_clear(ImGuiContext *, ImGuiSettingsHandler *) {}
static void *rp6502ui_ini_readopen(ImGuiContext *, ImGuiSettingsHandler *, const char *name)
{
    return (std::strcmp(name, "Look") == 0 || std::strcmp(name, "Scale") == 0 || std::strcmp(name, "Font") == 0)
               ? (void *)1
               : nullptr; /* non-null: read lines */
}
static void rp6502ui_ini_readline(ImGuiContext *, ImGuiSettingsHandler *, void *, const char *line)
{
    float f = 0.0f;
    int i = 0;
    if (std::sscanf(line, "Scale=%f", &f) == 1)
        dbgui_set_ui_scale(f); /* snaps to / ignores an out-of-set value */
    else if (std::sscanf(line, "Theme=%d", &i) == 1 && i >= 0 && i <= 2)
        g_theme = i;
    else if (std::sscanf(line, "Alpha=%f", &f) == 1 && f >= 0.1f && f <= 1.0f)
        g_alpha = f;
    else if (std::sscanf(line, "BgAlpha=%f", &f) == 1 && f >= 0.1f && f <= 1.0f)
        g_bg_alpha = f;
}
static void rp6502ui_ini_applyall(ImGuiContext *, ImGuiSettingsHandler *) { dbgui_apply_theme(); }
static void rp6502ui_ini_writeall(ImGuiContext *, ImGuiSettingsHandler *handler, ImGuiTextBuffer *buf)
{
    buf->appendf("[%s][Look]\nScale=%g\nTheme=%d\nAlpha=%g\n", handler->TypeName, g_ui_scale, g_theme, g_alpha);
    if (g_bg_alpha > 0.0f)
        buf->appendf("BgAlpha=%g\n", g_bg_alpha);
    buf->append("\n");
}

/* The [RP6502][PICO] block and the dummy [Window][Manager] entry ride in
 * ui_ini.h's elements. */
static ui_ini_t g_ini;

/* The last debug session's window size, wanted BEFORE the window opens (it goes
 * in sapp_desc; post-open resizes are unreliable under WSLg) — so before ImGui
 * exists. Rather than hand-parse the ini, load it through a throwaway ImGui
 * context: the built-in [Window] handler parses the Manager entry there, no
 * custom handler needed. False if absent or implausible. */
bool dbgui_window_size(int *w, int *h)
{
    if (!ImGui::GetCurrentContext())
    {
        ImGui::CreateContext();
        ImGui::GetIO().IniFilename = nullptr;
        dbgui_layout_load();
        bool have = ui_ini_window_size(w, h);
        ImGui::DestroyContext();
        return have;
    }
    return ui_ini_window_size(w, h);
}

/* Register the settings handlers; called once in dbgui_init, before the layout
 * load, so they fire during LoadIniSettingsFromMemory / SaveIniSettingsToMemory. */
static void dbgui_register_settings_handlers(void)
{
    ImGuiSettingsHandler chips_h;
    chips_h.TypeName = "Chips";
    chips_h.TypeHash = ImHashStr("Chips");
    chips_h.ClearAllFn = chips_ini_clear;
    chips_h.ReadOpenFn = chips_ini_readopen;
    chips_h.ReadLineFn = chips_ini_readline;
    chips_h.ApplyAllFn = chips_ini_applyall;
    chips_h.WriteAllFn = chips_ini_writeall;
    ImGui::AddSettingsHandler(&chips_h);

    ImGuiSettingsHandler ui_h;
    ui_h.TypeName = "RP6502UI";
    ui_h.TypeHash = ImHashStr("RP6502UI");
    ui_h.ClearAllFn = rp6502ui_ini_clear;
    ui_h.ReadOpenFn = rp6502ui_ini_readopen;
    ui_h.ReadLineFn = rp6502ui_ini_readline;
    ui_h.ApplyAllFn = rp6502ui_ini_applyall;
    ui_h.WriteAllFn = rp6502ui_ini_writeall;
    ImGui::AddSettingsHandler(&ui_h);

    ui_ini_register(&g_ini);
}

/* The two numbers on the menu bar, measured over half-second windows of wall
 * time: how many frames the machine ran a second, and what one cost. Held at
 * a breakpoint, both read zero. */
static void dbgui_pace(float *fps, float *ms)
{
    static uint64_t win_start_ns, win_machine_ns;
    static unsigned long win_frames;
    static float last_fps, last_ms;
    const uint64_t now = os_mono_ns();
    if (!win_start_ns)
    {
        win_start_ns = now;
        win_frames = vga_frame_count();
        win_machine_ns = run_machine_ns();
    }
    else if (now - win_start_ns >= 500000000ull)
    {
        const unsigned long frames = vga_frame_count() - win_frames;
        const uint64_t machine_ns = run_machine_ns() - win_machine_ns;
        last_fps = (float)((double)frames * 1e9 / (double)(now - win_start_ns));
        last_ms = frames ? (float)((double)machine_ns / 1e6 / (double)frames) : 0.0f;
        win_start_ns = now;
        win_frames += frames;
        win_machine_ns += machine_ns;
    }
    *fps = last_fps;
    *ms = last_ms;
}

/* The menu bar: each item toggles a window's open flag, so a window closed with
 * its title-bar X can always be brought back. */
static void dbgui_draw_menu(void)
{
    if (ImGui::BeginMainMenuBar())
    {
        /* Record the bar's drawn height so the window layer can reserve a strip
         * for it and lay the emulated canvas out below it (dbgui_menu_height). */
        g_menu_h = ImGui::GetWindowSize().y;
        if (ImGui::BeginMenu("File"))
        {
            /* Greyed out where the desktop has no dialog to show. */
            if (ImGui::MenuItem("Open ROM...", nullptr, false, prompt_can_open()))
                g_open_asked = true;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Hardware"))
        {
            ImGui::MenuItem("MOS 65C02 (CPU)", nullptr, &g_cpuwin.open);
            ImGui::MenuItem("MOS 65C22 (VIA)", nullptr, &g_viawin.open);
            ImGui::MenuItem("RP6502 (RIA)", nullptr, &g_ria.open);
            ImGui::MenuItem("Audio", nullptr, &g_audio.open);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Debug"))
        {
            ImGui::MenuItem("Debug Control", nullptr, &g_control_open);
            ImGui::Separator();
            ImGui::MenuItem("Disassembler", nullptr, &g_code_open);
            ImGui::MenuItem("Disassembly Browser", nullptr, &g_dasm.open);
            ImGui::MenuItem("Execution History", nullptr, &g_dbg.ui.history.open);
            ImGui::Separator();
            ImGui::MenuItem("Breakpoints", nullptr, &g_dbg.ui.breakpoints.open);
            ImGui::MenuItem("Stopwatch", nullptr, &g_dbg.ui.stopwatch.open);
            ImGui::Separator();
            ImGui::MenuItem("Memory", nullptr, &g_memedit.open);
            ImGui::MenuItem("Memory Heatmap", nullptr, &g_dbg.ui.heatmap.open);
            ImGui::MenuItem("Memory Segments", nullptr, &g_memmap.open);
            ImGui::EndMenu();
        }
        /* Our own Options (replaces vendor ui_util_options_menu, whose trailing
         * SameLine(width-120) fought the FPS readout): all display/appearance
         * settings as submenus, then the info windows. */
        if (ImGui::BeginMenu("Options"))
        {
            if (ImGui::BeginMenu("Window Scale"))
            {
                /* Size presets (the --scale values): a reset to a known size after a
                 * manual resize; docked panels deliberately don't factor in. The check
                 * marks the preset the window currently matches. */
                static const double scales[] = {0.5, 1.0, 1.5, 2.0, 2.5, 3.0, 4.0, 5.0};
                double cur = gfx_get_scale();
                for (double s : scales)
                {
                    char label[5];
                    std::snprintf(label, sizeof label, "%.1fx", s);
                    if (ImGui::MenuItem(label, nullptr, cur > s - 0.01 && cur < s + 0.01))
                        gfx_set_scale(s);
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("UI Scale"))
            {
                for (auto &e : DBGUI_UI_SCALES)
                    if (ImGui::MenuItem(e.label, nullptr, g_ui_scale == e.scale) && dbgui_set_ui_scale(e.scale))
                        ImGui::MarkIniSettingsDirty();
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Theme"))
            {
                static const char *const themes[] = {"Dark", "Light", "Classic"};
                for (int i = 0; i < 3; i++)
                    if (ImGui::MenuItem(themes[i], nullptr, g_theme == i))
                    {
                        g_theme = i;
                        dbgui_apply_theme();
                        ImGui::MarkIniSettingsDirty();
                    }
                ImGui::EndMenu();
            }
            /* The sliders act as they move, and are saved when let go. */
            float bg = ImGui::GetStyle().Colors[ImGuiCol_WindowBg].w;
            if (ImGui::SliderFloat("UI Alpha", &g_alpha, 0.1f, 1.0f))
                dbgui_apply_theme();
            if (ImGui::IsItemDeactivatedAfterEdit())
                ImGui::MarkIniSettingsDirty();
            if (ImGui::SliderFloat("BG Alpha", &bg, 0.1f, 1.0f))
            {
                g_bg_alpha = bg;
                dbgui_apply_theme();
            }
            if (ImGui::IsItemDeactivatedAfterEdit())
                ImGui::MarkIniSettingsDirty();
            /* sokol's own windows of what the desktop gives the emulator. */
            if (ImGui::BeginMenu("Host"))
            {
                sappimgui_draw_hud_menu_item("Frame Timing");
                sappimgui_draw_event_menu_item("Events");
                sappimgui_draw_publicstate_menu_item("Window");
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem("Fullscreen", nullptr, sapp_is_fullscreen()))
                sapp_toggle_fullscreen();
            ImGui::Separator();
            ImGui::MenuItem("ROM Help", nullptr, &g_rom_help_open);
            ImGui::MenuItem("Credits", nullptr, &g_credits_open);
            ImGui::EndMenu();
        }
        /* Right-aligned, held a few pixels off the window edge: "1.4 ms  60.0 FPS". */
        float fps, ms;
        dbgui_pace(&fps, &ms);
        char stats[24];
        std::snprintf(stats, sizeof stats, "%.1f ms  %.1f FPS", ms, fps);
        float pad = ImGui::GetStyle().ItemSpacing.x + ImGui::GetFontSize() * 0.5f;
        float at = ImGui::GetWindowWidth() - ImGui::CalcTextSize(stats).x - pad;
        if (at > ImGui::GetCursorPosX()) /* not over the menus of a narrow window */
        {
            ImGui::SameLine(at);
            ImGui::TextUnformatted(stats);
        }
        ImGui::EndMainMenuBar();
    }
}

/* The memory map: the sections in no region, a layer for each region of
 * sections, then one for each region where overlays take turns, with the one that is loaded lit. ui_memmap holds
 * UI_MEMMAP_MAX_REGIONS bands a layer, so a program with more sections gets
 * another layer. */
static unsigned g_memmap_gen = (unsigned)-1; /* force the first build */
static void dbgui_build_memmap(void)
{
    static std::vector<dwarf_section_t> sections;
    ui_memmap_reset(&g_memmap);
    g_memmap_gen = program_generation();
    sections.resize(256);
    sections.resize((size_t)dwarf_line_sections(program_lines(), sections.data(), (int)sections.size()));
    /* What is in no region, then each region that holds segments. */
    std::vector<const char *> rows{nullptr};
    for (const dwarf_section_t &s : sections)
        if (s.overlay == OVERLAY_NONE && s.region &&
            std::none_of(rows.begin(), rows.end(), [&](const char *r) { return r && !strcmp(r, s.region); }))
            rows.push_back(s.region);
    int bands;
    for (const char *row : rows)
    {
        bands = UI_MEMMAP_MAX_REGIONS;
        for (const dwarf_section_t &s : sections)
        {
            if (s.overlay != OVERLAY_NONE || (row && s.region ? strcmp(row, s.region) != 0 : row != s.region))
                continue;
            if (bands == UI_MEMMAP_MAX_REGIONS)
            {
                if (g_memmap.num_layers == UI_MEMMAP_MAX_LAYERS)
                    return;
                ui_memmap_layer(&g_memmap, row ? row : "(anonymous)");
                bands = 0;
            }
            ui_memmap_region(&g_memmap, s.name, s.addr, (int)std::min(s.size, (uint32_t)0x10000), true);
            bands++;
        }
    }
    const overlays_t *ov = program_overlays();
    for (int i = 0; i < ov->count; i++)
    {
        bool first = !ov->at[i].xram;
        for (int j = 0; j < i; j++)
            first = first && strcmp(ov->at[j].region, ov->at[i].region);
        if (!first || g_memmap.num_layers == UI_MEMMAP_MAX_LAYERS)
            continue;
        ui_memmap_layer(&g_memmap, ov->at[i].region);
        /* A band covers those before it, so the loaded one comes last. */
        bands = 0;
        for (int pass = 0; pass < 2; pass++)
            for (int j = i; j < ov->count && bands < UI_MEMMAP_MAX_REGIONS - 1 + pass; j++)
            {
                if (ov->at[j].loaded != (pass == 1) || strcmp(ov->at[j].region, ov->at[i].region))
                    continue;
                uint32_t low = 0x10000, high = 0;
                for (const dwarf_section_t &s : sections)
                    if (s.overlay == j)
                    {
                        low = std::min(low, (uint32_t)s.addr);
                        high = std::max(high, s.addr + s.size);
                    }
                if (low >= high)
                    continue;
                ui_memmap_region(&g_memmap, ov->at[j].name, (uint16_t)low, (int)(high - low), pass == 1);
                bands++;
            }
    }
}

/* What is loaded changes while the program runs. A look compares every overlay
 * with memory, so it is a few times a second, and only for an open window. */
static void dbgui_follow_memmap(void)
{
    static int wait;
    if (g_memmap.open && program_overlays()->count && !wait--)
    {
        wait = 15;
        program_look();
        dbgui_build_memmap();
    }
    if (program_generation() != g_memmap_gen)
        dbgui_build_memmap();
}

void dbgui_init(float display_scale)
{
    if (g_inited)
        return;
    /* Leave the pixel formats at 0: sokol-gfx then defaults them to the same
     * swapchain formats the canvas pipelines use, so the ImGui pipeline matches
     * in the final (swapchain) pass. (Setting them explicitly mismatched.) */
    simgui_desc_t sd{};
    sd.no_default_font = true; /* we add the bitmap default ourselves */
    sd.disable_set_mouse_cursor = true; /* the input layer's update_cursor is the sole
                                         * cursor writer; a second per-frame setter
                                         * double-applies and flickers on X11/WSLg */
    simgui_setup(&sd);
    sappimgui_setup();
    /* The debugger's windows are built under the machine's lock, which no call
     * to the desktop's clipboard may be made under: the OS may keep one
     * waiting on another program. A copy goes where the machine's do, to be
     * handed over after the lock (app.c), so the two keep their order, and a
     * paste reads the text dbgui_clipboard_read took before the lock. */
    ImGuiPlatformIO &pio = ImGui::GetPlatformIO();
    pio.Platform_SetClipboardTextFn = [](ImGuiContext *, const char *text) { host_clipboard_set(text); };
    pio.Platform_GetClipboardTextFn = [](ImGuiContext *) -> const char * {
        return g_clipboard_in.c_str();
    };
    /* Snapshot the unscaled style so dbgui_apply_ui_scale can re-derive scaled metrics
     * from a pristine base (before the layout load below, which may set the scale). */
    g_style_base = ImGui::GetStyle();
    g_style_base_valid = true;
    /* The UI scale starts from the display's, and a scale saved in the layout,
     * loaded below, takes its place. The bitmap font is sharp only at whole
     * multiples, so the choice is 1.0x or 2.0x. Halfway between them, as a
     * ratio, is a scale of 1.41, and 1.5 is the first scale an OS offers past
     * that, so from there 2.0x is the closer of the two. */
    g_ui_scale = display_scale >= 1.5f ? 2.0f : 1.0f;
    dbgui_apply_ui_scale();
    /* ProggyClean, 13 px at 1.0x. dbgui_new_frame sizes it from the UI scale
     * each frame, and app_frame renders the overlay at a dpi_scale of 1.0, so
     * at a whole-multiple UI scale each glyph texel lands on one framebuffer
     * pixel. */
    g_font_bitmap = ImGui::GetIO().Fonts->AddFontDefaultBitmap();
    g_font_vector = ImGui::GetIO().Fonts->AddFontDefaultVector();

    /* Static icon for the Credits masthead: pixels at creation, unlike the
     * ui_dbg heatmap in tex_create, which is written again each update. */
    const sapp_image_desc &ico = icon_desc()->images[2]; /* 64x64 */
    sg_image_desc iid{};
    iid.width = ico.width;
    iid.height = ico.height;
    iid.pixel_format = SG_PIXELFORMAT_RGBA8;
    iid.data.ptr = ico.pixels.ptr;
    iid.data.size = ico.pixels.size;
    g_credits_icon_img = sg_make_image(&iid);
    sg_view_desc ivd{};
    ivd.texture.image = g_credits_icon_img;
    g_credits_icon_view = sg_make_view(&ivd);
    g_credits_icon_texid = simgui_imtextureid(g_credits_icon_view);

    /* Docking only; no multi-viewports (sokol_app is single-window). */
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    /* We drive load/save to our own config path (dbgui_layout.cc), so disable
     * ImGui's automatic ini file I/O. The custom Chips/RP6502 settings handlers
     * still ride inside the ImGui-format file via Load/SaveIniSettingsToMemory. */
    ImGui::GetIO().IniFilename = nullptr;
    dbgui_register_settings_handlers();

    w65c02_t *cpu = (w65c02_t *)cpu_chip();
    m6522_t *via = (m6522_t *)via_chip();

    uint32_t freq = (uint32_t)phi2_get_khz_run() * 1000u;
    if (freq == 0)
        freq = 8000000u;

    ui_dbg_desc_t dd{};
    dd.title = "Disassembler (chips)"; /* its own window is not offered: code.cc is the Disassembler */
    dd.w65c02 = cpu;
    dd.freq_hz = freq;
    dd.frame_ticks = freq / VGA_HZ;
    dd.scanline_ticks = dd.frame_ticks / VGA_SCANLINES;
    if (dd.scanline_ticks == 0)
        dd.scanline_ticks = 1;
    dd.read_cb = mem_read;
    dd.read_layer = 0;
    dd.texture_cbs.create_cb = tex_create;
    dd.texture_cbs.update_cb = tex_update;
    dd.texture_cbs.destroy_cb = tex_destroy;
    dd.x = 10;
    dd.y = 30;
    dd.open = false;
    /* Hotkeys must be named ImGuiKey_* values (legacy 0..511 indices assert in
     * modern ImGui). These drive ui_dbg's own toolbar shortcuts. */
    dd.keys.cont = {ImGuiKey_F5, "F5"};
    dd.keys.stop = {ImGuiKey_F6, "F6"};
    dd.keys.step_over = {ImGuiKey_F10, "F10"};
    dd.keys.step_into = {ImGuiKey_F11, "F11"};
    dd.keys.step_tick = {ImGuiKey_F8, "F8"};
    dd.keys.toggle_breakpoint = {ImGuiKey_F9, "F9"};
    ui_dbg_init(&g_dbg, &dd);
    /* We own stepping/breakpoints via dbg.c; tell ui_dbg an external debugger is
     * in control so it doesn't steal window focus on every stop. */
    ui_dbg_external_debugger_connected(&g_dbg);

    ui_w65c02_desc_t cd{};
    cd.title = "MOS 65C02 (CPU)";
    cd.cpu = cpu;
    cd.x = 10;
    cd.y = 360;
    cd.open = false;
    UI_CHIP_INIT_DESC(&cd.chip_desc, "6502", 32, pins_6502);
    ui_w65c02_init(&g_cpuwin, &cd);

    ui_m6522_desc_t vd{};
    vd.title = "MOS 65C22 (VIA)";
    vd.via = via;
    vd.regs_base = VIA_MMAP_LO;
    vd.x = 420;
    vd.y = 360;
    vd.open = false;
    UI_CHIP_INIT_DESC(&vd.chip_desc, "6522", 40, pins_6522);
    ui_m6522_init(&g_viawin, &vd);

    ui_ria_desc_t rd{};
    rd.title = "RP6502 (RIA)";
    rd.x = 860;
    rd.y = 30;
    ui_ria_init(&g_ria, &rd);

    /* Memory editor: three layers (the 6502 space, the XRAM bank, and the RIA
     * xstack). The layer names carry the system address ranges, since the editor
     * itself addresses each layer 0..max_addr-1 (its read/write callbacks are
     * 16-bit). */
    ui_memedit_desc_t med{};
    med.title = "Memory";
    med.layers[0] = "RAM";
    med.layers[1] = "XRAM";
    med.layers[2] = "XSTACK";
    med.read_cb = memedit_read;
    med.write_cb = memedit_write;
    med.max_addr = 0x10000;
    med.x = 430;
    med.y = 30;
    med.h = 200;
    med.open = false;
    ui_memedit_init(&g_memedit, &med);

    /* Memory Segments: the sections of the program and its overlays, one band each,
     * from program.h. dbgui_build_memmap fills it; dbgui_draw rebuilds it
     * when another program is there, or another overlay. */
    ui_memmap_desc_t mmd{};
    mmd.title = "Memory Segments";
    mmd.x = 430;
    mmd.y = 250;
    mmd.open = false;
    ui_memmap_init(&g_memmap, &mmd);
    dbgui_build_memmap();

    /* Free-browsing disassembler, decoupled from the CPU PC (the Disassembler
     * window follows execution; this one navigates anywhere, following jumps). */
    ui_dasm_desc_t dsd{};
    dsd.title = "Disassembly Browser";
    dsd.layers[0] = "RAM";
    dsd.cpu_type = UI_DASM_CPUTYPE_W65C02;
    dsd.start_addr = 0x0200; /* the RP6502 program org */
    dsd.read_cb = mem_read;
    dsd.x = 620;
    dsd.y = 30;
    dsd.open = false;
    ui_dasm_init(&g_dasm, &dsd);

    /* Waveform of the produced audio (aud.c's mono viz tap). */
    ui_audio_desc_t ad{};
    ad.title = "Audio";
    ad.sample_buffer = g_audio_samples;
    ad.num_samples = AUD_VIZ_SAMPLES;
    ad.x = 620;
    ad.y = 480;
    ad.open = false;
    ui_audio_init(&g_audio, &ad);

    /* Restore geometry + open flags from the config file (ImGui settings + our
     * Chips/RP6502 handlers). After all windows are initialized, so ApplyAll can
     * push the loaded open flags into them. */
    dbgui_layout_load();
    g_inited = true;

    /* Drive ui_dbg's view from the bus's cycle loop, core/wdc/bus.c (heatmap/history/PC). */
    cpu_dbg_cycle_cb = dbgui_tick;
}

void dbgui_discard(void)
{
    if (!g_inited)
        return;
    cpu_dbg_cycle_cb = nullptr; /* stop feeding ui_dbg before it is destroyed */
    dbgui_layout_save();        /* final flush of geometry + open flags */
    ui_audio_discard(&g_audio);
    ui_dasm_discard(&g_dasm);
    ui_memmap_discard(&g_memmap);
    ui_memedit_discard(&g_memedit);
    ui_ria_discard(&g_ria);
    ui_m6522_discard(&g_viawin);
    ui_w65c02_discard(&g_cpuwin);
    ui_dbg_discard(&g_dbg);
    sg_destroy_view(g_credits_icon_view);
    sg_destroy_image(g_credits_icon_img);
    sappimgui_shutdown();
    simgui_shutdown();
    g_inited = false;
}

void dbgui_new_frame(int width, int height, double delta_time, float dpi_scale)
{
    /* Set before simgui_new_frame: ImGui::NewFrame latches style.FontSizeBase for
     * the whole frame (UpdateFontsNewFrame), so this applies without a frame lag. */
    ImGui::GetStyle().FontSizeBase = DBGUI_FONT_BASE;
    ImGui::GetStyle().FontScaleMain = g_ui_scale;
    ImGui::GetIO().FontDefault = g_ui_scale == floorf(g_ui_scale) ? g_font_bitmap : g_font_vector;
    simgui_frame_desc_t fd{};
    fd.width = width;
    fd.height = height;
    fd.delta_time = delta_time;
    fd.dpi_scale = dpi_scale;
    simgui_new_frame(&fd);
    sappimgui_track_frame();
}

/* Does ui_dbg's breakpoint list hold an execution breakpoint at addr? */
static bool ui_has_exec_bp(uint16_t addr)
{
    for (int i = 0; i < g_dbg.dbg.num_breakpoints; i++)
        if (g_dbg.dbg.breakpoints[i].type == UI_DBG_BREAKTYPE_EXEC &&
            g_dbg.dbg.breakpoints[i].addr == addr)
            return true;
    return false;
}

/* Does ui_dbg's list hold an ENABLED execution breakpoint at addr? Only enabled
 * ones are armed in dbg.c; a disabled one lives in ui_dbg's list alone. */
static bool ui_has_enabled_exec_bp(uint16_t addr)
{
    for (int i = 0; i < g_dbg.dbg.num_breakpoints; i++)
        if (g_dbg.dbg.breakpoints[i].type == UI_DBG_BREAKTYPE_EXEC &&
            g_dbg.dbg.breakpoints[i].enabled &&
            g_dbg.dbg.breakpoints[i].addr == addr)
            return true;
    return false;
}

/* Delete-breakpoint fix, kept out of the vendored ui_dbg.h: its "Delete?" modal
 * deletes breakpoints[delete_breakpoint_index], but the per-frame mirror below
 * reshuffles that list, so a click-frame index is stale by the time the user
 * confirms. Track the target by identity (addr+type) and re-point the index each
 * frame the modal is open (see the two blocks around ui_dbg_draw). */
static bool g_del_bp_pending;
static uint16_t g_del_bp_addr;
static int g_del_bp_type;
static int g_del_bp_prev_index = -1; /* ui_dbg_init sets delete_breakpoint_index to -1 */

/* Dockspace central-node rect in framebuffer pixels, refreshed each dbgui_draw and
 * read by the window layer to size the emulated canvas (see dbgui_canvas_rect). */
static int g_canvas_x, g_canvas_y, g_canvas_w, g_canvas_h;
static bool g_canvas_valid;

bool dbgui_canvas_rect(int *x, int *y, int *w, int *h)
{
    if (!g_canvas_valid)
        return false;
    *x = g_canvas_x;
    *y = g_canvas_y;
    *w = g_canvas_w;
    *h = g_canvas_h;
    return true;
}

bool dbgui_wants_mouse(void)
{
    return ImGui::GetIO().WantCaptureMouse;
}

/* The cursor ImGui wants this frame, mapped to a sapp_mouse_cursor (ARROW when it
 * has no preference). simgui's own cursor control is disabled, so the input layer's
 * update_cursor applies this over a debugger panel — keeping the resize/text/hand
 * cursors without a second per-frame setter fighting the tablet crosshair. */
int dbgui_mouse_cursor(void)
{
    switch (ImGui::GetMouseCursor())
    {
    case ImGuiMouseCursor_TextInput: return SAPP_MOUSECURSOR_IBEAM;
    case ImGuiMouseCursor_ResizeAll: return SAPP_MOUSECURSOR_RESIZE_ALL;
    case ImGuiMouseCursor_ResizeNS: return SAPP_MOUSECURSOR_RESIZE_NS;
    case ImGuiMouseCursor_ResizeEW: return SAPP_MOUSECURSOR_RESIZE_EW;
    case ImGuiMouseCursor_ResizeNESW: return SAPP_MOUSECURSOR_RESIZE_NESW;
    case ImGuiMouseCursor_ResizeNWSE: return SAPP_MOUSECURSOR_RESIZE_NWSE;
    case ImGuiMouseCursor_Hand: return SAPP_MOUSECURSOR_POINTING_HAND;
    case ImGuiMouseCursor_NotAllowed: return SAPP_MOUSECURSOR_NOT_ALLOWED;
    default: return SAPP_MOUSECURSOR_ARROW;
    }
}

void dbgui_draw(void)
{
    /* Persist layout changes. ImGui sets WantSaveIniSettings (after its timer) for
     * geometry moves/resizes; window open-flags don't dirty ImGui's settings, so we
     * watch them with a cheap signature and flush on any change too. The signature
     * reflects the previous frame's final state (toggles happen mid-draw), so a
     * change saves on the next frame — independent of the exit path. */
    static unsigned dbgui_last_open_sig;
    static bool dbgui_open_sig_primed;
    unsigned open_sig = dbgui_open_sig();
    if (!dbgui_open_sig_primed)
    {
        dbgui_last_open_sig = open_sig;
        dbgui_open_sig_primed = true;
    }
    if (ImGui::GetIO().WantSaveIniSettings || open_sig != dbgui_last_open_sig)
    {
        dbgui_layout_save();
        ImGui::GetIO().WantSaveIniSettings = false;
        dbgui_last_open_sig = open_sig;
    }

    /* Reflect dbg.c's run state into ui_dbg so its toolbar + disassembly show the
     * stop. (ui_dbg may also flip its own 'stopped' when ui_dbg_tick traps on a
     * mirrored breakpoint; this keeps the two in agreement either way.) */
    const bool stopped = dbg_is_stopped();
    if (stopped != ui_dbg_stopped(&g_dbg))
    {
        if (stopped)
            ui_dbg_break(&g_dbg);
        else
            ui_dbg_continue(&g_dbg, false);
    }

    /* ui_dbg_tick (driven from core/wdc/bus.c every cycle) maintains the PC highlight while
     * the CPU runs. When stopped, pin it to dbg.c's authoritative stop PC (also
     * covers dbg_note_stop, which is not produced by a tick) and scroll to it on
     * entry to the stop; while running, ui_dbg's own draw keeps the PC in view. */
    static bool prev_stopped;
    if (stopped)
    {
        g_dbg.dbg.cur_op_pc = dbg_stop_pc();
        if (!prev_stopped)
            g_dbg.ui.request_scroll = true;
    }
    prev_stopped = stopped;

    /* Refresh the memory-map segments if the DAP launch loaded a new program. */
    dbgui_follow_memmap();

    dbgui_draw_menu();
    /* Host dockspace over the main viewport; PassthruCentralNode leaves the empty
     * center transparent so the emulated canvas shows through it. The window layer
     * sizes the canvas to that central node, so docked panels take space beside the
     * screen rather than over it. */
    ImGuiID dockspace_id = ImGui::DockSpaceOverViewport(
        0, ImGui::GetMainViewport(),
        ImGuiDockNodeFlags_PassthruCentralNode | ImGuiDockNodeFlags_NoDockingOverCentralNode);
    if (const ImGuiDockNode *central = ImGui::DockBuilderGetCentralNode(dockspace_id))
    {
        const float s = ImGui::GetIO().DisplayFramebufferScale.x; /* points -> fb px */
        g_canvas_x = (int)(central->Pos.x * s);
        g_canvas_y = (int)(central->Pos.y * s);
        g_canvas_w = (int)(central->Size.x * s);
        g_canvas_h = (int)(central->Size.y * s);
        g_canvas_valid = true;
    }
    else
        g_canvas_valid = false;
    /* The step keys are the debugger's while one of the two windows that act on
     * them has the focus, and the program's otherwise. */
    code_draw("Disassembler", &g_code_open);
    g_step_keys = code_focused();
    sappimgui_draw();
    draw_control();
    draw_credits();
    draw_rom_help();
    ui_ria_draw(&g_ria);

    /* dbg.c is the authoritative run/stop engine + EXEC breakpoint store (shared
     * with the DAP adapter); ui_dbg's gutter/toolbar/hotkeys are a front-end
     * bridged to it. The non-EXEC types (Byte/Word/IRQ/NMI) live only in ui_dbg's
     * list: its tick engine evaluates them and dbgui_tick bridges a trap into a
     * dbg.c stop. Mirror dbg.c's breakpoints into ui_dbg's list so the disassembly
     * gutter shows them (and remember the set), let ui_dbg draw — during which the
     * user may toggle a gutter dot, press F9, or click a toolbar button — then
     * push the resulting EXEC deltas back to dbg.c after the draw. ui_dbg's list
     * is fixed at UI_DBG_MAX_BREAKPOINTS; mirror only the breakpoints in the
     * displayed disassembly window (line_array) so every visible dot shows even
     * when dbg.c holds more than that across the 64K space. */
    uint16_t before[UI_DBG_MAX_BREAKPOINTS];
    int n_before = 0;
    /* Drop last frame's ENABLED-EXEC mirror (rebuilt from dbg.c below), but keep
     * the user's non-EXEC entries AND any user-disabled EXEC entries — dbg.c only
     * holds armed (enabled) addresses, so a disabled EXEC bp exists only here and
     * must survive the wipe or the user's disable is reverted every frame. */
    int keep = 0;
    for (int i = 0; i < g_dbg.dbg.num_breakpoints; i++)
        if (g_dbg.dbg.breakpoints[i].type != UI_DBG_BREAKTYPE_EXEC ||
            !g_dbg.dbg.breakpoints[i].enabled)
            g_dbg.dbg.breakpoints[keep++] = g_dbg.dbg.breakpoints[i];
    g_dbg.dbg.num_breakpoints = keep;
    for (int li = 0; li < UI_DBG_NUM_LINES && g_dbg.dbg.num_breakpoints < UI_DBG_MAX_BREAKPOINTS; li++)
    {
        uint16_t a = g_dbg.ui.line_array[li].addr;
        if (dbg_has_breakpoint(a) && !ui_has_exec_bp(a)) /* line_array repeats addr in the backtrace half */
        {
            before[n_before++] = a;
            ui_dbg_add_breakpoint(&g_dbg, a);
        }
    }

    /* The mirror just rebuilt breakpoints[]; re-resolve a pending delete's row
     * index from its captured identity. A vanished target -> -1, so upstream's
     * `index >= 0` guard closes the modal without deleting (fail-safe). */
    if (g_del_bp_pending)
    {
        int idx = -1;
        for (int i = 0; i < g_dbg.dbg.num_breakpoints; i++)
            if (g_dbg.dbg.breakpoints[i].addr == g_del_bp_addr &&
                g_dbg.dbg.breakpoints[i].type == g_del_bp_type)
            {
                idx = i;
                break;
            }
        g_dbg.dbg.delete_breakpoint_index = idx;
    }

    /* ui_dbg's own toolbar (Continue/Over/Into/Tick/Break) and hotkeys
     * (F5/F10/F11/F8/F6) record their action in ui_dbg's state; translate it into
     * dbg.c after the draw. dbg_step is a no-op unless stopped, so a stray step is
     * harmless. */
    bool ui_was_stopped = ui_dbg_stopped(&g_dbg);
    ui_dbg_draw(&g_dbg);
    /* Snapshot the delete target's identity on the frame the modal opens (index
     * went -1 -> >=0; no mirror ran between the click and here, so the row is
     * exact), and clear when it closes (index back to -1). */
    {
        int cur = g_dbg.dbg.delete_breakpoint_index;
        if (cur >= 0 && g_del_bp_prev_index < 0 && cur < g_dbg.dbg.num_breakpoints)
        {
            g_del_bp_addr = g_dbg.dbg.breakpoints[cur].addr;
            g_del_bp_type = g_dbg.dbg.breakpoints[cur].type;
            g_del_bp_pending = true;
        }
        if (cur < 0)
            g_del_bp_pending = false;
        g_del_bp_prev_index = cur;
    }
    if (g_dbg.dbg.step_mode == UI_DBG_STEPMODE_OVER)
        dbg_step(DBG_STEP_LINE_OVER);
    else if (g_dbg.dbg.step_mode != UI_DBG_STEPMODE_NONE) /* INTO / TICK -> one instruction */
        dbg_step(DBG_STEP_INSTR);
    else if (ui_was_stopped && !ui_dbg_stopped(&g_dbg))
        dbg_continue(); /* Continue button / F5 */
    else if (!ui_was_stopped && ui_dbg_stopped(&g_dbg))
        dbg_request_pause();                    /* Break button / F6 */
    g_dbg.dbg.step_mode = UI_DBG_STEPMODE_NONE; /* consumed; ui_dbg's own stepper stays idle */

    /* Breakpoint edits the user just made in ui_dbg -> dbg.c: a removed gutter dot
     * was in 'before' but is gone now; an added one is an exec bp dbg.c still lacks.
     * dbg.c is unchanged since the mirror above (only ui_dbg's list moved), so the
     * deltas are exactly the user's edits (Debug Control / DAP edits already landed
     * in dbg.c and were mirrored in). */
    for (int i = 0; i < n_before; i++)
        if (!ui_has_enabled_exec_bp(before[i])) /* removed OR disabled -> disarm in dbg.c */
            dbg_remove_breakpoint(before[i]);
    for (int i = 0; i < g_dbg.dbg.num_breakpoints; i++)
    {
        const ui_dbg_breakpoint_t *bp = &g_dbg.dbg.breakpoints[i];
        if (bp->type == UI_DBG_BREAKTYPE_EXEC && bp->enabled && !dbg_has_breakpoint(bp->addr))
            dbg_add_breakpoint(bp->addr);
    }

    ui_w65c02_draw(&g_cpuwin);
    ui_m6522_draw(&g_viawin);
    /* The hex editor shares one max_addr across all layers; scope each: XSTACK
     * (layer 2) to its 512 bytes, RAM (layer 0) to $0000-$FFEF, else XRAM's full
     * 64KB bank. CurLayer was chosen last frame and also keys the read/write
     * callbacks, so the window size and the layer's data switch together. */
    g_memedit.max_addr = (g_memedit.ed->CurLayer == 2)   ? XSTACK_SIZE
                         : (g_memedit.ed->CurLayer == 0) ? 0xFFF0 /* RAM: $0000-$FFEF */
                                                         : 0x10000;
    ui_memedit_draw(&g_memedit);
    ui_memmap_draw(&g_memmap);
    ui_dasm_draw(&g_dasm);
    ui_audio_draw(&g_audio, g_audio.open ? aud_viz_take(g_audio_samples) : 0);
}

bool dbgui_open_asked(void)
{
    const bool asked = g_open_asked;
    g_open_asked = false;
    return asked;
}

void dbgui_flush(void) { simgui_flush(); }
void dbgui_render(void) { simgui_draw(); }

/* Per-cycle view update. This is the chips-native way to keep the disassembly
 * view honest: ui_dbg_tick records
 * the execution heatmap (which the disassembler back-scans to find instruction
 * boundaries), the history, and cur_op_pc. It also runs ui_dbg's OWN breakpoint
 * engine — the only evaluator of the non-EXEC types (Byte/Word at each opcode
 * fetch, IRQ/NMI on a rising pin edge). A trap files a break request that dbg.c
 * honors at the next W65C02_SYNC, so dbg.c stays the one stop authority; an
 * op-level trap lands on the very instruction that tripped it because this runs
 * before bus.c's dbg_at_instruction on the same cycle. We never set ui_dbg's
 * step_mode, so it never self-steps. */
void dbgui_tick(uint64_t pins)
{
    if (!g_inited)
        return;
    ui_dbg_tick(&g_dbg, pins);
    code_tick(pins);
    /* Only ui_dbg's own kinds of breakpoint stop here: memory, IRQ and NMI.
     * The EXEC ones in its list are dbg.c's, mirrored for the gutter, and dbg.c
     * stops on them itself, past a DAP client's condition, hit count or
     * logpoint, which a stop requested here would skip. */
    const int i = g_dbg.dbg.last_trap_id - UI_DBG_BP_BASE_TRAPID;
    if (i >= 0 && i < g_dbg.dbg.num_breakpoints &&
        g_dbg.dbg.breakpoints[i].type != UI_DBG_BREAKTYPE_EXEC)
        dbg_request_break();
}

/* Height (in ImGui points) of the main menu bar this overlay draws across the
 * top of the window, captured during dbgui_draw. The window layer reserves this
 * strip (already framebuffer pixels, since app_frame gives the overlay a
 * dpi_scale of 1.0) so the menu no longer covers the emulated canvas. 0 until
 * the first dbgui_draw runs. */
float dbgui_menu_height(void) { return g_inited ? g_menu_h : 0.0f; }

/* Pre-first-frame estimate of the menu-bar height, so the window can open tall
 * enough for the bar before any frame has measured it. ProggyClean is 13 px at
 * 1.0x, and the bar is FontSize + FramePadding.y*2 (3*2) = 19 there, measured
 * to the pixel on the actual UI; the UI scale multiplies both. The window is
 * sized in sokol's logical units before the display's scale is known, and the
 * bar is 19 * ui_scale / dpi_scale of them. That is 19 on a display at 1x or
 * 2x with the UI scale dbgui_init seeds, and a few off at other display scales
 * or when a saved scale differs from the seed, as an older layout's 1.0x does
 * with --scale on a 2x display.
 * dbgui_menu_height takes over once the bar is drawn. */
float dbgui_menu_bar_estimate(void) { return 19.0f; }

void dbgui_clipboard_read(const void *evp)
{
    const sapp_event *e = (const sapp_event *)evp;
    /* ImGui's paste keys: Ctrl+V, Cmd+V and Shift+Insert. */
    const bool paste = e->type == SAPP_EVENTTYPE_CLIPBOARD_PASTED ||
                       (e->type == SAPP_EVENTTYPE_KEY_DOWN &&
                        ((e->key_code == SAPP_KEYCODE_V &&
                          (e->modifiers & (SAPP_MODIFIER_CTRL | SAPP_MODIFIER_SUPER))) ||
                         (e->key_code == SAPP_KEYCODE_INSERT && (e->modifiers & SAPP_MODIFIER_SHIFT))));
    if (paste && ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput)
        g_clipboard_in = sapp_get_clipboard_string();
}

bool dbgui_handle_event(const void *evp)
{
    const sapp_event *e = (const sapp_event *)evp;
    simgui_handle_event(e);
    sappimgui_track_event(e);
    ImGuiIO &io = ImGui::GetIO();
    switch (e->type)
    {
    case SAPP_EVENTTYPE_KEY_DOWN:
    case SAPP_EVENTTYPE_KEY_UP:
        if (g_step_keys)
            switch (e->key_code)
            {
            case SAPP_KEYCODE_F5: case SAPP_KEYCODE_F6: case SAPP_KEYCODE_F8:
            case SAPP_KEYCODE_F9: case SAPP_KEYCODE_F10: case SAPP_KEYCODE_F11:
                return true;
            default:
                break;
            }
        return io.WantCaptureKeyboard;
    case SAPP_EVENTTYPE_CHAR:
    case SAPP_EVENTTYPE_CLIPBOARD_PASTED:
        return io.WantCaptureKeyboard;
    case SAPP_EVENTTYPE_MOUSE_DOWN:
    case SAPP_EVENTTYPE_MOUSE_UP:
    case SAPP_EVENTTYPE_MOUSE_MOVE:
    case SAPP_EVENTTYPE_MOUSE_SCROLL:
        return io.WantCaptureMouse;
    default:
        return false;
    }
}
