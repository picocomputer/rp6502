/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The memory front end of the MiSTer: wiring's two memory ports and the
 * boot loader, made into mister_ddr's requests of the DDR3. The Pocket's
 * is pocket_stage, in front of its SDRAM.
 *
 * The soft CPU's memory is the start of its block in the DDR3, MEM_BASE
 * of mister_version_pkg, so the cache's line n, of LINE_WORDS words, is
 * the DDR3's LINE_BEATS words from MEM_BASE + n * 4 * LINE_WORDS, one
 * request. A write is posted: it is done for the cache once mister_ddr has
 * it. A read is done once all its words are in, word 0 of the line in
 * the first's low half.
 *
 * The staging store is the DDR3 from MEM_BASE at its byte address, so
 * STAGE + n is the soft CPU's n, as on every host, and the store reaches
 * everything of the core's in the DDR3. A write is one word of the DDR3
 * with the strobes' byte enables in its half, and is posted: the access
 * is taken when mister_ddr has it. A read is served from the look-ahead,
 * the store's aligned line, as long as the cache's, that the last read
 * missed in, which a miss fetches as one burst. A write to that line is
 * put into it as well, so a read after a write is given its bytes. The
 * look-ahead is dropped wherever the DDR3 may have changed under it: at
 * the soft CPU's reset, at a line the cache writes over it, and at fence,
 * the edges of a Load ROM, between which Main writes the DDR3 itself
 * (mister_core).
 *
 * The boot loader's writes, x_avail with x_addr and x_data, a halfword
 * of the soft CPU's memory, each go out as one word of the DDR3 with the
 * two byte enables of its half, and mister_mem_x_take takes one. It
 * comes first, and it writes only while the soft CPU is held.
 *
 * Like mister_ddr, this module is outside the soft CPU's reset, rst_n:
 * at it, a request not yet with mister_ddr is dropped, and a read that
 * is goes on to its end, unanswered, or is dropped by mister_ddr at the
 * end of a RESET, so the cache, which starts afresh, never takes a line
 * it did not ask for, and no write of the run before reaches the DDR3
 * after the boot loader's.
 */

module mister_mem
    import mem_pkg::*, mister_version_pkg::*;
