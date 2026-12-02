/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * With ASYNC, the two clocks are unrelated, and each pointer crosses to
 * the other side's clock in Gray code through sync.sv. Each side compares
 * its own pointer with the other's as it was two of its clocks ago, so
 * the flags are pessimistic: full can stay set for a few write clocks
 * after a read, and empty for a few read clocks after a write. A write
 * accepted while full is clear therefore never overflows, and a take
 * while empty is clear never reads an entry that has not been written.
 *
 * Without ASYNC, rclk is derived from wclk, as pocket_video's clk_vid is
 * from clk_sys, and the timing analyzer times every path between them.
 * The writer compares the read pointer as it is, and the reader the
 * write pointer as it was a write clock ago, for the reason below.
 */

module pocket_fifo #(
    parameter int WIDTH = 32,
    parameter int DEPTH_LOG2 = 3,
    parameter bit ASYNC = 1'b1
) (
    input logic wclk,
    input logic w_stb,
    input logic [WIDTH-1:0] w_data,
    output logic pocket_fifo_full,

    input logic rclk,
    input logic r_take,
    output logic pocket_fifo_empty,
    output logic [WIDTH-1:0] pocket_fifo_rdata
);

    localparam int PW = DEPTH_LOG2 + 1;

    /* mem is read asynchronously, which an MLAB supports and an M10K
     * block does not. The timing analyzer has no path from a write through
     * an MLAB to its read data, so the time from writing an entry to
     * reading it is not timed. The reader reaches an entry a period or
     * more after its write, against the few ns an MLAB takes: with ASYNC,
     * the write pointer that covers it passes two flops of rclk first;
     * without, the reader compares the write pointer a wclk late. */
    (* ramstyle = "MLAB, no_rw_check" *)
    logic [WIDTH-1:0] mem[1 << DEPTH_LOG2];

    logic [PW-1:0] wr, rd, wr_n, rd_n;
    always_comb wr_n = wr + PW'(w_stb && !pocket_fifo_full);
    always_comb rd_n = rd + PW'(r_take && !pocket_fifo_empty);

    initial wr = '0;
    always_ff @(posedge wclk) begin
        if (w_stb && !pocket_fifo_full)
            mem[wr[DEPTH_LOG2-1:0]] <= w_data;
        wr <= wr_n;
    end
    initial rd = '0;
    always_ff @(posedge rclk)
        rd <= rd_n;

    generate
    if (ASYNC) begin : gray
        /* The pointers in Gray code, each registered on its own clock, so
         * that one bit changes per step at the synchronizer's input. */
        logic [PW-1:0] wr_gray, rd_gray;
        initial wr_gray = '0;
        always_ff @(posedge wclk)
            wr_gray <= wr_n ^ (wr_n >> 1);
        initial rd_gray = '0;
        always_ff @(posedge rclk)
            rd_gray <= rd_n ^ (rd_n >> 1);
        logic [PW-1:0] rd_gray_w, wr_gray_r;
        sync #(.WIDTH(PW)) rd_sync (.clk(wclk), .d(rd_gray), .q(rd_gray_w));
        sync #(.WIDTH(PW)) wr_sync (.clk(rclk), .d(wr_gray), .q(wr_gray_r));
        /* The write pointer is one lap ahead of the synchronized read
         * pointer when their Gray codes differ in the top two bits and
         * nowhere else. */
        always_comb pocket_fifo_full =
            wr_gray == {~rd_gray_w[PW-1:PW-2], rd_gray_w[PW-3:0]};
        always_comb pocket_fifo_empty = rd_gray == wr_gray_r;
    end else begin : plain
        logic [PW-1:0] wr_q;
        initial wr_q = '0;
        always_ff @(posedge wclk)
            wr_q <= wr;
        always_comb pocket_fifo_full = wr == {~rd[PW-1], rd[PW-2:0]};
        always_comb pocket_fifo_empty = rd == wr_q;
    end
    endgenerate

    always_comb pocket_fifo_rdata = mem[rd[DEPTH_LOG2-1:0]];

endmodule
