/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * What imgui_impl.cc has beside sokol_imgui: the overlay as a texture, which
 * is drawn into only when the overlay changes and laid over the window at
 * every present.
 */

#ifndef _HOST_SOKOL_DBG_IMGUI_IMPL_H_
#define _HOST_SOKOL_DBG_IMGUI_IMPL_H_

/* Once sokol_gfx is up. sokol_imgui is to be set up with
 * write_alpha_channel, which the texture's alpha comes of. */
void over_setup(void);
void over_discard(void);

/* Outside a pass, after ImGui's frame: draws the frame into the texture,
 * which is made to be width by height pixels. */
void over_draw(int width, int height);

/* In the window's pass: the texture over all of it. Nothing before the
 * first over_draw. */
void over_show(void);

#endif /* _HOST_SOKOL_DBG_IMGUI_IMPL_H_ */
