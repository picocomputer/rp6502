# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""What the terminal is given in term.asm, and what it must answer in
sizes.asm."""

# The slowest things that the console's terminal does.
TERM_OPS = (
    b"x\33[65535b",
    b"\33[4h" + b"y" * 80 + b"\33[4l",
    b"\33[H" + b"\33[80@" * 10 + b"\33[80P" * 10,
    b"\33[1;31;42m\33[2J\33[0m\33[3J",
    b"\33[H" + b"\33[30L" * 5 + b"\33[30M" * 5 + b"\33[30S\33[30T",
    b"\r\n" * 60,
    b"\33]4;1;#ff0000\7" * 10 + b"\33]104\7\33]10;#123456;#000000\7\33]110\7",
    b"\33c",
    b"\33[?1049h\33[?1049l" * 10,
    b"\33[5;25r" + b"\n" * 40 + b"\33[r",
    b"\33[" + b"1;" * 300 + b"m",
    b"\33[38;2;1;2;3;48;5;100;1;4;5m" * 20 + b"\33[0m",
    b"\33[3h\1\2\3\4\5\6\33[3l\33(0lqqk\33(B" * 10,
    b"\33#8",
    b"\33[H\33#6" + b"w" * 40 + b"\r\n\33#3" + b"t" * 40 + b"\r\n\33#4" + b"t" * 40
    + b"\33[2J",
    b"\33[40 @\33[40 A" * 10,
    b"\33[?5h\33[?5l" * 5,
    b"\33[H\33[31;42m" + b"r" * 1600 + b"\33[0m"
    + b"\33]4;1;#00ff00\7\33]4;2;#ff0000\7\33]104\7\33]10;#123456\7\33]110\7" * 8,
    b"\33[H\33V" + b"g" * 80 + b"\33W\33[2J\33[6h\33[2J\33[6l\33[!p",
    b"\33[H\33[1\"q" + b"p" * 80 + b"\33[0\"q\33[?2J\33[?2K\33[2J\33[!p",
    # A program that scrolls sideways a column at a time, with no pause.
    b"\33[H" + b"s" * 400 + b"\33[1 @" * 200,
    b"\33[H" + b"s" * 400 + b"\33[1 A" * 200,
    b"\33[H" + b"s" * 400 + b"\33[1 @\33[1 A" * 100,
    b"x" + b"\33[65535b" * 20,
    # Between left and right margins, where a scroll moves cells: line feeds
    # with no pause, short lines, a long REP and sideways scrolls.
    b"\33[?69h\33[21;60s\33[30;30H" + b"\n" * 200 + b"\33[?69l",
    b"\33[?69h\33[2;79s\33[30;5H" + b"x\n" * 100 + b"\33[?69l",
    b"\33[?69h\33[11;70s\33[5;25r\33[25;11H" + b"ab\r\n" * 100 + b"\33[?69l\33[r",
    b"\33[?69h\33[21;60s\33[1;21Hx" + b"\33[65535b" * 10 + b"\33[?69l",
    b"\33[?69h\33[2;79s\33[15;10H" + b"\33[1 @\33[1 A" * 50 + b"\33[?69l",
    # The worst of them: the margins halve the screen, so every line feed
    # moves 40 columns of 29 rows, on a word boundary and off one.
    b"\33[?69h\33[21;60s\33[30;21H" + b"x\n" * 200 + b"\33[?69l",
    b"\33[?69h\33[22;61s\33[30;22H" + b"x\n" * 200 + b"\33[?69l",
    # The rectangles, over the whole screen.
    b"\33[2*x" + b"\33[1;1;30;80;1;4;5;7$r\33[1;1;30;80;0$t" * 10 + b"\33[*x\33[;;;;0$r",
    (b"\33[88;1;2;30;79$x\33[1;2;30;79$z\33[1;1;30;79;1;1;2;1$v"
     b"\33[1;1;29;80;1;2;1;1$v") * 5 + b"\33[1;2;30;79${" * 5,
)

# The answer to each query of sizes.asm, in its order. An empty one is no
# answer. The console has 30 rows, or 32 on an SXGA display, which {h} stands
# for.
SIZE_ANSWERS = (
    b"\33[8;{h};80t",  # the console
    b"\33[8;30;40t",  # the 320x240 canvas
    b"\33[8;22;40t",  # 22 rows of it
    b"\33[22;3R",  # the cursor at its bottom
    b"\33[8;{h};80t",  # the console again
    b"\33[8;{h};80t",  # a line editor of 132 columns
    b"\33[1;80R",  # the cursor past the last column
    b"\33[3;1R",  # the line editor as it was
    b"",  # quiet
    b"\33[7;1R",  # not quiet
)
