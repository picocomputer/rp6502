/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The video section of the machine: the scanline program, the fill and
 * the sprite stage, mode 0, the pointer, the line buffers and the
 * compositor, drawing the beam that timing.sv sweeps from XRAM's render
 * port. wiring.sv gives it the beam, the soft CPU's window at 0x50000000
 * and XRAM's render port.
 */

module vga
    import timing_pkg::*;
(
    input logic clk,
    input logic rst_n,

    /* The beam, timing.sv's. */
    input logic [9:0] h,
    input logic [9:0] v,
    input logic px_first,
    input logic px_last,
    input logic line_start,
    input logic frame_start,

    /* The soft CPU's window at 0x50000000, by b_addr[21:16]: a strobe a
     * clock, with what it reads in vga_b_rdata from the clock after it. */
    input logic b_stb,
    input logic b_we,
    input logic [21:0] b_addr,
    input logic [31:0] b_wdata,
    input logic [3:0] b_wstrb,
    output logic [31:0] vga_b_rdata,

    /* XRAM's render port: the fill's and the sprite stage's addresses,
     * and each one's word two clocks after it. */
    output logic [13:0] vga_f_addr,
    input logic [31:0] f_rdata,
    output logic [13:0] vga_s_addr,
    input logic [31:0] s_rdata,

    output logic [15:0] vga_pix,
    output logic vga_de,
    output logic [2:0] vga_canvas,
    output logic vga_vsync_pulse
);

    /* The line going to the screen, which the beam drew on the line
     * before. */
    logic [9:0] vid_out_v;
    always_comb vid_out_v = v == 10'd0 ? 10'(V_TOTAL - 1) : v - 10'd1;

    /* A read of the window is the pointer's (nothing), the program's or
     * mode 0's, by the address its strobe had. */
    logic [31:0] mode0_b_rdata, prog_b_rdata;
    logic vid_prog_q, vid_m6_q;
    initial begin
        vid_prog_q = 1'b0;
        vid_m6_q = 1'b0;
    end
    always_ff @(posedge clk)
        if (b_stb) begin
            vid_prog_q <= b_addr[17];
            vid_m6_q <= b_addr[21];
        end
    always_comb vga_b_rdata = vid_m6_q ? 32'h0
        : vid_prog_q ? prog_b_rdata : mode0_b_rdata;

    logic [1:0] mf_req;
    logic [13:0] mf_addr[2];
    logic f_rotor, f_sel;
    logic f_any;
    always_comb begin
        f_sel = f_rotor;
        f_any = 1'b0;
        for (int i = 0; i < 2; i++) begin
            logic cand;
            cand = f_rotor ^ 1'(i);
            if (!f_any && mf_req[cand]) begin
                f_sel = cand;
                f_any = 1'b1;
            end
        end
    end
    initial f_rotor = 1'd0;
    always_ff @(posedge clk)
        if (f_any)
            f_rotor <= f_sel + 1'd1;

    logic [7:0] font_bits;
    font font (
        .clk(clk),
        .addr(mf_addr[f_sel]),
        .font_bits(font_bits),
        .w_stb(b_stb && b_we && !b_addr[21]
               && b_addr[18]),
        .w_addr(b_addr[13:0]),
        .w_data(b_wdata)
    );

    /* The fill and the sprite stage each own a slot on XRAM's render
     * port, a word every clock, so a request is always taken: the port
     * reads whatever address each presents, and the word is on that
     * reader's data port two clocks after. */
    logic [1:0] ma_req /*verilator public_flat_rd*/;

    logic [9:0] vid_cw, vid_ch;

    logic [8:0] sched_p_line;
    logic [1:0] sched_p_plane;
    logic [31:0] pm_entry;
    logic [15:0] pm_config;

    prog prog (
        .clk(clk),
        .frame_start(frame_start),
        .v(v),
        .px_first(px_first),
        .prog_vsync_pulse(vga_vsync_pulse),
        .h(h),
        .prog_canvas(vga_canvas),
        .prog_cw(vid_cw),
        .prog_ch(vid_ch),
        .p_line(sched_p_line),
        .p_plane(sched_p_plane),
        .prog_p_entry(pm_entry),
        .prog_p_config(pm_config),
        .s_idx(sp_s_idx),
        .prog_s_data(sp_s_data),
        .b_stb(b_stb && !b_addr[21] && !b_addr[18]
               && b_addr[17]),
        .b_we(b_we),
        .b_addr(b_addr[15:0]),
        .b_wdata(b_wdata),
        .prog_b_rdata(prog_b_rdata)
    );

    /* The beam's derived columns, computed once for the line buffers:
     * the sprite buffers' erase a pixel behind the beam, and the read for
     * the next pixel, which wraps at the line's end. */
    logic vid_h_last;
    logic [9:0] vid_sc_addr, vid_rd_addr;
    always_comb begin
        vid_h_last = h == 10'd799;
        vid_sc_addr = h - 10'd1;
        vid_rd_addr = vid_h_last ? 10'd0 : h + 10'd1;
    end

    /* The row map, derived once in sched.sv and read by every stage. */
    logic [9:0] sched_t;
    logic sched_dbl, sched_pair_start, sched_pair_end, sched_render_now;
    logic sched_term_go;
    logic [15:0] sched_term_cfg;

    logic [15:0] mode0_pix;
    mode0 mode0 (
        .clk(clk),
        .frame_start(frame_start),
        .h(h),
        .px_last(px_last),
        .line_start(line_start),
        .cw(vid_cw),
        .t(sched_t),
        .pair_start(sched_pair_start),
        .pair_end(sched_pair_end),
        .term_go(sched_term_go),
        .term_cfg(sched_term_cfg),
        .mode0_pix(mode0_pix),
        .mode0_f_req(mf_req[1]),
        .mode0_f_addr(mf_addr[1]),
        .f_gnt(f_any && f_sel == 1'd1),
        .f_data(font_bits),
        .b_stb(b_stb && !b_addr[21] && !b_addr[18]
               && !b_addr[17]),
        .b_we(b_we),
        .b_sel(b_addr[20] ? 2'd3 : b_addr[19] ? 2'd2
               : b_addr[16] ? 2'd1 : 2'd0),
        .b_addr(b_addr[15:0]),
        .b_wstrb(b_wstrb),
        .b_wdata(b_wdata),
        .mode0_b_rdata(mode0_b_rdata)
    );

    logic [15:0] m_pix[3];
    logic [12:0] sp_s_idx;
    logic [31:0] sp_s_data;
    logic [16:0] sp_pix[3];

    logic fl_start;
    logic [2:0] fl_mode;
    logic [15:0] fl_attr, fl_config;
    logic fl_done;
    logic [1:0] fl_px_we;
    logic [9:0] fl_px_addr;
    logic [31:0] fl_px_data;
    logic [1:0] m_px_we[3];
    logic [2:0] m_done;
    logic [2:0] sched_term;
    sched sched (
        .clk(clk),
        .rst_n(rst_n),
        .v(v),
        .h(h),
        .line_start(line_start),
        .cw(vid_cw),
        .ch(vid_ch),
        .sched_t(sched_t),
        .sched_dbl(sched_dbl),
        .sched_pair_start(sched_pair_start),
        .sched_pair_end(sched_pair_end),
        .sched_render_now(sched_render_now),
        .sched_p_line(sched_p_line),
        .sched_p_plane(sched_p_plane),
        .p_entry(pm_entry),
        .p_config(pm_config),
        .sched_e_start(fl_start),
        .sched_e_mode(fl_mode),
        .sched_e_attr(fl_attr),
        .sched_e_config(fl_config),
        .e_done(fl_done),
        .e_px_we(fl_px_we),
        .sched_px_we(m_px_we),
        .sched_done(m_done),
        .sched_term(sched_term),
        .sched_term_go(sched_term_go),
        .sched_term_cfg(sched_term_cfg)
    );
    fill fill (
        .clk(clk),
        .row_start(vid_row_start),
        .start(fl_start),
        .mode(fl_mode),
        .attr_i(fl_attr),
        .config_ptr_i(fl_config),
        .t_row(sched_p_line),
        .cw(vid_cw),
        .fill_a_req(ma_req[0]),
        .fill_a_addr(vga_f_addr),
        .a_gnt(ma_req[0]),
        .a_rdata(f_rdata),
        .fill_f_req(mf_req[0]),
        .fill_f_addr(mf_addr[0]),
        .f_gnt(f_any && f_sel == 1'd0),
        .f_data(font_bits),
        .fill_px_we(fl_px_we),
        .fill_px_addr(fl_px_addr),
        .fill_px_data(fl_px_data),
        .fill_done(fl_done)
    );
    genvar gi;
    generate
        for (gi = 0; gi < 3; gi++) begin : gen_mode
            linebuf linebuf (
                .clk(clk),
                .rd_addr(vid_rd_addr),
                .h_last(vid_h_last),
                .px_last(px_last),
                .line_start(line_start),
                .flip_ok(vid_flip_ok),
                .next_ok(vid_next_ok),
                .px_we(m_px_we[gi]),
                .px_addr(fl_px_addr),
                .px_data(fl_px_data),
                .done_i(m_done[gi]),
                .linebuf_pix(m_pix[gi])
            );
        end
    endgenerate

    /* The pointer's registers and the system shape's image, at
     * 0x50200000, where b_addr[21] sets them apart. */
    logic m6_on, m6_sys;
    logic [15:0] m6_at;
    logic signed [15:0] m6_x, m6_y;
    logic [7:0] m6_hot_x, m6_hot_y, m6_wh;
    logic [6:0] sp_img_addr;
    logic [31:0] m6_q;
    mode6 mode6 (
        .clk(clk),
        .frame_start(frame_start),
        .b_stb(b_stb && b_addr[21]),
        .b_we(b_we),
        .b_addr(b_addr[12:0]),
        .b_wdata(b_wdata),
        .mode6_on(m6_on),
        .mode6_sys(m6_sys),
        .mode6_at(m6_at),
        .mode6_x(m6_x),
        .mode6_y(m6_y),
        .mode6_hot_x(m6_hot_x),
        .mode6_hot_y(m6_hot_y),
        .mode6_wh(m6_wh),
        .img_addr(sp_img_addr),
        .mode6_q(m6_q)
    );

    sprite sprite (
        .clk(clk),
        .sc_addr(vid_sc_addr),
        .rd_addr(vid_rd_addr),
        .h_last(vid_h_last),
        .px_last(px_last),
        .line_start(line_start),
        .cw(vid_cw),
        .t_row(sched_t[8:0]),
        .render_now(sched_render_now),
        .pair_start(sched_pair_start),
        .pair_end(sched_pair_end),
        .sprite_s_idx(sp_s_idx),
        .s_data(sp_s_data),
        .sprite_pix(sp_pix),
        .sprite_a_req(ma_req[1]),
        .sprite_a_addr(vga_s_addr),
        .a_rdata(s_rdata),
        .m6_on(m6_on),
        .m6_sys(m6_sys),
        .m6_at(m6_at),
        .m6_x(m6_x),
        .m6_y(m6_y),
        .m6_hot_x(m6_hot_x),
        .m6_hot_y(m6_hot_y),
        .m6_wh(m6_wh),
        .sprite_img_addr(sp_img_addr),
        .m6_q(m6_q)
    );

    logic vid_de /*verilator public_flat_rd*/;

    /* A 320 wide canvas spans two lines of timing per row of graphics.
     * The row is drawn across a pair of the beam's lines and goes to the
     * screen once, on the odd line of the screen's pair, which is the
     * first line after the drawing; the even line goes out blank. The
     * scaler still receives ch rows. */
    /* A line buffer flips where a pair starts, and next_ok says the line
     * about to start is one; a row of graphics starts where a pair does. */
    logic vid_dbl, vid_flip_ok, vid_next_ok, vid_row_start;
    always_comb vid_dbl = sched_dbl;
    always_comb vid_flip_ok = sched_pair_start;
    always_comb vid_next_ok = sched_pair_end;
    always_comb vid_row_start = line_start && sched_pair_start;
    always_comb vid_de = px_last && h < vid_cw
        && (vid_dbl ? vid_out_v[0] && vid_out_v < {vid_ch[8:0], 1'b0}
                    : vid_out_v < vid_ch);

    logic [15:0] c_pix[3];
    always_comb
        for (int i = 0; i < 3; i++)
            c_pix[i] = sched_term[i] ? mode0_pix : m_pix[i];
    compose compose (
        .clk(clk),
        .de(vid_de),
        .p0_pix(c_pix[0]),
        .s0_pix(sp_pix[0]),
        .p1_pix(c_pix[1]),
        .s1_pix(sp_pix[1]),
        .p2_pix(c_pix[2]),
        .s2_pix(sp_pix[2]),
        .compose_pix(vga_pix),
        .compose_de(vga_de)
    );

endmodule
