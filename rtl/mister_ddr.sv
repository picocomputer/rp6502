/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The DDR3's port, sys_top's DDRAM, an Avalon slave in clk_sys: a 64-bit
 * word at each address, the physical byte address over 8, a burst of
 * words, its waitrequest ddr_busy and its readdatavalid ddr_dout_ready.
 * This is its one master, and two clients share it:
 *
 * mister_mem, the soft CPU's memory, its staging store and the boot
 * loader, which asks for one request at a time with mem_req and the rest
 * held with it until mister_ddr_mem_take: a write of mem_beats words from
 * mem_wdata, the first in its low bits, with mem_be on each, or a read of
 * mem_beats words. A write is posted, so the take is its end for
 * mister_mem. A read's words come back on mister_ddr_mem_rdata, one on
 * each clock mister_ddr_mem_rvalid is high, and mister_ddr_mem_rlast with
 * the last.
 *
 * Window 6 of the host window (sw/bridge.h), the debug console's
 * aperture: DCON_MAX bytes of the DDR3 from DCON_BASE, at their offset in
 * the window, read and written as memory, a byte, a half or a word at a
 * time, with byte enables, and never cached, so the ARM's /dev/mem and the
 * soft CPU see one memory. mister_ddr_stall holds the soft CPU's access
 * until it is done: a read until its word is here, and a write until the
 * port can take it. A write is then posted, so the soft CPU runs on while
 * the DDR3 takes it. Its read word is taken only by an access to the
 * address it was read from.
 *
 * The port has one request at a time, the next only once the last is
 * taken and, for a read, has all its words; mister_ddr_idle says it has
 * none. So a posted write goes out before whatever is asked for after it,
 * and the soft CPU's accesses reach the DDR3 in its order. mister_mem
 * goes first when both ask, which only the boot loader can make happen,
 * while the soft CPU is held, since the soft CPU waits on each of its
 * accesses. A write of several words goes out as that many writes of
 * one word, back to back at consecutive addresses, write high throughout
 * until the DDR3 takes the last, each after the first issued as any
 * request is, so the hold below drops those still to go. The port never
 * writes a burst, because of the terminator below: it ends a write burst
 * it carries on once the burst's last word is on the port, taken or not,
 * so a burst whose last word the DDR3 holds as RESET comes is left a
 * word short, and the port is wedged until the HPS's next cold reset. A
 * read is a burst, as the terminator only ever passes a read on whole.
 *
 * Nothing resets this module. A request the DDR3 has is seen through,
 * whatever resets meanwhile, since an Avalon master may not take one back
 * and a burst cut short wedges the port.
 *
 * sys_top's RESET reaches sysmem's f2sdram_safe_terminator through two
 * flops of clk_sys, and here through mister_core's synchronizer,
 * sys_reset_s. A clock after the terminator's flops show RESET high, it
 * takes the port: a read it finds waiting it keeps asked for until the
 * DDR3 takes it, and a write it finds waiting it either asks for one clock
 * with every byte enable low or drops. Either way the write is lost, and
 * the DDR3 has no command half done. From then on it passes nothing new
 * to the DDR3, though the port still takes each request, as its
 * waitrequest is the DDR3's. A clock after its flops show RESET low it
 * lets the port go. ddr_hold stops issue from sys_reset_s's rise until a
 * clock after its fall, so with the two sets of flops in step the hold
 * starts a clock before the terminator's and ends a clock after it. Their
 * flops are not these, though, and either may see an edge of RESET a
 * clock first. On the fall the hold's extra clock covers it. On the rise,
 * a request issued on the clock the terminator takes the port, if it
 * sees RESET first, is swallowed: a write is lost, as every write the
 * terminator meets is (it drives the byte enables low), and a read gets
 * no words. The machine is in reset then. When the hold ends, a read
 * still waiting for words is one the terminator swallowed, and it is
 * abandoned, so mister_mem asks afresh (mister_ddr_mem_rdrop).
 *
 * That rests on RESET being held far longer than a read takes: sys_top
 * holds it from its request until Main's two gp_out writes end it, many
 * microseconds, and a read of the DDR3 is answered in well under one,
 * so a read the terminator passed on has all its words by then. The
 * terminator holds nothing on the first RESET after configuration, which
 * is why sys_reset_s starts high: the hold covers the port at power-up.
 */

