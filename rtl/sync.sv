/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * A synchronizer: d, from another clock or a pin, through STAGES flops of
 * clk. Each bit is its own chain, so WIDTH > 1 is for a Gray-coded value,
 * whose bits change one at a time. Nothing sits between the stages and
 * nothing resets them. sync.sdc cuts the path into the first stage, and
 * behind that cut the timing analyzer finds each chain by itself.
 *
 * Every control bit and Gray-coded value that crosses in the machine and
 * its hosts comes through here. A word that crosses beside a toggle, or
 * through pocket_word's handshake, is data the toggle guards, and its
 * host's SDC bounds that path. The one other crossing is each host's
 * machine reset, asserted asynchronously and released through two flops
 * of its own, since a reset must reach the machine with no clock. One
 * instance per source signal, since synthesis merges two of the same
 * signal on one clock. A user that keeps q in a register of its own, as
 * an edge detector does, also feeds q to other logic: a chain of plain
 * registers would be folded into a RAM block as a shift register.
 */

module sync #(
    parameter int STAGES = 2,
    parameter int WIDTH = 1,
    parameter logic [WIDTH-1:0] INIT = '0
) (
    input logic clk,
    input logic [WIDTH-1:0] d,
    output logic [WIDTH-1:0] q
);

    logic [WIDTH-1:0] stage[STAGES];
    initial for (int i = 0; i < STAGES; i++) stage[i] = INIT;
    always_ff @(posedge clk) begin
        stage[0] <= d;
        for (int i = 1; i < STAGES; i++)
            stage[i] <= stage[i-1];
    end
    always_comb q = stage[STAGES-1];

endmodule
