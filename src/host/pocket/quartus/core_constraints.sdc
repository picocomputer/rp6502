#
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
#
# The PLL's outputs are in no group. The machine's clocks, clk_a2 and
# clk_ph beside clk_sys, cross synchronously, and one group holding all
# of the PLL's outputs would cut every path between them and clk_74a.
# The machine's sync.sdc cuts the path into each synchronizer's first
# flop, pocket.sdc bounds the Gray-coded nets into them and the data that
# crosses beside a toggle or through pocket_word, and the rest of those
# paths are timed. bridge_spiclk, the bridge's SPI clock, and
# clk_74a have no relation, and Analogue's io_bridge_peripheral takes
# each across to the other through synchronizers. Nothing is clocked by
# clk_74b.
#

set_clock_groups -asynchronous \
 -group { bridge_spiclk } \
 -group { clk_74a }
