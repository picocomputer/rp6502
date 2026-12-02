/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The machine's video as wiring.sv builds it: the beam, vga.sv and XRAM's
 * render port. The bench writes vga.sv's window, as the soft CPU does, and
 * XRAM straight into its lanes, so port B is idle.
 */

module tb_vga
    import timing_pkg::*;
(
    input logic clk,
    input logic clk_a2,
    input logic clk_ph,
    input logic rst_n,

    input logic b_stb,
    input logic [21:0] b_addr,
    input logic [31:0] b_wdata,
    input logic [3:0] b_wstrb,

    output logic [15:0] tb_pix,
    output logic tb_de,
    output logic [SCANLINE_W-1:0] tb_v
);

    logic [9:0] h, v;
    logic px_first, px_last, line_start, frame_start;
    timing timing (
        .clk(clk),
        .timing_h(h),
        .timing_v(v),
        .timing_px_first(px_first),
        .timing_px_last(px_last),
        .timing_line_start(line_start),
        .timing_frame_start(frame_start)
    );
    always_comb tb_v = v;

    logic [13:0] f_addr, s_addr;
    logic [31:0] f_rdata, s_rdata;
    /* verilator lint_off PINCONNECTEMPTY */
    xram xram (
        .clk(clk),
        .clk_a2(clk_a2),
        .clk_ph(clk_ph),
        .f_addr(f_addr),
        .xram_f_rdata(f_rdata),
        .s_addr(s_addr),
        .xram_s_rdata(s_rdata),
        .b_addr('0),
        .b_wdata('0),
        .b_we(1'b0),
        .xram_b_rdata()
    );

    vga vga (
        .clk(clk),
        .rst_n(rst_n),
        .h(h),
        .v(v),
        .px_first(px_first),
        .px_last(px_last),
        .line_start(line_start),
        .frame_start(frame_start),
        .b_stb(b_stb),
        .b_we(1'b1),
        .b_addr(b_addr),
        .b_wdata(b_wdata),
        .b_wstrb(b_wstrb),
        .vga_b_rdata(),
        .vga_f_addr(f_addr),
        .f_rdata(f_rdata),
        .vga_s_addr(s_addr),
        .s_rdata(s_rdata),
        .vga_pix(tb_pix),
        .vga_de(tb_de),
        .vga_canvas(),
        .vga_vsync_pulse()
    );
    /* verilator lint_on PINCONNECTEMPTY */

endmodule
