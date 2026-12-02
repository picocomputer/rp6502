/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The MiSTer's memory as mister_core wires it: mister_mem, with wiring's
 * staging and line ports and the boot loader's writer, in front of
 * mister_ddr, the DDR3's port, which window 6 of the host window shares.
 * The test is wiring, the boot loader, the soft CPU's reset, Load ROM's
 * fence and sys_top's RESET, through mister_core's synchronizer, and the
 * DDR3 behind the port (tb_mainss.h).
 */

module tb_mddr
    import mem_pkg::*;
#(
    /* The cache's line, in the soft CPU's words, as mister_core has it. */
    localparam int LINE_WORDS = 8
) (
    input logic clk,
    input logic rst_n,
    input logic fence,
    input logic sys_reset,

    input logic stage_pend,
    input logic stage_we,
    input logic [27:0] stage_addr,
    input logic [31:0] stage_wdata,
    input logic [3:0] stage_wstrb,
    output logic tb_mddr_stage_stall,
    output logic [31:0] tb_mddr_stage_word,

    input logic line_pend,
    input logic line_we,
    input logic [MEM_AW-$clog2(LINE_WORDS)-1:0] line_addr,
    input logic [32*LINE_WORDS-1:0] line_wdata,
    output logic [32*LINE_WORDS-1:0] tb_mddr_line_rdata,
    output logic tb_mddr_line_done,

    input logic x_avail,
    input logic [MEM_AW:0] x_addr,
    input logic [15:0] x_data,
    output logic tb_mddr_x_take,

    input logic [15:0] host_addr,
    input logic host_we,
    input logic [31:0] host_wdata,
    input logic [3:0] host_wstrb,
    input logic dc_stb,
    output logic tb_mddr_stall,
    output logic [31:0] tb_mddr_rdata,
    output logic tb_mddr_idle,

    output logic [28:0] tb_mddr_addr,
    output logic [7:0] tb_mddr_burstcnt,
    output logic [63:0] tb_mddr_din,
    output logic [7:0] tb_mddr_be,
    output logic tb_mddr_rd,
    output logic tb_mddr_we,
    input logic ddr_busy,
    input logic [63:0] ddr_dout,
    input logic ddr_dout_ready
);

    logic mem_req, mem_we, mem_take, mem_rvalid, mem_rlast, mem_rdrop;
    logic [28:0] mem_addr;
    logic [7:0] mem_beats, mem_be;
    logic [32*LINE_WORDS-1:0] mem_wdata;
    logic [63:0] mem_rdata;

    mister_mem #(.LINE_WORDS(LINE_WORDS)) mem (
        .clk(clk),
        .rst_n(rst_n),
        .fence(fence),
        .stage_pend(stage_pend),
        .stage_we(stage_we),
        .stage_addr(stage_addr),
        .stage_wdata(stage_wdata),
        .stage_wstrb(stage_wstrb),
        .mister_mem_stage_stall(tb_mddr_stage_stall),
        .mister_mem_stage_word(tb_mddr_stage_word),
        .line_pend(line_pend),
        .line_we(line_we),
        .line_addr(line_addr),
        .line_wdata(line_wdata),
        .mister_mem_line_rdata(tb_mddr_line_rdata),
        .mister_mem_line_done(tb_mddr_line_done),
        .x_avail(x_avail),
        .x_addr(x_addr),
        .x_data(x_data),
        .mister_mem_x_take(tb_mddr_x_take),
        .mister_mem_req(mem_req),
        .mister_mem_we(mem_we),
        .mister_mem_addr(mem_addr),
        .mister_mem_beats(mem_beats),
        .mister_mem_be(mem_be),
        .mister_mem_wdata(mem_wdata),
        .ddr_take(mem_take),
        .ddr_rvalid(mem_rvalid),
        .ddr_rlast(mem_rlast),
        .ddr_rdrop(mem_rdrop),
        .ddr_rdata(mem_rdata)
    );

    logic sys_reset_s;
    sync #(.INIT(1'b1)) sys_reset_sync (.clk(clk), .d(sys_reset),
        .q(sys_reset_s));

    mister_ddr #(.LINE_WORDS(LINE_WORDS)) ddr (
        .clk(clk),
        .sys_reset_s(sys_reset_s),
        .mem_req(mem_req),
        .mem_we(mem_we),
        .mem_addr(mem_addr),
        .mem_beats(mem_beats),
        .mem_be(mem_be),
        .mem_wdata(mem_wdata),
        .mister_ddr_mem_take(mem_take),
        .mister_ddr_mem_rvalid(mem_rvalid),
        .mister_ddr_mem_rlast(mem_rlast),
        .mister_ddr_mem_rdrop(mem_rdrop),
        .mister_ddr_mem_rdata(mem_rdata),
        .host_addr(host_addr),
        .host_we(host_we),
        .host_wdata(host_wdata),
        .host_wstrb(host_wstrb),
        .dc_stb(dc_stb),
        .mister_ddr_stall(tb_mddr_stall),
        .mister_ddr_rdata(tb_mddr_rdata),
        .mister_ddr_idle(tb_mddr_idle),
        .mister_ddr_addr(tb_mddr_addr),
        .mister_ddr_burstcnt(tb_mddr_burstcnt),
        .mister_ddr_din(tb_mddr_din),
        .mister_ddr_be(tb_mddr_be),
        .mister_ddr_rd(tb_mddr_rd),
        .mister_ddr_we(tb_mddr_we),
        .ddr_busy(ddr_busy),
        .ddr_dout(ddr_dout),
        .ddr_dout_ready(ddr_dout_ready)
    );

endmodule
