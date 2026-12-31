/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Dear ImGui rendering + input backend, emitted via sokol_imgui in C++ mode
 * (so it binds the C++ imgui.h directly — no cimgui). This translation unit only
 * carries the SOKOL_IMGUI_IMPL implementation (set by CMake); the Dear ImGui core
 * (imgui*.cpp) and the debugger windows (dbgui.cc) are their own units. The
 * sokol-gfx implementation itself lives in sokol_impl.c.
 */

#include "imgui.h"

#include "sokol/sokol_app.h"
#include "sokol/sokol_gfx.h"
#include "sokol/util/sokol_imgui.h" /* SOKOL_IMGUI_IMPL provided by CMake */

#include "host/sokol/dbg/imgui_impl.h"

/* The overlay's texture: colors that are multiplied by their alpha, over
 * nothing, so that laying it over the window gives what drawing the overlay
 * there would. */
static struct
{
    sg_image img;
    sg_view target, texture;
    int width, height;
    sg_pipeline pip;
    sg_buffer vbuf, ibuf;
} g_over;

/* sokol_imgui's pipeline with other blending. */
static sg_pipeline over_pipeline(sg_pipeline of, bool window)
{
    sg_pipeline_desc d = sg_query_pipeline_desc(of);
    d.colors[0].write_mask = SG_COLORMASK_RGBA;
    d.colors[0].blend.src_factor_alpha = SG_BLENDFACTOR_ONE;
    d.colors[0].blend.dst_factor_alpha = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    if (window)
    {
        /* Into the window's pass, whose formats are sokol_gfx's defaults. */
        d.colors[0].blend.src_factor_rgb = SG_BLENDFACTOR_ONE;
        d.colors[0].pixel_format = _SG_PIXELFORMAT_DEFAULT;
        d.depth.pixel_format = _SG_PIXELFORMAT_DEFAULT;
        d.sample_count = 0;
    }
    return sg_make_pipeline(&d);
}

void over_setup(void)
{
    /* sokol_imgui adds the alphas of what it draws up, which is not the
     * alpha of one thing over another: its two pipelines are made again
     * with that. */
    const sg_pipeline def = _simgui.def_pip, unfilterable = _simgui.pip_unfilterable;
    _simgui.def_pip = over_pipeline(def, false);
    _simgui.pip_unfilterable = over_pipeline(unfilterable, false);
    g_over.pip = over_pipeline(def, true);
    sg_destroy_pipeline(def);
    sg_destroy_pipeline(unfilterable);
    /* The window as two triangles, in sokol_imgui's vertices, for a display
     * that is 1 by 1. A texture that was drawn into has its first row at the
     * bottom where the origin is not the top left. */
    const float top = sg_query_features().origin_top_left ? 0.0f : 1.0f;
    const ImDrawVert corners[4] = {
        {{0, 0}, {0, top}, 0xFFFFFFFF},
        {{1, 0}, {1, top}, 0xFFFFFFFF},
        {{1, 1}, {1, 1 - top}, 0xFFFFFFFF},
        {{0, 1}, {0, 1 - top}, 0xFFFFFFFF},
    };
    const ImDrawIdx order[6] = {0, 1, 2, 0, 2, 3};
    sg_buffer_desc vd{};
    vd.usage.vertex_buffer = true;
    vd.data = SG_RANGE(corners);
    g_over.vbuf = sg_make_buffer(&vd);
    sg_buffer_desc id{};
    id.usage.index_buffer = true;
    id.data = SG_RANGE(order);
    g_over.ibuf = sg_make_buffer(&id);
}

static void over_forget(void)
{
    sg_destroy_view(g_over.target);
    sg_destroy_view(g_over.texture);
    sg_destroy_image(g_over.img);
    g_over.img.id = SG_INVALID_ID;
}

void over_discard(void)
{
    over_forget();
    sg_destroy_buffer(g_over.vbuf);
    sg_destroy_buffer(g_over.ibuf);
    sg_destroy_pipeline(g_over.pip);
}

void over_draw(int width, int height)
{
    if (g_over.img.id == SG_INVALID_ID || width != g_over.width || height != g_over.height)
    {
        over_forget();
        sg_image_desc d{};
        d.usage.color_attachment = true;
        d.width = g_over.width = width;
        d.height = g_over.height = height;
        d.pixel_format = SG_PIXELFORMAT_RGBA8;
        g_over.img = sg_make_image(&d);
        sg_view_desc td{};
        td.color_attachment.image = g_over.img;
        g_over.target = sg_make_view(&td);
        sg_view_desc sd{};
        sd.texture.image = g_over.img;
        g_over.texture = sg_make_view(&sd);
    }
    simgui_flush();
    sg_pass pass{};
    pass.action.colors[0].load_action = SG_LOADACTION_CLEAR;
    pass.attachments.colors[0] = g_over.target;
    sg_begin_pass(&pass);
    simgui_draw();
    sg_end_pass();
}

void over_show(void)
{
    if (g_over.img.id == SG_INVALID_ID)
        return;
    sg_apply_viewport(0, 0, sapp_width(), sapp_height(), true);
    sg_apply_scissor_rect(0, 0, sapp_width(), sapp_height(), true);
    sg_apply_pipeline(g_over.pip);
    _simgui_vs_params_t params{};
    params.disp_size.x = params.disp_size.y = 1.0f;
    params.gamma = _simgui.gamma;
    sg_apply_uniforms(0, SG_RANGE_REF(params));
    sg_bindings bind{};
    bind.vertex_buffers[0] = g_over.vbuf;
    bind.index_buffer = g_over.ibuf;
    bind.views[0] = g_over.texture;
    bind.samplers[0] = _simgui.def_smp;
    sg_apply_bindings(&bind);
    sg_draw(0, 6, 1);
}
