/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

module tb_pbridge (
    input logic clk_74a,
    input logic arst_n,
    input logic bridge_wr,
    input logic [31:0] bridge_addr,
    input logic [31:0] bridge_wr_data,
    input logic dataslot_allcomplete,
    input logic dataslot_update,
    input logic dataslot_requestwrite,
    input logic [15:0] dataslot_requestwrite_id,
    output logic [7:0] tb_pbridge_upd_n,
    output logic tb_pbridge_rom_coming,
    input logic reset_n,
    output logic [9:0] tb_pbridge_dt_addr,
    input logic [31:0] datatable_q,
    input logic [31:0] cont1_key,
    input logic [31:0] cont1_joy,
    input logic [15:0] cont1_trig,
    input logic [31:0] cont2_key,
    input logic [31:0] cont2_joy,
    input logic [15:0] cont2_trig,
    input logic [31:0] cont3_key,
    input logic [31:0] cont3_joy,
    input logic [15:0] cont3_trig,
    input logic [31:0] cont4_key,
    input logic [31:0] cont4_joy,
    input logic [15:0] cont4_trig,
    input logic [31:0] rtc_epoch,
    input logic rtc_valid,

    input logic clk_sys,
    input logic rst_n,
    output logic tb_pbridge_run,
    output logic tb_pbridge_w_queued,
    output logic tb_pbridge_slot_set,
    output logic [31:0] tb_pbridge_slot_len,
    output logic [31:0] tb_pbridge_cont1_key,
    output logic [31:0] tb_pbridge_cont1_joy,
    output logic [15:0] tb_pbridge_cont1_trig,
    output logic [31:0] tb_pbridge_cont2_key,
    output logic [31:0] tb_pbridge_cont2_joy,
    output logic [15:0] tb_pbridge_cont2_trig,
    output logic [31:0] tb_pbridge_cont3_key,
    output logic [31:0] tb_pbridge_cont3_joy,
    output logic [15:0] tb_pbridge_cont3_trig,
    output logic [31:0] tb_pbridge_cont4_key,
    output logic [31:0] tb_pbridge_cont4_joy,
    output logic [15:0] tb_pbridge_cont4_trig,
    output logic tb_pbridge_ready,
    output logic [31:0] tb_pbridge_set_tz,
    output logic [31:0] tb_pbridge_set_tz_min,
    output logic [31:0] tb_pbridge_set_tz_sign,
    output logic [31:0] tb_pbridge_set_kb,
    output logic [31:0] tb_pbridge_rtc_epoch,
    output logic tb_pbridge_rtc_valid,

    input logic rd_pend,
    input logic [23:0] rd_addr,
    output logic [31:0] tb_pbridge_rword,
    output logic tb_pbridge_rvalid,

    input logic line_pend,
    input logic line_we,
    input logic [21:0] line_addr,
    input logic [127:0] line_wdata,
    output logic [127:0] tb_pbridge_line_rdata,
    output logic tb_pbridge_line_done
);

    logic dt_busy;
    logic [3:0][31:0] cont_key_s, cont_joy_s;
    logic [3:0][15:0] cont_trig_s;
    always_comb begin
        {tb_pbridge_cont4_key, tb_pbridge_cont3_key,
         tb_pbridge_cont2_key, tb_pbridge_cont1_key} = cont_key_s;
        {tb_pbridge_cont4_joy, tb_pbridge_cont3_joy,
         tb_pbridge_cont2_joy, tb_pbridge_cont1_joy} = cont_joy_s;
        {tb_pbridge_cont4_trig, tb_pbridge_cont3_trig,
         tb_pbridge_cont2_trig, tb_pbridge_cont1_trig} = cont_trig_s;
    end
    logic w_avail, w_take;
    logic [24:0] w_addr;
    logic [15:0] w_data;

    pocket_bridge bridge (
        .clk_74a(clk_74a),
        .arst_n(arst_n),
        .bridge_wr(bridge_wr),
        .bridge_addr(bridge_addr),
        .bridge_wr_data(bridge_wr_data),
        .dataslot_allcomplete(dataslot_allcomplete),
        .dataslot_update(dataslot_update),
        .dataslot_requestwrite(dataslot_requestwrite),
        .dataslot_requestwrite_id(dataslot_requestwrite_id),
        .pocket_bridge_upd_n(tb_pbridge_upd_n),
        .pocket_bridge_rom_coming(tb_pbridge_rom_coming),
        .reset_n(reset_n),
        .pocket_bridge_dt_addr(tb_pbridge_dt_addr),
        .pocket_bridge_dt_busy(dt_busy),
        .datatable_q(datatable_q),
        .cont_key({cont4_key, cont3_key, cont2_key, cont1_key}),
        .cont_joy({cont4_joy, cont3_joy, cont2_joy, cont1_joy}),
        .cont_trig({cont4_trig, cont3_trig, cont2_trig, cont1_trig}),
        .clk_sys(clk_sys),
        .sdram_ready(tb_pbridge_ready),
        .w_take(w_take),
        .pocket_bridge_w_avail(w_avail),
        .pocket_bridge_w_queued(tb_pbridge_w_queued),
        .pocket_bridge_w_addr(w_addr),
        .pocket_bridge_w_data(w_data),
        .pocket_bridge_run(tb_pbridge_run),
        .pocket_bridge_slot_set(tb_pbridge_slot_set),
        .pocket_bridge_slot_len(tb_pbridge_slot_len),
        .pocket_bridge_cont_key(cont_key_s),
        .pocket_bridge_cont_joy(cont_joy_s),
        .pocket_bridge_cont_trig(cont_trig_s),
        .pocket_bridge_set_tz(tb_pbridge_set_tz),
        .pocket_bridge_set_tz_min(tb_pbridge_set_tz_min),
        .pocket_bridge_set_tz_sign(tb_pbridge_set_tz_sign),
        .pocket_bridge_set_kb(tb_pbridge_set_kb),
        .rtc_epoch(rtc_epoch),
        .rtc_valid(rtc_valid),
        .pocket_bridge_rtc_epoch(tb_pbridge_rtc_epoch),
        .pocket_bridge_rtc_valid(tb_pbridge_rtc_valid)
    );

    logic cke;
    logic [12:0] a;
    logic [1:0] ba;
    logic [1:0] dqm;
    logic ras_n, cas_n, we_n;
    logic [15:0] dq_c2m, dq_m2c;
    logic dq_oe;

    pocket_sdram ctrl (
        .clk(clk_sys),
        .pll_locked(1'b1),
        .rd_pend(rd_pend),
        .rd_addr(rd_addr),
        .pocket_sdram_rword(tb_pbridge_rword),
        .pocket_sdram_rvalid(tb_pbridge_rvalid),
        .w_avail(w_avail),
        .w_addr(w_addr),
        .w_data(w_data),
        .w_mask(2'b11),
        .pocket_sdram_wtake(w_take),
        .line_pend(line_pend),
        .line_we(line_we),
        .line_addr(line_addr),
        .line_wdata(line_wdata),
        .pocket_sdram_line_rdata(tb_pbridge_line_rdata),
        .pocket_sdram_line_done(tb_pbridge_line_done),
        .pocket_sdram_ready(tb_pbridge_ready),
        .dram_cke(cke),
        .dram_a(a),
        .dram_ba(ba),
        .dram_dqm(dqm),
        .dram_ras_n(ras_n),
        .dram_cas_n(cas_n),
        .dram_we_n(we_n),
        .dram_dq_out(dq_c2m),
        .dram_dq_oe(dq_oe),
        .dram_dq_in(dq_m2c)
    );

    logic [31:0] refreshes;
    logic [31:0] sref_clocks;
    sdram_model chip (
        .clk(~clk_sys),
        .rst_n(rst_n),
        .cke(cke),
        .a(a),
        .ba(ba),
        .ras_n(ras_n),
        .cas_n(cas_n),
        .we_n(we_n),
        .dqm(dqm),
        .dq_in(dq_c2m),
        .dq_oe(dq_oe),
        .dq_out(dq_m2c),
        .sdram_model_refreshes(refreshes),
        .sdram_model_sref_clocks(sref_clocks)
    );

    /* verilator lint_off UNUSEDSIGNAL */
    logic unused_tb_pbridge;
    always_comb unused_tb_pbridge = ^{refreshes, sref_clocks,
                                      dt_busy};
    /* verilator lint_on UNUSEDSIGNAL */

endmodule
