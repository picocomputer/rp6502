/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The DDR3's port, sys_top's DDRAM, an Avalon slave in clk_sys: a 64-bit
 * word at each address, the physical byte address over 8, its
 * waitrequest ddr_busy and its readdatavalid ddr_dout_ready. Two windows
 * of the host window (sw/bridge.h) share it:
 *
 * Window 5's slots, the savestates' four slots, SS_SLOT bytes each from
 * SS_BASE (mister_version_pkg), which the firmware moves a word at a
 * time: ss_idx counts the words from SS_BASE, in the four slots and
 * nowhere else, and steps on after each. A write of SS_HI writes {it,
 * SS_LO} at ss_idx, and one of SS_CTL reads the word there into ss_rdata.
 * ss_act is high from either until the DDR3 has taken the write or
 * answered the read, and one that comes meanwhile is ignored.
 *
 * Window 6, the debug console's aperture: DCON_MAX bytes of the DDR3
 * from DCON_BASE, at their offset in the window, read and written as
 * memory, a byte, a half or a word at a time, with byte enables, and
 * never cached, so the ARM's /dev/mem and the soft CPU see one memory.
 * mister_ddr_stall holds the soft CPU's access until it is done: a read
 * until its word is here, and a write until the port can take it. A
 * write is then posted, so the soft CPU runs on while the DDR3 takes it,
 * and the next access to either window waits for it, which keeps them
 * in order.
 *
 * The port takes one request at a time, the next only once the last is
 * taken and, for a read, answered. Window 5's request, which waits in
 * ss_pend when it comes while the port is busy, goes before window 6's,
 * so a savestate's words go out in their order whatever the console
 * does, and window 6 waits. A request the DDR3 has is seen through,
 * whatever resets meanwhile, since an Avalon master may not take one
 * back; window 6's read word is taken only by an access to the address
 * it was read from.
 */

module mister_ddr
    import mister_version_pkg::*;
