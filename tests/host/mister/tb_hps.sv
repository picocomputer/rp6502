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
 *
 * hps_io.sv uio_block, the SD slot's half, VDNUM=1 and BLKSZ 2: while
 * gp_out's io enable is up, a command's first word is the command and
 * each strobe counts a word, saturating. UIO_GET_SDSTAT, 0x16, answers its
 * command word with {1, sd_blk_cnt, BLKSZ, slot 0, sd_wr, sd_rd} and its
 * third and fourth with the two halves of sd_lba. 0x0X17 and 0x0X18 raise
 * sd_ack for slot X, here only 0, and zero sd_buff_addr; then each word
 * of 0x17 is a word of the buffer, put on sd_buff_dout with sd_buff_wr a
 * clock later and sd_buff_addr stepped two clocks after that, and each
 * word of 0x18 answers with sd_buff_din and steps sd_buff_addr. 0x1d's
 * four words are img_size, 16 bits each from the bottom, and 0x1c's
 * word raises img_mounted with img_readonly its bit 7. The io enable's
 * fall ends a command, dropping sd_ack and img_mounted. The answer to a
 * word is tb_hps_io_dout, which the ARM reads in gp_in.
 *
 * hps_io.sv uio_block, the analog triggers: UIO_ATRIG, 0x46, takes a
 * player in its second word and {RT, LT} for that player in its third,
 * which hold until the next. hps_io has six players; RP6502.sv wires the
 * first four, as tb_hps_joystick_trig has them, player 0 the lowest.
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
    output logic [15:0] tb_hps_dout,

    output logic [15:0] tb_hps_io_dout,
    output logic tb_hps_img_mounted,
    output logic tb_hps_img_readonly,
    output logic [63:0] tb_hps_img_size,
    input logic [31:0] sd_lba,
    input logic [5:0] sd_blk_cnt,
    input logic sd_rd,
    input logic sd_wr,
    output logic tb_hps_sd_ack,
    output logic [12:0] tb_hps_sd_buff_addr,
    output logic [15:0] tb_hps_sd_buff_dout,
    input logic [15:0] sd_buff_din,
    output logic tb_hps_sd_buff_wr,

    output logic [3:0][15:0] tb_hps_joystick_trig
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

    logic io_clk, io_strobe, fp_enable, io_enable;
    logic [15:0] io_din;
    always_comb begin
        io_din = gp_outr[15:0];
        io_clk = gp_outr[17];
        fp_enable = !gp_outr[19] && gp_outr[18];
        io_enable = !gp_outr[19] && gp_outr[20];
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

    localparam logic [15:0] UIO_GET_SDSTAT = 16'h16;
    localparam logic [7:0] UIO_SECTOR_RD = 8'h17;
    localparam logic [7:0] UIO_SECTOR_WR = 8'h18;
    localparam logic [15:0] UIO_SET_SDSTAT = 16'h1c;
    localparam logic [15:0] UIO_SET_SDINFO = 16'h1d;
    localparam logic [15:0] UIO_ATRIG = 16'h46;

    logic [15:0] ucmd, io_dout;
    logic [3:0] byte_cnt;
    logic [2:0] b_wr;
    logic [7:0] atrig_idx;
    initial begin
        {ucmd, io_dout, byte_cnt, b_wr, atrig_idx} = '0;
        tb_hps_joystick_trig = '0;
        {tb_hps_img_mounted, tb_hps_img_readonly, tb_hps_sd_ack} = '0;
        tb_hps_img_size = '0;
        tb_hps_sd_buff_addr = '0;
        tb_hps_sd_buff_dout = '0;
        tb_hps_sd_buff_wr = 1'b0;
    end
    always_comb tb_hps_io_dout = fp_enable ? 16'd0 : io_dout;

    always_ff @(posedge clk_sys) begin
        tb_hps_sd_buff_wr <= b_wr[0];
        if (b_wr[2] && !(&tb_hps_sd_buff_addr))
            tb_hps_sd_buff_addr <= tb_hps_sd_buff_addr + 13'd1;
        b_wr <= b_wr << 1;
        if (!io_enable) begin
            ucmd <= '0;
            byte_cnt <= '0;
            tb_hps_sd_ack <= 1'b0;
            io_dout <= '0;
            tb_hps_img_mounted <= 1'b0;
        end else if (io_strobe) begin
            io_dout <= '0;
            if (!(&byte_cnt))
                byte_cnt <= byte_cnt + 4'd1;
            if (byte_cnt == 4'd0) begin
                ucmd <= io_din;
                if (io_din == UIO_GET_SDSTAT)
                    io_dout <= {1'b1, sd_blk_cnt, 3'd2, 4'd0, sd_wr, sd_rd};
                if (io_din[15:12] == 4'd0 && (io_din[7:0] == UIO_SECTOR_RD
                        || io_din[7:0] == UIO_SECTOR_WR))
                    tb_hps_sd_ack <= io_din[11:8] == 4'd0;
                tb_hps_sd_buff_addr <= '0;
            end else if (ucmd == UIO_GET_SDSTAT) begin
                if (byte_cnt == 4'd2)
                    io_dout <= sd_lba[15:0];
                if (byte_cnt == 4'd3)
                    io_dout <= sd_lba[31:16];
            end else if (ucmd[15:12] == 4'd0 && ucmd[7:0] == UIO_SECTOR_RD) begin
                tb_hps_sd_buff_dout <= io_din;
                b_wr <= 3'd1;
            end else if (ucmd[15:12] == 4'd0 && ucmd[7:0] == UIO_SECTOR_WR) begin
                if (!(&tb_hps_sd_buff_addr))
                    tb_hps_sd_buff_addr <= tb_hps_sd_buff_addr + 13'd1;
                io_dout <= sd_buff_din;
            end else if (ucmd == UIO_SET_SDSTAT) begin
                tb_hps_img_mounted <= 1'b1;
                tb_hps_img_readonly <= io_din[7];
            end else if (ucmd == UIO_SET_SDINFO && byte_cnt < 4'd5)
                tb_hps_img_size[(byte_cnt - 4'd1) * 16 +: 16] <= io_din;
            else if (ucmd == UIO_ATRIG) begin
                if (byte_cnt == 4'd1)
                    atrig_idx <= io_din[7:0];
                if (byte_cnt == 4'd2 && atrig_idx < 8'd4)
                    tb_hps_joystick_trig[atrig_idx[1:0]] <= io_din;
            end
        end
    end

    /* verilator lint_off UNUSEDSIGNAL */
    logic unused_tb_hps;
    always_comb unused_tb_hps = ^{gp_outr[31:21], gp_outr[16], file_ext,
        req_io[1]};
    /* verilator lint_on UNUSEDSIGNAL */

endmodule
