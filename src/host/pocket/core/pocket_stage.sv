/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The memory front end: wiring's two SDRAM ports and the host's own
 * movers, shared out among pocket_sdram's three clients.
 *
 * The soft CPU's memory is the bottom of the SDRAM, so its cache's
 * line port goes to the line client with the line address
 * zero-extended. AW is the SDRAM's word address width, pocket_sdram's
 * AW, pocket_version_pkg's SDRAM_AW.
 *
 * The staging store is the soft CPU's window on the rest of the SDRAM,
 * at its byte address. Its reads go to the read client, and so do the
 * host's (xr_pend, xr_addr, a pair address as pocket_sdram's rd_addr),
 * which go first and stall the soft CPU's read meanwhile. The host
 * reads pocket_stage_rvalid and pocket_stage_word, which are the read
 * client's.
 *
 * The soft CPU's writes go to the write client a halfword at a time,
 * and a half its strobes leave out is skipped. The host's writes
 * (x_avail, x_addr, x_data, all 16 bits) go first, because the host's
 * queue cannot make its own source wait; pocket_stage_x_take takes one.
 * A staging access waits while a write of the soft CPU's is still on
 * its way, and the controller drops its look-ahead line when it takes
 * a write, so a read after a write is given its bytes. sw_strb holds
 * the bytes still to write.
 */

module pocket_stage
    import mem_pkg::*, pocket_version_pkg::*;
#(
    parameter int AW = SDRAM_AW
) (
    input logic clk,

    /* wiring's staging port. */
    input logic stage_pend,
    input logic stage_we,
    input logic [27:0] stage_addr,
    input logic [31:0] stage_wdata,
    input logic [3:0] stage_wstrb,
    output logic pocket_stage_stall,
    output logic [31:0] pocket_stage_word,
    output logic pocket_stage_rvalid,

    /* wiring's line port. */
    input logic line_pend,
    input logic line_we,
    input logic [MEM_AW-3:0] line_addr,
    input logic [127:0] line_wdata,
    output logic [127:0] pocket_stage_line_rdata,
    output logic pocket_stage_line_done,

    /* The host's writer and reader. */
    input logic x_avail,
    input logic [AW-1:0] x_addr,
    input logic [15:0] x_data,
    output logic pocket_stage_x_take,
    input logic xr_pend,
    input logic [AW-2:0] xr_addr,

    /* pocket_sdram's three clients. */
    output logic pocket_stage_rd_pend,
    output logic [AW-2:0] pocket_stage_rd_addr,
    input logic [31:0] rword,
    input logic rvalid,
    output logic pocket_stage_w_avail,
    output logic [AW-1:0] pocket_stage_w_addr,
    output logic [15:0] pocket_stage_w_data,
    output logic [1:0] pocket_stage_w_mask,
    input logic w_take,
    output logic pocket_stage_line_pend,
    output logic pocket_stage_line_we,
    output logic [AW-4:0] pocket_stage_line_addr,
    output logic [127:0] pocket_stage_line_wdata,
    input logic [127:0] line_rdata,
    input logic line_done
);

    always_comb begin
        pocket_stage_line_pend = line_pend;
        pocket_stage_line_we = line_we;
        pocket_stage_line_addr = {{(AW-1-MEM_AW){1'b0}}, line_addr};
        pocket_stage_line_wdata = line_wdata;
        pocket_stage_line_rdata = line_rdata;
        pocket_stage_line_done = line_done;
    end

    always_comb begin
        pocket_stage_rd_pend = (stage_pend && !stage_we) || xr_pend;
        pocket_stage_rd_addr = xr_pend ? xr_addr : stage_addr[AW:2];
        pocket_stage_word = rword;
        pocket_stage_rvalid = rvalid;
    end

    logic [AW-2:0] sw_addr;
    logic [31:0] sw_data;
    logic [3:0] sw_strb;
    logic sw_busy, sw_hi;
    always_comb begin
        sw_busy = sw_strb != 4'd0;
        sw_hi = sw_strb[1:0] == 2'd0;
        pocket_stage_stall = stage_pend && (sw_busy
            || (!stage_we && (xr_pend || !rvalid)));
    end

    /* The controller takes a write a clock after it chooses it, so the
     * choice is kept for the take. */
    logic w_cpu, w_cpu_q;
    always_comb begin
        w_cpu = !x_avail;
        pocket_stage_w_avail = x_avail || sw_busy;
        pocket_stage_w_addr = w_cpu ? {sw_addr, sw_hi} : x_addr;
        pocket_stage_w_data = !w_cpu ? x_data
            : sw_hi ? sw_data[31:16] : sw_data[15:0];
        pocket_stage_w_mask = !w_cpu ? 2'b11
            : sw_hi ? sw_strb[3:2] : sw_strb[1:0];
        pocket_stage_x_take = w_take && !w_cpu_q;
    end
    initial begin
        sw_addr = '0;
        sw_data = '0;
        sw_strb = '0;
        w_cpu_q = 1'b0;
    end
    always_ff @(posedge clk) begin
        w_cpu_q <= w_cpu;
        if (w_take && w_cpu_q) begin
            if (sw_hi)
                sw_strb[3:2] <= 2'd0;
            else
                sw_strb[1:0] <= 2'd0;
        end
        if (stage_pend && stage_we && !pocket_stage_stall) begin
            sw_addr <= stage_addr[AW:2];
            sw_data <= stage_wdata;
            sw_strb <= stage_wstrb;
        end
    end

    /* verilator lint_off UNUSEDSIGNAL */
    logic unused_pocket_stage;
    always_comb
        unused_pocket_stage = ^{stage_addr[27:AW+1], stage_addr[1:0]};
    /* verilator lint_on UNUSEDSIGNAL */

endmodule
