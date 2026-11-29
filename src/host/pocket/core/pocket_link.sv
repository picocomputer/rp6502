/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The link port, the Game Boy's serial port on the Pocket's side, as a
 * clock follower: the other end drives SCK, and each byte is eight of its
 * clocks, most significant bit first, both ways at once. SCK idles high.
 * SO changes after a falling edge and SI is sampled on the rising edge,
 * as a Game Boy on an external clock does (the openFPGA GBC core's
 * link.v is the same). The nanoloop cable, the debug link of the Pocket's
 * README, is such an other end: it is the clock master and exchanges the
 * bytes a computer asks it to.
 *
 * SCK and SI pass two synchronizer flops, and a level of SCK counts once
 * it has held for FILTER clocks, so a glitch shorter than that is no
 * edge. SI is sampled as the filtered rise is seen, FILTER + 2 clocks
 * after the pin's, which needs half a link clock longer than that: about
 * 100 ns at 50.4 MHz, so up to a few MHz.
 *
 * Bytes to send queue in a TX FIFO of TX_DEPTH, and the next one is taken
 * at a byte boundary. With the FIFO empty the byte sent is IDLE. A byte
 * that reaches the FIFO while the link is between bytes, with SCK high
 * and no edge of a byte seen, replaces the IDLE that was waiting, so a
 * byte does not wait for an idle byte's exchange first, and the queue
 * then has room for TX_DEPTH more. Bytes received queue in an RX FIFO of
 * RX_DEPTH, except the fill bytes 0x00 and 0xFF, which the link's framing
 * never uses as data (sw/link_frame.h), so a firmware that does not read
 * the link finds only what was meant for it. A byte that finds the RX
 * FIFO full is lost.
 *
 * A byte left part way, its clock stopped for RESYNC_US, is abandoned,
 * and the byte being sent is sent again from its first bit. That brings
 * the bit count back in step after a cable is plugged in part way through
 * a byte. pocket_link_active is high for ACTIVE_MS after each whole byte,
 * so the firmware can tell a link that is being clocked from one that is
 * not, and stop waiting for room that will not come.
 */

