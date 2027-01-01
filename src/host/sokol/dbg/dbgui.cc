/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * On-screen machine debugger overlay, shown only in debug mode (--debug/--dap).
 * The Disassembler, Execution History and Breakpoints windows are ours (code.cc),
 * as are the RIA's (ui_ria.h) and the small native ones here. The rest are
 * floooh/chips views: a forked ui_m6502 (CPU; our ui_w65c02.h), ui_m6522 (VIA),
 * the memory editor and map, and of ui_dbg its heatmap and stopwatch. All of
 * them drive or read the one engine in dbg.c, which the DAP adapter drives too,
 * so VS Code and this overlay stay consistent. ui_dbg never drives the CPU:
 * ui_dbg_tick runs every cycle for its heatmap and stopwatch, we reflect dbg.c's
 * stop-state into it, and we never set its step_mode, so it never self-steps.
 * Layout persistence lives in dbgui_layout.cc.
 */

#include "imgui.h"
#include <string>
#include "imgui_internal.h" /* chips ui_*.h reach a few internal ImGui APIs */
#include "host/sokol/dbg/look.h"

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
#include "host/sokol/dbg/sched.h"        /* what hands out the overlay's work */
#include "host/sokol/app/app.h"
#include "host/sokol/app/gfx.h"      /* window-scale presets */
#include "host/sokol/app/prompt.h"   /* the Open dialog */
#include "host/sokol/app/run.h"      /* run_machine_ns */
#include "osal/os.h"
#include "core/rom/rom.h"        /* rom_read_asset (ROM Help viewer) */
}
#include "host/sokol/dbg/imgui_impl.h" /* the overlay's texture */
#include "host/sokol/credits.h" /* EMU_CREDITS */
#include "core/sys/version.h"
#include "host/sokol/app/icon.h"    /* icon_desc() - Credits masthead icon */

#include "chips/chips/w65c02.h" /* w65c02_t (type + macros; CHIPS_IMPL is in wdc/w65c02.c) */
#include "chips/chips/m6522.h"  /* m6522_t (type; CHIPS_IMPL is in via.c) */

#include "sokol/sokol_app.h"
#include "sokol/sokol_gfx.h"
#include "sokol/util/sokol_imgui.h" /* simgui_* + simgui_imtextureid */

/* chips UI headers — CHIPS_UI_IMPL is set by CMake on this TU only. Order per
 * ui_dbg.h's "include before the implementation" note. All come from
 * vendor/chips; only ui_ria.h/ui_ini.h below are ours. */
