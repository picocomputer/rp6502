/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The machine as a MiSTer core: wiring, its memory, mister_mem in front
 * of mister_ddr, the DDR3's port, the loaders that take boot.rom and the
 * OSD's ROMs from hps_io, the host window of sw/bridge.h with hps_io's SD
 * slot 0, where Main mounts the ROM's .sav, the savestates' requests, the
 * console's UART and mister_video. RP6502.sv gives it hps_io's ports,
 * the DDR3's port, the PLL's clocks and sys_top's RESET.
 *
 * Everything of the core's is in the DDR3, at the places gen/version.py
 * maps: the soft CPU's block, its memory first, where boot.rom lands; the
 * savestates' four slots; the debug console's block; and the ROM slot,
 * where Main puts the OSD's ROMs itself. The board needs no SDRAM.
 *
 * boot.rom. Main sends it at core start through hps_io's ioctl, index 0
 * (user_io.cpp), with WIDE=1, a 16-bit word on each ioctl_wr at
 * ioctl_addr, the byte address, from 0. A download at index 0 holds the
 * soft CPU in reset from its start, and each word is held until
 * mister_mem takes it, with ioctl_wait high meanwhile, which sys_top
 * turns into the ARM's wait. When the download ends, and the DDR3 has
 * taken the last word, the firmware runs if a word came and none was
 * past the ROM block. The final address is not the file's length (hps_io
 * adds 2 at the end, even for 0 bytes), so it is not looked at. Any other
 * index is not this loader's. What was loaded stays across a reset, so
 * the OSD's reset boots clean with no new download, as Main expects of a
 * core it loaded once.
 *
 * The OSD's Load ROM, FS1 in CONF_STR, is a file Main copies into the ROM
 * slot in the DDR3 itself, at the address the entry gives it, while
 * hps_io's download at index 1 is high, with no ioctl_wr: hps_io's
 * ioctl_addr holds the file's size meanwhile, 27 bits, so 128 MB less a
 * byte at most. A file that would run past the DDR3's end Main sends
 * through hps_io instead, a word at each ioctl_wr, and any word refuses
 * the ROM. A size of 0 is an empty file, which goes to the loader as
 * one, and the loader refuses it as on every machine. soc is told of it
 * as the Pocket's bridge tells it of a ROM: rom_stop from the download's
 * start, which holds the 6502 and stops the program, and at its end
 * rom_set with rom_len, the size, one more rom_upd, and rom_stop low. The
 * size stays in the host window, with whether a Load ROM has come at all,
 * so the firmware runs the ROM again after a reset. It is the file's
 * size, odd or even, and all ones for a ROM refused. Main writes the DDR3
 * only between the download's two edges, the slot and, before the file,
 * the savestates' slots, so mister_mem drops its look-ahead at each.
 *
 * Main's input, from hps_io, each taken into a register of clk_sys. A key
 * is an event, ps2_key's toggle, so the keys queue, 16 deep, for the
 * firmware to take one at each read, and one that finds the queue full
 * is lost. The mouse's movements are kept as running sums that wrap, and
 * the firmware takes what they moved since it last read them, so no
 * movement is lost however slowly it reads; its buttons and the joysticks
 * are what hps_io holds now.
 */

module mister_core
    import mem_pkg::*, mister_version_pkg::*;
