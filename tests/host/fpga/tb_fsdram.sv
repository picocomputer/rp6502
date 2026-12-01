/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * fpga_sdram and the chip a host gives it, with the controller's own
 * CKE and DQM.
 */

module tb_fsdram #(
    /* An int, so a bench sets it with a plain -G number. */
    parameter int COL_W = 10
) (
    input logic clk,
    input logic rst_n,

    input logic rd_pend,
    input logic [COL_W+13:0] rd_addr,
    output logic [31:0] tb_fsdram_rword,
    output logic tb_fsdram_rvalid,

    input logic w_avail,
    input logic [COL_W+14:0] w_addr,
    input logic [15:0] w_data,
    input logic [1:0] w_mask,
    output logic tb_fsdram_wtake,

    input logic line_pend,
    input logic line_we,
    input logic [COL_W+11:0] line_addr,
    input logic [127:0] line_wdata,
    output logic [127:0] tb_fsdram_line_rdata,
    output logic tb_fsdram_line_done,

    output logic tb_fsdram_ready,
    output logic [31:0] tb_fsdram_refreshes,
    output logic [31:0] tb_fsdram_sref_clocks
);

    logic cke;
    logic [12:0] a;
    logic [1:0] ba;
    logic [1:0] dqm;
    logic ras_n, cas_n, we_n;
    logic [15:0] dq_c2m, dq_m2c;
    logic dq_oe;

    fpga_sdram #(
        .COL_W(COL_W)
    ) ctrl (
        .clk(clk),
        .pll_locked(1'b1),
        .rd_pend(rd_pend),
        .rd_addr(rd_addr),
        .fpga_sdram_rword(tb_fsdram_rword),
        .fpga_sdram_rvalid(tb_fsdram_rvalid),
        .w_avail(w_avail),
        .w_addr(w_addr),
        .w_data(w_data),
        .w_mask(w_mask),
        .fpga_sdram_wtake(tb_fsdram_wtake),
        .line_pend(line_pend),
        .line_we(line_we),
        .line_addr(line_addr),
        .line_wdata(line_wdata),
        .fpga_sdram_line_rdata(tb_fsdram_line_rdata),
        .fpga_sdram_line_done(tb_fsdram_line_done),
        .fpga_sdram_ready(tb_fsdram_ready),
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

    sdram_model #(
        .COL_W(COL_W)
    ) chip (
        .clk(~clk),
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
        .sdram_model_refreshes(tb_fsdram_refreshes),
        .sdram_model_sref_clocks(tb_fsdram_sref_clocks)
    );

endmodule
