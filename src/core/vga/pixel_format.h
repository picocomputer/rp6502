/*
 * Copyright (c) 2020 Raspberry Pi (Trading) Ltd.
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _CORE_VGA_PIXEL_FORMAT_H_
#define _CORE_VGA_PIXEL_FORMAT_H_

#include <stdint.h>

#define SCANVIDEO_PLANE_COUNT 3

#define SCANVIDEO_ALPHA_PIN 5u
#define SCANVIDEO_ALPHA_MASK (1u << SCANVIDEO_ALPHA_PIN)
#define SCANVIDEO_PIXEL_RSHIFT 0u
#define SCANVIDEO_PIXEL_GSHIFT 6u
#define SCANVIDEO_PIXEL_BSHIFT 11u
#define SCANVIDEO_PIXEL_RCOUNT 5u
#define SCANVIDEO_PIXEL_GCOUNT 5u
#define SCANVIDEO_PIXEL_BCOUNT 5u
#define SCANVIDEO_PIXEL_FROM_RGB8(r, g, b) ((((b) >> 3u) << SCANVIDEO_PIXEL_BSHIFT) | (((g) >> 3u) << SCANVIDEO_PIXEL_GSHIFT) | (((r) >> 3u) << SCANVIDEO_PIXEL_RSHIFT))
#define SCANVIDEO_PIXEL_FROM_RGB5(r, g, b) (((b) << SCANVIDEO_PIXEL_BSHIFT) | ((g) << SCANVIDEO_PIXEL_GSHIFT) | ((r) << SCANVIDEO_PIXEL_RSHIFT))
#define SCANVIDEO_R5_FROM_PIXEL(p) (((p) >> SCANVIDEO_PIXEL_RSHIFT) & 0x1f)
#define SCANVIDEO_G5_FROM_PIXEL(p) (((p) >> SCANVIDEO_PIXEL_GSHIFT) & 0x1f)
#define SCANVIDEO_B5_FROM_PIXEL(p) (((p) >> SCANVIDEO_PIXEL_BSHIFT) & 0x1f)

/* A pixel as a frame a host shows holds it: eight bits a channel, red in
 * the low byte, each five-bit channel's top bits repeated below it, and
 * opaque. */
static inline uint32_t scanvideo_rgba8(uint16_t px)
{
    uint32_t r5 = SCANVIDEO_R5_FROM_PIXEL(px);
    uint32_t g5 = SCANVIDEO_G5_FROM_PIXEL(px);
    uint32_t b5 = SCANVIDEO_B5_FROM_PIXEL(px);
    uint32_t r = (r5 << 3) | (r5 >> 2);
    uint32_t g = (g5 << 3) | (g5 >> 2);
    uint32_t b = (b5 << 3) | (b5 >> 2);
    return r | (g << 8) | (b << 16) | 0xFF000000u;
}

#endif /* _CORE_VGA_PIXEL_FORMAT_H_ */
