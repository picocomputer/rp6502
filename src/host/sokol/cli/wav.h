/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef _HOST_SOKOL_CLI_WAV_H_
#define _HOST_SOKOL_CLI_WAV_H_

#include <stdbool.h>
#include <stdint.h>

/* One WAV file at a time, 16 bits stereo. False when it can't be written. */
bool wav_open(const char *path);
bool wav_close(void);

/* The next samples, both channels of each, at a rate that stays the same. Without a
 * file they go nowhere. */
void wav_put(const float *samples, int count, uint32_t rate);

/* The same from a sound device that plays them, on its own thread. wav_played says
 * that there is one, so that nothing else has to make the sound. */
void wav_play(const float *samples, int count, uint32_t rate);
bool wav_played(void);

#endif /* _HOST_SOKOL_CLI_WAV_H_ */
