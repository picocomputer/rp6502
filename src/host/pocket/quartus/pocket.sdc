# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

# The host creates the clocks, so the clock policy is the host's too.
# apf_constraints.sdc only derives the PLL's clocks, and this is the
# project's one call.
derive_clock_uncertainty

# dram_clk is clk_dram forwarded through a DDR output cell, and clk_dram
# runs half a clk_sys period behind clk_sys. The SDRAM samples its inputs
# on dram_clk as it arrives at the chip, so the generated clock is
# declared at the pad.
create_generated_clock -name dram_clk_pin \
    -source [get_pins {ic|pll|pll|general[2].gpll~PLL_OUTPUT_COUNTER|divclk}] \
    [get_ports {dram_clk}]

set dram_out [get_ports {dram_a[*] dram_ba[*] dram_dq[*] dram_dqm[*] \
    dram_cke dram_ras_n dram_cas_n dram_we_n}]
set_output_delay -clock dram_clk_pin -max  2.0 $dram_out
set_output_delay -clock dram_clk_pin -min -1.0 $dram_out
set_input_delay  -clock dram_clk_pin -max  6.0 [get_ports {dram_dq[*]}]
set_input_delay  -clock dram_clk_pin -min  2.5 [get_ports {dram_dq[*]}]

# pocket_sdram's dq_cap takes dram_dq on every falling edge of
# clk_sys, and nothing else is fed by the pins. The falling edge of
# clk_sys is the rising edge of dram_clk, so a word that one
# dram_clk_pin edge launches is latched on the next, a full period
# later: 19.84 ns, less the 6.0 ns input delay and the time dram_clk
# takes to reach its pad. The PLL's shift is 9920 ps where half a
# period is 9920.6, so on paper a falling edge of clk_sys comes
# 1 ps after the launch and the analyzer would time the capture
# against that one. The setup multicycle of two names the edge a
# period later. No hold multicycle goes with it: the hold check is
# then the edge before the capture, which is the 1 ps edge, so the
# word must not change until 1 ps after its own launch. The chip
# holds it 2.5 ns, the minimum input delay.
set_multicycle_path -setup -from [get_ports {dram_dq[*]}] \
    -to [get_registers {*pocket_sdram*dq_cap*}] 2

# Every crossing passes through sync.sv, whose first flop sync.sdc cuts.
# A Gray-coded value changes one bit per clock of its writer, so a sample
# holds the old value or the new one as long as its bits reach the first
# flops within a period of each other. The cut leaves set_net_delay in
# force, and it bounds each bit's net from its register to the first flop
# to 0.8 of the faster of the two clocks: the pointers of the bridge's and
# the audio's queues in pocket_fifo, and pocket_bridge's count of slot
# updates. The video's queue goes from clk_sys to clk_vid, which the PLL
# makes at half clk_sys, so the analyzer times it as any path and it has
# no synchronizer.
set_net_delay -max -get_value_from_clock_period min_clock_period \
    -value_multiplier 0.8 \
    -from [get_registers {*|pocket_fifo:*|*wr_gray[*] \
        *|pocket_fifo:*|*rd_gray[*] *|pocket_bridge:*|upd_g_74[*]}] \
    -to [get_registers {*|sync:*|stage[0][*]}]

# pocket_word passes a word whole: hold changes only on the clk_74a edge
# that flips req, and is copied on clk_sys only after the flip has passed
# two synchronizer flops, then held until the flip has come back. The path
# is bounded to one clk_74a period rather than cut, so hold is stable
# before it is copied: the pads, the host's time zone and keyboard words,
# and the RTC.
set_max_delay -from [get_registers {*|pocket_word:*|hold[*]}] \
    -to [get_registers {*|pocket_word:*|copy[*]}] 13.468
set_min_delay -from [get_registers {*|pocket_word:*|hold[*]}] \
    -to [get_registers {*|pocket_word:*|copy[*]}] 0

# pocket_fifo's entries are written into an MLAB on the writer's clock and
# read without a register on the reader's. The analyzer has no path from
# a write through the MLAB to its read data, so there is nothing here to
# bound: the reader reaches an entry only once the write pointer that
# covers it has crossed, a period or more after the write, which
# pocket_fifo.sv explains.

# Outside reset, slot_size changes only on the clk_74a edge that flips
# settle_t, and it is loaded into pocket_bridge_slot_len only after
# settle_t has passed its synchronizer. The path is bounded to one
# clk_74a period rather than cut, so slot_size is stable before that
# load.
set_max_delay -from [get_registers {*pocket_bridge*|slot_size[*]}] \
    -to [get_registers {*pocket_bridge*|pocket_bridge_slot_len[*]}] 13.468
set_min_delay -from [get_registers {*pocket_bridge*|slot_size[*]}] \
    -to [get_registers {*pocket_bridge*|pocket_bridge_slot_len[*]}] 0