#include "chips/ui/ui_util.h"
#include "chips/ui/ui_settings.h"
#include "chips/ui/ui_chip.h"
#include "chips/ui/ui_audio.h"
#define CHIPS_UTIL_IMPL        /* emit w65c02dasm_op (the disassembler ui_dbg calls) */
#include "chips/util/w65c02dasm.h"   /* WDC 65C02 disassembler */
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
static bool g_mem_open = false;      /* our "Memory" (mem.cc) */
static bool g_segments_open = false; /* our "Memory Segments" (mem.cc) */
static ui_ria_t g_ria;
static ui_audio_t g_audio;
static float g_audio_samples[AUD_VIZ_SAMPLES];
static bool g_inited;
static bool g_source_open = false;   /* our "Source" (code.cc) */
static bool g_stack_open = false;    /* our "Call Stack" (vars.cc) */
static bool g_vars_open = false;     /* our "Variables" (vars.cc) */
static bool g_prof_open = false;     /* our "Profiler" (prof.cc) */
static bool g_history_open = false;  /* our "Execution History" (code.cc) */
static bool g_breaks_open = false;   /* our "Breakpoints" (code.cc) */
static bool g_code_open = false;     /* our "Disassembler" (code.cc) */
static bool g_timing_open = false;   /* our "Timing" */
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
static int g_theme = LOOK_RP6_DARK; /* Options > Theme */
static float g_alpha = 1.0f; /* Options > UI Alpha */
static float g_bg_alpha;     /* Options > BG Alpha; 0 is the theme's own */
static bool g_laid_out;      /* the windows were given their first places */
static bool g_ini_windows;   /* the layout file named a window in [Chips] */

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
    look_apply(g_theme);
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
    ui_settings_add(&g_settings, "Memory", g_mem_open);
    ui_settings_add(&g_settings, "Memory Segments", g_segments_open);
    ui_ria_save_settings(&g_ria, &g_settings);
    ui_audio_save_settings(&g_audio, &g_settings);
    ui_settings_add(&g_settings, "Source", g_source_open);
    ui_settings_add(&g_settings, "Call Stack", g_stack_open);
    ui_settings_add(&g_settings, "Variables", g_vars_open);
    ui_settings_add(&g_settings, "Profiler", g_prof_open);
    ui_settings_add(&g_settings, "Execution History", g_history_open);
    ui_settings_add(&g_settings, "Breakpoints", g_breaks_open);
    ui_settings_add(&g_settings, "Disassembler", g_code_open);
    ui_settings_add(&g_settings, "Timing", g_timing_open);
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
    g_ini_windows = true;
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
    g_mem_open = ui_settings_isopen(&g_settings, "Memory");
    g_segments_open = ui_settings_isopen(&g_settings, "Memory Segments");
    ui_ria_load_settings(&g_ria, &g_settings);
    ui_audio_load_settings(&g_audio, &g_settings);
    g_source_open = ui_settings_isopen(&g_settings, "Source");
    g_stack_open = ui_settings_isopen(&g_settings, "Call Stack");
    g_vars_open = ui_settings_isopen(&g_settings, "Variables");
    g_prof_open = ui_settings_isopen(&g_settings, "Profiler");
    g_history_open = ui_settings_isopen(&g_settings, "Execution History");
    g_breaks_open = ui_settings_isopen(&g_settings, "Breakpoints");
    g_code_open = ui_settings_isopen(&g_settings, "Disassembler");
    g_timing_open = ui_settings_isopen(&g_settings, "Timing");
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
    else if (std::strncmp(line, "Theme=", 6) == 0)
    {
        /* A theme by its name, and Dark, Light and Classic by the numbers they
         * were once saved as. */
        static const char *const numbers[] = {"0", "1", "2"};
        for (int t = 0; t < LOOK_THEMES; t++)
            if (std::strcmp(line + 6, look_theme_name(t)) == 0 ||
                (t >= LOOK_DARK && std::strcmp(line + 6, numbers[t - LOOK_DARK]) == 0))
                g_theme = t;
    }
    else if (std::sscanf(line, "Alpha=%f", &f) == 1 && f >= 0.1f && f <= 1.0f)
        g_alpha = f;
    else if (std::sscanf(line, "BgAlpha=%f", &f) == 1 && f >= 0.1f && f <= 1.0f)
        g_bg_alpha = f;
    else if (std::sscanf(line, "LaidOut=%d", &i) == 1)
        g_laid_out = i != 0;
}
static void rp6502ui_ini_applyall(ImGuiContext *, ImGuiSettingsHandler *) { dbgui_apply_theme(); }
static void rp6502ui_ini_writeall(ImGuiContext *, ImGuiSettingsHandler *handler, ImGuiTextBuffer *buf)
{
    buf->appendf("[%s][Look]\nScale=%g\nTheme=%s\nAlpha=%g\nLaidOut=%d\n", handler->TypeName, g_ui_scale,
                 look_theme_name(g_theme), g_alpha, g_laid_out);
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
            ImGui::MenuItem("Source", nullptr, &g_source_open);
            ImGui::MenuItem("Disassembler", nullptr, &g_code_open);
            ImGui::MenuItem("Call Stack", nullptr, &g_stack_open);
            ImGui::MenuItem("Variables", nullptr, &g_vars_open);
            ImGui::MenuItem("Execution History", nullptr, &g_history_open);
            ImGui::Separator();
            ImGui::MenuItem("Breakpoints", nullptr, &g_breaks_open);
            ImGui::MenuItem("Profiler", nullptr, &g_prof_open);
            ImGui::MenuItem("Stopwatch", nullptr, &g_dbg.ui.stopwatch.open);
            ImGui::MenuItem("Timing", nullptr, &g_timing_open);
            ImGui::Separator();
            ImGui::MenuItem("Memory", nullptr, &g_mem_open);
            ImGui::MenuItem("Memory Heatmap", nullptr, &g_dbg.ui.heatmap.open);
            ImGui::MenuItem("Memory Segments", nullptr, &g_segments_open);
            ImGui::EndMenu();
        }
        /* Our own Options (replaces vendor ui_util_options_menu): all
         * display/appearance settings as submenus, then the info windows. */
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
                for (int i = 0; i < LOOK_THEMES; i++)
                    if (ImGui::MenuItem(look_theme_name(i), nullptr, g_theme == i))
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
            if (ImGui::MenuItem("Fullscreen", nullptr, sapp_is_fullscreen()))
                sapp_toggle_fullscreen();
            ImGui::Separator();
            ImGui::MenuItem("ROM Help", nullptr, &g_rom_help_open);
            ImGui::MenuItem("Credits", nullptr, &g_credits_open);
            ImGui::EndMenu();
        }
        ImGui::EndMainMenuBar();
    }
}