module mister_ddr
    import mister_version_pkg::*;
#(
    /* mister_mem's line, in the soft CPU's 32-bit words. */
    parameter int LINE_WORDS = 8
) (
    input logic clk,
    /* RESET through mister_core's synchronizer. */
    input logic sys_reset_s,

    input logic mem_req,
    input logic mem_we,
    input logic [28:0] mem_addr,
    input logic [7:0] mem_beats,
    input logic [7:0] mem_be,
    /* A line of mister_mem's, its longest write. */
    input logic [32*LINE_WORDS-1:0] mem_wdata,
    output logic mister_ddr_mem_take,
    output logic mister_ddr_mem_rvalid,
    output logic mister_ddr_mem_rlast,
    /* mister_mem's read will get no more words. */
    output logic mister_ddr_mem_rdrop,
    output logic [63:0] mister_ddr_mem_rdata,

    /* The host window's access, as wiring gives it, and window 6's
     * strobe. */
    input logic [15:0] host_addr,
    input logic host_we,
    input logic [31:0] host_wdata,
    input logic [3:0] host_wstrb,
    input logic dc_stb,
    /* The access is not taken this clock. */
    output logic mister_ddr_stall,
    /* What a read of the window gives, from the clock after it is taken
     * until the next access to it. */
    output logic [31:0] mister_ddr_rdata,

    output logic mister_ddr_idle,

    output logic [28:0] mister_ddr_addr,
    output logic [7:0] mister_ddr_burstcnt,
    output logic [63:0] mister_ddr_din,
    output logic [7:0] mister_ddr_be,
    output logic mister_ddr_rd,
    output logic mister_ddr_we,
    input logic ddr_busy,
    input logic [63:0] ddr_dout,
    input logic ddr_dout_ready
);

    localparam int DC_AW = $clog2(DCON_MAX);
    localparam logic [28:0] DC_WORD = 29'(DCON_BASE >> 3);

    logic sys_reset_q, ddr_hold, hold_end;
    initial sys_reset_q = 1'b1;
    always_ff @(posedge clk)
        sys_reset_q <= sys_reset_s;
    always_comb begin
        ddr_hold = sys_reset_s || sys_reset_q;
        hold_end = sys_reset_q && !sys_reset_s;
    end

    /* The port: a request is held on it until the DDR3 takes it. wr_left
     * counts the words of a write still to go, each a write of its own,
     * the one on the port among them, and wbuf holds those after it;
     * rd_left counts a read's words still to come, and dc_own says the
     * read is window 6's. */
    logic [7:0] wr_left, rd_left;
    logic [$bits(mem_wdata)-1:0] wbuf;
    logic port_free, issue, dc_own;
    always_comb begin
        port_free = !mister_ddr_rd && !mister_ddr_we && rd_left == '0;
        issue = port_free && !ddr_hold;
        mister_ddr_idle = port_free;
    end

    always_comb begin
        mister_ddr_mem_take = issue && mem_req;
        mister_ddr_mem_rvalid = ddr_dout_ready && rd_left != '0 && !dc_own;
        mister_ddr_mem_rlast = mister_ddr_mem_rvalid && rd_left == 8'd1;
        mister_ddr_mem_rdrop = hold_end && rd_left != '0 && !dc_own;
        mister_ddr_mem_rdata = ddr_dout;
    end

    /* Window 6. dc_have is high while dc_word holds the word read at
     * dc_at, for the read that waits for it. */
    logic dc_have;
    logic [DC_AW-1:3] dc_at;
    logic [63:0] dc_word;
    logic dc_rd, dc_wr, dc_go, dc_issue;
    always_comb begin
        dc_rd = dc_stb && !host_we;
        dc_wr = dc_stb && host_we;
        /* A read whose word is here, and a write the port takes now. */
        dc_go = dc_rd ? dc_have && dc_at == host_addr[DC_AW-1:3]
            : issue && !mem_req;
        /* A read goes to the port when it is free and mister_mem asks
         * for nothing, unless its word is the one answered. */
        dc_issue = dc_rd && issue && !mem_req && !dc_go;
        mister_ddr_stall = dc_stb && !dc_go;
    end

    initial begin
        wr_left = '0;
        rd_left = '0;
        wbuf = '0;
        {dc_own, dc_have} = '0;
        dc_at = '0;
        dc_word = '0;
        {mister_ddr_rd, mister_ddr_we} = '0;
        mister_ddr_addr = '0;
        mister_ddr_burstcnt = 8'd1;
        mister_ddr_din = '0;
        mister_ddr_be = '0;
        mister_ddr_rdata = '0;
    end

    always_ff @(posedge clk) begin
        if (mister_ddr_rd && !ddr_busy)
            mister_ddr_rd <= 1'b0;
        /* A write's next word is a request of its own, so the hold drops
         * the words still to go, as RESET is resetting what wrote them. */
        if (mister_ddr_we && !ddr_busy) begin
            if (wr_left == 8'd1 || ddr_hold) begin
                mister_ddr_we <= 1'b0;
                wr_left <= '0;
            end else
                wr_left <= wr_left - 8'd1;
            mister_ddr_addr <= mister_ddr_addr + 29'd1;
            mister_ddr_din <= wbuf[63:0];
            wbuf <= wbuf >> 64;
        end
        if (rd_left != '0 && ddr_dout_ready) begin
            rd_left <= rd_left - 8'd1;
            if (dc_own) begin
                dc_word <= ddr_dout;
                dc_have <= 1'b1;
            end
        end

        /* The port's next request. */
        if (mister_ddr_mem_take) begin
            mister_ddr_addr <= mem_addr;
            mister_ddr_burstcnt <= mem_we ? 8'd1 : mem_beats;
            mister_ddr_be <= mem_be;
            mister_ddr_din <= mem_wdata[63:0];
            wbuf <= mem_wdata >> 64;
            mister_ddr_we <= mem_we;
            mister_ddr_rd <= !mem_we;
            wr_left <= mem_we ? mem_beats : '0;
            rd_left <= mem_we ? '0 : mem_beats;
            dc_own <= 1'b0;
        end else if (dc_wr && dc_go) begin
            mister_ddr_addr <= DC_WORD + 29'(host_addr[DC_AW-1:3]);
            mister_ddr_burstcnt <= 8'd1;
            mister_ddr_din <= {host_wdata, host_wdata};
            mister_ddr_be <= host_addr[2] ? {host_wstrb, 4'h0}
                : {4'h0, host_wstrb};
            mister_ddr_we <= 1'b1;
            wr_left <= 8'd1;
        end else if (dc_issue) begin
            mister_ddr_addr <= DC_WORD + 29'(host_addr[DC_AW-1:3]);
            mister_ddr_burstcnt <= 8'd1;
            mister_ddr_be <= 8'hFF;
            mister_ddr_rd <= 1'b1;
            rd_left <= 8'd1;
            dc_own <= 1'b1;
            dc_at <= host_addr[DC_AW-1:3];
            dc_have <= 1'b0;
        end

        /* A word read for an access that went away, as at a reset of the
         * soft CPU, is not kept for the next. */
        if (dc_have && !dc_rd)
            dc_have <= 1'b0;

        if (dc_rd && dc_go)
            mister_ddr_rdata <= host_addr[2] ? dc_word[63:32] : dc_word[31:0];

        /* A read still waiting for words as the hold ends was swallowed.
         * Its read strobe fell long ago, as the terminator passes the
         * DDR3's idle waitrequest, and nothing issues on this clock. */
        if (hold_end) begin
            rd_left <= '0;
            dc_own <= 1'b0;
        end
    end

`ifdef VERILATOR
    /* A word with no read waiting for it: a read abandoned at the end of a
     * hold was not swallowed after all, and RESET was shorter than it. */
    always_ff @(posedge clk)
        if (ddr_dout_ready && rd_left == '0)
            $error("mister_ddr: a word came with no read waiting for it");
`endif

    /* verilator lint_off UNUSEDSIGNAL */
    logic unused_mister_ddr;
    always_comb unused_mister_ddr = ^{host_addr[1:0]};
    /* verilator lint_on UNUSEDSIGNAL */

endmodule