#(
    /* The cache's line, in the soft CPU's words: four or more, a power of
     * two. */
    parameter int LINE_WORDS = 8
) (
    input logic clk,
    input logic rst_n,
    input logic fence,

    /* wiring's staging port. */
    input logic stage_pend,
    input logic stage_we,
    input logic [27:0] stage_addr,
    input logic [31:0] stage_wdata,
    input logic [3:0] stage_wstrb,
    output logic mister_mem_stage_stall,
    output logic [31:0] mister_mem_stage_word,

    /* wiring's line port. */
    input logic line_pend,
    input logic line_we,
    input logic [MEM_AW-$clog2(LINE_WORDS)-1:0] line_addr,
    input logic [32*LINE_WORDS-1:0] line_wdata,
    output logic [32*LINE_WORDS-1:0] mister_mem_line_rdata,
    output logic mister_mem_line_done,

    /* The boot loader's writer. */
    input logic x_avail,
    input logic [MEM_AW:0] x_addr,
    input logic [15:0] x_data,
    output logic mister_mem_x_take,

    /* mister_ddr's client. */
    output logic mister_mem_req,
    output logic mister_mem_we,
    output logic [28:0] mister_mem_addr,
    output logic [7:0] mister_mem_beats,
    output logic [7:0] mister_mem_be,
    output logic [32*LINE_WORDS-1:0] mister_mem_wdata,
    input logic ddr_take,
    input logic ddr_rvalid,
    input logic ddr_rlast,
    /* The read will get no more words: mister_ddr abandoned it at the end
     * of a RESET. */
    input logic ddr_rdrop,
    input logic [63:0] ddr_rdata
);

    /* A line, the cache's and the look-ahead's, is a request of the
     * DDR3's words, as many as the line port's width holds. LINE_AB counts the
     * address bits of a byte in its line, BEAT_AB those of a DDR3 word in
     * it. */
    localparam int LINE_W = $bits(line_wdata);
    localparam logic [7:0] LINE_BEATS = 8'(LINE_W / 64);
    localparam int LINE_AB = $clog2(LINE_W / 8);
    localparam int BEAT_AB = LINE_AB - 3;
    localparam logic [28:0] MEM_WORD = 29'(MEM_BASE >> 3);

    /* The read with mister_ddr, whose words come in: none, the cache's
     * line or the look-ahead's. stale says it is not to be answered. */
    typedef enum logic [1:0] {RD_NONE, RD_LINE, RD_STAGE} rd_t;
    rd_t rd_own;
    logic stale;

    logic la_valid;
    logic [27:LINE_AB] la_addr;
    logic [LINE_W-1:0] la_data;
    logic la_hit;
    always_comb begin
        la_hit = la_valid && la_addr == stage_addr[27:LINE_AB];
        mister_mem_stage_word =
            la_data[{stage_addr[LINE_AB-1:2], 5'd0} +: 32];
    end

    /* The requests, the boot loader's first. A read is asked for only
     * once the last is in. */
    logic line_go, stage_go, sel_line, sel_stage;
    always_comb begin
        line_go = rst_n && line_pend && !mister_mem_line_done
            && (line_we || rd_own == RD_NONE);
        stage_go = rst_n && stage_pend
            && (stage_we || (!la_hit && rd_own == RD_NONE));
        sel_line = !x_avail && line_go;
        sel_stage = !x_avail && !line_go && stage_go;
        mister_mem_req = x_avail || line_go || stage_go;
    end
    always_comb begin
        mister_mem_x_take = x_avail && ddr_take;
        mister_mem_stage_stall = stage_pend && (stage_we
            ? !(sel_stage && ddr_take) : !la_hit);
    end

    always_comb begin
        mister_mem_we = 1'b1;
        mister_mem_beats = 8'd1;
        mister_mem_be = 8'hFF;
        mister_mem_wdata = line_wdata;
        if (x_avail) begin
            mister_mem_addr = MEM_WORD + 29'(x_addr[MEM_AW:2]);
            mister_mem_be = 8'b11 << {x_addr[1:0], 1'b0};
            mister_mem_wdata = LINE_W'({4{x_data}});
        end else if (sel_line) begin
            mister_mem_we = line_we;
            mister_mem_addr = MEM_WORD + 29'({line_addr, BEAT_AB'(1'b0)});
            mister_mem_beats = LINE_BEATS;
        end else if (stage_we) begin
            mister_mem_addr = MEM_WORD + 29'(stage_addr[27:3]);
            mister_mem_be = stage_addr[2] ? {stage_wstrb, 4'h0}
                : {4'h0, stage_wstrb};
            mister_mem_wdata = LINE_W'({stage_wdata, stage_wdata});
        end else begin
            mister_mem_we = 1'b0;
            mister_mem_addr = MEM_WORD
                + 29'({stage_addr[27:LINE_AB], BEAT_AB'(1'b0)});
            mister_mem_beats = LINE_BEATS;
        end
    end

    /* A read's words shift down into the line they are for, so the last
     * leaves word 0 in the low bits. */
    logic answer;
    always_comb answer = ddr_rlast && !stale && rst_n
        && !(fence && rd_own == RD_STAGE);

    initial begin
        rd_own = RD_NONE;
        stale = 1'b0;
        la_valid = 1'b0;
        la_addr = '0;
        la_data = '0;
        mister_mem_line_rdata = '0;
        mister_mem_line_done = 1'b0;
    end

    always_ff @(posedge clk) begin
        if (!line_pend)
            mister_mem_line_done <= 1'b0;

        if (ddr_rvalid) begin
            if (rd_own == RD_LINE)
                mister_mem_line_rdata <= {ddr_rdata,
                    mister_mem_line_rdata[LINE_W-1:64]};
            else
                la_data <= {ddr_rdata, la_data[LINE_W-1:64]};
        end
        if (ddr_rlast || ddr_rdrop) begin
            rd_own <= RD_NONE;
            stale <= 1'b0;
            if (answer && rd_own == RD_LINE)
                mister_mem_line_done <= 1'b1;
            if (answer && rd_own == RD_STAGE)
                la_valid <= 1'b1;
        end

        if (ddr_take && sel_line) begin
            if (line_we) begin
                mister_mem_line_done <= 1'b1;
                if (la_addr == $bits(la_addr)'(line_addr))
                    la_valid <= 1'b0;
            end else
                rd_own <= RD_LINE;
        end
        if (ddr_take && sel_stage) begin
            if (stage_we) begin
                for (int b = 0; b < 4; b++)
                    if (la_hit && stage_wstrb[b])
                        la_data[{stage_addr[LINE_AB-1:2], 2'(b), 3'd0} +: 8]
                            <= stage_wdata[8 * b +: 8];
            end else begin
                rd_own <= RD_STAGE;
                la_valid <= 1'b0;
                la_addr <= stage_addr[27:LINE_AB];
            end
        end

        if (fence) begin
            la_valid <= 1'b0;
            if (rd_own == RD_STAGE && !ddr_rlast && !ddr_rdrop)
                stale <= 1'b1;
        end
        if (!rst_n) begin
            la_valid <= 1'b0;
            if (rd_own != RD_NONE && !ddr_rlast && !ddr_rdrop)
                stale <= 1'b1;
        end
    end

    /* verilator lint_off UNUSEDSIGNAL */
    logic unused_mister_mem;
    always_comb unused_mister_mem = ^{stage_addr[1:0]};
    /* verilator lint_on UNUSEDSIGNAL */

endmodule
