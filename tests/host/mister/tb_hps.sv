/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The FPGA side of a download from the HPS, in clk_sys: sys_top's half
 * of the handshake and hps_io's file transfer, WIDE=1, as the Template
 * pinned in src/host/mister/sys.pin has them. The ARM is the test, which
 * drives gp_out as Main_MiSTer's fpga_spi does (fpga_io.cpp) and waits on
 * tb_hps_ack.
 *
 * sys_top.v: gp_out reaches clk_sys through two flops, and io_wait, which
 * is hps_io's ioctl_wait, the core's, freezes rack and io_ack except on
 * the clock of a strobe:
 *
 *     if(~(io_wait | vs_wait) | io_strobe) begin
 *         rack <= io_clk;
 *         io_ack <= rack;
 *     end
 *
 * vs_wait is raised only by a command that downloads leave out.
 *
 * hps_io.sv fio_block, the download half: a command's first word is the
 * command, FIO_FILE_TX's next word starts (non-zero) or ends (zero) a
 * download, and each word of FIO_FILE_TX_DAT is one ioctl_wr, which
 * follows its strobe by two clocks with ioctl_addr and ioctl_dout set on
 * the strobe's clock. The first word is at 0; after it each word adds 2,
 * and so does the end of a download, whether or not a word came.
 */

module tb_hps (
    input logic clk_sys,
    input logic [31:0] gp_out,
    input logic io_wait,
    output logic tb_hps_ack,

    output logic tb_hps_download,
    output logic [15:0] tb_hps_index,
    output logic tb_hps_wr,
    output logic [26:0] tb_hps_addr,
    output logic [15:0] tb_hps_dout
);

    localparam logic [15:0] FIO_FILE_TX = 16'h53;
    localparam logic [15:0] FIO_FILE_TX_DAT = 16'h54;
    localparam logic [15:0] FIO_FILE_INDEX = 16'h55;
    localparam logic [15:0] FIO_FILE_INFO = 16'h56;

    logic [31:0] gp_outd, gp_outr;
    logic rack;
    initial {gp_outd, gp_outr, rack, tb_hps_ack} = '0;
    always_ff @(posedge clk_sys) begin
        gp_outr <= gp_outd;
        gp_outd <= gp_out;
    end

    logic io_clk, io_strobe, fp_enable;
    logic [15:0] io_din;
    always_comb begin
        io_din = gp_outr[15:0];
        io_clk = gp_outr[17];
        fp_enable = !gp_outr[19] && gp_outr[18];
        io_strobe = !rack && io_clk;
    end

    always_ff @(posedge clk_sys)
        if (!io_wait || io_strobe) begin
            rack <= io_clk;
            tb_hps_ack <= rack;
        end

    logic [15:0] cmd;
    logic [2:0] cnt;
    logic has_cmd, wr, skip_add;
    logic [1:0] req_io;
    logic [31:0] file_ext;
    initial begin
        {has_cmd, wr, skip_add, req_io, cnt, cmd} = '0;
        {tb_hps_download, tb_hps_wr, tb_hps_addr, tb_hps_index} = '0;
        tb_hps_dout = '0;
        file_ext = '0;
    end

    always_ff @(posedge clk_sys) begin
        tb_hps_wr <= wr;
        wr <= 1'b0;
        if (!fp_enable) begin
            if (has_cmd && cmd == FIO_FILE_TX) begin
                tb_hps_download <= req_io[0];
                skip_add <= req_io[0];
            end
            has_cmd <= 1'b0;
        end else if (io_strobe) begin
            if (!has_cmd) begin
                cmd <= io_din;
                has_cmd <= 1'b1;
                cnt <= '0;
                req_io <= '0;
            end else
                case (cmd)
                    FIO_FILE_INFO:
                        if (!cnt[1]) begin
                            if (cnt == 3'd0)
                                file_ext[31:16] <= io_din;
                            else
                                file_ext[15:0] <= io_din;
                            cnt <= cnt + 3'd1;
                        end
                    FIO_FILE_INDEX:
                        tb_hps_index <= io_din;
                    FIO_FILE_TX: begin
                        cnt <= cnt + 3'd1;
                        case (cnt)
                            3'd0:
                                if (io_din[7:0] != 8'd0) begin
                                    tb_hps_addr <= '0;
                                    req_io <= io_din[7:0] == 8'hAA
                                        ? 2'b10 : 2'b01;
                                end else begin
                                    if (tb_hps_download)
                                        tb_hps_addr <= tb_hps_addr + 27'd2;
                                    tb_hps_download <= 1'b0;
                                end
                            3'd1: tb_hps_addr[15:0] <= io_din;
                            3'd2: tb_hps_addr[26:16] <= io_din[10:0];
                            default: ;
                        endcase
                    end
                    FIO_FILE_TX_DAT: begin
                        if (!skip_add)
                            tb_hps_addr <= tb_hps_addr + 27'd2;
                        skip_add <= 1'b0;
                        if (tb_hps_download) begin
                            tb_hps_dout <= io_din;
                            wr <= 1'b1;
                        end
                    end
                    default: ;
                endcase
        end
    end

    /* verilator lint_off UNUSEDSIGNAL */
    logic unused_tb_hps;
    always_comb unused_tb_hps = ^{gp_outr[31:20], gp_outr[16], file_ext,
        req_io[1]};
    /* verilator lint_on UNUSEDSIGNAL */

endmodule