(
    input logic clk_sys,
    input logic clk_a2,
    input logic clk_ph,
    /* The PLL's lock, not synchronised. */
    input logic pll_locked,
    /* The OSD's reset (status[0]) and the board's button, of clk_sys. */
    input logic reset,

    input logic [31:0] status,
    /* hps_io's RTC: MSM6242B's layout in bits 63:0, and bit 64 toggles
     * when Main has sent it. */
    input logic [64:0] rtc,
    /* hps_io's TIMESTAMP: seconds since 1970 in bits 31:0, and bit 32
     * toggles when Main has sent it. Main sends it with the RTC. */
    input logic [32:0] timestamp,

    input logic ioctl_download,
    input logic [15:0] ioctl_index,
    input logic ioctl_wr,
    input logic [26:0] ioctl_addr,
    input logic [15:0] ioctl_dout,
    output logic mister_core_ioctl_wait,

    /* hps_io's keyboard and mouse: ps2_key's set 2 code with bit 8 for
     * E0, bit 9 for a key down and bit 10 toggling at each; ps2_mouse's
     * three PS/2 bytes with bit 24 toggling at each, and ps2_mouse_ext's
     * wheel in bits 7:0 and the buttons after the third in 15:8. */
    input logic [10:0] ps2_key,
    input logic [24:0] ps2_mouse,
    input logic [15:0] ps2_mouse_ext,
    /* hps_io's joystick_0 to _3, its left and right sticks, {Y, X}, and
     * its triggers, {right, left}, player 0 the lowest. */
    input logic [3:0][31:0] joystick,
    input logic [3:0][15:0] joystick_l_analog,
    input logic [3:0][15:0] joystick_r_analog,
    input logic [3:0][15:0] joystick_trig,

    /* hps_io's SD slot 0, which holds the running ROM's .sav: the mount,
     * its block requests and its buffer port, WIDE=1, a 16-bit word at
     * each of sd_buff_addr's 8192 words, 16 KiB. */
    input logic img_mounted,
    input logic img_readonly,
    input logic [63:0] img_size,
    output logic [31:0] mister_core_sd_lba,
    output logic [5:0] mister_core_sd_blk_cnt,
    output logic mister_core_sd_rd,
    output logic mister_core_sd_wr,
    input logic sd_ack,
    input logic [12:0] sd_buff_addr,
    input logic [15:0] sd_buff_dout,
    output logic [15:0] mister_core_sd_buff_din,
    input logic sd_buff_wr,

    /* hps_io's status_menumask, which Main reads again while the OSD is
     * open: bit 0, which greys the OSD's Save state and Load state until
     * a Load ROM has had Main fill the slots, and bits 15:1, OSD_MASK as
     * the firmware wrote it, which shows a region's City (sw/hps.c). */
    output logic [15:0] mister_core_menumask,
    /* The savestates' popups: info_req's rise has Main show CONF_STR's
     * I entry info. */
    output logic mister_core_info_req,
    output logic [7:0] mister_core_info,
    /* The DDR3, sys_top's DDRAM port, an Avalon slave in clk_sys, a
     * 64-bit word at each address, with bursts: ddr_busy is its
     * waitrequest and ddr_dout_ready its readdatavalid (mister_ddr).
     * sys_reset is sys_top's RESET, not of clk_sys, which resets the
     * machine and holds the port. */
    input logic sys_reset,
    output logic [28:0] mister_core_ddr_addr,
    output logic [7:0] mister_core_ddr_burstcnt,
    output logic [63:0] mister_core_ddr_din,
    output logic [7:0] mister_core_ddr_be,
    output logic mister_core_ddr_rd,
    output logic mister_core_ddr_we,
    input logic ddr_busy,
    input logic [63:0] ddr_dout,
    input logic ddr_dout_ready,

    input logic uart_rxd,
    output logic mister_core_uart_txd,

    output logic mister_core_ce,
    output logic [7:0] mister_core_r,
    output logic [7:0] mister_core_g,
    output logic [7:0] mister_core_b,
    output logic mister_core_hs,
    output logic mister_core_vs,
    output logic mister_core_de,
    output logic [12:0] mister_core_arx,
    output logic [12:0] mister_core_ary,

    output logic signed [15:0] mister_core_aud_l,
    output logic signed [15:0] mister_core_aud_r,

    /* The firmware is loaded and the soft CPU may run. */
    output logic mister_core_fw_ok
);

    /* The ROM block's bytes, the most a boot.rom may hold, and the
     * address bits that reach it. */
    localparam logic [26:0] ROM_BYTES = 27'(ROM_WORDS * 4);
    localparam int ROM_AB = $clog2(ROM_WORDS * 4);

    /* boot.rom, index 0. A word is held until mister_mem takes it, with
     * ioctl_wait high meanwhile; held_addr counts halfwords of the soft
     * CPU's memory. fw_end waits for the last word to reach the DDR3. */
    logic held, x_take, ddr_idle;
    logic [MEM_AW:0] held_addr;
    logic [15:0] held_data;
    initial held = 1'b0;
    always_comb mister_core_ioctl_wait = held;

    logic dl, dl_q, seen, bad, fw_end;
    initial {dl_q, mister_core_fw_ok, seen, bad, fw_end} = '0;
    always_comb dl = ioctl_download && ioctl_index[7:0] == 8'h00;

    /* The OSD's Load ROM, index 1 in the low 6 bits, the high 2 being the
     * extension's place in the F entry's list. slot_len is the size
     * hps_io holds through the download, and slot_big says a word came
     * through hps_io, which only a file too large for the slot does. At
     * the download's end the ROM is posted to soc as the Pocket's bridge
     * posts a slot: rom_set with rom_len for a clock, rom_upd one more,
     * and rom_stop, high from the download's start, falling the clock soc
     * takes it. slot_loaded says a Load ROM has ended since the core
     * loaded, so the slot holds a ROM, though it may be empty. */
    logic sl, sl_q, slot_big, slot_loaded, rom_set, rom_stop;
    logic [26:0] slot_len;
    logic [31:0] slot_size;
    logic [7:0] rom_upd;
    initial begin
        {sl_q, slot_big, slot_loaded, rom_set, rom_stop} = '0;
        slot_len = '0;
        slot_size = '0;
        rom_upd = '0;
    end
    always_comb sl = ioctl_download && ioctl_index[5:0] == 6'd1;

    always_ff @(posedge clk_sys) begin
        dl_q <= dl;
        sl_q <= sl;
        rom_set <= 1'b0;
        if (dl && !dl_q)
            {mister_core_fw_ok, seen, bad, fw_end} <= '0;
        if (!dl && dl_q)
            fw_end <= 1'b1;
        if (fw_end && !held && ddr_idle) begin
            fw_end <= 1'b0;
            mister_core_fw_ok <= seen && !bad;
        end
        if (x_take)
            held <= 1'b0;
        if (dl && ioctl_wr) begin
            if (ioctl_addr >= ROM_BYTES)
                bad <= 1'b1;
            else begin
                held <= 1'b1;
                held_addr <= ioctl_addr[ROM_AB-1:1];
                held_data <= ioctl_dout;
                seen <= 1'b1;
            end
        end
        if (rom_set)
            rom_stop <= 1'b0;
        if (sl && !sl_q) begin
            rom_stop <= 1'b1;
            slot_big <= 1'b0;
        end
        if (sl) begin
            slot_len <= ioctl_addr;
            if (ioctl_wr)
                slot_big <= 1'b1;
        end
        if (!sl && sl_q) begin
            slot_size <= slot_big ? '1 : 32'(slot_len);
            slot_loaded <= 1'b1;
            rom_set <= 1'b1;
            rom_upd <= rom_upd + 8'd1;
        end
    end

    /* RESET crosses once, and mister_ddr's hold shares the crossing. It
     * starts high, as RESET is at power-up. run is registered before it
     * reaches the asynchronous reset, as the Pocket registers its run, so
     * a glitch of the OR cannot reset the machine. */
    logic sys_reset_s;
    sync #(.INIT(1'b1)) sys_reset_sync (.clk(clk_sys), .d(sys_reset),
        .q(sys_reset_s));
    logic run;
    initial run = 1'b0;
    always_ff @(posedge clk_sys)
        run <= !(sys_reset_s || reset) && mister_core_fw_ok;

    logic mrst_raw_n;
    always_comb mrst_raw_n = pll_locked && run;

    logic mrst_s1, mrst_n;
    always_ff @(posedge clk_sys or negedge mrst_raw_n) begin
        if (!mrst_raw_n) begin
            mrst_s1 <= 1'b0;
            mrst_n <= 1'b0;
        end else begin
            mrst_s1 <= 1'b1;
            mrst_n <= mrst_s1;
        end
    end

    /* The soft CPU's memory, its staging store and the boot loader, all
     * in the DDR3: mister_mem makes them mister_ddr's requests.
     *
     * The soft CPU's cache in the MiSTer's shape (cache.sv), which the
     * line port and mister_mem's bursts and look-ahead follow: 16 KB, 64
     * sets of 8 ways of 32-byte lines. A DDR3 read waits some 20 clocks
     * for its first word and then takes one a clock, so longer lines pay,
     * and eight ways keep the firmware's main loop in the cache. */
    localparam int CACHE_SETS = 64;
    localparam int CACHE_WAYS = 8;
    localparam int LINE_WORDS = 8;

    logic stage_pend, stage_we, stage_stall;
    logic [27:0] stage_addr;
    logic [31:0] stage_word, stage_wdata;
    logic [3:0] stage_wstrb;

    logic line_pend, line_we, line_done;
    logic [MEM_AW-$clog2(LINE_WORDS)-1:0] line_addr;
    logic [32*LINE_WORDS-1:0] line_wdata, line_rdata;

    logic mem_req, mem_we, mem_take, mem_rvalid, mem_rlast, mem_rdrop;
    logic [28:0] mem_addr;
    logic [7:0] mem_beats, mem_be;
    logic [32*LINE_WORDS-1:0] mem_wdata;
    logic [63:0] mem_rdata;

    mister_mem #(.LINE_WORDS(LINE_WORDS)) mem (
        .clk(clk_sys),
        .rst_n(mrst_n),
        .fence(sl != sl_q),
        .stage_pend(stage_pend),
        .stage_we(stage_we),
        .stage_addr(stage_addr),
        .stage_wdata(stage_wdata),
        .stage_wstrb(stage_wstrb),
        .mister_mem_stage_stall(stage_stall),
        .mister_mem_stage_word(stage_word),
        .line_pend(line_pend),
        .line_we(line_we),
        .line_addr(line_addr),
        .line_wdata(line_wdata),
        .mister_mem_line_rdata(line_rdata),
        .mister_mem_line_done(line_done),
        .x_avail(held),
        .x_addr(held_addr),
        .x_data(held_data),
        .mister_mem_x_take(x_take),
        .mister_mem_req(mem_req),
        .mister_mem_we(mem_we),
        .mister_mem_addr(mem_addr),
        .mister_mem_beats(mem_beats),
        .mister_mem_be(mem_be),
        .mister_mem_wdata(mem_wdata),
        .ddr_take(mem_take),
        .ddr_rvalid(mem_rvalid),
        .ddr_rlast(mem_rlast),
        .ddr_rdrop(mem_rdrop),
        .ddr_rdata(mem_rdata)
    );

    /* The first RTC Main sends, held. hps_io's toggle powers up low. */
    logic rtc_valid;
    logic [63:0] rtc_q;
    initial rtc_valid = 1'b0;
    always_ff @(posedge clk_sys)
        if (!rtc_valid && rtc[64]) begin
            rtc_q <= rtc[63:0];
            rtc_valid <= 1'b1;
        end

    /* The first TIMESTAMP Main sends, held as the RTC is. */
    logic ts_valid;
    logic [31:0] ts_q;
    initial ts_valid = 1'b0;
    always_ff @(posedge clk_sys)
        if (!ts_valid && timestamp[32]) begin
            ts_q <= timestamp[31:0];
            ts_valid <= 1'b1;
        end

    /* Main's input, taken into clk_sys's registers. */
    logic [10:0] key_q;
    logic [24:0] mouse_q;
    logic [15:0] mouse_ext_q;
    logic [3:0][31:0] joy_q;
    logic [3:0][15:0] stick_l_q, stick_r_q, trig_q;
    initial begin
        key_q = '0;
        mouse_q = '0;
        mouse_ext_q = '0;
    end
    always_ff @(posedge clk_sys) begin
        key_q <= ps2_key;
        mouse_q <= ps2_mouse;
        mouse_ext_q <= ps2_mouse_ext;
        joy_q <= joystick;
        stick_l_q <= joystick_l_analog;
        stick_r_q <= joystick_r_analog;
        trig_q <= joystick_trig;
    end

    /* The keys, a queue the firmware takes from with key_take, a read of
     * PS2_KEY. hps_io's toggle powers up low. */
    localparam int KEY_DEPTH = 16;
    localparam int KEY_AW = $clog2(KEY_DEPTH);
    logic [9:0] key_mem[KEY_DEPTH];
    logic [KEY_AW:0] key_wp, key_rp;
    logic key_t, key_valid, key_take;
    initial {key_wp, key_rp, key_t} = '0;
    always_comb key_valid = key_wp != key_rp;
    always_ff @(posedge clk_sys) begin
        key_t <= key_q[10];
        if (key_q[10] != key_t
                && key_wp - key_rp != (KEY_AW + 1)'(KEY_DEPTH)) begin
            key_mem[key_wp[KEY_AW-1:0]] <= key_q[9:0];
            key_wp <= key_wp + 1'd1;
        end
        if (key_take && key_valid)
            key_rp <= key_rp + 1'd1;
    end

    /* The mouse's sums: X and Y are PS/2's nine bit counts, Y up, and the
     * wheel ps2_mouse_ext's eight, up negative. */
    logic mouse_t;
    logic [15:0] mouse_x, mouse_y, mouse_w;
    initial begin
        mouse_t = 1'b0;
        {mouse_x, mouse_y, mouse_w} = '0;
    end
    always_ff @(posedge clk_sys) begin
        mouse_t <= mouse_q[24];
        if (mouse_q[24] != mouse_t) begin
            mouse_x <= mouse_x + {{8{mouse_q[4]}}, mouse_q[15:8]};
            mouse_y <= mouse_y + {{8{mouse_q[5]}}, mouse_q[23:16]};
            mouse_w <= mouse_w + {{8{mouse_ext_q[7]}}, mouse_ext_q[7:0]};
        end
    end

    /* The buttons in HID's order: PS/2's left, right and middle, then the
     * five Main puts in ps2_mouse_ext[12:8]. */
    logic [7:0] mouse_buttons;
    always_comb mouse_buttons = {mouse_ext_q[12:8], mouse_q[2:0]};

    /* The host window, sw/bridge.h, decoded by addr[18:16]. A read of a
     * register is registered on its strobe, into host_rdata, one of the
     * SD buffer is the buffer's own registered read, which holds until
     * the next strobe, and one of window 6 is mister_ddr's; host_word is
     * what the soft CPU reads. Only window 6 stalls. */
    logic [27:0] host_addr;
    logic host_stb, host_we, host_stall;
    logic [3:0] host_wstrb;
    logic [31:0] host_wdata, host_rdata, host_word, ddr_rdata;

    logic uart_tx_room, uart_rx_valid;
    logic [7:0] uart_rx_data;
    logic uart_sel;
    always_comb uart_sel = host_stb && host_addr[18:16] == 3'd0;

    mister_uart #(
        .CLK_KHZ(50400),
        .BAUD(115200)
    ) uart (
        .clk(clk_sys),
        .tx_put(uart_sel && host_we && !host_addr[2]),
        .tx_data(host_wdata[7:0]),
        .mister_uart_tx_room(uart_tx_room),
        .mister_uart_txd(mister_core_uart_txd),
        .rxd(uart_rxd),
        .rx_take(uart_sel && !host_we && host_addr[2]),
        .mister_uart_rx_valid(uart_rx_valid),
        .mister_uart_rx_data(uart_rx_data)
    );

    /* Window 1 is what hps_io has from Main: below 0x40 the OSD, the
     * clock, the keyboard and the mouse, and from 0x40 a player's three
     * registers in each 16 bytes; and OSD_MASK, what the core tells
     * Main of its OSD. */
    always_comb key_take = host_stb && !host_we && host_addr[18:16] == 3'd1
        && host_addr[6:2] == 5'd4;

    /* OSD_MASK, at 0x24 in window 1, the firmware's bits 15:1 of
     * status_menumask, kept across a reset of the soft CPU, which writes
     * them again as it runs. */
    logic [15:1] osd_mask;
    initial osd_mask = '0;
    always_ff @(posedge clk_sys)
        if (host_stb && host_we && host_addr[18:16] == 3'd1
                && host_addr[6:2] == 5'd9)
            osd_mask <= host_wdata[15:1];

    /* Window 4 is SAVE:'s .sav, hps_io's SD slot 0: below 0x4000 its
     * registers, and from 0x4000 the 16 KiB buffer of a request.
     *
     * The mount. Main mounts the ROM's save inside each Load ROM, before
     * the download ends: img_size, then img_mounted for a few clocks with
     * img_readonly. Each rise counts in sd_mounts and takes the two in.
     * sd_size is the .sav's size as the core knows it: img_size at the
     * mount, and what the firmware writes there as it grows the file,
     * which Main never reports. It is kept across the OSD's reset, which
     * runs the ROM again on the same mount.
     *
     * A request. The firmware sets SD_LBA and writes SD_CTL, which raises
     * sd_rd or sd_wr with sd_blk_cnt until Main takes it, at the rise of
     * sd_ack; the request is done when sd_ack falls. A request Main has
     * not taken when the soft CPU is reset, or when a new mount comes,
     * is taken back and marked dropped, so Main never serves one meant
     * for another run or another .sav. */
    logic sd_sel, sd_buf_sel, sd_busy;
    always_comb begin
        sd_sel = host_stb && host_addr[18:16] == 3'd4;
        sd_buf_sel = sd_sel && host_addr[14];
        sd_busy = mister_core_sd_rd || mister_core_sd_wr || sd_ack;
    end

    logic mount_q, sd_mounted, sd_ro, sd_dropped;
    logic [7:0] sd_mounts;
    logic [63:0] sd_size;
    initial begin
        {mount_q, sd_mounted, sd_ro, sd_dropped} = '0;
        sd_mounts = '0;
        sd_size = '0;
        {mister_core_sd_rd, mister_core_sd_wr} = '0;
        mister_core_sd_lba = '0;
        mister_core_sd_blk_cnt = '0;
    end
    always_ff @(posedge clk_sys) begin
        mount_q <= img_mounted;
        if (img_mounted && !mount_q) begin
            sd_mounted <= 1'b1;
            sd_ro <= img_readonly;
            sd_size <= img_size;
            sd_mounts <= sd_mounts + 8'd1;
        end
        if (sd_ack)
            {mister_core_sd_rd, mister_core_sd_wr} <= '0;
        else if ((img_mounted && !mount_q || !mrst_n)
                && (mister_core_sd_rd || mister_core_sd_wr)) begin
            {mister_core_sd_rd, mister_core_sd_wr} <= '0;
            sd_dropped <= 1'b1;
        end
        if (sd_sel && host_we && !host_addr[14])
            case (host_addr[4:2])
                3'd1: sd_size <= {32'd0, host_wdata};
                3'd3: mister_core_sd_lba <= host_wdata;
                3'd4:
                    if (!sd_busy && host_wdata[1:0] != 2'b11
                            && host_wdata[1:0] != 2'b00) begin
                        mister_core_sd_rd <= host_wdata[0];
                        mister_core_sd_wr <= host_wdata[1];
                        mister_core_sd_blk_cnt <= host_wdata[13:8];
                        sd_dropped <= 1'b0;
                    end
                default: ;
            endcase
    end

    /* The buffer, two halves of 4096 16-bit words: a 32-bit word of the
     * soft CPU's is hps_io's words 2n, its low half, and 2n + 1, as the
     * ARM's little-endian buffer holds the file's bytes. While sd_ack is
     * high the buffer is hps_io's, and otherwise the soft CPU's, which
     * reads and writes it only while no request is busy. */
    logic [15:0] sd_lo[4096], sd_hi[4096];
    logic [11:0] sd_at;
    logic sd_we_lo, sd_we_hi, sd_rd_en, sd_half;
    logic [15:0] sd_w_lo, sd_w_hi, sd_q_lo, sd_q_hi;
    always_comb begin
        if (sd_ack) begin
            sd_at = sd_buff_addr[12:1];
            sd_we_lo = sd_buff_wr && !sd_buff_addr[0];
            sd_we_hi = sd_buff_wr && sd_buff_addr[0];
            sd_w_lo = sd_buff_dout;
            sd_w_hi = sd_buff_dout;
            sd_rd_en = 1'b1;
        end else begin
            sd_at = host_addr[13:2];
            sd_we_lo = sd_buf_sel && host_we;
            sd_we_hi = sd_buf_sel && host_we;
            sd_w_lo = host_wdata[15:0];
            sd_w_hi = host_wdata[31:16];
            sd_rd_en = sd_buf_sel && !host_we;
        end
    end
    initial {sd_q_lo, sd_q_hi, sd_half} = '0;
    always_ff @(posedge clk_sys) begin
        if (sd_we_lo)
            sd_lo[sd_at] <= sd_w_lo;
        if (sd_we_hi)
            sd_hi[sd_at] <= sd_w_hi;
        if (sd_rd_en) begin
            sd_q_lo <= sd_lo[sd_at];
            sd_q_hi <= sd_hi[sd_at];
        end
        if (sd_ack)
            sd_half <= sd_buff_addr[0];
    end
    always_comb mister_core_sd_buff_din = sd_half ? sd_q_hi : sd_q_lo;

    /* Window 5 is the savestates (README.md's Savestates): the OSD's
     * requests and its popups. The firmware reaches the slots themselves
     * in the DDR3 through the staging store.
     *
     * The OSD's Save state and Load state are R entries, status[3] and
     * status[4], which Main raises and drops again at its next command, a
     * pulse far shorter than the firmware's loop, so each rise is latched
     * with the slot the OSD's Savestate Slot, status[2:1], picks then,
     * until the firmware clears it. A Load ROM, whose start has Main fill
     * the slots afresh, drops what is latched. */
    logic ss_sel, dc_stb;
    always_comb begin
        ss_sel = host_stb && host_addr[18:16] == 3'd5;
        /* Window 6 is the debug console's block in the DDR3, mister_ddr's
         * aperture. */
        dc_stb = host_stb && host_addr[18:16] == 3'd6;
    end

    logic [1:0] ss_osd_q, ss_save_slot, ss_load_slot;
    logic ss_save, ss_load;
    initial begin
        {ss_osd_q, ss_save_slot, ss_load_slot} = '0;
        {ss_save, ss_load} = '0;
        mister_core_info_req = 1'b0;
        mister_core_info = '0;
    end
    always_comb mister_core_menumask = {osd_mask, slot_loaded};

    always_ff @(posedge clk_sys) begin
        ss_osd_q <= status[4:3];
        mister_core_info_req <= 1'b0;
        if (ss_sel && host_we && host_addr[4:2] == 3'd0) begin
            if (host_wdata[0])
                ss_save <= 1'b0;
            if (host_wdata[1])
                ss_load <= 1'b0;
        end
        if (status[3] && !ss_osd_q[0]) begin
            ss_save <= 1'b1;
            ss_save_slot <= status[2:1];
        end
        if (status[4] && !ss_osd_q[1]) begin
            ss_load <= 1'b1;
            ss_load_slot <= status[2:1];
        end
        if (sl && !sl_q)
            {ss_save, ss_load} <= '0;
        if (ss_sel && host_we && host_addr[4:2] == 3'd5) begin
            mister_core_info <= host_wdata[7:0];
            mister_core_info_req <= 1'b1;
        end
    end

    mister_ddr #(.LINE_WORDS(LINE_WORDS)) ddr (
        .clk(clk_sys),
        .sys_reset_s(sys_reset_s),
        .mem_req(mem_req),
        .mem_we(mem_we),
        .mem_addr(mem_addr),
        .mem_beats(mem_beats),
        .mem_be(mem_be),
        .mem_wdata(mem_wdata),
        .mister_ddr_mem_take(mem_take),
        .mister_ddr_mem_rvalid(mem_rvalid),
        .mister_ddr_mem_rlast(mem_rlast),
        .mister_ddr_mem_rdrop(mem_rdrop),
        .mister_ddr_mem_rdata(mem_rdata),
        .host_addr(host_addr[15:0]),
        .host_we(host_we),
        .host_wdata(host_wdata),
        .host_wstrb(host_wstrb),
        .dc_stb(dc_stb),
        .mister_ddr_stall(host_stall),
        .mister_ddr_rdata(ddr_rdata),
        .mister_ddr_idle(ddr_idle),
        .mister_ddr_addr(mister_core_ddr_addr),
        .mister_ddr_burstcnt(mister_core_ddr_burstcnt),
        .mister_ddr_din(mister_core_ddr_din),
        .mister_ddr_be(mister_core_ddr_be),
        .mister_ddr_rd(mister_core_ddr_rd),
        .mister_ddr_we(mister_core_ddr_we),
        .ddr_busy(ddr_busy),
        .ddr_dout(ddr_dout),
        .ddr_dout_ready(ddr_dout_ready)
    );

    /* Whose word the last read gives: 0 host_rdata, 1 the SD buffer and
     * 2 mister_ddr. */
    logic [1:0] host_src;
    initial host_src = '0;
    always_ff @(posedge clk_sys)
        if (host_stb)
            host_src <= sd_buf_sel && !host_we ? 2'd1
                : dc_stb ? 2'd2 : 2'd0;
    always_comb
        case (host_src)
            2'd1: host_word = {sd_q_hi, sd_q_lo};
            2'd2: host_word = ddr_rdata;
            default: host_word = host_rdata;
        endcase

    initial host_rdata = '0;
    always_ff @(posedge clk_sys)
        if (host_stb)
            case (host_addr[18:16])
                3'd0: host_rdata <= host_addr[2]
                    ? {23'd0, uart_rx_valid, uart_rx_data}
                    : {31'd0, uart_tx_room};
                3'd1:
                    if (host_addr[6])
                        case (host_addr[3:2])
                            2'd0: host_rdata <= joy_q[host_addr[5:4]];
                            2'd1: host_rdata <= {stick_r_q[host_addr[5:4]],
                                stick_l_q[host_addr[5:4]]};
                            2'd2: host_rdata <= {16'd0, trig_q[host_addr[5:4]]};
                            default: host_rdata <= '0;
                        endcase
                    else
                        case (host_addr[5:2])
                            4'd0: host_rdata <= status;
                            4'd1: host_rdata <= rtc_q[31:0];
                            4'd2: host_rdata <= rtc_q[63:32];
                            4'd3: host_rdata <= {31'd0, rtc_valid};
                            4'd4: host_rdata <= {21'd0, key_valid,
                                key_mem[key_rp[KEY_AW-1:0]]};
                            4'd5: host_rdata <= {mouse_y, mouse_x};
                            4'd6: host_rdata <= {mouse_w, 8'd0, mouse_buttons};
                            4'd7: host_rdata <= ts_q;
                            4'd8: host_rdata <= {31'd0, ts_valid};
                            default: host_rdata <= '0;
                        endcase
                3'd2: host_rdata <= host_addr[2]
                    ? {31'd0, slot_loaded}
                    : slot_size;
                3'd4:
                    case (host_addr[4:2])
                        3'd0: host_rdata <= {16'd0, sd_mounts, 6'd0, sd_ro,
                            sd_mounted};
                        3'd1: host_rdata <= sd_size[31:0];
                        3'd2: host_rdata <= sd_size[63:32];
                        3'd3: host_rdata <= mister_core_sd_lba;
                        3'd4: host_rdata <= {30'd0, sd_dropped, sd_busy};
                        default: host_rdata <= '0;
                    endcase
                /* SS_REQ. */
                3'd5: host_rdata <= host_addr[4:2] == 3'd0
                    ? {24'd0, ss_load_slot, ss_save_slot, 2'd0, ss_load,
                        ss_save}
                    : '0;
                /* mister_ddr's. */
                3'd6: host_rdata <= '0;
                /* The register layout this bitstream shares with its
                 * firmware, at 0x80030000, read before any other. */
                default: host_rdata <= REG_VERSION;
            endcase

    logic [15:0] vid_pixel;
    logic vid_de, vid_frame;
    logic [2:0] vid_canvas;
    logic signed [15:0] aud_l, aud_r;
    logic aud_valid;
    logic [7:0] tx_data, rv_tx_data;
    logic tx_valid, rv_tx_valid, rv_halted;
    logic [31:0] rv_exit_code;
    logic [9:0] scanline;

    wiring #(
        .CACHE_SETS(CACHE_SETS),
        .CACHE_WAYS(CACHE_WAYS),
        .LINE_WORDS(LINE_WORDS)
    ) machine (
        .rom_stop(rom_stop),
        .wiring_line_pend(line_pend),
        .wiring_line_we(line_we),
        .wiring_line_addr(line_addr),
        .wiring_line_wdata(line_wdata),
        .line_done(line_done),
        .line_rdata(line_rdata),
        .clk_sys(clk_sys),
        .clk_a2(clk_a2),
        .clk_ph(clk_ph),
        .rst_n(mrst_n),
        .wiring_tx_data(tx_data),
        .wiring_tx_valid(tx_valid),
        .wiring_rv_tx_data(rv_tx_data),
        .wiring_rv_tx_valid(rv_tx_valid),
        .wiring_rv_halted(rv_halted),
        .wiring_rv_exit_code(rv_exit_code),
        .wiring_stage_addr(stage_addr),
        .wiring_stage_pend(stage_pend),
        .wiring_stage_we(stage_we),
        .wiring_stage_wdata(stage_wdata),
        .wiring_stage_wstrb(stage_wstrb),
        .stage_stall(stage_stall),
        .stage_word(stage_word),
        .wiring_host_addr(host_addr),
        .wiring_host_stb(host_stb),
        .wiring_host_we(host_we),
        .wiring_host_wdata(host_wdata),
        .wiring_host_wstrb(host_wstrb),
        .host_stall(host_stall),
        .host_rdata(host_word),
        .rom_set(rom_set),
        .rom_len(slot_size),
        .rom_upd(rom_upd),
        .wiring_vid_pixel(vid_pixel),
        .wiring_vid_de(vid_de),
        .wiring_vid_canvas(vid_canvas),
        .wiring_aud_l(aud_l),
        .wiring_aud_r(aud_r),
        .wiring_aud_valid(aud_valid),
        .wiring_scanline(scanline),
        .wiring_vid_frame(vid_frame)
    );

    mister_video video (
        .clk_sys(clk_sys),
        .vid_pixel(vid_pixel),
        .vid_de(vid_de),
        .vid_frame(vid_frame),
        .vid_canvas(vid_canvas),
        .mister_video_ce(mister_core_ce),
        .mister_video_r(mister_core_r),
        .mister_video_g(mister_core_g),
        .mister_video_b(mister_core_b),
        .mister_video_hs(mister_core_hs),
        .mister_video_vs(mister_core_vs),
        .mister_video_de(mister_core_de),
        .mister_video_arx(mister_core_arx),
        .mister_video_ary(mister_core_ary)
    );

    initial {mister_core_aud_l, mister_core_aud_r} = '0;
    always_ff @(posedge clk_sys)
        if (aud_valid) begin
            mister_core_aud_l <= aud_l;
            mister_core_aud_r <= aud_r;
        end

    /* The 6502's own UART and the soft CPU's debug line have no pins
     * yet. */
    /* verilator lint_off UNUSEDSIGNAL */
    logic unused_mister_core;
    always_comb unused_mister_core = ^{tx_data, tx_valid, rv_tx_data,
        rv_tx_valid, rv_halted, rv_exit_code, scanline,
        host_addr[27:19], host_addr[1:0], ioctl_index[15:8], mouse_q[7:6],
        mouse_q[3], mouse_ext_q[15:13]};
    /* verilator lint_on UNUSEDSIGNAL */

endmodule
