# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""The texts that wide.asm and dcon.asm print and hil.py looks for."""

# The rows of the terminal on the 640x360 canvas.
WIDE_ROWS = 22


def wide_line(row):
    return f"hil wide {row:02} of {WIDE_ROWS}: The quick brown fox jumps over the lazy dog."


# Numbered lines, so a capture shows a gap, then "done". At 115200 baud they
# take about 0.75 s.
DCON_LINES = 128
DCON_TEXT = " 0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ\r\n"


def dcon_output():
    return "".join(f"{n:02X}{DCON_TEXT}" for n in range(DCON_LINES)) + "done\r\n"

# The file of tput.asm, and the block sizes that it times.
TPUT_FILE = "hil-tput.tmp"
# The bytes in a block, for each row of the table.
TPUT_SIZES = (512, 1024, 2048, 4096, 8192, 16384)