# pocket_file's command parameters and r_op are read on clk_74a only
# after go_t has passed its synchronizer, and r_op changes on the
# same clk_sys edge that flips go_t. Each path is bounded to one clk_74a
# period rather than cut, so a value written with or before the toggle is
# stable when it is read. The bounds end at clk_74a rather than at a
# register because core_bridge_cmd also registers the parameters.
set_max_delay -from [get_registers {*pocket_file*|pocket_file_id[*]}] \
    -to [get_clocks {clk_74a}] 13.468
set_min_delay -from [get_registers {*pocket_file*|pocket_file_id[*]}] \
    -to [get_clocks {clk_74a}] 0
set_max_delay -from [get_registers {*pocket_file*|pocket_file_slotoffset[*]}] \
    -to [get_clocks {clk_74a}] 13.468
set_min_delay -from [get_registers {*pocket_file*|pocket_file_slotoffset[*]}] \
    -to [get_clocks {clk_74a}] 0
set_max_delay -from [get_registers {*pocket_file*|pocket_file_bridgeaddr[*]}] \
    -to [get_clocks {clk_74a}] 13.468
set_min_delay -from [get_registers {*pocket_file*|pocket_file_bridgeaddr[*]}] \
    -to [get_clocks {clk_74a}] 0
set_max_delay -from [get_registers {*pocket_file*|pocket_file_length[*]}] \
    -to [get_clocks {clk_74a}] 13.468
set_min_delay -from [get_registers {*pocket_file*|pocket_file_length[*]}] \
    -to [get_clocks {clk_74a}] 0
set_max_delay -from [get_registers {*pocket_file*|r_op[*]}] \
    -to [get_clocks {clk_74a}] 13.468
set_min_delay -from [get_registers {*pocket_file*|r_op[*]}] \
    -to [get_clocks {clk_74a}] 0

# The savestate read crosses in both directions. pocket_sst writes the
# requested index into ask on the clk_74a edge that flips ask_t, and its
# clk_sys side loads fetch_idx from it only after ask_t has passed two
# synchronizer flops. That side loads word on the clk_sys edge that flips
# got_t, and the clk_74a side loads hold from it only after got_t has
# passed two synchronizer flops. The firmware's answers cross the same
# way: save_err and load_err change on the clk_sys edge that flips
# save_ans_t or load_ans_t, and are read on clk_74a only after that flip
# has passed two synchronizer flops. Each path is bounded to one clk_74a
# period rather than cut, so each value is stable before it is loaded.
set_max_delay -from [get_registers {*pocket_sst*|ask[*]}] \
    -to [get_registers {*pocket_sst*|fetch_idx[*]}] 13.468
set_min_delay -from [get_registers {*pocket_sst*|ask[*]}] \
    -to [get_registers {*pocket_sst*|fetch_idx[*]}] 0
set_max_delay -from [get_registers {*pocket_sst*|word[*]}] \
    -to [get_registers {*pocket_sst*|hold[*]}] 13.468
set_min_delay -from [get_registers {*pocket_sst*|word[*]}] \
    -to [get_registers {*pocket_sst*|hold[*]}] 0
set_max_delay -from [get_registers {*pocket_sst*|save_err}] \
    -to [get_registers {*pocket_sst*|save_bad}] 13.468
set_min_delay -from [get_registers {*pocket_sst*|save_err}] \
    -to [get_registers {*pocket_sst*|save_bad}] 0
set_max_delay -from [get_registers {*pocket_sst*|load_err}] \
    -to [get_registers {*pocket_sst*|load_ok *pocket_sst*|load_bad}] 13.468
set_min_delay -from [get_registers {*pocket_sst*|load_err}] \
    -to [get_registers {*pocket_sst*|load_ok *pocket_sst*|load_bad}] 0

# pocket_file copies err_q, tmo_q, result_q and wrote_q into its clk_sys
# registers only after ret_t has passed two synchronizer flops. Each path
# is bounded to one clk_74a period rather than cut, so each value is
# stable before it is copied.
set_max_delay -from [get_registers {*pocket_file*|err_q[*]}] \
    -to [get_registers {*pocket_file*|r_err[*]}] 13.468
set_min_delay -from [get_registers {*pocket_file*|err_q[*]}] \
    -to [get_registers {*pocket_file*|r_err[*]}] 0
set_max_delay -from [get_registers {*pocket_file*|tmo_q}] \
    -to [get_registers {*pocket_file*|tmo_flag}] 13.468
set_min_delay -from [get_registers {*pocket_file*|tmo_q}] \
    -to [get_registers {*pocket_file*|tmo_flag}] 0
set_max_delay -from [get_registers {*pocket_file*|result_q[*]}] \
    -to [get_registers {*pocket_file*|r_result[*]}] 13.468
set_min_delay -from [get_registers {*pocket_file*|result_q[*]}] \
    -to [get_registers {*pocket_file*|r_result[*]}] 0
set_max_delay -from [get_registers {*pocket_file*|wrote_q}] \
    -to [get_registers {*pocket_file*|wrote_flag}] 13.468
set_min_delay -from [get_registers {*pocket_file*|wrote_q}] \
    -to [get_registers {*pocket_file*|wrote_flag}] 0
