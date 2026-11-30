/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The core's top, which sys/sys_top.v instantiates as emu. It has the
 * shape of Template_MiSTer's Template.sv: every port this core does not
 * use is tied off, hps_io talks to the HPS, rtl/pll makes the clocks and
 * mister_core is the machine.
 *
 * The video is each canvas at its own size and aspect, 60 Hz, progressive
 * (README.md's Video). A 320 wide canvas is 15 kHz, so an analog monitor
 * that takes only 31 kHz, forced_scandoubler in MiSTer.ini, gets the
 * scaler's picture; direct_video and 15 kHz CRTs get the core's own.
 */

module emu
(
    `include "sys/emu_ports.vh"
);

    assign ADC_BUS = 'Z;
    assign USER_OUT = '1;
    assign {SD_SCK, SD_MOSI, SD_CS} = 'Z;

    assign VGA_SL = '0;
    assign VGA_F1 = 1'b0;
    assign VGA_DISABLE = 1'b0;
    assign HDMI_FREEZE = 1'b0;
    assign HDMI_BLACKOUT = 1'b0;
    assign HDMI_BOB_DEINT = 1'b0;

    assign AUDIO_S = 1'b1;
    assign AUDIO_MIX = '0;

    assign LED_DISK = '0;
    assign LED_POWER = '0;
    assign BUTTONS = '0;

    wire clk_sys, clk_a2, clk_ph, pll_locked;
    pll pll (
        .refclk(CLK_50M),
        .rst(1'b0),
        .outclk_0(clk_sys),
        .outclk_1(clk_a2),
        .outclk_2(clk_ph),
        .locked(pll_locked)
    );

    /* CONF_STR's second field is the savestates' slots in the DDR3,
     * SS<base>:<size> from mister_version_pkg, which Main fills from the
     * ROM's savestate files at each Load ROM and writes back as they
     * change. It has no UART field, so the OSD has no UART mode and Main
     * leaves the console's serial line to MiSTer's Linux, which has it as
     * /dev/ttyS1. FS1 is Load ROM, a file at ioctl index 1 with its save,
     * S, mounted on SD slot 0. Status bits 2:1 are the Savestate Slot, and
     * 3 and 4 Save state and Load state, which Main pulses and mister_core
     * latches; d0 greys both until status_menumask bit 0, a Load ROM has
     * come. I is the popups the firmware raises through info. Status bit
     * 0 is the OSD's reset, and Main raises it while it loads a core's
     * boot ROMs. P1 is the Settings page, whose entries, at status bits
     * 15:5, the firmware follows as they change: the Keyboard at 7:5, the
     * Pocket's list, and the time zone, TZ_CONF from mister_version_pkg,
     * a Region at 10:8 and a City at 15:11 for each region of
     * core/def/tz.def but Etc/UTC, which Main shows by status_menumask
     * bit n for region n, as the firmware sets it from the Region. Each
     * list has its default first, so a status of 0 is US and Etc/UTC.
     * Main keeps them with the core's settings. P2 and on are the
     * credits, CREDITS_CONF from mister_version_pkg, pages of text lines
     * made from credits.txt. J names the joysticks' buttons from bit 4,
     * the RIA's gamepad less C, Z and Home, by the names Main maps a
     * controller's by, the SNES's positions (joymapping.cpp,
     * map_joystick). It is J and not J1, which would
     * give the keyboard to joystick 0 (user_io.cpp, joy_force). */
    `include "build_id.v"
    localparam CONF_STR = {
        "RP6502;", mister_version_pkg::SS_CONF, ";",
        "FS1,RP*,Load ROM;",
        "-;",
        "O[2:1],Savestate Slot,1,2,3,4;",
        "d0R[3],Save state;",
        "d0R[4],Load state;",
        "-;",
        "P1,Settings;",
        "P1O[7:5],Keyboard,US,DK,DE,FR,PL-PROG,SE,US-INTL;",
        mister_version_pkg::TZ_CONF,
        mister_version_pkg::CREDITS_CONF,
        "-;",
        "R[0],Reset;",
        "J,A,B,X,Y,L,R,Select,Start,L2,R2,L3,R3;",
        "I,Save state refused,Savestate slot empty,Load state refused;",
        "V,v", `BUILD_DATE
    };

    /* new_vmode is tied low: Main is told of a new mode only by what it
     * measures, and the same canvas measures the same. */
    wire [1:0] buttons;
    wire [127:0] status;
    wire [64:0] rtc;
    wire [32:0] timestamp;
    wire forced_scandoubler, direct_video;
    wire ioctl_download, ioctl_wr, ioctl_wait;
    wire [15:0] ioctl_index, ioctl_dout;
    wire [26:0] ioctl_addr;
    /* Main's keyboard, mouse and joysticks. F12KEYMOD has the OSD open on
     * Win+F12, so F12 alone is a key a program has. */
    wire [10:0] ps2_key;
    wire [24:0] ps2_mouse;
    wire [15:0] ps2_mouse_ext;
    wire [31:0] joystick_0, joystick_1, joystick_2, joystick_3;
    wire [15:0] joystick_l_analog_0, joystick_l_analog_1;
    wire [15:0] joystick_l_analog_2, joystick_l_analog_3;
    wire [15:0] joystick_r_analog_0, joystick_r_analog_1;
    wire [15:0] joystick_r_analog_2, joystick_r_analog_3;
    wire [7:0] joystick_lt_analog_0, joystick_lt_analog_1;
    wire [7:0] joystick_lt_analog_2, joystick_lt_analog_3;
    wire [7:0] joystick_rt_analog_0, joystick_rt_analog_1;
    wire [7:0] joystick_rt_analog_2, joystick_rt_analog_3;
    /* Main mounts the ROM's save, saves/RP6502/<rom>.sav, on SD slot 0
     * inside each Load ROM, and serves the block requests mister_core
     * makes of it, SAVE:'s volume, 512-byte blocks (BLKSZ 2), at most 32
     * of them, 16 KiB, a request. */
    wire img_mounted, img_readonly, sd_rd, sd_wr, sd_ack, sd_buff_wr;
    wire [63:0] img_size;
    wire [31:0] sd_lba;
    wire [5:0] sd_blk_cnt;
    wire [12:0] sd_buff_addr;
    wire [15:0] sd_buff_dout, sd_buff_din;
    wire [15:0] menumask;
    wire info_req;
    wire [7:0] info;
    hps_io #(.CONF_STR(CONF_STR), .WIDE(1), .VDNUM(1), .F12KEYMOD(1)) hps_io (
        .clk_sys(clk_sys),
        .HPS_BUS(HPS_BUS),
        .EXT_BUS(),
        .gamma_bus(),
        .forced_scandoubler(forced_scandoubler),
        .direct_video(direct_video),
        .new_vmode(1'b0),
        .buttons(buttons),
        .status(status),
        .status_in('0),
        .status_set(1'b0),
        .status_menumask(menumask),
        .info_req(info_req),
        .info(info),
        .RTC(rtc),
        .TIMESTAMP(timestamp),
        .ioctl_download(ioctl_download),
        .ioctl_index(ioctl_index),
        .ioctl_wr(ioctl_wr),
        .ioctl_addr(ioctl_addr),
        .ioctl_dout(ioctl_dout),
        .ioctl_wait(ioctl_wait),
        .ps2_key(ps2_key),
        .ps2_mouse(ps2_mouse),
        .ps2_mouse_ext(ps2_mouse_ext),
        .joystick_0(joystick_0),
        .joystick_1(joystick_1),
        .joystick_2(joystick_2),
        .joystick_3(joystick_3),
        .joystick_l_analog_0(joystick_l_analog_0),
        .joystick_l_analog_1(joystick_l_analog_1),
        .joystick_l_analog_2(joystick_l_analog_2),
        .joystick_l_analog_3(joystick_l_analog_3),
        .joystick_r_analog_0(joystick_r_analog_0),
        .joystick_r_analog_1(joystick_r_analog_1),
        .joystick_r_analog_2(joystick_r_analog_2),
        .joystick_r_analog_3(joystick_r_analog_3),
        .joystick_lt_analog_0(joystick_lt_analog_0),
        .joystick_lt_analog_1(joystick_lt_analog_1),
        .joystick_lt_analog_2(joystick_lt_analog_2),
        .joystick_lt_analog_3(joystick_lt_analog_3),
        .joystick_rt_analog_0(joystick_rt_analog_0),
        .joystick_rt_analog_1(joystick_rt_analog_1),
        .joystick_rt_analog_2(joystick_rt_analog_2),
        .joystick_rt_analog_3(joystick_rt_analog_3),
        .img_mounted(img_mounted),
        .img_readonly(img_readonly),
        .img_size(img_size),
        .sd_lba('{sd_lba}),
        .sd_blk_cnt('{sd_blk_cnt}),
        .sd_rd(sd_rd),
        .sd_wr(sd_wr),
        .sd_ack(sd_ack),
        .sd_buff_addr(sd_buff_addr),
        .sd_buff_dout(sd_buff_dout),
        .sd_buff_din('{sd_buff_din}),
        .sd_buff_wr(sd_buff_wr)
    );
    assign VGA_SCALER = forced_scandoubler & ~direct_video;

    wire reset = RESET | status[0] | buttons[1];
    assign LED_USER = ioctl_download;

    /* The SDRAM board: CKE tied high, one chip select, and DQMH and DQML
     * following A12 and A11, which fpga_sdram drives with the mask. */
    wire [15:0] dram_dq_out;
    wire dram_dq_oe;
    assign SDRAM_DQ = dram_dq_oe ? dram_dq_out : 16'hZZZZ;
    assign SDRAM_CKE = 1'b1;
    assign SDRAM_nCS = 1'b0;
    assign {SDRAM_DQMH, SDRAM_DQML} = SDRAM_A[12:11];

    /* SDRAM_CLK is clk_sys inverted, from a DDR output register in the
     * pin's I/O cell, as Menu_MiSTer's sdram.sv makes it: the chip takes
     * on the falling edge of clk_sys what fpga_sdram drove on the rising
     * one, and fpga_sdram takes the chip's data on the next falling edge.
     * RP6502.sdc declares it. */
    altddio_out #(
        .extend_oe_disable("OFF"),
        .intended_device_family("Cyclone V"),
        .invert_output("OFF"),
        .lpm_hint("UNUSED"),
        .lpm_type("altddio_out"),
        .oe_reg("UNREGISTERED"),
        .power_up_high("OFF"),
        .width(1)
    ) sdram_clk (
        .datain_h(1'b0),
        .datain_l(1'b1),
        .outclock(clk_sys),
        .dataout(SDRAM_CLK),
        .aclr(1'b0),
        .aset(1'b0),
        .oe(1'b1),
        .outclocken(1'b1),
        .sclr(1'b0),
        .sset(1'b0)
    );

    /* The DDR3's port, the savestates' and the debug console's, runs on
     * clk_sys, one 64-bit word at a time, with mister_core's byte
     * enables. */
    assign DDRAM_CLK = clk_sys;
    assign DDRAM_BURSTCNT = 8'd1;

    /* The console's serial line to the HPS, 115200 8N1 with no flow
     * control. RTS and DTR are active low, so 0 says the core is always
     * ready for the HPS, which sends with RTS/CTS in its console and PPP
     * modes. */
    assign {UART_RTS, UART_DTR} = '0;

    wire [15:0] aud_l, aud_r;
    mister_core mister_core (
        .clk_sys(clk_sys),
        .clk_a2(clk_a2),
        .clk_ph(clk_ph),
        .pll_locked(pll_locked),
        .reset(reset),
        .status(status[31:0]),
        .rtc(rtc),
        .timestamp(timestamp),
        .ioctl_download(ioctl_download),
        .ioctl_index(ioctl_index),
        .ioctl_wr(ioctl_wr),
        .ioctl_addr(ioctl_addr),
        .ioctl_dout(ioctl_dout),
        .mister_core_ioctl_wait(ioctl_wait),
        .ps2_key(ps2_key),
        .ps2_mouse(ps2_mouse),
        .ps2_mouse_ext(ps2_mouse_ext),
        .joystick({joystick_3, joystick_2, joystick_1, joystick_0}),
        .joystick_l_analog({joystick_l_analog_3, joystick_l_analog_2,
                            joystick_l_analog_1, joystick_l_analog_0}),
        .joystick_r_analog({joystick_r_analog_3, joystick_r_analog_2,
                            joystick_r_analog_1, joystick_r_analog_0}),
        .joystick_trig({joystick_rt_analog_3, joystick_lt_analog_3,
                        joystick_rt_analog_2, joystick_lt_analog_2,
                        joystick_rt_analog_1, joystick_lt_analog_1,
                        joystick_rt_analog_0, joystick_lt_analog_0}),
        .img_mounted(img_mounted),
        .img_readonly(img_readonly),
        .img_size(img_size),
        .mister_core_sd_lba(sd_lba),
        .mister_core_sd_blk_cnt(sd_blk_cnt),
        .mister_core_sd_rd(sd_rd),
        .mister_core_sd_wr(sd_wr),
        .sd_ack(sd_ack),
        .sd_buff_addr(sd_buff_addr),
        .sd_buff_dout(sd_buff_dout),
        .mister_core_sd_buff_din(sd_buff_din),
        .sd_buff_wr(sd_buff_wr),
        .mister_core_menumask(menumask),
        .mister_core_info_req(info_req),
        .mister_core_info(info),
        .mister_core_ddr_addr(DDRAM_ADDR),
        .mister_core_ddr_din(DDRAM_DIN),
        .mister_core_ddr_be(DDRAM_BE),
        .mister_core_ddr_rd(DDRAM_RD),
        .mister_core_ddr_we(DDRAM_WE),
        .ddr_busy(DDRAM_BUSY),
        .ddr_dout(DDRAM_DOUT),
        .ddr_dout_ready(DDRAM_DOUT_READY),
        .uart_rxd(UART_RXD),
        .mister_core_uart_txd(UART_TXD),
        .dram_a(SDRAM_A),
        .dram_ba(SDRAM_BA),
        .dram_ras_n(SDRAM_nRAS),
        .dram_cas_n(SDRAM_nCAS),
        .dram_we_n(SDRAM_nWE),
        .dram_dq_out(dram_dq_out),
        .dram_dq_oe(dram_dq_oe),
        .dram_dq_in(SDRAM_DQ),
        .mister_core_ce(CE_PIXEL),
        .mister_core_r(VGA_R),
        .mister_core_g(VGA_G),
        .mister_core_b(VGA_B),
        .mister_core_hs(VGA_HS),
        .mister_core_vs(VGA_VS),
        .mister_core_de(VGA_DE),
        .mister_core_arx(VIDEO_ARX),
        .mister_core_ary(VIDEO_ARY),
        .mister_core_aud_l(aud_l),
        .mister_core_aud_r(aud_r),
        .mister_core_fw_ok()
    );
    assign CLK_VIDEO = clk_sys;
    assign AUDIO_L = aud_l;
    assign AUDIO_R = aud_r;

endmodule
