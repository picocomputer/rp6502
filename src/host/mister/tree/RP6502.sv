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

    /* The DE10-Nano's ADC, which a core with a tape input reads its
     * audio from. This core has no tape, so the bus is not driven. */
    assign ADC_BUS = 'Z;
    /* The user port, open-drain lines that controllers and other gadgets
     * use. A 1 releases a line, which then reads on USER_IN, and this
     * core uses none, so every line is released. */
    assign USER_OUT = '1;
    /* The I/O board's second SD card as SPI, which a core may read
     * itself. This core's .sav is on the HPS's own card, which Main
     * serves over hps_io's SD slot 0, so these lines are not driven. */
    assign {SD_SCK, SD_MOSI, SD_CS} = 'Z;
    /* Everything of the core's is in the DDR3, so an SDRAM board, when
     * there is one, is left alone: none of its pins is driven. */
    assign {SDRAM_DQ, SDRAM_A, SDRAM_BA, SDRAM_CLK, SDRAM_CKE, SDRAM_DQML,
        SDRAM_DQMH, SDRAM_nWE, SDRAM_nCAS, SDRAM_nRAS, SDRAM_nCS} = 'Z;

    /* The video's controls that this core does not use. VGA_SL is the
     * scanline effect a core may offer in its OSD, 0 for none. VGA_F1 is
     * the field of an interlaced picture, and the core's is progressive,
     * so HDMI_BOB_DEINT, the scaler's bob deinterlacer, is off as well.
     * VGA_DISABLE 0 keeps the analog output on. HDMI_FREEZE would hold
     * the scaler's last frame, for a core that pauses its picture, and
     * HDMI_BLACKOUT would give black frames at each change of
     * resolution; the core asks for neither. */
    assign VGA_SL = '0;
    assign VGA_F1 = 1'b0;
    assign VGA_DISABLE = 1'b0;
    assign HDMI_FREEZE = 1'b0;
    assign HDMI_BLACKOUT = 1'b0;
    assign HDMI_BOB_DEINT = 1'b0;

    /* mister_core's samples are signed, and its stereo goes out as it
     * is, with none of either channel mixed into the other. */
    assign AUDIO_S = 1'b1;
    assign AUDIO_MIX = '0;

    /* The disk and power LEDs are the system's own, which 0 leaves them
     * as, and no button press is made on the I/O board's behalf. */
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
     * /dev/ttyS1. The root page opens with three text lines, - entries,
     * which Main draws after a space and never selects, and a blank: the
     * machine's name, TITLE_CONF from mister_version_pkg, the build's
     * version, VERSION_CONF from mister_stamp_pkg, and the docs' address,
     * DOCS_CONF from mister_version_pkg. With Load ROM, the savestates,
     * Settings, Reset and the blanks between them the page is 13 of the
     * menu's 16 rows, the last of which is Main's Exit, so it never
     * scrolls. FS1 is Load ROM, a file at ioctl index 1 with its save, S,
     * mounted on SD slot 0, which Main copies into the DDR3 itself at the
     * ROM slot, SLOT_CONF from mister_version_pkg, and tells the core
     * only its size, up to 128 MB less a byte. Status bits 2:1 are the
     * Savestate Slot, and 3 and 4 Save state and Load state, which Main
     * pulses and mister_core latches; d0 greys both until status_menumask
     * bit 0, a Load ROM has come. I is the popups the firmware raises
     * through info. Status bit 0 is the OSD's reset, and Main raises it
     * while it loads a core's boot ROMs. P1 is the Settings page, whose
     * entries, at status bits 15:5, the firmware follows as they change:
     * the Keyboard at 7:5, the Pocket's list, and the time zone, TZ_CONF
     * from mister_version_pkg, a Region at 10:8 and a City at 15:11 for
     * each region of core/def/tz.def but Etc/UTC, which Main shows by
     * status_menumask bit n for region n, as the firmware sets it from
     * the Region. Each list has its default first, so a status of 0 is US
     * and Etc/UTC. Main keeps them with the core's settings. J names the
     * joysticks' buttons from bit 4, the RIA's gamepad less C, Z and
     * Home, by the names Main maps a controller's by, the SNES's
     * positions (joymapping.cpp, map_joystick). It is J and not J1, which
     * would give the keyboard to joystick 0 (user_io.cpp, joy_force). */
    `include "build_id.v"
    localparam CONF_STR = {
        "RP6502;", mister_version_pkg::SS_CONF, ";",
        mister_version_pkg::TITLE_CONF,
        mister_stamp_pkg::VERSION_CONF,
        mister_version_pkg::DOCS_CONF,
        "-;",
        "FS1,RP*,Load ROM,", mister_version_pkg::SLOT_CONF, ";",
        "-;",
        "O[2:1],Savestate Slot,1,2,3,4;",
        "d0R[3],Save state;",
        "d0R[4],Load state;",
        "-;",
        "P1,Settings;",
        "P1O[7:5],Keyboard,US,DK,DE,FR,PL-PROG,SE,US-INTL;",
        mister_version_pkg::TZ_CONF,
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

    wire reset = status[0] | buttons[1];
    assign LED_USER = ioctl_download;

    /* The DDR3's port runs on clk_sys, with mister_core's bursts and
     * byte enables. RESET holds it, as sysmem's f2sdram_safe_terminator
     * holds it, and resets the machine, so mister_core has RESET alone,
     * as it comes, and synchronizes it. */
    assign DDRAM_CLK = clk_sys;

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
        .sys_reset(RESET),
        .mister_core_ddr_addr(DDRAM_ADDR),
        .mister_core_ddr_burstcnt(DDRAM_BURSTCNT),
        .mister_core_ddr_din(DDRAM_DIN),
        .mister_core_ddr_be(DDRAM_BE),
        .mister_core_ddr_rd(DDRAM_RD),
        .mister_core_ddr_we(DDRAM_WE),
        .ddr_busy(DDRAM_BUSY),
        .ddr_dout(DDRAM_DOUT),
        .ddr_dout_ready(DDRAM_DOUT_READY),
        .uart_rxd(UART_RXD),
        .mister_core_uart_txd(UART_TXD),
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
