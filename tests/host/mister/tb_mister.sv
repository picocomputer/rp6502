/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * mister_core as RP6502.sv wires it, with hps_io's download and sys_top's
 * handshake as tb_hps.sv, and the first 32 MB of a MiSTer SDRAM board as
 * sdram_model.sv: COL_W 9, no extended mode register, eight refreshes
 * before the mode register, CKE tied high and DQMH and DQML on A12 and
 * A11. The test is the ARM, the OSD's status, hps_io's keyboard, mouse
 * and joysticks, and the far end of the UART.
 */

module tb_mister (
    input logic clk_sys,
    input logic clk_a2,
    input logic clk_ph,
    /* The PLL's lock. The chip model takes it as its asynchronous
     * reset. */
    /* verilator lint_off SYNCASYNCNET */
    input logic pll_locked,
    /* verilator lint_on SYNCASYNCNET */
    input logic reset,
    input logic [31:0] status,
    input logic [64:0] rtc,

    input logic [10:0] ps2_key,
    input logic [24:0] ps2_mouse,
    input logic [15:0] ps2_mouse_ext,
    input logic [3:0][31:0] joystick,
    input logic [3:0][15:0] joystick_l_analog,
    input logic [3:0][15:0] joystick_r_analog,
    input logic [3:0][15:0] joystick_trig,

    input logic [31:0] gp_out,
    output logic tb_mister_ack,

    input logic uart_rxd,
    output logic tb_mister_uart_txd,

    output logic tb_mister_ce,
    output logic [7:0] tb_mister_r,
    output logic [7:0] tb_mister_g,
    output logic [7:0] tb_mister_b,
    output logic tb_mister_hs,
    output logic tb_mister_vs,
    output logic tb_mister_de,
    output logic tb_mister_fw_ok
);

    logic download, wr, ioctl_wait;
    logic [15:0] index, dout;
    logic [26:0] addr;

    tb_hps hps (
        .clk_sys(clk_sys),
        .gp_out(gp_out),
        .io_wait(ioctl_wait),
        .tb_hps_ack(tb_mister_ack),
        .tb_hps_download(download),
        .tb_hps_index(index),
        .tb_hps_wr(wr),
        .tb_hps_addr(addr),
        .tb_hps_dout(dout)
    );

    logic [12:0] a;
    logic [1:0] ba;
    logic ras_n, cas_n, we_n;
    logic [15:0] dq_c2m, dq_m2c;
    logic dq_oe;
    logic [12:0] arx, ary;
    logic signed [15:0] aud_l, aud_r;
    logic [31:0] refreshes, sref_clocks;

    mister_core core (
        .clk_sys(clk_sys),
        .clk_a2(clk_a2),
        .clk_ph(clk_ph),
        .pll_locked(pll_locked),
        .reset(reset),
        .status(status),
        .rtc(rtc),
        .ioctl_download(download),
        .ioctl_index(index),
        .ioctl_wr(wr),
        .ioctl_addr(addr),
        .ioctl_dout(dout),
        .mister_core_ioctl_wait(ioctl_wait),
        .ps2_key(ps2_key),
        .ps2_mouse(ps2_mouse),
        .ps2_mouse_ext(ps2_mouse_ext),
        .joystick(joystick),
        .joystick_l_analog(joystick_l_analog),
        .joystick_r_analog(joystick_r_analog),
        .joystick_trig(joystick_trig),
        .uart_rxd(uart_rxd),
        .mister_core_uart_txd(tb_mister_uart_txd),
        .dram_a(a),
        .dram_ba(ba),
        .dram_ras_n(ras_n),
        .dram_cas_n(cas_n),
        .dram_we_n(we_n),
        .dram_dq_out(dq_c2m),
        .dram_dq_oe(dq_oe),
        .dram_dq_in(dq_m2c),
        .mister_core_ce(tb_mister_ce),
        .mister_core_r(tb_mister_r),
        .mister_core_g(tb_mister_g),
        .mister_core_b(tb_mister_b),
        .mister_core_hs(tb_mister_hs),
        .mister_core_vs(tb_mister_vs),
        .mister_core_de(tb_mister_de),
        .mister_core_arx(arx),
        .mister_core_ary(ary),
        .mister_core_aud_l(aud_l),
        .mister_core_aud_r(aud_r),
        .mister_core_fw_ok(tb_mister_fw_ok)
    );

    sdram_model #(
        .COL_W(9),
        .EMRS(1'b0),
        .MIN_INIT_REF(8)
    ) chip (
        .clk(~clk_sys),
        .rst_n(pll_locked),
        .cke(1'b1),
        .a(a),
        .ba(ba),
        .ras_n(ras_n),
        .cas_n(cas_n),
        .we_n(we_n),
        .dqm(a[12:11]),
        .dq_in(dq_c2m),
        .dq_oe(dq_oe),
        .dq_out(dq_m2c),
        .sdram_model_refreshes(refreshes),
        .sdram_model_sref_clocks(sref_clocks)
    );

    /* verilator lint_off UNUSEDSIGNAL */
    logic unused_tb_mister;
    always_comb unused_tb_mister = ^{arx, ary, aud_l, aud_r, refreshes,
        sref_clocks};
    /* verilator lint_on UNUSEDSIGNAL */

endmodule
