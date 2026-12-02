/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The 6502 clock enable, as a phase accumulator rather than a divider.
 * Add the wanted kilohertz every system clock, and each time the total
 * reaches the system clock's own kilohertz, take that much back out and
 * pulse. The pulse rate is then exactly the wanted rate, for every whole
 * kilohertz the machine allows, with no quantization to apologize for
 * and nothing for the firmware to divide.
 *
 * The RIA arrives at the same place from the other side. Its PIO divider
 * is 16.8 fixed point, which would be inexact here — 50400/8000 is 6.3,
 * and 0.3 is not a binary fraction — but its clock is picked so that the
 * division comes out whole and the fixed point never has to express
 * anything awkward. The video picks ours, so the arithmetic gives way
 * instead of the frequency.
 *
 * Individual periods still vary by one system clock, exactly as the
 * RIA's do whenever its fraction is non-zero. It is the average that is
 * exact, and the 6502 is a clock-enable design that cannot tell.
 *
 * A rate above SYS_KHZ / 6 runs at SYS_KHZ / 6, and a jammed count is
 * kept to what a savestate can hold, so enables are always at least six
 * clocks apart, which wiring.sdc's multicycle and the calm edges below
 * rest on.
 *
 * Each pulse passes four registers, ahead[0] to ahead[3], before it is the
 * enable, so the machine knows four clocks ahead when the 6502 captures.
 * phi2_calm says the 6502 captures on none of the three edges after the
 * coming one: a register that changes on the coming edge is still for the
 * four clocks wiring.sdc gives every path into the 6502. phi2_calm_long
 * says the fourth edge is free too, for a source that changes a clock
 * after its write.
 */

module phi2 #(
    /* The clock being counted, in kHz. Every rate up to SYS_KHZ / 6 is
     * exact. */
    parameter int SYS_KHZ = 50400
) (
    input logic clk,

    input logic [15:0] phi2_khz,

    /* hold stops the count and ahead where they are: phi2_en stays
     * low and the accumulator and the pulses on their way keep their
     * values, so the 6502 steps on the same edges after the hold as it
     * would have without it, each one later by the length of the hold.
     * wiring.sv starts a hold only when nothing is on its way past
     * ahead[0], so a savestate reads the whole count through phi2_acc and
     * phi2_cross, and puts it back with st_jam. */
    input logic hold,
    input logic st_jam,
    input logic [15:0] st_jam_acc,
    input logic st_jam_pulse,

    output logic phi2_en,
    /* Always under SYS_KHZ, so sixteen bits hold it. */
    output logic [15:0] phi2_acc,
    /* The pulse entering ahead, four clocks before its enable. */
    output logic phi2_cross,
    output logic phi2_calm,
    output logic phi2_calm_long
);

    localparam int ACC_W = $clog2(SYS_KHZ) + 1;
    localparam int MAX_KHZ = SYS_KHZ / 6;

    logic [ACC_W-1:0] acc, next, rate, jam_acc;
    always_comb begin
        rate = phi2_khz > 16'(MAX_KHZ) ? ACC_W'(MAX_KHZ) : ACC_W'(phi2_khz);
        next = acc + rate;
        /* A savestate's count is under SYS_KHZ, and under MAX_KHZ with a
         * pulse on its way, since the step that sent the pulse left less
         * than the rate. A count past that, which only a damaged
         * savestate could hold, could put the next pulse within six
         * clocks of the jammed one, or two on consecutive clocks, so it
         * starts from zero instead. */
        jam_acc = ACC_W'(st_jam_acc)
                < (st_jam_pulse ? ACC_W'(MAX_KHZ) : ACC_W'(SYS_KHZ))
            ? ACC_W'(st_jam_acc) : '0;
        phi2_acc = 16'(acc);
    end

    /* phi2_pulse is the enable's register, which wiring.sdc names. */
    logic [3:0] ahead;
    logic phi2_pulse /*verilator public_flat_rd*/;
    initial begin
        acc = '0;
        ahead = '0;
        phi2_pulse = 1'b0;
    end
    always_ff @(posedge clk) begin
        if (st_jam) begin
            acc <= jam_acc;
            ahead <= {3'd0, st_jam_pulse};
            phi2_pulse <= 1'b0;
        end else if (!hold) begin
            if (next >= ACC_W'(SYS_KHZ))
                acc <= next - ACC_W'(SYS_KHZ);
            else
                acc <= next;
            ahead <= {ahead[2:0], next >= ACC_W'(SYS_KHZ)};
            phi2_pulse <= ahead[3];
        end
    end
    always_comb begin
        phi2_en = phi2_pulse && !hold;
        phi2_cross = ahead[0];
        phi2_calm = !(ahead[1] || ahead[2] || ahead[3]);
        phi2_calm_long = phi2_calm && !ahead[0];
    end

endmodule
