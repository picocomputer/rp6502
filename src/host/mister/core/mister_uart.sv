/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The console's UART: 8N1 at BAUD on the core's UART pins, with no flow
 * control, as the firmware's sw/uart.c and sw/bridge.h use it.
 *
 * A bit is CLK_KHZ * 1000 / BAUD clocks, kept exact by a phase
 * accumulator: at 50.4 MHz and 115200 baud the bits are 437 and 438
 * clocks in turn, so a byte is 4375 clocks, an 11520th of a second, the
 * pace manifold.c keeps.
 *
 * tx_put queues tx_data, and mister_uart_tx_room is high while the queue,
 * one byte behind the one on the line, has room for it. A byte received
 * with its stop bit high joins a queue of RX_DEPTH, the 32 of the Pico's
 * UART, whose oldest byte is mister_uart_rx_data while
 * mister_uart_rx_valid is high; rx_take drops it. The console reads the
 * line no faster than its pace, so the queue holds what arrives while the
 * firmware is busy, and a byte that finds it full is lost, as on the
 * Pico.
 */

module mister_uart #(
    parameter int CLK_KHZ = 50400,
    /* A multiple of 100. */
    parameter int BAUD = 115200,
    parameter int RX_DEPTH = 32
) (
    input logic clk,

    input logic tx_put,
    input logic [7:0] tx_data,
    output logic mister_uart_tx_room,
    output logic mister_uart_txd,

    input logic rxd,
    input logic rx_take,
    output logic mister_uart_rx_valid,
    output logic [7:0] mister_uart_rx_data
);

    /* A bit is DEN / NUM clocks. */
    localparam int NUM = BAUD / 100;
    localparam int DEN = CLK_KHZ * 10;
    localparam int ACC_W = $clog2(DEN + NUM);
    localparam int RX_AW = $clog2(RX_DEPTH);

    /* TX: a held byte and the shift register, {stop, data, start} sent
     * from bit 0 up. */
    logic [7:0] tx_hold;
    logic tx_full;
    logic [9:0] tx_shift;
    logic [3:0] tx_bits;
    logic [ACC_W-1:0] tx_acc;
    initial begin
        tx_full = 1'b0;
        tx_shift = '1;
        tx_bits = '0;
        tx_acc = '0;
    end
    always_comb mister_uart_tx_room = !tx_full;
    always_comb mister_uart_txd = tx_shift[0];

    logic tx_tick;
    always_comb tx_tick = tx_acc >= ACC_W'(DEN - NUM);

    /* A held byte starts on the clock the last one's stop bit ends, so
     * back to back bytes keep the pace exactly. */
    logic tx_next;
    always_comb tx_next = tx_bits == 4'd0 || (tx_bits == 4'd1 && tx_tick);

    always_ff @(posedge clk) begin
        if (tx_bits == 4'd0)
            tx_acc <= '0;
        else
            tx_acc <= tx_tick ? tx_acc + ACC_W'(NUM) - ACC_W'(DEN)
                              : tx_acc + ACC_W'(NUM);
        if (tx_next && tx_full) begin
            tx_shift <= {1'b1, tx_hold, 1'b0};
            tx_bits <= 4'd10;
            tx_full <= 1'b0;
        end else if (tx_bits != 4'd0 && tx_tick) begin
            tx_shift <= {1'b1, tx_shift[9:1]};
            tx_bits <= tx_bits - 4'd1;
        end
        if (tx_put) begin
            tx_hold <= tx_data;
            tx_full <= 1'b1;
        end
    end

    /* RX: the pin through two flops, then a start bit's fall begins a
     * frame sampled at the middle of each bit. */
    logic rx_s1, rx_s2;
    initial {rx_s1, rx_s2} = 2'b11;
    always_ff @(posedge clk) {rx_s2, rx_s1} <= {rx_s1, rxd};

    logic [3:0] rx_bits;
    logic [8:0] rx_shift;
    logic [ACC_W-1:0] rx_acc;
    initial rx_bits = '0;

    logic rx_tick;
    always_comb rx_tick = rx_acc >= ACC_W'(DEN - NUM);

    logic [7:0] rx_mem[RX_DEPTH];
    logic [RX_AW:0] rx_wp, rx_rp;
    initial {rx_wp, rx_rp} = '0;
    logic rx_push;
    always_comb rx_push = rx_bits == 4'd1 && rx_tick && rx_s2
        && rx_wp - rx_rp != (RX_AW + 1)'(RX_DEPTH);

    always_ff @(posedge clk) begin
        if (rx_bits == 4'd0) begin
            /* Half a bit, so the start bit is sampled at its middle. */
            rx_acc <= ACC_W'(DEN / 2);
            if (!rx_s2)
                rx_bits <= 4'd10;
        end else begin
            rx_acc <= rx_tick ? rx_acc + ACC_W'(NUM) - ACC_W'(DEN)
                              : rx_acc + ACC_W'(NUM);
            if (rx_tick) begin
                rx_shift <= {rx_s2, rx_shift[8:1]};
                /* A start bit that is high at its middle was a glitch. */
                rx_bits <= rx_bits == 4'd10 && rx_s2 ? 4'd0 : rx_bits - 4'd1;
            end
        end
        if (rx_push) begin
            rx_mem[rx_wp[RX_AW-1:0]] <= rx_shift[8:1];
            rx_wp <= rx_wp + 1'd1;
        end
        if (rx_take && mister_uart_rx_valid)
            rx_rp <= rx_rp + 1'd1;
    end

    always_comb mister_uart_rx_valid = rx_wp != rx_rp;
    always_comb mister_uart_rx_data = rx_mem[rx_rp[RX_AW-1:0]];

    /* verilator lint_off UNUSEDSIGNAL */
    logic unused_mister_uart;
    always_comb unused_mister_uart = rx_shift[0];
    /* verilator lint_on UNUSEDSIGNAL */

endmodule
