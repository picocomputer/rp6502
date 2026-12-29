# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""What the sound tests measure in the recordings of the script command wav.
They are 48 kHz, 800 samples to a frame."""

import struct
import wave

FRAME = 800
# In these recordings one PSG voice at full volume peaks near 9,200, and one
# OPL2 voice near 5,000 with its feedback, both over LOUD.
LOUD = 2048


def mono(path):
    """The wav's samples, left and right averaged."""
    with wave.open(path, "rb") as w:
        shape = (w.getnchannels(), w.getsampwidth(), w.getframerate())
        pcm = w.readframes(w.getnframes())
    if shape != (2, 2, 48000):
        raise ValueError(f"{path} is {shape}")
    return [(left + right) / 2 for left, right in struct.iter_unpack("<2h", pcm)]


def peaks(m):
    """The loudest sample of each frame."""
    return [max(abs(v) for v in m[i:i + FRAME]) for i in range(0, len(m), FRAME)]


def onset(p):
    """The first frame that is not silent, or -1."""
    return next((i for i, v in enumerate(p) if v), -1)


def crossings(m):
    """Swings through a gate of 512 each way, the way the C tests count."""
    cross, side = 0, 0
    for v in m:
        if v > 512:
            cross += side < 0
            side = 1
        elif v < -512:
            cross += side > 0
            side = -1
    return cross


def hertz(m):
    """The frequency of a tone, from its swings."""
    return crossings(m) / 2 * 48000 / len(m)
