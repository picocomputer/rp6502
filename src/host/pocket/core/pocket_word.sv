/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * A word from src_clk to dst_clk, whole. The source side loads hold from
 * d and flips req each time the last word has been acknowledged; the
 * destination side copies hold on req's synchronized flip and sends the
 * flip back as the acknowledgement. hold does not change from one flip of
 * req until that flip has come back, so a copy is never torn. A change of
 * d reaches pocket_word_q within two round trips, under 0.3 us between
 * clk_74a and clk_sys.
 *
 * hold changes on the src_clk edge that flips req, and is copied at least
 * two dst_clk periods later, after the flip has passed req_sync's two
 * flops. pocket.sdc bounds hold to copy to one clk_74a period, rather than
 * cutting it, so hold is stable before it is copied.
 */

module pocket_word #(
    parameter int WIDTH = 32
) (
    input logic src_clk,
    input logic [WIDTH-1:0] d,
    input logic dst_clk,
    output logic [WIDTH-1:0] pocket_word_q
);

    logic [WIDTH-1:0] hold, copy;
    logic req, req_s, req_q, ack_s;
    initial begin
        hold = '0;
        copy = '0;
        req = 1'b0;
        req_q = 1'b0;
    end

    always_ff @(posedge src_clk)
        if (req == ack_s) begin
            hold <= d;
            req <= !req;
        end

    sync req_sync (.clk(dst_clk), .d(req), .q(req_s));
    always_ff @(posedge dst_clk) begin
        req_q <= req_s;
        if (req_s != req_q)
            copy <= hold;
    end
    sync ack_sync (.clk(src_clk), .d(req_q), .q(ack_s));

    always_comb pocket_word_q = copy;

endmodule