/* ---- Timing ---- */

/* How long the bytes of each overlay took to compare in a look, for the
 * overlays that are told by their bytes. */
static std::vector<sched_meter_t> g_compare;
static std::vector<uint64_t> g_compare_ns;  /* of each, in this frame */
static std::vector<uint64_t> g_compared_ns; /* overlay_t.compared_ns, as of the last look */
static unsigned g_compare_of = ~0u;         /* the program_generation() that they are of */

/* The look for the overlays of the program in memory, for every window. */
static void dbgui_check(void)
{
    const overlays_t *ov = program_overlays();
    if (g_compare_of != program_generation() || g_compare.size() != (size_t)ov->count)
    {
        g_compare_of = program_generation();
        g_compare.assign((size_t)ov->count, {});
        g_compare_ns.assign((size_t)ov->count, 0);
        g_compared_ns.resize((size_t)ov->count);
        for (int i = 0; i < ov->count; i++)
            g_compared_ns[(size_t)i] = ov->at[i].compared_ns;
    }
    program_look_timed(os_mono_ns);
    for (int i = 0; i < ov->count; i++)
    {
        g_compare_ns[(size_t)i] += ov->at[i].compared_ns - g_compared_ns[(size_t)i];
        g_compared_ns[(size_t)i] = ov->at[i].compared_ns;
    }
}

/* At each frame of the overlay's: what the bytes of each overlay took in the
 * frame before, to its numbers. */
static void compare_frame(uint64_t now)
{
    for (size_t i = 0; i < g_compare.size(); i++)
    {
        if (g_compare_ns[i])
            sched_meter_add(&g_compare[i], (double)g_compare_ns[i] / 1e6, now);
        else
            sched_meter_idle(&g_compare[i], now);
        g_compare_ns[i] = 0;
    }
}

/* A row of the window: what takes time, and its three numbers as they were
 * when the window last worked. */
struct timing_row
{
    std::string name;
    int depth;
    bool kids; /* the rows after it that are deeper are under it */
    sched_meter_t meter;
};
static std::vector<timing_row> g_timing;

/* The job of Timing: the rows that there are now, with their numbers. */
static void timing_work(void)
{
    static const char *const engine[SCHED_ENGINE_COUNT] = {"6502 and chips", "Video", "Sound", "Input", "Present"};
    g_timing.clear();
    g_timing.push_back({"Engine", 0, true, *sched_engine_total()});
    for (int i = 0; i < SCHED_ENGINE_COUNT; i++)
        g_timing.push_back({engine[i], 1, false, *sched_engine_meter((sched_engine_t)i)});
    g_timing.push_back({"Debug", 0, true, *sched_debug_total()});
    g_timing.push_back({"Draw the overlay", 1, false, *sched_draw_meter()});
    g_timing.push_back({"Overlay check", 1, false, *sched_check_meter()});
    const overlays_t *ov = program_overlays();
    for (size_t i = 0; i < g_compare.size() && g_compare_of == program_generation(); i++)
        if (g_compare[i].any)
        {
            g_timing.back().kids = g_timing.back().depth == 1;
            g_timing.push_back({ov->at[i].name, 2, false, g_compare[i]});
        }
    for (int i = 0; i < sched_job_count(); i++)
        if (sched_job_on_screen(i))
            g_timing.push_back({sched_job_title(i), 1, false, *sched_job_meter(i)});
}

