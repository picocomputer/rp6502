/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The machine as a MiSTer core: wiring, its memory front end and SDRAM
 * controller, the boot loader that takes boot.rom from hps_io, the host
 * window of sw/bridge.h, the console's UART and mister_video. RP6502.sv
 * gives it hps_io's ports, the PLL's clocks and the board's pins.
 *
 * The SDRAM is the first chip select of a MiSTer SDRAM board, 32 MB: a
 * standard part with CKE tied high and DQMH and DQML on A12 and A11,
 * which fpga_sdram drives with the mask, so dram_cke and dram_dqm are
 * not pins. The soft CPU's 2 MB are at its bottom, its ROM block first,
 * where boot.rom lands, and the ROM slot follows from 0x00200000.
 *
 * boot.rom. Main sends it at core start through hps_io's ioctl, index 0
 * (user_io.cpp), with WIDE=1, a 16-bit word on each ioctl_wr at
 * ioctl_addr, the byte address, from 0. A download at index 0 holds the
 * soft CPU in reset from its start, and each word is held until the
 * write client takes it, with ioctl_wait high meanwhile, which sys_top
 * turns into the ARM's wait. When the download ends the firmware runs if
 * a word came and none was past the ROM block. The final address is not
 * the file's length (hps_io adds 2 at the end, even for 0 bytes), so
 * it is not looked at. Any other index is not this loader's. What was
 * loaded stays across a reset, so the OSD's reset boots clean with no new
 * download, as Main expects of a core it loaded once.
 */

module mister_core
    import mem_pkg::*, mister_version_pkg::*;
