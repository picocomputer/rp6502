/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The themes of the debugger. RP6 Dark and RP6 Light are its own. Dark, Light
 * and Classic are Dear ImGui's, with the debugger's own colors as they were
 * chosen on Dark.
 */

#include "host/sokol/dbg/look.h"

#include "imgui_internal.h" /* CurrLineTextBaseOffset */

#include <cstring>

static const char *const g_names[LOOK_THEMES] = {"RP6 Dark", "RP6 Light", "Dark", "Light", "Classic"};
static ImVec4 g_own[LOOK_COLORS];
static float g_segment_strength;

/* A color as it is written for the web, 0xRRGGBB. */
static ImVec4 rgb(unsigned hex, float alpha = 1.0f)
{
    return ImVec4((float)(hex >> 16 & 255) / 255.0f, (float)(hex >> 8 & 255) / 255.0f, (float)(hex & 255) / 255.0f,
                  alpha);
}

static void imgui_theme(const ImVec4 *c, ImVec4 *o, float *s);

/* Dear ImGui's Dark on a black window, where its frames, headers and stripes
 * stand off, with dimmed text a little brighter. The colors of Dear ImGui's
 * widgets are in c, the debugger's own in o and the strength of a segment's
 * color in s. */
static void rp6_dark(ImVec4 *c, ImVec4 *o, float *s)
{
    ImGui::StyleColorsDark();
    c[ImGuiCol_WindowBg] = rgb(0x000000);
    c[ImGuiCol_TextDisabled] = ImVec4(0.6f, 0.6f, 0.6f, 1.0f);
    imgui_theme(c, o, s);
}