(
    input logic clk,

    /* The host window's access, as wiring gives it, and the windows'
     * strobes: ss_stb for window 5's slot registers, SS_ADDR to SS_CTL,
     * and dc_stb for window 6. */
    input logic [15:0] host_addr,
    input logic host_we,
    input logic [31:0] host_wdata,
    input logic [3:0] host_wstrb,
    input logic ss_stb,
    input logic dc_stb,
    /* The access is not taken this clock. */
    output logic mister_ddr_stall,
    /* What a read of either window gives, from the clock after it is
     * taken until the next access to them. */
    output logic [31:0] mister_ddr_rdata,

    output logic [28:0] mister_ddr_addr,
    output logic [63:0] mister_ddr_din,
    output logic [7:0] mister_ddr_be,
    output logic mister_ddr_rd,
    output logic mister_ddr_we,
    input logic ddr_busy,
    input logic [63:0] ddr_dout,
    input logic ddr_dout_ready
);

    localparam int SS_AW = $clog2(SS_SLOT / 2);
    localparam logic [28:0] SS_WORD = 29'(SS_BASE >> 3);
    localparam int DC_AW = $clog2(DCON_MAX);
    localparam logic [28:0] DC_WORD = 29'(DCON_BASE >> 3);

    /* The port: a request is held on it until the DDR3 takes it, and a
     * read is answered after; dc_own says whose request it was. */
    logic port_free, rd_wait, dc_own;
    always_comb port_free = !mister_ddr_rd && !mister_ddr_we && !rd_wait;

    /* Window 5's slots. */
    logic ss_act, ss_pend, ss_pend_we;
    logic [SS_AW-1:0] ss_idx;
    logic [31:0] ss_wlo;
    logic [63:0] ss_rdata, ss_pend_din;
    logic [28:0] ss_pend_addr;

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
            : port_free && !ss_pend;
        /* A read goes to the port when it is free, and none of window
         * 5's waits or is the one answered. */
        dc_issue = dc_stb && port_free && !ss_pend && !dc_go;
        mister_ddr_stall = dc_stb && !dc_go;
    end

    initial begin
        {ss_act, ss_pend, ss_pend_we} = '0;
        ss_idx = '0;
        ss_wlo = '0;
        ss_rdata = '0;
        ss_pend_din = '0;
        ss_pend_addr = '0;
        {rd_wait, dc_own, dc_have} = '0;
        dc_at = '0;
        dc_word = '0;
        {mister_ddr_rd, mister_ddr_we} = '0;
        mister_ddr_addr = '0;
        mister_ddr_din = '0;
        mister_ddr_be = '0;
        mister_ddr_rdata = '0;
    end

    always_ff @(posedge clk) begin
        if ((mister_ddr_rd || mister_ddr_we) && !ddr_busy) begin
            {mister_ddr_rd, mister_ddr_we} <= '0;
            if (mister_ddr_we && !dc_own)
                ss_act <= 1'b0;
        end
        if (rd_wait && ddr_dout_ready) begin
            rd_wait <= 1'b0;
            if (dc_own) begin
                dc_word <= ddr_dout;
                dc_have <= 1'b1;
            end else begin
                ss_rdata <= ddr_dout;
                ss_act <= 1'b0;
            end
        end

        /* Window 5's registers. A transfer waits in ss_pend for the
         * port. */
        if (ss_stb && host_we)
            case (host_addr[4:2])
                3'd1: ss_idx <= host_wdata[SS_AW-1:0];
                3'd2: ss_wlo <= host_wdata;
                3'd3, 3'd4:
                    if (!ss_act) begin
                        ss_pend <= 1'b1;
                        ss_pend_we <= host_addr[4:2] == 3'd3;
                        ss_pend_addr <= SS_WORD + 29'(ss_idx);
                        ss_pend_din <= {host_wdata, ss_wlo};
                        ss_act <= 1'b1;
                        ss_idx <= ss_idx + 1'd1;
                    end
                default: ;
            endcase

        /* The port's next request. */
        if (port_free && ss_pend) begin
            ss_pend <= 1'b0;
            mister_ddr_addr <= ss_pend_addr;
            mister_ddr_din <= ss_pend_din;
            mister_ddr_be <= 8'hFF;
            mister_ddr_we <= ss_pend_we;
            mister_ddr_rd <= !ss_pend_we;
            rd_wait <= !ss_pend_we;
            dc_own <= 1'b0;
        end else if (dc_wr && dc_go) begin
            mister_ddr_addr <= DC_WORD + 29'(host_addr[DC_AW-1:3]);
            mister_ddr_din <= {host_wdata, host_wdata};
            mister_ddr_be <= host_addr[2] ? {host_wstrb, 4'h0}
                : {4'h0, host_wstrb};
            mister_ddr_we <= 1'b1;
            dc_own <= 1'b1;
        end else if (dc_rd && dc_issue) begin
            mister_ddr_addr <= DC_WORD + 29'(host_addr[DC_AW-1:3]);
            mister_ddr_be <= 8'hFF;
            mister_ddr_rd <= 1'b1;
            rd_wait <= 1'b1;
            dc_own <= 1'b1;
            dc_at <= host_addr[DC_AW-1:3];
            dc_have <= 1'b0;
        end

        /* A word read for an access that went away, as at a reset of the
         * soft CPU, is not kept for the next. */
        if (dc_have && !dc_rd)
            dc_have <= 1'b0;

        if (ss_stb && !host_we)
            case (host_addr[4:2])
                3'd1: mister_ddr_rdata <= 32'(ss_idx);
                3'd2: mister_ddr_rdata <= ss_rdata[31:0];
                3'd3: mister_ddr_rdata <= ss_rdata[63:32];
                3'd4: mister_ddr_rdata <= {31'd0, ss_act};
                default: mister_ddr_rdata <= '0;
            endcase
        if (dc_rd && dc_go)
            mister_ddr_rdata <= host_addr[2] ? dc_word[63:32] : dc_word[31:0];
    end

    /* verilator lint_off UNUSEDSIGNAL */
    logic unused_mister_ddr;
    always_comb unused_mister_ddr = ^{host_addr[1:0]};
    /* verilator lint_on UNUSEDSIGNAL */

endmodule
