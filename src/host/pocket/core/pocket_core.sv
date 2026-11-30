/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

module pocket_core
    import mem_pkg::*, pocket_version_pkg::*;
(
    input logic clk_a2,
    input logic clk_ph,

    input logic clk_74a,
    input logic clk_sys,
    input logic clk_vid,
    input logic rst_n,
    input logic arst_n,

    input logic bridge_wr,
    input logic [31:0] bridge_addr,
    input logic bridge_rd,
    input logic [31:0] bridge_wr_data,
    input logic dataslot_allcomplete,
    input logic dataslot_update,
    input logic dataslot_requestwrite,
    input logic [15:0] dataslot_requestwrite_id,
    input logic reset_n,
    output logic [9:0] pocket_core_dt_addr,
    input logic [31:0] datatable_q,
    input logic [31:0] rtc_epoch,
    input logic rtc_valid,
    output logic [31:0] pocket_core_bridge_rd_data,
    output logic [31:0] pocket_core_param_struct,
    output logic [31:0] pocket_core_resp_struct,
    output logic pocket_core_dataslot_read,
    output logic pocket_core_dataslot_write,
    output logic pocket_core_dataslot_openfile,
    output logic pocket_core_dataslot_getfile,
    output logic [15:0] pocket_core_dataslot_id,
    output logic [31:0] pocket_core_dataslot_slotoffset,
    output logic [31:0] pocket_core_dataslot_bridgeaddr,
    output logic [31:0] pocket_core_dataslot_length,
    input logic target_dataslot_done,
    input logic [2:0] target_dataslot_err,

    input logic savestate_start,
    output logic pocket_core_savestate_start_ack,
    output logic pocket_core_savestate_start_busy,
    output logic pocket_core_savestate_start_ok,
    output logic pocket_core_savestate_start_err,
    input logic savestate_load,
    output logic pocket_core_savestate_load_ack,
    output logic pocket_core_savestate_load_busy,
    output logic pocket_core_savestate_load_ok,
    output logic pocket_core_savestate_load_err,
    input logic [3:0][31:0] cont_key,
    input logic [3:0][31:0] cont_joy,
    input logic [3:0][15:0] cont_trig,

    output logic [23:0] pocket_core_rgb,
    output logic pocket_core_de,
    output logic pocket_core_skip,
    output logic pocket_core_vs,
    output logic pocket_core_hs,

    output logic pocket_core_mclk,
    output logic pocket_core_dac,
    output logic pocket_core_lrck,

    output logic dram_cke,
    output logic [12:0] dram_a,
    output logic [1:0] dram_ba,
    output logic [1:0] dram_dqm,
    output logic dram_ras_n,
    output logic dram_cas_n,
    output logic dram_we_n,
    output logic [15:0] dram_dq_out,
    output logic dram_dq_oe,
    input logic [15:0] dram_dq_in,

    output logic pocket_core_ready,
    output logic [7:0] pocket_core_tx_data,
    output logic pocket_core_tx_valid,
    output logic [7:0] pocket_core_rv_tx_data,
    output logic pocket_core_rv_tx_valid,
    output logic pocket_core_rv_halted,

    /* The link port's pins, pocket_link's. */
    input logic link_sck,
    input logic link_si,
    output logic pocket_core_link_so
);

    /* The soft CPU's memory is the bottom of the SDRAM, so its address
     * is the SDRAM's byte address: the ROM block, where the host loads
     * firmware.bin as a data slot, and the RAM block after it, MEM_BYTES
     * in all. They are the only SDRAM its cache holds. The file windows
     * and the Get File scratch follow them, and the savestate window,
     * SST_WINDOW bytes at SST_BASE, is last in the bottom 2 MB, where the
     * ROM slot starts. The soft CPU reaches all three through the staging
     * store. stage_map_gate.py checks these against data.json,
     * src/host/fpga/sw/mmio.h and sw/bridge.h. */
    localparam logic [31:0] MEM_BYTES = 32'h0007_0000;
    localparam logic [31:0] SST_BASE = 32'h0009_1000;
    localparam logic [31:0] SST_WINDOW = 32'h0016_F000;

    logic run;

    logic mrst_raw_n;
    always_comb mrst_raw_n = rst_n && run;

    logic mrst_sys_s1, mrst_sys_n;
    always_ff @(posedge clk_sys or negedge mrst_raw_n) begin
        if (!mrst_raw_n) begin
            mrst_sys_s1 <= 1'b0;
            mrst_sys_n <= 1'b0;
        end else begin
            mrst_sys_s1 <= 1'b1;
            mrst_sys_n <= mrst_sys_s1;
        end
    end

    logic slot_set;
    logic [7:0] upd_n;
    logic rom_coming;
    logic [3:0][31:0] cont_key_sys, cont_joy_sys;
    logic [3:0][15:0] cont_trig_sys;
    logic [31:0] slot_len;

    logic bw_avail, w_queued, bw_take;
    logic [24:0] bw_addr;
    logic [15:0] bw_data;

    logic [9:0] bridge_dt_addr, file_dt_addr;
    logic dt_busy, file_dt_req;
    always_comb pocket_core_dt_addr = file_dt_req && !dt_busy
        ? file_dt_addr : bridge_dt_addr;

    pocket_bridge #(
        .MEM_BYTES(MEM_BYTES)
    ) bridge (
        .clk_74a(clk_74a),
        .arst_n(arst_n),
        .bridge_wr(bridge_wr),
        .bridge_addr(bridge_addr),
        .bridge_wr_data(bridge_wr_data),
        .dataslot_allcomplete(dataslot_allcomplete),
        .dataslot_update(dataslot_update),
        .dataslot_requestwrite(dataslot_requestwrite),
        .dataslot_requestwrite_id(dataslot_requestwrite_id),
        .reset_n(reset_n),
        .pocket_bridge_dt_addr(bridge_dt_addr),
        .pocket_bridge_dt_busy(dt_busy),
        .datatable_q(datatable_q),
        .cont_key(cont_key),
        .cont_joy(cont_joy),
        .cont_trig(cont_trig),
        .clk_sys(clk_sys),
        .sdram_ready(pocket_core_ready),
        .w_take(bw_take),
        .pocket_bridge_w_avail(bw_avail),
        .pocket_bridge_w_queued(w_queued),
        .pocket_bridge_w_addr(bw_addr),
        .pocket_bridge_w_data(bw_data),
        .pocket_bridge_run(run),
        .pocket_bridge_slot_set(slot_set),
        .pocket_bridge_slot_len(slot_len),
        .pocket_bridge_upd_n(upd_n),
        .pocket_bridge_rom_coming(rom_coming),
        .pocket_bridge_cont_key(cont_key_sys),
        .pocket_bridge_cont_joy(cont_joy_sys),
        .pocket_bridge_cont_trig(cont_trig_sys),
        .pocket_bridge_set_tz(set_tz),
        .pocket_bridge_set_tz_min(set_tz_min),
        .pocket_bridge_set_tz_sign(set_tz_sign),
        .pocket_bridge_set_kb(set_kb),
        .rtc_epoch(rtc_epoch),
        .rtc_valid(rtc_valid),
        .pocket_bridge_rtc_epoch(rtc_epoch_sys),
        .pocket_bridge_rtc_valid(rtc_valid_sys)
    );

    /* The staging store, wiring's line port, the bridge's write queue
     * and pocket_sst's fetch of a savestate word, shared out among the
     * controller's clients. */
    logic stage_pend, stage_we;
    logic [27:0] stage_addr;
    logic [31:0] stage_word, stage_wdata;
    logic [3:0] stage_wstrb;
    logic stage_rvalid;
    logic stage_stall;
    logic sst_rd_pend;
    logic [23:0] sst_rd_addr;

    logic line_pend, line_we;
    logic [MEM_AW-3:0] line_addr;
    logic [127:0] line_wdata, line_rdata;
    logic line_done;

    logic rd_pend, w_avail, w_take, sd_line_pend, sd_line_we, sd_line_done;
    logic [23:0] rd_addr;
    logic [31:0] rword;
    logic rvalid;
    logic [24:0] w_addr;
    logic [15:0] w_data;
    logic [1:0] w_mask;
    logic [21:0] sd_line_addr;
    logic [127:0] sd_line_wdata, sd_line_rdata;

    fpga_stage #(
        .AW(25)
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
        .x_avail(bw_avail),
        .x_addr(bw_addr),
        .x_data(bw_data),
        .fpga_stage_x_take(bw_take),
        .xr_pend(sst_rd_pend),
        .xr_addr(sst_rd_addr),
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

    /* The AS4C32M16MSA: 64 MB, a mobile part that sleeps in self
     * refresh. */
    fpga_sdram #(
        .CLK_KHZ(50400),
        .COL_W(10),
        .EMRS(1'b1),
        .SELF_REFRESH(1'b1),
        .CLOSE_IDLE_ROWS(1'b1)
    ) sdram (
        .clk(clk_sys),
        .pll_locked(rst_n),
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
        .fpga_sdram_ready(pocket_core_ready),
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

    logic [27:0] host_addr;
    logic host_stb, host_we;
    logic [31:0] host_wdata, host_rdata, file_rdata, sst_rdata;
    /* The window's registers are whole words, so it never stalls and
     * takes no byte enables. */
    logic [3:0] host_wstrb;
    logic [31:0] set_tz, set_tz_min, set_tz_sign;
    logic [31:0] set_kb;
    logic [31:0] rtc_epoch_sys;
    logic rtc_valid_sys;

    logic [31:0] set_rdata;
    initial set_rdata = '0;
    always_ff @(posedge clk_sys) begin
        if (host_stb)
            case (host_addr[6:2])
                5'd0: set_rdata <= set_kb;
                5'd2: set_rdata <= set_tz;
                5'd3: set_rdata <= rtc_epoch_sys;
                5'd4: set_rdata <= {31'd0, rtc_valid_sys};
                5'd5: set_rdata <= set_tz_min;
                5'd6: set_rdata <= set_tz_sign;
                /* The link port, pocket_link, at 0x1C and 0x20. */
                5'd7: set_rdata <= {30'd0, link_active, link_tx_room};
                5'd8: set_rdata <= {23'd0, link_rx_valid, link_rx_data};
                /* The controllers, at 0x40 + 12 * slot. */
                5'd16: set_rdata <= cont_key_sys[0];
                5'd17: set_rdata <= cont_joy_sys[0];
                5'd18: set_rdata <= {16'd0, cont_trig_sys[0]};
                5'd19: set_rdata <= cont_key_sys[1];
                5'd20: set_rdata <= cont_joy_sys[1];
                5'd21: set_rdata <= {16'd0, cont_trig_sys[1]};
                5'd22: set_rdata <= cont_key_sys[2];
                5'd23: set_rdata <= cont_joy_sys[2];
                5'd24: set_rdata <= {16'd0, cont_trig_sys[2]};
                5'd25: set_rdata <= cont_key_sys[3];
                5'd26: set_rdata <= cont_joy_sys[3];
                5'd27: set_rdata <= {16'd0, cont_trig_sys[3]};
                default: set_rdata <= '0;
            endcase
    end
    /* The register layout this bitstream shares with its firmware, at
     * 0x80030000. gen/version.py composes it from the machine's version
     * and the Pocket's own. The firmware reads it before it uses any
     * other register, so this address never moves. */
    logic [31:0] ver_rdata;
    initial ver_rdata = '0;
    always_ff @(posedge clk_sys)
        if (host_stb)
            ver_rdata <= REG_VERSION;

    always_comb
        case (host_sel_q)
            2'd0: host_rdata = file_rdata;
            2'd1: host_rdata = set_rdata;
            2'd2: host_rdata = sst_rdata;
            default: host_rdata = ver_rdata;
        endcase

    /* LINK_TX takes a byte to send and reads its room and the link's
     * activity; a read of LINK_RX takes the byte it returns. */
    logic link_sel;
    always_comb link_sel = host_stb && host_addr[17:16] == 2'd1;
    logic link_tx_room, link_active, link_rx_valid;
    logic [7:0] link_rx_data;

    pocket_link link (
        .clk(clk_sys),
        .sck(link_sck),
        .si(link_si),
        .pocket_link_so(pocket_core_link_so),
        .tx_put(link_sel && host_we && host_addr[6:2] == 5'd7),
        .tx_data(host_wdata[7:0]),
        .pocket_link_tx_room(link_tx_room),
        .rx_take(link_sel && !host_we && host_addr[6:2] == 5'd8),
        .pocket_link_rx_valid(link_rx_valid),
        .pocket_link_rx_data(link_rx_data),
        .pocket_link_active(link_active)
    );

    logic [1:0] host_sel_q;
    initial host_sel_q = '0;
    always_ff @(posedge clk_sys)
        if (host_stb)
            host_sel_q <= host_addr[17:16];

    logic [15:0] vid_pixel;
    logic vid_de, vid_frame;
    logic [2:0] vid_canvas;
    logic signed [15:0] aud_l, aud_r;
    logic aud_valid;
    logic rx_taken;
    logic [31:0] rv_exit_code;
    logic [9:0] scanline;

    logic sst_rd_sel;
    logic [31:0] sst_rd_data;

    wiring machine (
        .rom_stop(rom_coming),
        .wiring_line_pend(line_pend),
        .wiring_line_we(line_we),
        .wiring_line_addr(line_addr),
        .wiring_line_wdata(line_wdata),
        .line_done(line_done),
        .line_rdata(line_rdata),
        .clk_sys(clk_sys),
        .clk_a2(clk_a2),
        .clk_ph(clk_ph),
        .rst_n(mrst_sys_n),
        .wiring_tx_data(pocket_core_tx_data),
        .wiring_tx_valid(pocket_core_tx_valid),
        .rx_valid(1'b0),
        .rx_data(8'h00),
        .wiring_rx_taken(rx_taken),
        .wiring_rv_tx_data(pocket_core_rv_tx_data),
        .wiring_rv_tx_valid(pocket_core_rv_tx_valid),
        .wiring_rv_halted(pocket_core_rv_halted),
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
        .wiring_host_wstrb(host_wstrb),
        .host_stall(1'b0),
        .host_rdata(host_rdata),
        .rom_set(slot_set),
        .rom_len(slot_len),
        .rom_upd(upd_n),
        .wiring_vid_pixel(vid_pixel),
        .wiring_vid_de(vid_de),
        .wiring_vid_canvas(vid_canvas),
        .wiring_aud_l(aud_l),
        .wiring_aud_r(aud_r),
        .wiring_aud_valid(aud_valid),
        .wiring_scanline(scanline),
        .wiring_vid_frame(vid_frame)
    );

    pocket_file file (
        .clk_sys(clk_sys),
        .stb(host_stb && !host_addr[16] && !host_addr[17]),
        .we(host_we),
        .addr(host_addr),
        .wdata(host_wdata),
        .pocket_file_rdata(file_rdata),
        .w_pending(w_queued),
        .clk_74a(clk_74a),
        .arst_n(arst_n),
        .bridge_addr(bridge_addr),
        .bridge_rd(bridge_rd),
        .bridge_wr(bridge_wr),
        .pocket_file_rd_data(file_rd_data),
        .pocket_file_param_struct(pocket_core_param_struct),
        .pocket_file_resp_struct(pocket_core_resp_struct),
        .pocket_file_dt_req(file_dt_req),
        .pocket_file_dt_addr(file_dt_addr),
        .datatable_q(datatable_q),
        .dt_busy(dt_busy),
        .pocket_file_read(pocket_core_dataslot_read),
        .pocket_file_write(pocket_core_dataslot_write),
        .pocket_file_openfile(pocket_core_dataslot_openfile),
        .pocket_file_getfile(pocket_core_dataslot_getfile),
        .pocket_file_id(pocket_core_dataslot_id),
        .pocket_file_slotoffset(pocket_core_dataslot_slotoffset),
        .pocket_file_bridgeaddr(pocket_core_dataslot_bridgeaddr),
        .pocket_file_length(pocket_core_dataslot_length),
        .target_dataslot_done(target_dataslot_done),
        .target_dataslot_err(target_dataslot_err)
    );

    pocket_sst #(
        .BLOB_BASE(SST_BASE),
        .BLOB_WINDOW(SST_WINDOW)
    ) sst (
        .clk_sys(clk_sys),
        .stb(host_stb && host_addr[17:16] == 2'd2),
        .we(host_we),
        .addr(host_addr),
        .wdata(host_wdata),
        .pocket_sst_rdata(sst_rdata),
        .w_queued(w_queued),
        .pocket_sst_rd_pend(sst_rd_pend),
        .pocket_sst_rd_addr(sst_rd_addr),
        .rd_rvalid(stage_rvalid),
        .rd_rword(stage_word),
        .clk_74a(clk_74a),
        .arst_n(arst_n),
        .bridge_wr(bridge_wr),
        .bridge_rd(bridge_rd),
        .bridge_addr(bridge_addr),
        .reset_n(reset_n),
        .pocket_sst_rd_data(sst_rd_data),
        .pocket_sst_rd_sel(sst_rd_sel),
        .savestate_start(savestate_start),
        .pocket_sst_start_ack(pocket_core_savestate_start_ack),
        .pocket_sst_start_busy(pocket_core_savestate_start_busy),
        .pocket_sst_start_ok(pocket_core_savestate_start_ok),
        .pocket_sst_start_err(pocket_core_savestate_start_err),
        .savestate_load(savestate_load),
        .pocket_sst_load_ack(pocket_core_savestate_load_ack),
        .pocket_sst_load_busy(pocket_core_savestate_load_busy),
        .pocket_sst_load_ok(pocket_core_savestate_load_ok),
        .pocket_sst_load_err(pocket_core_savestate_load_err)
    );

    logic [31:0] file_rd_data;
    always_comb
        pocket_core_bridge_rd_data = sst_rd_sel ? sst_rd_data : file_rd_data;

    pocket_video video (
        .clk_sys(clk_sys),
        .vid_pixel(vid_pixel),
        .vid_de(vid_de),
        .vid_frame(vid_frame),
        .vid_canvas(vid_canvas),
        .clk_vid(clk_vid),
        .pocket_video_rgb(pocket_core_rgb),
        .pocket_video_de(pocket_core_de),
        .pocket_video_skip(pocket_core_skip),
        .pocket_video_vs(pocket_core_vs),
        .pocket_video_hs(pocket_core_hs)
    );

    pocket_i2s i2s (
        .clk_sys(clk_sys),
        .aud_l(aud_l),
        .aud_r(aud_r),
        .aud_valid(aud_valid),
        .clk_74a(clk_74a),
        .arst_n(arst_n),
        .pocket_i2s_mclk(pocket_core_mclk),
        .pocket_i2s_dac(pocket_core_dac),
        .pocket_i2s_lrck(pocket_core_lrck)
    );

    /* verilator lint_off UNUSEDSIGNAL */
    logic unused_pocket_core;
    always_comb unused_pocket_core = ^{rx_taken, rv_exit_code, scanline,
        host_wstrb};
    /* verilator lint_on UNUSEDSIGNAL */

endmodule