static void rp6_light(ImVec4 *c, ImVec4 *o, float *s)
{
    ImGui::StyleColorsLight();
    c[ImGuiCol_Text] = rgb(0x111418);
    c[ImGuiCol_TextDisabled] = rgb(0x525B68);
    c[ImGuiCol_WindowBg] = rgb(0xF3F4F6);
    c[ImGuiCol_ChildBg] = rgb(0x000000, 0.0f);
    c[ImGuiCol_PopupBg] = rgb(0xFFFFFF);
    c[ImGuiCol_Border] = rgb(0x8E97A4);
    c[ImGuiCol_BorderShadow] = rgb(0x000000, 0.0f);
    c[ImGuiCol_FrameBg] = rgb(0xCCD2DA);
    c[ImGuiCol_FrameBgHovered] = rgb(0xC3D7F2);
    c[ImGuiCol_FrameBgActive] = rgb(0x9CC4F8);
    c[ImGuiCol_TitleBg] = rgb(0xD0D4DA);
    c[ImGuiCol_TitleBgActive] = rgb(0x8BBEFA);
    c[ImGuiCol_TitleBgCollapsed] = rgb(0xE1E4E8);
    c[ImGuiCol_MenuBarBg] = rgb(0xE1E4E8);
    c[ImGuiCol_ScrollbarBg] = rgb(0xE3E6EA);
    c[ImGuiCol_ScrollbarGrab] = rgb(0x9AA3AF);
    c[ImGuiCol_ScrollbarGrabHovered] = rgb(0x7B8592);
    c[ImGuiCol_ScrollbarGrabActive] = rgb(0x5E6875);
    c[ImGuiCol_CheckMark] = rgb(0x0B57B8);
    c[ImGuiCol_CheckboxSelectedBg] = rgb(0x9CC4F8);
    c[ImGuiCol_SliderGrab] = rgb(0x1F72D0);
    c[ImGuiCol_SliderGrabActive] = rgb(0x0B57B8);
    c[ImGuiCol_Button] = rgb(0xBEC5CF);
    c[ImGuiCol_ButtonHovered] = rgb(0x9CC4F8);
    c[ImGuiCol_ButtonActive] = rgb(0x6FAAF5);
    c[ImGuiCol_Header] = rgb(0xA6CBFA);
    c[ImGuiCol_HeaderHovered] = rgb(0xBFDAFC);
    c[ImGuiCol_HeaderActive] = rgb(0x7DB3F7);
    c[ImGuiCol_Separator] = rgb(0x8E97A4);
    c[ImGuiCol_SeparatorHovered] = rgb(0x1F72D0);
    c[ImGuiCol_SeparatorActive] = rgb(0x0B57B8);
    c[ImGuiCol_ResizeGrip] = rgb(0x9AA3AF);
    c[ImGuiCol_ResizeGripHovered] = rgb(0x1F72D0);
    c[ImGuiCol_ResizeGripActive] = rgb(0x0B57B8);
    c[ImGuiCol_InputTextCursor] = rgb(0x111418);
    c[ImGuiCol_TabHovered] = rgb(0x7DB3F7);
    c[ImGuiCol_Tab] = rgb(0xA9CDFB);
    c[ImGuiCol_TabSelected] = rgb(0x5FA3F5);
    c[ImGuiCol_TabSelectedOverline] = rgb(0x0B57B8);
    c[ImGuiCol_TabDimmed] = rgb(0xDADDE2);
    c[ImGuiCol_TabDimmedSelected] = rgb(0xB4BAC3);
    c[ImGuiCol_TabDimmedSelectedOverline] = rgb(0x7B8592);
    c[ImGuiCol_DockingPreview] = rgb(0x1F72D0, 0.5f);
    c[ImGuiCol_DockingEmptyBg] = rgb(0x1E2024);
    c[ImGuiCol_PlotLines] = rgb(0x525B68);
    c[ImGuiCol_PlotLinesHovered] = rgb(0xC2410C);
    c[ImGuiCol_PlotHistogram] = rgb(0x5CC9A7);
    c[ImGuiCol_PlotHistogramHovered] = rgb(0x3DB892);
    c[ImGuiCol_TableHeaderBg] = rgb(0xCFD4DB);
    c[ImGuiCol_TableBorderStrong] = rgb(0x8E97A4);
    c[ImGuiCol_TableBorderLight] = rgb(0xBCC2CB);
    c[ImGuiCol_TableRowBg] = rgb(0x000000, 0.0f);
    c[ImGuiCol_TableRowBgAlt] = rgb(0x000000, 0.06f);
    c[ImGuiCol_TextLink] = rgb(0x0B57B8);
    c[ImGuiCol_TextSelectedBg] = rgb(0x1F72D0, 0.35f);
    c[ImGuiCol_TreeLines] = rgb(0x8E97A4);
    c[ImGuiCol_DragDropTarget] = rgb(0xC2410C);
    c[ImGuiCol_NavCursor] = rgb(0x0B57B8);
    c[ImGuiCol_NavWindowingHighlight] = rgb(0x111418, 0.7f);
    c[ImGuiCol_NavWindowingDimBg] = rgb(0x000000, 0.2f);
    c[ImGuiCol_ModalWindowDimBg] = rgb(0x000000, 0.35f);

    o[LOOK_DIM_TEXT] = rgb(0x525B68);
    o[LOOK_ERROR_TEXT] = rgb(0xC62828);
    o[LOOK_SOURCE_TEXT] = rgb(0x1B6E2D);
    o[LOOK_CHANGED] = rgb(0xC2410C);
    o[LOOK_STOP_ARROW] = rgb(0x7A4B00);
    o[LOOK_STOP_ROW] = rgb(0xFFD21F, 0.7f);
    o[LOOK_SELECTED] = rgb(0x2F8BF0, 0.4f);
    o[LOOK_SELECTED_BYTES] = rgb(0x9DB9DE, 0.85f);
    o[LOOK_BREAKPOINT] = rgb(0xE5281E);
    o[LOOK_BREAKPOINT_OFF] = rgb(0xE5281E, 0.35f);
    o[LOOK_EDITOR_BREAKPOINT] = rgb(0x1272D8);
    o[LOOK_BAR_EMPTY] = rgb(0xCCD2DA);
    o[LOOK_HEAT_RUN] = rgb(0xD02020);
    o[LOOK_HEAT_READ] = rgb(0x2050E0);
    o[LOOK_HEAT_WRITTEN] = rgb(0x10A030);
    o[LOOK_PIN_ON] = rgb(0x1FA84F);
    o[LOOK_PIN_OFF] = rgb(0xCCD2DA);
    *s = 0.6f;
}