/* A number of a row, at the right of its column. */
static void timing_number(double ms)
{
    char text[24];
    std::snprintf(text, sizeof text, "%.3f", ms);
    ImGui::TableNextColumn();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(text).x);
    ImGui::TextUnformatted(text);
}

/* The scale of the marks, the same in every row: the logarithm of the
 * milliseconds, from SCALE_LOW of them at the left to SCALE_DECADES powers of
 * ten above it at the right. */
#define SCALE_LOW 0.001
#define SCALE_DECADES 5

/* Where a time is on the scale, from 0 at the left to 1. */
static float timing_at(double ms)
{
    const double at = ms > SCALE_LOW ? std::log10(ms / SCALE_LOW) / SCALE_DECADES : 0.0;
    return at < 1.0 ? (float)at : 1.0f;
}

static void timing_draw(const char *title, bool *open)
{
    if (!*open)
        return;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 48, em * 24), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title, open))
    {
        ImGui::End();
        return;
    }
    static const int job = sched_job(title, timing_work);
    sched_on_screen(job);
    ImGui::TextUnformatted("milliseconds per frame, over the last seconds");
    if (ImGui::BeginTable("##timing", 5,
                          ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable |
                              ImGuiTableFlags_Hideable | ImGuiTableFlags_BordersInnerV |
                              ImGuiTableFlags_SizingFixedFit))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_NoHide, em * 19);
        ImGui::TableSetupColumn("Average", 0, em * 5);
        ImGui::TableSetupColumn("Low", 0, em * 5);
        ImGui::TableSetupColumn("High", 0, em * 5);
        ImGui::TableSetupColumn("Scale", ImGuiTableColumnFlags_WidthStretch);
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
        /* The headings, and in the last the powers of ten of the scale, each
         * over its place. */
        ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
        for (int c = 0; c < 4; c++)
            if (ImGui::TableSetColumnIndex(c))
                ImGui::TableHeader(ImGui::TableGetColumnName(c));
        if (ImGui::TableSetColumnIndex(4))
        {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            ImGui::TableHeader("##Scale");
            double ms = SCALE_LOW;
            for (int i = 1; i < SCALE_DECADES; i++)
            {
                char label[16];
                std::snprintf(label, sizeof label, "%g", ms *= 10);
                dl->AddText(ImVec2(p.x + w * (float)i / SCALE_DECADES - ImGui::CalcTextSize(label).x * 0.5f, p.y),
                            text, label);
            }
        }
        const float indent = ImGui::GetStyle().IndentSpacing;
        const float line_h = ImGui::GetTextLineHeight();
        int closed = -1; /* the depth of a row that is closed, while the rows under it go by */
        for (size_t i = 0; i < g_timing.size(); i++)
        {
            const timing_row &r = g_timing[i];
            if (closed >= 0 && r.depth > closed)
                continue;
            closed = -1;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (r.depth)
                ImGui::Indent(indent * (float)r.depth);
            ImGui::PushID((int)i);
            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_NoTreePushOnOpen;
            flags |= r.kids ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_Bullet;
            if (!ImGui::TreeNodeEx(r.name.c_str(), flags) && r.kids)
                closed = r.depth;
            ImGui::PopID();
            if (r.depth)
                ImGui::Unindent(indent * (float)r.depth);
            if (!r.meter.any)
                continue;
            timing_number(r.meter.average);
            timing_number(r.meter.fastest);
            timing_number(r.meter.slowest);
            if (!ImGui::TableNextColumn())
                continue;
            /* The powers of ten faintly, and over them a line from the low to
             * the high with a cap at each end, and a mark at the average. */
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            const float top = p.y + line_h * 0.25f, bottom = p.y + line_h * 0.75f, middle = p.y + line_h * 0.5f;
            const ImU32 grid = ImGui::GetColorU32(ImGuiCol_TableBorderLight);
            for (int t = 1; t < SCALE_DECADES; t++)
                dl->AddLine(ImVec2(p.x + w * (float)t / SCALE_DECADES, p.y),
                            ImVec2(p.x + w * (float)t / SCALE_DECADES, p.y + line_h), grid);
            if (r.meter.average > 0.0 || r.meter.fastest > 0.0 || r.meter.slowest > 0.0)
            {
                const float average = std::floor(p.x + w * timing_at(r.meter.average));
                const float low = std::floor(p.x + w * timing_at(r.meter.fastest)) + 0.5f;
                const float high = std::floor(p.x + w * timing_at(r.meter.slowest)) + 0.5f;
                const ImU32 range = ImGui::GetColorU32(ImGuiCol_PlotHistogram);
                dl->AddLine(ImVec2(low, middle), ImVec2(high, middle), range);
                dl->AddLine(ImVec2(low, top), ImVec2(low, bottom), range);
                dl->AddLine(ImVec2(high, top), ImVec2(high, bottom), range);
                dl->AddRectFilled(ImVec2(average - 1.0f, p.y + line_h * 0.05f),
                                  ImVec2(average + 2.0f, p.y + line_h * 0.95f), text);
            }
            ImGui::Dummy(ImVec2(w, line_h));
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

void dbgui_init(float display_scale)
{
    if (g_inited)
        return;
    /* ImGui draws into the overlay's own texture (imgui_impl.h), and these
     * are its formats. */
    simgui_desc_t sd{};
    sd.color_format = SG_PIXELFORMAT_RGBA8;
    sd.depth_format = SG_PIXELFORMAT_NONE;
    sd.sample_count = 1;
    sd.write_alpha_channel = true;
    sd.no_default_font = true; /* we add the bitmap default ourselves */
    sd.disable_set_mouse_cursor = true; /* the input layer's update_cursor is the sole
                                         * cursor writer; a second per-frame setter
                                         * double-applies and flickers on X11/WSLg */
    simgui_setup(&sd);
    over_setup();
    sched_reset(os_mono_ns);
    sched_set_check(dbgui_check);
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
    /* Of ui_dbg only the heatmap and the stopwatch are offered. The names of
     * its other windows are ours now (code.cc), so its own get others. */
    g_dbg.ui.history.title = "Execution History (chips)";
    g_dbg.ui.breakpoints.title = "Breakpoints (chips)";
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
    ui_ria_discard(&g_ria);
    ui_m6522_discard(&g_viawin);
    ui_w65c02_discard(&g_cpuwin);
    ui_dbg_discard(&g_dbg);
    sg_destroy_view(g_credits_icon_view);
    sg_destroy_image(g_credits_icon_img);
    over_discard();
    simgui_shutdown();
    g_inited = false;
}

/* A frame of ImGui's. A dpi_scale of 1.0 makes its units framebuffer pixels,
 * so the UI scale, rather than a fractional display scale, sizes the bitmap
 * font, and at a whole-multiple UI scale each texel lands on one pixel. */
static void dbgui_new_frame(int width, int height)
{
    static uint64_t last;
    const uint64_t now = os_mono_ns();
    const double delta_time = last ? (double)(now - last) / 1e9 : 1.0 / VGA_HZ;
    last = now;
    /* Set before simgui_new_frame: ImGui::NewFrame latches style.FontSizeBase for
     * the whole frame (UpdateFontsNewFrame), so this applies without a frame lag. */
    ImGui::GetStyle().FontSizeBase = DBGUI_FONT_BASE;
    ImGui::GetStyle().FontScaleMain = g_ui_scale;
    ImGui::GetIO().FontDefault = g_ui_scale == floorf(g_ui_scale) ? g_font_bitmap : g_font_vector;
    simgui_frame_desc_t fd{};
    fd.width = width;
    fd.height = height;
    fd.delta_time = delta_time;
    fd.dpi_scale = 1.0f;
    simgui_new_frame(&fd);
}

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

/* Draws a window, and when it is open the time is the window's own
 * (sched.h). */
template <class Draw> static void window(const char *title, bool open, Draw draw)
{
    if (open)
        sched_window_begin(sched_window(title));
    draw();
    if (open)
        sched_window_end();
}

static void dbgui_draw(void)
{
    sched_draw_begin();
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

    dbgui_draw_menu();
    /* Host dockspace over the main viewport; PassthruCentralNode leaves the empty
     * center transparent so the emulated canvas shows through it. The window layer
     * sizes the canvas to that central node, so docked panels take space beside the
     * screen rather than over it. */
    ImGuiID dockspace_id = ImGui::DockSpaceOverViewport(
        0, ImGui::GetMainViewport(),
        ImGuiDockNodeFlags_PassthruCentralNode | ImGuiDockNodeFlags_NoDockingOverCentralNode);
    /* Once, for a layout file that has never had them: the places the windows
     * of the program take when they are first opened, beside and below the
     * screen and not over it. From then on they are where the user leaves them.
     * Where the file says nothing of which windows are open, as when there is
     * no file, the windows that show a program are open. */
    if (!g_laid_out)
    {
        g_laid_out = true;
        ImGui::MarkIniSettingsDirty();
        const ImGuiDockNode *root = ImGui::DockBuilderGetNode(dockspace_id);
        if (root && !root->IsSplitNode())
        {
            ImGuiID center = dockspace_id;
            ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.42f, nullptr, &center);
            const ImGuiID below = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.36f, nullptr, &center);
            const ImGuiID right_low = ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.38f, nullptr, &right);
            for (const char *name : {"Source", "Disassembler"})
                ImGui::DockBuilderDockWindow(name, right);
            for (const char *name : {"Variables", "Call Stack", "Breakpoints"})
                ImGui::DockBuilderDockWindow(name, right_low);
            for (const char *name : {"Timing", "Memory", "Memory Segments", "Profiler", "Execution History"})
                ImGui::DockBuilderDockWindow(name, below);
            ImGui::DockBuilderFinish(dockspace_id);
            if (!g_ini_windows)
                g_code_open = g_source_open = g_vars_open = g_stack_open = g_breaks_open = g_mem_open = g_segments_open =
                    g_timing_open = true;
        }
    }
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
    window("Disassembler", g_code_open, [] { code_draw("Disassembler", &g_code_open); });
    g_step_keys = code_focused();
    window("Source", g_source_open, [] { code_source_draw("Source", &g_source_open); });
    window("Call Stack", g_stack_open, [] { vars_stack_draw("Call Stack", &g_stack_open); });
    window("Variables", g_vars_open, [] { vars_draw("Variables", &g_vars_open); });
    window("Profiler", g_prof_open, [] { prof_draw("Profiler", &g_prof_open); });
    window("Execution History", g_history_open, [] { code_history_draw("Execution History", &g_history_open); });
    window("Breakpoints", g_breaks_open, [] { code_breakpoints_draw("Breakpoints", &g_breaks_open); });
    window("Credits", g_credits_open, draw_credits);
    window("ROM Help", g_rom_help_open, draw_rom_help);
    window(g_ria.title, g_ria.open, [] { ui_ria_draw(&g_ria); });

    /* ui_dbg's own toolbar (Continue/Over/Into/Tick/Break) and hotkeys
     * (F5/F10/F11/F8/F6) record their action in ui_dbg's state; translate it into
     * dbg.c after the draw. dbg_step is a no-op unless stopped, so a stray step is
     * harmless. */
    bool ui_was_stopped = ui_dbg_stopped(&g_dbg);
    /* It draws its two windows in one call, and their time is one. */
    const bool heatmap = g_dbg.ui.heatmap.open, stopwatch = g_dbg.ui.stopwatch.open;
    window(!stopwatch ? "Memory Heatmap" : !heatmap ? "Stopwatch" : "Memory Heatmap and Stopwatch",
           heatmap || stopwatch, [] { ui_dbg_draw(&g_dbg); });
    if (g_dbg.dbg.step_mode == UI_DBG_STEPMODE_OVER)
        dbg_step(DBG_STEP_LINE_OVER);
    else if (g_dbg.dbg.step_mode != UI_DBG_STEPMODE_NONE) /* INTO / TICK -> one instruction */
        dbg_step(DBG_STEP_INSTR);
    else if (ui_was_stopped && !ui_dbg_stopped(&g_dbg))
        dbg_continue(); /* Continue button / F5 */
    else if (!ui_was_stopped && ui_dbg_stopped(&g_dbg))
        dbg_request_pause();                    /* Break button / F6 */
    g_dbg.dbg.step_mode = UI_DBG_STEPMODE_NONE; /* consumed; ui_dbg's own stepper stays idle */

    window(g_cpuwin.title, g_cpuwin.open, [] { ui_w65c02_draw(&g_cpuwin); });
    window(g_viawin.title, g_viawin.open, [] { ui_m6522_draw(&g_viawin); });
    window("Timing", g_timing_open, [] { timing_draw("Timing", &g_timing_open); });
    window("Memory", g_mem_open, [] { mem_draw("Memory", &g_mem_open); });
    window("Memory Segments", g_segments_open, [] { mem_segments_draw("Memory Segments", &g_segments_open); });
    window(g_audio.title, g_audio.open,
           [] { ui_audio_draw(&g_audio, g_audio.open ? aud_viz_take(g_audio_samples) : 0); });
}