(
    input logic clk_sys,
    input logic clk_a2,
    input logic clk_ph,
    /* The PLL's lock, not synchronised. */
    input logic pll_locked,
    /* RESET, the OSD's reset (status[0]) and the board's button. */
    input logic reset,

    input logic [31:0] status,
    /* hps_io's RTC: MSM6242B's layout in bits 63:0, and bit 64 toggles
     * when Main has sent it. */
    input logic [64:0] rtc,

    input logic ioctl_download,
    input logic [15:0] ioctl_index,
    input logic ioctl_wr,
    input logic [26:0] ioctl_addr,
    input logic [15:0] ioctl_dout,
    output logic mister_core_ioctl_wait,

    input logic uart_rxd,
    output logic mister_core_uart_txd,

    output logic [12:0] dram_a,
    output logic [1:0] dram_ba,
    output logic dram_ras_n,
    output logic dram_cas_n,
    output logic dram_we_n,
    output logic [15:0] dram_dq_out,
    output logic dram_dq_oe,
    input logic [15:0] dram_dq_in,

    output logic mister_core_ce,
    output logic [7:0] mister_core_r,
    output logic [7:0] mister_core_g,
    output logic [7:0] mister_core_b,
    output logic mister_core_hs,
    output logic mister_core_vs,
    output logic mister_core_de,
    output logic [12:0] mister_core_arx,
    output logic [12:0] mister_core_ary,

    output logic signed [15:0] mister_core_aud_l,
    output logic signed [15:0] mister_core_aud_r,

    /* The firmware is loaded and the soft CPU may run. */
    output logic mister_core_fw_ok
);

    /* The ROM block's bytes, the most a boot.rom may hold. */
    localparam int ROM_AB = $clog2(ROM_WORDS * 4);

    logic locked_s1, locked_s2;
    initial {locked_s1, locked_s2} = '0;
    always_ff @(posedge clk_sys)
        {locked_s2, locked_s1} <= {locked_s1, pll_locked};

    /* The boot loader. */
    logic dl, dl_q, seen, bad, held, x_take;
    logic [ROM_AB-2:0] held_addr;
    logic [15:0] held_data;
    initial {dl_q, mister_core_fw_ok, seen, bad, held} = '0;
    always_comb dl = ioctl_download && ioctl_index[7:0] == 8'h00;
    always_comb mister_core_ioctl_wait = held;
    always_ff @(posedge clk_sys) begin
        dl_q <= dl;
        if (dl && !dl_q)
            {mister_core_fw_ok, seen, bad} <= '0;
        if (!dl && dl_q)
            mister_core_fw_ok <= seen && !bad;
        if (x_take)
            held <= 1'b0;
        if (dl && ioctl_wr) begin
            if (ioctl_addr[26:ROM_AB] != '0)
                bad <= 1'b1;
            else begin
                held <= 1'b1;
                held_addr <= ioctl_addr[ROM_AB-1:1];
                held_data <= ioctl_dout;
                seen <= 1'b1;
            end
        end
    end

    /* reset is RP6502.sv's OR of RESET, status[0] and the button, which
     * can glitch, so it is registered before it reaches the asynchronous
     * reset, as the Pocket registers its run. */
    logic run;
    initial run = 1'b0;
    always_ff @(posedge clk_sys)
        run <= !reset && mister_core_fw_ok;

    logic mrst_raw_n;
    always_comb mrst_raw_n = pll_locked && run;

    logic mrst_s1, mrst_n;
    always_ff @(posedge clk_sys or negedge mrst_raw_n) begin
        if (!mrst_raw_n) begin
            mrst_s1 <= 1'b0;
            mrst_n <= 1'b0;
        end else begin
            mrst_s1 <= 1'b1;
            mrst_n <= mrst_s1;
        end
    end

    /* The staging store and wiring's line port, with the boot loader as
     * the host's writer, shared out among the controller's clients. */
    logic stage_pend, stage_we;
    logic [27:0] stage_addr;
    logic [31:0] stage_word, stage_wdata;
    logic [3:0] stage_wstrb;
    logic stage_rvalid;
    logic stage_stall;

    logic line_pend, line_we;
    logic [MEM_AW-3:0] line_addr;
    logic [127:0] line_wdata, line_rdata;
    logic line_done;

    logic rd_pend, w_avail, w_take, sd_line_pend, sd_line_we, sd_line_done;
    logic [22:0] rd_addr;
    logic [31:0] rword;
    logic rvalid;
    logic [23:0] w_addr;
    logic [15:0] w_data;
    logic [1:0] w_mask;
    logic [20:0] sd_line_addr;
    logic [127:0] sd_line_wdata, sd_line_rdata;

    fpga_stage #(
        .AW(24)
    ) stage (
        .clk(clk_sys),
        .stage_pend(stage_pend),
        .stage_we(stage_we),
        .stage_addr(stage_addr),
        .stage_wdata(stage_wdata),
        .stage_wstrb(stage_wstrb),
        .fpga_stage_stall(stage_stall),
        .fpga_stage_word(stage_word),
        .fpga_stage_rvalid(stage_rvalid),
        .line_pend(line_pend),
        .line_we(line_we),
        .line_addr(line_addr),
        .line_wdata(line_wdata),
        .fpga_stage_line_rdata(line_rdata),
        .fpga_stage_line_done(line_done),
        .x_avail(held),
        .x_addr(24'(held_addr)),
        .x_data(held_data),
        .fpga_stage_x_take(x_take),
        .xr_pend(1'b0),
        .xr_addr('0),
        .fpga_stage_rd_pend(rd_pend),
        .fpga_stage_rd_addr(rd_addr),
        .rword(rword),
        .rvalid(rvalid),
        .fpga_stage_w_avail(w_avail),
        .fpga_stage_w_addr(w_addr),
        .fpga_stage_w_data(w_data),
        .fpga_stage_w_mask(w_mask),
        .w_take(w_take),
        .fpga_stage_line_pend(sd_line_pend),
        .fpga_stage_line_we(sd_line_we),
        .fpga_stage_line_addr(sd_line_addr),
        .fpga_stage_line_wdata(sd_line_wdata),
        .line_rdata(sd_line_rdata),
        .line_done(sd_line_done)
    );

    /* A W9825G6KH or its like: 32 MB, no extended mode register, and no
     * self refresh, since CKE is tied high. */
    logic dram_cke;
    logic [1:0] dram_dqm;
    logic sdram_ready;
    fpga_sdram #(
        .CLK_KHZ(50400),
        .COL_W(9),
        .EMRS(1'b0),
        .SELF_REFRESH(1'b0),
        .CLOSE_IDLE_ROWS(1'b1)
    ) sdram (
        .clk(clk_sys),
        .pll_locked(locked_s2),
        .rd_pend(rd_pend),
        .rd_addr(rd_addr),
        .fpga_sdram_rword(rword),
        .fpga_sdram_rvalid(rvalid),
        .w_avail(w_avail),
        .w_addr(w_addr),
        .w_data(w_data),
        .w_mask(w_mask),
        .fpga_sdram_wtake(w_take),
        .line_pend(sd_line_pend),
        .line_we(sd_line_we),
        .line_addr(sd_line_addr),
        .line_wdata(sd_line_wdata),
        .fpga_sdram_line_rdata(sd_line_rdata),
        .fpga_sdram_line_done(sd_line_done),
        .fpga_sdram_ready(sdram_ready),
        .dram_cke(dram_cke),
        .dram_a(dram_a),
        .dram_ba(dram_ba),
        .dram_dqm(dram_dqm),
        .dram_ras_n(dram_ras_n),
        .dram_cas_n(dram_cas_n),
        .dram_we_n(dram_we_n),
        .dram_dq_out(dram_dq_out),
        .dram_dq_oe(dram_dq_oe),
        .dram_dq_in(dram_dq_in)
    );

    /* The first RTC Main sends, held. hps_io's toggle powers up low. */
    logic rtc_valid;
    logic [63:0] rtc_q;
    initial rtc_valid = 1'b0;
    always_ff @(posedge clk_sys)
        if (!rtc_valid && rtc[64]) begin
            rtc_q <= rtc[63:0];
            rtc_valid <= 1'b1;
        end

    /* The host window, sw/bridge.h, decoded by addr[17:16]. A read is
     * registered on its strobe. */
    logic [27:0] host_addr;
    logic host_stb, host_we;
    logic [31:0] host_wdata, host_rdata;

    logic uart_tx_room, uart_rx_valid;
    logic [7:0] uart_rx_data;
    logic uart_sel;
    always_comb uart_sel = host_stb && host_addr[17:16] == 2'd0;

    mister_uart #(
        .CLK_KHZ(50400),
        .BAUD(115200)
    ) uart (
        .clk(clk_sys),
        .tx_put(uart_sel && host_we && !host_addr[2]),
        .tx_data(host_wdata[7:0]),
        .mister_uart_tx_room(uart_tx_room),
        .mister_uart_txd(mister_core_uart_txd),
        .rxd(uart_rxd),
        .rx_take(uart_sel && !host_we && host_addr[2]),
        .mister_uart_rx_valid(uart_rx_valid),
        .mister_uart_rx_data(uart_rx_data)
    );

    initial host_rdata = '0;
    always_ff @(posedge clk_sys)
        if (host_stb)
            case (host_addr[17:16])
                2'd0: host_rdata <= host_addr[2]
                    ? {23'd0, uart_rx_valid, uart_rx_data}
                    : {31'd0, uart_tx_room};
                2'd1:
                    case (host_addr[3:2])
                        2'd0: host_rdata <= status;
                        2'd1: host_rdata <= rtc_q[31:0];
                        2'd2: host_rdata <= rtc_q[63:32];
                        default: host_rdata <= {31'd0, rtc_valid};
                    endcase
                2'd2: host_rdata <= '0;
                /* The register layout this bitstream shares with its
                 * firmware, at 0x80030000, read before any other. */
                default: host_rdata <= REG_VERSION;
            endcase

    logic [15:0] vid_pixel;
    logic vid_de, vid_frame;
    logic [2:0] vid_canvas;
    logic signed [15:0] aud_l, aud_r;
    logic aud_valid;
    logic [7:0] tx_data, rv_tx_data;
    logic tx_valid, rv_tx_valid, rv_halted, rx_taken;
    logic [31:0] rv_exit_code;
    logic [9:0] scanline;

    wiring machine (
        .rom_stop(1'b0),
        .wiring_line_pend(line_pend),
        .wiring_line_we(line_we),
        .wiring_line_addr(line_addr),
        .wiring_line_wdata(line_wdata),
        .line_done(line_done),
        .line_rdata(line_rdata),
        .clk_sys(clk_sys),
        .clk_a2(clk_a2),
        .clk_ph(clk_ph),
        .rst_n(mrst_n),
        .wiring_tx_data(tx_data),
        .wiring_tx_valid(tx_valid),
        .rx_valid(1'b0),
        .rx_data(8'h00),
        .wiring_rx_taken(rx_taken),
        .wiring_rv_tx_data(rv_tx_data),
        .wiring_rv_tx_valid(rv_tx_valid),
        .wiring_rv_halted(rv_halted),
        .wiring_rv_exit_code(rv_exit_code),
        .wiring_stage_addr(stage_addr),
        .wiring_stage_pend(stage_pend),
        .wiring_stage_we(stage_we),
        .wiring_stage_wdata(stage_wdata),
        .wiring_stage_wstrb(stage_wstrb),
        .stage_stall(stage_stall),
        .stage_word(stage_word),
        .wiring_host_addr(host_addr),
        .wiring_host_stb(host_stb),
        .wiring_host_we(host_we),
        .wiring_host_wdata(host_wdata),
        .host_rdata(host_rdata),
        .rom_set(1'b0),
        .rom_len(32'd0),
        .rom_upd(8'd0),
        .wiring_vid_pixel(vid_pixel),
        .wiring_vid_de(vid_de),
        .wiring_vid_canvas(vid_canvas),
        .wiring_aud_l(aud_l),
        .wiring_aud_r(aud_r),
        .wiring_aud_valid(aud_valid),
        .wiring_scanline(scanline),
        .wiring_vid_frame(vid_frame)
    );

    mister_video video (
        .clk_sys(clk_sys),
        .vid_pixel(vid_pixel),
        .vid_de(vid_de),
        .vid_frame(vid_frame),
        .vid_canvas(vid_canvas),
        .mister_video_ce(mister_core_ce),
        .mister_video_r(mister_core_r),
        .mister_video_g(mister_core_g),
        .mister_video_b(mister_core_b),
        .mister_video_hs(mister_core_hs),
        .mister_video_vs(mister_core_vs),
        .mister_video_de(mister_core_de),
        .mister_video_arx(mister_core_arx),
        .mister_video_ary(mister_core_ary)
    );

    initial {mister_core_aud_l, mister_core_aud_r} = '0;
    always_ff @(posedge clk_sys)
        if (aud_valid) begin
            mister_core_aud_l <= aud_l;
            mister_core_aud_r <= aud_r;
        end

    /* The 6502's own UART and the soft CPU's debug line have no pins
     * yet, and a standard SDRAM has no CKE or DQM pins to drive. */
    /* verilator lint_off UNUSEDSIGNAL */
    logic unused_mister_core;
    always_comb unused_mister_core = ^{tx_data, tx_valid, rv_tx_data,
        rv_tx_valid, rv_halted, rx_taken, rv_exit_code, scanline,
        stage_rvalid, dram_cke, dram_dqm, sdram_ready, host_addr[27:18],
        host_addr[15:4], host_addr[1:0], host_wdata[31:8], ioctl_index[15:8],
        ioctl_addr[0]};
    /* verilator lint_on UNUSEDSIGNAL */

endmodule
