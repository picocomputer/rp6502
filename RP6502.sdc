# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
#
# The core's own constraints, in Template_MiSTer's place for them, of
# which it needs none. sys/sys_top.sdc derives every clock, the outputs
# of rtl/pll among them, puts the three in one clock group, apart from
# sys/'s own clocks, and derives their uncertainty. Nothing crosses from
# clk_sys into CLK_VIDEO, which is clk_sys. src/core/sys/wiring.sdc, in
# rtl/, holds the machine's multicycles, and sync.sdc beside it the cut
# into every synchronizer's first flop.
