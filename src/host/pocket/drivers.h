/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_DRIVERS_H_
#define _HOST_DRIVERS_H_

#include "core/sys/driver.h"

#include "core/api/api.h"
#include "core/tim/clk.h"
#include "core/api/dir.h"
#include "core/api/proc.h"
#include "core/api/std.h"
#include "core/com/console.h"
#include "core/com/tty.h"
#include "host/fpga/sw/tim.h"
#include "core/api/xreg.h"
#include "core/com/com.h"
#include "core/com/manifold.h"
#include "core/hid/typed.h"
#include "core/com/tio.h"
#include "core/hid/gamepad.h"
#include "core/hid/keyboard.h"
#include "core/hid/clip.h"
#include "core/hid/keymap.h"
#include "core/hid/layout.h"
#include "core/hid/mouse.h"
#include "core/hid/tablet.h"
#include "core/term/vterm_mouse.h"
#include "core/com/rln.h"
#include "core/str/str.h"
#include "core/sys/random.h"
#include "core/term/draw.h"
#include "sw/apf.h"
#include "sw/link.h"
#include "host/fpga/sw/aud.h"
#include "core/wdc/resb.h"
#include "core/wdc/phi2.h"
#include "host/fpga/sw/proc.h"
#include "host/fpga/sw/cfg.h"
#include "host/fpga/sw/fab.h"
#include "host/fpga/sw/log.h"
#include "core/str/oem.h"
#include "host/fpga/sw/ria.h"
#include "host/fpga/sw/vid.h"
#include "host/fpga/sw/vga.h"
#include "core/api/arg.h"
#include "core/aud/bel.h"
#include "core/term/font.h"
#include "core/vga/canvas.h"
#include "core/vga/mode/mode0.h"
#include "osal/fat/save.h"
#include "core/rom/rom.h"
#include "core/rom/nodrive.h"
#include "core/aud/pcm.h"

/* LOG_DRIVER is first, so what log_init connects to the debug port is there
 * before any other init runs. LINK_POCKET_DRIVER is next, so the debug
 * console has its block before any driver prints.
 *
 * VID_DRIVER follows DRAW_DRIVER because vid_init selects the console canvas
 * through vga_canvas_select, and vga_canvas_select then calls mode0_prog,
 * which calls vterm_place on the terminals that draw_init sets up.
 *
 * AUD_FABRIC_DRIVER follows STD_DRIVER because END and RESET hooks run in
 * reverse, so aud_end and aud_reset empty PCM before std_reset closes it,
 * which would otherwise wait for the buffer to play.
 *
 * FONT_DRIVER follows DRAW_DRIVER because font_init resets the terminals
 * that draw_init sets up, and comes before VID_DRIVER, whose canvas draws
 * with the glyphs font_init writes.
 *
 * A savestate walks the list in order. FAB_DRIVER comes first, so the
 * mtime it saves is the one the other rows' times were kept by. ARG_DRIVER
 * comes before PROC_DRIVER, whose load checks the argv ARG_DRIVER loads.
 * NODRIVE_DRIVER comes after PROC_DRIVER and before FAT_SAVE_DRIVER and
 * ASSET_DRIVER, so a state of another ROM is refused for that before its
 * .sav or its image is looked for. FAT_SAVE_DRIVER comes after
 * PROC_DRIVER, because its load mounts the .sav of the program
 * PROC_CHAIN_DRIVER's load has named, and before STD_DRIVER and
 * DIR_DRIVER, whose loads reopen what is open on it and whose STOPs close
 * what they have before it unmounts. OEM_FS_DRIVER comes before
 * FAT_SAVE_DRIVER, so FatFs has the saved code page before the names of
 * what is open on SAVE: are taken in it. ASSET_DRIVER follows
 * PROC_CHAIN_DRIVER, because its load reopens the running program's image
 * by the name PROC_CHAIN_DRIVER loads, and
 * AUD_FABRIC_DRIVER follows STD_DRIVER, because its load puts back the PCM:
 * buffer that the STD row's reopen of PCM: empties. CANVAS_DRIVER follows
 * DRAW_DRIVER and MODE0_DRIVER, because its load publishes the canvas to
 * the cells, and VGA_FABRIC_DRIVER follows it, because its load computes the
 * vsync line from the canvas. VTERM_MOUSE_DRIVER follows DRAW_DRIVER,
 * because its load checks its points against the screens' rows DRAW_DRIVER
 * loads. TYPED_DRIVER follows CLIP_DRIVER, because its load checks the
 * paste being typed against the buffers CLIP_DRIVER loads.
 */
#define RP6502_MACH_DRIVERS                             \
    LOG_DRIVER, LINK_POCKET_DRIVER,                     \
    CFG_DRIVER, FAB_DRIVER,                             \
    ARG_DRIVER, PROC_CHAIN_DRIVER, PROC_DRIVER,         \
    NODRIVE_DRIVER, OEM_FS_DRIVER, FAT_SAVE_DRIVER,     \
    ASSET_DRIVER, XREG_DRIVER,                          \
    RANDOM_DRIVER, STR_DRIVER,                          \
    MANIFOLD_DRIVER, MANIFOLD_TX_DRIVER,                \
    RIA_DRIVER, COM_DRIVER,                             \
    STD_DRIVER, CONSOLE_DRIVER, TTY_DRIVER,             \
    AUD_FABRIC_DRIVER, BEL_DRIVER,                      \
    TIO_DRIVER, RLN_DRIVER, DRAW_DRIVER,                \
    MODE0_DRIVER, FONT_DRIVER, CANVAS_DRIVER,           \
    VGA_FABRIC_DRIVER,                                  \
    LAYOUT_DRIVER, KEYBOARD_DRIVER,                     \
    APF_DRIVER, KEYMAP_DRIVER,                          \
    CLIP_DRIVER, TYPED_DRIVER,                          \
    MOUSE_DRIVER, GAMEPAD_DRIVER, TABLET_DRIVER,        \
    VTERM_MOUSE_DRIVER,                                 \
    VID_DRIVER, TIM_DRIVER,                             \
    DIR_DRIVER, API_DRIVER,                             \
    CLK_DRIVER, PHI2_DRIVER

/* open() tries these drivers' STD rows in order for a path with a drive
 * name, and the last row is the boot drive. SAVE: is the only drive, so
 * it is the boot drive, and the launch of a ROM with no .sav asks the
 * backing whether one could be made (std_only_portable). */
#define RP6502_STD_DRIVERS                           \
    CONSOLE_DRIVER, TTY_DRIVER,                      \
    ASSET_DRIVER, PCM_DRIVER,                        \
    FAT_SAVE_DRIVER

/* No serial line feeds the UART row on this machine but the debug
 * console on the link, sw/link.h, in a firmware built for the bench. The
 * row stays in every build because the terminal's replies to a program's
 * queries arrive through it. */
#define RP6502_COM_SOURCES                     \
    [COM_SOURCE_KEYBOARD] = KEYMAP_COM_SOURCE, \
    [COM_SOURCE_UART] = MANIFOLD_UART_SOURCE

#endif /* _HOST_DRIVERS_H_ */
