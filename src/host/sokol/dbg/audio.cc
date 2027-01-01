/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The Audio window of the debug overlay: the last samples of each source of
 * the mix and of the mix itself (the tap of core/aud/mix.h), one waveform
 * under another, all to the same scale.
 */

#include "imgui.h"

#include "host/sokol/dbg/code.h"
#include "host/sokol/dbg/sched.h"

extern "C"
{
#include "core/aud/mix.h"
}

#include <algorithm>

static const char *const g_names[AUD_TAP_COUNT] = {
    "PCM left", "PCM right", "PSG left", "PSG right", "OPL2", "Bell", "Mix left", "Mix right",
};

static int16_t g_waves[AUD_TAP_COUNT][AUD_TAP_SAMPLES];

/* The job of Audio: the rings as they are now. */
static void audio_work(void)
{
    aud_tap_take(g_waves);
}

void audio_draw(const char *title, bool *open)
{
    if (!*open)
        return;
    const float em = ImGui::GetFontSize();
    /* Its first height is of all the waveforms. */
    const ImGuiStyle &style = ImGui::GetStyle();
    ImGui::SetNextWindowSize(ImVec2(em * 32, ImGui::GetFrameHeight() + style.WindowPadding.y * 2 +
                                                 em * 4 * AUD_TAP_COUNT + style.ItemSpacing.y * (AUD_TAP_COUNT - 1)),
                             ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title, open))
    {
        ImGui::End();
        return;
    }
    static const int job = sched_job(title, audio_work);
    sched_on_screen(job);
    float names = 0;
    for (const char *name : g_names)
        names = std::max(names, ImGui::CalcTextSize(name).x);
    names += ImGui::GetCursorPosX() + style.ItemSpacing.x;
    for (int i = 0; i < AUD_TAP_COUNT; i++)
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(g_names[i]);
        ImGui::SameLine(names);
        /* Every sample is a point of the line, so a tone too high for the
         * width is a band of its height and never a lower tone. */
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const ImVec2 size(ImGui::GetContentRegionAvail().x, em * 4);
        ImGui::Dummy(size);
        if (ImGui::IsItemVisible())
        {
            static ImVec2 points[AUD_TAP_SAMPLES];
            const float middle = at.y + size.y * 0.5f;
            for (int j = 0; j < AUD_TAP_SAMPLES; j++)
                points[j] = ImVec2(at.x + size.x * (float)j / (AUD_TAP_SAMPLES - 1),
                                   middle - size.y * 0.5f * (float)g_waves[i][j] / -(float)AUD_SAMPLE_MIN);
            ImDrawList *draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y), ImGui::GetColorU32(ImGuiCol_FrameBg));
            draw->AddPolyline(points, AUD_TAP_SAMPLES, ImGui::GetColorU32(ImGuiCol_PlotLines), ImDrawFlags_None, 1.0f);
        }
    }
    ImGui::End();
}