module pocket_link #(
    parameter int CLK_KHZ = 50400,
    parameter logic [7:0] IDLE = 8'h00,
    parameter int TX_DEPTH = 16,
    parameter int RX_DEPTH = 64,
    parameter int FILTER = 3,
    parameter int RESYNC_US = 500,
    parameter int ACTIVE_MS = 1000
) (
    input logic clk,

    input logic sck,
    input logic si,
    output logic pocket_link_so,

    input logic tx_put,
    input logic [7:0] tx_data,
    output logic pocket_link_tx_room,

    input logic rx_take,
    output logic pocket_link_rx_valid,
    output logic [7:0] pocket_link_rx_data,

    output logic pocket_link_active
);

    localparam int TX_AW = $clog2(TX_DEPTH);
    localparam int RX_AW = $clog2(RX_DEPTH);
    localparam int RESYNC_CLKS = CLK_KHZ * RESYNC_US / 1000;
    localparam int RESYNC_W = $clog2(RESYNC_CLKS + 1);
    localparam int ACTIVE_CLKS = CLK_KHZ * ACTIVE_MS;
    localparam int ACTIVE_W = $clog2(ACTIVE_CLKS + 1);
    localparam int FILTER_W = $clog2(FILTER + 1);

    /* The pins through two flops each; *_s1 is the first, which
     * pocket.sdc cuts the timing to. */
    logic sck_s1, sck_s2, si_s1, si_s2;
    initial {sck_s1, sck_s2, si_s1, si_s2} = 4'b1111;
    always_ff @(posedge clk) begin
        {sck_s2, sck_s1} <= {sck_s1, sck};
        {si_s2, si_s1} <= {si_s1, si};
    end

    /* SCK's level, taken once the synchronized pin has differed from it
     * for FILTER clocks in a row. */
    logic sck_f;
    logic [FILTER_W-1:0] sck_n;
    initial begin
        sck_f = 1'b1;
        sck_n = '0;
    end
    logic rise, fall;
    always_comb rise = !sck_f && sck_s2 && sck_n == FILTER_W'(FILTER - 1);
    always_comb fall = sck_f && !sck_s2 && sck_n == FILTER_W'(FILTER - 1);
    always_ff @(posedge clk) begin
        if (sck_s2 == sck_f)
            sck_n <= '0;
        else if (sck_n == FILTER_W'(FILTER - 1)) begin
            sck_f <= sck_s2;
            sck_n <= '0;
        end else
            sck_n <= sck_n + 1'd1;
    end

    /* The TX FIFO. */
    logic [7:0] tx_mem[TX_DEPTH];
    logic [TX_AW:0] tx_wp, tx_rp;
    initial {tx_wp, tx_rp} = '0;
    logic tx_have, tx_pop;
    always_comb tx_have = tx_wp != tx_rp;
    always_comb pocket_link_tx_room = tx_wp - tx_rp != (TX_AW + 1)'(TX_DEPTH);

    /* The byte on the wire: tx_sr shifts out from bit 7, tx_cur is the
     * whole byte for a resync to start again, and tx_fill says it is the
     * IDLE the empty FIFO gave. adv is a rising edge's pending shift,
     * made on the falling edge after it. nbits counts the rising edges of
     * this byte. */
    logic [7:0] tx_sr, tx_cur;
    logic [6:0] rx_sr;
    logic tx_fill, adv;
    logic [2:0] nbits;
    initial begin
        tx_sr = IDLE;
        tx_cur = IDLE;
        tx_fill = 1'b1;
        adv = 1'b0;
        nbits = '0;
        rx_sr = '0;
    end
    always_comb pocket_link_so = tx_sr[7];

    logic [RESYNC_W-1:0] quiet;
    initial quiet = '0;
    logic resync;
    always_comb resync = (nbits != 3'd0 || adv) && !rise && !fall
        && quiet == RESYNC_W'(RESYNC_CLKS);

    logic done;
    logic [7:0] rx_byte;
    always_comb done = rise && nbits == 3'd7;
    always_comb rx_byte = {rx_sr[6:0], si_s2};

    /* Between bytes: no rising edge of the next one yet and SCK high, so
     * its first bit has not been asked for. */
    logic swap;
    always_comb swap = nbits == 3'd0 && !adv && sck_f && !rise && !fall
        && tx_fill && tx_have;

    always_comb tx_pop = (done || swap) && tx_have;

    always_ff @(posedge clk) begin
        if (rise || fall)
            quiet <= '0;
        else if (quiet != RESYNC_W'(RESYNC_CLKS))
            quiet <= quiet + 1'd1;

        if (done) begin
            nbits <= '0;
            adv <= 1'b0;
            tx_sr <= tx_have ? tx_mem[tx_rp[TX_AW-1:0]] : IDLE;
            tx_cur <= tx_have ? tx_mem[tx_rp[TX_AW-1:0]] : IDLE;
            tx_fill <= !tx_have;
        end else if (rise) begin
            rx_sr <= rx_byte[6:0];
            nbits <= nbits + 1'd1;
            adv <= 1'b1;
        end else if (fall) begin
            if (adv)
                tx_sr <= {tx_sr[6:0], 1'b0};
            adv <= 1'b0;
        end else if (resync) begin
            nbits <= '0;
            adv <= 1'b0;
            tx_sr <= tx_cur;
        end else if (swap) begin
            tx_sr <= tx_mem[tx_rp[TX_AW-1:0]];
            tx_cur <= tx_mem[tx_rp[TX_AW-1:0]];
            tx_fill <= 1'b0;
        end

        if (tx_put && pocket_link_tx_room) begin
            tx_mem[tx_wp[TX_AW-1:0]] <= tx_data;
            tx_wp <= tx_wp + 1'd1;
        end
        if (tx_pop)
            tx_rp <= tx_rp + 1'd1;
    end

    /* The RX FIFO. */
    logic [7:0] rx_mem[RX_DEPTH];
    logic [RX_AW:0] rx_wp, rx_rp;
    initial {rx_wp, rx_rp} = '0;
    logic rx_push;
    always_comb rx_push = done && rx_byte != 8'h00 && rx_byte != 8'hFF
        && rx_wp - rx_rp != (RX_AW + 1)'(RX_DEPTH);
    always_ff @(posedge clk) begin
        if (rx_push) begin
            rx_mem[rx_wp[RX_AW-1:0]] <= rx_byte;
            rx_wp <= rx_wp + 1'd1;
        end
        if (rx_take && pocket_link_rx_valid)
            rx_rp <= rx_rp + 1'd1;
    end
    always_comb pocket_link_rx_valid = rx_wp != rx_rp;
    always_comb pocket_link_rx_data = rx_mem[rx_rp[RX_AW-1:0]];

    logic [ACTIVE_W-1:0] active_n;
    initial active_n = '0;
    always_ff @(posedge clk)
        if (done)
            active_n <= ACTIVE_W'(ACTIVE_CLKS);
        else if (active_n != '0)
            active_n <= active_n - 1'd1;
    always_comb pocket_link_active = active_n != '0;

endmodule
