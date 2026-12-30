/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "host/sokol/cli/wav.h"
#include "osal/os.h"
#include <stdatomic.h>
#include <stdio.h>

static atomic_flag wav_busy = ATOMIC_FLAG_INIT; /* a lock for what is below */
static FILE *wav_file;
static uint32_t wav_count, wav_rate; /* the samples that it has, and their rate */

static _Atomic bool wav_device;

static void wav_lock(void)
{
    while (atomic_flag_test_and_set_explicit(&wav_busy, memory_order_acquire))
        ;
}

static void wav_unlock(void) { atomic_flag_clear_explicit(&wav_busy, memory_order_release); }

static void wav_put_le(FILE *f, uint32_t v, int bytes)
{
    for (int i = 0; i < bytes; i++)
        fputc((int)(v >> (8 * i)) & 0xFF, f);
}

static void wav_header(FILE *f, uint32_t count, uint32_t rate)
{
    fwrite("RIFF", 1, 4, f);
    wav_put_le(f, 36 + count * 4, 4);
    fwrite("WAVEfmt ", 1, 8, f);
    wav_put_le(f, 16, 4);
    wav_put_le(f, 1, 2); /* PCM */
    wav_put_le(f, 2, 2); /* stereo */
    wav_put_le(f, rate, 4);
    wav_put_le(f, rate * 4, 4);
    wav_put_le(f, 4, 2);
    wav_put_le(f, 16, 2);
    fwrite("data", 1, 4, f);
    wav_put_le(f, count * 4, 4);
}

bool wav_open(const char *path)
{
    FILE *f = os_fopen(path, "wb");
    if (!f)
        return false;
    wav_header(f, 0, 0); /* its place */
    wav_lock();
    wav_file = f;
    wav_count = wav_rate = 0;
    wav_unlock();
    return true;
}

bool wav_close(void)
{
    wav_lock();
    FILE *f = wav_file;
    wav_file = NULL;
    wav_unlock();
    fseek(f, 0, SEEK_SET);
    wav_header(f, wav_count, wav_rate);
    const bool failed = ferror(f);
    return !fclose(f) && !failed;
}

void wav_put(const float *samples, int count, uint32_t rate)
{
    wav_lock();
    if (wav_file)
    {
        /* aud_render divides a 16-bit sample by 32768, so this gives it back
         * exactly. */
        for (int i = 0; i < count * 2; i++)
            wav_put_le(wav_file, (uint16_t)(int16_t)(samples[i] * 32768.0f), 2);
        wav_count += (uint32_t)count;
        wav_rate = rate;
    }
    wav_unlock();
}

void wav_play(const float *samples, int count, uint32_t rate)
{
    atomic_store(&wav_device, true);
    wav_put(samples, count, rate);
}

bool wav_played(void) { return atomic_load(&wav_device); }
