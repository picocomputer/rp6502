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
 * nothing, and the alphas of all that was drawn there added up
 * (simgui_desc_t.write_alpha_channel), so that laying it over the window
 * gives what drawing the overlay there would wherever one thing with an
 * alpha was drawn, and less of the window than that where two lie over
 * each other. */
static struct
{
    sg_image img;
    sg_view target, texture;
    int width, height;
    sg_shader shd;
    sg_pipeline pip;
    sg_sampler smp;
} g_over;

/* The shader draws one triangle that covers the viewport with the texture,
 * a pixel for a pixel. A texture that was drawn into has its first row at
 * the bottom where the origin is not the top left. */
#if defined(SOKOL_GLES3)
static const char over_vs_src[] =
    "#version 300 es\n"
    "out vec2 uv;\n"
    "void main()\n"
    "{\n"
    "    float x = float((gl_VertexID & 1) << 1);\n"
    "    float y = float(gl_VertexID & 2);\n"
    "    gl_Position = vec4(x * 2.0 - 1.0, y * 2.0 - 1.0, 0.5, 1.0);\n"
    "    uv = vec2(x, y);\n"
    "}\n";
static const char over_fs_src[] =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform highp sampler2D tex_smp;\n"
    "in vec2 uv;\n"
    "layout(location = 0) out vec4 frag_color;\n"
    "void main()\n"
    "{\n"
    "    frag_color = texture(tex_smp, uv);\n"
    "}\n";
#elif defined(SOKOL_D3D11)
static const char over_vs_src[] =
    "struct vs_out { float2 uv : TEXCOORD0; float4 pos : SV_Position; };\n"
    "vs_out vs_main(uint vid : SV_VertexID)\n"
    "{\n"
    "    vs_out o;\n"
    "    float x = (vid & 1) ? 2.0 : 0.0;\n"
    "    float y = (vid & 2) ? 2.0 : 0.0;\n"
    "    o.pos = float4(x * 2.0 - 1.0, y * 2.0 - 1.0, 0.5, 1.0);\n"
    "    o.uv = float2(x, 1.0 - y);\n"
    "    return o;\n"
    "}\n";
static const char over_fs_src[] =
    "Texture2D<float4> tex : register(t0);\n"
    "SamplerState smp : register(s0);\n"
    "float4 fs_main(float2 uv : TEXCOORD0) : SV_Target0\n"
    "{\n"
    "    return tex.Sample(smp, uv);\n"
    "}\n";
#elif defined(SOKOL_METAL)
static const char over_vs_src[] =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "struct vs_out { float4 pos [[position]]; float2 uv [[user(locn0)]]; };\n"
    "vertex vs_out vs_main(uint vid [[vertex_id]])\n"
    "{\n"
    "    vs_out o;\n"
    "    float x = (vid & 1) ? 2.0 : 0.0;\n"
    "    float y = (vid & 2) ? 2.0 : 0.0;\n"
    "    o.pos = float4(x * 2.0 - 1.0, y * 2.0 - 1.0, 0.5, 1.0);\n"
    "    o.uv = float2(x, 1.0 - y);\n"
    "    return o;\n"
    "}\n";
static const char over_fs_src[] =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "struct fs_in { float2 uv [[user(locn0)]]; };\n"
    "fragment float4 fs_main(fs_in in [[stage_in]],\n"
    "                        texture2d<float> tex [[texture(0)]], sampler smp [[sampler(0)]])\n"
    "{\n"
    "    return tex.sample(smp, in.uv);\n"
    "}\n";
#else
#error "imgui_impl.cc has shaders for SOKOL_GLES3, SOKOL_D3D11 and SOKOL_METAL"
#endif

void over_setup(void)
{
    sg_shader_desc sd{};
    sd.vertex_func.source = over_vs_src;
    sd.vertex_func.entry = "vs_main";
    sd.fragment_func.source = over_fs_src;
    sd.fragment_func.entry = "fs_main";
    sd.views[0].texture.stage = SG_SHADERSTAGE_FRAGMENT;
    sd.views[0].texture.image_type = SG_IMAGETYPE_2D;
    sd.views[0].texture.sample_type = SG_IMAGESAMPLETYPE_FLOAT;
    sd.views[0].texture.hlsl_register_t_n = 0;
    sd.views[0].texture.msl_texture_n = 0;
    sd.samplers[0].stage = SG_SHADERSTAGE_FRAGMENT;
    sd.samplers[0].sampler_type = SG_SAMPLERTYPE_FILTERING;
    sd.samplers[0].hlsl_register_s_n = 0;
    sd.samplers[0].msl_sampler_n = 0;
    sd.texture_sampler_pairs[0].stage = SG_SHADERSTAGE_FRAGMENT;
    sd.texture_sampler_pairs[0].view_slot = 0;
    sd.texture_sampler_pairs[0].sampler_slot = 0;
    sd.texture_sampler_pairs[0].glsl_name = "tex_smp";
    sd.label = "overlay-shader";
    g_over.shd = sg_make_shader(&sd);
    /* Colors that are already multiplied by their alpha go over the window
     * as they are. */
    sg_pipeline_desc pd{};
    pd.shader = g_over.shd;
    pd.colors[0].blend.enabled = true;
    pd.colors[0].blend.src_factor_rgb = SG_BLENDFACTOR_ONE;
    pd.colors[0].blend.dst_factor_rgb = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    pd.colors[0].blend.src_factor_alpha = SG_BLENDFACTOR_ONE;
    pd.colors[0].blend.dst_factor_alpha = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    g_over.pip = sg_make_pipeline(&pd);
    sg_sampler_desc md{};
    md.min_filter = SG_FILTER_NEAREST;
    md.mag_filter = SG_FILTER_NEAREST;
    md.wrap_u = SG_WRAP_CLAMP_TO_EDGE;
    md.wrap_v = SG_WRAP_CLAMP_TO_EDGE;
    g_over.smp = sg_make_sampler(&md);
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
    sg_destroy_pipeline(g_over.pip);
    sg_destroy_shader(g_over.shd);
    sg_destroy_sampler(g_over.smp);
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
    sg_bindings bind{};
    bind.views[0] = g_over.texture;
    bind.samplers[0] = g_over.smp;
    sg_apply_bindings(&bind);
    sg_draw(0, 3, 1);
}