static unsigned g_program_seen = ~0u; /* the program_generation() that the overlay last worked for */
static bool g_drawn;                  /* the windows were drawn in this callback */
static uint64_t g_draw_ns;            /* and how long that took so far */

bool dbgui_frame_due(uint64_t now, bool machine_frame)
{
    /* What the machine's thread spent since the last callback. */
    static uint64_t machine_ns, video_ns;
    static uint32_t made;
    const uint64_t video = run_video_ns(), machine = run_machine_ns();
    const uint64_t lines = video - video_ns, all = machine - machine_ns;
    sched_spent(SCHED_VIDEO, lines);
    sched_spent(SCHED_CPU, all > lines ? all - lines : 0);
    video_ns = video;
    machine_ns = machine;
    unsigned frames = 0;
    if (machine_frame)
    {
        const uint32_t now_made = run_frames_made();
        frames = now_made != made ? now_made - made : 1;
        made = now_made;
    }
    const bool due = sched_frame(now, frames, run_held());
    static uint64_t frame_at;
    if (frame_at != sched_frame_at())
        compare_frame(frame_at = sched_frame_at());
    return due;
}

void dbgui_frame(int width, int height)
{
    /* A program that was loaded is answered at once. */
    if (g_program_seen != program_generation())
    {
        g_program_seen = program_generation();
        sched_everything();
    }
    sched_work();
    /* A window that is minimized can have no size, and then no texture. */
    g_drawn = sched_draws() && width > 0 && height > 0;
    if (!g_drawn)
        return;
    const uint64_t t0 = os_mono_ns();
    dbgui_new_frame(width, height);
    dbgui_draw();
    g_draw_ns = os_mono_ns() - t0;
}

bool dbgui_open_asked(void)
{
    const bool asked = g_open_asked;
    g_open_asked = false;
    return asked;
}

void dbgui_flush(void)
{
    if (!g_drawn)
        return;
    g_drawn = false;
    const uint64_t t0 = os_mono_ns();
    over_draw(sapp_width(), sapp_height());
    sched_drew(g_draw_ns + os_mono_ns() - t0);
}

void dbgui_render(void) { over_show(); }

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

/* Whether an event is the overlay's and not the machine's. */
static bool dbgui_takes(const sapp_event *e)
{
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

bool dbgui_handle_event(const void *evp)
{
    const sapp_event *e = (const sapp_event *)evp;
    simgui_handle_event(e);
    const bool taken = dbgui_takes(e);
    /* What the user does to the overlay is answered at once (sched.h): a key
     * or a button that is the overlay's, the wheel over it, and the pointer
     * while a button is down. A window of another size moves every panel. */
    if (e->type == SAPP_EVENTTYPE_RESIZED || (taken && (e->type != SAPP_EVENTTYPE_MOUSE_MOVE || ImGui::IsAnyMouseDown())))
        sched_input();
    return taken;
}
