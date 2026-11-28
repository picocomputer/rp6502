# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
#
# The core's own constraints. sys/sys_top.sdc derives every clock, the
# outputs of rtl/pll among them, puts the three in one clock group, apart
# from sys/'s own clocks, and derives their uncertainty. Nothing crosses
# from clk_sys into CLK_VIDEO, which is clk_sys. src/core/sys/wiring.sdc,
# in rtl/, holds the machine's multicycles.

# SDRAM_CLK is clk_sys inverted by the DDR output register RP6502.sv
# drives it from, and the SDRAM samples its inputs on SDRAM_CLK as it
# arrives at the chip, so the generated clock is declared at the pad. It
# is in none of sys_top.sdc's groups, so its paths are timed against
# clk_sys, the clock that launches and captures them.
create_generated_clock -name SDRAM_CLK -invert \
    -source [get_pins {*|pll|pll_inst|altera_pll_i|general[0].gpll~PLL_OUTPUT_COUNTER|divclk}] \
    [get_ports {SDRAM_CLK}]

# The delays are pocket.sdc's, the chip's inputs set up 2.0 ns before its
# clock and held 1.0 ns after it, and its data valid 6.0 ns after its
# clock and held 2.5 ns, with 1.5 ns more on each maximum: the SDRAM
# board sits on the GPIO header, and its connector and traces are longer
# than the Pocket's. SDRAM_nCS and SDRAM_CKE are tied, so they have no
# path to time.
set sdram_out [get_ports {SDRAM_A[*] SDRAM_BA[*] SDRAM_DQ[*] SDRAM_DQML \
    SDRAM_DQMH SDRAM_nWE SDRAM_nCAS SDRAM_nRAS}]
set_output_delay -clock SDRAM_CLK -max  3.5 $sdram_out
set_output_delay -clock SDRAM_CLK -min -1.0 $sdram_out
set_input_delay  -clock SDRAM_CLK -max  7.5 [get_ports {SDRAM_DQ[*]}]
set_input_delay  -clock SDRAM_CLK -min  2.5 [get_ports {SDRAM_DQ[*]}]

# fpga_sdram's dq_cap takes SDRAM_DQ on every falling edge of clk_sys,
# and nothing else is fed by the pins. SDRAM_CLK rises exactly on that
# edge, so a word that one SDRAM_CLK edge launches is latched on the next,
# a full period later, 19.84 ns, the analyzer's own choice, and the hold
# check is against the launch edge itself. Unlike the Pocket's, whose PLL
# shift is a picosecond short of half a period, this needs no multicycle.
