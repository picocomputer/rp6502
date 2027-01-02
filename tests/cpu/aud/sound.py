# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""What the machine plays, for the tests of the sound programs."""

import array
import wave

FRAME = 800  # the samples of a frame


class Sound:
    """left and right are arrays of samples from -32768 to 32767."""

    def __init__(self, left, right):
        self.left, self.right = left, right

    def peaks(self):
        """The loudest sample of each frame, from either side. 0 is silence."""
        # The recording can be a sample longer or shorter than its frames.
        ends = range(0, len(self.left) + 2, FRAME)
        return [max(max(map(abs, side[start:end])) for side in (self.left, self.right))
                for start, end in zip(ends, ends[1:])]

    def hertz(self):
        """The frequency of a plain tone that plays all the time, or 0."""
        both = [left + right for left, right in zip(self.left, self.right)]
        gate = max(map(abs, both)) / 4
        rises, low = [], False
        for i, v in enumerate(both):
            if v < -gate:
                low = True
            elif v > gate and low:
                rises.append(i)
                low = False
        return (len(rises) - 1) * FRAME * 60 / (rises[-1] - rises[0]) if len(rises) > 1 else 0


def record(emu, frames=1):
    """Runs so many frames and returns what they play."""
    emu(f'wav "sound.wav" {frames}')
    with wave.open("sound.wav") as w:
        assert w.getframerate() == FRAME * 60, w.getparams()
        samples = array.array("h", w.readframes(w.getnframes()))
    return Sound(samples[0::2], samples[1::2])