/* The debugger's own colors beside one of Dear ImGui's themes, which is in c. */
static void imgui_theme(const ImVec4 *c, ImVec4 *o, float *s)
{
    o[LOOK_DIM_TEXT] = c[ImGuiCol_TextDisabled];
    o[LOOK_ERROR_TEXT] = ImVec4(1.0f, 0.4f, 0.4f, 1.0f);
    o[LOOK_SOURCE_TEXT] = ImVec4(0.45f, 0.75f, 0.45f, 1.0f);
    o[LOOK_CHANGED] = ImVec4(1.0f, 0.85f, 0.2f, 1.0f);
    o[LOOK_STOP_ARROW] = ImVec4(1.0f, 0.85f, 0.2f, 1.0f);
    o[LOOK_STOP_ROW] = ImVec4(1.0f, 0.85f, 0.2f, 0.18f);
    o[LOOK_SELECTED] = c[ImGuiCol_Header];
    o[LOOK_SELECTED].w *= 0.5f;
    /* The theme's blue at half its saturation, so that it marks bytes and
     * does not shout over them. */
    const ImVec4 &h = c[ImGuiCol_Header];
    const float grey = (h.x + h.y + h.z) / 3.0f;
    o[LOOK_SELECTED_BYTES] = ImVec4((h.x + grey) / 2.0f, (h.y + grey) / 2.0f, (h.z + grey) / 2.0f, 0.45f);
    o[LOOK_BREAKPOINT] = ImVec4(0.9f, 0.2f, 0.2f, 1.0f);
    o[LOOK_BREAKPOINT_OFF] = ImVec4(0.9f, 0.2f, 0.2f, 0.35f);
    o[LOOK_EDITOR_BREAKPOINT] = ImVec4(0.3f, 0.6f, 1.0f, 1.0f);
    o[LOOK_BAR_EMPTY] = c[ImGuiCol_FrameBg];
    o[LOOK_HEAT_RUN] = ImVec4(1.0f, 0.25f, 0.25f, 1.0f);
    o[LOOK_HEAT_READ] = ImVec4(0.3f, 0.6f, 1.0f, 1.0f);
    o[LOOK_HEAT_WRITTEN] = ImVec4(0.3f, 0.85f, 0.4f, 1.0f);
    o[LOOK_PIN_ON] = ImVec4(0.0f, 1.0f, 0.0f, 1.0f);
    o[LOOK_PIN_OFF] = ImVec4(0.0f, 0.25f, 0.0f, 1.0f);
    *s = 0.5f;
}

const char *look_theme_name(int theme) { return g_names[theme]; }

void look_apply(int theme)
{
    ImVec4 *c = ImGui::GetStyle().Colors;
    if (theme == LOOK_RP6_DARK)
        return rp6_dark(c, g_own, &g_segment_strength);
    if (theme == LOOK_RP6_LIGHT)
        return rp6_light(c, g_own, &g_segment_strength);
    if (theme == LOOK_LIGHT)
        ImGui::StyleColorsLight();
    else if (theme == LOOK_CLASSIC)
        ImGui::StyleColorsClassic();
    else
        ImGui::StyleColorsDark();
    imgui_theme(c, g_own, &g_segment_strength);
}

ImU32 look(int color) { return ImGui::GetColorU32(g_own[color]); }
const ImVec4 &look_vec4(int color) { return g_own[color]; }
float look_segment_strength(void) { return g_segment_strength; }

void look_text(const char *id, const char *text)
{
    /* A frame that cannot be seen, as tall as the text and as far down the
     * line as a text beside framed widgets is. */
    ImGui::PushStyleColor(ImGuiCol_FrameBg, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset));
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText(id, const_cast<char *>(text), std::strlen(text) + 1, ImGuiInputTextFlags_ReadOnly);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}
